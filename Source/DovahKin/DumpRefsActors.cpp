// DumpRefsActors.cpp: actors, ragdoll, behaviour graphs, navmesh, extras, enable parents and packages. Shared bits: DumpRefsParts.h.
#include "DumpRefsParts.h"

// Actor check: every ACHR + every record it reaches against xEdit's export (<lab>\actors.jsonl, xedit\export_actors.pas),
// then the Riverwood actors as the game window would draw them (pick lists rolled, seed 1) with each model found or not in the archives.
int32 TestActors(const FGameData& G, const FString& Lab, const FString& Data)
{
	TArray<FString> Rows;
	FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("actors.jsonl")));
	auto Str = [](const FString& Row, const TCHAR* K) { const FString Key = FString::Printf(TEXT("\"%s\":\""), K); const int32 A = Row.Find(Key); if (A < 0) return FString();
		return Row.Mid(A + Key.Len(), Row.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, A + Key.Len()) - A - Key.Len()); };
	auto Raw = [](const FString& Row, const TCHAR* K) { const FString Key = FString::Printf(TEXT("\"%s\":"), K); const int32 A = Row.Find(Key); return A < 0 ? FString() : Row.Mid(A + Key.Len()); };
	auto Hex = [&](const FString& Row, const TCHAR* K) { const FString V = Str(Row, K); return V.IsEmpty() ? 0u : uint32(FParse::HexNumber(*V)); };
	auto Ids = [&](const FString& Row, const TCHAR* K) { TArray<uint32> O; const FString L = Raw(Row, K); TArray<FString> P; L.Left(L.Find(TEXT("]"))).Mid(1).ParseIntoArray(P, TEXT(","));
		for (const FString& S : P) O.Add(FParse::HexNumber(*S.TrimQuotes())); O.Sort(); return O; };
	auto Sorted = [](TArray<uint32> V) { V.Sort(); return V; };
	auto Num = [](const FString& S, float Default) { return S.IsEmpty() ? Default : FCString::Atof(*S); };
	auto Near = [](float A, float B) { return FMath::Abs(A - B) <= 1e-3f * FMath::Max(1.f, FMath::Abs(B)); };
	TMap<FString, int32> Seen, Bad;
	TMap<FString, int32> Weights;   // "mine raw byte -> xEdit text"
	int32 Globals = 0;
	auto Diff = [&](const FString& Sig, bool bOk, const FString& What)
	{
		++Seen.FindOrAdd(Sig);
		if (bOk) return;
		if (++Bad.FindOrAdd(Sig) <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  %s differs: %s"), *Sig, *What);
	};
	for (const FString& Row : Rows)
	{
		const FString Sig = Str(Row, TEXT("sig"));
		const uint32 Id = Hex(Row, TEXT("id"));
		if (Sig == TEXT("ACHR"))
		{
			const FRef* R = G.Refs.Find(Id);
			if (!R) { Diff(Sig, false, Row.Left(60) + TEXT(" not read")); continue; }
			TArray<FString> P; Raw(Row, TEXT("pos")).Mid(1).ParseIntoArray(P, TEXT(","));
			TArray<FString> T; Raw(Row, TEXT("rot")).Mid(1).ParseIntoArray(T, TEXT(","));
			bool bOk = P.Num() >= 3 && T.Num() >= 3 && R->Base == Hex(Row, TEXT("base")) && R->Cell == Hex(Row, TEXT("cell")) && Near(R->Scale, Num(Str(Row, TEXT("scale")), 1))
				&& R->Flags == uint32(FCString::Atoi(*Raw(Row, TEXT("flags")))) && ((R->Flags >> 9) & 1) == uint32(FCString::Atoi(*Raw(Row, TEXT("dead"))));
			for (int32 i = 0; bOk && i < 3; ++i) bOk = FMath::Abs(R->Pos[i] - FCString::Atof(*P[i])) < 0.01f && FMath::Abs(FMath::Fmod(FMath::RadiansToDegrees(R->Rot[i]) - FCString::Atof(*T[i]) + 540.0, 360.0) - 180.0) < 0.01;   // same angle
			Diff(Sig, bOk, FString::Printf(TEXT("%s; mine base %08X cell %08X pos %.2f %.2f %.2f rot %.4f %.4f %.4f scale %.3f flags %u"), *Row, R->Base, R->Cell,
				R->Pos[0], R->Pos[1], R->Pos[2], R->Rot[0], R->Rot[1], R->Rot[2], R->Scale, R->Flags));
			continue;
		}
		const FRecordInfo* I = G.Records.Find(Id);
		FActorRec A;
		if (!I || I->Sig != Sig || !GameFiles::ActorRec(*I, A)) { Diff(Sig, false, Row.Left(80) + TEXT(" not read")); continue; }
		const FString Mine = [&]
		{
			if (Sig == TEXT("NPC_")) return FString::Printf(TEXT("race %08X skin %08X outfit %08X tpl %08X acbs %08X tflags %08X height %.4f weight %.4f"), A.Race, A.Skin, A.Outfit, A.Tpl, A.Acbs, A.TFlags, A.Height, A.Weight);
			if (Sig == TEXT("RACE")) return FString::Printf(TEXT("skin %08X arace %08X mh %.4f fh %.4f"), A.Skin, A.ArmorRace, A.MaleHeight, A.FemaleHeight);
			if (Sig == TEXT("ARMO")) return FString::Printf(TEXT("slots %08X arma %s"), A.Slots, *FString::JoinBy(Sorted(A.List), TEXT(" "), [](uint32 V) { return FString::Printf(TEXT("%08X"), V); }));
			if (Sig == TEXT("ARMA")) return FString::Printf(TEXT("race %08X races %s m %s f %s slots %08X"), A.Race, *FString::JoinBy(Sorted(A.List), TEXT(" "), [](uint32 V) { return FString::Printf(TEXT("%08X"), V); }),
				*A.Male.Replace(TEXT("\\"), TEXT("/")), *A.Female.Replace(TEXT("\\"), TEXT("/")), A.Slots);
			if (Sig == TEXT("OTFT")) return FString::Printf(TEXT("items %s"), *FString::JoinBy(Sorted(A.List), TEXT(" "), [](uint32 V) { return FString::Printf(TEXT("%08X"), V); }));
			if (Sig == TEXT("GLOB")) return FString::Printf(TEXT("value %.4f"), A.Value);
			TArray<FActorRec::FEntry> Es = A.Entries;      // xEdit sorts entries by level, then FormID
			Es.StableSort([](const FActorRec::FEntry& X, const FActorRec::FEntry& Y) { return X.Level != Y.Level ? X.Level < Y.Level : X.Id < Y.Id; });
			return FString::Printf(TEXT("chance %u flags %u global %08X e %s"), A.Chance, A.LFlags, A.Global,
				*FString::JoinBy(Es, TEXT(" "), [](const FActorRec::FEntry& E) { return FString::Printf(TEXT("%d/%08X/%d"), E.Level, E.Id, E.Count); }));
		}();
		const FString Theirs = [&]
		{
			auto J = [&](const TCHAR* K) { return FString::JoinBy(Ids(Row, K), TEXT(" "), [](uint32 V) { return FString::Printf(TEXT("%08X"), V); }); };
			if (Sig == TEXT("NPC_")) return FString::Printf(TEXT("race %08X skin %08X outfit %08X tpl %08X acbs %08X tflags %08X height %.4f weight %.4f"), Hex(Row, TEXT("race")), Hex(Row, TEXT("skin")),
				Hex(Row, TEXT("outfit")), Hex(Row, TEXT("tpl")), Hex(Row, TEXT("acbs")), Hex(Row, TEXT("tflags")),
				Num(Str(Row, TEXT("height")), 1), Num(Str(Row, TEXT("weight")), 0));
			if (Sig == TEXT("RACE")) return FString::Printf(TEXT("skin %08X arace %08X mh %.4f fh %.4f"), Hex(Row, TEXT("skin")), Hex(Row, TEXT("arace")), Num(Str(Row, TEXT("mh")), 1), Num(Str(Row, TEXT("fh")), 1));
			if (Sig == TEXT("ARMO")) return FString::Printf(TEXT("slots %08X arma %s"), Hex(Row, TEXT("slots")), *J(TEXT("arma")));
			if (Sig == TEXT("ARMA"))
			{
				Weights.FindOrAdd(FString::Printf(TEXT("%u -> '%s'"), A.WeightM, *Str(Row, TEXT("wm"))))++;
				Weights.FindOrAdd(FString::Printf(TEXT("%u -> '%s'"), A.WeightF, *Str(Row, TEXT("wf"))))++;
				return FString::Printf(TEXT("race %08X races %s m %s f %s slots %08X"), Hex(Row, TEXT("race")), *J(TEXT("races")), *Str(Row, TEXT("m")), *Str(Row, TEXT("f")),
					Hex(Row, TEXT("slots")));
			}
			if (Sig == TEXT("OTFT")) return FString::Printf(TEXT("items %s"), *J(TEXT("items")));
			if (Sig == TEXT("GLOB")) return FString::Printf(TEXT("value %.4f"), Num(Str(Row, TEXT("value")), 0));
			if (Hex(Row, TEXT("global"))) ++Globals;
			TArray<FString> E; const FString L = Raw(Row, TEXT("e")); L.Mid(1, L.Find(TEXT("]]")) ).ParseIntoArray(E, TEXT("["));
			FString Es;
			for (const FString& X : E) { TArray<FString> V; X.ParseIntoArray(V, TEXT(",")); if (V.Num() >= 3) Es += FString::Printf(TEXT("%s%d/%08X/%d"), Es.IsEmpty() ? TEXT("") : TEXT(" "), FCString::Atoi(*V[0]), uint32(FParse::HexNumber(*V[1].TrimQuotes())), FCString::Atoi(*V[2])); }
			return FString::Printf(TEXT("chance %d flags %d global %08X e %s"), FCString::Atoi(*Raw(Row, TEXT("chance"))), FCString::Atoi(*Raw(Row, TEXT("flags"))), Hex(Row, TEXT("global")), *Es);
		}();
		Diff(Sig, Mine == Theirs, FString::Printf(TEXT("%s %s: mine %s | xEdit %s"), *Sig, *I->Edid, *Mine, *Theirs));
	}
	for (const TPair<FString, int32>& S : Seen) UE_LOG(LogDumpRefs, Display, TEXT("actors: %s %d checked, %d differ"), *S.Key, S.Value, Bad.FindRef(S.Key));
	for (const TPair<FString, int32>& W : Weights) UE_LOG(LogDumpRefs, Display, TEXT("actors: ARMA weight slider byte %s: %d"), *W.Key, W.Value);
	UE_LOG(LogDumpRefs, Display, TEXT("actors: %d pick lists use a global for chance none"), Globals);

	TSet<FString> Have;                                                  // what the game window would draw: models found in the archives?
	{ TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, G.Plugins, Arcs, Where); for (const TPair<FString, int32>& W : Where) Have.Add(W.Key); }
	uint32 Tamriel = 0;
	for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) Tamriel = R.Key;
	FRandomStream Rand(1);
	int32 Actors = 0, NoLooks = 0, Missing = 0, NoHead = 0, Dead = 0, Off = 0;
	TMap<FString, int32> MissingKinds;
	for (const TPair<uint32, FRef>& It : G.Refs)
	{
		const FRef& R = It.Value;
		const FRecordInfo* B = G.Records.Find(R.Base);
		if (!B || (B->Sig != TEXT("NPC_") && B->Sig != TEXT("LVLN")) || (R.Flags & 0x20)) continue;
		++Actors;
		FActorLooks L;
		if (!GameFiles::Looks(G, R.Base, 1, Rand, L)) { ++NoLooks; continue; }
		const TArray<FString> Ms = GameFiles::ActorModels(G, L);
		for (int32 m = 0; m < Ms.Num(); ++m)
		{
			TArray<FString> Two; Ms[m].ParseIntoArray(Two, TEXT("|"));
			for (const FString& M : Two) if (!Have.Contains(M)) { ++Missing; if (m == Ms.Num() - 1) ++NoHead; else MissingKinds.FindOrAdd(M)++; }
		}
		const FRecordInfo* Cell = G.Records.Find(R.Cell);
		const FIntPoint K(FMath::FloorToInt(R.Pos[0] / 4096), FMath::FloorToInt(R.Pos[1] / 4096));
		if (!Cell || Cell->World != Tamriel || K.X < 4 || K.X > 6 || K.Y < -12 || K.Y > -10) continue;
		Dead += (R.Flags >> 9) & 1; Off += (R.Flags >> 11) & 1;
		const FActorRec Tr = [&] { FActorRec A; if (const FRecordInfo* I = G.Records.Find(L.Traits)) GameFiles::ActorRec(*I, A); return A; }();
		UE_LOG(LogDumpRefs, Display, TEXT("  Riverwood %08X %s -> %s (looks %s) race %s %s height %.3f weight %.0f at %.0f %.0f %.0f%s%s; worn %s"), R.FileForm, *B->Edid,
			*G.Records.FindRef(L.Npc).Edid, *G.Records.FindRef(L.Traits).Edid, *G.Records.FindRef(L.Race).Edid, L.bFemale ? TEXT("female") : TEXT("male"), L.Height, L.Weight,
			R.Pos[0], R.Pos[1], R.Pos[2], (R.Flags & 0x200) ? TEXT(" DEAD") : TEXT(""), (R.Flags & 0x800) ? TEXT(" DISABLED") : TEXT(""),
			*FString::JoinBy(L.Worn, TEXT(" "), [&](uint32 V) { return G.Records.FindRef(V).Edid; }));
		UE_LOG(LogDumpRefs, Display, TEXT("      skeleton %s%s"), *L.Skeleton, Have.Contains(L.Skeleton) ? TEXT("") : TEXT("   (NOT IN ARCHIVES)"));
		for (const FString& M : Ms) UE_LOG(LogDumpRefs, Display, TEXT("      %s%s"), *M, Have.Contains(M.Left(M.Find(TEXT("|")) < 0 ? M.Len() : M.Find(TEXT("|")))) ? TEXT("") : TEXT("   (NOT IN ARCHIVES)"));
	}
	MissingKinds.ValueSort([](int32 A, int32 B) { return A > B; });
	int32 Shown = 0;
	for (const TPair<FString, int32>& M : MissingKinds) if (Shown++ < 10) UE_LOG(LogDumpRefs, Display, TEXT("  missing body/armour model %s: %d"), *M.Key, M.Value);
	UE_LOG(LogDumpRefs, Display, TEXT("actors: %d placed, %d no looks, %d models not in archives (%d FaceGen heads); Riverwood: %d dead, %d disabled"), Actors, NoLooks, Missing, NoHead, Dead, Off);
	int32 BadN = 0; for (const TPair<FString, int32>& Bd : Bad) BadN += Bd.Value;
	return BadN ? 1 : 0;
}

// The race ragdoll (skeleton.hkx hkaRagdollInstance): bodies, capsules, joints; each body should sit on its animation-skeleton
// bone of the same name (model space), which also gives the physics unit (body spot / bone spot).
int32 TestRagdoll(const FString& Data, const FString& Path)
{
	FHkClasses Hk; FString E;
	if (!Hk.FromExe(FPaths::Combine(FPaths::GetPath(Data), TEXT("SkyrimSE.exe")), E)) { UE_LOG(LogDumpRefs, Error, TEXT("exe layouts: %s"), *E); return 1; }
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, {}, Arcs, Where);
	TArray<uint8> Bytes; if (const int32* A = Where.Find(Path)) Arcs[*A].Read(Path, Bytes);
	FHavok H; FHavok::FRagdoll R; TArray<FString> Names; TArray<int16> Par; TArray<FHkBone> Rest;
	if (!H.Load(Bytes, E) || !H.Skeleton(Names, Par, Rest, E)) { UE_LOG(LogDumpRefs, Error, TEXT("%s: %s"), *Path, *E); return 1; }
	const bool bOk = H.Ragdoll(Hk, R, E);
	UE_LOG(LogDumpRefs, Display, TEXT("ragdoll %s: %s; %d bodies, %d joints, ragdoll skeleton %d bones (%d rest, %d parents), animation skeleton %d bones %s"), *Path, bOk ? TEXT("read") : TEXT("NOT read"), R.Bodies.Num(), R.Joints.Num(), R.Names.Num(), R.Rest.Num(), R.Parents.Num(), Names.Num(), *E);
	auto Model = [](const TArray<int16>& P, const TArray<FHkBone>& B, int32 i) { FTransform3f X = FTransform3f::Identity; for (int32 b = i; b >= 0; b = P.IsValidIndex(b) ? P[b] : -1) X = X * FTransform3f(B[b].Q, B[b].T); return X; };
	int32 Near = 0; TArray<float> Ratio;
	for (const FHavok::FBody& Bd : R.Bodies)
	{
		const FString Bn = R.Names.IsValidIndex(Bd.Bone) ? R.Names[Bd.Bone] : FString();
		const int32 Ai = Names.IndexOfByKey(Bn.Replace(TEXT("Ragdoll_"), TEXT("")));   // ragdoll bones are the animation bones' names with "Ragdoll_" in front
		const FVector3f Bone = Ai >= 0 ? Model(Par, Rest, Ai).GetLocation() : FVector3f::ZeroVector;
		if (Ai >= 0 && Bd.T.Size() > 1e-4f) Ratio.Add(Bone.Size() / Bd.T.Size());
		const FVector3f Own = R.Rest.IsValidIndex(Bd.Bone) ? Model(R.Parents, R.Rest, Bd.Bone).GetLocation() : FVector3f::ZeroVector;
		UE_LOG(LogDumpRefs, Display, TEXT("  body %s on %s: capsule %s .. %s r %.3f, mass %.2f, at %s (turn %s); animation bone at %s, ragdoll bone at %s"), *Bd.Name, *Bn, *Bd.A.ToString(), *Bd.B.ToString(), Bd.Radius, Bd.Mass, *Bd.T.ToString(), *Bd.Q.ToString(), *Bone.ToString(), *Own.ToString());
	}
	Ratio.Sort(); const float Unit = Ratio.Num() ? Ratio[Ratio.Num() / 2] : 0;
	for (const FHavok::FBody& Bd : R.Bodies)
	{
		if (R.Rest.IsValidIndex(Bd.Bone) && FVector3f::Dist(Bd.T, Model(R.Parents, R.Rest, Bd.Bone).GetLocation()) < 0.01f) ++Near;   // on its own ragdoll-skeleton bone (rest pose)
	}
	for (const FHavok::FJoint& J : R.Joints)
		UE_LOG(LogDumpRefs, Display, TEXT("  joint %s: %s <- %s, cone %.2f, twist %.2f..%.2f, planes %.2f..%.2f, hinge %.2f..%.2f"), *J.Kind.Replace(TEXT("ConstraintData"), TEXT("")),
			R.Bodies.IsValidIndex(J.Parent) ? *R.Bodies[J.Parent].Name : TEXT("?"), R.Bodies.IsValidIndex(J.Child) ? *R.Bodies[J.Child].Name : TEXT("?"), J.Cone, J.TwistMin, J.TwistMax, J.PlaneMin, J.PlaneMax, J.HingeMin, J.HingeMax);
	UE_LOG(LogDumpRefs, Display, TEXT("ragdoll: game units (animation bone / body distance from the origin, median %.4f); %d of %d bodies on their ragdoll-skeleton bone (rest pose, within 0.01)"), Unit, Near, R.Bodies.Num());
	return bOk && Near == R.Bodies.Num() ? 0 : 1;
}

// Behavior chain check, the game's way: each RACE's behavior project (MODL after NAM3) -> hkbProjectData character files ->
// hkbCharacterData (skeleton, behavior file, clip list) -> behavior files (followed through hkbBehaviorReferenceGenerator) ->
// every hkbClipGenerator's clip. Layouts from the exe. Counts what is missing.
int32 TestBehaviors(const FGameData& G, const FString& Data)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, G.Plugins, Arcs, Where);
	FHkClasses Hk; FString E;
	if (!Hk.FromExe(FPaths::Combine(FPaths::GetPath(Data), TEXT("SkyrimSE.exe")), E)) { UE_LOG(LogDumpRefs, Error, TEXT("exe layouts: %s"), *E); return 1; }
	auto Clean = [](const FString& P) { FString S = P.ToLower().Replace(TEXT("\\"), TEXT("/")); FPaths::CollapseRelativeDirectories(S); return S.Replace(TEXT("/"), TEXT("\\")); };
	auto Load = [&](const FString& P, FHavok& H) { TArray<uint8> Bytes; FString Er; const int32* A = Where.Find(P); return A && Arcs[*A].Read(P, Bytes) && H.Load(Bytes, Er); };
	FHkAnimData Ad;                                                      // clip ids + root motion (animationdatasinglefile.txt)
	{
		TArray<uint8> Bytes; const FString Af = TEXT("meshes\\animationdatasinglefile.txt"); const int32* A = Where.Find(Af);
		const bool bAd = A && Arcs[*A].Read(Af, Bytes) && Ad.Load(Bytes, E);
		int32 Clips = 0, Motions = 0, Moving = 0, Turns = 0, NotZ = 0; for (const TPair<FString, FHkAnimData::FProject>& It : Ad.Projects) { for (const auto& C2 : It.Value.ClipId) Clips += C2.Value.Num(); Motions += It.Value.Motion.Num(); for (const auto& Mo : It.Value.Motion) { Moving += Mo.Value.Move.Num() > 1 || (Mo.Value.Move.Num() == 1 && FVector3f(Mo.Value.Move[0]).Size() > 0.01f); for (const FQuat4f& Q : Mo.Value.Turn) { ++Turns; NotZ += FMath::Abs(Q.X) > 0.001f || FMath::Abs(Q.Y) > 0.001f; } } }
		UE_LOG(LogDumpRefs, Display, TEXT("animation data: %s; %d projects, %d clip names, %d motions (%d that move); %d turn keys, %d with an x or y part"), bAd ? TEXT("read to the end") : *E, Ad.Projects.Num(), Clips, Motions, Moving, Turns, NotZ);
	}
	int32 IdOk = 0, IdBad = 0, IdNone = 0, IdByName = 0;
	TMap<FString, TArray<FString>> Projects;                             // project -> races (EDID, sex)
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
	{
		if (R.Value.Sig != TEXT("RACE")) continue;
		FActorRec A; GameFiles::ActorRec(R.Value, A);
		if (!A.MaleBehavior.IsEmpty()) Projects.FindOrAdd(TEXT("meshes\\") + Clean(A.MaleBehavior)).Add(R.Value.Edid + TEXT(" m"));
		if (!A.FemaleBehavior.IsEmpty()) Projects.FindOrAdd(TEXT("meshes\\") + Clean(A.FemaleBehavior)).Add(R.Value.Edid + TEXT(" f"));
	}
	int32 TotProj = 0, ProjMissing = 0, TotChar = 0, CharMissing = 0, TotBeh = 0, BehMissing = 0, TotClipGen = 0, ClipNotListed = 0, ListedMissing = 0, TotListed = 0, ClipFileMissing = 0;
	TMap<FString, int32> NodeKinds;
	TArray<FString> Ps; Projects.GetKeys(Ps); Ps.Sort();
	for (const FString& P : Ps)
	{
		++TotProj;
		FHavok Pj;
		if (!Load(P, Pj)) { ++ProjMissing; UE_LOG(LogDumpRefs, Display, TEXT("  project %s NOT READ (%d races)"), *P, Projects[P].Num()); continue; }
		const FString Dir = FPaths::GetPath(P) + TEXT("\\");
		const TArray<FHkRef> PD = Pj.ObjectsOf(TEXT("hkbProjectData"));
		const FHkRef PS = PD.Num() ? Pj.Ref(Hk, PD[0], TEXT("stringData")) : FHkRef();
		for (const FString& Ch : Pj.Strs(Hk, PS, TEXT("characterFilenames")))
		{
			++TotChar;
			FHavok Cf;
			if (!Load(Clean(Dir + Ch), Cf)) { ++CharMissing; UE_LOG(LogDumpRefs, Display, TEXT("  character %s%s NOT READ"), *Dir, *Clean(Ch)); continue; }
			const TArray<FHkRef> CD = Cf.ObjectsOf(TEXT("hkbCharacterData"));
			const FHkRef CS = CD.Num() ? Cf.Ref(Hk, CD[0], TEXT("stringData")) : FHkRef();
			TArray<FString> Listed = Cf.Strs(Hk, CS, TEXT("animationNames"));
			TSet<FString> ListedSet, ListedName; for (const FString& L : Listed) { ListedSet.Add(Clean(L)); ListedName.Add(FPaths::GetCleanFilename(Clean(L))); ++TotListed; ListedMissing += !Where.Contains(Clean(Dir + L)); }
			int32 SameName = 0;
			const FHkAnimData::FProject* Pd = Ad.Projects.Find(FPaths::GetBaseFilename(P).ToLower());
			TArray<FString> Queue = {Clean(Cf.Str(Hk, CS, TEXT("behaviorFilename")))}; TSet<FString> Seen;
			int32 Gens = 0, NotListed = 0, Files = 0; TSet<FString> Clips;
			while (Queue.Num())
			{
				const FString Bf = Queue.Pop();
				if (Bf.IsEmpty() || Seen.Contains(Bf)) continue;
				Seen.Add(Bf); ++TotBeh; ++Files;
				FHavok Bh;
				if (!Load(Clean(Dir + Bf), Bh)) { ++BehMissing; UE_LOG(LogDumpRefs, Display, TEXT("  behavior %s%s NOT READ"), *Dir, *Bf); continue; }
				for (const FString& K : Bh.Classes) NodeKinds.FindOrAdd(K)++;
				for (const FHkRef& R : Bh.ObjectsOf(TEXT("hkbBehaviorReferenceGenerator"))) Queue.Add(Clean(Bh.Str(Hk, R, TEXT("behaviorName"))));
				for (const FHkRef& R : Bh.ObjectsOf(TEXT("hkbClipGenerator")))
				{
					const FString A = Clean(Bh.Str(Hk, R, TEXT("animationName")));
					++Gens; Clips.Add(A);
					const TArray<int32>* Ids = Pd ? Pd->ClipId.Find(Bh.Str(Hk, R, TEXT("name")).ToLower()) : nullptr;   // check: clip id = index in the character's animation list
					const int32* Id = nullptr;
					if (Ids) for (const int32& I : *Ids) if (Listed.IsValidIndex(I) && Clean(Listed[I]) == A) Id = &I;
					if (Ids && !Id) for (const int32& I : *Ids) if (Listed.IsValidIndex(I) && FPaths::GetCleanFilename(Clean(Listed[I])) == FPaths::GetCleanFilename(A)) { Id = &I; ++IdByName; }
					if (!Ids) ++IdNone;
					else if (Id) ++IdOk;
					else if (++IdBad <= 5) UE_LOG(LogDumpRefs, Display, TEXT("    clip %s ids %s: list has %s, clip plays %s"), *Bh.Str(Hk, R, TEXT("name")), *FString::JoinBy(*Ids, TEXT(","), [](int32 I) { return FString::FromInt(I); }), Listed.IsValidIndex((*Ids)[0]) ? *Listed[(*Ids)[0]] : TEXT("-"), *A);
					if (Id && P.EndsWith(TEXT("defaultmale.hkx")) && Bh.Str(Hk, R, TEXT("name")) == TEXT("MT_WalkForward"))
						if (const FHkAnimData::FMotion* Mo = Pd->Motion.Find(*Id))
							UE_LOG(LogDumpRefs, Display, TEXT("    MT_WalkForward id %d (%s): %.4f s, %d move keys, last %s, %d turn keys"), *Id, *A, Mo->Dur, Mo->Move.Num(), Mo->Move.Num() ? *Mo->Move.Last().ToString() : TEXT("-"), Mo->Turn.Num());
					if (ListedSet.Contains(A)) continue;
					SameName += ListedName.Contains(FPaths::GetCleanFilename(A));
					if (++NotListed <= 3) UE_LOG(LogDumpRefs, Display, TEXT("    not in list: %s"), *A);
				}
			}
			int32 NoFile = 0; for (const FString& A : Clips) if (!Where.Contains(Clean(Dir + A)) && ++NoFile <= 3) UE_LOG(LogDumpRefs, Display, TEXT("    no file: %s%s"), *Dir, *A);
			TotClipGen += Gens; ClipNotListed += NotListed; ClipFileMissing += NoFile;
			UE_LOG(LogDumpRefs, Display, TEXT("  %s: character %s, skeleton %s, %d behavior files, %d clip players (%d clips, %d not in the character's list (%d of them by file name), %d not in archives); list %d clips; races %s"),
				*P, *Cf.Str(Hk, CS, TEXT("name")), *Cf.Str(Hk, CS, TEXT("rigName")), Files, Gens, Clips.Num(), NotListed, SameName, NoFile, Listed.Num(), *FString::Join(Projects[P], TEXT(", ")).Left(200));
		}
	}
	UE_LOG(LogDumpRefs, Display, TEXT("clip ids: %d point at the clip's own animation in the character list (%d of them by file name only), %d do not, %d clip names not in the animation data"), IdOk, IdByName, IdBad, IdNone);
	UE_LOG(LogDumpRefs, Display, TEXT("behaviors: %d projects (%d not read), %d characters (%d not read), %d behavior files (%d not read), %d clip players (%d not in their character list, %d clip files missing), character lists %d clips (%d missing)"),
		TotProj, ProjMissing, TotChar, CharMissing, TotBeh, BehMissing, TotClipGen, ClipNotListed, ClipFileMissing, TotListed, ListedMissing);
	TMap<FString, int32> NotRun; int32 BuildFail = 0;                    // gap list: what FHkBehavior reads but does not run, over every race's graph
	for (const FString& P : Ps)
	{
		FHkBehavior B; FString Er;
		if (!B.Load(P, [&](const FString& F, TArray<uint8>& Out) { const int32* A = Where.Find(Clean(F)); return A && Arcs[*A].Read(Clean(F), Out); }, Hk, Er)) { ++BuildFail; continue; }
		for (const TPair<FString, int32>& N : B.Notes) NotRun.FindOrAdd(N.Key) += N.Value;
	}
	NotRun.ValueSort([](int32 A, int32 B) { return A > B; });
	UE_LOG(LogDumpRefs, Display, TEXT("behavior graphs: %d of %d built; %d kinds read but not run"), Ps.Num() - BuildFail, Ps.Num(), NotRun.Num());
	for (const TPair<FString, int32>& N : NotRun) UE_LOG(LogDumpRefs, Display, TEXT("  not run: %s %d"), *N.Key, N.Value);
	NodeKinds.ValueSort([](int32 A, int32 B) { return A > B; });
	for (const TPair<FString, int32>& N : NodeKinds) UE_LOG(LogDumpRefs, Display, TEXT("  class in behavior files: %s %d"), *N.Key, N.Value);
	return 0;
}

// Navmesh check: every NAVM against xEdit's export (<lab>\navmesh.txt, xedit\export_navmesh.pas): part counts for all,
// raw vertex / triangle bytes, edge links, door triangles and grid for the Riverwood cells xEdit dumps in full.
int32 TestNavmesh(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("navmesh.txt")))) { UE_LOG(LogDumpRefs, Error, TEXT("no navmesh.txt")); return 1; }
	auto Hex = [](const void* P, int32 N) { TArray<FString> B; for (int32 i = 0; i < N; ++i) B.Add(FString::Printf(TEXT("%02X"), ((const uint8*)P)[i])); return FString::Join(B, TEXT(" ")); };
	auto IdIn = [](const FString& V) { const int32 c = V.Find(TEXT(":")); return c >= 0 ? uint32(FParse::HexNumber(*V.Mid(c + 1, 8))) : 0u; };
	int32 Theirs = 0, Missing = 0, Empty = 0, CountOk = 0, CountBad = 0, ValOk = 0, ValBad = 0, Door = 0;
	TMap<uint32, FString> LinkTypes; TSet<uint32> Seen;
	const FNavmesh* M = nullptr; uint32 Id = 0; TArray<FNavmesh::FDoor> Doors;   // xEdit lists door triangles sorted by triangle
	auto Bad = [&](const FString& What) { if (++ValBad <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  %08X %s"), Id, *What); };
	for (const FString& R : Rows)
	{
		if (R.StartsWith(TEXT("NAVM ")))
		{
			++Theirs; Door = 0;
			Id = uint32(FParse::HexNumber(*R.Mid(5, 8))); Seen.Add(Id);
			M = G.Navmesh.Find(Id);
			if (!M && R.EndsWith(TEXT("|"))) { ++Empty; continue; }   // no NVNM in xEdit either (deleted)
			if (M) { Doors = M->Doors; Doors.Sort([](const FNavmesh::FDoor& A, const FNavmesh::FDoor& B) { return A.Tri < B.Tri; }); }
			if (!M) { if (++Missing <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  %08X not read"), Id); continue; }
			int32 V = 0, T = 0, L = 0, D = 0;
			FParse::Value(*R, TEXT("Vertices="), V); FParse::Value(*R, TEXT("Triangles="), T); FParse::Value(*R, TEXT("Links="), L); FParse::Value(*R, TEXT("Door Triangles="), D);
			if (V == M->Verts.Num() && T == M->Tris.Num() && L == M->Links.Num() && D == M->Doors.Num()) ++CountOk;
			else if (++CountBad <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  %08X xEdit %d/%d/%d/%d, mine %d/%d/%d/%d"), Id, V, T, L, D, M->Verts.Num(), M->Tris.Num(), M->Links.Num(), M->Doors.Num());
			continue;
		}
		if (!M) continue;
		FString K, Val;
		if (!R.TrimStart().Split(TEXT("="), &K, &Val)) continue;
		int32 i = -1;
		auto Num = [&](const TCHAR* Tag) { const int32 a = K.Find(Tag); if (a < 0) return false; i = FCString::Atoi(*K.Mid(a + FCString::Strlen(Tag))); return true; };
		if (K.Contains(TEXT("/Vertices/")) && Num(TEXT("Vertex #")))
		{ if (M->Verts.IsValidIndex(i) && Hex(&M->Verts[i], 12) == Val) ++ValOk; else Bad(K + TEXT(" ") + Val); }
		else if (K.Contains(TEXT("/Triangles/")) && Num(TEXT("Triangle #")))
		{
			if (!M->Tris.IsValidIndex(i)) { Bad(K); continue; }
			const FNavmesh::FTri& T = M->Tris[i]; uint8 B[16];
			for (int k = 0; k < 3; ++k) { FMemory::Memcpy(B + 2 * k, &T.V[k], 2); FMemory::Memcpy(B + 6 + 2 * k, &T.E[k], 2); }
			FMemory::Memcpy(B + 12, &T.Flags, 2); FMemory::Memcpy(B + 14, &T.Cover, 2);
			if (Hex(B, 16) == Val) ++ValOk; else Bad(K + TEXT(" mine ") + Hex(B, 16) + TEXT(" xEdit ") + Val);
		}
		else if (Num(TEXT("Edge Link #")) && M->Links.IsValidIndex(i))
		{
			const FNavmesh::FLink& Lk = M->Links[i];
			if (K.EndsWith(TEXT("/Type"))) { FString& Name = LinkTypes.FindOrAdd(Lk.Type); if (Name.IsEmpty()) Name = Val; if (Name == Val) ++ValOk; else Bad(FString::Printf(TEXT("link type %u = %s and %s"), Lk.Type, *Name, *Val)); }
			else if (K.EndsWith(TEXT("/Navmesh"))) { if (IdIn(Val) == Lk.Mesh) ++ValOk; else Bad(FString::Printf(TEXT("link %d mesh mine %08X xEdit %s"), i, Lk.Mesh, *Val.Left(16))); }
			else if (K.EndsWith(TEXT("/Triangle"))) { if (FCString::Atoi(*Val) == Lk.Tri) ++ValOk; else Bad(FString::Printf(TEXT("link %d triangle mine %d xEdit %s"), i, Lk.Tri, *Val)); }
		}
		else if (K.Contains(TEXT("/Door Triangle/")))
		{
			const bool bTri = K.EndsWith(TEXT("/Triangle before door"));
			const int32 d = bTri ? Door++ : Door - 1;
			if (!Doors.IsValidIndex(d)) { Bad(K); continue; }
			if (bTri) { if (FCString::Atoi(*Val) == Doors[d].Tri) ++ValOk; else Bad(FString::Printf(TEXT("door %d triangle mine %d xEdit %s"), d, Doors[d].Tri, *Val)); }
			else if (K.EndsWith(TEXT("/Door"))) { if (IdIn(Val) == Doors[d].Ref) ++ValOk; else Bad(FString::Printf(TEXT("door %d ref mine %08X xEdit %s"), d, Doors[d].Ref, *Val.Left(16))); }
		}
		else if (K.EndsWith(TEXT("/Grid X"))) { if (FCString::Atoi(*Val) == M->Grid.X) ++ValOk; else Bad(TEXT("grid x ") + Val); }
		else if (K.EndsWith(TEXT("/Grid Y"))) { if (FCString::Atoi(*Val) == M->Grid.Y) ++ValOk; else Bad(TEXT("grid y ") + Val); }
	}
	int32 Extra = 0; for (const TPair<uint32, FNavmesh>& It : G.Navmesh) Extra += !Seen.Contains(It.Key);
	int32 Share = 0, NoShare = 0, LinkOk = 0, LinkBadIdx = 0, LinkNoMesh = 0, Back = 0, NoBack = 0, Open = 0;   // edges: edge k = verts k, k+1; flag bit k = a link edge
	for (const TPair<uint32, FNavmesh>& It : G.Navmesh)
		for (int32 t = 0; t < It.Value.Tris.Num(); ++t)
			for (int32 k = 0; k < 3; ++k)
			{
				const FNavmesh::FTri& T = It.Value.Tris[t];
				const uint16 A = T.V[k], B = T.V[(k + 1) % 3];
				if (T.Flags & (1 << k))
				{
					if (!It.Value.Links.IsValidIndex(T.E[k])) { ++LinkBadIdx; continue; }
					const FNavmesh::FLink& L = It.Value.Links[T.E[k]];
					const FNavmesh* O = G.Navmesh.Find(L.Mesh);
					if (!O || !O->Tris.IsValidIndex(L.Tri)) { ++LinkNoMesh; continue; }
					++LinkOk;
					bool bBack = false; const FNavmesh::FTri& U = O->Tris[L.Tri];
					for (int32 j = 0; j < 3; ++j) if ((U.Flags & (1 << j)) && O->Links.IsValidIndex(U.E[j]) && O->Links[U.E[j]].Mesh == It.Key && O->Links[U.E[j]].Tri == t) bBack = true;
					bBack ? ++Back : ++NoBack;
				}
				else if (T.E[k] < 0) ++Open;
				else if (It.Value.Tris.IsValidIndex(T.E[k]))
				{
					const FNavmesh::FTri& U = It.Value.Tris[T.E[k]];
					auto Has = [&U](uint16 V) { return U.V[0] == V || U.V[1] == V || U.V[2] == V; };
					Has(A) && Has(B) ? ++Share : ++NoShare;
				}
				else ++NoShare;
			}
	{                                                                    // path check: Riverwood (cell 4,-12) to Riverwood04 (5,-12) and to Whiterun's gate area
		FNavGraph Nav; Nav.Build(G);
		const FNavmesh* A = G.Navmesh.Find(0x0008FFFE); const FNavmesh* B = G.Navmesh.Find(0x000D6989);
		if (A && B)
		{
			const FVector3f From = Nav.Centre(0x0008FFFE, 0), To = Nav.Centre(0x000D6989, 0);
			TArray<FVector3f> Pts; int32 Vis = 0; const double T0 = FPlatformTime::Seconds();
			const bool bOk = Nav.Path(A->World, From, To, Pts, &Vis);
			float Len = 0; for (int32 i = 1; i < Pts.Num(); ++i) Len += FVector3f::Dist(Pts[i - 1], Pts[i]);
			UE_LOG(LogDumpRefs, Display, TEXT("navmesh path %s -> %s: %s, %d points, length %.0f units (straight %.0f), %d triangles looked at, %.1f ms"), *From.ToString(), *To.ToString(),
				bOk ? TEXT("found") : TEXT("NOT found"), Pts.Num(), Len, FVector3f::Dist(From, To), Vis, (FPlatformTime::Seconds() - T0) * 1000);
		}
	}
	UE_LOG(LogDumpRefs, Display, TEXT("navmesh edges: neighbours share the edge's two points %d, do not %d; open edges %d; link edges %d (bad index %d, target missing %d), linked back %d, not %d"),
		Share, NoShare, Open, LinkOk, LinkBadIdx, LinkNoMesh, Back, NoBack);
	TArray<FString> Types; for (const TPair<uint32, FString>& It : LinkTypes) Types.Add(FString::Printf(TEXT("%u=%s"), It.Key, *It.Value));
	UE_LOG(LogDumpRefs, Display, TEXT("navmesh: xEdit %d, mine %d (%d not read to the end, %d xEdit has not); counts match %d, differ %d, not read %d, deleted (no geometry in xEdit) %d; Riverwood values match %d, differ %d; link types %s"),
		Theirs, G.Navmesh.Num(), G.NavmeshBad, Extra, CountOk, CountBad, Missing, Empty, ValOk, ValBad, *FString::Join(Types, TEXT(", ")));
	return 0;
}

// -Extras: the v5.31 readers (REFR XLIG / XAPR / patrol / small refs, MO*S texture swaps, DEST, FURN, CELL extras, REGN music + sounds).
// Bad = a list that does not read to its own count, or a FormID it holds that no record has (load order applied). Values are xEdit's layouts.
int32 TestExtras(const FGameData& G)
{
	int32 Bad = 0;
	int32 Engine = 0;   // FormIDs under 0x800 of the first master: the engine's own forms (made by the exe, in no file; UESP "Form ID"), counted, not bad
	auto Miss = [&](uint32 Id, const TCHAR* What, uint32 From) { if (!Id || G.Records.Contains(Id) || G.Refs.Contains(Id)) return; if (Id < 0x800) { ++Engine; return; } if (++Bad <= 20) UE_LOG(LogDumpRefs, Warning, TEXT("  extras bad: %s %08X in %08X: no such record"), What, Id, From); };
	int32 Lig = 0, Apr = 0, Pat = 0, Tnm = 0, Lrl = 0, Ezn = 0, Lcm = 0; int32 Shown = 0;
	for (const TPair<uint32, FRef>& It : G.Refs)
	{
		const FRef& R = It.Value; if (R.Flags & 0x20) continue;
		Lig += R.bLig; Apr += R.ActivateParents.Num() > 0; Pat += R.Patrol.Num() > 0; Tnm += R.TeleportMsg != 0; Lrl += R.LocRef != 0; Ezn += R.Zone != 0; Lcm += R.LevelMod >= 0;
		for (const TPair<uint32, float>& A : R.ActivateParents) Miss(A.Key, TEXT("activate parent"), It.Key);
		for (const FRef::FPatrol& P : R.Patrol) { Miss(P.IdleAnim, TEXT("patrol idle"), It.Key); if (P.TopicType == 0) Miss(P.Topic, TEXT("patrol topic"), It.Key); }
		Miss(R.TeleportMsg, TEXT("XTNM"), It.Key); Miss(R.LocRef, TEXT("XLRL"), It.Key); Miss(R.Zone, TEXT("XEZN"), It.Key);
		if (R.bLig && Shown++ < 5) UE_LOG(LogDumpRefs, Display, TEXT("  XLIG %08X %s: FOV %+.1f fade %+.2f end cap %.0f shadow bias %.2f"), It.Key, *G.Records.FindRef(R.Base).Edid, R.Lig[0], R.Lig[1], R.Lig[2], R.Lig[3]);
	}
	UE_LOG(LogDumpRefs, Display, TEXT("extras refs: XLIG %d, activate parents %d (children lists %d), patrol %d, XTNM %d, XLRL %d, XEZN %d, XLCM %d"), Lig, Apr, G.ActivateChildren.Num(), Pat, Tnm, Lrl, Ezn, Lcm);
	TMap<FString, int32> Alt, Dest, Stages; int32 Furn = 0, Marks = 0, Bench = 0, CellN = 0, Music = 0, Sounds = 0; Shown = 0;
	for (const TPair<uint32, FRecordInfo>& It : G.Records)
	{
		const FRecordInfo& R = It.Value;
		for (const TCHAR* Sub : {TEXT("MODS"), TEXT("MO2S"), TEXT("MO3S"), TEXT("MO4S"), TEXT("MO5S")})
		{
			int32 Want = -1; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub && L >= 4) { int32 C; FMemory::Memcpy(&C, P, 4); Want = C; } });
			if (Want < 0) continue;
			const TArray<FAltTexture> A = GameFiles::AltTextures(G, R, Sub);
			if (A.Num() != Want && ++Bad <= 20) UE_LOG(LogDumpRefs, Warning, TEXT("  extras bad: %s %s %08X read %d of %d swaps"), *R.Sig, Sub, It.Key, A.Num(), Want);
			Alt.FindOrAdd(R.Sig + TEXT(" ") + Sub) += A.Num();
			for (const FAltTexture& T : A) { Miss(T.Txst, TEXT("swap TXST"), It.Key); if (Shown++ < 3) UE_LOG(LogDumpRefs, Display, TEXT("  swap %s %s: part '%s' #%d -> %s"), *R.Edid, Sub, *T.Shape, T.Index, T.Tex.Num() ? *T.Tex[0] : TEXT("-")); }
		}
		FDestructible D;
		if (GameFiles::Destructible(G, R, D))
		{
			++Dest.FindOrAdd(R.Sig); Stages.FindOrAdd(R.Sig) += D.Stages.Num();
			if (D.Stages.Num() != D.Count && ++Bad <= 20) UE_LOG(LogDumpRefs, Warning, TEXT("  extras bad: %s %08X DEST says %d stages, read %d"), *R.Sig, It.Key, D.Count, D.Stages.Num());
			for (const FDestructible::FStage& S : D.Stages) { Miss(S.Explosion, TEXT("DSTD explosion"), It.Key); Miss(S.Debris, TEXT("DSTD debris"), It.Key); }
		}
		FFurniture F;
		if (GameFiles::Furniture(R, F)) { ++Furn; Marks += F.Markers.Num(); Bench += F.Bench != 0; }
		FCellExtra C;
		if (GameFiles::CellExtra(R, C) && (C.Acoustic | C.Music | C.SkyRegion | C.LockList | C.Zone)) { ++CellN; for (uint32 Id : {C.Acoustic, C.Music, C.SkyRegion, C.LockList, C.Zone}) Miss(Id, TEXT("cell extra"), It.Key); }
		FRegion Rg;
		if (R.Sig == TEXT("REGN") && GameFiles::Region(R, Rg)) for (const FRegionData& E : Rg.Entries)
		{
			if (E.Music) { ++Music; Miss(E.Music, TEXT("RDMO"), It.Key); }
			for (const FRegionSound& S : E.Sounds) { ++Sounds; Miss(S.Sound, TEXT("RDSA"), It.Key); }
			for (const FWeatherPick& W : E.Weathers) Miss(W.Weather, TEXT("RDWT"), It.Key);
		}
	}
	{ int32 Lights = 0, NotOne = 0; float Lo = FLT_MAX, Hi = 0; FLight Li;   // LIGH falloff exponent: the game's light sum does not use it (v5.32), so how many lights it changes
	  for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Sig == TEXT("LIGH") && GameFiles::Light(It.Value, Li)) { ++Lights; NotOne += !FMath::IsNearlyEqual(Li.Falloff, 1.f); Lo = FMath::Min(Lo, Li.Falloff); Hi = FMath::Max(Hi, Li.Falloff); }
	  UE_LOG(LogDumpRefs, Display, TEXT("extras lights: %d LIGH, %d with a falloff exponent other than 1 (%.2f .. %.2f)"), Lights, NotOne, Lo, Hi); }
	for (const TPair<FString, int32>& A : Alt) UE_LOG(LogDumpRefs, Display, TEXT("  swaps %s %d"), *A.Key, A.Value);
	for (const TPair<FString, int32>& D : Dest) UE_LOG(LogDumpRefs, Display, TEXT("  destructible %s %d (%d stages)"), *D.Key, D.Value, Stages.FindRef(D.Key));
	UE_LOG(LogDumpRefs, Display, TEXT("extras records: FURN %d (%d markers, %d workbenches), cells with extras %d, region music %d, region sounds %d"), Furn, Marks, Bench, CellN, Music, Sounds);
	UE_LOG(LogDumpRefs, Display, TEXT("extras: %d bad; %d links to engine forms (under 0x800)"), Bad, Engine);
	return Bad ? 1 : 0;
}

// Enable state at a new game (GameFiles::StartsOn): counts for the open world, then each Riverwood ref (cells 4..6, -12..-10)
// that has an enable parent or its own disabled flag, to compare with the game (Papyrus IsDisabled on the same FormIDs).
int32 TestEnable(const FGameData& G)
{
	uint32 Tamriel = 0;
	for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) Tamriel = R.Key;
	int32 Own = 0, ByParent = 0, OnByOpposite = 0, Kids = 0;
	for (const TPair<uint32, FRef>& It : G.Refs)
	{
		const FRef& R = It.Value; const FRecordInfo* Cell = G.Records.Find(R.Cell);
		if ((R.Flags & 0x20) || !Cell || Cell->World != Tamriel) continue;
		const bool bOn = GameFiles::StartsOn(G, R);
		Kids += R.Parent != 0; Own += (R.Flags & 0x800) != 0;
		ByParent += !bOn && !(R.Flags & 0x800);
		OnByOpposite += bOn && R.Parent && (R.ParentFlags & 1);
		const FIntPoint K(FMath::FloorToInt(R.Pos[0] / 4096), FMath::FloorToInt(R.Pos[1] / 4096));
		if (K.X < 4 || K.X > 6 || K.Y < -12 || K.Y > -10 || (!R.Parent && !(R.Flags & 0x800))) continue;
		const FRef* P = G.Refs.Find(R.Parent);
		UE_LOG(LogDumpRefs, Display, TEXT("  enable %08X %s%s parent %08X %s%s%s -> %s"), R.Form, *G.Records.FindRef(R.Base).Edid, (R.Flags & 0x800) ? TEXT(" DISABLED") : TEXT(""),
			R.Parent, P ? *G.Records.FindRef(P->Base).Edid : TEXT("-"), P && (P->Flags & 0x800) ? TEXT(" DISABLED") : TEXT(""), (R.ParentFlags & 1) ? TEXT(" opposite") : TEXT(""), bOn ? TEXT("on") : TEXT("off"));
	}
	UE_LOG(LogDumpRefs, Display, TEXT("enable: Tamriel refs with an enable parent %d, own disabled flag %d; off by their parent only %d; on by 'opposite of parent' %d"), Kids, Own, ByParent, OnByOpposite);
	return 0;
}

// AI packages vs xEdit (export_packages.pas -> <lab>\packages.txt): every value xEdit shows for the compared fields, per
// field in order. Names xEdit gives to numbers (enums, flag bits) are learned from the data and must stay one-to-one.
int32 TestPackages(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("packages.txt")))) { UE_LOG(LogDumpRefs, Error, TEXT("no packages.txt")); return 1; }
	struct FBlock { FString Head; TArray<TPair<FString, FString>> V; };
	TArray<FBlock> Blocks;
	for (const FString& R : Rows)
	{
		if (!R.StartsWith(TEXT("  /"))) { Blocks.AddDefaulted_GetRef().Head = R; continue; }
		if (Blocks.IsEmpty()) continue;
		FString P, V; R.Mid(2).Split(TEXT("="), &P, &V);
		Blocks.Last().V.Add({P, V});
	}
	auto IdIn = [](const FString& V) -> int64 { const int32 b = V.Find(TEXT("[")); if (b < 0) return -1; const int32 e = V.Find(TEXT("]"), ESearchCase::CaseSensitive, ESearchDir::FromStart, b);
		FString In = V.Mid(b + 1, e - b - 1); int32 c; if (In.FindChar(':', c)) In = In.Mid(c + 1); return int64(FParse::HexNumber(*In)); };
	auto IsInt = [](const FString& V) { if (V.IsEmpty()) return false; for (int32 i = 0; i < V.Len(); ++i) if (!FChar::IsDigit(V[i]) && !(i == 0 && V[i] == '-')) return false; return true; };
	auto Bytes4 = [](uint32 X) { return FString::Printf(TEXT("%02X %02X %02X %02X"), X & 0xFF, (X >> 8) & 0xFF, (X >> 16) & 0xFF, X >> 24); };

	enum class EK { Text, Int, Float, Id, Enum, Flags, Param, Hex, Bool };
	struct FMine { EK K; int64 Raw = 0; double F = 0; uint32 Id = 0; FString Text, Key; };
	TMap<FString, TMap<int64, FString>> Enums;                       // learned: key -> raw -> xEdit name
	struct FFlagSeen { int64 Raw; TArray<FString> Names; };
	TMap<FString, TArray<FFlagSeen>> FlagsSeen;
	const TSet<FString> FlagPaths = {TEXT("/PKDT - Pack Data/General Flags"), TEXT("/PKDT - Pack Data/Interrupt Flags"), TEXT("/Procedure Tree/Branches/Branch/PRCB - Root/Flags"),
		TEXT("/Procedure Tree/Branches/Branch/FNAM - Flags"), TEXT("/Data Inputs/Data Input/PNAM - Flags")};
	int32 Ok = 0, Differ = 0, Packs = 0, NotRead = 0; TMap<FString, int32> OkBy; TSet<FString> Uncompared; FString Who;
	auto Bad = [&](const FString& What) { if (++Differ <= 25) UE_LOG(LogDumpRefs, Display, TEXT("  %s: %s"), *Who, *What); };
	auto Same = [&](const FString& Path, const FMine& M, const FString& X) -> bool
	{
		switch (M.K)
		{
		case EK::Text: return X == M.Text;
		case EK::Int: return IsInt(X) && FCString::Atoi64(*X) == M.Raw;
		case EK::Float: return FMath::IsNearlyEqual(FCString::Atod(*X), M.F, FMath::Max(1e-6, FMath::Abs(M.F) * 1e-6));
		case EK::Id: return IdIn(X) == int64(M.Id);
		case EK::Hex: return FParse::HexNumber(*X) == M.Raw;
		case EK::Bool: return X == TEXT("True") ? M.Raw == 1 : X == TEXT("False") ? M.Raw == 0 : IsInt(X) && FCString::Atoi64(*X) == M.Raw;
		case EK::Flags:
		{
			TArray<FString> Names; X.ParseIntoArray(Names, TEXT("|"));
			const bool bZero = X.Len() > 0 && !X.Contains(TEXT("|")) && X.Replace(TEXT("0"), TEXT("")).IsEmpty();
			if (bZero) Names.Empty();
			FlagsSeen.FindOrAdd(M.Key).Add({M.Raw, Names});
			return FMath::CountBits64(uint64(M.Raw)) == uint64(Names.Num());
		}
		case EK::Param:
			if (X.Contains(TEXT("["))) return IdIn(X) == int64(M.Id);
			if (X.Len() == 11 && X[2] == ' ' && X[5] == ' ' && X[8] == ' ') return X == Bytes4(uint32(M.Raw));
			if (IsInt(X)) return FCString::Atoi64(*X) == int64(int32(uint32(M.Raw)));
			if (!M.Text.IsEmpty()) return X == M.Text;
			[[fallthrough]];
		case EK::Enum:
		{
			TMap<int64, FString>& E = Enums.FindOrAdd(M.Key);
			if (const FString* Was = E.Find(M.Raw)) return *Was == X;
			for (const TPair<int64, FString>& It : E) if (It.Value == X) return false;   // one name for two numbers
			E.Add(M.Raw, X); return true;
		}
		}
		return false;
	};

	for (const FBlock& B : Blocks)
	{
		if (!B.Head.StartsWith(TEXT("PACKAGE "))) continue;
		++Packs;
		const uint32 Id = uint32(FParse::HexNumber(*B.Head.Mid(8, 8)));
		Who = B.Head.Mid(8);
		const FPackage* K = G.Packages.Find(Id);
		if (!K) { ++NotRead; Bad(TEXT("not read")); continue; }
		TMap<FString, TArray<FMine>> Mine;
		auto Add = [&](const FString& P, FMine M) { Mine.FindOrAdd(P).Add(MoveTemp(M)); };
		auto Txt = [](const FString& S) { FMine M; M.K = EK::Text; M.Text = S; return M; };
		auto Int = [](int64 V) { FMine M; M.K = EK::Int; M.Raw = V; return M; };
		auto Enu = [](const FString& Key, int64 V) { FMine M; M.K = EK::Enum; M.Key = Key; M.Raw = V; return M; };
		auto Fla = [](const FString& Key, int64 V) { FMine M; M.K = EK::Flags; M.Key = Key; M.Raw = V; return M; };
		auto IdM = [](uint32 V) { FMine M; M.K = EK::Id; M.Id = V; return M; };
		auto Par = [](const FString& Key, uint32 Raw, uint32 Gid, const FString& S) { FMine M; M.K = EK::Param; M.Key = Key; M.Raw = Raw; M.Id = Gid; M.Text = S; return M; };
		auto Flo = [](double V) { FMine M; M.K = EK::Float; M.F = V; return M; };
		auto Conds = [&](const FString& Pre, const TArray<FCondition>& Cs)
		{
			for (const FCondition& C : Cs)
			{
				const FString F = FString::Printf(TEXT("func %d"), C.Func);
				Add(Pre + TEXT("Type"), Enu(TEXT("CTDA Type"), C.Op));
				Add(Pre + TEXT("Comparison Value"), (C.Op & 4) ? IdM(C.ValueId) : Flo(C.Value));
				Add(Pre + TEXT("Function"), Enu(TEXT("Function"), C.Func));
				Add(Pre + TEXT("Parameter #1"), Par(F + TEXT(" p1"), C.RawP1, C.P1, C.S1));
				Add(Pre + TEXT("Parameter #2"), Par(F + TEXT(" p2"), C.RawP2, C.P2, C.S2));
				Add(Pre + TEXT("Run On"), Enu(TEXT("Run On"), C.RunOn));
				Add(Pre + TEXT("Reference"), Par(TEXT("Reference"), C.Ref, C.Ref, FString()));
				Add(Pre + TEXT("Parameter #3"), Int(C.P3));
			}
		};
		Add(TEXT("/EDID - Editor ID"), Txt(K->Edid));
		Add(TEXT("/PKDT - Pack Data/General Flags"), Fla(TEXT("General Flags"), K->Flags));
		Add(TEXT("/PKDT - Pack Data/Type"), Enu(TEXT("Package Type"), K->Type));
		Add(TEXT("/PKDT - Pack Data/Interrupt Override"), Enu(TEXT("Interrupt Override"), K->Interrupt));
		Add(TEXT("/PKDT - Pack Data/Preferred Speed"), Enu(TEXT("Preferred Speed"), K->Speed));
		Add(TEXT("/PKDT - Pack Data/Interrupt Flags"), Fla(TEXT("Interrupt Flags"), K->InterruptFlags));
		Add(TEXT("/PSDT - Schedule/Month"), Int(K->Month));
		Add(TEXT("/PSDT - Schedule/Day of week"), Enu(TEXT("Day of week"), K->Dow));
		Add(TEXT("/PSDT - Schedule/Date"), Int(K->Date));
		Add(TEXT("/PSDT - Schedule/Hour"), Int(K->Hour));
		Add(TEXT("/PSDT - Schedule/Minute"), Int(K->Minute));
		Add(TEXT("/PSDT - Schedule/Duration (minutes)"), Int(K->Duration));
		Conds(TEXT("/Conditions/Condition/CTDA - CTDA/"), K->Conds);
		Add(TEXT("/PKCU - Counter/Data Input Count"), Int(K->InputCount));
		Add(TEXT("/PKCU - Counter/Package Template"), IdM(K->Template));
		Add(TEXT("/PKCU - Counter/Version Counter (autoincremented)"), Int(K->Version));
		const FString In = TEXT("/Package Data/Data Input Values/Value/");
		for (const FPackage::FInput& I : K->Inputs)
		{
			Add(In + TEXT("ANAM - Type"), Txt(I.Type));
			if (I.Value.Num())
			{
				uint32 V = 0; FMemory::Memcpy(&V, I.Value.GetData(), FMath::Min(4, I.Value.Num()));
				if (I.Type == TEXT("Float") || I.Type == TEXT("ObjectList")) {   // xEdit shows ObjectList values as Float
					 float F; FMemory::Memcpy(&F, &V, 4); Add(In + TEXT("CNAM - Value/Float"), Flo(F)); }
				else if (I.Type == TEXT("Bool")) { FMine M; M.K = EK::Bool; M.Raw = I.Value[0]; Add(In + TEXT("CNAM - Value/Bool"), M); }
				else Add(In + TEXT("CNAM - Value/Integer"), Int(int32(V)));
			}
			if (I.bLoc)
			{
				Add(In + TEXT("PLDT - Location/Type"), Enu(TEXT("Location Type"), I.Kind));
				Add(In + TEXT("PLDT - Location/Location Value"), Par(FString::Printf(TEXT("Location value of type %d"), I.Kind), I.Raw, I.Id, FString()));
				Add(In + TEXT("PLDT - Location/Radius"), Int(I.Num));
			}
			if (I.bTarget)
			{
				Add(In + TEXT("PTDA - Target/Target Data/Type"), Enu(TEXT("Target Type"), I.Kind));
				Add(In + TEXT("PTDA - Target/Target Data/Target"), Par(FString::Printf(TEXT("Target of type %d"), I.Kind), I.Raw, I.Id, FString()));
				Add(In + TEXT("PTDA - Target/Target Data/Count / Distance"), Int(I.Num));
			}
		}
		for (int8 x : K->Index) Add(TEXT("/Package Data/Data Inputs/Data Input/UNAM - Index"), Int(x));
		{ FMine M; M.K = EK::Hex; M.Raw = K->Marker; Add(TEXT("/XNAM - Marker"), M); }
		const FString Br = TEXT("/Procedure Tree/Branches/Branch/");
		for (const FPackage::FBranch& T : K->Tree)
		{
			Add(Br + TEXT("ANAM - Branch Type"), Txt(T.Type));
			Add(Br + TEXT("CITC - Condition Count"), Int(T.CondCount));
			Conds(Br + TEXT("Conditions/Condition/CTDA - CTDA/"), T.Conds);
			if (T.bRoot) { Add(Br + TEXT("PRCB - Root/Branch Count"), Int(T.Children)); Add(Br + TEXT("PRCB - Root/Flags"), Fla(TEXT("Root Flags"), T.RootFlags)); }
			if (!T.Proc.IsEmpty()) Add(Br + TEXT("PNAM - Procedure Type"), Txt(T.Proc));
			if (T.bFlags) Add(Br + TEXT("FNAM - Flags"), Fla(TEXT("Branch Flags"), T.Flags));
			for (uint8 x : T.Inputs) Add(Br + TEXT("Data Input Indexes/PKC2 - Index"), Int(x));
		}
		for (const FPackage::FName& N : K->Names)
		{
			Add(TEXT("/Data Inputs/Data Input/UNAM - Index"), Int(N.Index));
			Add(TEXT("/Data Inputs/Data Input/BNAM - Name"), Txt(N.Name));
			if (N.bFlags) Add(TEXT("/Data Inputs/Data Input/PNAM - Flags"), Fla(TEXT("Input Flags"), N.Flags));
		}
		TMap<FString, TArray<FString>> Theirs;                         // xEdit's values per field; flag names joined with |
		FString LastFlag;
		for (const TPair<FString, FString>& L : B.V)
		{
			FString Base, Leaf;
			if (L.Key.Split(TEXT("/"), &Base, &Leaf, ESearchCase::CaseSensitive, ESearchDir::FromEnd) && FlagPaths.Contains(Base) && L.Value == TEXT("1"))
			{
				TArray<FString>& T = Theirs.FindOrAdd(Base);
				if (LastFlag == Base && T.Num()) T.Last() += TEXT("|") + Leaf; else T.Add(Leaf + TEXT("|"));
				LastFlag = Base; continue;
			}
			LastFlag.Reset();
			if (Mine.Contains(L.Key) || FlagPaths.Contains(L.Key)) Theirs.FindOrAdd(L.Key).Add(L.Value);
			else Uncompared.Add(L.Key);
		}
		for (TPair<FString, TArray<FString>>& T : Theirs) for (FString& V : T.Value) V.RemoveFromEnd(TEXT("|"));
		for (const TPair<FString, TArray<FMine>>& M : Mine)
		{
			const TArray<FString>* T = Theirs.Find(M.Key);
			const int32 NT = T ? T->Num() : 0;
			if (NT != M.Value.Num())
			{
				if (FlagPaths.Contains(M.Key) && NT == 0 && M.Value.Num() == 1 && M.Value[0].Raw == 0) { ++Ok; continue; }   // xEdit leaves out some empty flags
				Bad(FString::Printf(TEXT("%s: xEdit has %d values, mine %d"), *M.Key, NT, M.Value.Num())); continue;
			}
			for (int32 i = 0; i < NT; ++i)
				if (Same(M.Key, M.Value[i], (*T)[i])) { ++Ok; ++OkBy.FindOrAdd(M.Key); }
				else Bad(FString::Printf(TEXT("%s #%d: xEdit '%s', mine raw %lld / id %08X / %.6f / '%s'"), *M.Key, i, *(*T)[i], M.Value[i].Raw, M.Value[i].Id, M.Value[i].F, *M.Value[i].Text));
		}
		for (const TPair<FString, TArray<FString>>& T : Theirs) if (!Mine.Contains(T.Key) && T.Value.Num()) Bad(FString::Printf(TEXT("%s: xEdit has %d values, I read none"), *T.Key, T.Value.Num()));
	}
	for (const TPair<FString, TArray<FFlagSeen>>& F : FlagsSeen)          // flag names -> bits: a name's bit is set every time xEdit shows it and never when not
	{
		TSet<FString> All; for (const FFlagSeen& S : F.Value) for (const FString& N : S.Names) All.Add(N);
		TArray<FString> Bits;
		for (const FString& N : All)
		{
			uint64 Cand = ~0ull;
			for (const FFlagSeen& S : F.Value) Cand &= S.Names.Contains(N) ? uint64(S.Raw) : ~uint64(S.Raw);
			if (!Cand) { Who = F.Key; Bad(TEXT("flag '") + N + TEXT("' has no steady bit")); continue; }
			Bits.Add(FString::Printf(TEXT("%s = bit %d%s"), *N, int32(FMath::CountTrailingZeros64(Cand)), FMath::CountBits64(Cand) > 1 ? TEXT(" (or others: too few samples)") : TEXT("")));
		}
		UE_LOG(LogDumpRefs, Display, TEXT("  flags %s: %s"), *F.Key, *FString::Join(Bits, TEXT(", ")));
	}
	for (TPair<FString, TMap<int64, FString>>& E : Enums)
	{
		if (E.Key.StartsWith(TEXT("func"), ESearchCase::CaseSensitive) || E.Key.StartsWith(TEXT("Reference"))) continue;
		E.Value.KeySort([](int64 A, int64 B) { return A < B; });
		TArray<FString> Bits; for (const TPair<int64, FString>& It : E.Value) Bits.Add(FString::Printf(TEXT("%lld %s"), It.Key, *It.Value));
		UE_LOG(LogDumpRefs, Display, TEXT("  names %s: %s"), *E.Key, *FString::Join(Bits, TEXT(", ")));
	}

	// The game's package list per Riverwood NPC (NPC_ PKID), linked refs (XLKR), movement types (MOVT SPED, RACE *MV), all packages.
	int32 ListOk = 0, LinkOk = 0, MoveOk = 0, AllOk = 0, AllN = 0, GmstOk = 0;   // GmstOk: game settings + the player race
	TMap<FString, uint32> FlagBits;
	int32 ItemOk = 0, ItemN = 0, LockOk = 0, LockN = 0; TMap<FString, TSet<int32>> LockNames;
	int32 WeapOk = 0, WeapN = 0, StatOk = 0, MagicOk = 0, MagicN = 0; TMap<FString, TSet<int32>> TypeNames, SkillNames, AiNames; TMap<FString, TSet<int64>> MagicNames; TMap<uint32, TArray<int64>> RaceSpells;   // weapons; race stats; xEdit name -> my numbers
	for (const FBlock& B : Blocks)
	{
		TArray<FString> W; B.Head.ParseIntoArrayWS(W);
		if (W.Num() < 2) continue;
		Who = B.Head.Left(60);
		const uint32 Id = uint32(FParse::HexNumber(*W[1]));
		if (W[0] == TEXT("PACK") && W.Num() >= 2)
		{
			++AllN;
			const FPackage* K = G.Packages.Find(Id);
			if (K && K->Edid == (W.Num() > 2 ? W[2] : FString())) ++AllOk; else Bad(TEXT("package missing or other name"));
		}
		else if (W[0] == TEXT("NPC") && W.Num() >= 3)
		{
			const FRecordInfo* R = G.Records.Find(uint32(FParse::HexNumber(*W[2])));
			FActorRec A; if (R) GameFiles::ActorRec(*R, A);
			FString After; B.Head.Split(TEXT("|"), nullptr, &After); TArray<FString> Ids; After.ParseIntoArrayWS(Ids);
			TArray<FString> MineIds; for (uint32 x : A.List) MineIds.Add(FString::Printf(TEXT("%08X"), x));
			if (R && Ids == MineIds) ++ListOk; else Bad(FString::Printf(TEXT("package list xEdit %s, mine %s"), *FString::Join(Ids, TEXT(" ")), *FString::Join(MineIds, TEXT(" "))));
		}
		else if (W[0] == TEXT("LINK"))
		{
			const FRef* R = G.Refs.Find(Id);
			TArray<TPair<uint32, uint32>> T; bool bKw = false; uint32 Kw = 0;
			for (const TPair<FString, FString>& L : B.V)
			{
				if (L.Key.EndsWith(TEXT("/Keyword/Ref"))) { Kw = uint32(IdIn(L.Value)); bKw = true; }
				else if (L.Key.EndsWith(TEXT("/Ref"))) { T.Add({bKw ? Kw : 0u, uint32(IdIn(L.Value))}); bKw = false; Kw = 0; }
			}
			TArray<TPair<uint32, uint32>> Mine = R ? R->Links : TArray<TPair<uint32, uint32>>();   // xEdit lists them by keyword
			auto ByKey = [](const TPair<uint32, uint32>& A, const TPair<uint32, uint32>& B2) { return A.Key != B2.Key ? A.Key < B2.Key : A.Value < B2.Value; };
			Mine.Sort(ByKey); T.Sort(ByKey);                                    // compared as sets (xEdit's order is its own)
			if (R && T == Mine) ++LinkOk;
			else { FString S; for (const TPair<FString, FString>& L : B.V) S += L.Key + TEXT("=") + L.Value.Left(40) + TEXT("; "); FString Mi; if (R) for (const TPair<uint32, uint32>& L : R->Links) Mi += FString::Printf(TEXT("%08X>%08X "), L.Key, L.Value);
				FString Th; for (const TPair<uint32, uint32>& L : T) Th += FString::Printf(TEXT("%08X>%08X "), L.Key, L.Value);
				Bad(FString::Printf(TEXT("links: xEdit %s, mine %s"), *Th, *Mi)); }
		}
		else if (W[0] == TEXT("GMST") && W.Num() > 2 && !W[2].StartsWith(TEXT("s")))   // game settings (strings are text ids: not compared)
		{
			const FRecordInfo* R = G.Records.Find(Id);
			FActorRec A; if (R) GameFiles::ActorRec(*R, A);
			const TPair<FString, FString>* L = B.V.FindByPredicate([](const TPair<FString, FString>& X) { return X.Key.StartsWith(TEXT("/DATA - Value/"), ESearchCase::CaseSensitive); });
			const double Th = !L ? 0 : L->Value == TEXT("True") ? 1 : L->Value == TEXT("False") ? 0 : FCString::Atod(*L->Value);
			if (R && L && FMath::IsNearlyEqual(double(A.Value), Th, FMath::Max(1e-4, FMath::Abs(Th) * 1e-6))) ++GmstOk; else Bad(FString::Printf(TEXT("GMST xEdit %s, mine %s"), L ? *L->Value : TEXT("none"), R ? *FString::SanitizeFloat(A.Value) : TEXT("none")));
			if (W[2].StartsWith(TEXT("fJump"))) UE_LOG(LogDumpRefs, Display, TEXT("  %s = %s"), *W[2], L ? *L->Value : TEXT("-"));
		}
		else if (W[0] == TEXT("LOCK"))                                          // locked refs (XLOC): level (names: one number each), key
		{
			const FRef* R = G.Refs.Find(Id);
			for (const TPair<FString, FString>& L : B.V)
			{
				if (L.Key == TEXT("/XLOC/Level")) LockNames.FindOrAdd(L.Value).Add(R ? R->LockLevel : -1);
				else if (L.Key == TEXT("/XLOC/Key")) { if (R && R->bLocked && int64(R->LockKey) == FMath::Max<int64>(0, IdIn(L.Value))) ++LockOk; else Bad(FString::Printf(TEXT("lock key xEdit %s, mine %08X (locked %d)"), *L.Value, R ? R->LockKey : 0, R ? R->bLocked : 0)); }
			}
			++LockN;
		}
		else if (W[0] == TEXT("ITEM") && W.Num() > 2)                            // items: value, weight, pickup / putdown sounds ("ITEM <sig> <id> <edid>")
		{
			const FRecordInfo* R = G.Records.Find(uint32(FParse::HexNumber(*W[2])));
			FItem A; if (R) GameFiles::Item(*R, A);
			for (const TPair<FString, FString>& L : B.V)
			{
				bool bOk = true;
				if (L.Key == TEXT("/DATA/Value") || L.Key == TEXT("/ENIT/Value")) bOk = A.Value == uint32(FCString::Atoi64(*L.Value));
				else if (L.Key == TEXT("/DATA/Weight")) bOk = FMath::IsNearlyEqual(A.Weight, FCString::Atof(*L.Value), 1e-4f);
				else if (L.Key == TEXT("/DNAM")) bOk = FMath::IsNearlyEqual(A.Armor, FCString::Atof(*L.Value), 1e-3f);
				else if (L.Key == TEXT("/DATA/Projectile")) bOk = int64(A.Projectile) == IdIn(L.Value);
				else if (L.Key == TEXT("/DATA/Damage")) bOk = FMath::IsNearlyEqual(A.Damage, FCString::Atof(*L.Value), 1e-4f);
				else if (L.Key == TEXT("/YNAM")) bOk = int64(A.Pickup) == IdIn(L.Value);
				else if (L.Key == TEXT("/ZNAM")) bOk = int64(A.Putdown) == IdIn(L.Value);
				else continue;
				if (R && bOk) ++ItemOk; else Bad(FString::Printf(TEXT("%s xEdit %s (mine value %u weight %.2f up %08X down %08X)"), *L.Key, *L.Value, A.Value, A.Weight, A.Pickup, A.Putdown));
			}
			++ItemN;
		}
		else if (W[0] == TEXT("SPEL") || W[0] == TEXT("MGEF") || W[0] == TEXT("PROJ") || W[0] == TEXT("AVIF") || W[0] == TEXT("RELA"))   // magic, skills, relationships: numbers and links compared, names must each be one number
		{
			const FRecordInfo* R = G.Records.Find(Id);
			auto Num = [&](const FString& Key, double Mine) { const TPair<FString, FString>* L = B.V.FindByPredicate([&Key](const TPair<FString, FString>& X) { return X.Key == Key; }); if (!L) return; if (R && FMath::IsNearlyEqual(Mine, FCString::Atod(*L->Value), 1e-4)) ++MagicOk; else Bad(FString::Printf(TEXT("%s xEdit %s, mine %s"), *Key, *L->Value, *FString::SanitizeFloat(Mine))); };
			auto Link = [&](const FString& Key, uint32 Mine) { const TPair<FString, FString>* L = B.V.FindByPredicate([&Key](const TPair<FString, FString>& X) { return X.Key == Key; }); if (!L) return; if (R && int64(Mine) == FMath::Max<int64>(0, IdIn(L->Value))) ++MagicOk; else Bad(FString::Printf(TEXT("%s xEdit %s, mine %08X"), *Key, *L->Value, Mine)); };
			auto Name = [&](const FString& Key, int64 Mine) { if (const TPair<FString, FString>* L = B.V.FindByPredicate([&Key](const TPair<FString, FString>& X) { return X.Key == Key; })) MagicNames.FindOrAdd(FPaths::GetCleanFilename(Key) + TEXT(" ") + L->Value).Add(Mine); };
			if (W[0] == TEXT("SPEL"))
			{
				FSpell A; if (R) GameFiles::Spell(*R, A);
				Num(TEXT("/SPIT - Data/Base Cost"), A.Cost); Num(TEXT("/SPIT - Data/Charge Time"), A.ChargeTime); Num(TEXT("/SPIT - Data/Cast Duration"), A.CastDuration); Num(TEXT("/SPIT - Data/Range"), A.Range);
				Name(TEXT("/SPIT - Data/Type"), A.Type); Name(TEXT("/SPIT - Data/Cast Type"), A.CastType); Name(TEXT("/SPIT - Data/Target Type"), A.Delivery);
				Link(TEXT("/ETYP - Equipment Type"), A.Equip);
				int32 k = -1;
				for (const TPair<FString, FString>& L : B.V)
				{
					if (L.Key == TEXT("/Effects/Effect/EFID - Base Effect")) { ++k; if (A.Effects.IsValidIndex(k) && int64(A.Effects[k].Mgef) == IdIn(L.Value)) ++MagicOk; else Bad(FString::Printf(TEXT("effect %d xEdit %s"), k, *L.Value)); }
					else if (A.Effects.IsValidIndex(k) && L.Key == TEXT("/Effects/Effect/EFIT - EFIT/Magnitude")) { if (FMath::IsNearlyEqual(A.Effects[k].Magnitude, FCString::Atof(*L.Value), 1e-4f)) ++MagicOk; else Bad(TEXT("magnitude ") + L.Value); }
					else if (A.Effects.IsValidIndex(k) && L.Key == TEXT("/Effects/Effect/EFIT - EFIT/Area")) { if (A.Effects[k].Area == uint32(FCString::Atoi64(*L.Value))) ++MagicOk; else Bad(TEXT("area ") + L.Value); }
					else if (A.Effects.IsValidIndex(k) && L.Key == TEXT("/Effects/Effect/EFIT - EFIT/Duration")) { if (A.Effects[k].Duration == uint32(FCString::Atoi64(*L.Value))) ++MagicOk; else Bad(TEXT("duration ") + L.Value); }
				}
				if (k + 1 != A.Effects.Num()) Bad(FString::Printf(TEXT("effects xEdit %d, mine %d"), k + 1, A.Effects.Num()));
			}
			else if (W[0] == TEXT("MGEF"))
			{
				FMagicEffect A; if (R) GameFiles::MagicEffect(*R, A);
				const FString D = TEXT("/Magic Effect Data/DATA - Data/");
				Num(D + TEXT("Base Cost"), A.BaseCost); Name(D + TEXT("Archtype"), A.Archetype); Name(D + TEXT("Actor Value"), A.ActorValue); Name(D + TEXT("Magic Skill"), A.Skill);
				Name(D + TEXT("Casting Type"), A.CastType); Name(D + TEXT("Delivery"), A.Delivery);
				for (const TPair<FString, FString>& L : B.V) if (L.Key.StartsWith(D + TEXT("Flags/")) && L.Value == TEXT("1")) { uint32& Bits = FlagBits.FindOrAdd(L.Key.Mid(D.Len() + 6), ~0u); Bits &= A.Flags; }   // each flag name's bit: what all effects with it share
				Link(D + TEXT("Projectile"), A.Projectile); Link(D + TEXT("Explosion"), A.Explosion); Link(D + TEXT("Casting Art"), A.CastingArt); Link(D + TEXT("Hit Effect Art"), A.HitArt); Link(D + TEXT("Impact Data"), A.ImpactSet);
				for (int32 k = 0; k < A.Sounds.Num() || B.V.ContainsByPredicate([k](const TPair<FString, FString>& X) { return X.Key == FString::Printf(TEXT("/SNDD - Sounds/#%d/Sound"), k); }); ++k)
				{
					Link(FString::Printf(TEXT("/SNDD - Sounds/#%d/Sound"), k), A.Sounds.IsValidIndex(k) ? A.Sounds[k].Value : 0);
					Name(FString::Printf(TEXT("/SNDD - Sounds/#%d/Type"), k).Replace(*FString::Printf(TEXT("#%d/"), k), TEXT("")), A.Sounds.IsValidIndex(k) ? int64(A.Sounds[k].Key) : -1);
				}
			}
			else if (W[0] == TEXT("RELA"))
			{
				FRelation A; if (R) GameFiles::Relation(*R, A);
				const FString D = TEXT("/DATA - Data/");
				Link(D + TEXT("Parent"), A.Parent); Link(D + TEXT("Child"), A.Child); Link(D + TEXT("Association Type"), A.Assoc); Name(D + TEXT("Rank"), A.Rank);
			}
			else if (W[0] == TEXT("AVIF"))
			{
				FSkill A; const bool bSkill = R && GameFiles::Skill(*R, A);
				const FString D = TEXT("/AVSK - Skill/");
				if (bSkill != B.V.ContainsByPredicate([&D](const TPair<FString, FString>& X) { return X.Key.StartsWith(D); })) Bad(TEXT("AVSK there: mine ") + FString(bSkill ? TEXT("yes") : TEXT("no")));
				Num(D + TEXT("Skill Use Mult"), A.UseMult); Num(D + TEXT("Skill Offset Mult"), A.OffsetMult); Num(D + TEXT("Skill Improve Mult"), A.ImproveMult); Num(D + TEXT("Skill Improve Offset"), A.ImproveOffset);
			}
			else
			{
				FProjectile A; if (R) GameFiles::Projectile(*R, A);
				Num(TEXT("/DATA - Data/Gravity"), A.Gravity); Num(TEXT("/DATA - Data/Speed"), A.Speed); Num(TEXT("/DATA - Data/Range"), A.Range); Name(TEXT("/DATA - Data/Type"), A.Type);
				Link(TEXT("/DATA - Data/Light"), A.Light); Link(TEXT("/DATA - Data/Explosion"), A.Explosion); Link(TEXT("/DATA - Data/Sound"), A.Sound);
				Num(TEXT("/DATA - Data/Cone Spread"), A.ConeSpread); Num(TEXT("/DATA - Data/Collision Radius"), A.Radius); Num(TEXT("/DATA - Data/Lifetime"), A.Lifetime); Num(TEXT("/DATA - Data/Relaunch Interval"), A.Relaunch);
				if (const TPair<FString, FString>* L = B.V.FindByPredicate([](const TPair<FString, FString>& X) { return X.Key == TEXT("/Model/MODL - Model FileName"); })) { if (L->Value.Equals(A.Model, ESearchCase::IgnoreCase)) ++MagicOk; else Bad(TEXT("model ") + L->Value); }
			}
			++MagicN;
		}
		else if (W[0] == TEXT("WEAP"))                                          // weapons: DATA, DNAM, CRDT, model; type and skill names must each be one number
		{
			const FRecordInfo* R = G.Records.Find(Id);
			FWeapon A; if (R) GameFiles::Weapon(*R, A);
			auto Num = [&](const TCHAR* Key, double Mine)
			{
				const TPair<FString, FString>* L = B.V.FindByPredicate([Key](const TPair<FString, FString>& X) { return X.Key == Key; });
				if (!L) return;
				if (R && FMath::IsNearlyEqual(Mine, FCString::Atod(*L->Value), 1e-4)) ++WeapOk; else Bad(FString::Printf(TEXT("%s xEdit %s, mine %s"), Key, *L->Value, *FString::SanitizeFloat(Mine)));
			};
			Num(TEXT("/DATA - Game Data/Value"), A.Value); Num(TEXT("/DATA - Game Data/Weight"), A.Weight); Num(TEXT("/DATA - Game Data/Damage"), A.Damage);
			Num(TEXT("/DNAM - Data/Speed"), A.Speed); Num(TEXT("/DNAM - Data/Reach"), A.Reach); Num(TEXT("/DNAM - Data/Stagger"), A.Stagger);
			Num(TEXT("/CRDT - Critical Data/Damage"), A.CritDamage); Num(TEXT("/CRDT - Critical Data/% Mult"), A.CritMult);
			for (const TPair<FString, FString>& L : B.V)
			{
				if (L.Key == TEXT("/Model/MODL - Model FileName")) { if (L.Value.Equals(A.Model, ESearchCase::IgnoreCase)) ++WeapOk; else Bad(FString::Printf(TEXT("model xEdit %s, mine %s"), *L.Value, *A.Model)); }
				// DNAM Flags: not compared (xEdit's text shows all 3,750 weapons as 0, mine has bit 6 in every one)
				else if (L.Key == TEXT("/NAM9 - Equip Sound") || L.Key == TEXT("/NAM8 - Unequip Sound") || L.Key == TEXT("/TNAM - Attack Fail Sound") || L.Key == TEXT("/INAM - Impact Data Set"))
				{ const uint32 M = L.Key.StartsWith(TEXT("/NAM9")) ? A.EquipSound : L.Key.StartsWith(TEXT("/NAM8")) ? A.UnequipSound : L.Key.StartsWith(TEXT("/TNAM")) ? A.MissSound : A.ImpactSet; if (int64(M) == IdIn(L.Value)) ++WeapOk; else Bad(FString::Printf(TEXT("%s xEdit %s, mine %08X"), *L.Key, *L.Value, M)); }
				else if (L.Key == TEXT("/WNAM - 1st Person Model Object")) { if (int64(A.FirstObject) == IdIn(L.Value)) ++WeapOk; else Bad(FString::Printf(TEXT("WNAM xEdit %s, mine %08X"), *L.Value, A.FirstObject)); }
				else if (L.Key == TEXT("/DNAM - Data/Animation Type")) TypeNames.FindOrAdd(L.Value).Add(A.AnimType);
				else if (L.Key == TEXT("/DNAM - Data/Skill")) SkillNames.FindOrAdd(L.Value).Add(A.Skill);
			}
			++WeapN;
		}
		else if (W[0] == TEXT("NPCSTATS"))                                      // NPC_ ACBS + DNAM: offsets, level, speed, skills, health / magicka / stamina
		{
			FActorRec A; const FRecordInfo* R = G.Records.Find(Id); if (R) GameFiles::ActorRec(*R, A);
			TMap<FString, double> Mine = {{TEXT("/ACBS/Magicka Offset"), double(A.MagickaOff)}, {TEXT("/ACBS/Stamina Offset"), double(A.StaminaOff)}, {TEXT("/ACBS/Health Offset"), double(A.HealthOff)},
				{TEXT("/ACBS/Level"), (A.Acbs & 0x80) ? A.Level / 1000.0 : double(A.Level)}, {TEXT("/ACBS/Speed Multiplier"), double(A.SpeedMult)}, {TEXT("/DNAM/Health"), double(A.Health)}, {TEXT("/DNAM/Magicka"), double(A.Magicka)}, {TEXT("/DNAM/Stamina"), double(A.Stamina)}};
			for (const TPair<FString, FString>& L : B.V)
			{
				int32 k = -1; FString Num;
				if (L.Key.StartsWith(TEXT("/DNAM/Skill Values/Skill #")) || L.Key.StartsWith(TEXT("/DNAM/Skill Offsets/Skill #")))
				{ L.Key.Split(TEXT("#"), nullptr, &Num); k = FCString::Atoi(*Num) + (L.Key.Contains(TEXT("Offsets")) ? 18 : 0); Mine.Add(L.Key, A.Skills.IsValidIndex(k) ? A.Skills[k] : -1); }
				if (const double* M = Mine.Find(L.Key)) { if (R && FMath::IsNearlyEqual(*M, FCString::Atod(*L.Value), 1e-4)) ++StatOk; else Bad(FString::Printf(TEXT("%s xEdit %s, mine %s"), *L.Key, *L.Value, *FString::SanitizeFloat(*M))); }
				else if (L.Key == TEXT("/AIDT/Aggression")) AiNames.FindOrAdd(TEXT("Aggression ") + L.Value).Add(A.Aggression);   // names: one number each (checked at the end)
				else if (L.Key == TEXT("/AIDT/Confidence")) AiNames.FindOrAdd(TEXT("Confidence ") + L.Value).Add(A.Confidence);
				else if (L.Key == TEXT("/AIDT/Assistance")) AiNames.FindOrAdd(TEXT("Assistance ") + L.Value).Add(A.Assistance);
			}
			TArray<TPair<int64, int64>> Theirs; for (const TPair<FString, FString>& L : B.V) { if (L.Key.EndsWith(TEXT("/CNTO - Item/Item"))) Theirs.Add({IdIn(L.Value), 0}); else if (L.Key.EndsWith(TEXT("/CNTO - Item/Count")) && Theirs.Num()) Theirs.Last().Value = FCString::Atoi64(*L.Value); }
			TArray<TPair<int64, int64>> MineItems; for (const TPair<uint32, int32>& It : A.Items) MineItems.Add({It.Key, It.Value});
			{ TArray<int64> Sp; for (const TPair<FString, FString>& L : B.V) if (L.Key.EndsWith(TEXT("SPLO - Actor Effect"))) Sp.Add(IdIn(L.Value)); TArray<int64> Mi; for (uint32 X : A.Spells) Mi.Add(X); Sp.Sort(); Mi.Sort(); if (Sp == Mi) StatOk += Sp.Num(); else Bad(FString::Printf(TEXT("spells xEdit %d, mine %d"), Sp.Num(), Mi.Num())); }
			Theirs.Sort(); MineItems.Sort();                                          // xEdit sorts the list
			if (Theirs == MineItems) StatOk += Theirs.Num(); else Bad(FString::Printf(TEXT("items: xEdit %d, mine %d (or other ids / counts)"), Theirs.Num(), MineItems.Num()));
		}
		else if (W[0] == TEXT("PLAYER"))
		{
			FString Rc; B.Head.Split(TEXT("race="), nullptr, &Rc);
			FActorRec A; if (const FRecordInfo* R = G.Records.Find(7)) GameFiles::ActorRec(*R, A);
			if (A.Race == uint32(FParse::HexNumber(*Rc))) ++GmstOk; else Bad(FString::Printf(TEXT("player race xEdit %s, mine %08X"), *Rc, A.Race));
			UE_LOG(LogDumpRefs, Display, TEXT("  player %s race %s"), W.Num() > 1 ? *W[1] : TEXT("-"), *Rc);
		}
		else if (W[0] == TEXT("MOVT") || W[0] == TEXT("RACE"))
		{
			const FRecordInfo* R = G.Records.Find(Id);
			FActorRec A; if (R) GameFiles::ActorRec(*R, A);
			TArray<FString> Names; int32 k = 0, Bad0 = Differ;
			for (const TPair<FString, FString>& L : B.V)
			{
				if (W[0] == TEXT("MOVT") && L.Key.Contains(TEXT("SPED")))
				{
					const double Mine = A.Speeds.IsValidIndex(k) ? (k >= 8 ? FMath::Fmod(FMath::RadiansToDegrees(double(A.Speeds[k])), 360.0) : A.Speeds[k]) : 0;   // turn speeds: radians in the file, degrees (of one turn) in xEdit
					const bool bOk = A.Speeds.IsValidIndex(k) ? FMath::IsNearlyEqual(Mine, FCString::Atod(*L.Value), 1e-3) : L.Value.IsEmpty();
					if (!bOk) Bad(FString::Printf(TEXT("%s xEdit %s, mine %s"), *L.Key, *L.Value, A.Speeds.IsValidIndex(k) ? *FString::SanitizeFloat(A.Speeds[k]) : TEXT("none")));
					Names.Add(FString::Printf(TEXT("%s %s"), *FPaths::GetCleanFilename(L.Key), *L.Value)); ++k;
				}
				else if (W[0] == TEXT("MOVT") && L.Key.StartsWith(TEXT("/MNAM"))) { if (A.Mnam != L.Value) Bad(FString::Printf(TEXT("MNAM xEdit %s, mine %s"), *L.Value, *A.Mnam)); }
				else if (W[0] == TEXT("RACE") && L.Key.StartsWith(TEXT("/DATA/")))     // stats from Starting Health on (A.Stats order)
				{
					static const TCHAR* StatNames[] = {TEXT("Starting Health"), TEXT("Starting Magicka"), TEXT("Starting Stamina"), TEXT("Base Carry Weight"), TEXT("Base Mass"), TEXT("Acceleration rate"), TEXT("Deceleration rate"),
						nullptr, nullptr, nullptr, TEXT("Injured Health Pct"), nullptr, TEXT("Health Regen"), TEXT("Magicka Regen"), TEXT("Stamina Regen"), TEXT("Unarmed Damage"), TEXT("Unarmed Reach")};
					for (int32 n = 0; n < UE_ARRAY_COUNT(StatNames); ++n)
						if (StatNames[n] && L.Key == FString(TEXT("/DATA/")) + StatNames[n]) { if (A.Stats.IsValidIndex(n) && FMath::IsNearlyEqual(A.Stats[n], FCString::Atof(*L.Value), 1e-4f)) ++StatOk; else Bad(FString::Printf(TEXT("%s xEdit %s, mine %s"), StatNames[n], *L.Value, A.Stats.IsValidIndex(n) ? *FString::SanitizeFloat(A.Stats[n]) : TEXT("none"))); }
				}
				else if (W[0] == TEXT("RACE") && L.Key.StartsWith(TEXT("/Spells"))) { if (L.Key.EndsWith(TEXT("SPLO - Actor Effect"))) RaceSpells.FindOrAdd(Id).Add(IdIn(L.Value)); }
				else if (W[0] == TEXT("RACE"))
				{
					const FString Sig = L.Key.Mid(1, 4); const uint32* M = A.Moves.Find(Sig);
					if (!M || int64(*M) != IdIn(L.Value)) Bad(FString::Printf(TEXT("%s xEdit %s, mine %08X"), *Sig, *L.Value, M ? *M : 0));
				}
			}
			if (W[0] == TEXT("MOVT") && B.V.FilterByPredicate([](const TPair<FString, FString>& L) { return L.Key.Contains(TEXT("SPED")) && !L.Value.IsEmpty(); }).Num() != A.Speeds.Num()) Bad(FString::Printf(TEXT("SPED xEdit %d values, mine %d"), k, A.Speeds.Num()));
			if (Differ == Bad0) ++MoveOk;
			if (W[0] == TEXT("MOVT") && W.Num() > 2 && W[2].StartsWith(TEXT("NPC_Default"))) UE_LOG(LogDumpRefs, Display, TEXT("  %s: %s"), *W[2], *FString::Join(Names, TEXT(", ")));
		}
	}
	// Schedules vs the names Bethesda gave them ("...<start hour>x<hours>", "xHalf" = half an hour): a check that Hour/Duration mean that.
	int32 NameOk = 0, NameBad = 0;
	for (const TPair<uint32, FPackage>& It : G.Packages)
	{
		const FString& E = It.Value.Edid;
		const int32 Cut = E.Find(TEXT("x"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Cut <= 0 || !FChar::IsDigit(E[Cut - 1])) continue;
		const FString Len = E.Mid(Cut + 1); if (!(IsInt(Len) || Len == TEXT("Half"))) continue;
		int32 s = Cut - 1; while (s > 0 && FChar::IsDigit(E[s - 1])) --s;
		const int32 H = FCString::Atoi(*E.Mid(s, Cut - s)) % 24, Min = Len == TEXT("Half") ? 30 : FCString::Atoi(*Len) * 60;
		if (It.Value.Hour == H && It.Value.Duration == Min) ++NameOk;
		else if (++NameBad <= 8) UE_LOG(LogDumpRefs, Display, TEXT("  name vs schedule: %s hour %d, %d minutes"), *E, It.Value.Hour, It.Value.Duration);
	}
	for (const TPair<uint32, FRecordInfo>& It : G.Records)                   // the clock the game starts with
		if (It.Value.Sig == TEXT("GLOB") && (It.Value.Edid == TEXT("GameHour") || It.Value.Edid == TEXT("TimeScale") || It.Value.Edid.StartsWith(TEXT("GameDay")) || It.Value.Edid == TEXT("GameMonth") || It.Value.Edid == TEXT("GameYear")))
		{ FActorRec A; GameFiles::ActorRec(It.Value, A); UE_LOG(LogDumpRefs, Display, TEXT("  clock %s = %g"), *It.Value.Edid, A.Value); }
	int32 TreeOk = 0, TreeBad = 0;                                           // procedure trees: depth-first, PRCB children right after (the root spans them all)
	for (const TPair<uint32, FPackage>& It : G.Packages) if (It.Value.Tree.Num()) { if (GameFiles::Span(It.Value, 0) == It.Value.Tree.Num()) ++TreeOk; else if (++TreeBad <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  tree of %s: root spans %d of %d"), *It.Value.Edid, GameFiles::Span(It.Value, 0), It.Value.Tree.Num()); }
	UE_LOG(LogDumpRefs, Display, TEXT("  procedure trees: %d whole, %d not"), TreeOk, TreeBad);
	TArray<FString> Un = Uncompared.Array(); Un.Sort();
	UE_LOG(LogDumpRefs, Display, TEXT("  xEdit fields not compared: %s"), *FString::Join(Un, TEXT(", ")));
	{ TArray<FString> Bits; for (const TPair<FString, TSet<int32>>& It : AiNames) { Bits.Add(FString::Printf(TEXT("%s=%s"), *It.Key, *FString::JoinBy(It.Value, TEXT("/"), [](int32 X) { return FString::FromInt(X); }))); if (It.Value.Num() != 1) Bad(TEXT("AIDT name with several numbers: ") + It.Key); }
	  Bits.Sort(); UE_LOG(LogDumpRefs, Display, TEXT("  NPC AIDT names: %s"), *FString::Join(Bits, TEXT(", "))); }
	for (TMap<FString, TSet<int32>>* Names : {&TypeNames, &SkillNames})                // one number per name (and no number for two names)
	{
		TArray<FString> Bits; TMap<int32, int32> Used;
		for (const TPair<FString, TSet<int32>>& It : *Names) { Bits.Add(FString::Printf(TEXT("%s=%s"), *It.Key, *FString::JoinBy(It.Value, TEXT("/"), [](int32 X) { return FString::FromInt(X); }))); if (It.Value.Num() != 1) Bad(TEXT("name with several numbers: ") + It.Key); for (int32 X : It.Value) if (++Used.FindOrAdd(X) > 1) Bad(FString::Printf(TEXT("number %d has two names"), X)); }
		UE_LOG(LogDumpRefs, Display, TEXT("  weapon %s: %s"), Names == &TypeNames ? TEXT("animation types") : TEXT("skills"), *FString::Join(Bits, TEXT(", ")));
	}
	for (TPair<uint32, TArray<int64>>& It : RaceSpells)                          // race spell lists (SPLO), compared as sets
	{ FActorRec A; if (const FRecordInfo* R = G.Records.Find(It.Key)) GameFiles::ActorRec(*R, A); TArray<int64> Mi; for (uint32 X : A.Spells) Mi.Add(X); Mi.Sort(); It.Value.Sort(); if (Mi == It.Value) StatOk += Mi.Num(); else Bad(FString::Printf(TEXT("race %08X spells xEdit %d, mine %d"), It.Key, It.Value.Num(), Mi.Num())); }
	{ TMap<int64, int32> Seen; int32 Clash = 0; for (const TPair<FString, TSet<int64>>& It : MagicNames) if (It.Value.Num() != 1) { ++Clash; if (Clash <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  magic name with several numbers: %s"), *It.Key); }
	  if (Clash) Differ += Clash; UE_LOG(LogDumpRefs, Display, TEXT("  magic: %d records, %d values match, %d names (each one number: %s)"), MagicN, MagicOk, MagicNames.Num(), Clash ? TEXT("NO") : TEXT("yes"));
	  TArray<FString> Ranks; for (const TPair<FString, TSet<int64>>& It : MagicNames) if (It.Key.StartsWith(TEXT("Rank ")) && It.Value.Num() == 1) Ranks.Add(FString::Printf(TEXT("%lld %s"), *It.Value.CreateConstIterator(), *It.Key.Mid(5)));
	  Ranks.Sort(); UE_LOG(LogDumpRefs, Display, TEXT("  relationship ranks: %s"), *FString::Join(Ranks, TEXT(", "))); }
	{ TArray<FString> Bits; for (const TPair<FString, uint32>& It : FlagBits) Bits.Add(FString::Printf(TEXT("%s=%s"), *It.Key, FMath::IsPowerOfTwo(It.Value) ? *FString::FromInt(FMath::FloorLog2(It.Value)) : *FString::Printf(TEXT("? (%08X)"), It.Value))); Bits.Sort(); UE_LOG(LogDumpRefs, Display, TEXT("  magic effect flag bits: %s"), *FString::Join(Bits, TEXT(", "))); }
	UE_LOG(LogDumpRefs, Display, TEXT("  items: %d records, %d values match"), ItemN, ItemOk);
	{ TArray<FString> Bits; for (const TPair<FString, TSet<int32>>& It : LockNames) { Bits.Add(FString::Printf(TEXT("%s=%s"), *It.Key, *FString::JoinBy(It.Value, TEXT("/"), [](int32 X) { return FString::FromInt(X); }))); for (int32 X : It.Value) for (const TPair<FString, TSet<int32>>& O : LockNames) if (O.Key != It.Key && O.Value.Contains(X)) Bad(FString::Printf(TEXT("lock level %d has two names"), X)); }   // xEdit names ranges (Novice = 0 and 1): one name per number
	  UE_LOG(LogDumpRefs, Display, TEXT("  locks: %d refs, %d keys match; levels %s"), LockN, LockOk, *FString::Join(Bits, TEXT(", "))); }
	UE_LOG(LogDumpRefs, Display, TEXT("  weapons: %d, %d values match; race + NPC stats %d match"), WeapN, WeapOk, StatOk);
	UE_LOG(LogDumpRefs, Display, TEXT("packages: %d dumped (%d not read), %d values match, %d differ; package lists %d match, links %d match, movement %d match, settings %d match; all packages %d of %d (I have %d); names vs schedule %d match, %d not"),
		Packs, NotRead, Ok, Differ, ListOk, LinkOk, MoveOk, GmstOk, AllOk, AllN, G.Packages.Num(), NameOk, NameBad);
	return Differ ? 1 : 0;
}

