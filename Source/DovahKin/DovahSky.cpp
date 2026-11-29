// DovahSky.cpp: light, sky, weather, interiors look, doorways and the views through them (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"

void GrassWind(const FLinearColor& W);                    // DovahWorldBuild.cpp: the grass looks' sway (UE cm, xy)
static float OutCubeNow = 6;                             // the blend now (TickSky), for SpaceLook

float ADovahWorld::WaterAt(const FVector& Ue) const { float Top; WaterFlow(Ue, Top); return Top; }

// Water boxes + currents (OpenSky water-physics.md). Boxes: the open-world cell's water (its WATR NAM0 linear current, world axes),
// the interior's own plane (WantInteriors), and placed water: an ACTI with a WNAM water type (unproven sub name, OpenSky's), its
// model's box centred on the ref, water only under the ref's z, current from the ref's XWCU list (kinds 0 / 1 / 3), else the WATR's
// NAM0 (every vanilla river's XWCU is that one kind-0 vector). The highest surface over the point wins; Top = that surface (UE cm,
// FLT_MAX = no water); the answer = that box's current, UE cm/s. A current is stored in Havok units / s: x 69.9912 game units.
static TMap<uint32, uint32> WaterOfBase;                                         // ACTI -> its WNAM WATR (0 = not water)
static uint32 WaterWon = 0;                                                      // the WATR of the box the last WaterFlow answered from (ponytail: one game thread)
FVector ADovahWorld::WaterFlow(const FVector& Ue, float& Top) const
{
	const float CM = GameXform::CM, HkU = 69.9912f;
	WaterWon = 0;
	auto Nam0 = [&](uint32 Watr) { FWater Wa; const FRecordInfo* Wr = Game.Records.Find(Watr); if (!Wr || !GameFiles::Water(*Wr, Wa)) return FVector::ZeroVector;
		return FVector(Wa.LinVel[0], -Wa.LinVel[1], Wa.LinVel[2]) * HkU * CM; };   // game y = UE -y
	Top = FLT_MAX; FVector Flow = FVector::ZeroVector;
	const FIntPoint Key(FMath::FloorToInt(Ue.X / CM / CellUnits), FMath::FloorToInt(-Ue.Y / CM / CellUnits));
	TArray<const FCell*> In;
	if (const FCell* C = Cells.FindByPredicate([&Key](const FCell& K) { return K.Key == Key && !K.Interior; })) In.Add(C);
	if (const FInterior* Ii = PlayerIn ? Interiors.Find(PlayerIn) : nullptr; Ii && Ii->Cell != INDEX_NONE) In.Add(&Cells[Ii->Cell]);
	for (const FCell* C : In)
	{
		if (C->Water < FLT_MAX && (Top == FLT_MAX || C->Water * CM > Top)) { Top = C->Water * CM; Flow = Nam0(C->WaterType); WaterWon = C->WaterType; }   // an interior's Water is stored shifted (WantInteriors)
		static const bool bPlacedWater = Knob(TEXT("DK_PLACED_WATER"), 1) != 0;     // 0 = placed water boxes off (old: the cell's water only)
		if (!C->bDone || !bPlacedWater) continue;
		for (int32 i : C->Refs)
		{
			const FRef& R = Placed[i];
			uint32* Wt = WaterOfBase.Find(R.Base);
			if (!Wt)
			{
				uint32 V = 0; const FRecordInfo* B = Game.Records.Find(R.Base);
				if (B && B->Sig == TEXT("ACTI")) GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("WNAM") && L >= 4) FMemory::Memcpy(&V, P, 4); });
				Wt = &WaterOfBase.Add(R.Base, V ? Game.Global(B->Plugin, V) : 0);   // the plugin's FormID -> load order
			}
			const UStaticMesh* SM = *Wt ? Meshes.FindRef(PlacedModel[i]).Get() : nullptr;
			if (!SM) continue;
			const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])};
			double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);
			const FTransform T(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]) + C->Shift);
			const FVector Ext = SM->GetBoundingBox().GetExtent() * R.Scale, Lo = T.InverseTransformPositionNoScale(Ue);
			const float Z = T.GetLocation().Z, Deep = 2 * FMath::Max3(Ext.X, Ext.Y, Ext.Z);   // ponytail: the drawn mesh's XY box, a cube deep (the game uses the root collision box)
			if (FMath::Abs(Lo.X) > Ext.X || FMath::Abs(Lo.Y) > Ext.Y || Ue.Z < Z - Deep || (Top != FLT_MAX && Z <= Top)) continue;
			Top = Z; WaterWon = *Wt;
			if (R.Wcu.Num() < 3) { Flow = Nam0(*Wt); continue; }
			FVector V = FVector::ZeroVector; const FVector G(Ue.X / CM / HkU, -Ue.Y / CM / HkU, Ue.Z / CM / HkU);   // the point in Havok units, world (unshifted: interiors' refs are stored unshifted)
			const FVector Gp = G - FVector(C->Shift.X, -C->Shift.Y, C->Shift.Z) / CM / HkU;
			for (int32 k = 0; k + 3 <= R.Wcu.Num();)
			{
				const FVector4f& A = R.Wcu[k]; const FVector4f& Bv = R.Wcu[k + 1]; const FVector4f& Cv = R.Wcu[k + 2];
				int32 Kind; FMemory::Memcpy(&Kind, &Cv.W, 4);                     // the third vector's last float holds the kind as an int32 (OpenSky)
				// A non-zero first-vector w (OpenSky water-physics.md): x = speed round the centre, y = speed away from it. Centre: the shape's (kinds 1 / 3),
				// the ref's own spot (kind 0, a guess); round = counter-clockwise seen from above in game axes (unproven). DK_WATER_SWIRL=0: x / y as plain axes.
				static const bool bSwirl = Knob(TEXT("DK_WATER_SWIRL"), 1) != 0;
				auto LinAt = [&](double Cx, double Cy)
				{
					if (A.W == 0 || !bSwirl) return FVector(A.X, A.Y, A.Z);
					const FVector2D Away = (FVector2D(Gp.X, Gp.Y) - FVector2D(Cx, Cy)).GetSafeNormal(), Round(-Away.Y, Away.X), H = Round * A.X + Away * A.Y;
					return FVector(H.X, H.Y, A.Z);
				};
				FVector Lin; float S = -1;
				if (Kind == 0) { V += LinAt(R.Pos[0] / HkU, R.Pos[1] / HkU); k += 3; continue; }
				if (Kind == 1) { Lin = LinAt(Cv.X, Cv.Y); S = Cv.Z > 0 ? (Cv.Z - FVector::Dist2D(Gp, FVector(Cv.X, Cv.Y, 0))) / Cv.Z : -1; k += 3; }   // a vertical cylinder
				else if (Kind == 3 && k + 4 <= R.Wcu.Num())                       // a half-space: on the side away from the normal, within the radius horizontally
				{
					const FVector4f& Nv = R.Wcu[k + 3]; const FVector Pt(Cv.X, Cv.Y, Cv.Z); Lin = LinAt(Cv.X, Cv.Y);
					S = Nv.W > 0 && FVector::DotProduct(Gp - Pt, FVector(Nv.X, Nv.Y, Nv.Z)) < 0 ? (Nv.W - FVector::Dist2D(Gp, Pt)) / Nv.W : -1; k += 4;
				}
				else break;                                                        // kind 2: not read (no vanilla data, length unknown)
				if (S > 0) V = FMath::Lerp(V, Lin, S * (1 - Bv.W) + Bv.W);         // a shaped current blends over what came before by its strength
			}
			Flow = FVector(V.X, -V.Y, V.Z) * HkU * CM;
		}
	}
	return Flow;
}

// Loose bodies float (OpenSky water-physics.md "Floating bodies"): a simulated dropped weapon near the player, in a water box. Knob
// DK_WATER_FLOAT=0 turns it off. ponytail: buoyancy = knob DK_WATER_BUOY (1): the body material's MATT BNAM is not mapped yet; ragdolls
// do not float (OpenSky: same).
void FloatBodies(ADovahWorld* W, const FVector& Player, float Dt)
{
	static const bool bOn = Knob(TEXT("DK_WATER_FLOAT"), 1) != 0; static const float Buoy = Knob(TEXT("DK_WATER_BUOY"), 1.f);
	if (!bOn || Dt <= 0) return;
	const float CM = GameXform::CM, Grav = -W->GetWorld()->GetGravityZ();
	for (const TSharedPtr<ADovahWorld::FPoser>& P : W->Posers)
	{
		UPrimitiveComponent* B = P ? P->Weapon : nullptr;
		if (!B || !B->IsSimulatingPhysics()) continue;
		const FBox Bx = B->Bounds.GetBox();
		if (FVector::Dist(Bx.GetCenter(), Player) > 3213 * CM) continue;
		float Top; const FVector Flow = W->WaterFlow(Bx.GetCenter(), Top);
		if (Top == FLT_MAX || Bx.Min.Z > Top + 48 * CM) continue;
		const float H = FMath::Max(Bx.Max.Z - Bx.Min.Z, 1.0), F = (Top - (Bx.Min.Z + 0.25f * H)) / (0.6f * H);
		if (F <= 0) continue;
		const float Bf = Buoy * (F < 0.5f ? 0 : F < 0.75f ? (F - 0.5f) * 4 : 1);
		B->AddForce(FVector(0, 0, (1 + Bf) * Grav * B->GetMass()));               // gravity cancelled, B x mass x g up
		FVector V = B->GetPhysicsLinearVelocity();
		V.Z *= FMath::Exp(-4 * Dt);
		if (V.Size2D() > 2 * 69.9912f * CM) { V.X *= FMath::Exp(-2 * Dt); V.Y *= FMath::Exp(-2 * Dt); }
		for (int32 a = 0; a < 3; ++a) if (Flow[a] != 0) V[a] += (Flow[a] - V[a]) * FMath::Min(Dt, 1.f);   // the current pulls each non-zero axis toward it
		B->SetPhysicsLinearVelocity(V);
		B->SetPhysicsAngularVelocityInRadians(B->GetPhysicsAngularVelocityInRadians() * FMath::Exp(-0.75f * Dt));
	}
}

// The push a current gives an actor this step (OpenSky water-physics.md "Actors in a current"): Feet = the bottom of its capsule,
// Vel = its own movement (UE cm/s), MaxSpeed = its swim (swimming) or run speed, SizeMult = fWaterKnockdownSize* of its race size.
// Pushed when it swims, falls faster than 700 units/s, or the current beats fWaterKnockdownVelocity x SizeMult; below that threshold
// the horizontal speed with the push may not pass MaxSpeed. bKnock = the current is over the knockdown speed (knock it down once as
// it enters). The player's caller is DovahPlayer (request).
FVector ADovahWorld::WaterPush(const FVector& Feet, const FVector& Vel, float MaxSpeed, bool bSwim, float SizeMult, bool& bKnock) const
{
	const float CM = GameXform::CM; bKnock = false;
	float Top; const FVector Flow = WaterFlow(Feet, Top);
	if (Top == FLT_MAX || Top <= Feet.Z || Flow.IsNearlyZero()) return FVector::ZeroVector;
	const float Knock = Gf(TEXT("fWaterKnockdownVelocity"), 5) * 69.9912f * CM * SizeMult;   // fWaterKnockdownVelocity is in Havok units / s like the current (OpenSky's reading)
	bKnock = Flow.Size() > Knock;
	if (!bSwim && !bKnock && Vel.Z > -700 * CM) return FVector::ZeroVector;
	if (bKnock) return Flow;
	FVector Out = Flow; const FVector2D Own(Vel.X, Vel.Y), Sum = Own + FVector2D(Flow.X, Flow.Y);
	if (Sum.Size() > MaxSpeed && Sum.Size() > Own.Size()) { const FVector2D Cut = Sum.GetSafeNormal() * FMath::Max(MaxSpeed, Own.Size()) - Own; Out.X = Cut.X; Out.Y = Cut.Y; }
	return Out;
}

uint32 ADovahWorld::GroundTexAt(const FVector& Ue) const
{
	const float X = Ue.X / GameXform::CM, Y = -Ue.Y / GameXform::CM;
	const FIntPoint Key(FMath::FloorToInt(X / CellUnits), FMath::FloorToInt(Y / CellUnits));
	const FCell* C = Cells.FindByPredicate([&Key](const FCell& K) { return K.Key == Key && !K.Interior && K.LandCell; });
	FLandCell L; const TArray<uint8>* D = C ? Game.Land.Find(C->LandCell) : nullptr;
	if (!D || !GameFiles::Land(*D, L)) return 0;
	const float Lx = X - Key.X * CellUnits, Ly = Y - Key.Y * CellUnits;                // the same weights as the grass (PlaceGrass)
	const int32 Q = (Lx >= 2048) + 2 * (Ly >= 2048);
	const int32 Col = FMath::Clamp(FMath::RoundToInt((Lx - (Q % 2) * 2048) / 128), 0, 16), Row = FMath::Clamp(FMath::RoundToInt((Ly - (Q / 2) * 2048) / 128), 0, 16);
	TArray<TPair<uint32, float>, TInlineAllocator<9>> W; W.Emplace(L.Base[Q], 1.f);
	for (const FLandCell::FLayer& La : L.Layers)
	{
		const float A = La.Quad == Q ? La.Opacity[Row * 17 + Col] : 0.f;
		if (A <= 0) continue;
		for (TPair<uint32, float>& Wv : W) Wv.Value *= 1 - A;
		W.Emplace(La.Tex, A);
	}
	TPair<uint32, float> Best(0, -1.f); for (const TPair<uint32, float>& Wv : W) if (Wv.Value > Best.Value) Best = Wv;   // ponytail: the strongest texture (how the exe picks is not in the data)
	return Best.Key;
}

static UTextureCube* AmbientCube(const FCellLight& L)
{
	constexpr int32 N = 16;
	UTextureCube* T = UTextureCube::CreateTransient(N, N, PF_FloatRGBA);
	const bool bFlip = Knob(TEXT("DK_DALC_FLIP"), 1) != 0;
	FFloat16Color* P = (FFloat16Color*)T->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
	for (int32 f = 0; f < 6; ++f) for (int32 y = 0; y < N; ++y) for (int32 x = 0; x < N; ++x)
	{
		const float u = (x + 0.5f) / N * 2 - 1, v = (y + 0.5f) / N * 2 - 1;     // D3D cube faces, UE axes
		const FVector3f Dirs[6] = {{1, -v, -u}, {-1, -v, u}, {u, 1, v}, {u, -1, -v}, {u, -v, 1}, {-u, -v, -1}};
		const FVector3f D = Dirs[f].GetSafeNormal(), G(D.X, -D.Y, D.Z);          // game axes
		FLinearColor C = FLinearColor::Black;
		for (int32 a = 0; a < 3; ++a) C += Lin(L.Dalc[a * 2 + ((G[a] >= 0) == bFlip ? 1 : 0)]) * (G[a] * G[a]);
		*P++ = FFloat16Color(C * L.DalcScale);
	}
	T->GetPlatformData()->Mips[0].BulkData.Unlock();
	T->UpdateResource();
	return T;
}

// The look of one space for a view: outside = the open world's sky and height fog + the weather's ambient cube; an interior = its own cube,
// no sky light, sky or height fog (x DK_AMBIENT, matched by eye to the game's Sleeping Giant Inn).
void ADovahWorld::SpaceLook(uint32 Space, FEngineShowFlags& Flags, FPostProcessSettings& Pp)
{
	FInterior* In = Space ? Interiors.Find(Space) : nullptr;
	Flags.SetSkyLighting(!In); Flags.SetFog(!In); Flags.SetAtmosphere(!In);
	if (In && !In->Ambient) AmbientCubes.Add(In->Ambient = AmbientCube(In->Light));
	Pp.bOverride_AmbientCubemapIntensity = true;                 // outside: the weather's cube (TickSky), same unit
	Pp.AmbientCubemap = In ? In->Ambient : OutCube.Get();
	Pp.AmbientCubemapIntensity = In ? Knob(TEXT("DK_AMBIENT"), 8) : OutCubeNow;    // 8: measured with the fixed exposure below (DumpRefs -Compare inn_n / inn_e: ours/game green 0.85 / 1.21; 4: 0.5, 20: 2-3)
	Pp.bOverride_AutoExposureMethod = Pp.bOverride_AutoExposureBias = Pp.bOverride_AutoExposureApplyPhysicalCameraExposure = In != nullptr;   // inside: a fixed exposure (auto exposure lifted the dark inn to mid grey, 2-3x the game: compare inn_n / inn_e)
	Pp.AutoExposureMethod = AEM_Manual; Pp.AutoExposureApplyPhysicalCameraExposure = false;
	Pp.AutoExposureBias = Knob(TEXT("DK_IN_EXPOSURE"), 0);
}

// An interior's fog for the fog looks (M_RoomFog on screen colours: bScreen; M_Portal in HDR): colours, then near, far (cm), power, max (0 = no fog; x DK_FOG).
static void FogParams(UMaterialInstanceDynamic* M, const FCellLight* L, bool bScreen)
{
	auto C = [bScreen](const FColor& X) { return bScreen ? FLinearColor(X.R / 255.f, X.G / 255.f, X.B / 255.f) : Lin(X); };   // screen: the colour as stored
	M->SetVectorParameterValue(TEXT("FogNear"), L ? C(L->FogNear) : FLinearColor::Black);
	M->SetVectorParameterValue(TEXT("FogFar"), L ? C(L->FogFar) : FLinearColor::Black);
	M->SetVectorParameterValue(TEXT("Fog"), L ? FLinearColor(L->FogNearDist * GameXform::CM, L->FogFarDist * GameXform::CM, L->FogPower, FMath::Clamp(L->FogMax * Knob(TEXT("DK_FOG"), 1), 0.f, 1.f)) : FLinearColor(0, 1, 1, 0));
}

void ADovahWorld::LightFor(uint32 Id)
{
	APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);
	UCameraComponent* Cam = Pawn ? Pawn->FindComponentByClass<UCameraComponent>() : nullptr;
	if (!Cam || !GEngine || !GEngine->GameViewport) return;
	LitFor = Id;
	SpaceLook(Id, GEngine->GameViewport->EngineShowFlags, Cam->PostProcessSettings);
	if (!RoomFog) RoomFog = UMaterialInstanceDynamic::Create(LoadObject<UMaterialInterface>(nullptr, DovahLooks::RoomFogPath), this);
	const FInterior* In = Id ? Interiors.Find(Id) : nullptr;
	FogParams(RoomFog, In ? &In->Light : nullptr, true);
	Cam->PostProcessSettings.WeightedBlendables.Array.Reset();
	Cam->PostProcessSettings.WeightedBlendables.Array.Add(FWeightedBlendable(1, RoomFog));   // outside too: the weather's fog (TickSky)
	if (!In) { UE_LOG(LogDovahWorld, Display, TEXT("lighting: main view outside (sun, weather ambient cube, weather fog)")); return; }
	FImagespace Im; const FRecordInfo* Ir = Game.Records.Find(In->Imagespace);   // the room's imagespace (XCIM): saturation, tint amount + colour, bloom, as outside (TickSky)
	const bool bIm = Ir && GameFiles::Imagespace(*Ir, Im);
	BloomFrom(Cam->PostProcessSettings, bIm ? Im.Hdr : nullptr);                 // no XCIM: Unreal's default bloom (as before)
	if (bIm)
	{
		if (!Grade) Grade = UMaterialInstanceDynamic::Create(LoadObject<UMaterialInterface>(nullptr, DovahLooks::GradePath), this);
		Grade->SetVectorParameterValue(TEXT("Grade"), FLinearColor(Im.Cine[0], Im.TintAmount, Im.Cine[1], Im.Cine[2])); Grade->SetVectorParameterValue(TEXT("Tint"), FLinearColor(Im.Tint.R, Im.Tint.G, Im.Tint.B, Knob(TEXT("DK_CONTRAST_MID"), 0.23f)));
		Cam->PostProcessSettings.WeightedBlendables.Array.Add(FWeightedBlendable(1, Grade));
		UE_LOG(LogDovahWorld, Display, TEXT("lighting: %s imagespace %s: saturation %.2f, tint %.2f x %s, brightness %.2f, contrast %.2f"), *Game.Records.FindRef(Id).Edid, *Ir->Edid, Im.Cine[0], Im.TintAmount, *Im.Tint.ToString(), Im.Cine[1], Im.Cine[2]);
	}
	const FCellLight& L = In->Light;
	UE_LOG(LogDovahWorld, Display, TEXT("lighting: main view inside %s (XCLL, template %s, inherit %X): no sun/sky/height fog; ambient cube DALC x%.2f, fog %s..%s %.0f..%.0f power %.2f max %.2f"), *Game.Records.FindRef(Id).Edid,
		*Game.Records.FindRef(L.Template).Edid, L.Inherit, L.DalcScale, *L.FogNear.ToString(), *L.FogFar.ToString(), L.FogNearDist, L.FogFarDist, L.FogPower, L.FogMax);
}

// The interior's own directional light (XCLL), on lighting channel 1: one at a time, for the interior the player is in,
// else the one the first doorway view shows. Unchecked (matched by eye): strength = colour x Directional Fade x DK_SIDE_LUX
// (default 10, the sun's), turn = Rotation XY about up, tilt down = Rotation Z (degrees).
void ADovahWorld::SideLight(uint32 Id)
{
	SideLitFor = Id;
	if (!SideSun)
	{
		SideSun = NewObject<UDirectionalLightComponent>(this);
		SideSun->SetMobility(EComponentMobility::Movable);
		SideSun->SetLightingChannels(false, true, false);
		SideSun->SetupAttachment(GetRootComponent()); SideSun->SetAbsolute(true, true, true); SideSun->RegisterComponent();
	}
	const FInterior* In = Id ? Interiors.Find(Id) : nullptr;
	const float Fade = In ? In->Light.DirFade : 0;
	SideSun->SetVisibility(Fade > 0);
	if (!In) return;
	SideSun->SetLightColor(Lin(In->Light.Directional)); SideSun->SetIntensity(Fade * Knob(TEXT("DK_SIDE_LUX"), 10));
	SideSun->SetWorldRotation(FRotator(-float(In->Light.RotZ), -float(In->Light.RotXY), 0));
	UE_LOG(LogDovahWorld, Display, TEXT("lighting: side light for %s: colour %s fade %.2f rotation XY %d Z %d%s"), *Game.Records.FindRef(Id).Edid, *In->Light.Directional.ToString(), Fade, In->Light.RotXY, In->Light.RotZ, Fade > 0 ? TEXT("") : TEXT(" (off: fade 0)"));
}

// The sky and the weather: the world's climate (WRLD CNAM -> CLMT), its weather (WTHR), the game's own sky models drawn round
// the camera: meshes\sky\atmosphere.nif (dome), meshes\sky\clouds.nif (part k = cloud layer k: the names match SkyrimClear's
// layer textures, e.g. layer 15 Horizon01 = part 12_CDHorizon_1, layer 28 Fill = 15_CDFog) and the climate's star model.
// Unchecked (to check with the same-spot compare): the time blend (TimeWeights), sky brightness (DK_SKY_GLOW), cloud speed units.
void ADovahWorld::AddSky(const FString& Nif, int32 Kind)                    // Kind: -1 dome, -2 stars, -3 cloud layers, -10 aurora (effect shapes too)
{
	TArray<uint8> B; FNif N; FString E;
	const int32* A = InArchive.Find(Nif);
	if (!A || !Archives[*A].Read(Nif, B) || !N.Parse(B, E)) { UE_LOG(LogDovahWorld, Warning, TEXT("sky: %s not read (%s)"), *Nif, A ? *E : TEXT("not in any archive")); return; }
	UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, Kind == -1 ? DovahLooks::SkyPath : DovahLooks::SkyTexPath);
	float R = 0; for (const FNifShape& S : N.Shapes) for (const FVector3f& P : S.Pos) R = FMath::Max(R, FVector2f(P.X, P.Y).Size());
	for (int32 s = 0; s < N.Shapes.Num(); ++s)
	{
		const FNifShape& S = N.Shapes[s];
		if ((S.SkyType < 0 && Kind != -10) || S.Index.IsEmpty()) continue;
		const FString Tex = TexPath(Kind == -3 ? (s < 32 ? Wthr.Cloud[s] : FString()) : S.Textures.Num() ? S.Textures[0] : FString());
		if (Kind == -3 && (Tex.IsEmpty() || (Wthr.CloudOff >> s) & 1)) continue;   // a layer the weather leaves out (NAM1) or has no texture for
		FMeshDescription MD; FStaticMeshAttributes Attr(MD); Attr.Register(); Attr.GetVertexInstanceUVs().SetNumChannels(3);
		auto VPos = Attr.GetVertexPositions(); auto VUV = Attr.GetVertexInstanceUVs();
		const FPolygonGroupID G = MD.CreatePolygonGroup(); Attr.GetPolygonGroupMaterialSlotNames()[G] = TEXT("S0");
		TArray<FVertexInstanceID> Vi;
		for (int32 v = 0; v < S.Pos.Num(); ++v)
		{
			const FVertexID Id = MD.CreateVertex(); VPos[Id] = FVector3f(S.Pos[v].X, -S.Pos[v].Y, S.Pos[v].Z);   // game -> UE: y flipped
			const FVertexInstanceID I = MD.CreateVertexInstance(Id); Vi.Add(I);
			const FColor Cl = S.Color.IsValidIndex(v) ? S.Color[v] : FColor::White;
			VUV.Set(I, 0, S.UV.IsValidIndex(v) ? S.UV[v] : FVector2f::ZeroVector);
			VUV.Set(I, 1, Kind == -1 ? FVector2f(Cl.R / 255.f, Cl.G / 255.f) : FVector2f(Cl.A / 255.f, 0));   // dome: horizon, lower shares; parts: the point's alpha
			VUV.Set(I, 2, FVector2f(Cl.B / 255.f, 0));                                                       // dome: upper share
		}
		for (int32 t = 0; t + 2 < S.Index.Num(); t += 3) MD.CreateTriangle(G, {Vi[S.Index[t]], Vi[S.Index[t + 2]], Vi[S.Index[t + 1]]});   // mirrored: winding turned
		UStaticMesh* SM = NewObject<UStaticMesh>(this, NAME_None, RF_Transient);
		UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Parent, this);
		if (UTexture2D* T = Tex.IsEmpty() ? nullptr : TextureNow(Tex, false)) MI->SetTextureParameterValue(TEXT("BaseColor"), T);
		SM->GetStaticMaterials().Add(FStaticMaterial(MI, TEXT("S0"), TEXT("S0")));
		BuildMesh(SM, MD, false);
		UStaticMeshComponent* Mc = NewObject<UStaticMeshComponent>(this);
		Mc->SetStaticMesh(SM); Mc->SetMobility(EComponentMobility::Movable); Mc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mc->SetCastShadow(false); Mc->bAffectDistanceFieldLighting = false; Mc->bAffectDynamicIndirectLighting = false; Mc->SetVisibleInRayTracing(false);
		Mc->bNeverDistanceCull = true;
		const float Radius = Knob(TEXT("DK_SKY_RADIUS"), 1e8f) * (Kind == -1 ? 1.f : Kind == -2 ? 0.97f : Kind == -10 ? 0.96f : 0.99f);   // cm; clouds, stars, aurora just inside the dome
		Mc->SetWorldScale3D(FVector(Radius / FMath::Max(R, 1.f)));
		if (Kind == -1) { Mc->SetRenderCustomDepth(true); Mc->SetCustomDepthStencilValue(1); }   // the fog look skips stencil 1
		Mc->TranslucencySortPriority = Kind == -3 ? s : Kind == -2 ? -7 : Kind == -10 ? -6 : -1;   // under the clouds: stars, aurora, then the cards (StartSky: glare -5, sun -4, moon shadow -3, moon -2) (OpenSky celestial-sky.md)
		Mc->SetupAttachment(GetRootComponent()); Mc->SetAbsolute(true, true, true); Mc->RegisterComponent();
		SkyParts.Add(Mc); SkyLooks.Add(MI); SkyKind.Add(Kind == -3 ? s : Kind);
	}
}

void ADovahWorld::StartSky()
{
	bSkyTried = true;
	uint32 Clmt = 0;
	if (const FRecordInfo* W = Game.Records.Find(Tamriel)) GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("CNAM") && L >= 4) FMemory::Memcpy(&Clmt, P, 4); });
	const FRecordInfo* C = Clmt ? Game.Records.Find(Clmt) : nullptr;
	if (!C || !GameFiles::Climate(*C, Clim)) { UE_LOG(LogDovahWorld, Warning, TEXT("sky: world has no climate (CNAM): no weather")); return; }
	if (IConsoleVariable* Cv = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth"))) Cv->Set(3);   // custom depth with stencil (the fog look reads it)
	AddSky(TEXT("meshes\\sky\\atmosphere.nif"), -1);
	if (!Clim.Stars.IsEmpty()) AddSky(TEXT("meshes\\") + Clim.Stars.ToLower(), -2);
	// Sun, glare and moons (OpenSky celestial-sky.md): one card each round the camera, placed by TickSky. SkyKind -4 glare (CLMT GNAM),
	// -5 sun (FNAM), -6 / -8 moon shadow (sky\moonshadow.dds), -7 / -9 Masser / Secunda (texture per phase, set by TickSky). DK_SKY_BODIES=0: none.
	if (Knob(TEXT("DK_SKY_BODIES"), 1) != 0)
	{
		FMeshDescription MD; FStaticMeshAttributes Attr(MD); Attr.Register(); Attr.GetVertexInstanceUVs().SetNumChannels(3);
		auto VPos = Attr.GetVertexPositions(); auto VUV = Attr.GetVertexInstanceUVs();
		const FPolygonGroupID G = MD.CreatePolygonGroup(); Attr.GetPolygonGroupMaterialSlotNames()[G] = TEXT("S0");
		for (int32 Side = 0; Side < 2; ++Side)                                       // a 1 x 1 square at z = 1, both faces (TickSky turns +z to the body, +y up)
		{
			TArray<FVertexInstanceID> Vi;
			for (int32 v = 0; v < 4; ++v)
			{
				const float X = v & 1 ? 0.5f : -0.5f, Y = v & 2 ? 0.5f : -0.5f;
				const FVertexID Id = MD.CreateVertex(); VPos[Id] = FVector3f(X, Y, 1);
				const FVertexInstanceID I = MD.CreateVertexInstance(Id); Vi.Add(I);
				VUV.Set(I, 0, FVector2f(X + 0.5f, 0.5f - Y)); VUV.Set(I, 1, FVector2f(1, 0)); VUV.Set(I, 2, FVector2f::ZeroVector);   // UV1 x: full alpha
			}
			if (Side) { MD.CreateTriangle(G, {Vi[0], Vi[3], Vi[1]}); MD.CreateTriangle(G, {Vi[0], Vi[2], Vi[3]}); }
			else { MD.CreateTriangle(G, {Vi[0], Vi[1], Vi[3]}); MD.CreateTriangle(G, {Vi[0], Vi[3], Vi[2]}); }
		}
		UStaticMesh* SM = NewObject<UStaticMesh>(this, NAME_None, RF_Transient);
		SM->GetStaticMaterials().Add(FStaticMaterial(nullptr, TEXT("S0"), TEXT("S0")));
		BuildMesh(SM, MD, false);
		UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, DovahLooks::SkyTexPath);
		auto Card = [&](const FString& Tex, int32 K, int32 Order)
		{
			UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Parent, this);
			if (UTexture2D* T = Tex.IsEmpty() ? nullptr : TextureNow(TexPath(Tex), false)) MI->SetTextureParameterValue(TEXT("BaseColor"), T);
			UStaticMeshComponent* Mc = NewObject<UStaticMeshComponent>(this);
			Mc->SetStaticMesh(SM); Mc->SetMaterial(0, MI); Mc->SetMobility(EComponentMobility::Movable); Mc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Mc->SetCastShadow(false); Mc->bAffectDistanceFieldLighting = false; Mc->bAffectDynamicIndirectLighting = false; Mc->SetVisibleInRayTracing(false);
			Mc->bNeverDistanceCull = true; Mc->TranslucencySortPriority = Order; Mc->SetVisibility(false);
			Mc->SetupAttachment(GetRootComponent()); Mc->SetAbsolute(true, true, true); Mc->RegisterComponent();
			SkyParts.Add(Mc); SkyLooks.Add(MI); SkyKind.Add(K);
		};
		if (!Clim.Glare.IsEmpty()) Card(Clim.Glare, -4, -5);
		if (!Clim.Sun.IsEmpty()) Card(Clim.Sun, -5, -4);
		for (int32 m = 0; m < 2; ++m)                                               // the moon textures come with the phase (TickSky)
			if (Clim.Timing[5] & (m ? 0x80 : 0x40)) { Card(TEXT("sky\\moonshadow.dds"), -6 - 2 * m, -3); Card(FString(), -7 - 2 * m, -2); }
	}
	UE_LOG(LogDovahWorld, Display, TEXT("sky: climate %s, %d weathers; sunrise %d-%d, sunset %d-%d (x10 min), stars %s, sun %s; %d sky parts"), *C->Edid, Clim.Weathers.Num(),
		Clim.Timing[0], Clim.Timing[1], Clim.Timing[2], Clim.Timing[3], *Clim.Stars, *Clim.Sun, SkyParts.Num());
}

// A global's value now: the scripts' (live) when they run, else its GLOB start value; false = no such global.
static bool GlobalNow(const FQuestRun* Q, const TMap<uint32, FRecordInfo>& Recs, uint32 G, float& V)
{
	if (Q) if (const float* F = Q->Globals.Find(G)) { V = *F; return true; }
	const FRecordInfo* R = Recs.Find(G); if (!R || R->Sig != TEXT("GLOB")) return false;
	FActorRec Gr; GameFiles::ActorRec(*R, Gr); V = Gr.Value; return true;
}

// The weather the game would pick here: the cell's regions (CELL XCLR) with a weather list (REGN RDAT type 3), the highest
// priority one; none: the climate's list (CLMT WLST); then one weather by chance. DK_WEATHER=<WTHR editor ID> forces one (snaps, no rerolls).
// Unchecked: the rule (UESP) and what a list's Global does (logged when set).
// Weather over time (OpenSky weather.md): picked again when the list changes (another region) or when TickSky finds the climate's
// interval is up (WeatherList emptied); the old weather fades into the new (WthrFrom, its cloud layers kept as SkyKind 100 + k).
// ponytail: a new pick during a fade starts from the old "to" weather (OpenSky starts from the blended look); fine while fades are short.
void ADovahWorld::PickWeather(const FIntPoint& Grid)
{
	WeatherGrid = Grid;
	TArray<FWeatherPick> List = Clim.Weathers; FString From = TEXT("climate");
	uint32 Cell = 0;
	for (const FCell& Ce : Cells) if (Ce.Key == Grid) Cell = Ce.Rec;
	int32 Best = -1;
	if (const FRecordInfo* Cr = Cell ? Game.Records.Find(Cell) : nullptr)
		GameFiles::ForSub(Cr->Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			if (S != TEXT("XCLR")) return;
			for (int32 o = 0; o + 4 <= L; o += 4)
			{
				uint32 Id; FMemory::Memcpy(&Id, P + o, 4); FRegion Rg;
				const FRecordInfo* R = Game.Records.Find(Id);
				if (!R || !GameFiles::Region(*R, Rg)) continue;
				for (const FRegionData& D : Rg.Entries) if (D.Type == 3 && D.Weathers.Num() && int32(D.Priority) > Best) { Best = D.Priority; List = D.Weathers; From = R->Edid; }
			}
		});
	const FString Want = WantWeather();                                        // live too (knobs.txt): TickSky picks again when it changes
	if (!Want.IsEmpty()) From = TEXT("DK_WEATHER ") + Want;
	if (WeatherId && From == WeatherList) return;                              // same list, interval not up: keep the weather
	WeatherList = From; WeatherAge = 0;
	uint32 Pick = 0;
	if (!Want.IsEmpty()) { for (const TPair<uint32, FRecordInfo>& R : Game.Records) if (R.Value.Sig == TEXT("WTHR") && R.Value.Edid == Want) Pick = R.Key; }
	else
	{
		if (From == TEXT("climate") && Knob(TEXT("DK_WLST_GLOBAL"), 1) != 0)       // CLMT WLST: a global that resolves replaces the entry's chance, rounded, >= 0 (OpenSky weather.md:
			for (FWeatherPick& W : List) { float V; if (W.Global && GlobalNow(Quests.Get(), Game.Records, W.Global, V)) W.Chance = FMath::Max(0, FMath::RoundToInt(V)); }   // its choice, no source says); REGN RDWT globals: ignored
		int32 Sum = 0; for (const FWeatherPick& W : List) Sum += FMath::Max(0, W.Chance);
		int32 Roll = Sum > 0 ? FMath::RandRange(0, Sum - 1) : 0;
		for (const FWeatherPick& W : List) { if (Roll < FMath::Max(0, W.Chance)) { Pick = W.Weather; break; } Roll -= FMath::Max(0, W.Chance); }
	}
	const FRecordInfo* R = Pick ? Game.Records.Find(Pick) : nullptr;
	FWeather Got;
	if (!R || !GameFiles::Weather(*R, Got)) { UE_LOG(LogDovahWorld, Warning, TEXT("sky: no weather picked (from %s, %d in the list)"), *From, List.Num()); return; }
	if (Pick == WeatherId) return;
	// The fade's length: WTHR DATA "Trans Delta" (byte 3; xEdit shows the raw byte, 125 in most Skyrim.esm weathers) in game hours (CK wiki "Weather").
	// Byte / 255 x 0.25 is OpenSky's scaling (weather.md), unproven: knob DK_WEATHER_FADE_SCALE. 0 = at once; DK_WEATHER and the first pick snap too.
	const bool bFade = WeatherId && Want.IsEmpty() && Got.Data[3] > 0;
	WeatherFadeHours = Got.Data[3] / 255.f * Knob(TEXT("DK_WEATHER_FADE_SCALE"), 0.25f);
	for (int32 i = SkyParts.Num() - 1; i >= 0; --i)                            // cloud layers: the fading-out ones go; the current ones fade out (100 + k) or go
		if (SkyKind[i] >= 100 || (SkyKind[i] >= 0 && !bFade)) { SkyParts[i]->DestroyComponent(); SkyParts.RemoveAt(i); SkyLooks.RemoveAt(i); SkyKind.RemoveAt(i); }
		else if (SkyKind[i] >= 0) SkyKind[i] += 100;
	if (bFade && WeatherFade < 1 && Knob(TEXT("DK_FADE_BLEND"), 1) != 0)           // a new pick during a fade starts from the look on screen (OpenSky weather.md), not the old "to"
	{                                                                          // ponytail: colours, fog, ambient, sun glare, imagespace blended; wind / clouds / aurora from the nearer one. DK_FADE_BLEND=0: old way
		const float S = FMath::SmoothStep(0.f, 1.f, WeatherFade);
		FWeather B = S >= 0.5f ? Wthr : WthrFrom;
		auto C = [S](const FColor& A, const FColor& To) { return FColor(uint8(FMath::Lerp(float(A.R), float(To.R), S) + 0.5f), uint8(FMath::Lerp(float(A.G), float(To.G), S) + 0.5f), uint8(FMath::Lerp(float(A.B), float(To.B), S) + 0.5f), uint8(FMath::Lerp(float(A.A), float(To.A), S) + 0.5f)); };
		for (int32 c = 0; c < FMath::Min(Wthr.Colors, WthrFrom.Colors); ++c) for (int32 t = 0; t < 4; ++t) B.Color[c][t] = C(WthrFrom.Color[c][t], Wthr.Color[c][t]);
		for (int32 k = 0; k < 8; ++k) B.Fog[k] = FMath::Lerp(WthrFrom.Fog[k], Wthr.Fog[k], S);
		for (int32 t = 0; t < FMath::Min(Wthr.DalcCount, WthrFrom.DalcCount); ++t) for (int32 k = 0; k < 7; ++k) B.Dalc[t][k] = C(WthrFrom.Dalc[t][k], Wthr.Dalc[t][k]);
		B.Data[4] = uint8(FMath::Lerp(float(WthrFrom.Data[4]), float(Wthr.Data[4]), S) + 0.5f);
		for (int32 t = 0; t < 4; ++t)
		{
			FImagespace I = S >= 0.5f ? Ims[t] : ImsFrom[t];
			for (int32 k = 0; k < 9; ++k) I.Hdr[k] = FMath::Lerp(ImsFrom[t].Hdr[k], Ims[t].Hdr[k], S);
			for (int32 k = 0; k < 3; ++k) I.Cine[k] = FMath::Lerp(ImsFrom[t].Cine[k], Ims[t].Cine[k], S);
			I.TintAmount = FMath::Lerp(ImsFrom[t].TintAmount, Ims[t].TintAmount, S); I.Tint = FMath::Lerp(ImsFrom[t].Tint, Ims[t].Tint, S);
			ImsFrom[t] = I;
		}
		WthrFrom = B;
	}
	else { WthrFrom = Wthr; for (int32 t = 0; t < 4; ++t) ImsFrom[t] = Ims[t]; }
	WeatherFade = bFade ? 0.f : 1.f;
	WeatherId = Pick; Wthr = Got;
	for (int32 t = 0; t < 4; ++t) { Ims[t] = FImagespace(); if (const FRecordInfo* I = Game.Records.Find(Wthr.Imagespace[t])) GameFiles::Imagespace(*I, Ims[t]); }   // IMSP: its look per time of day
	const int32 Before = SkyParts.Num();
	AddSky(TEXT("meshes\\sky\\clouds.nif"), -3);
	UE_LOG(LogDovahWorld, Display, TEXT("sky: weather %s (from %s, %d in the list), %d cloud layers, flags %02X, fog day %.0f-%.0f night %.0f-%.0f; %s %.3f game h"), *R->Edid, *From, List.Num(), SkyParts.Num() - Before,
		Wthr.Data[11], Wthr.Fog[0], Wthr.Fog[1], Wthr.Fog[2], Wthr.Fog[3], bFade ? TEXT("fades in over") : TEXT("at once; its fade"), WeatherFadeHours);
}

// How much of each time slot (0 sunrise, 1 day, 2 sunset, 3 night) the hour is, from the climate's timing.
// Unchecked (to check with the compare at several hours): night -> sunrise over the first half of sunrise, sunrise -> day over
// the second half, the same for sunset; fog distances: day <-> night by the night share.
void ADovahWorld::TimeWeights(float H, float W[4]) const
{
	const float R0 = Clim.Timing[0] / 6.f, R1 = Clim.Timing[1] / 6.f, S0 = Clim.Timing[2] / 6.f, S1 = Clim.Timing[3] / 6.f;
	const float Rm = (R0 + R1) / 2, Sm = (S0 + S1) / 2;
	W[0] = W[1] = W[2] = W[3] = 0;
	auto Mix = [&](int32 A, int32 B, float From, float To) { const float t = FMath::Clamp((H - From) / FMath::Max(To - From, 0.01f), 0.f, 1.f); W[A] = 1 - t; W[B] = t; };
	if (H < R0 || H >= S1) W[3] = 1;
	else if (H < Rm) Mix(3, 0, R0, Rm);
	else if (H < R1) Mix(0, 1, Rm, R1);
	else if (H < S0) W[1] = 1;
	else if (H < Sm) Mix(1, 2, S0, Sm);
	else Mix(2, 3, Sm, S1);
}

void ADovahWorld::TickSky(float Dt)
{
	if (!bSkyTried) StartSky();
	if (!Clim.bTiming) return;
	APlayerCameraManager* Cm = UGameplayStatics::GetPlayerCameraManager(this, 0);
	if (!Cm) return;
	const FVector Eye = Cm->GetCameraLocation();
	FloatBodies(this, Eye, Dt);
	// Dangerous water (OpenSky water-physics.md): the player's feet under the surface of a WATR with flag 0x1 (FNAM bit 0, xEdit "Causes Damage";
	// unproven): script state "isindangerouswater" for IsInDangerousWater (request: DovahNatives state-flag list). Nothing hurts (vanilla damage 0).
	if (ACharacter* Pc = Quests ? Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0)) : nullptr)
	{
		const FVector Feet = Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		float Top; WaterFlow(Feet, Top); bool bBad = false;
		if (Top != FLT_MAX && Feet.Z < Top) { FWater Wa; const FRecordInfo* Wr = Game.Records.Find(WaterWon); bBad = Wr && GameFiles::Water(*Wr, Wa) && Wa.bFlags && (Wa.Flags & 0x1); }
		Quests->State.FindOrAdd(FPapObj{PlayerRef, -1}).Add(TEXT("isindangerouswater"), FPapVal::Of(bBad));
	}
	const FIntPoint Grid(FMath::FloorToInt(Eye.X / GameXform::CM / CellUnits), FMath::FloorToInt(-Eye.Y / GameXform::CM / CellUnits));
	// Weather over time (OpenSky weather.md): the game hours this frame age the weather and move its fade. A new pick after
	// 6 x 50 / volatility game hours (CLMT TNAM byte 4; SkyrimClimate 50 = 6 h; 0 = never): OpenSky's own formula (the CK wiki
	// "Climate" says only "higher = more often"), unproven. Outside only (weather is exterior); inside the clock still ages it.
	const float GameH = Dt * FMath::Clamp(TimeScale, 0.f, 10000.f) / 3600.f;   // 0..10000: OpenSky's own ceiling (game-clock.md); the clock itself: DovahWorld.cpp
	WeatherAge += GameH;
	const float Every = Clim.Timing[4] ? 300.f / Clim.Timing[4] : FLT_MAX;
	static FString WantW = WantWeather();
	if (WantWeather() != WantW) { WantW = WantWeather(); WeatherList.Empty(); }       // live: a new DK_WEATHER in knobs.txt
	if (WantW.IsEmpty() && WeatherAge >= Every) WeatherList.Empty();                 // the climate's interval is up: roll again
	if (WeatherList == TEXT("climate") && Knob(TEXT("DK_WLST_GLOBAL"), 1) != 0)      // a climate list global changed (a script set it): roll again at once (OpenSky weather.md)
	{
		static float Was = -1; float Now = 0;
		for (int32 k = 0; k < Clim.Weathers.Num(); ++k) { float V; if (Clim.Weathers[k].Global && GlobalNow(Quests.Get(), Game.Records, Clim.Weathers[k].Global, V)) Now += (k + 1) * FMath::Max(0, FMath::RoundToInt(V)); }   // ponytail: a weighted sum, not a full compare
		if (Was >= 0 && Now != Was) WeatherList.Empty();
		Was = Now;
	}
	if (LitFor == 0 && (!bWeatherTried || Grid != WeatherGrid || WeatherList.IsEmpty())) { bWeatherTried = true; PickWeather(Grid); }
	if (!WeatherId) return;
	if (WeatherFade < 1)
	{
		WeatherFade = FMath::Min(1.f, WeatherFade + GameH / FMath::Max(WeatherFadeHours, 1e-4f));
		if (WeatherFade >= 1) for (int32 i = SkyParts.Num() - 1; i >= 0; --i) if (SkyKind[i] >= 100) { SkyParts[i]->DestroyComponent(); SkyParts.RemoveAt(i); SkyLooks.RemoveAt(i); SkyKind.RemoveAt(i); }
	}
	const float Sw = FMath::SmoothStep(0.f, 1.f, WeatherFade);                  // the new weather's share (OpenSky weather.md: smoothstep of the progress)
	float W[4]; TimeWeights(float(Hour), W);
	auto Blend = [&](const FColor (&C)[4]) { FLinearColor L = FLinearColor::Black; for (int32 t = 0; t < 4; ++t) L += Lin(C[t]) * W[t]; return L; };
	auto KindIn = [&](const FWeather& Wx, const TCHAR* N) { for (int32 c = 0; c < Wx.Colors; ++c) if (FCString::Strcmp(GameFiles::WeatherColors[c], N) == 0) return Blend(Wx.Color[c]); return FLinearColor::Black; };
	auto Kind = [&](const TCHAR* N) { const FLinearColor To = KindIn(Wthr, N); return Sw < 1 ? FMath::Lerp(KindIn(WthrFrom, N), To, Sw) : To; };
	{   // grass wind (OpenSky weather.md: blended as a velocity, so opposite winds pass through calm): WTHR DATA 0 speed / 255, 17 direction / 255 x 360
		// (xEdit names; direction zero / turn sense as Precipitation.cpp, unchecked); x DK_GRASS_SWAY cm at full speed and full blade weight (our pick)
		auto WindOf = [](const FWeather& Wx) { if (Wx.DataSize < 18) return FVector2D::ZeroVector; const float A = FMath::DegreesToRadians(Wx.Data[17] / 255.f * 360.f); return FVector2D(FMath::Sin(A), -FMath::Cos(A)) * (Wx.Data[0] / 255.f); };
		const FVector2D Wv = (Sw < 1 ? FMath::Lerp(WindOf(WthrFrom), WindOf(Wthr), Sw) : WindOf(Wthr)) * (PlayerIn ? 0.f : Knob(TEXT("DK_GRASS_SWAY"), 8.f));
		GrassWind(FLinearColor(Wv.X, Wv.Y, 0, 0));
	}
	SunColor = Kind(TEXT("Sunlight"));
	// Look C (author's choice, 2026-11-11, our own rule for Lumen, not the game's): how covered the sky is, 0 clear .. 0.7 rain, from the weather's class flags (DATA byte 11:
	// 1 pleasant, 4 rainy: checked by DumpRefs -Weather; 2 cloudy, 8 snow: unproven; none: fog and the like). The colour alone cannot do it: the game's rain
	// "Sunlight" is brighter than clear's (day 225 233 242 vs 190 181 171, xEdit), which made rain the brightest day. It weakens the sun / moon and dims the view.
	auto CoverOf = [](const FWeather& Wx) { const uint8 F = Wx.DataSize > 11 ? Wx.Data[11] : 1; return (F & 4) ? 0.7f : (F & 8) ? 0.6f : (F & 2) ? 0.4f : (F & 1) ? 0.f : 0.5f; };
	const float Cover = Sw < 1 ? FMath::Lerp(CoverOf(WthrFrom), CoverOf(Wthr), Sw) : CoverOf(Wthr);
	const bool bOut = LitFor == 0;
	// Sky brightness per time slot: a measured calibration (not in the data). With both grades off (game: scp 1 1 1, stp 1 1 1 0), ours = the weather colours
	// exactly; the game's sky is brighter, the more so in the dark: street spot, top band, green, linear game/ours: 14h 1.48, 19h 5.0, 23h 5.5 (2026-11-04).
	// Sunrise 0.5 from the graded street_8 (8h) sky (ours 1.6x too bright there). Why the game brightens its sky: unknown.
	const float SkyB[4] = {Knob(TEXT("DK_SKY_SUNRISE"), 0.5f), Knob(TEXT("DK_SKY_DAY"), 1.5f), Knob(TEXT("DK_SKY_SUNSET"), 4.75f), Knob(TEXT("DK_SKY_NIGHT"), 5.5f)};
	float Glow = 0; for (int32 t = 0; t < 4; ++t) Glow += SkyB[t] * W[t];
	Glow *= Knob(TEXT("DK_SKY_GLOW"), 1);
	const float ExpB[4] = {Knob(TEXT("DK_EXP_SUNRISE"), -0.85f), Knob(TEXT("DK_EXP_DAY"), 0), Knob(TEXT("DK_EXP_SUNSET"), -0.4f), Knob(TEXT("DK_EXP_NIGHT"), -0.65f)};   // the outside EV shift per slot (below)
	Glow = FMath::Min(Glow * FMath::Exp2(-(ExpB[2] * W[2] + ExpB[3] * W[3])), FMath::Lerp(Knob(TEXT("DK_SKY_CAP"), 2.5f), Knob(TEXT("DK_SKY_CAP_NIGHT"), 4.5f), W[3]));   // look C (author's choice, 2026-11-11): capped (DK_SKY_CAP by day, DK_SKY_CAP_NIGHT at night: 2.5 left the night sky black), so no weather's sky burns out (clear 18h: 20% of the sky band white); the sky keeps its fitted brightness: the EV shift dims the sky too (seen: -1.3 at 23h, sky top 55 -> 30)
	for (int32 i = 0; i < SkyParts.Num(); ++i)
	{
		SkyParts[i]->SetWorldLocation(Eye); SkyParts[i]->SetVisibility(bOut);
		UMaterialInstanceDynamic* MI = SkyLooks[i]; const int32 K = SkyKind[i];
		if (K == -1) { MI->SetVectorParameterValue(TEXT("Horizon"), Kind(TEXT("Horizon"))); MI->SetVectorParameterValue(TEXT("Lower"), Kind(TEXT("Sky-Lower"))); MI->SetVectorParameterValue(TEXT("Upper"), Kind(TEXT("Sky-Upper"))); MI->SetScalarParameterValue(TEXT("Glow"), Glow); }
		else if (K == -2) { FLinearColor S = Kind(TEXT("Stars")); S.A = S.GetMax(); MI->SetVectorParameterValue(TEXT("Tint"), S); MI->SetScalarParameterValue(TEXT("Glow"), Glow); }   // daytime stars colour 0: hidden
		else if (K < -3) {}                                                       // sun, glare, moons, aurora: the sky bodies block below
		else
		{
			const bool bOld = K >= 100; const FWeather& Wx = bOld ? WthrFrom : Wthr; const int32 Ly = bOld ? K - 100 : K;   // during a fade both weathers' layers draw, each by its share (OpenSky weather.md)
			FLinearColor Tn = Blend(Wx.CloudColor[Ly]); Tn.A = 0; for (int32 t = 0; t < 4; ++t) Tn.A += Wx.CloudAlpha[Ly][t] * W[t];
			Tn.A *= bOld ? 1 - Sw : Sw;
			MI->SetVectorParameterValue(TEXT("Tint"), Tn); MI->SetScalarParameterValue(TEXT("Glow"), Glow);
			const float Cs = Knob(TEXT("DK_CLOUD_SPEED"), 1 / 29.f);           // measured 2026-11-04, sky straight up over Riverwood, SkyrimClear: game ~1.07 px/s (82 px in 77 s), ours at 1 = 31 px/s
			MI->SetVectorParameterValue(TEXT("UVSpeed"), FLinearColor((Wx.CloudX[Ly] - 127) / 1270.f * Cs, (Wx.CloudY[Ly] - 127) / 1270.f * Cs, 0, 0));   // xEdit's units x Cs; direction unchecked (ours drifts east, the game's mostly north)
		}
	}
	// The sky bodies (OpenSky celestial-sky.md; GMSTs by name, defaults = the note's Skyrim.esm / CK values). Days = game days since day 0 (a full moon).
	// Unchecked: day 0 = GLOB GameDaysPassed 0 (we add its start value), card sizes as tangents at fSunXExtreme's distance, the cards' blend
	// (translucent: the sky's look has no additive mode), sun disc on the GMST triangle path while the light keeps the measured arc (DovahWorld.cpp, within ~4 deg).
	{
		const double Days = StartDate[3] + DaysGone + Hour / 24;
		const float Hr = float(Hour), D = Knob(TEXT("DK_SKY_RADIUS"), 1e8f) * 0.95f;
		auto Place = [&](int32 K, const FVector& Dir, float Half, const FLinearColor& Tint)   // card K faces the eye from Dir, Half = half its width as a tangent
		{
			for (int32 i = 0; i < SkyParts.Num(); ++i)
			{
				if (SkyKind[i] != K) continue;
				const bool bV = bOut && Tint.A > 0.001f; SkyParts[i]->SetVisibility(bV);
				if (!bV) continue;
				SkyParts[i]->SetWorldRotation(FRotationMatrix::MakeFromZY(Dir, FMath::Abs(Dir.Z) > 0.999f ? FVector::ForwardVector : FVector::UpVector).Rotator());   // texture top = sky up
				SkyParts[i]->SetWorldScale3D(FVector(2 * Half * D, 2 * Half * D, D));
				SkyLooks[i]->SetVectorParameterValue(TEXT("Tint"), Tint); SkyLooks[i]->SetScalarParameterValue(TEXT("Glow"), Glow);
			}
		};
		// The sun: up at sunrise middle - h, down at sunset middle + h (h = fSunAlphaTransTime / 2), a straight climb to overhead and down (triangle), north by fSunYExtreme.
		const float Rm = (Clim.Timing[0] + Clim.Timing[1]) / 12.f, Sm = (Clim.Timing[2] + Clim.Timing[3]) / 12.f;   // window middles (TNAM in 10-minute steps)
		const float Ft = FMath::Max(Gf(TEXT("fSunAlphaTransTime"), 0.5f), 0.f), St = Rm - Ft / 2, En = Sm + Ft / 2, DayH = FMath::Max(En - St, 0.01f);
		const float Sx = Gf(TEXT("fSunXExtreme"), 400), Sy = Gf(TEXT("fSunYExtreme"), 40);
		const float Sp = Hr >= St && Hr <= En ? 1 - 2 * (Hr - St) / DayH : 2 * FMath::Fmod(Hr - En + 24, 24.f) / FMath::Max(24 - DayH, 0.01f) - 1;   // 1 east, 0 overhead, -1 west
		const FVector SunDisc = FVector(Sx * Sp, -Sy, FMath::Abs(Sx) - FMath::Abs(Sx * Sp)).GetSafeNormal();   // game (x east, y north, z) -> UE (x, -y, z)
		const float SunA = Ft > 0 ? FMath::Clamp(FMath::Min(Hr - St, En - Hr) / Ft, 0.f, 1.f) : (Hr >= St && Hr <= En ? 1.f : 0.f);
		const float Dist = FMath::Max(FMath::Abs(Sx), 1.f);                         // the sun's distance in sky units (moon sizes are given at it)
		const float GlareW = FMath::Lerp(WthrFrom.Data[4] / 255.f, Wthr.Data[4] / 255.f, Sw);   // WTHR DATA sun glare, both weathers by share
		FLinearColor Gc = Kind(TEXT("Sun Glare")); Gc.A = SunA; FLinearColor Sc = Kind(TEXT("Sun")); Sc.A = SunA;
		Place(-4, SunDisc, 0.5f * FMath::Max(Gf(TEXT("fSunMinimumGlareScale"), 0.25f), GlareW), Gc);   // glare card 1.0 / sun card 0.12 across: OpenSky's values (no GMST)
		Place(-5, SunDisc, 0.06f, Sc);
		// Moons: TNAM byte 5 = phase length in days (0x3F), Masser 0x40, Secunda 0x80 (UESP CLMT; unproven). The path: a circle tilted east by f<Moon>ZOffset,
		// angle = speed x 60 x game hours + 90 degrees; fade by the height along the path (fade end .. start); the phase steps every phase length from day 0
		// full, and changes only while the moon is hidden (one in view keeps the phase of the moment it rose past its fade end).
		static const TCHAR* PhaseName[8] = {TEXT("full"), TEXT("three_wan"), TEXT("half_wan"), TEXT("one_wan"), TEXT("new"), TEXT("one_wax"), TEXT("half_wax"), TEXT("three_wax")};
		static int32 PhaseNow[2] = {-1, -1};
		const int32 PhaseLen = FMath::Max(1, Clim.Timing[5] & 0x3F);
		const FLinearColor Mg = Wthr.Colors > 16 ? Kind(TEXT("Moon Glare")) : FLinearColor::White;   // NAM0 index 16; a weather without it: white
		for (int32 m = 0; m < 2; ++m)
		{
			if (!(Clim.Timing[5] & (m ? 0x80 : 0x40))) continue;
			const FString N = m ? TEXT("Secunda") : TEXT("Masser");
			const float Speed = Gf(*(TEXT("f") + N + TEXT("Speed")), m ? 0.3f : 0.25f), Tilt = FMath::DegreesToRadians(Gf(*(TEXT("f") + N + TEXT("ZOffset")), m ? 50.f : 35.f));
			const float Fs = Gf(*(TEXT("f") + N + TEXT("AngleFadeStart")), 35), Fe = Gf(*(TEXT("f") + N + TEXT("AngleFadeEnd")), 20), Size = Gf(*(TEXT("i") + N + TEXT("Size")), m ? 40.f : 90.f);
			const float A = float(FMath::Fmod(Speed * 1440.0 * Days + 90.0, 360.0)), Up = FMath::Min(A, 180 - A);   // degrees along the path; height along it
			const float Alpha = A >= 180 ? 0.f : Fs > Fe ? FMath::Clamp((Up - Fe) / (Fs - Fe), 0.f, 1.f) : (Up > Fe ? 1.f : 0.f);
			const double PDays = Speed > 0 && A > Fe && A < 180 - Fe ? Days - (A - Fe) / (Speed * 1440.0) : Days;
			const int32 Ph = int32(FMath::FloorToDouble(PDays / PhaseLen)) % 8;
			const float Ar = FMath::DegreesToRadians(A);
			const FVector Dir(FMath::Sin(Tilt), -FMath::Cos(Tilt) * FMath::Cos(Ar), FMath::Cos(Tilt) * FMath::Sin(Ar));   // game (sin z, cos z cos a, cos z sin a), y mirrored
			if (Ph != PhaseNow[m])
			{
				PhaseNow[m] = Ph;
				const FString Tex = FString::Printf(TEXT("textures\\sky\\%s_%s.dds"), *N.ToLower(), PhaseName[Ph]);
				for (int32 i = 0; i < SkyParts.Num(); ++i) if (SkyKind[i] == -7 - 2 * m) if (UTexture2D* T = TextureNow(Tex, false)) SkyLooks[i]->SetTextureParameterValue(TEXT("BaseColor"), T);
			}
			const float El = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(float(Dir.Z), -1.f, 1.f)));
			FLinearColor Behind = FMath::Lerp(Kind(TEXT("Sky-Lower")), Kind(TEXT("Sky-Upper")), FMath::Clamp((El - 17.5f) / 17.5f, 0.f, 1.f)); Behind.A = Alpha;   // the sky behind, roughly
			FLinearColor Mc = Mg; Mc.A = Alpha;
			Place(-6 - 2 * m, Dir, Size * 0.5f / Dist, Behind);
			Place(-7 - 2 * m, Dir, Size * 0.5f / Dist, Mc);
		}
		// Stars turn about (fStarsRotateXAxis, Y, Z) once per fStarsRotateDays; an east star climbs (y mirrored: the turn's sign flips against the game's).
		const float Rd = Gf(TEXT("fStarsRotateDays"), 1.0027f);
		const FVector Ax = FVector(Gf(TEXT("fStarsRotateXAxis"), -0.09f), -Gf(TEXT("fStarsRotateYAxis"), 0.35f), Gf(TEXT("fStarsRotateZAxis"), 1)).GetSafeNormal();
		if (Rd > 0 && !Ax.IsNearlyZero() && Knob(TEXT("DK_SKY_BODIES"), 1) != 0)
		{
			const double Turn = Days / Rd; const FQuat Q(Ax, float(2 * PI * (Turn - FMath::FloorToDouble(Turn))));
			for (int32 i = 0; i < SkyParts.Num(); ++i) if (SkyKind[i] == -2) SkyParts[i]->SetWorldRotation(Q);
		}
		// Aurora: the weather's MODL, faded by its share and the hour (in fAuroraFadeInStart..fAutoraFadeIn, out fAuroraFadeOutStart..fAutoraFadeOut; "Autora" is
		// the game's spelling); DATA flags 0x10 Always Visible, 0x20 Follows Sun Position (turned by the sun's bearing: OpenSky's guess) (UESP WTHR; unproven).
		// ponytail: one aurora model at a time (the new weather's, else the fading one's); two different models in one fade: the old one is not drawn.
		auto Prog = [](float H, float A0, float A1) { const float L = FMath::Fmod(A1 - A0 + 48, 24.f), In = FMath::Fmod(H - A0 + 48, 24.f); return L > 0 && In < L ? In / L : -1.f; };
		const float I0 = Gf(TEXT("fAuroraFadeInStart"), 19), I1 = Gf(TEXT("fAutoraFadeIn"), 20), O0 = Gf(TEXT("fAuroraFadeOutStart"), 5), O1 = Gf(TEXT("fAutoraFadeOut"), 6);
		const float Pi = Prog(Hr, I0, I1), Po = Prog(Hr, O0, O1);
		const float NightA = Pi >= 0 ? Pi : Po >= 0 ? 1 - Po : Prog(Hr, I1, O0) >= 0 ? 1.f : 0.f;
		auto Fade = [&](const FWeather& Wx) { return (Wx.Data[11] & 0x10) ? 1.f : NightA; };
		const FString Am = !Wthr.Aurora.IsEmpty() ? Wthr.Aurora : Sw < 1 ? WthrFrom.Aurora : FString();
		float Aa = 0; bool bFollow = false;
		if (!Am.IsEmpty())
		{
			if (Wthr.Aurora == Am) { Aa += Sw * Fade(Wthr); bFollow |= (Wthr.Data[11] & 0x20) != 0; }
			if (Sw < 1 && WthrFrom.Aurora == Am) { Aa += (1 - Sw) * Fade(WthrFrom); bFollow |= (WthrFrom.Data[11] & 0x20) != 0; }
		}
		static FString AurLoaded;
		if (Am != AurLoaded && Knob(TEXT("DK_AURORA"), 1) != 0)                    // DK_AURORA=0: no aurora
		{
			for (int32 i = SkyParts.Num() - 1; i >= 0; --i) if (SkyKind[i] == -10) { SkyParts[i]->DestroyComponent(); SkyParts.RemoveAt(i); SkyLooks.RemoveAt(i); SkyKind.RemoveAt(i); }
			AurLoaded = Am;
			if (!Am.IsEmpty()) AddSky(TEXT("meshes\\") + Am.ToLower(), -10);
		}
		const FRotator Yaw(0, bFollow ? -FMath::RadiansToDegrees(FMath::Atan2(-SunDisc.Y, SunDisc.X)) : 0, 0);   // the sun's bearing from east (game y = -UE y), turned back to UE
		for (int32 i = 0; i < SkyParts.Num(); ++i)
			if (SkyKind[i] == -10)
			{
				const bool bV = bOut && Aa > 0.001f; SkyParts[i]->SetVisibility(bV);
				SkyParts[i]->SetWorldRotation(Yaw);
				SkyLooks[i]->SetVectorParameterValue(TEXT("Tint"), FLinearColor(1, 1, 1, FMath::Min(Aa, 1.f))); SkyLooks[i]->SetScalarParameterValue(TEXT("Glow"), Glow);
			}
	}
	if (SunLight.IsValid()) { const float Up = FMath::Max(0.f, float(-SunLight->GetActorForwardVector().Z)); SunLight->GetLightComponent()->SetLightColor(Kind(TEXT("Sunlight"))); SunLight->GetLightComponent()->SetIntensity(Knob(TEXT("DK_SUN_LUX"), 10) * FMath::SmoothStep(0.f, FMath::Max(Knob(TEXT("DK_HORIZON_FADE"), 0.25f), 0.001f), Up) * FMath::Lerp(1.f, Knob(TEXT("DK_MOON_SHARE"), 0.12f), W[3]) * (1 - Cover * Knob(TEXT("DK_COVER_SUN"), 0.85f))); }   // look C (author's choice, 2026-11-11, our own look for Lumen, not the game's): the night light is a weak moon (DK_MOON_SHARE of the sun: at the sun's full strength the houses went white at 21h) and the sun / moon fades in from the horizon (DK_HORIZON_FADE: full once its up-part passes this); test knob DK_SUN_LUX (10 = UE default)
	// External_Emittance parts (house windows) outside: their ref's XEMI picks the colour, but no farmhouse ref has one. Seen in the game: off at 12h, on 17-23h,
	// the same in a storm (so not the current weather); pane colour = texture x FXWthrInvertDayNighWarm's Sunlight (night 242 236 191, day 0): ratio 1:.95:.65,
	// game 1:.94:.67. That this weather is the engine's default for no XEMI: unchecked. Inside: unchanged (their refs' XEMI regions not used yet).
	if (!bWarmTried)
	{
		bWarmTried = true;
		for (const TPair<uint32, FRecordInfo>& R : Game.Records) if (R.Value.Sig == TEXT("WTHR") && R.Value.Edid == TEXT("FXWthrInvertDayNighWarm")) GameFiles::Weather(R.Value, WarmEmit);
	}
	FLinearColor Ext = FLinearColor::White;
	if (bOut) for (int32 c = 0; c < WarmEmit.Colors; ++c) if (FCString::Strcmp(GameFiles::WeatherColors[c], TEXT("Sunlight")) == 0) { Ext = FLinearColor::Black; for (int32 t = 0; t < 4; ++t) Ext += Lin(WarmEmit.Color[c][t]) * W[t]; }
	for (int32 i = 0; i < GlowLooks.Num(); ++i) GlowLooks[i]->SetVectorParameterValue(TEXT("Emit"), GlowEmit[i] * Ext);
	const bool bWaterMult = Knob(TEXT("DK_WATER_MULT"), 0) != 0;                   // test knob: x the weather's NAM0 Water Multiplier (unproven: made the river cyan, game's is dark: seen)
	const FVector SunTo = SunLight.IsValid() && SunLight->GetLightComponent()->IsVisible() ? -SunLight->GetActorForwardVector() : FVector(0, 0, -1);
	for (const auto& L : Looks)                                                    // the water looks: the weather's sky + sun now (M_GameWater)
		if (L.Key.StartsWith(TEXT("water|")) && L.Value)
		{
			L.Value->SetVectorParameterValue(TEXT("SkyLow"), Kind(TEXT("Horizon"))); L.Value->SetVectorParameterValue(TEXT("SkyHigh"), Kind(TEXT("Sky-Upper")));
			L.Value->SetScalarParameterValue(TEXT("Glow"), Glow); L.Value->SetVectorParameterValue(TEXT("SunDir"), FLinearColor(SunTo));
			L.Value->SetScalarParameterValue(TEXT("Wave"), Knob(TEXT("DK_WATER_WAVE"), 0.15f));   // unchecked: matched by eye to the game's river (river_eye)
			L.Value->SetVectorParameterValue(TEXT("SunCol"), Kind(TEXT("Sunlight")));
			if (bWaterMult) L.Value->SetVectorParameterValue(TEXT("WaterMult"), Kind(TEXT("Water Multiplier")));
		}
	APawn* Pawn = UGameplayStatics::GetPlayerPawn(this, 0);                      // the weather's imagespace (IMSP), blended like the colours, on the main view outside
	if (UCameraComponent* Cam = Pawn ? Pawn->FindComponentByClass<UCameraComponent>() : nullptr)
	{                                                                             // the grade (M_Grade): saturation, tint, brightness, contrast, all read from the imagespaces
		FPostProcessSettings& Pp = Cam->PostProcessSettings;
		float Sat = 0, Bri = 0, Con = 0, Amt = 0; FLinearColor Tint = FLinearColor::Black;
		for (int32 h = 0; h < 2; ++h)                                                // the new weather's imagespaces x Sw, the fading one's x (1 - Sw)
			for (int32 t = 0; t < 4; ++t) { const FImagespace& I = h ? ImsFrom[t] : Ims[t]; const float Wt = W[t] * (h ? 1 - Sw : Sw); Sat += I.Cine[0] * Wt; Bri += I.Cine[1] * Wt; Con += I.Cine[2] * Wt; Amt += I.TintAmount * Wt; Tint += I.Tint * Wt; }
		if (!Grade) Grade = UMaterialInstanceDynamic::Create(LoadObject<UMaterialInterface>(nullptr, DovahLooks::GradePath), this);
		Grade->SetVectorParameterValue(TEXT("Grade"), FLinearColor(Sat, Amt * Knob(TEXT("DK_TINT"), 1), Bri, Con));   // test knob DK_TINT: x the tint amount
		Tint.A = Knob(TEXT("DK_CONTRAST_MID"), 0.23f); Grade->SetVectorParameterValue(TEXT("Tint"), Tint);   // contrast pivot: measured once in the game (its own = the picture's average)
		TArray<FWeightedBlendable>& Bl = Pp.WeightedBlendables.Array;
		const int32 Gi = Bl.IndexOfByPredicate([this](const FWeightedBlendable& B) { return B.Object == Grade; });
		if (bOut && Gi < 0 && !Knob(TEXT("DK_NO_GRADE"), 0)) Bl.Add(FWeightedBlendable(1, Grade));   // inside: the room's own grade (LightFor); test knob DK_NO_GRADE=1: none
		if (bOut && !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_OUT_EXPOSURE")).IsEmpty())   // test knob: a fixed exposure outside (else Unreal's eye adaptation: the game adapts too,
		{                                                                                         // fixed made dusk 10x and night ~10x darker than the game: measured)
			Pp.bOverride_AutoExposureMethod = Pp.bOverride_AutoExposureBias = Pp.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
			Pp.AutoExposureMethod = AEM_Manual; Pp.AutoExposureApplyPhysicalCameraExposure = false; Pp.AutoExposureBias = Knob(TEXT("DK_OUT_EXPOSURE"), 0);
		}
		else if (bOut)                                                                            // measured calibration (not in the game's data): Unreal's eye adaptation lifts the dark
		{                                                                                         // morning 2x over the game's (DK_SUN_OFF test: not our light); an EV shift per time slot,
			const float* B = ExpB;                                                                    // blended like the weather
			float Ev = -Cover * Knob(TEXT("DK_COVER_DIM"), 0.8f);   // look C (author's choice, 2026-11-11): a covered sky stays dimmer than a clear day (eye adaptation evened them out: rain at 13h measured brighter than clear)
			for (int32 t = 0; t < 4; ++t) Ev += B[t] * W[t];                         // sunrise -0.85: least squares on river_am 7h (x1.9) + road_am 8h (x1.4)
			// sunset -0.4, night -0.65 (2026-11-04, after the sky / day-cube fixes): street + river dusk 19h / night 23h were 1.2-1.6x the game; fitted from runs at 0 and -0.5 / -1.3
			Pp.bOverride_AutoExposureBias = true; Pp.AutoExposureBias = -0.5f + Ev;               // -0.5: the outside look's own bias (StartPlay)
			OutExposureRange(Pp);
		}
		if (bOut) { float Hdr[9] = {}; for (int32 h = 0; h < 2; ++h) for (int32 t = 0; t < 4; ++t) for (int32 k = 0; k < 9; ++k) Hdr[k] += (h ? ImsFrom[t] : Ims[t]).Hdr[k] * W[t] * (h ? 1 - Sw : Sw); BloomFrom(Pp, Hdr); }   // bloom: the weather's imagespaces, blended like the grade
	}
	if (!bOut) return;
	const float Night = W[3];
	FCellLight F;                                                                  // the weather's fog in the interior fog look's terms
	F.FogNear = Kind(TEXT("Fog Near")).ToFColor(true); F.FogFar = Kind(TEXT("Fog Far")).ToFColor(true);
	float Fg[8]; for (int32 k = 0; k < 8; ++k) Fg[k] = FMath::Lerp(WthrFrom.Fog[k], Wthr.Fog[k], Sw);   // during a fade: both weathers' fog
	F.FogNearDist = FMath::Lerp(Fg[0], Fg[2], Night); F.FogFarDist = FMath::Lerp(Fg[1], Fg[3], Night);
	F.FogPower = FMath::Lerp(Fg[4], Fg[5], Night); F.FogMax = FMath::Lerp(Fg[6], Fg[7], Night);
	if (RoomFog) FogParams(RoomFog, &F, true);
	if ((NextAmbient -= Dt) > 0) return;
	NextAmbient = 1;                                                               // the ambient cube: once a second
	FCellLight A;
	for (int32 h = 0; h < 2; ++h)                                                  // the new weather's DALC x Sw, the fading one's x (1 - Sw)
	{
		const FWeather& Wx = h ? WthrFrom : Wthr; const float Share = h ? 1 - Sw : Sw;
		for (int32 t = 0; t < Wx.DalcCount; ++t) A.DalcScale += Wx.DalcScale[t] * W[t] * Share;
	}
	for (int32 k = 0; k < 7; ++k)
	{
		FLinearColor L = FLinearColor::Black;
		for (int32 h = 0; h < 2; ++h) { const FWeather& Wx = h ? WthrFrom : Wthr; for (int32 t = 0; t < Wx.DalcCount; ++t) L += Lin(Wx.Dalc[t][k]) * W[t] * (h ? 1 - Sw : Sw); }
		(k < 6 ? A.Dalc[k] : A.Specular) = L.ToFColor(true);
	}
	for (TActorIterator<ASkyLight> It(GetWorld()); It; ++It)
	{
		USkyLightComponent* S = It->GetLightComponent();
		OutCube = AmbientCube(A);
		const float Share = Knob(TEXT("DK_OUT_AMBIENT"), 0);                      // test knob DK_OUT_AMBIENT: the sky light's share of the ambient (0: the cube below instead)
		S->bRealTimeCapture = false; S->SourceType = Share > 0 ? SLS_SpecifiedCubemap : SLS_CapturedScene;   // 0: the sky light = a capture of our sky dome, for reflections only
		S->bAffectGlobalIllumination = Share > 0; S->bAffectReflection = true;     // (water: Lumen's missed reflection rays read it; at 0 the water went black: seen)
		S->SetCubemap(OutCube); S->SetIntensity(Share > 0 ? Share : 1 / FMath::Max(Glow, 0.01f)); S->MarkRenderStateDirty(); S->RecaptureSky();   // 1 / Glow: reflections keep the weather's
		// sky colours (the sky's per-slot brightness is for the screen: with it in the capture, every surface at 23h reflected 5.5x, scene 1.3x the game's: seen 2026-11-04)
		break;
	}
	APawn* P = UGameplayStatics::GetPlayerPawn(this, 0);                        // as the view's ambient cube (like rooms): Skyrim's DALC reaches walls under roofs, the sky light
	// through Lumen did not (Riverwood right-house wall 20.5h SkyrimClear, before the grade, game 30 60 85: sky light 1 = 5 17 25; cube 8, no sky light = 37 69 91)
	if (UCameraComponent* Cam = P ? P->FindComponentByClass<UCameraComponent>() : nullptr) { FPostProcessSettings& Pp = Cam->PostProcessSettings; Pp.bOverride_AmbientCubemapIntensity = true; Pp.AmbientCubemap = OutCube; Pp.AmbientCubemapIntensity = OutCubeNow = (W[0] + W[1]) * OutCubeDay() + (W[2] + W[3]) * OutCubeScale(); }
}

// Interior parts and lights: lighting channel 1 only (the sun and the open world's lights are on 0).
bool ADovahWorld::DoorShape(FDoorway& X)                                        // the door model's own box, placed (its pivot is often the hinge)
{
	if (X.bShape) return true;
	StartModel(X.Model);
	const TObjectPtr<UStaticMesh>* SM = Meshes.Find(X.Model);
	if (!SM) return false;
	const FRef& A = Game.Refs[X.Ref];
	const double Deg[3] = {FMath::RadiansToDegrees(A.Rot[0]), FMath::RadiansToDegrees(A.Rot[1]), FMath::RadiansToDegrees(A.Rot[2])};
	double L[3], Ro[3]; GameXform::ToUE(A.Pos, Deg, L, Ro);
	const FBox B = *SM ? (*SM)->GetBoundingBox() : FBox(FVector::ZeroVector, FVector::ZeroVector);
	const FVector C = FTransform(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]), FVector(A.Scale)).TransformPosition(B.GetCenter()) / GameXform::CM;
	const FVector E = B.GetExtent() * A.Scale / GameXform::CM;                  // the model's own axes: the thin one is the door's thickness (unchecked: doors stand upright)
	X.Centre = FVector3f(C.X, -C.Y, C.Z); X.HalfWide = FMath::Max(E.X, E.Y); X.HalfThick = FMath::Min(E.X, E.Y); X.HalfHigh = E.Z; X.bShape = true;
	return true;
}

// How far before a pane the camera crosses: twice the near clip + 1 (game units). The pane must never come nearer than the
// near clip; at 1x (8 units) it was gone for a frame 8.9 units before it, walking into the inn (seen; why not known)
static float PaneMargin() { return 2 * GNearClippingPlane / GameXform::CM + 1; }

FVector3f ADovahWorld::OtherSide(const FDoorway& D, const FVector3f& G, float& Turn) const
{
	const FRef& A = Game.Refs[D.Ref]; const FRef& B = Game.Refs[D.To]; const FDoorway& O = Doorways[D.Other];
	Turn = FMath::Atan2(O.Front.Y, O.Front.X) - FMath::Atan2(-D.Front.Y, -D.Front.X);   // walking in (-Front) = walking out of the other door (+its Front)
	// flat: the same spot in the other doorway, pane to pane (each pane is half the door's thickness + 1 in front of it), plus
	// the near-clip margin the crossing is taken early by: you come out on the pane, not behind it (crossing at the door
	// centres put the camera 30 units back inside the building's own door model for 3 frames: seen walking out of the inn)
	const float Margin = PaneMargin();
	FVector3f To = O.Centre + (G - D.Centre).RotateAngleAxisRad(Turn, FVector3f::UpVector) + O.Front * (D.HalfThick + 1 + O.HalfThick + 1 + Margin);
	To.Z = A.DoorPos[2] + (G.Z - B.DoorPos[2]);                                // height: over the floor spot each door sends you to (B's XTEL is before this door, A's before the other)
	return To + ShiftOf(D.ToSpace);
}

// Live doorway views (author's choice: the one you face, plus any very near so a fast turn shows no lag; full screen sharpness).
// Each pane: the doorway's size, just in front of the door's box (so the doorway card some buildings have sits behind it:
// Inn01.nif shape 7), showing a capture from the matching camera spot behind the other door, clipped at that door.
// Each view has the look of the space it shows (SpaceLook, FogParams). Unchecked (to tune by eye): HDR scene colour shown unlit.
// The camera as it will be drawn this frame: its spot now plus this frame's step (the player moves after this actor ticks;
// ticking after the movement forms a cycle: the player stands on this actor's parts). The camera manager's copy is last
// frame's: the views lagged one frame behind and the camera went one frame past the pane (seen).
FVector EyeAt(ACharacter* Pawn) { const UCameraComponent* C = Pawn->FindComponentByClass<UCameraComponent>(); return (C ? C->GetComponentLocation() : Pawn->GetPawnViewLocation()) + Pawn->GetVelocity() * Pawn->GetWorld()->GetDeltaSeconds(); }

void ADovahWorld::UpdateViews(ACharacter* Pawn)
{
	APlayerCameraManager* Cam = UGameplayStatics::GetPlayerCameraManager(this, 0);
	FVector2D Screen(1920, 1080); if (GEngine && GEngine->GameViewport) GEngine->GameViewport->GetViewportSize(Screen);
	if (!Cam || Screen.X < 16) return;
	const FVector Eye = EyeAt(Pawn); const FRotator Turned = Pawn->GetViewRotation(); const FVector Look = Turned.Vector();
	const FVector3f G = FVector3f(Eye.X, -Eye.Y, Eye.Z) / GameXform::CM - ShiftOf(PlayerIn);
	constexpr float VeryNear = 300;                                              // "very close" (author's choice), game units
	TArray<int32> Want; int32 Facing = INDEX_NONE; float BestDot = FMath::Cos(FMath::DegreesToRadians(Cam->GetFOVAngle() * 0.5f + 10));
	for (int32 i = 0; i < Doorways.Num(); ++i)
	{
		const FDoorway& D = Doorways[i];
		if (D.Space != PlayerIn || !D.bShape || D.Other == INDEX_NONE || !Doorways[D.Other].bShape || (D.ToSpace && !Built(D.ToSpace))) continue;
		const FVector3f Off = G - D.Centre;
		if (FVector3f::DotProduct(Off, D.Front) <= 0 || Off.SizeSquared() > 1000.f * 1000.f) continue;   // only from the door's near side
		if (Off.Size() < VeryNear) { Want.Add(i); continue; }
		const FVector To = FVector(D.Centre.X, -D.Centre.Y, D.Centre.Z) * GameXform::CM + FVector(ShiftOf(PlayerIn).X, -ShiftOf(PlayerIn).Y, ShiftOf(PlayerIn).Z) * GameXform::CM - Eye;
		const float Dot = FVector::DotProduct(To.GetSafeNormal(), Look);
		if (Dot > BestDot) { BestDot = Dot; Facing = i; }
	}
	if (Facing != INDEX_NONE) Want.AddUnique(Facing);
	if (Want.Num() > 4) Want.SetNum(4);                                         // ponytail: at most 4 live views
	while (Views.Num() < Want.Num())
	{
		FView& V = Views.AddDefaulted_GetRef();
		UTextureRenderTarget2D* Rt = NewObject<UTextureRenderTarget2D>(this);
		Rt->RenderTargetFormat = RTF_RGBA16f; Rt->InitAutoFormat(int32(Screen.X), int32(Screen.Y)); Rt->UpdateResourceImmediate(true);
		ViewTargets.Add(Rt);
		V.Eye = NewObject<USceneCaptureComponent2D>(this);
		V.Eye->TextureTarget = Rt; V.Eye->bCaptureEveryFrame = false; V.Eye->bEnableClipPlane = true;
		V.Eye->CaptureSource = SCS_SceneColorSceneDepth;                             // alpha = depth, for the fog of a view into an interior
		V.Eye->bAlwaysPersistRenderingState = true;                                 // its own render state: without it the sun cast no shadows in the view (too bright next to the real side: seen)
		{                                                                            // fixed exposure: the copied scene colour keeps the capture's own exposure, and its auto
			FPostProcessSettings& Ex = V.Eye->PostProcessSettings;                     // exposure swung run to run (doorway near black 1/255 vs bright 145/255: seen). Knob DK_VIEW_EXPOSURE = bias
			Ex.bOverride_AutoExposureMethod = Ex.bOverride_AutoExposureBias = Ex.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
			Ex.AutoExposureMethod = AEM_Manual; Ex.AutoExposureBias = Knob(TEXT("DK_VIEW_EXPOSURE"), 0); Ex.AutoExposureApplyPhysicalCameraExposure = false;
		}
		if (Knob(TEXT("DK_VIEW_TAA"), 1) == 0) { V.Eye->ShowFlags.SetTemporalAA(false); V.Eye->ShowFlags.SetAntiAliasing(false); }   // test knob: the view without frame blending
		V.Eye->SetupAttachment(GetRootComponent()); V.Eye->SetAbsolute(true, true, true); V.Eye->RegisterComponent();
		V.Pane = NewObject<UStaticMeshComponent>(this);
		V.Pane->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")));   // 100 cm square, faces +Z
		UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(LoadObject<UMaterialInterface>(nullptr, DovahLooks::PortalPath), this);
		MI->SetTextureParameterValue(TEXT("View"), Rt); V.Pane->SetMaterial(0, MI);
		V.Pane->SetCollisionEnabled(ECollisionEnabled::NoCollision); V.Pane->SetCastShadow(false); V.Pane->SetMobility(EComponentMobility::Movable);
		V.Pane->SetupAttachment(GetRootComponent()); V.Pane->SetAbsolute(true, true, true); V.Pane->RegisterComponent();
		for (FView& W : Views) for (FView& X : Views) if (X.Pane && W.Eye) W.Eye->HideComponent(X.Pane);   // no view sees a pane
		UE_LOG(LogDovahWorld, Display, TEXT("doorway views: %d made (%.0f x %.0f)"), Views.Num(), Screen.X, Screen.Y);
	}
	const FVector3f Sh = ShiftOf(PlayerIn);
	for (int32 v = 0; v < Views.Num(); ++v)
	{
		FView& V = Views[v];
		const int32 Was = V.Door; V.Door = v < Want.Num() ? Want[v] : INDEX_NONE;
		V.Pane->SetVisibility(V.Door != INDEX_NONE); V.Eye->bCaptureEveryFrame = V.Door != INDEX_NONE;
		if (V.Door == INDEX_NONE) continue;
		const FDoorway& D = Doorways[V.Door]; const FDoorway& O = Doorways[D.Other];
		if (Was != V.Door)
		{
			const FInterior* In = D.ToSpace ? Interiors.Find(D.ToSpace) : nullptr;
			SpaceLook(D.ToSpace, V.Eye->ShowFlags, V.Eye->PostProcessSettings); V.Eye->PostProcessBlendWeight = 1;
			FogParams(Cast<UMaterialInstanceDynamic>(V.Pane->GetMaterial(0)), In ? &In->Light : nullptr, false);
			UE_LOG(LogDovahWorld, Display, TEXT("doorway view %d: door %08X shows %s, lit %s"), v, D.Ref, D.ToSpace ? *Game.Records.FindRef(D.ToSpace).Edid : TEXT("the open world"),
				In ? TEXT("as inside (its XCLL: no sun/sky/height fog, ambient cube, its fog)") : TEXT("as outside (sun, sky light, height fog)"));
		}
		const FVector3f P = D.Centre + D.Front * (D.HalfThick + 1) + Sh;
		const FVector N(D.Front.X, -D.Front.Y, 0);
		V.Pane->SetWorldLocationAndRotation(FVector(P.X, -P.Y, P.Z) * GameXform::CM, FRotationMatrix::MakeFromZX(N, FVector::UpVector).Rotator());
		V.Pane->SetWorldScale3D(FVector(D.HalfHigh * 2 * GameXform::CM / 100, D.HalfWide * 2 * GameXform::CM / 100, 1));
		float Turn; const FVector3f E = OtherSide(D, G, Turn);
		V.Eye->SetWorldLocationAndRotation(FVector(E.X, -E.Y, E.Z) * GameXform::CM, Turned + FRotator(0, -FMath::RadiansToDegrees(Turn), 0));
		V.Eye->FOVAngle = Cam->GetFOVAngle();
		const FVector3f Oc = O.Centre + O.Front * (O.HalfThick + 1) + ShiftOf(D.ToSpace);   // where that side's pane sits: the doorway card behind it is cut too (it filled the view for a frame at the crossing: seen)
		V.Eye->ClipPlaneBase = FVector(Oc.X, -Oc.Y, Oc.Z) * GameXform::CM; V.Eye->ClipPlaneNormal = FVector(O.Front.X, -O.Front.Y, 0);
	}
	const bool bProbe = Knob(TEXT("DK_VIEW_PROBE"), 0) != 0;                      // test knob: once a second, read view 0 back and count broken pixels
	if (bProbe && Views.Num() && Views[0].Door != INDEX_NONE && FPlatformTime::Seconds() > NextProbe)
	{
		NextProbe = FPlatformTime::Seconds() + 1;
		TArray<FFloat16Color> Px;
		if (FTextureRenderTargetResource* R = ViewTargets[0]->GameThread_GetRenderTargetResource()) R->ReadFloat16Pixels(Px);
		int32 Nan = 0, Inf = 0, Neg = 0, Black = 0; float Max = 0; double Sum = 0; FIntRect Bad(INT_MAX, INT_MAX, -1, -1); const int32 W = ViewTargets[0]->SizeX;
		for (int32 i = 0; i < Px.Num(); ++i)
		{
			const FLinearColor C = Px[i].GetFloats();
			const bool bNan = FMath::IsNaN(C.R) || FMath::IsNaN(C.G) || FMath::IsNaN(C.B), bInf = !bNan && (!FMath::IsFinite(C.R) || !FMath::IsFinite(C.G) || !FMath::IsFinite(C.B));
			Nan += bNan; Inf += bInf; Neg += !bNan && (C.R < 0 || C.G < 0 || C.B < 0);
			if (bNan || bInf) { Bad.Min.X = FMath::Min(Bad.Min.X, i % W); Bad.Min.Y = FMath::Min(Bad.Min.Y, i / W); Bad.Max.X = FMath::Max(Bad.Max.X, i % W); Bad.Max.Y = FMath::Max(Bad.Max.Y, i / W); continue; }
			const float L = (C.R + C.G + C.B) / 3; Black += L <= 0; Max = FMath::Max(Max, L); Sum += L;
		}
		UE_LOG(LogDovahWorld, Display, TEXT("view probe: door %08X, %d pixels: NaN %d, inf %d, negative %d, black %d, mean %.4f, max %.2f, broken box %d,%d..%d,%d"), Doorways[Views[0].Door].Ref, Px.Num(), Nan, Inf, Neg, Black,
			Px.Num() ? Sum / Px.Num() : 0, Max, Bad.Min.X, Bad.Min.Y, Bad.Max.X, Bad.Max.Y);
	}
	uint32 Show = PlayerIn;                                                      // the side light: the player's interior, else the first view's
	if (!Show) for (const FView& V : Views) if (V.Door != INDEX_NONE && Doorways[V.Door].ToSpace) { Show = Doorways[V.Door].ToSpace; break; }
	if (Show != SideLitFor) SideLight(Show);
}

// Doorways near the player: the other side is built within 1,000 units (author's choice); crossing the door's line (front to back,
// inside the door model's width and height) moves the player to the other side: the same offset from the spot that side's
// door sends you to, turned so walking in = walking out of the other door; facing and speed turned the same way.
// Unchecked: the doorway is the door model's box (not the frame's opening); its line runs through the box centre.
bool GUseDoor = false;                                                  // DK_AUTOWALK presses E for the player

void ADovahWorld::Doorway(ACharacter* Pawn, const FVector& Here)
{
	NearDoors.Reset();
	const FVector3f G = FVector3f(Here.X, -Here.Y, Here.Z) / GameXform::CM - ShiftOf(PlayerIn);   // game units, in the player's space
	APlayerCameraManager* Cm = UGameplayStatics::GetPlayerCameraManager(this, 0);
	const FVector Ec = EyeAt(Pawn);
	const FVector3f E = FVector3f(Ec.X, -Ec.Y, Ec.Z) / GameXform::CM - ShiftOf(PlayerIn);    // the camera, game units
	const float Margin = PaneMargin();
	const bool bPortals = Knob(TEXT("DK_PORTALS"), 0) != 0;
	DoorCooldown -= GetWorld()->GetDeltaSeconds();
	for (FDoorway& D : Doorways)
	{
		if (D.Space != PlayerIn || FVector2f::DistSquared(FVector2f(G), FVector2f(Game.Refs[D.Ref].Pos[0], Game.Refs[D.Ref].Pos[1])) > 1000.f * 1000.f) { D.Side = D.EyeSide = 0; continue; }
		if (D.ToSpace) NearDoors.Add(D.ToSpace);
		if (!bPortals) { DoorShape(D); continue; }                                 // its box: for E and DK_AUTOWALK
		if (!DoorShape(D) || D.Other == INDEX_NONE || !DoorShape(Doorways[D.Other])) continue;
		const FVector3f Off = G - D.Centre;
		const float Side = FVector3f::DotProduct(Off, D.Front), Across = FMath::Abs(Off.X * -D.Front.Y + Off.Y * D.Front.X);
		// Portal 2 way: through the moment the camera reaches the pane (UpdateViews puts it half the door's thickness + 1 in
		// front of the door), so the picture on it never gets cut by the near clip or left behind the camera (author's choice: the
		// crossing moment looked wrong)
		const FVector3f Eo = E - D.Centre;
		const float EyeSide = FVector3f::DotProduct(Eo, D.Front) - (D.HalfThick + 1), EyeAcross = FMath::Abs(Eo.X * -D.Front.Y + Eo.Y * D.Front.X);
		const bool bEye = D.EyeSide > Margin && EyeSide <= Margin && EyeAcross <= D.HalfWide && FMath::Abs(Eo.Z) <= D.HalfHigh;
		D.EyeSide = EyeSide;
		// through: the centre passes the line, or the body touches it while walking in (buildings close their own doorways
		// with collision just behind the door: seen at FarmIntInnWallEntrance01, 24 units behind the inn's inside door)
		const FVector Acc = Pawn->GetCharacterMovement()->GetCurrentAcceleration();
		const bool bIn = !Acc.IsNearlyZero() && FVector3f::DotProduct(FVector3f(Acc.X, -Acc.Y, 0).GetSafeNormal(), D.Front) < -0.3f;
		const float Body = Pawn->GetCapsuleComponent()->GetScaledCapsuleRadius() / GameXform::CM + 5;
		const bool bCross = Across <= D.HalfWide && FMath::Abs(Off.Z) <= D.HalfHigh + 100 &&   // feet may be up to 100 under the box centre's reach (unchecked)
			((D.Side > 0 && Side <= 0) || (bIn && Side <= Body && Side > -Body)) || bEye;
		if ((FMath::Abs(Side) < 60 && D.Side != 0 && (D.Side > 0) != (Side > 0)) || bCross)   // check: every line crossing, taken or not
			UE_LOG(LogDovahWorld, Display, TEXT("doorway %08X: line reached %s, across %.0f of %.0f, height %.0f of %.0f -> %s"), D.Ref, Side <= 0 ? TEXT("front to back") : TEXT("back to front"), Across, D.HalfWide, Off.Z, D.HalfHigh, bCross ? TEXT("through") : TEXT("not through"));
		D.Side = Side;
		if (!bCross || DoorCooldown > 0 || D.Other == INDEX_NONE) continue;
		const FString Where = D.ToSpace ? Game.Records.FindRef(D.ToSpace).Edid : TEXT("the open world");
		if (D.ToSpace && !Built(D.ToSpace)) { UE_LOG(LogDovahWorld, Display, TEXT("doorway %08X: %s not built yet, not crossed"), D.Ref, *Where); continue; }
		float Turn;
		FVector3f To = OtherSide(D, G, Turn);
		const float Yaw = -FMath::RadiansToDegrees(Turn);                         // UE yaw (y mirrored)
		// feet: the same height over the floor on both sides (traced), else over the doors' floor spots (OtherSide)
		auto Floor = [&](const FVector3f& At, float& Z)                            // game units
		{
			FHitResult Hit; FCollisionQueryParams Q; Q.AddIgnoredActor(Pawn);
			const FVector P = FVector(At.X, -At.Y, At.Z) * GameXform::CM;
			if (!GetWorld()->LineTraceSingleByChannel(Hit, P + FVector(0, 0, 100), P - FVector(0, 0, 400), ECC_Visibility, Q)) return false;
			Z = Hit.ImpactPoint.Z / GameXform::CM; return true;
		};
		const FVector3f Here = G + ShiftOf(PlayerIn);
		float FHere, FThere;
		if (Floor(Here, FHere) && Floor(To, FThere))
		{
			UE_LOG(LogDovahWorld, Display, TEXT("doorway %08X: feet %.1f over the floor here; door spots put them %.1f over the floor there -> kept %.1f"), D.Ref, Here.Z - FHere, To.Z - FThere, Here.Z - FHere);
			To.Z = FThere + (Here.Z - FHere);
		}
		const uint32 From = PlayerIn;
		Pawn->SetActorLocation(FVector(To.X, -To.Y, To.Z) * GameXform::CM, false, nullptr, ETeleportType::TeleportPhysics);
		if (Cm) Cm->SetGameCameraCutThisFrame();                                   // a cut: the frame smoothing must not mix in the last frame from the other space (one broken frame: seen)
		Pawn->GetCharacterMovement()->Velocity = Pawn->GetCharacterMovement()->Velocity.RotateAngleAxis(Yaw, FVector::UpVector);
		if (AController* Pc = Pawn->GetController()) Pc->SetControlRotation(Pc->GetControlRotation() + FRotator(0, Yaw, 0));
		if (Cm) Cm->UpdateCamera(0.f);                                             // the camera follows now, not next frame (one frame from the old spot with the new look: seen)
		PlayerIn = D.ToSpace; DoorCooldown = 0.5f;
		for (FDoorway& X : Doorways) X.Side = X.EyeSide = 0;
		UE_LOG(LogDovahWorld, Display, TEXT("doorway %08X: player walked from %s into %s (door %08X), turned %.0f degrees, now at game %.0f %.0f %.0f"), D.Ref,
			From ? *Game.Records.FindRef(From).Edid : TEXT("the open world"), *Where, D.To, Yaw, To.X - ShiftOf(D.ToSpace).X, To.Y - ShiftOf(D.ToSpace).Y, To.Z - ShiftOf(D.ToSpace).Z);
		return;
	}
	if (bPortals) return;
	// The game's way: Activate (E) on the load door you look at (within reach) puts you on that door's own XTEL spot, facing its turn
	APlayerController* Pc = Cast<APlayerController>(Pawn->GetController());
	bool bKey = false;                                                             // the game's Activate key (controlmap.txt, GameKeys), else E
	if (Pc && Pc->PlayerInput) { const TArray<FInputActionKeyMapping>& Ks = Pc->PlayerInput->GetKeysForAction(TEXT("DkG_Activate")); for (const FInputActionKeyMapping& K : Ks) bKey |= Pc->WasInputKeyJustPressed(K.Key); if (Ks.IsEmpty()) bKey = Pc->WasInputKeyJustPressed(EKeys::E); }
	const bool bUse = GUseDoor || bKey; GUseDoor = false;
	// Load door hold (OpenSky object-animation.md / interaction.md): the door plays its Open sequence, the move waits fTeleportDoorActivateDelayTimer
	// (0.6 s, capped by the sequence's length), then the cover goes up; the door is never kept open (its sequence is dropped on the move).
	// DK_DOOR_HOLD=0: the old way (move at once, door stays shut). The hold's length is our reading of the setting (unchecked).
	static int32 HeldDoor = INDEX_NONE; static double HeldUntil = 0;
	const double NowS = FPlatformTime::Seconds();
	const FDoorway* Best = nullptr;
	if (HeldDoor != INDEX_NONE)
	{
		if (!Doorways.IsValidIndex(HeldDoor) || Doorways[HeldDoor].Space != PlayerIn) { HeldDoor = INDEX_NONE; return; }
		if (NowS < HeldUntil) return;
		Best = &Doorways[HeldDoor]; HeldDoor = INDEX_NONE;
		RefSeqs.Remove(Best->Ref);                                                  // shut again behind the cover
	}
	else
	{
	if (!bUse || DoorCooldown > 0) return;
	const float UseReach = Knob(TEXT("DK_USE_REACH"), 180);                           // game units = the game's fActivatePickLength:Interface (measured in the real game with getini: 180)
	const FVector3f Look = FVector3f(Pawn->GetViewRotation().Vector() * FVector(1, -1, 1));
	float BestDot = FMath::Cos(FMath::DegreesToRadians(30.f));
	for (FDoorway& D : Doorways)
	{
		if (D.Space != PlayerIn || !DoorShape(D)) continue;
		const FVector3f To = D.Centre - E;
		if (To.Size() > UseReach + D.HalfThick) continue;
		const float Dot = FVector3f::DotProduct(To.GetSafeNormal(), Look);
		if (Dot > BestDot) { BestDot = Dot; Best = &D; }
	}
	if (!Best) { UE_LOG(LogDovahWorld, Display, TEXT("use: no load door within %.0f units in front"), UseReach); return; }
	const FString Where = Best->ToSpace ? Game.Records.FindRef(Best->ToSpace).Edid : TEXT("the open world");
	if (Best->ToSpace && !Built(Best->ToSpace)) { UE_LOG(LogDovahWorld, Display, TEXT("use: door %08X: %s not built yet"), Best->Ref, *Where); return; }
	if (!LockGate(Best->Ref)) { DoorCooldown = 0.5f; return; }   // key, notice or lockpicking (DovahPlayer.cpp); a picked load door needs a second press
	if (Knob(TEXT("DK_DOOR_HOLD"), 1) != 0 && PlaySeq(Best->Ref, TEXT("Open")))
	{
		const int32* Pi = PlacedIndex.Find(Best->Ref);
		const TSharedPtr<FNif> Nf = Pi && PlacedModel.IsValidIndex(*Pi) ? AnimsOf.FindRef(PlacedModel[*Pi]) : nullptr;
		const float Len = Nf ? Nf->SeqLength(TEXT("Open")) : 0.f;
		const float Hold = Gf(TEXT("fTeleportDoorActivateDelayTimer"), 0.6f);
		HeldDoor = int32(Best - Doorways.GetData()); HeldUntil = NowS + (Len > 0 ? FMath::Min(Hold, Len) : Hold);
		UseSound(Best->Ref, false, Pawn->GetActorLocation());                     // the open sound as the door starts to move
		DoorCooldown = 0.5f + Hold;
		UE_LOG(LogDovahWorld, Display, TEXT("use: door %08X: Open sequence (%.2f s), move in %.2f s"), Best->Ref, Len, float(HeldUntil - NowS));
		return;
	}
	UseSound(Best->Ref, false, Pawn->GetActorLocation());                         // the door's open sound where the player stands (DovahFx.cpp UseSound)
	}
	const FString Where = Best->ToSpace ? Game.Records.FindRef(Best->ToSpace).Edid : TEXT("the open world");
	if (Best->ToSpace && !Built(Best->ToSpace)) { UE_LOG(LogDovahWorld, Display, TEXT("use: door %08X: %s not built yet"), Best->Ref, *Where); return; }
	const FRef& A = Game.Refs[Best->Ref];
	const FVector3f Sh = ShiftOf(Best->ToSpace);
	const float P[3] = {A.DoorPos[0] + Sh.X, A.DoorPos[1] + Sh.Y, A.DoorPos[2] + Sh.Z};
	const double Deg[3] = {FMath::RadiansToDegrees(A.DoorRot[0]), FMath::RadiansToDegrees(A.DoorRot[1]), FMath::RadiansToDegrees(A.DoorRot[2])};
	double L[3], Ro[3]; GameXform::ToUE(P, Deg, L, Ro);
	const uint32 From = PlayerIn;
	Pawn->SetActorLocation(FVector(L[0], L[1], L[2] + Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2), false, nullptr, ETeleportType::TeleportPhysics);   // feet on the spot
	Cover(false);                                                                  // the loading cover over the move (OpenSky loading-screens.md; DovahHud.cpp): world paused, 1.5 s, 0.4 s fade
	UseSound(Best->Ref, true, Pawn->GetActorLocation());                          // the close sound on arrival (OpenSky world-sfx.md: "closed" just before the new scene)
	Pawn->GetCharacterMovement()->Velocity = FVector::ZeroVector;
	if (Pc) Pc->SetControlRotation(FRotator(0, Ro[1], 0));
	if (Cm) { Cm->SetGameCameraCutThisFrame(); Cm->UpdateCamera(0.f); }
	PlayerIn = Best->ToSpace; DoorCooldown = 0.5f;
	UE_LOG(LogDovahWorld, Display, TEXT("use: door %08X: player went from %s into %s, at game %.0f %.0f %.0f"), Best->Ref, From ? *Game.Records.FindRef(From).Edid : TEXT("the open world"), *Where, A.DoorPos[0], A.DoorPos[1], A.DoorPos[2]);
}

FString ADovahWorld::WantWeather() const { return CmpWeather.IsEmpty() ? KnobText(TEXT("DK_WEATHER")) : CmpWeather; }

// Flicker and pulse as far as the data says (LIGH DATA flicker period, intensity and movement amplitude). Unchecked: flicker =
// smooth noise, pulse = sine, period = the stored number in seconds (xEdit shows it / 100), slow = twice the period, movement
// in game units round the light's spot. XEMI region lights take the weather's Sunlight colour now (unchecked rule).
void ADovahWorld::TickLights(float Dt)
{
	const float T = GetWorld()->GetTimeSeconds(), CM = GameXform::CM;
	const uint32 Fl = GameFiles::LightFlicker | GameFiles::LightFlickerSlow, Pu = GameFiles::LightPulse | GameFiles::LightPulseSlow;
	for (int32 i = LiveLights.Num() - 1; i >= 0; --i)
	{
		FLiveLight& V = LiveLights[i];
		UPointLightComponent* P = V.L.Get();
		if (!P) { LiveLights.RemoveAtSwap(i); continue; }
		if (V.bRegion && SunColor != FLinearColor::Black && !P->GetLightColor().Equals(SunColor, 0.002f)) P->SetLightColor(SunColor);
		const uint32 F = V.Li.Flags;
		if (!(F & (Fl | Pu))) continue;
		const float X = T / (FMath::Max(V.Li.FlickerPeriod, 0.01f) * (F & (GameFiles::LightFlickerSlow | GameFiles::LightPulseSlow) ? 2 : 1)) + V.Seed;
		const bool bPulse = !(F & Fl);
		P->SetIntensity(V.Base * FMath::Max(0.f, 1 + V.Li.FlickerIntensity * (bPulse ? FMath::Sin(UE_TWO_PI * X) : FMath::PerlinNoise1D(X))));
		if (!bPulse && V.Li.FlickerMove > 0) P->SetWorldLocation(V.At + FVector(FMath::PerlinNoise1D(X + 31.7f), FMath::PerlinNoise1D(X + 57.3f), FMath::PerlinNoise1D(X + 91.1f)) * V.Li.FlickerMove * CM);
	}
}

