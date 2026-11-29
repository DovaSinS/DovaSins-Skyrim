#include "NifFile.h"

namespace
{
	struct FR    // bounds-checked little-endian reader; any overrun sets bBad
	{
		const uint8* D = nullptr; int64 N = 0, P = 0; bool bBad = false;
		template <typename T> T Get() { T V{}; if (P + int64(sizeof(T)) > N) { bBad = true; P = N; return V; } FMemory::Memcpy(&V, D + P, sizeof(T)); P += sizeof(T); return V; }
		void Skip(int64 S) { if (S < 0 || P + S > N) { bBad = true; P = N; } else P += S; }
		FString Str(int64 L) { if (L < 0 || P + L > N) { bBad = true; P = N; return {}; } int64 E = 0; while (E < L && D[P + E]) ++E; FString S = FString::ConstructFromPtrSize((const ANSICHAR*)D + P, E); P += L; return S; }
		FString Sized() { return Str(Get<uint32>()); }
		FVector3f V3() { const float X = Get<float>(), Y = Get<float>(), Z = Get<float>(); return {X, Y, Z}; }
		FLinearColor C4() { const float R = Get<float>(), G = Get<float>(), B = Get<float>(), A = Get<float>(); return {R, G, B, A}; }   // one statement per read: arguments of one call are read in no fixed order
	};

	struct FXf    // NiAVObject transform: P' = T + S * (M * P), M from Matrix33 (stored row by row)
	{
		float M[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}; FVector3f T = FVector3f::ZeroVector; float S = 1;
		FVector3f Dir(const FVector3f& V) const { return {M[0][0] * V.X + M[0][1] * V.Y + M[0][2] * V.Z, M[1][0] * V.X + M[1][1] * V.Y + M[1][2] * V.Z, M[2][0] * V.X + M[2][1] * V.Y + M[2][2] * V.Z}; }
		FVector3f Point(const FVector3f& V) const { return T + Dir(V) * S; }
		FXf Then(const FXf& Child) const    // parent * child
		{
			FXf R;
			for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) R.M[i][j] = M[i][0] * Child.M[0][j] + M[i][1] * Child.M[1][j] + M[i][2] * Child.M[2][j];
			R.T = Point(Child.T); R.S = S * Child.S;
			return R;
		}
	};

	FNifXf ToXf(const FXf& X) { FNifXf R; R.T = X.T; R.X = X.Dir({X.S, 0, 0}); R.Y = X.Dir({0, X.S, 0}); R.Z = X.Dir({0, 0, X.S}); return R; }
	void QuatRows(const FQuat4f& Q, float M[3][3])    // Gamebryo quaternion -> rotation used as M * column vector (checked: FNif::RestSame)
	{
		const float w = Q.W, x = Q.X, y = Q.Y, z = Q.Z;
		const float R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - w * z), 2 * (x * z + w * y)},
			{2 * (x * y + w * z), 1 - 2 * (x * x + z * z), 2 * (y * z - w * x)}, {2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x * x + y * y)}};
		FMemory::Memcpy(M, R, sizeof(R));
	}
	void EulerRows(float Ax, float Ay, float Az, float M[3][3])    // X / Y / Z rotation keys: Rz * Ry * Rx (checked: first keys = node turn in 1,047 nodes, 227 only this way, 0 only the other)
	{
		const FQuat4f Q = FQuat4f(FVector3f(0, 0, 1), Az) * FQuat4f(FVector3f(0, 1, 0), Ay) * FQuat4f(FVector3f(1, 0, 0), Ax);
		QuatRows(FQuat4f(Q.X, Q.Y, Q.Z, Q.W), M);
	}
	FNifXf Make(const FVector3f& T, const float M[3][3], float S)
	{
		FNifXf R; R.T = T;
		R.X = FVector3f(M[0][0], M[1][0], M[2][0]) * S; R.Y = FVector3f(M[0][1], M[1][1], M[2][1]) * S; R.Z = FVector3f(M[0][2], M[1][2], M[2][2]) * S;
		return R;
	}

	struct FParser
	{
		FNif& Out;
		const TArray<uint8>& Bytes;
		TArray<int64> Start, Size;
		TArray<FString> Strings;
		uint32 Bs = 0;
		FString Why;    // detail for the last failed shape

		mutable TBitArray<> Seen;   // blocks some reader opened (the rest -> FNif::NotRead)
		FR Block(int32 I) const { FR R; if (I >= 0 && I < Start.Num()) { R.D = Bytes.GetData() + Start[I]; R.N = Size[I]; if (I < Seen.Num()) Seen[I] = true; } else R.bBad = true; return R; }
		const FString& Type(int32 I) const { static const FString None; return I >= 0 && I < Out.BlockTypes.Num() ? Out.BlockTypes[I] : None; }
		FString Name(uint32 I) const { return I < uint32(Strings.Num()) ? Strings[I] : FString(); }

		int32 ObjectNET(FR& R, const FString& T, FString* Name_ = nullptr, TArray<int32>* Extras = nullptr)    // returns the first controller (-1 = none)
		{
			if (T == TEXT("BSLightingShaderProperty")) LastShaderType = int32(R.Get<uint32>());   // Shader Type (onlyT)
			const uint32 Nm = R.Get<uint32>();
			if (Name_) *Name_ = Name(Nm);
			const uint32 NE = R.Get<uint32>();                                 // extra data refs
			if (Extras) { Extras->Reset(); for (uint32 e = 0; e < NE && !R.bBad; ++e) Extras->Add(R.Get<int32>()); }
			else R.Skip(int64(NE) * 4);
			return R.Get<int32>();                                             // controller
		}
		TArray<FNif::FTextKey> TextKeys(int32 Ref)    // NiTextKeyExtraData (nif.xml): name, count, Key<string> (time, string) each
		{
			TArray<FNif::FTextKey> K;
			if (Type(Ref) != TEXT("NiTextKeyExtraData")) return K;
			FR E = Block(Ref); E.Get<uint32>();
			const uint32 N = E.Get<uint32>();
			for (uint32 k = 0; k < N && !E.bBad; ++k) { FNif::FTextKey& Tk = K.AddDefaulted_GetRef(); Tk.Time = E.Get<float>(); Tk.Text = Name(E.Get<uint32>()); }
			Ends(E, TEXT("NiTextKeyExtraData"));
			return K;
		}
		// Extra data on a node (nif.xml NiExtraData kinds): furniture spots, the model's own behavior graph, text keys. X: the node, model space.
		void Extra(int32 Ref, const FXf& X)
		{
			const FString T = Type(Ref);
			if (T == TEXT("NiTextKeyExtraData")) { Out.NodeKeys.Append(TextKeys(Ref)); return; }
			if (T != TEXT("BSFurnitureMarkerNode") && T != TEXT("BSBehaviorGraphExtraData") && T != TEXT("BSBound")) return;
			FR E = Block(Ref); const uint32 Nm = E.Get<uint32>();              // name
			if (T == TEXT("BSBehaviorGraphExtraData")) { Out.BehaviorGraph = Name(E.Get<uint32>()); Out.bGraphOnSkeleton = E.Get<uint8>() != 0; }
			else if (T == TEXT("BSBound")) { const FVector3f C = E.V3(), H = E.V3(); if (Out.BoundName.IsEmpty()) { Out.BoundName = Name(Nm); Out.BoundCentre = C; Out.BoundHalf = H; } }   // nif.xml BSBound: Center, Dimensions (half sizes); the first one (skeletons: "BBX" on the root, OpenSky character-shapes.md)
			else
			{
				const float Turn = FMath::Atan2(X.M[1][0], X.M[0][0]);         // the node's own turn round Z (markers sit on the root: 0)
				const uint32 N = E.Get<uint32>();
				for (uint32 k = 0; k < N && !E.bBad; ++k)                      // FurniturePosition (SSE): offset, heading, animation type, entry points
				{
					FNif::FMarker& M = Out.Markers.AddDefaulted_GetRef();
					M.At = X.Point(E.V3()); M.Heading = E.Get<float>() + Turn; M.Type = E.Get<uint16>(); M.Entry = E.Get<uint16>();
				}
			}
			Ends(E, T);
		}
		TArray<FString> Up;      // node names on the way down (Node)
		int32 LastShaderType = 0;   // BSLightingShaderProperty Shader Type of the last one read
		bool bMarkers = false;   // root says it has editor markers (BSXFlags 0x20 or "MRK" string extra data), as OpenMW reads it
		uint32 LastFlags = 0;    // NiAVObject flags of the last AVObject read; 0x1 = hidden (OpenMW Flag_Hidden)
		int32 LastCollision = -1;
		int32 LastCtrl = -1;     // first controller of the last AVObject read
		TMap<int32, FXf> NodeX;  // model-space transform of every AVObject walked (emitter / gravity objects point at them)
		TMap<int32, int32> NodeAnim;   // block -> moving node it hangs under (-1 none)
		int32 LastSkin = -1;     // skin instance of the last tri shape read
		struct FSkinned { int32 Shape, Skin; FXf X; };
		TArray<FSkinned> Skinned;      // skinned parts found in the walk: their points are placed after it (bones may come later)

		// Skinned part, bind pose (nif.xml NiSkinInstance / NiSkinData): point = sum over bones of weight x (bone node x bone's skin
		// transform) x raw point. Without vertex weights in NiSkinData: the part's own node transform (as before).
		void Skinning(const FSkinned& K)
		{
			FNifShape& S = Out.Shapes[K.Shape];
			auto Plain = [&] { for (FVector3f& P : S.Pos) P = K.X.Point(P); for (FVector3f& N : S.Normal) N = K.X.Dir(N).GetSafeNormal(); };
			FR I = Block(K.Skin);
			const int32 Data = I.Get<int32>(); I.Get<int32>(); I.Get<int32>();   // data, partition, skeleton root
			TArray<int32> Bones; const uint32 NB = I.Get<uint32>();
			for (uint32 b = 0; b < NB && !I.bBad; ++b) Bones.Add(I.Get<int32>());
			FR D = Block(Data);
			if (I.bBad || D.bBad || Type(Data) != TEXT("NiSkinData")) { ++Out.SkinPlain; Plain(); return; }
			auto Trafo = [](FR& R) { FXf T; for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) T.M[i][j] = R.Get<float>(); T.T = R.V3(); T.S = R.Get<float>(); return T; };
			Trafo(D);                                                          // overall skin transform (not used: checked by the head-part test)
			const uint32 DB = D.Get<uint32>(); const bool bW = D.Get<uint8>() != 0;
			if (!bW || DB != NB) { ++Out.SkinPlain; Plain(); return; }
			TArray<FVector3f> P; P.SetNumZeroed(S.Pos.Num()); TArray<FVector3f> N; N.SetNumZeroed(S.Normal.Num());
			TArray<float> Sum; Sum.SetNumZeroed(S.Pos.Num());
			TArray<TArray<TPair<float, uint16>>> Infl; Infl.SetNum(S.Pos.Num());
			for (uint32 b = 0; b < NB && !D.bBad; ++b)
			{
				const FXf BT = Trafo(D); D.Skip(16);                           // bone's skin transform, bounding sphere
				const FXf* BW = NodeX.Find(Bones[b]);
				const FXf M = (BW ? *BW : K.X).Then(BT);
				if (!BW) ++Out.SkinNoBone;
				FString BName; { FR Bb = Block(Bones[b]); ObjectNET(Bb, Type(Bones[b]), &BName); }
				S.Bones.Add(BName); S.BoneAt.Add(ToXf(BW ? *BW : K.X));
				const uint32 NV = D.Get<uint16>();
				for (uint32 v = 0; v < NV && !D.bBad; ++v)
				{
					const uint16 Vi = D.Get<uint16>(); const float W = D.Get<float>();
					if (Vi >= S.Pos.Num()) continue;
					P[Vi] += M.Point(S.Pos[Vi]) * W; Sum[Vi] += W;
					if (W > 0) Infl[Vi].Add({W, uint16(b)});
					if (Vi < N.Num()) N[Vi] += M.Dir(S.Normal[Vi]) * W;
				}
			}
			if (D.bBad) { ++Out.SkinPlain; Plain(); return; }
			for (int32 v = 0; v < P.Num(); ++v)
			{
				if (Sum[v] <= 0) { ++Out.SkinUnweighted; P[v] = K.X.Point(S.Pos[v]); if (v < N.Num()) N[v] = K.X.Dir(S.Normal[v]); continue; }
				P[v] /= Sum[v];
			}
			for (FVector3f& Nm : N) Nm = Nm.GetSafeNormal();
			S.Pos = MoveTemp(P); S.Normal = MoveTemp(N);
			for (TArray<TPair<float, uint16>>& F : Infl)                       // 4 strongest bones per point, weights made to add to 1
			{
				F.Sort([](const TPair<float, uint16>& A, const TPair<float, uint16>& B2) { return A.Key > B2.Key; });
				float Tot = 0; for (int32 i = 0; i < FMath::Min(4, F.Num()); ++i) Tot += F[i].Key;
				for (int32 i = 0; i < 4; ++i) { S.SkinBone.Add(i < F.Num() ? F[i].Value : 0); S.SkinWeight.Add(i < F.Num() && Tot > 0 ? F[i].Key / Tot : 0); }
			}
			++Out.SkinBones;
		}
		TArray<TPair<int32, FXf>> PSys;   // particle systems found in the walk, read after it (their emitter object may come later)

		static FXf Rot(const FQuat4f& Q)    // rotation as an FXf (columns = turned axes)
		{
			FXf R;
			const FVector3f C[3] = {Q.RotateVector({1, 0, 0}), Q.RotateVector({0, 1, 0}), Q.RotateVector({0, 0, 1})};
			for (int c = 0; c < 3; ++c) { R.M[0][c] = C[c].X; R.M[1][c] = C[c].Y; R.M[2][c] = C[c].Z; }
			return R;
		}
		static FVector4f V4(FR& R) { const FVector3f V = R.V3(); return FVector4f(V.X, V.Y, V.Z, R.Get<float>()); }

		// bhkCollisionObject -> rigid body -> shape tree, as triangles in model space (layouts: nif.xml, Skyrim LE/SE)
		void Collision(int32 Ref, const FXf& Node, const FString& Name)
		{
			if (Ref < 0) return;
			if (Type(Ref) != TEXT("bhkCollisionObject") && Type(Ref) != TEXT("bhkBlendCollisionObject")) { Out.HitNotes.FindOrAdd(Type(Ref))++; return; }   // phantoms (bhkSPCollisionObject...) are triggers; blend = skeleton bodies (same start, nif.xml)
			FR C = Block(Ref);
			C.Get<int32>(); C.Get<uint16>();                                   // target, flags
			const int32 Body = C.Get<int32>();
			const FString BT = Type(Body);
			if (BT != TEXT("bhkRigidBody") && BT != TEXT("bhkRigidBodyT")) { Out.HitNotes.FindOrAdd(TEXT("body ") + BT)++; return; }
			FR B = Block(Body);
			const int32 Shape = B.Get<int32>();
			const uint8 Layer = B.Get<uint8>();                                // HavokFilter: layer first, then flags + part number (byte), group (uint16) (nif.xml)
			const uint8 FilterFlags = B.Get<uint8>(); const uint16 FilterGroup = B.Get<uint16>();
			Out.HitLayers.FindOrAdd(Layer)++;
			int32 Bi = -1;
			{                                                                  // its physics (bhkRigidBodyCInfo, nif.xml Skyrim): Mass at 180 (after translation 52, rotation, velocities, inertia, centre), then
				FR P = B; P.P = 180; FNif::FBody Bd; Bd.Layer = Layer; Bd.FilterFlags = FilterFlags; Bd.Group = FilterGroup; Bd.Block = Body; Bd.Node = Name;   // damping x2, time factor, gravity factor, friction, rolling friction, restitution, max lin / ang velocity, penetration, motion system
				Bd.Mass = P.Get<float>(); Bd.LinDamp = P.Get<float>(); Bd.AngDamp = P.Get<float>(); P.Get<float>(); Bd.Gravity = P.Get<float>(); Bd.Friction = P.Get<float>(); P.Get<float>();
				Bd.Restitution = P.Get<float>(); Bd.MaxLin = P.Get<float>(); Bd.MaxAng = P.Get<float>(); Bd.Depth = P.Get<float>(); Bd.Motion = P.Get<uint8>(); P.Skip(2); Bd.Quality = P.Get<uint8>();   // motion, deactivator, solver deactivation, quality (OpenSky nif-rigid-body.md)
				if (!P.bBad) Bi = Out.Bodies.Add(Bd);
			}
			// layers a walker passes through (by their nif.xml SkyrimLayer names: trigger, non-collidable, zones, picks, water...)
			static const TSet<uint8> Through = {0, 6, 7, 11, 12, 15, 16, 18, 21, 22, 23, 24, 29, 32, 34, 35, 36, 37, 38, 39, 40, 41, 42, 45, 46, 47, 48, 49, 51, 52, 53, 54};
			FXf Hs; Hs.S = FNif::HavokScale;
			FXf X = Node.Then(Hs);
			if (BT == TEXT("bhkRigidBodyT"))                                   // T bodies move and turn their shape (nif.xml)
			{
				B.P = 52;                                                      // shape, filter, world object info, entity info, rigid body info up to Translation
				const FVector4f T = V4(B), Q = V4(B);
				FXf M = Rot(FQuat4f(Q.X, Q.Y, Q.Z, Q.W)); M.T = {T.X, T.Y, T.Z};
				X = X.Then(M);
			}
			if (Bi >= 0) { Out.Bodies[Bi].At = X.T; BodyX.Add(Body, {Bi, X}); }   // the body's frame: its joints' pivots are in it
			if (Through.Contains(Layer)) return;
			CurBody = Bi;
			HkShape(Shape, X, 0);
			CurBody = -1;
		}
		int32 CurBody = -1;                                                    // the body whose convex parts HkShape is reading
		TMap<int32, TPair<int32, FXf>> BodyX;                                  // rigid body block -> (index in Out.Bodies, its frame)
		void Hull(const FXf& X, const TArray<FVector3f>& P) { if (!Out.Bodies.IsValidIndex(CurBody)) return; TArray<FVector3f>& H = Out.Bodies[CurBody].Hulls.AddDefaulted_GetRef(); for (const FVector3f& V : P) H.Add(X.Point(V)); }
		// Joints (bhk*Constraint, nif.xml 20.2.0.7 layouts): entities A, B, priority, then the descriptor. Pivots / axes are in each
		// body's own frame (Havok units): A's are kept in model space; B's pivot is turned into model space too, as a check (Miss).
		void Joints()
		{
			for (int32 I = 0; I < Out.BlockTypes.Num(); ++I)
			{
				const FString T = Type(I);
				if (!T.StartsWith(TEXT("bhk")) || !T.EndsWith(TEXT("Constraint"))) continue;
				FR R = Block(I);
				if (R.Get<uint32>() != 2) { Out.HitNotes.FindOrAdd(T + TEXT(": not 2 bodies"))++; continue; }
				const TPair<int32, FXf>* A = BodyX.Find(R.Get<int32>()); const TPair<int32, FXf>* B = BodyX.Find(R.Get<int32>()); R.Get<uint32>();
				if (!A || !B) { Out.HitNotes.FindOrAdd(T + TEXT(": body not read"))++; continue; }
				FNif::FJoint J; J.Kind = T; J.A = A->Key; J.B = B->Key;
				auto V3 = [&](FR& Rr) { const FVector4f V = V4(Rr); return FVector3f(V.X, V.Y, V.Z); };
				FVector3f Pa, Pb, Ax;
				if (T == TEXT("bhkBreakableConstraint"))                          // nif.xml bhkWrappedConstraintData: type, constraint info (16 bytes), then that kind's data; + threshold, remove when broken
				{
					static const TMap<uint32, FString> Kinds = {{0, TEXT("bhkBallAndSocketConstraint")}, {1, TEXT("bhkHingeConstraint")}, {2, TEXT("bhkLimitedHingeConstraint")}, {7, TEXT("bhkRagdollConstraint")}, {8, TEXT("bhkStiffSpringConstraint")}};
					const uint32 Ty = R.Get<uint32>(); R.Skip(16);
					const FString* K = Kinds.Find(Ty);
					if (!K) { Out.HitNotes.FindOrAdd(FString::Printf(TEXT("breakable joint of kind %u not read"), Ty))++; continue; }
					J.Kind = *K;
				}
				if (J.Kind == TEXT("bhkHingeConstraint") || J.Kind == TEXT("bhkLimitedHingeConstraint"))   // axis A, perp A1, perp A2, pivot A, axis B, perp B1, perp B2, pivot B (+ min, max, max friction)
				{
					Ax = V3(R); V3(R); V3(R); Pa = V3(R); V3(R); V3(R); V3(R); Pb = V3(R);
					if (J.Kind == TEXT("bhkLimitedHingeConstraint")) { J.Min = R.Get<float>(); J.Max = R.Get<float>(); J.Friction = R.Get<float>(); }
					J.Axis = A->Value.Dir(Ax).GetSafeNormal();
				}
				else if (J.Kind == TEXT("bhkBallAndSocketConstraint")) { Pa = V3(R); Pb = V3(R); }
				else if (J.Kind == TEXT("bhkStiffSpringConstraint")) { Pa = V3(R); Pb = V3(R); J.Max = R.Get<float>(); }   // nif.xml bhkStiffSpringConstraintCInfo: pivot A, pivot B, length (Havok units)
				else if (J.Kind == TEXT("bhkRagdollConstraint"))                  // twist A, plane A, motor A, pivot A, twist B, plane B, motor B, pivot B, cone, plane min / max, twist min / max, max friction
				{
					Ax = V3(R); const FVector3f Pl = V3(R); V3(R); Pa = V3(R); V3(R); V3(R); V3(R); Pb = V3(R);
					J.Cone = R.Get<float>(); R.Get<float>(); R.Get<float>(); J.Min = R.Get<float>(); J.Max = R.Get<float>(); J.Friction = R.Get<float>();
					J.Axis = A->Value.Dir(Ax).GetSafeNormal(); J.Twist = A->Value.Dir(Pl).GetSafeNormal();
				}
				else { Out.HitNotes.FindOrAdd(TEXT("joint not read: ") + T)++; continue; }
				if (T == TEXT("bhkBreakableConstraint") && !R.bBad) { R.P = R.N - 5; J.Break = R.Get<float>(); J.bRemoveBroken = R.Get<uint8>() != 0; }   // threshold + remove flag are the block's last 5 bytes (after the wrapped kind's motor, if any)
				if (R.bBad) { Out.HitNotes.FindOrAdd(T + TEXT(" ran past its end"))++; continue; }
				J.Pivot = A->Value.Point(Pa); J.Miss = FVector3f::Dist(J.Pivot, B->Value.Point(Pb));
				Out.Joints.Add(J);
			}
		}

		void Tri(const FXf& X, const FVector3f& A, const FVector3f& B, const FVector3f& C) { Out.Hit.Append({X.Point(A), X.Point(B), X.Point(C)}); }

		void HkShape(int32 I, const FXf& X, int32 Depth)
		{
			const FString T = Type(I);
			FR R = Block(I);
			if (R.bBad || Depth > 16) { Out.HitNotes.FindOrAdd(TEXT("bad shape ref"))++; return; }
			if (T == TEXT("bhkMoppBvTreeShape")) HkShape(R.Get<int32>(), X, Depth + 1);
			else if (T == TEXT("bhkListShape") || T == TEXT("bhkConvexListShape"))
			{
				const uint32 N = R.Get<uint32>();
				TArray<int32> Kids; for (uint32 i = 0; i < N && !R.bBad; ++i) Kids.Add(R.Get<int32>());
				for (int32 K : Kids) HkShape(K, X, Depth + 1);
			}
			else if (T == TEXT("bhkConvexTransformShape") || T == TEXT("bhkTransformShape"))
			{
				const int32 Kid = R.Get<int32>();
				R.Skip(16);                                                    // material, radius, unused
				float F[16]; for (float& f : F) f = R.Get<float>();            // Matrix44 stored m11 m21 m31 m41 m12 ...
				FXf M; for (int c = 0; c < 3; ++c) for (int r = 0; r < 3; ++r) M.M[r][c] = F[c * 4 + r];
				M.T = {F[12], F[13], F[14]};
				if (M.T.IsZero() && (F[3] != 0 || F[7] != 0 || F[11] != 0)) Out.HitNotes.FindOrAdd(TEXT("transform move found in row 4"))++;   // would mean the order is the other way
				HkShape(Kid, X.Then(M), Depth + 1);
			}
			else if (T == TEXT("bhkBoxShape"))
			{
				R.Skip(16);                                                    // material, radius, unused
				const FVector3f H = R.V3();
				FVector3f P[8]; for (int i = 0; i < 8; ++i) P[i] = {i & 1 ? H.X : -H.X, i & 2 ? H.Y : -H.Y, i & 4 ? H.Z : -H.Z};
				static const int F[12][3] = {{0,1,3},{0,3,2},{4,6,7},{4,7,5},{0,4,5},{0,5,1},{2,3,7},{2,7,6},{0,2,6},{0,6,4},{1,5,7},{1,7,3}};
				for (const auto& f : F) Tri(X, P[f[0]], P[f[2]], P[f[1]]);   // the table lists each face inward; turned so every face points out, like the hulls below
				Hull(X, TArray<FVector3f>(P, 8));
			}
			else if (T == TEXT("bhkConvexVerticesShape"))
			{
				R.Skip(8 + 24);                                                // material, radius, two properties
				TArray<FVector3f> V; const uint32 NV = R.Get<uint32>();
				for (uint32 i = 0; i < NV && !R.bBad; ++i) { const FVector4f P = V4(R); V.Add({P.X, P.Y, P.Z}); }
				const uint32 NP = R.Get<uint32>();
				float Ext = 0; for (const FVector3f& P : V) Ext = FMath::Max(Ext, P.GetAbsMax());
				Hull(X, V);
				const int32 HitStart = Out.Hit.Num();
				TMap<uint64, int32> Edges; int32 Thin = 0;                    // check: every hull edge on exactly 2 faces = the faces found close the hull
				for (uint32 i = 0; i < NP && !R.bBad; ++i)                     // each half space = one face: its points sorted round, then a fan
				{
					const FVector4f Pl = V4(R); const FVector3f N(Pl.X, Pl.Y, Pl.Z);
					TArray<int32> On; for (int32 v = 0; v < V.Num(); ++v) if (FMath::Abs(FVector3f::DotProduct(N, V[v]) + Pl.W) < 1e-3f * Ext + 1e-5f) On.Add(v);
					if (On.Num() < 3) { ++Thin; continue; }
					FVector3f Mid = FVector3f::ZeroVector; for (int32 v : On) Mid += V[v]; Mid /= On.Num();
					const FVector3f U = (V[On[0]] - Mid).GetSafeNormal(), W = FVector3f::CrossProduct(N, U);
					auto Ang = [&](int32 a) { return FMath::Atan2(FVector3f::DotProduct(V[a] - Mid, W), FVector3f::DotProduct(V[a] - Mid, U)); };
					On.Sort([&](int32 a, int32 b) { return Ang(a) < Ang(b); });
					for (int32 k = 2; k < On.Num(); ++k) Tri(X, V[On[0]], V[On[k - 1]], V[On[k]]);
					for (int32 k = 0; k < On.Num(); ++k) { const int32 a = On[k], b = On[(k + 1) % On.Num()]; Edges.FindOrAdd(uint64(FMath::Min(a, b)) << 32 | uint32(FMath::Max(a, b)))++; }
				}
				int32 Open = 0; for (const TPair<uint64, int32>& E : Edges) if (E.Value != 2) ++Open;
				// a plane touching under 3 points is an extra (bevel) plane Havok keeps for its own tests, not a face, when the faces found close the hull
				if (Thin && !Open) Out.HitNotes.FindOrAdd(TEXT("convex extra plane (under 3 points; the hull's faces close it)")) += Thin;
				if (Open && V.Num() <= 128)                                    // the planes miss faces: the hull from the points themselves (every triangle with all points on one side)
				{
					Out.Hit.SetNum(HitStart);
					const float Eps = 1e-3f * Ext + 1e-5f; int32 Faces = 0;
					for (int32 a = 0; a < V.Num(); ++a) for (int32 b = a + 1; b < V.Num(); ++b) for (int32 c = b + 1; c < V.Num(); ++c)
					{
						const FVector3f N = FVector3f::CrossProduct(V[b] - V[a], V[c] - V[a]);
						if (N.SizeSquared() < Eps * Eps * 1e-2f) continue;
						const FVector3f Nn = N.GetSafeNormal(); bool bPos = false, bNeg = false;
						for (int32 p = 0; p < V.Num() && !(bPos && bNeg); ++p) { const float D = FVector3f::DotProduct(Nn, V[p] - V[a]); bPos |= D > Eps; bNeg |= D < -Eps; }
						if (bPos && bNeg) continue;
						if (bPos) Tri(X, V[a], V[c], V[b]); else Tri(X, V[a], V[b], V[c]);   // outward: all points behind the face
						++Faces;
					}
					Out.HitNotes.FindOrAdd(TEXT("convex hull rebuilt from its points (its planes missed faces)"))++;
				}
				else if (Open) Out.HitNotes.FindOrAdd(TEXT("convex hull NOT closed (over 128 points: faces from its planes kept)"))++;
			}
			else if (T == TEXT("bhkCapsuleShape") || T == TEXT("bhkSphereShape") || T == TEXT("bhkCylinderShape"))    // as an 8-sided tube with pointed ends (sphere: a zero-length tube; cylinder: flat ends)
			{
				R.Get<uint32>();
				float Rad = R.Get<float>();
				FVector3f A = FVector3f::ZeroVector, B = FVector3f::ZeroVector;
				if (T == TEXT("bhkCapsuleShape")) { R.Skip(8); A = R.V3(); Rad = R.Get<float>(); B = R.V3(); }
				if (T == TEXT("bhkCylinderShape")) { R.Skip(8); const FVector4f Va = V4(R), Vb = V4(R); A = {Va.X, Va.Y, Va.Z}; B = {Vb.X, Vb.Y, Vb.Z}; Rad = R.Get<float>(); R.Skip(12); }   // nif.xml: unused, vertex A / B (Vector4), cylinder radius, unused
				FVector3f Ax = B - A; if (Ax.IsNearlyZero()) Ax = FVector3f::UpVector; Ax.Normalize();
				FVector3f U = FVector3f::CrossProduct(Ax, FMath::Abs(Ax.Z) < 0.9f ? FVector3f::UpVector : FVector3f::ForwardVector).GetSafeNormal();
				const FVector3f W = FVector3f::CrossProduct(Ax, U);
				const float Tip = T == TEXT("bhkCylinderShape") ? 0.f : Rad;
				const FVector3f TipA = A - Ax * Tip, TipB = B + Ax * Tip;
				{ TArray<FVector3f> Hp = {TipA, TipB}; for (int k = 0; k < 8; ++k) { const FVector3f D0 = (U * FMath::Cos(k * UE_PI / 4) + W * FMath::Sin(k * UE_PI / 4)) * Rad; Hp.Add(A + D0); Hp.Add(B + D0); } Hull(X, Hp); }   // its convex part: the same 8-sided tube
				for (int k = 0; k < 8; ++k)
				{
					const float a0 = k * UE_PI / 4, a1 = (k + 1) * UE_PI / 4;
					const FVector3f D0 = (U * FMath::Cos(a0) + W * FMath::Sin(a0)) * Rad, D1 = (U * FMath::Cos(a1) + W * FMath::Sin(a1)) * Rad;
					Tri(X, A + D0, B + D1, B + D0); Tri(X, A + D0, A + D1, B + D1);   // sides point out (W = Ax x U turns the other way)
					Tri(X, TipA, A + D1, A + D0); Tri(X, TipB, B + D0, B + D1);
				}
			}
			else if (T == TEXT("bhkCompressedMeshShape")) { R.P = 52; Cms(R.Get<int32>(), X); }
			else if (T == TEXT("bhkPackedNiTriStripsShape")) { R.P = 52; Packed(R.Get<int32>(), X); }
			// from NifSkope src/gl/glnode.cpp drawHvkShape (BSD-3), used and edited: may differ from the source; checked against the game's files (DumpRefs -Models= collision / model size).
			// NifSkope draws these strips at 1/7 of the Havok-scaled frame (other shapes x10 there): the points are game units, not Havok units.
			else if (T == TEXT("bhkNiTriStripsShape"))
			{
				R.Skip(4 + 4 + 20 + 4 + 16);                                   // material, radius, unused, grow by, scale
				TArray<int32> Data; const uint32 N = R.Get<uint32>(); for (uint32 i = 0; i < N && !R.bBad; ++i) Data.Add(R.Get<int32>());
				R.Skip(int64(R.Get<uint32>()) * 4);                            // havok filters
				FXf G = X; G.S /= FNif::HavokScale;
				for (int32 Dr : Data)
				{
					FNifShape Tmp;
					if (!GeometryData(Dr, G, Tmp)) { Out.HitNotes.FindOrAdd(TEXT("bhkNiTriStripsShape data not read"))++; continue; }
					for (int32 t = 0; t + 2 < Tmp.Index.Num(); t += 3) if (FMath::Max3(Tmp.Index[t], Tmp.Index[t + 1], Tmp.Index[t + 2]) < uint32(Tmp.Pos.Num())) Out.Hit.Append({Tmp.Pos[Tmp.Index[t]], Tmp.Pos[Tmp.Index[t + 1]], Tmp.Pos[Tmp.Index[t + 2]]});
				}
				if (R.P != R.N) Out.HitNotes.FindOrAdd(TEXT("bhkNiTriStripsShape size"))++;
			}
			else Out.HitNotes.FindOrAdd(T)++;                                  // spheres, capsules, ... not read yet
			if (R.bBad) Out.HitNotes.FindOrAdd(T + TEXT(" ran past its end"))++;
		}

		void Packed(int32 I, const FXf& X)    // hkPackedNiTriStripsData: triangles + points (Skyrim LE)
		{
			FR R = Block(I);
			TArray<uint16> Ix; const uint32 NT = R.Get<uint32>();
			for (uint32 t = 0; t < NT && !R.bBad; ++t) { for (int k = 0; k < 3; ++k) Ix.Add(R.Get<uint16>()); R.Get<uint16>(); }   // triangle + welding
			const uint32 NV = R.Get<uint32>(); const bool bHalf = R.Get<uint8>() != 0;
			TArray<FVector3f> V;
			for (uint32 v = 0; v < NV && !R.bBad; ++v)
				if (bHalf) { FFloat16 H[3]; for (FFloat16& h : H) { const uint16 b = R.Get<uint16>(); FMemory::Memcpy(&h, &b, 2); } V.Add({H[0].GetFloat(), H[1].GetFloat(), H[2].GetFloat()}); }
				else V.Add(R.V3());
			for (int32 t = 0; t + 2 < Ix.Num(); t += 3)
				if (Ix[t] < V.Num() && Ix[t + 1] < V.Num() && Ix[t + 2] < V.Num()) Tri(X, V[Ix[t]], V[Ix[t + 1]], V[Ix[t + 2]]);
			if (R.bBad) Out.HitNotes.FindOrAdd(TEXT("hkPackedNiTriStripsData ran past its end"))++;
		}

		void Cms(int32 I, const FXf& X)    // bhkCompressedMeshShapeData (Skyrim SE): chunks of points (offset + n/1000) + big triangles
		{
			FR R = Block(I);
			R.Skip(16 + 4 + 32 + 2);                                           // bits/masks, error, AABB, welding + material type
			for (int k = 0; k < 3; ++k) R.Skip(int64(R.Get<uint32>()) * 4);   // materials 32/16/8 (unused)
			R.Skip(int64(R.Get<uint32>()) * 8);                                // chunk materials
			R.Get<uint32>();                                                   // named materials
			TArray<FXf> Tf; const uint32 NT = R.Get<uint32>();
			for (uint32 i = 0; i < NT && !R.bBad; ++i) { const FVector4f T = V4(R), Q = V4(R); FXf M = Rot(FQuat4f(Q.X, Q.Y, Q.Z, Q.W)); M.T = {T.X, T.Y, T.Z}; Tf.Add(M); }
			TArray<FVector3f> Big; const uint32 NB = R.Get<uint32>();
			for (uint32 i = 0; i < NB && !R.bBad; ++i) { const FVector4f P = V4(R); Big.Add({P.X, P.Y, P.Z}); }
			const uint32 NBT = R.Get<uint32>();
			for (uint32 i = 0; i < NBT && !R.bBad; ++i)
			{
				const uint16 A = R.Get<uint16>(), B = R.Get<uint16>(), C = R.Get<uint16>(); R.Skip(6);   // + material, welding
				if (A < Big.Num() && B < Big.Num() && C < Big.Num()) Tri(X, Big[A], Big[B], Big[C]);
			}
			const uint32 NC = R.Get<uint32>();
			for (uint32 c = 0; c < NC && !R.bBad; ++c)
			{
				const FVector4f Off = V4(R); R.Get<uint32>(); R.Get<uint16>();   // + material index, reference
				const uint16 Ti = R.Get<uint16>();
				const FXf CX = Ti < Tf.Num() ? X.Then(Tf[Ti]) : X;
				TArray<FVector3f> V; const uint32 NV = R.Get<uint32>() / 3;
				for (uint32 v = 0; v < NV && !R.bBad; ++v) { const float a = R.Get<uint16>(), b = R.Get<uint16>(), d = R.Get<uint16>(); V.Add(FVector3f(Off.X, Off.Y, Off.Z) + FVector3f(a, b, d) / 1000.f); }
				TArray<uint16> Ix; const uint32 NI = R.Get<uint32>(); for (uint32 i = 0; i < NI && !R.bBad; ++i) Ix.Add(R.Get<uint16>());
				TArray<uint16> St; const uint32 NS = R.Get<uint32>(); for (uint32 i = 0; i < NS && !R.bBad; ++i) St.Add(R.Get<uint16>());
				R.Skip(int64(R.Get<uint32>()) * 2);                            // welding
				auto Ok = [&](int32 k) { return Ix[k] < V.Num(); };
				int32 P = 0;
				for (uint16 L : St)                                            // strips first, then plain triangles
				{
					for (int32 k = 2; k < L && P + k < Ix.Num(); ++k)
						if (Ok(P + k - 2) && Ok(P + k - 1) && Ok(P + k))
						{
							// A strip reverses its index order on each odd triangle; retain parity even across degenerate joins.
							const int32 A = P + k - 2, B = P + k - 1;
							Tri(CX, V[Ix[(k & 1) ? B : A]], V[Ix[(k & 1) ? A : B]], V[Ix[P + k]]);
						}
					P += L;
				}
				for (; P + 2 < Ix.Num(); P += 3)
					if (Ok(P) && Ok(P + 1) && Ok(P + 2)) Tri(CX, V[Ix[P]], V[Ix[P + 1]], V[Ix[P + 2]]);
			}
			if (R.bBad) Out.HitNotes.FindOrAdd(TEXT("bhkCompressedMeshShapeData ran past its end"))++;
		}

		TArray<int32> LastExtras;   // extra data refs of the last AVObject read
		FXf AVObject(FR& R, const FString& T, FString* Name_)
		{
			LastCtrl = ObjectNET(R, T, Name_, &LastExtras);
			LastFlags = R.Get<uint32>();                                       // flags (bsver > 26)
			FXf X; X.T = R.V3();
			for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) X.M[r][c] = R.Get<float>();   // row by row, as OpenMW reads it (nif.xml's m11 m21 m31 names mislead)
			X.S = R.Get<float>();
			LastCollision = R.Get<int32>();                                    // collision object
			return X;
		}

		void Shader(int32 Ref, FNifShape& S)
		{
			S.Shader = Type(Ref);
			FR R = Block(Ref);
			if (R.bBad) return;
			const int32 Ctrl = ObjectNET(R, S.Shader);
			if (S.Shader == TEXT("BSLightingShaderProperty"))
			{
				S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>();
				S.UVOffset = {R.Get<float>(), R.Get<float>()}; S.UVScale = {R.Get<float>(), R.Get<float>()};
				FR T = Block(R.Get<int32>());
				if (!T.bBad) { const uint32 C = T.Get<uint32>(); for (uint32 i = 0; i < C && !T.bBad; ++i) S.Textures.Add(T.Sized()); }
				S.LightType = LastShaderType;                                  // nif.xml: emissive colour (3 floats), emissive multiple
				S.Emit.R = R.Get<float>(); S.Emit.G = R.Get<float>(); S.Emit.B = R.Get<float>(); S.EmitMult = R.Get<float>();
				R.Get<uint32>(); S.MatAlpha = R.Get<float>(); R.Get<float>();     // texture clamp mode, alpha, refraction strength
				S.Gloss = R.Get<float>();
				S.SpecColor.R = R.Get<float>(); S.SpecColor.G = R.Get<float>(); S.SpecColor.B = R.Get<float>(); S.SpecStrength = R.Get<float>();
				S.Effect1 = R.Get<float>(); S.Effect2 = R.Get<float>();
				if (S.LightType == 1 || S.LightType == 16) S.EnvScale = R.Get<float>();          // env map scale / eye cubemap scale
				else if (S.LightType == 5 || S.LightType == 6) { S.TypeTint.R = R.Get<float>(); S.TypeTint.G = R.Get<float>(); S.TypeTint.B = R.Get<float>(); }
				else if (S.LightType == 7) { S.ParallaxPasses = R.Get<float>(); S.ParallaxScale = R.Get<float>(); }
				else if (S.LightType == 11) { R.Get<float>(); R.Get<float>(); R.Get<float>(); R.Get<float>(); S.EnvScale = R.Get<float>(); }   // thickness, refraction, inner U/V scale, env strength
			}
			else if (S.Shader == TEXT("BSSkyShaderProperty"))                // nif.xml: flags, UV offset / scale, source texture, sky object type
			{
				S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>();
				S.UVOffset = {R.Get<float>(), R.Get<float>()}; S.UVScale = {R.Get<float>(), R.Get<float>()};
				S.Textures.Add(R.Sized()); S.SkyType = int32(R.Get<uint32>());
			}
			else if (S.Shader == TEXT("BSEffectShaderProperty"))
			{
				S.Flags1 = R.Get<uint32>(); S.Flags2 = R.Get<uint32>();
				S.UVOffset = {R.Get<float>(), R.Get<float>()}; S.UVScale = {R.Get<float>(), R.Get<float>()};
				S.Textures.Add(R.Sized());                                     // source texture
				R.Skip(1); S.LightInfluence = R.Get<uint8>(); R.Skip(2);           // clamp mode, lighting influence (0..255), env map min LOD, unused
				for (float& F : S.Falloff) F = R.Get<float>();
				S.BaseColor = R.C4();
				S.BaseScale = R.Get<float>(); S.SoftDepth = R.Get<float>();
				S.Textures.Add(R.Sized());                                     // greyscale (palette) texture
			}
			if (S.Shader == TEXT("BSLightingShaderProperty") || S.Shader == TEXT("BSEffectShaderProperty")) ShaderTracks(Ctrl, S);
		}
		// A shader / alpha controller (nif.xml NiTimeController 26 bytes, NiSingleInterpController interpolator, + Controlled Variable): the keys it plays
		// by itself (its own NiFloat / NiPoint3 interpolator) or in the model's looping sequence; false when only a sequence a script starts drives it.
		bool CtrlTrack(int32 C, FNifTrack& Tr, uint32& Var, bool bVar)
		{
			FR K = Block(C); K.Get<int32>();
			const uint16 Fl = K.Get<uint16>(); Tr.Freq = K.Get<float>(); Tr.Phase = K.Get<float>(); Tr.Start = K.Get<float>(); Tr.Stop = K.Get<float>(); K.Get<int32>();
			Tr.Cycle = (Fl >> 1) & 3;
			int32 Interp = K.Get<int32>();
			Var = bVar ? K.Get<uint32>() : 0;
			Ends(K, Type(C));
			if (Type(Interp) != TEXT("NiFloatInterpolator") && Type(Interp) != TEXT("NiPoint3Interpolator"))
			{
				LoopBlocks(); Interp = -1;
				for (const FBlockOfSeq& B : Loop) if (B.Ctrl == C) { Interp = B.Ref; Tr.Start = LoopStart; Tr.Stop = LoopStop; Tr.Freq = LoopFreq; Tr.Phase = 0; Tr.Cycle = 0; }
				if (Interp < 0) { Note(TEXT("shader controller: only in a sequence a script plays")); return false; }
			}
			const bool bP3 = Type(Interp) == TEXT("NiPoint3Interpolator");
			if (!bP3 && Type(Interp) != TEXT("NiFloatInterpolator")) { Note(TEXT("shader controller interpolator ") + Type(Interp)); return false; }
			FR I = Block(Interp);
			const FVector3f Pose = bP3 ? I.V3() : FVector3f(I.Get<float>(), 0, 0);
			const int32 Data = I.Get<int32>();
			Ends(I, Type(Interp));
			if (Data >= 0)                                                     // NiFloatData / NiPosData: KeyGroup (count, key type, keys; quadratic + 2 tangents, TBC + 3 floats)
			{
				FR D = Block(Data);
				const uint32 N = D.Get<uint32>(); const uint32 KT = N ? D.Get<uint32>() : 0;
				const int64 More = bP3 ? (KT == 2 ? 24 : KT == 3 ? 12 : 0) : (KT == 2 ? 8 : KT == 3 ? 12 : 0);
				for (uint32 k = 0; k < N && !D.bBad; ++k) { const float t = D.Get<float>(); const FVector3f V = bP3 ? D.V3() : FVector3f(D.Get<float>(), 0, 0); Tr.Keys.Add(FVector4f(t, V.X, V.Y, V.Z)); D.Skip(More); }
				Ends(D, Type(Data));
			}
			if (Tr.Keys.IsEmpty() && FMath::Abs(Pose.X) < 1e30f) Tr.Keys.Add(FVector4f(0, Pose.X, Pose.Y, Pose.Z));   // no keys: its pose value
			return Tr.Keys.Num() > 0;
		}
		// Lit / effect shader controllers -> tracks (nif.xml LightingShaderControlledFloat / Color, EffectShaderControlledVariable / Color).
		// U / V offset keys become a scroll speed (first to last key, x frequency) as the material slides UVs by UVSpeed.
		void ShaderTracks(int32 Ctrl, FNifShape& S)
		{
			const bool bLit = S.Shader == TEXT("BSLightingShaderProperty");
			static const TMap<uint32, FString> LitF = {{0, TEXT("Refraction")}, {8, TEXT("EnvScale")}, {9, TEXT("Gloss")}, {10, TEXT("SpecStrength")}, {11, TEXT("EmitMult")}, {12, TEXT("Alpha")}, {20, TEXT("UOffset")}, {21, TEXT("UScale")}, {22, TEXT("VOffset")}, {23, TEXT("VScale")}};
			static const TMap<uint32, FString> LitC = {{0, TEXT("SpecColor")}, {1, TEXT("EmitColor")}};
			static const TMap<uint32, FString> EffF = {{0, TEXT("EmitMult")}, {1, TEXT("FalloffStartAngle")}, {2, TEXT("FalloffStopAngle")}, {3, TEXT("FalloffStartOpacity")}, {4, TEXT("FalloffStopOpacity")}, {5, TEXT("Alpha")}, {6, TEXT("UOffset")}, {7, TEXT("UScale")}, {8, TEXT("VOffset")}, {9, TEXT("VScale")}};
			static const TMap<uint32, FString> EffC = {{0, TEXT("EmitColor")}};
			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16; ++n)
			{
				const FString CT = Type(c); const int32 Me = c;
				{ FR K = Block(c); c = K.Get<int32>(); }                       // next controller
				const TMap<uint32, FString>* Names = CT == TEXT("BSLightingShaderPropertyFloatController") ? &LitF : CT == TEXT("BSLightingShaderPropertyColorController") ? &LitC
					: CT == TEXT("BSEffectShaderPropertyFloatController") ? &EffF : CT == TEXT("BSEffectShaderPropertyColorController") ? &EffC : nullptr;
				if (!Names || (bLit != CT.StartsWith(TEXT("BSLighting")))) continue;
				FNifTrack Tr; uint32 Var = 0;
				if (!CtrlTrack(Me, Tr, Var, true)) continue;
				const FString* V = Names->Find(Var);
				if (!V) { Note(FString::Printf(TEXT("%s: controlled variable %u (no name in nif.xml)"), *CT, Var)); continue; }
				Tr.Var = *V;
				if ((Tr.Var == TEXT("UOffset") || Tr.Var == TEXT("VOffset")) && Tr.Keys.Num() >= 2)
				{
					const FVector4f& A = Tr.Keys[0]; const FVector4f& B = Tr.Keys.Last();
					if (B.X > A.X) (Tr.Var == TEXT("UOffset") ? S.UVSpeed.X : S.UVSpeed.Y) = (B.Y - A.Y) / (B.X - A.X) * Tr.Freq;
					continue;
				}
				S.Tracks.Add(MoveTemp(Tr));
			}
		}
		void Alpha(int32 Ref, FNifShape& S)
		{
			if (Type(Ref) != TEXT("NiAlphaProperty")) return;
			FR R = Block(Ref);
			const int32 Ctrl = ObjectNET(R, TEXT(""));
			S.AlphaFlags = R.Get<uint16>(); S.AlphaThreshold = R.Get<uint8>(); S.bAlpha = !R.bBad;
			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16; ++n)                  // BSNiAlphaPropertyTestRefController: the alpha-test threshold (0..255) animated
			{
				const int32 Me = c; { FR K = Block(c); c = K.Get<int32>(); }
				if (Type(Me) != TEXT("BSNiAlphaPropertyTestRefController")) continue;
				FNifTrack Tr; uint32 Var = 0;
				if (CtrlTrack(Me, Tr, Var, false)) { Tr.Var = TEXT("AlphaRef"); S.Tracks.Add(MoveTemp(Tr)); }
			}
		}

		bool TriShape(FR& R, const FXf& InX, FNifShape& S, bool bDynamic)    // BSTriShape and its children (SSE)
		{
			const FVector3f Center = R.V3(); const float Radius = R.Get<float>();   // bounding sphere (part's own space)
			const int32 Skin = R.Get<int32>();
			S.bSkinned = Skin >= 0;
			LastSkin = Skin;
			const FXf X = S.bSkinned ? FXf() : InX;                            // skinned: raw points, placed by their bones after the walk (Skinning)
			const int32 Sh = R.Get<int32>(), Al = R.Get<int32>();
			const uint64 Desc = R.Get<uint64>();
			const uint32 Tris = Bs >= 130 ? R.Get<uint32>() : R.Get<uint16>();
			const uint32 Verts = R.Get<uint16>();
			const uint32 DataSize = R.Get<uint32>();
			const uint32 Stride = uint32(Desc & 0xF) * 4;
			if (DataSize && DataSize != Stride * Verts + 6 * Tris) return false;   // size check from the header fields
			if (DataSize)
			{
				const int64 Base = R.P;
				R.Skip(int64(Stride) * Verts);
				if (R.bBad) return false;
				Points(R.D + Base, Verts, Desc, X, Center, Radius, S);
				for (uint32 t = 0; t < Tris * 3 && !R.bBad; ++t) S.Index.Add(R.Get<uint16>());
			}
			else if (S.bSkinned && !SkinPoints(Skin, X, Center, Radius, S)) return false;
			if (Bs == 100 && R.Get<uint32>()) R.Skip(int64(Verts) * 12 + int64(Tris) * 6);   // SSE particle data (half-float points + normals, triangles)
			if (bDynamic)                                                      // BSDynamicTriShape (FaceGen heads): the real points, Vector4 each
			{
				if (R.Get<uint32>() != Verts * 16 || R.bBad) { Why = TEXT("dynamic data size"); return false; }
				S.Pos.Reset(); S.Outside = 0;
				for (uint32 v = 0; v < Verts && !R.bBad; ++v)
				{
					const FVector3f P = R.V3(); R.Get<float>();
					if (FVector3f::Dist(P, Center) > Radius * 1.01f + 0.01f) ++S.Outside;
					S.Pos.Add(X.Point(P));
				}
			}
			Shader(Sh, S); Alpha(Al, S);
			return !R.bBad;
		}

		void Points(const uint8* Base, uint32 Verts, uint64 Desc, const FXf& X, const FVector3f& Center, float Radius, FNifShape& S)    // BSVertexDataSSE
		{
			const uint32 Attr = uint32(Desc >> 44), Stride = uint32(Desc & 0xF) * 4;
			const uint32 OUV = uint32(Desc >> 8 & 0xF) * 4, ONrm = uint32(Desc >> 16 & 0xF) * 4, OCol = uint32(Desc >> 24 & 0xF) * 4;
			for (uint32 v = 0; v < Verts; ++v)
			{
				const uint8* V = Base + int64(v) * Stride;
				float P[3]; FMemory::Memcpy(P, V, 12);                        // SSE: full float position
				if (FVector3f::Dist({P[0], P[1], P[2]}, Center) > Radius * 1.01f + 0.01f) ++S.Outside;
				S.Pos.Add(X.Point({P[0], P[1], P[2]}));
				if (Attr & 0x2) { FFloat16 U, W; FMemory::Memcpy(&U, V + OUV, 2); FMemory::Memcpy(&W, V + OUV + 2, 2); S.UV.Add({U.GetFloat(), W.GetFloat()}); }
				if (Attr & 0x8) { const uint8* N = V + ONrm; S.Normal.Add(X.Dir({N[0] / 255.f * 2 - 1, N[1] / 255.f * 2 - 1, N[2] / 255.f * 2 - 1}).GetSafeNormal()); }
				if (Attr & 0x20) { const uint8* C = V + OCol; S.Color.Add(FColor(C[0], C[1], C[2], C[3])); }
			}
		}

		// SSE skinned parts (tree branches, NPCs): the points live in NiSkinPartition (nif.xml NiSkinPartition + SkinPartition),
		// drawn in the pose the file stores them (no bones moved yet).
		bool SkinPoints(int32 Skin, const FXf& X, const FVector3f& Center, float Radius, FNifShape& S)
		{
			FR I = Block(Skin);
			I.Get<int32>();                                                    // NiSkinData
			const int32 Part = I.Get<int32>();
			if (I.bBad || Type(Part) != TEXT("NiSkinPartition")) { Why = TEXT("no skin partition"); return false; }
			FR P = Block(Part);
			const uint32 NP = P.Get<uint32>(), SkinBytes = P.Get<uint32>(), VSize = P.Get<uint32>();
			const uint64 Desc = P.Get<uint64>();
			if (VSize == 0 || VSize != uint32(Desc & 0xF) * 4 || SkinBytes % VSize) { Why = TEXT("skin vertex size"); return false; }
			const uint32 Verts = SkinBytes / VSize;
			const int64 Base = P.P;
			P.Skip(SkinBytes);
			if (P.bBad) { Why = TEXT("skin data cut short"); return false; }
			Points(P.D + Base, Verts, Desc, X, Center, Radius, S);
			for (uint32 p = 0; p < NP && !P.bBad; ++p)                         // each partition: triangles in its own numbering, mapped back by the vertex map
			{
				const uint16 NV = P.Get<uint16>(), NT = P.Get<uint16>(), NB = P.Get<uint16>(), NS = P.Get<uint16>(), NW = P.Get<uint16>();
				P.Skip(int64(NB) * 2);                                         // bones
				TArray<uint16> Map;
				if (P.Get<uint8>()) for (uint16 v = 0; v < NV; ++v) Map.Add(P.Get<uint16>());
				if (P.Get<uint8>()) P.Skip(int64(NV) * NW * 4);                // weights
				TArray<uint16> Len; for (uint16 s = 0; s < NS; ++s) Len.Add(P.Get<uint16>());
				TArray<uint16> Tri;
				if (P.Get<uint8>())
				{
					if (NS) for (uint16 L : Len) P.Skip(int64(L) * 2);       // strips: not used by SSE (Triangles Copy below has them)
					else for (uint32 t = 0; t < uint32(NT) * 3; ++t) Tri.Add(P.Get<uint16>());
				}
				if (P.Get<uint8>()) P.Skip(int64(NV) * NW);                    // bone indices
				P.Get<uint8>(); P.Get<uint8>(); P.Get<uint64>();               // LOD level, global VB, vertex desc
				TArray<uint16> Copy; for (uint32 t = 0; t < uint32(NT) * 3; ++t) Copy.Add(P.Get<uint16>());
				const bool bGlobal = !Copy.ContainsByPredicate([Verts](uint16 i) { return i >= Verts; });
				if (bGlobal) S.Index.Append(Copy);                             // Triangles Copy: already in the shared point list
				else for (uint16 i : Tri) S.Index.Add(i < Map.Num() ? Map[i] : 0xFFFF);
				++(bGlobal ? Out.SkinCopy : Out.SkinMapped);
			}
			if (P.bBad) { Why = TEXT("skin partition cut short"); return false; }
			return true;
		}

		bool Geometry(FR& R, const FXf& X, FNifShape& S)    // NiTriShape / NiTriStrips / BSLODTriShape (NiGeometry + data block)
		{
			const int32 Data = R.Get<int32>();
			S.bSkinned = R.Get<int32>() >= 0;
			R.Skip(int64(R.Get<uint32>()) * 4); R.Get<int32>(); R.Get<uint8>();   // material data
			const int32 Sh = R.Get<int32>(), Al = R.Get<int32>();
			if (R.bBad) return false;
			if (!GeometryData(Data, X, S)) return false;
			Shader(Sh, S); Alpha(Al, S);
			return true;
		}
		bool GeometryData(int32 Data, const FXf& X, FNifShape& S)    // NiTriShapeData / NiTriStripsData: points, normals, colours, UVs, triangles
		{
			const FString DT = Type(Data);
			FR D = Block(Data);                                                // NiGeometryData inherits NiObject: no name fields
			D.Get<int32>();                                                    // group id
			const uint32 Verts = D.Get<uint16>();
			D.Skip(2);                                                         // keep + compress flags
			if (D.Get<uint8>()) for (uint32 v = 0; v < Verts; ++v) S.Pos.Add(X.Point(D.V3()));
			const uint16 Flags = D.Get<uint16>();                              // BS data flags (BS202)
			D.Get<uint32>();                                                   // material CRC
			if (D.Get<uint8>())
			{
				for (uint32 v = 0; v < Verts; ++v) S.Normal.Add(X.Dir(D.V3()).GetSafeNormal());
				if (Flags & 0x1000) D.Skip(int64(Verts) * 24);                // tangents + bitangents
			}
			D.Skip(16);                                                        // bounding sphere
			if (D.Get<uint8>()) for (uint32 v = 0; v < Verts; ++v) { const float C[4] = {D.Get<float>(), D.Get<float>(), D.Get<float>(), D.Get<float>()}; S.Color.Add(FLinearColor(C[0], C[1], C[2], C[3]).ToFColor(false)); }
			if (Flags & 1) for (uint32 v = 0; v < Verts; ++v) { const float U = D.Get<float>(); S.UV.Add({U, D.Get<float>()}); }
			D.Get<uint16>(); D.Get<int32>();                                   // consistency, additional data
			const uint32 Tris = D.Get<uint16>();
			if (DT == TEXT("NiTriShapeData"))
			{
				D.Get<uint32>();
				if (D.Get<uint8>()) for (uint32 t = 0; t < Tris * 3 && !D.bBad; ++t) S.Index.Add(D.Get<uint16>());
			}
			else if (DT == TEXT("NiTriStripsData"))
			{
				TArray<uint16> Len; const uint32 Strips = D.Get<uint16>();
				for (uint32 i = 0; i < Strips; ++i) Len.Add(D.Get<uint16>());
				if (D.Get<uint8>())
					for (uint16 L : Len)
					{
						TArray<uint16> Pt; for (uint16 i = 0; i < L; ++i) Pt.Add(D.Get<uint16>());
						for (int32 i = 2; i < Pt.Num(); ++i)                    // strip -> triangles, every other one flipped, degenerate ones dropped
						{
							const uint16 A = Pt[i - 2], B = Pt[i - 1], C = Pt[i];
							if (A == B || B == C || A == C) continue;
							if (i & 1) S.Index.Append({A, C, B}); else S.Index.Append({A, B, C});
						}
					}
			}
			else { Why = TEXT("data block ") + DT; return false; }
			if (D.bBad) Why = FString::Printf(TEXT("%s ran past its end (verts %u, flags %04X, size %lld)"), *DT, Verts, Flags, D.N);
			return !D.bBad;
		}

		void Note(const FString& S) { Out.FxNotes.FindOrAdd(S)++; }
		float FloatMean(int32 Interp)    // NiFloatInterpolator: its pose value, or the mean of its NiFloatData keys
		{
			FR In = Block(Interp);
			const float Value = In.Get<float>();
			FR F = Block(In.Get<int32>());
			if (F.bBad) return Value < 1e30f ? Value : 0;
			const uint32 Keys = F.Get<uint32>(); const uint32 KT = Keys ? F.Get<uint32>() : 0; const int64 Step = KT == 2 ? 16 : KT == 3 ? 20 : 8;
			float Sum = 0;                                                     // ponytail: mean of the key values, not the timed curve
			for (uint32 k = 0; k < Keys && !F.bBad; ++k) { F.Get<float>(); Sum += F.Get<float>(); F.Skip(Step - 8); }
			if (Keys > 2) Note(TEXT("float keys: more than 2 (mean used)"));
			return Keys && !F.bBad ? Sum / Keys : 0;
		}
		bool BoolAny(int32 Interp, TArray<FVector2f>* Keys_ = nullptr)    // NiBool(Timeline)Interpolator: true if its value or any NiBoolData key is true; Keys_: (time, on) per key
		{
			FR In = Block(Interp);
			const uint8 Value = In.Get<uint8>();
			FR D = Block(In.Get<int32>());
			if (D.bBad) return Value == 1;
			const uint32 Keys = D.Get<uint32>(); const uint32 KT = Keys ? D.Get<uint32>() : 0; const int64 Step = KT == 2 ? 7 : KT == 3 ? 17 : 5;   // time + byte (quadratic: + 2 bytes, TBC: + 3 floats)
			bool bAny = false;
			for (uint32 k = 0; k < Keys && !D.bBad; ++k) { const float T = D.Get<float>(); const bool bOn = D.Get<uint8>() != 0; bAny |= bOn; if (Keys_) Keys_->Add({T, bOn ? 1.f : 0.f}); D.Skip(Step - 5); }
			return bAny;
		}
		struct FBlockOfSeq { int32 Ref, Ctrl; FString Node, Interp; };
		TArray<FBlockOfSeq> Loop; TSet<int32> InSeq; bool bLoopRead = false; float LoopStart = 0, LoopStop = 0, LoopFreq = 1;   // InSeq: controllers any sequence drives
		struct FPlayed { FString Name; TArray<FBlockOfSeq> Bl; uint32 Cycle = 2; float Fq = 1, T0 = 0, T1 = 0; };
		TArray<FPlayed> Played;                                                // every other sequence (Open, Close, Pull ...): played when the object is used or a script asks
		// The sequence a placed effect plays by itself: the first looping one (cycle 0) of the model's NiControllerManager.
		// ponytail: rule read off the game's MSTT effects (no scripts: Idle, AnimIdle01, mLoop all loop); unchecked in game.
		const TArray<FBlockOfSeq>& LoopBlocks()
		{
			if (bLoopRead) return Loop;
			bLoopRead = true;
			bool bLoopFound = false;
			const int32 Man = Out.BlockTypes.IndexOfByKey(TEXT("NiControllerManager"));
			FR M = Block(Man);
			M.Skip(26 + 1);                                                    // time controller base, cumulative
			const uint32 NS = M.Get<uint32>();
			for (uint32 q = 0; q < NS && !M.bBad; ++q)
			{
				FR S = Block(M.Get<int32>());
				const FString SqName = Name(S.Get<uint32>());
				TArray<FBlockOfSeq> Bl; const uint32 NB = S.Get<uint32>(); S.Get<uint32>();
				for (uint32 k = 0; k < NB && !S.bBad; ++k)                     // ControlledBlock (20.2.0.7): interp, controller, priority, 5 strings
				{
					FBlockOfSeq B; B.Ref = S.Get<int32>(); B.Ctrl = S.Get<int32>(); S.Get<uint8>();
					B.Node = Name(S.Get<uint32>()); S.Get<uint32>(); S.Get<uint32>(); S.Get<uint32>(); B.Interp = Name(S.Get<uint32>());
					Bl.Add(B); InSeq.Add(B.Ctrl);
				}
				S.Get<float>(); S.Get<int32>();
				const uint32 Cycle = S.Get<uint32>(); const float Fq = S.Get<float>(); const float T0 = S.Get<float>(), T1 = S.Get<float>();   // cycle, frequency, start, stop
				if (!S.bBad && Cycle == 0 && !bLoopFound) { Loop = MoveTemp(Bl); bLoopFound = true; LoopStart = T0; LoopStop = T1; LoopFreq = Fq; }   // CYCLE_LOOP
				else if (!S.bBad) Played.Add({SqName, MoveTemp(Bl), Cycle, Fq, T0, T1});
			}
			return Loop;
		}
		void Ends(const FR& R, const FString& T) { if (R.bBad || R.P != R.N) Note(FString::Printf(TEXT("%s size: read %lld of %lld"), *T, R.P, R.N)); }   // self-check: bytes read == block size
		FXf At(int32 Ref, const FXf& Else) { const FXf* X = NodeX.Find(Ref); if (!X && Ref >= 0) Note(TEXT("pointed-at object not in the walk")); return X ? *X : Else; }

		// A node that moves by itself: its own NiTransformController (playing alone, timing from the controller), or a
		// NiTransformInterpolator for its name in the looping sequence (timing from the sequence). Returns the new anim or -1.
		static FQuat4f TurnOf(const FXf& Own)    // the node's turn as a quaternion (UE matrices take row vectors: the transpose)
		{
			FMatrix44f Mu = FMatrix44f::Identity;
			for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) Mu.M[k][r] = Own.M[r][k];
			FQuat4f Q(Mu); Q.Normalize(); return Q;
		}
		int32 MakeAnim(int32 I, const FString& NodeName, int32 Ctrl, const FXf& Rel, int32 ParentAnim, const FXf& Own, int32 Board = -1)
		{
			FNifAnim A; int32 Interp = -1;
			A.Billboard = Board;
			// A mesh that names a behaviour graph: its keyed controllers are a baked preview the graph replaces (OpenSky object-animation.md),
			// so they do not play (still at rest; sequences + billboards below still work). DK_GRAPH_BAKED=1: play them as before.
			// ponytail: lag bones (BSLagBoneController) are not read at all yet, so on such meshes nothing trails.
			static const bool bKeepBaked = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GRAPH_BAKED")) == TEXT("1");
			if (!Out.BehaviorGraph.IsEmpty() && !bKeepBaked) Ctrl = -1;
			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16 && Interp < 0; ++n)
			{
				const int32 Self = c;
				const FString CT = Type(c);
				FR K = Block(c);
				c = K.Get<int32>();
				if (CT != TEXT("NiTransformController")) continue;
				const uint16 Fl = K.Get<uint16>(); A.Freq = K.Get<float>(); A.Phase = K.Get<float>(); A.Start = K.Get<float>(); A.Stop = K.Get<float>(); K.Get<int32>();
				A.Cycle = (Fl >> 1) & 3;
				const int32 In = K.Get<int32>();
				if (Type(In) == TEXT("NiTransformInterpolator")) Interp = In;
				else if (Type(In) == TEXT("NiBlendTransformInterpolator"))         // the manager's sequences drive it
					for (const FBlockOfSeq& B : LoopBlocks())
						if (B.Ctrl == Self && Type(B.Ref) == TEXT("NiTransformInterpolator")) { Interp = B.Ref; A.Start = LoopStart; A.Stop = LoopStop; A.Freq = LoopFreq; A.Phase = 0; A.Cycle = 0; A.bSeq = true; }
			}
			if (Interp < 0 && !NodeName.IsEmpty() && (Out.BehaviorGraph.IsEmpty() || bKeepBaked))   // shared controller on the root (NiMultiTargetTransformController): the looping sequence names the node
				for (const FBlockOfSeq& B : LoopBlocks())
					if (B.Node == NodeName && Type(B.Ref) == TEXT("NiTransformInterpolator")) { Interp = B.Ref; A.Start = LoopStart; A.Stop = LoopStop; A.Freq = LoopFreq; A.Phase = 0; A.Cycle = 0; A.bSeq = true; }
			if (Interp < 0 && Board >= 0)                                      // a still billboard: a mover with no keys (turned to the camera each frame)
			{
				A.RestT = Own.T; A.RestS = Own.S; A.RestQ = TurnOf(Own);
				A.Parent = ParentAnim; A.Pre = ToXf(Rel); A.Node = NodeName;
				return Out.Anims.Add(MoveTemp(A));
			}
			if (Interp < 0 && !NodeName.IsEmpty())                             // a node only played sequences move (doors' Open / Close): still at its own pose until one plays
			{
				LoopBlocks();
				TArray<TPair<int32, int32>> Its;                                   // (played sequence, its interpolator for this node)
				for (int32 q = 0; q < Played.Num(); ++q) for (const FBlockOfSeq& B : Played[q].Bl) if (B.Node == NodeName && Type(B.Ref) == TEXT("NiTransformInterpolator")) Its.Add({q, B.Ref});
				if (!Its.IsEmpty())
				{
					A.RestT = Own.T; A.RestS = Own.S; A.RestQ = TurnOf(Own); A.bSeq = true;
					A.Parent = ParentAnim; A.Pre = ToXf(Rel); A.Node = NodeName;
					const int32 Ai = Out.Anims.Add(A);
					for (const TPair<int32, int32>& It : Its)
					{
						const FPlayed& Q = Played[It.Key];
						FNif::FSeqTrack& Tr = Out.SeqTracks.AddDefaulted_GetRef();
						Tr.Seq = Q.Name; Tr.Anim = Ai; Tr.Keys = Out.Anims[Ai];
						Tr.Keys.Start = Q.T0; Tr.Keys.Stop = Q.T1; Tr.Keys.Freq = Q.Fq; Tr.Keys.Phase = 0; Tr.Keys.Cycle = Q.Cycle;
						ReadKeys(It.Value, Tr.Keys, Own);
					}
					return Ai;
				}
			}
			if (Interp < 0) return -1;
			ReadKeys(Interp, A, Own);
			if (A.QT.IsEmpty() && A.TK.IsEmpty() && A.SK.IsEmpty() && A.Eul[0].IsEmpty() && A.Eul[1].IsEmpty() && A.Eul[2].IsEmpty() && Board < 0) return -1;   // nothing moves
			A.Parent = ParentAnim; A.Pre = ToXf(Rel); A.Node = NodeName;
			return Out.Anims.Add(MoveTemp(A));
		}
		void ReadKeys(int32 Interp, FNifAnim& A, const FXf& Own)   // a NiTransformInterpolator: its pose (missing channels: the node's own) + its NiTransformData keys
		{
			FR R = Block(Interp);
			A.RestT = R.V3(); const float w = R.Get<float>(), x = R.Get<float>(), y = R.Get<float>(), z = R.Get<float>(); A.RestQ = FQuat4f(x, y, z, w); A.RestS = R.Get<float>();
			if (!(FMath::Abs(A.RestT.X) < 1e30f)) A.RestT = Own.T;                // a channel with no pose value (nif.xml INV_FLT): the node's own
			if (!(FMath::Abs(A.RestS) < 1e30f)) A.RestS = Own.S;
			const bool bPoseTurn = FMath::Abs(w) < 1e30f;
			if (!bPoseTurn)
			{
				A.RestQ = TurnOf(Own);
				float M[3][3], Df = 0; QuatRows(A.RestQ, M);                   // check: back to rows gives the node's turn
				for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) Df = FMath::Max(Df, FMath::Abs(M[r][k] - Own.M[r][k]));
				Note(Df < 1e-3f ? TEXT("rest turn taken from the node: round trip ok") : TEXT("rest turn taken from the node: round trip WRONG"));
			}
			if (bPoseTurn)                                            // check the quaternion maths: rest pose turn vs the node's stored turn
			{
				float M[3][3]; QuatRows(A.RestQ, M);
				float Same = 0, Turned = 0;
				for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) { Same = FMath::Max(Same, FMath::Abs(M[r][k] - Own.M[r][k])); Turned = FMath::Max(Turned, FMath::Abs(M[k][r] - Own.M[r][k])); }
				if (Same < 1e-3f) ++Out.RestSame; else if (Turned < 1e-3f) ++Out.RestTurned;
			}
			FR D = Block(R.Get<int32>());
			if (!D.bBad)                                                       // NiTransformData (NiKeyframeData)
			{
				const uint32 NR = D.Get<uint32>();
				if (NR)
				{
					const uint32 RT = D.Get<uint32>();
					if (RT != 4) for (uint32 k = 0; k < NR && !D.bBad; ++k) { A.QT.Add(D.Get<float>()); const float qw = D.Get<float>(), qx = D.Get<float>(), qy = D.Get<float>(), qz = D.Get<float>(); A.QV.Add(FQuat4f(qx, qy, qz, qw)); if (RT == 3) D.Skip(12); }
					else for (int e = 0; e < 3; ++e) FloatKeys(D, A.Eul[e]);
				}
				const uint32 NT = D.Get<uint32>();
				if (NT)
				{
					const uint32 KT = D.Get<uint32>();
					for (uint32 k = 0; k < NT && !D.bBad; ++k) { const float t = D.Get<float>(); const FVector3f V = D.V3(); A.TK.Add(FVector4f(t, V.X, V.Y, V.Z)); D.Skip(KT == 2 ? 24 : KT == 3 ? 12 : 0); }
				}
				FloatKeys(D, A.SK);
				if (D.bBad || D.P != D.N) { Note(TEXT("NiTransformData size")); A.QT.Reset(); A.QV.Reset(); A.TK.Reset(); A.SK.Reset(); for (auto& E : A.Eul) E.Reset(); }
				if (A.Eul[0].Num() + A.Eul[1].Num() + A.Eul[2].Num() > 0)         // check the X/Y/Z order: first keys vs the node's stored turn
				{
					const float E[3] = {A.Eul[0].Num() ? A.Eul[0][0].Y : 0.f, A.Eul[1].Num() ? A.Eul[1][0].Y : 0.f, A.Eul[2].Num() ? A.Eul[2][0].Y : 0.f};
					const FQuat4f Qx(FVector3f(1, 0, 0), E[0]), Qy(FVector3f(0, 1, 0), E[1]), Qz(FVector3f(0, 0, 1), E[2]);
					const FQuat4f Orders[2] = {Qz * Qy * Qx, Qx * Qy * Qz};
					const TCHAR* Names_[2] = {TEXT("Rz Ry Rx"), TEXT("Rx Ry Rz")};
					bool bAny = false;
					for (int o = 0; o < 2; ++o)
					{
						float M[3][3]; QuatRows(FQuat4f(Orders[o].X, Orders[o].Y, Orders[o].Z, Orders[o].W), M);
						float Df = 0; for (int r = 0; r < 3; ++r) for (int k = 0; k < 3; ++k) Df = FMath::Max(Df, FMath::Abs(M[r][k] - Own.M[r][k]));
						if (Df < 1e-3f) { Note(FString(TEXT("X/Y/Z keys: first keys = node turn with ")) + Names_[o]); bAny = true; }
					}
					if (!bAny) Note(TEXT("X/Y/Z keys: first keys differ from the node turn (no check)"));
				}
			}
		}
		void FloatKeys(FR& D, TArray<FVector2f>& Out_)    // KeyGroup<float>
		{
			const uint32 N = D.Get<uint32>(); if (!N) return;
			const uint32 KT = D.Get<uint32>();
			for (uint32 k = 0; k < N && !D.bBad; ++k) { const float t = D.Get<float>(); Out_.Add({t, D.Get<float>()}); D.Skip(KT == 2 ? 8 : KT == 3 ? 12 : 0); }
		}

		FNifParticles::FSpawn Spawn(int32 Ref)    // NiPSysSpawnModifier (nif.xml): modifier head, generations, chance, min / max count, speed / direction variation, life, life variation
		{
			FNifParticles::FSpawn Sp;
			if (Type(Ref) != TEXT("NiPSysSpawnModifier")) { if (Ref >= 0) Note(TEXT("spawn modifier is ") + Type(Ref)); return Sp; }
			FR B = Block(Ref); B.Get<uint32>(); B.Get<uint32>(); B.Get<int32>(); B.Get<uint8>();   // name, order, target, active (ponytail: used by its caller whatever the active flag says: unchecked)
			Sp.Gens = B.Get<uint16>(); Sp.Chance = B.Get<float>(); Sp.MinN = B.Get<uint16>(); Sp.MaxN = B.Get<uint16>();
			Sp.SpeedVar = B.Get<float>(); Sp.DirVar = B.Get<float>(); Sp.Life = B.Get<float>(); Sp.LifeVar = B.Get<float>();
			Ends(B, TEXT("NiPSysSpawnModifier"));
			Sp.bOn = !B.bBad;
			return Sp;
		}
		// NiParticleSystem + NiPSysData + modifiers + emitter controller (layouts: nif.xml, Skyrim LE/SE)
		void Particles(int32 I, const FXf& X)
		{
			FR R = Block(I);
			FNifParticles P;
			AVObject(R, Type(I), &P.Look.Name);
			const int32 Ctrl = LastCtrl;
			int32 Data = -1, Sh, Al;
			if (Bs >= 100) { R.Skip(16); R.Get<int32>(); Sh = R.Get<int32>(); Al = R.Get<int32>(); R.Get<uint64>(); R.Skip(8); Data = R.Get<int32>(); }   // bound, skin, shader, alpha, vertex desc, far/near, data
			else { Data = R.Get<int32>(); R.Get<int32>(); R.Skip(int64(R.Get<uint32>()) * 4); R.Get<int32>(); R.Get<uint8>(); Sh = R.Get<int32>(); Al = R.Get<int32>(); R.Skip(8); }
			P.bWorld = R.Get<uint8>() != 0;
			TArray<int32> Mods; const uint32 NM = R.Get<uint32>();
			for (uint32 m = 0; m < NM && !R.bBad; ++m) Mods.Add(R.Get<int32>());
			Ends(R, TEXT("NiParticleSystem"));
			Shader(Sh, P.Look); Alpha(Al, P.Look);
			if (const int32* NA = NodeAnim.Find(I)) P.Anim = *NA;
			P.At = X.T; P.AxisX = X.Dir({1, 0, 0}); P.AxisY = X.Dir({0, 1, 0}); P.AxisZ = X.Dir({0, 0, 1});

			FR D = Block(Data);                                                // NiPSysData (BS202: no per-particle arrays)
			D.Get<int32>(); P.Max = D.Get<uint16>(); D.Skip(3); D.Skip(2 + 4 + 1 + 16 + 1 + 2 + 4);   // group, max, keep/compress/has verts, flags, CRC, normals, bound, colours, consistency, additional
			D.Skip(1 + 2 + 5);                                                 // has radii, num active, has sizes / rotations / angles / axes / texture indices
			const uint32 NF = D.Get<uint32>();
			for (uint32 f = 0; f < NF && !D.bBad; ++f) P.Frames.Add(V4(D));
			D.Skip(4 + 2 + 12 + 1);                                            // aspect ratio, flags, speed-to-aspect x3, has rotation speeds
			if (Type(Data) == TEXT("BSStripPSysData")) { P.bStrip = true; P.StripPoints = D.Get<uint16>(); P.StripCap[0] = D.Get<float>(); P.StripCap[1] = D.Get<float>(); D.Get<uint8>(); }   // max points, start / end cap size, z prepass
			Ends(D, Type(Data));

			bool bEmitter = false;
			for (int32 M : Mods)
			{
				const FString T = Type(M);
				FR B = Block(M);
				B.Get<uint32>(); B.Get<uint32>(); B.Get<int32>();                  // name, order, target
				if (!B.Get<uint8>()) { Note(T + TEXT(" off")); continue; }
				if (T == TEXT("NiPSysBoxEmitter") || T == TEXT("NiPSysSphereEmitter") || T == TEXT("NiPSysCylinderEmitter") || T == TEXT("NiPSysMeshEmitter"))
				{
					if (bEmitter) { Note(TEXT("second emitter (not used)")); continue; }
					bEmitter = true; P.Emitter = T;
					P.Speed = B.Get<float>(); P.SpeedVar = B.Get<float>(); P.Decl = B.Get<float>(); P.DeclVar = B.Get<float>(); P.Planar = B.Get<float>(); P.PlanarVar = B.Get<float>();
					P.Color = B.C4();
					P.Radius = B.Get<float>(); P.RadiusVar = B.Get<float>(); P.Life = B.Get<float>(); P.LifeVar = B.Get<float>();
					if (T == TEXT("NiPSysMeshEmitter"))
					{
						TArray<int32> Meshes; const uint32 NMesh = B.Get<uint32>();
						for (uint32 m = 0; m < NMesh && !B.bBad; ++m) Meshes.Add(B.Get<int32>());
						P.VelType = B.Get<uint32>(); P.EmitFrom = B.Get<uint32>(); P.EmitAxis = B.V3();
						for (int32 Me : Meshes)                                    // the emitter meshes' points + triangles, model space (hidden helper shapes too)
						{
							const FString MT = Type(Me);
							FR Mr = Block(Me);
							FNifShape S;
							const FXf MX = At(Me, X);
							AVObject(Mr, MT, &S.Name);
							const bool bGeo = MT == TEXT("NiTriShape") || MT == TEXT("NiTriStrips") || MT == TEXT("BSLODTriShape");
							const bool bOk = bGeo ? Geometry(Mr, MX, S) : MT.StartsWith(TEXT("BS")) && MT.Contains(TEXT("TriShape")) && TriShape(Mr, MX, S, MT == TEXT("BSDynamicTriShape"));
							if (!bOk || S.Pos.IsEmpty()) { Note(TEXT("mesh emitter shape not read: ") + MT); continue; }
						if (S.bSkinned && !bGeo) for (FVector3f& Pt : S.Pos) Pt = MX.Point(Pt);   // ponytail: skinned emitter shapes by their node, not bones
							const uint32 Base = P.EmitPos.Num();
							P.EmitPos.Append(S.Pos);
							for (int32 v = 0; v < S.Pos.Num(); ++v) P.EmitNormal.Add(S.Normal.IsValidIndex(v) ? S.Normal[v] : FVector3f::UpVector);
							for (uint32 Ix : S.Index) P.EmitTri.Add(Base + Ix);
						}
						if (P.EmitPos.IsEmpty()) Note(TEXT("mesh emitter with no points (sent from its system's centre)"));
					}
					else
					{
						const int32 Eo = B.Get<int32>();
						const FXf E = At(Eo, X);
						if (const int32* EA = NodeAnim.Find(Eo)) P.Anim = *EA;
						P.At = E.T; P.AxisX = E.Dir({1, 0, 0}); P.AxisY = E.Dir({0, 1, 0}); P.AxisZ = E.Dir({0, 0, 1});
						if (T == TEXT("NiPSysBoxEmitter")) P.Box = B.V3() * E.S;
						else if (T == TEXT("NiPSysSphereEmitter")) P.Box.X = B.Get<float>() * E.S;
						else { P.Box.X = B.Get<float>() * E.S; P.Box.Z = B.Get<float>() * E.S; }
					}
				}
				else if (T == TEXT("NiPSysGravityModifier"))
				{
					const FXf G = At(B.Get<int32>(), X);
					const FVector3f Axis = B.V3(); P.Decay = B.Get<float>(); const float Strength = B.Get<float>(); const uint32 Force = B.Get<uint32>(); P.GravityAt = G.T;
					P.Turbulence = B.Get<float>(); B.Get<float>(); const bool bAligned = B.Get<uint8>() != 0;
					if (Force == 1) P.SphereGravity += Strength;                // FORCE_SPHERICAL: toward the gravity object
					else P.Gravity += (bAligned ? Axis : G.Dir(Axis)).GetSafeNormal() * Strength;
				}
				else if (T == TEXT("NiPSysAgeDeathModifier")) { const bool bOn = B.Get<uint8>() != 0; const int32 Sp = B.Get<int32>(); if (bOn) P.DeathSpawn = Spawn(Sp); }
				else if (T == TEXT("NiPSysSpawnModifier")) { Spawn(M); B.P = B.N; }             // in the list it spawns nothing by itself (age-death / colliders use it): read for its size check
				else if (T == TEXT("NiPSysPositionModifier")) {}                   // no fields: particles move by their speed (the sim does)
				else if (T == TEXT("NiPSysBoundUpdateModifier")) B.Get<uint16>();   // update skip: bounds only (UE bounds its own)
				else if (T == TEXT("BSPSysLODModifier")) for (float& F : P.Lod) F = B.Get<float>();
				else if (T == TEXT("BSPSysStripUpdateModifier")) P.StripDelta = B.Get<float>();
				else if (T == TEXT("NiPSysBombModifier"))
				{
					FNifParticles::FBomb& Bm = P.Bombs.AddDefaulted_GetRef();
					const FXf O = At(B.Get<int32>(), X); const FVector3f Ax = B.V3();
					Bm.At = O.T; Bm.Axis = O.Dir(Ax).GetSafeNormal(); Bm.Decay = B.Get<float>(); Bm.DeltaV = B.Get<float>(); Bm.DecayType = B.Get<uint32>(); Bm.Symmetry = B.Get<uint32>();
				}
				else if (T == TEXT("BSPSysInheritVelocityModifier")) { B.Get<int32>(); P.InheritChance = B.Get<float>(); P.InheritMult = B.Get<float>(); P.InheritVar = B.Get<float>(); }   // inherit object: the emitter's own node (ponytail: its spot is taken)
				else if (T == TEXT("NiPSysColliderManager"))
				{
					for (int32 Cr = B.Get<int32>(), n = 0; Cr >= 0 && n < 16; ++n)       // the collider chain (Next Collider)
					{
						const FString CT = Type(Cr);
						FR K = Block(Cr);
						FNifParticles::FCollider Co;
						Co.Bounce = K.Get<float>(); const bool bSpawn = K.Get<uint8>() != 0; Co.bDie = K.Get<uint8>() != 0; const int32 Sp = K.Get<int32>(); K.Get<int32>();
						const int32 Next = K.Get<int32>(); const FXf O = At(K.Get<int32>(), X);
						if (bSpawn) Co.Spawn = Spawn(Sp);
						Co.At = O.T;
						if (CT == TEXT("NiPSysPlanarCollider"))
						{
							const float W = K.Get<float>(), H = K.Get<float>(); const FVector3f Xa = K.V3(), Ya = K.V3();
							Co.AxisX = O.Dir(Xa).GetSafeNormal(); Co.AxisY = O.Dir(Ya).GetSafeNormal(); Co.Half = FVector2f(W, H) * 0.5f * O.S;   // ponytail: Width / Height read as full sizes (unchecked)
						}
						else if (CT == TEXT("NiPSysSphericalCollider")) { Co.bPlane = false; Co.Radius = K.Get<float>() * O.S; }
						else { Note(TEXT("collider not read: ") + CT); break; }
						Ends(K, CT);
						P.Colliders.Add(Co);
						Cr = Next;
					}
				}
				else if (T == TEXT("NiPSysDragModifier")) { B.Get<int32>(); B.V3(); P.Drag = B.Get<float>(); B.Skip(8); }
				else if (T == TEXT("NiPSysRotationModifier"))
				{
					P.Spin = B.Get<float>(); P.SpinVar = B.Get<float>(); P.Angle = B.Get<float>(); P.AngleVar = B.Get<float>();
					P.bRandomSpinSign = B.Get<uint8>() != 0; B.Get<uint8>(); B.V3();   // random axis + axis: quads turn round the view direction only
				}
				else if (T == TEXT("BSPSysSimpleColorModifier"))
				{
					for (float& F : P.Fade) F = B.Get<float>();
					for (FLinearColor& C : P.Colors) C = B.C4();
					P.bColors = true;
				}
				else if (T == TEXT("BSPSysScaleModifier")) { const uint32 N = B.Get<uint32>(); for (uint32 k = 0; k < N && !B.bBad; ++k) P.Scales.Add(B.Get<float>()); }
				else if (T == TEXT("BSPSysSubTexModifier")) { for (float& F : P.SubTex) F = B.Get<float>(); P.bSubTex = true; }
				else { Note(T + TEXT(" (not used)")); continue; }
				Ends(B, T);
			}
			if (!bEmitter) { Note(TEXT("no emitter: system skipped")); return; }

			for (int32 c = Ctrl, n = 0; c >= 0 && n < 16; ++n)                 // emitter controller: birth rate from its float interpolator
			{
				const int32 Me = c;
				const FString CT = Type(c);
				FR K = Block(c);
				c = K.Get<int32>();
				const bool bMulti = CT == TEXT("BSPSysMultiTargetEmitterCtlr");      // master particle systems (MPS files): + max emitters, master ptr
				if (CT != TEXT("NiPSysEmitterCtlr") && !bMulti) continue;
				K.Skip(2 + 16 + 4);                                            // flags, frequency, phase, start, stop, target
				int32 Interp = K.Get<int32>(); K.Get<uint32>(); K.Get<int32>();
				if (bMulti) { K.Get<uint16>(); K.Get<int32>(); }
				Ends(K, CT);
				LoopBlocks();
				if (InSeq.Contains(Me))                                        // driven by the model's sequences: only what the looping one says
				{
					P.bSeq = true;
					bool bLoop = false, bActive = true;
					for (const FBlockOfSeq& B : Loop)
						if (B.Ctrl == Me)
						{
							bLoop = true;
							if (B.Interp == TEXT("BirthRate")) Interp = B.Ref;
							if (B.Interp == TEXT("EmitterActive")) { P.OnKeys.Reset(); bActive = BoolAny(B.Ref, &P.OnKeys); P.LoopStart = LoopStart; P.LoopStop = LoopStop; }
						}
					if (!bLoop || !bActive) { Note(TEXT("emitter off in the looping sequence (on when a script plays another)")); continue; }
				}
				if (Type(Interp) != TEXT("NiFloatInterpolator")) { Note(TEXT("birth rate interpolator ") + Type(Interp)); continue; }
				P.BirthRate = FloatMean(Interp);
			}
			if (P.BirthRate <= 0) Note(TEXT("no birth rate"));
			Out.Particles.Add(MoveTemp(P));
		}

		// Parent: model space (collision); Rel: relative to the nearest moving node Anim (drawing). Depth 0 = a root: its own transform is dropped
		bool Node(int32 I, const FXf& Parent, const FXf& Rel, int32 Anim, int32 Depth, FString& Error)
		{
			if (Depth > 64) { Error = TEXT("node tree too deep"); return false; }
			const FString T = Type(I);
			FR R = Block(I);
			if (R.bBad) { Error = FString::Printf(TEXT("bad block %d"), I); return false; }
			FNifShape S;
			S.Type = T;
			const FXf Own = AVObject(R, T, &S.Name);
			const TArray<int32> Extras = LastExtras; const int32 OwnCtrl = LastCtrl;
			int32 Board = -1;                                                  // NiBillboardNode: after children + effects, its Billboard Mode (ushort, nif.xml)
			if (T == TEXT("NiBillboardNode")) { FR K = R; K.Skip(int64(K.Get<uint32>()) * 4); K.Skip(int64(K.Get<uint32>()) * 4); Board = K.Get<uint16>(); if (K.bBad || K.P != K.N) { Note(TEXT("NiBillboardNode size")); Board = -1; } }
			const FXf XM = Depth == 0 ? Parent : Parent.Then(Own);   // the game ignores the root's transform (checked on 38 models in an earlier placement test)
			const int32 Moving = Depth > 0 ? MakeAnim(I, S.Name, OwnCtrl, Rel, Anim, Own, Board) : -1;
			for (int32 Ex : Extras) Extra(Ex, XM);
			const int32 A = Moving >= 0 ? Moving : Anim;
			const FXf X = Moving >= 0 ? FXf() : Depth == 0 ? Rel : Rel.Then(Own);
			NodeX.Add(I, X); NodeAnim.Add(I, A);
			if (!S.Name.IsEmpty()) Out.NodeAt.Add(S.Name, ToXf(XM));
			Collision(LastCollision, XM, S.Name);                                     // collision belongs to physics: kept even under a hidden part
			if (LastFlags & 0x1) { ++Out.Hidden; return true; }              // hidden in the game: not drawn, children too
			if (Depth > 0 && S.Name.Equals(TEXT("Bounding Box"), ESearchCase::IgnoreCase)) { ++Out.Hidden; return true; }
			if (bMarkers && (S.Name.StartsWith(TEXT("EditorMarker")) || S.Name.StartsWith(TEXT("VisibilityEditorMarker")))) { ++Out.Hidden; return true; }
			if (T == TEXT("BSTriShape") || T == TEXT("BSSubIndexTriShape") || T == TEXT("BSDynamicTriShape") || T == TEXT("BSMeshLODTriShape"))
			{
				if (!TriShape(R, X, S, T == TEXT("BSDynamicTriShape"))) { Error = FString::Printf(TEXT("%s %d: %s"), *T, I, *Why); return false; }
				S.Anim = A; S.Up = Up;
				if (S.bSkinned) Skinned.Add({Out.Shapes.Num(), LastSkin, X});
				Out.Shapes.Add(MoveTemp(S));
				return true;
			}
			if (T == TEXT("NiTriShape") || T == TEXT("NiTriStrips") || T == TEXT("BSLODTriShape"))
			{
				if (!Geometry(R, X, S)) { Error = FString::Printf(TEXT("%s %d: %s"), *T, I, *Why); return false; }
				S.Anim = A;
				Out.Shapes.Add(MoveTemp(S));
				return true;
			}
			if (T == TEXT("NiParticleSystem") || T == TEXT("BSStripParticleSystem")) { PSys.Add({I, X}); return true; }   // its anim: NodeAnim[I]
			if (!T.EndsWith(TEXT("Node")) && T != TEXT("BSMasterParticleSystem")) { if (T.Contains(TEXT("Particle"))) Out.FxNotes.FindOrAdd(T)++; return true; }   // not drawn (lights, markers...)
			if (T != TEXT("NiNode") && T != TEXT("BSFadeNode") && T != TEXT("BSValueNode") && T != TEXT("NiSwitchNode") && T != TEXT("NiBillboardNode")) Out.NotRead.FindOrAdd(T + TEXT(" (own fields)"))++;
			const uint32 C = R.Get<uint32>();
			TArray<int32> Kids;
			for (uint32 c = 0; c < C && !R.bBad; ++c) Kids.Add(R.Get<int32>());
			if (R.bBad) { Error = FString::Printf(TEXT("%s %d"), *T, I); return false; }
			if (T == TEXT("NiSwitchNode"))                                     // nif.xml: + effects, Switch Node Flags (ushort), Index (uint): only the active child is drawn
			{
				FR K = R; K.Skip(int64(K.Get<uint32>()) * 4); K.Get<uint16>(); const uint32 On = K.Get<uint32>();
				if (K.bBad || K.P != K.N) Note(TEXT("NiSwitchNode size"));
				else { Kids = Kids.IsValidIndex(On) ? TArray<int32>{Kids[On]} : TArray<int32>(); Note(TEXT("switch node: only its active child drawn")); }
			}
			if (T == TEXT("BSValueNode"))                                      // addon node: the game hangs the ADDN record with this number here (fire, smoke...)
			{
				R.Skip(int64(R.Get<uint32>()) * 4);                            // effects
				FNifAddon Ad; Ad.Index = R.Get<uint32>(); R.Get<uint8>();
				Ad.Anim = A; Ad.At = X.T; Ad.AxisX = X.Dir({X.S, 0, 0}); Ad.AxisY = X.Dir({0, X.S, 0}); Ad.AxisZ = X.Dir({0, 0, X.S});
				if (R.bBad || R.P != R.N) Out.FxNotes.FindOrAdd(TEXT("BSValueNode size"))++; else Out.Addons.Add(Ad);
			}
			Up.Add(S.Name);                                                         // the node names above each part (FNifShape::Up)
			for (int32 K : Kids) if (K >= 0 && !Node(K, XM, X, A, Depth + 1, Error)) { Up.Pop(); return false; }
			Up.Pop();
			return true;
		}
	};
}

bool FNif::Parse(const TArray<uint8>& Bytes, FString& Error)
{
	FR R{Bytes.GetData(), Bytes.Num()};
	int64 E = 0; while (E < 64 && E < R.N && R.D[E] != '\n') ++E;
	if (!FString::ConstructFromPtrSize((const ANSICHAR*)R.D, E).StartsWith(TEXT("Gamebryo File Format"))) { Error = TEXT("not a nif"); return false; }
	R.P = E + 1;
	const uint32 Version = R.Get<uint32>(); R.Get<uint8>();
	const uint32 User = R.Get<uint32>(), Blocks = R.Get<uint32>();
	if (Version != 0x14020007 || User < 3) { Error = FString::Printf(TEXT("version %08X user %u"), Version, User); return false; }
	BsVersion = R.Get<uint32>();
	R.Str(R.Get<uint8>());                                                    // author
	if (BsVersion < 131) R.Str(R.Get<uint8>());                               // process script
	R.Str(R.Get<uint8>());                                                    // export script
	if (BsVersion >= 103) R.Str(R.Get<uint8>());                              // max filepath
	if (BsVersion != 83 && BsVersion != 100) { Error = FString::Printf(TEXT("bs version %u"), BsVersion); return false; }
	TArray<FString> Types;
	const uint32 NT = R.Get<uint16>();
	for (uint32 i = 0; i < NT && !R.bBad; ++i) Types.Add(R.Sized());
	FParser Pr{*this, Bytes};
	Pr.Bs = BsVersion;
	for (uint32 i = 0; i < Blocks && !R.bBad; ++i) { const uint16 Ti = R.Get<uint16>() & 0x7FFF; BlockTypes.Add(Ti < Types.Num() ? Types[Ti] : FString()); }
	for (uint32 i = 0; i < Blocks && !R.bBad; ++i) Pr.Size.Add(R.Get<uint32>());
	const uint32 NS = R.Get<uint32>(); R.Get<uint32>();
	for (uint32 i = 0; i < NS && !R.bBad; ++i) Pr.Strings.Add(R.Sized());
	R.Skip(int64(R.Get<uint32>()) * 4);                                       // groups
	if (R.bBad) { Error = TEXT("header cut short"); return false; }
	int64 P = R.P;
	for (uint32 i = 0; i < Blocks; ++i) { Pr.Start.Add(P); P += Pr.Size[i]; }
	Pr.Seen.Init(false, Blocks);
	if (P > R.N) { Error = TEXT("blocks run past the end"); return false; }
	R.P = P;                                                                  // footer: Num Roots + root refs (nif.xml Footer)
	const uint32 Roots = R.Get<uint32>();
	for (uint32 i = 0; i < Roots && !R.bBad; ++i)
	{
		const int32 Root = R.Get<int32>();
		FR RB = Pr.Block(Root);                                               // root extra data: editor-marker switch
		RB.Get<uint32>();                                                     // name
		const uint32 NE = RB.Get<uint32>();
		for (uint32 e = 0; e < NE && !RB.bBad; ++e)
		{
			const int32 Ref = RB.Get<int32>();
			const bool bWasSeen = Ref >= 0 && Ref < Pr.Seen.Num() && Pr.Seen[Ref];
			FR X = Pr.Block(Ref);
			if (!bWasSeen && Ref >= 0 && Ref < Pr.Seen.Num() && Pr.Type(Ref) != TEXT("BSXFlags") && Pr.Type(Ref) != TEXT("NiStringExtraData")) Pr.Seen[Ref] = false;   // only looked at for its name: still a gap
			const uint32 Nm = X.Get<uint32>();                                // NiExtraData name
			const uint32 V = X.Get<uint32>();                                 // BSXFlags integer / NiStringExtraData string index
			if ((Pr.Type(Ref) == TEXT("BSXFlags") && (V & 0x20)) || (Pr.Type(Ref) == TEXT("NiStringExtraData") && Pr.Name(V) == TEXT("MRK"))) Pr.bMarkers = true;
			if (Pr.Type(Ref) == TEXT("NiStringExtraData") && Pr.Name(Nm) == TEXT("Prn")) Pr.Out.Prn = Pr.Name(V);   // weapons, armour: the body node it hangs on
		}
		if (Root >= 0 && !Pr.Node(Root, FXf(), FXf(), -1, 0, Error)) return false;
	}
	for (const TPair<int32, FXf>& Sys : Pr.PSys) Pr.Particles(Sys.Key, Sys.Value);
	for (const FParser::FSkinned& K : Pr.Skinned) Pr.Skinning(K);
	Pr.Joints();
	for (int32 i = 0; i < BlockTypes.Num(); ++i)                              // every sequence's name, timing and text keys (nif.xml NiSequence + NiControllerSequence, 20.2.0.7): kept for sequence play
	{
		if (BlockTypes[i] != TEXT("NiControllerSequence")) continue;
		FR S = Pr.Block(i);
		FSequence& Q = Sequences.AddDefaulted_GetRef();
		Q.Name = Pr.Name(S.Get<uint32>());
		const uint32 NB = S.Get<uint32>(); S.Get<uint32>(); S.Skip(int64(NB) * 29);   // controlled blocks: interp, controller, priority, 5 strings
		S.Get<float>(); const int32 Keys = S.Get<int32>(); Q.Cycle = S.Get<uint32>(); Q.Freq = S.Get<float>(); Q.Start = S.Get<float>(); Q.Stop = S.Get<float>();
		Q.Keys = Pr.TextKeys(Keys);
	}
	for (int32 i = 0; i < BlockTypes.Num(); ++i) if (!Pr.Seen[i] && BlockTypes[i] == TEXT("NiTextKeyExtraData")) NodeKeys.Append(Pr.TextKeys(i));   // on a node the walk did not reach (hidden)
	for (int32 i = 0; i < BlockTypes.Num(); ++i) if (!Pr.Seen[i]) NotRead.FindOrAdd(BlockTypes[i])++;
	for (int32 i = 0; bDescribe && i < BlockTypes.Num(); ++i)
	{
		const FString& T = BlockTypes[i];
		FR B = Pr.Block(i);
		FString Line = FString::Printf(TEXT("%d %s"), i, *T);
		if (T.EndsWith(TEXT("Node")) || T.Contains(TEXT("Shape")) || T.Contains(TEXT("ParticleSystem")))
		{
			FString Nm; const int32 Ctrl = Pr.ObjectNET(B, T, &Nm); const uint32 Fl = B.Get<uint32>();
			Line += FString::Printf(TEXT(" '%s' flags %X ctrl %d"), *Nm, Fl, Ctrl);
			if (T.EndsWith(TEXT("Node"))) { B.Skip(12 + 36 + 4 + 4); const uint32 C = B.Get<uint32>(); Line += TEXT(" kids"); for (uint32 c = 0; c < C && !B.bBad; ++c) Line += FString::Printf(TEXT(" %d"), B.Get<int32>()); }
		}
		else if (T == TEXT("NiControllerSequence"))                           // nif.xml NiSequence + ControlledBlock (20.2.0.7)
		{
			Line += FString::Printf(TEXT(" '%s'"), *Pr.Name(B.Get<uint32>()));
			const uint32 N = B.Get<uint32>(); B.Get<uint32>();
			for (uint32 k = 0; k < N && !B.bBad; ++k)
			{
				const int32 In = B.Get<int32>(), Ct = B.Get<int32>(); const uint8 Pri = B.Get<uint8>();
				const FString Node = Pr.Name(B.Get<uint32>()), Prop = Pr.Name(B.Get<uint32>()), CType = Pr.Name(B.Get<uint32>()), CId = Pr.Name(B.Get<uint32>()), IId = Pr.Name(B.Get<uint32>());
				Line += FString::Printf(TEXT(" | %s %s %s %s %s interp %d(%s) ctrl %d pri %u"), *Node, *Prop, *CType, *CId, *IId, In, *Pr.Type(In), Ct, Pri);
			}
			const float W = B.Get<float>(); B.Get<int32>(); const uint32 Cycle = B.Get<uint32>(); const float Fq = B.Get<float>(), T0 = B.Get<float>(), T1 = B.Get<float>();
			Line += FString::Printf(TEXT(" || weight %.2f cycle %u freq %.2f time %.2f..%.2f"), W, Cycle, Fq, T0, T1);
		}
		else if (T.EndsWith(TEXT("Controller")) || T.EndsWith(TEXT("Ctlr")) || T == TEXT("NiControllerManager"))
		{
			const int32 Next = B.Get<int32>(); const uint16 Fl = B.Get<uint16>(); const float Fq = B.Get<float>(), Ph = B.Get<float>(), T0 = B.Get<float>(), T1 = B.Get<float>(); const int32 Tg = B.Get<int32>();
			Line += FString::Printf(TEXT(" next %d flags %X freq %.2f phase %.2f time %.2f..%.2f target %d"), Next, Fl, Fq, Ph, T0, T1, Tg);
			if (T != TEXT("NiControllerManager")) Line += FString::Printf(TEXT(" interp %d"), B.Get<int32>());
		}
		Tree.Add(Line);
	}
	if (R.bBad) { Error = TEXT("footer cut short"); return false; }
	return true;
}

float NifLoopTime(float Seconds, float Freq, float Phase, float Start, float Stop, uint32 Cycle)
{
	float t = Seconds * Freq + Phase;
	const float Span = Stop - Start;
	if (Span > 1e-4f && Span < 1e30f)
	{
		if (Cycle == 2) t = FMath::Min(t, Span);                                 // once, then hold
		else if (Cycle == 1) { t = FMath::Fmod(FMath::Abs(t), 2 * Span); if (t > Span) t = 2 * Span - t; }   // back and forth
		else { t = FMath::Fmod(t, Span); if (t < 0) t += Span; }
		return t + Start;
	}
	return Start < 1e30f ? Start : 0;
}

FVector3f FNifTrack::At(float Seconds) const
{
	if (Keys.IsEmpty()) return FVector3f::ZeroVector;
	const float t = NifLoopTime(Seconds, Freq, Phase, Start, Stop, Cycle);
	if (Keys.Num() == 1 || t <= Keys[0].X) return FVector3f(Keys[0].Y, Keys[0].Z, Keys[0].W);
	for (int32 k = 1; k < Keys.Num(); ++k)
		if (t < Keys[k].X)
		{
			const FVector4f& P = Keys[k - 1]; const FVector4f& N = Keys[k];
			const float F = N.X > P.X ? (t - P.X) / (N.X - P.X) : 0;
			return FMath::Lerp(FVector3f(P.Y, P.Z, P.W), FVector3f(N.Y, N.Z, N.W), F);
		}
	return FVector3f(Keys.Last().Y, Keys.Last().Z, Keys.Last().W);
}

FNifXf FNif::AnimAt(int32 Ai, float Seconds) const { return AnimAt(Ai, Seconds, FString()); }

float FNif::SeqLength(const FString& Seq) const
{
	for (const FSeqTrack& T : SeqTracks) if (T.Seq.Equals(Seq, ESearchCase::IgnoreCase)) return (T.Keys.Stop - T.Keys.Start) / FMath::Max(T.Keys.Freq, 1e-3f);
	return 0;
}

FNifXf FNif::AnimAt(int32 Ai, float Seconds, const FString& Seq) const
{
	if (!Anims.IsValidIndex(Ai)) return FNifXf();
	const FNifAnim* Own = &Anims[Ai];
	if (!Seq.IsEmpty()) for (const FSeqTrack& T : SeqTracks) if (T.Anim == Ai && T.Seq.Equals(Seq, ESearchCase::IgnoreCase)) { Own = &T.Keys; break; }
	const FNifAnim& A = *Own;
	const float t = NifLoopTime(Seconds, A.Freq, A.Phase, A.Start, A.Stop, A.Cycle);
	auto Seg = [t](const auto& Times, int32 N, int32& K, float& F)                // keys around t (clamped at the ends)
	{
		K = 0; F = 0;
		if (N <= 1 || t <= Times(0)) return;
		if (t >= Times(N - 1)) { K = N - 2; F = 1; return; }
		while (K + 1 < N - 1 && Times(K + 1) <= t) ++K;
		const float T0 = Times(K), T1 = Times(K + 1);
		F = T1 > T0 ? (t - T0) / (T1 - T0) : 0;
	};
	int32 K; float F;
	FVector3f T = A.RestT;
	if (A.TK.Num() == 1) T = FVector3f(A.TK[0].Y, A.TK[0].Z, A.TK[0].W);
	else if (A.TK.Num() > 1) { Seg([&](int32 i) { return A.TK[i].X; }, A.TK.Num(), K, F); T = FMath::Lerp(FVector3f(A.TK[K].Y, A.TK[K].Z, A.TK[K].W), FVector3f(A.TK[K + 1].Y, A.TK[K + 1].Z, A.TK[K + 1].W), F); }
	float S = A.RestS;
	if (A.SK.Num() == 1) S = A.SK[0].Y;
	else if (A.SK.Num() > 1) { Seg([&](int32 i) { return A.SK[i].X; }, A.SK.Num(), K, F); S = FMath::Lerp(A.SK[K].Y, A.SK[K + 1].Y, F); }
	float M[3][3];
	if (A.QV.Num() == 1) QuatRows(A.QV[0], M);
	else if (A.QV.Num() > 1) { Seg([&](int32 i) { return A.QT[i]; }, A.QV.Num(), K, F); QuatRows(FQuat4f::Slerp(A.QV[K], A.QV[K + 1], F), M); }   // ponytail: slerp between keys, quadratic/TBC shapes not used
	else if (A.Eul[0].Num() + A.Eul[1].Num() + A.Eul[2].Num())
	{
		float E[3];
		for (int e = 0; e < 3; ++e)
		{
			const TArray<FVector2f>& Ks = A.Eul[e];
			if (Ks.Num() == 0) E[e] = 0;
			else if (Ks.Num() == 1) E[e] = Ks[0].Y;
			else { Seg([&](int32 i) { return Ks[i].X; }, Ks.Num(), K, F); E[e] = FMath::Lerp(Ks[K].Y, Ks[K + 1].Y, F); }
		}
		EulerRows(E[0], E[1], E[2], M);
	}
	else QuatRows(A.RestQ, M);
	const FNifXf Base = A.Parent >= 0 && A.Parent < Ai ? AnimAt(A.Parent, Seconds, Seq) : FNifXf();
	return Base.Then(A.Pre).Then(Make(T, M, S));
}
