// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
#include "HavokFile.h"
#include "Misc/FileHelper.h"
#include "Algo/AnyOf.h"

namespace
{
	template <typename T> T Rd(const TArray<uint8>& B, int64 P) { T V{}; if (P >= 0 && P + int64(sizeof(T)) <= B.Num()) FMemory::Memcpy(&V, B.GetData() + P, sizeof(T)); return V; }
	int64 Align(int64 P, int64 N) { return (P + N - 1) / N * N; }

	// A B-spline track (de Boor): knots, control points, degree, n = control points - 1
	struct FSpline { TArray<float> Knots; TArray<FVector4f> Cps; int32 Degree = 0, N = 0; };

	FVector4f DeBoor(const FSpline& S, float T)
	{
		int32 K;
		if (T >= S.Knots[S.N + 1]) K = S.N;
		else
		{
			int32 Lo = S.Degree, Hi = S.N + 1;
			while (Hi - Lo > 1) { const int32 Mid = (Lo + Hi) / 2; if (T < S.Knots[Mid]) Hi = Mid; else Lo = Mid; }
			K = Lo;
		}
		TArray<FVector4f> D;
		for (int32 j = 0; j <= S.Degree; ++j) D.Add(S.Cps[FMath::Clamp(j + K - S.Degree, 0, S.Cps.Num() - 1)]);
		for (int32 r = 1; r <= S.Degree; ++r)
			for (int32 j = S.Degree; j >= r; --j)
			{
				const int32 i = j + K - S.Degree;
				const float Den = S.Knots[i + 1 + S.Degree - r] - S.Knots[i];
				const float A = Den != 0 ? (T - S.Knots[i]) / Den : 0.f;
				D[j] = D[j - 1] * (1 - A) + D[j] * A;
			}
		return D[S.Degree];
	}

	// One channel: a fixed value or a spline
	struct FTrack { bool bSpline = false; FVector4f V; FSpline S; FVector4f At(float T) const { return bSpline ? DeBoor(S, T) : V; } };

	FVector4f Quat40(const TArray<uint8>& B, int64 P)    // 5 bytes: three 12-bit parts, 2-bit index of the dropped largest one, its sign
	{
		uint64 V = 0; for (int i = 0; i < 5; ++i) V |= uint64(Rd<uint8>(B, P + i)) << (8 * i);
		const float F = 1.f / (2047.f * FMath::Sqrt(2.f));
		float Abc[3]; for (int i = 0; i < 3; ++i) Abc[i] = (float(int32((V >> (12 * i)) & 0xFFF)) - 2047.f) * F;
		const float W = FMath::Sqrt(FMath::Max(0.f, 1 - Abc[0] * Abc[0] - Abc[1] * Abc[1] - Abc[2] * Abc[2]));
		const int32 Shift = int32((V >> 36) & 3);
		float Q[4]; int32 k = 0;
		for (int i = 0; i < 4; ++i) Q[i] = i == Shift ? ((V >> 38) & 1 ? -W : W) : Abc[k++];
		return FVector4f(Q[0], Q[1], Q[2], Q[3]);
	}

	bool Header(const TArray<uint8>& B, int64& P, FSpline& S)
	{
		const int32 N = Rd<uint16>(B, P), Deg = Rd<uint8>(B, P + 2);
		S.N = N; S.Degree = Deg;
		for (int32 i = 0; i < N + Deg + 2; ++i) S.Knots.Add(float(Rd<uint8>(B, P + 3 + i)));
		P += 5 + N + Deg;
		return P <= B.Num();
	}

	bool Vec(const TArray<uint8>& B, int64& P, uint8 Mask, int32 Quant, float Default, FTrack& Out, FString& Error)   // position / scale
	{
		const int32 Static = Mask & 7, Spline = (Mask >> 4) & 7;
		if (Spline && Quant != 1) { Error = FString::Printf(TEXT("vector quantization %d"), Quant); return false; }
		if (Spline) { if (!Header(B, P, Out.S)) return false; P = Align(P, 4); }
		float Lo[3], Hi[3], Fixed[3];
		for (int c = 0; c < 3; ++c)
		{
			Fixed[c] = Default;
			if (Spline >> c & 1) { Lo[c] = Rd<float>(B, P); Hi[c] = Rd<float>(B, P + 4); P += 8; }
			else if (Static >> c & 1) { Fixed[c] = Rd<float>(B, P); P += 4; }
		}
		if (!Spline) { Out.V = FVector4f(Fixed[0], Fixed[1], Fixed[2], 0); return true; }
		Out.bSpline = true;
		P = Align(P, 2);
		for (int32 i = 0; i <= Out.S.N; ++i)
		{
			float Cp[3];
			for (int c = 0; c < 3; ++c)
				if (Spline >> c & 1) { Cp[c] = Lo[c] + (Hi[c] - Lo[c]) * Rd<uint16>(B, P) / 65535.f; P += 2; }
				else Cp[c] = Fixed[c];
			Out.S.Cps.Add(FVector4f(Cp[0], Cp[1], Cp[2], 0));
		}
		P = Align(P, 4);
		return true;
	}

	bool Rot(const TArray<uint8>& B, int64& P, uint8 Mask, int32 Quant, FTrack& Out, FString& Error)
	{
		if (Quant != 1) { Error = FString::Printf(TEXT("rotation quantization %d"), Quant); return false; }
		if (Mask & 0xF0)
		{
			if (!Header(B, P, Out.S)) return false;
			for (int32 i = 0; i <= Out.S.N; ++i) Out.S.Cps.Add(Quat40(B, P + 5 * i));
			P = Align(P + 5 * (Out.S.N + 1), 4);
			Out.bSpline = true;
		}
		else if (Mask & 0x0F) { Out.V = Quat40(B, P); P = Align(P + 5, 4); }
		else Out.V = FVector4f(0, 0, 0, 1);
		return true;
	}
}

bool FHavok::Load(const TArray<uint8>& Bytes, FString& Error)
{
	B = Bytes;
	if (Rd<uint32>(B, 0) != 0x57E0E057 || Rd<uint32>(B, 4) != 0x10C0C010) { Error = TEXT("not a Havok packfile"); return false; }
	int32 I = -1;
	for (int32 p = 0; p + 14 <= B.Num() && I < 0; ++p) if (FMemory::Memcmp(B.GetData() + p, "__classnames__", 14) == 0) I = p;
	if (I < 0 || I + 0x90 > B.Num()) { Error = TEXT("no section headers"); return false; }
	int64 Cs = -1; uint32 Sec[7] = {};
	for (int64 h = I; h < I + 0x90; h += 0x30)                                 // 3 section headers, 0x30 apart: name (20 bytes), then 7 uint32
	{
		const FString Name = FString(ANSI_TO_TCHAR(reinterpret_cast<const char*>(B.GetData() + h)));
		if (Name == TEXT("__classnames__")) Cs = Rd<uint32>(B, h + 20);
		if (Name == TEXT("__data__")) for (int k = 0; k < 7; ++k) Sec[k] = Rd<uint32>(B, h + 20 + 4 * k);
	}
	if (Cs < 0 || !Sec[0]) { Error = TEXT("no data section"); return false; }
	Data = Sec[0];
	for (int64 p = Data + Sec[1]; p + 8 <= Data + Sec[2]; p += 8)            // local fixups
		if (Rd<uint32>(B, p) != 0xFFFFFFFF) Fix.Add(Rd<uint32>(B, p), Rd<uint32>(B, p + 4));
	for (int64 p = Data + Sec[2]; p + 12 <= Data + Sec[3]; p += 12)          // global fixups: pointers to other objects
		if (Rd<uint32>(B, p) != 0xFFFFFFFF) Global.Add(Rd<uint32>(B, p), Rd<uint32>(B, p + 8));
	for (int64 p = Data + Sec[3]; p + 12 <= Data + Sec[4]; p += 12)          // virtual fixups: objects and their class names
		if (Rd<uint32>(B, p) != 0xFFFFFFFF)
		{
			const int64 N = Cs + Rd<uint32>(B, p + 8);
			const FString C = N < B.Num() ? FString(ANSI_TO_TCHAR(reinterpret_cast<const char*>(B.GetData() + N))) : FString();
			Objects.Add({C, Rd<uint32>(B, p)});
			ClassAt.Add(Rd<uint32>(B, p), C);
			Classes.Add(C);
		}
	return true;
}

int64 FHavok::Find(const TCHAR* Class) const
{
	for (const TPair<FString, uint32>& O : Objects) if (O.Key == Class) return O.Value;
	return -1;
}

bool FHavok::Skeleton(TArray<FString>& Names, TArray<int16>& Parents, TArray<FHkBone>& Rest, FString& Error) const
{
	const int64 O = Find(TEXT("hkaSkeleton"));
	if (O < 0) { Error = TEXT("no hkaSkeleton"); return false; }
	const int32 N = Rd<int32>(B, Data + O + 32);
	const uint32* Pp = Fix.Find(O + 24); const uint32* Bp = Fix.Find(O + 40); const uint32* Rp = Fix.Find(O + 56);
	if (!Pp || !Bp || !Rp || N <= 0 || N > 4096) { Error = TEXT("skeleton pointers"); return false; }
	for (int32 i = 0; i < N; ++i)
	{
		Parents.Add(Rd<int16>(B, Data + *Pp + 2 * i));
		const uint32* Np = Fix.Find(*Bp + 16 * i);
		Names.Add(Np ? FString(ANSI_TO_TCHAR(reinterpret_cast<const char*>(B.GetData() + Data + *Np))) : FString());
		const int64 R = Data + *Rp + 48 * i;
		FHkBone Bn;
		Bn.T = FVector3f(Rd<float>(B, R), Rd<float>(B, R + 4), Rd<float>(B, R + 8));
		Bn.Q = FQuat4f(Rd<float>(B, R + 16), Rd<float>(B, R + 20), Rd<float>(B, R + 24), Rd<float>(B, R + 28));
		Bn.S = Rd<float>(B, R + 32);
		Rest.Add(Bn);
	}
	return true;
}

static bool ArrayOf(const FHkClasses& C, const FHkRef& O, const TCHAR* Name, const FHkMember*& M, uint32& Field);

FHkRef FHavok::Sub(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	const FHkMember* M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	return M ? FHkRef{M->Class, O.At + M->Offset} : FHkRef();
}

TArray<float> FHavok::Floats(const FHkClasses& C, const FHkRef& O, const TCHAR* Name, int32 N) const
{
	TArray<float> Out; const FHkMember* M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	for (int32 i = 0; M && i < N; ++i) Out.Add(Rd<float>(B, Data + O.At + M->Offset + 4 * i));
	return Out;
}

FHkRef FHavok::RefN(const FHkClasses& C, const FHkRef& O, const TCHAR* Name, int32 i) const
{
	const FHkMember* M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	return M ? RefAt(O.At + M->Offset + 8 * i) : FHkRef();
}

// hkaRagdollInstance -> its skeleton, rigid bodies (hkpRigidBody: name, collidable.shape = hkpCapsuleShape vertexA/B + radius,
// motion.motionState.transform, motion.inertiaAndMassInv w = 1 / mass) and constraints (hkpConstraintInstance: entities[0..1],
// data = hkpRagdollConstraintData or hkpLimitedHingeConstraintData; atoms.transforms.transformA/B, limits). Member names: the exe's tables.
bool FHavok::Ragdoll(const FHkClasses& C, FRagdoll& Out, FString& Error) const
{
	const TArray<FHkRef> Ri = ObjectsOf(TEXT("hkaRagdollInstance"));
	if (Ri.IsEmpty()) { Error = TEXT("no hkaRagdollInstance"); return false; }
	const FHkRef Sk = Ref(C, Ri[0], TEXT("skeleton"));
	for (const FHkRef& Bn : Items(C, Sk, TEXT("bones"))) Out.Names.Add(Str(C, Bn, TEXT("name")));
	for (double P : Nums(C, Sk, TEXT("parentIndices"))) Out.Parents.Add(int16(P));
	for (const FHkRef& R : Items(C, Sk, TEXT("referencePose")))
	{
		const TArray<float> T = Floats(C, R, TEXT("translation"), 4), Q = Floats(C, R, TEXT("rotation"), 4), S = Floats(C, R, TEXT("scale"), 4);
		FHkBone H; if (T.Num() == 4) H.T = FVector3f(T[0], T[1], T[2]); if (Q.Num() == 4) H.Q = FQuat4f(Q[0], Q[1], Q[2], Q[3]); if (S.Num()) H.S = S[0];
		Out.Rest.Add(H);
	}
	const TArray<FHkRef> Rb = Refs(C, Ri[0], TEXT("rigidBodies"));
	const TArray<double> Map = Nums(C, Ri[0], TEXT("boneToRigidBodyMap"));
	for (int32 i = 0; i < Rb.Num(); ++i)
	{
		FBody Bd; Bd.Name = Str(C, Rb[i], TEXT("name"));
		for (int32 b = 0; b < Map.Num(); ++b) if (int32(Map[b]) == i) Bd.Bone = b;
		const FHkRef Sh = Ref(C, Sub(C, Rb[i], TEXT("collidable")), TEXT("shape"));
		const TArray<float> A = Floats(C, Sh, TEXT("vertexA"), 3), Bv = Floats(C, Sh, TEXT("vertexB"), 3);
		if (A.Num() == 3 && Bv.Num() == 3) { Bd.A = FVector3f(A[0], A[1], A[2]); Bd.B = FVector3f(Bv[0], Bv[1], Bv[2]); }
		Bd.Radius = float(Num(C, Sh, TEXT("radius")));
		if (Sh.Class != TEXT("hkpCapsuleShape")) Error += FString::Printf(TEXT("body %s shape %s; "), *Bd.Name, *Sh.Class);
		const FHkRef Mo = Sub(C, Rb[i], TEXT("motion"));
		const TArray<float> X = Floats(C, Sub(C, Mo, TEXT("motionState")), TEXT("transform"), 16), Im = Floats(C, Mo, TEXT("inertiaAndMassInv"), 4);
		if (X.Num() == 16)
		{
			const FMatrix44f M(FVector3f(X[0], X[1], X[2]), FVector3f(X[4], X[5], X[6]), FVector3f(X[8], X[9], X[10]), FVector3f(X[12], X[13], X[14]));   // columns = axes (hkRotation is column major)
			Bd.Q = FQuat4f(M).GetNormalized(); Bd.T = FVector3f(X[12], X[13], X[14]);
		}
		if (Im.Num() == 4 && Im[3] > 0) Bd.Mass = 1.f / Im[3];
		Out.Bodies.Add(Bd);
	}
	for (const FHkRef& Ci : Refs(C, Ri[0], TEXT("constraints")))
	{
		FJoint J; const FHkRef D = Ref(C, Ci, TEXT("data")); J.Kind = D.Class;
		const FHkRef E0 = RefN(C, Ci, TEXT("entities"), 0), E1 = RefN(C, Ci, TEXT("entities"), 1);
		J.Child = Rb.IndexOfByPredicate([&](const FHkRef& X) { return X.At == E0.At; }); J.Parent = Rb.IndexOfByPredicate([&](const FHkRef& X) { return X.At == E1.At; });
		const FHkRef At = Sub(C, D, TEXT("atoms")), Tr = Sub(C, At, TEXT("transforms"));
		const TArray<float> Ta = Floats(C, Tr, TEXT("transformA"), 16), Tb = Floats(C, Tr, TEXT("transformB"), 16);
		for (int32 k = 0; k < 16 && Ta.Num() == 16 && Tb.Num() == 16; ++k) { J.Tw[k] = Ta[k]; J.Tp[k] = Tb[k]; }
		if (D.Class == TEXT("hkpRagdollConstraintData"))
		{
			J.Cone = float(Num(C, Sub(C, At, TEXT("coneLimit")), TEXT("maxAngle")));
			J.TwistMin = float(Num(C, Sub(C, At, TEXT("twistLimit")), TEXT("minAngle"))); J.TwistMax = float(Num(C, Sub(C, At, TEXT("twistLimit")), TEXT("maxAngle")));
			J.PlaneMin = float(Num(C, Sub(C, At, TEXT("planesLimit")), TEXT("minAngle"))); J.PlaneMax = float(Num(C, Sub(C, At, TEXT("planesLimit")), TEXT("maxAngle")));
		}
		else if (D.Class == TEXT("hkpLimitedHingeConstraintData"))
		{ J.HingeMin = float(Num(C, Sub(C, At, TEXT("angLimit")), TEXT("minAngle"))); J.HingeMax = float(Num(C, Sub(C, At, TEXT("angLimit")), TEXT("maxAngle"))); }
		else Error += TEXT("joint kind ") + D.Class + TEXT("; ");
		Out.Joints.Add(J);
	}
	if (Out.Bodies.IsEmpty()) { Error += TEXT("no bodies"); return false; }
	return true;
}

bool FHavok::Animation(FAnim& Out, FString& Error, const FHkClasses* C) const
{
	const int64 O = Find(TEXT("hkaSplineCompressedAnimation"));
	if (O < 0) { Error = TEXT("no hkaSplineCompressedAnimation"); return false; }
	Out.Duration = Rd<float>(B, Data + O + 20);
	const int32 Ntt = Rd<int32>(B, Data + O + 24);
	const int32 Nf = Rd<int32>(B, Data + O + 56), Nb = Rd<int32>(B, Data + O + 60), Mfpb = Rd<int32>(B, Data + O + 64), Mqs = Rd<int32>(B, Data + O + 68);
	const float Fd = Rd<float>(B, Data + O + 80);
	const uint32* Op = Fix.Find(O + 88); const uint32* Dp = Fix.Find(O + 152);
	if (!Op || !Dp || Ntt <= 0 || Nb <= 0 || Nf <= 0 || Fd <= 0) { Error = TEXT("animation header"); return false; }
	Out.Fps = 1 / Fd; Out.Tracks = Ntt;
	const int64 Base = Data + *Dp, Size = Rd<uint32>(B, Data + O + 160);
	for (int32 Bi = 0; Bi < Nb; ++Bi)
	{
		const int64 Start = Base + Rd<uint32>(B, Data + *Op + 4 * Bi);
		int64 P = Start;
		TArray<uint8> Masks; for (int32 t = 0; t < Ntt * 4; ++t) Masks.Add(Rd<uint8>(B, P + t));
		P = Align(P + Mqs, 4);
		TArray<FTrack> Pos, Ro, Sc; Pos.SetNum(Ntt); Ro.SetNum(Ntt); Sc.SetNum(Ntt);
		for (int32 t = 0; t < Ntt; ++t)
		{
			const uint8 Qt = Masks[4 * t], Pm = Masks[4 * t + 1], Rm = Masks[4 * t + 2], Sm = Masks[4 * t + 3];
			if (!Vec(B, P, Pm, Qt & 3, 0.f, Pos[t], Error) || !Rot(B, P, Rm, (Qt >> 2) & 15, Ro[t], Error) || !Vec(B, P, Sm, Qt >> 6, 1.f, Sc[t], Error)) return false;
		}
		const int64 End = Base + (Bi + 1 < Nb ? Rd<uint32>(B, Data + *Op + 4 * (Bi + 1)) : Size);
		if (P > End + 4) { Error = FString::Printf(TEXT("block %d overran by %lld bytes"), Bi, P - End); return false; }
		const int32 First = Bi * (Mfpb - 1);                                   // blocks share their edge frame
		for (int32 f = First + (Bi > 0); f < FMath::Min(Nf, First + Mfpb); ++f)
		{
			const float T = float(f - First);
			TArray<FHkBone>& Fr = Out.Frames.AddDefaulted_GetRef();
			for (int32 t = 0; t < Ntt; ++t)
			{
				const FVector4f Pv = Pos[t].At(T), Rv = Ro[t].At(T), Sv = Sc[t].At(T);
				FHkBone Bn; Bn.T = FVector3f(Pv.X, Pv.Y, Pv.Z); Bn.Q = FQuat4f(Rv.X, Rv.Y, Rv.Z, Rv.W).GetNormalized(); Bn.S = Sv.X;
				Fr.Add(Bn);
			}
		}
	}
	if (Out.Frames.Num() != Nf) { Error = FString::Printf(TEXT("decoded %d of %d frames"), Out.Frames.Num(), Nf); return false; }
	if (C) for (const FHkRef& Tr : Items(*C, FHkRef{TEXT("hkaSplineCompressedAnimation"), uint32(O)}, TEXT("annotationTracks")))   // per-bone annotation tracks: (time, text) notes, e.g. weaponDraw
	{
		Out.TrackNames.Add(Str(*C, Tr, TEXT("trackName")));                         // the bone each track drives (paired clips: "2_<bone>" = the partner's; OpenSky paired-animations.md)
		for (const FHkRef& A : Items(*C, Tr, TEXT("annotations"))) Out.Notes.Add({float(Num(*C, A, TEXT("time"))), Str(*C, A, TEXT("text"))});
	}
	if (C) for (const FHkRef& Bd : ObjectsOf(TEXT("hkaAnimationBinding"))) { for (double V : Nums(*C, Bd, TEXT("transformTrackToBoneIndices"))) Out.Bones.Add(int32(V)); Out.bAdditive |= int32(Num(*C, Bd, TEXT("blendHint"))) == 1; }
	if (C) for (const FHkRef& Rf : ObjectsOf(TEXT("hkaDefaultAnimatedReferenceFrame")))   // root motion: 16-byte samples (4 floats each)
	{
		const FHkMember* M; uint32 F;
		Out.MotionDur = float(Num(*C, Rf, TEXT("duration")));
		if (!ArrayOf(*C, Rf, TEXT("referenceFrameSamples"), M, F)) continue;
		Out.MotionType = C->TypeNames.FindRef(M->Sub);
		const uint32* D = Fix.Find(F); const int32 N = Rd<int32>(B, Data + F + 8);
		for (int32 i = 0; D && i < N; ++i) Out.Motion.Add(FVector4f(Rd<float>(B, Data + *D + 16 * i), Rd<float>(B, Data + *D + 16 * i + 4), Rd<float>(B, Data + *D + 16 * i + 8), Rd<float>(B, Data + *D + 16 * i + 12)));
	}
	return true;
}

bool FHkClasses::FromExe(const FString& Exe, FString& Error)
{
	TArray<uint8> X;
	if (!FFileHelper::LoadFileToArray(X, *Exe)) { Error = TEXT("exe not read"); return false; }
	const int64 Pe = Rd<uint32>(X, 0x3c);
	if (Rd<uint32>(X, Pe) != 0x4550) { Error = TEXT("not a PE file"); return false; }
	const int32 NSec = Rd<uint16>(X, Pe + 6), OptSz = Rd<uint16>(X, Pe + 20);
	const uint64 Base = Rd<uint64>(X, Pe + 24 + 24);
	struct FSec { uint64 Va, Size, Raw; bool bCode; };
	TArray<FSec> Secs;
	for (int32 i = 0; i < NSec; ++i)
	{
		const int64 H = Pe + 24 + OptSz + 40 * i;
		Secs.Add({Base + Rd<uint32>(X, H + 12), Rd<uint32>(X, H + 16), Rd<uint32>(X, H + 20), (Rd<uint32>(X, H + 36) & 0x20) != 0});
	}
	auto V2F = [&](uint64 V) -> int64 { for (const FSec& S : Secs) if (V && V >= S.Va && V < S.Va + S.Size) return int64(V - S.Va + S.Raw); return -1; };
	auto F2V = [&](int64 F) -> uint64 { for (const FSec& S : Secs) if (F >= int64(S.Raw) && F < int64(S.Raw + S.Size)) return S.Va + (F - S.Raw); return 0; };
	auto Str = [&](uint64 V) -> FString
	{
		const int64 F = V2F(V); if (F < 0) return FString();
		int64 E = F; while (E < X.Num() && X[E] && E - F < 100) ++E;
		if (E == F || E - F >= 100) return FString();
		for (int64 k = F; k < E; ++k) if (X[k] < 32 || X[k] > 126) return FString();
		return FString(int32(E - F), reinterpret_cast<const ANSICHAR*>(X.GetData() + F));
	};
	// The builder: the first call after code puts "hkbStateMachine" in rdx (lea rdx, [rip+d] = 48 8D 15).
	int64 NameF = -1;
	for (int64 i = 1; i + 16 < X.Num() && NameF < 0; ++i) if (X[i - 1] == 0 && FMemory::Memcmp(X.GetData() + i, "hkbStateMachine", 16) == 0) NameF = i;
	if (NameF < 0) { Error = TEXT("no hkbStateMachine name"); return false; }
	const uint64 NameV = F2V(NameF);
	uint64 Ctor = 0;
	for (const FSec& S : Secs)
		for (int64 p = S.Raw; S.bCode && !Ctor && p + 7 < int64(S.Raw + S.Size); ++p)
			if (X[p] == 0x48 && X[p + 1] == 0x8D && X[p + 2] == 0x15 && F2V(p) + 7 + Rd<int32>(X, p + 3) == NameV)
				for (int64 q = p + 7; q < p + 0x80 && !Ctor; ++q) if (X[q] == 0xE8) Ctor = F2V(q) + 5 + Rd<int32>(X, q + 1);
	if (!Ctor) { Error = TEXT("class builder not found"); return false; }
	struct FCall { FString Name; TMap<FString, uint64> R; TMap<uint8, uint64> St; };
	TArray<FCall> Found;
	auto Reg = [](uint8 Pre, uint8 M) -> const TCHAR* { if (Pre == 0x48) return M == 0x05 ? TEXT("rax") : M == 0x0D ? TEXT("rcx") : M == 0x15 ? TEXT("rdx") : nullptr; return M == 0x05 ? TEXT("r8") : M == 0x0D ? TEXT("r9") : nullptr; };
	for (const FSec& S : Secs)
		for (int64 cp = S.Raw; S.bCode && cp + 5 < int64(S.Raw + S.Size); ++cp)
		{
			if (X[cp] != 0xE8 || F2V(cp) + 5 + Rd<int32>(X, cp + 1) != Ctor) continue;
			++Calls;
			int64 p = -1;
			for (int64 k = cp - 3; k > cp - 0x100; --k) if (X[k] == 0x48 && X[k + 1] == 0x83 && X[k + 2] == 0xEC) { p = k + 4; break; }   // sub rsp, n
			if (p < 0) continue;
			FCall C;
			bool bOk = true;
			while (p < cp && bOk)                                                // the argument set-up: only these instruction kinds occur
			{
				const uint8* c = X.GetData() + p;
				if ((c[0] == 0x48 || c[0] == 0x4C) && c[1] == 0x8D && (c[2] & 0xC7) == 0x05 && Reg(c[0], c[2])) { C.R.Add(Reg(c[0], c[2]), F2V(p) + 7 + Rd<int32>(X, p + 3)); p += 7; }
				else if (c[0] == 0x33 && c[1] == 0xC9) { C.R.Add(TEXT("rcx"), 0); p += 2; }
				else if (c[0] == 0x33 && c[1] == 0xC0) { C.R.Add(TEXT("rax"), 0); p += 2; }
				else if (c[0] == 0x45 && c[1] == 0x33 && c[2] == 0xC0) { C.R.Add(TEXT("r8"), 0); p += 3; }
				else if (c[0] == 0x45 && c[1] == 0x33 && c[2] == 0xC9) { C.R.Add(TEXT("r9"), 0); p += 3; }
				else if (c[0] == 0x41 && c[1] == 0xB9) { C.R.Add(TEXT("r9"), uint32(Rd<int32>(X, p + 2))); p += 6; }
				else if (c[0] == 0x44 && c[1] == 0x8D && (c[2] == 0x48 || c[2] == 0x49)) { C.R.Add(TEXT("r9"), C.R.FindRef(c[2] == 0x48 ? TEXT("rax") : TEXT("rcx")) + c[3]); p += 4; }
				else if (c[0] == 0xC7 && c[1] == 0x44 && c[2] == 0x24) { C.St.Add(c[3], uint32(Rd<int32>(X, p + 4))); p += 8; }
				else if (c[0] == 0x48 && c[1] == 0x89 && (c[2] == 0x44 || c[2] == 0x4C) && c[3] == 0x24) { C.St.Add(c[4], C.R.FindRef(c[2] == 0x44 ? TEXT("rax") : TEXT("rcx"))); p += 5; }
				else if (c[0] == 0x89 && (c[1] == 0x44 || c[1] == 0x4C) && c[2] == 0x24) { C.St.Add(c[3], C.R.FindRef(c[1] == 0x44 ? TEXT("rax") : TEXT("rcx"))); p += 4; }
				else bOk = false;
			}
			C.Name = Str(C.R.FindRef(TEXT("rdx")));
			if (bOk && !C.Name.IsEmpty() && C.St.Contains(0x48)) Found.Add(MoveTemp(C));
		}
	Decoded = Found.Num();
	TMap<uint64, FString> ByVa; for (const FCall& C : Found) ByVa.Add(C.R.FindRef(TEXT("rcx")), C.Name);
	auto Enum = [&](int64 F, FString& Name)
	{
		TMap<int32, FString> It; Name = Str(Rd<uint64>(X, F));
		const int64 I = V2F(Rd<uint64>(X, F + 8)); const int32 N = Rd<int32>(X, F + 16);
		for (int32 k = 0; I >= 0 && k < N && k < 500; ++k) It.Add(Rd<int32>(X, I + 16 * k), Str(Rd<uint64>(X, I + 16 * k + 8)));
		return It;
	};
	for (const FCall& C : Found)
	{
		FHkClass& K = Classes.Add(C.Name);
		K.Parent = ByVa.FindRef(C.R.FindRef(TEXT("r8")));
		K.Size = int32(C.R.FindRef(TEXT("r9")));
		const int64 Mf = V2F(C.St.FindRef(0x40));
		for (int32 k = 0; Mf >= 0 && k < int32(C.St.FindRef(0x48)); ++k)
		{
			const int64 o = Mf + 40 * k;
			FHkMember M;
			M.Name = Str(Rd<uint64>(X, o)); M.Class = ByVa.FindRef(Rd<uint64>(X, o + 8));
			if (const int64 Ef = V2F(Rd<uint64>(X, o + 16)); Ef >= 0) Enum(Ef, M.Enum);
			M.Type = X[o + 24]; M.Sub = X[o + 25]; M.CArray = Rd<int16>(X, o + 26); M.Flags = Rd<uint16>(X, o + 28); M.Offset = Rd<uint16>(X, o + 30);
			K.Members.Add(M);
		}
		const int64 Ef = V2F(C.St.FindRef(0x30));
		for (int32 k = 0; Ef >= 0 && k < int32(C.St.FindRef(0x38)) && k < 50; ++k) { FString N; TMap<int32, FString> It = Enum(Ef + 40 * k, N); K.Enums.Add(N, MoveTemp(It)); }
	}
	if (const FHkClass* M = Classes.Find(TEXT("hkClassMember"))) if (const TMap<int32, FString>* T = M->Enums.Find(TEXT("Type"))) TypeNames = *T;
	if (TypeNames.IsEmpty()) { Error = TEXT("no hkClassMember Type names"); return false; }
	return true;
}

TArray<const FHkMember*> FHkClasses::All(const FString& Class) const
{
	TArray<const FHkMember*> Out;
	const FHkClass* K = Classes.Find(Class);
	if (!K) return Out;
	if (!K->Parent.IsEmpty() && K->Parent != Class) Out = All(K->Parent);
	for (const FHkMember& M : K->Members) Out.Add(&M);
	return Out;
}

void FHavok::CheckLayout(const FHkClasses& C, int32& Ok, int32& Bad, TMap<FString, int32>& BadBy) const
{
	auto IsPtr = [&](uint8 T)
	{
		const FString N = C.TypeNames.FindRef(T);
		return N == TEXT("TYPE_POINTER") || N == TEXT("TYPE_FUNCTIONPOINTER") || N == TEXT("TYPE_ARRAY") || N == TEXT("TYPE_SIMPLEARRAY")
			|| N == TEXT("TYPE_HOMOGENEOUSARRAY") || N == TEXT("TYPE_VARIANT") || N == TEXT("TYPE_CSTRING") || N == TEXT("TYPE_STRINGPTR");
	};
	// is byte Off of an object of Class a pointer-kind member (or inside a struct member, recursively)?
	TFunction<bool(const FString&, int32)> PtrAt = [&](const FString& Class, int32 Off) -> bool
	{
		for (const FHkMember* M : C.All(Class))
		{
			const int32 N = FMath::Max<int32>(1, M->CArray);
			if (C.TypeNames.FindRef(M->Type) == TEXT("TYPE_STRUCT"))
			{
				const FHkClass* S = C.Classes.Find(M->Class);
				if (S && S->Size > 0 && Off >= M->Offset && Off < M->Offset + S->Size * N && PtrAt(M->Class, (Off - M->Offset) % S->Size)) return true;
				continue;
			}
			if (IsPtr(M->Type)) for (int32 k = 0; k < N; ++k) if (Off == M->Offset + 8 * k) return true;
		}
		return false;
	};
	TArray<TPair<uint32, FString>> Objs; for (const TPair<FString, uint32>& O : Objects) Objs.Add({O.Value, O.Key});
	Objs.Sort([](const TPair<uint32, FString>& A, const TPair<uint32, FString>& B2) { return A.Key < B2.Key; });
	TArray<uint32> Srcs; Fix.GetKeys(Srcs); { TArray<uint32> G; Global.GetKeys(G); Srcs.Append(G); }
	Srcs.Sort();
	int32 o = 0;
	for (int32 i = 0; i < Objs.Num(); ++i)
	{
		const FHkClass* K = C.Classes.Find(Objs[i].Value);
		if (!K) { ++Bad; BadBy.FindOrAdd(Objs[i].Value + TEXT(".class not in exe"))++; continue; }
		const uint32 Lo = Objs[i].Key, Hi = Lo + K->Size;
		if (i + 1 < Objs.Num() && Hi > Objs[i + 1].Key) { ++Bad; BadBy.FindOrAdd(Objs[i].Value + TEXT(".overlaps next object"))++; }
		while (o < Srcs.Num() && Srcs[o] < Lo) ++o;
		for (int32 k = o; k < Srcs.Num() && Srcs[k] < Hi; ++k)
			if (PtrAt(Objs[i].Value, int32(Srcs[k] - Lo))) ++Ok;
			else { ++Bad; BadBy.FindOrAdd(FString::Printf(TEXT("%s.pointer at +%u on no pointer member"), *Objs[i].Value, Srcs[k] - Lo))++; }
	}
}

const FHkMember* FHkClasses::Member(const FString& Class, const FString& Name) const
{
	for (const FHkClass* K = Classes.Find(Class); K; K = K->Parent.IsEmpty() || K->Parent == Class ? nullptr : Classes.Find(K->Parent))
		for (const FHkMember& M : K->Members) if (M.Name == Name) return &M;
	return nullptr;
}

TArray<FHkRef> FHavok::ObjectsOf(const FString& Class) const
{
	TArray<FHkRef> Out;
	for (const TPair<FString, uint32>& O : Objects) if (O.Key == Class) Out.Add({O.Key, O.Value});
	return Out;
}

FString FHavok::StrAt(uint32 Field) const
{
	const uint32* T = Fix.Find(Field);
	if (!T) return FString();
	const int64 F = Data + *T;
	int64 E = F; while (E < B.Num() && B[E]) ++E;
	return FString(int32(E - F), reinterpret_cast<const ANSICHAR*>(B.GetData() + F));
}

FHkRef FHavok::RefAt(uint32 Field) const
{
	const uint32* T = Global.Find(Field);
	return T ? FHkRef{ClassAt.FindRef(*T), *T} : FHkRef();
}

double FHavok::NumAt(uint32 Field, const FString& T) const
{
	const int64 P = Data + Field;
	if (T == TEXT("TYPE_BOOL") || T == TEXT("TYPE_UINT8") || T == TEXT("TYPE_CHAR")) return Rd<uint8>(B, P);
	if (T == TEXT("TYPE_INT8")) return Rd<int8>(B, P);
	if (T == TEXT("TYPE_INT16")) return Rd<int16>(B, P);
	if (T == TEXT("TYPE_UINT16")) return Rd<uint16>(B, P);
	if (T == TEXT("TYPE_INT32")) return Rd<int32>(B, P);
	if (T == TEXT("TYPE_UINT32")) return Rd<uint32>(B, P);
	if (T == TEXT("TYPE_INT64")) return double(Rd<int64>(B, P));
	if (T == TEXT("TYPE_UINT64") || T == TEXT("TYPE_ULONG")) return double(Rd<uint64>(B, P));
	if (T == TEXT("TYPE_REAL")) return Rd<float>(B, P);
	return 0;
}

FString FHavok::Str(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	const FHkMember* M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	return M ? StrAt(O.At + M->Offset) : FString();
}

FHkRef FHavok::Ref(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	const FHkMember* M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	return M ? RefAt(O.At + M->Offset) : FHkRef();
}

double FHavok::Num(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	const FHkMember* M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	if (!M) return 0;
	const FString T = C.TypeNames.FindRef(M->Type);
	return NumAt(O.At + M->Offset, T == TEXT("TYPE_ENUM") || T == TEXT("TYPE_FLAGS") ? C.TypeNames.FindRef(M->Sub) : T);   // enums / flags are stored as their sub type
}

// An array member: (data pointer, int32 count) -> where its items start and how many.
static bool ArrayOf(const FHkClasses& C, const FHkRef& O, const TCHAR* Name, const FHkMember*& M, uint32& Field)
{
	M = O.Ok() ? C.Member(O.Class, Name) : nullptr;
	if (!M) return false;
	Field = O.At + M->Offset;
	return true;
}

TArray<FString> FHavok::Strs(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	TArray<FString> Out; const FHkMember* M; uint32 F;
	if (!ArrayOf(C, O, Name, M, F)) return Out;
	const uint32* D = Fix.Find(F); const int32 N = Rd<int32>(B, Data + F + 8);
	for (int32 i = 0; D && i < N; ++i) Out.Add(StrAt(*D + 8 * i));
	return Out;
}

TArray<FHkRef> FHavok::Refs(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	TArray<FHkRef> Out; const FHkMember* M; uint32 F;
	if (!ArrayOf(C, O, Name, M, F)) return Out;
	const uint32* D = Fix.Find(F); const int32 N = Rd<int32>(B, Data + F + 8);
	for (int32 i = 0; D && i < N; ++i) Out.Add(RefAt(*D + 8 * i));
	return Out;
}

TArray<FHkRef> FHavok::Items(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	TArray<FHkRef> Out; const FHkMember* M; uint32 F;
	if (!ArrayOf(C, O, Name, M, F)) return Out;
	const FHkClass* K = C.Classes.Find(M->Class);
	const uint32* D = Fix.Find(F); const int32 N = Rd<int32>(B, Data + F + 8);
	for (int32 i = 0; D && K && i < N; ++i) Out.Add({M->Class, *D + uint32(K->Size) * i});
	return Out;
}

TArray<double> FHavok::Nums(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const
{
	TArray<double> Out; const FHkMember* M; uint32 F;
	if (!ArrayOf(C, O, Name, M, F)) return Out;
	const FString T = C.TypeNames.FindRef(M->Sub);
	const int32 Sz = T.Contains(TEXT("8")) || T == TEXT("TYPE_BOOL") ? 1 : T.Contains(TEXT("16")) ? 2 : T.Contains(TEXT("64")) ? 8 : 4;
	const uint32* D = Fix.Find(F); const int32 N = Rd<int32>(B, Data + F + 8);
	for (int32 i = 0; D && i < N; ++i) Out.Add(NumAt(*D + Sz * i, T));
	return Out;
}

static FString CondText(const FString& C) { int32 i; return C.FindChar(TEXT(':'), i) ? C.Mid(i + 2) : FString(); }   // "Class: text" -> text
static bool CondRuns(const FString& C) { return C.StartsWith(TEXT("hkbExpressionCondition: ")) || C.StartsWith(TEXT("hkbStringCondition: ")); }

static FString CleanPath(const FString& P)
{
	FString S = P.ToLower().Replace(TEXT("\\"), TEXT("/"));
	FPaths::CollapseRelativeDirectories(S);
	return S.Replace(TEXT("/"), TEXT("\\"));
}

bool FHkBehavior::Load(const FString& Project, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, const FHkClasses& C, FString& Error)
{
	auto Open = [&](const FString& P, FHavok& H) { TArray<uint8> Bytes; FString E; return Read(P, Bytes) && H.Load(Bytes, E); };
	const FString Dir = FPaths::GetPath(Project) + TEXT("\\");
	FHavok Pj;
	if (!Open(Project, Pj)) { Error = TEXT("project not read: ") + Project; return false; }
	const TArray<FHkRef> PD = Pj.ObjectsOf(TEXT("hkbProjectData"));
	const TArray<FString> Chars = Pj.Strs(C, PD.Num() ? Pj.Ref(C, PD[0], TEXT("stringData")) : FHkRef(), TEXT("characterFilenames"));
	FHavok Cf;
	if (Chars.IsEmpty() || !Open(CleanPath(Dir + Chars[0]), Cf)) { Error = TEXT("character not read"); return false; }
	const TArray<FHkRef> CD = Cf.ObjectsOf(TEXT("hkbCharacterData"));
	const FHkRef CS = CD.Num() ? Cf.Ref(C, CD[0], TEXT("stringData")) : FHkRef();
	Skeleton = CleanPath(Dir + Cf.Str(C, CS, TEXT("rigName")));
	TSet<FString> Listed; TMap<FString, FString> ByName;                    // the character's clip list; clips are also found by file name (checked: DumpRefs -Behaviors)
	for (const FString& A : Cf.Strs(C, CS, TEXT("animationNames"))) { const FString P = CleanPath(Dir + A); ClipIndex.Add(P, Listed.Num()); Listed.Add(P); ByName.Add(FPaths::GetCleanFilename(P), P); }
	auto Resolve = [&](const FString& A) { const FString P = CleanPath(Dir + A); if (Listed.Contains(P)) return P; const FString* B = ByName.Find(FPaths::GetCleanFilename(P)); return B ? *B : P; };

	TArray<TUniquePtr<FHavok>> Files; TMap<FString, int32> FileOf;
	TArray<TArray<int32>> EvMap, VarMap, PropMap;                          // per file: local id -> project-wide id (PropMap: -> the character's property)
	const TArray<FString> CharNames = Cf.Strs(C, CS, TEXT("characterPropertyNames"));
	TMap<TPair<int32, uint32>, int32> Built;
	TFunction<int32(int32, const FHkRef&)> Build;
	TFunction<int32(const FString&)> GraphRoot = [&](const FString& Path) -> int32
	{
		int32 F = FileOf.Contains(Path) ? FileOf[Path] : INDEX_NONE;
		if (F == INDEX_NONE)
		{
			TUniquePtr<FHavok> H = MakeUnique<FHavok>();
			if (!Open(Path, *H)) { Notes.FindOrAdd(TEXT("behavior file not read"))++; return -1; }
			F = Files.Add(MoveTemp(H)); FileOf.Add(Path, F);
			const FHavok& B = *Files[F];
			const TArray<FHkRef> G = B.ObjectsOf(TEXT("hkbBehaviorGraph"));
			const FHkRef D = G.Num() ? B.Ref(C, G[0], TEXT("data")) : FHkRef(), S = B.Ref(C, D, TEXT("stringData"));
			TArray<int32>& Em = EvMap.AddDefaulted_GetRef(); TArray<int32>& Vm = VarMap.AddDefaulted_GetRef();
			TArray<int32>& Pm = PropMap.AddDefaulted_GetRef(); for (const FString& Pn : B.Strs(C, S, TEXT("characterPropertyNames"))) Pm.Add(CharNames.IndexOfByKey(Pn));
			for (const FString& E : B.Strs(C, S, TEXT("eventNames"))) { int32 I = EventNames.IndexOfByKey(E); if (I < 0) I = EventNames.Add(E); Em.Add(I); }
			const TArray<FHkRef> Info = B.Items(C, D, TEXT("variableInfos")), Init = B.Items(C, B.Ref(C, D, TEXT("variableInitialValues")), TEXT("wordVariableValues"));
			const TArray<FString> Vn = B.Strs(C, S, TEXT("variableNames"));
			for (int32 v = 0; v < Vn.Num(); ++v)
			{
				int32 I = VarNames.IndexOfByKey(Vn[v]);
				if (I < 0)
				{
					I = VarNames.Add(Vn[v]);
					const int32 Raw = v < Init.Num() ? int32(B.Num(C, Init[v], TEXT("value"))) : 0;
					const bool bReal = v < Info.Num() && int32(B.Num(C, Info[v], TEXT("type"))) == 4;   // VariableType 4 = VARIABLE_TYPE_REAL (exe enum)
					float Fv; FMemory::Memcpy(&Fv, &Raw, 4);
					VarInit.Add(bReal ? Fv : float(Raw));
				}
				Vm.Add(I);
			}
		}
		const FHavok& B = *Files[F];
		const TArray<FHkRef> G = B.ObjectsOf(TEXT("hkbBehaviorGraph"));
		return G.Num() ? Build(F, B.Ref(C, G[0], TEXT("rootGenerator"))) : -1;
	};
	auto Ev = [&](int32 F, double Local) { const int32 L = int32(Local); return L >= 0 && L < EvMap[F].Num() ? EvMap[F][L] : -1; };
	// The character's properties (hkbCharacterData characterPropertyInfos / characterPropertyValues, exe names): a pointer
	// property's word value indexes the variant list; the bone-weight ones (hkbBoneWeightArray) feed "boneWeights" bindings of type 1.
	TMap<int32, TArray<float>> CharW; TMap<int32, float> CharV;
	{
		const FHkRef Pv = CD.Num() ? Cf.Ref(C, CD[0], TEXT("characterPropertyValues")) : FHkRef();
		const TArray<FHkRef> Words = Cf.Items(C, Pv, TEXT("wordVariableValues")); const TArray<FHkRef> Variants = Cf.Refs(C, Pv, TEXT("variantVariableValues"));
		const TArray<FHkRef> Infos = CD.Num() ? Cf.Items(C, CD[0], TEXT("characterPropertyInfos")) : TArray<FHkRef>();
		for (int32 p = 0; p < Words.Num(); ++p)
		{
			const int32 Wv = int32(Cf.Num(C, Words[p], TEXT("value"))), Ty = Infos.IsValidIndex(p) ? int32(Cf.Num(C, Infos[p], TEXT("type"))) : -1;   // VariableType (exe enum): 4 REAL (float bits), 5 POINTER (index into the variants)
			if (Ty == 5) { if (Variants.IsValidIndex(Wv) && Variants[Wv].Class == TEXT("hkbBoneWeightArray")) { TArray<float>& W = CharW.Add(p); for (double X : Cf.Nums(C, Variants[Wv], TEXT("boneWeights"))) W.Add(float(X)); } continue; }
			float Fv; FMemory::Memcpy(&Fv, &Wv, 4);
			CharV.Add(p, Ty == 4 ? Fv : float(Wv));
		}
	}
	auto Binds = [&](int32 F, const FHkRef& O, TMap<FString, int32>& Out, TArray<float>* PropW = nullptr, TMap<FString, float>* PropV = nullptr)
	{
		const FHavok& B = *Files[F];
		for (const FHkRef& Bd : B.Items(C, B.Ref(C, O, TEXT("variableBindingSet")), TEXT("bindings")))
		{
			const int32 Ty = int32(B.Num(C, Bd, TEXT("bindingType"))), Vl = int32(B.Num(C, Bd, TEXT("variableIndex")));
			const int32 V = Ty == 1 ? (PropMap[F].IsValidIndex(Vl) ? PropMap[F][Vl] : -1) : Vl;   // a character property: the graph file's own list, matched by name to the character's
			const FString Path = B.Str(C, Bd, TEXT("memberPath"));
			if (Ty == 1 && PropW && Path == TEXT("boneWeights") && CharW.Contains(V)) { *PropW = CharW[V]; continue; }   // BINDING_TYPE_CHARACTER_PROPERTY (exe enum)
			if (Ty == 1 && PropV && CharV.Contains(V) && !CharW.Contains(V)) { PropV->Add(Path.Replace(TEXT("/"), TEXT(".")), CharV[V]); continue; }   // a number property: a fixed value for that member
			if (Ty != 0 || V < 0 || V >= VarMap[F].Num()) { Notes.FindOrAdd(FString::Printf(TEXT("binding to a character property (%s %s <- property %d, type %d%s)"), *O.Class, *Path, V, Ty, PropV ? TEXT(", values read") : TEXT("")))++; continue; }
			Out.Add(Path, VarMap[F][V]);
		}
	};
	auto EvByName = [&](const FString& Nm) { return EventNames.IndexOfByPredicate([&Nm](const FString& X) { return X.Equals(Nm, ESearchCase::IgnoreCase); }); };
	auto EnumOr = [&](const TCHAR* Class, const TCHAR* Item, int32 Fallback)   // a Havok enum item's value by its name (the exe's tables); missing: OpenSky's value, counted
	{
		if (const FHkClass* K = C.Classes.Find(Class)) for (const TPair<FString, TMap<int32, FString>>& E : K->Enums) for (const TPair<int32, FString>& It : E.Value) if (It.Value == Item) return It.Key;
		Notes.FindOrAdd(FString::Printf(TEXT("enum %s.%s not in the exe tables (OpenSky value %d used)"), Class, Item, Fallback))++;
		return Fallback;
	};
	// A modifier, read generally: every member by the exe's names and types (numbers, vectors, events, embedded structs, the
	// pointer parts some kinds hold). A mod's changed values work with no code change; the kinds' rules are in RunMod.
	TFunction<FHkMod(int32, const FHkRef&, int32)> ReadMod = [&](int32 F, const FHkRef& M, int32 Depth) -> FHkMod
	{
		const FHavok& B = *Files[F];
		FHkMod Out; Out.Class = M.Class;
		TMap<FString, float> PropV; Binds(F, M, Out.Bind, nullptr, &PropV);
		static const TSet<FString> Skip = {TEXT("memSizeAndFlags"), TEXT("referenceCount"), TEXT("variableBindingSet"), TEXT("cachedBindables"), TEXT("areBindablesCached"), TEXT("hasEnableChanged"), TEXT("userData"), TEXT("name"), TEXT("id"), TEXT("cloneState"), TEXT("padNode"), TEXT("padModifier"), TEXT("enable")};
		auto Numbers = [&](const FHkRef& O, const FString& Pre, TMap<FString, float>& To, TMap<FString, FVector4f>* Vs)
		{
			for (const FHkMember* Mm : C.All(O.Class))
			{
				const FString T = C.TypeNames.FindRef(Mm->Type), Nm = Pre + Mm->Name;
				if (Skip.Contains(Mm->Name)) continue;
				if (T == TEXT("TYPE_VECTOR4") || T == TEXT("TYPE_QUATERNION"))
				{
					const TArray<float> X = B.Floats(C, O, *Mm->Name, 4);
					if (X.Num() == 4) { if (Vs) Vs->Add(Nm, FVector4f(X[0], X[1], X[2], X[3])); else { To.Add(Nm + TEXT(".x"), X[0]); To.Add(Nm + TEXT(".y"), X[1]); To.Add(Nm + TEXT(".z"), X[2]); } }
				}
				else if (T == TEXT("TYPE_STRUCT") && Mm->Class == TEXT("hkbEventProperty")) Out.Ev.Add(Nm, Ev(F, B.Num(C, FHkRef{Mm->Class, O.At + Mm->Offset}, TEXT("id"))));
				else if (T == TEXT("TYPE_STRUCT")) { FHkRef S{Mm->Class, O.At + Mm->Offset}; for (const FHkMember* Sm : C.All(Mm->Class)) { const FString St = C.TypeNames.FindRef(Sm->Type); if (St != TEXT("TYPE_POINTER") && St != TEXT("TYPE_ARRAY") && St != TEXT("TYPE_STRUCT") && St != TEXT("TYPE_STRINGPTR")) To.Add(Nm + TEXT(".") + Sm->Name, float(B.Num(C, S, *Sm->Name))); } }
				else if (T == TEXT("TYPE_POINTER") || T == TEXT("TYPE_ARRAY") || T == TEXT("TYPE_STRINGPTR") || T == TEXT("TYPE_QSTRANSFORM") || T == TEXT("TYPE_TRANSFORM")) {}
				else To.Add(Nm, float(B.Num(C, O, *Mm->Name)));
			}
		};
		Numbers(M, FString(), Out.F, &Out.V);
		for (const TPair<FString, float>& Pv : PropV) Out.F.Add(Pv.Key == TEXT("enable") ? TEXT("@enable") : Pv.Key, Pv.Value);   // character property values (enable: off when 0)
		if (M.Class == TEXT("hkbModifierList")) for (const FHkRef& L : B.Refs(C, M, TEXT("modifiers"))) if (L.Ok() && B.Num(C, L, TEXT("enable")) != 0 && Depth < 6) Out.Sub.Add(ReadMod(F, L, Depth + 1));   // a list inside a list: run in order
		if (M.Class == TEXT("BSIStateManagerModifier")) for (const FHkRef& It : B.Items(C, M, TEXT("stateData"))) { TMap<FString, float>& X = Out.Items.AddDefaulted_GetRef(); X.Add(TEXT("@node"), float(Build(F, B.Ref(C, It, TEXT("pStateMachine"))))); X.Add(TEXT("StateID"), float(B.Num(C, It, TEXT("StateID")))); X.Add(TEXT("iStateToSetAs"), float(B.Num(C, It, TEXT("iStateToSetAs")))); }
		for (const FHkMember* Mm : C.All(M.Class))
		{
			const FString T = C.TypeNames.FindRef(Mm->Type);
			if (T == TEXT("TYPE_POINTER"))
			{
				const FHkRef P = B.Ref(C, M, *Mm->Name);
				if (!P.Ok()) { if (Mm->Class == TEXT("hkbModifier")) Out.Sub.AddDefaulted(); continue; }
				if (P.Class == TEXT("hkbBoneIndexArray")) for (double X : B.Nums(C, P, TEXT("boneIndices"))) Out.Bones.Add(int32(X));
				else if (P.Class == TEXT("hkbBoneWeightArray")) for (double X : B.Nums(C, P, TEXT("boneWeights"))) Out.BoneW.Add(float(X));
				else if (P.Class == TEXT("hkbEventRangeDataArray"))
					for (const FHkRef& D : B.Items(C, P, TEXT("eventData")))
					{
						const FHkMember* Em = C.Member(D.Class, TEXT("event"));
						Out.Ranges.Add({float(B.Num(C, D, TEXT("upperBound"))), Em ? Ev(F, B.Num(C, FHkRef{Em->Class, D.At + Em->Offset}, TEXT("id"))) : -1, int32(B.Num(C, D, TEXT("eventMode")))});
					}
				else if (P.Class == TEXT("hkbExpressionDataArray"))
					for (const FHkRef& X : B.Items(C, P, TEXT("expressionsData")))
					{
						const FString Ex = B.Str(C, X, TEXT("expression"));
						FHkMod::FExpr E; E.Mode = int32(B.Num(C, X, TEXT("eventMode")));   // ExpressionEventMode (exe enum)
						bool bOk = false; FString L, Rh;
						if (Ex.Split(TEXT(" if "), &L, &Rh) || (Ex.Split(TEXT(" if("), &L, &Rh) && (Rh = TEXT("(") + Rh, true))) { E.Event = EvByName(L.TrimStartAndEnd()); E.Rhs = Rh.TrimStartAndEnd(); bOk = E.Event >= 0; }   // "event if (condition)"
						else for (int32 i = 1; i < Ex.Len() - 1; ++i)                    // "variable = expression" (the first lone '=')
							if (Ex[i] == '=' && Ex[i + 1] != '=' && !FString(TEXT("=!<>")).Contains(Ex.Mid(i - 1, 1))) { E.Var = VarNames.IndexOfByKey(Ex.Left(i).TrimStartAndEnd()); E.Rhs = Ex.Mid(i + 1).TrimStartAndEnd(); bOk = E.Var >= 0; break; }
						if (bOk) Eval(VarInit, E.Rhs, bOk);
						if (bOk) Out.Exprs.Add(E); else Notes.FindOrAdd(TEXT("expression not understood: ") + Ex.Left(100))++;
					}
				else if (Mm->Class == TEXT("hkbModifier") && Depth < 4) Out.Sub.Add(ReadMod(F, P, Depth + 1));
			}
			else if (T == TEXT("TYPE_ARRAY") && C.TypeNames.FindRef(Mm->Sub) == TEXT("TYPE_STRUCT"))   // legs, look-at bones, keyframe infos
				for (const FHkRef& It : B.Items(C, M, *Mm->Name)) { TMap<FString, float>& X = Out.Items.AddDefaulted_GetRef(); Numbers(It, FString(), X, nullptr); X.Add(TEXT("@array"), float(Out.Items.Num())); X.Add(TEXT("@of ") + Mm->Name, 1); }
		}
		if (M.Class == TEXT("hkbEventDrivenModifier")) { Out.Ev.Add(TEXT("activateEventId"), Ev(F, Out.F.FindRef(TEXT("activateEventId")))); Out.Ev.Add(TEXT("deactivateEventId"), Ev(F, Out.F.FindRef(TEXT("deactivateEventId")))); }   // local event ids
		static const TMap<FString, FString> Waits = {{TEXT("hkbRigidBodyRagdollControlsModifier"), TEXT("ragdoll bodies while alive")}, {TEXT("hkbPoweredRagdollControlsModifier"), TEXT("ragdoll bodies while alive")},
			{TEXT("hkbKeyframeBonesModifier"), TEXT("ragdoll bodies while alive")}, {TEXT("hkbGetUpModifier"), TEXT("ragdoll bodies while alive")}, {TEXT("BSRagdollContactListenerModifier"), TEXT("ragdoll contacts while alive")},
			{TEXT("BSLookAtModifier"), TEXT("a look-at target (set by the engine)")}, {TEXT("BSDirectAtModifier"), TEXT("an aim target (set by the engine)")}, {TEXT("BSLimbIKModifier"), TEXT("limb ray casts")}, {TEXT("BSTweenerModifier"), TEXT("a root tween target")},
			{TEXT("hkbFootIkControlsModifier"), TEXT("foot IK gains (the gains are not run)")}, {TEXT("BSDecomposeVectorModifier"), TEXT("vector variables (quad values not kept)")}, {TEXT("hkbTransformVectorModifier"), TEXT("vector variables (quad values not kept)")}, {TEXT("BSPassByTargetTriggerModifier"), TEXT("vector variables (quad values not kept)")}};
		static const TSet<FString> Runs = {TEXT("hkbEvaluateExpressionModifier"), TEXT("hkbTimerModifier"), TEXT("BSTimerModifier"), TEXT("BSIsActiveModifier"), TEXT("BSEventEveryNEventsModifier"), TEXT("BSEventOnDeactivateModifier"),
			TEXT("BSEventOnFalseToTrueModifier"), TEXT("BSModifyOnceModifier"), TEXT("hkbEventsFromRangeModifier"), TEXT("hkbEventDrivenModifier"), TEXT("BSSpeedSamplerModifier"), TEXT("BSInterpValueModifier"),
			TEXT("hkbDampingModifier"), TEXT("hkbRotateCharacterModifier"), TEXT("hkbTwistModifier"), TEXT("hkbFootIkModifier"), TEXT("hkbModifierList"), TEXT("BSIStateManagerModifier"), TEXT("BSGetTimeStepModifier")};
		if (const FString* W = Waits.Find(M.Class)) Notes.FindOrAdd(FString::Printf(TEXT("modifier %s: read, waits for %s"), *M.Class, **W))++;
		else if (!Runs.Contains(M.Class)) Notes.FindOrAdd(TEXT("modifier ") + M.Class)++;
		return Out;
	};
	auto Trans = [&](int32 F, const FHkRef& Arr, TArray<FTrans>& Out)
	{
		const FHavok& B = *Files[F];
		for (const FHkRef& T : B.Items(C, Arr, TEXT("transitions")))
		{
			FTrans X;
			X.Event = Ev(F, B.Num(C, T, TEXT("eventId"))); X.To = int32(B.Num(C, T, TEXT("toStateId"))); X.Flags = int32(B.Num(C, T, TEXT("flags"))); X.Nested = int32(B.Num(C, T, TEXT("toNestedStateId"))); X.Priority = int32(B.Num(C, T, TEXT("priority")));   // hkbStateMachineTransitionInfo m_priority (Havok field)
			const FHkRef Cn = B.Ref(C, T, TEXT("condition"));
			X.bCond = Cn.Ok();
			if (X.bCond) X.Cond = Cn.Class + TEXT(": ") + (Cn.Class == TEXT("hkbExpressionCondition") ? B.Str(C, Cn, TEXT("expression")) : Cn.Class == TEXT("hkbStringCondition") ? B.Str(C, Cn, TEXT("conditionString")) : FString());
			const FHkRef E = B.Ref(C, T, TEXT("transition"));
			X.FromNested = int32(B.Num(C, T, TEXT("fromNestedStateId")));
			for (int32 k = 0; k < 2; ++k)                                         // triggerInterval / initiateInterval (hkbStateMachineTimeInterval, member names unproven): enter / exit events
				if (X.Flags & (1 << k))
				{
					const FHkRef Iv = B.Sub(C, T, k ? TEXT("initiateInterval") : TEXT("triggerInterval"));
					if (!Iv.Ok()) { Notes.FindOrAdd(TEXT("transition interval member not read (taken as open)"))++; continue; }
					X.IvOn[k] = Ev(F, B.Num(C, Iv, TEXT("enterEventId"))); X.IvOff[k] = Ev(F, B.Num(C, Iv, TEXT("exitEventId")));
					if (B.Num(C, Iv, TEXT("enterTime")) != 0 || B.Num(C, Iv, TEXT("exitTime")) != 0) Notes.FindOrAdd(TEXT("transition interval with times (only events run)"))++;
				}          // with FLAG_FROM_NESTED_STATE_ID_IS_VALID: taken only while the state's own machine is in it
			if (E.Class == TEXT("hkbBlendingTransitionEffect")) { X.Dur = float(B.Num(C, E, TEXT("duration"))); X.bSync = (int32(B.Num(C, E, TEXT("flags"))) & EnumOr(TEXT("hkbBlendingTransitionEffect"), TEXT("FLAG_SYNC"), 2)) != 0; }   // sync bit: the new state's clip starts at the old one's phase (OpenSky behavior-clips.md)
			else if (E.Ok()) Notes.FindOrAdd(TEXT("transition effect ") + E.Class)++;
			if (X.bCond && CondRuns(X.Cond)) { bool bOk = false; Eval(VarInit, CondText(X.Cond), bOk); if (!bOk) Notes.FindOrAdd(TEXT("condition not understood: ") + X.Cond.Left(100))++; }   // hkbExpressionCondition / hkbStringCondition: both hold expression text (the string ones read like "SpeedSampled >= 5.0")
			else if (X.bCond) Notes.FindOrAdd(TEXT("transition condition not run: ") + X.Cond.Left(60))++;
			Out.Add(X);
		}
	};
	Build = [&](int32 F, const FHkRef& O) -> int32
	{
		if (!O.Ok()) return -1;
		if (const int32* Have = Built.Find({F, O.At})) return *Have;
		const int32 Me = Nodes.AddDefaulted();
		Built.Add({F, O.At}, Me);
		const FHavok& B = *Files[F];
		FNode N; N.Class = O.Class; N.Name = B.Str(C, O, TEXT("name"));
		Binds(F, O, N.Bind);
		auto Pass = [&](const TCHAR* Member) { N.Kind = 5; N.Kids.Add(Build(F, B.Ref(C, O, Member))); };
		if (O.Class == TEXT("hkbClipGenerator"))
		{
			N.Kind = 1; N.Clip = Resolve(B.Str(C, O, TEXT("animationName")));
			N.Speed = B.Num(C, O, TEXT("playbackSpeed")); N.Start = B.Num(C, O, TEXT("startTime"));
			N.CropS = B.Num(C, O, TEXT("cropStartAmountLocalTime")); N.CropE = B.Num(C, O, TEXT("cropEndAmountLocalTime"));
			const int32 Md = int32(B.Num(C, O, TEXT("mode")));                     // ours: 0 single play, 1 loop, 2 user controlled, 3 ping-pong (by the exe's enum names)
			N.Mode = Md == EnumOr(TEXT("hkbClipGenerator"), TEXT("MODE_SINGLE_PLAY"), 0) ? 0 : Md == EnumOr(TEXT("hkbClipGenerator"), TEXT("MODE_USER_CONTROLLED"), 2) ? 2 : Md == EnumOr(TEXT("hkbClipGenerator"), TEXT("MODE_PING_PONG"), 3) ? 3 : 1;
			N.Enforced = B.Num(C, O, TEXT("enforcedDuration")); N.Frac = B.Num(C, O, TEXT("userControlledTimeFraction"));   // (OpenSky behavior-clips.md)
			for (const FHkRef& T : B.Items(C, B.Ref(C, O, TEXT("triggers")), TEXT("triggers")))   // hkbClipTriggerArray: events the clip sends at its own times, inside the crop window
			{
				const FHkMember* Em = C.Member(T.Class, TEXT("event"));                // hkbEventProperty, held in the trigger itself
				const FHkRef E = Em ? FHkRef{Em->Class, T.At + Em->Offset} : FHkRef();
				const float At = float(B.Num(C, T, TEXT("localTime"))); const bool bEnd = B.Num(C, T, TEXT("relativeToEndOfClip")) != 0;
				if (bEnd && At > 0) { Notes.FindOrAdd(TEXT("clip trigger past the clip's end (refused)"))++; continue; }   // an offset from the end is negative; positive names a time outside the clip (OpenSky behavior-clips.md)
				N.Trigs.Add({At, Ev(F, B.Num(C, E, TEXT("id"))), bEnd, B.Num(C, T, TEXT("acyclic")) != 0});
			}
		}
		else if (O.Class == TEXT("hkbStateMachine"))
		{
			N.Kind = 2; N.StartState = int32(B.Num(C, O, TEXT("startStateId"))); N.StartMode = int32(B.Num(C, O, TEXT("startStateMode")));
			if (N.StartMode == 1) { const int32 V = int32(B.Num(C, O, TEXT("syncVariableIndex"))); if (V >= 0 && V < VarMap[F].Num()) N.SyncVar = VarMap[F][V]; else Notes.FindOrAdd(TEXT("sync start mode with no sync variable"))++; }
			for (const FHkRef& S : B.Refs(C, O, TEXT("states")))
			{
				FState St; St.Id = int32(B.Num(C, S, TEXT("stateId"))); St.bOn = B.Num(C, S, TEXT("enable")) != 0; St.Prob = float(B.Num(C, S, TEXT("probability")));
				St.Node = Build(F, B.Ref(C, S, TEXT("generator")));
				Trans(F, B.Ref(C, S, TEXT("transitions")), St.Trans);
				for (const FHkRef& E : B.Items(C, B.Ref(C, S, TEXT("enterNotifyEvents")), TEXT("events"))) St.Enter.Add(Ev(F, B.Num(C, E, TEXT("id"))));   // hkbStateMachineEventPropertyArray
				for (const FHkRef& E : B.Items(C, B.Ref(C, S, TEXT("exitNotifyEvents")), TEXT("events"))) St.Exit.Add(Ev(F, B.Num(C, E, TEXT("id"))));
				N.States.Add(St);
			}
			Trans(F, B.Ref(C, O, TEXT("wildcardTransitions")), N.Wild);
			const TPair<int32*, const TCHAR*> MEv[] = {{&N.RetEv, TEXT("returnToPreviousStateEventId")}, {&N.RndEv, TEXT("randomTransitionEventId")}, {&N.HiEv, TEXT("transitionToNextHigherStateEventId")}, {&N.LoEv, TEXT("transitionToNextLowerStateEventId")}};
			for (const TPair<int32*, const TCHAR*>& M : MEv) *M.Key = C.Member(O.Class, M.Value) ? Ev(F, B.Num(C, O, M.Value)) : -1;   // machine events (-1 = none; a missing member would read 0 = event 0)
			N.bWrap = B.Num(C, O, TEXT("wrapAroundStateId")) != 0;
		}
		else if (O.Class == TEXT("hkbBlenderGenerator") || O.Class == TEXT("hkbPoseMatchingGenerator"))
		{
			N.Kind = 3; N.Param = B.Num(C, O, TEXT("blendParameter"));
			const int32 Fl = int32(B.Num(C, O, TEXT("flags")));                    // ours: 1 sync, 4 smooth weights, 8 keep zero-weight children, 16 parametric, 32 cyclic (by the exe's enum names)
			static const TPair<const TCHAR*, int32> Bits[] = {{TEXT("FLAG_SYNC"), 1}, {TEXT("FLAG_SMOOTH_GENERATOR_WEIGHTS"), 4}, {TEXT("FLAG_DONT_DEACTIVATE_CHILDREN_WITH_ZERO_WEIGHTS"), 8}, {TEXT("FLAG_PARAMETRIC_BLEND"), 16}, {TEXT("FLAG_IS_PARAMETRIC_BLEND_CYCLIC"), 32}};
			for (const TPair<const TCHAR*, int32>& Bt : Bits) if (Fl & EnumOr(TEXT("hkbBlenderGenerator"), Bt.Key, Bt.Value)) N.Flags |= Bt.Value;
			N.SyncKid = int32(B.Num(C, O, TEXT("indexOfSyncMasterChild"))); N.Lo = B.Num(C, O, TEXT("minCyclicBlendParameter")); N.Hi = B.Num(C, O, TEXT("maxCyclicBlendParameter"));
			N.RefT = B.Num(C, O, TEXT("referencePoseWeightThreshold"));            // a bone whose weights sum below it takes the reference pose for the rest (OpenSky behavior-clips.md; 0 / missing = off)
			for (const FHkRef& Ch : B.Refs(C, O, TEXT("children")))
			{
				N.Kids.Add(Build(F, B.Ref(C, Ch, TEXT("generator")))); N.Weights.Add(B.Num(C, Ch, TEXT("weight")));
				N.RootWt.Add(C.Member(Ch.Class, TEXT("worldFromModelWeight")) ? float(B.Num(C, Ch, TEXT("worldFromModelWeight"))) : 1.f);   // root travel weight (pose uses weight); missing member = 1
				TMap<FString, int32> Cb; TArray<float> PropW; Binds(F, Ch, Cb, &PropW); N.WeightVar.Add(Cb.Contains(TEXT("weight")) ? Cb[TEXT("weight")] : -1);
				TArray<float>& Bw = N.BoneW.AddDefaulted_GetRef();
				for (double V : B.Nums(C, B.Ref(C, Ch, TEXT("boneWeights")), TEXT("boneWeights"))) Bw.Add(float(V));
				if (PropW.Num()) Bw = PropW;                                         // bound to a character property: its bone weights (run in Visit, case 3)
			}
		}
		else if (O.Class == TEXT("hkbManualSelectorGenerator"))
		{
			N.Kind = 4; N.Selected = int32(B.Num(C, O, TEXT("selectedGeneratorIndex")));
			for (const FHkRef& G : B.Refs(C, O, TEXT("generators"))) N.Kids.Add(Build(F, G));
		}
		else if (O.Class == TEXT("hkbModifierGenerator"))
		{
			const FHkRef Md = B.Ref(C, O, TEXT("modifier"));
			TArray<FHkRef> Ms; if (Md.Class == TEXT("hkbModifierList")) Ms = B.Refs(C, Md, TEXT("modifiers")); else if (Md.Ok()) Ms.Add(Md);   // the list holds pointers (exe: TYPE_ARRAY of TYPE_POINTER)
			for (const FHkRef& M : Ms) if (M.Ok() && B.Num(C, M, TEXT("enable")) != 0) { FHkMod Rm = ReadMod(F, M, 0); if (!Rm.F.Contains(TEXT("@enable")) || Rm.F[TEXT("@enable")] != 0) N.Mods.Add(MoveTemp(Rm)); }
			Pass(TEXT("generator"));
		}
		else if (O.Class == TEXT("hkbReferencePoseGenerator")) N.Kind = 6;      // the skeleton's reference (rest) pose
		else if (O.Class == TEXT("BSCyclicBlendTransitionGenerator"))           // its blender, with fBlendParameter as the blender's parameter (OpenSky behavior-runtime.md: MT_Direction_Blend is
		{                                                                          // unbound, its wrapper binds Direction); freeze / cross-blend events not run (counted)
			Pass(TEXT("pBlenderGenerator"));
			const int32 Kd = N.Kids[0];
			if (Nodes.IsValidIndex(Kd) && Nodes[Kd].Kind == 3 && !Nodes[Kd].Bind.Contains(TEXT("blendParameter")))
			{ if (const int32* Bv = N.Bind.Find(TEXT("fBlendParameter"))) Nodes[Kd].Bind.Add(TEXT("blendParameter"), *Bv); else Nodes[Kd].Param = B.Num(C, O, TEXT("fBlendParameter")); }
			auto Pick = [&](const TCHAR* A, const TCHAR* Bn) { return C.Member(O.Class, A) ? A : Bn; };   // member names unproven (OpenSky spells them with m_): a missing one reads -1 / 0, counted
			const FHkRef Fz = B.Sub(C, O, Pick(TEXT("EventToFreezeBlendValue"), TEXT("m_EventToFreezeBlendValue"))), Cb = B.Sub(C, O, Pick(TEXT("EventToCrossBlend"), TEXT("m_EventToCrossBlend")));
			N.FreezeEv = Fz.Ok() ? Ev(F, B.Num(C, Fz, TEXT("id"))) : -1; N.CrossEv = Cb.Ok() ? Ev(F, B.Num(C, Cb, TEXT("id"))) : -1;
			N.CrossDur = B.Num(C, O, Pick(TEXT("fTransitionDuration"), TEXT("m_fTransitionDuration")));
			const int32 Cv = int32(B.Num(C, O, Pick(TEXT("eBlendCurve"), TEXT("m_eBlendCurve"))));   // ours: 0 smooth, 1 linear (by the exe's enum names); others counted, run smooth
			N.Curve = Cv == EnumOr(TEXT("hkbBlendCurveUtils"), TEXT("BLEND_CURVE_LINEAR"), 1) ? 1 : 0;
			if (Cv != EnumOr(TEXT("hkbBlendCurveUtils"), TEXT("BLEND_CURVE_SMOOTH"), 0) && !N.Curve) Notes.FindOrAdd(TEXT("BSCyclicBlendTransitionGenerator blend curve not smooth / linear (run smooth)"))++;
			if (!Fz.Ok() && !Cb.Ok()) Notes.FindOrAdd(TEXT("BSCyclicBlendTransitionGenerator freeze / cross-blend members not in the exe tables"))++;
		}
		else if (O.Class == TEXT("BSSynchronizedClipGenerator"))                 // a paired clip's half (OpenSky paired-animations.md): its clip, with the track prefix this state reads ("2_" = the partner's
		{                                                                          // tracks, "" = the plain ones), get-to-mark time, reorient flag; kept in Clip / Lo / Flags of this pass-through (member names unproven: counted when none read)
			Pass(TEXT("pClipGenerator"));
			auto Pick = [&](const TCHAR* A, const TCHAR* Bn) { const FHkMember* M = C.Member(O.Class, A); return M ? A : Bn; };
			N.Clip = B.Str(C, O, Pick(TEXT("SyncAnimPrefix"), TEXT("m_SyncAnimPrefix")));
			N.Lo = B.Num(C, O, Pick(TEXT("fGetToMarkTime"), TEXT("m_fGetToMarkTime")));
			N.Flags = B.Num(C, O, Pick(TEXT("bReorientSupportChar"), TEXT("m_bReorientSupportChar"))) != 0 ? 1 : 0;
			if (!C.Member(O.Class, TEXT("SyncAnimPrefix")) && !C.Member(O.Class, TEXT("m_SyncAnimPrefix"))) Notes.FindOrAdd(TEXT("BSSynchronizedClipGenerator prefix member not in the exe tables"))++;
		}
		else if (O.Class == TEXT("BSiStateTaggingGenerator")) { Pass(TEXT("pDefaultGenerator")); N.Tag = int32(B.Num(C, O, TEXT("iStateToSetAs"))); N.TagPri = int32(B.Num(C, O, TEXT("iPriority"))); }   // the graph's iState tag: highest priority wins (OpenSky actor-state-graph.md)
		else if (O.Class == TEXT("BSBoneSwitchGenerator"))                       // default generator, each child's pose replacing it on the bones its weights cover (OpenSky behavior-runtime.md): run as a
		{                                                                          // bone-weight blender, the default weighted 1 - (children's weights) per bone (member names unproven: counted when none read)
			N.Kind = 3; N.Kids.Add(Build(F, B.Ref(C, O, TEXT("pDefaultGenerator")))); N.Weights.Add(1); N.WeightVar.Add(-1); N.BoneW.AddDefaulted();
			for (const FHkRef& Ch : B.Refs(C, O, TEXT("ChildrenA")))
			{
				N.Kids.Add(Build(F, B.Ref(C, Ch, TEXT("pGenerator")))); N.Weights.Add(1); N.WeightVar.Add(-1);
				TMap<FString, int32> Cb; TArray<float> PropW; Binds(F, Ch, Cb, &PropW);
				TArray<float>& Bw = N.BoneW.AddDefaulted_GetRef(); for (double V : B.Nums(C, B.Ref(C, Ch, TEXT("spBoneWeight")), TEXT("boneWeights"))) Bw.Add(float(V));
				if (PropW.Num()) Bw = PropW;
			}
			int32 NB = 0; for (const TArray<float>& Bw : N.BoneW) NB = FMath::Max(NB, Bw.Num());
			if (NB == 0) { N.Kids.SetNum(1); N.Weights.SetNum(1); N.WeightVar.SetNum(1); N.BoneW.SetNum(1); }   // no child covers a bone: the default alone
			for (int32 i = 1; i < N.BoneW.Num(); ++i) if (N.BoneW[i].IsEmpty()) N.BoneW[i].Init(0.f, NB);   // a child with no weights replaces nothing
			N.BoneW[0].Init(1.f, NB); for (int32 i = 1; i < N.BoneW.Num(); ++i) for (int32 b = 0; b < N.BoneW[i].Num(); ++b) N.BoneW[0][b] = FMath::Max(0.f, N.BoneW[0][b] - N.BoneW[i][b]);
			if (N.Kids.Num() < 2) Notes.FindOrAdd(TEXT("BSBoneSwitchGenerator with no children read (default only)"))++;
		}
		else if (O.Class == TEXT("BSOffsetAnimationGenerator"))                  // default generator + the additive offset clip, its time set by where fOffsetVariable sits in the range (OpenSky behavior-runtime.md)
		{
			N.Kind = 7; N.Kids.Add(Build(F, B.Ref(C, O, TEXT("pDefaultGenerator")))); N.Kids.Add(Build(F, B.Ref(C, O, TEXT("pOffsetClipGenerator"))));
			N.Param = B.Num(C, O, TEXT("fOffsetVariable")); N.Lo = B.Num(C, O, TEXT("fOffsetRangeStart")); N.Hi = B.Num(C, O, TEXT("fOffsetRangeEnd"));
			if (!Nodes.IsValidIndex(N.Kids[1]) || Nodes[N.Kids[1]].Kind != 1) Notes.FindOrAdd(TEXT("BSOffsetAnimationGenerator offset not a clip (default only)"))++;
		}
		else if (O.Class == TEXT("hkbBehaviorReferenceGenerator")) { N.Kind = 5; N.Kids.Add(GraphRoot(CleanPath(Dir + B.Str(C, O, TEXT("behaviorName"))))); }
		else Notes.FindOrAdd(TEXT("not run: ") + O.Class)++;
		Nodes[Me] = MoveTemp(N);
		return Me;
	};
	Root = GraphRoot(CleanPath(Dir + Cf.Str(C, CS, TEXT("behaviorFilename"))));
	if (Root < 0) { Error = TEXT("behavior root not read"); return false; }
	{                                                                            // global wildcards, listed on every machine above their owner (shortcut: a node reached by two paths keeps its first)
		TArray<TPair<int32, int32>> Stack; TSet<int32> Seen; int32 Count = 0;
		TFunction<void(int32)> Down = [&](int32 K)
		{
			if (!Nodes.IsValidIndex(K) || Seen.Contains(K) || Stack.Num() > 64) return;
			Seen.Add(K);
			const FNode& N = Nodes[K];
			if (N.Kind == 2)
			{
				for (const FTrans& T : N.Wild) if (T.Flags & 1024)
					for (int32 a = 0; a < Stack.Num(); ++a)                          // each machine above, with the states that lead here
					{
						FGlobal& G = Globals.FindOrAdd(Stack[a].Key).AddDefaulted_GetRef(); G.Event = T.Event; G.T = T; ++Count;
						for (int32 b = a; b < Stack.Num(); ++b) G.Chain.Add(Stack[b]);
						G.Chain.Add({K, -1});                                    // the owner: its state is T.To
					}
				for (int32 s = 0; s < N.States.Num(); ++s) { Stack.Add({K, s}); Down(N.States[s].Node); Stack.Pop(); }
				return;
			}
			for (int32 Kid : N.Kids) Down(Kid);
		};
		Down(Root);
		UE_LOG(LogTemp, Verbose, TEXT("behavior %s: %d global wildcard links (run in Send)"), *Project, Count);
	}
	Notes.Add(FString::Printf(TEXT("files %d, nodes %d, events %d, variables %d"), Files.Num(), Nodes.Num(), EventNames.Num(), VarNames.Num()), 1);
	return true;
}

float FHkBehavior::Var(const FRun& R, const FNode& N, const TCHAR* Member, float Default) const
{
	const int32* V = N.Bind.Find(Member);
	return V && R.Vars.IsValidIndex(*V) ? R.Vars[*V] : Default;
}

int32 FHkBehavior::StateIndex(const FNode& N, int32 Id) const
{
	for (int32 i = 0; i < N.States.Num(); ++i) if (N.States[i].Id == Id) return i;
	return -1;
}

void FHkBehavior::Start(FRun& R, int32 Seed) const
{
	R = FRun(); R.Vars = VarInit; R.Rng.Initialize(Seed);
}

int32 FHkBehavior::VarIx(const FString& Name) const
{
	if (VarIndexFor != VarNames.Num())                         // built again when names were added; the first of equal names wins, as IndexOfByKey (FString keys: case-blind, as ==)
	{
		VarIndexFor = VarNames.Num(); VarIndex.Reset();
		for (int32 i = 0; i < VarNames.Num(); ++i) if (!VarIndex.Contains(VarNames[i])) VarIndex.Add(VarNames[i], i);
	}
	const int32* I = VarIndex.Find(Name);
	return I ? *I : INDEX_NONE;
}

void FHkBehavior::SetVar(FRun& R, const FString& Name, float V) const
{
	const int32 I = VarIx(Name);
	if (R.Vars.IsValidIndex(I)) R.Vars[I] = V;
}

void FHkBehavior::Enter(FRun& R, int32 Node) const     // a state machine's first visit: its start state
{
	const FNode& N = Nodes[Node];
	FSm S;
	if (N.StartMode == 2)                                  // START_STATE_MODE_RANDOM (exe enum): any enabled state
	{
		float Sum = 0; for (const FState& St : N.States) if (St.bOn) Sum += FMath::Max(0.f, St.Prob);   // drawn by m_probability (OpenSky behavior-state-machines.md; our own stream, not their LCG)
		float U = R.Rng.FRand() * Sum;
		for (int32 i = 0; i < N.States.Num() && S.Cur < 0; ++i) if (N.States[i].bOn && Sum > 0 && (U -= FMath::Max(0.f, N.States[i].Prob)) <= 0) S.Cur = i;
		if (S.Cur < 0) { TArray<int32> On; for (int32 i = 0; i < N.States.Num(); ++i) if (N.States[i].bOn) On.Add(i); if (On.Num()) S.Cur = On[R.Rng.RandHelper(On.Num())]; }   // no probabilities read: uniform, as before
	}
	if (int32 Id; R.NestedTo.RemoveAndCopyValue(Node, Id)) S.Cur = StateIndex(N, Id);
	if (S.Cur < 0 && N.StartMode == 1 && R.Vars.IsValidIndex(N.SyncVar)) S.Cur = StateIndex(N, int32(R.Vars[N.SyncVar]));   // sync: where its variable says (the horse's walk / sprint machine: iSync... variable, not its start id = sprint)
	if (S.Cur < 0) S.Cur = StateIndex(N, int32(Var(R, N, TEXT("startStateId"), float(N.StartState))));
	if (!N.States.IsValidIndex(S.Cur) || !N.States[S.Cur].bOn) { const int32 F = N.States.IndexOfByPredicate([](const FState& St) { return St.bOn; }); if (F >= 0) S.Cur = F; else if (!N.States.IsValidIndex(S.Cur) && N.States.Num()) S.Cur = 0; }   // missing / disabled start: the first enabled state (OpenSky behavior-state-machines.md); none enabled: as before
	if (N.States.IsValidIndex(S.Cur) && R.Vars.IsValidIndex(N.SyncVar)) R.Vars[N.SyncVar] = float(N.States[S.Cur].Id);
	if (N.States.IsValidIndex(S.Cur)) for (int32 X : N.States[S.Cur].Enter) if (X >= 0) R.Fired.Add(X);
	R.Sm.Add(Node, S);
}

void FHkBehavior::Inside(int32 Node, TSet<int32>& Machines, int32 Depth) const
{
	if (!Nodes.IsValidIndex(Node) || Depth > 64) return;
	const FNode& N = Nodes[Node];
	if (N.Kind == 2) { Machines.Add(Node); for (const FState& St : N.States) Inside(St.Node, Machines, Depth + 1); return; }
	for (int32 K : N.Kids) Inside(K, Machines, Depth + 1);
}

// A held cyclic blend parameter: the held value, or (cross-blend, e >= 0) the way from it to the live one, curve smooth 3c2 - 2c3 or linear,
// the shorter way round a cyclic axis of length Span. shortcut: the game crossfades two POSES (a copy of the blender runs on at the held
// value); this blends the parameter instead, so a direction blend turns through the in-between clips. Two blender copies if it shows.
static float HoldAt(const FHkBehavior::FRun::FHold& H, float Live, float Span)
{
	if (H.E < 0) return H.Held;
	float C = H.D > 0 ? FMath::Clamp(H.E / H.D, 0.f, 1.f) : 1.f;
	if (H.Curve == 0) C = 3 * C * C - 2 * C * C * C;
	float Dl = Live - H.Held;
	if (Span > 0) { Dl = FMath::Fmod(Dl, Span); if (Dl > Span / 2) Dl -= Span; else if (Dl < -Span / 2) Dl += Span; }
	return H.Held + Dl * C;
}

// knob DK_BLEND_RULES=0 (env only): the old blender (no reference-pose threshold, root travel = pose weight, zero-weight children
// stopped, followers forced onto the leader's phase every tick). On (OpenSky behavior-clips.md "Blending" / "Clip synchronization").
static bool BlendRules() { static const bool b = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_BLEND_RULES")) != TEXT("0"); return b; }
static int32 DelayedState(const FHkBehavior::FSm& S, bool bPrevOk)   // the state events and outputs see: during a DELAY_STATE_CHANGE (0x10, OpenSky flag map, unproven) blend, the old one; DK_SM_RULES=0: the new one
{
	static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SM_RULES")) != TEXT("0");
	return bOn && (S.TFlags & 0x10) && S.Fade < 1 && bPrevOk ? S.Prev : S.Cur;
}

void FHkBehavior::Visit(FRun& R, int32 Node, float W, const TArray<float>& Mask, float Dt, TFunctionRef<float(const FString&)> Duration, TArray<FClip>& Out, TSet<int32>& Now) const
{
	if (!Nodes.IsValidIndex(Node) || (W <= 1e-4f && !R.bKeep) || Now.Num() > 4096) return;   // bKeep: a blender child that runs at weight 0 (flag 0x8, sync master): time moves, no pose (Tick drops it)
	const FNode& N = Nodes[Node];
	switch (N.Kind)
	{
	case 1:
	{
		const bool bWas = R.Active.Contains(Node), bAgain = Now.Contains(Node);   // a clip reached twice in one tick (layers) moves on once
		Now.Add(Node);
		const float Tp = R.Time.FindRef(Node);
		const float D = Duration(N.Clip) - N.CropS - N.CropE;
		float Sp = Var(R, N, TEXT("playbackSpeed"), N.Speed);                      // (OpenSky behavior-clips.md) a speed near 0 becomes +-0.001; an enforced duration scales it to fit
		if (FMath::Abs(Sp) < 0.001f) Sp = Sp > 0 ? 0.001f : -0.001f;
		if (N.Enforced > 0 && D > 0) Sp *= D / N.Enforced;
		const float T0 = Var(R, N, TEXT("startTime"), N.Start);                    // a bound start time wins (1hm swings: attackIntroLength)
		float T = bAgain ? Tp : bWas ? Tp + Dt * Sp : T0;
		bool bForced = false;                                                      // put onto the leader's phase this tick: no root travel (it did not walk there)
		if (R.SyncPhase >= 0 && D > 0 && !bAgain)                                  // a synced blender's follower takes the leader's phase when more than 0.2% of a loop away (a child starting)
		{
			const float L = N.Mode == 3 ? 2 * D : D, Want = R.SyncPhase * L;
			if (!BlendRules()) { if (bWas) T = Want; }                                 // old: copied every tick
			else { float Df = FMath::Fmod(FMath::Abs(T - Want), L); Df = FMath::Min(Df, L - Df); if (!bWas || Df > 0.002f * L) { T = Want; bForced = true; } }
		}
		if (N.Mode == 2) T = D > 0 ? FMath::Clamp(Var(R, N, TEXT("userControlledTimeFraction"), N.Frac), 0.f, 1.f) * D : 0;
		const uint64 CycK = (1ull << 63) | uint64(Node);                           // the clip's cycles done (acyclic triggers fire on the first only)
		if (!bWas) R.ModS.Add(CycK, 0);
		if (D > 0)
		{
			if (N.Mode == 0 || N.Mode == 2) T = FMath::Clamp(T, 0.f, D);           // single play holds the end
			else { const float L = N.Mode == 3 ? 2 * D : D, Tw = FMath::Fmod(FMath::Fmod(T, L) + L, L); if (bWas && !bAgain && Tw < Tp && Sp > 0) R.ModS.FindOrAdd(CycK) += 1; T = Tw; }   // loop wraps; ping-pong runs 0..2D, played back from D
		}
		R.Time.Add(Node, T);
		const float To = N.Mode == 3 && T > D ? 2 * D - T : T, Tpo = N.Mode == 3 && Tp > D ? 2 * D - Tp : Tp;   // the clip time shown (ping-pong folded)
		auto Crossed = [&](float At, bool bClosed) { return !bWas ? (bClosed ? At >= T0 : At > T0) && At <= To : To >= Tpo ? At > Tpo && At <= To : At > Tpo || At <= To; };
		if (!bAgain && D > 0)                                                       // triggers passed since last tick (a loop that wrapped: both ends); the first tick: from the start time (kept closed, as before)
			for (const FNode::FTrig& Tg : N.Trigs)
			{
				const float At = Tg.bEnd ? D + Tg.At : Tg.At;
				if (Tg.Event >= 0 && (!Tg.bAcyclic || R.ModS.FindRef(CycK) == 0) && Crossed(At, true)) R.Fired.Add(Tg.Event);
			}
		if (!bAgain && D > 0 && R.SyncPhase < 0 && W > 1e-4f && NotesOf)                        // the animation's own annotations (OpenSky behavior-clips.md): always cyclic, in animation time (window start taken off,
			if (const TArray<TPair<float, FString>>* Ns = NotesOf(N.Clip))        // outside the window: cut away), the first tick closed; a synced follower raises none. A name the graph declares
				for (const TPair<float, FString>& Nt : *Ns)                       // is raised in it; every one goes to R.Notes for the engine (SoundPlay., CameraShake, Func. ...)
				{
					const float At = Nt.Key - N.CropS;
					if (At < 0 || At > D || !Crossed(At, true)) continue;
					R.Notes.Add({Nt.Value, W});
					const int32 E = EventNames.IndexOfByPredicate([&Nt](const FString& X) { return X.Equals(Nt.Value, ESearchCase::IgnoreCase); });
					if (E >= 0) R.Fired.Add(E);
				}
		Out.Add({N.Clip, N.CropS + To, W, Mask, Node});
		if (bForced) Out.Last().RootW = 0;
		break;
	}
	case 2:
	{
		if (!R.Sm.Contains(Node)) Enter(R, Node);
		else if (R.bRestart && R.Restart.Remove(Node)) { const int32 B0 = R.Fired.Num(); Enter(R, Node); R.Fired.SetNum(B0); }   // a restart: start state again, its enter events not raised a second time (unchecked)
		FSm S = R.Sm[Node];
		if (const int32* V = N.Bind.Find(TEXT("isActive")); V && R.Vars.IsValidIndex(*V)) { R.Vars[*V] = 1; Now.Add(Node); }   // output bindings (Now: so Tick sees it leave) on each update that reaches it (OpenSky behavior-state-machines.md)
		const int32 Shown = DelayedState(S, N.States.IsValidIndex(S.Prev));   // DELAY_STATE_CHANGE (0x10): the old state stays current until the blend ends
		if (const int32* V = N.Bind.Find(TEXT("currentStateId")); V && R.Vars.IsValidIndex(*V) && N.States.IsValidIndex(Shown)) R.Vars[*V] = float(N.States[Shown].Id);
		if (S.Fade < 1) S.Fade = S.Dur > 0 ? FMath::Min(1.f, S.Fade + Dt / S.Dur) : 1.f;
		if (S.Fade >= 1 && (S.TFlags & 0x10) && R.Vars.IsValidIndex(N.SyncVar) && N.States.IsValidIndex(S.Cur)) R.Vars[N.SyncVar] = float(N.States[S.Cur].Id);   // the delayed change lands
		R.Sm.Add(Node, S);
		if (S.Fade < 1 && N.States.IsValidIndex(S.Prev)) Visit(R, N.States[S.Prev].Node, W * (1 - S.Fade), Mask, Dt, Duration, Out, Now);
		if (N.States.IsValidIndex(S.Cur))
		{
			const float Sp0 = R.SyncPhase; int32 Src = -1;                         // a sync-bit transition just taken: the new state's clip takes the old clip's phase, once
			if (R.PhaseCopy.RemoveAndCopyValue(N.States[S.Cur].Node, Src) && Nodes.IsValidIndex(Src) && Sp0 < 0)
			{ const FNode& Cn = Nodes[Src]; const float L = (Duration(Cn.Clip) - Cn.CropS - Cn.CropE) * (Cn.Mode == 3 ? 2 : 1); if (L > 0) R.SyncPhase = FMath::Clamp(R.Time.FindRef(Src) / L, 0.f, 1.f); }
			Visit(R, N.States[S.Cur].Node, W * S.Fade, Mask, Dt, Duration, Out, Now);
			R.SyncPhase = Sp0;
		}
		break;
	}
	case 3:
	{
		const bool bRules = BlendRules();
		auto Kid = [&](int32 i, float Wi, const TArray<float>& M, float Dti, TArray<FClip>& O, bool bRun)   // one child: runs at weight 0 when the sync master or flag 0x8 (OpenSky behavior-clips.md);
		{                                                                          // its clips' root travel x the child's worldFromModelWeight
			const bool K0 = R.bKeep; R.bKeep = K0 || (bRules && (bRun || (N.Flags & 8)));
			const int32 From = O.Num();
			Visit(R, N.Kids[i], Wi, M, Dti, Duration, O, Now);
			R.bKeep = K0;
			if (bRules && N.RootWt.IsValidIndex(i) && N.RootWt[i] != 1.f) for (int32 k = From; k < O.Num(); ++k) O[k].RootW = (O[k].RootW < 0 ? O[k].Weight : O[k].RootW) * N.RootWt[i];
		};
		TArray<float> Wt;
		for (int32 i = 0; i < N.Kids.Num(); ++i) Wt.Add(N.WeightVar[i] >= 0 && R.Vars.IsValidIndex(N.WeightVar[i]) ? R.Vars[N.WeightVar[i]] : N.Weights[i]);
		if (!(N.Flags & 16)) for (float& X : Wt) { X = FMath::Clamp(X, 0.f, 1.f); if (N.Flags & 4) X = 3 * X * X - 2 * X * X * X; }   // a weight is clamped to 0..1; smooth flag: 3w2 - 2w3 each tick (OpenSky behavior-clips.md)
		if (N.Flags & 16)                                  // FLAG_PARAMETRIC_BLEND (exe enum): child weights are spots on a line, the parameter picks between the two around it (unchecked reading)
		{
			float P = Var(R, N, TEXT("blendParameter"), N.Param);
			if (FRun::FHold* H = R.Holds.Find(Node))                     // held by its BSCyclicBlendTransitionGenerator (Send case 5), or blending back to the live value
			{ P = HoldAt(*H, P, (N.Flags & 32) ? N.Hi - N.Lo : 0); H->bSeen = true; if (H->E >= 0 && (H->E += Dt) >= H->D) R.Holds.Remove(Node); }
			TArray<int32> Ord; for (int32 i = 0; i < Wt.Num(); ++i) Ord.Add(i);
			Ord.Sort([&Wt](int32 A, int32 B2) { return Wt[A] < Wt[B2]; });
			TArray<float> Use; Use.SetNumZeroed(Wt.Num());
			const float Span = N.Hi - N.Lo;
			if ((N.Flags & 32) && Span > 0) P = N.Lo + FMath::Fmod(FMath::Fmod(P - N.Lo, Span) + Span, Span);   // cyclic: the axis wraps from max back to min (Direction 0..1)
			if ((N.Flags & 32) && Span > 0 && Ord.Num() > 1 && (P > Wt[Ord.Last()] || P < Wt[Ord[0]]))   // between the last spot and the first one round the wrap
			{
				const float A0 = Wt[Ord.Last()], Gap = Wt[Ord[0]] + Span - A0, Pp = P < Wt[Ord[0]] ? P + Span : P, A = Gap > 0 ? (Pp - A0) / Gap : 0;
				Use[Ord.Last()] = 1 - A; Use[Ord[0]] = A;
			}
			else if (Ord.Num())
			{
				if (P <= Wt[Ord[0]]) Use[Ord[0]] = 1;
				else if (P >= Wt[Ord.Last()]) Use[Ord.Last()] = 1;
				else for (int32 k = 0; k + 1 < Ord.Num(); ++k)
					if (P >= Wt[Ord[k]] && P <= Wt[Ord[k + 1]]) { const float Sp = Wt[Ord[k + 1]] - Wt[Ord[k]]; const float A = Sp > 0 ? (P - Wt[Ord[k]]) / Sp : 0; Use[Ord[k]] = 1 - A; Use[Ord[k + 1]] = A; break; }
			}
			Wt = Use;
		}
		else if (N.BoneW.ContainsByPredicate([](const TArray<float>& Bw) { return Bw.Num() > 0; }))
		{                                                  // children with bone weights: each bone mixes only the children that move it (child weight x its bone weight, made to add to 1 per bone)
			int32 NB = 0; for (const TArray<float>& Bw : N.BoneW) NB = FMath::Max(NB, Bw.Num());
			TArray<float> Sum; Sum.SetNumZeroed(NB);
			auto F = [&](int32 i, int32 b) { const TArray<float>& Bw = N.BoneW[i]; return FMath::Max(0.f, Wt[i]) * (Bw.IsEmpty() || b >= Bw.Num() ? 1.f : Bw[b]); };
			for (int32 i = 0; i < N.Kids.Num(); ++i) for (int32 b = 0; b < NB; ++b) Sum[b] += F(i, b);
			const float T = bRules ? N.RefT : 0;                                   // referencePoseWeightThreshold: a bone summing s < T is normalised over T, the rest pose takes T - s
			auto Div = [&](int32 b) { return T > Sum[b] ? T : Sum[b]; };
			for (int32 i = 0; i < N.Kids.Num(); ++i)
			{
				TArray<float> M; M.SetNumZeroed(NB); float Any = 0;
				for (int32 b = 0; b < NB; ++b) { M[b] = (Div(b) > 0 ? F(i, b) / Div(b) : 0) * (b < Mask.Num() ? Mask[b] : 1.f); Any += M[b]; }
				if (Any > 0 || (bRules && (N.Flags & 8))) Kid(i, W, M, Dt, Out, false);
			}
			if (T > 0)
			{
				TArray<float> Rm; Rm.SetNumZeroed(NB); float Any = 0;
				for (int32 b = 0; b < NB; ++b) { Rm[b] = FMath::Max(0.f, T - Sum[b]) / T * (b < Mask.Num() ? Mask[b] : 1.f); Any += Rm[b]; }
				if (Any > 0) Out.Add({TEXT("@rest"), 0.f, W, Rm, Node});
			}
			break;
		}
		else
		{
			float Sum = 0; for (float& X : Wt) { X = FMath::Max(0.f, X); Sum += X; }
			const float T = bRules ? N.RefT : 0, Dv = T > Sum ? T : Sum;          // referencePoseWeightThreshold (see the bone-weight case)
			for (float& X : Wt) X = Dv > 0 ? X / Dv : 0;
			if (T > Sum) Out.Add({TEXT("@rest"), 0.f, W * (T - Sum) / T, Mask, Node});
		}
		if (((N.Flags & 1) || N.Kids.IsValidIndex(N.SyncKid)) && R.SyncPhase < 0 && N.Kids.Num() > 1)   // synced: one shared cycle (OpenSky behavior-clips.md "Clip synchronization"): the leader (sync
		{                                                                          // master, else the heaviest) runs at its loop over the weight-averaged loop; the others take its phase
			int32 Ld = N.Kids.IsValidIndex(N.SyncKid) ? N.SyncKid : 0;
			if (!N.Kids.IsValidIndex(N.SyncKid)) for (int32 i = 1; i < Wt.Num(); ++i) if (Wt[i] > Wt[Ld]) Ld = i;
			auto Loop = [&](int32 K) { if (!Nodes.IsValidIndex(K) || Nodes[K].Kind != 1) return 0.f; const FNode& Cn = Nodes[K]; return Duration(Cn.Clip) - Cn.CropS - Cn.CropE; };   // shortcut: only children that are clips count to the shared loop
			float Sh = 0, Ws = 0; for (int32 i = 0; i < Wt.Num(); ++i) if (const float L = Loop(N.Kids[i]); L > 0 && Wt[i] > 0) { Sh += Wt[i] * L; Ws += Wt[i]; }
			const float Shared = Ws > 0 && Sh > 0 ? Sh / Ws : 0, Ll = Loop(N.Kids[Ld]), Scale = Shared > 0 && Ll > 0 ? Ll / Shared : 1.f;
			TArray<FClip> Lead; Kid(Ld, W * Wt[Ld], Mask, Dt * Scale, Lead, N.Kids.IsValidIndex(N.SyncKid));   // the sync master runs at weight 0 too
			float Ph = -1;
			for (const FClip& Lc : Lead) if (const float L = Loop(Lc.Node); L > 0) { Ph = FMath::Clamp((Lc.Time - Nodes[Lc.Node].CropS) / L, 0.f, 1.f); break; }
			for (int32 i = 0; i < N.Kids.Num(); ++i)
				if (i == Ld) Out.Append(Lead);                                     // results stay in declared order
				else { const float Lf = Loop(N.Kids[i]); R.SyncPhase = Ph; Kid(i, W * Wt[i], Mask, bRules && Shared > 0 && Lf > 0 ? Dt * Lf / Shared : Dt, Out, false); R.SyncPhase = -1; }   // a follower plays at its own loop over the shared one, so it stays in phase without being forced
			break;
		}
		for (int32 i = 0; i < N.Kids.Num(); ++i) Kid(i, W * Wt[i], Mask, Dt, Out, false);
		break;
	}
	case 4:                                                                        // out of range: the reference pose (OpenSky behavior-runtime.md)
	{
		const int32 Sel = int32(Var(R, N, TEXT("selectedGeneratorIndex"), float(N.Selected)));
		if (N.Kids.IsValidIndex(Sel)) Visit(R, N.Kids[Sel], W, Mask, Dt, Duration, Out, Now); else Out.Add({TEXT("@rest"), 0.f, W, Mask, Node});
		break;
	}
	case 7:                                                                        // BSOffsetAnimationGenerator: the default, plus the offset clip held at the time the variable gives
	{
		if (N.Kids.Num() > 0) Visit(R, N.Kids[0], W, Mask, Dt, Duration, Out, Now);
		const int32 K = N.Kids.IsValidIndex(1) ? N.Kids[1] : -1;
		if (!Nodes.IsValidIndex(K) || Nodes[K].Kind != 1 || Now.Contains(K)) break;
		const FNode& Cn = Nodes[K]; const float D = Duration(Cn.Clip) - Cn.CropS - Cn.CropE, Sp = N.Hi - N.Lo;
		const float Fr = FMath::Abs(Sp) > 1e-6f ? FMath::Clamp((Var(R, N, TEXT("fOffsetVariable"), N.Param) - N.Lo) / Sp, 0.f, 1.f) : 0.f;
		Now.Add(K); R.Time.Add(K, Fr * FMath::Max(0.f, D));                       // shortcut: time = f x D (OpenSky starts at frame 1: D/(n-1) + (D - D/(n-1)) f; frame count not known here)
		if (D > 0) Out.Add({Cn.Clip, Cn.CropS + Fr * D, W, Mask, K});
		break;
	}
	case 5:
		if (N.Mods.Num() && !Now.Contains(Node))                       // its modifiers, before its generator (so variables they set count this tick); once per tick
		{
			const bool bOn = !R.Active.Contains(Node);
			Now.Add(Node);
			for (int32 m = 0; m < N.Mods.Num(); ++m) { const uint64 K = (uint64(Node) << 20) | (uint64(m) << 8); if (bOn) RunMod(R, K, N.Mods[m], 0, Dt); RunMod(R, K, N.Mods[m], 1, Dt); }
		}
		if (N.TagPri >= 0 && N.TagPri >= R.TagPri) { R.TagPri = N.TagPri; R.TagNode = Node; }   // BSiStateTaggingGenerator running (a blend-out too): highest priority wins; a tie: the last reached (the deeper one, as before; OpenSky keeps the first, no source either way)
		if (N.Class == TEXT("hkbBehaviorReferenceGenerator")) Now.Add(Node);   // kept so Tick can see it leave the path (its machines start again on the next reach)
		if (N.Kids.Num())
		{
			const int32 From = Out.Num();
			Visit(R, N.Kids[0], W, Mask, Dt, Duration, Out, Now);
			if (N.Class == TEXT("BSSynchronizedClipGenerator")) for (int32 i = From; i < Out.Num(); ++i) { Out[i].Prefix = N.Clip; Out[i].ToMark = N.Lo; Out[i].bReorient = N.Flags != 0; }   // a paired half: the world reads only the tracks with this prefix (2_ off)
		}
		break;
	case 6: Out.Add({TEXT("@rest"), 0.f, W, Mask, Node}); break;       // hkbReferencePoseGenerator: the rest pose at this weight (the world blends it in)
	default: break;
	}
}

void FHkBehavior::Tick(FRun& R, float Dt, TFunctionRef<float(const FString&)> Duration, TArray<FClip>& Out) const
{
	TSet<int32> Now;
	TArray<int32> Raised; for (int32 i = R.TickEnd; i < R.Fired.Num(); ++i) Raised.Add(R.Fired[i]);   // only what sends raised after the last tick (already sent through the graph)
	R.Fired.Reset(); R.Turn = 0; R.Poses.Reset(); R.Waits.Reset(); R.Notes.Reset(); R.TagPri = -1; R.TagNode = -1; R.SyncPhase = -1;
	const int32 OutFrom = Out.Num(); R.bKeep = false;
	Visit(R, Root, 1, TArray<float>(), Dt, Duration, Out, Now);
	for (int32 i = Out.Num() - 1; i >= OutFrom; --i) if (Out[i].Weight <= 1e-4f) Out.RemoveAt(i);   // children run at weight 0 (blender flag 0x8, sync master): time moved, no pose
	R.PhaseCopy.Reset();                                                       // sync-bit copies this Visit did not reach: dropped (the ones the sends below make wait for the next tick)
	TArray<int32> Left; for (int32 Was : R.Active) if (!Now.Contains(Was) && Nodes.IsValidIndex(Was)) Left.Add(Was);
	Left.Sort();                                                               // in node order, so a run is the same every time (OpenSky behavior-runtime.md: packfile order, not hash order)
	for (int32 Was : Left)
	{
		const FNode& N = Nodes[Was];
		if (N.Mods.Num()) Deactivated(R, Was);                                 // modifiers whose generator left the playing path
		if (const int32* V = N.Kind == 2 ? N.Bind.Find(TEXT("isActive")) : nullptr; V && R.Vars.IsValidIndex(*V)   // a machine that stopped: isActive false, unless a machine still running writes the same variable
			&& !Algo::AnyOf(Now, [&](int32 K) { const int32* W = Nodes.IsValidIndex(K) && Nodes[K].Kind == 2 ? Nodes[K].Bind.Find(TEXT("isActive")) : nullptr; return W && *W == *V; }))
			R.Vars[*V] = 0;
		if (R.bRefReset && N.Class == TEXT("hkbBehaviorReferenceGenerator") && N.Kids.Num()   // a behavior reference left the path: its machines start at their start state on the next reach
			&& !Now.Array().ContainsByPredicate([&](int32 K) { return Nodes.IsValidIndex(K) && Nodes[K].Kids.Num() && Nodes[K].Kids[0] == N.Kids[0]; }))   // (OpenSky behavior-clips.md: 1hm picks bow / sword stance on entering); not while another reference to that file plays
		{ TSet<int32> Ms; Inside(N.Kids[0], Ms); for (int32 M : Ms) R.Sm.Remove(M); }
	}
	if (Nodes.IsValidIndex(R.TagNode)) SetVar(R, TEXT("iState"), Var(R, Nodes[R.TagNode], TEXT("iStateToSetAs"), float(Nodes[R.TagNode].Tag)));   // the winning tag is the actor's iState; no tag: left as it is (OpenSky actor-state-graph.md, their exe read)
	for (auto It = R.Holds.CreateIterator(); It; ++It) { if (!It->Value.bSeen) It.RemoveCurrent(); else It->Value.bSeen = false; }   // a held blender that left the path lets go
	R.Active = MoveTemp(Now);
	const int32 Before = Raised.Num(); Raised.Append(R.Fired); R.Fired = Raised;
	const int32 From = FMath::Max(Before, R.Fired.Num() - 256);                 // event queue of 256: past it the oldest are dropped (OpenSky behavior-runtime.md)
	for (int32 i = From; i < R.Fired.Num() && i < From + 256; ++i) Send(R, Root, R.Fired[i]);   // clip triggers and the notify events they raise go through the graph after the pose (shortcut: the exe's order is unchecked)
	R.TickEnd = R.Fired.Num();
	R.Seen = R.Fired;                                                      // what modifiers that wait for events see next tick (shortcut: one tick late)
}

void FHkBehavior::Deactivated(FRun& R, int32 Node) const
{
	const FNode& N = Nodes[Node];
	for (int32 m = 0; m < N.Mods.Num(); ++m) RunMod(R, (uint64(Node) << 20) | (uint64(m) << 8), N.Mods[m], 2, 0);
}

// The modifier kinds' rules. Fields by the exe's names; what each does is read off its field names and Havok's enum names
// (no exe code): the shapes marked unchecked are not measured in the game yet. Key + slot = this modifier's state in the run.
void FHkBehavior::RunMod(FRun& R, uint64 Key, const FHkMod& M, int32 Phase, float Dt) const
{
	if (M.Class.IsEmpty()) return;
	if (Phase == 1 && M.Bind.Contains(TEXT("enable")) && M.In(R.Vars, TEXT("enable"), 1) == 0) return;   // the enable binding: off = no pose change, no outputs (OpenSky behavior-runtime.md "Bindings")
	auto In =[&](const TCHAR* Nm, float D = 0) { return M.In(R.Vars, Nm, D); };
	auto Out = [&](const TCHAR* Nm, float V) { if (const int32* B = M.Bind.Find(Nm)) if (R.Vars.IsValidIndex(*B)) R.Vars[*B] = V; };
	auto St = [&](int32 Slot) -> float& { return R.ModS.FindOrAdd(Key | uint64(Slot)); };
	auto Fire = [&](const TCHAR* EvName) { const int32* E = M.Ev.Find(EvName); if (E && *E >= 0) R.Fired.Add(*E); };
	auto SeenN = [&](const TCHAR* EvName) { const int32* E = M.Ev.Find(EvName); int32 n = 0; if (E && *E >= 0) for (int32 X : R.Seen) n += X == *E; return n; };
	const FString& K = M.Class;
	if (K == TEXT("hkbEvaluateExpressionModifier"))
		for (int32 i = 0; i < M.Exprs.Num() && Phase < 2; ++i)
		{
			const FHkMod::FExpr& E = M.Exprs[i]; bool bOk = true;
			const float V = Eval(R.Vars, E.Rhs, bOk);
			if (!bOk) continue;
			if (E.Var >= 0) { if (R.Vars.IsValidIndex(E.Var)) R.Vars[E.Var] = V; continue; }
			float& Was = St(i * 2); float& Sent = St(i * 2 + 1);
			if (Phase == 0) { Was = 0; Sent = 0; }
			const bool bTrue = V != 0;
			// ExpressionEventMode (exe enum): 0 send once, 1 on true, 2 on false -> true, 3 every frame once true (unchecked readings of the names)
			if ((E.Mode == 0 && bTrue && !Sent) || (E.Mode == 1 && bTrue) || (E.Mode == 2 && bTrue && !Was) || (E.Mode == 3 && (bTrue || Sent))) { R.Fired.Add(E.Event); Sent = 1; }
			Was = bTrue;
		}
	else if (K == TEXT("hkbTimerModifier") || K == TEXT("BSTimerModifier"))   // the alarm event alarmTimeSeconds after it turned on (BSTimerModifier resetAlarm: again and again)
	{
		float& T = St(0);
		if (Phase == 0) T = 0;
		if (Phase != 1) return;
		const float A = In(TEXT("alarmTimeSeconds")), Was = T; T += Dt;
		if (Was < A && T >= A) { Fire(TEXT("alarmEvent")); if (In(TEXT("resetAlarm")) != 0) T = 0; }
	}
	else if (K == TEXT("BSIsActiveModifier"))                              // bIsActiveN true while on, false when off (bInvertActiveN flips it): unchecked
		for (int32 i = 0; i < 5; ++i) { const FString A = FString::Printf(TEXT("bIsActive%d"), i); const bool bInv = M.F.FindRef(FString::Printf(TEXT("bInvertActive%d"), i)) != 0; Out(*A, float((Phase < 2) != bInv)); }
	else if (K == TEXT("BSEventEveryNEventsModifier"))                     // eventToSend every N eventToCheckFor (randomized between the minimum and N)
	{
		float& Cnt = St(0); float& Need = St(1);
		auto Roll = [&] { const int32 Hi = int32(In(TEXT("numberOfEventsBeforeSend"), 1)), Lo = int32(In(TEXT("minimumNumberOfEventsBeforeSend"), float(Hi))); Need = float(In(TEXT("randomizeNumberOfEvents")) != 0 ? R.Rng.RandRange(FMath::Min(Lo, Hi), Hi) : Hi); };
		if (Phase == 0) { Cnt = 0; Roll(); }
		if (Phase != 1) return;
		Cnt += SeenN(TEXT("eventToCheckFor"));
		if (Need > 0 && Cnt >= Need) { Fire(TEXT("eventToSend")); Cnt = 0; Roll(); }
	}
	else if (K == TEXT("BSEventOnDeactivateModifier")) { if (Phase == 2) Fire(TEXT("event")); }
	else if (K == TEXT("BSEventOnFalseToTrueModifier"))                    // EventToSendN when bVariableToTestN goes false -> true (slot off at turn-on: unchecked)
		for (int32 i = 1; i <= 3; ++i)
		{
			float& Last = St(i);
			if (Phase == 0) Last = 0;
			if (Phase != 1 || In(*FString::Printf(TEXT("bEnableEvent%d"), i)) == 0) continue;
			const float V = In(*FString::Printf(TEXT("bVariableToTest%d"), i));
			if (V != 0 && Last == 0) Fire(*FString::Printf(TEXT("EventToSend%d"), i));
			Last = V;
		}
	else if (K == TEXT("BSModifyOnceModifier"))                            // its on-activate modifier once when on, its on-deactivate one once when off
	{
		const int32 S = Phase == 0 ? 0 : Phase == 2 ? 1 : -1;
		if (M.Sub.IsValidIndex(S)) { RunMod(R, Key | 0x10 * (S + 1), M.Sub[S], 0, Dt); RunMod(R, Key | 0x10 * (S + 1), M.Sub[S], 1, Dt); RunMod(R, Key | 0x10 * (S + 1), M.Sub[S], 2, 0); }
	}
	else if (K == TEXT("hkbEventDrivenModifier"))                          // the wrapped modifier runs between its activate and deactivate events
	{
		float& On = St(0);
		if (!M.Sub.IsValidIndex(0)) return;
		const FHkMod& S = M.Sub[0]; const uint64 Sk = Key | 0x40;
		if (Phase == 0) { On = M.F.FindRef(TEXT("activeByDefault")) != 0; if (On) RunMod(R, Sk, S, 0, Dt); return; }
		if (Phase == 2) { if (On) RunMod(R, Sk, S, 2, 0); On = 0; return; }
		if (!On && SeenN(TEXT("activateEventId"))) { On = 1; RunMod(R, Sk, S, 0, Dt); }
		else if (On && SeenN(TEXT("deactivateEventId"))) { On = 0; RunMod(R, Sk, S, 2, 0); }
		if (On) RunMod(R, Sk, S, 1, Dt);
	}
	else if (K == TEXT("hkbEventsFromRangeModifier"))                      // the range inputValue falls in (upper bounds in order, from lowerBound): its event on entering / while in it
	{
		if (Phase != 1) { St(0) = -1; return; }
		const float V = In(TEXT("inputValue")); int32 At = -1;
		if (V >= In(TEXT("lowerBound"))) for (int32 i = 0; i < M.Ranges.Num(); ++i) if (V <= M.Ranges[i].Upper) { At = i; break; }
		float& Was = St(0);
		if (At >= 0 && M.Ranges[At].Event >= 0 && (M.Ranges[At].Mode == 1 || int32(Was) != At)) R.Fired.Add(M.Ranges[At].Event);   // EventRangeMode 0 on enter, 1 when in range (exe enum)
		Was = float(At);
	}
	else if (K == TEXT("hkbModifierList")) { for (int32 i = 0; i < M.Sub.Num(); ++i) RunMod(R, Key + (uint64(i + 1) << (40 + 4 * FMath::Min(5, int32(Key >> 60)))) + (1ull << 60), M.Sub[i], Phase, Dt); }   // in order (inner keys apart; depth in the top bits)
	else if (K == TEXT("BSGetTimeStepModifier")) { if (Phase == 1) Out(TEXT("timeStep"), Dt); }
	else if (K == TEXT("BSIStateManagerModifier"))                         // iStateVar = iStateToSetAs of the listed machine whose state is StateID
	{
		if (Phase != 1) return;
		for (const TMap<FString, float>& It : M.Items)
		{
			const float* Nd = It.Find(TEXT("@node")); if (!Nd) continue;
			const FSm* S = R.Sm.Find(int32(*Nd)); const FNode* Mn = Nodes.IsValidIndex(int32(*Nd)) ? &Nodes[int32(*Nd)] : nullptr;
			if (S && Mn && Mn->States.IsValidIndex(S->Cur) && Mn->States[S->Cur].Id == int32(It.FindRef(TEXT("StateID")))) Out(TEXT("iStateVar"), It.FindRef(TEXT("iStateToSetAs")));
		}
	}
	else if (K == TEXT("BSSpeedSamplerModifier")) { if (Phase == 1) Out(TEXT("speedOut"), In(TEXT("goalSpeed"))); }   // unchecked: the engine samples the actor's real speed; ours = the goal speed it is given
	else if (K == TEXT("BSInterpValueModifier"))                           // result eases from source to target by gain per second (unchecked shape)
	{
		float& V = St(0);
		if (Phase == 0) V = In(TEXT("source"));
		if (Phase != 1) return;
		V += (In(TEXT("target")) - V) * FMath::Clamp(In(TEXT("gain")) * Dt, 0.f, 1.f);
		Out(TEXT("result"), V);
	}
	else if (K == TEXT("hkbDampingModifier"))                              // PID on rawValue -> dampedValue with kP kI kD (unchecked shape); vector damping: the variables are floats here (not run)
	{
		float& D = St(0); float& Sum = St(1); float& Prev = St(2);
		if (Phase == 0) { D = In(TEXT("rawValue")); Sum = 0; Prev = 0; }
		if (Phase != 1 || In(TEXT("enableScalarDamping")) == 0 || Dt <= 0) return;
		const float E = In(TEXT("rawValue")) - D; Sum += E * Dt;
		D += (In(TEXT("kP")) * E + In(TEXT("kI")) * Sum + In(TEXT("kD")) * (E - Prev) / Dt) * Dt; Prev = E;
		Out(TEXT("dampedValue"), D);
	}
	else if (K == TEXT("hkbRotateCharacterModifier"))                      // turns the character degreesPerSecond x speedMultiplier (axisOfRotation read; up assumed: unchecked)
	{
		if (Phase != 1) return;
		const float Rate = In(TEXT("degreesPerSecond")) * In(TEXT("speedMultiplier"), 1);
		R.Turn += Rate; St(0) += Rate * Dt; Out(TEXT("angle"), St(0));
	}
	else if (K == TEXT("hkbTwistModifier") || K == TEXT("hkbFootIkModifier") || K == TEXT("BSLookAtModifier") || K == TEXT("BSDirectAtModifier") || K == TEXT("BSLimbIKModifier"))
	{
		if (Phase == 1) R.Poses.Add({&M, 1.f});                            // pose modifiers: the world applies them after the blend (FRun::Poses)
	}
	else if (Phase == 1) R.Waits.FindOrAdd(K)++;                           // ragdoll controls, get-up, keyframed bones, contacts, tweener: read, their input does not exist yet
}

// hkb expression maths (the text in hkbExpressionData / hkbExpressionCondition): numbers, variable names, unary ! and -,
// * /, + -, < > <= >= == !=, && ||, brackets, and the functions the game's graphs use: clamp(x, lo, hi), fabs / abs, max, min,
// cond(test, a, b). bOk = false on anything else or an unknown name. Precedence: the usual C order (unchecked against Havok's own).
float FHkBehavior::Eval(const TArray<float>& Vars, const FString& Expr, bool& bOk) const
{
	TArray<FString> Tk;
	for (int32 i = 0; i < Expr.Len();)
	{
		const TCHAR c = Expr[i];
		if (FChar::IsWhitespace(c)) { ++i; continue; }
		int32 j = i;
		if (FChar::IsAlnum(c) || c == '_' || c == '.') while (j < Expr.Len() && (FChar::IsAlnum(Expr[j]) || Expr[j] == '_' || Expr[j] == '.')) ++j;
		else if (i + 1 < Expr.Len() && FString(TEXT("== != <= >= && ||")).Contains(Expr.Mid(i, 2))) j = i + 2;
		else j = i + 1;
		Tk.Add(Expr.Mid(i, j - i)); i = j;
	}
	int32 P = 0; bOk = true;
	auto Is = [&](const TCHAR* S) { return Tk.IsValidIndex(P) && Tk[P] == S; };
	TFunction<float()> Or;
	TFunction<float()> Unary;
	auto Atom = [&]() -> float
	{
		if (!Tk.IsValidIndex(P)) { bOk = false; return 0; }
		const FString T = Tk[P++];
		if (T == TEXT("(")) { const float V = Or(); if (!Is(TEXT(")"))) bOk = false; else ++P; return V; }
		if (T.IsNumeric() || ((FChar::IsDigit(T[0]) || T[0] == '.') && T.Replace(TEXT("."), TEXT("")).IsNumeric())) return FCString::Atof(*T);   // also ".25"
		if (Is(TEXT("(")))                                                     // a function
		{
			++P; TArray<float> A;
			if (!Is(TEXT(")"))) for (;;) { A.Add(Or()); if (Is(TEXT(","))) { ++P; continue; } break; }
			if (!Is(TEXT(")"))) { bOk = false; return 0; } ++P;
			const FString F = T.ToLower();
			if (F == TEXT("clamp") && A.Num() == 3) return FMath::Clamp(A[0], A[1], A[2]);
			if ((F == TEXT("fabs") || F == TEXT("abs")) && A.Num() == 1) return FMath::Abs(A[0]);
			if (F == TEXT("max") && A.Num() == 2) return FMath::Max(A[0], A[1]);
			if (F == TEXT("min") && A.Num() == 2) return FMath::Min(A[0], A[1]);
			if (F == TEXT("cond") && A.Num() == 3) return A[0] != 0 ? A[1] : A[2];
			if (A.Num() == 1 && (F == TEXT("sind") || F == TEXT("cosd") || F == TEXT("sin") || F == TEXT("cos") || F == TEXT("sqrt")))   // sind / cosd: degrees (by the name: unchecked)
				return F == TEXT("sind") ? FMath::Sin(FMath::DegreesToRadians(A[0])) : F == TEXT("cosd") ? FMath::Cos(FMath::DegreesToRadians(A[0])) : F == TEXT("sin") ? FMath::Sin(A[0]) : F == TEXT("cos") ? FMath::Cos(A[0]) : FMath::Sqrt(FMath::Max(0.f, A[0]));
			bOk = false; return 0;
		}
		const int32 I = VarIx(T);
		if (!Vars.IsValidIndex(I)) { bOk = false; return 0; }
		return Vars[I];
	};
	Unary = [&]() -> float { if (Is(TEXT("!"))) { ++P; return float(Unary() == 0); } if (Is(TEXT("-"))) { ++P; return -Unary(); } return Atom(); };
	auto Mul = [&]() -> float { float V = Unary(); while (Is(TEXT("*")) || Is(TEXT("/")) || Is(TEXT("%"))) { const TCHAR Op = Tk[P][0]; ++P; const float B2 = Unary(); V = Op == '/' ? (B2 != 0 ? V / B2 : 0) : Op == '%' ? (B2 != 0 ? FMath::Fmod(V, B2) : 0) : V * B2; } return V; };
	auto Add = [&]() -> float { float V = Mul(); while (Is(TEXT("+")) || Is(TEXT("-"))) { const bool bS = Is(TEXT("-")); ++P; const float B2 = Mul(); V = bS ? V - B2 : V + B2; } return V; };
	auto Cmp = [&]() -> float
	{
		const float A = Add();
		if (!Tk.IsValidIndex(P)) return A;
		const FString O = Tk[P];
		if (O != TEXT("==") && O != TEXT("!=") && O != TEXT("<") && O != TEXT(">") && O != TEXT("<=") && O != TEXT(">=")) return A;
		++P; const float B2 = Add();
		return float(O == TEXT("==") ? A == B2 : O == TEXT("!=") ? A != B2 : O == TEXT("<") ? A < B2 : O == TEXT(">") ? A > B2 : O == TEXT("<=") ? A <= B2 : A >= B2);
	};
	auto And = [&]() -> float { float V = Cmp(); while (Is(TEXT("&&"))) { ++P; const float B2 = Cmp(); V = float(V != 0 && B2 != 0); } return V; };
	Or = [&]() -> float { float V = And(); while (Is(TEXT("||"))) { ++P; const float B2 = And(); V = float(V != 0 || B2 != 0); } return V; };
	const float V = Or();
	if (P != Tk.Num()) bOk = false;
	return bOk ? V : 0;
}

// Condition text (hkbExpressionCondition): the expression maths of Eval, true when not 0.
bool FHkBehavior::Check(const FRun& R, const FString& Expr, bool& bOk) const
{
	const float V = Eval(R.Vars, Expr, bOk);
	return bOk && V != 0;
}

// An event goes down the playing path; the first state machine with a matching transition (its current state's, then its
// wildcards) takes it. Order parent-first (unchecked: the exe decides). Conditions: expression text is run (Check); other condition kinds are not taken.
int32 FHkBehavior::Send(FRun& R, int32 Node, int32 E) const
{
	if (!Nodes.IsValidIndex(Node)) return 0;
	const FNode& N = Nodes[Node];
	switch (N.Kind)
	{
	case 2:
	{
		if (!R.Sm.Contains(Node)) Enter(R, Node);                     // a state just entered this tick: its machine starts now, so a second event in the same tick reaches it
		else if (R.bRestart && R.Restart.Remove(Node)) { const int32 B0 = R.Fired.Num(); Enter(R, Node); R.Fired.SetNum(B0); }   // as in Visit
		const FSm* Sp = R.Sm.Find(Node);
		if (!Sp || !N.States.IsValidIndex(Sp->Cur)) return 0;
		FSm S = *Sp;
		// Of the transitions that can fire, the highest priority wins; tie: own state's beats wildcard, then array order (OpenSky behavior-state-machines.md)
		const FTrans* Best = nullptr; int32 BestTo = -1;
		auto Below = [&](int32 K, int32 Kind) { for (int32 d = 0; Nodes.IsValidIndex(K) && d < 64; ++d) { if (Nodes[K].Kind == Kind) return K; if (Nodes[K].Kids.IsEmpty()) break; K = Nodes[K].Kids[0]; } return -1; };   // shortcut: the first child down, as NestedTo below
		static const bool bIv = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SM_INTERVALS")) != TEXT("0");   // knob DK_SM_INTERVALS=0 (env only): intervals ignored (always open)
		if (bIv) for (const TArray<FTrans>* Ts : {&N.States[S.Cur].Trans, &N.Wild})   // trigger / initiate intervals (flags 0x1 / 0x2, OpenSky flag map): open on the enter event, closed on the exit event
			for (const FTrans& T : *Ts) for (int32 k = 0; k < 2; ++k)
				if (T.Flags & (1 << k)) { const uint64 Key = uint64(UPTRINT(&T.IvOn[k])); if (E == T.IvOn[k]) R.IvOpen.Add(Key); else if (E == T.IvOff[k]) R.IvOpen.Remove(Key); }
		auto Pick = [&](const TArray<FTrans>& Ts, TArray<TPair<const FTrans*, int32>>* All = nullptr)   // All: every transition that could fire on any event (random transition), not 0x80 DISALLOW_RANDOM
		{
			for (const FTrans& T : Ts)
			{
				if (All && (T.Flags & 0x80)) continue;
				if (bIv && T.Event == E && (T.Flags & 3))                  // a used interval must be open (no enter event read: open)
				{
					bool bShut = false;
					for (int32 k = 0; k < 2; ++k) if ((T.Flags & (1 << k)) && T.IvOn[k] >= 0 && !R.IvOpen.Contains(uint64(UPTRINT(&T.IvOn[k])))) bShut = true;
					if (bShut) continue;
				}
				if ((!All && T.Event != E) || (T.Flags & 32)) continue;   // 32 = FLAG_DISABLED (exe enum)
				bool bOk = !T.bCond || (T.Flags & 256);                   // 256 = FLAG_DISABLE_CONDITION (exe enum): the condition is ignored
				if (T.bCond && CondRuns(T.Cond) && !Check(R, CondText(T.Cond), bOk)) continue;
				if (!bOk) continue;                                    // condition kind or text not read: not taken
				const int32 To = StateIndex(N, T.To);
				static const bool bSm6 = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SM_RULES")) != TEXT("0");   // knob DK_SM_RULES=0 (env only): the old rule (any target but the current one)
				if (To < 0 || (bSm6 ? !N.States[To].bOn || (To == S.Cur && !(T.Flags & 0x200)) : To == S.Cur)) continue;   // an enabled target; 0x200 ALLOW_SELF_TRANSITION (OpenSky flag map, unproven here) re-enters the current state
				if (bSm6 && (T.Flags & 0x1000))                            // 0x1000 FROM_NESTED_STATE_ID_IS_VALID (OpenSky flag map, unproven): only while the current state's machine is in fromNestedStateId
				{
					const int32 K = Below(N.States[S.Cur].Node, 2); const FSm* Ns = K >= 0 ? R.Sm.Find(K) : nullptr;
					if (!Ns || !Nodes[K].States.IsValidIndex(Ns->Cur) || Nodes[K].States[Ns->Cur].Id != T.FromNested) continue;
				}
				if (All) { All->Add({&T, To}); continue; }
				if (!Best || T.Priority > Best->Priority) { Best = &T; BestTo = To; }   // strict >: the earlier one keeps a tie
			}
		};
		auto Take = [&](const TArray<FTrans>& Ts, bool bPick = true)    // bPick false: Best / BestTo already set (machine events)
		{
			if (bPick) { Pick(Ts); Pick(N.Wild); }
			if (Best)
			{
				const FTrans& T = *Best; const int32 To = BestTo;
				static const bool bInt = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SM_RULES")) != TEXT("0");
				if (bInt && bPick && S.Fade < 1 && ((S.TFlags & 4) || T.Priority < S.TPri)) return false;   // a running blend refuses: 0x4 UNINTERRUPTIBLE_WHILE_PLAYING (OpenSky flag map, unproven) or a lower priority
				if (R.bRestart)
				{
					Inside(N.States[To].Node, R.Restart);
					if (T.Flags & 8192)                                    // FLAG_TO_NESTED_STATE_ID_IS_VALID (exe enum): the state's own machine starts at toNestedStateId
						for (int32 K = N.States[To].Node, d = 0; Nodes.IsValidIndex(K) && d < 64; ++d)
						{
							if (Nodes[K].Kind == 2) { R.NestedTo.Add(K, T.Nested); break; }
							if (Nodes[K].Kids.IsEmpty()) break;
							K = Nodes[K].Kids[0];                              // shortcut: the first child down (modifier generators have one)
						}
				}
				for (const FTrans& X : N.States[To].Trans) for (int32 k = 0; k < 2; ++k) R.IvOpen.Remove(uint64(UPTRINT(&X.IvOn[k])));   // the new state's intervals start shut
				for (int32 X : N.States[S.Cur].Exit) if (X >= 0) R.Fired.Add(X);   // notify events: raised like any other (unchecked: same tick)
				for (int32 X : N.States[To].Enter) if (X >= 0) R.Fired.Add(X);
				if (T.bSync && BlendRules()) if (const int32 K = Below(N.States[S.Cur].Node, 1); K >= 0) R.PhaseCopy.Add(N.States[To].Node, K);   // sync bit: Visit copies this clip's phase once
				S.Prev = S.Cur; S.Cur = To; S.Dur = T.Dur; S.Fade = T.Dur > 0 ? 0.f : 1.f; S.TFlags = T.Flags; S.TPri = T.Priority;
				if (R.Vars.IsValidIndex(N.SyncVar) && DelayedState(S, N.States.IsValidIndex(S.Prev)) == S.Cur) R.Vars[N.SyncVar] = float(N.States[To].Id);   // a delayed change writes it when its blend ends (Visit)
				R.Sm.Add(Node, S);
				return true;
			}
			return false;
		};
		const int32 Was = S.Cur;                                       // every active machine gets the event, not only the first that takes it (seen: SneakStart taken
		int32 Took = Take(N.States[DelayedState(S, N.States.IsValidIndex(S.Prev))].Trans);                    // own + wildcards, best priority (Pick)   // above left the locomotion machine walking); the state it was in gets it too
		if (!Took) if (const TArray<FGlobal>* Gs = Globals.Find(Node))         // a global wildcard below: every machine on the way switches to the state leading to it
			for (const FGlobal& G : *Gs)
			{
				if (G.Event != E || (G.T.Flags & 32)) continue;
				if (G.T.bCond && !(G.T.Flags & 256)) { bool bOk = false; if (!CondRuns(G.T.Cond) || !Check(R, CondText(G.T.Cond), bOk) || !bOk) continue; }   // its own condition (expression / string text; others not taken)
				const FNode& Own = Nodes[G.Chain.Last().Key]; const int32 To = StateIndex(Own, G.T.To);
				if (To < 0) continue;
				for (const TPair<int32, int32>& C : G.Chain)
				{
					const FNode& M = Nodes[C.Key]; const int32 St = C.Value >= 0 ? C.Value : To;
					FSm X; if (const FSm* Old = R.Sm.Find(C.Key)) X = *Old;
					if (X.Cur == St) continue;
					if (M.States.IsValidIndex(X.Cur)) for (int32 Ex : M.States[X.Cur].Exit) if (Ex >= 0) R.Fired.Add(Ex);
					for (int32 En : M.States[St].Enter) if (En >= 0) R.Fired.Add(En);
					if (G.T.bSync && BlendRules() && M.States.IsValidIndex(X.Cur)) if (const int32 K = Below(M.States[X.Cur].Node, 1); K >= 0) R.PhaseCopy.Add(M.States[St].Node, K);
					X.Prev = M.States.IsValidIndex(X.Cur) ? X.Cur : -1; X.Cur = St; X.Dur = G.T.Dur; X.Fade = G.T.Dur > 0 && X.Prev >= 0 ? 0.f : 1.f; X.TFlags = G.T.Flags; X.TPri = G.T.Priority;
					R.Sm.Add(C.Key, X);
					if (R.Vars.IsValidIndex(M.SyncVar)) R.Vars[M.SyncVar] = float(M.States[St].Id);
				}
				return 1;                                                      // the new path holds the event's target already
			}
		static const bool bMe = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SM_RULES")) != TEXT("0");
		if (!Took && bMe && E >= 0 && (E == N.RetEv || E == N.HiEv || E == N.LoEv || E == N.RndEv))   // machine events, only when no transition fired (OpenSky behavior-state-machines.md)
		{
			FTrans Cut; int32 To = -1;                                   // return / next: no effect (a cut)
			if (E == N.RetEv) { if (N.States.IsValidIndex(S.Prev) && S.Prev != S.Cur && N.States[S.Prev].bOn) To = S.Prev; }   // shortcut: DISALLOW_RETURN_TO_PREVIOUS_STATE (0x40, never set in vanilla) not kept per step
			else if (E == N.RndEv)                                             // one of the transitions that could fire, by the target's m_probability (R.Rng, not OpenSky's LCG)
			{
				TArray<TPair<const FTrans*, int32>> All; Pick(N.States[S.Cur].Trans, &All); Pick(N.Wild, &All);
				float Sum = 0; for (const TPair<const FTrans*, int32>& A : All) Sum += FMath::Max(0.f, N.States[A.Value].Prob);
				float U = R.Rng.FRand() * Sum;
				for (const TPair<const FTrans*, int32>& A : All) if (Sum > 0 && (U -= FMath::Max(0.f, N.States[A.Value].Prob)) <= 0) { Best = A.Key; BestTo = A.Value; break; }
			}
			else                                                               // next higher / lower state id, wrapping when wrapAroundStateId is set
			{
				TArray<int32> Ord; for (int32 i = 0; i < N.States.Num(); ++i) if (N.States[i].bOn || i == S.Cur) Ord.Add(i);
				Ord.Sort([&N](int32 A, int32 B2) { return N.States[A].Id < N.States[B2].Id; });
				const int32 At = Ord.IndexOfByKey(S.Cur), Nx = At + (E == N.HiEv ? 1 : -1);
				if (Ord.IsValidIndex(Nx)) To = Ord[Nx]; else if (N.bWrap && Ord.Num() > 1) To = Ord[(Nx + Ord.Num()) % Ord.Num()];
			}
			if (To >= 0 && To != S.Cur) { Best = &Cut; BestTo = To; }
			if (Best) Took = Take(N.States[S.Cur].Trans, false);
		}
		return Took + Send(R, N.States[Was].Node, E);
	}
	case 3: { int32 Got = 0; for (int32 K : N.Kids) Got += Send(R, K, E); return Got; }
	case 4: { const int32 Sel = int32(Var(R, N, TEXT("selectedGeneratorIndex"), float(N.Selected))); return N.Kids.IsValidIndex(Sel) ? Send(R, N.Kids[Sel], E) : 0; }
	case 5:
	{
		static const bool bHolds = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_CYCLIC_HOLD")) != TEXT("0");   // knob DK_CYCLIC_HOLD=0 (env only): no freeze / cross-blend
		if (bHolds && N.Kids.Num() && E >= 0 && (E == N.FreezeEv || E == N.CrossEv) && Nodes.IsValidIndex(N.Kids[0]))   // BSCyclicBlendTransitionGenerator (OpenSky behavior-runtime.md): freeze holds its blender's
		{                                                                          // parameter; cross-blend (only while held or blending) frees it over CrossDur; a repeat mid-blend: elapsed e -> d - e
			const FNode& Bl = Nodes[N.Kids[0]];
			FRun::FHold* H = R.Holds.Find(N.Kids[0]);
			const float Live = Var(R, Bl, TEXT("blendParameter"), Bl.Param);
			if (E == N.FreezeEv) { const float At = H ? HoldAt(*H, Live, (Bl.Flags & 32) ? Bl.Hi - Bl.Lo : 0) : Live; R.Holds.Add(N.Kids[0], {At, -1.f, N.CrossDur, N.Curve, true}); }   // a freeze mid-blend holds where the blend is
			else if (H) H->E = H->E < 0 ? 0.f : FMath::Max(0.f, H->D - H->E);
		}
		return N.Kids.Num() ? Send(R, N.Kids[0], E) : 0;
	}
	default: return 0;
	}
}

int32 FHkBehavior::Event(FRun& R, const FString& Name) const
{
	const int32 E = EventNames.IndexOfByPredicate([&Name](const FString& X) { return X.Equals(Name, ESearchCase::IgnoreCase); });
	if (E < 0) return 0;
	const int32 B0 = R.Fired.Num(), Took = Send(R, Root, E);
	for (int32 i = B0; i < R.Fired.Num() && i < B0 + 64; ++i) Send(R, Root, R.Fired[i]);   // the notify events it raised go through the graph too (and stay in Fired for the caller)
	return Took;
}

// The engine's writes before a graph step (OpenSky locomotion-graph.md + actor-state-graph.md): the variables, then the events for
// what changed, in one fixed order. Names the graph does not declare are skipped (SetVar / Event by name). One rule for the player
// and every NPC; the caller fills D from its own state. SpeedSampled is not written (the graph's speed sampler makes it).
void FHkBehavior::Drive(FRun& R, const FDrive& D) const
{
	const FDrive Was = R.bDriven ? R.Driven : D;
	const bool bMove = D.Speed > 0, bWasMove = Was.Speed > 0;
	SetVar(R, TEXT("Speed"), D.Speed); SetVar(R, TEXT("Direction"), D.Direction); SetVar(R, TEXT("TurnDelta"), D.TurnDelta);   // Direction: turn fraction clockwise, 0..1; TurnDelta: deg/s, + left
	SetVar(R, TEXT("IsSprinting"), D.bSprint); SetVar(R, TEXT("IsSneaking"), D.bSneak); SetVar(R, TEXT("iIsInSneak"), D.bSneak);
	SetVar(R, TEXT("bInJumpState"), !D.bGround && !D.bSwim); SetVar(R, TEXT("bInSwimState"), D.bSwim);
	if (D.WalkSpeed > 0) SetVar(R, TEXT("SpeedWalk"), D.WalkSpeed);
	if (D.RunSpeed > 0) SetVar(R, TEXT("SpeedRun"), D.RunSpeed);
	SetVar(R, TEXT("bHeadTracking"), D.bHeadTrack); SetVar(R, TEXT("Pitch"), D.Pitch);
	SetVar(R, TEXT("camerafromx"), D.Camera.X); SetVar(R, TEXT("camerafromy"), D.Camera.Y); SetVar(R, TEXT("camerafromz"), D.Camera.Z);   // shortcut: TargetLocation is a quad variable (our variables are floats): not written
	SetVar(R, TEXT("bSprintOK"), D.bSprintOK); SetVar(R, TEXT("iWantBlock"), D.bBlock);
	SetVar(R, TEXT("bWantCastLeft"), D.bCastL); SetVar(R, TEXT("bWantCastRight"), D.bCastR); SetVar(R, TEXT("bWantCastVoice"), D.bVoice);
	SetVar(R, TEXT("IsInCastState"), D.bCastL || D.bCastR);
	SetVar(R, TEXT("iRightHandEquipped"), D.bDrawn ? D.RightType : 0); SetVar(R, TEXT("iLeftHandEquipped"), D.bDrawn ? D.LeftType : 0);   // sheathed: the unarmed child
	SetVar(R, TEXT("IsBeastRace"), D.bBeast); SetVar(R, TEXT("iGetUpType"), D.bSwim ? 2 : 1); SetVar(R, TEXT("weapAdj"), D.Weight / 100.f);
	SetVar(R, TEXT("iCombatStance"), D.bDrawn); SetVar(R, TEXT("bIsRiding"), D.bRiding);   // bIsRiding: the player sits on a mount (OpenSky actor-state-graph.md)
	SetVar(R, TEXT("IsNPC"), !D.bPlayer); SetVar(R, TEXT("IsFirstPerson"), D.bFirstPerson);   // actor-graphs.md: NPC graphs get IsNPC; locomotion-graph.md: IsFirstPerson per instance (true on the 1st-person graph)
	if (D.bPlayer) { SetVar(R, TEXT("attackPowerStartTime"), 0.3666667f); SetVar(R, TEXT("attackIntroLength"), 0); SetVar(R, TEXT("attackComboStartFraction"), 0.5f); }   // the player's fixed values (measured by OpenSky in the game); NPCs keep the graph's
	R.Driven = D;
	if (!R.bDriven) { R.bDriven = true; return; }                             // the first step only sets the variables (a fresh controller: no fall, no landing)
	if (!D.bEdges) return;                                                     // the caller sends its own edge events (player moveStart / Sprint / Sneak, NPC moveStart retry): variables only, no doubles
	auto Edge = [&](bool bNow, bool bThen, const TCHAR* On, const TCHAR* Off) { if (bNow != bThen) Event(R, bNow ? On : Off); };
	Edge(bMove, bWasMove, TEXT("moveStart"), TEXT("moveStop"));
	Edge(D.bSprint, Was.bSprint, TEXT("SprintStart"), TEXT("SprintStop"));
	Edge(D.bSneak, Was.bSneak, TEXT("SneakStart"), TEXT("SneakStop"));
	Edge(D.bSwim, Was.bSwim, TEXT("SwimStart"), TEXT("SwimStop"));
	if (Was.bGround && !D.bGround && !D.bSwim) Event(R, D.bUp ? TEXT("JumpUp") : TEXT("JumpFall"));
	if (!Was.bGround && D.bGround && !D.bSwim) Event(R, TEXT("JumpLand"));
	Edge(D.bDrawn, Was.bDrawn, TEXT("combatStanceStart"), TEXT("combatStanceStop"));   // the horse graphs' StandingIdleBehavior (actor-state-graph.md "iCombatStance")
}

// What the graph holds now, as an FDrive: a caller starts from this and changes only what it knows, so Drive writes the rest back
// unchanged (no defaults over values other code set: weapon / cast poses). Undeclared names read the FDrive defaults.
FHkBehavior::FDrive FHkBehavior::Current(const FRun& R) const
{
	FDrive D; const FDrive Df;
	auto B = [&](const TCHAR* V, bool bDf) { return GetVar(R, V, bDf ? 1.f : 0.f) != 0; };
	D.Speed = GetVar(R, TEXT("Speed"), 0); D.Direction = GetVar(R, TEXT("Direction"), 0); D.TurnDelta = GetVar(R, TEXT("TurnDelta"), 0); D.Pitch = GetVar(R, TEXT("Pitch"), 0);
	D.Weight = GetVar(R, TEXT("weapAdj"), Df.Weight / 100.f) * 100.f; D.WalkSpeed = GetVar(R, TEXT("SpeedWalk"), 0); D.RunSpeed = GetVar(R, TEXT("SpeedRun"), 0);
	D.Camera = FVector3f(GetVar(R, TEXT("camerafromx"), 0), GetVar(R, TEXT("camerafromy"), 0), GetVar(R, TEXT("camerafromz"), 0));
	D.RightType = int32(GetVar(R, TEXT("iRightHandEquipped"), 0)); D.LeftType = int32(GetVar(R, TEXT("iLeftHandEquipped"), 0));
	D.bDrawn = B(TEXT("iCombatStance"), false) || D.RightType || D.LeftType;   // shortcut: drawn unarmed reads as sheathed when the graph has no iCombatStance (both write 0 hands)
	D.bSprint = B(TEXT("IsSprinting"), false); D.bSneak = B(TEXT("IsSneaking"), false); D.bSwim = B(TEXT("bInSwimState"), false);
	D.bGround = !B(TEXT("bInJumpState"), false); D.bBlock = B(TEXT("iWantBlock"), false);
	D.bCastL = B(TEXT("bWantCastLeft"), false); D.bCastR = B(TEXT("bWantCastRight"), false); D.bVoice = B(TEXT("bWantCastVoice"), false);
	D.bBeast = B(TEXT("IsBeastRace"), false); D.bSprintOK = B(TEXT("bSprintOK"), Df.bSprintOK); D.bHeadTrack = B(TEXT("bHeadTracking"), Df.bHeadTrack);
	D.bPlayer = !B(TEXT("IsNPC"), true); D.bFirstPerson = B(TEXT("IsFirstPerson"), false); D.bRiding = B(TEXT("bIsRiding"), false);
	return D;
}

// Paired clip halves (OpenSky paired-animations.md): the track -> skeleton bone map one actor reads. Prefix "2_": only the "2_<bone>"
// tracks, each on <bone>; an empty prefix on a clip with "2_" tracks: the plain tracks only. Tracks with no bone of that name: -1
// (PairedRoot). False = not a paired clip, or no track names (use A.Bones as for any clip).
bool FHkBehavior::PairedBones(const FHavok::FAnim& A, const FString& Prefix, TFunctionRef<int32(const FString&)> BoneOf, TArray<int32>& Out)
{
	const bool bPaired = A.TrackNames.ContainsByPredicate([](const FString& T) { return T.StartsWith(TEXT("2_")); });
	if (!bPaired || A.TrackNames.Num() < A.Tracks) return false;
	Out.Init(-1, A.Tracks);
	for (int32 t = 0; t < A.Tracks; ++t)
	{
		const FString& T = A.TrackNames[t];
		const bool bTwo = T.StartsWith(TEXT("2_"));
		if (Prefix.IsEmpty() ? bTwo : !T.StartsWith(Prefix)) continue;
		Out[t] = BoneOf(Prefix.IsEmpty() ? T : T.Mid(Prefix.Len()));   // BoneOf: skeleton bone by name (-1 = none)
	}
	return true;
}

// The partner reaching the mark (the lead's feet and heading) T s into its synchronized clip: linear, no easing. With bReorient it also
// turns to the lead's heading the shorter way over ToMark; without, it keeps its heading and stands on the mark at once. ToMark 0: at once.
void FHkBehavior::PairedMark(const FVector3f& From, float FromYaw, const FVector3f& Mark, float MarkYaw, float T, float ToMark, bool bReorient, FVector3f& Pos, float& Yaw)
{
	const float A = !bReorient || ToMark <= 0 ? 1.f : FMath::Clamp(T / ToMark, 0.f, 1.f);
	Pos = FMath::Lerp(From, Mark, A);
	Yaw = bReorient ? FromYaw + FMath::FindDeltaAngleRadians(FromYaw, MarkYaw) * A : FromYaw;   // radians
}

void FHkBehavior::TickEvents(const FRun& R, TArray<FString>& Out) const   // this tick's clip notes, then its graph events by name (FQuestRun::AnimEvents sends each name once)
{
	for (const TPair<FString, float>& Nt : R.Notes) Out.Add(Nt.Key);
	for (const int32 E : R.Fired) if (EventNames.IsValidIndex(E)) Out.Add(EventNames[E]);
}

void FHkBehavior::CopyVars(FRun& R, const FHkBehavior& From, const FRun& Fr, const TSet<int32>& Kept) const   // a sub-graph before its step (OpenSky effect-graphs.md): each variable both graphs declare (no case) takes the actor's value; Kept (set by a script) stay
{
	for (int32 i = 0; i < VarNames.Num() && i < R.Vars.Num(); ++i)                 // shortcut: names matched every step (a few graphs per actor); a cached index map if it shows in a profile
	{
		if (Kept.Contains(i)) continue;
		const int32 j = From.VarNames.IndexOfByPredicate([&](const FString& X) { return X.Equals(VarNames[i], ESearchCase::IgnoreCase); });
		if (Fr.Vars.IsValidIndex(j)) R.Vars[i] = Fr.Vars[j];
	}
}

// Paired animations (OpenSky paired-animations.md): the partner takes the lead's event with "pa_" toggled; while a half plays, its
// events lose their "2_" / "NPC" prefix and act at that actor; "PairEnd" / "pairedStop" (no case, prefix off) end the pair.
FString FHkBehavior::PairedPartnerEvent(const FString& Lead) { return Lead.StartsWith(TEXT("pa_"), ESearchCase::IgnoreCase) ? Lead.Mid(3) : TEXT("pa_") + Lead; }
FString FHkBehavior::PairedStrip(const FString& Ev) { return Ev.StartsWith(TEXT("2_")) ? Ev.Mid(2) : Ev.StartsWith(TEXT("NPC")) ? Ev.Mid(3) : Ev; }
bool FHkBehavior::PairedEnds(const FString& Ev) { const FString S = PairedStrip(Ev); return S.Equals(TEXT("PairEnd"), ESearchCase::IgnoreCase) || S.Equals(TEXT("pairedStop"), ESearchCase::IgnoreCase); }

FString FHkBehavior::Trace(const FRun& R, const FString& Name) const
{
	const int32 E = EventNames.IndexOfByPredicate([&Name](const FString& X) { return X.Equals(Name, ESearchCase::IgnoreCase); });
	TArray<FString> Path, Has; TSet<int32> OnPath; int32 Deep = -1;   // the last state generator walked into (the deepest on the path)
	TFunction<void(int32)> Walk = [&](int32 Node)
	{
		if (!Nodes.IsValidIndex(Node) || OnPath.Contains(Node)) return;
		OnPath.Add(Node);
		const FNode& N = Nodes[Node];
		if (N.Kind == 2) { const FSm* S = R.Sm.Find(Node); if (S && N.States.IsValidIndex(S->Cur)) { const int32 G = N.States[S->Cur].Node; const int32* Sv = N.Bind.Find(TEXT("startStateId")); Path.Add(N.Name + TEXT(">") + (Nodes.IsValidIndex(G) ? Nodes[G].Name : FString()) + (Sv && VarNames.IsValidIndex(*Sv) ? TEXT(" {start=") + VarNames[*Sv] + TEXT("}") : FString()) + FString::Printf(TEXT(" {mode %d, start id %d, state id %d}"), N.StartMode, N.StartState, N.States[S->Cur].Id)); Deep = G; Walk(G); } }
		else if (N.Kind == 4) { const int32 Sel = int32(Var(R, N, TEXT("selectedGeneratorIndex"), float(N.Selected))); if (N.Kids.IsValidIndex(Sel)) Walk(N.Kids[Sel]);
			const int32* Sv = N.Bind.Find(TEXT("selectedGeneratorIndex")); Path.Add(FString::Printf(TEXT("[selector %s: index %d of %d children, %s: %s]"), *N.Name, Sel, N.Kids.Num(), Sv && VarNames.IsValidIndex(*Sv) ? *VarNames[*Sv] : TEXT("not bound"),
				*FString::JoinBy(N.Kids, TEXT(" "), [this](int32 K) { return Nodes.IsValidIndex(K) ? Nodes[K].Name : FString(TEXT("-")); }))); }
		else
		{
			bool bZero = false; for (int32 k = 0; k < N.Kids.Num(); ++k) bZero |= (N.WeightVar.IsValidIndex(k) && R.Vars.IsValidIndex(N.WeightVar[k]) ? R.Vars[N.WeightVar[k]] : N.Weights.IsValidIndex(k) ? N.Weights[k] : 1.f) < 0.01f;
			if (N.Kind == 3)   // every blender on the path: its children's weights (parametric: their spots on the blend parameter), flags, parameter, bound variables (check)
			{
				TArray<FString> Kw; for (int32 k = 0; k < N.Kids.Num(); ++k) Kw.Add(FString::Printf(TEXT("%s %.2f%s"), Nodes.IsValidIndex(N.Kids[k]) ? *Nodes[N.Kids[k]].Name : TEXT("?"), N.Weights.IsValidIndex(k) ? N.Weights[k] : -1.f,
					N.WeightVar.IsValidIndex(k) && VarNames.IsValidIndex(N.WeightVar[k]) ? *FString::Printf(TEXT("(%s=%.2f)"), *VarNames[N.WeightVar[k]], R.Vars.IsValidIndex(N.WeightVar[k]) ? R.Vars[N.WeightVar[k]] : 0.f) : TEXT("")));
				TArray<FString> Bv; for (const TPair<FString, int32>& It : N.Bind) Bv.Add(FString::Printf(TEXT("%s=%s %.2f"), *It.Key, VarNames.IsValidIndex(It.Value) ? *VarNames[It.Value] : TEXT("?"), R.Vars.IsValidIndex(It.Value) ? R.Vars[It.Value] : 0.f));
				Path.Add(FString::Printf(TEXT("[blender %s (%s, flags %d, parameter %.2f): %s; %s]"), *N.Name, *N.Class, N.Flags, N.Param, *FString::Join(Kw, TEXT(" ")), *FString::Join(Bv, TEXT(" "))));
			}
			if (N.Kind == 5) Path.Add(FString::Printf(TEXT("[%s %s]"), *N.Class, *N.Name));
			for (int32 K : N.Kids) Walk(K);
		}
	};
	Walk(Root);
	if (Path.Num())                                                              // check: the clips under the deepest state on the path (empty name = animation not found)
	{
		TArray<FString> Cl; TSet<int32> Seen;
		TFunction<void(int32)> Clips = [&](int32 K) { if (!Nodes.IsValidIndex(K) || Seen.Contains(K) || Cl.Num() > 12) return; Seen.Add(K); if (Nodes[K].Kind == 1) Cl.Add(Nodes[K].Name + TEXT("=") + FPaths::GetBaseFilename(Nodes[K].Clip)); else if (Nodes[K].Kind == 0) Cl.Add(Nodes[K].Name + TEXT("(not run)")); for (int32 Kd : Nodes[K].Kids) Clips(Kd); for (const FState& St : Nodes[K].States) Clips(St.Node); };
		Clips(Deep);
		Path.Add(TEXT("[clips below: ") + FString::Join(Cl, TEXT(" ")) + TEXT("]"));
	}
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		const FNode& N = Nodes[i];
		auto Add = [&](const FTrans& T, const FString& From)
		{
			if (T.Event != E) return;
			const int32 To = StateIndex(N, T.To);
			Has.Add(FString::Printf(TEXT("%s%s [%s -> %s] flags %d%s"), OnPath.Contains(i) ? TEXT("*") : TEXT(""), *N.Name, *From,
				To >= 0 && Nodes.IsValidIndex(N.States[To].Node) ? *Nodes[N.States[To].Node].Name : TEXT("?"), T.Flags, *(T.bCond ? TEXT(" cond ") + T.Cond : FString())));
		};
		for (const FState& St : N.States) for (const FTrans& T : St.Trans) Add(T, Nodes.IsValidIndex(St.Node) ? Nodes[St.Node].Name : FString());
		for (const FTrans& T : N.Wild) Add(T, TEXT("any"));
	}
	Has.Sort();                                            // "*" (on the path) first
	return FString::Printf(TEXT("path: %s | %d transitions on %s (* = machine on the path): %s"), *FString::Join(Path, TEXT(", ")), Has.Num(), *Name, *FString::Join(Has, TEXT("; ")));
}

// Projects: count, names; then per project: N, N lines (a 1, file count, files, has-motion flag, clip entries: name, id, speed,
// crop start, crop end, event count, events, blank); when the flag is 1: M, M lines of motion entries (id, duration,
// move-key count, "t x y z" keys, turn-key count, "t x y z w" keys, blank). Read back to the end or fail.
bool FHkAnimData::Load(const TArray<uint8>& Text, FString& Error)
{
	FString All; FFileHelper::BufferToString(All, Text.GetData(), Text.Num());
	TArray<FString> L; All.ParseIntoArrayLines(L, false);
	int32 P = 0;
	auto Line = [&]() { return L.IsValidIndex(P) ? L[P++].TrimEnd() : FString(); };
	auto Int = [&]() { return FCString::Atoi(*Line()); };
	const int32 NP = Int();
	TArray<FString> Names; for (int32 i = 0; i < NP; ++i) Names.Add(FPaths::GetBaseFilename(Line()).ToLower());
	for (const FString& Name : Names)
	{
		FProject& Pr = Projects.Add(Name);
		const int32 N = Int(), End = P + N;
		Line();                                                    // 1 in every project (meaning unread)
		const int32 NF = Int(); for (int32 i = 0; i < NF; ++i) Pr.Files.Add(Line());
		const bool bMotion = Int() != 0;
		while (P < End)
		{
			const FString Clip = Line();
			if (Clip.IsEmpty()) continue;
			const int32 Id = Int(); Line(); Line(); Line();       // speed, crop start, crop end
			const int32 NE = Int(); P += NE;
			Pr.ClipId.FindOrAdd(Clip.ToLower()).AddUnique(Id);
			if (P < End && L[P].TrimEnd().IsEmpty()) ++P;
		}
		if (P != End) { Error = FString::Printf(TEXT("%s: clip part ends at line %d, not %d"), *Name, P, End); return false; }
		if (!bMotion) continue;
		const int32 M = Int(), MEnd = P + M;
		while (P < MEnd)
		{
			const FString IdS = Line();
			if (IdS.IsEmpty()) continue;
			FMotion& Mo = Pr.Motion.Add(FCString::Atoi(*IdS));
			Mo.Dur = FCString::Atof(*Line());
			TArray<FString> V;
			for (int32 k = 0, NT = Int(); k < NT; ++k) { Line().ParseIntoArrayWS(V); if (V.Num() == 4) Mo.Move.Add(FVector4f(FCString::Atof(*V[1]), FCString::Atof(*V[2]), FCString::Atof(*V[3]), FCString::Atof(*V[0]))); }
			for (int32 k = 0, NR = Int(); k < NR; ++k) { Line().ParseIntoArrayWS(V); if (V.Num() == 5) { Mo.TurnAt.Add(FCString::Atof(*V[0])); Mo.Turn.Add(FQuat4f(FCString::Atof(*V[1]), FCString::Atof(*V[2]), FCString::Atof(*V[3]), FCString::Atof(*V[4]))); } }
		}
		if (P != MEnd) { Error = FString::Printf(TEXT("%s: motion part ends at line %d, not %d"), *Name, P, MEnd); return false; }
	}
	while (P < L.Num() && L[P].TrimEnd().IsEmpty()) ++P;
	if (P != L.Num()) { Error = FString::Printf(TEXT("stopped at line %d of %d"), P, L.Num()); return false; }
	return true;
}

FVector3f FHkAnimData::FMotion::MoveAt(float T) const
{
	FVector4f A(0, 0, 0, 0);
	for (const FVector4f& K : Move)
	{
		if (T <= K.W) { const float S = K.W > A.W ? (T - A.W) / (K.W - A.W) : 1.f; return FMath::Lerp(FVector3f(A), FVector3f(K), FMath::Clamp(S, 0.f, 1.f)); }
		A = K;
	}
	return FVector3f(A);
}

float FHkAnimData::FMotion::YawAt(float T) const
{
	auto Yaw = [](const FQuat4f& Q) { return 2.f * FMath::Atan2(Q.Z, Q.W); };   // z part only; turns with x/y parts counted by DumpRefs -Behaviors
	float At = 0; FQuat4f Q = FQuat4f::Identity;
	for (int32 i = 0; i < Turn.Num(); ++i)
	{
		if (T <= TurnAt[i]) { const float S = TurnAt[i] > At ? (T - At) / (TurnAt[i] - At) : 1.f; return Yaw(FQuat4f::Slerp(Q, Turn[i], FMath::Clamp(S, 0.f, 1.f))); }
		At = TurnAt[i]; Q = Turn[i];
	}
	return Yaw(Q);
}

FString FHkBehavior::ClipBinds(const FRun& R, const FString& Path) const
{
	TArray<FString> Out;
	for (int32 i = 0; i < Nodes.Num(); ++i)
	{
		if (Nodes[i].Kind != 1 || Nodes[i].Clip != Path || !R.Active.Contains(i)) continue;
		TArray<FString> B; for (const TPair<FString, int32>& It : Nodes[i].Bind) B.Add(FString::Printf(TEXT("%s=%s %.3f"), *It.Key, VarNames.IsValidIndex(It.Value) ? *VarNames[It.Value] : TEXT("?"), R.Vars.IsValidIndex(It.Value) ? R.Vars[It.Value] : 0.f));
		Out.Add(FString::Printf(TEXT("%s (speed %.2f): %s"), *Nodes[i].Name, Nodes[i].Speed, B.Num() ? *FString::Join(B, TEXT(", ")) : TEXT("no bindings")));
		for (int32 j = 0; j < Nodes.Num(); ++j)                  // the blenders above it: their variables and child weights
		{
			const FNode& P = Nodes[j];
			if (P.Kind != 3 || !P.Kids.Contains(i)) continue;
			TArray<FString> Pb; for (const TPair<FString, int32>& It : P.Bind) Pb.Add(FString::Printf(TEXT("%s=%s %.3f"), *It.Key, VarNames.IsValidIndex(It.Value) ? *VarNames[It.Value] : TEXT("?"), R.Vars.IsValidIndex(It.Value) ? R.Vars[It.Value] : 0.f));
			TArray<FString> Kw; for (int32 k = 0; k < P.Kids.Num(); ++k) Kw.Add(FString::Printf(TEXT("%s %.2f"), Nodes.IsValidIndex(P.Kids[k]) ? *Nodes[P.Kids[k]].Name : TEXT("?"), P.Weights[k]));
			Out.Add(FString::Printf(TEXT("  in blender %s (flags %d, parameter %.3f; %s): %s"), *P.Name, P.Flags, P.Param, *FString::Join(Pb, TEXT(", ")), *FString::Join(Kw, TEXT(", "))));
		}
	}
	return FString::Join(Out, TEXT(" | "));
}

FString FHkBehavior::StateTag(const FRun& R) const
{
	if (Nodes.IsValidIndex(R.TagNode)) return Nodes[R.TagNode].Name;           // last tick's winning tag (Visit case 5); before the first tick: the deepest on the path
	FString Tag; TSet<int32> Seen;
	TFunction<void(int32)> Walk = [&](int32 K)
	{
		if (!Nodes.IsValidIndex(K) || Seen.Contains(K) || Seen.Num() > 4096) return;
		Seen.Add(K);
		const FNode& N = Nodes[K];
		if (N.Class == TEXT("BSiStateTaggingGenerator")) Tag = N.Name;
		if (N.Kind == 2) { if (const FSm* S = R.Sm.Find(K); S && N.States.IsValidIndex(S->Cur)) Walk(N.States[S->Cur].Node); return; }
		if (N.Kind == 4) { const int32 Sel = int32(Var(R, N, TEXT("selectedGeneratorIndex"), float(N.Selected))); if (N.Kids.IsValidIndex(Sel)) Walk(N.Kids[Sel]); return; }
		for (int32 Kd : N.Kids) Walk(Kd);
	};
	Walk(Root);
	return Tag;
}
