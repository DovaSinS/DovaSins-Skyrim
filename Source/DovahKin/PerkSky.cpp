// PerkSky.cpp: the 3D perk sky behind the skills menu (OpenSky perk-sky.md / skills-menu.md): the dome, every skill's stars and
// lines, and the camera, seen by Unreal's own SceneCapture2D into a render target that the HUD draws under statsmenu.swf.
// Also the AVIF perk tree reader the skills menu shares: grid moves and the tree-parent check before a buy.
// Knob DK_PERK_SKY=0: no sky (the menu over black, stand-in perk name places). DK_PERK_SKY_LIT=1: lit by the scene (default unlit:
// base colour + glow only, as nothing in the menu scene is a known light).
#include "DovahWorldParts.h"

// One perk box of a tree (AVIF, a node runs from its PNAM to the next PNAM). Field list: OpenSky formats/actor-value-information.md
// (xEdit wbRecord AVIF): PNAM FormID, FNAM uint32 parent required, XNAM / YNAM uint32 grid column / row, HNAM / VNAM float offsets,
// SNAM FormID, CNAM uint32 line to that INAM (repeats), INAM uint32 id. Unproven until a DumpRefs AVIF check prints them.
struct FPerkNode { uint32 Perk = 0, Fnam = 0, Index = 0; float Gx = 0, Gy = 0; TArray<uint32> Lines; };
struct FPerkTree { TArray<FPerkNode> Nodes; float Centre = 0; };
static TMap<uint32, FPerkTree> GTrees;   // AVIF FormID -> its tree (read once; plugins do not change while playing)
// The scene. Parts sit on the world actor (the HUD actor is hidden: its parts never draw), 60 km up, game units x GameXform::CM.
static const FVector GSkyAt(0, 0, 6e6);
static TArray<TWeakObjectPtr<UStaticMeshComponent>> GParts;
struct FStarDraw { TWeakObjectPtr<UStaticMeshComponent> C; uint32 Avif = 0, Perk = 0; FVector At; };
static TArray<FStarDraw> GStars;
static TWeakObjectPtr<USceneCaptureComponent2D> GCam; static TWeakObjectPtr<UTextureRenderTarget2D> GRt;   // kept alive by the capture's TextureTarget
static float GClock = 0, GYaw = -1, GSpin = 0, GTree = 0, GOutro = -1; static FVector GLastEye; static FRotator GLastRot;
static const TCHAR* GDome = TEXT("meshes\\interface\\intperkskydome.nif"); static const TCHAR* GStar = TEXT("meshes\\interface\\intperkstars01.nif"); static const TCHAR* GLine = TEXT("meshes\\interface\\intperkline01.nif");


// Everything that reads the world's own state, in one struct (DovahWorld.h / ADovahHud: friend struct FPerkSky).
struct FPerkSky
{

static const FPerkTree& TreeOf(ADovahWorld* W, uint32 Avif)
{
	if (const FPerkTree* T = GTrees.Find(Avif)) return *T;
	FPerkTree& T = GTrees.Add(Avif);
	const FRecordInfo* R = W->Game.Records.Find(Avif); if (!R) return T;
	FPerkNode* N = nullptr;
	auto U32 = [](const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; };
	auto F32 = [](const uint8* P) { float V; FMemory::Memcpy(&V, P, 4); return V; };
	GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("PNAM")) { N = &T.Nodes.AddDefaulted_GetRef(); const uint32 V = L >= 4 ? U32(P) : 0; N->Perk = V ? W->Game.Global(R->Plugin, V) : 0; return; }
		if (!N || L < 4) return;                                                             // CNAM before the first PNAM = the skill category, not a line
		if (S == TEXT("FNAM")) N->Fnam = U32(P); else if (S == TEXT("XNAM")) N->Gx += float(U32(P)); else if (S == TEXT("YNAM")) N->Gy += float(U32(P));
		else if (S == TEXT("HNAM")) N->Gx += F32(P); else if (S == TEXT("VNAM")) N->Gy += F32(P);
		else if (S == TEXT("CNAM")) N->Lines.Add(U32(P)); else if (S == TEXT("INAM")) N->Index = U32(P);
	});
	float Lo = FLT_MAX, Hi = -FLT_MAX;
	for (const FPerkNode& Nd : T.Nodes) if (Nd.Perk) { Lo = FMath::Min(Lo, Nd.Gx); Hi = FMath::Max(Hi, Nd.Gx); }   // the entry node (no perk, INAM 0, XNAM junk) is not a box
	T.Centre = Lo <= Hi ? (Lo + Hi) / 2 : 0;
	return T;
}
static const FPerkNode* NodeOf(const FPerkTree& T, uint32 Perk) { for (const FPerkNode& N : T.Nodes) if (N.Perk == Perk) return &N; return nullptr; }

// The tree-parent rule before a buy (OpenSky character-leveling.md): a box with FNAM set needs one owned parent (a box with a line
// to it); a box under the entry node only has none. Also PERK DATA playable (byte 3 of trait, level, ranks, playable, hidden: unproven).
static bool BuyOk(ADovahWorld* W, uint32 Avif, uint32 Perk)
{
	if (const FRecordInfo* P = W->Game.Records.Find(Perk))
	{
		bool bPlayable = true, bSeen = false;
		GameFiles::ForSub(P->Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("PRKE")) bSeen = true; if (!bSeen && S == TEXT("DATA") && L >= 5) { bSeen = true; bPlayable = D[3] != 0; } });
		if (!bPlayable) return false;
	}
	const FPerkTree& T = TreeOf(W, Avif); const FPerkNode* N = NodeOf(T, Perk);
	if (!N) return false;                                                                    // not in this tree
	if (!N->Fnam || !W->Quests) return true;
	bool bAnyParent = false;
	for (const FPerkNode& Up : T.Nodes) if (Up.Lines.Contains(N->Index))
	{
		if (!Up.Perk) return true;                                                           // under the entry node: no perk needed
		bAnyParent = true; if (PapNatives::PerkRank(*W->Quests, PlayerRef, Up.Perk) > 0) return true;
	}
	return !bAnyParent;
}

// Grid moves (OpenSky skills-menu.md): arrows go to the nearest box that way, sideways distance counted twice. -1 = none that way.
static int32 Move(ADovahWorld* W, uint32 Avif, const TArray<uint32>& Perks, int32 Sel, int32 Dx, int32 Dy)
{
	const FPerkTree& T = TreeOf(W, Avif); const FPerkNode* From = Perks.IsValidIndex(Sel) ? NodeOf(T, Perks[Sel]) : nullptr;
	if (!From) return -1;
	int32 Best = -1; float BestD = FLT_MAX;
	for (int32 i = 0; i < Perks.Num(); ++i) if (const FPerkNode* N = i != Sel ? NodeOf(T, Perks[i]) : nullptr)
	{
		const float Ax = -(N->Gx - From->Gx), Ay = N->Gy - From->Gy;                        // a higher column is drawn further left (perk-sky.md "Layout")
		const float Along = Dx ? Ax * Dx : Ay * Dy, Side = Dx ? FMath::Abs(Ay) : FMath::Abs(Ax);
		if (Along <= 0.01f) continue;
		const float D = Along + 2 * Side; if (D < BestD) { BestD = D; Best = i; }
	}
	return Best;
}

static float Gs(ADovahWorld* W, const TCHAR* Name, float Default) { const float* V = W->Gmsts.Find(Name); return V ? *V : Default; }   // a plugin's value, else the exe default (OpenSky perk-sky.md table)
static FVector Ring(float Deg) { const float A = FMath::DegreesToRadians(Deg); return FVector(FMath::Sin(A), FMath::Cos(A), 0); }   // game frame: slot n is n x 20 degrees clockwise from +Y, seen from above
static FVector InFrame(float Deg, const FVector& L) { const FVector R = Ring(Deg), X(R.Y, -R.X, 0); return X * L.X + R * L.Y + FVector(0, 0, L.Z); }   // skill frame (+X right, +Y out, +Z up) -> game
static FVector ToUe(const FVector& G) { return GSkyAt + FVector(G.X, -G.Y, G.Z) * GameXform::CM; }
static FVector StarAt(ADovahWorld* W, int32 Slot, const FPerkTree& T, const FPerkNode& N)   // perk-sky.md "Layout"; rowScale 0.43 = OpenSky's screenshot fit
{
	const float Rs = 0.43f, X = (T.Centre - N.Gx) * Gs(W, TEXT("fStatsStarXIncrement"), 5), Y = -(Gs(W, TEXT("fStatsStarZInitialOffset"), 5) + N.Gy * Gs(W, TEXT("fStatsStarZIncrement"), -9) * Rs), Z = N.Gy * Gs(W, TEXT("fStatsStarYIncrement"), 15) * Rs;
	return Ring(Slot * 20.f) * 99.3f + FVector(0, 0, -0.07f) + InFrame(Slot * 20.f, FVector(X, Y, Z));   // anchors Point00..17: ring radius 99.3 at -0.07 (OpenSky measured the dome)
}

static void DropSky()
{
	for (const TWeakObjectPtr<UStaticMeshComponent>& C : GParts) if (C.IsValid()) C->DestroyComponent();
	if (GCam.IsValid()) GCam->DestroyComponent();
	GParts.Reset(); GStars.Reset(); GCam.Reset(); GRt.Reset(); GYaw = -1; GOutro = -1;
}

static UStaticMeshComponent* Part(ADovahWorld* W, UStaticMesh* M, const FVector& At, const FRotator& Rot, const FVector& Scale)
{
	UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(W); C->SetStaticMesh(M); C->SetMobility(EComponentMobility::Movable); C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	C->SetupAttachment(W->GetRootComponent()); C->SetAbsolute(true, true, true); C->SetWorldLocationAndRotation(At, Rot); C->SetWorldScale3D(Scale); C->RegisterComponent();
	GParts.Add(C); return C;
}

static bool BuildSky(ADovahHud* H, ADovahWorld* W, const int32* RingAv)
{
	for (const TCHAR* M : {GDome, GStar, GLine}) if (!W->Meshes.Contains(M)) W->StartModel(M);
	UStaticMesh* Dome = W->Meshes.FindRef(GDome); UStaticMesh* Star = W->Meshes.FindRef(GStar); UStaticMesh* Line = W->Meshes.FindRef(GLine);
	if (!W->Meshes.Contains(GDome) || !W->Meshes.Contains(GStar) || !W->Meshes.Contains(GLine) || !Dome || !Star) return false;   // not loaded yet (next frame) or not in the archives
	Part(W, Dome, GSkyAt, FRotator::ZeroRotator, FVector(1));
	const float LineScale = Gs(W, TEXT("fStatsLineScale"), 0.1175f);
	for (int32 s = 0; s < 18; ++s)                                                            // every tree is drawn on the ring, not only the open one
	{
		const uint32 Avif = 0x44C + RingAv[s] - 6; const FPerkTree& T = TreeOf(W, Avif); const FRotator Face(0, s * 20.f, 0);   // a game clockwise turn = UE yaw + (y mirrored)
		for (const FPerkNode& N : T.Nodes) if (N.Perk)
		{
			const FVector A = StarAt(W, s, T, N);
			GStars.Add({Part(W, Star, ToUe(A), Face, FVector(1)), Avif, N.Perk, ToUe(A)});
			if (Line) for (const uint32 To : N.Lines) for (const FPerkNode& B : T.Nodes) if (B.Index == To && B.Perk)   // the beam runs along game +Y to BeamEnd, 56.2 units (UE -Y in the mesh)
			{
				const FVector D = StarAt(W, s, T, B) - A, Du = FVector(D.X, -D.Y, D.Z);
				Part(W, Line, ToUe(A), FRotationMatrix::MakeFromYZ(-Du, FVector::UpVector).Rotator(), FVector(LineScale, D.Size() / 56.2f, LineScale));
			}
		}
	}
	const int32 Wd = H->Canvas->SizeX, Ht = H->Canvas->SizeY;
	GRt = NewObject<UTextureRenderTarget2D>(W); GRt->RenderTargetFormat = RTF_RGBA8; GRt->ClearColor = FLinearColor::Black; GRt->InitAutoFormat(Wd, Ht); GRt->UpdateResourceImmediate(true);
	USceneCaptureComponent2D* Cam = NewObject<USceneCaptureComponent2D>(W);
	Cam->TextureTarget = GRt.Get(); Cam->CaptureSource = SCS_FinalColorLDR; Cam->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
	for (const TWeakObjectPtr<UStaticMeshComponent>& C : GParts) Cam->ShowOnlyComponents.Add(C.Get());
	Cam->ShowFlags.SetFog(false); Cam->ShowFlags.SetAtmosphere(false); Cam->ShowFlags.SetVolumetricFog(false); Cam->ShowFlags.SetCloud(false);
	if (Knob(TEXT("DK_PERK_SKY_LIT"), 0) == 0) Cam->ShowFlags.SetLighting(false);
	FPostProcessSettings& Ex = Cam->PostProcessSettings; Ex.bOverride_AutoExposureMethod = Ex.bOverride_AutoExposureBias = true; Ex.AutoExposureMethod = AEM_Manual; Ex.AutoExposureBias = 0;
	const float Vfov = Gs(W, TEXT("fStatsCameraFOV"), 50);                                   // the vertical angle; Unreal's is across
	Cam->FOVAngle = FMath::RadiansToDegrees(2 * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(Vfov) / 2) * Wd / FMath::Max(1, Ht)));
	Cam->SetupAttachment(W->GetRootComponent()); Cam->SetAbsolute(true, true, true); Cam->RegisterComponent();
	GCam = Cam; GClock = 0; GSpin = 0; GTree = 0; GOutro = -1;
	UE_LOG(LogDovahWorld, Display, TEXT("perk sky: %d stars, %d parts"), GStars.Num(), GParts.Num());
	return true;
}

// The camera (perk-sky.md "Camera", OpenSky's vectors): on the ring at the centre looking at (0, 100, 10) in the selected skill's
// frame, turning the short way, speeding up to fStatsRotationSpeedMax turns a second over 250 ms; in a tree, over 0.5 s, at
// (0, 45, 12) looking at (0, 95, 15). Lift: CameraIntro takes CameraPosition from z -3000 to 0.14 in 0.633 s, CameraOutro back.
// ponytail: the lift is a straight line between those two keys (the NIF's own key curve not sampled); the dome's Idle turn not played.
static void PlaceCamera(ADovahWorld* W, int32 Slot, bool bInTree, float Dt, float Lift01)
{
	const float Want = Slot * 20.f;
	if (GYaw < 0) GYaw = Want;
	float Diff = FMath::Fmod(Want - GYaw + 540.f, 360.f) - 180.f;
	if (FMath::Abs(Diff) < 0.01f) GSpin = 0;
	else { const float Max = Gs(W, TEXT("fStatsRotationSpeedMax"), 0.5f) * 360.f; GSpin = FMath::Min(Max, GSpin + Max * Dt / 0.25f); const float Step = FMath::Min(FMath::Abs(Diff), GSpin * Dt); GYaw = FMath::Fmod(GYaw + FMath::Sign(Diff) * Step + 360.f, 360.f); }
	GTree = FMath::Clamp(GTree + (bInTree ? Dt : -Dt) / 0.5f, 0.f, 1.f);
	const FVector Up(0, 0, FMath::Lerp(-3000.f, 0.14f, Lift01));
	const FVector Eye = InFrame(GYaw, FMath::Lerp(FVector::ZeroVector, FVector(0, 45, 12), GTree)) + Up, Look = InFrame(GYaw, FMath::Lerp(FVector(0, 100, 10), FVector(0, 95, 15), GTree)) + Up;
	GCam->SetWorldLocationAndRotation(ToUe(Eye), (ToUe(Look) - ToUe(Eye)).Rotation());
}

// Each frame the skills menu is open (TickStats, before the movie is painted): build once, star sizes when the menu changed, camera,
// draw, and the open tree's PerkNamesA from the stars' places on screen (sent when the camera moved or the menu changed).
// Star sizes: an owned star is 3.8 x a locked one (the NIF's scale tracks, OpenSky); ponytail: the state sequences (Unlock / Own /
// Select glows, line Locked / Unlocked) are not played: size only, selected x 1.25 (guess). Billboards: stars face the ring centre.
static void Tick(ADovahHud* H, ADovahWorld* W, const int32* RingAv, int32 Slot, const TArray<uint32>& Perks, int32 Sel, bool bDirty, FSwfPlayer* Stats)
{
	if (Knob(TEXT("DK_PERK_SKY"), 1) == 0) return;
	if (GOutro >= 0 || (GCam.IsValid() && GCam->GetOwner() != W)) DropSky();   // reopened during the outro, or a new world: start again
	if (!GCam.IsValid()) { if (!BuildSky(H, W, RingAv)) return; bDirty = true; }
	const float Dt = FMath::Min(FApp::GetDeltaTime(), 0.1); GClock += Dt;
	if (bDirty && W->Quests)
	{
		const float Base = Gs(W, TEXT("fStatsStarScale"), 0.15f) * Knob(TEXT("DK_PERK_SKY_STAR"), 1);   // knob DK_PERK_SKY_STAR: star size x (test)
		const uint32 Open = Perks.IsValidIndex(Sel) ? Perks[Sel] : 0;
		for (const FStarDraw& S : GStars) if (S.C.IsValid())
		{
			const bool bOwned = PapNatives::PerkRank(*W->Quests, PlayerRef, S.Perk) > 0;
			S.C->SetWorldScale3D(FVector(Base * (bOwned ? 1.f : 1 / 3.8f) * (S.Perk == Open ? 1.25f : 1.f)));
		}
	}
	PlaceCamera(W, Slot, Sel >= 0, Dt, FMath::Clamp(GClock / 0.633f, 0.f, 1.f));
	H->DrawTexture(GRt.Get(), 0, 0, H->Canvas->SizeX, H->Canvas->SizeY, 0, 0, 1, 1, FLinearColor::White, BLEND_Opaque);
	const FVector Eye = GCam->GetComponentLocation(); const FRotator Rot = GCam->GetComponentRotation();
	if (!Stats || Sel < 0 || (!bDirty && Eye.Equals(GLastEye, 0.01) && Rot.Equals(GLastRot, 0.001f))) return;
	GLastEye = Eye; GLastRot = Rot;
	const FRotationMatrix M(Rot); const FVector Fw = M.GetScaledAxis(EAxis::X), Rt = M.GetScaledAxis(EAxis::Y), Upv = M.GetScaledAxis(EAxis::Z);
	const float Th = FMath::Tan(FMath::DegreesToRadians(GCam->FOVAngle) / 2), Tv = Th * H->Canvas->SizeY / FMath::Max(1.f, float(H->Canvas->SizeX));
	TArray<FSwfPlayer::FArg> Names;
	for (int32 i = 0; i < Perks.Num(); ++i)                                                   // three values per perk: HTML name, x, y, each 0..1 of the stage (OpenSky skills-menu.md)
	{
		const FStarDraw* S = GStars.FindByPredicate([&](const FStarDraw& D) { return D.Perk == Perks[i]; }); if (!S) continue;
		const FVector D = S->At - Eye; const double F = FMath::Max(1e-3, FVector::DotProduct(D, Fw));
		const FString N = ADovahHud::NameOf(W, Perks[i]);
		Names.Append({i == Sel ? TEXT("<b>") + N + TEXT("</b>") : N, 0.5 + 0.5 * FVector::DotProduct(D, Rt) / F / Th, 0.5 - 0.5 * FVector::DotProduct(D, Upv) / F / Tv});
	}
	Stats->SetList(TEXT("_global.StatsMenu.PerkNamesA"), Names);
}

// After the menu closed (its text goes at once): the sky plays CameraOutro (0.633 s) and goes. True while it still draws (keys do nothing).
static void Closed() { if (GCam.IsValid()) GOutro = 0.633f; }
static bool Outro(ADovahHud* H)
{
	if (GOutro < 0 || !GCam.IsValid()) return false;
	GOutro -= FMath::Min(FApp::GetDeltaTime(), 0.1);
	if (GOutro <= 0) { DropSky(); return false; }
	const FVector At = GCam->GetComponentLocation(); GCam->SetWorldLocation(FVector(At.X, At.Y, GSkyAt.Z + FMath::Lerp(-3000.f, 0.14f, GOutro / 0.633f) * GameXform::CM));
	H->DrawTexture(GRt.Get(), 0, 0, H->Canvas->SizeX, H->Canvas->SizeY, 0, 0, 1, 1, FLinearColor::White, BLEND_Opaque);
	return true;
}
};

bool PerkSkyBuyOk(ADovahWorld* W, uint32 Avif, uint32 Perk) { return FPerkSky::BuyOk(W, Avif, Perk); }
int32 PerkSkyMove(ADovahWorld* W, uint32 Avif, const TArray<uint32>& Perks, int32 Sel, int32 Dx, int32 Dy) { return FPerkSky::Move(W, Avif, Perks, Sel, Dx, Dy); }
void PerkSkyTick(ADovahHud* H, ADovahWorld* W, const int32* RingAv, int32 Slot, const TArray<uint32>& Perks, int32 Sel, bool bDirty, FSwfPlayer* Stats) { FPerkSky::Tick(H, W, RingAv, Slot, Perks, Sel, bDirty, Stats); }
void PerkSkyClosed(ADovahWorld* W) { FPerkSky::Closed(); }
bool PerkSkyOutro(ADovahHud* H, ADovahWorld* W) { return FPerkSky::Outro(H); }
