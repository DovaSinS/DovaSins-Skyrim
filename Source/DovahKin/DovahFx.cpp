// DovahFx.cpp: particle effects and sounds (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"
#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <mfapi.h>
#include <mftransform.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

TArray<TSharedPtr<ADovahWorld::FFx>> ADovahWorld::MakeFx(const FString& Model, const FTransform& At)
{
	TArray<TSharedPtr<FFx>> Out;
	static UStaticMesh* Quad = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	const TSharedPtr<TArray<FNifParticles>>* Sys = Model.IsEmpty() ? nullptr : FxOf.Find(Model);
	for (int32 p = 0; Sys && Quad && p < (*Sys)->Num(); ++p)
	{
		UMaterialInstanceDynamic* MI = Looks.FindRef(FString::Printf(TEXT("fx|%s|%d"), *Model, p));
		if (!MI) continue;
		TSharedPtr<FFx> F = MakeShared<FFx>();
		F->Defs = *Sys; F->Def = p; F->Own = AnimsOf.FindRef(Model); F->Pre = FTransform::Identity; F->Post = At; F->Cell = FIntPoint(MAX_int32, MAX_int32); F->Rng.Initialize(p + 17 + Fx.Num()); F->bAlwaysOn = true;
		UInstancedStaticMeshComponent* D = NewObject<UInstancedStaticMeshComponent>(this);
		D->SetMobility(EComponentMobility::Movable); D->SetStaticMesh(Quad); D->SetMaterial(0, MI); D->SetCollisionEnabled(ECollisionEnabled::NoCollision); D->SetCastShadow(false);
		D->NumCustomDataFloats = 8; D->SetupAttachment(GetRootComponent()); D->SetAbsolute(true, true, true); D->RegisterComponent();
		F->Draw = D; Fx.Add(F); Out.Add(F);
	}
	return Out;
}

void ADovahWorld::HandFx(bool bOn, const FTransform& At)
{
	if (!bOn) { for (const TSharedPtr<FFx>& F : CastFx) { Fx.Remove(F); if (F->Draw) F->Draw->DestroyComponent(); } CastFx.Reset(); return; }
	if (CastFx.IsEmpty()) { CastFx = MakeFx(CastArtModel, At); UE_LOG(LogDovahWorld, Display, TEXT("player casting: %d particle systems from %s"), CastFx.Num(), *CastArtModel); }
	for (const TSharedPtr<FFx>& F : CastFx) F->Post = At;
	static double LogAt = 0; const double Tn = FPlatformTime::Seconds();
	if (bTestLog && Tn > LogAt && Sprays.Num()) { const FSpray& Sp = Sprays.Last(); TArray<FString> B2; for (const TSharedPtr<FFx>& F : Sp.Fx) B2.Add(FString::Printf(TEXT("%s %d (first %.0f cm from the spray spot, drawn %d)"), *F->P().Look.Name, F->Bits.Num(), F->Bits.Num() ? FVector::Dist(F->Bits[0].Pos, F->Post.GetLocation()) : -1.f, F->Draw ? F->Draw->GetInstanceCount() : -1)); UE_LOG(LogDovahWorld, Display, TEXT("player sprays: %d flying; last: %s"), Sprays.Num(), *FString::Join(B2, TEXT(", "))); }
	if (bTestLog && Tn > LogAt) { LogAt = Tn + 0.5; TArray<FString> Bits; for (const TSharedPtr<FFx>& F : CastFx) Bits.Add(FString::Printf(TEXT("%s: %d particles (rate %.1f, life %.2f, size %.1f, first %.0f cm from the hand, drawn %d)"), *F->P().Look.Name, F->Bits.Num(), F->P().BirthRate, F->P().Life, F->Bits.Num() ? F->Bits[0].Size : 0.f, F->Bits.Num() ? FVector::Dist(F->Bits[0].Pos, At.GetLocation()) : -1.f, F->Draw ? F->Draw->GetInstanceCount() : -1)); UE_LOG(LogDovahWorld, Display, TEXT("player casting fx: %s"), *FString::Join(Bits, TEXT(" | "))); }   // check
}

// Particles the game's way (NiPSys modifiers read by NifFile): born at the emitter controller's rate inside the emitter's
// box / sphere / cylinder, sent along the emitter's Z turned by declination + planar angle, pushed by gravity and drag,
// spun, sized by the scale modifier, coloured + faded by the simple colour modifier. Run on the CPU in model space (game
// units), drawn as quads facing the camera. ponytail: every instance rebuilt each frame; fine for Riverwood's ~50 systems.
void ADovahWorld::TickFx(float Dt)
{
	TickHazards(Dt);                                                              // hazards + explosion lights (file end)
	if (Fx.IsEmpty()) return;
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC || !PC->PlayerCameraManager) return;
	const FRotationMatrix Cam(PC->PlayerCameraManager->GetCameraRotation());
	const FVector CFwd = Cam.GetUnitAxis(EAxis::X), CRight = Cam.GetUnitAxis(EAxis::Y), CUp = Cam.GetUnitAxis(EAxis::Z);
	FVector Fwd = CFwd, Right = CRight, Up = CUp;
	const float CM = GameXform::CM;
	Dt = FMath::Min(Dt, 0.1f);
	static bool bListed = false;                                                // check: each running system once, 40 s in
	if (!bListed && FPlatformTime::Seconds() - StartTime > 40)
	{
		bListed = true;
		const float Now = float(FPlatformTime::Seconds() - StartTime);
		for (const TSharedPtr<FMover>& Mv : Movers)                            // check: each moving part, how far it moved and turned since the start
		{
			const FTransform A = UeXf(Mv->Anims->AnimAt(Mv->Anim, 0)), B = UeXf(Mv->Anims->AnimAt(Mv->Anim, Now));
			UE_LOG(LogDovahWorld, Display, TEXT("mover %s (node %s): %d copies, moved %.1f cm, turned %.1f deg"), *Mv->Draw->GetName(), *Mv->Anims->Anims[Mv->Anim].Node, Mv->Where.Num(),
				FVector::Dist(A.GetLocation(), B.GetLocation()), FMath::RadiansToDegrees(A.GetRotation().AngularDistance(B.GetRotation())));
		}
		for (const TSharedPtr<FFx>& F : Fx)
		{
			const FVector At = F->Post.GetLocation() / GameXform::CM;
			UE_LOG(LogDovahWorld, Display, TEXT("fx %s %s: %d particles (rate %.1f, max %d, life %.1f) at game %.0f %.0f %.0f"), *F->Draw->GetName(), *F->P().Look.Name, F->Bits.Num(), F->P().BirthRate, F->P().Max, F->P().Life, At.X, -At.Y, At.Z);
		}
	}
	TArray<FTransform> Ts; TArray<float> Data;
	for (const TSharedPtr<FFx>& F : Fx)
	{
		if (F->bOwnView) { const FRotationMatrix V(F->View); Fwd = V.GetUnitAxis(EAxis::X); Right = V.GetUnitAxis(EAxis::Y); Up = V.GetUnitAxis(EAxis::Z); } else { Fwd = CFwd; Right = CRight; Up = CUp; }
		const FNifParticles& P = F->P();
		const float Now = float(FPlatformTime::Seconds() - StartTime);
		const FTransform Xf = F->Holder ? F->Pre * UeXf(F->Holder->AnimAt(F->HolderAnim, Now)) * F->Post : F->Pre * F->Post;   // system model space -> world now
		const FNifXf Node = P.Anim >= 0 && F->Own ? F->Own->AnimAt(P.Anim, Now) : FNifXf();   // its own moving node now (game units)
		auto World = [&Xf, CM](const FVector3f& V) { return Xf.TransformPosition(FVector(V.X, -V.Y, V.Z) * CM); };
		auto WorldDir = [&Xf, CM](const FVector3f& V) { return Xf.TransformVector(FVector(V.X, -V.Y, V.Z) * CM); };
		FRandomStream& R = F->Rng;
		auto Var = [&R](float Mid, float V) { return Mid + V * R.FRandRange(-1.f, 1.f); };
		const int32 Max = P.Max > 0 ? P.Max : 256;
		const FVector EmitAt = World(Node.Point(P.At));                         // the emitter's own speed (BSPSysInheritVelocityModifier)
		const FVector EmitVel = F->bLastAt && Dt > 0 ? (EmitAt - F->LastAt) / Dt : FVector::ZeroVector;
		F->LastAt = EmitAt; F->bLastAt = true;
		TArray<FFx::FBit> NewBits;
		// NiPSysSpawnModifier (nif.xml fields): copies of a dying / colliding particle, its direction varied by DirVar, speed by SpeedVar, a new life (unchecked: the variation shapes)
		auto SpawnFrom = [&](const FNifParticles::FSpawn& Sp, const FFx::FBit& Src)
		{
			if (!Sp.bOn || Src.Gen >= Sp.Gens || R.FRand() > Sp.Chance) return;
			const int32 N = R.RandRange(Sp.MinN, FMath::Max(Sp.MinN, Sp.MaxN));
			for (int32 k = 0; k < N && F->Bits.Num() + NewBits.Num() < Max; ++k)
			{
				FFx::FBit C = Src; C.Age = 0; C.Life = FMath::Max(0.05f, Var(Sp.Life, Sp.LifeVar)); C.Gen = Src.Gen + 1;
				C.Vel = (Src.Vel.GetSafeNormal() + FVector(R.GetUnitVector()) * Sp.DirVar).GetSafeNormal() * Src.Vel.Size() * FMath::Max(0.f, 1 + Var(0, Sp.SpeedVar));
				NewBits.Add(C);
			}
		};
		bool bOn = true;                                                        // the looping sequence's on/off keys, played from the start of the game
		if (P.OnKeys.Num() && P.LoopStop > P.LoopStart && !F->bAlwaysOn)
		{
			bOn = P.OnKeys.Last().Y > 0.5f;                                     // before the first key: still as the loop ended
			const float T = P.LoopStart + FMath::Fmod(float(FPlatformTime::Seconds() - StartTime), P.LoopStop - P.LoopStart);
			for (const FVector2f& K : P.OnKeys) if (K.X <= T) bOn = K.Y > 0.5f;
		}
		F->Carry += bOn ? P.BirthRate * Dt : 0;
		for (; F->Carry >= 1; F->Carry -= 1)
		{
			if (F->Bits.Num() >= Max) continue;
			FFx::FBit& B = F->Bits.AddDefaulted_GetRef();
			FVector3f L(0, 0, 0);                                                   // birth spot in the emitter's own space
			if (P.Emitter == TEXT("NiPSysBoxEmitter")) L = FVector3f(R.FRandRange(-.5f, .5f) * P.Box.X, R.FRandRange(-.5f, .5f) * P.Box.Y, R.FRandRange(-.5f, .5f) * P.Box.Z);
			else if (P.Emitter == TEXT("NiPSysSphereEmitter")) L = FVector3f(R.GetUnitVector()) * P.Box.X * FMath::Pow(R.FRand(), 1 / 3.f);
			else if (P.Emitter == TEXT("NiPSysCylinderEmitter")) { const float A = R.FRandRange(0, UE_TWO_PI), D = P.Box.X * FMath::Sqrt(R.FRand()); L = FVector3f(FMath::Cos(A) * D, FMath::Sin(A) * D, R.FRandRange(-.5f, .5f) * P.Box.Z); }
			FVector3f Pos = P.At + P.AxisX * L.X + P.AxisY * L.Y + P.AxisZ * L.Z;
			FVector3f Ax = P.AxisX, Ay = P.AxisY, Az = P.AxisZ;                     // the directions declination + planar angle turn from
			if (P.EmitPos.Num())                                                    // mesh emitter: a spot on its meshes (EmitFrom), sent along normal / random / axis (VelType)
			{
				const int32 NT = P.EmitTri.Num() / 3;
				FVector3f Nm = FVector3f::UpVector;
				if (P.EmitFrom == 0 || NT == 0) { const int32 v = R.RandRange(0, P.EmitPos.Num() - 1); Pos = P.EmitPos[v]; Nm = P.EmitNormal[v]; }
				else
				{
					const int32 t = R.RandRange(0, NT - 1) * 3;
					const uint32 I0 = P.EmitTri[t], I1 = P.EmitTri[t + 1], I2 = P.EmitTri[t + 2];
					if (FMath::Max3(I0, I1, I2) < uint32(P.EmitPos.Num()))
					{
						float W[3] = {1 / 3.f, 1 / 3.f, 1 / 3.f};                         // face centre
						if (P.EmitFrom == 2 || P.EmitFrom == 4) { const int32 e = R.RandRange(0, 2); const float f = P.EmitFrom == 2 ? .5f : R.FRand(); W[0] = W[1] = W[2] = 0; W[e] = f; W[(e + 1) % 3] = 1 - f; }
						else if (P.EmitFrom == 3) { float u = R.FRand(), w = R.FRand(); if (u + w > 1) { u = 1 - u; w = 1 - w; } W[0] = 1 - u - w; W[1] = u; W[2] = w; }
						Pos = P.EmitPos[I0] * W[0] + P.EmitPos[I1] * W[1] + P.EmitPos[I2] * W[2];
						Nm = (P.EmitNormal[I0] * W[0] + P.EmitNormal[I1] * W[1] + P.EmitNormal[I2] * W[2]).GetSafeNormal();
					}
				}
				Az = P.VelType == 0 ? Nm : P.VelType == 1 ? FVector3f(R.GetUnitVector()) : P.EmitAxis.GetSafeNormal();
				if (Az.IsNearlyZero()) Az = FVector3f::UpVector;
				Az.FindBestAxisVectors(Ax, Ay);
			}
			const float Dc = Var(P.Decl, P.DeclVar), Pl = Var(P.Planar, P.PlanarVar);
			const FVector3f Dir = Az * FMath::Cos(Dc) + (Ax * FMath::Cos(Pl) + Ay * FMath::Sin(Pl)) * FMath::Sin(Dc);
			B.Pos = World(Node.Point(Pos));                                         // born in the world: moves on by itself after
			B.Vel = WorldDir(Node.Dir(Dir).GetSafeNormal() * Var(P.Speed, P.SpeedVar));
			if (P.InheritChance > 0 && R.FRand() * 100 < P.InheritChance) B.Vel += EmitVel * Var(P.InheritMult, P.InheritVar);   // chance in percent (nif.xml default 100): unchecked
			B.Gen = 0;
			B.Age = 0; B.Life = FMath::Max(0.05f, Var(P.Life, P.LifeVar)); B.Size = FMath::Max(0.f, Var(P.Radius, P.RadiusVar));
			B.Angle = Var(P.Angle, P.AngleVar); B.Spin = Var(P.Spin, P.SpinVar) * (P.bRandomSpinSign && R.FRand() < .5f ? -1 : 1);
			B.Frame = !P.Frames.Num() ? 0 : P.bSubTex ? int32(P.SubTex[0] + R.FRand() * P.SubTex[1]) : R.RandRange(0, P.Frames.Num() - 1);   // subtex: start frame + fudge, else any piece (unchecked)
		}
		Ts.Reset(); Data.Reset();
		for (int32 b = F->Bits.Num() - 1; b >= 0; --b)
		{
			FFx::FBit& B = F->Bits[b];
			B.Age += Dt;
			if (B.Age >= B.Life) { SpawnFrom(P.DeathSpawn, B); F->Bits.RemoveAtSwap(b); continue; }   // NiPSysAgeDeathModifier: spawn on death
			B.Vel += WorldDir(P.Gravity + FVector3f(R.GetUnitVector()) * P.Turbulence) * Dt;
			const float Sx = Xf.GetScale3D().X;
			if (P.SphereGravity != 0)                                               // spherical gravity: toward the gravity object (decay as e^(-decay x distance): unchecked)
			{
				const FVector G = World(P.GravityAt) - B.Pos;
				B.Vel += G.GetSafeNormal() * P.SphereGravity * CM * Sx * (P.Decay > 0 ? FMath::Exp(-P.Decay * float(G.Size()) / (CM * Sx)) : 1.f) * Dt;
			}
			for (const FNifParticles::FBomb& Bm : P.Bombs)                         // NiPSysBombModifier: a push away from its object (decay none / linear to 0 at Decay / e^(-d / Decay): unchecked)
			{
				const FVector C = World(Bm.At), Ax = WorldDir(Bm.Axis).GetSafeNormal(), Dv = B.Pos - C;
				const double Along = FVector::DotProduct(Dv, Ax);
				const FVector Dir = Bm.Symmetry == 2 ? Ax * FMath::Sign(Along) : Bm.Symmetry == 1 ? Dv - Ax * Along : Dv;
				const float D = float(Bm.Symmetry == 2 ? FMath::Abs(Along) : Dir.Size()) / (CM * Sx);
				const float Fo = Bm.DecayType == 1 && Bm.Decay > 0 ? FMath::Max(0.f, 1 - D / Bm.Decay) : Bm.DecayType == 2 && Bm.Decay > 0 ? FMath::Exp(-D / Bm.Decay) : 1.f;
				B.Vel += Dir.GetSafeNormal() * Bm.DeltaV * CM * Sx * Fo * Dt;
			}
			B.Vel *= FMath::Pow(FMath::Max(0.f, 1 - P.Drag), Dt * 60);   // drag: that part of the speed lost each 1/60 s (unchecked; read per second, smithy smoke would drift 17 km in its 15 s life)
			const FVector P0 = B.Pos;
			B.Pos += B.Vel * Dt;
			bool bDie = false;
			for (const FNifParticles::FCollider& Co : P.Colliders)                 // NiPSysPlanar / SphericalCollider: bounce off (or die on) the shape crossed this frame
			{
				const FVector C = World(Co.At);
				FVector N, H;
				if (Co.bPlane)
				{
					const FVector Ax = WorldDir(Co.AxisX).GetSafeNormal(), Ay = WorldDir(Co.AxisY).GetSafeNormal();
					N = FVector::CrossProduct(Ax, Ay).GetSafeNormal();
					const double S0 = FVector::DotProduct(P0 - C, N), S1 = FVector::DotProduct(B.Pos - C, N);
					if (S0 * S1 >= 0) continue;
					H = P0 + (B.Pos - P0) * (S0 / (S0 - S1));
					if (FMath::Abs(FVector::DotProduct(H - C, Ax)) > Co.Half.X * CM * Sx || FMath::Abs(FVector::DotProduct(H - C, Ay)) > Co.Half.Y * CM * Sx) continue;
					if (S0 < 0) N = -N;                                             // the side it came from
				}
				else
				{
					const double Rad = Co.Radius * CM * Sx, D0 = FVector::Dist(P0, C) - Rad, D1 = FVector::Dist(B.Pos, C) - Rad;
					if (D0 * D1 >= 0) continue;
					N = (B.Pos - C).GetSafeNormal(); H = C + N * Rad;
					if (D0 < 0) N = -N;
				}
				SpawnFrom(Co.Spawn, B);
				if (Co.bDie) { bDie = true; break; }
				B.Vel -= N * (1 + Co.Bounce) * FVector::DotProduct(B.Vel, N);
				B.Pos = H + N * 0.1;
			}
			if (bDie) { F->Bits.RemoveAtSwap(b); continue; }
			B.Angle += B.Spin * Dt;
			const float T = B.Age / B.Life;
			float Scale = 1;
			if (P.Scales.Num() == 1) Scale = P.Scales[0];
			else if (P.Scales.Num() > 1) { const float X = T * (P.Scales.Num() - 1); const int32 K = FMath::Min(int32(X), P.Scales.Num() - 2); Scale = FMath::Lerp(P.Scales[K], P.Scales[K + 1], X - K); }
			FLinearColor Col = P.Color;
			if (P.bColors)
			{
				// ponytail: colour 1 -> 2 between colour 1 end and colour 2 start, 2 -> 3 from colour 2 end to 100% (unchecked reading of the 4 times)
				const float* Fd = P.Fade;
				Col = T <= Fd[2] ? P.Colors[0] : T < Fd[5] ? FMath::Lerp(P.Colors[0], P.Colors[1], (T - Fd[2]) / FMath::Max(1e-4f, Fd[5] - Fd[2]))
					: T <= Fd[4] ? P.Colors[1] : FMath::Lerp(P.Colors[1], P.Colors[2], (T - Fd[4]) / FMath::Max(1e-4f, 1 - Fd[4]));
				if (T < Fd[0]) Col.A *= T / FMath::Max(1e-4f, Fd[0]);
				if (T > Fd[1]) Col.A *= (1 - T) / FMath::Max(1e-4f, 1 - Fd[1]);
			}
			const FVector W = B.Pos;
			const float Side = B.Size * Scale * 2 * CM * Xf.GetScale3D().X / 100.f;    // radius -> quad width (the plane is 100 cm)
			const FVector Ax = Right * FMath::Cos(B.Angle) + Up * FMath::Sin(B.Angle);
			Ts.Add(FTransform(FRotationMatrix::MakeFromZX(-Fwd, Ax).ToQuat(), W, FVector(Side)));
			FVector4f Fr(1, 1, 0, 0);                                               // atlas piece -> UV scale + offset
			// ponytail: subtex walks from its start frame to the end frame over the life (frame count / loop fields not used yet)
			const int32 Frame = P.bSubTex ? FMath::Min(int32(FMath::Lerp(float(B.Frame), P.SubTex[2], T)), int32(P.SubTex[2])) : B.Frame;
			if (P.Frames.IsValidIndex(Frame)) { const FVector4f& Q = P.Frames[Frame]; Fr = FVector4f(Q.Y, Q.W, Q.X, Q.Z); }   // stored u start, u size, v start, v size
			Data.Append({Col.R, Col.G, Col.B, Col.A, Fr.X, Fr.Y, Fr.Z, Fr.W});
		}
		F->Bits.Append(NewBits);
		F->Draw->ClearInstances();
		if (Ts.IsEmpty()) continue;
		F->Draw->AddInstances(Ts, false, true);
		for (int32 i = 0; i < Ts.Num(); ++i) F->Draw->SetCustomData(i, TArrayView<const float>(Data.GetData() + i * 8, 8), i == Ts.Num() - 1);
	}
}

// Looks whose shader values play by themselves (FNifShape::Tracks, read from the NIF's shader / alpha controllers), on the game clock
// since the start like the moving parts. Lit parts: emissive colour x multiple -> Emit, U / V scale, alpha-test ref. Effect parts: emissive
// colour x multiple + alpha -> Tint, falloff angles (degrees -> cos, as the property stores them: unchecked) and opacities -> Falloff.
// Kept with no material input yet: glossiness, specular strength / colour, env map scale, refraction, lit alpha (named once in the log).
void ADovahWorld::TickShaderAnims()
{
	const float Now = float(FPlatformTime::Seconds() - StartTime);
	static TSet<FString> Unused;
	for (const FShaderAnim& A : ShaderAnims)
	{
		if (!A.MI) continue;
		FLinearColor Col = A.bEffect ? A.Tint : A.Emit; float Mult = A.bEffect ? A.BaseScale : A.EmitMult, Alpha = A.Tint.A, Ref = -1;
		FLinearColor Fall = A.Fall, Uv = A.UVMove;
		for (const FNifTrack& T : A.Tracks)
		{
			const FVector3f V = T.At(Now);
			if (T.Var == TEXT("EmitColor")) Col = FLinearColor(V.X, V.Y, V.Z, Col.A);
			else if (T.Var == TEXT("EmitMult")) Mult = V.X;
			else if (T.Var == TEXT("Alpha") && A.bEffect) Alpha = V.X;
			else if (T.Var == TEXT("AlphaRef")) Ref = V.X / 255.f;
			else if (T.Var == TEXT("UScale")) Uv.R = V.X;
			else if (T.Var == TEXT("VScale")) Uv.G = V.X;
			else if (T.Var == TEXT("UOffset")) Uv.B = V.X;                     // one key (a still offset); moving offsets became UVSpeed in the reader
			else if (T.Var == TEXT("VOffset")) Uv.A = V.X;
			else if (A.bEffect && T.Var == TEXT("FalloffStartAngle")) Fall.R = FMath::Cos(FMath::DegreesToRadians(V.X));
			else if (A.bEffect && T.Var == TEXT("FalloffStopAngle")) Fall.G = FMath::Cos(FMath::DegreesToRadians(V.X));
			else if (A.bEffect && T.Var == TEXT("FalloffStartOpacity")) Fall.B = V.X;
			else if (A.bEffect && T.Var == TEXT("FalloffStopOpacity")) Fall.A = V.X;
			else if (!Unused.Contains(T.Var)) { Unused.Add(T.Var); UE_LOG(LogDovahWorld, Display, TEXT("shader anim: '%s' track kept, no material input yet"), *T.Var); }
		}
		if (A.bEffect)
		{
			A.MI->SetVectorParameterValue(TEXT("Tint"), FLinearColor(Col.R * Mult, Col.G * Mult, Col.B * Mult, Alpha));
			A.MI->SetScalarParameterValue(TEXT("BaseScale"), FMath::Max(Mult, 1e-3f));
			if (!A.Fall.Equals(FLinearColor(1, 1, 1, 1))) A.MI->SetVectorParameterValue(TEXT("Falloff"), Fall);   // only parts with SLSF1 Use_Falloff
		}
		else A.MI->SetVectorParameterValue(TEXT("Emit"), Lin(Col.ToFColor(false)) * Mult * EmitScale);   // as FillMesh: colour read as sRGB (unchecked)
		A.MI->SetVectorParameterValue(TEXT("UVMove"), Uv);
		if (Ref >= 0 && A.Threshold > 0) A.MI->SetScalarParameterValue(TEXT("Threshold"), Ref);   // only alpha-tested parts
	}
}

// xWMA (RIFF "XWMA": "fmt " WAVEFORMATEX, "dpds" decoded bytes after each packet, "data" = packets of nBlockAlign bytes; Microsoft
// xWMA docs) -> 16-bit PCM by Windows' own WMA decoder (Media Foundation transform CLSID_CWMADecMediaObject, wmadmod.dll). mfplat.dll
// is loaded by name, not linked: on Windows N without the Media Feature Pack (or Proton without it) this returns false + Why and
// the caller stays silent. xWMA's fmt has no codec extra data; the decoder needs WMAUDIO2WAVEFORMAT's 10 bytes (samples per block,
// encode options, super block align): we give 0 / 0x1F / 0 (ffmpeg xwma.c's stand-in for the same gap). DumpRefs -Xwm checks it.
bool DecodeXwma(const TArray<uint8>& B, int32& Rate, int32& Channels, TArray<uint8>& Pcm, FString& Why)
{
	Pcm.Reset();
	if (B.Num() < 12 || FMemory::Memcmp(B.GetData(), "RIFF", 4) || FMemory::Memcmp(B.GetData() + 8, "XWMA", 4)) { Why = TEXT("not xWMA"); return false; }
	TArray<uint8> Wf; const uint8* Data = nullptr; int64 DataN = 0; uint32 Last = 0;
	for (int64 P = 12; P + 8 <= B.Num();)
	{
		uint32 L; FMemory::Memcpy(&L, B.GetData() + P + 4, 4);
		const uint8* D = B.GetData() + P + 8; const int64 N = FMath::Min<int64>(L, B.Num() - P - 8);
		if (!FMemory::Memcmp(B.GetData() + P, "fmt ", 4) && N >= 16) Wf = TArray<uint8>(D, int32(N));
		else if (!FMemory::Memcmp(B.GetData() + P, "dpds", 4) && N >= 4) FMemory::Memcpy(&Last, D + N - 4, 4);
		else if (!FMemory::Memcmp(B.GetData() + P, "data", 4)) { Data = D; DataN = N; }
		P += 8 + int64(L) + (L & 1);
	}
	if (Wf.Num() < 16 || !Data) { Why = TEXT("no fmt / data chunk"); return false; }
	const uint16 Tag = Wf[0] | Wf[1] << 8; Channels = Wf[2] | Wf[3] << 8; FMemory::Memcpy(&Rate, Wf.GetData() + 4, 4);
	const int32 Align = Wf[12] | Wf[13] << 8;
	if (Align <= 0 || Channels <= 0 || Rate <= 0) { Why = TEXT("bad fmt"); return false; }
#if PLATFORM_WINDOWS
	Wf.SetNumZeroed(18);
	if ((Wf[16] | Wf[17] << 8) == 0)
	{
		if (Tag != 0x161) { Why = FString::Printf(TEXT("format 0x%X without codec data (only WMAv2 0x161 gets the stand-in)"), Tag); return false; }
		const uint8 Extra[10] = { 0, 0, 0, 0, 0x1F, 0, 0, 0, 0, 0 };
		Wf.Append(Extra, 10); Wf[16] = 10;
	}
	static HMODULE Mf = LoadLibraryW(L"mfplat.dll");
	using FStartup = HRESULT(WINAPI*)(ULONG, DWORD); using FType = HRESULT(WINAPI*)(IMFMediaType**); using FFromWfx = HRESULT(WINAPI*)(IMFMediaType*, const WAVEFORMATEX*, UINT32);
	using FSampleNew = HRESULT(WINAPI*)(IMFSample**); using FBufNew = HRESULT(WINAPI*)(DWORD, IMFMediaBuffer**);
	static FStartup pStartup = Mf ? (FStartup)(void*)GetProcAddress(Mf, "MFStartup") : nullptr;
	static FType pType = Mf ? (FType)(void*)GetProcAddress(Mf, "MFCreateMediaType") : nullptr;
	static FFromWfx pFromWfx = Mf ? (FFromWfx)(void*)GetProcAddress(Mf, "MFInitMediaTypeFromWaveFormatEx") : nullptr;
	static FSampleNew pSample = Mf ? (FSampleNew)(void*)GetProcAddress(Mf, "MFCreateSample") : nullptr;
	static FBufNew pBuf = Mf ? (FBufNew)(void*)GetProcAddress(Mf, "MFCreateMemoryBuffer") : nullptr;
	static const HRESULT Started = pStartup ? pStartup(MF_VERSION, MFSTARTUP_LITE) : E_FAIL;
	if (!pType || !pFromWfx || !pSample || !pBuf || FAILED(Started)) { Why = TEXT("Media Foundation (mfplat.dll) missing: Windows N needs the Media Feature Pack"); return false; }
	const HRESULT Co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);              // S_FALSE / RPC_E_CHANGED_MODE: COM already up on this thread
	ON_SCOPE_EXIT { if (SUCCEEDED(Co)) CoUninitialize(); };
	IMFTransform* T = nullptr;
	if (FAILED(CoCreateInstance(CLSID_CWMADecMediaObject, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&T))) || !T) { Why = TEXT("Windows' WMA decoder (wmadmod.dll) missing"); return false; }
	ON_SCOPE_EXIT { T->Release(); };
	IMFMediaType* In = nullptr; HRESULT H = pType(&In);
	if (SUCCEEDED(H)) H = pFromWfx(In, (const WAVEFORMATEX*)Wf.GetData(), Wf.Num());
	if (SUCCEEDED(H)) H = T->SetInputType(0, In, 0);
	if (In) In->Release();
	if (FAILED(H)) { Why = FString::Printf(TEXT("decoder refused the input type (0x%08X, format 0x%X)"), uint32(H), Tag); return false; }
	bool bFloat = false;
	auto PickOut = [&]() -> bool                                                  // 16-bit PCM, else 32-bit float (turned to 16-bit below)
	{
		for (int32 Pass = 0; Pass < 2; ++Pass)
			for (DWORD i = 0;; ++i)
			{
				IMFMediaType* O = nullptr; if (FAILED(T->GetOutputAvailableType(0, i, &O)) || !O) break;
				GUID Sub = {}; UINT32 Bits = 0; O->GetGUID(MF_MT_SUBTYPE, &Sub); O->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &Bits);
				const bool bOk = Pass == 0 ? Sub == MFAudioFormat_PCM && Bits == 16 : Sub == MFAudioFormat_Float && Bits == 32;
				if (bOk && SUCCEEDED(T->SetOutputType(0, O, 0))) { UINT32 Ch = 0; if (SUCCEEDED(O->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &Ch)) && Ch) Channels = Ch; O->Release(); bFloat = Pass == 1; return true; }
				O->Release();
			}
		return false;
	};
	if (!PickOut()) { Why = TEXT("decoder offers no 16-bit PCM / float output"); return false; }
	MFT_OUTPUT_STREAM_INFO Info = {}; T->GetOutputStreamInfo(0, &Info);
	const bool bOwn = !(Info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES));
	const DWORD OutCb = FMath::Max<DWORD>(Info.cbSize, 1 << 16);
	TArray<uint8> Raw;
	auto Pull = [&]() -> HRESULT                                                  // every ready output; NEED_MORE_INPUT = all out
	{
		for (int32 Guard = 0; Guard < 100000; ++Guard)
		{
			MFT_OUTPUT_DATA_BUFFER Ob = {}; DWORD St = 0;
			if (bOwn) { IMFMediaBuffer* Mb = nullptr; if (FAILED(pSample(&Ob.pSample)) || FAILED(pBuf(OutCb, &Mb))) { if (Ob.pSample) Ob.pSample->Release(); return E_OUTOFMEMORY; } Ob.pSample->AddBuffer(Mb); Mb->Release(); }
			const HRESULT R = T->ProcessOutput(0, 1, &Ob, &St);
			if (Ob.pEvents) Ob.pEvents->Release();
			if (SUCCEEDED(R) && Ob.pSample)
			{
				IMFMediaBuffer* C = nullptr;
				if (SUCCEEDED(Ob.pSample->ConvertToContiguousBuffer(&C)) && C) { BYTE* Pt = nullptr; DWORD L = 0; if (SUCCEEDED(C->Lock(&Pt, nullptr, &L))) { Raw.Append(Pt, L); C->Unlock(); } C->Release(); }
			}
			if (Ob.pSample) Ob.pSample->Release();
			if (R == MF_E_TRANSFORM_STREAM_CHANGE) { if (!PickOut()) return R; continue; }
			if (FAILED(R)) return R;
		}
		return E_FAIL;
	};
	T->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0); T->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
	for (int64 Off = 0; Off + Align <= DataN; Off += Align)
	{
		IMFSample* S = nullptr; IMFMediaBuffer* Mb = nullptr;
		if (FAILED(pSample(&S)) || FAILED(pBuf(Align, &Mb))) { if (S) S->Release(); Why = TEXT("out of memory"); return false; }
		BYTE* Pt = nullptr; Mb->Lock(&Pt, nullptr, nullptr); FMemory::Memcpy(Pt, Data + Off, Align); Mb->Unlock(); Mb->SetCurrentLength(Align);
		S->AddBuffer(Mb); Mb->Release();
		HRESULT R = T->ProcessInput(0, S, 0);
		if (R == MF_E_NOTACCEPTING) { Pull(); R = T->ProcessInput(0, S, 0); }
		S->Release();
		if (FAILED(R)) { Why = FString::Printf(TEXT("decoder stopped at packet %lld (0x%08X)"), Off / Align, uint32(R)); break; }
		if ((R = Pull()) != MF_E_TRANSFORM_NEED_MORE_INPUT) { Why = FString::Printf(TEXT("decoder output failed at packet %lld (0x%08X)"), Off / Align, uint32(R)); break; }
	}
	T->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0); T->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); Pull();
	if (bFloat)
	{
		Pcm.SetNumUninitialized(Raw.Num() / 2);
		const float* F = (const float*)Raw.GetData(); int16* O = (int16*)Pcm.GetData();
		for (int32 i = 0, n = Raw.Num() / 4; i < n; ++i) O[i] = int16(FMath::Clamp(F[i], -1.f, 1.f) * 32767.f);
	}
	else Pcm = MoveTemp(Raw);
	if (Last && uint32(Pcm.Num()) > Last) Pcm.SetNum(Last);                       // dpds: the real length (the last packet is padded)
	Pcm.SetNum(Pcm.Num() - Pcm.Num() % (2 * Channels));
	if (Pcm.IsEmpty() && Why.IsEmpty()) Why = TEXT("decoder gave no samples");
	return !Pcm.IsEmpty();
#else
	Why = TEXT("xWMA: Windows only"); return false;
#endif
}

static bool ReadWav(const TArray<uint8>& B, FSoundWav& W)    // RIFF WAVE, PCM 16-bit (all 5,929 wavs in Skyrim - Sounds.bsa are); also xWMA (music) and .fuz (voice: its xWMA part)
{
	if (B.Num() >= 12 && !FMemory::Memcmp(B.GetData(), "FUZE", 4))               // .fuz: "FUZE", version, lip size at 8, lip data at 12, then the xWMA (OpenSky fuz.md)
	{
		uint32 Lip; FMemory::Memcpy(&Lip, B.GetData() + 8, 4);
		if (12 + int64(Lip) >= B.Num()) return false;
		return ReadWav(TArray<uint8>(B.GetData() + 12 + Lip, B.Num() - 12 - int32(Lip)), W);
	}
	if (B.Num() >= 12 && !FMemory::Memcmp(B.GetData() + 8, "XWMA", 4))
	{
		FString Why;
		if (DecodeXwma(B, W.Rate, W.Channels, W.Pcm, Why)) return true;
		static int32 Told = 0; if (Told++ < 3) UE_LOG(LogDovahWorld, Warning, TEXT("xWMA not played: %s (silent)"), *Why);
		W.Rate = 0; return false;
	}
	if (B.Num() < 12 || FMemory::Memcmp(B.GetData(), "RIFF", 4) || FMemory::Memcmp(B.GetData() + 8, "WAVE", 4)) return false;
	int32 Tag = 0, Bits = 0;
	for (int64 P = 12; P + 8 <= B.Num();)
	{
		uint32 L; FMemory::Memcpy(&L, B.GetData() + P + 4, 4);
		const uint8* D = B.GetData() + P + 8; const int32 N = int32(FMath::Min<int64>(L, B.Num() - P - 8));
		if (!FMemory::Memcmp(B.GetData() + P, "fmt ", 4) && N >= 16) { Tag = D[0] | D[1] << 8; W.Channels = D[2] | D[3] << 8; FMemory::Memcpy(&W.Rate, D + 4, 4); Bits = D[14] | D[15] << 8; }
		else if (!FMemory::Memcmp(B.GetData() + P, "data", 4)) { const int32 Frame = 2 * FMath::Max(1, W.Channels); W.Pcm = TArray<uint8>(D, N - N % Frame); }
		P += 8 + int64(L) + (L & 1);
	}
	return Tag == 1 && Bits == 16 && W.Channels > 0 && W.Rate > 0 && W.Pcm.Num();
}

// A sound category's level (OpenSky sound-mix.md; CK wiki "Sound Category"): the SNCT chain up to the master, each VNAM static
// volume x the player's slider (else the category's default slider UNAM). Unchecked: that they multiply.
// FNAM 0x01 (unproven bit; OpenSky sound-mix.md): silent while the camera is under water (GUnderWater, set by TickSounds).
// Not built: the DOBJ menu pause / fade (PDMC, PIMC). The dialogue duck: TickAmbience.
static bool GUnderWater = false;
static float CategoryLevel(const TMap<uint32, FSound>& Sounds, const TMap<uint32, float>& MenuVolume, uint32 Cat)
{
	float Vol = 1;
	for (uint32 c = Cat, n = 0; c && n < 16; ++n)
	{
		const FSound* K = Sounds.Find(c); if (!K) break;
		if (GUnderWater && (K->Flags & 1)) return 0.f;
		const float* Slider = MenuVolume.Find(c);
		Vol *= K->Volume / 65535.f * (Slider ? *Slider : K->bMenu ? K->MenuVolume / 65535.f : 1.f);
		c = K->Parent;
	}
	return Vol;
}

// ---- Sounds ---------------------------------------------------------------------------------------------------------
// The game's way, read live (GameFiles FSound, every value checked against xEdit by DumpRefs -Sounds): a placed SOUN
// marker plays its SNDR; fires, streams and torches (MSTT / ACTI / LIGH) play their own looping SNDR (SNAM). An SNDR picks
// one of its wav files (ANAM: a file, or a folder = any wav in it), plays at its static attenuation and dB variance, times
// its SNCT category chain's volumes, pitched by its frequency shift and variance, and falls off from its SOPM's min to
// max distance along the SOPM's 5-point curve. Its conditions (CTDA) are asked of the player every 2 s.
// Unchecked (the exe decides, marked where used): curve points spread evenly from min to max distance; volumes multiply
// down the category chain, with each menu category's default slider (UNAM); envelope looping (16, 32) loops with no fades;
// a placed one-shot plays once per load; sounds with no falloff are heard across the loaded cells. A marker whose XPRM
// is a line (type 4) is heard from its point nearest the listener. Only the player's space sounds (open world or that
// interior). Knobs: DK_VOLUME (1) scales everything; DK_SOUND_LINE (1) scales line lengths.
UAudioComponent* ADovahWorld::MakeSound(uint32 Sndr, const FVector& At, bool& bLoop)
{
	if (Knob(TEXT("DK_AUDIO"), 1) == 0) return nullptr;   // master audio switch: skip file reads, decoding and component creation
	static TSet<FString> Told;
	const FSound* D = Game.Sounds.Find(Sndr);
	if (!D || D->Sig != TEXT("SNDR") || D->Files.IsEmpty()) return nullptr;
	FString Name = D->Files[FMath::RandRange(0, D->Files.Num() - 1)].ToLower().Replace(TEXT("/"), TEXT("\\"));   // as written: "\Data\Sound\FX\x.wav", "fx\x.wav", "fx\fst\grass\walk\r\"
	Name.RemoveFromStart(TEXT("\\")); Name.RemoveFromStart(TEXT("data\\"));
	if (!Name.StartsWith(TEXT("sound\\"))) Name = TEXT("sound\\") + Name;
	if (Name.EndsWith(TEXT("\\")))                                              // a folder: any wav straight in it
	{
		TArray<FString> In;
		for (const TPair<FString, int32>& F : InArchive) if (F.Key.StartsWith(Name) && F.Key.EndsWith(TEXT(".wav")) && !F.Key.Mid(Name.Len()).Contains(TEXT("\\"))) In.Add(F.Key);
		if (In.IsEmpty()) { if (!Told.Contains(Name)) { Told.Add(Name); UE_LOG(LogDovahWorld, Display, TEXT("sound: no wavs in %s"), *Name); } return nullptr; }
		Name = In[FMath::RandRange(0, In.Num() - 1)];
	}
	TSharedPtr<FSoundWav>& W = Wavs.FindOrAdd(Name);
	if (!W)
	{
		W = MakeShared<FSoundWav>(); TArray<uint8> B;
		const int32* A = InArchive.Find(Name);
		if (!A || !Archives[*A].Read(Name, B) || !ReadWav(B, *W)) { W->Rate = 0; UE_LOG(LogDovahWorld, Display, TEXT("sound: %s %s"), *Name, A ? TEXT("not a 16-bit wav") : TEXT("not in the archives")); }
	}
	if (!W->Rate) return nullptr;
	bLoop = D->bValues && D->Values[1] != 0;                                    // LNAM Looping: 0 None, 8 Loop, 16 Envelope Fast, 32 Envelope Slow (DumpRefs -Sounds names)
	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
	Wave->SetSampleRate(W->Rate); Wave->NumChannels = W->Channels; Wave->bLooping = bLoop;
	Wave->Duration = bLoop ? INDEFINITELY_LOOPING_DURATION : W->Pcm.Num() / (2.f * W->Channels * W->Rate);
	Wave->QueueAudio(W->Pcm.GetData(), W->Pcm.Num());
	if (bLoop) Wave->OnSoundWaveProceduralUnderflow = FOnSoundWaveProceduralUnderflow::CreateLambda([Keep = W](USoundWaveProcedural* S, int32) { S->QueueAudio(Keep->Pcm.GetData(), Keep->Pcm.Num()); });
	float Vol = FMath::Pow(10.f, -(D->Attenuation / 100.f + FMath::FRandRange(0.f, float(D->DbVariance))) / 20.f);   // static attenuation + dB variance, both dB down
	Vol *= CategoryLevel(Game.Sounds, MenuVolume, D->Category);
	UAudioComponent* Ac = NewObject<UAudioComponent>(this);
	Ac->bAutoActivate = false; Ac->bAutoDestroy = false;
	Ac->SetSound(Wave);
	Ac->SetVolumeMultiplier(Vol * MasterVolume * Knob(TEXT("DK_VOLUME"), 1.f));
	Ac->SetPitchMultiplier(FMath::Max(0.1f, 1.f + (D->FreqShift + FMath::RandRange(-int32(D->FreqVariance), int32(D->FreqVariance))) / 100.f));
	Ac->bOverrideAttenuation = true;
	FSoundAttenuationSettings& Fall = Ac->AttenuationOverrides;
	const FSound* O = Game.Sounds.Find(D->Output);
	Fall.bSpatialize = O && O->OutType == 0;                                     // MNAM 0 "Uses HRTF": a point in the world; 1 "Defined Speaker Output": a fixed speaker mix
	Fall.bAttenuate = O && O->bCurve && (O->OutFlags & 1);                      // NAM1 bit 0 "Attenuates With Distance"
	if (Fall.bAttenuate)
	{
		const float CM = GameXform::CM;
		Fall.AttenuationShape = EAttenuationShape::Sphere;
		Fall.AttenuationShapeExtents = FVector(O->MinDist * CM, 0, 0);
		Fall.FalloffDistance = FMath::Max(1.f, (O->MaxDist - O->MinDist) * CM);
		Fall.DistanceAlgorithm = EAttenuationDistanceModel::Custom;
		FRichCurve* Cv = Fall.CustomAttenuationCurve.GetRichCurve(); Cv->Reset();
		for (int32 k = 0; k < 5; ++k) Cv->AddKey(k / 4.f, O->Curve[k] / 100.f);   // unchecked: the 5 points spread evenly from min to max
	}
	Ac->SetupAttachment(GetRootComponent());
	Ac->SetAbsolute(true, true, true);
	Ac->SetWorldLocation(At);
	Ac->RegisterComponent();
	return Ac;
}

// Creature loops (OpenSky actor-sounds.md; UESP NPC_ CSDT / CSDI / CSDC, CK wiki "Sounds Tab"): an NPC_'s sound types, or (CSCR set)
// its audio template's (a chain; the template's list replaces its own). Type 7 conscious loop plays while it lives; type 6 movement
// loop on top while it moves (> 10 units/s, ours). Each follows its actor, stops on death, hidden (inside its interior) or unload.
// Only the nearest 8 actors within 3,000 units (OpenSky's values; the game's rule is not known). Types 0-5 (idle, aware, attack, hit,
// death, weapon): not played (no source says when). Unconscious / bleedout: no such state here yet. Knob DK_ACTOR_LOOPS=0: off.
// Unproven: CSDT type numbers 6 / 7 and CSDI as a SNDR / SOUN FormID (UESP layout, not checked by DumpRefs).
struct FActorLoop { TWeakObjectPtr<UAudioComponent> Live, Move; FVector Last = FVector::ZeroVector; };
static TMap<uint32, FActorLoop> GActorLoops;                                     // placed ref -> its playing loops
static TMap<uint32, TPair<uint32, uint32>> GLoopsOf;                             // NPC_ -> (conscious SNDR, movement SNDR), 0 = none
void ADovahWorld::TickSounds(float Dt)
{
	if (const APlayerController* Pc = GetWorld()->GetFirstPlayerController(); Pc && Pc->PlayerCameraManager)   // line sounds: from the point on the line nearest the listener
	{
		const FVector Ear = Pc->PlayerCameraManager->GetCameraLocation();
		for (const FPlaying& P : Sounding) if (P.A != P.B && P.C.IsValid()) P.C->SetWorldLocation(FMath::ClosestPointOnSegment(Ear, P.A, P.B));
		const float Top = WaterAt(Ear);                                          // under water: the categories with FNAM 0x01 go silent, back on surfacing
		if (const bool bUnder = Top != FLT_MAX && Ear.Z < Top; bUnder != GUnderWater)   // ponytail: open-world water only (WaterAt); AdjustVolume replaces a running dialogue duck fade
		{
			GUnderWater = bUnder;
			auto Muted = [&](uint32 Cat) { for (int32 n = 0; Cat && n < 16; ++n) { const FSound* K = Game.Sounds.Find(Cat); if (!K) break; if (K->Flags & 1) return true; Cat = K->Parent; } return false; };
			auto Set = [&](uint32 Sndr, UAudioComponent* C) { const FSound* D = Game.Sounds.Find(Sndr); if (C && D && Muted(D->Category)) C->AdjustVolume(0.2f, bUnder ? 0.f : 1.f); };
			for (const FPlaying& P : Sounding) Set(P.Sndr, P.C.Get());
			for (const TPair<uint32, TWeakObjectPtr<UAudioComponent>>& A : AmbLoops) Set(A.Key, A.Value.Get());
			for (TPair<uint32, FActorLoop>& A : GActorLoops) for (TWeakObjectPtr<UAudioComponent>* C : {&A.Value.Live, &A.Value.Move}) if (C->IsValid()) { (*C)->Stop(); *C = nullptr; }   // actor loops: made again below at the new level (CategoryLevel)
			UE_LOG(LogDovahWorld, Display, TEXT("sound mix: camera %s water"), bUnder ? TEXT("under") : TEXT("out of"));
		}
	}
	if (Knob(TEXT("DK_ACTOR_LOOPS"), 1) != 0)
	{
		auto LoopsOf = [&](uint32 Npc) -> TPair<uint32, uint32>
		{
			if (const TPair<uint32, uint32>* Had = GLoopsOf.Find(Npc)) return *Had;
			TPair<uint32, uint32> Got(0, 0);
			for (uint32 Id = Npc, n = 0; Id && n < 8; ++n)                           // CSCR: the template's list replaces this one's
			{
				const FRecordInfo* R = Game.Records.Find(Id); if (!R || R->Sig != TEXT("NPC_")) break;
				uint32 Tpl = 0, Type = MAX_uint32; TPair<uint32, uint32> Own(0, 0);
				GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L)
				{
					if (L < 4) return; uint32 V; FMemory::Memcpy(&V, P, 4);
					if (S == TEXT("CSCR")) Tpl = Game.Global(R->Plugin, V);
					else if (S == TEXT("CSDT")) Type = V;
					else if (S == TEXT("CSDI"))
					{
						uint32 Id2 = Game.Global(R->Plugin, V); if (const FSound* So = Game.Sounds.Find(Id2); So && So->Sig == TEXT("SOUN")) Id2 = So->Descriptor;
						if (Type == 7 && !Own.Key) Own.Key = Id2; else if (Type == 6 && !Own.Value) Own.Value = Id2;   // first sound of each type (CSDC chance not rolled for loops)
					}
				});
				if (!Tpl) { Got = Own; break; }
				Id = Tpl;
			}
			return GLoopsOf.Add(Npc, Got);
		};
		const APawn* Pawn = UGameplayStatics::GetPlayerPawn(GetWorld(), 0);
		const FVector Here = Pawn ? Pawn->GetActorLocation() : FVector::ZeroVector;
		TArray<TPair<float, FPoser*>> Near;
		for (const TSharedPtr<FPoser>& P : Posers)
			if (P && P->Ref && !P->bPlayer && !P->bDead && P->Lead && P->Lead->IsVisible())
			{
				const float D2 = FVector::DistSquared(P->Lead->GetComponentLocation(), Here);
				if (D2 < FMath::Square(3000 * GameXform::CM)) Near.Emplace(D2, P.Get());
			}
		Near.Sort([](const TPair<float, FPoser*>& A, const TPair<float, FPoser*>& B) { return A.Key < B.Key; });
		Near.SetNum(FMath::Min(Near.Num(), 8));
		TSet<uint32> Keep;
		for (const TPair<float, FPoser*>& N : Near)
		{
			FPoser& P = *N.Value;
			const FRef* R = Game.Refs.Find(P.Ref);
			const uint32 Npc = P.Mind && P.Mind->Npc ? P.Mind->Npc : R ? R->Base : 0;
			const TPair<uint32, uint32> L = LoopsOf(Npc);
			if (!L.Key && !L.Value) continue;
			Keep.Add(P.Ref);
			FActorLoop& A = GActorLoops.FindOrAdd(P.Ref);
			const FVector At = P.Lead->GetComponentLocation();
			const bool bMoving = Dt > 0 && A.Last != FVector::ZeroVector && FVector::Dist(At, A.Last) / Dt > 10 * GameXform::CM;
			A.Last = At;
			auto Run = [&](TWeakObjectPtr<UAudioComponent>& C, uint32 Sndr, bool bOn)
			{
				if (bOn && !C.IsValid() && Sndr) { bool bLoop = false; if (UAudioComponent* Ac = MakeSound(Sndr, At, bLoop)) { Ac->FadeIn(0.5f); C = Ac; static int32 Told = 0; if (Told++ < 8) UE_LOG(LogDovahWorld, Display, TEXT("actor loop: %s plays %s"), *Game.Records.FindRef(Npc).Edid, *Game.Records.FindRef(Sndr).Edid); } }
				else if (bOn && C.IsValid() && !C->IsPlaying()) C->Play();          // a SNDR without LNAM looping: played again
				else if (!bOn && C.IsValid()) { C->FadeOut(0.5f, 0.f); C->bAutoDestroy = true; C = nullptr; }
				if (C.IsValid()) C->SetWorldLocation(At);
			};
			Run(A.Live, L.Key, true);
			Run(A.Move, L.Value, bMoving);
		}
		for (auto It = GActorLoops.CreateIterator(); It; ++It)                   // dead, hidden, unloaded or no longer among the nearest: stop
			if (!Keep.Contains(It.Key()))
			{
				for (TWeakObjectPtr<UAudioComponent>* C : {&It.Value().Live, &It.Value().Move}) if (C->IsValid()) { (*C)->FadeOut(0.5f, 0.f); (*C)->bAutoDestroy = true; }
				It.RemoveCurrent();
			}
	}
	else if (GActorLoops.Num()) { for (TPair<uint32, FActorLoop>& A : GActorLoops) for (TWeakObjectPtr<UAudioComponent>* C : {&A.Value.Live, &A.Value.Move}) if (C->IsValid()) (*C)->Stop(); GActorLoops.Reset(); }
	if ((SoundClock -= Dt) > 0) return;
	SoundClock = 2.f;
	FMind Me; Me.Ref = PlayerRef; Me.Npc = 7; Me.Cell = PlayerIn;               // conditions asked of the player (unchecked)
	int32 On = 0;
	Sounding.RemoveAll([](const FPlaying& P) { return !P.C.IsValid(); });
	for (FPlaying& P : Sounding)
	{
		const FSound* D = Game.Sounds.Find(P.Sndr);
		const bool bHere = P.C->AudioComponentUserID == FName(*FString::FromInt(PlayerIn));   // only the space the player is in: open world (0) or that interior (built under the map)
		const bool bWant = D && bHere && Pass(D->Conds, Me, nullptr) && (P.bLoop || !P.bPlayed);
		if (bWant && !P.C->IsPlaying()) { P.C->Play(); P.bPlayed = true; }
		else if (!bWant && P.bLoop && P.C->IsPlaying()) P.C->FadeOut(1.f, 0.f);
		On += P.C->IsPlaying();
	}
	static int32 Said = -1;
	if (On * 100000 + Sounding.Num() == Said) return;
	Said = On * 100000 + Sounding.Num();
	TArray<TPair<float, FString>> Near;                                         // the nearest playing ones: which, how far (game units), from where
	const APawn* Pawn = UGameplayStatics::GetPlayerPawn(GetWorld(), 0);
	for (const FPlaying& P : Sounding)
		if (Pawn && P.C->IsPlaying())
		{
			const FRecordInfo* R = Game.Records.Find(P.Sndr);
			Near.Emplace(FVector::Dist(P.C->GetComponentLocation(), Pawn->GetActorLocation()) / GameXform::CM, (R ? R->Edid : FString()) + (P.C->AttenuationOverrides.bAttenuate ? TEXT("") : TEXT(" (no falloff)")));
		}
	Near.Sort([](const TPair<float, FString>& A, const TPair<float, FString>& B) { return A.Key < B.Key; });
	FString List, Flat; int32 NFlat = 0; for (int32 i = 0; i < Near.Num(); ++i) { if (i < 6) List += FString::Printf(TEXT(" %s %.0f,"), *Near[i].Value, Near[i].Key); if (Near[i].Value.EndsWith(TEXT("(no falloff)")) && NFlat++ < 8) Flat += FString::Printf(TEXT(" %s %.0f,"), *Near[i].Value, Near[i].Key); }
	UE_LOG(LogDovahWorld, Display, TEXT("sounds: %d playing of %d in loaded cells (%d wav files read); nearest:%s | %d with no falloff:%s"), On, Sounding.Num(), Wavs.Num(), *List, NFlat, *Flat);
}

// ---- Use-key sounds, ambience, dialogue duck (OpenSky world-sfx.md, sound-mix.md) ------------------------------------------
static uint32 GSfdc = 0, GNdsc = 0;   // DOBJ NDSC: the other voices that duck while a line is spoken, like SFDC (OpenSky sound-mix.md; NDSC read with the music tags)
                                                        // DOBJ SFDC: the effects that duck under dialogue (read with BTMS / MDSC in TickMusic)

uint32 ADovahWorld::PlayerCell() const                                           // the player's CELL record: the interior, else the open-world cell under the pawn
{
	if (PlayerIn) return PlayerIn;
	const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0); if (!Pw) return 0;
	const FVector E = Pw->GetActorLocation();
	const FIntPoint G(FMath::FloorToInt(E.X / GameXform::CM / CellUnits), FMath::FloorToInt(-E.Y / GameXform::CM / CellUnits));
	for (const FCell& C : Cells) if (C.Key == G && !C.Interior) return C.Rec;
	return 0;
}

// The used object's base: DOOR SNAM open / ANAM close, ACTI VNAM activation, CONT SNAM open / QNAM close (UESP DOOR / ACTI /
// CONT; unproven here). A SOUN marker goes on to its SNDR (SDSC). Played once where At is (UE cm), category volume as MakeSound.
// ponytail: DOOR BNAM loop not played (our load doors move the player at once, they do not swing).
void ADovahWorld::UseSound(uint32 Ref, bool bClose, const FVector& At)
{
	const FRef* R = Game.Refs.Find(Ref); const FRecordInfo* B = R ? Game.Records.Find(R->Base) : nullptr; if (!B) return;
	const bool bDoor = B->Sig == TEXT("DOOR"), bCont = B->Sig == TEXT("CONT"), bHarvest = B->Sig == TEXT("FLOR") || B->Sig == TEXT("TREE");
	const TCHAR* Sub = bDoor || bCont ? (bClose ? (bDoor ? TEXT("ANAM") : TEXT("QNAM")) : TEXT("SNAM")) : !bClose && B->Sig == TEXT("ACTI") ? TEXT("VNAM") : !bClose && bHarvest ? TEXT("SNAM") : nullptr;   // FLOR / TREE SNAM = harvest sound (OpenSky world-records.md)
	if (!Sub) return;
	auto Field = [&](const TCHAR* Name)
	{
		uint32 F = 0; GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Name && L >= 4) FMemory::Memcpy(&F, P, 4); });
		F = F ? Game.Global(B->Plugin, F) : 0;
		if (const FSound* S = Game.Sounds.Find(F); S && S->Sig == TEXT("SOUN")) F = S->Descriptor;
		return F;
	};
	uint32 Id = Field(Sub);
	// DOOR BNAM loop (OpenSky world-sfx.md): starts at the door on open ("motion started"), stopped on close / the move, then the close sound.
	// No Skyrim.esm door has one (OpenSky's count: 0); mods may. DK_DOOR_LOOP=0: off.
	static TMap<uint32, TWeakObjectPtr<UAudioComponent>> DoorLoops;
	if (bDoor && bClose) if (TWeakObjectPtr<UAudioComponent> Old; DoorLoops.RemoveAndCopyValue(Ref, Old) && Old.IsValid()) Old->Stop();
	if (bDoor && !bClose && Knob(TEXT("DK_DOOR_LOOP"), 1) != 0)
		if (const uint32 LoopId = Field(TEXT("BNAM")))
		{
			bool bL = true; const double D0[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R->Pos, D0, L, Ro);   // at the door
			if (UAudioComponent* Lc = MakeSound(LoopId, FVector(L[0], L[1], L[2]), bL)) { Lc->bAutoDestroy = true; Lc->Play(); DoorLoops.Add(Ref, Lc); }
		}
	bool bLoop = false;
	UAudioComponent* Ac = Id ? MakeSound(Id, At, bLoop) : nullptr;
	if (Ac) { Ac->bAutoDestroy = true; Ac->Play(); }
	UE_LOG(LogDovahWorld, Display, TEXT("use sound: %s %s %s -> %s%s"), *B->Sig, *B->Edid, Sub, Id ? *Game.Records.FindRef(Id).Edid : TEXT("none"), Ac || !Id ? TEXT("") : TEXT(" (not played: no wav)"));
}

// The ambience bed of the player's place: outside, the sound areas (REGN RDAT type 7, RDSA) of the cell's XCLR regions (an area
// with the override flag, RDAT flags bit 0: only the highest RDAT priority overriding one); inside, the cell's acoustic space
// (XCAS ASPC SNAM) plus the sound area of the region it names (ASPC RDAT). An entry may play when the weather's class (WTHR DATA
// byte 11: 1 pleasant, 2 cloudy, 4 rainy, 8 snow; unproven) is in its flags (none = all; inside: all) and its SNDR conditions pass
// on the player. A looping SNDR (LNAM) plays all the time; the others roll every 1-5 s (OpenMW's Morrowind values, OpenSky's pick:
// no source gives Skyrim's), the first in record order whose chance (0-1) hits plays once. No position, no falloff.
// The dialogue duck: while a line is spoken (Subtitle), music (DOBJ MDSC) goes to 0.4 over fMusicDuckingSeconds 6 and back over
// fMusicUnDuckingSeconds 8 (Skyrim_Default.ini [Audio]; the user's Skyrim.ini wins: DuckS / UnduckS), effects under DOBJ SFDC to 0.5 the same way
// (both levels OpenSky's, unverified). ponytail: the menu pause / fade (PDMC, PIMC, PDLC) not built; FNAM 0x01 mute: CategoryLevel.
void ADovahWorld::TickAmbience(float Dt)
{
	const bool bTalk = !Subtitle.IsEmpty();
	if (bTalk != bDucked)
	{
		bDucked = bTalk;
		const float S = bTalk ? DuckS : UnduckS;                                  // Skyrim.ini [Audio] fMusicDuckingSeconds / fMusicUnDuckingSeconds (defaults 6 / 8; read in DovahWorld.cpp)
		if (MusicNow.IsValid()) MusicNow->AdjustVolume(S, bTalk ? 0.4f : 1.f);
		auto Under = [&](uint32 Cat) { for (int32 n = 0; Cat && n < 16; ++n) { if (Cat == GSfdc || (GNdsc && Cat == GNdsc)) return true; const FSound* K = Game.Sounds.Find(Cat); Cat = K ? K->Parent : 0; } return false; };
		for (const FPlaying& P : Sounding) if (const FSound* D = Game.Sounds.Find(P.Sndr); D && P.C.IsValid() && (GSfdc || GNdsc) && Under(D->Category)) P.C->AdjustVolume(S, bTalk ? 0.5f : 1.f);
		for (const TPair<uint32, TWeakObjectPtr<UAudioComponent>>& A : AmbLoops) if (const FSound* D = Game.Sounds.Find(A.Key); D && A.Value.IsValid() && (GSfdc || GNdsc) && Under(D->Category)) A.Value->AdjustVolume(S, bTalk ? 0.5f : 1.f);
	}
	if ((AmbClock -= Dt) > 0) return;
	AmbClock = FMath::FRandRange(1.f, 5.f);
	auto Sound = [&](uint32 Id) { if (const FSound* S = Game.Sounds.Find(Id); S && S->Sig == TEXT("SOUN")) return S->Descriptor; return Id; };
	TArray<FRegionSound> Bed;
	auto Area = [&](const FRegion& Rg, int32 Plugin, TArray<TPair<int32, TArray<FRegionSound>>>& Over)
	{
		for (const FRegionData& D : Rg.Entries) if (D.Type == 7)
		{
			TArray<FRegionSound> S = D.Sounds; for (FRegionSound& X : S) X.Sound = Sound(Game.Global(Plugin, X.Sound));
			if (D.Flags & 1) Over.Add({D.Priority, MoveTemp(S)}); else Bed.Append(S);
		}
	};
	TArray<TPair<int32, TArray<FRegionSound>>> Over;
	const uint32 CellRec = PlayerCell();
	const FRecordInfo* Cr = CellRec ? Game.Records.Find(CellRec) : nullptr;
	uint32 Space = 0;
	if (Cr && PlayerIn)
	{
		FCellExtra Ex; GameFiles::CellExtra(*Cr, Ex);
		if (const FRecordInfo* As = Ex.Acoustic ? Game.Records.Find(Ex.Acoustic) : nullptr)
			GameFiles::ForSub(As->Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				uint32 Id; if (L < 4) return; FMemory::Memcpy(&Id, P, 4); Id = Game.Global(As->Plugin, Id);
				if (S == TEXT("SNAM")) { Space = Sound(Id); if (Space) Bed.Add({Space, 0, 1.f}); }          // its ambient loop
				else if (S == TEXT("RDAT")) if (const FRecordInfo* Rr = Game.Records.Find(Id)) { FRegion Rg; if (GameFiles::Region(*Rr, Rg)) Area(Rg, Rr->Plugin, Over); }
			});
	}
	else if (Cr)
		GameFiles::ForSub(Cr->Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			if (S != TEXT("XCLR")) return;
			for (int32 o = 0; o + 4 <= L; o += 4) { uint32 Id; FMemory::Memcpy(&Id, P + o, 4); if (const FRecordInfo* Rr = Game.Records.Find(Id)) { FRegion Rg; if (GameFiles::Region(*Rr, Rg)) Area(Rg, Rr->Plugin, Over); } }
		});
	if (Over.Num()) { Over.Sort([](const auto& A, const auto& B) { return A.Key > B.Key; }); Bed = MoveTemp(Over[0].Value); if (Space) Bed.Add({Space, 0, 1.f}); }
	const uint32 Class = PlayerIn ? 0xF : (Wthr.Data[11] & 0xF);
	FMind Me; Me.Ref = PlayerRef; Me.Npc = 7; Me.Cell = PlayerIn;
	auto Flat = [](UAudioComponent* Ac) { Ac->bAllowSpatialization = false; Ac->AttenuationOverrides.bSpatialize = false; Ac->AttenuationOverrides.bAttenuate = false; Ac->bAutoDestroy = true; };   // the bed has no place
	TSet<uint32> Want; bool bRolled = false;
	for (const FRegionSound& E : Bed)
	{
		const FSound* D = Game.Sounds.Find(E.Sound);
		if (!D || D->Sig != TEXT("SNDR") || ((E.Flags & 0xF) && !(E.Flags & Class)) || !Pass(D->Conds, Me, nullptr)) continue;
		if (D->bValues && D->Values[1] != 0) { Want.Add(E.Sound); continue; }       // LNAM loop / envelope: the whole time
		if (bRolled || FMath::FRand() >= E.Chance) continue;
		bRolled = true; bool bLoop = false;
		if (UAudioComponent* Ac = MakeSound(E.Sound, FVector::ZeroVector, bLoop)) { Flat(Ac); Ac->Play(); }
	}
	for (auto It = AmbLoops.CreateIterator(); It; ++It) if (!Want.Contains(It.Key()) || !It.Value().IsValid()) { if (It.Value().IsValid()) It.Value()->FadeOut(1.f, 0.f); It.RemoveCurrent(); }
	for (uint32 Id : Want)
	{
		if (AmbLoops.Contains(Id)) continue;
		bool bLoop = false;
		if (UAudioComponent* Ac = MakeSound(Id, FVector::ZeroVector, bLoop)) { Flat(Ac); Ac->FadeIn(1.f); AmbLoops.Add(Id, Ac); }
	}
	static int32 Said = -1;
	if (Said != Bed.Num() * 1000 + AmbLoops.Num()) { Said = Bed.Num() * 1000 + AmbLoops.Num(); UE_LOG(LogDovahWorld, Display, TEXT("ambience: %s, %d entries, %d loops playing%s"), Cr ? *Cr->Edid : TEXT("no cell"), Bed.Num(), AmbLoops.Num(), Over.Num() ? TEXT(" (override area)") : TEXT("")); }
}

// ---- Music (OpenSky music.md; UESP MUSC / MUST / DOBJ; CK wiki "Music Type") -----------------------------------------
// Which MUSC plays: in a fight (a living actor hostile to the player) DOBJ BTMS, else the first MUSC by FormID whose editor ID starts
// with MUSCombat; else the top of the scripts' MusicType.Add list (MUSC PNAM priority, 1 = highest, none = 100: OpenSky's pick; tie:
// the newest); else the place: CELL XCMO -> its location's LCTN NAM1 (CELL XLCN) -> the first CELL XCLR region with a REGN RDMO ->
// WRLD ZNAM (outside). That order is OpenSky's, from the data (no source states it). Playlist: MUSC TNAM tracks (MUST ANAM; a palette's
// SNAM children, at most 4 deep); MUSC FNAM 0x08 keeps the order, else shuffled; at a track's end 0x01 = silence, 0x04 = the next
// (round), neither = the same again. A new MUSC: the old fades out and the new in over WNAM seconds (none: 2; FNAM 0x02 Abrupt: at
// once). Level: DOBJ MDSC's category chain (CategoryLevel). File: the written name (music\ rules), else the same with .xwm (OpenSky:
// Skyrim.esm names .wav, the archives ship .xwm). 16-bit wavs and xWMA (DecodeXwma: Windows' WMA decoder) play.
// Knob DK_MUSIC: its volume x (0 = off). DOBJ tags: the latest plugin's DOBJ record per tag (ponytail: GameFiles keeps no overridden copies of one DOBJ, so those are not merged); no location found from
// "the location whose cell list holds the cell"; no menu pause (the dialogue duck: TickAmbience).
// Special moments (OpenSky music.md "Special music" / "Discovery music"): DOBJ DTMS when the player dies (only if its MUSC has Plays One
// Selection, 0x01), LUMS when the level-up menu opens, DCMS when a location with the LocTypeClearable keyword turns cleared, discovery
// MUSC by the marker's TNAM type (1 MUSDiscoveryCity, 2 MUSDiscoveryTown, 4/7/8/12/15 MUSDiscoveryDungeon, else MUSDiscoveryGeneric;
// type numbers OpenSky's, unproven). One track, then the place music is picked again (ponytail: not the exact interrupted track).
// Not started in a fight; a fight cuts it. Knob DK_MUSIC_MOMENTS=0: none. Callers (DovahHud level-up / discovery, DovahNatives
// Location.SetCleared) use MusicMoment / MusicDiscovered / MusicCleared (declared in DovahWorldParts.h).
static FString GMoment; static uint32 GMomentLoc = 0;
void MusicMoment(const FString& TagOrEdid) { GMoment = TagOrEdid; GMomentLoc = 0; }
void MusicDiscovered(uint32 MarkerType)
{
	const uint32 T = MarkerType;
	MusicMoment(T == 1 ? TEXT("MUSDiscoveryCity") : T == 2 ? TEXT("MUSDiscoveryTown") : (T == 4 || T == 7 || T == 8 || T == 12 || T == 15) ? TEXT("MUSDiscoveryDungeon") : TEXT("MUSDiscoveryGeneric"));
}
void MusicCleared(uint32 Location) { GMoment = TEXT("DCMS"); GMomentLoc = Location; }
void ADovahWorld::TickMusic(float Dt)
{
	if (Knob(TEXT("DK_AUDIO"), 1) == 0) return;
	if ((MusicClock -= Dt) > 0) return;
	MusicClock = 1;
	const double Now = GetWorld()->GetTimeSeconds();
	auto Musc = [&](uint32 Id) -> const FRecordInfo* { const FRecordInfo* R = Id ? Game.Records.Find(Id) : nullptr; return R && R->Sig == TEXT("MUSC") ? R : nullptr; };
	auto Link = [](const FRecordInfo& R, const TCHAR* Sub) { uint32 Id = 0; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub && L >= 4) FMemory::Memcpy(&Id, P, 4); }); return Id; };
	static uint32 Combat = MAX_uint32, Cat = 0;                                  // DOBJ BTMS (battle music), MDSC (music sound category)
	static uint32 Death = 0, LvUpM = 0, Cleared = 0, Moment = 0;                  // DOBJ DTMS / LUMS / DCMS; the special moment playing (0 none)
	if (Combat == MAX_uint32)
	{
		Combat = 0; uint32 Low = MAX_uint32; int32 From[7] = {-1, -1, -1, -1, -1, -1, -1};   // each tag merged over plugins: the latest plugin naming it wins (OpenSky music.md)
		for (const TPair<uint32, FRecordInfo>& It : Game.Records)
		{
			if (It.Value.Sig == TEXT("DOBJ"))                                     // DNAM: (4-letter use, FormID) pairs (proven: xEdit DOBJ DNAM = u32 use + FormID)
				GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L)
				{
					if (S != TEXT("DNAM")) return;
					for (int32 o = 0; o + 8 <= L; o += 8)
					{
						uint32 Id; FMemory::Memcpy(&Id, P + o + 4, 4); Id = Game.Global(It.Value.Plugin, Id);
						const int32 k = !FMemory::Memcmp(P + o, "BTMS", 4) ? 0 : !FMemory::Memcmp(P + o, "MDSC", 4) ? 1 : !FMemory::Memcmp(P + o, "SFDC", 4) ? 2
							: !FMemory::Memcmp(P + o, "DTMS", 4) ? 3 : !FMemory::Memcmp(P + o, "LUMS", 4) ? 4 : !FMemory::Memcmp(P + o, "DCMS", 4) ? 5 : !FMemory::Memcmp(P + o, "NDSC", 4) ? 6 : -1;
						if (k < 0 || It.Value.Plugin < From[k]) continue;
						From[k] = It.Value.Plugin; (k == 0 ? Combat : k == 1 ? Cat : k == 2 ? GSfdc : k == 3 ? Death : k == 4 ? LvUpM : k == 5 ? Cleared : GNdsc) = Id;
					}
				});
			if (It.Value.Sig == TEXT("MUSC") && It.Value.Edid.StartsWith(TEXT("MUSCombat"), ESearchCase::IgnoreCase) && It.Key < Low) Low = It.Key;
		}
		if (!Musc(Combat)) Combat = Low == MAX_uint32 ? 0 : Low;
	}
	bool bFight = false;
	for (const TSharedPtr<FPoser>& P : Posers) if (P->Mind && P->Mind->bHostile && !P->bDead) { bFight = true; break; }
	static bool bWasDead = false;
	if (PlayerBody && PlayerBody->bDead && !bWasDead) GMoment = TEXT("DTMS");
	bWasDead = PlayerBody && PlayerBody->bDead;
	if (!GMoment.IsEmpty())                                                      // a special moment asked for (MusicMoment): its MUSC
	{
		uint32 M = GMoment == TEXT("DTMS") ? Death : GMoment == TEXT("LUMS") ? LvUpM : GMoment == TEXT("DCMS") ? Cleared : 0;
		if (!M && GMoment.StartsWith(TEXT("MUS"))) for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("MUSC") && It.Value.Edid.Equals(GMoment, ESearchCase::IgnoreCase)) { M = It.Key; break; }
		if (M == Death && M)                                                     // DTMS only with Plays One Selection (OpenSky music.md)
			if (const FRecordInfo* R = Musc(M)) { uint32 F = 0; GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("FNAM") && L == 4) FMemory::Memcpy(&F, P, 4); }); if (!(F & 1)) M = 0; }
		if (M && GMoment == TEXT("DCMS"))                                        // only a location with the LocTypeClearable keyword (KWDA)
		{
			const FRecordInfo* Lr = GMomentLoc ? Game.Records.Find(GMomentLoc) : nullptr; bool bKw = false;
			if (Lr) GameFiles::ForSub(Lr->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 K; FMemory::Memcpy(&K, P + o, 4); if (const FRecordInfo* Kr = Game.Records.Find(Game.Global(Lr->Plugin, K))) bKw |= Kr->Edid == TEXT("LocTypeClearable"); } });
			if (!bKw) M = 0;
		}
		if (Musc(M) && !bFight && Knob(TEXT("DK_MUSIC_MOMENTS"), 1) != 0) { Moment = M; UE_LOG(LogDovahWorld, Display, TEXT("music: special moment %s (%s)"), *Game.Records.FindRef(M).Edid, *GMoment); }
		GMoment.Reset();
	}
	if (bFight) Moment = 0;                                                      // a fight cuts the moment
	uint32 Want = 0; FString Why = TEXT("nothing names music here");
	if (bFight && Combat) { Want = Combat; Why = TEXT("combat"); }
	if (!Want && Moment) { Want = Moment; Why = TEXT("special moment"); }
	if (!Want && Quests)
	{
		int32 Best = MAX_int32;
		for (uint32 M : Quests->Music)
			if (const FRecordInfo* R = Musc(M))
			{
				int32 Pr = 100; GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("PNAM") && L >= 2) Pr = P[0] | P[1] << 8; });
				if (Pr <= Best) { Best = Pr; Want = M; Why = TEXT("script (MusicType.Add)"); }
			}
	}
	if (!Want)
	{
		const uint32 CellRec = PlayerCell();
		const FRecordInfo* Cr = CellRec ? Game.Records.Find(CellRec) : nullptr;
		FCellExtra Ex; if (Cr) GameFiles::CellExtra(*Cr, Ex);
		const FRecordInfo* Loc = Cr ? Game.Records.Find(Link(*Cr, TEXT("XLCN"))) : nullptr;
		if (!Loc && Cr && !PlayerIn && Knob(TEXT("DK_MUSIC_LCEC"), 1) != 0)       // no XLCN: the location whose LCEC / ACEC cell list holds this open-world cell (OpenSky locations.md;
		{                                                                        // layout WRLD then int16 grid Y, X pairs: OpenSky's, unproven); two claim it: the deeper PNAM chain wins (OpenSky's inference)
			static TMap<uint64, TPair<uint32, int32>> Claims; static bool bClaims = false;
			auto CellKey = [](uint32 Wrld, int32 X, int32 Y) { return (uint64(Wrld) << 32) | (uint64(uint16(int16(X))) << 16) | uint64(uint16(int16(Y))); };
			if (!bClaims)
			{
				bClaims = true;
				for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("LCTN"))
				{
					int32 Depth = 0; TSet<uint32> Seen;
					for (uint32 L = It.Key; L && !Seen.Contains(L) && Depth < 16; ++Depth) { Seen.Add(L); const FRecordInfo* Lr = Game.Records.Find(L); L = Lr ? Link(*Lr, TEXT("PNAM")) : 0; if (Lr && L) L = Game.Global(Lr->Plugin, L); }
					GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L)
					{
						if ((S != TEXT("LCEC") && S != TEXT("ACEC")) || L < 4) return;
						uint32 Wr; FMemory::Memcpy(&Wr, P, 4); Wr = Game.Global(It.Value.Plugin, Wr);
						for (int32 o = 4; o + 4 <= L; o += 4)
						{
							int16 Gy, Gx; FMemory::Memcpy(&Gy, P + o, 2); FMemory::Memcpy(&Gx, P + o + 2, 2);
							TPair<uint32, int32>& C = Claims.FindOrAdd(CellKey(Wr, Gx, Gy), TPair<uint32, int32>(0, -1));
							if (Depth > C.Value) C = TPair<uint32, int32>(It.Key, Depth);
						}
					});
				}
				// ponytail: RCEC (cells removed again) not read: no vanilla case known
			}
			int32 Xy[2] = {}; bool bXy = false;
			GameFiles::ForSub(Cr->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XCLC") && L >= 8) { FMemory::Memcpy(Xy, P, 8); bXy = true; } });
			if (const TPair<uint32, int32>* C = bXy ? Claims.Find(CellKey(Tamriel, Xy[0], Xy[1])) : nullptr) Loc = Game.Records.Find(C->Key);
		}
		if (Musc(Ex.Music)) { Want = Ex.Music; Why = TEXT("cell XCMO"); }
		else if (Loc && Musc(Link(*Loc, TEXT("NAM1")))) { Want = Link(*Loc, TEXT("NAM1")); Why = TEXT("location ") + Loc->Edid; }
		if (!Want && Cr)
			GameFiles::ForSub(Cr->Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S != TEXT("XCLR")) return;
				for (int32 o = 0; o + 4 <= L && !Want; o += 4)
				{
					uint32 Id; FMemory::Memcpy(&Id, P + o, 4); FRegion Rg;
					const FRecordInfo* R = Game.Records.Find(Id);
					if (R && GameFiles::Region(*R, Rg))                                   // REGN raw FormIDs are file-relative (FRecordInfo::Raw)
						for (const FRegionData& D : Rg.Entries) if (const uint32 M = D.Music ? Game.Global(R->Plugin, D.Music) : 0; !Want && Musc(M)) { Want = M; Why = TEXT("region ") + R->Edid; }
				}
			});
		if (!Want && !PlayerIn) if (const FRecordInfo* W = Game.Records.Find(Tamriel)) if (Musc(Link(*W, TEXT("ZNAM")))) { Want = Link(*W, TEXT("ZNAM")); Why = TEXT("world ZNAM"); }
	}
	static uint32 KeptOn = 0, KeptFlags = 0; static int32 KeptTrack = -1; static TArray<FString> KeptList;   // the selection a fight cut in on (OpenSky music.md)
	if (Want != MusicOn && Want == Combat && MusicOn) { KeptOn = MusicOn; KeptList = MusicList; KeptTrack = MusicTrack; KeptFlags = MusicFlags; }
	else if (Want != MusicOn && MusicOn == Combat && Want == KeptOn && KeptOn && Knob(TEXT("DK_MUSIC_RESUME"), 1) != 0)   // the fight ended: the same selection, same order, the interrupted track again
	{
		MusicOn = Want; MusicList = KeptList; MusicFlags = KeptFlags; MusicTrack = -1; KeptOn = 0;
		if (KeptTrack > 0 && KeptTrack < MusicList.Num()) { TArray<FString> Rot(MusicList.GetData() + KeptTrack, MusicList.Num() - KeptTrack); Rot.Append(MusicList.GetData(), KeptTrack); MusicList = Rot; }   // ponytail: the track restarts (no seek)
		if (MusicOld.IsValid()) MusicOld->DestroyComponent();
		MusicOld = MusicNow; MusicNow = nullptr; if (MusicOld.IsValid()) MusicOld->FadeOut(MusicFadeS, 0.f);
		UE_LOG(LogDovahWorld, Display, TEXT("music: back to %s after the fight (%d tracks)"), *Game.Records.FindRef(Want).Edid, MusicList.Num());
	}
	if (Want != MusicOn)
	{
		if (Want != Combat) KeptOn = 0;                                          // a new place: the cut-in selection is dropped
		MusicOn = Want; MusicList.Reset(); MusicTrack = -1; MusicFlags = 0; MusicFadeS = 2;
		const FRecordInfo* R = Musc(Want);
		TArray<uint32> Tracks;
		if (R) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			if (S == TEXT("FNAM") && L == 4) FMemory::Memcpy(&MusicFlags, P, 4);
			else if (S == TEXT("WNAM") && L == 4) FMemory::Memcpy(&MusicFadeS, P, 4);
			else if (S == TEXT("TNAM")) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 Id; FMemory::Memcpy(&Id, P + o, 4); Tracks.Add(Game.Global(R->Plugin, Id)); }
		});
		auto Norm = [](FString N)                                                // OpenSky music.md path rules
		{
			N = N.ToLower().Replace(TEXT("/"), TEXT("\\")); N.RemoveFromStart(TEXT("\\"));
			if (N.Contains(TEXT(":"))) return FString();
			if (N.StartsWith(TEXT("data\\music\\"))) N.RemoveFromStart(TEXT("data\\")); else if (!N.StartsWith(TEXT("music\\"))) N = TEXT("music\\") + N;
			return N;
		};
		TFunction<void(uint32, int32)> Add = [&](uint32 Id, int32 Depth)
		{
			const FRecordInfo* T = Id && Depth < 4 ? Game.Records.Find(Id) : nullptr;
			if (!T || T->Sig != TEXT("MUST")) return;                            // a null entry (palette layer break) or a broken link: skipped
			FString File; TArray<uint32> Kids;
			GameFiles::ForSub(T->Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("ANAM") && L > 1) { const FString F(L, reinterpret_cast<const ANSICHAR*>(P)); File = Norm(FString(*F)); }   // zstring: FString(*F) stops at its 0
				else if (S == TEXT("SNAM")) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 K; FMemory::Memcpy(&K, P + o, 4); Kids.Add(Game.Global(T->Plugin, K)); }
			});
			if (!File.IsEmpty()) MusicList.Add(File);
			for (uint32 K : Kids) Add(K, Depth + 1);
		};
		for (uint32 T : Tracks) Add(T, 0);
		if (!(MusicFlags & 8)) for (int32 i = MusicList.Num() - 1; i > 0; --i) MusicList.Swap(i, FMath::RandRange(0, i));   // shuffled (OpenSky: a fixed seed; ours: random)
		if (MusicFlags & 2) MusicFadeS = 0;
		if (MusicOld.IsValid()) MusicOld->DestroyComponent();                  // a fade still running: cut
		MusicOld = MusicNow; MusicNow = nullptr;
		if (MusicOld.IsValid()) MusicOld->FadeOut(MusicFadeS, 0.f);
		const FString State = bFight && Want == Combat ? TEXT("combat") : PlayerIn ? TEXT("interior") : R && R->Edid.StartsWith(TEXT("MUSTown"), ESearchCase::IgnoreCase) ? TEXT("town") : TEXT("explore");
		UE_LOG(LogDovahWorld, Display, TEXT("music: %s (%s, state %s): %d tracks, flags %02X, fade %.1f s"), R ? *R->Edid : TEXT("silence"), *Why, *State, MusicList.Num(), MusicFlags, MusicFadeS);
	}
	const bool bEnded = MusicTrack >= 0 && (!MusicNow.IsValid() || !MusicNow->IsPlaying() || Now >= MusicEnd);
	if (Moment && MusicOn == Moment && (bEnded || (MusicTrack < 0 && MusicList.IsEmpty()))) { Moment = 0; MusicClock = 0; return; }   // one track, then the place music is picked again
	if (MusicList.IsEmpty() || (MusicTrack >= 0 && !bEnded)) return;
	if (MusicNow.IsValid()) MusicNow->DestroyComponent();
	if (bEnded && (MusicFlags & 1)) { MusicList.Reset(); return; }             // Plays One Selection: then silence (still selected: not picked again)
	const int32 N = MusicList.Num();
	FString Fail;
	for (int32 k = 0, i = MusicTrack < 0 ? 0 : (MusicFlags & 4) ? (MusicTrack + 1) % N : MusicTrack; k < N; ++k, i = (i + 1) % N)
	{
		FString File = MusicList[i]; int32 Dot;
		if (!InArchive.Contains(File) && File.FindLastChar(TEXT('.'), Dot) && !File.EndsWith(TEXT(".xwm"))) File = File.Left(Dot) + TEXT(".xwm");
		TSharedPtr<FSoundWav>& W = Wavs.FindOrAdd(File);
		if (!W) { W = MakeShared<FSoundWav>(); TArray<uint8> B; const int32* A = InArchive.Find(File); if (!A || !Archives[*A].Read(File, B) || !ReadWav(B, *W)) W->Rate = 0; }
		if (!W->Rate) { Fail = File + TEXT(": missing, or not a 16-bit wav / xWMA"); continue; }
		USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
		Wave->SetSampleRate(W->Rate); Wave->NumChannels = W->Channels;
		Wave->Duration = W->Pcm.Num() / (2.f * W->Channels * W->Rate);
		Wave->QueueAudio(W->Pcm.GetData(), W->Pcm.Num());
		if (File.EndsWith(TEXT(".xwm"))) Wavs.Remove(File);                     // ponytail: a track is ~30 MB as PCM: not kept (decoded again on the game thread next time, ~0.1-0.3 s; async if it hitches)
		UAudioComponent* Ac = NewObject<UAudioComponent>(this);
		Ac->bAutoActivate = false; Ac->bAutoDestroy = false; Ac->bAllowSpatialization = false;   // music has no place (OpenSky music.md)
		Ac->SetSound(Wave);
		Ac->SetVolumeMultiplier(CategoryLevel(Game.Sounds, MenuVolume, Cat) * MasterVolume * Knob(TEXT("DK_VOLUME"), 1.f) * Knob(TEXT("DK_MUSIC"), 1.f));
		Ac->SetupAttachment(GetRootComponent()); Ac->RegisterComponent();
		Ac->FadeIn(MusicTrack < 0 ? MusicFadeS : 0.f);                         // a new selection fades in; the next track of the same one starts at once
		MusicNow = Ac; MusicTrack = i; MusicEnd = Now + Wave->Duration;
		UE_LOG(LogDovahWorld, Display, TEXT("music: plays %s (%.0f s)"), *File, Wave->Duration);
		return;
	}
	UE_LOG(LogDovahWorld, Display, TEXT("music: no track of %d plays (last: %s): silence"), N, *Fail);
	MusicList.Reset();
}

// A spoken line's voice (OpenSky audio-decoding.md "Dialogue speech"): the .fuz's xWMA plays at the speaker's head where it starts
// (it does not follow a walking speaker); a new line for the same actor cuts the old one. Knob DK_VOICE: volume x (0 = off).
// ponytail: no Voice SNCT level (FSound keeps no editor ID to find it), our distance fall-off 0..DK_VOICE_FAR (3000 u, unchecked).
void ADovahWorld::PlayVoice(uint32 Ref, const FVector& At, const TArray<uint8>& Fuz)
{
	if (Knob(TEXT("DK_AUDIO"), 1) == 0) return;   // subtitles, lip animation and scene duration remain driven by the source dialogue
	static TMap<uint32, TWeakObjectPtr<UAudioComponent>> Talking;
	if (TWeakObjectPtr<UAudioComponent>* Old = Talking.Find(Ref)) { if (Old->IsValid()) (*Old)->DestroyComponent(); Talking.Remove(Ref); }
	const float Vol = Knob(TEXT("DK_VOICE"), 1.f);
	FSoundWav W;
	if (Vol <= 0 || !ReadWav(Fuz, W)) return;
	USoundWaveProcedural* Wave = NewObject<USoundWaveProcedural>(this);
	Wave->SetSampleRate(W.Rate); Wave->NumChannels = W.Channels;
	Wave->Duration = W.Pcm.Num() / (2.f * W.Channels * W.Rate);
	Wave->QueueAudio(W.Pcm.GetData(), W.Pcm.Num());
	UAudioComponent* Ac = NewObject<UAudioComponent>(this);
	Ac->bAutoActivate = false; Ac->bAutoDestroy = true;
	Ac->SetSound(Wave);
	Ac->SetVolumeMultiplier(Vol * MasterVolume * Knob(TEXT("DK_VOLUME"), 1.f));
	Ac->bOverrideAttenuation = true;
	Ac->AttenuationOverrides.bSpatialize = Ac->AttenuationOverrides.bAttenuate = true;
	Ac->AttenuationOverrides.AttenuationShapeExtents = FVector(200 * GameXform::CM, 0, 0);
	Ac->AttenuationOverrides.FalloffDistance = Knob(TEXT("DK_VOICE_FAR"), 3000.f) * GameXform::CM;
	Ac->SetupAttachment(GetRootComponent()); Ac->SetAbsolute(true, true, true); Ac->SetWorldLocation(At);
	Ac->RegisterComponent(); Ac->Play();
	Talking.Add(Ref, Ac);
}

// ---- Explosions, impact data, hazards (OpenSky formats/explosions.md "Runtime", engine/impulses.md "Explosions", engine/traps.md "Hazards") ----
// EXPL DATA (xEdit wbDefinitionsTES5.pas; unproven, no DumpRefs print): light 0, sound 1 4, sound 2 8, impact set 12, placed object 16, spawn
// projectile 20, force 24, damage 28, radius 32, IS radius 36, vertical offset 40, flags 44 (0x4 knock down always, 0x8 by formula).
// HAZD DATA (same, unproven): limit 0, radius 4, lifetime 8, IS radius 12, target interval 16, flags 20 (0x1 player only), spell 24, light 28,
// impact set 32, sound 36. EXPL / HAZD are not actor records: their FormIDs are file-relative (Game.Global).
struct ADovahWorld::FHazard
{
	uint32 Id = 0, Flags = 0, Spell = 0; FVector At = FVector::ZeroVector; float Left = 0, Radius = 0, Every = 0.1f; bool bPlaced = false; FString Model;
	TArray<TSharedPtr<FFx>> Fx; TWeakObjectPtr<UAudioComponent> Snd; TWeakObjectPtr<UPointLightComponent> Lit; TMap<uint32, float> Next;   // Next: actor -> world time of its next hit
};
struct FBlastLight { TWeakObjectPtr<UPointLightComponent> L; float Left = 0, Base = 0; };
static TArray<FBlastLight> GBlastLights;                                          // explosion lights: 2 s, fading out linearly (OpenSky's pick)
static uint32 FxU32(const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; }
static float FxF32(const uint8* P) { float V; FMemory::Memcpy(&V, P, 4); return V; }
static FString FxMesh(const FString& M) { return M.IsEmpty() ? M : TEXT("meshes\\") + M.ToLower().Replace(TEXT("/"), TEXT("\\")); }

// A LIGH as a point light at a spot, lit like the cell lights (DovahWorldBuild): colour x fade x (1 - (d / radius)^2). No shadows (ours).
UPointLightComponent* ADovahWorld::FxLight(uint32 Ligh, const FVector& At)
{
	FLight Li; const FRecordInfo* R = Game.Records.Find(Ligh);
	if (!R || R->Sig != TEXT("LIGH") || !GameFiles::Light(*R, Li)) return nullptr;
	UPointLightComponent* P = NewObject<UPointLightComponent>(this);
	P->SetMobility(EComponentMobility::Movable); P->bUseInverseSquaredFalloff = false; P->SetLightFalloffExponent(1.f);
	LampLook(P, Li.Fade, Lin(Li.Color), Li.Radius * GameXform::CM); P->SetCastShadows(false);
	P->SetupAttachment(GetRootComponent()); P->SetAbsolute(true, true, true); P->SetWorldLocation(At); P->RegisterComponent();
	return P;
}

// An impact data set (IPDS) at a spot: the IPCT for the struck material (MATT, else its parents; 0 = the ground's LTEX material), else the
// set's most used IPCT (as melee hits: DovahPlayer); its sound 1 and its model's particles for 1 s. Returns the IPCT. Knob DK_IMPACT_FX=0: off.
// ponytail: no decal (IPCT DODT / DNAM TXST not read), sound 2, the IPCT DATA effect duration and orientation not read.
uint32 ADovahWorld::ImpactFx(uint32 Ipds, uint32 Mat, const FVector& At)
{
	const FRecordInfo* R = Game.Records.Find(Ipds);
	if (!R || Knob(TEXT("DK_IMPACT_FX"), 1) == 0) return 0;
	FActorRec Ip; GameFiles::ActorRec(*R, Ip);
	if (!Mat) if (const FRecordInfo* Lt = Game.Records.Find(GroundTexAt(At))) Mat = GameFiles::GroundMaterial(*Lt);
	uint32 Impact = 0;
	for (uint32 M = Mat, n = 0; M && !Impact && n < 8; ++n)
	{
		for (const TPair<uint32, uint32>& P : Ip.Impacts) if (P.Key == M) Impact = P.Value;
		FActorRec Mr; if (const FRecordInfo* Rm = Game.Records.Find(M)) GameFiles::ActorRec(*Rm, Mr); M = Mr.Parent;
	}
	if (!Impact) { TMap<uint32, int32> Uses; for (const TPair<uint32, uint32>& P : Ip.Impacts) if (++Uses.FindOrAdd(P.Value) > Uses.FindRef(Impact)) Impact = P.Value; }
	const FRecordInfo* Ir = Game.Records.Find(Impact); if (!Ir) return 0;
	FActorRec Ic; GameFiles::ActorRec(*Ir, Ic);
	bool bLoop = false;
	if (Ic.Sound1) if (UAudioComponent* Ac = MakeSound(Ic.Sound1, At, bLoop)) { Ac->bAutoDestroy = true; Ac->Play(); }
	if (const FString M = FxMesh(Ir->Model); !M.IsEmpty() && Sprays.Num() < 64)
	{
		if (!FxOf.Contains(M)) StartModel(M);                                     // first time: loads it (nothing shows until it is in)
		FSpray Sp; Sp.Fx = MakeFx(M, FTransform(At)); Sp.Vel = FVector::ZeroVector; Sp.Left = 1.f; if (Sp.Fx.Num()) Sprays.Add(MoveTemp(Sp));
	}
	return Impact;
}

// An EXPL goes off at At (Struck: the body the projectile hit, fExplosionSourceRefMult). In order (OpenSky explosions.md): actors whose capsule
// axis is within the radius take damage x (1 - (d / R)^2), no line of sight; 0x4 knocks them down, 0x8 by the hit formula (HitKnock), only
// where that share is over fExplosionForceKnockdownMinimum; loose bodies all take the same push (impulses.md): force x fGameplayImpulseScale
// x fGameplayImpulseMult<kind> (ours: a ragdoll = Biped + fExplosionForceClutterUpBias up, everything else Clutter: the body's Havok layer is not
// kept on the UE body), x mass / 5 under fGameplayImpulseMinMass, x fExplosionSourceRefMult for Struck, cap fExplosionMaxImpulse, random spin x
// fExplosionForceMultAngular; sounds 1 + 2; the model's particles 2 s; the light 2 s fading; the placed object (HAZD: a hazard; EXPL: goes off
// too, 2 deep at most; others skipped); the impact data set on the ground. Knob DK_EXPLODE=0: off.
// ponytail: no MNAM image-space flash, spawn projectile, vertical offset, water splash (Update.esm's splash model is FXEmptyObject.nif: none shows),
// explosion enchantment; the player takes the damage x armour, no OnHit. Knockdown speed = force x share (Havok m/s; unproven: no source gives it).
void ADovahWorld::Explode(uint32 Expl, const FVector& At, UPrimitiveComponent* Struck, int32 Depth)
{
	const FRecordInfo* R = Game.Records.Find(Expl);
	if (!R || R->Sig != TEXT("EXPL") || Depth > 2 || Knob(TEXT("DK_EXPLODE"), 1) == 0) return;
	uint32 Light = 0, Snd1 = 0, Snd2 = 0, Ipds = 0, Spawned = 0, Flags = 0; float Force = 0, Damage = 0, Radius = 0;
	auto Id = [&](const uint8* P) { const uint32 V = FxU32(P); return V ? Game.Global(R->Plugin, V) : 0u; };
	GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S != TEXT("DATA") || L < 36) return;
		Light = Id(P); Snd1 = Id(P + 4); Snd2 = Id(P + 8); Ipds = Id(P + 12); Spawned = Id(P + 16);
		Force = FxF32(P + 24); Damage = FxF32(P + 28); Radius = FxF32(P + 32); if (L >= 48) Flags = FxU32(P + 44);
	});
	const float CM = GameXform::CM, Rad = Radius * CM, KnockMin = Gf(TEXT("fExplosionForceKnockdownMinimum"), 0.15f);
	auto Share = [&](const UCapsuleComponent* Cap)
	{
		const float Rr = Cap->GetScaledCapsuleRadius(); const FVector C = Cap->GetComponentLocation(), Up(0, 0, Cap->GetScaledCapsuleHalfHeight() - Rr);
		const float D = FVector::Dist(At, FMath::ClosestPointOnSegment(At, C - Up, C + Up));
		return Rad > 0 && D <= Rad ? 1 - FMath::Square(D / Rad) : -1.f;
	};
	int32 Hurt = 0, Pushed = 0;
	if (ACharacter* Ch = UGameplayStatics::GetPlayerCharacter(this, 0)) if (const float Sh = Share(Ch->GetCapsuleComponent()); Sh >= 0)
	{ Av[0] = FMath::Max(0.f, Av[0] - Damage * Sh * ArmorCut(PlayerDraw.Armor)); ++Hurt; }
	for (const TSharedPtr<FPoser>& P : Posers)
	{
		if (P->bPlayer || P->bDead || !P->Body) continue;
		const float Sh = Share(P->Body); if (Sh < 0) continue;
		const float Dmg = Damage * Sh; ++Hurt;
		if (Dmg > 0) { HitActor(*P, Dmg, TEXT("explosion")); if (P->Health <= 0) { Die(*P); if (P->bDead) P->Mind.Reset(); continue; } }
		if (Sh > KnockMin) { if (Flags & 0x4) Knockdown(*P, At, Force * Sh); else if (Flags & 0x8) HitKnock(*P, Dmg, At); }
	}
	TArray<FOverlapResult> Ov; FCollisionQueryParams Q;
	if (Rad > 0 && Force > 0 && GetWorld()->OverlapMultiByObjectType(Ov, At, FQuat::Identity, FCollisionObjectQueryParams(ECC_PhysicsBody), FCollisionShape::MakeSphere(Rad), Q))
	{
		TSet<UPrimitiveComponent*> Done;
		for (const FOverlapResult& O : Ov)
		{
			UPrimitiveComponent* C = O.GetComponent();
			if (!C || !C->IsSimulatingPhysics() || Done.Contains(C)) continue;
			Done.Add(C);
			const bool bBiped = C->IsA<USkeletalMeshComponent>();
			float I = Force * Gf(TEXT("fGameplayImpulseScale"), 150) * (bBiped ? Gf(TEXT("fGameplayImpulseMultBiped"), 0.04f) : Gf(TEXT("fGameplayImpulseMultClutter"), 1));
			const float Mass = C->GetMass(), MinMass = Gf(TEXT("fGameplayImpulseMinMass"), 5);
			if (Mass < MinMass) I *= Mass / 5;
			if (C == Struck) I *= Gf(TEXT("fExplosionSourceRefMult"), 3);
			I = FMath::Min(I, Gf(TEXT("fExplosionMaxImpulse"), 8000));
			FVector Dir = (C->GetComponentLocation() - At).GetSafeNormal() * Gf(TEXT("fExplosionForceMultLinear"), 1);
			if (bBiped) Dir.Z += Gf(TEXT("fExplosionForceClutterUpBias"), 0.5f);
			C->AddImpulse(Dir * I * CM);                                         // kg x game units / s -> kg x cm / s (ponytail: a ragdoll's push goes on its root body)
			const float Spin = I * Gf(TEXT("fExplosionForceMultAngular"), 1) * Knob(TEXT("DK_EXPLODE_SPIN"), 1);
			C->AddAngularImpulseInRadians(FVector(FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f), FMath::FRandRange(-1.f, 1.f)) * Spin * CM * CM);   // unproven units (kg x unit^2 / s)
			++Pushed;
		}
	}
	bool bLoop = false;
	for (uint32 S : {Snd1, Snd2}) if (S) if (UAudioComponent* Ac = MakeSound(S, At, bLoop)) { Ac->bAutoDestroy = true; Ac->Play(); }
	if (const FString M = FxMesh(R->Model); !M.IsEmpty())
	{
		if (!FxOf.Contains(M)) StartModel(M);
		FSpray Sp; Sp.Fx = MakeFx(M, FTransform(At)); Sp.Vel = FVector::ZeroVector; Sp.Left = 2.f; if (Sp.Fx.Num()) Sprays.Add(MoveTemp(Sp));
	}
	if (UPointLightComponent* L = FxLight(Light, At)) GBlastLights.Add({L, 2.f, L->Intensity});
	if (const FRecordInfo* Pr = Game.Records.Find(Spawned))
	{
		if (Pr->Sig == TEXT("HAZD")) SpawnHazard(Spawned, At, false);
		else if (Pr->Sig == TEXT("EXPL")) Explode(Spawned, At, nullptr, Depth + 1);
	}
	ImpactFx(Ipds, 0, At);
	static int32 Told = 0;
	if (Told++ < 12) UE_LOG(LogDovahWorld, Display, TEXT("explosion %s at %s: radius %.0f, damage %.0f, force %.1f, flags %X: %d actors, %d bodies"), *R->Edid, *(At / CM).ToCompactString(), Radius, Damage, Force, Flags, Hurt, Pushed);
}

// A hazard (HAZD) at a spot: placed (a PHZD: lasts while near) or spawned (EXPL placed object, Spawn Hazard spells: lives its lifetime, at most
// Limit copies, the oldest goes first). An actor whose capsule is within the radius is hit on entering, then once per target interval (at least
// 0.1 s) while inside, by the HAZD spell through the spell path (SpellLands; the player as a self cast); 0x1: the player only. Model particles,
// light and looping sound while it lasts; its impact data set when it appears. Stops while the game is paused. Knob DK_HAZARDS=0: off.
// ponytail: no image-space, Drop to Ground / Align to Impact / inherit-from-spell flags; a placed one ends past 4 cells from the player (not on unload).
void ADovahWorld::SpawnHazard(uint32 Hazd, const FVector& At, bool bPlaced)
{
	const FRecordInfo* R = Game.Records.Find(Hazd);
	if (!R || R->Sig != TEXT("HAZD") || Knob(TEXT("DK_HAZARDS"), 1) == 0) return;
	if (bPlaced) for (const TSharedPtr<FHazard>& O : Hazards) if (O->bPlaced && O->Id == Hazd && FVector::Dist(O->At, At) < 1) return;   // a cell built again
	TSharedPtr<FHazard> H = MakeShared<FHazard>(); H->Id = Hazd; H->At = At; H->bPlaced = bPlaced; H->Model = FxMesh(R->Model);
	uint32 HzLimit = 0, Light = 0, Ipds = 0, Sound = 0;
	auto Id = [&](const uint8* P) { const uint32 V = FxU32(P); return V ? Game.Global(R->Plugin, V) : 0u; };
	GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S != TEXT("DATA") || L < 40) return;
		HzLimit = FxU32(P); H->Radius = FxF32(P + 4); H->Left = FxF32(P + 8); H->Every = FMath::Max(0.1f, FxF32(P + 16)); H->Flags = FxU32(P + 20);
		H->Spell = Id(P + 24); Light = Id(P + 28); Ipds = Id(P + 32); Sound = Id(P + 36);
	});
	if (!bPlaced && HzLimit)
	{
		int32 Same = 0; for (const TSharedPtr<FHazard>& O : Hazards) Same += !O->bPlaced && O->Id == Hazd;
		for (int32 i = 0; i < Hazards.Num() && Same >= int32(HzLimit); ) if (!Hazards[i]->bPlaced && Hazards[i]->Id == Hazd) { EndHazard(*Hazards[i]); Hazards.RemoveAt(i); --Same; } else ++i;
	}
	if (!H->Model.IsEmpty()) { if (!FxOf.Contains(H->Model)) StartModel(H->Model); H->Fx = MakeFx(H->Model, FTransform(At)); }
	H->Lit = FxLight(Light, At);
	bool bLoop = true;
	if (Sound) if (UAudioComponent* Ac = MakeSound(Sound, At, bLoop)) { Ac->bAutoDestroy = true; Ac->Play(); H->Snd = Ac; }
	ImpactFx(Ipds, 0, At);
	UE_LOG(LogDovahWorld, Display, TEXT("hazard %s %s at %s: radius %.0f, every %.1f s, lifetime %.0f s, spell %s"), bPlaced ? TEXT("placed") : TEXT("spawned"), *R->Edid, *(At / GameXform::CM).ToCompactString(), H->Radius, H->Every, H->Left, *Game.Records.FindRef(H->Spell).Edid);
	Hazards.Add(H);
}

void ADovahWorld::EndHazard(FHazard& H)
{
	for (const TSharedPtr<FFx>& F : H.Fx) { Fx.Remove(F); if (F->Draw) F->Draw->DestroyComponent(); }
	H.Fx.Reset();
	if (H.Snd.IsValid()) H.Snd->Stop();
	if (H.Lit.IsValid()) H.Lit->DestroyComponent();
}

void ADovahWorld::TickHazards(float Dt)
{
	if (UGameplayStatics::IsGamePaused(this)) return;
	for (int32 i = GBlastLights.Num() - 1; i >= 0; --i)
	{
		FBlastLight& L = GBlastLights[i]; L.Left -= Dt;
		if (!L.L.IsValid() || L.Left <= 0) { if (L.L.IsValid()) L.L->DestroyComponent(); GBlastLights.RemoveAt(i); }
		else L.L->SetIntensity(L.Base * L.Left / 2.f);
	}
	if (Hazards.IsEmpty()) return;
	const float Now = GetWorld()->GetTimeSeconds(), CM = GameXform::CM;
	ACharacter* Ch = UGameplayStatics::GetPlayerCharacter(this, 0);
	for (int32 i = Hazards.Num() - 1; i >= 0; --i)
	{
		FHazard& H = *Hazards[i];
		const bool bFar = H.bPlaced && Ch && FVector::Dist(Ch->GetActorLocation(), H.At) > 4 * 4096 * CM;
		if ((!H.bPlaced && (H.Left -= Dt) <= 0) || bFar) { EndHazard(H); Hazards.RemoveAt(i); continue; }
		if (H.Fx.IsEmpty() && !H.Model.IsEmpty() && FxOf.Contains(H.Model)) H.Fx = MakeFx(H.Model, FTransform(H.At));   // the model came in after it appeared
		if (!H.Spell || H.Radius <= 0) continue;
		auto Touch = [&](uint32 Key, const UCapsuleComponent* Cap, FPoser* P)
		{
			const float Rr = Cap->GetScaledCapsuleRadius(); const FVector C = Cap->GetComponentLocation(), Up(0, 0, Cap->GetScaledCapsuleHalfHeight() - Rr);
			if (FVector::Dist(H.At, FMath::ClosestPointOnSegment(H.At, C - Up, C + Up)) - Rr > H.Radius * CM) { H.Next.Remove(Key); return; }
			if (const float* T = H.Next.Find(Key); T && Now < *T) return;
			H.Next.Add(Key, Now + H.Every);
			FHand Hd; if (LoadHand(Hd, H.Spell)) SpellLands(Hd, 1, P, P == nullptr, H.At);
		};
		if (Ch) Touch(PlayerRef, Ch->GetCapsuleComponent(), nullptr);
		if (!(H.Flags & 0x1)) for (const TSharedPtr<FPoser>& P : Posers) if (!P->bPlayer && !P->bDead && P->Body) Touch(P->Ref, P->Body, P.Get());
	}
}
