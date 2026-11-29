// DovahTown.cpp: town life: detection of the player, crime, witnesses, guards, hostility, follower commands, NPC social events (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"
#include "UObject/UObjectIterator.h"

// ---- Detection of the player by one observer (OpenSky detection.md, UESP Skyrim:Sneak "Remaining Undetected", CK wiki
// Category:Detection). Feeds GetDetected / GetLineOfSight; the fight keeps its own sight ray (Think).
static uint32 OwnerOf(const FGameData& G, const FQuestRun* Q, uint32 Ref, uint32 CellRec, int32& Rank);   // below (the trespass check uses them)
static bool PlayerMayUse(const FGameData& G, const FQuestRun* Q, uint32 Owner, int32 Rank);
void ADovahWorld::DetectPlayer(FPoser& P, float Dt)
{
	FMind& M = *P.Mind;
	ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	if (!Pc || !P.Lead) return;
	auto G = [&](const TCHAR* N, float Def) { const float* V = Gmsts.Find(N); return V ? *V : Def; };   // a plugin's GMST, else the game's value (OpenSky detection-constants.md table)
	const bool bOut = M.Cell == 0;
	const FVector Ob = P.Lead->GetComponentLocation(), Tg = Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());   // feet to feet
	const float Dist = FVector::Dist(Ob, Tg) / GameXform::CM;
	const float Range = G(TEXT("fSneakMaxDistance"), 2500) * (bOut ? G(TEXT("fSneakExteriorDistanceMult"), 2.1f) : 1.f) * (P.Fly.Phase > 0 ? G(TEXT("fSneakFlyingDistanceMult"), 3) : 1.f);   // a flying observer (FlyTick) hears / sees farther
	static const bool bMore = Knob(TEXT("DK_DETECT_MORE"), 1) != 0;                 // knob DK_DETECT_MORE=0: no armour weight, muffle, blindness, invisibility, sneak training
	auto AvOf = [&](uint32 Ref, const TCHAR* Name) { FPapVal Ret; float W = 0; return bMore && Quests && QuestNative(TEXT("actor.getactorvalue"), FPapObj{Ref, -1}, {FPapVal::Of(FString(Name))}, Ret, W) ? Ret.AsFloat() : 0.f; };   // by name (the natives' AVIF name table): no index typed
	float V = G(TEXT("fSneakBaseValue"), -15);                                      // past the range: the base value alone, nothing perceived
	M.bLos = false;
	if (Dist < Range)
	{
		FHitResult H; FCollisionQueryParams Q; Q.AddIgnoredActor(Pc);
		M.bLos = !GetWorld()->LineTraceSingleByChannel(H, Ob + FVector(0, 0, 120 * GameXform::CM), Pc->GetPawnViewLocation(), ECC_WorldStatic, Q);   // eye to eye, fixed collision (actors do not block)
		const FVector Ahead = P.Lead->GetComponentRotation().RotateVector(FVector(0, -1, 0));
		const bool bCone = FVector::DotProduct((Tg - Ob).GetSafeNormal2D(), Ahead.GetSafeNormal2D()) >= FMath::Cos(FMath::DegreesToRadians(90.f));   // view cone half angle 90, flat (OpenSky's own)
		const bool bSleep = M.Proc == TEXT("Sleep");
		const float SkMin = G(TEXT("fSneakPerceptionSkillMin"), 0), SkMax = G(TEXT("fSneakPerceptionSkillMax"), 100), SkMult = G(TEXT("fSneakSkillMult"), 0.5f);
		FActorRec N; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, N);
		const float Noticer = FMath::Clamp(N.Skills.IsValidIndex(9) ? float(N.Skills[9]) : 15.f, SkMin, SkMax) * SkMult   // its Sneak (DNAM order 9; 15 = UESP Skyrim:Skills start; ponytail: skill offsets not added)
			* (1 + (M.Detect >= SuspiciousLevel && M.Detect < DetectedLevel ? G(TEXT("fSneakAlertMod"), 0) : 0) + (bSleep ? G(TEXT("fSneakSleepBonus"), 0) : 0));   // fSneakCombatMod: no actor fights another yet
		// The player's perks at the detection entry points (OpenSky perk-entry-points.md; numbers unproven: 47 Mod Detection Light,
		// 48 Mod Detection Movement, 57 Mod Detection Sneak Skill, 55 Mod Spell Casting Sound, tabs {player, observer}). Knob DK_DETECT_PERKS=0.
		static const bool bPerks = Knob(TEXT("DK_DETECT_PERKS"), 1) != 0; const uint32 PSub[2] = {PlayerRef, M.Ref};
		auto Perk = [&](int32 E, float X) { return bPerks && Quests ? PapNatives::PerkValue(*Quests, PlayerRef, E, X, PSub) : X; };
		const float Sneaker = G(TEXT("fPlayerDetectionSneakBase"), 10) + G(TEXT("fPlayerDetectionSneakMult"), 0.4f) * Perk(57, FMath::Clamp(SkillLv[9], SkMin, SkMax));
		const bool bMoving = Pc->GetVelocity().Size2D() > 1.f, bRun = bMoving && (Pc->bSprint || Pc->bAlwaysRun != Pc->bRunHeld);
		const float Gait = !bMoving ? 0.f : Pc->bSprint ? 3.f : Pc->bSneak ? 0.75f : bRun ? G(TEXT("fSneakRunningMult"), 2) : 1.f;   // sprint 3, sneak 0.75: OpenSky's own
		float Worn = 0; if (bMore) for (uint32 B : PlayerWornNow) if (const FRecordInfo* Rb = Game.Records.Find(B); Rb && Rb->Sig == TEXT("ARMO")) { FItem X; if (GameFiles::Item(*Rb, X)) Worn += X.Weight; }
		const float Muffle = FMath::Clamp(AvOf(PlayerRef, TEXT("Movement Noise Mult")), 0.f, 1.f);
		// The action sound (OpenSky detection.md "ActionSound"): while the player swings (AttackPhase 1) the weapon's WEAP VNAM
		// level (u32 0 Loud, 1 Normal, 2 Silent, 3 Very Loud: xEdit sound level enum order, unproven) -> 50 / 25 / iSoundLevelSilent 10 / 100
		// (OpenSky's levels); while a hand casts: normal 25 (ponytail: the MGEF casting sound level is not read). x fSneakActionMult 2.
		// Knob DK_ACTION_SOUND=0: none.
		static const bool bAct = Knob(TEXT("DK_ACTION_SOUND"), 1) != 0;
		float Act = 0;
		if (bAct && AttackPhase == 1)
		{
			uint32 Lv = 1; if (const FRecordInfo* Wr = Game.Records.Find(WeaponBase); Wr && Wr->Sig == TEXT("WEAP")) GameFiles::ForSub(Wr->Raw, [&](const FString& S, const uint8* Pp, int32 N) { if (S == TEXT("VNAM") && N >= 4) FMemory::Memcpy(&Lv, Pp, 4); });
			Act = Lv == 0 ? 50.f : Lv == 2 ? G(TEXT("iSoundLevelSilent"), 10) : Lv == 3 ? 100.f : 25.f;
		}
		else if (bAct && (Hands[0].bCasting || Hands[1].bCasting)) Act = FMath::Max(0.f, Perk(55, 25.f));   // Quiet Casting style perks
		const float Sound = G(TEXT("fSneakSoundsMult"), 1) * (FMath::Max(0.f, Perk(48, (12.f + 0.5f * Worn * (1 - Muffle)) * Gait)) + Act * G(TEXT("fSneakActionMult"), 2)) * (M.bLos ? 1.f : G(TEXT("fSneakSoundLosMult"), 0.3f));   // (12 + 0.5 x worn ARMO weight x (1 - muffle)) x gait (OpenSky detection.md: equippedWeightBase / Mult, UESP Muffle) + the action sound
		// The light level at the middle of the player's body (OpenSky detection.md "Light level"): ambient + directional
		// (interior XCLL; outdoors the weather's sunlight) + the 8 nearest point lights as our lights shade (colour x fade x (1 - (d/r)^2),
		// DovahWorldBuild), Rec. 709 luminance x 100 (full light luminance 1: OpenSky's own). Sampled 4 times a second (one target: the
		// player). ponytail: no shadow test (as OpenSky); outdoors no ambient colour (not kept). Knob DK_LIGHT_LEVEL=0: fixed 100, as before.
		static const bool bSample = Knob(TEXT("DK_LIGHT_LEVEL"), 1) != 0; static double LitAt = -1; static float LitLevel = 100;
		if (bSample && GetWorld()->GetTimeSeconds() - LitAt >= 0.25)
		{
			LitAt = GetWorld()->GetTimeSeconds();
			const FVector Mid = Pc->GetActorLocation();                             // capsule centre
			FLinearColor Sum = FLinearColor::Black;
			if (const FInterior* In = PlayerIn ? Interiors.Find(PlayerIn) : nullptr) Sum += In->Light.Ambient.ReinterpretAsLinear() + In->Light.Directional.ReinterpretAsLinear();
			else Sum += SunColor;
			TArray<TPair<float, FLinearColor>> Near;
			for (TObjectIterator<UPointLightComponent> It; It; ++It)
				if (UPointLightComponent* Lc = *It; Lc->GetWorld() == GetWorld() && Lc->IsRegistered() && Lc->IsVisible() && Lc->AttenuationRadius > 0)
					if (const float D = FVector::Dist(Lc->GetComponentLocation(), Mid); D < Lc->AttenuationRadius)
						Near.Add({D, Lc->LightColor.ReinterpretAsLinear() * (Lc->Intensity / LightScale) * (1.f - FMath::Square(D / Lc->AttenuationRadius))});
			Near.Sort([](const TPair<float, FLinearColor>& A, const TPair<float, FLinearColor>& B) { return A.Key < B.Key; });
			for (int32 i = 0; i < FMath::Min(8, Near.Num()); ++i) Sum += Near[i].Value;
			LitLevel = (0.2126f * Sum.R + 0.7152f * Sum.G + 0.0722f * Sum.B) * 100.f;
		}
		const float Light = FMath::Max(0.f, Perk(47, FMath::Min((bSample ? LitLevel : 100.f) + (bOut ? 0.f : G(TEXT("iLightLevelInteriorMod"), 25)), G(TEXT("iLightLevelMax"), 300))));   // CK wiki GetLightLevel: about 100 for a lit day outdoors
		const float Visual = !M.bLos || !bCone || bSleep ? 0.f : (G(TEXT("fDetectionSneakLightMod"), 15) + Light) * G(TEXT("fSneakLightMult"), 0.33f) * (bOut ? G(TEXT("fSneakLightExteriorMult"), 0.5f) : 1.f)
			* (1 + (bMoving ? G(TEXT("fSneakLightMoveMult"), 0.01f) : 0) + (bRun ? G(TEXT("fSneakLightRunMult"), 0.2f) : 0)) * (Pc->bSneak ? 0.5f : 1.f)   // crouched 0.5: OpenSky's own
			* (100 - FMath::TruncToFloat(AvOf(M.Ref, TEXT("Blindness")))) / 100 * (AvOf(PlayerRef, TEXT("Invisibility")) > 0 ? G(TEXT("fSneakStealthBoyMult"), 0) : 1.f);   // the observer's Blindness, the player's Invisibility (OpenSky detection.md)
		V += (Sound + Visual + Noticer) * FMath::Square((Range - Dist) / Range) + (Noticer - Sneaker) + (bSleep ? G(TEXT("fSneakSleepMod"), 0) : 0);   // attenuation exponent 2 (OpenSky's own)
		V = FMath::Max(V, G(TEXT("fPlayerDetectActorValue"), -30));
	}
	if (bMore && Pc->bSneak && Dist < 960 && M.Detect < DetectedLevel && !Posers.ContainsByPredicate([](const TSharedPtr<FPoser>& O) { return O->Mind && !O->bDead && O->Mind->Detect >= DetectedLevel; }))   // sneak training: crouched, tracked within 960, nobody detects (OpenSky detection.md, UESP Skyrim:Leveling)
	{ static double Last = 0; const double Now = GetWorld()->GetTimeSeconds(); const float Gap = FMath::Clamp(float(Now - Last), 0.f, 0.5f); Last = Now; UseSkill(15, G(TEXT("fSkillUsageSneakPerSecond"), 0.625f) * Gap); }   // the time since the last grant, so many observers do not multiply it (Sneak = actor value 15)
	// The player's stealth point pool (OpenSky detection.md "Stealth points"; CK wiki Stealth Points), worked on by aggressive
	// (hostile) observers only: a positive value drains value x fCombatStealthPointDrainMult (3) per s; a value at or over
	// iCombatStealthPointDetectionThreshold (25; sneaking iCombatStealthPointSneakDetectionThreshold 70) empties it at once; empty =
	// detected. No positive value for fCombatStealthPointRegenAlertWaitTime (10 s): it refills at fCombatStealthPointRegenMin (5) +
	// fCombatStealthPointRegenMult (0.2) per point below zero per s, up to fCombatStealthPointMax (100), and the observers lose the player
	// (PlayerHidden: the fight's sight ray reads it, Think); until full, any positive value detects at once. ponytail: every aggressive
	// observer drains (not only the highest); no attacked / detection-event waits. Knob DK_STEALTH_POINTS=0: no pool.
	static const bool bPool = Knob(TEXT("DK_STEALTH_POINTS"), 1) != 0;
	if (bPool && M.bHostile)
	{
		static float Pool = -1; static double LastPos = -1e9, LastRegen = -1; static bool bSeen = false;
		const double Now = GetWorld()->GetTimeSeconds(); const float Max = G(TEXT("fCombatStealthPointMax"), 100);
		if (Pool < 0) Pool = Max;
		const float Thr = Pc->bSneak ? G(TEXT("iCombatStealthPointSneakDetectionThreshold"), 70) : G(TEXT("iCombatStealthPointDetectionThreshold"), 25);
		if (V > 0)
		{
			LastPos = Now;
			if (V >= Thr || (PlayerHidden && Pool < Max)) Pool = 0;
			else Pool = FMath::Max(0.f, Pool - V * G(TEXT("fCombatStealthPointDrainMult"), 3) * Dt);
			if (Pool <= 0 && !bSeen) { bSeen = true; PlayerHidden = false; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: stealth points gone: the player is found (value %.1f)"), *M.Name, V); }
		}
		else if (Now - LastPos >= G(TEXT("fCombatStealthPointRegenAlertWaitTime"), 10) && Pool < Max)
		{
			if (bSeen) { bSeen = false; PlayerHidden = true; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: the stealth points refill: the player is lost"), *M.Name); }
			const float Step = LastRegen < 0 ? 0.f : float(FMath::Clamp(Now - LastRegen, 0.0, 0.5));   // real time since the last refill, so several observers do not multiply it
			Pool = FMath::Min(Max, Pool + (G(TEXT("fCombatStealthPointRegenMin"), 5) + G(TEXT("fCombatStealthPointRegenMult"), 0.2f) * FMath::Max(0.f, -V)) * Step);
		}
		LastRegen = Now;
	}
	static bool bSneakWas = false; static uint32 SneakSpell = 0;                   // perk entry 69 Apply Sneaking Spell (number unproven): its first passing Select Spell is added while crouched, removed on standing (ponytail: a spell the player also had otherwise goes too)
	if (Quests && Knob(TEXT("DK_DETECT_PERKS"), 1) != 0 && Pc->bSneak != bSneakWas)
	{
		bSneakWas = Pc->bSneak; FPapVal Ret; float W = 0; const uint32 Self1[1] = {PlayerRef};
		if (SneakSpell) { QuestNative(TEXT("actor.removespell"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{SneakSpell, -1})}, Ret, W); SneakSpell = 0; }
		if (bSneakWas && (SneakSpell = PapNatives::PerkSpell(*Quests, PlayerRef, 69, Self1)) != 0) QuestNative(TEXT("actor.addspell"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{SneakSpell, -1}), FPapVal::Of(false)}, Ret, W);
	}
	const float Was = M.Detect;                                                     // the level: up at value / 25 x 100 per s, down 20 per s (OpenSky's own)
	if (V > 0) { M.Detect = FMath::Min(100.f, M.Detect + FMath::Min(1.f, V / FullDetectionValue) * DetectGain * Dt); const FVector L = Pc->GetActorLocation() / GameXform::CM; M.Search = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell); }
	else if ((M.Detect = FMath::Max(0.f, M.Detect - DetectDecay * Dt)) <= 0) M.Search = FVector3f::ZeroVector;
	auto State = [](float L) { return L >= DetectedLevel ? 2 : L >= SuspiciousLevel ? 1 : 0; };
	static const TCHAR* Names[3] = {TEXT("unaware"), TEXT("suspicious"), TEXT("detected")};
	if (State(Was) != State(M.Detect)) UE_LOG(LogDovahWorld, Display, TEXT("AI %s: the player: %s (value %.1f, %.0f units, sight %d)"), *M.Name, Names[State(M.Detect)], V, Dist, M.bLos);
	// Trespass (OpenSky crime.md; UESP Skyrim:Crime): seen in a private interior, iTrespassWarnings warnings spread over 30 s (at
	// least fWarningTimer apart; the first says the TRES line), then one charge no sooner than fAITrespassWarningTimer after the last.
	// Public Area (CELL DATA 0x20) never; Off Limits (record flag 0x20000) at once (both unproven). Private = owned, not the player's,
	// and come into through a door the player unlocked (ponytail: the game's own "closed hours" rule is not known; knob DK_TRESPASS=0 off).
	static uint32 TCell = 0; static double TStart = -1, TLast = -1e9; static int32 TWarns = 0; static bool bTCharged = false;   // ponytail: one stay at a time, not saved
	static uint32 TWarner = 0;                                                     // the guard that warned last (condition 144 GetTrespassWarningLevel reads its trespass_warns)
	if (PlayerIn != TCell) { TCell = PlayerIn; TStart = -1; TLast = -1e9; TWarns = 0; bTCharged = false; }
	if (TWarner && (TWarns == 0 || bTCharged) && Quests) { Quests->State.FindOrAdd(FPapObj{TWarner, -1}).Add(TEXT("trespass_warns"), FPapVal::Of(0)); TWarner = 0; }   // new cell or charged: back to 0
	if (Quests && PlayerIn && M.Cell == PlayerIn && M.Detect >= DetectedLevel && !bTCharged && Knob(TEXT("DK_TRESPASS"), 1) != 0)
		if (const FRecordInfo* C = Game.Records.Find(PlayerIn))
		{
			FIntPoint Gr; uint32 Fl = 0; float Wa = 0; GameFiles::Cell(*C, Gr, Fl, Wa);
			const bool bOff = (C->Flags & 0x20000) != 0;
			int32 Rk = 0; const uint32 Own = OwnerOf(Game, Quests.Get(), 0, PlayerIn, Rk);
			const bool bPrivate = bOff || (!(Fl & 0x20) && Own && !PlayerMayUse(Game, Quests.Get(), Own, Rk) && Doorways.ContainsByPredicate([&](const FDoorway& D) { return D.ToSpace == PlayerIn && Unlocked.Contains(D.Ref); }));
			const double Now = GetWorld()->GetRealTimeSeconds();
			const int32 Warns = FMath::Max(1, FMath::RoundToInt(G(TEXT("iTrespassWarnings"), 2)));
			if (bPrivate && TStart < 0) TStart = Now;
			if (!bPrivate || (Fl & 0x20)) {}
			else if (bOff || (TWarns >= Warns && Now - TStart >= 30 && Now - TLast >= G(TEXT("fAITrespassWarningTimer"), 5)))
			{ bTCharged = true; UE_LOG(LogDovahWorld, Display, TEXT("crime: trespass in %s (seen by %s)"), *C->Edid, *M.Name); PlayerCrime(CrimeTrespass, 0, PlayerIn, 0); }
			else if (TWarns < Warns && Now - TStart >= TWarns * 30.0 / Warns && Now - TLast >= G(TEXT("fWarningTimer"), 5))
			{ if (!TWarns) SayType(M.Ref, TEXT("TRES")); ++TWarns; TWarner = M.Ref; if (Quests) Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Add(TEXT("trespass_warns"), FPapVal::Of(TWarns)); TLast = Now; Notice(TEXT("Trespassing: leave this place.")); UE_LOG(LogDovahWorld, Display, TEXT("crime: %s warns the player off %s (%d of %d)"), *M.Name, *C->Edid, TWarns, Warns); }   // our own words (OpenSky gives its own too)
		}
}

// ---- Crime, guards, hostility, follower commands, NPC social events (OpenSky crime.md, guard-response.md, hostility.md,
// follower-commands.md, random-conversations.md). A bounty lives in its crime faction's script state (crime_gold,
// crime_gold_violent: the keys Faction.GetCrimeGold / ModCrimeGold use, DovahNatives.cpp).

static uint32 Rd32(const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; }
static FPapVal StateVal(const FQuestRun* Q, uint32 Form, const TCHAR* K) { const TMap<FString, FPapVal>* S = StateOf(Q, Form); const FPapVal* V = S ? S->Find(K) : nullptr; return V ? *V : FPapVal(); }
static int32 Bounty(const FQuestRun* Q, uint32 Fac, bool bViolent) { return StateVal(Q, Fac, bViolent ? TEXT("crime_gold_violent") : TEXT("crime_gold")).AsInt(); }
static float Gmst(const TMap<FString, float>& Gm, const TCHAR* N, float Def) { const float* V = Gm.Find(N); return V ? *V : Def; }   // a plugin's GMST, else the CK wiki value (OpenSky's tables)

static TArray<TPair<uint32, int32>> FactionsOf(const FGameData& G, const FQuestRun* Q, uint32 Ref, uint32 Base)   // memberships: the scripts' copy once made (AddToFaction; rank -1 = removed), else the base's SNAM (ponytail: templates not followed)
{
	TArray<TPair<uint32, int32>> Out;
	if (const TMap<uint32, int32>* M = Q ? Q->Factions.Find(Ref) : nullptr) { for (const TPair<uint32, int32>& F : *M) if (F.Value >= 0) Out.Add(F); return Out; }
	FActorRec N; if (const FRecordInfo* R = G.Records.Find(Base)) GameFiles::ActorRec(*R, N);
	for (const TPair<uint32, int8>& F : N.Factions) Out.Add({F.Key, int32(F.Value)});
	return Out;
}
static bool InFaction(const TArray<TPair<uint32, int32>>& Fs, uint32 Fac, int32 Rank = MIN_int32) { return Fs.ContainsByPredicate([&](const TPair<uint32, int32>& F) { return F.Key == Fac && F.Value >= Rank; }); }

// Who owns a ref (OpenSky crime.md "Ownership"), first match: a script's owner on it (SetActorOwner / SetFactionOwner), its own
// XOWN, its cell's XOWN, nobody. Rank: XRNK (a faction owner; none = 0). The owner is an NPC_ or a FACT (load order).
static uint32 OwnerOf(const FGameData& G, const FQuestRun* Q, uint32 Ref, uint32 CellRec, int32& Rank)
{
	Rank = 0;
	const FPapVal S = StateVal(Q, Ref, TEXT("owner")); if (S.T == FPapVal::Obj) return S.O.Form;
	if (const FRef* X = G.Refs.Find(Ref); X && X->Owner) { Rank = X->OwnerRank; return X->Owner; }
	uint32 O = 0;
	if (const FRecordInfo* C = G.Records.Find(CellRec)) GameFiles::ForSub(C->Raw, [&](const FString& Su, const uint8* P, int32 L) { if (Su == TEXT("XOWN") && L >= 4) O = G.Global(C->Plugin, Rd32(P)); else if (Su == TEXT("XRNK") && L >= 4) Rank = int32(Rd32(P)); });   // CELL XOWN: file-relative (GameFiles IdsAt does not list it)
	return O;
}
static bool PlayerMayUse(const FGameData& G, const FQuestRun* Q, uint32 Owner, int32 Rank)   // false only for "forbidden": a faction owner wants a member at XRNK or above; an actor owner names an NPC_ base (the player's: 7)
{
	if (!Owner) return true;
	const FRecordInfo* R = G.Records.Find(Owner);
	if (R && R->Sig == TEXT("FACT")) return InFaction(FactionsOf(G, Q, PlayerRef, 7u), Owner, Rank);
	return Owner == 7u;                                                              // a link to nothing is still an owner: a missing plugin never makes a shop free (OpenSky crime.md)
}

// The crime faction answering for a cell (OpenSky crime.md): its location (CELL XLCN, else its world's), then up LCTN PNAM to
// the first FNAM (xEdit names it "Unreported Crime Faction"). None: nobody's (roads, dungeons); a broken FNAM link stops the walk.
static uint32 CrimeFactionAt(const FGameData& G, uint32 CellRec)
{
	uint32 Loc = 0;
	if (const FRecordInfo* C = G.Records.Find(CellRec))
	{
		GameFiles::ForSub(C->Raw, [&](const FString& Su, const uint8* P, int32 L) { if (Su == TEXT("XLCN") && L >= 4) Loc = Rd32(P); });   // load order (IdsAt)
		if (const FRecordInfo* W = !Loc && C->World ? G.Records.Find(C->World) : nullptr) GameFiles::ForSub(W->Raw, [&](const FString& Su, const uint8* P, int32 L) { if (Su == TEXT("XLCN") && L >= 4) Loc = G.Global(W->Plugin, Rd32(P)); });   // WRLD XLCN: file-relative
	}
	TSet<uint32> Seen;
	while (Loc && !Seen.Contains(Loc))
	{
		Seen.Add(Loc); const FRecordInfo* Lr = G.Records.Find(Loc); if (!Lr) return 0;
		uint32 Fac = 0, Up = 0; bool bFnam = false;
		GameFiles::ForSub(Lr->Raw, [&](const FString& Su, const uint8* P, int32 L) { if (Su == TEXT("FNAM") && L >= 4) { bFnam = true; Fac = G.Global(Lr->Plugin, Rd32(P)); } else if (Su == TEXT("PNAM") && L >= 4) Up = Rd32(P); });   // FNAM file-relative, PNAM load order (IdsAt)
		if (bFnam) return G.Records.Contains(Fac) ? Fac : 0;
		Loc = Up;
	}
	return 0;
}
static uint32 DefaultObject(const FGameData& G, const char* Use)   // DOBJ DNAM: (4-letter use, FormID) pairs (proven: xEdit DOBJ DNAM, read as DovahFx.cpp does)
{
	static TMap<uint32, uint32> By; static const FGameData* For = nullptr;
	if (For != &G)
	{
		For = &G; By.Reset();
		for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Sig == TEXT("DOBJ"))
			GameFiles::ForSub(It.Value.Raw, [&](const FString& Su, const uint8* P, int32 L) { if (Su == TEXT("DNAM")) for (int32 o = 0; o + 8 <= L; o += 8) By.Add(Rd32(P + o), G.Global(It.Value.Plugin, Rd32(P + o + 4))); });
	}
	return By.FindRef(Rd32(reinterpret_cast<const uint8*>(Use)));
}
static uint32 GuardsFor(const FGameData& G, const FQuestRun* Q, uint32 Ref, uint32 Npc)   // the crime faction this actor guards (OpenSky guard-response.md): in the GFAC faction (proven: xEdit DOBJ GFAC "Guard Faction"), reporting to its CRIF (a script's SetCrimeFaction wins); 0 = no guard
{
	const uint32 Gf = DefaultObject(G, "GFAC");
	if (!Gf || !InFaction(FactionsOf(G, Q, Ref, Npc), Gf)) return 0;
	const FPapVal S = StateVal(Q, Ref, TEXT("crime_faction")); if (S.T == FPapVal::Obj) return S.O.Form;
	FActorRec N; if (const FRecordInfo* R = G.Records.Find(Npc)) GameFiles::ActorRec(*R, N);
	return N.CrimeFaction;
}
// A guard of Fac at the player's bounty (OpenSky guard-response.md): 2 fights (its faction has no Arrest: any bounty; Attack On
// Sight: the violent half over iAttackOnSightViolent, the rest over iAttackOnSightNonViolent unless that is 0 = no line),
// resisting arrest (GuardTick: the guard's dialogue closed with the bounty owed), 1 confronts, 0 nothing owed.
static int32 GuardAnswer(const FGameData& G, const FQuestRun* Q, const TMap<FString, float>& Gm, uint32 Fac)
{
	const int32 Nv = Bounty(Q, Fac, false), V = Bounty(Q, Fac, true);
	if (Nv + V <= 0) return 0;
	FFaction F; const FRecordInfo* R = G.Records.Find(Fac); if (!R || !GameFiles::Faction(G, *R, F)) return 0;
	const float Line = Gmst(Gm, TEXT("iAttackOnSightNonViolent"), 0);
	return !F.bArrest || StateVal(Q, Fac, TEXT("resisting_arrest")).Truth() || (F.bAttackOnSight && (V > Gmst(Gm, TEXT("iAttackOnSightViolent"), 2999) || (Line > 0 && Nv > Line))) ? 2 : 1;
}
// The FACT relations between two sets of memberships (OpenSky hostility.md): both directions, the most hostile wins; scripts'
// SetEnemy / SetAlly / SetReaction (FQuestRun::FacRel) over XNAM. 0 neutral 1 enemy 2 ally 3 friend (proven: xEdit wbFactionRelations); none: 0.
static int32 FactionReaction(const FGameData& G, const FQuestRun* Q, const TArray<TPair<uint32, int32>>& A, const TArray<TPair<uint32, int32>>& B)
{
	static const int32 Hate[4] = {2, 3, 0, 1};                                       // enemy > neutral > friend > ally
	TMap<uint32, FFaction> Read; int32 Best = -1;
	auto See = [&](uint32 X, uint32 Y)
	{
		int32 R = -1;
		if (const int32* V = Q ? Q->FacRel.Find(uint64(X) << 32 | Y) : nullptr) R = *V;
		else
		{
			if (!Read.Contains(X)) { FFaction F; if (const FRecordInfo* I = G.Records.Find(X)) GameFiles::Faction(G, *I, F); Read.Add(X, MoveTemp(F)); }
			for (const TPair<uint32, uint8>& Re : Read[X].Relations) if (Re.Key == Y) R = Re.Value;
		}
		if (R >= 0 && R < 4 && (Best < 0 || Hate[R] > Hate[Best])) Best = R;
	};
	for (const TPair<uint32, int32>& X : A) for (const TPair<uint32, int32>& Y : B) { See(X.Key, Y.Key); See(Y.Key, X.Key); }
	return FMath::Max(Best, 0);
}

uint32 ADovahWorld::CellRecOf(const FIntPoint& Key) const { for (const FCell& C : Cells) if (C.Key == Key) return C.Rec; return 0; }   // a body's loaded cell -> its CELL record

// Does this actor attack the player on sight (OpenSky hostility.md)? Its regard, the first term that answers: the fight it is in
// (or a script's SetAttackActorOnSight), crime (a guard that fights over the bounty), a relationship rank (only a script's: the
// player has no NPC_ for RELA), the factions, else neutral. Then AIDT Aggression (CK wiki AI Data Tab, xEdit enum): 0 nobody,
// 1 enemies, 2 enemies + neutrals, 3 everybody.
bool ADovahWorld::HostileOnSight(const FMind& M)
{
	if (M.bHostile || StateVal(Quests.Get(), M.Ref, TEXT("attack_on_sight")).Truth()) return true;
	if (const uint32 Fac = GuardsFor(Game, Quests.Get(), M.Ref, M.Npc)) if (GuardAnswer(Game, Quests.Get(), Gmsts, Fac) == 2) return true;
	int32 Re = -1;
	if (const int32* R = Quests ? Quests->Rel.Find(uint64(M.Npc) << 32 | 7u) : nullptr) Re = *R >= 3 ? 2 : *R >= 1 ? 3 : *R >= -2 ? 0 : 1;   // Papyrus rank 4 Lover 3 Ally: ally; 2 Confidant 1 Friend: friend; 0 Acquaintance -1 Rival -2 Foe: neutral; -3 Enemy -4 Archnemesis: enemy (CK wiki Relationship)
	if (Re < 0) Re = FactionReaction(Game, Quests.Get(), FactionsOf(Game, Quests.Get(), M.Ref, M.Npc), FactionsOf(Game, Quests.Get(), PlayerRef, 7u));
	FActorRec N; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, N);
	return N.Aggression == 3 || (N.Aggression == 2 && (Re == 0 || Re == 1)) || (N.Aggression == 1 && Re == 1);
}

// A crime by the player (OpenSky crime.md): counted always; charged to the crime faction of the place when that faction tracks
// crime, does not ignore this one, and someone saw it (an observer whose detection of the player is at "detected"; a pickpocket's
// target). Assault: the first blow on an actor not hostile already (self-defence is legal, UESP Skyrim:Crime); murder: the death of
// an actor the player struck first. The bounty stays open until a witness reaches a guard (GuardTick); all witnesses dead first:
// it comes off again (Die).
void ADovahWorld::PlayerCrime(uint8 Kind, uint32 Victim, uint32 CellRec, int32 Value)
{
	if (!Quests || Kind > CrimeWerewolf || Knob(TEXT("DK_CRIME"), 1) == 0) return;
	static const TCHAR* Names[7] = {TEXT("theft"), TEXT("pickpocket"), TEXT("assault"), TEXT("murder"), TEXT("trespass"), TEXT("escape"), TEXT("werewolf change")};
	auto Ed = [&](uint32 F) { const FRecordInfo* R = Game.Records.Find(F); return R && !R->Edid.IsEmpty() ? R->Edid : FString::Printf(TEXT("%08X"), F); };
	const FPoser* Vp = nullptr; for (const TSharedPtr<FPoser>& X : Posers) if (Victim && X->Ref == Victim) Vp = X.Get();
	if (Kind == CrimeAssault || Kind == CrimeMurder)
	{
		TMap<FString, FPapVal>& Vs = Quests->State.FindOrAdd(FPapObj{Victim, -1});
		const bool bHit = Vs.FindRef(TEXT("assaulted")).Truth();
		if (Kind == CrimeAssault ? bHit || (Vp && Vp->Mind && HostileOnSight(*Vp->Mind)) : !bHit || Vs.FindRef(TEXT("murdered")).Truth()) return;
		Vs.Add(Kind == CrimeAssault ? TEXT("assaulted") : TEXT("murdered"), FPapVal::Of(true));
	}
	TMap<FString, FPapVal>& Ps = Quests->State.FindOrAdd(FPapObj{PlayerRef, -1}); const FString Ck = FString(TEXT("crimes_")) + Names[Kind];
	Ps.Add(Ck, FPapVal::Of(Ps.FindRef(Ck).AsInt() + 1));                            // the crime stats count seen and unseen (OpenSky crime.md; ponytail: Game.QueryStat does not read them yet)
	const uint32 Fac = CrimeFactionAt(Game, CellRec);
	FFaction F; const FRecordInfo* Fr = Game.Records.Find(Fac);
	if (!Fr || !GameFiles::Faction(Game, *Fr, F)) { UE_LOG(LogDovahWorld, Display, TEXT("crime: %s in %s: no crime faction answers here"), Names[Kind], *Ed(CellRec)); return; }
	static const uint32 Ignore[7] = {0x200, 0x2000, 0x100, 0x80, 0x400, 0, 0x10000};   // FACT DATA (proven: xEdit): 0x40 Track Crime; ignore stealing / pickpocket / assault / murder / trespass / werewolf; 0x800 Do Not Report Crimes Against Members; 0x1000 Use Defaults
	const FRef* Vr = Victim ? Game.Refs.Find(Victim) : nullptr;
	if (!(F.Flags & 0x40) || (F.Flags & Ignore[Kind]) || ((F.Flags & 0x800) && Vr && InFaction(FactionsOf(Game, Quests.Get(), Victim, Vr->Base), Fac)))
	{ UE_LOG(LogDovahWorld, Display, TEXT("crime: %s: %s does not charge it (flags 0x%X)"), Names[Kind], *Ed(Fac), F.Flags); return; }
	TArray<uint32> Saw;
	for (const TSharedPtr<FPoser>& X : Posers) if (X->Mind && !X->bDead && X->Ref && X->Mind->Detect >= DetectedLevel) Saw.Add(X->Ref);
	if (Kind == CrimePickpocket && Victim) Saw.AddUnique(Victim);
	const bool bDef = (F.Flags & 0x1000) != 0;
	auto Price = [&](uint16 Own, const TCHAR* Name, float Def) { return bDef ? FMath::RoundToInt(Gmst(Gmsts, Name, Def)) : F.bCrva ? int32(Own) : 0; };   // Use Defaults: the iCrimeGold* settings; no CRVA: nothing (still counted)
	int32 Gold = 0;
	switch (Kind)
	{
	case CrimeSteal: Gold = bDef || F.bCrva ? FMath::FloorToInt(Value * (bDef ? Gmst(Gmsts, TEXT("fCrimeGoldSteal"), 0.5f) : F.StealMult)) : 0; break;   // value x steal multiplier, rounded down (a CRVA too short for it: 1)
	case CrimePickpocket: Gold = Price(F.Pickpocket, TEXT("iCrimeGoldPickpocket"), 25); break;
	case CrimeAssault: Gold = Price(F.Assault, TEXT("iCrimeGoldAttack"), 40); break;
	case CrimeMurder: Gold = Price(F.Murder, TEXT("iCrimeGoldMurder"), 1000); break;
	case CrimeTrespass: Gold = Price(F.Trespass, TEXT("iCrimeGoldTrespass"), 5); break;
	case CrimeEscape: Gold = Price(F.Escape, TEXT("iCrimeGoldEscape"), 100); break;
	default: Gold = Price(F.Werewolf, TEXT("iCrimeGoldWerewolf"), 1000); break;
	}
	if (Kind == CrimeWerewolf && Saw.Num() && Knob(TEXT("DK_WEREWOLF_ONCE"), 1) != 0)   // only the first seen change costs gold, per crime faction (OpenSky crime.md, UESP Skyrim:Crime); knob DK_WEREWOLF_ONCE=0: every one
	{
		TMap<FString, FPapVal>& Ws = Quests->State.FindOrAdd(FPapObj{Fac, -1}); const int32 Seen = Ws.FindRef(TEXT("werewolf_seen")).AsInt();
		Ws.Add(TEXT("werewolf_seen"), FPapVal::Of(Seen + 1)); if (Seen > 0) Gold = 0;
	}
	if (!Saw.Num() || Gold <= 0) { UE_LOG(LogDovahWorld, Display, TEXT("crime: %s against %s: %s, no bounty"), Names[Kind], *Ed(Fac), Saw.Num() ? TEXT("priced 0") : TEXT("nobody saw it")); return; }
	const bool bViolent = Kind == CrimeAssault || Kind == CrimeMurder || Kind == CrimeWerewolf;   // the violent half (OpenSky crime.md puts the change beside murder)
	TMap<FString, FPapVal>& Fs = Quests->State.FindOrAdd(FPapObj{Fac, -1});
	const TCHAR* K = bViolent ? TEXT("crime_gold_violent") : TEXT("crime_gold"); Fs.Add(K, FPapVal::Of(Fs.FindRef(K).AsInt() + Gold));
	const TCHAR* I = bViolent ? TEXT("infamy_violent") : TEXT("infamy"); Fs.Add(I, FPapVal::Of(Fs.FindRef(I).AsInt() + Gold));   // as Faction.ModCrimeGold keeps infamy
	CrimeReports.Add({Fac, Gold, bViolent, Saw});
	if (Knob(TEXT("DK_STORY_PLAY"), 1) != 0)                                         // story events ADCR (crime gold) and ASSU (an assault reported); members as OpenSky story-manager.md reads them (unproven)
	{
		static const int32 Type[7] = {0, 1, 3, 4, 2, 5, 6};                          // ours (theft, pickpocket, assault, murder, trespass, escape, werewolf) -> the event's crime type (0 steal, 1 pickpocket, 2 trespass, 3 assault, 4 murder, 5 escape, 6 werewolf)
		FQuestRun::FStory E; E.Code = TEXT("ADCR"); E.R1 = PlayerRef; E.R2 = Victim; E.F1 = Fac; E.V1 = float(Gold); E.V2 = float(Type[Kind]); Quests->StoryEvent(E);
		if (Kind == CrimeAssault) { FQuestRun::FStory A; A.Code = TEXT("ASSU"); A.R1 = PlayerRef; A.R2 = Victim; A.V1 = 1; Quests->StoryEvent(A); }
	}
	Notice(FString::Printf(TEXT("%d %s %s"), Gold, *GsText(TEXT("sAddCrimeGold"), TEXT("bounty added to")), *NameOf(Fac)));   // gold, words, faction: OpenSky crime.md's order (their reading)
	UE_LOG(LogDovahWorld, Display, TEXT("crime: %s: %d gold bounty added to %s (%d saw it; owed now %d, violent %d)"), Names[Kind], Gold, *Ed(Fac), Saw.Num(), Bounty(Quests.Get(), Fac, false), Bounty(Quests.Get(), Fac, true));
}
bool ADovahWorld::PlayerMayUseRef(uint32 Ref, uint32 CellRec) { int32 Rank = 0; const uint32 Own = OwnerOf(Game, Quests.Get(), Ref, CellRec, Rank); return PlayerMayUse(Game, Quests.Get(), Own, Rank); }   // a bed the player may sleep in (OpenSky sleep-wait.md: the theft rule)
// A friend's allowance (OpenSky crime.md "Friends let the player take cheap things"; UESP Skyrim:Disposition): an item of a
// FACTION owner worth up to iFavorFriendValue 25 / Confidant 50 / Ally 100 / Lover 500 is no theft when an NPC_ of that faction ranks
// the player Friend or higher; the rank it held when it first reached Friend counts (kept on its state, friend_rank); the highest such
// friend wins. Each theft from a faction owner is recorded (theft_<item> on the faction's state); once a friend's allowance covers an
// item, those copies lose the stolen mark (UESP Skyrim:Crime). ponytail: looked at when the player takes something of that faction,
// not when a rank changes; the base's SNAM only (a script's AddToFaction on the ref not read here). Knob DK_FRIEND_ALLOWANCE=0.
static int32 FriendAllowance(const FGameData& G, FQuestRun& Q, const TMap<FString, float>& Gm, uint32 Fac)
{
	static const TCHAR* Names[4] = {TEXT("iFavorFriendValue"), TEXT("iFavorConfidantValue"), TEXT("iFavorAllyValue"), TEXT("iFavorLoverValue")};
	static const float Defs[4] = {25, 50, 100, 500};
	int32 Best = 0;
	for (const TPair<uint64, int32>& It : Q.Rel)
	{
		if (uint32(It.Key) != 7u || It.Value < 1) continue;                            // that NPC_ toward the player (as HostileOnSight reads it)
		const uint32 Npc = uint32(It.Key >> 32);
		if (!InFaction(FactionsOf(G, &Q, 0, Npc), Fac)) continue;
		TMap<FString, FPapVal>& Ns = Q.State.FindOrAdd(FPapObj{Npc, -1});
		int32 First = Ns.FindRef(TEXT("friend_rank")).AsInt();
		if (First < 1) { First = FMath::Clamp(It.Value, 1, 4); Ns.Add(TEXT("friend_rank"), FPapVal::Of(First)); }
		Best = FMath::Max(Best, FMath::RoundToInt(Gmst(Gm, Names[First - 1], Defs[First - 1])));
	}
	return Best;
}
void ADovahWorld::PlayerTakes(uint32 Ref, uint32 CellRec, int32 Value)                // the player takes a placed item (DovahPlayer TakeRef): theft when its owner forbids it; the copy is marked stolen
{
	int32 Rank; const uint32 Own = OwnerOf(Game, Quests.Get(), Ref, CellRec, Rank);
	if (PlayerMayUse(Game, Quests.Get(), Own, Rank)) return;
	const FRef* X = Quests ? Game.Refs.Find(Ref) : nullptr;
	const FRecordInfo* Or = Game.Records.Find(Own);
	if (X && Or && Or->Sig == TEXT("FACT") && Knob(TEXT("DK_FRIEND_ALLOWANCE"), 1) != 0)
	{
		const int32 Allow = FriendAllowance(Game, *Quests, Gmsts, Own);
		TMap<FString, FPapVal>& Fs = Quests->State.FindOrAdd(FPapObj{Own, -1});
		TArray<FString> Forgiven;
		for (const TPair<FString, FPapVal>& It : Fs) if (It.Key.StartsWith(TEXT("theft_")))   // earlier thefts the allowance now covers lose the mark
		{
			const uint32 Item = uint32(FCString::Strtoui64(*It.Key.Mid(6), nullptr, 16)); FItem Iv; const FRecordInfo* Ir = Game.Records.Find(Item);
			if (Allow > 0 && Ir && GameFiles::Item(*Ir, Iv) && int32(Iv.Value) <= Allow) { PapNatives::MarkStolen(*Quests, PlayerRef, Item, -It.Value.AsInt()); Forgiven.Add(It.Key); }
		}
		for (const FString& K : Forgiven) Fs.Remove(K);
		if (Forgiven.Num()) UE_LOG(LogDovahWorld, Display, TEXT("crime: a friend in %s forgives %d earlier thefts"), *Or->Edid, Forgiven.Num());
		if (Allow > 0 && Value <= Allow) { UE_LOG(LogDovahWorld, Display, TEXT("crime: %s's friend lets the player take it (%d <= %d gold)"), *Or->Edid, Value, Allow); return; }
		const FString K = FString::Printf(TEXT("theft_%08X"), X->Base); Fs.Add(K, FPapVal::Of(Fs.FindRef(K).AsInt() + 1));
	}
	if (X && Knob(TEXT("DK_STOLEN_MARK"), 1) != 0) PapNatives::MarkStolen(*Quests, PlayerRef, X->Base, 1);   // the mark follows the copy (OpenSky bounty-ledger.md); knob DK_STOLEN_MARK=0: unmarked
	PlayerCrime(CrimeSteal, 0, CellRec, Value);
}

// A guard's answer to the bounty, and the reporting chain (OpenSky guard-response.md, crime.md). An open report closes when a
// witness is a guard of its faction or stands within iCrimeAlarmRecDistance of a living one. One guard at a time confronts: it
// walks to the player (sent again once the player moved 96 units), within 192 (the use-key reach) the guard's own dialogue takes
// over (DialogueCrimeGuards: Faction.PlayerPayCrimeGold / SendPlayerToJail). No dialogue menu yet: that is "a conversation that
// could not open": the guard holds back one game hour. A fighting guard goes through HostileOnSight (Think).
void ADovahWorld::GuardTick(FPoser& P, float Dt)
{
	FMind& M = *P.Mind;
	const float AlarmReach = Gmst(Gmsts, TEXT("iCrimeAlarmRecDistance"), 4000);
	for (int32 r = CrimeReports.Num() - 1; r >= 0; --r)
	{
		if (!CrimeReports[r].Witnesses.Contains(M.Ref)) continue;
		const uint32 Fac = CrimeReports[r].Fac;
		if (GuardsFor(Game, Quests.Get(), M.Ref, M.Npc) == Fac || Posers.ContainsByPredicate([&](const TSharedPtr<FPoser>& O) { return O->Mind && !O->bDead && O->Mind->Cell == M.Cell && FVector3f::Dist(O->Mind->Pos, M.Pos) <= AlarmReach && GuardsFor(Game, Quests.Get(), O->Ref, O->Mind->Npc) == Fac; }))
		{ UE_LOG(LogDovahWorld, Display, TEXT("crime: %s told the guards (%d gold stays)"), *M.Name, CrimeReports[r].Gold); CrimeReports.RemoveAt(r); }
	}
	const uint32 Fac = GuardsFor(Game, Quests.Get(), M.Ref, M.Npc);
	if (Fac && Quests)                                                                  // the guard's conversation: 1 asked, 2 open; closed with the bounty owed = resisting arrest (OpenSky guard-response.md)
	{
		TMap<FString, FPapVal>* Gs = Quests->State.Find(FPapObj{M.Ref, -1}); const int32 Tk = Gs ? Gs->FindRef(TEXT("guard_talk")).AsInt() : 0;
		if (Tk == 1 && TalkingTo == M.Ref) Gs->Add(TEXT("guard_talk"), FPapVal::Of(2));
		else if (Tk == 1 && MenuAsk.IsEmpty() && TalkingTo != M.Ref) Gs->Remove(TEXT("guard_talk"));   // the HUD dropped it: it never opened
		else if (Tk == 2 && TalkingTo != M.Ref)
		{
			Gs->Remove(TEXT("guard_talk"));
			if (Bounty(Quests.Get(), Fac, false) + Bounty(Quests.Get(), Fac, true) > 0) { Quests->State.FindOrAdd(FPapObj{Fac, -1}).Add(TEXT("resisting_arrest"), FPapVal::Of(true)); UE_LOG(LogDovahWorld, Display, TEXT("crime: %s: the player resists arrest (every guard of %s fights until paid)"), *M.Name, *Game.Records.FindRef(Fac).Edid); }
		}
		if (Bounty(Quests.Get(), Fac, false) + Bounty(Quests.Get(), Fac, true) <= 0) if (TMap<FString, FPapVal>* Fs = Quests->State.Find(FPapObj{Fac, -1})) Fs->Remove(TEXT("resisting_arrest"));   // paid / cleared: over
	}
	if (!Fac || M.bHostile || M.bFlee) return;
	if (M.GuardHold > 0) M.GuardHold -= Dt;
	ACharacter* Me = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	const int32 Ans = Me && Av[0] > 0 && M.Detect >= DetectedLevel && M.GuardHold <= 0 ? GuardAnswer(Game, Quests.Get(), Gmsts, Fac) : 0;
	const TSharedPtr<FPoser>* Cp = Confronter ? Posers.FindByPredicate([&](const TSharedPtr<FPoser>& O) { return O->Ref == Confronter && O->Mind && !O->bDead; }) : nullptr;
	if (Confronter && !Cp) Confronter = 0;                                             // that guard is gone
	auto Resume = [&] { if (M.Proc != TEXT("Confront")) return; M.Route.Reset(); M.Proc.Reset(); if (M.Step < M.Steps.Num()) StartStep(M); else { M.Pack = 0; M.Repick = 0; } };   // back to its package
	const FVector L = Me ? Me->GetActorLocation() / GameXform::CM : FVector::ZeroVector;
	auto ToPlayer = [&](const FMind& X) { return FVector3f::Dist(X.Pos, FVector3f(L.X, -L.Y, L.Z) - ShiftOf(X.Cell)); };
	if (Ans == 1 && Cp && Confronter != M.Ref && ToPlayer(M) < ToPlayer(*(*Cp)->Mind)) Confronter = 0;   // the nearest qualifying guard confronts (OpenSky guard-response.md); the other goes back to its package on its own tick
	if (Ans != 1 || (Confronter && Confronter != M.Ref)) { if (Confronter == M.Ref) Confronter = 0; Resume(); return; }
	Confronter = M.Ref;
	const FVector3f Pl = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell);
	if (FVector2f::Distance(FVector2f(M.Pos), FVector2f(Pl)) > 192.f)
	{
		if (M.Proc != TEXT("Confront") || !M.Route.Num() || FVector3f::Dist(M.Route.Last(), Pl) > 96.f)
		{
			M.Proc = TEXT("Confront"); M.Goal = FMind::FGoal(); M.Goal.bOk = true; M.Goal.What = TEXT("the player (bounty)"); M.Goal.At = Pl; M.bAtSpot = false;
			if (!Nav.Path(M.Cell ? 0 : Tamriel, M.Pos, Pl, M.Route, nullptr, M.Cell) || M.Route.Num() < 2) M.Route = {M.Pos, Pl};
			M.Next = 1; M.RouteCell = M.Cell; M.Door = 0;
		}
		return;
	}
	Confronter = 0; M.GuardHold = 3600.f / FMath::Max(1.f, TimeScale); Resume();
	const bool bTalk = Knob(TEXT("DK_GUARD_TALK"), 1) != 0 && MenuAsk.IsEmpty() && !TalkingTo;   // knob DK_GUARD_TALK=0: the old hold, no menu
	if (bTalk) { MenuAsk = TEXT("Dialogue Menu"); MenuRef = M.Ref; Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Add(TEXT("guard_talk"), FPapVal::Of(1)); }   // the load order's own guard dialogue (DialogueCrimeGuards) does pay / jail
	UE_LOG(LogDovahWorld, Display, TEXT("guard %s: the player owes %s %d gold (violent %d): %s"), *M.Name, *Game.Records.FindRef(Fac).Edid, Bounty(Quests.Get(), Fac, false), Bounty(Quests.Get(), Fac, true), bTalk ? TEXT("opens its dialogue") : TEXT("no dialogue now, holds back one game hour"));
}

bool ADovahWorld::SayType(uint32 Ref, const TCHAR* Sub)   // the speaker's line of a dialogue subtype (DIAL SNAM, proven: xEdit subtype list): each topic of it until one has a passing line (DovahQuests objectreference.say)
{
	if (!Quests) return false;
	static TMap<FString, TArray<uint32>> By; static const FGameData* For = nullptr;
	if (For != &Game) { For = &Game; By.Reset(); for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("DIAL")) { FTopic T; if (GameFiles::Topic(Game, It.Value, T)) By.FindOrAdd(T.Sub).Add(It.Key); } }
	if (const TArray<uint32>* Ts = By.Find(Sub)) for (uint32 T : *Ts) { FPapVal Ret; float W = 0; if (QuestNative(TEXT("objectreference.say"), FPapObj{Ref, -1}, {FPapVal::Of(FPapObj{T, -1})}, Ret, W)) return true; }
	return false;
}

// A comment on a player act (OpenSky dialogue.md "Speech timers"): Code = PCSH shout, SWMW melee swing / FIWE bow shot
// (both only out of a fight), KNOO a loose object pushed. The nearest free NPC within fAIInDialogueModeWithPlayerDistance (500)
// that detects the player says a line of that subtype; then no NPC comments on that kind for fCommentOnPlayerActionsTimer (20 s;
// KNOO fCommentOnPlayerKnockingThings 40 s). Called from DovahPlayer. Knob DK_AMBIENT_LINES=0.
void ADovahWorld::CommentOnPlayer(const TCHAR* Code)
{
	static const bool bOn = Knob(TEXT("DK_AMBIENT_LINES"), 1) != 0;
	static TMap<FString, double> Next;
	ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	const double T = GetWorld()->GetTimeSeconds();
	if (!bOn || !Pc || TalkingTo || T < Next.FindRef(Code)) return;
	const bool bFightOnly = !FCString::Strcmp(Code, TEXT("SWMW")) || !FCString::Strcmp(Code, TEXT("FIWE"));
	if (bFightOnly && Posers.ContainsByPredicate([](const TSharedPtr<FPoser>& O) { return O->Mind && O->Mind->bHostile && !O->bDead; })) return;
	const FVector L = (Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())) / GameXform::CM;
	FPoser* Best = nullptr; float Bd = Gmst(Gmsts, TEXT("fAIInDialogueModeWithPlayerDistance"), 500);
	for (const TSharedPtr<FPoser>& O : Posers)
	{
		const FMind* X = O->Mind.Get();
		if (!X || O->bDead || !O->Ref || X->Cell != PlayerIn || X->bHostile || X->bFlee || X->Detect < DetectedLevel || O->SpeakFor > 0 || ScenePacks.Contains(X->Ref)) continue;
		if (const float D = FVector3f::Dist(X->Pos, FVector3f(L.X, -L.Y, L.Z) - ShiftOf(X->Cell)); D <= Bd) { Bd = D; Best = O.Get(); }
	}
	if (Best && SayType(Best->Ref, Code))
	{
		Next.Add(Code, T + Gmst(Gmsts, !FCString::Strcmp(Code, TEXT("KNOO")) ? TEXT("fCommentOnPlayerKnockingThings") : TEXT("fCommentOnPlayerActionsTimer"), !FCString::Strcmp(Code, TEXT("KNOO")) ? 40 : 20));
		Best->LookAt = PlayerRef; Best->LookFor = FMath::Max3(Best->LookFor, Best->SpeakFor, 2.f);
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: comment %s on the player"), *Best->Mind->Name, Code);
	}
}

// Follower command mode (OpenSky follower-commands.md, UESP Skyrim:Followers): a script's SetDoingFavor turns it on (SHOW line);
// the use key then gives a target (FavorOrder); the follower walks there, its packages held, and uses it, or waits at a ground
// spot fFavorRequestWaitTimer s; then its packages run again and the favour flag goes off. Farther than fFavorRequestRadius from
// the player while it waits for an order: the mode ends (FEXT).
void ADovahWorld::FavorTick(FPoser& P, float Dt)
{
	FMind& M = *P.Mind;
	const bool bFlag = StateVal(Quests.Get(), M.Ref, TEXT("setdoingfavor")).Truth();
	auto End = [&](const TCHAR* Line)
	{
		if (Line) SayType(M.Ref, Line);
		M.Favor = 0; M.FavorRef = 0;
		if (Quests) Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Add(TEXT("setdoingfavor"), FPapVal::Of(false));
		if (M.Proc == TEXT("Favor")) { M.Route.Reset(); M.Proc.Reset(); if (M.Step < M.Steps.Num()) StartStep(M); else { M.Pack = 0; M.Repick = 0; } }
	};
	if (bFlag && !M.Favor) { M.Favor = 1; SayType(M.Ref, TEXT("SHOW")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: command mode (waits for an order)"), *M.Name); }
	else if (!bFlag && M.Favor) { End(nullptr); return; }                             // a script ended it
	if (M.Favor == 1)
	{
		ACharacter* Me = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
		const FVector L = Me ? Me->GetActorLocation() / GameXform::CM : FVector(FLT_MAX);
		const APlayerController* Pk = UGameplayStatics::GetPlayerController(GetWorld(), 0);
		if (!Me || PlayerIn != M.Cell || FVector3f::Dist(M.Pos, FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell)) > Gmst(Gmsts, TEXT("fFavorRequestRadius"), 4000)) End(TEXT("FEXT"));
		else if (Pk && MenuAsk.IsEmpty() && Pk->WasInputKeyJustPressed(EKeys::Tab) && Knob(TEXT("DK_FAVOR_MORE"), 1) != 0) { End(TEXT("FEXT")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: the pause key ends command mode"), *M.Name); }   // the pause key (Tab, as the game's) ends it with FEXT (OpenSky follower-commands.md)
	}
	else if (M.Favor == 3 && (M.FavorWait -= Dt) <= 0) End(nullptr);
	else if (M.Favor == 2 && !M.Route.Num())                                           // arrived: use the target
	{
		const FRef* X = Game.Refs.Find(M.FavorRef); const FRecordInfo* B = X ? Game.Records.Find(X->Base) : nullptr;
		if (!B) { M.Favor = 3; M.FavorWait = Gmst(Gmsts, TEXT("fFavorRequestWaitTimer"), 40); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: waits at the spot %.0f s"), *M.Name, M.FavorWait); return; }
		if (IsLocked(M.FavorRef)) { Unlock(M.FavorRef); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: unlocks %s first (no picks used)"), *M.Name, *B->Edid); }   // a pickable lock: opened first (OpenSky follower-commands.md)
		int32 Rank = 0; const uint32 Own = OwnerOf(Game, Quests.Get(), M.FavorRef, X->Cell, Rank); const bool bTheft = !PlayerMayUse(Game, Quests.Get(), Own, Rank);
		int32 Worth = 0;
		if (GameFiles::IsItem(B->Sig))
		{
			if (const int32* I = PlacedIndex.Find(M.FavorRef); I && !Taken.Contains(*I)) { HideTaken(*I); Taken.Add(*I); }
			if (Quests) { ++Quests->ItemsOf(M.Ref).FindOrAdd(X->Base); if (bTheft) PapNatives::MarkStolen(*Quests, M.Ref, X->Base, 1); }   // taken by theft: arrives stolen (OpenSky follower-commands.md)
			FItem It; GameFiles::Item(*B, It); Worth = int32(It.Value);
		}
		else if (B->Sig == TEXT("CONT") && Quests)
		{
			const TMap<uint32, int32> Got = Quests->ItemsOf(M.FavorRef); Quests->ItemsOf(M.FavorRef).Reset();
			TMap<uint32, int32>& Mine = Quests->ItemsOf(M.Ref);
			for (const TPair<uint32, int32>& It : Got) { Mine.FindOrAdd(It.Key) += It.Value; if (bTheft) PapNatives::MarkStolen(*Quests, M.Ref, It.Key, It.Value); FItem Iv; if (const FRecordInfo* Ir = Game.Records.Find(It.Key)) { GameFiles::Item(*Ir, Iv); Worth += int32(Iv.Value) * It.Value; } }
		}
		else if (B->Sig == TEXT("FURN") && Knob(TEXT("DK_FAVOR_MORE"), 1) != 0)         // furniture: sits / lies in its nearest free seat (OpenSky follower-commands.md); SpotIdle sits it, its packages may get it up
		{
			const TArray<FNif::FMarker>* Mk = B->Model.IsEmpty() ? nullptr : MarkersOf.Find(TEXT("meshes\\") + B->Model.ToLower().Replace(TEXT("/"), TEXT("\\")));   // as DovahActors SeatsOf (loaded models only)
			FFurniture Fu; GameFiles::Furniture(*B, Fu, &Game);
			const FQuat Turn(FVector::UpVector, -X->Rot[2]);                            // ponytail: the seat's spot by the ref's yaw only, for the nearest pick (sense unproven)
			int32 Best = -1; float Bd = FLT_MAX;
			for (int32 k = 0; Mk && k < Mk->Num(); ++k)
			{
				if (k < 24 && !(Fu.Seats & (1u << k))) continue;
				if (Posers.ContainsByPredicate([&](const TSharedPtr<FPoser>& O) { return O->Mind && O->Mind.Get() != &M && O->Mind->Spot == M.FavorRef && O->Mind->Seat == k; })) continue;   // held
				const FVector S = FVector(X->Pos[0], X->Pos[1], X->Pos[2]) + Turn.RotateVector(FVector((*Mk)[k].At)) * X->Scale;
				if (const float D = FVector::Dist(S, FVector(M.Pos)); D < Bd) { Bd = D; Best = k; }
			}
			if (Best < 0) { SayType(M.Ref, TEXT("REFU")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: no free seat on %s"), *M.Name, *B->Edid); End(nullptr); return; }
			M.Spot = M.FavorRef; M.Favor = 0; M.FavorRef = 0; M.Proc.Reset();                // command mode over, the seat kept (End would restart the package and free it)
			if (Quests) Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Add(TEXT("setdoingfavor"), FPapVal::Of(false));
			M.Seat = Best; M.SeatType = uint8((*Mk)[Best].Type); M.bAtSpot = true; M.bFaced = false; M.Came = M.Pos;
			M.Repick = Gmst(Gmsts, TEXT("fFavorRequestWaitTimer"), 40);                 // its packages pick again after this (ours: the ground-spot wait)
			UE_LOG(LogDovahWorld, Display, TEXT("AI %s: sits on %s (seat %d)"), *M.Name, *B->Edid, Best);
			return;
		}
		else ActivateRef(M.FavorRef, M.Ref);                                           // doors, activators
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: did the favour on %s %s"), *M.Name, *B->Sig, *B->Edid);
		if (bTheft && Worth > 0) PlayerCrime(CrimeSteal, 0, X->Cell, Worth);           // the follower's theft is the player's (OpenSky follower-commands.md)
		End(nullptr);
	}
}
bool ADovahWorld::FavorOrder(uint32 Target, const FVector& From, const FVector& Dir)   // the use key in command mode (DovahPlayer PickUp): the aimed ref, else the first fixed collision on the view ray; true = the key was used here
{
	FPoser* Fp = nullptr; for (const TSharedPtr<FPoser>& X : Posers) if (X->Mind && X->Mind->Favor == 1 && !X->bDead) { Fp = X.Get(); break; }
	if (!Fp) return false;
	FMind& M = *Fp->Mind;
	const FRef* X = Target ? Game.Refs.Find(Target) : nullptr;
	FVector3f At;
	if (X) At = FVector3f(X->Pos[0], X->Pos[1], X->Pos[2]);
	else
	{
		FHitResult H; FCollisionQueryParams Q; if (APawn* Me = UGameplayStatics::GetPlayerPawn(GetWorld(), 0)) Q.AddIgnoredActor(Me);
		if (!GetWorld()->LineTraceSingleByChannel(H, From, From + Dir * Gmst(Gmsts, TEXT("fFavorRequestPickDistance"), 2100) * GameXform::CM, ECC_WorldStatic, Q)) { SayType(M.Ref, TEXT("REFU")); return true; }   // OpenSky tests the terrain every 32 units; ours: the first fixed collision
		const FVector L = H.ImpactPoint / GameXform::CM; At = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell);
	}
	if (Target && (Target == M.Ref || StateVal(Quests.Get(), Target, TEXT("setnofavorallowed")).Truth())) { SayType(M.Ref, TEXT("REFU")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: refuses the order"), *M.Name); return true; }   // stays in command mode after a refusal
	if (X && IsLocked(Target) && LockBand(*X) >= 5) { SayType(M.Ref, TEXT("REFU")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: refuses: the lock needs its key"), *M.Name); return true; }   // key-only lock (OpenSky follower-commands.md); ponytail: the follower's own keys not looked at
	if (X)
	{
		int32 Rank = 0; FActorRec N; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, N);
		const uint32 Own = OwnerOf(Game, Quests.Get(), Target, X->Cell, Rank);
		if (!PlayerMayUse(Game, Quests.Get(), Own, Rank) && N.Morality > 2) { SayType(M.Ref, TEXT("MREF")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: morality %u forbids theft"), *M.Name, N.Morality); return true; }   // a property crime needs AIDT Morality 2 or lower (UESP Skyrim:Followers; xEdit 0 Any Crime .. 3 No Crime)
	}
	FPoser* Tp = nullptr; for (const TSharedPtr<FPoser>& O : Posers) if (Target && O->Ref == Target && O->Mind && !O->bDead) Tp = O.Get();
	if (Tp && Knob(TEXT("DK_FAVOR_MORE"), 1) != 0)                                  // a living actor: combat with it from where the follower stands (OpenSky follower-commands.md)
	{
		const bool bViolence = !HostileOnSight(*Tp->Mind);                            // not hostile to the player already
		FActorRec N; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, N);
		if (bViolence && N.Morality != 0) { SayType(M.Ref, TEXT("MREF")); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: morality %u forbids the attack"), *M.Name, N.Morality); return true; }   // violence needs AIDT Morality 0 (Any Crime)
		SayType(M.Ref, TEXT("AGRE"));
		if (bViolence) PlayerCrime(CrimeAssault, Target, X ? X->Cell : 0, 0);        // the follower's crime is the player's (before the target turns hostile: PlayerCrime skips a hostile victim)
		Tp->Mind->bHostile = true; Tp->Mind->bFlee = false; Tp->Mind->Route.Reset(); Tp->Mind->Repick = 0;
		M.Favor = 0; M.FavorRef = 0; if (Quests) Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Add(TEXT("setdoingfavor"), FPapVal::Of(false));
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: attacks %s on the player's order"), *M.Name, *Tp->Mind->Name);   // ponytail: the target fights the player / allies (AllyTick); a follower that is no commanded ally does not swing itself
		return true;
	}
	SayType(M.Ref, TEXT("AGRE"));
	M.Favor = 2; M.FavorRef = X ? Target : 0; M.Proc = TEXT("Favor"); M.bAtSpot = false;
	if (!Nav.Path(M.Cell ? 0 : Tamriel, M.Pos, At, M.Route, nullptr, M.Cell) || M.Route.Num() < 2) M.Route = {M.Pos, At};
	M.Next = 1; M.RouteCell = M.Cell; M.Door = 0;
	UE_LOG(LogDovahWorld, Display, TEXT("AI %s: agrees, walks to %s"), *M.Name, X ? *Game.Records.FindRef(X->Base).Edid : TEXT("a spot on the ground"));
	return true;
}

// NPC social events (OpenSky random-conversations.md; CK wiki Actor Dialogue / Actor Hello Event): ADIA (a try every
// fAISocialTimerForConversationsMin..Max s at fAISocialchanceForConversation %: the nearest free partner in the social radius,
// fired when it stands within iAISocialDistanceToTriggerEvent: no walk to it), AHEL (it moved and passes a standing free actor),
// DEAD (a clear sight line to a body in the social radius, once per pair); the same pair waits fAItalktosameNPCTimer. The package's
// PKDT interrupt flags allow them (proven: xEdit wbPKDTInterruptFlags 0x02 random conversations, 0x08 greet corpse). Each event
// may start quests (FQuestRun::StoryEvent: R1 this actor, R2 the other).
void ADovahWorld::SocialTick(FPoser& P, float Dt)
{
	FMind& M = *P.Mind;
	if (!Quests || !P.Lead || (M.SocialFor += Dt) < 0.5f || Knob(TEXT("DK_SOCIAL"), 1) == 0) return;   // ponytail: every 0.5 s per actor (OpenSky: every 30 frames)
	const float Step = M.SocialFor; M.SocialFor = 0;
	const FPackage* Pk_ = Game.Packages.Find(M.Pack);
	if (!Pk_ || M.bHostile || M.bFlee || M.Favor || ScenePacks.Contains(M.Ref)) return;
	// Ambient lines to the player (OpenSky dialogue.md "Speech timers"). A hello (HELO) from the nearest NPC that detects
	// the player within fAIMinGreetingDistance (150), package interrupt flag 0x01 (unproven), fAIGreetingTimer (5 s) per speaker,
	// fAIExclusiveGreetingTimer (2.5 s) for everyone; ours (no source): only when the player came into that range since the last
	// pass, so a standing player is not greeted every 5 s. An idle line (IDLE) from a free NPC within 1000 units; then every NPC waits
	// a random fIdleChatterCommentTimer..Max (10..20 s); no line found = this NPC waits that long. None while the player talks or
	// this NPC speaks. The NPC looks at the player while it says it. Knob DK_AMBIENT_LINES=0.
	static const bool bAmbient = Knob(TEXT("DK_AMBIENT_LINES"), 1) != 0;
	static TSet<uint32> Greeting;                                                   // condition 123 IsGreetingPlayer reads greeting_player while the HELO line plays
	if (Quests && P.SpeakFor <= 0 && Greeting.Remove(M.Ref)) Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Remove(TEXT("greeting_player"));
	if (ADovahCharacter* Pc = bAmbient && !TalkingTo && P.SpeakFor <= 0 && M.Cell == PlayerIn ? Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0)) : nullptr)
	{
		static TMap<uint32, double> HelloAt, IdleWait; static TSet<uint32> WasNear; static double HelloAll = -1e9, IdleAll = -1;
		const double T = GetWorld()->GetTimeSeconds();
		if (IdleAll < 0) IdleAll = T + FMath::FRandRange(Gmst(Gmsts, TEXT("fIdleChatterCommentTimer"), 10), Gmst(Gmsts, TEXT("fIdleChatterCommentTimerMax"), 20));   // the first idle line waits one window too
		const FVector L = (Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())) / GameXform::CM;   // feet, as DetectPlayer
		const FVector3f Feet = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell);
		const float Dp = FVector3f::Dist(M.Pos, Feet), Greet = Gmst(Gmsts, TEXT("fAIMinGreetingDistance"), 150);
		auto LookAtPlayer = [&]() { P.LookAt = PlayerRef; P.LookFor = FMath::Max3(P.LookFor, P.SpeakFor, 2.f); };
		const bool bNear = Dp <= Greet, bCame = bNear && !WasNear.Contains(M.Ref);
		if (bNear) WasNear.Add(M.Ref); else WasNear.Remove(M.Ref);
		if (bCame && (Pk_->InterruptFlags & 0x01) && M.Detect >= DetectedLevel && T >= HelloAll && T >= HelloAt.FindRef(M.Ref)
			&& !Posers.ContainsByPredicate([&](const TSharedPtr<FPoser>& O) { return O->Mind && O->Mind.Get() != &M && !O->bDead && O->Mind->Cell == M.Cell && O->Mind->Detect >= DetectedLevel && !O->Mind->bHostile && FVector3f::Dist(O->Mind->Pos, Feet) < Dp; }))
		{
			HelloAt.Add(M.Ref, T + Gmst(Gmsts, TEXT("fAIGreetingTimer"), 5));
			if (SayType(P.Ref, TEXT("HELO"))) { if (Quests) { Quests->State.FindOrAdd(FPapObj{M.Ref, -1}).Add(TEXT("greeting_player"), FPapVal::Of(true)); Greeting.Add(M.Ref); } HelloAll = T + Gmst(Gmsts, TEXT("fAIExclusiveGreetingTimer"), 2.5f); LookAtPlayer(); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: hello to the player"), *M.Name); }
		}
		else if (Dp <= 1000 && T >= IdleAll && T >= IdleWait.FindRef(M.Ref))
		{
			const float W = FMath::FRandRange(Gmst(Gmsts, TEXT("fIdleChatterCommentTimer"), 10), Gmst(Gmsts, TEXT("fIdleChatterCommentTimerMax"), 20));
			if (SayType(P.Ref, TEXT("IDLE"))) IdleAll = T + W; else IdleWait.Add(M.Ref, T + W);
		}
	}
	const bool bIn = M.Cell != 0; const double Now = FPlatformTime::Seconds();
	const float Radius = Gmst(Gmsts, bIn ? TEXT("fAISocialRadiusToTriggerConversationInterior") : TEXT("fAISocialRadiusToTriggerConversation"), 500);   // defaults = Skyrim.esm values (xEdit's package export)
	const float Trigger = Gmst(Gmsts, TEXT("iAISocialDistanceToTriggerEvent"), 200), Again = Gmst(Gmsts, TEXT("fAItalktosameNPCTimer"), 120);
	auto Talks = [&](const FPoser& O) { const FMind* X = O.Mind.Get(); const FPackage* Xp = X ? Game.Packages.Find(X->Pack) : nullptr; return X && X != &M && !O.bDead && X->Cell == M.Cell && !X->bHostile && !X->bFlee && !ScenePacks.Contains(X->Ref) && Xp && (Xp->InterruptFlags & 0x02); };
	auto Recent = [&](uint32 B) { const double* T = SocialPairs.Find(uint64(M.Ref) << 32 | B); return T && Now - *T < Again; };
	auto Fire = [&](const TCHAR* Code, uint32 B, double Mark)
	{
		FQuestRun::FStory E; E.Code = Code; E.R1 = M.Ref; E.R2 = B;
		const bool bStarted = Quests->StoryEvent(E);
		SocialPairs.Add(uint64(M.Ref) << 32 | B, Mark); SocialPairs.Add(uint64(B) << 32 | M.Ref, Mark);
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: %s event with %08X%s"), *M.Name, Code, B, bStarted ? TEXT(", a quest started") : TEXT(""));
	};
	if (Pk_->InterruptFlags & 0x02)
	{
		const float Min = Gmst(Gmsts, TEXT("fAISocialTimerForConversationsMin"), 10), Max = Gmst(Gmsts, TEXT("fAISocialTimerForConversationsMax"), 30);
		if (M.SocialWait < 0) M.SocialWait = FMath::FRandRange(Min, Max);
		else if ((M.SocialWait -= Step) <= 0)
		{
			M.SocialWait = FMath::FRandRange(Min, Max);
			if (FMath::FRand() * 100.f < Gmst(Gmsts, bIn ? TEXT("fAISocialchanceForConversationInterior") : TEXT("fAISocialchanceForConversation"), 10))
			{
				const FPoser* Best = nullptr; float Bd = Radius;
				for (const TSharedPtr<FPoser>& O : Posers) if (Talks(*O)) if (const float D = FVector3f::Dist(O->Mind->Pos, M.Pos); D <= Bd) { Bd = D; Best = O.Get(); }
				if (Best && Bd <= Trigger && !Recent(Best->Mind->Ref)) Fire(TEXT("ADIA"), Best->Mind->Ref, Now);
			}
		}
		if (FVector3f::Dist(M.Pos, M.SocialAt) >= 8.f)
			for (const TSharedPtr<FPoser>& O : Posers) if (Talks(*O) && !O->Mind->Route.Num() && FVector3f::Dist(O->Mind->Pos, M.Pos) <= Trigger && !Recent(O->Mind->Ref)) { Fire(TEXT("AHEL"), O->Mind->Ref, Now); break; }
	}
	M.SocialAt = M.Pos;
	if (Pk_->InterruptFlags & 0x08)
		for (const TSharedPtr<FPoser>& O : Posers)
		{
			if (!O->bDead || !O->Ref || !O->Rag || Recent(O->Ref)) continue;
			const FVector Eye = P.Lead->GetComponentLocation() + FVector(0, 0, 120 * GameXform::CM), Body = O->Rag->GetBoneLocation(TEXT("NPC COM [COM ]"));
			if (FVector::Dist(Eye, Body) / GameXform::CM > Radius) continue;
			FHitResult H; FCollisionQueryParams Q; Q.AddIgnoredComponent(O->Rag);
			if (!GetWorld()->LineTraceSingleByChannel(H, Eye, Body, ECC_WorldStatic, Q)) Fire(TEXT("DEAD"), O->Ref, Now + 1e9);   // once per pair (OpenSky: no setting names how far a body is seen: the social radius)
		}
}

// ---- Dragon flight (OpenSky dragon-flight.md). A race whose graph takes TakeOff and FlyStopDefault (dragonbehavior.hkx) flies;
// the flight moves the body, the graph only plays the clips. Fly.Phase = GetFlyingState: 0 ground, 1 taking off, 2 cruising,
// 4 landing, 5 perched (3 hovering: not used yet). The goal, in order: injured in a fight (health share under RACE DATA injured
// share, DragonRace 0.35) lands 600 units from the player on its own side; a fight circles the player at fCombatOrbitDistance;
// out of a fight each package walk is a flight target, circled at 1,024 and reached within 1,536 flat (OpenSky's numbers); a walk
// to a perch (FURN MNAM 0x04000000, unproven) lands on it; the last target stays. Cruise 2,000 units/s (Dragon_Flying_MT walk
// speed), turn 90 deg/s, take-off 5 s (mttakeoff45.hkx), climb 500 units/s to 1,500 above the ground, approach 3.33 s
// (mtland45approach.hkx; the landing event is raised one approach time out), slowest landing 300 units/s. No flight inside, or
// after SetAllowFlying(false). Knob DK_FLIGHT=0: dragons stay on the ground. The breath raises shoutStart / shoutRelease (every 6 s, player within 3,500 and in front: OpenSky's riding numbers). Returns true while it flies.
// Flying combat (knob DK_FLY_STAGES=1 turns it on; default 0 = the old fight, circling only, so Alduin's Helgen flight stays as it was): a fight runs in stages (OpenSky combat-behavior.md "Flying combat"):
// air (circles, fCombatHoverTimeMin 5.5 x the style's hover time / 0.5, never less), then with the style's perch attack chance a
// perch stage (the nearest perch within fCombatLandingSearchDistance 6,000 of the target that faces it within
// fCombatPerchMaxTargetAngle 75; none: it hovers, phase 3, HoverStart / HoverStop, 700 above the ground, turns pi/4 rad/s), for
// fCombatPerchAttackTimeMin 4 x perch time / 0.5; else a ground stage (lands 600 from the target, fights on foot) for
// fCombatGroundAttackTimeMin..Max 8..17 by the style's ground time; then back to the air. Dragonrend (actor value "Dragon Rend" > 0)
// = a hasty landing at once (FlyStopHasty), grounded while it lasts. The landing event: our kind first; the FlyStopRootDragon idle
// tree (IdleFor) may name a more special one. Clip events: FlightLandingEffect = dust (FXDragonTakeoffImpactSet) under it;
// FlightForcefulLandStart / FlightCrashLandStart / End = touchdown on the ground under it (not on a perch). ponytail: no breath
// while perched; stage order and timing are OpenSky's reading; a death in the air is the ragdoll's fall (Die), no crash clip.
struct FFlyStage { uint8 S = 0; float Left = -1; uint32 Perch = 0; bool bHasty = false; };   // 0 air, 1 perch / hover, 2 ground; s left (-1 = not started)
static TArray<float> FlyStyleOf(const FGameData& G, uint32 Npc)   // CSTY CSFL (xEdit order: 0 hover chance, 1 dive bomb, 2 ground attack chance, 3 hover time, 4 ground attack time, 5 perch attack chance, 6 perch attack time, 7 flying attack chance; unproven) of NPC_ ZNAM (its TPLT chain); missing = 0.5
{
	static TMap<uint32, TArray<float>> Got; if (const TArray<float>* S = Got.Find(Npc)) return *S;
	TArray<float> S; S.Init(0.5f, 8); uint32 Cs = 0;
	for (uint32 Id = Npc, n = 0; Id && !Cs && n < 8; ++n)
	{
		const FRecordInfo* R = G.Records.Find(Id); if (!R || R->Sig != TEXT("NPC_")) break;
		uint32 Tpl = 0;
		GameFiles::ForSub(R->Raw, [&](const FString& Sg, const uint8* B, int32 L) { if (L < 4) return; if (Sg == TEXT("ZNAM")) Cs = G.Global(R->Plugin, Rd32(B)); else if (Sg == TEXT("TPLT")) Tpl = G.Global(R->Plugin, Rd32(B)); });
		Id = Tpl;
	}
	if (const FRecordInfo* C = Cs ? G.Records.Find(Cs) : nullptr; C && C->Sig == TEXT("CSTY"))
		GameFiles::ForSub(C->Raw, [&](const FString& Sg, const uint8* B, int32 L) { if (Sg == TEXT("CSFL")) for (int32 i = 0; i < 8 && 4 * (i + 1) <= L; ++i) { float V; FMemory::Memcpy(&V, B + 4 * i, 4); if (FMath::IsFinite(V) && V >= 0) S[i] = V; } });
	return Got.Add(Npc, S);
}
bool ADovahWorld::FlyTick(FPoser& P, float Dt)
{
	auto& F = P.Fly; FMind& M = *P.Mind;
	if (F.Flyer < 0) F.Flyer = P.Beh && P.Beh->EventNames.Contains(TEXT("TakeOff")) && P.Beh->EventNames.Contains(TEXT("FlyStopDefault")) ? 1 : 0;
	if (!F.Flyer || !P.Lead || P.bDead || P.Rag || Knob(TEXT("DK_FLIGHT"), 1) == 0) return false;
	const float U = GameXform::CM, Cruise = 2000, Approach = 3.33f;
	FTransform X = P.Lead->GetComponentTransform(); FVector L = X.GetLocation();
	FHitResult G; FCollisionQueryParams Q; for (USkinnedMeshComponent* K : P.Parts) Q.AddIgnoredComponent(K);
	const float Ground = GetWorld()->LineTraceSingleByChannel(G, L + FVector(0, 0, 200 * U), L - FVector(0, 0, 30000 * U), ECC_WorldStatic, Q) ? G.ImpactPoint.Z : L.Z - (F.Phase ? 1500 * U : 0);
	const TMap<FString, FPapVal>* St = Quests && P.Ref ? Quests->State.Find(FPapObj{P.Ref, -1}) : nullptr;
	const bool bMayFly = !M.Cell && !(St && St->Contains(TEXT("setallowflying")) && !St->FindRef(TEXT("setallowflying")).Truth());
	const ACharacter* Me = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	FActorRec Npc, Race; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, Npc); if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Race);
	const bool bInjured = Npc.Health > 0 && P.Health >= 0 && P.Health < Npc.Health * (Race.Stats.IsValidIndex(10) ? Race.Stats[10] : 0.f);
	auto PerchOf = [&](uint32 Ref) -> const FRef* { const FRef* R = Game.Refs.Find(Ref); const FRecordInfo* B = R ? Game.Records.Find(R->Base) : nullptr; FFurniture Fu;
		return B && B->Sig == TEXT("FURN") && GameFiles::Furniture(*B, Fu, &Game) && (Fu.Seats & 0x04000000) ? R : nullptr; };
	auto Say = [&](const TCHAR* E) { const int32 N = P.Beh ? P.Beh->Event(P.Run, E) : 0; UE_LOG(LogDovahWorld, Display, TEXT("flight: %s %s (%s), phase %d, %.0f above the ground"), *M.Name, E, N ? TEXT("taken") : TEXT("graph took none"), F.Phase, (L.Z - Ground) / U); };
	auto Fired = [&](const TCHAR* E) { return P.Beh && P.Run.Fired.ContainsByPredicate([&](int32 e) { return P.Beh->EventNames.IsValidIndex(e) && P.Beh->EventNames[e] == E; }); };   // a clip event this step
	FVector Goal = F.Centre; float Radius = F.Radius; bool bLand = false, bGoal = true, bHover = false; uint32 Perch = 0;
	static const bool bStages = Knob(TEXT("DK_FLY_STAGES"), 0) != 0;
	static TMap<uint32, FFlyStage> Stages; FFlyStage& Stage = Stages.FindOrAdd(P.Ref);
	FPapVal Rv; float Rw = 0;
	const bool bRend = bStages && Quests && P.Ref && QuestNative(TEXT("actor.getactorvalue"), FPapObj{P.Ref, -1}, {FPapVal::Of(FString(TEXT("Dragon Rend")))}, Rv, Rw) && Rv.AsFloat() > 0;   // by name (the natives' AVIF table)
	if (!M.bHostile) Stage = FFlyStage();
	if (M.bHostile && Me)
	{
		const FVector T = Me->GetActorLocation();
		FVector Side = L - T; Side.Z = 0; const FVector Beside = T + Side.GetSafeNormal() * 600 * U;
		if (bInjured) { Goal = Beside; bLand = true; }
		else if (!bStages) { Goal = T; Radius = Gf(TEXT("fCombatOrbitDistance"), 4000); }
		else
		{
			const TArray<float> Cs = FlyStyleOf(Game, M.Npc);
			auto Time = [&](const TCHAR* Min, float Def, float St) { return Gf(Min, Def) * FMath::Max(1.f, St / 0.5f); };
			auto GroundTime = [&] { return FMath::Lerp(Gf(TEXT("fCombatGroundAttackTimeMin"), 8), Gf(TEXT("fCombatGroundAttackTimeMax"), 17), FMath::Clamp(Cs[4], 0.f, 1.f)); };
			if (bRend && (Stage.S != 2 || !Stage.bHasty)) { Stage.S = 2; Stage.bHasty = true; Stage.Perch = 0; UE_LOG(LogDovahWorld, Display, TEXT("flight: %s: Dragonrend, hasty landing"), *M.Name); }
			if (bRend) Stage.Left = FMath::Max(Stage.Left, GroundTime());                       // grounded while it lasts
			if (Stage.S == 0 && Stage.Left < 0) Stage.Left = Time(TEXT("fCombatHoverTimeMin"), 5.5f, Cs[3]);
			if ((Stage.S == 0 && F.Phase == 2) || (Stage.S == 1 && (F.Phase == 3 || F.Phase == 5)) || (Stage.S == 2 && F.Phase == 0)) Stage.Left -= Dt;   // each stage's clock runs while the dragon is at it
			if (Stage.S == 0 && Stage.Left <= 0 && F.Phase == 2)                            // the air stage is over: perch (or hover) or ground
			{
				if (FMath::FRand() < Cs[5])
				{
					Stage.S = 1; Stage.Left = Time(TEXT("fCombatPerchAttackTimeMin"), 4, Cs[6]); Stage.Perch = 0;
					static TArray<uint32> Perches; static const FGameData* PFor = nullptr;   // every perch ref (FURN MNAM 0x04000000), found once
					if (PFor != &Game) { PFor = &Game; Perches.Reset(); for (const TPair<uint32, FRef>& It : Game.Refs) if (PerchOf(It.Key)) Perches.Add(It.Key); }
					const FVector Tg = FVector(T.X, -T.Y, T.Z) / U; float Best = Gf(TEXT("fCombatLandingSearchDistance"), 6000);
					const float Cone = FMath::Cos(FMath::DegreesToRadians(Gf(TEXT("fCombatPerchMaxTargetAngle"), 75)));
					for (uint32 Pr : Perches)
					{
						const FRef& R = Game.Refs[Pr];
						if (!Cells.ContainsByPredicate([&](const FCell& C) { return C.Rec == R.Cell; })) continue;   // a loaded outdoor cell only
						const FVector2D To(Tg.X - R.Pos[0], Tg.Y - R.Pos[1]); const float D = To.Size();
						if (D < Best && FVector2D::DotProduct(FVector2D(FMath::Sin(R.Rot[2]), FMath::Cos(R.Rot[2])), To.GetSafeNormal()) >= Cone) { Best = D; Stage.Perch = Pr; }   // its facing: game +y turned by z (unproven sense)
					}
				}
				else { Stage.S = 2; Stage.Left = GroundTime(); Stage.bHasty = false; }
				UE_LOG(LogDovahWorld, Display, TEXT("flight: %s: %s stage, %.1f s"), *M.Name, Stage.S == 2 ? TEXT("ground") : Stage.Perch ? TEXT("perch") : TEXT("hover"), Stage.Left);
			}
			else if (Stage.S != 0 && Stage.Left <= 0 && !bRend) { Stage = FFlyStage(); UE_LOG(LogDovahWorld, Display, TEXT("flight: %s: back to the air stage"), *M.Name); }
			if (Stage.S == 0) { Goal = T; Radius = Gf(TEXT("fCombatOrbitDistance"), 4000); }
			else if (Stage.S == 2) { Goal = Stage.bHasty ? FVector(L.X, L.Y, Ground) : Beside; bLand = true; }   // hasty: right where it is
			else if (const FRef* R = Stage.Perch ? Game.Refs.Find(Stage.Perch) : nullptr) { Perch = Stage.Perch; Goal = FVector(R->Pos[0], -R->Pos[1], R->Pos[2]) * U; bLand = true; }
			else { Goal = T; bHover = true; }
		}
	}
	else if (M.Route.Num())
	{
		const FVector3f E = M.Route.Last(); Goal = FVector(E.X, -E.Y, E.Z) * U; Radius = 1024;
		if (const FRef* R = M.Spot ? PerchOf(M.Spot) : nullptr) { Perch = M.Spot; Goal = FVector(R->Pos[0], -R->Pos[1], R->Pos[2]) * U; bLand = true; }
	}
	else bGoal = false;
	const float D = FVector::Dist2D(L, Goal) / U;
	if (F.Phase == 0 || F.Phase == 5)
	{
		const bool bGo = bMayFly && bGoal && ((M.bHostile && !bInjured && !bRend && (!bStages || Stage.S == 0)) || (!M.bHostile && D > 1536 && Perch != F.Perch));   // a fight takes off only in its air stage
		if (!bGo) return F.Phase == 5;                                           // perched: sits (a walk ending within 1,536 of the perch keeps it there)
		Say(TEXT("TakeOff")); F.Phase = 1; F.T = 0; F.Speed = 0; F.Centre = L; F.Radius = 1024; F.bLandSent = false; F.Perch = 0;
		if (P.Beh) P.Beh->SetVar(P.Run, TEXT("IsOnGround"), 0);
	}
	if (bGoal && !bLand) { F.Centre = Goal; F.Radius = Radius; }
	F.T += Dt;
	if (F.Phase == 1) { F.Speed = Cruise * FMath::Min(1.f, F.T / 5.f); if (F.T >= 5) { F.Phase = 2; F.T = 0; } }
	if (F.Phase == 1 && Stage.bHasty) { F.Phase = 2; F.T = 0; }                         // Dragonrend in the take-off: the landing request at once
	if (F.Phase == 3 && (!bHover || bLand)) { Say(TEXT("HoverStop")); F.Phase = 2; F.T = 0; }   // FlyStopDefault does nothing in ST_Hover: out of the hover first
	if (F.Phase == 2 && bHover && !bLand) { Say(TEXT("HoverStart")); F.Phase = 3; F.T = 0; }
	if (F.Phase == 2)
	{
		F.Speed = Cruise;
		if (bLand) { F.Phase = 4; F.T = 0; F.LandAt = Goal; F.Perch = Perch; F.bLandSent = false; UE_LOG(LogDovahWorld, Display, TEXT("flight: %s lands %s"), *M.Name, Perch ? *(TEXT("on ") + Game.Records.FindRef(Game.Refs[Perch].Base).Edid) : Stage.bHasty ? TEXT("hasty") : bInjured ? TEXT("injured") : TEXT("on the ground")); }
		else if (!M.bHostile && M.Route.Num() && D <= 1536) { M.Next = M.Route.Num(); M.Route.Reset(); UE_LOG(LogDovahWorld, Display, TEXT("flight: %s reached its walk's end (circles it)"), *M.Name); }   // arrived: the package moves on as a walk's arrival
	}
	FVector Ahead = X.GetRotation().RotateVector(FVector(0, -1, 0));               // the body faces game +y = UE -y
	FVector Want = Ahead; float TargetZ = Ground + 1500 * U, Climb = 500 * U * Dt;
	if (F.Phase == 4)
	{
		Want = F.LandAt - L; Want.Z = 0;
		const float Dl = Want.Size() / U;
		if (!F.bLandSent && Dl < F.Speed * Approach)
		{
			FString E = F.Perch ? TEXT("FlyStopPerch") + Game.Records.FindRef(Game.Refs[F.Perch].Base).Edid.Replace(TEXT("DragonPerch"), TEXT("")) : FString(Stage.bHasty ? TEXT("FlyStopHasty") : bInjured ? TEXT("FlyStopInjured") : TEXT("FlyStopDefault"));   // by name (DragonPerchTower -> FlyStopPerchTower)
			if (!P.Beh || !P.Beh->EventNames.Contains(E)) E = TEXT("FlyStopDefault");
			static uint32 Root = ~0u;                                                 // the FlyStopRootDragon idle tree (ActionFlyStop) through IdleFor; it wins only over the default (our evaluator may not know its request conditions)
			if (Root == ~0u) { Root = 0; for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("IDLE") && It.Value.Edid == TEXT("FlyStopRootDragon")) { Root = It.Key; break; } }
			FIdle Ti; const uint32 Pick = Root && P.Beh && E == TEXT("FlyStopDefault") && Knob(TEXT("DK_FLY_STAGES"), 0) != 0 ? IdleFor(Root, M) : 0;
			if (Pick && GameFiles::Idle(Game, Game.Records[Pick], Ti) && P.Beh->EventNames.Contains(Ti.Event)) E = Ti.Event;
			Say(*E); F.bLandSent = true; F.T = 0;
		}
		const float Left = F.bLandSent ? FMath::Max(0.1f, Approach - F.T) : Approach;
		if (F.bLandSent) { F.Speed = FMath::Clamp(Dl / Left, 300.f, Cruise); TargetZ = F.LandAt.Z; Climb = FMath::Abs(float(L.Z - F.LandAt.Z)) / Left * Dt; }
		const bool bClipDown = bStages && F.bLandSent && !F.Perch && (Fired(TEXT("FlightForcefulLandStart")) || Fired(TEXT("FlightCrashLandStart")) || Fired(TEXT("FlightCrashLandEnd")));   // the clip says it touched down: on the ground under it
		if ((Dl <= FMath::Max(50.f, F.Speed * Dt) && F.bLandSent) || bClipDown)
		{
			if (!bClipDown) L = F.LandAt;
			if (!F.Perch && GetWorld()->LineTraceSingleByChannel(G, L + FVector(0, 0, 500 * U), L - FVector(0, 0, 2000 * U), ECC_WorldStatic, Q)) L.Z = G.ImpactPoint.Z;
			X.SetLocation(L); for (USkinnedMeshComponent* K : P.Parts) K->SetWorldTransform(X);
			F.Phase = F.Perch ? 5 : 0; F.Speed = 0;
			if (P.Beh) { P.Beh->SetVar(P.Run, TEXT("IsOnGround"), 1); P.Beh->SetVar(P.Run, TEXT("TargetSpeed"), 0); }
			UE_LOG(LogDovahWorld, Display, TEXT("flight: %s touched down%s"), *M.Name, F.Perch ? TEXT(" on its perch") : TEXT(""));
			M.bSent = false; return F.Phase == 5;
		}
	}
	else if (F.Phase == 3)                                                           // hover: slows to a stop 700 above the ground, faces the target (OpenSky dragon-flight.md; the 2 s slow-down is ours)
	{
		Want = Goal - L; Want.Z = 0; TargetZ = Ground + 700 * U;
		F.Speed = FMath::Max(0.f, F.Speed - Cruise * Dt / 2);
	}
	else
	{
		FVector R = L - F.Centre; R.Z = 0; const float Dc = R.Size();             // round the centre: along the circle, leaning in / out by how far off it is
		if (Dc > 1) { const FVector Rn = R / Dc; Want = FVector(-Rn.Y, Rn.X, 0) + Rn * FMath::Clamp((F.Radius * U - Dc) / FMath::Max(1.f, F.Radius * U), -1.f, 1.f); }
	}
	if (bStages && F.Phase == 4 && Fired(TEXT("FlightLandingEffect")))           // wing-beat dust on the ground under it (OpenSky plays FXDragonTakeoffImpactSet; the game names none)
	{
		static uint32 Dust = ~0u; if (Dust == ~0u) { Dust = 0; for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("IPDS") && It.Value.Edid == TEXT("FXDragonTakeoffImpactSet")) { Dust = It.Key; break; } }
		if (Dust) ImpactFx(Dust, 0, FVector(L.X, L.Y, Ground));
	}
	const float Turn = F.Phase == 3 ? 45.f : 90.f;                                  // pi/4 rad/s hovering (Dragon_Hovering_MT), pi/2 flying (Dragon_Flying_MT rotate in place)
	const float Yaw = X.Rotator().Yaw, WantYaw = FMath::RadiansToDegrees(FMath::Atan2(Want.Y, Want.X)) + 90.f;
	X.SetRotation(FRotator(0, Yaw + FMath::Clamp(FMath::FindDeltaAngleDegrees(Yaw, WantYaw), -Turn * Dt, Turn * Dt), 0).Quaternion());
	Ahead = X.GetRotation().RotateVector(FVector(0, -1, 0));
	const float Dz = FMath::Clamp(TargetZ - float(L.Z), -Climb, Climb);
	L += Ahead * F.Speed * U * Dt; L.Z += Dz;
	X.SetLocation(L); for (USkinnedMeshComponent* K : P.Parts) K->SetWorldTransform(X);
	if (P.Beh)
	{
		P.Beh->SetVar(P.Run, TEXT("TargetSpeed"), F.Speed); P.Beh->SetVar(P.Run, TEXT("DistToGoal"), F.Phase == 4 ? FVector::Dist2D(L, F.LandAt) / U : D);
		P.Beh->SetVar(P.Run, TEXT("MoveDirZ"), Dt > 0 ? Dz / U / Dt : 0); P.Beh->SetVar(P.Run, TEXT("PitchDelta"), 0); P.Beh->SetVar(P.Run, TEXT("IsOnGround"), 0);
	}
	if (M.bHostile && Me && (F.Phase == 2 || F.Phase == 3))                        // the breath (hovering too)
	{
		const FVector To = Me->GetActorLocation() - L; const float Was = F.Breath; F.Breath -= Dt;
		if (Was > 0 && F.Breath <= 0) { if (To.Size() / U <= 3500 && FVector::DotProduct(To.GetSafeNormal2D(), Ahead.GetSafeNormal2D()) > 0) Say(TEXT("shoutStart")); else F.Breath = 1; }
		else if (Was > -1 && F.Breath <= -1) { Say(TEXT("shoutRelease")); F.Breath = 6; }   // after the 1 s inhale (shout_flightinhale.hkx)
	}
	// The breath's spell lands on Voice_SpellFire_Event (OpenSky dragon-flight.md): the strongest word (last SNAM with a spell)
	// of the first SHOU in its NPC_ / RACE SPLO (xEdit SHOU SNAM: word WOOW, spell SPEL, recovery float, 12 bytes each; unproven);
	// the spell's first effect magnitude off the player's health when in front and within 3,500. ponytail: one blow per event, no
	// projectile / cone, no resist, no fire art. Knob DK_DRAGON_BREATH=0: the events only, as before.
	if (M.bHostile && Me && P.Beh && Quests && Knob(TEXT("DK_DRAGON_BREATH"), 1) != 0 && P.Run.Fired.ContainsByPredicate([&P](int32 e) { return P.Beh->EventNames.IsValidIndex(e) && P.Beh->EventNames[e] == TEXT("Voice_SpellFire_Event"); }))
	{
		static TMap<uint32, uint32> BreathOf;                                     // NPC_ -> its breath spell (0 = none)
		if (!BreathOf.Contains(M.Npc))
		{
			uint32 Sp = 0; TArray<uint32> All = Npc.Spells; All.Append(Race.Spells);
			for (uint32 S : All) if (const FRecordInfo* R = Game.Records.Find(S); R && R->Sig == TEXT("SHOU") && !Sp)
				GameFiles::ForSub(R->Raw, [&](const FString& Sg, const uint8* Bp, int32 Len) { if (Sg == TEXT("SNAM") && Len >= 8 && Rd32(Bp + 4)) Sp = Game.Global(R->Plugin, Rd32(Bp + 4)); });
			BreathOf.Add(M.Npc, Sp);
		}
		FSpell S; const FRecordInfo* Sr = Game.Records.Find(BreathOf[M.Npc]);
		const FVector To = Me->GetActorLocation() - L;
		if (Sr && GameFiles::Spell(*Sr, S) && S.Effects.Num() && To.Size() / U <= 3500 && FVector::DotProduct(To.GetSafeNormal2D(), Ahead.GetSafeNormal2D()) > 0)
		{
			Av[0] = FMath::Max(0.f, Av[0] - S.Effects[0].Magnitude);
			UE_LOG(LogDovahWorld, Display, TEXT("flight: %s breathes %s at the player (%.0f), health %.1f"), *M.Name, *Sr->Edid, S.Effects[0].Magnitude, Av[0]);
		}
	}
	return true;
}

// ---- Beast forms, NPC side (OpenSky beast-forms.md): the change scripts call Actor.SetRace (WerewolfBeastRace, DLC1VampireBeastRace,
// and back); the body is made again from the new race as any NPC's (its skin, skeleton, behaviour project; neither beast race has
// FaceGen heads), the mind kept. The new models load first, then MakeBody, as the player's body does. ponytail: the looks are the
// NPC_'s with the race swapped (outfit not unequipped by hand), no change-back idle; the player's form is the player side.
void ADovahWorld::BeastTick(FPoser& P)
{
	if (!Quests || !P.Ref || !P.Mind || P.bDead || !P.Lead || P.Rag) return;
	const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{P.Ref, -1});
	const uint32 Want = St ? St->FindRef(TEXT("race")).O.Form : 0;
	FMind& M = *P.Mind;
	if (!Want || Want == M.Race) { RaceSwaps.Remove(P.Ref); return; }
	FCell::FActorDraw* D = RaceSwaps.Find(P.Ref);
	if (!D || D->Race != Want)
	{
		FActorLooks L; FRandomStream Rs(int32(P.Ref));
		if (!GameFiles::Looks(Game, M.Npc, 1, Rs, L, Want)) { UE_LOG(LogDovahWorld, Warning, TEXT("beast form: %s: no looks for race %s, stays"), *M.Name, *Game.Records.FindRef(Want).Edid); M.Race = Want; return; }
		D = &RaceSwaps.Add(P.Ref); ActorDraw(L, *D); D->Ref = P.Ref; D->T.SetScale3D(FVector(L.Height));
		UE_LOG(LogDovahWorld, Display, TEXT("beast form: %s turns into %s (%d models)"), *M.Name, *Game.Records.FindRef(Want).Edid, D->Models.Num());
	}
	if (D->Models.ContainsByPredicate([this](const FString& X) { return !Meshes.Contains(X); })) return;   // still loading
	FCell::FActorDraw A = *D; RaceSwaps.Remove(P.Ref);
	A.T = FTransform(P.Lead->GetComponentQuat(), P.Lead->GetComponentLocation(), A.T.GetScale3D());
	FCell* C = Cells.FindByPredicate([&](const FCell& X) { return X.Key == P.Cell; });
	TArray<USceneComponent*> Loose;
	TSharedPtr<FPoser> N = MakeBody(A, P.Cell, C ? C->Parts : Loose);
	M.Race = Want;
	if (!N) { UE_LOG(LogDovahWorld, Warning, TEXT("beast form: %s: no skinned parts for the new race, old body stays"), *M.Name); return; }
	for (USkinnedMeshComponent* K : P.Parts) { if (C) C->Parts.Remove(K); K->DestroyComponent(); }
	if (P.Body) { if (C) C->Parts.Remove(P.Body); P.Body->DestroyComponent(); }
	if (P.Weapon) { P.Weapon->DestroyComponent(); P.Weapon = nullptr; }      // its nodes were the old skeleton's; the pose loop makes it again
	P.Lead = N->Lead; P.Sk = N->Sk; P.Parts = N->Parts; P.Beh = N->Beh; P.Run = N->Run; P.Mo = N->Mo; P.Body = N->Body; P.Face = N->Face; P.Footsteps = N->Footsteps;
	P.Prev.Reset(); P.Playing.Reset(); P.PrevPlay.Reset(); P.Fly = decltype(P.Fly)();
	M.bSent = false; M.SentFor = 0; M.bSpellsRead = false; M.Spells.Reset();
	UE_LOG(LogDovahWorld, Display, TEXT("beast form: %s now drawn as %s, graph %s"), *M.Name, *Game.Records.FindRef(Want).Edid, P.Beh ? TEXT("running") : TEXT("NONE"));
}

// ---- Jail (OpenSky jail.md, guard-response.md; CK wiki SendPlayerToJail - Faction, ServeTime - Game, Escape Jail; UESP Skyrim:Crime).
// The stay lives on the player's script state (jail_*), so a save keeps it. A move to a marker waits for its interior to be built
// (JailWant asks for it; JailTick places the player); a jail that never builds within 20 s is served at once (the no-door rule).
static uint32 FactSub(const FGameData& G, uint32 Fac, const TCHAR* Sub)   // a FACT FormID field the FFaction reader leaves out (PLCN, JOUT: names from OpenSky jail.md, unproven; file-relative as JAIL / STOL)
{
	uint32 O = 0;
	if (const FRecordInfo* R = G.Records.Find(Fac)) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub && L >= 4) O = G.Global(R->Plugin, Rd32(P)); });
	return O;
}
static int32 JailInt(const TMap<FString, FPapVal>& Ps, const TCHAR* K) { return Ps.FindRef(K).AsInt(); }
static void JailClear(TMap<FString, FPapVal>& Ps) { for (const TCHAR* K : {TEXT("jail_stage"), TEXT("jail_fac"), TEXT("jail_box"), TEXT("jail_outfit"), TEXT("jail_days"), TEXT("jail_gold"), TEXT("jail_goldv"), TEXT("jail_worn"), TEXT("jail_cell")}) Ps.Remove(K); }
void ADovahWorld::SendPlayerToJail(uint32 Fac, bool bRemoveInventory, bool bRealJail)   // the two flags: CK wiki names, their effect unchecked
{
	FFaction F; const FRecordInfo* Fr = Game.Records.Find(Fac);
	if (!Quests || !Fr || !GameFiles::Faction(Game, *Fr, F) || Knob(TEXT("DK_JAIL"), 1) == 0) { UE_LOG(LogDovahWorld, Display, TEXT("jail: %08X: not sent (no quests, no faction or DK_JAIL=0)"), Fac); return; }
	TMap<FString, FPapVal>& Ps = Quests->State.FindOrAdd(FPapObj{PlayerRef, -1});
	if (JailInt(Ps, TEXT("jail_stage"))) return;                                       // already in
	const int32 Nv = Bounty(Quests.Get(), Fac, false), V = Bounty(Quests.Get(), Fac, true);
	const int32 MaxDays = FMath::Max(1, FMath::RoundToInt(Gmst(Gmsts, TEXT("iCrimeMaxNumberofDaysinJail"), 7)));
	const int32 Days = FMath::Clamp((Nv + V) / FMath::Max(1, FMath::RoundToInt(Gmst(Gmsts, TEXT("iCrimeDaysInPrisonMod"), 100))), 1, MaxDays);   // one day per 100 gold, 1 to 7 (OpenSky guard-response.md)
	auto Move = [&](uint32 From, uint32 To, uint32 It, int32 N, bool bStolenFirst)   // the script side keeps the stolen marks; the engine copy follows (ponytail: no OnItemRemoved events)
	{
		const int32 Got = PapNatives::MoveItems(*Quests, From, To, It, N, false, bStolenFirst);
		if (From == PlayerRef) if (int32* C = Inventory.Find(It)) *C = FMath::Max(0, *C - Got);
	};
	TArray<uint32> Ks; Quests->ItemsOf(PlayerRef).GetKeys(Ks);
	if (F.Stolen) for (uint32 It : Ks) if (const int32 S = PapNatives::StolenCount(*Quests, PlayerRef, It)) Move(PlayerRef, F.Stolen, It, S, true);   // 1 stolen goods to STOL
	TMap<FString, FPapVal>& Fs = Quests->State.FindOrAdd(FPapObj{Fac, -1});
	Fs.Add(TEXT("crime_gold"), FPapVal::Of(0)); Fs.Add(TEXT("crime_gold_violent"), FPapVal::Of(0)); Fs.Remove(TEXT("resisting_arrest"));   // 2 bounty cleared
	CrimeReports.RemoveAll([Fac](const FCrimeReport& C) { return C.Fac == Fac; });
	Ps.Add(TEXT("jail_fac"), FPapVal::Of(int32(Fac))); Ps.Add(TEXT("jail_gold"), FPapVal::Of(Nv)); Ps.Add(TEXT("jail_goldv"), FPapVal::Of(V)); Ps.Add(TEXT("jail_days"), FPapVal::Of(Days)); Ps.Add(TEXT("jail_stage"), FPapVal::Of(1));
	++Quests->Stats.FindOrAdd(TEXT("times jailed"));
	if (Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { FQuestRun::FStory E; E.Code = TEXT("JAIL"); E.R1 = PlayerRef; E.F1 = Fac; E.V1 = float(Nv + V); Quests->StoryEvent(E); }   // at the arrest (OpenSky jail.md; data members: OpenSky's reading)
	if (Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { FQuestRun::FStory E; E.Code = TEXT("ARRT"); E.R1 = TalkingTo; E.R2 = PlayerRef; E.V1 = float(V > 0 ? 3 : 0); Quests->StoryEvent(E); }   // the player accepts the arrest (R1 the guard in the talk, 0 from a script; V1 crime type: 3 assault when violent gold is owed, else 0 steal: ours, unproven)
	const FRef* J = F.Jail ? Game.Refs.Find(F.Jail) : nullptr;
	UE_LOG(LogDovahWorld, Display, TEXT("jail: %s: %d days for %d gold (violent %d)%s"), *Fr->Edid, Days, Nv, V, J && J->Door ? TEXT("") : TEXT(", no JAIL door: served at once"));
	if (!bRealJail || !J || !J->Door) { ServeTime(); return; }
	if (const uint32 Box = bRemoveInventory ? FactSub(Game, Fac, TEXT("PLCN")) : 0)    // 4 belongings to PLCN except one lockpick
	{
		FString W; for (uint32 B : PlayerEquipped()) { W += FString::Printf(TEXT("%08X "), B); UnequipItem(B); }
		const uint32 Pick = DefaultObject(Game, "LKPK");                              // DOBJ LKPK: unproven
		Ks.Reset(); Quests->ItemsOf(PlayerRef).GetKeys(Ks);
		for (uint32 It : Ks) { const int32 N = Quests->ItemsOf(PlayerRef).FindRef(It) - (It == Pick ? 1 : 0); if (N > 0) Move(PlayerRef, Box, It, N, false); }
		Ps.Add(TEXT("jail_box"), FPapVal::Of(int32(Box))); Ps.Add(TEXT("jail_worn"), FPapVal::Of(W));
	}
	if (const uint32 Ot = FactSub(Game, Fac, TEXT("JOUT")))                           // 5 the jail outfit, worn
		if (const FRecordInfo* R = Game.Records.Find(Ot)) { FActorRec O; GameFiles::ActorRec(*R, O); for (uint32 It : O.List) { GainItem(It, 1); EquipItem(It); } Ps.Add(TEXT("jail_outfit"), FPapVal::Of(int32(Ot))); }
	Ps.Add(TEXT("jail_go"), FPapVal::Of(int32(F.Jail))); Ps.Add(TEXT("jail_go_dest"), FPapVal::Of(true)); Ps.Add(TEXT("jail_go_for"), FPapVal::Of(0.f));   // 3 through the JAIL door (JailTick)
}
bool ADovahWorld::ServeTime()                                                          // Game.ServeTime, or Yes to sServeSentenceQuestion at a bed; false = not in jail
{
	TMap<FString, FPapVal>* Pp = Quests ? Quests->State.Find(FPapObj{PlayerRef, -1}) : nullptr;
	if (!Pp || !JailInt(*Pp, TEXT("jail_stage"))) return false;
	TMap<FString, FPapVal>& Ps = *Pp;
	const uint32 Fac = uint32(JailInt(Ps, TEXT("jail_fac"))), Box = uint32(JailInt(Ps, TEXT("jail_box"))), Ot = uint32(JailInt(Ps, TEXT("jail_outfit")));
	const int32 Days = FMath::Max(1, JailInt(Ps, TEXT("jail_days"))), Gold = JailInt(Ps, TEXT("jail_gold")) + JailInt(Ps, TEXT("jail_goldv"));
	const int32 MaxDays = FMath::Max(1, FMath::RoundToInt(Gmst(Gmsts, TEXT("iCrimeMaxNumberofDaysinJail"), 7)));
	PassHours(this, Days * 24.f);                                                      // the clock forward (DovahHud.cpp, the wait menu's)
	TArray<int32> Ks; for (int32 k = 0; k < 18; ++k) if (SkillLv[k] < 100) Ks.Add(k);  // skill progress cleared: ceil(18 x days / max) skills, nearest their next level first (OpenSky's reading)
	auto Near = [&](int32 k) { const FSkill& S = SkillOf[k]; const float Need = S.ImproveMult * FMath::Pow(SkillLv[k], SkillCurve) + S.ImproveOffset; return Need > 0 ? SkillXp[k] / Need : 0.f; };
	Ks.Sort([&](int32 A, int32 B) { return Near(A) > Near(B); });
	for (int32 i = 0; i < FMath::Min(Ks.Num(), FMath::CeilToInt(18.f * Days / MaxDays)); ++i) SkillXp[Ks[i]] = 0;
	if (const FRecordInfo* R = Ot ? Game.Records.Find(Ot) : nullptr) { FActorRec O; GameFiles::ActorRec(*R, O); for (uint32 It : O.List) { UnequipItem(It); LoseItem(It, 1); } }   // the outfit taken back
	if (Box)                                                                           // belongings back, worn again
	{
		TArray<uint32> Its; Quests->ItemsOf(Box).GetKeys(Its);
		for (uint32 It : Its) { const int32 Got = PapNatives::MoveItems(*Quests, Box, PlayerRef, It, Quests->ItemsOf(Box).FindRef(It), false, false); Inventory.FindOrAdd(It) += Got; }
		TArray<FString> W; Ps.FindRef(TEXT("jail_worn")).Text().ParseIntoArrayWS(W); for (const FString& H : W) EquipItem(uint32(FParse::HexNumber(*H)));
	}
	Quests->Stats.FindOrAdd(TEXT("days jailed")) += Days;
	if (Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { FQuestRun::FStory E; E.Code = TEXT("STIJ"); E.R1 = PlayerRef; E.F1 = Fac; E.V1 = float(Gold); E.V2 = float(Days); Quests->StoryEvent(E); }
	Notice(FString::Printf(TEXT("%d %s %s"), Gold, *GsText(TEXT("sRemoveCrimeGold"), TEXT("bounty removed from")), *NameOf(Fac)));
	FFaction F; if (const FRecordInfo* Fr = Game.Records.Find(Fac)) GameFiles::Faction(Game, *Fr, F);
	JailClear(Ps);
	if (F.Jail) { Ps.Add(TEXT("jail_go"), FPapVal::Of(int32(F.Jail))); Ps.Add(TEXT("jail_go_dest"), FPapVal::Of(false)); Ps.Add(TEXT("jail_go_for"), FPapVal::Of(0.f)); }   // out, to the JAIL marker
	UE_LOG(LogDovahWorld, Display, TEXT("jail: served %d days (%d gold); out to %08X"), Days, Gold, F.Jail);
	return true;
}
void ADovahWorld::JailTick(float Dt)                                                   // the world tick: a waiting move, and escape (leaving the cell any other way)
{
	TMap<FString, FPapVal>* Pp = Quests ? Quests->State.Find(FPapObj{PlayerRef, -1}) : nullptr;
	if (!Pp) return;
	TMap<FString, FPapVal>& Ps = *Pp;
	const int32 Stage = JailInt(Ps, TEXT("jail_stage"));
	if (const uint32 Go = uint32(JailInt(Ps, TEXT("jail_go"))))
	{
		const bool bDest = Ps.FindRef(TEXT("jail_go_dest")).Truth(); const FRef* X = Game.Refs.Find(Go);
		const FRef* To = X && bDest ? Game.Refs.Find(X->Door) : X;
		const uint32 Cell = To ? To->Cell : 0; const FRecordInfo* C = Game.Records.Find(Cell);
		const uint32 Space = C && C->World == 0 ? Cell : 0;                                // interior CELL, else the open world
		const FVector3f P = !X ? FVector3f::ZeroVector : bDest ? FVector3f(X->DoorPos[0], X->DoorPos[1], X->DoorPos[2]) : FVector3f(X->Pos[0], X->Pos[1], X->Pos[2]);
		const float Yaw = !X ? 0.f : bDest ? X->DoorRot[2] : X->Rot[2];
		ACharacter* Pawn = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0));
		bool bDone = !X;
		if (X && !Space) { Cover(true); MoveRef(PlayerRef, P, Yaw); bDone = true; }
		else if (X && Pawn && Built(Space))
		{
			const FVector3f Sh = ShiftOf(Space); const float Pt[3] = {P.X + Sh.X, P.Y + Sh.Y, P.Z + Sh.Z}; const double Deg[3] = {0, 0, FMath::RadiansToDegrees(Yaw)}; double L[3], Ro[3]; GameXform::ToUE(Pt, Deg, L, Ro);
			Pawn->SetActorLocation(FVector(L[0], L[1], L[2] + Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2), false, nullptr, ETeleportType::TeleportPhysics);   // feet on the marker (as a door does, DovahSky)
			Pawn->GetCharacterMovement()->Velocity = FVector::ZeroVector;
			if (Pawn->GetController()) Pawn->GetController()->SetControlRotation(FRotator(0, Ro[1], 0));
			Cover(false); PlayerIn = Space; bDone = true;
		}
		else if (X)
		{
			JailWant = Space; const float For = Ps.FindRef(TEXT("jail_go_for")).AsFloat() + Dt; Ps.Add(TEXT("jail_go_for"), FPapVal::Of(For));
			if (For > 20.f) { UE_LOG(LogDovahWorld, Display, TEXT("jail: %s never built: %s"), *C->Edid, Stage == 1 ? TEXT("served at once") : TEXT("left where the player stands")); Ps.Remove(TEXT("jail_go")); JailWant = 0; if (Stage == 1) ServeTime(); }
			return;
		}
		Ps.Remove(TEXT("jail_go")); JailWant = 0;
		if (bDone && Stage == 1) { Ps.Add(TEXT("jail_stage"), FPapVal::Of(2)); Ps.Add(TEXT("jail_cell"), FPapVal::Of(int32(PlayerIn))); UE_LOG(LogDovahWorld, Display, TEXT("jail: in the cell %s"), *Game.Records.FindRef(PlayerIn).Edid); }   // the stay's cell: the first one the player stands in
		return;
	}
	if (Stage != 2 || PlayerIn == uint32(JailInt(Ps, TEXT("jail_cell")))) return;
	const uint32 Fac = uint32(JailInt(Ps, TEXT("jail_fac")));                          // escape: the bounty back + the escape price on the violent half (OpenSky jail.md)
	FFaction F; const FRecordInfo* Fr = Game.Records.Find(Fac); if (Fr) GameFiles::Faction(Game, *Fr, F);
	const int32 Esc = (F.Flags & 0x1000) ? FMath::RoundToInt(Gmst(Gmsts, TEXT("iCrimeGoldEscape"), 100)) : F.bCrva ? int32(F.Escape) : 0;   // Use Defaults (0x1000) as in PlayerCrime
	const int32 Nv = JailInt(Ps, TEXT("jail_gold")), V = JailInt(Ps, TEXT("jail_goldv")) + Esc;
	TMap<FString, FPapVal>& Fs = Quests->State.FindOrAdd(FPapObj{Fac, -1});
	Fs.Add(TEXT("crime_gold"), FPapVal::Of(Fs.FindRef(TEXT("crime_gold")).AsInt() + Nv));
	Fs.Add(TEXT("crime_gold_violent"), FPapVal::Of(Fs.FindRef(TEXT("crime_gold_violent")).AsInt() + V));
	Ps.Add(TEXT("crimes_escape"), FPapVal::Of(Ps.FindRef(TEXT("crimes_escape")).AsInt() + 1)); ++Quests->Stats.FindOrAdd(TEXT("jail escapes"));
	if (Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { FQuestRun::FStory E; E.Code = TEXT("ESJA"); E.R1 = PlayerRef; E.F1 = Fac; Quests->StoryEvent(E); }
	UE_LOG(LogDovahWorld, Display, TEXT("jail: escaped: owes %s %d + %d gold again (belongings stay in the chest)"), Fr ? *Fr->Edid : TEXT("?"), Nv, V);
	JailClear(Ps);
}
