// Precipitation.cpp: rain, snow, lightning flashes and thunder from the weather (part of ADovahWorld; see DovahWorldParts.h).
// Rules: OpenSky rendering/precipitation.md, rendering/game-world-effects.md "Rain and snow", formats/environment-shading.md SPGD,
// formats/weather.md WTHR DATA / SNAM. Knob DK_PRECIP=0: all of it off.
#include "DovahWorldParts.h"

namespace
{
	// SPGD DATA, field order as xEdit lists it (OpenSky environment-shading.md). Unproven: DumpRefs does not check SPGD yet.
	struct FSpgd { float Fall = 0, Spin = 0, SizeX = 1, SizeY = 1, OffMin = 0, OffMax = 0, SpinRange = 0, Density = 1; uint32 Cols = 1, Rows = 1, Type = 0, Box = 4096; FString Icon; bool bOk = false; };
	bool ReadSpgd(const FRecordInfo& R, FSpgd& O)
	{
		GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			if (S == TEXT("DATA") && L >= 40)
			{
				FMemory::Memcpy(&O.Fall, P, 4); FMemory::Memcpy(&O.Spin, P + 4, 4); FMemory::Memcpy(&O.SizeX, P + 8, 4); FMemory::Memcpy(&O.SizeY, P + 12, 4);
				FMemory::Memcpy(&O.OffMin, P + 16, 4); FMemory::Memcpy(&O.OffMax, P + 20, 4); FMemory::Memcpy(&O.SpinRange, P + 24, 4);
				FMemory::Memcpy(&O.Cols, P + 28, 4); FMemory::Memcpy(&O.Rows, P + 32, 4); FMemory::Memcpy(&O.Type, P + 36, 4);
				if (L >= 48) { FMemory::Memcpy(&O.Box, P + 40, 4); FMemory::Memcpy(&O.Density, P + 44, 4); }   // SE only (40-byte records keep 4096 / 1)
				O.bOk = true;
			}
			else if (S == TEXT("ICON") && L > 1) O.Icon = FString(UTF8_TO_TCHAR(reinterpret_cast<const ANSICHAR*>(P)));
		});
		if (O.Density <= 0) O.Density = 1;                                          // 0 counts as 1 (OpenSky game-world-effects.md)
		O.Cols = FMath::Clamp<uint32>(O.Cols, 1, 64); O.Rows = FMath::Clamp<uint32>(O.Rows, 1, 64);
		if (O.Box < 64 || O.Box > 65536) O.Box = 4096;
		return O.bOk;
	}

	// One falling volume: the drops of one SPGD, a fixed set of spots in a box that scrolls with time and wraps round the camera
	// (the game draws "a fixed grid of quads that scrolls", game-world-effects.md; 1000 on a jittered 10x10x10 grid, here x density).
	struct FVolume
	{
		TWeakObjectPtr<UInstancedStaticMeshComponent> Draw; uint32 Spgd = 0; FSpgd S; float Want = 0;
		TArray<FVector> Seed; TArray<float> Angle; TArray<FVector4f> Frame; int32 Shown = -1; double DataAt = 0;
	};
	struct FPrecipState
	{
		TWeakObjectPtr<ADovahWorld> Owner;
		FVolume Vol[2];
		TWeakObjectPtr<UDirectionalLightComponent> Flash;
		TMap<uint32, TWeakObjectPtr<UAudioComponent>> Loops;                   // SNDR -> its playing precipitation loop
		double NextBolt = -1, BoltAt = -100, ThunderAt = -1, RoofAt = 0; bool bRoof = false; uint32 ThunderSnd = 0;
	};
	FPrecipState GP;

	// A weather's share of rain / thunder during a fade. Begin fade in / end fade out: WTHR DATA bytes 6-7 (rain), 8-9 (thunder) / 255
	// (xEdit names), read as fractions of the fade: the new weather's starts at "begin", the old one's is gone at "end". Own reading, unchecked.
	float FadeIn(float Fade, uint8 Begin) { const float B = Begin / 255.f; return B >= 1 ? float(Fade >= 1) : FMath::Clamp((Fade - B) / (1 - B), 0.f, 1.f); }
	float FadeOut(float Fade, uint8 End) { const float E = End / 255.f; return E <= 0 ? 0.f : FMath::Clamp(1 - Fade / E, 0.f, 1.f); }
	bool Wet(const FWeather& W) { return W.DataSize >= 12 && (W.Data[11] & 0x0C) != 0; }   // classification 0x04 rainy, 0x08 snow (OpenSky weather.md; unproven)
	uint32 SoundOf(const FGameData& G, const FWeather& W, uint32 Type)          // the weather's SNAM sound of that type (SOUN -> its SNDR), 0 = none
	{
		for (const TPair<uint32, uint32>& S : W.Sounds) if (S.Value == Type) { const FSound* So = G.Sounds.Find(S.Key); return So && So->Sig == TEXT("SOUN") ? So->Descriptor : S.Key; }
		return 0;
	}
}

void ADovahWorld::TickPrecip(float Dt)
{
	if (GP.Owner.Get() != this) { GP = FPrecipState(); GP.Owner = this; }    // a new play session: start clean
	const bool bOn = Knob(TEXT("DK_PRECIP"), 1) != 0;
	APlayerCameraManager* Cm = UGameplayStatics::GetPlayerCameraManager(this, 0);
	if (!Cm) return;
	const FVector Eye = Cm->GetCameraLocation();
	const FRotationMatrix Cam(Cm->GetCameraRotation());
	const FVector Fwd = Cam.GetUnitAxis(EAxis::X), Right = Cam.GetUnitAxis(EAxis::Y), Up = Cam.GetUnitAxis(EAxis::Z);
	const double Now = GetWorld()->GetTimeSeconds();
	const float CM = GameXform::CM;

	// Roof: one ray up from the camera, 4,096 units, through the loaded collision; a hit clears the volume (OpenSky precipitation.md,
	// its fallback when there is no occlusion depth view). Inside an interior (LitFor) nothing falls.
	if (Now >= GP.RoofAt)
	{
		GP.RoofAt = Now + 0.25; FHitResult H; FCollisionQueryParams Q(TEXT("PrecipRoof"), false); Q.AddIgnoredActor(UGameplayStatics::GetPlayerPawn(this, 0));
		GP.bRoof = GetWorld()->LineTraceSingleByChannel(H, Eye, Eye + FVector(0, 0, 4096 * CM), ECC_Visibility, Q);
	}
	const bool bOut = bOn && WeatherId && LitFor == 0 && !GP.bRoof;

	// The two weathers of a fade, each with its share (WeatherFade 0..1, TickSky).
	const FWeather* Ws[2] = {&Wthr, &WthrFrom};
	const float Rain[2] = {Wet(Wthr) && Wthr.Precip ? (WeatherFade < 1 ? FadeIn(WeatherFade, Wthr.Data[6]) : 1.f) : 0.f, WeatherFade < 1 && Wet(WthrFrom) && WthrFrom.Precip ? FadeOut(WeatherFade, WthrFrom.Data[7]) : 0.f};
	// Thunder: only a weather with a thunder sound (SNAM type 3) flashes. Ours: the frequency byte alone is set in clear weathers too (unchecked).
	auto Storm = [&](const FWeather& Wx) { return Wx.DataSize >= 15 && Wx.Data[10] && SoundOf(Game, Wx, 3); };
	const float Thunder[2] = {Storm(Wthr) ? (WeatherFade < 1 ? FadeIn(WeatherFade, Wthr.Data[8]) : 1.f) : 0.f, WeatherFade < 1 && Storm(WthrFrom) ? FadeOut(WeatherFade, WthrFrom.Data[9]) : 0.f};

	// Volumes: slot per SPGD; the same SPGD in both weathers adds up (one volume).
	// A script's ShaderParticleGeometry.Apply (state "particle_geometry" on the player, DovahNatives) falls at full share on top
	// (ponytail: no fade-in time; the Papyrus call's fade argument is not kept by the native yet).
	uint32 Script = 0;
	if (Quests) if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{PlayerRef, -1})) if (const FPapVal* Pg = St->Find(TEXT("particle_geometry"))) Script = Pg->O.Form;
	const TPair<uint32, float> Wanted[3] = {{Script, Script ? 1.f : 0.f}, {Ws[0]->Precip, Rain[0]}, {Ws[1]->Precip, Rain[1]}};
	for (FVolume& V : GP.Vol) V.Want = 0;
	for (int32 w = 0; w < 3; ++w)
	{
		const uint32 Id = Wanted[w].Key; if (!Id || Wanted[w].Value <= 0) continue;
		FVolume* V = GP.Vol[0].Spgd == Id ? &GP.Vol[0] : GP.Vol[1].Spgd == Id ? &GP.Vol[1] : nullptr;
		if (!V) V = GP.Vol[0].Want <= 0 && (w == 2 || GP.Vol[0].Spgd != Wanted[2].Key) ? &GP.Vol[0] : GP.Vol[1].Want <= 0 ? &GP.Vol[1] : nullptr;
		if (!V) continue;                                                        // a third SPGD at once: not drawn (two volumes)
		if (V->Spgd != Id) { UInstancedStaticMeshComponent* Keep = V->Draw.Get(); *V = FVolume(); V->Draw = Keep; V->Spgd = Id; const FRecordInfo* R = Game.Records.Find(Id); if (!R || !ReadSpgd(*R, V->S)) UE_LOG(LogDovahWorld, Display, TEXT("precip: SPGD %08X not read"), Id); }
		V->Want = FMath::Min(1.f, V->Want + Wanted[w].Value);
	}
	const float Dens = Knob(TEXT("DK_PRECIP_DENSITY"), 1), SizeK = Knob(TEXT("DK_PRECIP_SIZE"), 1), WindK = Knob(TEXT("DK_PRECIP_WIND"), 0.5f);
	// Wind: WTHR DATA 0 speed / 255, 17 direction / 255 x 360 deg (xEdit names). The push (speed x fall x DK_PRECIP_WIND) and the
	// direction's zero / turn sense are our own choices, unchecked.
	const float WSpd = Wthr.DataSize >= 18 ? Wthr.Data[0] / 255.f : 0, WDir = Wthr.DataSize >= 18 ? FMath::DegreesToRadians(Wthr.Data[17] / 255.f * 360.f) : 0;
	const FVector WindDir(FMath::Sin(WDir), -FMath::Cos(WDir), 0);                // game +y north mirrored to UE
	for (FVolume& V : GP.Vol)
	{
		const bool bDraw = bOut && V.Spgd && V.S.bOk && V.Want > 0;
		const int32 Max = V.S.bOk ? FMath::Clamp(FMath::RoundToInt(1000 * V.S.Density * Dens), 0, 20000) : 0;
		const int32 Count = bDraw ? FMath::Clamp(FMath::RoundToInt(Max * V.Want), 0, Max) : 0;   // density by the weather's share
		UInstancedStaticMeshComponent* D = V.Draw.Get();
		if (!Count) { if (D && V.Shown != 0) { D->ClearInstances(); V.Shown = 0; } continue; }
		const bool bSnow = V.S.Type == 1;                                        // 0 rain, 1 snow (unproven)
		if (!D)
		{
			static UStaticMesh* Quad = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
			FLookChoice L; L.Look = ELook::PSeeThrough;                         // one-sided: each quad faces the camera
			UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, *L.Path());
			if (!Quad || !Parent) continue;
			UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Parent, this);
			D = NewObject<UInstancedStaticMeshComponent>(this);
			D->SetMobility(EComponentMobility::Movable); D->SetStaticMesh(Quad); D->SetMaterial(0, MI); D->SetCollisionEnabled(ECollisionEnabled::NoCollision); D->SetCastShadow(false);
			D->NumCustomDataFloats = 8; D->SetupAttachment(GetRootComponent()); D->SetAbsolute(true, true, true); D->RegisterComponent();
			V.Draw = D; V.Shown = -1;
		}
		if (V.Seed.Num() != Max)                                                 // the SPGD's texture + spots, once per SPGD
		{
			if (UMaterialInstanceDynamic* MI = Cast<UMaterialInstanceDynamic>(D->GetMaterial(0)))
				if (UTexture2D* T = V.S.Icon.IsEmpty() ? nullptr : TextureNow(TexPath(V.S.Icon))) MI->SetTextureParameterValue(TEXT("BaseColor"), T);   // no ICON: the look's default (OpenSky uses a soft smoke one)
			FRandomStream Rng(int32(V.Spgd));
			const int32 G = FMath::Max(1, FMath::CeilToInt(FMath::Pow(float(Max), 1 / 3.f)));   // jittered grid: G per side, up to half a cell off
			const float Cell = 1.f / G;
			TArray<FVector> All; All.Reserve(G * G * G);
			for (int32 i = 0; i < G * G * G; ++i) All.Add(FVector((i % G + 0.5f + Rng.FRandRange(-0.5f, 0.5f)) * Cell, ((i / G) % G + 0.5f + Rng.FRandRange(-0.5f, 0.5f)) * Cell, (i / (G * G) + 0.5f + Rng.FRandRange(-0.5f, 0.5f)) * Cell));
			for (int32 i = All.Num() - 1; i > 0; --i) All.Swap(i, Rng.RandRange(0, i));   // shuffled: a thin fade still spreads over the box
			All.SetNum(Max);
			V.Seed = MoveTemp(All); V.Angle.SetNum(Max); V.Frame.SetNum(Max);
			for (int32 i = 0; i < Max; ++i)
			{
				V.Angle[i] = FMath::DegreesToRadians(Rng.FRandRange(-0.5f, 0.5f) * V.S.SpinRange);
				const int32 F = Rng.RandRange(0, V.S.Cols * V.S.Rows - 1);       // one atlas cell per drop
				V.Frame[i] = FVector4f(1.f / V.S.Cols, 1.f / V.S.Rows, float(F % V.S.Cols) / V.S.Cols, float(F / V.S.Cols) / V.S.Rows);
			}
			V.Shown = -1;
		}
		const double B = V.S.Box * CM;
		const FVector Vel = FVector(0, 0, -FMath::Max(V.S.Fall, 1.f)) * CM + WindDir * (WSpd * V.S.Fall * WindK * (bSnow ? 2.f : 1.f)) * CM;   // snow drifts more (OpenSky's choice)
		const FVector Axis = Vel.GetSafeNormal(), Base = Eye - FVector(B / 2);
		const double T = Now;                                                    // world seconds: the scroll
		const float W = FMath::Max(V.S.SizeX, 0.01f) * 2 * CM * SizeK / 100.f, Len = FMath::Max(V.S.SizeY, 0.01f) * 2 * CM * SizeK / 100.f;   // quad corners at +-size X / Y (game units); the plane is 100 cm
		const FQuat RainRot = FRotationMatrix::MakeFromXZ(Axis, FMath::Abs(FVector::DotProduct(Axis, Fwd)) > 0.99 ? Right : -Fwd).ToQuat();   // looking straight up / down: any side
		TArray<FTransform> Ts; Ts.Reserve(Count);
		for (int32 i = 0; i < Count; ++i)
		{
			FVector P = V.Seed[i] * B + Vel * T - Base;                         // world spot of the scrolled drop, then wrapped into the box round the eye
			P.X -= B * FMath::FloorToDouble(P.X / B); P.Y -= B * FMath::FloorToDouble(P.Y / B); P.Z -= B * FMath::FloorToDouble(P.Z / B);
			P += Base;
			if (FVector::DistSquared(P, Eye) < FMath::Square(30.0)) { Ts.Add(FTransform(FQuat::Identity, P, FVector(0.001))); continue; }   // ours: no drop on the lens
			if (bSnow)
			{
				const float A = V.Angle[i] + FMath::DegreesToRadians(V.S.Spin) * float(T);
				const FVector Ax = Right * FMath::Cos(A) + Up * FMath::Sin(A);
				Ts.Add(FTransform(FRotationMatrix::MakeFromZX(-Fwd, Ax).ToQuat(), P, FVector(W, Len, 1)));
			}
			else Ts.Add(FTransform(RainRot, P, FVector(Len, W, 1)));             // rain: a streak along its fall (length = size Y)
		}
		// Colour: the weather's sunlight now (TickSky), so rain dims at night; alpha DK_PRECIP_ALPHA. Ours, unchecked (the game lights it its own way).
		const FLinearColor C(FMath::Min(SunColor.R, 1.f), FMath::Min(SunColor.G, 1.f), FMath::Min(SunColor.B, 1.f), Knob(TEXT("DK_PRECIP_ALPHA"), bSnow ? 0.9f : 0.5f));
		const float Lift = Knob(TEXT("DK_PRECIP_FLOOR"), 0.15f);
		const FLinearColor Col(FMath::Max(C.R, Lift), FMath::Max(C.G, Lift), FMath::Max(C.B, Lift), C.A);
		const bool bData = V.Shown != Count || Now >= V.DataAt;
		if (V.Shown != Count) { D->ClearInstances(); D->AddInstances(Ts, false, true); V.Shown = Count; }
		else D->BatchUpdateInstancesTransforms(0, Ts, true, true);
		if (bData)
		{
			V.DataAt = Now + 0.5;
			for (int32 i = 0; i < Count; ++i) { const FVector4f& F = V.Frame[i]; const float Dd[8] = {Col.R, Col.G, Col.B, Col.A, F.X, F.Y, F.Z, F.W}; D->SetCustomData(i, TArrayView<const float>(Dd, 8), i == Count - 1); }
		}
	}

	// Sounds: WTHR SNAM (sound, type): type 1 precipitation loops while it falls, its volume x the rain share; type 3 thunder after a flash
	// (OpenSky formats/weather.md; type numbers unproven). Types 0 default / 2 wind: not played yet.
	const bool bSky = bOn && WeatherId && LitFor == 0;                         // under a roof outside: still heard
	TSet<uint32> HeardNow;
	for (int32 w = 0; w < 2 && bSky; ++w)
	{
		const uint32 Id = Rain[w] > 0 ? SoundOf(Game, *Ws[w], 1) : 0;
		if (!Id) continue;
		HeardNow.Add(Id);
		TWeakObjectPtr<UAudioComponent>& L = GP.Loops.FindOrAdd(Id);
		if (!L.IsValid()) { bool bLoop = false; if (UAudioComponent* Ac = MakeSound(Id, Eye, bLoop)) { L = Ac; Ac->Play(); } }
		if (UAudioComponent* Ac = L.Get()) { Ac->SetWorldLocation(Eye); Ac->AdjustVolume(0.1f, FMath::Min(1.f, Rain[w])); }
	}
	for (auto It = GP.Loops.CreateIterator(); It; ++It)
		if (!HeardNow.Contains(It.Key())) { if (UAudioComponent* Ac = It.Value().Get()) Ac->DestroyComponent(); It.RemoveCurrent(); }

	// Lightning: a flash (a shadowless directional light in WTHR DATA 12-14 lightning colour) at random times; mean gap = DATA 10
	// frequency (255 low, 15 high; OpenSky weather.md) x DK_THUNDER_GAP s, longer while the thunder share is small. The gap scale,
	// the flash shape (two quick pulses, 0.35 s) and the thunder delay (0.5-3 s) are our own choices; the game's are not known.
	const float Th = bSky ? FMath::Min(1.f, Thunder[0] + Thunder[1]) : 0;     // under a roof it still flashes (light comes in)
	const FWeather& Tw = Thunder[0] > 0 ? Wthr : WthrFrom;
	GP.ThunderSnd = Th > 0 ? SoundOf(Game, Tw, 3) : 0;
	if (Th > 0)
	{
		const float Gap = FMath::Max(1.f, Tw.Data[10] * Knob(TEXT("DK_THUNDER_GAP"), 0.25f)) / FMath::Max(Th, 0.05f);
		if (GP.NextBolt < 0) GP.NextBolt = Now + FMath::FRandRange(0.5f, 1.5f) * Gap;
		if (Now >= GP.NextBolt) { GP.BoltAt = Now; GP.NextBolt = Now + FMath::FRandRange(0.5f, 1.5f) * Gap; GP.ThunderAt = Now + FMath::FRandRange(0.5f, 3.f); }
	}
	else GP.NextBolt = -1;
	const double Ago = Now - GP.BoltAt;
	const float Pulse = Ago < 0.35 ? (Ago < 0.08 ? 1.f : Ago < 0.15 ? 0.2f : float(1 - (Ago - 0.15) / 0.2)) : 0.f;
	UDirectionalLightComponent* Fl = GP.Flash.Get();
	if (Pulse > 0 && !Fl)
	{
		Fl = NewObject<UDirectionalLightComponent>(this);
		Fl->SetMobility(EComponentMobility::Movable); Fl->SetCastShadows(false); Fl->SetupAttachment(GetRootComponent()); Fl->SetAbsolute(true, true, true); Fl->RegisterComponent();
		GP.Flash = Fl;
	}
	if (Fl)
	{
		Fl->SetVisibility(Pulse > 0);
		if (Pulse > 0)
		{
			if (Ago < Dt * 1.5) Fl->SetWorldRotation(FRotator(-FMath::FRandRange(35.f, 75.f), FMath::FRandRange(0.f, 360.f), 0));   // a new bolt: from a new spot in the sky
			Fl->SetLightColor(FLinearColor(FColor(Tw.Data[12], Tw.Data[13], Tw.Data[14])));
			Fl->SetIntensity(Pulse * Knob(TEXT("DK_LIGHTNING_LUX"), 20));
		}
	}
	if (GP.ThunderAt >= 0 && Now >= GP.ThunderAt)
	{
		GP.ThunderAt = -1; bool bLoop = false;
		if (UAudioComponent* Ac = GP.ThunderSnd ? MakeSound(GP.ThunderSnd, Eye, bLoop) : nullptr) { if (bLoop) Ac->DestroyComponent(); else { Ac->bAutoDestroy = true; Ac->Play(); } }   // a looping thunder SNDR would never end: not played
	}
	static double LogAt = 0;                                                     // check: what falls, every 10 s while it does
	if (Now >= LogAt && (GP.Vol[0].Shown > 0 || GP.Vol[1].Shown > 0 || Th > 0))
	{
		LogAt = Now + 10;
		UE_LOG(LogDovahWorld, Display, TEXT("precip: %s drops %d (SPGD %08X type %u, share %.2f) + %d (SPGD %08X, share %.2f), thunder %.2f, roof %d"), Game.Records.Contains(WeatherId) ? *Game.Records[WeatherId].Edid : TEXT("?"),
			FMath::Max(GP.Vol[0].Shown, 0), GP.Vol[0].Spgd, GP.Vol[0].S.Type, GP.Vol[0].Want, FMath::Max(GP.Vol[1].Shown, 0), GP.Vol[1].Spgd, GP.Vol[1].Want, Th, GP.bRoof ? 1 : 0);
	}
}
