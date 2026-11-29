// DumpRefsFiles.cpp: checks that read the game's files whole (archives, models, menus, Havok, pictures, start map). Shared bits: DumpRefsParts.h.
#include "DumpRefsParts.h"

int32 DumpArchives(const FString& Data, const FString& Out, int32 Every, bool bAll, const FString& Only)   // bAll: also unpack (not save) every other file; Only: also save every file whose name has this
{
	TArray<FString> Found;
	IFileManager::Get().FindFiles(Found, *FPaths::Combine(Data, TEXT("*.bsa")), true, false);
	int32 Bad = 0;
	TArray<FString> List;
	for (const FString& A : Found)
	{
		FBsa B;
		if (!B.Open(FPaths::Combine(Data, A))) { UE_LOG(LogDumpRefs, Error, TEXT("cannot open %s"), *A); ++Bad; continue; }
		int32 Got = 0;
		for (int32 i = 0; i < B.Names.Num(); ++i)
		{
			List.Add(A + TEXT("\t") + B.Names[i]);
			const bool bWant = !Only.IsEmpty() && B.Names[i].Contains(Only);
			if (i % Every && !bAll && !bWant) continue;
			TArray<uint8> Bytes;
			if (!B.Read(B.Names[i], Bytes)) { UE_LOG(LogDumpRefs, Error, TEXT("cannot read %s in %s"), *B.Names[i], *A); ++Bad; continue; }
			if (i % Every && !bWant) continue;
			FFileHelper::SaveArrayToFile(Bytes, *FPaths::Combine(Out, FPaths::GetBaseFilename(A), B.Names[i]));
			++Got;
		}
		UE_LOG(LogDumpRefs, Display, TEXT("%s: v%u, %d files, %d sample files written"), *A, B.Version, B.Names.Num(), Got);
	}
	FFileHelper::SaveStringArrayToFile(List, *FPaths::Combine(Out, TEXT("bsa_files.txt")));
	UE_LOG(LogDumpRefs, Display, TEXT("%d archives, %d files, %d errors"), Found.Num(), List.Num(), Bad);
	return Bad ? 1 : 0;
}

// Every Papyrus script (.pex) in every archive: read with FPex, written back with FPex::Save and compared with the file
// (every byte must match), and <Out>\<archive>.dump.txt = FPex::Dump of each, by file name.
int32 DumpScripts(const FString& Data, const FString& Out)
{
	TArray<FString> Found;
	IFileManager::Get().FindFiles(Found, *FPaths::Combine(Data, TEXT("*.bsa")), true, false);
	int32 Bad = 0, All = 0, Same = 0, Differ = 0, Archives = 0;
	for (const FString& A : Found)
	{
		FBsa B;
		if (!B.Open(FPaths::Combine(Data, A))) { UE_LOG(LogDumpRefs, Error, TEXT("cannot open %s"), *A); ++Bad; continue; }
		TArray<FString> Names; for (const FString& N : B.Names) if (N.EndsWith(TEXT(".pex"))) Names.Add(N);
		if (Names.IsEmpty()) continue;
		++Archives;
		Names.Sort([](const FString& X, const FString& Y) { return FPaths::GetCleanFilename(X) < FPaths::GetCleanFilename(Y); });
		FString Dump; int32 Here = 0;
		for (const FString& N : Names)
		{
			TArray<uint8> Bytes, Again; FPex P; FString E;
			++All;
			if (!B.Read(N, Bytes)) { UE_LOG(LogDumpRefs, Error, TEXT("cannot read %s in %s"), *N, *A); ++Bad; continue; }
			if (!P.Load(Bytes, E)) { UE_LOG(LogDumpRefs, Error, TEXT("%s in %s: %s"), *N, *A, *E); ++Bad; continue; }
			Dump += TEXT("== ") + FPaths::GetCleanFilename(N) + TEXT("\n") + P.Dump();
			if (!P.Save(Again, E)) { UE_LOG(LogDumpRefs, Error, TEXT("%s in %s: write: %s"), *N, *A, *E); ++Differ; continue; }
			int32 At = 0; while (At < Bytes.Num() && At < Again.Num() && Bytes[At] == Again[At]) ++At;
			if (At == Bytes.Num() && At == Again.Num()) { ++Same; ++Here; continue; }
			if (Differ++ < 20) UE_LOG(LogDumpRefs, Error, TEXT("%s in %s: written back differs at byte %d (%d bytes, written %d)"), *N, *A, At, Bytes.Num(), Again.Num());
		}
		FFileHelper::SaveStringToFile(Dump, *FPaths::Combine(Out, FPaths::GetBaseFilename(A) + TEXT(".dump.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		UE_LOG(LogDumpRefs, Display, TEXT("%s: %d scripts, %d written back the same"), *A, Names.Num(), Here);
	}
	UE_LOG(LogDumpRefs, Display, TEXT("scripts: %d in %d archives; %d read errors; written back: %d the same, %d differ"), All, Archives, Bad, Same, Differ);
	return Bad || Differ ? 1 : 0;
}

// Every model the placed objects use: find it in the archives, read it with FNif, count what came out.
int32 TestModels(const FGameData& G, const FString& Data, const FString& OutDir, const FString& Show, bool bLod, bool bSpots)   // Show: list the parts of models whose path has this; bLod: also the Tamriel far-view files; bSpots: -MatSpots (Saved\mat_spots.txt)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, G.Plugins, Arcs, Where);
	int32 Dupes = -Where.Num(); for (const FBsa& A : Arcs) Dupes += A.Names.Num();
	const TArray<FBsa>& Found = Arcs;
	TSet<FString> Models;
	TMap<FString, FString> UsedAs;                                              // model -> the kind of record that places it (DOOR / ACTI / FURN / CONT: how they move when used)
	for (const TPair<uint32, FRef>& It : G.Refs)
		if (const FRecordInfo* B = G.Records.Find(It.Value.Base))
			if (!(It.Value.Flags & 0x20) && !B->Model.IsEmpty())
			{
				const FString M = (TEXT("meshes\\") + B->Model.Replace(TEXT("/"), TEXT("\\"))).ToLower(); Models.Add(M);
				if (B->Sig == TEXT("DOOR") || B->Sig == TEXT("ACTI") || B->Sig == TEXT("FURN") || B->Sig == TEXT("CONT")) UsedAs.Add(M, B->Sig);
			}
	TMap<FString, int32> UseMove, UseSeq;                                        // "<sig> graph|sequences|both|still" -> models; sequence names on used objects -> models
	FRandomStream Rand(1);
	for (const TPair<uint32, FRef>& It : G.Refs)                               // actor models (body, armour, FaceGen head), pick lists rolled with seed 1
		if (const FRecordInfo* B = G.Records.Find(It.Value.Base); B && !(It.Value.Flags & 0x20) && (B->Sig == TEXT("NPC_") || B->Sig == TEXT("LVLN")))
		{
			FActorLooks L;
			if (!GameFiles::Looks(G, It.Value.Base, 1, Rand, L)) continue;
			TArray<FString> Ms = GameFiles::ActorModels(G, L);
			Ms.Add(L.Skeleton);
			for (const FString& M : Ms) { TArray<FString> Two; M.ParseIntoArray(Two, TEXT("|")); for (const FString& X : Two) if (Where.Contains(X)) Models.Add(X); }
		}
	for (const TPair<uint32, FRecordInfo>& R : G.Records)                       // addon node models (hung on BSValueNodes)
		if (R.Value.Sig == TEXT("ADDN") && !R.Value.Model.IsEmpty())
		{
			Models.Add((TEXT("meshes\\") + R.Value.Model.Replace(TEXT("/"), TEXT("\\"))).ToLower());
			GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 4) UE_LOG(LogDumpRefs, Display, TEXT("ADDN %d %s %s"), *(const int32*)P, *R.Value.Edid, *R.Value.Model); });
		}
	for (const TPair<FString, int32>& W : Where)                               // every FaceGen head in the archives
		if (W.Key.StartsWith(TEXT("meshes\\actors\\character\\facegendata\\facegeom\\")) && W.Key.EndsWith(TEXT(".nif"))) Models.Add(W.Key);
	if (bLod)
		for (const TPair<FString, int32>& W : Where)
			if (W.Key.StartsWith(TEXT("meshes\\terrain\\tamriel\\")) && (W.Key.EndsWith(TEXT(".btr")) || W.Key.EndsWith(TEXT(".bto")))) Models.Add(W.Key);
	if (!Show.IsEmpty()) for (const TPair<FString, int32>& W : Where) if (W.Key.Contains(Show) && W.Key.EndsWith(TEXT(".nif"))) Models.Add(W.Key);   // also models nothing places (the sky: meshes\sky\)
	TArray<FString> List = Models.Array();
	List.Sort();

	FCriticalSection Lock;
	TMap<FString, int32> Errors, Types, Missing, HitNotes, FxNotes, Glow, NotRead;  TMap<FString, FString> NotReadEg;   // NotReadEg: first model (by name) per kind; NotRead: the gap list (FNif::NotRead); Glow: lighting-shader parts by shader type, glow texture, SLSF flags, emissive (checks the glow read)
	TMap<FString, int64> Filled;                   // what the newer readers found (furniture spots, text keys, shader tracks, particle rules...)
	TMap<FString, TPair<int32, FString>> MatUse;   // material census: "used|SKIPPED <feature>" -> parts, first model (by name)
	TMap<FString, TArray<FString>> MatOf; TMap<FString, FBox3f> MatBox;   // per model: its skipped features, its size (for -MatSpots)
	int64 Systems = 0, Anims = 0, RestSame = 0, RestTurned = 0;
	TMap<int32, int32> HitLayers;
	TArray<float> HitRatio;                    // collision size / model size, per model that has both (1.0 = Havok scale right)
	int64 HitModels = 0, HitTris = 0;
	int64 WindAlong = 0, WindAgainst = 0;
	int64 SkinCopy = 0, SkinMapped = 0, NaNModels = 0, NaNPoints = 0, SkinBones = 0, SkinPlain = 0, SkinNoBone = 0, SkinUnweighted = 0;
	int64 Ok = 0, Shapes = 0, Verts = 0, Tris = 0, NoTri = 0, BadIndex = 0, Skinned = 0; double NormSum = 0; int64 NormN = 0;
	TArray<FString> Lines;
	const double T0 = FPlatformTime::Seconds();
	ParallelFor(List.Num(), [&](int32 i)
	{
		const int32* A = Where.Find(List[i]);
		TArray<uint8> Bytes; FNif N; FString Err;
		N.bDescribe = !Show.IsEmpty() && List[i].Contains(Show);
		const bool bRead = A && Arcs[*A].Read(List[i], Bytes);
		const bool bOk = bRead && N.Parse(Bytes, Err);
		int64 V = 0, T = 0, Bad = 0, NaN = 0; double Ns = 0; int64 Nn = 0;
		for (const FNifShape& S : N.Shapes)
		{
			V += S.Pos.Num(); T += S.Index.Num() / 3;
			for (uint32 x : S.Index) if (x >= uint32(S.Pos.Num())) ++Bad;
			for (const FVector3f& P : S.Pos) NaN += P.ContainsNaN();
			for (const FVector3f& Nm : S.Normal) { Ns += Nm.Size(); ++Nn; }
		}
		FScopeLock L(&Lock);
		if (!A) { Missing.FindOrAdd(List[i])++; return; }
		if (!bOk) { Errors.FindOrAdd(bRead ? Err.Left(40) : TEXT("archive read failed"))++; Lines.Add(List[i] + TEXT("\tFAIL\t") + Err); return; }
		if (NaN) { ++NaNModels; NaNPoints += NaN; Lines.Add(FString::Printf(TEXT("NAN\t%s\tpoints %lld"), *List[i], NaN)); if (NaNModels <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  NaN points: %s (%lld)"), *List[i], NaN); }
		++Ok; Shapes += N.Shapes.Num(); Verts += V; Tris += T; BadIndex += Bad; NormSum += Ns; NormN += Nn; SkinCopy += N.SkinCopy; SkinMapped += N.SkinMapped;
		SkinBones += N.SkinBones; SkinPlain += N.SkinPlain; SkinNoBone += N.SkinNoBone; SkinUnweighted += N.SkinUnweighted;
		for (const FString& Ty : N.BlockTypes) Types.FindOrAdd(Ty)++;
		if (const FString* Sg = UsedAs.Find(List[i]))
		{
			bool bNamed = false; for (const FNif::FSequence& S : N.Sequences) if (S.Cycle != 0) { bNamed = true; UseSeq.FindOrAdd(*Sg + TEXT(" ") + S.Name)++; }
			++UseMove.FindOrAdd(*Sg + (N.BehaviorGraph.IsEmpty() ? (bNamed ? TEXT(" sequences") : TEXT(" still")) : (bNamed ? TEXT(" both") : TEXT(" graph"))));
		}
		for (const TPair<FString, int32>& H : N.FxNotes) FxNotes.FindOrAdd(H.Key) += H.Value;
		for (const FNifShape& S : N.Shapes) if (S.LightType >= 0)              // material census: which lit-shader features parts use (nif.xml), and if our material reads them
		{
			const auto Has = [&](int32 Slot) { return S.Textures.IsValidIndex(Slot) && !S.Textures[Slot].IsEmpty(); };
			const auto Mat = [&](const TCHAR* F, bool bUsed) { const FString K = FString::Printf(TEXT("%s\t%s"), bUsed ? TEXT("used") : TEXT("SKIPPED"), F); TPair<int32, FString>& C = MatUse.FindOrAdd(K); ++C.Key; if (C.Value.IsEmpty() || List[i] < C.Value) C.Value = List[i]; if (!bUsed) MatOf.FindOrAdd(List[i]).AddUnique(K); };
			static const TCHAR* TypeNames[] = {TEXT("default"), TEXT("env map"), TEXT("glow"), TEXT("parallax"), TEXT("face tint"), TEXT("skin tint"), TEXT("hair tint"), TEXT("parallax occ"), TEXT("landscape"), TEXT("lod landscape"), TEXT("snow"), TEXT("multilayer parallax"), TEXT("tree anim"), TEXT("lod objects"), TEXT("sparkle snow"), TEXT("lod objects hd"), TEXT("eye env map"), TEXT("cloud"), TEXT("lod landscape noise"), TEXT("landscape lod blend"), TEXT("dismemberment")};
			Mat(*(TEXT("shader type ") + FString(S.LightType < 21 ? TypeNames[S.LightType] : TEXT("?"))), S.LightType == 0 || S.LightType == 2);
			Mat(TEXT("lit parts (shine on/off from SLSF1 0)"), true);
			if (!MatBox.Contains(List[i])) { FBox3f B(ForceInit); for (const FNifShape& Q : N.Shapes) for (const FVector3f& P : Q.Pos) B += P; MatBox.Add(List[i], B); }
			if (S.Flags1 & 1) Mat(*FString::Printf(TEXT("specular on: glossiness %s, strength %s, colour %s"), S.Gloss < 20 ? TEXT("<20") : S.Gloss < 60 ? TEXT("20-60") : S.Gloss < 150 ? TEXT("60-150") : TEXT(">=150"),
				S.SpecStrength < 0.5f ? TEXT("<0.5") : S.SpecStrength < 1.5f ? TEXT("0.5-1.5") : TEXT(">=1.5"), S.SpecColor.Equals(FLinearColor::White, 0.02f) ? TEXT("white") : TEXT("tinted")), false);
			if (Has(1) && (S.Flags1 & 1)) Mat(TEXT("shine mask = normal map alpha (slot 1)"), false);
			if (S.Flags1 & (1u << 12)) Mat(TEXT("model space normals (SLSF1 12): normal map is not tangent space"), false);
			if ((S.Flags1 & (1u << 7)) || S.LightType == 1) Mat(*FString::Printf(TEXT("env map / reflection (SLSF1 7 or type 1): cube %s, mask %s"), Has(4) ? TEXT("yes") : TEXT("no"), Has(5) ? TEXT("yes") : TEXT("no")), false);
			if ((S.Flags1 & (1u << 11)) || S.LightType == 3) Mat(*FString::Printf(TEXT("parallax (SLSF1 11 or type 3): height map %s"), Has(3) ? TEXT("yes") : TEXT("no")), false);
			if ((S.Flags1 & (1u << 28)) || S.LightType == 7) Mat(TEXT("parallax occlusion (SLSF1 28 or type 7)"), false);
			if ((S.Flags2 & (1u << 24)) || S.LightType == 11) Mat(TEXT("multilayer parallax (SLSF2 24 or type 11)"), false);
			if (S.Flags2 & (1u << 25)) Mat(TEXT("soft lighting (SLSF2 25)"), false);
			if (S.Flags2 & (1u << 26)) Mat(TEXT("rim lighting (SLSF2 26)"), false);
			if (S.Flags2 & (1u << 27)) Mat(*FString::Printf(TEXT("back lighting (SLSF2 27): map %s"), Has(7) ? TEXT("yes") : TEXT("no")), false);
			if (S.Flags1 & (1u << 17)) Mat(TEXT("eye env map (SLSF1 17)"), false);
			if (S.Flags1 & (1u << 21)) Mat(TEXT("facegen RGB tint (SLSF1 21)"), false);
			if (S.Flags2 & (1u << 21)) Mat(TEXT("anisotropic lighting (SLSF2 21)"), false);
			if (S.Flags2 & (1u << 29)) Mat(TEXT("tree anim (SLSF2 29): vertex sway"), false);
			if (S.MatAlpha < 0.99f) Mat(TEXT("material alpha < 1"), false);
			if (!FMath::IsFinite(S.Gloss) || S.Gloss < 0 || S.Gloss > 999 || S.SpecStrength < 0 || S.SpecStrength > 10) Mat(TEXT("READ CHECK: glossiness / strength outside nif.xml range"), false);
		}
		for (const FNifShape& S : N.Shapes) if (S.LightType >= 0)
			Glow.FindOrAdd(FString::Printf(TEXT("type %d, slot 2 %s, SLSF1 Own_Emit %d, SLSF2 Glow_Map %d, emissive %s, multiple %s"), S.LightType, S.Textures.IsValidIndex(2) && !S.Textures[2].IsEmpty() ? TEXT("texture") : TEXT("empty"),
				(S.Flags1 >> 22) & 1, (S.Flags2 >> 6) & 1, S.Emit.R + S.Emit.G + S.Emit.B > 0 ? TEXT("colour") : TEXT("black"), S.EmitMult > 0 ? TEXT(">0") : TEXT("0")))++;
		Systems += N.Particles.Num(); Anims += N.Anims.Num(); RestSame += N.RestSame; RestTurned += N.RestTurned;
		for (const TPair<FString, int32>& H : N.HitNotes) HitNotes.FindOrAdd(H.Key) += H.Value;
		for (const TPair<FString, int32>& H : N.NotRead) { NotRead.FindOrAdd(H.Key) += H.Value; FString& Eg = NotReadEg.FindOrAdd(H.Key); if (Eg.IsEmpty() || List[i] < Eg) Eg = List[i]; }
		{
			auto Fl = [&](const TCHAR* K, int64 V) { if (V) Filled.FindOrAdd(K) += V; };
			Fl(TEXT("furniture spots"), N.Markers.Num()); Fl(TEXT("models with their own behavior graph"), !N.BehaviorGraph.IsEmpty()); Fl(TEXT("sequences"), N.Sequences.Num());
			int64 Tk = N.NodeKeys.Num(); for (const FNif::FSequence& Q : N.Sequences) Tk += Q.Keys.Num(); Fl(TEXT("text keys"), Tk);
			for (const FNifAnim& An : N.Anims) Fl(TEXT("billboard nodes (movers facing the camera)"), An.Billboard >= 0);
			for (const FNifShape& S : N.Shapes) { for (const FNifTrack& Tr : S.Tracks) Filled.FindOrAdd(TEXT("shader track ") + Tr.Var)++; Fl(TEXT("parts with a UV scroll"), !S.UVSpeed.IsZero()); }
			for (const FNifParticles& P : N.Particles) { Fl(TEXT("particle death spawn"), P.DeathSpawn.bOn); Fl(TEXT("particle bombs"), P.Bombs.Num()); Fl(TEXT("particle colliders"), P.Colliders.Num()); Fl(TEXT("spherical gravity"), P.SphereGravity != 0); Fl(TEXT("inherit velocity"), P.InheritChance > 0); Fl(TEXT("strip systems"), P.bStrip); }
			for (const FNif::FJoint& J : N.Joints) Fl(TEXT("breakable joints"), J.Break > 0);
		}
		for (const TPair<int32, int32>& H : N.HitLayers) HitLayers.FindOrAdd(H.Key) += H.Value;
		if (List[i].EndsWith(TEXT("prisonercarriage01.nif")) || List[i].EndsWith(TEXT("harness.nif"))) { TArray<FString> NodeNames; for (const TPair<FString, FNifXf>& Nd : N.NodeAt) NodeNames.Add(FString::Printf(TEXT("%s(%.0f %.0f %.0f)"), *Nd.Key, Nd.Value.T.X, Nd.Value.T.Y, Nd.Value.T.Z)); UE_LOG(LogDumpRefs, Display, TEXT("nodes %s: %s"), *List[i], *FString::Join(NodeNames, TEXT(" "))); }
		if (List[i].Contains(TEXT("prisonercarriage")) || List[i].Contains(TEXT("cabbage")) || List[i].Contains(TEXT("bucket01"))) for (const FNif::FBody& Bd : N.Bodies)   // check: physics values read (mass, damping, gravity factor, friction, restitution, motion system)
			UE_LOG(LogDumpRefs, Display, TEXT("body %s: node %s at %s, %d convex parts (bounds %s),  layer %u filter flags %02X group %u mass %.2f damping %.3f %.3f gravity %.2f friction %.2f restitution %.2f motion %u quality %u max speed %.1f m/s %.1f rad/s penetration %.3f"), *List[i], *Bd.Node, *Bd.At.ToString(), Bd.Hulls.Num(), *[&Bd] { FBox3f Bx(ForceInit); for (const TArray<FVector3f>& H : Bd.Hulls) for (const FVector3f& P : H) Bx += P; return Bx.ToString(); }(), Bd.Layer, Bd.FilterFlags, Bd.Group, Bd.Mass, Bd.LinDamp, Bd.AngDamp, Bd.Gravity, Bd.Friction, Bd.Restitution, Bd.Motion, Bd.Quality, Bd.MaxLin, Bd.MaxAng, Bd.Depth);
		if (List[i].Contains(TEXT("prisonercarriage")) || List[i].Contains(TEXT("cabbage")) || List[i].Contains(TEXT("bucket01"))) for (const FNif::FJoint& J : N.Joints)
			UE_LOG(LogDumpRefs, Display, TEXT("joint %s: %s bodies %d-%d pivot %s (A vs B %.2f apart) axis %s min %.3f max %.3f friction %.2f"), *List[i], *J.Kind, J.A, J.B, *J.Pivot.ToString(), J.Miss, *J.Axis.ToString(), J.Min, J.Max, J.Friction);
		if (N.Hit.Num())
		{
			++HitModels; HitTris += N.Hit.Num() / 3;
			FBox3f HB(ForceInit), VB(ForceInit);
			for (const FVector3f& P : N.Hit) HB += P;
			for (const FNifShape& S : N.Shapes) for (const FVector3f& P : S.Pos) VB += P;
			if (VB.IsValid && VB.GetSize().Size() > 1) HitRatio.Add(HB.GetSize().Size() / VB.GetSize().Size());
			if (!Show.IsEmpty() && List[i].Contains(Show))
				Lines.Add(FString::Printf(TEXT("HIT\t%s\ttris %d\tcollision box %s\tmodel box %s"), *List[i], N.Hit.Num() / 3, *HB.ToString(), *VB.ToString()));
		}
		for (const FNifShape& S : N.Shapes) { if (S.Index.IsEmpty()) ++NoTri; if (S.bSkinned) ++Skinned; }
		for (const FNifShape& S : N.Shapes)                                        // winding: (b-a) x (c-a) along the stored normal or against it
			if (S.Normal.Num() == S.Pos.Num())
				for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
				{
					if (FMath::Max3(S.Index[t], S.Index[t + 1], S.Index[t + 2]) >= uint32(S.Pos.Num())) continue;
					const FVector3f& P0 = S.Pos[S.Index[t]]; const FVector3f X = FVector3f::CrossProduct(S.Pos[S.Index[t + 1]] - P0, S.Pos[S.Index[t + 2]] - P0);
					const float D = FVector3f::DotProduct(X, S.Normal[S.Index[t]] + S.Normal[S.Index[t + 1]] + S.Normal[S.Index[t + 2]]);
					(D > 0 ? WindAlong : WindAgainst)++;
				}
		if (!Show.IsEmpty() && List[i].Contains(Show))
			for (const FNifShape& S : N.Shapes)
			{
				FBox3f B(ForceInit); for (const FVector3f& P : S.Pos) B += P;
				const FLookChoice C = DovahLooks::Decide(S);
				Lines.Add(FString::Printf(TEXT("SHAPE\t%s\t%s\t%s\t%s\tflags %08X %08X\talpha %04X/%u\tlook %s\tverts %d tris %d\tsize %.0f %.0f %.0f\tat %.0f %.0f %.0f\ttex %s\ttype %d emit %.3f %.3f %.3f x %.3f"),
					*List[i], *S.Name, *S.Type, *S.Shader, S.Flags1, S.Flags2, S.AlphaFlags, S.AlphaThreshold, *C.Path(), S.Pos.Num(), S.Index.Num() / 3,
					B.IsValid ? B.GetSize().X : 0, B.IsValid ? B.GetSize().Y : 0, B.IsValid ? B.GetSize().Z : 0,
					B.IsValid ? B.GetCenter().X : 0, B.IsValid ? B.GetCenter().Y : 0, B.IsValid ? B.GetCenter().Z : 0, S.Textures.Num() ? *S.Textures[0] : TEXT(""),
					S.LightType, S.Emit.R, S.Emit.G, S.Emit.B, S.EmitMult));
			}
		if (!Show.IsEmpty() && List[i].Contains(Show))
			for (const FNifShape& S : N.Shapes)
			{
				FBox2f U(ForceInit); for (const FVector2f& Uv : S.UV) U += Uv;
				FBox3f Pb(ForceInit); for (const FVector3f& P : S.Pos) Pb += P;
				int32 A0 = 255, A1 = 0; FVector3f Avg = FVector3f::ZeroVector;
				for (const FColor& Cl : S.Color) { A0 = FMath::Min<int32>(A0, Cl.A); A1 = FMath::Max<int32>(A1, Cl.A); Avg += FVector3f(Cl.R, Cl.G, Cl.B) / FMath::Max(1, S.Color.Num()); }
				Lines.Add(FString::Printf(TEXT("UV\t%s\t%s\tuv %s\tz %.0f..%.0f\tcolours %d (alpha %d..%d, rgb %.0f %.0f %.0f)\ttextures %s"), *List[i], *S.Name, *U.ToString(), Pb.Min.Z, Pb.Max.Z,
					S.Color.Num(), A0, A1, Avg.X, Avg.Y, Avg.Z, *FString::Join(S.Textures, TEXT(" | "))));
			}
		if (!Show.IsEmpty() && List[i].Contains(Show))
			for (const FNifShape& S : N.Shapes)
				if (S.Shader == TEXT("BSEffectShaderProperty"))
					Lines.Add(FString::Printf(TEXT("FX\t%s\t%s\tuv scale %.2f %.2f offset %.2f %.2f speed %.3f %.3f\tfalloff %.2f %.2f %.2f %.2f\tbase %.2f %.2f %.2f %.2f x %.2f\tsoft %.0f\tlight %d\tSLSF1 %08X SLSF2 %08X\t%s"), *List[i], *S.Name,
						S.UVScale.X, S.UVScale.Y, S.UVOffset.X, S.UVOffset.Y, S.UVSpeed.X, S.UVSpeed.Y, S.Falloff[0], S.Falloff[1], S.Falloff[2], S.Falloff[3],
						S.BaseColor.R, S.BaseColor.G, S.BaseColor.B, S.BaseColor.A, S.BaseScale, S.SoftDepth, S.LightInfluence, S.Flags1, S.Flags2, S.Textures.Num() ? *S.Textures[0] : TEXT("")));
		if (!Show.IsEmpty() && List[i].Contains(Show))                         // sky parts: type, texture, and each point (x y z, colour RGBA)
			for (const FNifShape& S : N.Shapes) if (S.SkyType >= 0)
			{
				Lines.Add(FString::Printf(TEXT("SKY\t%s\t%s\ttype %d\ttex %s\tuv scale %.2f %.2f offset %.2f %.2f"), *List[i], *S.Name, S.SkyType, S.Textures.Num() ? *S.Textures[0] : TEXT(""), S.UVScale.X, S.UVScale.Y, S.UVOffset.X, S.UVOffset.Y));
				for (int32 v = 0; v < S.Pos.Num() && v < S.Color.Num(); ++v) Lines.Add(FString::Printf(TEXT("SKYPT\t%s\t%s\t%.1f %.1f %.1f\t%d %d %d %d"), *List[i], *S.Name, S.Pos[v].X, S.Pos[v].Y, S.Pos[v].Z, S.Color[v].R, S.Color[v].G, S.Color[v].B, S.Color[v].A));
			}
		for (const FString& Tl : N.Tree) Lines.Add(TEXT("TREE\t") + List[i] + TEXT("\t") + Tl);
		if (!Show.IsEmpty() && List[i].Contains(Show) && N.Shapes.IsEmpty() && N.Particles.IsEmpty())
			Lines.Add(FString::Printf(TEXT("EMPTY\t%s\thidden %d\tblocks %s"), *List[i], N.Hidden, *FString::Join(N.BlockTypes, TEXT(" "))));
		if (!Show.IsEmpty() && List[i].Contains(Show))
			for (const FNifParticles& P : N.Particles)
				Lines.Add(FString::Printf(TEXT("PSYS\t%s\t%s\t%s\tat %.0f %.0f %.0f z-axis %.2f %.2f %.2f box %.0f %.0f %.0f\trate %.2f max %d life %.2f+-%.2f\tspeed %.1f+-%.1f decl %.2f+-%.2f planar %.2f+-%.2f\tradius %.1f+-%.1f\tgravity %.1f %.1f %.1f turb %.1f drag %.2f decay %.4f from %.0f %.0f %.0f\tspin %.2f+-%.2f angle %.2f+-%.2f sign %d\tcolour %.2f %.2f %.2f %.2f\tfade %.2f %.2f %.2f %.2f %.2f %.2f c1 %s c2 %s c3 %s\tscales %s\tframes %d (%s) subtex %d %s\tworld %d on %s (%.2f..%.2f s)\tlook %s tex %s flags %08X %08X alpha %04X base %.2f %.2f %.2f %.2f"),
					*List[i], *P.Look.Name, *(P.Emitter + FString::Printf(TEXT(" pts %d tris %d vel %u from %u"), P.EmitPos.Num(), P.EmitTri.Num() / 3, P.VelType, P.EmitFrom)), P.At.X, P.At.Y, P.At.Z, P.AxisZ.X, P.AxisZ.Y, P.AxisZ.Z, P.Box.X, P.Box.Y, P.Box.Z, P.BirthRate, P.Max, P.Life, P.LifeVar,
					P.Speed, P.SpeedVar, P.Decl, P.DeclVar, P.Planar, P.PlanarVar, P.Radius, P.RadiusVar, P.Gravity.X, P.Gravity.Y, P.Gravity.Z, P.Turbulence, P.Drag, P.Decay, P.GravityAt.X, P.GravityAt.Y, P.GravityAt.Z,
					P.Spin, P.SpinVar, P.Angle, P.AngleVar, int32(P.bRandomSpinSign), P.Color.R, P.Color.G, P.Color.B, P.Color.A,
					P.Fade[0], P.Fade[1], P.Fade[2], P.Fade[3], P.Fade[4], P.Fade[5], *P.Colors[0].ToString(), *P.Colors[1].ToString(), *P.Colors[2].ToString(),
					*FString::JoinBy(P.Scales, TEXT(" "), [](float F) { return FString::Printf(TEXT("%.2f"), F); }), P.Frames.Num(), *FString::JoinBy(P.Frames, TEXT(" "), [](const FVector4f& F) { return FString::Printf(TEXT("%.2f,%.2f,%.2f,%.2f"), F.X, F.Y, F.Z, F.W); }),
					int32(P.bSubTex), *FString::JoinBy(TArrayView<const float>(P.SubTex, 7), TEXT(" "), [](float F) { return FString::Printf(TEXT("%.1f"), F); }), int32(P.bWorld), *FString::JoinBy(P.OnKeys, TEXT(" "), [](const FVector2f& K) { return FString::Printf(TEXT("%.2f=%d"), K.X, int32(K.Y)); }), P.LoopStart, P.LoopStop,
					*P.Look.Shader, P.Look.Textures.Num() ? *P.Look.Textures[0] : TEXT(""), P.Look.Flags1, P.Look.Flags2, P.Look.AlphaFlags,
					P.Look.BaseColor.R, P.Look.BaseColor.G, P.Look.BaseColor.B, P.Look.BaseColor.A));
		for (const FNifShape& S : N.Shapes)
			if (S.Outside) Lines.Add(FString::Printf(TEXT("OUTSIDE\t%s\t%s\t%s\tverts %d outside %d"), *List[i], *S.Name, *S.Type, S.Pos.Num(), S.Outside));
		FBox3f Box(ForceInit);                                                    // stretched triangles: an edge over half the model size
		for (const FNifShape& S : N.Shapes) for (const FVector3f& P : S.Pos) Box += P;
		const float Big = Box.IsValid ? (Box.Max - Box.Min).Size() * 0.5f : 0;
		for (const FNifShape& S : N.Shapes)
		{
			int32 Long = 0;
			for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
			{
				const FVector3f &P0 = S.Pos[S.Index[t]], &P1 = S.Pos[S.Index[t + 1]], &P2 = S.Pos[S.Index[t + 2]];
				if (FMath::Max3((P0 - P1).Size(), (P1 - P2).Size(), (P2 - P0).Size()) > Big) ++Long;
			}
			if (Long * 20 > S.Index.Num() / 3 && S.Index.Num() > 0)
				Lines.Add(FString::Printf(TEXT("STRETCH\t%s\t%s\t%s\tshader %s\tflags %08X %08X\tverts %d tris %d long %d"), *List[i], *S.Type, *S.Name, *S.Shader, S.Flags1, S.Flags2, S.Pos.Num(), S.Index.Num() / 3, Long));
		}
		Lines.Add(FString::Printf(TEXT("%s\tok\tbs%u\tshapes %d\tverts %lld\ttris %lld"), *List[i], N.BsVersion, N.Shapes.Num(), V, T));
	});
	UE_LOG(LogDumpRefs, Display, TEXT("%d archives, %d names found in more than one; %d models: %lld read, %d not in any archive, %d failed, %.1f s"),
		Found.Num(), Dupes, List.Num(), Ok, Missing.Num(), List.Num() - int32(Ok) - Missing.Num(), FPlatformTime::Seconds() - T0);
	UE_LOG(LogDumpRefs, Display, TEXT("shapes %lld (no triangles %lld, skinned %lld), points %lld, triangles %lld, bad indices %lld, mean normal length %.4f"),
		Shapes, NoTri, Skinned, Verts, Tris, BadIndex, NormN ? NormSum / NormN : 0.0);
	UE_LOG(LogDumpRefs, Display, TEXT("skinned parts: %lld placed by bone weights, %lld by their node (no weights), %lld bones not found, %lld points with no weight"), SkinBones, SkinPlain, SkinNoBone, SkinUnweighted);
	UE_LOG(LogDumpRefs, Display, TEXT("points that are not numbers (NaN): %lld in %lld models"), NaNPoints, NaNModels);
	UE_LOG(LogDumpRefs, Display, TEXT("skin partitions: %lld read from Triangles Copy, %lld through the vertex map"), SkinCopy, SkinMapped);
	for (const TPair<FString, int32>& E : Errors) UE_LOG(LogDumpRefs, Display, TEXT("  fail x%d: %s"), E.Value, *E.Key);
	UE_LOG(LogDumpRefs, Display, TEXT("winding: %lld triangles turn counter-clockwise round their normal, %lld clockwise"), WindAlong, WindAgainst);
	HitRatio.Sort();
	int32 Near = 0; for (float R : HitRatio) Near += R > 0.8f && R < 1.25f;
	UE_LOG(LogDumpRefs, Display, TEXT("collision: %lld models, %lld triangles; collision/model size median %.3f (10%% %.3f, 90%% %.3f), %d of %d within 0.8-1.25"),
		HitModels, HitTris, HitRatio.Num() ? HitRatio[HitRatio.Num() / 2] : 0.f, HitRatio.Num() ? HitRatio[HitRatio.Num() / 10] : 0.f,
		HitRatio.Num() ? HitRatio[HitRatio.Num() * 9 / 10] : 0.f, Near, HitRatio.Num());
	UE_LOG(LogDumpRefs, Display, TEXT("particle systems read: %lld; moving nodes %lld; rest pose turn = node turn %lld, = node turn flipped %lld"), Systems, Anims, RestSame, RestTurned);
	for (const TPair<FString, int32>& H : FxNotes) UE_LOG(LogDumpRefs, Display, TEXT("  particles x%d: %s"), H.Value, *H.Key);
	Glow.KeySort([](const FString& A, const FString& B) { return A < B; });
	for (const TPair<FString, int32>& H : Glow) UE_LOG(LogDumpRefs, Display, TEXT("  lit part x%d: %s"), H.Value, *H.Key);
	MatUse.ValueSort([](const TPair<int32, FString>& A, const TPair<int32, FString>& B) { return A.Key > B.Key; });
	for (const TPair<FString, TPair<int32, FString>>& M : MatUse)
	{
		UE_LOG(LogDumpRefs, Display, TEXT("  material x%d: %s  (e.g. %s)"), M.Value.Key, *M.Key, *M.Value.Value);
		Lines.Add(FString::Printf(TEXT("MAT\t%s\t%d\t%s"), *M.Key, M.Value.Key, *M.Value.Value));
	}
	if (bSpots)   // -MatSpots: a compare spot list (DK_COMPARE) looking at placed objects whose models use each skipped feature, most-used features first
	{
		// Per feature: one placed copy in the open world round Riverwood (the compare start: the game has loaded about 2 cells round it) and one
		// in an interior. Camera 30 degrees above, looking at it from its front (model -Y turned by its Z rotation; unchecked which way is front:
		// both games get the same view, so the compare is fair either way). Chosen by the models' own flags: a mod's model counts the same.
		uint32 Tamriel = 0; for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) Tamriel = R.Key;
		const FVector2f Start(22570, -44650);
		TArray<FString> Out = {TEXT("# Made by DumpRefs -Models -MatSpots: placed objects whose models use material features our material skips (census in models.txt, MAT lines)."),
			TEXT("# name x y z down heading hour slide [cell]: run with DK_COMPARE=<this file>, then DumpRefs -Compare=Saved\\Compare")};
		TArray<FString> Inside; TSet<uint32> Used;
		int32 Feat = 0;
		for (const TPair<FString, TPair<int32, FString>>& M : MatUse)
		{
			if (!M.Key.StartsWith(TEXT("SKIPPED")) || M.Key.Contains(TEXT("READ CHECK")) || Feat >= 12) continue;
			const FRef* Best[2] = {}; double BestD[2] = {DBL_MAX, DBL_MAX}; FString BestM[2]; FString BestCell;
			for (const TPair<uint32, FRef>& It : G.Refs)
			{
				const FRef& Rf = It.Value;
				if (Rf.Flags & (0x20 | 0x800)) continue;                                     // deleted, off at start
				const FRecordInfo* B = G.Records.Find(Rf.Base); const FRecordInfo* C = G.Records.Find(Rf.Cell);
				if (!B || !C || B->Model.IsEmpty() || B->Sig == TEXT("NPC_")) continue;
				const FString Path = (TEXT("meshes\\") + B->Model.Replace(TEXT("/"), TEXT("\\"))).ToLower();
				const TArray<FString>* F = MatOf.Find(Path); if (!F || !F->Contains(M.Key)) continue;
				const int32 k = C->World ? 0 : 1;
				if (Used.Contains(Rf.Form) || (k == 1 && C->Edid.Contains(TEXT("Test")))) continue;   // one spot per object; no test cells
				const double D = k == 0 ? (C->World == Tamriel ? FVector2f::Distance(FVector2f(Rf.Pos[0], Rf.Pos[1]), Start) : DBL_MAX) : double(Rf.Form);   // interior: lowest load-order FormID (the main game's first, stable)
				if (k == 0 && D > 8192) continue;
				if (D < BestD[k]) { BestD[k] = D; Best[k] = &Rf; BestM[k] = Path; if (k == 1) BestCell = C->Edid; }
			}
			if (!Best[0] && !Best[1]) continue;
			for (int32 k = 0; k < 2; ++k) if (Best[k]) Used.Add(Best[k]->Form);
			++Feat;
			for (int32 k = 0; k < 2; ++k) if (Best[k] && (k == 0 || !BestCell.IsEmpty()))
			{
				const FRef& Rf = *Best[k]; const FBox3f Bx = MatBox.FindRef(BestM[k]);
				// 2026-11-06 first run: at 120 units back and 30 degrees the real game's camera sat in the ground (ferns are placed half sunk),
				// so: at least 250 back and 100 higher, the look-down worked out from where it really is.
				const float Size = FMath::Max(Bx.IsValid ? Bx.GetSize().Size() * Rf.Scale : 100.f, 60.f), Dist = FMath::Clamp(Size * 1.5f, 250.f, 1500.f);
				const float Yaw = Rf.Rot[2]; const FVector2f Front(-FMath::Sin(Yaw), -FMath::Cos(Yaw));   // model -Y turned by Z (game: clockwise from north)
				const FVector3f Aim(Rf.Pos[0], Rf.Pos[1], Rf.Pos[2] + (Bx.IsValid ? Bx.GetCenter().Z * Rf.Scale : 0));
				const FVector3f Cam = Aim + FVector3f(Front.X * Dist * 0.866f, Front.Y * Dist * 0.866f, Dist * 0.5f + 100.f);
				const float Down = FMath::RadiansToDegrees(FMath::Atan2(Cam.Z - Aim.Z, Dist * 0.866f));
				const float Head = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Aim.X - Cam.X, Aim.Y - Cam.Y)) + 360.f, 360.f);
				FString Nm = FString::Printf(TEXT("mat%02d_%s"), Feat, k ? TEXT("in") : TEXT("out"));
				(k ? Inside : Out).Add(FString::Printf(TEXT("# %s: %s, ref %08X"), *M.Key.Mid(8), *BestM[k], Rf.Form));
				(k ? Inside : Out).Add(FString::Printf(TEXT("%s %.0f %.0f %.0f %.1f %.0f 14 0%s%s"), *Nm, Cam.X, Cam.Y, Cam.Z, Down, Head, k ? TEXT(" ") : TEXT(""), k ? *BestCell : TEXT("")));
			}
		}
		Out.Append(Inside);                                                                   // interior lines last (the compare loads the save after them)
		const FString File = FPaths::ProjectSavedDir() / TEXT("mat_spots.txt");
		FFileHelper::SaveStringArrayToFile(Out, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		UE_LOG(LogDumpRefs, Display, TEXT("material spots: %d lines for %d features -> %s"), Out.Num() - 2, Feat, *File);
	}
	for (const TPair<FString, int32>& H : HitNotes) UE_LOG(LogDumpRefs, Display, TEXT("  collision not read x%d: %s"), H.Value, *H.Key);
	UseMove.KeySort([](const FString& A, const FString& B) { return A < B; }); UseSeq.ValueSort([](int32 A, int32 B) { return A > B; });
	for (const TPair<FString, int32>& U : UseMove) UE_LOG(LogDumpRefs, Display, TEXT("  used objects: %s %d models"), *U.Key, U.Value);   // how DOOR / ACTI / FURN / CONT models move when used: own graph, played-once sequences, both, still
	{ int32 k = 0; for (const TPair<FString, int32>& U : UseSeq) if (k++ < 25) UE_LOG(LogDumpRefs, Display, TEXT("  used objects' sequence: %s %d"), *U.Key, U.Value); }
	NotRead.ValueSort([](int32 A, int32 B) { return A > B; });
	int64 NotReadAll = 0; for (const TPair<FString, int32>& H : NotRead) NotReadAll += H.Value;
	UE_LOG(LogDumpRefs, Display, TEXT("block kinds not read: %d kinds, %lld blocks"), NotRead.Num(), NotReadAll);
	for (const TPair<FString, int32>& H : NotRead) { UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s %d (e.g. %s)"), *H.Key, H.Value, *NotReadEg.FindRef(H.Key)); Lines.Add(FString::Printf(TEXT("NOTREAD\t%s\t%d"), *H.Key, H.Value)); }
	Filled.KeySort([](const FString& A, const FString& B) { return A < B; });
	for (const TPair<FString, int64>& H : Filled) UE_LOG(LogDumpRefs, Display, TEXT("  filled: %s %lld"), *H.Key, H.Value);
	HitLayers.KeySort([](int32 A, int32 B) { return A < B; });
	for (const TPair<int32, int32>& H : HitLayers) Lines.Add(FString::Printf(TEXT("LAYER\t%d\t%d"), H.Key, H.Value));
	Types.ValueSort([](int32 A, int32 B) { return A > B; });
	for (const TPair<FString, int32>& T : Types) Lines.Add(FString::Printf(TEXT("TYPE\t%s\t%d"), *T.Key, T.Value));
	for (const TPair<FString, int32>& M : Missing) Lines.Add(TEXT("MISSING\t") + M.Key);
	FFileHelper::SaveStringArrayToFile(Lines, *FPaths::Combine(OutDir, TEXT("models.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	return 0;
}

// World check: lights against xEdit's export (<lab>\xedit\lights.jsonl), land seams between neighbour cells, water + texture counts.
// -StartMap: the start menu's map layers from the game's own records, one picture <Lab>\v5\startmap.ppm, 10 px per cell, same
// grid as the map tiles (x = (cellX + 96) * 10, y = (96 - cellY) * 10, north up): red = road (path-texture layers, or a thin
// strip of default ground / LDirt02: see below), green = water (255; 100 = cobbled road, the main roads) (ground under the cell's water height, or the world's), blue = buildings
// (placed architecture: 255 houses/halls/towers, 120 walls).
int32 TestStartMap(const FGameData& G, const FString& Lab)
{
	uint32 Tamriel = 0;
	for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) Tamriel = R.Key;
	const FRecordInfo* W = G.Records.Find(Tamriel);
	if (!W) { UE_LOG(LogDumpRefs, Error, TEXT("no Tamriel world")); return 1; }
	float WorldWater = FLT_MAX;
	GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DNAM") && L >= 8) FMemory::Memcpy(&WorldWater, P + 4, 4); });   // WRLD DNAM: default land, default water
	constexpr int32 N = 1920;
	TArray<uint8> Img; Img.SetNumZeroed(N * N * 3);
	TMap<uint32, bool> IsRoad;
	auto Road = [&](uint32 T) { if (bool* B = IsRoad.Find(T)) return *B; const FRecordInfo* R = G.Records.Find(T); const FString Nm = (R ? R->Edid : FString()) + TEXT(" ") + GameFiles::Texture(G, T, 0);   // Skyrim's roads: LDirtPath01, LDirtSnowPath01, LSnowCobble01, ... (-ListGround)
		const bool B = T && (Nm.Contains(TEXT("road")) || Nm.Contains(TEXT("path")) || Nm.Contains(TEXT("cobble"))); IsRoad.Add(T, B); return B; };
	auto Cobble = [&](uint32 T) { const FRecordInfo* R = G.Records.Find(T); return T && R && R->Edid.Contains(TEXT("cobble")); };
	const auto Dirt02 = [&](uint32 T) { return T && GameFiles::Texture(G, T, 0).Equals(TEXT("Landscape\\Dirt02.dds"), ESearchCase::IgnoreCase); };
	// road points on one grid for the whole world, 32 per cell (x east, y south): Path = path-texture layers (always road: in the
	// Falkreath forest the light road lines of the map tiles are LDirtPath01, 35% of its points vs < 1% for any other ground);
	// Bare = the default ground (quadrant base 0, left showing) or LDirt02: road only as a thin strip (round Whiterun the big roads
	// are a strip of default ground going on as LDirt02, -GroundArea vs tamriel.4 tiles), in the forest it is wide patches of floor.
	constexpr int32 PG = 192 * 32;
	TArray<uint8> Path, Bare; Path.SetNumZeroed(PG * PG); Bare.SetNumZeroed(PG * PG);
	TMap<uint32, FIntPoint> CellGrid;
	int32 Cells = 0, RoadPx = 0, WaterPx = 0;
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
	{
		if (R.Value.Sig != TEXT("CELL") || R.Value.World != Tamriel) continue;
		FIntPoint Grid; uint32 Flags; float H;
		if (!GameFiles::Cell(R.Value, Grid, Flags, H)) continue;
		CellGrid.Add(R.Key, Grid);
		const float Water = (Flags & 2) ? (H == FLT_MAX ? WorldWater : H) : -FLT_MAX;
		const TArray<uint8>* D = G.Land.Find(R.Key); FLandCell L;
		if (!D || !GameFiles::Land(*D, L) || L.Height.Num() != 33 * 33) continue;
		++Cells;
		for (int32 j = 0; j < 10; ++j) for (int32 i = 0; i < 10; ++i)
		{
			const int32 px = (Grid.X + 96) * 10 + i, py = (95 - Grid.Y) * 10 + j;
			if (px < 0 || py < 0 || px >= N || py >= N) continue;
			const float u = (i + .5f) / 10, v = 1 - (j + .5f) / 10;      // east, north fractions in the cell
			const int32 qx = u >= .5f, qy = v >= .5f, q = qy * 2 + qx;
			const int32 col = FMath::RoundToInt((u - qx * .5f) * 32), row = FMath::RoundToInt((v - qy * .5f) * 32);
			(void)col; (void)row;
			const float Ground = L.Height[FMath::RoundToInt(v * 32) * 33 + FMath::RoundToInt(u * 32)];
			uint8* O = &Img[(py * N + px) * 3];
			O[1] = Ground < Water ? 255 : 0; WaterPx += O[1] > 0;
			if (!O[1] && Cobble(L.Base[q])) O[1] = 100;                      // green 100 = cobbled road (the main roads)
		}
		for (int32 q = 0; q < 4; ++q) for (int32 r = 0; r < 17; ++r) for (int32 c = 0; c < 17; ++c)   // the 17 x 17 points per quadrant (thin roads are 1-2 points wide)
		{
			const int32 E = (q & 1) * 16 + c, Nn = (q >> 1) * 16 + r, gx = (Grid.X + 96) * 32 + E, gy = (95 - Grid.Y) * 32 + 31 - Nn;   // east, north point in the cell
			if (E == 32 || Nn == 32 || gx < 0 || gy < 0 || gx >= PG || gy >= PG) continue;   // the edge row belongs to the next cell
			float Rp = 0, Rb = 0, Show = 1; bool bPainted = false;   // Show: 1 - the strongest layer over the base (faint layers stacked over a road still leave it a road)
			for (const FLandCell::FLayer& Y : L.Layers) if (Y.Quad == q && Y.Opacity.Num() == 17 * 17)
			{ const float o = Y.Opacity[r * 17 + c]; Show = FMath::Min(Show, 1 - o); bPainted = true; if (Road(Y.Tex)) Rp = FMath::Max(Rp, o); if (Dirt02(Y.Tex)) Rb = FMath::Max(Rb, o); }
			if (Road(L.Base[q])) Rp = FMath::Max(Rp, Show);
			if ((!L.Base[q] && bPainted) || Dirt02(L.Base[q])) Rb = FMath::Max(Rb, Show);   // an unpainted quadrant (land past the border) is not road
			bool bCobble = Cobble(L.Base[q]) && Show > .3f;
			for (const FLandCell::FLayer& Y : L.Layers) if (Y.Quad == q && Y.Opacity.Num() == 17 * 17 && Y.Opacity[r * 17 + c] > .3f && Cobble(Y.Tex)) bCobble = true;
			Path[gy * PG + gx] = (uint8)FMath::Clamp(Rp * 255.f, 0.f, 255.f); Bare[gy * PG + gx] = Rb >= .5f;
			uint8* G1 = &Img[((gy * 10 / 32) * N + gx * 10 / 32) * 3 + 1];
			if (bCobble && *G1 != 255) *G1 = 100;
		}
	}
	{   // Bare points in a run longer than MaxW both across and down are a patch, not a road (the Whiterun road strip: about 8 points)
		constexpr int32 MaxW = 14;
		TArray<uint8> Wide; Wide.SetNumZeroed(PG * PG);
		for (int32 Pass = 0; Pass < 2; ++Pass) for (int32 a = 0; a < PG; ++a)
			for (int32 b = 0; b < PG;)
			{
				auto At = [&](int32 k) { return Pass ? k * PG + a : a * PG + k; };   // pass 0 rows, pass 1 columns
				if (!Bare[At(b)]) { ++b; continue; }
				int32 e = b; while (e < PG && Bare[At(e)]) ++e;
				if (e - b > MaxW) for (int32 k = b; k < e; ++k) Wide[At(k)] |= 1 << Pass;
				b = e;
			}
		// and only where it is rare round it (3 x 3 cells): a road strip through tundra is ~12% of that, forest floor more (-BareMax=, 0.15)
		float BareMax = .15f; FParse::Value(FCommandLine::Get(), TEXT("BareMax="), BareMax);
		TArray<int32> PerCell; PerCell.SetNumZeroed(192 * 192);
		for (int32 k = 0; k < PG * PG; ++k) PerCell[(k / PG / 32) * 192 + (k % PG) / 32] += Bare[k];
		auto Rare = [&](int32 gx, int32 gy) { int32 S = 0; for (int32 j = -1; j <= 1; ++j) for (int32 i = -1; i <= 1; ++i) { const int32 cx = gx / 32 + i, cy = gy / 32 + j; if (cx >= 0 && cy >= 0 && cx < 192 && cy < 192) S += PerCell[cy * 192 + cx]; } return S < BareMax * 9 * 1024; };
		for (int32 gy = 0; gy < PG; ++gy) for (int32 gx = 0; gx < PG; ++gx)
		{
			const int32 k = gy * PG + gx; const uint8 V = FMath::Max<uint8>(Path[k], Bare[k] && Wide[k] != 3 && Rare(gx, gy) ? 255 : 0);
			if (V) { uint8& O = Img[((gy * 10 / 32) * N + gx * 10 / 32) * 3]; O = FMath::Max(O, V); }
		}
		for (int32 k = 0; k < N * N; ++k) RoadPx += Img[k * 3] > 100;
	}
	FString Area;   // -GroundArea=x0,y0,x1,y1: top ground texture per point (32 px per cell, north up) -> ground_area.ppm + ground_area.txt "colour edid texture points"
	if (FParse::Value(FCommandLine::Get(), TEXT("GroundArea="), Area, false))
	{
		TArray<FString> A; Area.ParseIntoArray(A, TEXT(","));
		if (A.Num() == 4)
		{
			const int32 X0 = FCString::Atoi(*A[0]), Y0 = FCString::Atoi(*A[1]), X1 = FCString::Atoi(*A[2]), Y1 = FCString::Atoi(*A[3]), AW = (X1 - X0 + 1) * 32, AH = (Y1 - Y0 + 1) * 32;
			TArray<uint8> Pic; Pic.SetNumZeroed(AW * AH * 3); TMap<uint32, int32> Count;
			for (const TPair<uint32, FIntPoint>& C : CellGrid)
			{
				if (C.Value.X < X0 || C.Value.X > X1 || C.Value.Y < Y0 || C.Value.Y > Y1) continue;
				const TArray<uint8>* D = G.Land.Find(C.Key); FLandCell L;
				if (!D || !GameFiles::Land(*D, L)) continue;
				for (int32 r = 0; r < 32; ++r) for (int32 c = 0; c < 32; ++c)   // r, c: north, east points in the cell
				{
					const int32 q = (r >= 16) * 2 + (c >= 16), k = (r % 16) * 17 + c % 16;
					uint32 T = L.Base[q];
					for (const FLandCell::FLayer& Y : L.Layers) if (Y.Quad == q && Y.Opacity.Num() == 17 * 17 && Y.Opacity[k] > .5f) T = Y.Tex;   // last layer over half wins
					Count.FindOrAdd(T)++;
					const uint32 Hc = GetTypeHash(T) * 2654435761u;
					uint8* O = &Pic[(((Y1 - C.Value.Y) * 32 + 31 - r) * AW + (C.Value.X - X0) * 32 + c) * 3]; O[0] = Hc >> 24; O[1] = Hc >> 16; O[2] = Hc >> 8;
				}
			}
			TArray<FString> Legend;
			for (const TPair<uint32, int32>& T : Count) { const uint32 Hc = GetTypeHash(T.Key) * 2654435761u; const FRecordInfo* R = G.Records.Find(T.Key); Legend.Add(FString::Printf(TEXT("%d,%d,%d %s %s %d"), (Hc >> 24) & 255, (Hc >> 16) & 255, (Hc >> 8) & 255, R ? *R->Edid : TEXT("(default)"), *GameFiles::Texture(G, T.Key, 0), T.Value)); }
			FFileHelper::SaveStringArrayToFile(Legend, *FPaths::Combine(Lab, TEXT("v5"), TEXT("ground_area.txt")));
			TArray<uint8> F; const FTCHARToUTF8 Hd(*FString::Printf(TEXT("P6\n%d %d\n255\n"), AW, AH));
			F.Append((const uint8*)Hd.Get(), Hd.Length()); F.Append(Pic);
			FFileHelper::SaveArrayToFile(F, *FPaths::Combine(Lab, TEXT("v5"), TEXT("ground_area.ppm")));
			UE_LOG(LogDumpRefs, Display, TEXT("start map: ground area %s, %d textures -> ground_area.ppm/.txt"), *Area, Count.Num());
		}
	}
	int32 Houses = 0, Walls = 0;
	for (const TPair<uint32, FRef>& It : G.Refs)
	{
		const FRef& F = It.Value; const FIntPoint* Grid = CellGrid.Find(F.Cell); const FRecordInfo* B = G.Records.Find(F.Base);
		if (!Grid || !B || (F.Flags & 0x20)) continue;
		const FString M = B->Model.ToLower();
		if (!M.Contains(TEXT("architecture\\"))) continue;
		const bool bWall = M.Contains(TEXT("wall")), bHouse = !bWall && (M.Contains(TEXT("house")) || M.Contains(TEXT("hall")) || M.Contains(TEXT("tower")) || M.Contains(TEXT("inn")) || M.Contains(TEXT("barn")) || M.Contains(TEXT("stable")) || M.Contains(TEXT("shack")) || M.Contains(TEXT("mill")) || M.Contains(TEXT("store")) || M.Contains(TEXT("smith")) || M.Contains(TEXT("keep")) || M.Contains(TEXT("castle")) || M.Contains(TEXT("palace")) || M.Contains(TEXT("temple")));
		if (!bWall && !bHouse) continue;
		const int32 px = FMath::FloorToInt(F.Pos[0] / 4096.f * 10 + 960), py = FMath::FloorToInt(960 - F.Pos[1] / 4096.f * 10);   // 4096 game units per cell
		if (px < 0 || py < 0 || px >= N || py >= N) continue;
		uint8& O = Img[(py * N + px) * 3 + 2]; O = FMath::Max<uint8>(O, bHouse ? 255 : 120); (bHouse ? Houses : Walls)++;
	}
	// which hold each cell is in: the cell's location (XLCN), up the parents (LCTN PNAM) to a "...HoldLocation" -> startmap_holds.txt "x y hold"
	auto Sub4 = [&](const FRecordInfo& R, const TCHAR* Want) { uint32 V = 0; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Want && L >= 4) FMemory::Memcpy(&V, P, 4); }); return V; };
	TArray<FString> HoldLines; TMap<FString, int32> HoldCells;
	for (const TPair<uint32, FIntPoint>& C : CellGrid)
	{
		uint32 Loc = Sub4(G.Records[C.Key], TEXT("XLCN"));
		for (int32 Up = 0; Loc && Up < 8; ++Up)
		{
			const FRecordInfo* L = G.Records.Find(Loc); if (!L) break;
			if (L->Edid.EndsWith(TEXT("HoldLocation"))) { HoldLines.Add(FString::Printf(TEXT("%d %d %s"), C.Value.X, C.Value.Y, *L->Edid)); HoldCells.FindOrAdd(L->Edid)++; break; }
			Loc = Sub4(*L, TEXT("PNAM"));
		}
	}
	// map markers (refs of the MapMarker static, Skyrim.esm 0x10) -> startmap_markers.txt "px py location" (map px, the location of the marker's cell)
	TArray<FString> Marks; TMap<FIntPoint, uint32> CellAt;   // markers sit in the world's persistent cell: name = the location of the cell at the marker's spot
	for (const TPair<uint32, FIntPoint>& C : CellGrid) if (Sub4(G.Records[C.Key], TEXT("XLCN"))) CellAt.Add(C.Value, C.Key);
	for (const TPair<uint32, FRef>& It : G.Refs)
	{
		const FRef& F = It.Value; if (F.Base != 0x10 || !CellGrid.Contains(F.Cell)) continue;
		const uint32* At = CellAt.Find(FIntPoint(FMath::FloorToInt(F.Pos[0] / 4096.f), FMath::FloorToInt(F.Pos[1] / 4096.f)));
		const FRecordInfo* L = At ? G.Records.Find(Sub4(G.Records[*At], TEXT("XLCN"))) : nullptr;
		Marks.Add(FString::Printf(TEXT("%.1f %.1f %s"), F.Pos[0] / 4096.f * 10 + 960, 960 - F.Pos[1] / 4096.f * 10, L ? *L->Edid : TEXT("-")));
	}
	FFileHelper::SaveStringArrayToFile(Marks, *FPaths::Combine(Lab, TEXT("v5"), TEXT("startmap_markers.txt")));
	UE_LOG(LogDumpRefs, Display, TEXT("start map: %d map markers -> startmap_markers.txt"), Marks.Num());
	FFileHelper::SaveStringArrayToFile(HoldLines, *FPaths::Combine(Lab, TEXT("v5"), TEXT("startmap_holds.txt")));
	for (const TPair<FString, int32>& H : HoldCells) UE_LOG(LogDumpRefs, Display, TEXT("  hold %s: %d cells"), *H.Key, H.Value);
	const FString Out = FPaths::Combine(Lab, TEXT("v5"), TEXT("startmap.ppm"));
	TArray<uint8> File; const FTCHARToUTF8 Head(*FString::Printf(TEXT("P6\n%d %d\n255\n"), N, N));
	File.Append((const uint8*)Head.Get(), Head.Length()); File.Append(Img);
	const bool bOk = FFileHelper::SaveArrayToFile(File, *Out);
	TArray<FString> RoadNames; for (const TPair<uint32, bool>& R : IsRoad) if (R.Value) if (const FRecordInfo* T = G.Records.Find(R.Key)) RoadNames.Add(T->Edid);
	if (FParse::Param(FCommandLine::Get(), TEXT("ListGround"))) for (const TPair<uint32, bool>& R : IsRoad) if (const FRecordInfo* T = G.Records.Find(R.Key)) UE_LOG(LogDumpRefs, Display, TEXT("  ground %s %s"), *T->Edid, *GameFiles::Texture(G, R.Key, 0));   // -ListGround: every ground texture used
	UE_LOG(LogDumpRefs, Display, TEXT("start map: %d cells, %d road px, %d water px, %d houses, %d wall pieces; road textures: %s -> %s %s"), Cells, RoadPx, WaterPx, Houses, Walls, *FString::Join(RoadNames, TEXT(", ")), *Out, bOk ? TEXT("ok") : TEXT("FAILED"));
	return bOk ? 0 : 1;
}

// Every Flash menu (.swf) in the archives through FSwf: each tag read to its last byte, every placed character defined,
// every sprite showing as many frames as its header says. bShow: hudmenu.swf's named parts (what the HUD is made of).
// AS2 bytes as text, one action a line (pushes with their values, functions with their names and arguments; bodies follow inline).
static void As2Text(const TArray<uint8>& C, TArray<FString>& Out)
{
	static const TMap<uint8, const TCHAR*> Names = {{0x06, TEXT("play")}, {0x07, TEXT("stop")}, {0x0a, TEXT("add")}, {0x0b, TEXT("subtract")}, {0x0c, TEXT("multiply")}, {0x0d, TEXT("divide")},
		{0x12, TEXT("not")}, {0x17, TEXT("pop")}, {0x1c, TEXT("getVariable")}, {0x1d, TEXT("setVariable")}, {0x26, TEXT("trace")}, {0x3a, TEXT("delete")}, {0x3c, TEXT("defineLocal")},
		{0x3d, TEXT("callFunction")}, {0x3e, TEXT("return")}, {0x40, TEXT("new")}, {0x41, TEXT("declareLocal")}, {0x42, TEXT("initArray")}, {0x43, TEXT("initObject")}, {0x44, TEXT("typeof")},
		{0x47, TEXT("add2")}, {0x48, TEXT("less2")}, {0x49, TEXT("equals2")}, {0x4c, TEXT("dup")}, {0x4d, TEXT("swap")}, {0x4e, TEXT("getMember")}, {0x4f, TEXT("setMember")},
		{0x50, TEXT("increment")}, {0x51, TEXT("decrement")}, {0x52, TEXT("callMethod")}, {0x53, TEXT("newMethod")}, {0x54, TEXT("instanceOf")}, {0x66, TEXT("strictEquals")}, {0x67, TEXT("greater")},
		{0x81, TEXT("gotoFrame")}, {0x87, TEXT("storeRegister")}, {0x8c, TEXT("goToLabel")}, {0x99, TEXT("jump")}, {0x9d, TEXT("if")}};
	TArray<FString> Pool; int32 P = 0;
	auto U16 = [&](int32 At) { return At + 1 < C.Num() ? int32(C[At] | (C[At + 1] << 8)) : 0; };
	auto Str = [&](int32& At) { FString S; TArray<ANSICHAR> A; while (At < C.Num() && C[At]) A.Add(C[At++]); ++At; A.Add(0); return FString(UTF8_TO_TCHAR(A.GetData())); };
	while (P < C.Num())
	{
		const uint8 Op = C[P++]; if (!Op) { Out.Add(TEXT("end")); continue; }
		const int32 L = Op >= 0x80 ? U16(P) : 0; if (Op >= 0x80) P += 2; const int32 End = P + L; int32 Q = P;
		FString Line = Names.Contains(Op) ? Names[Op] : FString::Printf(TEXT("op %02x"), Op);
		if (Op == 0x88) { Pool.Reset(); const int32 N = U16(Q); Q += 2; for (int32 i = 0; i < N && Q < End; ++i) Pool.Add(Str(Q)); Line = FString::Printf(TEXT("pool %d"), N); }
		else if (Op == 0x96)
			while (Q < End)
			{
				const uint8 Ty = C[Q++];
				if (Ty == 0) Line += TEXT(" \"") + Str(Q) + TEXT("\"");
				else if (Ty == 1) { uint32 U = C[Q] | C[Q + 1] << 8 | C[Q + 2] << 16 | uint32(C[Q + 3]) << 24; float F; FMemory::Memcpy(&F, &U, 4); Line += FString::Printf(TEXT(" %g"), F); Q += 4; }
				else if (Ty == 2) Line += TEXT(" null"); else if (Ty == 3) Line += TEXT(" undefined");
				else if (Ty == 4) Line += FString::Printf(TEXT(" r%d"), C[Q++]); else if (Ty == 5) Line += C[Q++] ? TEXT(" true") : TEXT(" false");
				else if (Ty == 6) { const uint64 U = (uint64(C[Q] | C[Q + 1] << 8 | C[Q + 2] << 16 | uint32(C[Q + 3]) << 24) << 32) | uint32(C[Q + 4] | C[Q + 5] << 8 | C[Q + 6] << 16 | uint32(C[Q + 7]) << 24); double D; FMemory::Memcpy(&D, &U, 8); Line += FString::Printf(TEXT(" %g"), D); Q += 8; }
				else if (Ty == 7) { Line += FString::Printf(TEXT(" %d"), int32(C[Q] | C[Q + 1] << 8 | C[Q + 2] << 16 | uint32(C[Q + 3]) << 24)); Q += 4; }
				else if (Ty == 8 || Ty == 9) { const int32 i = Ty == 8 ? C[Q] : U16(Q); Q += Ty == 8 ? 1 : 2; Line += TEXT(" '") + (Pool.IsValidIndex(i) ? Pool[i] : TEXT("?")) + TEXT("'"); }
				else break;
			}
		else if (Op == 0x8e || Op == 0x9b)                                   // function2: its preload flags and each parameter's register shown (rN:name)
		{
			const FString Fn = Str(Q); const int32 Np = U16(Q); Q += 2; int32 Fl = 0; if (Op == 0x8e) { Fl = U16(Q + 1); Q += 3; }
			TArray<FString> Ps; for (int32 i = 0; i < Np; ++i) { int32 R = -1; if (Op == 0x8e) R = C[Q++]; Ps.Add((R > 0 ? FString::Printf(TEXT("r%d:"), R) : FString()) + Str(Q)); }
			Line = FString::Printf(TEXT("function %s(%s) {%d bytes%s"), *Fn, *FString::Join(Ps, TEXT(", ")), U16(Q), Op == 0x8e ? *FString::Printf(TEXT(", flags %04x"), Fl) : TEXT(""));
		}
		else if (Op == 0x87) Line += FString::Printf(TEXT(" r%d"), C[Q]);
		else if (Op == 0x99 || Op == 0x9d) Line += FString::Printf(TEXT(" %d"), int16(U16(Q)));
		else if (Op == 0x8c) Line += TEXT(" ") + Str(Q);
		Out.Add(Line); P = End;
	}
}

// -NifPic=<Data> -Names=a.nif,b.nif: each model drawn grey, flat-lit, seen from the front (-Y, game Z up), side by side in
// Saved\nifpic.png (512 px each), with its size and textures in the log: to look at a model (e.g. the menu logos) without the game.
int32 TestNifPic(const FString& Data, const FString& Names)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, {}, Arcs, Where);
	TArray<FString> List; Names.ToLower().Replace(TEXT("/"), TEXT("\\")).ParseIntoArray(List, TEXT(","));
	const int32 S = 512; TArray<FColor> Img; Img.Init(FColor(40, 40, 40), S * List.Num() * S);
	for (int32 n = 0; n < List.Num(); ++n)
	{
		TArray<uint8> B; FNif N; FString E; const int32* At = Where.Find(List[n]);
		N.bDescribe = true;
		if (!At || !Arcs[*At].Read(List[n], B) || !N.Parse(B, E)) { UE_LOG(LogDumpRefs, Display, TEXT("nifpic %s: not read %s"), *List[n], *E); continue; }
		FBox3f Box(ForceInit); for (const FNifShape& Sh : N.Shapes) for (const FVector3f& P : Sh.Pos) Box += P;
		for (const FNifShape& Sh : N.Shapes) UE_LOG(LogDumpRefs, Display, TEXT("nifpic %s: shape %s, %d points, textures %s"), *List[n], *Sh.Name, Sh.Pos.Num(), *FString::Join(Sh.Textures, TEXT(" ")));
		UE_LOG(LogDumpRefs, Display, TEXT("nifpic %s: from %s to %s"), *List[n], *Box.Min.ToString(), *Box.Max.ToString());
		for (const FString& T : N.Tree) UE_LOG(LogDumpRefs, Display, TEXT("nifpic   %s"), *T);
		const FVector3f Sz = Box.GetSize(), C = Box.GetCenter(); const float K = S * 0.9f / FMath::Max3(Sz.X, Sz.Z, 1.f);
		TArray<float> Z; Z.Init(FLT_MAX, S * S); const FVector3f L = FVector3f(-0.3f, -1, 0.5f).GetSafeNormal();
		for (const FNifShape& Sh : N.Shapes) for (int32 t = 0; t + 2 < Sh.Index.Num(); t += 3)
		{
			FVector3f P[3]; for (int32 k = 0; k < 3; ++k) { const FVector3f& Q = Sh.Pos[Sh.Index[t + k]]; P[k] = FVector3f(S / 2 + (Q.X - C.X) * K, S / 2 - (Q.Z - C.Z) * K, Q.Y); }
			const FVector3f Nrm = ((Sh.Pos[Sh.Index[t + 1]] - Sh.Pos[Sh.Index[t]]) ^ (Sh.Pos[Sh.Index[t + 2]] - Sh.Pos[Sh.Index[t]])).GetSafeNormal();
			const uint8 G = uint8(60 + 190 * FMath::Abs(Nrm | L));                      // both sides lit (winding unchecked)
			const int32 X0 = FMath::Max(0, int32(FMath::Min3(P[0].X, P[1].X, P[2].X))), X1 = FMath::Min(S - 1, int32(FMath::Max3(P[0].X, P[1].X, P[2].X)) + 1);
			const int32 Y0 = FMath::Max(0, int32(FMath::Min3(P[0].Y, P[1].Y, P[2].Y))), Y1 = FMath::Min(S - 1, int32(FMath::Max3(P[0].Y, P[1].Y, P[2].Y)) + 1);
			const float Ar = (P[1].X - P[0].X) * (P[2].Y - P[0].Y) - (P[2].X - P[0].X) * (P[1].Y - P[0].Y); if (FMath::Abs(Ar) < 1e-6f) continue;
			for (int32 y = Y0; y <= Y1; ++y) for (int32 x = X0; x <= X1; ++x)
			{
				const float W1 = ((x - P[0].X) * (P[2].Y - P[0].Y) - (P[2].X - P[0].X) * (y - P[0].Y)) / Ar, W2 = ((P[1].X - P[0].X) * (y - P[0].Y) - (x - P[0].X) * (P[1].Y - P[0].Y)) / Ar;
				if (W1 < 0 || W2 < 0 || W1 + W2 > 1) continue;
				const float D = P[0].Z + W1 * (P[1].Z - P[0].Z) + W2 * (P[2].Z - P[0].Z);   // nearest to a viewer at -Y wins
				if (D >= Z[y * S + x]) continue; Z[y * S + x] = D; Img[y * S * List.Num() + n * S + x] = FColor(G, G, G);
			}
		}
	}
	const FString Png = FPaths::ProjectSavedDir() / TEXT("nifpic.png");
	UE_LOG(LogDumpRefs, Display, TEXT("nifpic: %s %s"), *Png, FImageUtils::SaveImageByExtension(*Png, FImageView(Img.GetData(), S * List.Num(), S)) ? TEXT("saved") : TEXT("NOT saved"));
	return 0;
}

int32 TestSwf(const FString& Data, const TArray<FString>& Plugins,bool bShow, const FString& Menu, const FString& Call, const FString& Keys, const FString& Values)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, Plugins, Arcs, Where);
	int32 Files = 0, Bad = 0, Probs = 0; TMap<FString, int32> Tags;
	for (const TPair<FString, int32>& W : Where)
	{
		if (!W.Key.EndsWith(TEXT(".swf"))) continue;
		TArray<uint8> Bytes; FSwf S; FString E; ++Files;
		if (!Arcs[W.Value].Read(W.Key, Bytes) || !S.Load(Bytes, E)) { ++Bad; UE_LOG(LogDumpRefs, Display, TEXT("swf %s: NOT read (%s)"), *W.Key, *E); continue; }
		for (const TPair<FString, int32>& T : S.TagCount) Tags.FindOrAdd(T.Key) += T.Value;
		Probs += S.Problems.Num();
		UE_LOG(LogDumpRefs, Display, TEXT("swf %s: v%d, stage %.0f x %.0f px, %d shapes, %d bitmaps, %d sprites, %d texts, %d root frames, %d problems%s%s"), *W.Key, S.Version,
			S.Stage.GetSize().X / 20, S.Stage.GetSize().Y / 20, S.Shapes.Num(), S.Bitmaps.Num(), S.Sprites.Num(), S.Texts.Num(), S.Root.Frames.Num() - 1, S.Problems.Num(),
			S.Problems.Num() ? TEXT(": ") : TEXT(""), *FString::Join(TArrayView<const FString>(S.Problems.GetData(), FMath::Min(4, S.Problems.Num())), TEXT("; ")));
		if (bShow && W.Key == TEXT("interface\\hudmenu.swf"))
		{
			TFunction<void(const FSwf::FSprite&, const FString&, int32)> Walk = [&](const FSwf::FSprite& Sp, const FString& Path, int32 Depth)
			{
				if (Depth > 6) return;
				for (const FSwf::FPlace& P : Sp.Frames[0])
					if (P.bChar && !P.bRemove)
					{
						const FString Me = Path + TEXT("/") + (P.Name.IsEmpty() ? FString::Printf(TEXT("#%d"), P.Char) : P.Name);
						const FSwf::FSprite* Ch = S.Sprites.Find(P.Char);
						UE_LOG(LogDumpRefs, Display, TEXT("  hud %s: char %d %s at %.1f, %.1f px, scale %.2f %.2f%s"), *Me, P.Char, Ch ? *FString::Printf(TEXT("sprite (%d frames)"), Ch->FrameCount) : S.Shapes.Contains(P.Char) ? TEXT("shape") : S.Texts.Contains(P.Char) ? TEXT("text") : TEXT("other"),
							P.M.Tx / 20, P.M.Ty / 20, P.M.A, P.M.D, P.bClip ? *FString::Printf(TEXT(", mask to depth %d"), P.ClipDepth) : TEXT(""));
						if (Ch && !P.Name.IsEmpty()) Walk(*Ch, Me, Depth + 1);
					}
			};
			Walk(S.Root, TEXT(""), 0);
			TArray<FString> Code;                                            // all its code as text: Saved\hudmenu_code.txt
			for (const TPair<uint16, TArray<uint8>>& A : S.InitActions) { Code.Add(FString::Printf(TEXT("== init code of sprite %d"), A.Key)); As2Text(A.Value, Code); }
			for (const TPair<uint16, FSwf::FSprite>& Sp : S.Sprites) for (const TPair<int32, TArray<uint8>>& A : Sp.Value.Actions) { Code.Add(FString::Printf(TEXT("== sprite %d frame %d"), Sp.Key, A.Key + 1)); As2Text(A.Value, Code); }
			for (const TPair<int32, TArray<uint8>>& A : S.Root.Actions) { Code.Add(FString::Printf(TEXT("== root frame %d"), A.Key + 1)); As2Text(A.Value, Code); }
			FFileHelper::SaveStringArrayToFile(Code, *(FPaths::ProjectSavedDir() / TEXT("hudmenu_code.txt")));
			// The HUD playing with its own code (FSwfPlayer), 2 s, bars set to health 50, magicka 75, stamina 25 and the compass to 45
			// degrees through the HUD's own functions, then drawn over grey: Saved\hudmenu.png. Which calls the game makes is the exe's (unchecked).
			auto Read = [&](const FString& P, TArray<uint8>& Out) { const int32* At = Where.Find(P); return At && Arcs[*At].Read(P, Out); };
			TArray<uint8> Cfg; TArray<FString> FontLog;
			if (Read(TEXT("interface\\fontconfig.txt"), Cfg)) { FString Txt; FFileHelper::BufferToString(Txt, Cfg.GetData(), Cfg.Num()); S.LinkFonts(Txt, Read, FontLog); }
			for (const FString& L : FontLog) UE_LOG(LogDumpRefs, Display, TEXT("hud font: %s"), *L);
			FSwfPlayer Pl; TArray<FString> WordFiles; GameFiles::Translations(Data, Arcs, Where, Plugins, [&](const FString& K, const FString& V) { Pl.Words.Add(K, V); }, WordFiles); const double T0 = FPlatformTime::Seconds(); Pl.Start(MakeShared<FSwf>(S));
			for (int32 f = 0; f < 30; ++f) Pl.Tick(1 / 30.f);
			for (const TCHAR* Fn : {TEXT("SetHealthMeterPercent"), TEXT("SetMagickaMeterPercent"), TEXT("SetStaminaMeterPercent")})
				UE_LOG(LogDumpRefs, Display, TEXT("hud call %s: %s"), Fn, Pl.Call(FString(TEXT("HUDMovieBaseInstance.")) + Fn, {FCString::Strstr(Fn, TEXT("Health")) ? 50.0 : FCString::Strstr(Fn, TEXT("Magicka")) ? 75.0 : 25.0, 0.0}) ? TEXT("ran") : TEXT("NOT found"));
			UE_LOG(LogDumpRefs, Display, TEXT("hud call SetCompassAngle: %s"), Pl.Call(TEXT("HUDMovieBaseInstance.SetCompassAngle"), {45, 45, 1}) ? TEXT("ran") : TEXT("NOT found"));
			UE_LOG(LogDumpRefs, Display, TEXT("hud call InitExtensions: %s"), Pl.Call(TEXT("HUDMovieBaseInstance.InitExtensions"), {}) ? TEXT("ran") : TEXT("NOT found"));   // as ADovahHud at start
			UE_LOG(LogDumpRefs, Display, TEXT("hud call SetCrosshairTarget: %s"), Pl.Call(TEXT("HUDMovieBaseInstance.SetCrosshairTarget"), {0.0, TEXT("")}) ? TEXT("ran") : TEXT("NOT found"));   // no target, crosshair shown
			for (int32 f = 0; f < 30; ++f) Pl.Tick(1 / 30.f);
			const int32 Pw = FMath::RoundToInt(S.Stage.GetSize().X / 20), Ph = FMath::RoundToInt(S.Stage.GetSize().Y / 20);
			auto Save = [&](const FString& Name)                             // drawn over grey: Saved\<Name>.png
			{
				TArray<FLinearColor> Px; Pl.Render(Pw, Ph, Px);
				TArray<FColor> Img; Img.SetNum(Px.Num());
				for (int32 i = 0; i < Px.Num(); ++i) { const FLinearColor C = Px[i] + FLinearColor(0.35f, 0.35f, 0.35f, 1) * (1 - Px[i].A); Img[i] = FColor(uint8(FMath::Clamp(C.R, 0.f, 1.f) * 255), uint8(FMath::Clamp(C.G, 0.f, 1.f) * 255), uint8(FMath::Clamp(C.B, 0.f, 1.f) * 255), 255); }
				const FString Png = FPaths::ProjectSavedDir() / (Name + TEXT(".png"));
				UE_LOG(LogDumpRefs, Display, TEXT("hud drawn: %s %s"), *Png, FImageUtils::SaveImageByExtension(*Png, FImageView(Img.GetData(), Pw, Ph)) ? TEXT("saved") : TEXT("NOT saved"));
			};
			for (int32 s = 1; s <= 10; ++s)                  // 10 s more, turning as Play does (a picture each 36 degrees): does the compass's temperature holder (85 frames) move on?
			{
				Pl.Call(TEXT("HUDMovieBaseInstance.SetCompassAngle"), {s * 36.0, s * 36.0, 1.0});
				for (int32 f = 0; f < 30; ++f) Pl.Tick(1 / 30.f);
				Save(FString::Printf(TEXT("hudmenu_%d"), s * 36));
				if (const FSwf::FInst* Tp = Pl.Find(TEXT("HUDMovieBaseInstance/CompassShoutMeterHolder/Compass/CompassTemperatureHolderInstance")))
					UE_LOG(LogDumpRefs, Display, TEXT("hud temperature holder at %d s, compass %d: frame %d%s, %d kids"), s + 2, s * 36, Tp->Frame + 1, Tp->bPlaying ? TEXT(" playing") : TEXT(""), Tp->Kids.Num());
			}
			const double T1 = FPlatformTime::Seconds();
			for (const TCHAR* Vn : {TEXT("HUDMovieBaseInstance.CompassZeroX"), TEXT("HUDMovieBaseInstance.CompassThreeSixtyX"), TEXT("HUDMovieBaseInstance.CompassRect._x"), TEXT("HUDMovieBaseInstance.CompassRect"), TEXT("Shared.GlobalFunc.Lerp"), TEXT("HUDMovieBaseInstance.lastHealthMeterPercent")})
				UE_LOG(LogDumpRefs, Display, TEXT("hud value %s = %s"), Vn, *Pl.Value(Vn));
			for (const TPair<FString, TArray<FString>>& G : Pl.GameCalls) UE_LOG(LogDumpRefs, Display, TEXT("hud asks the game: %s(%s)"), *G.Key, *FString::Join(G.Value, TEXT(", ")));
			for (const TCHAR* P : {TEXT("HUDMovieBaseInstance"), TEXT("HUDMovieBaseInstance/CompassShoutMeterHolder/Compass"), TEXT("HUDMovieBaseInstance/CompassShoutMeterHolder/Compass/DirectionRect"), TEXT("HUDMovieBaseInstance/CompassShoutMeterHolder"),
				TEXT("HUDMovieBaseInstance/CompassShoutMeterHolder/Compass/CompassTemperatureHolderInstance"), TEXT("HUDMovieBaseInstance/CompassShoutMeterHolder/Compass/CompassTemperatureHolderInstance/CompassTemperatureInstance"),TEXT("HUDMovieBaseInstance/Health"), TEXT("HUDMovieBaseInstance/Health/HealthMeter_mc/HealthLeft"), TEXT("HUDMovieBaseInstance/Magica"), TEXT("HUDMovieBaseInstance/Magica/MagickaMeter_mc"), TEXT("HUDMovieBaseInstance/Stamina")})
			{
				if (const FSwf::FInst* I = Pl.Find(P))
				{
					UE_LOG(LogDumpRefs, Display, TEXT("hud part %s: frame %d of %d%s, at %.1f, %.1f, alpha %.2f, %s, %d kids"), P, I->Frame + 1, S.Sprites.Contains(I->Char) ? S.Sprites[I->Char].FrameCount : 1, I->bPlaying ? TEXT(" playing") : TEXT(""), I->M.Tx / 20, I->M.Ty / 20, I->Cx.Mul[3], I->bVisible ? TEXT("shown") : TEXT("hidden"), I->Kids.Num());
					for (const TSharedPtr<FSwf::FInst>& K : I->Kids)
						UE_LOG(LogDumpRefs, Display, TEXT("    kid %s: depth %d, char %d%s, at %.1f, %.1f, alpha %.2f, %s%s"), K->Name.IsEmpty() ? TEXT("(no name)") : *K->Name, K->Depth, K->Char, K->bScriptMade ? TEXT(" made by code") : TEXT(""),
							K->M.Tx / 20, K->M.Ty / 20, K->Cx.Mul[3], K->bVisible ? TEXT("shown") : TEXT("hidden"), K->Text.IsEmpty() ? TEXT("") : *(TEXT(", text \"") + K->Text + TEXT("\"")));
				}
				else { UE_LOG(LogDumpRefs, Display, TEXT("hud part %s: not there"), P); }
			}
			for (const TPair<FString, int32>& N : Pl.NotRun) UE_LOG(LogDumpRefs, Display, TEXT("hud code not run: %s x%d"), *N.Key, N.Value);
			for (const FString& T : Pl.Traces) UE_LOG(LogDumpRefs, Display, TEXT("hud trace: %s"), *T);
			UE_LOG(LogDumpRefs, Display, TEXT("hud code ran 12 s of frames in %.0f ms"), (T1 - T0) * 1000);
			Save(TEXT("hudmenu"));
		}
		if (!Menu.IsEmpty() && W.Key == TEXT("interface\\") + Menu + TEXT(".swf"))   // -Menu=<name>: that menu's code as text, 2 s of it playing, drawn; what it asks the game
		{
			TArray<FString> Code;
			for (const TPair<uint16, TArray<uint8>>& A : S.InitActions) { Code.Add(FString::Printf(TEXT("== init code of sprite %d"), A.Key)); As2Text(A.Value, Code); }
			for (const TPair<uint16, FSwf::FSprite>& Sp : S.Sprites) for (const TPair<int32, TArray<uint8>>& A : Sp.Value.Actions) { Code.Add(FString::Printf(TEXT("== sprite %d frame %d"), Sp.Key, A.Key + 1)); As2Text(A.Value, Code); }
			for (const TPair<int32, TArray<uint8>>& A : S.Root.Actions) { Code.Add(FString::Printf(TEXT("== root frame %d"), A.Key + 1)); As2Text(A.Value, Code); }
			FFileHelper::SaveStringArrayToFile(Code, *(FPaths::ProjectSavedDir() / (Menu + TEXT("_code.txt"))));
			auto Read = [&](const FString& P, TArray<uint8>& Out) { const int32* At = Where.Find(P); return At && Arcs[*At].Read(P, Out); };
			TArray<uint8> Cfg; TArray<FString> FontLog;
			if (Read(TEXT("interface\\fontconfig.txt"), Cfg)) { FString Txt; FFileHelper::BufferToString(Txt, Cfg.GetData(), Cfg.Num()); S.LinkFonts(Txt, Read, FontLog); }
			for (const FString& L : FontLog) UE_LOG(LogDumpRefs, Display, TEXT("menu font: %s"), *L);
			UE_LOG(LogDumpRefs, Display, TEXT("menu file: %s from %s"), *W.Key, Arcs[W.Value].bFolder ? TEXT("loose files (Data\\)") : *FPaths::GetCleanFilename(Arcs[W.Value].Path));   // the winner: a mod's copy over the game's
			FSwfPlayer Pl; TArray<FString> WordFiles; GameFiles::Translations(Data, Arcs, Where, Plugins, [&](const FString& K, const FString& V) { Pl.Words.Add(K, V); }, WordFiles);
			Pl.OnListAsk = [](const FString& N, const TArray<FString>&, TArray<TArray<TPair<FString, FSwfPlayer::FArg>>>& Rows)   // check: a list the menu hands over gets stand-in answers (every settings row an ID and value 1, three key rows), so its page fills
			{
				static const TCHAR* Ks[3][2] = {{TEXT("Forward"), TEXT("W")}, {TEXT("Sneak"), TEXT("L-Ctrl")}, {TEXT("Right Attack/Block"), TEXT("Mouse1")}};
				if (Ue5MenuAsk(N, Rows)) return;                                             // the real UE5 SETTINGS lists, after the key "ue5"
				if (N == TEXT("RequestInputMappings")) { Rows.Reset(); for (int32 i = 0; i < 3; ++i) Rows.Add({{TEXT("text"), FString(Ks[i][0])}, {TEXT("buttonName"), FString(Ks[i][1])}, {TEXT("buttonID"), double(i)}, {TEXT("sortIndex"), double(i)}}); return; }
				for (int32 i = 0; i < Rows.Num(); ++i) { Rows[i].Add({TEXT("ID"), FSwfPlayer::FArg(double(i))}); Rows[i].Add({TEXT("value"), FSwfPlayer::FArg(1.0)}); }
			};
			UE_LOG(LogDumpRefs, Display, TEXT("menu words: %d from %s"), Pl.Words.Num(), *FString::Join(WordFiles, TEXT(", "))); Pl.Start(MakeShared<FSwf>(S));
			for (int32 f = 0; f < 60; ++f) Pl.Tick(1 / 30.f);
			for (const FSwf::FPlace& P : S.Root.Frames[0]) if (P.bChar && !P.bRemove) UE_LOG(LogDumpRefs, Display, TEXT("menu root part %s: char %d"), P.Name.IsEmpty() ? TEXT("(no name)") : *P.Name, P.Char);
			for (const TPair<uint16, FString>& Im : S.Imports) UE_LOG(LogDumpRefs, Display, TEXT("menu imports %d %s from %s"), Im.Key, *Im.Value, *S.ImportFrom.FindRef(Im.Key));
			TArray<FString> Calls; Call.ParseIntoArray(Calls, TEXT(","));      // -Call=a.b,c.d: the menu's own functions, no arguments, as the game would call them (which and when: the exe's, unchecked)
			for (const FString& Cl : Calls)                                 // path:a|b|c = arguments (u = undefined, a number, else text)
			{
				FString Fn = Cl, Ar; Cl.Split(TEXT(":"), &Fn, &Ar); TArray<FString> As; Ar.ParseIntoArray(As, TEXT("|"), false); TArray<FSwfPlayer::FArg> Args;
				for (const FString& A : As) Args.Add(A == TEXT("u") ? FSwfPlayer::FArg() : A.IsNumeric() ? FSwfPlayer::FArg(FCString::Atod(*A)) : FSwfPlayer::FArg(A));
				const int32 Traced = Pl.Traces.Num(); Pl.bTraceCalls = !Keys.IsEmpty();   // with -Keys: the method names each call runs, through its 30 frames
				UE_LOG(LogDumpRefs, Display, TEXT("menu call %s (%d arguments): %s"), *Fn, Args.Num(), Pl.Call(Fn, Args) ? TEXT("ran") : TEXT("NOT found")); for (int32 f = 0; f < 30; ++f) Pl.Tick(1 / 30.f);
				Pl.bTraceCalls = false; if (!Keys.IsEmpty()) UE_LOG(LogDumpRefs, Display, TEXT("menu call %s: calls %s"), *Fn, *FString::Join(TArrayView<const FString>(Pl.Traces.GetData() + Traced, Pl.Traces.Num() - Traced), TEXT(" ")));
			}
			TArray<FString> Ks; Keys.ParseIntoArray(Ks, TEXT(","));      // -Keys=40,13: key codes pressed in turn (Down, Enter), what the menu asks the game after each
			for (const FString& K : Ks)
			{
				const int32 Asked = Pl.GameCalls.Num(), Traced = Pl.Traces.Num(); Pl.bTraceCalls = true; Pl.TraceLen = 1569; FString Mx, My;
				if (K == TEXT("ue5")) { Ue5MenuTick(Pl, 0); Pl.Tick(1 / 30.f); Ue5MenuTick(Pl, 2); }   // ue5: the pause menu's UE5 SETTINGS row added and opened (as accept on it does in play)
				else if (K.StartsWith(TEXT("m")) && K.Mid(1).Split(TEXT("x"), &Mx, &My))   // m1150x500: the pointer to that stage px, then a click there
				{ const int32 Sw = FMath::RoundToInt(S.Stage.GetSize().X / 20), Sh = FMath::RoundToInt(S.Stage.GetSize().Y / 20); const float X = FCString::Atof(*Mx), Y = FCString::Atof(*My); Pl.Mouse(X, Y, Sw, Sh, false); Pl.Tick(1 / 30.f); Pl.Mouse(X, Y, Sw, Sh, true); Pl.Tick(1 / 30.f); Pl.Mouse(X, Y, Sw, Sh, false); }
				else { Pl.Key(FCString::Atoi(*K), true); Pl.Tick(1 / 30.f); Pl.Key(FCString::Atoi(*K), false); }
				 Pl.bTraceCalls = false; for (int32 f = 0; f < 30; ++f) Pl.Tick(1 / 30.f);
				UE_LOG(LogDumpRefs, Display, TEXT("menu key %s: calls %s"), *K, *FString::Join(TArrayView<const FString>(Pl.Traces.GetData() + Traced, Pl.Traces.Num() - Traced), TEXT(" ")));
				FString Got; for (int32 g = Asked; g < Pl.GameCalls.Num(); ++g) Got += Pl.GameCalls[g].Key + TEXT("(") + FString::Join(Pl.GameCalls[g].Value, TEXT(", ")) + TEXT(") ");
				UE_LOG(LogDumpRefs, Display, TEXT("menu key %s: asks the game %s"), *K, Got.IsEmpty() ? TEXT("nothing") : *Got);
				TArray<FString> Vs; Values.ParseIntoArray(Vs, TEXT(","));   // -Values=a.b,_global.c.d: script values after each key
				for (const FString& Vn : Vs) UE_LOG(LogDumpRefs, Display, TEXT("menu key %s: %s = %s"), *K, *Vn, *Pl.Value(Vn));
			}
			const int32 Pw = FMath::RoundToInt(S.Stage.GetSize().X / 20), Ph = FMath::RoundToInt(S.Stage.GetSize().Y / 20);
			TArray<FLinearColor> Px; Pl.Render(Pw, Ph, Px);
			TArray<FColor> Img; Img.SetNum(Px.Num());
			for (int32 i = 0; i < Px.Num(); ++i) { const FLinearColor C = Px[i] + FLinearColor(0.1f, 0.1f, 0.1f, 1) * (1 - Px[i].A); Img[i] = FColor(uint8(FMath::Clamp(C.R, 0.f, 1.f) * 255), uint8(FMath::Clamp(C.G, 0.f, 1.f) * 255), uint8(FMath::Clamp(C.B, 0.f, 1.f) * 255)); }
			const FString Png = FPaths::ProjectSavedDir() / (Menu + TEXT(".png"));
			TFunction<void(const FSwf::FInst&, const FString&, int32)> Tree = [&](const FSwf::FInst& I, const FString& Path, int32 D)   // every named part: frame, spot, alpha, shown, text
			{
				for (const TSharedPtr<FSwf::FInst>& K : I.Kids)
				{
					if (K->Name.IsEmpty() && K->Text.IsEmpty() && !K->ClipDepth) continue;
					const FString Me = Path + TEXT("/") + (K->Name.IsEmpty() ? TEXT("(text)") : K->Name);
					UE_LOG(LogDumpRefs, Display, TEXT("menu part %s: char %d, depth %d%s, frame %d, at %.1f, %.1f, scale %.2f, alpha %.2f, %s%s"), *Me, K->Char, K->Depth, K->ClipDepth ? *FString::Printf(TEXT(" (MASK to %d)"), K->ClipDepth - 16384) : TEXT(""), K->Frame + 1, K->M.Tx / 20, K->M.Ty / 20, K->M.A, K->Cx.Mul[3], K->bVisible ? TEXT("shown") : TEXT("hidden"), K->Text.IsEmpty() ? TEXT("") : *(TEXT(", text \"") + K->Text + TEXT("\"")));
					if (D < 8) Tree(*K, Me, D + 1);
				}
			};
			if (const FSwf::FInst* Mh = Pl.Find(TEXT("MenuHolder"))) { UE_LOG(LogDumpRefs, Display, TEXT("menu part MenuHolder: at %.1f, %.1f, scale %.2f"), Mh->M.Tx / 20, Mh->M.Ty / 20, Mh->M.A); Tree(*Mh, TEXT("MenuHolder"), 0); }
			UE_LOG(LogDumpRefs, Display, TEXT("menu %s: %d code lines, drawn %s (%s)"), *Menu, Code.Num(), *Png, FImageUtils::SaveImageByExtension(*Png, FImageView(Img.GetData(), Pw, Ph)) ? TEXT("saved") : TEXT("NOT saved"));
			for (const TPair<FString, TArray<FString>>& G : Pl.GameCalls) UE_LOG(LogDumpRefs, Display, TEXT("menu asks the game: %s(%s)"), *G.Key, *FString::Join(G.Value, TEXT(", ")));
			for (const TPair<FString, int32>& N : Pl.NotRun) UE_LOG(LogDumpRefs, Display, TEXT("menu code not run: %s x%d"), *N.Key, N.Value);
			for (const FString& T : Pl.Traces) UE_LOG(LogDumpRefs, Display, TEXT("menu trace: %s"), *T);
		}
	}
	for (const TPair<FString, int32>& T : Tags) UE_LOG(LogDumpRefs, Display, TEXT("swf tags: %s %d"), *T.Key, T.Value);
	UE_LOG(LogDumpRefs, Display, TEXT("swf: %d files, %d not read, %d problems"), Files, Bad, Probs);
	return Bad || Probs ? 1 : 0;
}

// Havok check: every .hkx in the archives read with FHavok. Skeletons and animations decoded; animations under a folder
// with a skeleton.hkx are checked against it: each animated bone's length (frame 0 offset) = its rest-pose length.
// Behavior files (hkbBehaviorGraph) are counted with their object kinds, to size that job.
int32 TestHavok(const FString& Data)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, {}, Arcs, Where);
	for (auto It = Where.CreateIterator(); It; ++It) if (!It.Key().EndsWith(TEXT(".hkx"))) It.RemoveCurrent();
	TMap<FString, TArray<float>> BoneLen;                                // folder (actor kind) -> rest bone lengths from its skeleton.hkx
	TMap<FString, TArray<FString>> BoneName;
	TSet<FString> Unsure;
	TArray<float> Ratio; int32 Paired = 0, ParentAfter = 0, NifMissing = 0;   // Havok bone spot vs the NIF skeleton's node spot (same name)
	TMap<FString, int32> AllNames;
	for (int32 a = 0; a < Arcs.Num(); ++a) for (const FString& N : Arcs[a].Names) if (N.EndsWith(TEXT("skeleton.nif"))) AllNames.Add(N, a);
	TMap<FString, int32> DiffBy;                                         // "kind bone" -> animations where its length differs
	TMap<FString, int32> Errors, Kinds, BehaviorObjects;
	int32 WithMotion = 0; TMap<FString, int32> MotionTypes;
	int32 Files = 0, Skel = 0, Anim = 0, Behav = 0, Other = 0, Bad = 0, LenOk = 0, LenBad = 0, Frames = 0;
	auto Kind = [](const FString& N) { const int32 A = N.Find(TEXT("\\animations\\")); const int32 C = N.Find(TEXT("\\character assets")); const int32 E = A >= 0 ? A : C; return E >= 0 ? N.Left(E) : FString(); };
	TArray<FString> Names; Where.GetKeys(Names); Names.Sort();
	FHkClasses Hk; FString HkErr;                                        // the exe's own Havok class layouts, checked against every file's pointers
	const FString Exe = FPaths::Combine(FPaths::GetPath(Data), TEXT("SkyrimSE.exe"));
	const double T0 = FPlatformTime::Seconds();
	const bool bLayouts = Hk.FromExe(Exe, HkErr);
	int32 LayOk = 0, LayBad = 0; TMap<FString, int32> LayBadBy;
	UE_LOG(LogDumpRefs, Display, TEXT("havok layouts from %s: %s; %d builder calls, %d read, %d classes, %d type names (%.1f s)"), *Exe, bLayouts ? TEXT("ok") : *HkErr,
		Hk.Calls, Hk.Decoded, Hk.Classes.Num(), Hk.TypeNames.Num(), FPlatformTime::Seconds() - T0);
	for (int32 Pass = 0; Pass < 2; ++Pass)                              // skeletons first, then the rest
		for (const FString& N : Names)
		{
			const bool bSkelName = N.EndsWith(TEXT("\\skeleton.hkx")) || N.EndsWith(TEXT("\\skeleton_female.hkx"));
			if ((Pass == 0) != bSkelName) continue;
			TArray<uint8> Bytes; FHavok H; FString E;
			++Files;
			if (!Arcs[Where[N]].Read(N, Bytes) || !H.Load(Bytes, E))
			{
				++Bad; Errors.FindOrAdd(E.IsEmpty() ? TEXT("archive read") : E)++;
				UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s (%s), %d bytes, starts %s"), *N, *E, Bytes.Num(), *BytesToHex(Bytes.GetData(), FMath::Min(16, Bytes.Num())));
				continue;
			}
			if (bLayouts) H.CheckLayout(Hk, LayOk, LayBad, LayBadBy);
			if (H.Classes.Contains(TEXT("hkbBehaviorGraph")))
			{
				++Behav;
				for (const FString& C : TSet<FString>(H.Classes)) BehaviorObjects.FindOrAdd(C)++;
				continue;
			}
			if (H.Classes.Contains(TEXT("hkaSkeleton")) && !H.Classes.Contains(TEXT("hkaSplineCompressedAnimation")))
			{
				TArray<FString> Bn; TArray<int16> Pa; TArray<FHkBone> Re;
				if (!H.Skeleton(Bn, Pa, Re, E)) { ++Bad; Errors.FindOrAdd(TEXT("skeleton: ") + E)++; continue; }
				++Skel;
				for (int32 b = 0; b < Pa.Num(); ++b) ParentAfter += Pa[b] >= b;
				const FString NifName = N.LeftChop(4) + TEXT(".nif");
				TArray<uint8> NB; FNif Sk; FString E2;
				if (const int32* Ai = AllNames.Find(NifName); Ai && Arcs[*Ai].Read(NifName, NB) && Sk.Parse(NB, E2))
				{
					TArray<FVector3f> At; TArray<FQuat4f> Qs;                  // Havok model-space rest spots
					for (int32 b = 0; b < Re.Num(); ++b)
					{
						const int32 P = Pa[b];
						if (P < 0 || P >= b) { At.Add(Re[b].T); Qs.Add(Re[b].Q); continue; }
						At.Add(At[P] + Qs[P].RotateVector(Re[b].T)); Qs.Add(Qs[P] * Re[b].Q);
					}
					for (int32 b = 1; b < Re.Num(); ++b)
						if (const FNifXf* X = Sk.NodeAt.Find(Bn[b]); X && At[b].Size() > 1.f) { Ratio.Add(X->T.Size() / At[b].Size()); ++Paired; }
				}
				else ++NifMissing;
				if (bSkelName && N.EndsWith(TEXT("\\skeleton.hkx"))) {
					if (BoneLen.Contains(Kind(N))) { Unsure.Add(Kind(N)); continue; }   // two skeletons for one actor folder: which one an animation uses is not known here
					TArray<float>& L = BoneLen.Add(Kind(N)); for (const FHkBone& R : Re) L.Add(R.T.Size()); BoneName.Add(Kind(N), Bn);
				}
				continue;
			}
			if (H.Classes.Contains(TEXT("hkaSplineCompressedAnimation")))
			{
				FHavok::FAnim A;
				if (!H.Animation(A, E, bLayouts ? &Hk : nullptr)) { ++Bad; Errors.FindOrAdd(TEXT("animation: ") + E.Left(40))++; continue; }
				++Anim; Frames += A.Frames.Num();
				if (A.Motion.Num())                                            // root motion: samples, type, end spot, speed
				{
					++WithMotion; MotionTypes.FindOrAdd(A.MotionType)++;
					const FString Bn = FPaths::GetBaseFilename(N);
					if (N.Contains(TEXT("\\character\\animations\\")) && (Bn.StartsWith(TEXT("mt_walk")) || Bn.StartsWith(TEXT("mt_run")) || Bn == TEXT("mt_idle")))
					{
						const FVector4f& L = A.Motion.Last();
						UE_LOG(LogDumpRefs, Display, TEXT("  motion %s: %d samples over %.3f s (clip %.3f s), first %s, last x %.2f y %.2f z %.2f w %.4f, speed %.1f units/s"), *N, A.Motion.Num(), A.MotionDur, A.Duration,
							*A.Motion[0].ToString(), L.X, L.Y, L.Z, L.W, A.MotionDur > 0 ? FVector2f(L.X, L.Y).Size() / A.MotionDur : 0.f);
					}
				}
				if (const TArray<float>* L = Unsure.Contains(Kind(N)) ? nullptr : BoneLen.Find(Kind(N)))
					for (int32 t = 0; t < A.Tracks && t < L->Num(); ++t)
					{
						const float Got = A.Frames[0][t].T.Size(), Want = (*L)[t];
						if (Want < 0.5f) continue;                             // bones sitting on their parent: nothing to compare
						if (FMath::Abs(Got - Want) <= 0.01f * Want + 0.01f) { ++LenOk; continue; }
						++LenBad; DiffBy.FindOrAdd(Kind(N) + TEXT(" ") + BoneName[Kind(N)][t])++;
					}
				continue;
			}
			++Other;
			for (const FString& C : H.Classes) if (C.StartsWith(TEXT("hk"))) { Kinds.FindOrAdd(C)++; break; }
		}
	UE_LOG(LogDumpRefs, Display, TEXT("havok: %d files: %d skeletons, %d animations (%d frames), %d behavior graphs, %d other, %d failed"), Files, Skel, Anim, Frames, Behav, Other, Bad);
	{ TArray<FString> T; for (const TPair<FString, int32>& It : MotionTypes) T.Add(FString::Printf(TEXT("%s x%d"), *It.Key, It.Value)); UE_LOG(LogDumpRefs, Display, TEXT("havok: %d animations have root motion (sample type %s)"), WithMotion, *FString::Join(T, TEXT(", "))); }
	UE_LOG(LogDumpRefs, Display, TEXT("havok layouts vs files: %d pointers sit on pointer members, %d do not / bad"), LayOk, LayBad);
	LayBadBy.ValueSort([](int32 A, int32 B) { return A > B; });
	{ int32 Sh = 0; for (const TPair<FString, int32>& D : LayBadBy) if (Sh++ < 20) UE_LOG(LogDumpRefs, Display, TEXT("  layout bad x%d: %s"), D.Value, *D.Key); }
	UE_LOG(LogDumpRefs, Display, TEXT("havok: animated bone length = skeleton rest length: %d match, %d differ (%d actor kinds with a skeleton)"), LenOk, LenBad, BoneLen.Num());
	Ratio.Sort();
	UE_LOG(LogDumpRefs, Display, TEXT("havok: bone spot NIF / Havok distance from the origin: %d bones paired, median %.4f (10%% %.4f, 90%% %.4f); %d skeletons with no NIF; %d bones listed before their parent"),
		Paired, Ratio.Num() ? Ratio[Ratio.Num() / 2] : 0.f, Ratio.Num() ? Ratio[Ratio.Num() / 10] : 0.f, Ratio.Num() ? Ratio[Ratio.Num() * 9 / 10] : 0.f, NifMissing, ParentAfter);
	DiffBy.ValueSort([](int32 A, int32 B) { return A > B; });
	int32 Sh = 0; for (const TPair<FString, int32>& D : DiffBy) if (Sh++ < 25) UE_LOG(LogDumpRefs, Display, TEXT("  length differs: %s in %d animations"), *D.Key, D.Value);
	UE_LOG(LogDumpRefs, Display, TEXT("  bones that differ somewhere: %d"), DiffBy.Num());
	UE_LOG(LogDumpRefs, Display, TEXT("  actor folders with two skeletons (not compared): %s"), *FString::Join(Unsure.Array(), TEXT(", ")));
	for (const TPair<FString, int32>& E : Errors) UE_LOG(LogDumpRefs, Display, TEXT("  fail x%d: %s"), E.Value, *E.Key);
	Kinds.ValueSort([](int32 A, int32 B) { return A > B; });
	for (const TPair<FString, int32>& K : Kinds) UE_LOG(LogDumpRefs, Display, TEXT("  other file kind %s: %d"), *K.Key, K.Value);
	BehaviorObjects.ValueSort([](int32 A, int32 B) { return A > B; });
	UE_LOG(LogDumpRefs, Display, TEXT("havok: behavior files use %d object kinds:"), BehaviorObjects.Num());
	for (const TPair<FString, int32>& K : BehaviorObjects) UE_LOG(LogDumpRefs, Display, TEXT("  %s in %d files"), *K.Key, K.Value);
	return Bad || LenBad ? 1 : 0;
}

// Ground texture repeat, measured on the real game's top-down screenshots (devbench free camera, pitch straight down, grass off).
// Per spot <name>: <name>_0.png, then the camera moved Move units along +X (<name>_x.png) and +Y (<name>_y.png), same height.
// Scale (pixels per unit) = how far the ground slid between shots. Repeat = the distance T (units) at which patches of _0
// match themselves again, shifted T along the world axes (and diagonals); scored as the mean of each patch's best match.
struct FGray { int32 W = 0, H = 0; TArray<float> P; TArray<FColor> Rgb; float At(int32 X, int32 Y) const { return P[Y * W + X]; } };   // a picture as grey (+ its colours)
static bool LoadGray(const FString& File, FGray& G)
{
	FImage I; if (!FImageUtils::LoadImage(*File, I)) return false;
	I.ChangeFormat(ERawImageFormat::BGRA8, EGammaSpace::sRGB);
	G.W = I.SizeX; G.H = I.SizeY; G.P.SetNumUninitialized(G.W * G.H);
	const FColor* C = (const FColor*)I.RawData.GetData();
	G.Rgb = TArray<FColor>(C, G.W * G.H);
	for (int32 i = 0; i < G.P.Num(); ++i) G.P[i] = (C[i].R + C[i].G + C[i].B) / 3.f;
	return true;
}
static float Ncc(const FGray& A, const FGray& B, int32 Ax, int32 Ay, int32 Bx, int32 By, int32 N)   // match of two N x N patches (-1..1; -2 = off the picture or flat), every 2nd pixel
{
	if (Ax < 0 || Ay < 0 || Bx < 0 || By < 0 || Ax + N > A.W || Ay + N > A.H || Bx + N > B.W || By + N > B.H) return -2.f;
	double Sa = 0, Sb = 0, Saa = 0, Sbb = 0, Sab = 0; int32 K = 0;
	for (int32 j = 0; j < N; j += 2) for (int32 i = 0; i < N; i += 2) { const double a = A.At(Ax + i, Ay + j), b = B.At(Bx + i, By + j); Sa += a; Sb += b; Saa += a * a; Sbb += b * b; Sab += a * b; ++K; }
	const double Va = Saa - Sa * Sa / K, Vb = Sbb - Sb * Sb / K;
	return Va < 1 || Vb < 1 ? -2.f : float((Sab - Sa * Sb / K) / FMath::Sqrt(Va * Vb));
}

static float Slide(const FGray& A, const FGray& B, bool bX, float& Best)   // pixels the centre patch moved between A and B (sub-pixel)
{
	const int32 N = 160, X0 = A.W / 2 - N / 2, Y0 = A.H / 2 - N / 2;
	auto Score = [&](int32 D) { float S = -2; for (int32 e = -12; e <= 12; ++e) S = FMath::Max(S, bX ? Ncc(A, B, X0, Y0, X0 - D, Y0 + e, N) : Ncc(A, B, X0, Y0, X0 + e, Y0 - D, N)); return S; };
	int32 At = 0; Best = -2;
	for (int32 D = -500; D <= 500; ++D) if (const float S = Score(D); S > Best) { Best = S; At = D; }
	const float L = Score(At - 1), R = Score(At + 1), Den = L - 2 * Best + R;
	return At + (FMath::Abs(Den) > 1e-6f ? 0.5f * (L - R) / Den : 0.f);
}
// DK_COMPARE (DovahWorld): the centre's slide in pixels from picture FileA to FileB along x; Width = the picture's width; 0 if either will not load
float CompareSlide(const FString& FileA, const FString& FileB, float& Match, int32& Width)
{
	FGray A, B; Match = -2; Width = 0;
	if (!LoadGray(FileA, A) || !LoadGray(FileB, B) || A.W != B.W || A.H != B.H) return 0;
	Width = A.W;
	return Slide(A, B, true, Match);
}

int32 TestRepeat(const FString& Dir, float Move)
{
	auto Load = LoadGray;
	TArray<FString> Found; IFileManager::Get().FindFiles(Found, *FPaths::Combine(Dir, TEXT("*_0.png")), true, false);
	if (!Found.Num()) { UE_LOG(LogDumpRefs, Error, TEXT("repeat: no <name>_0.png in %s"), *Dir); return 1; }
	for (const FString& F : Found)
	{
		const FString Name = F.LeftChop(6);
		FGray A, Bx, By;
		if (!Load(FPaths::Combine(Dir, F), A) || !Load(FPaths::Combine(Dir, Name + TEXT("_x.png")), Bx) || !Load(FPaths::Combine(Dir, Name + TEXT("_y.png")), By))
		{ UE_LOG(LogDumpRefs, Error, TEXT("repeat %s: needs _0, _x and _y pngs"), *Name); continue; }
		float Qx, Qy;
		const float Dx = Slide(A, Bx, true, Qx), Dy = Slide(A, By, false, Qy);
		UE_LOG(LogDumpRefs, Display, TEXT("repeat %s: %dx%d, centre %.4f px/unit along X (match %.2f), %.4f along Y (match %.2f)"), *Name, A.W, A.H, FMath::Abs(Dx) / Move, Qx, FMath::Abs(Dy) / Move, Qy);
		const int32 N = 64;
		struct FPatch { FIntPoint P; float Sx, Sy; };                               // each patch's own scale: the ground's height changes across the shot
		TArray<FPatch> Patches;                                                      // a grid over the middle 70% (less tilt at the edges)
		auto Local = [&](const FGray& B, int32 X, int32 Y, bool bX, float Near, float& Q)
		{
			int32 At = 0; Q = -2;
			for (int32 D = FMath::RoundToInt(Near) - 40; D <= FMath::RoundToInt(Near) + 40; ++D) for (int32 e = -4; e <= 4; ++e)
				if (const float S = bX ? Ncc(A, B, X, Y, X - D, Y + e, N) : Ncc(A, B, X, Y, X + e, Y - D, N); S > Q) { Q = S; At = D; }
			return FMath::Abs(float(At)) / Move;
		};
		for (int32 y = A.H * 15 / 100; y + N < A.H * 85 / 100; y += N) for (int32 x = A.W * 15 / 100; x + N < A.W * 85 / 100; x += N)
		{
			float Q1, Q2; const float Lx = Local(Bx, x, y, true, Dx, Q1), Ly = Local(By, x, y, false, Dy, Q2);
			if (Q1 > 0.6f && Q2 > 0.6f) Patches.Add({FIntPoint(x, y), Lx, Ly});    // only ground that slid cleanly (not tall objects / shadows)
		}
		{
			TArray<float> Sc; for (const FPatch& P : Patches) Sc.Add(P.Sx); Sc.Sort();      // ground height only: roofs and rocks are nearer the camera (slide more)
			const float Mid = Sc.Num() ? Sc[Sc.Num() / 2] : 0.f;
			Patches.RemoveAll([Mid](const FPatch& P) { return FMath::Abs(P.Sx / Mid - 1) > 0.06f; });
		}
		TArray<float> Score; TArray<int32> Ts;
		for (int32 T = 100; T <= 1000; ++T)                                         // under ~100 units the shift is a few pixels: everything matches
		{
			double Sum = 0; int32 K = 0;
			for (const FPatch& P : Patches)
			{
				const int32 Px = FMath::RoundToInt(T * P.Sx), Py = FMath::RoundToInt(T * P.Sy);
				const FIntPoint Dirs[8] = {{Px, 0}, {-Px, 0}, {0, Py}, {0, -Py}, {Px, Py}, {-Px, -Py}, {Px, -Py}, {-Px, Py}};
				float B = -2; for (const FIntPoint& D : Dirs) B = FMath::Max(B, Ncc(A, A, P.P.X, P.P.Y, P.P.X + D.X, P.P.Y + D.Y, N));
				if (B > -2) { Sum += B; ++K; }
			}
			Ts.Add(T); Score.Add(K ? float(Sum / K) : 0.f);
		}
		TArray<int32> Peaks;                                                         // local highs over +-15 units (first of equal neighbours)
		for (int32 i = 0; i < Score.Num(); ++i) { bool bTop = true; for (int32 j = FMath::Max(0, i - 15); j <= FMath::Min(Score.Num() - 1, i + 15); ++j) bTop &= j < i ? Score[j] < Score[i] : Score[j] <= Score[i]; if (bTop) Peaks.Add(i); }
		Peaks.Sort([&](int32 L, int32 R) { return Score[L] > Score[R]; });
		float Base = 0; for (float S : Score) Base += S; Base /= Score.Num();
		TArray<float> Ls; for (const FPatch& P : Patches) Ls.Add(P.Sx); Ls.Sort();
		UE_LOG(LogDumpRefs, Display, TEXT("repeat %s: %d ground patches (px/unit %.3f .. %.3f), mean match over all T %.3f; best repeat lengths:"), *Name, Patches.Num(),
			Ls.Num() ? Ls[0] : 0.f, Ls.Num() ? Ls.Last() : 0.f, Base);
		for (int32 k = 0; k < Peaks.Num() && k < 5; ++k)
			UE_LOG(LogDumpRefs, Display, TEXT("  T %d units (%.2f per cell): match %.3f"), Ts[Peaks[k]], 4096.f / Ts[Peaks[k]], Score[Peaks[k]]);
	}
	return 0;
}

// Same-spot pictures (DK_COMPARE: Saved\Compare\game\adhoc\default = the real game, Saved\Compare\ue = ours): per spot, how far
// ours sits from the game's (centre patch, pixels), colour (mean R G B, ours / game) and brightness by 3 x 3 parts of the
// picture; then the ground repeat of both (spots with slide shots).
int32 TestCompare(const FString& Dir)
{
	const FString GameDir = FPaths::Combine(Dir, TEXT("game/adhoc/default")), UeDir = FPaths::Combine(Dir, TEXT("ue"));
	TArray<FString> Found; IFileManager::Get().FindFiles(Found, *FPaths::Combine(GameDir, TEXT("*_0.png")), true, false);
	if (!Found.Num()) { UE_LOG(LogDumpRefs, Error, TEXT("compare: no game pictures in %s"), *GameDir); return 1; }
	for (const FString& F : Found)
	{
		FGray A, B;
		if (!LoadGray(FPaths::Combine(GameDir, F), A) || !LoadGray(FPaths::Combine(UeDir, F), B) || A.W != B.W || A.H != B.H)
		{ UE_LOG(LogDumpRefs, Error, TEXT("compare %s: needs both pictures, same size (game %dx%d, ours %dx%d)"), *F, A.W, A.H, B.W, B.H); continue; }
		const int32 N = 200, X0 = A.W / 2 - N / 2, Y0 = A.H / 2 - N / 2;
		float Best = -2; FIntPoint At(0, 0);
		for (int32 dy = -300; dy <= 300; dy += 2) for (int32 dx = -300; dx <= 300; dx += 2)
			if (const float S = Ncc(A, B, X0, Y0, X0 + dx, Y0 + dy, N); S > Best) { Best = S; At = FIntPoint(dx, dy); }
		double Ga[3] = {}, Ua[3] = {}; double Gp[9] = {}, Up[9] = {};
		for (int32 y = 0; y < A.H; ++y) for (int32 x = 0; x < A.W; ++x)
		{
			const FColor& g = A.Rgb[y * A.W + x]; const FColor& u = B.Rgb[y * A.W + x];
			Ga[0] += g.R; Ga[1] += g.G; Ga[2] += g.B; Ua[0] += u.R; Ua[1] += u.G; Ua[2] += u.B;
			const int32 k = (y * 3 / A.H) * 3 + x * 3 / A.W; Gp[k] += A.P[y * A.W + x]; Up[k] += B.P[y * A.W + x];
		}
		const double Px = double(A.W) * A.H;
		FString Parts; for (int32 k = 0; k < 9; ++k) Parts += FString::Printf(TEXT("%s%.2f"), k % 3 ? TEXT(" ") : k ? TEXT(" | ") : TEXT(""), Gp[k] > 0 ? Up[k] / Gp[k] : 0.0);
		// Shape by part: edges (|dx| + |dy| of the grey) of ours, moved by the line-up above, against the game's, as a match -1..1.
		// Brightness and colour don't count here, only where things are: a missing model, a wrong shadow or roof edge drops it.
		// Pictures shrunk 4x first: fine texture detail never lines up pixel for pixel (full size scored 0.1-0.4 everywhere).
		constexpr int32 Sh = 4;
		auto Small = [](const FGray& G) { FGray S; S.W = G.W / Sh; S.H = G.H / Sh; S.P.SetNumZeroed(S.W * S.H);
			for (int32 y = 0; y < S.H * Sh; ++y) for (int32 x = 0; x < S.W * Sh; ++x) S.P[(y / Sh) * S.W + x / Sh] += G.At(x, y) / (Sh * Sh); return S; };
		const FGray As = Small(A), Bs = Small(B);
		auto Edge = [](const FGray& G, int32 X, int32 Y) { return FMath::Abs(G.At(X + 1, Y) - G.At(X - 1, Y)) + FMath::Abs(G.At(X, Y + 1) - G.At(X, Y - 1)); };
		double Sa[9] = {}, Sb[9] = {}, Saa[9] = {}, Sbb[9] = {}, Sab[9] = {}; int32 Kn[9] = {};
		for (int32 y = 1; y < As.H - 1; ++y) for (int32 x = 1; x < As.W - 1; ++x)
		{
			const int32 bx = x + At.X / Sh, by = y + At.Y / Sh;
			if (bx < 1 || by < 1 || bx >= Bs.W - 1 || by >= Bs.H - 1) continue;
			const double a = Edge(As, x, y), b = Edge(Bs, bx, by); const int32 k = (y * 3 / As.H) * 3 + x * 3 / As.W;
			Sa[k] += a; Sb[k] += b; Saa[k] += a * a; Sbb[k] += b * b; Sab[k] += a * b; ++Kn[k];
		}
		FString Shape;
		for (int32 k = 0; k < 9; ++k)
		{
			const double Va = Saa[k] - Sa[k] * Sa[k] / FMath::Max(1, Kn[k]), Vb = Sbb[k] - Sb[k] * Sb[k] / FMath::Max(1, Kn[k]);
			const double M = Va < 1 || Vb < 1 ? 0.0 : (Sab[k] - Sa[k] * Sb[k] / Kn[k]) / FMath::Sqrt(Va * Vb);
			Shape += FString::Printf(TEXT("%s%.2f"), k % 3 ? TEXT(" ") : k ? TEXT(" | ") : TEXT(""), M);
		}
		Parts += TEXT("; shape match by part: ") + Shape;
		UE_LOG(LogDumpRefs, Display, TEXT("compare %s: ours sits %d,%d px from the game's (match %.2f); mean colour game %.0f %.0f %.0f, ours %.0f %.0f %.0f (ours/game %.2f %.2f %.2f); brightness ours/game by part (rows top..bottom): %s"),
			*F.LeftChop(6), At.X, At.Y, Best, Ga[0] / Px, Ga[1] / Px, Ga[2] / Px, Ua[0] / Px, Ua[1] / Px, Ua[2] / Px, Ua[0] / FMath::Max(1.0, Ga[0]), Ua[1] / FMath::Max(1.0, Ga[1]), Ua[2] / FMath::Max(1.0, Ga[2]), *Parts);
	}
	UE_LOG(LogDumpRefs, Display, TEXT("compare: ground repeat, the game:")); TestRepeat(GameDir, 200);
	UE_LOG(LogDumpRefs, Display, TEXT("compare: ground repeat, ours:")); TestRepeat(UeDir, 200);
	return 0;
}


// -Xwm=<Data> [-Name=<part of a file name>]: every .xwm / .fuz in the archives: format census (tag, codec data size), then decodes
// one music track + 3 voice lines with Windows' WMA decoder (DovahFx DecodeXwma): length vs the file's dpds, loudness, time;
// the music track is saved as Saved\xwm_check.wav to listen to.
int32 TestXwma(const FString& Data, const FString& Name)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, {}, Arcs, Where);
	TMap<FString, int32> Kinds; TArray<FString> Music, Voice;
	auto Xwm = [](TArray<uint8>& B) { if (B.Num() >= 12 && !FMemory::Memcmp(B.GetData(), "FUZE", 4)) { uint32 L; FMemory::Memcpy(&L, B.GetData() + 8, 4); B.RemoveAt(0, FMath::Min<int64>(B.Num(), 12 + int64(L))); } };
	for (const TPair<FString, int32>& W : Where)
	{
		const bool bX = W.Key.EndsWith(TEXT(".xwm")), bF = W.Key.EndsWith(TEXT(".fuz"));
		if (!bX && !bF) continue;
		(bX ? Music : Voice).Add(W.Key);
		if ((bX ? Music : Voice).Num() > 400) continue;                                     // census: the first 400 of each kind
		TArray<uint8> B; if (!Arcs[W.Value].Read(W.Key, B)) { ++Kinds.FindOrAdd(TEXT("not read")); continue; } Xwm(B);
		FString K = B.Num() >= 12 && !FMemory::Memcmp(B.GetData() + 8, "XWMA", 4) ? TEXT("XWMA") : B.Num() >= 12 && !FMemory::Memcmp(B.GetData() + 8, "WAVE", 4) ? TEXT("WAVE") : TEXT("other");
		for (int64 P = 12; K != TEXT("other") && P + 8 <= B.Num();)
		{
			uint32 L; FMemory::Memcpy(&L, B.GetData() + P + 4, 4);
			if (!FMemory::Memcmp(B.GetData() + P, "fmt ", 4) && L >= 16) { const uint8* D = B.GetData() + P + 8; K += FString::Printf(TEXT(" tag 0x%X cb %d %d ch"), D[0] | D[1] << 8, L >= 18 ? D[16] | D[17] << 8 : -1, D[2]); break; }
			P += 8 + int64(L) + (L & 1);
		}
		++Kinds.FindOrAdd((bX ? TEXT("xwm: ") : TEXT("fuz: ")) + K);
	}
	UE_LOG(LogDumpRefs, Display, TEXT("xwm: %d .xwm, %d .fuz in the archives"), Music.Num(), Voice.Num());
	for (const TPair<FString, int32>& K : Kinds) UE_LOG(LogDumpRefs, Display, TEXT("  %s: %d"), *K.Key, K.Value);
	Music.Sort(); Voice.Sort();
	TArray<FString> Try;
	for (const FString& M : Music) if (Name.IsEmpty() ? M.StartsWith(TEXT("music\\")) : M.Contains(Name)) { Try.Add(M); break; }
	for (int32 i = 0; i < Voice.Num() && Try.Num() < 4; i += FMath::Max(1, Voice.Num() / 3)) Try.Add(Voice[i]);
	int32 Bad = 0;
	for (const FString& F : Try)
	{
		TArray<uint8> B; Arcs[Where[F]].Read(F, B); Xwm(B);
		uint32 Last = 0; for (int64 P = 12; P + 8 <= B.Num();) { uint32 L; FMemory::Memcpy(&L, B.GetData() + P + 4, 4); if (!FMemory::Memcmp(B.GetData() + P, "dpds", 4) && L >= 4 && P + 8 + L <= B.Num()) FMemory::Memcpy(&Last, B.GetData() + P + 4 + L, 4); P += 8 + int64(L) + (L & 1); }
		int32 Rate = 0, Ch = 0; TArray<uint8> Pcm; FString Why;
		const double T0 = FPlatformTime::Seconds();
		const bool bOk = DecodeXwma(B, Rate, Ch, Pcm, Why);
		const double Ms = (FPlatformTime::Seconds() - T0) * 1000;
		const int16* S = (const int16*)Pcm.GetData(); const int32 N = Pcm.Num() / 2; double Sq = 0; int32 Peak = 0;
		for (int32 i = 0; i < N; ++i) { Sq += double(S[i]) * S[i]; Peak = FMath::Max(Peak, FMath::Abs(int32(S[i]))); }
		UE_LOG(LogDumpRefs, Display, TEXT("xwm decode %s: %s %d Hz %d ch, %d bytes (dpds %u) = %.2f s, peak %d, rms %.0f, %.0f ms %s"), *F, bOk ? TEXT("OK") : TEXT("FAILED"),
			Rate, Ch, Pcm.Num(), Last, Rate && Ch ? Pcm.Num() / (2.0 * Ch * Rate) : 0.0, Peak, N ? FMath::Sqrt(Sq / N) : 0.0, Ms, *Why);
		Bad += !bOk || Peak < 100 || (Last && FMath::Abs(int64(Pcm.Num()) - int64(Last)) > 2 * Ch * 4096);
		if (bOk && &F == &Try[0] && F.EndsWith(TEXT(".xwm")))
		{
			TArray<uint8> Wav; auto Put = [&](const void* P, int32 L) { Wav.Append((const uint8*)P, L); };
			const uint32 Sz = Pcm.Num(), Riff = 36 + Sz, Fmt = 16, Byte = Rate * Ch * 2; const uint16 One = 1, Chn = Ch, Blk = Ch * 2, Bits = 16;
			Put("RIFF", 4); Put(&Riff, 4); Put("WAVEfmt ", 8); Put(&Fmt, 4); Put(&One, 2); Put(&Chn, 2); Put(&Rate, 4); Put(&Byte, 4); Put(&Blk, 2); Put(&Bits, 2); Put("data", 4); Put(&Sz, 4); Wav.Append(Pcm);
			const FString Out = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("xwm_check.wav"));
			UE_LOG(LogDumpRefs, Display, TEXT("  saved %s: %s"), *Out, FFileHelper::SaveArrayToFile(Wav, *Out) ? TEXT("ok") : TEXT("FAILED"));
		}
	}
	UE_LOG(LogDumpRefs, Display, TEXT("xwm: %d tried, %d bad"), Try.Num(), Bad);
	return Bad || Try.IsEmpty() ? 1 : 0;
}
