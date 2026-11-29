// Procedures.cpp: AI package details (part of ADovahWorld; see DovahWorld.h): sandbox inputs, ownership, spacing, meals and kind
// lengths; the radius hysteresis; when packages are picked again; Follow gait and spacing; package idle lists; idle marker claim
// outside a sandbox; Say / DialogueActivate; a package aimed at the player; furniture Child Can Use / player cannot activate / NAM1.
// Rules: OpenSky sandbox.md, idle-runtime.md, package-schedules.md, furniture.md; defaults: OpenSky SandboxSettings / FollowSettings
// (CK wiki Settings table), a plugin's GMST wins (Gf). Called from DovahActors.cpp (Think, StartStep, Plan, the sandbox pick).
#include "DovahWorldParts.h"

namespace
{
	struct FProcState                                  // per placed actor (keyed by ref): what the package rules here remember
	{
		uint32 LastSpot = 0; FVector3f LastAt = FVector3f::ZeroVector;   // the marker / furniture used last (cleared by one Wandering activity)
		int32 MealDay = -1; double Meals[3][2] = {};                     // today's meals, game hours since the calendar's start (rolled once a day)
		bool bEating = false;                                            // the running sandbox activity is a meal
		double Clock = -1;                                               // game clock at the last check (repick on a schedule edge / clock jump back)
		float FollowBase = 0, FollowSet = -1; bool bRunning = false, bSprintSent = false, bSneakSent = false;
		uint32 IdlePack = 0; float IdleWait = 0;                         // package idle list (PACK IDLA) running for this package
		uint32 SeatSpell = 0;                                            // FURN NAM1 spell added while seated
		float LookLeft = -1;                                             // DialogueActivate: s of head turn left
		TSet<uint32> Skipped;                                            // idle markers it could not reach (not tried again)
	};
	TMap<uint32, FProcState> States;
}

static FProcState& StateOf(uint32 Ref) { return States.FindOrAdd(Ref); }

// A sandbox-style input of the running package by its template name ("Allow Sleeping" ...), Def when the template has none.
float ADovahWorld::PackInput(const FMind& M, const TCHAR* Name, float Def) const
{
	const FPackage* P = Game.Packages.Find(M.Pack); const FPackage* T = P ? TreeOf(*P) : nullptr;
	if (T) for (const FPackage::FName& N : T->Names) if (N.Name == Name) if (const FPackage::FInput* I = InputOf(*P, N.Index)) return PackInputNumber(I);
	return Def;
}

// ---- Sandbox spot filter (OpenSky sandbox.md, furniture.md). Knob DK_SANDBOX_RULES=0: off.
// Allow Idle Markers (default on), Allow Sitting (on: sit / lean), Allow Sleeping (off: beds), Allow Special Furniture (off:
// crafting, FURN WBDT bench type not 0, unproven); furniture owned by another NPC_ or a faction it is not in (XOWN; ponytail: cell
// ownership and faction rank not read); the spot used last, or one within fSandBoxInterMarkerMinDist (100) of it, until one
// Wandering activity; a child (RACE DATA flags 0x04 at offset 32, unproven) takes only FURN with header flag 0x20000000 Child Can Use
// (unproven); adults are not limited by it (OpenSky furniture.md).
bool ADovahWorld::SandboxAllows(const FMind& M, const FRef& X, uint32 Spot)
{
	static const bool bOn = Knob(TEXT("DK_SANDBOX_RULES"), 1) != 0;
	if (!bOn) return true;
	const FRecordInfo* B = Game.Records.Find(X.Base);
	if (!B) return false;
	if (const FProcState* S = States.Find(M.Ref); S && S->LastSpot && (Spot == S->LastSpot || FVector3f::Dist(FVector3f(X.Pos[0], X.Pos[1], X.Pos[2]), S->LastAt) < Gf(TEXT("fSandBoxInterMarkerMinDist"), 100))) return false;
	if (B->Sig != TEXT("FURN")) return PackInput(M, TEXT("Allow Idle Markers"), 1) != 0;
	FFurniture Fu; GameFiles::Furniture(*B, Fu, &Game);
	const TArray<FNif::FMarker>* Mk = B->Model.IsEmpty() ? nullptr : MarkersOf.Find(TEXT("meshes\\") + B->Model.ToLower().Replace(TEXT("/"), TEXT("\\")));
	const bool bBed = Mk && Mk->ContainsByPredicate([](const FNif::FMarker& K) { return K.Type == 2; });   // BSFurnitureMarkerNode type 2 sleep (as DovahPlayer IsBed)
	if (Fu.Bench != 0) { if (PackInput(M, TEXT("Allow Special Furniture"), 0) == 0) return false; }
	else if (bBed) { if (PackInput(M, TEXT("Allow Sleeping"), 0) == 0) return false; }
	else if (PackInput(M, TEXT("Allow Sitting"), 1) == 0) return false;
	if (X.Owner && X.Owner != M.Npc)
	{
		const FRecordInfo* O = Game.Records.Find(X.Owner);
		if (O && O->Sig == TEXT("NPC_")) return false;
		if (O && O->Sig == TEXT("FACT") && Quests && M.Ref) { FPapVal Ret; float W = 0; if (QuestNative(TEXT("actor.isinfaction"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{X.Owner, -1})}, Ret, W) && !Ret.Truth()) return false; }
	}
	static TMap<uint32, bool> ChildRace;
	if (!ChildRace.Contains(M.Race))
	{
		bool bChild = false;
		if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("DATA") && L >= 36) { uint32 F; FMemory::Memcpy(&F, D + 32, 4); bChild = (F & 0x04) != 0; } });
		ChildRace.Add(M.Race, bChild);
	}
	return !ChildRace[M.Race] || (B->Flags & 0x20000000);
}

// ---- A sandbox activity starts at its spot (OpenSky sandbox.md): the kind's duration / energy mults, meals, the last spot.
// Kinds: Furniture (seat type other), Sitting (marker type 1 sit), Sleeping (2 sleep), IdleMarker, Wandering, EatSitting /
// EatStanding inside a meal (Allow Eating; three a day, start rolled in fSandboxBreakfast/Lunch/DinnerMin..Max, length
// fSandboxMealDurationMin..Max game hours, rolled once per game day). Knob DK_SANDBOX_MEALS=0: no meals; DK_SANDBOX_RULES=0: kinds
// as before. ponytail: no eat loop clip (no source for its idle), the meal only sets the kind and its length.
void ADovahWorld::SandboxArrived(FMind& M, bool bFurn, float& Dur, float& En)
{
	static const bool bOn = Knob(TEXT("DK_SANDBOX_RULES"), 1) != 0, bMeals = Knob(TEXT("DK_SANDBOX_MEALS"), 1) != 0;
	FProcState& S = StateOf(M.Ref);
	if (M.Spot) { const FRef& X = Game.Refs[M.Spot]; S.LastSpot = M.Spot; S.LastAt = FVector3f(X.Pos[0], X.Pos[1], X.Pos[2]); }
	else S.LastSpot = 0;                                                             // one Wandering activity: any spot again
	S.bEating = bMeals && MealNow(M);
	const TCHAR* Kind = S.bEating ? (bFurn && M.SeatType == 1 ? TEXT("EatSitting") : TEXT("EatStanding"))
		: !bOn || !bFurn ? nullptr : M.SeatType == 1 ? TEXT("Sitting") : M.SeatType == 2 ? TEXT("Sleeping") : nullptr;
	if (!Kind) return;
	const bool bSit = !FCString::Strcmp(Kind, TEXT("Sitting")) || !FCString::Strcmp(Kind, TEXT("Sleeping"));
	Dur = Gf(*FString::Printf(TEXT("fSandboxDurationMult%s"), Kind), bSit ? 2.f : 1.5f);
	En = Gf(*FString::Printf(TEXT("fSandboxEnergyMult%s"), Kind), bSit ? -0.1f : -0.05f);
}

bool ADovahWorld::MealNow(const FMind& M)
{
	if (PackInput(M, TEXT("Allow Eating"), 0) == 0) return false;
	FProcState& S = StateOf(M.Ref);
	const double Now = DaysGone * 24 + Hour; const int32 Day = FMath::FloorToInt(Now / 24);
	if (S.MealDay != Day)
	{
		S.MealDay = Day; FRandomStream R(int32(M.Ref * 7919u + Day));
		const TCHAR* Names[3] = {TEXT("Breakfast"), TEXT("Lunch"), TEXT("Dinner")}; const float Lo[3] = {6, 11.5f, 18}, Hi[3] = {9, 12.5f, 19};
		const float A = Gf(TEXT("fSandboxMealDurationMin"), 0.1f), Bm = Gf(TEXT("fSandboxMealDurationMax"), 0.25f);
		for (int32 k = 0; k < 3; ++k)
		{
			const float From = Gf(*FString::Printf(TEXT("fSandbox%sMin"), Names[k]), Lo[k]), To = Gf(*FString::Printf(TEXT("fSandbox%sMax"), Names[k]), Hi[k]);
			S.Meals[k][0] = Day * 24.0 + From + (To - From) * R.FRand();
			S.Meals[k][1] = S.Meals[k][0] + FMath::Min(A, Bm) + FMath::Abs(Bm - A) * R.FRand();
		}
	}
	for (int32 k = 0; k < 3; ++k) if (Now >= S.Meals[k][0] && Now < S.Meals[k][1]) return true;
	return false;
}

// fSandBoxRadiusHysteresis (50): a sandboxing actor this far outside the radius counts as inside and starts at once (Plan, the
// route's first point only). Knob DK_SANDBOX_RULES=0: 0. ponytail: the cylinder height is not part of this test.
float ADovahWorld::InsideSlack(const FMind& M) const
{
	static const bool bOn = Knob(TEXT("DK_SANDBOX_RULES"), 1) != 0;
	return bOn && M.Proc == TEXT("Sandbox") ? Gf(TEXT("fSandBoxRadiusHysteresis"), 50) : 0.f;
}

// ---- When packages are picked again (OpenSky package-schedules.md): every 15 game minutes, at the exact start or end of a daily
// schedule (PSDT hour / minute / duration) of one of its packages, and when the clock moves back. Knob DK_REPICK_15=0: every
// game minute as before (schedule edges and clock jumps still caught). Scripts' EvaluatePackage still picks at once.
float ADovahWorld::RepickEvery() const { static const bool bOn = Knob(TEXT("DK_REPICK_15"), 1) != 0; return bOn ? 900.f : 60.f; }   // game seconds (Think counts Dt x TimeScale)

void ADovahWorld::RepickClock(FMind& M)
{
	FProcState& S = StateOf(M.Ref);
	const double Now = DaysGone * 24 + Hour, Was = S.Clock;
	S.Clock = Now;
	if (Was < 0) return;
	if (Now < Was - 1e-4) { M.Repick = 0; return; }                                  // the clock went back (a load, a script SetValue)
	const double Step = Now - Was;
	if (Step <= 0 || Step >= 12) return;
	const double From = FMath::Fmod(Was, 24.0);
	auto Crossed = [&](double Edge) { return FMath::Fmod(Edge - From + 48.0, 24.0) <= Step; };
	for (uint32 Id : M.List) if (const FPackage* P = Game.Packages.Find(Id); P && P->Hour >= 0)
	{
		const double Begin = P->Hour + FMath::Max<int32>(P->Minute, 0) / 60.0;
		if (Crossed(Begin) || (P->Duration > 0 && Crossed(Begin + P->Duration / 60.0))) { M.Repick = 0; return; }
	}
}

// ---- Procedure start (StartStep, after a branch's inputs are read). Knob DK_PROC_MORE=0: off.
// - A target input naming the player (PTDA specific ref 0x14 PlayerRef): the player's spot now (Follow, DialogueActivate, Travel).
// - Say: one line of its topic input (PDTO: 0 = a DIAL FormID, 1 = a subtype code; as the patrol reader), then on to the next
//   procedure (ponytail: does not wait for the line to end).
// - A procedure whose name holds IdleMarker (not Sandbox): the nearest idle marker within 1024 units of its place (or of the actor)
//   that no other actor holds, tie = lower ref, one it could not reach skipped (OpenSky idle-runtime.md "Marker claim").
void ADovahWorld::StartProc(FMind& M, const FPackage& P, const FPackage::FBranch& B)
{
	static const bool bOn = Knob(TEXT("DK_PROC_MORE"), 1) != 0;
	if (!bOn || !M.Ref) return;
	if (!M.Goal.bOk || M.Goal.Ref == PlayerRef) for (uint8 x : B.Inputs)              // (the PlayerRef record's own placed spot is not where the player is)
		if (const FPackage::FInput* I = InputOf(P, int8(x)); I && I->bTarget && I->Kind == Pk::SpecificRef && I->Id == PlayerRef)
		{
			ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
			if (!Pc) break;
			const FVector L = (Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())) / GameXform::CM;
			M.Goal.Cell = PlayerIn; M.Goal.At = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(PlayerIn); M.Goal.Radius = 0; M.Goal.bOk = true; M.Goal.Ref = PlayerRef; M.Goal.What = TEXT("the player");
			break;
		}
	if (B.Proc == TEXT("Say"))
	{
		const FRecordInfo* R = Game.Records.Find(M.Pack);
		TArray<TPair<uint32, uint32>> Topics; int32 k = -1; bool bIn = false;      // per input (ANAM order after PKCU): PDTO type, value
		if (R) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* D, int32 L)
		{
			if (S == TEXT("PKCU")) bIn = true; else if (S == TEXT("XNAM")) bIn = false;
			else if (bIn && S == TEXT("ANAM")) { ++k; Topics.SetNumZeroed(k + 1); }
			else if (bIn && k >= 0 && S == TEXT("PDTO") && L >= 8) { uint32 T, V; FMemory::Memcpy(&T, D, 4); FMemory::Memcpy(&V, D + 4, 4); Topics[k] = {T, T == 0 ? Game.Global(R->Plugin, V) : V}; }
		});
		for (uint8 x : B.Inputs) if (const FPackage::FInput* I = InputOf(P, int8(x)))
		{
			const int32 Ix = int32(I - P.Inputs.GetData());
			if (!Topics.IsValidIndex(Ix) || !Topics[Ix].Value) continue;
			if (!bAudit)
			{
				bool bSaid;
				if (Topics[Ix].Key == 0) { FPapVal Ret; float W = 0; bSaid = QuestNative(TEXT("objectreference.say"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{Topics[Ix].Value, -1})}, Ret, W); }
				else { const uint32 C = Topics[Ix].Value; const TCHAR Code[5] = {TCHAR(C & 0xFF), TCHAR(C >> 8 & 0xFF), TCHAR(C >> 16 & 0xFF), TCHAR(C >> 24), 0}; bSaid = SayType(M.Ref, Code); }
				UE_LOG(LogDovahWorld, Display, TEXT("AI %s: Say %08X %s"), *M.Name, Topics[Ix].Value, bSaid ? TEXT("said") : TEXT("no line passes"));
			}
			break;
		}
		M.Goal = FMind::FGoal();                                                     // nothing to walk to: the next procedure
		return;
	}
	if (B.Proc.Contains(TEXT("IdleMarker")) && B.Proc != TEXT("Sandbox"))
	{
		const FVector3f From = M.Goal.bOk && M.Goal.At != FVector3f::ZeroVector ? M.Goal.At : M.Pos;
		const FProcState* St = States.Find(M.Ref);
		uint32 Best = 0; float Bd = 1024;
		for (uint32 S : SandboxSpots)
		{
			const FRef& X = Game.Refs[S]; const FRecordInfo* Bs = Game.Records.Find(X.Base);
			if (!Bs || Bs->Sig != TEXT("IDLM") || (St && St->Skipped.Contains(S))) continue;
			const FRecordInfo* C = Game.Records.Find(X.Cell);
			if (M.Cell ? X.Cell != M.Cell : !(C && C->World)) continue;
			if (Posers.ContainsByPredicate([&](const TSharedPtr<FPoser>& O) { return O->Mind && O->Mind.Get() != &M && O->Mind->Spot == S; })) continue;
			const float D = FVector3f::Dist(FVector3f(X.Pos[0], X.Pos[1], X.Pos[2]), From);
			if (D < Bd || (D == Bd && S < Best)) { Bd = D; Best = S; }
		}
		if (!Best) return;                                                           // none free: the procedure's own place (if any)
		const FRef& X = Game.Refs[Best];
		M.Goal = {M.Cell, FVector3f(X.Pos[0], X.Pos[1], X.Pos[2]), 0, true, Best}; M.Goal.What = TEXT("an idle marker");
		M.Spot = Best;                                                              // on arrival SpotIdle plays its idles (the arrival branch sets bAtSpot)
	}
}

// ---- Every Think tick, before SpotIdle (DovahActors.cpp). Repick clock; Follow gait and spacing; package idle list; DialogueActivate
// head turn; FURN NAM1 spell while seated; a meal starting cuts a sandbox activity short; an unreachable claimed idle marker.
void ADovahWorld::ProcTick(FPoser& P, float Dt)
{
	if (!P.Mind || !P.Ref || P.bDead) return;
	FMind& M = *P.Mind;
	FProcState& S = StateOf(M.Ref);
	RepickClock(M);
	if (M.bHostile || M.bFlee) return;
	ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	auto PlayerAt = [&]() { const FVector L = (Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())) / GameXform::CM; return FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell); };

	// Follow (OpenSky package-schedules.md): sprints when more than fFollowStartSprintDistance (300) behind or while the player sprints,
	// sneaks while the player sneaks; a running follower slows on its last leg down to fFollowRunMinSlowdownMultiplier (0.75) of its
	// run; followers of one leader stop fFollowSpaceBetweenFollowers (192) apart (ours: 192 x its place in the queue from the leader).
	// Run = the race's RNMV movement type (else NPC_Default_MT) SPED 5 Forward Run, as StartStep. Knob DK_FOLLOW_GAIT=0: off.
	static const bool bFollow = Knob(TEXT("DK_FOLLOW_GAIT"), 1) != 0;
	if (bFollow && M.Proc == TEXT("Follow") && M.Goal.Ref)
	{
		const bool bLeadPlayer = M.Goal.Ref == PlayerRef && Pc && PlayerIn == M.Cell;
		FVector3f Lead = M.Goal.At;
		if (bLeadPlayer) Lead = PlayerAt();
		else if (FPoser* L = PoserOf(M.Goal.Ref); L && L->Mind) Lead = L->Mind->Pos;
		if (M.Speed != S.FollowSet) S.FollowBase = M.Speed;                          // StartStep set a fresh speed
		const float D = FVector2f::Distance(FVector2f(M.Pos), FVector2f(Lead)), Sprint = Gf(TEXT("fFollowStartSprintDistance"), 300), Gap = Gf(TEXT("fFollowSpaceBetweenFollowers"), 192);
		int32 Ahead = 0; for (const TSharedPtr<FPoser>& O : Posers) if (O->Mind && O->Mind.Get() != &M && O->Mind->Proc == TEXT("Follow") && O->Mind->Goal.Ref == M.Goal.Ref && FVector2f::Distance(FVector2f(O->Mind->Pos), FVector2f(Lead)) < D) ++Ahead;
		const float Stop = Gap * (1 + Ahead);
		if (M.Route.Num() && D <= Stop) M.Route.Reset();                             // close enough: stands (the 5 s re-look walks it again)
		if (D > Sprint || (bLeadPlayer && Pc->bSprint)) S.bRunning = true; else if (!M.Route.Num()) S.bRunning = false;
		static TMap<uint32, float> RunOf;                                            // race -> run speed
		if (!RunOf.Contains(M.Race))
		{
			FActorRec Race, Mv; if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Race);
			uint32 Mt = 0; if (const uint32* X = Race.Moves.Find(TEXT("RNMV"))) Mt = *X;
			else for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("MOVT") && It.Value.Edid == TEXT("NPC_Default_MT")) { Mt = It.Key; break; }
			if (const FRecordInfo* R = Game.Records.Find(Mt)) GameFiles::ActorRec(*R, Mv);
			RunOf.Add(M.Race, Mv.Speeds.Num() >= 9 ? Mv.Speeds[5] : 0.f);
		}
		const float Run = FMath::Max(RunOf[M.Race], S.FollowBase);
		M.Speed = S.bRunning ? Run * FMath::Lerp(Gf(TEXT("fFollowRunMinSlowdownMultiplier"), 0.75f), 1.f, FMath::Clamp((D - Stop) / Sprint, 0.f, 1.f)) : S.FollowBase;
		S.FollowSet = M.Speed;
		const bool bSneak = bLeadPlayer && Pc->bSneak;
		if (P.Beh && S.bRunning != S.bSprintSent && P.Beh->Event(P.Run, S.bRunning ? TEXT("SprintStart") : TEXT("SprintStop")) > 0) S.bSprintSent = S.bRunning;
		if (P.Beh && bSneak != S.bSneakSent && P.Beh->Event(P.Run, bSneak ? TEXT("SneakStart") : TEXT("SneakStop")) > 0) S.bSneakSent = bSneak;
	}

	// Package idles (OpenSky idle-runtime.md "Package idles"): PACK IDLF flags (0x01 in order, 0x04 once), IDLT timer s, IDLA idles
	// (file FormIDs; header part before PKCU; layout as IDLM, unproven for PACK) while standing with no marker. Knob DK_PACK_IDLES=0: off.
	static const bool bIdles = Knob(TEXT("DK_PACK_IDLES"), 1) != 0;
	if (bIdles && !M.bAtSpot && !M.Route.Num() && !M.Sitting && M.Pack && !ScenePacks.Contains(M.Ref))
	{
		static TMap<uint32, FIdleMarker> PackIdles;
		if (!PackIdles.Contains(M.Pack))
		{
			FIdleMarker& Im = PackIdles.Add(M.Pack); bool bHead = true;
			if (const FRecordInfo* R = Game.Records.Find(M.Pack)) GameFiles::ForSub(R->Raw, [&](const FString& Sg, const uint8* D, int32 L)
			{
				if (Sg == TEXT("PKCU")) bHead = false;
				if (!bHead) return;
				if (Sg == TEXT("IDLF") && L >= 1) Im.Flags = D[0];
				else if (Sg == TEXT("IDLT") && L >= 4) FMemory::Memcpy(&Im.Timer, D, 4);
				else if (Sg == TEXT("IDLA")) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 V; FMemory::Memcpy(&V, D + o, 4); if (const uint32 G = Game.Global(R->Plugin, V)) Im.Idles.Add(G); }
			});
		}
		const FIdleMarker& Im = PackIdles[M.Pack];
		if (S.IdlePack != M.Pack) { S.IdlePack = M.Pack; S.IdleWait = 0; M.IdleLast = -1; M.IdlesDone.Reset(); }
		if (Im.Idles.Num() && (S.IdleWait -= Dt) <= 0)
		{
			S.IdleWait = FMath::Max(Im.Timer, 1.f);                                   // ponytail: the clip's own length not read here (marker idles use it)
			if (const uint32 Id = PickIdle(Im.Idles, Im.Flags, M)) { FPapVal Ret; float W = 0; QuestNative(TEXT("actor.playidle"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{Id, -1})}, Ret, W); }
		}
	}
	else if (M.Route.Num()) S.IdlePack = 0;                                         // walked off: the list starts over

	// DialogueActivate (OpenSky package-schedules.md): at its target, the head turns to it for 3 s, then the next procedure.
	static const bool bMore = Knob(TEXT("DK_PROC_MORE"), 1) != 0;
	if (bMore && M.Proc == TEXT("DialogueActivate") && M.Goal.Ref && !M.Route.Num())
	{
		if (S.LookLeft < 0) { S.LookLeft = 3; P.LookAt = M.Goal.Ref; P.LookFor = 3; }
		else if ((S.LookLeft -= Dt) <= 0) { S.LookLeft = -1; ++M.Step; if (M.Step >= M.Steps.Num()) M.Repick = 0; StartStep(M); }
	}
	else S.LookLeft = -1;

	// A claimed idle marker it cannot reach: skipped for this actor, the next one tried (Plan left no route).
	if (bMore && M.Spot && !M.bAtSpot && !M.Route.Num() && M.Proc.Contains(TEXT("IdleMarker")) && M.Proc != TEXT("Sandbox") && !S.Skipped.Contains(M.Spot)
		&& FVector2f::Distance(FVector2f(M.Pos), FVector2f(M.Goal.At)) > 48)
	{ S.Skipped.Add(M.Spot); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: idle marker %08X not reachable, skipped"), *M.Name, M.Spot); StartStep(M); }

	// A meal that comes due cuts a sandbox activity short (OpenSky sandbox.md). Knob DK_SANDBOX_MEALS=0: off.
	static const bool bMeals = Knob(TEXT("DK_SANDBOX_MEALS"), 1) != 0;
	if (bMeals && M.bWander && M.Pause > 0 && !S.bEating && MealNow(M)) M.Pause = 0;

	// FURN NAM1 associated spell (OpenSky furniture.md): added while seated, removed when it gets up (file FormID; no vanilla FURN has
	// one). Knob DK_FURN_SPELL=0: off.
	static const bool bSpell = Knob(TEXT("DK_FURN_SPELL"), 1) != 0;
	if (bSpell && Quests)
	{
		uint32 Want = 0;
		if (M.Sitting == 3 && M.Spot) if (const FRecordInfo* B = Game.Records.Find(Game.Refs[M.Spot].Base); B && B->Sig == TEXT("FURN"))
			GameFiles::ForSub(B->Raw, [&](const FString& Sg, const uint8* D, int32 L) { if (Sg == TEXT("NAM1") && L >= 4) { uint32 V; FMemory::Memcpy(&V, D, 4); Want = Game.Global(B->Plugin, V); } });
		if (Want != S.SeatSpell)
		{
			FPapVal Ret; float W = 0;
			if (S.SeatSpell) QuestNative(TEXT("actor.removespell"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{S.SeatSpell, -1})}, Ret, W);
			if (Want) QuestNative(TEXT("actor.addspell"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{Want, -1})}, Ret, W);
			S.SeatSpell = Want;
		}
	}
}

// FURN MNAM 0x02000000: the player cannot activate it (OpenSky furniture.md; bit unproven). DovahPlayer's use key asks this.
bool ADovahWorld::PlayerCanUseFurn(const FRecordInfo& B)
{
	static const bool bOn = Knob(TEXT("DK_FURN_RULES"), 1) != 0;
	if (!bOn || B.Sig != TEXT("FURN")) return true;
	FFurniture Fu; GameFiles::Furniture(B, Fu, &Game);
	return Fu.Seats == ~0u || !(Fu.Seats & 0x02000000);
}
