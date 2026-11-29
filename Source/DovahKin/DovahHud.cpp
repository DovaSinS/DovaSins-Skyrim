// DovahHud.cpp: the game HUD, start menu and race menu (ADovahHud; the menu mist of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"

static bool GNewGameClicked = false;                                               // the start menu's NEW was clicked: only then the first cover waits for the intro cart seat (TickCover)

TSharedPtr<FSwfPlayer> ADovahHud::Open(ADovahWorld* W, const FString& Name)
{
	const FString Path = TEXT("interface\\") + Name + TEXT(".swf"); TArray<uint8> Bytes; FString Err; TSharedPtr<FSwf> S = MakeShared<FSwf>();
	const int32* A = W->InArchive.Find(Path);
	if (!A || !W->Archives[*A].Read(Path, Bytes) || !S->Load(Bytes, Err)) { UE_LOG(LogDovahWorld, Warning, TEXT("%s: %s not read (%s)"), *Name, *Path, A ? *Err : TEXT("not in the archives")); return nullptr; }
	auto Read = [W](const FString& P, TArray<uint8>& Out) { const int32* At = W->InArchive.Find(P); return At && W->Archives[*At].Read(P, Out); };
	TArray<uint8> Cfg; TArray<FString> FontLog, WordFiles, ImportLog;
	S->LinkImports(Path, Read, ImportLog);                                               // sprites it takes from other movies (inventorymenu: its lists), before the fonts (the merged parts import fonts too)
	for (const FString& L : ImportLog) UE_LOG(LogDovahWorld, Display, TEXT("%s: %s"), *Name, *L);
	if (Read(TEXT("interface\\fontconfig.txt"), Cfg)) { FString Txt; FFileHelper::BufferToString(Txt, Cfg.GetData(), Cfg.Num()); S->LinkFonts(Txt, Read, FontLog); }
	TSharedPtr<FSwfPlayer> P = MakeShared<FSwfPlayer>();
	GameFiles::Translations(FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GAME_DATA")), W->Archives, W->InArchive, W->Game.Plugins, [&](const FString& K, const FString& V) { P->Words.Add(K, V); }, WordFiles);
	P->DimAlpha = Knob(TEXT("DK_MENU_DIM"), 70);                                          // DK_MENU_DIM 0..100: how strong the rows you are not on show (the game's own: 30; 100 = no fade at all)
	P->Start(S);
	UE_LOG(LogDovahWorld, Display, TEXT("%s: %s from %s, %d shapes, %d sprites; fonts %d linked; %d words from %s; %s"), *Name, *Path, W->Archives[*A].bFolder ? TEXT("loose files") : *FString::Printf(TEXT("archive %d"), *A),
		S->Shapes.Num(), S->Sprites.Num(), S->NamedFonts.Num(), P->Words.Num(), *FString::Join(WordFiles, TEXT(", ")), *FString::Join(FontLog, TEXT("; ")));
	return P;
}

void ADovahHud::Paint(FSwfPlayer& P, TObjectPtr<UTexture2D>& T)
{
	const int32 Wd = Canvas->SizeX, Ht = Canvas->SizeY;
	if (Wd <= 0 || Ht <= 0) return;
	if (!T || T->GetSizeX() != Wd || T->GetSizeY() != Ht)
	{
		if (T) TexRows.Remove(T.Get());
		T = UTexture2D::CreateTransient(Wd, Ht, PF_B8G8R8A8); T->SRGB = true; T->UpdateResource(); P.bDirty = true;
		TexRows.Remove(T.Get());                                                             // a new texture: every row is sent once
	}
	if (P.bDirty)
	{
		const double T0 = FPlatformTime::Seconds();
		P.Render(Wd, Ht, Px, &PxRows);                                                       // only the rows with pixels are cleared and drawn (a HUD leaves most rows empty)
		TBitArray<> Up = PxRows;                                                             // rows to send: drawn now, or drawn last time on this texture (now cleared)
		if (const TBitArray<>* Had = TexRows.Find(T.Get()); Had && Had->Num() == Ht) Up.CombineWithBitwiseOR(*Had, EBitwiseOperatorFlags::MaxSize); else Up.Init(true, Ht);
		TexRows.Add(T.Get(), PxRows);
		TArray<FUpdateTextureRegion2D> Bands; int32 Sent = 0;                               // runs of rows to send, one region each
		for (int32 y = 0; y < Ht;) { if (!Up[y]) { ++y; continue; } int32 e = y; while (e < Ht && Up[e]) ++e; Bands.Emplace(0, y, 0, y, Wd, e - y); Sent += e - y; y = e; }
		if (Bands.Num())
		{
			uint8* Data = new uint8[size_t(Wd) * Ht * 4];                                   // whole-image layout; only the bands are filled and read
			for (const FUpdateTextureRegion2D& B : Bands)
				for (int32 i = int32(B.SrcY) * Wd, End = int32(B.SrcY + B.Height) * Wd; i < End; ++i)   // colour times alpha -> straight alpha, BGRA
				{
					const FLinearColor& C = Px[i]; const float A = FMath::Clamp(C.A, 0.f, 1.f), K = A > 0 ? 1 / A : 0; uint8* D = Data + size_t(i) * 4;
					D[0] = uint8(FMath::Clamp(C.B * K, 0.f, 1.f) * 255); D[1] = uint8(FMath::Clamp(C.G * K, 0.f, 1.f) * 255); D[2] = uint8(FMath::Clamp(C.R * K, 0.f, 1.f) * 255); D[3] = uint8(A * 255);
				}
			FUpdateTextureRegion2D* Rg = new FUpdateTextureRegion2D[Bands.Num()]; for (int32 b = 0; b < Bands.Num(); ++b) Rg[b] = Bands[b];
			T->UpdateTextureRegions(0, uint32(Bands.Num()), Rg, Wd * 4, 4, Data, [](uint8* D, const FUpdateTextureRegion2D* R) { delete[] D; delete[] R; });
		}
		DrawMs += (FPlatformTime::Seconds() - T0) * 1000; SentRows += Sent;
		if (++Draws == 120) { UE_LOG(LogDovahWorld, Display, TEXT("hud: drawn %d times, %.1f ms each (%d x %d, %d%% of rows sent)"), Draws, DrawMs / Draws, Wd, Ht, int32(SentRows * 100 / (int64(Draws) * Ht))); Draws = 0; DrawMs = 0; SentRows = 0; }
	}
	DrawTexture(T, 0, 0, Wd, Ht, 0, 0, 1, 1, FLinearColor::White, BLEND_Translucent);
}

// The start menu, as the exe drives it (call names from startmenu.swf's own code, DumpRefs -Swf -Menu=startmenu; order and arguments
// unchecked against the exe): InitExtensions, SetPlatform(0 = PC keyboard + mouse, no PS3 switch), setupMainMenu (arguments as the
// real menu showed it 2026-11-03: quit, saves = our quicksave, creations, logged in), DoFadeInMenu. Keys go in as Flash key codes
// (= Windows virtual keys) to the movie's Key listeners; what the menu then asks the game (GameDelegate) is answered here.
// Not done (open): the Mist Menu camera + light from the game's [Interface] settings (ours: measured on the real picture),
// mouse, the game's Load list (LOAD loads our one quicksave), NEW's confirm box.
void ADovahHud::TickMenu(ADovahWorld* W, APlayerController* Pc)
{
	ADovahCharacter* Ch = Cast<ADovahCharacter>(Pc->GetPawn());
	if (SettingsResumeStep() == 0 && Ch && bMenuTried && !W->bHoldLoad) { SettingsResumeStep() = 1; W->QuickLoad(Ch); }   // after RESTART TO APPLY: back to the saved spot, as the start menu's CONTINUE does
	if (!bMenuTried)
	{
		bMenuTried = true;
		if (SettingsResume() || Knob(TEXT("DK_MENU"), 1) == 0 ||!FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PLAYER_TEST")).IsEmpty()) { W->bHoldLoad = false; return; }   // knob DK_MENU=0: no start menu (scripted tests: never)
		Menu = Open(W, TEXT("startmenu"));
		if (!Menu) W->bHoldLoad = false;                                                   // no menu: load the world now
		if (!Menu) return;
		const bool bSaves = FPaths::FileExists(FPaths::ProjectSavedDir() / TEXT("DovahKin") / TEXT("quicksave.txt"));
		Menu->Call(TEXT("MenuHolder.Menu_mc.InitExtensions"), {});
		Menu->Call(TEXT("MenuHolder.Menu_mc.SetPlatform"), {0.0, 0.0});
		Menu->Call(TEXT("MenuHolder.Menu_mc.setupMainMenu"), {1.0, bSaves ? 1.0 : 0.0, FSwfPlayer::FArg(), 0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0});
		Menu->Call(TEXT("MenuHolder.Menu_mc.DoFadeInMenu"), {});
		MenuAsked = Menu->GameCalls.Num();
		// Our own touches (DOVAHSLOP logo over the Bethesda one, mist, spin) only on the game's own menu: when a mod gives its own startmenu.swf,
		// logo model or menu fog (Interface\INTMenuFogParticles.nif), its menu shows as it is. Game's own = from a "Skyrim - *.bsa" archive.
		auto FromGame = [W](const TCHAR* P) { const int32* A = W->InArchive.Find(P); return !A || FPaths::GetCleanFilename(W->Archives[*A].Path).StartsWith(TEXT("Skyrim - ")); };
		bOwnMenu = FromGame(TEXT("interface\\startmenu.swf")) && FromGame(TEXT("meshes\\interface\\logo\\logo.nif")) && FromGame(TEXT("meshes\\interface\\intmenufogparticles.nif"));
		UE_LOG(LogDovahWorld, Display, TEXT("start menu: our own logo, mist and spin %s"), bOwnMenu ? TEXT("on (the game's own menu files)") : TEXT("off (a mod changes the menu)"));
		if (FSwf::FInst* L = Menu->Find(TEXT("MenuHolder/Menu_mc/Logo_mc")); L && bOwnMenu) { L->bVisible = false; Menu->bDirty = true; }   // the Bethesda logo: hidden, ours goes in its box (below)
		if (bOwnMenu) LogoTex = FImageUtils::ImportFileAsTexture2D(FPaths::ProjectContentDir() / TEXT("DovahKin/UI/dovahslop_logo.png"));
		if (Ch) Ch->DisableInput(Pc);
		Pc->bShowMouseCursor = true; { FInputModeGameAndUI Im; Im.SetHideCursorDuringCapture(false); Pc->SetInputMode(Im); }                                                        // the pointer, to grab the logo (the menu list itself: keys only so far)
	}
	if (!Menu) return;
	static const TPair<FKey, int32> Keys[] = {{EKeys::Up, 38}, {EKeys::Down, 40}, {EKeys::Left, 37}, {EKeys::Right, 39}, {EKeys::Enter, 13}, {EKeys::Escape, 27}, {EKeys::Tab, 9},
		{EKeys::BackSpace, 8}, {EKeys::Home, 36}, {EKeys::End, 35}, {EKeys::PageUp, 33}, {EKeys::PageDown, 34}};   // the codes the menu's InputDelegate turns into up / down / enter ...
	for (const TPair<FKey, int32>& K : Keys)
	{
		if (Pc->WasInputKeyJustPressed(K.Key)) { Menu->Key(K.Value, true); UE_LOG(LogDovahWorld, Display, TEXT("start menu: %s pressed (keyboard)"), *K.Key.ToString()); }
		if (Pc->WasInputKeyJustReleased(K.Key)) Menu->Key(K.Value, false);
	}
	if (Pc->WasInputKeyJustPressed(EKeys::LeftMouseButton)) { float Lx = -1, Ly = -1; Pc->GetMousePosition(Lx, Ly); UE_LOG(LogDovahWorld, Display, TEXT("start menu: mouse click at %.0f, %.0f"), Lx, Ly); }   // check lines: real input reaches the menu
	if (float Mx, My; Pc->GetMousePosition(Mx, My) && Canvas)                            // the pointer to the menu (hover picks, click chooses: the menu's own mouse code); not while the logo is held
		Menu->Mouse(Mx, My, Canvas->SizeX, Canvas->SizeY, Pc->IsInputKeyDown(EKeys::LeftMouseButton) && !bSDrag);
	static float KeyClock = 0; KeyClock += FApp::GetDeltaTime();                       // test knob DK_MENU_KEYS=40,13: those key codes pressed, one a second from 2 s
	TArray<FString> Test; FPlatformMisc::GetEnvironmentVariable(TEXT("DK_MENU_KEYS")).ParseIntoArray(Test, TEXT(","));
	if (const int32 Next = int32(KeyClock) - 2; Next >= 0 && Next < Test.Num() && int32(KeyClock - FApp::GetDeltaTime()) - 2 < Next)
	{
		Menu->Key(FCString::Atoi(*Test[Next]), true); Menu->Key(FCString::Atoi(*Test[Next]), false);
		UE_LOG(LogDovahWorld, Display, TEXT("start menu: test key %s, selected entry %s"), *Test[Next], *Menu->Value(TEXT("MenuHolder.Menu_mc.MainList.iSelectedIndex")));
		if (Next == 1) FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("startmenu_play.png"), true, false);   // the screen with the menu: Saved\startmenu_play.png
	}
	Menu->Tick(FApp::GetDeltaTime());
	FString Do;
	for (; MenuAsked < Menu->GameCalls.Num(); ++MenuAsked)
	{
		const FString& N = Menu->GameCalls[MenuAsked].Key;
		UE_LOG(LogDovahWorld, Display, TEXT("start menu asks the game: %s(%s)"), *N, *FString::Join(Menu->GameCalls[MenuAsked].Value, TEXT(", ")));
		if (N == TEXT("CONTINUE") || N == TEXT("NEW") || N == TEXT("LOAD") || N == TEXT("QuitToDesktop") || N == TEXT("QUIT")) Do = N;
	}
	if (Do.IsEmpty())
	{
		DrawRect(FLinearColor::Black, 0, 0, Canvas->SizeX, Canvas->SizeY);                  // black under the mist
		// The Mist Menu's logo: the game's own 3D model, alone in a capture far above the world (only it drawn, its own light). Where and
		// how big: measured on the real menu (1920 x 1080, 2026-11-03): middle at 36% across, 47% down, 70% of the screen tall. Camera,
		// turn and light: not read from the game ([Interface] fUIMistMenu_* / fUILogoModel_* unread), straight on (ponytail: the real one is turned a little).
		static const TCHAR* SNif = TEXT("meshes\\interface\\logo\\logo.nif");
		if (!SMesh) W->StartModel(SNif);
		if (!SMesh) if (UStaticMesh* M = W->Meshes.FindRef(SNif))
		{
			// on the world actor: the HUD actor is hidden, so parts it owns are never drawn (seen: 0 pixels lit)
			const FVector At(0, 0, 5e6);                                                     // 50 km up: nothing of the world there
			SMesh = NewObject<UStaticMeshComponent>(W); SMesh->SetStaticMesh(M); SMesh->SetMobility(EComponentMobility::Movable);
			SMesh->SetupAttachment(W->GetRootComponent()); SMesh->SetAbsolute(true, true, true); SMesh->SetWorldLocation(At); SMesh->RegisterComponent();
			const FBox Bx = SMesh->Bounds.GetBox(); const FVector C = Bx.GetCenter(); SAt = At;
			// The back: a mirror copy of the model (one-sided, so its back shows nothing), mirrored about a plane a little inside the model so the two
			// halves overlap and together look as thick as one (knob DK_LOGO_BACK: how far in, share of its depth; 0 = only touching). Turns round that plane.
			const double Mirror = Bx.Min.Y + Bx.GetSize().Y * Knob(TEXT("DK_LOGO_BACK"), 0.35f); SC = FVector(C.X, Mirror, C.Z);
			SBack = NewObject<UStaticMeshComponent>(W); SBack->SetStaticMesh(M); SBack->SetMobility(EComponentMobility::Movable);
			SBack->SetupAttachment(W->GetRootComponent()); SBack->SetAbsolute(true, true, true); SBackAt = FVector(At.X, 2 * Mirror - At.Y, At.Z); SBack->SetWorldScale3D(FVector(1, -1, 1)); SBack->SetWorldLocation(SBackAt); SBack->RegisterComponent();
			UPointLightComponent* Lt = SLight = NewObject<UPointLightComponent>(W);
			Lt->SetupAttachment(W->GetRootComponent()); Lt->SetAbsolute(true, true, true); Lt->SetWorldLocation(C + FVector(-60, 300, 120));
			Lt->SetIntensity(Knob(TEXT("DK_LOGO_LIGHT"), 20000)); Lt->SetAttenuationRadius(2000); Lt->SetCastShadows(true); Lt->SetCastRaytracedShadows(ECastRayTracedShadow::Enabled); Lt->RegisterComponent();   // knob DK_LOGO_LIGHT: its light (guess, not the game's)
			// The mist: Unreal's own Local Fog Volume (real 3D fog in one box, thicker low down), round and under the logo; only here, the world's fog is not touched.
			if (bOwnMenu) { SFog = NewObject<ULocalFogVolumeComponent>(W); SFog->SetupAttachment(W->GetRootComponent()); SFog->SetAbsolute(true, true, true);
				SFog->SetWorldLocation(C + FVector(0, -40, -70)); SFog->SetWorldScale3D(FVector(0.6));   // one even scale (the engine reads a uniform scale): 500 cm x 0.6 round it
			SFog->SetHeightFogFalloff(250); SFog->SetFogAlbedo(FLinearColor(0.12f, 0.12f, 0.12f)); { const float G = Knob(TEXT("DK_MIST_GLOW"), 0.12f); SFog->SetFogEmissive(FLinearColor(G, G, G * 0.95f)); }   // knob DK_MIST_GLOW: its own glow (lit by that, not the world's sun)
				 SFog->RegisterComponent(); }
			SRt = NewObject<UTextureRenderTarget2D>(this); SRt->RenderTargetFormat = RTF_RGBA8; SRt->ClearColor = FLinearColor::Black; SRt->InitAutoFormat(Canvas->SizeX, Canvas->SizeY); SRt->UpdateResourceImmediate(true);
			SCam = NewObject<USceneCaptureComponent2D>(W);
			SCam->TextureTarget = SRt; SCam->CaptureSource = SCS_FinalColorLDR; SCam->bUseRayTracingIfEnabled = Knob(TEXT("DK_LOGO_RT"), 1) != 0; SCam->bAlwaysPersistRenderingState = true;   // ray traced like the game view (Lumen on hardware ray tracing, DefaultEngine.ini); its own render state keeps Lumen's history
			SCam->PrimitiveRenderMode = Knob(TEXT("DK_LOGO_ALL"), 0) ? ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives : ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;   // test knobs DK_LOGO_RT=0, DK_LOGO_ALL=1
			SCam->ShowOnlyComponents.Add(SMesh); SCam->ShowOnlyComponents.Add(SBack); SCam->ShowFlags.SetFog(true); SCam->ShowFlags.SetAtmosphere(false); SCam->ShowFlags.SetVolumetricFog(false); SCam->ShowFlags.SetCloud(false);   // fog on: the fog volume (the world's height fog is ~0 this high)
			FPostProcessSettings& Ex = SCam->PostProcessSettings;
			Ex.bOverride_AutoExposureMethod = Ex.bOverride_AutoExposureBias = Ex.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
			Ex.AutoExposureMethod = AEM_Manual; Ex.AutoExposureBias = Knob(TEXT("DK_LOGO_EXPOSURE"), 0); Ex.AutoExposureApplyPhysicalCameraExposure = false;   // knob DK_LOGO_EXPOSURE
			// The whole screen (so the fog fills it), framed so the logo lands where the real one is: middle 36% across, 47% down, 70% of the height. Camera 30 m off: the engine shows no local fog nearer than 10 m (r.LocalFogVolume.GlobalStartDistance 1000 cm).
			const double Dist = 3000, TanV = Bx.GetSize().Z / (2 * Dist * 0.70), As = double(Canvas->SizeX) / FMath::Max(1, Canvas->SizeY);   // logo faces game -Y = UE +Y
			SCam->FOVAngle = FMath::RadiansToDegrees(2 * FMath::Atan(TanV * As));            // Unreal's FOV is across
			SCam->SetupAttachment(W->GetRootComponent()); SCam->SetAbsolute(true, true, true);
			SCam->SetWorldLocationAndRotation(C + FVector((0.5 - 0.358) * 2 * Dist * TanV * As, Dist, -(0.5 - 0.474) * 2 * Dist * TanV), FRotator(0, -90, 0)); SCam->RegisterComponent();
			UE_LOG(LogDovahWorld, Display, TEXT("start menu logo: %s, %.0f x %.0f x %.0f cm"), SNif, Bx.GetSize().X, Bx.GetSize().Y, Bx.GetSize().Z);
		}
		// The game's own menu mist: the particle model the exe names with the Mist Menu (a mod's copy wins), in the logo's scene, facing its camera.
		// Where: under and behind the logo (ponytail: placed by eye; the game's [Interface] fUIMistModel_TranslateX/Y/Z_G + RotateZ_G not read yet).
		static const TCHAR* SFogNif = TEXT("meshes\\interface\\intmenufogparticles.nif");
		if (SCam && !bMistTried && Knob(TEXT("DK_MENU_MIST"), 1) != 0)   // knob DK_MENU_MIST=0: off
		{
			W->StartModel(SFogNif);
			if (W->Meshes.Contains(SFogNif))
			{
				bMistTried = true;
				MistDraws = W->MenuFx(SFogNif, FTransform(FRotator::ZeroRotator, SC + FVector(Knob(TEXT("DK_MIST_X"), 0), Knob(TEXT("DK_MIST_Y"), -50), Knob(TEXT("DK_MIST_Z"), -20)), FVector(Knob(TEXT("DK_MIST_SCALE"), 0.25f))), SCam->GetComponentRotation());   // knobs DK_MIST_X/Y/Z: its spot from the logo, cm (test); DK_MIST_SCALE: its size (its particles spread metres round it: seen 6 m out; our camera sees 1.5 m)
				for (UPrimitiveComponent* D : MistDraws) SCam->ShowOnlyComponents.Add(D);
				UE_LOG(LogDovahWorld, Display, TEXT("start menu mist: %s, %d particle systems"), SFogNif, MistDraws.Num());
			}
		}
		if (SRt && !bSTold && GetWorld()->GetTimeSeconds() > 3)                              // check line: how much of the logo picture is lit
		{
			bSTold = true; TArray<FColor> Got; int32 Lit = 0, Max = 0;
			if (FTextureRenderTargetResource* R = SRt->GameThread_GetRenderTargetResource(); R && R->ReadPixels(Got)) for (const FColor& P : Got) { const int32 V = FMath::Max3(P.R, P.G, P.B); Lit += V > 8; Max = FMath::Max(Max, V); }
			UE_LOG(LogDovahWorld, Display, TEXT("start menu logo: %d of %d pixels lit, brightest %d"), Lit, Got.Num(), Max);
			for (UPrimitiveComponent* D : MistDraws) if (const UInstancedStaticMeshComponent* I = Cast<UInstancedStaticMeshComponent>(D)) { FTransform T0; if (I->GetInstanceCount()) I->GetInstanceTransform(0, T0, true); UE_LOG(LogDovahWorld, Display, TEXT("start menu mist: %d particles, first at %s (logo middle %s), size %s"), I->GetInstanceCount(), *T0.GetLocation().ToString(), *SC.ToString(), *T0.GetScale3D().ToString()); }
		}
		if (SMesh && bOwnMenu)                                                                          // the logo turns slowly round its middle (author's choice; the real menu's logo does not spin)
		{
			// Grab it with the left mouse button and drag left / right to spin it; let go and it keeps the throw, slowing back to the slow turn.
			const float Dt = FMath::Min(FApp::GetDeltaTime(), 0.1), Spin = Knob(TEXT("DK_LOGO_SPIN"), 0);   // knob DK_LOGO_SPIN: degrees a second (0 = still, as the original menu; author's choice, 2026-11-04)
			float Mx = 0, My = 0; const bool bMouse = Pc->GetMousePosition(Mx, My);
			const float Hs = Canvas->SizeY * 0.70f / 0.91f, Cx = Canvas->SizeX * 0.358f, Cy = Canvas->SizeY * 0.474f;   // where the logo is drawn (below)
			if (Knob(TEXT("DK_LOGO_GRAB"), 0) != 0 && Pc->WasInputKeyJustPressed(EKeys::LeftMouseButton) && bMouse && FMath::Abs(Mx - Cx) < Hs * 0.3f && FMath::Abs(My - Cy) < Hs * 0.47f) { bSDrag = true; SLastX = Mx; }
			if (!Pc->IsInputKeyDown(EKeys::LeftMouseButton)) bSDrag = false;
			if (bSDrag && bMouse) { const float D = (Mx - SLastX) * 0.5f; SYaw -= D; SVel = FMath::Lerp(SVel, -D / FMath::Max(Dt, 0.001f), 0.5f); SLastX = Mx; }
			else { SVel += (Spin - SVel) * FMath::Min(1.f, Dt * 0.8f); SYaw += SVel * Dt; }
			const FQuat R(FRotator(0, SYaw, 0));
			SMesh->SetWorldLocationAndRotation(SC + R.RotateVector(SAt - SC), R);
			SBack->SetWorldLocationAndRotation(SC + R.RotateVector(SBackAt - SC), R);   // same turn; its -1 depth scale keeps it mirrored
			if (SFog) { SStir += (FMath::Min(FMath::Abs(SVel) / 300.f, 1.f) - SStir) * FMath::Min(1.f, Dt * 1.5f); const float K = 0.45f * Knob(TEXT("DK_MIST"), 1) * (1 + SStir); SFog->SetRadialFogExtinction(K); SFog->SetHeightFogExtinction(K); }   // knob DK_MIST: how thick; a fast spin stirs it thicker   // SStir smoothed: the drag speed jumps frame to frame and made the fog flash
		}
		if (SRt) { DrawTexture(SRt, 0, 0, Canvas->SizeX, Canvas->SizeY, 0, 0, 1, 1, FLinearColor::White, BLEND_Additive); }   // additive: its black is see-through
		Paint(*Menu, MenuTex);
		const FBox2f B = Menu->ScreenBox(TEXT("MenuHolder/Menu_mc/Logo_mc"), Canvas->SizeX, Canvas->SizeY);   // the box the menu's own code put its logo in (safe-zone corner)
		if (LogoTex && B.bIsValid)
		{
			const float H = B.GetSize().Y * 1.1f, Wd = H * LogoTex->GetSizeX() / LogoTex->GetSizeY();   // ponytail: our logo is wider than Bethesda's; same height (x 1.1 for its gear teeth), left + bottom kept
			DrawTexture(LogoTex, B.Min.X, B.Max.Y - H, Wd, H, 0, 0, 1, 1, FLinearColor::White, BLEND_Translucent);
		}
		return;
	}
	Menu.Reset(); if (Ch) Ch->EnableInput(Pc); W->bHoldLoad = false; W->DropMenuFx(MistDraws); MistDraws.Reset(); Pc->bShowMouseCursor = false; Pc->SetInputMode(FInputModeGameOnly());
	for (USceneComponent* Cm : {(USceneComponent*)SCam, (USceneComponent*)SMesh, (USceneComponent*)SBack, (USceneComponent*)SFog, (USceneComponent*)SLight}) if (Cm) Cm->DestroyComponent();   // the menu's logo scene goes with it
	SCam = nullptr; SMesh = nullptr; SBack = nullptr; SFog = nullptr; SLight = nullptr; SRt = nullptr;
	if ((Do == TEXT("CONTINUE") || Do == TEXT("LOAD")) && Ch) W->QuickLoad(Ch);
	if (Do == TEXT("NEW")) { GNewGameClicked = true; W->QuestToStart = TEXT("MQ101"); }                            // a new game: the game's intro quest (Unbound) runs live
	if (Do == TEXT("QuitToDesktop") || Do == TEXT("QUIT")) UKismetSystemLibrary::QuitGame(GetWorld(), Pc, EQuitPreference::Quit, false);
	UE_LOG(LogDovahWorld, Display, TEXT("start menu: %s, menu closed"), *Do);
}

void ADovahHud::DrawHUD()
{
	const FrameSplit::FScope Time(TEXT("hud"));   // the world's "frame:" log line (DovahWorldParts.h)
	Super::DrawHUD();
	if (!World.IsValid()) for (TActorIterator<ADovahWorld> It(GetWorld()); It; ++It) World = *It;
	ADovahWorld* W = World.Get(); APlayerController* Pc = GetOwningPlayerController();
	if (!W || !Pc || !Canvas || W->Archives.IsEmpty()) return;
	if (Knob(TEXT("DK_HUD"), 1) == 0 || !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_COMPARE")).IsEmpty()) { TickCover(W, false); return; }   // knob DK_HUD=0: no HUD (compare pictures: always off); a door's cover still lifts (unpauses)
	bEscFree = !bStackInput && !bBoxInput && !bLockTried;                                 // no menu, box or lock took the keys last frame: Escape may open the system menu
	FSwfPlayer::Wheel = int32(Pc->WasInputKeyJustPressed(EKeys::MouseScrollUp)) - int32(Pc->WasInputKeyJustPressed(EKeys::MouseScrollDown));   // the wheel, for every menu's Mouse() this frame
	SyncMenus(Pc);                                                                         // menu mode: pause + input follow the open menus
	TickMenu(W, Pc);
	if (Menu) return;                                                                      // the HUD is not open under the start menu
	static bool bRaceKnob = false; if (!bRaceKnob) { bRaceKnob = true; if (Knob(TEXT("DK_RACEMENU"), 0) != 0) W->bRaceMenu = true; }   // knob DK_RACEMENU=1: the character menu at Play (tests)
	TickRaceMenu(W, Pc);
	if (Race) return;                                                                      // no HUD under the character menu (unchecked: the exe's own rule)
	if (TickCover(W, true)) return;                                                        // the loading cover hides the HUD until it is gone (OpenSky loading-screens.md)
	if (!bTried)
	{
		bTried = true;
		Swf = Open(W, TEXT("hudmenu"));
		// The exe calls InitExtensions on a loaded menu (game callbacks; it hides the subtitle box). The HUD's constructor sets its
		// crosshair before it turns the crosshair on, so it starts see-through; the exe calls SetCrosshairTarget whenever the look
		// target changes. (activate, name, show button, text only, favour mode, show crosshair, weight, cost, field value, field text):
		// no target = the two the constructor passes, the rest left out (a weight/cost given, even 0, writes the weight/value line).
		// ponytail: called once here with no target; the look target's text is sent below when it changes (HudPrompt).
		if (Swf) { Swf->Call(TEXT("HUDMovieBaseInstance.InitExtensions"), {}); Swf->Call(TEXT("HUDMovieBaseInstance.SetCrosshairTarget"), {0.0, TEXT("")}); }
	}
	if (!Swf) return;
	static const TCHAR* Calls[3] = {TEXT("HUDMovieBaseInstance.SetHealthMeterPercent"), TEXT("HUDMovieBaseInstance.SetMagickaMeterPercent"), TEXT("HUDMovieBaseInstance.SetStaminaMeterPercent")};
	for (int32 i = 0; i < 3; ++i)
	{
		float Now = W->Av[i], Most = W->AvMax[i];
		if (i == 2 && W->PlayerMount) if (const ADovahWorld::FPoser* H = W->PoserOf(W->PlayerMount); H && H->Mind && H->Mind->StaminaMax > 0) { Now = H->Mind->Stamina; Most = H->Mind->StaminaMax; }   // riding: the horse's stamina (OpenSky riding.md); ponytail: HUD ShowElements HorseMode not sent
		const float Pct = Most > 0 ? FMath::Clamp(Now / Most * 100, 0.f, 100.f) : 0.f;
		if (FMath::Abs(Pct - Last[i]) > 0.01f) { Swf->Call(Calls[i], {Pct, Last[i] < 0 ? 1.0 : 0.0}); Last[i] = Pct; }   // the first one snaps (force), later ones animate
	}
	const float Head = FMath::Fmod(Pc->GetControlRotation().Yaw + 90.f + 720.f, 360.f);   // game heading: UE yaw + 90 (game north = UE -Y, east = UE +X: GameXform::ToUE)
	if (FMath::Abs(Head - Last[3]) > 0.01f) { Swf->Call(TEXT("HUDMovieBaseInstance.SetCompassAngle"), {Head, Head, 1}); Last[3] = Head; }   // (player angle, compass angle, show): which angle is which, unchecked
	if (W->Subtitle != ShownSubtitle)                                                     // the line spoken now: the HUD's own subtitle box (call names from hudmenu.swf: unchecked against the exe)
	{
		ShownSubtitle = W->Subtitle;
		bSubtitleSwf = W->Subtitle.IsEmpty() ? Swf->Call(TEXT("HUDMovieBaseInstance.HideSubtitle"), {}) : Swf->Call(TEXT("HUDMovieBaseInstance.ShowSubtitle"), {W->Subtitle});
		static bool bTold = false; if (!bTold && !W->Subtitle.IsEmpty()) { bTold = true; UE_LOG(LogDovahWorld, Display, TEXT("hud: subtitle through hudmenu.swf ShowSubtitle: %s"), bSubtitleSwf ? TEXT("yes") : TEXT("no (drawn as plain text)")); }
	}
	static FString ShownPrompt;                                                           // the use key's target (DovahPlayer UseTarget): crosshair text, empty = none (argument order as above; unchecked)
	if (W->HudPrompt != ShownPrompt) { ShownPrompt = W->HudPrompt; Swf->Call(TEXT("HUDMovieBaseInstance.SetCrosshairTarget"), {ShownPrompt.IsEmpty() ? 0.0 : 1.0, ShownPrompt}); }
	TickCompass(W, Pc);
	TickMessages(W, Pc);
	Swf->Tick(GetWorld()->GetDeltaSeconds());
	Paint(*Swf, Tex);
	TickLockMenu(W);
	TickWait(W, Pc);
	TickInventory(W, Pc);
	TickMagic(W, Pc);
	TickJournal(W, Pc);
	TickTalk(W, Pc);                                                                       // before barter: a barter opened from a topic draws over it
	TickTrade(W, Pc);
	TickTraining(W, Pc);                                                                   // after talk: a trainer topic opens it over the dialogue
	TickCraft(W, Pc);
	TickBook(W, Pc);
	TickStats(W, Pc);
	TickText(W, Pc);
	TickMap(W, Pc);
	DrawMessages(W, Pc);                                                                   // after the menus: a box (the perk question) draws over the menu that asked it
	if (!W->MenuAsk.IsEmpty() && MenuStack.IsEmpty()) { UE_LOG(LogDovahWorld, Display, TEXT("menu: %s asked, not built or not opened"), *W->MenuAsk); W->MenuAsk.Reset(); W->MenuRef = 0; }   // an ask nobody took is dropped (no menu opens late)
	if (!bSubtitleSwf && !W->Subtitle.IsEmpty())                                           // stand-in when the HUD movie has no subtitle call: plain text, bottom middle
	{
		float Tw, Th; GetTextSize(W->Subtitle, Tw, Th, GEngine->GetLargeFont(), 1.2f);
		DrawText(W->Subtitle, FLinearColor::White, (Canvas->SizeX - Tw) / 2, Canvas->SizeY * 0.82f, GEngine->GetLargeFont(), 1.2f);
	}
}

TArray<UPrimitiveComponent*> ADovahWorld::MenuFx(const FString& Model, const FTransform& At, const FRotator& View)
{
	TArray<UPrimitiveComponent*> Out;
	for (const TSharedPtr<FFx>& F : MakeFx(Model, At)) { F->bOwnView = true; F->View = View; Out.Add(F->Draw);
		 UE_LOG(LogDovahWorld, Display, TEXT("menu fx %s: %s, rate %.1f, life %.1f, %d size keys"), *Model, *F->P().Look.Name, F->P().BirthRate, F->P().Life, F->P().Scales.Num()); }
	return Out;
}

void ADovahWorld::DropMenuFx(const TArray<UPrimitiveComponent*>& Draws)
{
	Fx.RemoveAll([&](const TSharedPtr<FFx>& F) { if (!Draws.Contains(F->Draw)) return false; F->Draw->DestroyComponent(); return true; });
}

// Race menu rows (OpenSky race-menu.md): seven categories, filter flags Race 1, Body 2, Head 4, Face 8, Eyes 16, Brow 32, Mouth 64
// (unproven: OpenSky's movie probe; an earlier check read the movie's RACE / BODY / HEAD_CATEGORY as 0, 1, 2). SetOptionSliders =
// 8 values per slider: label, page flag, callback, min, max, value, step, id; a slider calls back (value, id). Built: Body page Sex
// (0..1) and Weight (0..100 step 5). ponytail: Head / Face / Eyes / Brow / Mouth rows (presets, head parts, NAM9 / NAMA morphs, tints,
// complexion) need the player's head built from chosen values (DovahActors HeadParts has no chargen TRI or tints yet).
static FString GRaceName = TEXT("Prisoner");   // ponytail: ChangeName kept here only (nothing reads the player's name yet)
static TArray<FSwfPlayer::FArg> GRaceCats; static bool bGRaceLeft = false;   // limited mode: categories without Race; sent once
void RaceSliders(ADovahWorld* W, FSwfPlayer& M)
{
	const double Weight = W->PlayerWeight >= 0 ? W->PlayerWeight : 50;   // 50 until the player's NAM7 is known
	TArray<FSwfPlayer::FArg> A = {TEXT("SetOptionSliders")};
	if (!W->bRaceLimited) A.Append({GmstText(W, TEXT("sRSMSex")), 2.0, TEXT("ChangeSex"), 0.0, 1.0, W->bPlayerFemale ? 1.0 : 0.0, 1.0, 0.0});   // limited mode: no sex row
	A.Append({GmstText(W, TEXT("sRSMWeight")), 2.0, TEXT("ChangeWeight"), 0.0, 100.0, Weight, 5.0, 1.0});
	M.Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), A);
}
void RaceList(ADovahWorld* W, FSwfPlayer& M, const TArray<uint32>& Ids)   // per race: FULL, DESC, 1 = the player's now
{
	TArray<FSwfPlayer::FArg> A = {TEXT("SetRaceList")};
	for (uint32 Id : Ids) { const FRecordInfo& R = W->Game.Records[Id]; A.Add(SubText(W, R, TEXT("FULL"))); A.Add(SubText(W, R, TEXT("DESC"))); A.Add(Id == W->PlayerRace ? 1.0 : 0.0); }
	M.Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), A);
}

void ADovahHud::TickRaceMenu(ADovahWorld* W, APlayerController* Pc)
{
	if (!W->bRaceMenu) return;
	if (!Race)
	{
		if (W->Game.Strings.IsEmpty()) GameFiles::LoadStrings(W->Game, FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GAME_DATA")), W->Archives, W->InArchive);
		Race = Open(W, TEXT("racesex_menu"));
		if (!Race) { W->bRaceMenu = false; UE_LOG(LogDovahWorld, Warning, TEXT("character menu: racesex_menu.swf not opened")); return; }
		RaceAsked = 0; RaceIds = W->PlayableRaces();
		RaceIds.Sort([W](uint32 A, uint32 B) { return W->Game.Records.FindRef(A).Edid < W->Game.Records.FindRef(B).Edid; });   // ponytail: by editor ID (the exe's own order: unchecked)
		const bool bInit = Race->Call(TEXT("RaceSexMenuBaseInstance.InitExtensions"), {}), bPlat = Race->Call(TEXT("RaceSexMenuBaseInstance.SetPlatform"), {0.0, 0.0});
		if (!W->PlayerRace) { FActorLooks L; if (GameFiles::Looks(W->Game, 7, 1, W->ActorRand, L)) { W->PlayerRace = L.Race; W->bPlayerFemale = L.bFemale; } }
		TArray<FSwfPlayer::FArg> A = {TEXT("SetRaceList")}; TArray<FString> Names;
		auto Text = [W](const FRecordInfo& R, const TCHAR* Sig) { FString T; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sig) T = W->Game.Text(R.Plugin, P, L); }); return T; };
		for (uint32 Id : RaceIds)
		{
			const FRecordInfo& R = W->Game.Records[Id];
			A.Add(Text(R, TEXT("FULL"))); A.Add(Text(R, TEXT("DESC"))); A.Add(Id == W->PlayerRace ? 1.0 : 0.0);
			Names.Add(Text(R, TEXT("FULL")));
		}
		auto Gmst = [W](const TCHAR* Edid) { FString T = Edid; for (const TPair<uint32, FRecordInfo>& It : W->Game.Records) if (It.Value.Sig == TEXT("GMST") && It.Value.Edid == Edid)
			GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA")) T = W->Game.Text(It.Value.Plugin, P, L); }); return T; };
		TArray<FSwfPlayer::FArg> Cats = {TEXT("SetCategoriesList")};   // (text, flag) pairs, the seven vanilla ones (see RaceSliders)
		static const TCHAR* CatKeys[7] = {TEXT("sRSMRace"), TEXT("sRSMBody"), TEXT("sRSMHead"), TEXT("sRSMFace"), TEXT("sRSMEyes"), TEXT("sRSMBrow"), TEXT("sRSMMouth")};
		for (int32 i = 0; i < 7; ++i) { Cats.Add(Gmst(CatKeys[i])); Cats.Add(double(1 << i)); }
		GRaceCats = Cats; GRaceCats.RemoveAt(1, 2);   // the list again without Race (limited mode, once the player leaves Race)
		const bool bCats = Race->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), Cats);
		const bool bList = Race->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), A);
		{ FActorLooks L; if (W->PlayerWeight < 0 && GameFiles::Looks(W->Game, 7, 1, W->ActorRand, L, W->PlayerRace, W->bPlayerFemale ? 1 : 0)) W->PlayerWeight = L.Weight; }   // the Player NPC_'s NAM7
		RaceSliders(W, *Race);
		const bool bName = W->bRaceLimited || Race->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), {TEXT("SetNameText"), GRaceName});   // limited mode: no name row (CK ShowLimitedRaceMenu); ponytail: "Prisoner" before choosing (the exe's own text: unchecked)
		Race->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), {TEXT("HideLoadingIcon")});
		{ TArray<FString> G; for (const TPair<uint32, FRecordInfo>& It : W->Game.Records) if (It.Value.Sig == TEXT("GMST") && (It.Value.Edid.StartsWith(TEXT("sRSM")) || It.Value.Edid.StartsWith(TEXT("sRace")))) { FString T; GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA")) T = W->Game.Text(It.Value.Plugin, P, L); }); G.Add(It.Value.Edid + TEXT("=") + T); }
		  G.Sort(); UE_LOG(LogDovahWorld, Display, TEXT("character menu: game settings: %s"), *FString::Join(G, TEXT("; "))); }   // check: the menu's words the exe takes from GMST
		UE_LOG(LogDovahWorld, Display, TEXT("character menu: opened (InitExtensions %d, SetPlatform %d, SetCategoriesList %d, SetRaceList %d, SetNameText %d); %d playable races: %s"), bInit, bPlat, bCats, bList, bName, RaceIds.Num(), *FString::Join(Names, TEXT(", ")));
		if (APawn* Ch = Pc->GetPawn()) Ch->DisableInput(Pc);
		Pc->bShowMouseCursor = true; { FInputModeGameAndUI Im; Im.SetHideCursorDuringCapture(false); Pc->SetInputMode(Im); }
	}
	static const TPair<FKey, int32> Keys[] = {{EKeys::Up, 38}, {EKeys::Down, 40}, {EKeys::Left, 37}, {EKeys::Right, 39}, {EKeys::Enter, 13}, {EKeys::Escape, 27}, {EKeys::Tab, 9}, {EKeys::E, 69}, {EKeys::W, 87}, {EKeys::S, 83}, {EKeys::A, 65}, {EKeys::D, 68}};
	for (const TPair<FKey, int32>& K : Keys) { if (Pc->WasInputKeyJustPressed(K.Key)) Race->Key(K.Value, true); if (Pc->WasInputKeyJustReleased(K.Key)) Race->Key(K.Value, false); }
	if (float Mx, My; Pc->GetMousePosition(Mx, My) && Canvas) Race->Mouse(Mx, My, Canvas->SizeX, Canvas->SizeY, Pc->IsInputKeyDown(EKeys::LeftMouseButton));
	static float KeyClock = 0; KeyClock += FApp::GetDeltaTime();                        // test knob DK_RACEMENU_KEYS=40,40,13: those keys, one a second from 3 s (a picture after each: Saved\Screenshots\racemenu_N.png)
	TArray<FString> Test; FPlatformMisc::GetEnvironmentVariable(TEXT("DK_RACEMENU_KEYS")).ParseIntoArray(Test, TEXT(","));
	if (const int32 Next = int32(KeyClock) - 3; Next >= 0 && Next <= Test.Num() && int32(KeyClock - FApp::GetDeltaTime()) - 3 < Next)
	{
		if (Next < Test.Num()) { Race->Key(FCString::Atoi(*Test[Next]), true); Race->Key(FCString::Atoi(*Test[Next]), false); }
		FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("Screenshots") / FString::Printf(TEXT("racemenu_%d.png"), Next), true, false);
	}
	Race->Tick(FApp::GetDeltaTime());
	bool bDone = false;
	for (; RaceAsked < Race->GameCalls.Num(); ++RaceAsked)
	{
		const FString& N = Race->GameCalls[RaceAsked].Key; const TArray<FString>& Av = Race->GameCalls[RaceAsked].Value;
		UE_LOG(LogDovahWorld, Display, TEXT("character menu asks the game: %s(%s)"), *N, *FString::Join(Av, TEXT(", ")));
		bool bChanged = false;                                                              // each change: HideLoadingIcon after it (the movie shows its icon until then)
		if (N == TEXT("ChangeRace"))                                                        // the argument: which list entry (read in the log; layout unchecked)
			for (const FString& X : Av) if (X.IsNumeric()) { const int32 i = FCString::Atoi(*X); if (RaceIds.IsValidIndex(i)) { W->SetPlayerLooks(RaceIds[i], W->bPlayerFemale ? 1 : 0); RaceList(W, *Race, RaceIds); RaceSliders(W, *Race); bChanged = true; break; } }
		const double V = Av.IsValidIndex(0) ? FCString::Atod(*Av[0]) : 0;                  // slider callbacks: (value, slider id) (OpenSky RaceMenuMovieBridge)
		if (N == TEXT("ChangeSex") && !W->bRaceLimited) { W->SetPlayerLooks(W->PlayerRace, V >= 0.5 ? 1 : 0); RaceSliders(W, *Race); bChanged = true; }   // sliders only: the lists again would jump the menu to Race
		if (N == TEXT("ChangeWeight")) { W->PlayerWeight = FMath::Clamp(float(V), 0.f, 100.f); W->SetPlayerLooks(W->PlayerRace, W->bPlayerFemale ? 1 : 0); bChanged = true; }
		if (N == TEXT("ChangeName") && Av.IsValidIndex(0) && !Av[0].TrimStartAndEnd().IsEmpty()) GRaceName = Av[0];
		if (N == TEXT("ZoomPC") && W->bRaceLimited && !bGRaceLeft && Av.IsValidIndex(0) && (Av[0] == TEXT("false") || Av[0] == TEXT("0")))   // limited mode: the race row goes once the player leaves it (ZoomPC(false) = Body)
			{ bGRaceLeft = true; Race->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), GRaceCats); RaceSliders(W, *Race); }
		// ponytail: ZoomPC framing (no race-menu camera yet: OpenSky uses the dialogue camera's face framing), PlaySound (menu sounds not played)
		if (bChanged) Race->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), {TEXT("HideLoadingIcon")});
		if (N == TEXT("ConfirmDone")) bDone = true;
	}
	bDone |= Pc->WasInputKeyJustPressed(EKeys::R);   // the Done button calls ConfirmDone only on a click; its art is XButton = Ready Weapon, R on PC (OpenSky race-menu.md)
	Paint(*Race, RaceTex);
	if (!bDone) return;
	Race.Reset(); W->bRaceMenu = false; W->bRaceLimited = false; bGRaceLeft = false;
	if (W->Quests) W->Quests->Event(FPapObj{PlayerRef, -1}, TEXT("OnRaceSwitchComplete"));   // Actor event on the player's scripts at close (OpenSky race-menu.md; CK OnRaceSwitchComplete)
	if (APawn* Ch = Pc->GetPawn()) Ch->EnableInput(Pc);
	Pc->bShowMouseCursor = false; Pc->SetInputMode(FInputModeGameOnly());
	UE_LOG(LogDovahWorld, Display, TEXT("character menu: done"));
}

// ---- Shared bits for the HUD's game texts ----------------------------------------------------------------------------
void NeedStrings(ADovahWorld* W) { if (W->Game.Strings.IsEmpty()) GameFiles::LoadStrings(W->Game, FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GAME_DATA")), W->Archives, W->InArchive); }
FString SubText(ADovahWorld* W, const FRecordInfo& R, const TCHAR* Sig) { FString T; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sig && T.IsEmpty()) T = W->Game.Text(R.Plugin, P, L); }); return T; }
FString GmstText(ADovahWorld* W, const FString& Edid)   // a text game setting (GMST DATA), "" when no plugin has it
{
	static TMap<FString, uint32> Ids;
	if (Ids.IsEmpty()) for (const TPair<uint32, FRecordInfo>& It : W->Game.Records) if (It.Value.Sig == TEXT("GMST") && It.Value.Edid.StartsWith(TEXT("s"))) Ids.Add(It.Value.Edid, It.Key);   // FString keys: case does not count
	const uint32* Id = Ids.Find(Edid); NeedStrings(W);
	return Id ? SubText(W, W->Game.Records[*Id], TEXT("DATA")) : FString();
}
static bool Gd(FSwfPlayer& M, const TCHAR* Name, TArray<FSwfPlayer::FArg> Args)   // a GameDelegate callback the movie registered (addCallBack)
{
	Args.Insert(FSwfPlayer::FArg(Name), 0);
	return M.Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), Args);
}
FPapVal& ADovahHud::PlayerState(ADovahWorld* W, const TCHAR* Key) { return W->Quests->State.FindOrAdd(FPapObj{PlayerRef, -1}).FindOrAdd(Key); }   // FQuestRun::State on the player (made when missing)
static bool Pressed(APlayerController* Pc, const FString& Event, const FKey& Else)   // the game's key for a controlmap.txt event (DkG_<event>), else Else
{
	if (!Pc->PlayerInput) return false;
	const TArray<FInputActionKeyMapping>& Ks = Pc->PlayerInput->GetKeysForAction(FName(TEXT("DkG_") + Event));
	bool b = false; for (const FInputActionKeyMapping& K : Ks) b |= Pc->WasInputKeyJustPressed(K.Key);
	return Ks.IsEmpty() && Else.IsValid() ? Pc->WasInputKeyJustPressed(Else) : b;
}
// Alias text tags (OpenSky journal.md "Alias text"; CK wiki Text Replacement): <Alias=Name> / <Alias.Qualifier=Name> = the name of
// what fills that alias of the quest (<Alias=Player> = the player's name); a tag that cannot be resolved stays as written, so a
// missing fill shows. ponytail: the qualifier is only parsed (one name per ref); pronoun tags (<Alias.Pronoun...=>) stay as written.
FString AliasText(ADovahWorld* W, uint32 Quest, const FString& T)
{
	if (!W->Quests || !T.Contains(TEXT("<Alias"))) return T;
	const FQuestRun::FRun* Run = W->Quests->Quests.Find(Quest);
	FString O; int32 i = 0;
	while (i < T.Len())
	{
		const int32 a = T.Find(TEXT("<Alias"), ESearchCase::IgnoreCase, ESearchDir::FromStart, i);
		if (a < 0) { O += T.Mid(i); break; }
		O += T.Mid(i, a - i);
		const int32 e = T.Find(TEXT(">"), ESearchCase::CaseSensitive, ESearchDir::FromStart, a), q = T.Find(TEXT("="), ESearchCase::CaseSensitive, ESearchDir::FromStart, a);
		if (e < 0) { O += T.Mid(a); break; }                                                // an unclosed < costs nothing
		FString Got;
		if (q > a && q < e && !T.Mid(a, q - a).Contains(TEXT("Pronoun")))
		{
			const FString Name = T.Mid(q + 1, e - q - 1).TrimStartAndEnd();
			if (Name.Equals(TEXT("Player"), ESearchCase::IgnoreCase)) Got = GRaceName;   // works without a Player alias
			else if (Run) for (const FQuest::FAlias& A : Run->Q.Aliases) if (A.Name.Equals(Name, ESearchCase::IgnoreCase))
			{
				if (const uint32* Ref = Run->Refs.Find(int32(A.Id)); Ref && *Ref)   // the ref's base FULL (else the ref's own record FULL)
				{
					const FRef* R = W->Quests->Ref(*Ref);
					if (const FRecordInfo* B = W->Game.Records.Find(R && R->Base ? R->Base : *Ref)) Got = SubText(W, *B, TEXT("FULL"));
				}
				break;
			}
		}
		O += Got.IsEmpty() ? T.Mid(a, e - a + 1) : Got; i = e + 1;
	}
	return O;
}
// [Event] key tags (OpenSky messages.md "Help topics": ApplyButtonArt / GetButtonFromUserEvent): "[Activate]" = the key bound to
// that controlmap event (our DkG_<event> mapping); a word with no mapped key (Look is the mouse) stays as written.
static FString KeyTags(APlayerController* Pc, const FString& T)
{
	if (!Pc || !Pc->PlayerInput || !T.Contains(TEXT("["))) return T;
	FString O; int32 i = 0;
	while (i < T.Len())
	{
		const int32 a = T.Find(TEXT("["), ESearchCase::CaseSensitive, ESearchDir::FromStart, i), e = a < 0 ? -1 : T.Find(TEXT("]"), ESearchCase::CaseSensitive, ESearchDir::FromStart, a);
		if (a < 0 || e < 0) { O += T.Mid(i); break; }
		O += T.Mid(i, a - i);
		const TArray<FInputActionKeyMapping>& Ks = Pc->PlayerInput->GetKeysForAction(FName(TEXT("DkG_") + T.Mid(a + 1, e - a - 1)));
		O += Ks.Num() ? Ks[0].Key.GetDisplayName().ToString() : T.Mid(a, e - a + 1); i = e + 1;
	}
	return O;
}

// ---- Loading cover (OpenSky loading-screens.md; CK wiki LoadScreen) ----------------------------------------------------
// Over the start (until the player's cells are in and the ground is solid, at most 60 s), a load, a load door and fast travel:
// black, the game's loadingmenu.swf with a tip (a random LSCR whose conditions pass on the player, DESC), then at least 1.5 s
// from when the place is ready, then a 0.4 s fade to the world (both OpenSky's picks: the game holds as long as its load takes).
// This is also the fade in at the start of the game. A door / teleport cover (bWaitCells false) pauses the world; the start
// cover does not (the Helgen test clock runs on). ponytail: no 3D model (LSCR NNAM / RNAM / SNAM / XNAM, MOD2 camera path),
// no turn by mouse, the tip's location is the player's place after the move (OpenSky: the destination's XLCN), no
// UILoadscreenMist sound; scripts' ImageSpaceModifier fades (FQuestRun::Imods) are not drawn yet.
void ADovahWorld::Cover(bool bWaitCells) { bCover = true; bCoverWait = bWaitCells; CoverAt = 0; }

static bool GSeatFreeze = false;                                                        // frozen after New Game's cover (F8 goes on)
static double GNewGameHold = 0;                                                         // New Game's cover stays up until then (TickCover)
bool ADovahHud::TickCover(ADovahWorld* W, bool bDraw)
{
	const double Now = FPlatformTime::Seconds();
	if (W->bCover && W->CoverAt <= 0)                                                     // a new cover: pick its tip now
	{
		W->CoverAt = Now; LoadReady = 0; LoadFade = 0; LoadSwf.Reset(); LoadTip.Reset();
		static bool bFirst = true;                                                         // the first cover after the start menu = New Game: held DK_NEWGAME_COVER s (author's choice, 2026-11-09: 30),
		if (bFirst) { bFirst = false; if (GNewGameClicked) GNewGameHold = Now + Knob(TEXT("DK_NEWGAME_COVER"), 30.f); }   // so the quest's move into the cart happens under it (no menu = tests: no hold)
		if (!W->bCoverWait && !bLoadPaused) { UGameplayStatics::SetGamePaused(this, true); bLoadPaused = true; }
		NeedStrings(W);
		static TArray<uint32> Screens; if (Screens.IsEmpty()) for (const TPair<uint32, FRecordInfo>& It : W->Game.Records) if (It.Value.Sig == TEXT("LSCR")) Screens.Add(It.Key);
		TArray<FString> Tips;
		for (uint32 Id : Screens)
		{
			const FRecordInfo& R = W->Game.Records[Id]; FString Tip; TArray<FCondition> Cs;
			GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DESC")) Tip = W->Game.Text(R.Plugin, P, L); else if (S == TEXT("CTDA") && L >= 32) Cs.Add(GameFiles::Condition(W->Game, R.Plugin, P)); });
			if (!Tip.IsEmpty() && (W->Quests ? W->Quests->Pass(Cs, PlayerRef, 0) : Cs.IsEmpty())) Tips.Add(Tip);
		}
		if (Tips.Num()) LoadTip = Tips[FMath::RandRange(0, Tips.Num() - 1)];
		if (bDraw && (LoadSwf = Open(W, TEXT("loadingmenu")))) { LoadSwf->Call(TEXT("Menu_mc.FadeInMenu"), {}); LoadAsked = 0; }
		UE_LOG(LogDovahWorld, Display, TEXT("loading cover: up (%s), %d of %d screens pass, tip: %s"), W->bCoverWait ? TEXT("waits for the cells") : TEXT("door / teleport: world paused"), Tips.Num(), Screens.Num(), *LoadTip.Left(80));
	}
	if (W->bCover)
	{
		if (!LoadReady && (!W->bCoverWait || (W->bWalking && (W->Queue.IsEmpty() || Now - W->CoverAt > 20)) || Now - W->CoverAt > 60)) LoadReady = Now;   // ready: solid ground and no cell waiting for models (a moving start, the cart, keeps queueing: 20 s with ground is enough; our pick)
		bool bSeated = true; FString SeatWhy;                                                 // New Game: the cover also waits for the player on the cart (Rides) near its origin (DK_NEWGAME_SEAT cm, 200)
		if (GNewGameHold > 0 && Now - W->CoverAt < 120)
		{
			const ADovahWorld::FRide* Rd = W->Rides.Find(PlayerRef); const UStaticMeshComponent* V = Rd ? W->Moveable.FindRef(Rd->Vehicle) : nullptr; const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0);
			const float D = V && Pw ? float(FVector::Dist(V->GetComponentLocation(), Pw->GetActorLocation())) : -1.f;
			bSeated = D >= 0 && D < Knob(TEXT("DK_NEWGAME_SEAT"), 200.f);
			SeatWhy = !Rd ? TEXT("not on a cart") : !V ? TEXT("cart not drawn") : FString::Printf(TEXT("%.0f cm from the cart"), D);
		}
		if (LoadReady && Now - LoadReady >= 1.5 && Now >= GNewGameHold && bSeated)
		{
			W->bCover = false; LoadFade = Now;
			if (LoadSwf) LoadSwf->Call(TEXT("Menu_mc.FadeOutMenu"), {});
			if (bLoadPaused) { UGameplayStatics::SetGamePaused(this, bStackPaused); bLoadPaused = false; }   // an open pausing menu keeps the pause
			UE_LOG(LogDovahWorld, Display, TEXT("loading cover: lifts after %.1f s"), Now - W->CoverAt);
			if (GNewGameHold > 0)                                                             // New Game: freeze here so the seat can be looked at (author's choice, 2026-11-09); F8 goes on (DK_NEWGAME_FREEZE=0: no freeze)
			{
				GNewGameHold = 0;
				const ADovahWorld::FRide* Rd = W->Rides.Find(PlayerRef); const UStaticMeshComponent* V = Rd ? W->Moveable.FindRef(Rd->Vehicle) : nullptr; const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0);
				if (V && Pw)
				{
					const FVector C = V->GetComponentLocation(), P = Pw->GetActorLocation(), L = V->GetComponentTransform().InverseTransformPositionNoScale(P);
					UE_LOG(LogDovahWorld, Display, TEXT("new game seat: cart %08X at %s rot %s; player at %s = %.0f cm away, in the cart's frame %s (real game: within 5 u of cart 2's origin)"), Rd->Vehicle, *C.ToString(), *V->GetComponentRotation().ToString(), *P.ToString(), FVector::Dist(C, P), *L.ToString());
				}
				else UE_LOG(LogDovahWorld, Display, TEXT("new game seat: %s (gave up waiting after 120 s)"), *SeatWhy);
				if (Knob(TEXT("DK_NEWGAME_FREEZE"), 0) != 0) { UGameplayStatics::SetGamePaused(this, true); GSeatFreeze = true; W->Notice(TEXT("Frozen at the cart seat: Pause key goes on")); }   // off by default (author's choice: "don't pause the game")
			}
		}
	}
	if (GSeatFreeze) if (APlayerController* Pc = GetOwningPlayerController(); Pc && (Pc->WasInputKeyJustPressed(EKeys::Pause) || Knob(TEXT("DK_UNFREEZE"), 0) != 0)) { GSeatFreeze = false; UGameplayStatics::SetGamePaused(this, bStackPaused); UE_LOG(LogDovahWorld, Display, TEXT("new game seat: going on")); }
	const float Fade = W->bCover ? 1.f : LoadFade > 0 ? 1.f - float(Now - LoadFade) / 0.4f : 0.f;
	if (Fade <= 0) { LoadSwf.Reset(); LoadFade = 0; return false; }
	if (!bDraw) return true;
	DrawRect(FLinearColor(0, 0, 0, Fade), 0, 0, Canvas->SizeX, Canvas->SizeY);       // during the fade: the world under a black panel going clear
	if (LoadSwf)
	{
		LoadSwf->Tick(FApp::GetDeltaTime());
		for (; LoadAsked < LoadSwf->GameCalls.Num(); ++LoadAsked)                          // the movie's own asks (FadeInMenu, its text fader)
		{
			const FString& N = LoadSwf->GameCalls[LoadAsked].Key;
			if (N == TEXT("RequestLoadingText")) LoadSwf->Call(TEXT("Menu_mc.SetLoadingText"), {LoadTip});
			if (N == TEXT("RequestPlayerInfo"))                                         // level meter: XP toward the next level (UESP Leveling: fXPLevelUpBase + fXPLevelUpMult x level)
			{ const float Need = W->LevelBase + W->LevelMult * W->Level; LoadSwf->Call(TEXT("Menu_mc.SetLevelProgress"), {double(W->Level), Need > 0 ? FMath::Clamp(W->LevelXp / Need * 100.0, 0.0, 100.0) : 0.0, 1.0}); }
		}
		Paint(*LoadSwf, LoadTex);
	}
	else if (!LoadTip.IsEmpty())                                                         // no movie: the tip in plain text
	{
		float Tw, Th; GetTextSize(LoadTip, Tw, Th, GEngine->GetMediumFont(), 1.f);
		DrawText(LoadTip, FLinearColor(1, 1, 1, Fade), (Canvas->SizeX - Tw) / 2, Canvas->SizeY * 0.85f, GEngine->GetMediumFont(), 1.f);
	}
	return true;
}

// ---- Messages (OpenSky messages.md; CK wiki "Message", "Show - Message", "ShowAsHelpMessage - Message") ------------------
// Scripts post to FQuestRun::HudMsgs (DovahNatives: Debug.Notification / MessageBox, Message.Show / ShowAsHelpMessage /
// ResetHelpMessage). Text: MESG DESC, %f tokens filled from Show's floats in order (missing = 0, %% = %), cut at 1,023. A
// notification goes to hudmenu.swf ShowMessage (the movie fades it itself; the same line twice in one frame shows once); a help
// message to ShowTutorialHintText (one at a time: shown duration s, hidden interval s, again, at most maxTimes; ended for good by
// its input event); a message box (MESG DNAM bit 0, or Debug.MessageBox) through Interface\messagebox.swf (else drawn here), one at
// a time, Up / Down / Enter or the movie's buttonPress, Escape closes a one-button box. The box pauses the world (DrawMessages). ponytail: it does not wake the script with the button (Show returns 0 at
// once, so a hidden button does not shift the index); alias tags filled through the MESG QNAM quest (AliasText), [Event] key tags from the key map (KeyTags); help counts not saved.
static int32 GBoxDone = -1;   // the button the last closed box was answered with (the perk question reads it)
static uint32 GPerkAsk = 0;   // the perk rank the open sStatsPerkConfirm question is about
static int32 GLegendAsk = 0;   // the skill (+1) the open sLegendaryResetConfirm question is about
static TSet<uint32> GUntracked;   // quests the player untracked in the journal: they stay untracked (ponytail: not saved; OpenSky saves a QTRK chunk)
void UiSound(ADovahWorld* W, APlayerController* Pc, const FString& Edid)   // a UI sound by its SNDR editor ID (UIQuestNew ...), played at the player
{
	static TMap<FString, uint32> Ids;
	if (Ids.IsEmpty()) for (const TPair<uint32, FRecordInfo>& R : W->Game.Records) if (R.Value.Sig == TEXT("SNDR") && R.Value.Edid.StartsWith(TEXT("UI"))) Ids.Add(R.Value.Edid, R.Key);
	const uint32* Id = Ids.Find(Edid); const APawn* Pw = Pc ? Pc->GetPawn() : nullptr; if (!Id || !Pw) return;
	bool bLoop = false;
	if (UAudioComponent* Ac = W->MakeSound(*Id, Pw->GetActorLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(Pw->GetActorLocation()); Ac->RegisterComponent(); Ac->Play(); }
}
// The big centred notice: hudmenu.swf ShowNotification(title, status, sound, 0, 0, 0, 0, 0, "") (argument list: OpenSky
// HUDMovieBridgeMessages, unproven against the exe); the sound played here. No movie call: a plain notification "title: status".
void BigNotice(FSwfPlayer* Swf, ADovahWorld* W, APlayerController* Pc, const FString& Title, const FString& Status, const TCHAR* Sound)
{
	const TArray<FSwfPlayer::FArg> A{Title, Status, FString(Sound), 0.0, 0.0, 0.0, 0.0, 0.0, TEXT("")};
	const bool bSwf = Swf && (Swf->Call(TEXT("HUDMovieBaseInstance.ShowNotification"), A) || Swf->Call(TEXT("ShowNotification"), A));
	if (!bSwf && W->Quests) { FQuestRun::FHudMsg M; M.Text = Status.IsEmpty() ? Title : Title + TEXT(": ") + Status; W->Quests->HudMsgs.Add(M); }
	if (*Sound) UiSound(W, Pc, Sound);
	UE_LOG(LogDovahWorld, Display, TEXT("hud: notice%s: %s / %s"), bSwf ? TEXT("") : TEXT(" (plain)"), *Title, *Status);
}
static FString FillFloats(const FString& T, const TArray<float>& A)
{
	FString O; int32 k = 0;
	for (int32 i = 0; i < T.Len(); ++i)
	{
		if (T[i] != TEXT('%')) { O.AppendChar(T[i]); continue; }
		if (i + 1 < T.Len() && T[i + 1] == TEXT('%')) { O.AppendChar(TEXT('%')); ++i; continue; }
		int32 j = i + 1, Prec = 6;                                                     // %[flags][width][.precision]f (width: ponytail, not padded)
		while (j < T.Len() && FCString::Strchr(TEXT("-+ #0123456789"), T[j])) ++j;
		if (j < T.Len() && T[j] == TEXT('.')) { const int32 e = ++j; while (j < T.Len() && FChar::IsDigit(T[j])) ++j; Prec = j > e ? FCString::Atoi(*T.Mid(e, j - e)) : 0; }
		if (j < T.Len() && T[j] == TEXT('f')) { O += FString::Printf(TEXT("%.*f"), Prec, k < A.Num() ? A[k] : 0.f); ++k; i = j; }
		else O.AppendChar(TEXT('%'));                                                  // a % that starts no token stays
	}
	return O;
}

void ADovahHud::TickMessages(ADovahWorld* W, APlayerController* Pc)
{
	if (!W->Quests) return;
	const float Dt = FApp::GetDeltaTime();
	// Quest notices (OpenSky journal.md "HUD notices"): a journal quest (DNAM type not 0) whose first objective shows = started
	// (title over sHUDStarted, UIQuestNew); done after it started = completed (sHUDCompleted, UIQuestComplete); an objective newly
	// shown = its line as a notification (UIObjectiveNew). The first look only records (quests already running show nothing).
	// ponytail: no failed notice (FRun keeps no failed flag), misc quests (type 6) get only the objective line, a quick load shows
	// the differences it makes. Knob DK_QUEST_NOTICES=0 = off.
	static TMap<uint32, TPair<uint8, TMap<int32, uint8>>> QSeen; static bool bQPrimed = false;   // quest -> (1 started shown, 2 done shown), objective flags seen
	if (Knob(TEXT("DK_QUEST_NOTICES"), 1) != 0)
	{
		NeedStrings(W);
		auto Or = [W](const TCHAR* G, const TCHAR* Def) { const FString T = GmstText(W, G); return T.IsEmpty() ? FString(Def) : T; };
		for (TPair<uint32, FQuestRun::FRun>& Q : W->Quests->Quests)
		{
			const FQuestRun::FRun& R = Q.Value; if (R.Q.Type == 0) continue;
			TPair<uint8, TMap<int32, uint8>>& S = QSeen.FindOrAdd(Q.Key);
			bool bShows = false;
			for (const FQuest::FObjective& O : R.Q.Objectives)
			{
				const uint8 F = R.Objectives.FindRef(O.Index), Old = S.Value.FindRef(O.Index);
				if (F & 1) bShows = true;
				if (bQPrimed && (F & 1) && !(Old & 1) && !(F & 6) && !O.Text.IsEmpty()) { FQuestRun::FHudMsg M; M.Text = AliasText(W, Q.Key, O.Text); W->Quests->HudMsgs.Add(M); UiSound(W, Pc, TEXT("UIObjectiveNew")); }
				S.Value.Add(O.Index, F);
			}
			if (bQPrimed && R.Q.Type != 6 && bShows && !(S.Key & 1) && !R.bDone) BigNotice(Swf.Get(), W, Pc, R.Q.Name, Or(TEXT("sHUDStarted"), TEXT("Started")), TEXT("UIQuestNew"));
			if (bQPrimed && R.Q.Type != 6 && R.bDone && (S.Key & 1) && !(S.Key & 2)) BigNotice(Swf.Get(), W, Pc, R.Q.Name, Or(TEXT("sHUDCompleted"), TEXT("Completed")), TEXT("UIQuestComplete"));
			if (bShows && !(S.Key & 1) && !R.bDone && Knob(TEXT("DK_QUEST_TRACK"), 1) != 0 && !GUntracked.Contains(Q.Key)) Q.Value.bActive = true;   // tracked when it first shows an objective (OpenSky journal.md "Tracked quests"); knob DK_QUEST_TRACK=0: only scripts' SetActive
			if (bShows) S.Key |= 1; if (R.bDone) S.Key |= 2;
		}
		bQPrimed = true;
	}
	TSet<FString> Seen;
	for (const FQuestRun::FHudMsg& M : W->Quests->HudMsgs)
	{
		NeedStrings(W);
		const FString Ev = M.Event.ToLower();
		if (M.Kind == 3) { HelpDone.Remove(Ev); continue; }                             // ResetHelpMessage
		FString Text = M.Text; bool bBox = M.Kind == 1; TArray<FString> Buttons; TArray<TArray<uint8>> BtnConds;
		if (const FRecordInfo* R = M.Mesg ? W->Game.Records.Find(M.Mesg) : nullptr; R && R->Sig == TEXT("MESG"))
		{
			uint32 Flags = 0, Qn = 0;
			GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("DESC")) Text = W->Game.Text(R->Plugin, P, L);
				else if (S == TEXT("QNAM") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); Qn = W->Game.Global(R->Plugin, V); }   // the owning quest: its alias tags (OpenSky messages.md)
				else if (S == TEXT("DNAM") && L >= 4) FMemory::Memcpy(&Flags, P, 4);    // flags: 0x01 Message Box (UESP MESG; unproven)
				else if (S == TEXT("ITXT")) { Buttons.Add(W->Game.Text(R->Plugin, P, L)); BtnConds.AddDefaulted(); }   // a button's text; its CTDA / CIS* follow it
				else if ((S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) && BtnConds.Num())   // kept as subrecords (sig, u16 size, data) so GameFiles::Conditions reads them
				{
					TArray<uint8>& B = BtnConds.Last(); for (int32 c = 0; c < 4; ++c) B.Add(uint8(S[c])); B.Add(uint8(L & 0xFF)); B.Add(uint8(L >> 8)); B.Append(P, L);
				}
			});
			for (int32 b = Knob(TEXT("DK_MSG_CONDS"), 1) ? Buttons.Num() - 1 : -1; b >= 0; --b)   // knob DK_MSG_CONDS=0: every button shown. A button whose conditions fail on the player is hidden (CK wiki "Message"; subject = player: unchecked)
			{
				if (BtnConds[b].IsEmpty()) continue;
				FRecordInfo C; C.Sig = TEXT("MESG"); C.Plugin = R->Plugin; C.Raw = BtnConds[b];
				if (!W->Quests->Pass(GameFiles::Conditions(W->Game, C), PlayerRef, 0)) { UE_LOG(LogDovahWorld, Display, TEXT("hud: message %s button %d hidden (conditions)"), *R->Edid, b); Buttons.RemoveAt(b); }
			}
			if (M.Kind < 0) bBox = (Flags & 1) != 0;
			Text = AliasText(W, Qn, FillFloats(Text, M.Args)); for (FString& B : Buttons) B = AliasText(W, Qn, B);
		}
		Text = KeyTags(Pc, Text).Left(1023);
		if (M.Kind == 2)                                                                 // a help message: replaces the one shown
		{
			if (HelpDone.Contains(Ev) || Text.IsEmpty()) continue;
			if (bHelpOn && Swf) Swf->Call(TEXT("HUDMovieBaseInstance.ShowTutorialHintText"), {TEXT(""), 0.0});
			HelpEvent = Ev; HelpText = Text; HelpDur = M.Dur; HelpGap = M.Gap; HelpTimes = M.Times; HelpShown = 0; HelpLeft = 0; bHelpOn = false;
			continue;
		}
		if (Text.IsEmpty()) continue;
		if (bBox) { if (Buttons.IsEmpty()) { const FString Ok = GmstText(W, TEXT("sOk")); Buttons.Add(Ok.IsEmpty() ? FString(TEXT("OK")) : Ok); } Boxes.Add({Text, Buttons}); continue; }   // no button: one OK at index 0
		if (Seen.Contains(Text)) continue;
		Seen.Add(Text);
		const bool bSwf = Swf && Swf->Call(TEXT("HUDMovieBaseInstance.ShowMessage"), {Text});
		if (!bSwf) Notes.Add({Text, 3.f});                                              // no movie call: our own line, 3 s (OpenSky's pick)
		UE_LOG(LogDovahWorld, Display, TEXT("hud: notification%s: %s"), bSwf ? TEXT("") : TEXT(" (plain text)"), *Text);
	}
	W->Quests->HudMsgs.Reset();
	if (HelpEvent.IsEmpty()) return;
	float Mx = 0, My = 0; Pc->GetInputMouseDelta(Mx, My);
	if (HelpEvent == TEXT("look") ? (Mx != 0 || My != 0) : Pressed(Pc, HelpEvent, FKey()))   // the player did the event: done for good
	{
		HelpDone.Add(HelpEvent); HelpEvent.Reset();
		if (bHelpOn && Swf) Swf->Call(TEXT("HUDMovieBaseInstance.ShowTutorialHintText"), {TEXT(""), 0.0});
		bHelpOn = false; return;
	}
	if ((HelpLeft -= Dt) > 0 || (bHelpOn && HelpDur <= 0)) return;
	if (bHelpOn) { bHelpOn = false; HelpLeft = HelpGap; if (Swf) Swf->Call(TEXT("HUDMovieBaseInstance.ShowTutorialHintText"), {TEXT(""), 0.0}); return; }
	if (HelpTimes > 0 && HelpShown >= HelpTimes) { HelpEvent.Reset(); return; }
	bHelpOn = true; ++HelpShown; HelpLeft = HelpDur;
	if (Swf) Swf->Call(TEXT("HUDMovieBaseInstance.ShowTutorialHintText"), {HelpText, 1.0});
	UE_LOG(LogDovahWorld, Display, TEXT("hud: help message (%s, shown %d): %s"), *HelpEvent, HelpShown, *HelpText);
}

void ADovahHud::DrawMessages(ADovahWorld* W, APlayerController* Pc)
{
	UFont* F = GEngine->GetMediumFont(); float Y = Canvas->SizeY * 0.05f;
	for (int32 i = Notes.Num() - 1; i >= 0; --i) if ((Notes[i].Value -= FApp::GetDeltaTime()) <= 0) Notes.RemoveAt(i);
	for (int32 i = 0; i < FMath::Min(3, Notes.Num()); ++i) { DrawText(Notes[i].Key, FLinearColor::White, Canvas->SizeX * 0.03f, Y, F, 1.f); Y += 24; }   // at most 3 at once, later ones wait
	// A box pauses the world while it shows (OpenSky messages.md "Message boxes"; one stack entry for the whole queue). Knob DK_MSG_PAUSE=0: the world runs.
	if (Boxes.IsEmpty()) { if (bBoxInput) { if (APawn* Ch = Pc->GetPawn()) Ch->EnableInput(Pc); bBoxInput = false; PopMenu(TEXT("MessageBoxMenu")); } return; }
	if (!bBoxInput) { if (APawn* Ch = Pc->GetPawn()) Ch->DisableInput(Pc); bBoxInput = true; BoxPick = 0; if (Knob(TEXT("DK_MSG_PAUSE"), 1) != 0) PushMenu(TEXT("MessageBoxMenu"), true); }
	const FBoxMsg& B = Boxes[0]; const int32 N = B.Buttons.Num();
	if (Pc->WasInputKeyJustPressed(EKeys::Up)) BoxPick = (BoxPick + N - 1) % N;
	if (Pc->WasInputKeyJustPressed(EKeys::Down)) BoxPick = (BoxPick + 1) % N;
	bool bPick = Pc->WasInputKeyJustPressed(EKeys::Enter) || (N == 1 && Pc->WasInputKeyJustPressed(EKeys::Escape));
	if (!bBoxTried)                                                                         // Interface\messagebox.swf (OpenSky messages.md): its four callbacks in order; the keys stay ours
	{
		bBoxTried = true; BoxSwf = Open(W, TEXT("messagebox"));
		if (BoxSwf)
		{
			TArray<FSwfPlayer::FArg> Bs{1.0}; for (const FString& L : B.Buttons) Bs.Add(L);
			Gd(*BoxSwf, TEXT("setMessageText"), {B.Text, 0.0}); Gd(*BoxSwf, TEXT("setIsVertical"), {N > 2 ? 1.0 : 0.0}); Gd(*BoxSwf, TEXT("setIsCancellable"), {N == 1 ? 1.0 : 0.0, 0.0}); Gd(*BoxSwf, TEXT("setButtons"), Bs);
			BoxAsked = BoxSwf->GameCalls.Num();
		}
	}
	if (BoxSwf)                                                                             // ponytail: the highlighted button is not focused in the movie (its button path not read)
	{
		BoxSwf->Tick(FApp::GetDeltaTime());
		if (float Mx, My; Pc->GetMousePosition(Mx, My)) BoxSwf->Mouse(Mx, My, Canvas->SizeX, Canvas->SizeY, Pc->IsInputKeyDown(EKeys::LeftMouseButton));
		for (; BoxAsked < BoxSwf->GameCalls.Num(); ++BoxAsked) if (BoxSwf->GameCalls[BoxAsked].Key == TEXT("buttonPress")) { const TArray<FString>& V = BoxSwf->GameCalls[BoxAsked].Value; BoxPick = V.Num() ? FMath::Clamp(FCString::Atoi(*V[0]), 0, N - 1) : 0; bPick = true; }
		Paint(*BoxSwf, BoxTex);
		DrawText(FString::Printf(TEXT("> %s"), *B.Buttons[BoxPick]), FLinearColor::White, Canvas->SizeX * 0.45f, Canvas->SizeY * 0.75f, F, 1.f);
	}
	const bool bDrawn = BoxSwf.IsValid();
	if (bPick) { BoxSwf.Reset(); bBoxTried = false; }
	if (!bDrawn)                                                                            // no movie: our own box
	{
		float Tw, Th; GetTextSize(B.Text, Tw, Th, F, 1.f);
		const float Bw = FMath::Max(Tw + 60, Canvas->SizeX * 0.3f), Bh = Th + 50 + N * 28, X = (Canvas->SizeX - Bw) / 2, Top = (Canvas->SizeY - Bh) / 2;
		DrawRect(FLinearColor(0, 0, 0, 0.8f), X, Top, Bw, Bh);
		DrawText(B.Text, FLinearColor::White, X + 30, Top + 20, F, 1.f);
		for (int32 i = 0; i < N; ++i) DrawText(B.Buttons[i], i == BoxPick ? FLinearColor::White : FLinearColor(0.55f, 0.55f, 0.55f), X + 30, Top + 35 + Th + i * 28, F, 1.f);
	}
	if (!bPick) return;
	UE_LOG(LogDovahWorld, Display, TEXT("hud: message box closed with button %d (%s)"), BoxPick, *B.Buttons[BoxPick]);
	GBoxDone = BoxPick; Boxes.RemoveAt(0); BoxPick = 0;
}

// ---- Map markers, discovery, compass (OpenSky world-map.md, rendering\hud.md) -------------------------------------------
// Map markers: refs with XMRK (FRef bMapMarker, FNAM flags, FULL name, TNAM type) in the open world. Every 128 units moved, one
// nearer than GMST iMapMarkerRevealDistance (1000) is discovered (logged + a notification of its name); nearer than
// iMapMarkerVisibleDistance (12500) it shows on the compass (discovered: CompassMarkerLocations, else CompassMarkerUndiscovered).
// Quest targets: every 15 frames, the shown, unfinished objectives of each active quest: each QSTA target's alias ref, when its
// conditions pass on that ref (ponytail: the Target run-on is not set to the player). The movie gets CompassTargetDataA = 4
// numbers per marker (heading 0 = north, Flash alpha 0-100, the movie's own marker type value, Flash scale 0-100), then
// SetCompassMarkers. ponytail: discovery not saved; no world / local map, no fast travel (no map menu yet); a target in another
// space (interior vs outside) still shows its straight heading (the game points to the door: CompassMarkerQuestDoor).
void ADovahHud::TickCompass(ADovahWorld* W, APlayerController* Pc)
{
	if (++CompassFrame % 15) return;
	const APawn* Pw = Pc->GetPawn(); if (!Pw) return;
	const FVector Ue = Pw->GetActorLocation() / GameXform::CM; const FVector3f Me(Ue.X, -Ue.Y, Ue.Z);
	if (!bMarksFound)
	{
		bMarksFound = true;
		for (const TPair<uint32, FRef>& It : W->Game.Refs) if (It.Value.bMapMarker && !(It.Value.Flags & 0x20)) if (const FRecordInfo* C = W->Game.Records.Find(It.Value.Cell); C && C->World == W->Tamriel) Marks.Add(It.Key);
		UE_LOG(LogDovahWorld, Display, TEXT("hud: %d map markers in the open world"), Marks.Num());
	}
	const float* Rv = W->Gmsts.Find(TEXT("iMapMarkerRevealDistance")); const float* Vs = W->Gmsts.Find(TEXT("iMapMarkerVisibleDistance"));
	const float Reveal = Rv ? *Rv : 1000.f, Visible = Vs ? *Vs : 12500.f;               // Skyrim.esm values (OpenSky world-map.md) when no plugin has them
	const bool bCheck = !W->PlayerIn && FVector3f::Dist(Me, LastCheck) >= 128;
	if (bCheck) LastCheck = Me;
	struct FMark { float Heading; const TCHAR* Kind; };
	TArray<FMark> Show;
	auto Heading = [&Me](const FVector3f& P) { return FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(P.X - Me.X, P.Y - Me.Y)) + 360.f, 360.f); };   // 0 = north (+y), east (+x) = 90
	if (!W->PlayerIn)
		for (uint32 Id : Marks)
		{
			const FRef& R = W->Game.Refs[Id]; const FVector3f P(R.Pos[0], R.Pos[1], R.Pos[2]); const float D = FVector2f::Distance(FVector2f(P.X, P.Y), FVector2f(Me.X, Me.Y));
			if (bCheck && D < Reveal && !Found.Contains(Id))
			{
				Found.Add(Id); NeedStrings(W);
				const FString Name = W->Game.Text(R.Plugin, R.MapName.GetData(), R.MapName.Num());
				UE_LOG(LogDovahWorld, Display, TEXT("hud: map marker %08X discovered: %s (type %u, flags %02X)"), Id, *Name, R.MapType, R.MapFlags);
				if (!Name.IsEmpty()) { const FString Ds = GmstText(W, TEXT("sDiscoveredText")); BigNotice(Swf.Get(), W, Pc, Name, Ds.IsEmpty() ? FString(TEXT("Discovered")) : Ds, TEXT("")); MusicDiscovered(R.MapType); }   // the big notice: name over sDiscoveredText (OpenSky journal.md; no sound named there)
			}
			if (D < Visible) Show.Add({Heading(P), Found.Contains(Id) ? TEXT("CompassMarkerLocations") : TEXT("CompassMarkerUndiscovered")});
		}
	if (W->Quests)
		for (const TPair<uint32, FQuestRun::FRun>& Q : W->Quests->Quests)
		{
			if (!Q.Value.bRunning || Q.Value.bDone || !Q.Value.bActive) continue;
			for (const TPair<int32, uint8>& O : Q.Value.Objectives)
			{
				if (O.Value != 1) continue;                                              // shown, not completed or failed
				for (const FQuest::FObjective& Ob : Q.Value.Q.Objectives) if (Ob.Index == O.Key)
					for (const FQuest::FTarget& T : Ob.Targets)
					{
						const uint32* Ref = Q.Value.Refs.Find(T.Alias); if (!Ref || !*Ref || !W->Quests->Pass(T.Conds, *Ref, Q.Key)) continue;
						FVector3f P;
						if (ADovahWorld::FPoser* Po = W->PoserOf(*Ref); Po && Po->Mind) P = Po->Mind->Pos;   // an actor: where it stands now
						else if (const FRef* R = W->Quests->Ref(*Ref)) P = FVector3f(R->Pos[0], R->Pos[1], R->Pos[2]);
						else continue;
						Show.Add({Heading(P), TEXT("CompassMarkerQuest")});
					}
			}
		}
	if (!Swf) return;
	TArray<double> V;
	for (const FMark& M : Show) { const FString Type = Swf->Value(FString(TEXT("HUDMovieBaseInstance.")) + M.Kind); V.Append({M.Heading, 100.0, FCString::Atod(*Type), 100.0}); }   // the type value: read from the movie (a number: unchecked)
	if (V == LastMarks) return;
	LastMarks = V;
	Swf->SetNumbers(TEXT("HUDMovieBaseInstance.CompassTargetDataA"), V);
	Swf->Call(TEXT("HUDMovieBaseInstance.SetCompassMarkers"), {});
}

FString DateLine(ADovahWorld* W)   // "Sundas, 8:05 AM, 17th of Last Seed, 4E 201" (UESP Lore:Calendar): the wait and map menus
{
	static const TCHAR* Days[7] = {TEXT("Sundas"), TEXT("Morndas"), TEXT("Tirdas"), TEXT("Middas"), TEXT("Turdas"), TEXT("Fredas"), TEXT("Loredas")};
	static const TCHAR* Months[12] = {TEXT("Morning Star"), TEXT("Sun's Dawn"), TEXT("First Seed"), TEXT("Rain's Hand"), TEXT("Second Seed"), TEXT("Midyear"), TEXT("Sun's Height"), TEXT("Last Seed"), TEXT("Hearthfire"), TEXT("Frostfall"), TEXT("Sun's Dusk"), TEXT("Evening Star")};
	int32 D, Mo, Y, Wd; W->GameDate(D, Mo, Y, Wd);
	const int32 H = int32(W->Hour), Mi = int32((W->Hour - H) * 60);
	const TCHAR* Th = (D % 100 >= 11 && D % 100 <= 13) ? TEXT("th") : D % 10 == 1 ? TEXT("st") : D % 10 == 2 ? TEXT("nd") : D % 10 == 3 ? TEXT("rd") : TEXT("th");
	// Every word from a string setting, so a translated install shows its own (OpenSky game-clock.md "The date line"; names unproven); the English above when missing
	static const TCHAR* DayG[7] = {TEXT("sDaySunday"), TEXT("sDayMonday"), TEXT("sDayTuesday"), TEXT("sDayWednesday"), TEXT("sDayThursday"), TEXT("sDayFriday"), TEXT("sDaySaturday")};
	static const TCHAR* MonG[12] = {TEXT("sMonthJanuary"), TEXT("sMonthFebruary"), TEXT("sMonthMarch"), TEXT("sMonthApril"), TEXT("sMonthMay"), TEXT("sMonthJune"), TEXT("sMonthJuly"), TEXT("sMonthAugust"), TEXT("sMonthSeptember"), TEXT("sMonthOctober"), TEXT("sMonthNovember"), TEXT("sMonthDecember")};
	auto Or = [W](const TCHAR* G, const TCHAR* Def) { const FString T = GmstText(W, G); return T.IsEmpty() ? FString(Def) : T; };
	const TCHAR* ThG = (D % 100 >= 11 && D % 100 <= 13) ? TEXT("sDefaultOrdSuffix") : D % 10 == 1 ? TEXT("sFirstOrdSuffix") : D % 10 == 2 ? TEXT("sSecondOrdSuffix") : D % 10 == 3 ? TEXT("sThirdOrdSuffix") : TEXT("sDefaultOrdSuffix");
	const int32 Wi = ((Wd % 7) + 7) % 7, Mn = ((Mo % 12) + 12) % 12;
	return FString::Printf(TEXT("%s, %d:%02d %s, %d%s%s%s, 4E %d"), *Or(DayG[Wi], Days[Wi]), H % 12 ? H % 12 : 12, Mi, *Or(H < 12 ? TEXT("sTimeAM") : TEXT("sTimePM"), H < 12 ? TEXT("AM") : TEXT("PM")),
		D, *Or(ThG, Th), *Or(TEXT("sOf"), TEXT(" of ")), *Or(MonG[Mn], Months[Mn]), Y);
}
void PassHours(ADovahWorld* W, float Hours)   // game time passes in 15-minute steps (wait, fast travel), each one aging the weather and running the scripts for it
{
	for (int32 s = 0, N = FMath::RoundToInt(Hours * 4); s < N; ++s)
	{
		W->Hour += 0.25; if (W->Hour >= 24) { W->DaysGone += 1; W->Hour -= 24; }
		W->WeatherAge += 0.25f;
		if (W->Quests && W->TimeScale > 0) W->Quests->Tick(900.f / W->TimeScale);     // that game time as real seconds at the timescale (OnUpdateGameTime, WaitGameTime, timed effects)
	}
}

// ---- Wait (OpenSky sleep-wait.md; UESP Lore:Calendar) ------------------------------------------------------------------
// The Wait key (controlmap Wait, else T) opens Interface\sleepwaitmenu.swf: InitExtensions, SetPlatform, then on
// SleepWaitMenu_mc SetSleeping(false) and SetCurrentTime(date line). Refused (HUD notification, GMST sNoWait<suffix>) in this
// order: the cell / world has Can't Wait (record flag 0x80000), a living hostile actor loaded, not on the ground. The movie's
// OK(hours): the clock moves in 15-minute steps, each one aging the weather and running the scripts for that game time
// (OpenSky; effects age with it), then health, magicka and stamina refill. ponytail: the trespass
// refusal is not checked; beds / the rest menu not built; no autosave; time passes in one frame.
static float GLastHp = -1; static double GHurtAt = -10;   // health falling in the last 1.5 s = TakingHealthDamage (wait + map refusals; ponytail: a plain hit counts too, no per-effect check)
void ADovahHud::TickWait(ADovahWorld* W, APlayerController* Pc)
{
	const double NowS = FPlatformTime::Seconds(); double& HurtAt = GHurtAt;
	if (GLastHp >= 0 && W->Av[0] < GLastHp - 0.01f) HurtAt = NowS; GLastHp = W->Av[0];
	if (!bWaitOpen)
	{
		const bool bSleep = W->bSleepAsk; W->bSleepAsk = false;                         // a bed asked (furniture): the rest menu, sNoSleep* refusals
		if (!Boxes.IsEmpty() || !MenuStack.IsEmpty() || (!bSleep && !Pressed(Pc, TEXT("Wait"), EKeys::T))) return;
		const ACharacter* Ch = Cast<ACharacter>(Pc->GetPawn()); if (!Ch) return;
		FString No;
		const FRecordInfo* Here = W->Game.Records.Find(W->PlayerIn ? W->PlayerIn : W->Tamriel);
		bool bHostile = false; for (const TSharedPtr<ADovahWorld::FPoser>& P : W->Posers) bHostile |= P->Mind && P->Mind->bHostile && !P->bDead;
		const FString Pre = bSleep ? TEXT("sNoSleep") : TEXT("sNoWait");
		if (W->Quests && PlayerState(W, TEXT("setinchargen_wait")).Truth()) No = Pre + TEXT("Default");   // Game.SetInChargen(.., abDisableWaiting) (OpenSky sleep-wait.md order; the key is set in DovahNatives)
		else if (Here && (Here->Flags & 0x80000)) No = Pre + TEXT("InCell");                 // UESP CELL / WRLD header flag "Can't Wait" (OpenSky sleep-wait.md; unproven here)
		else if (bHostile) No = Pre + TEXT("HostileActorsNear");
		else if (W->Confronter) No = Pre + TEXT("WhileAlarm");                             // a guard is confronting / pursuing the player (DovahTown; OpenSky sleep-wait.md)
		else if (Ch->GetCharacterMovement()->IsFalling()) No = Pre + TEXT("InAir");
		else if (NowS - HurtAt < 1.5) No = Pre + TEXT("TakingHealthDamage");
		if (!No.IsEmpty())
		{
			const FString T = GmstText(W, No); UE_LOG(LogDovahWorld, Display, TEXT("wait: refused (%s): %s"), *No, *T);
			if (W->Quests && !T.IsEmpty()) { FQuestRun::FHudMsg M; M.Text = T; W->Quests->HudMsgs.Add(M); }
			return;
		}
		WaitSwf = Open(W, TEXT("sleepwaitmenu")); WaitAsked = 0; WaitHours = 1; bWaitOpen = true; bWaitSleep = bSleep;
		PushMenu(TEXT("Sleep/Wait Menu"));                                              // pauses the world (OpenSky menu-mode.md)
		if (WaitSwf)
		{
			const FString Line = DateLine(W);
			WaitSwf->Call(TEXT("InitExtensions"), {}); WaitSwf->Call(TEXT("SetPlatform"), {0.0, 0.0});
			WaitSwf->Call(TEXT("SleepWaitMenu_mc.SetSleeping"), {bSleep ? 1.0 : 0.0}); WaitSwf->Call(TEXT("SleepWaitMenu_mc.SetCurrentTime"), {Line});
			UE_LOG(LogDovahWorld, Display, TEXT("wait: menu open, %s"), *Line);
		}
	}
	int32 Hours = 0; bool bClose = false;
	if (WaitSwf)
	{
		static const TPair<FKey, int32> Keys[] = {{EKeys::Left, 37}, {EKeys::Right, 39}, {EKeys::Up, 38}, {EKeys::Down, 40}, {EKeys::Enter, 13}, {EKeys::Escape, 27}, {EKeys::Tab, 9}, {EKeys::A, 65}, {EKeys::D, 68}, {EKeys::E, 69}};
		for (const TPair<FKey, int32>& K : Keys) { if (Pc->WasInputKeyJustPressed(K.Key)) WaitSwf->Key(K.Value, true); if (Pc->WasInputKeyJustReleased(K.Key)) WaitSwf->Key(K.Value, false); }
		WaitSwf->Tick(FApp::GetDeltaTime());
		for (; WaitAsked < WaitSwf->GameCalls.Num(); ++WaitAsked)
		{
			const FString& N = WaitSwf->GameCalls[WaitAsked].Key; const TArray<FString>& A = WaitSwf->GameCalls[WaitAsked].Value;
			UE_LOG(LogDovahWorld, Display, TEXT("wait: the menu asks the game: %s(%s)"), *N, *FString::Join(A, TEXT(", ")));
			if (N == TEXT("OK")) { Hours = A.Num() ? FMath::RoundToInt(FCString::Atof(*A[0])) : 1; bClose = true; }
			if (N == TEXT("Cancel")) bClose = true;
		}
		Paint(*WaitSwf, WaitTex);
	}
	else                                                                                  // no movie: a text panel, A / D the hours, Enter waits, Escape leaves
	{
		if (Pc->WasInputKeyJustPressed(EKeys::A) || Pc->WasInputKeyJustPressed(EKeys::Left)) WaitHours = FMath::Max(1, WaitHours - 1);
		if (Pc->WasInputKeyJustPressed(EKeys::D) || Pc->WasInputKeyJustPressed(EKeys::Right)) WaitHours = FMath::Min(24, WaitHours + 1);
		if (Pc->WasInputKeyJustPressed(EKeys::Enter)) { Hours = WaitHours; bClose = true; }
		if (Pc->WasInputKeyJustPressed(EKeys::Escape)) bClose = true;
		const FString T = FString::Printf(TEXT("Wait: %d hour%s  (A / D, Enter)"), WaitHours, WaitHours > 1 ? TEXT("s") : TEXT(""));
		float Tw, Th; GetTextSize(T, Tw, Th, GEngine->GetMediumFont(), 1.2f);
		DrawText(T, FLinearColor::White, (Canvas->SizeX - Tw) / 2, Canvas->SizeY * 0.5f, GEngine->GetMediumFont(), 1.2f);
	}
	if (!bClose) return;
	WaitSwf.Reset(); bWaitOpen = false; PopMenu(TEXT("Sleep/Wait Menu"));
	Hours = FMath::Clamp(Hours, 0, 24);
	const bool bSleepEv = bWaitSleep && Hours > 0 && W->Quests; bWaitSleep = false;   // RegisterForSleep scripts hear OnSleepStart / OnSleepStop (PexFile.cpp SleepEvent)
	if (bSleepEv) { const float D0 = float(FMath::FloorToDouble(W->Quests->GameDays) + W->Hour / 24.0); W->Quests->SleepEvent(true, D0, D0 + Hours / 24.f); }   // game days, as utility.getcurrentgametime
	PassHours(W, Hours);
	if (bSleepEv) W->Quests->SleepEvent(false, 0, 0, false);
	if (Hours > 0) for (int32 i = 0; i < 3; ++i) W->Av[i] = W->AvMax[i];
	UE_LOG(LogDovahWorld, Display, TEXT("wait: %d hours passed, now %.2f h"), Hours, W->Hour);
}

// ---- Text entry (OpenSky text-entry.md) --------------------------------------------------------------------------------
// A one-line name field. No game action opens it (OpenSky found none): code that wants a name sets W->TextAsk (the start text;
// " " = empty), then reads W->TextDone (1 accepted, -1 cancelled) and W->TextGot. Knob DK_TEXT_ENTRY=<text> opens it once for a
// hand test. Interface\textentry.swf puts nothing on its stage: attachMovie("TextEntryClip", "TextEntry_mc", 1), SetupButtons,
// SetPlatform; the typed text goes to TextEntry_mc.TextInputInstance.text (paths unproven, OpenSky's). Keys: a character adds it
// (up to 64), Backspace / Delete take the last one off, Enter accepts a text that is not empty (the movie's GetValidName rule),
// Escape cancels. Without the movie: a text panel. ponytail: the movie's own buttons (mouse) are not heard (no nameChange listener).
void ADovahHud::TickText(ADovahWorld* W, APlayerController* Pc)
{
	if (!bTextOpen)
	{
		static bool bKnobRead = false;
		if (!bKnobRead) { bKnobRead = true; const FString K = KnobText(TEXT("DK_TEXT_ENTRY")); if (!K.IsEmpty()) W->TextAsk = K; }
		if (W->TextAsk.IsEmpty()) return;
		TextNow = W->TextAsk.TrimStartAndEnd().Left(64); W->TextAsk.Reset(); W->TextDone = 0; bTextOpen = true;
		PushMenu(TEXT("TextEntry Menu"));                                                // menu name unproven
		TextSwf = Open(W, TEXT("textentry"));
		if (TextSwf)
		{
			TextSwf->Call(TEXT("attachMovie"), {TEXT("TextEntryClip"), TEXT("TextEntry_mc"), 1.0});
			TextSwf->Call(TEXT("TextEntry_mc.SetupButtons"), {}); TextSwf->Call(TEXT("TextEntry_mc.SetPlatform"), {0.0, 0.0});
		}
		UE_LOG(LogDovahWorld, Display, TEXT("text entry: open (%s), start text \"%s\""), TextSwf ? TEXT("textentry.swf") : TEXT("text panel"), *TextNow);
	}
	if (MenuStack.Num() && MenuStack.Last().Name != TEXT("TextEntry Menu")) return;     // a menu over it takes the keys
	static const FKey Chars[] = {EKeys::A, EKeys::B, EKeys::C, EKeys::D, EKeys::E, EKeys::F, EKeys::G, EKeys::H, EKeys::I, EKeys::J, EKeys::K, EKeys::L, EKeys::M,
		EKeys::N, EKeys::O, EKeys::P, EKeys::Q, EKeys::R, EKeys::S, EKeys::T, EKeys::U, EKeys::V, EKeys::W, EKeys::X, EKeys::Y, EKeys::Z,
		EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine, EKeys::SpaceBar, EKeys::Hyphen, EKeys::Apostrophe, EKeys::Period};
	static const TCHAR* Typed = TEXT("abcdefghijklmnopqrstuvwxyz0123456789 -'.");
	const bool bShift = Pc->IsInputKeyDown(EKeys::LeftShift) || Pc->IsInputKeyDown(EKeys::RightShift);
	for (int32 k = 0; k < UE_ARRAY_COUNT(Chars); ++k)
		if (Pc->WasInputKeyJustPressed(Chars[k]) && TextNow.Len() < 64) TextNow.AppendChar(bShift ? FChar::ToUpper(Typed[k]) : Typed[k]);
	if ((Pc->WasInputKeyJustPressed(EKeys::BackSpace) || Pc->WasInputKeyJustPressed(EKeys::Delete)) && TextNow.Len()) TextNow.LeftChopInline(1);
	int32 Done = 0;
	if (Pc->WasInputKeyJustPressed(EKeys::Enter) && !TextNow.TrimStartAndEnd().IsEmpty()) Done = 1;
	if (Pc->WasInputKeyJustPressed(EKeys::Escape)) Done = -1;
	if (TextSwf)
	{
		TextSwf->SetValue(TEXT("TextEntry_mc.TextInputInstance.text"), TextNow);
		TextSwf->Tick(FApp::GetDeltaTime()); Paint(*TextSwf, TextTex);
	}
	else
	{
		const FString T = TextNow + TEXT("_   (Enter, Escape)");
		float Tw, Th; GetTextSize(T, Tw, Th, GEngine->GetMediumFont(), 1.2f);
		DrawText(T, FLinearColor::White, (Canvas->SizeX - Tw) / 2, Canvas->SizeY * 0.5f, GEngine->GetMediumFont(), 1.2f);
	}
	if (!Done) return;
	W->TextGot = Done > 0 ? TextNow.TrimStartAndEnd() : FString(); W->TextDone = Done;
	TextSwf.Reset(); bTextOpen = false; PopMenu(TEXT("TextEntry Menu"));
	UE_LOG(LogDovahWorld, Display, TEXT("text entry: %s \"%s\""), Done > 0 ? TEXT("accepted") : TEXT("cancelled"), *W->TextGot);
}

// ---- World map + fast travel (OpenSky world-map.md) --------------------------------------------------------------------
// The map key (controlmap Quick Map, else M; outside, with the compass's markers found) opens Interface\map.swf on the stack (paused):
// WorldMap.Init, SetPlatform, SetDateString(date), SetNumMarkers(n), MarkerData = name, icon (TNAM), undiscovered per marker, then
// CreateMarkers until all are built (10 a call). Each frame MarkerData = shown, x, y, rotation per marker (x, y 0..1 over the stage),
// RefreshMarkers, SetSelectedMarker(i) (all paths unproven, OpenSky's). Shown: discovered (TickCompass) or FNAM visible (bit 1,
// unproven). Left / Right (A / D) pick the next marker, Enter (E) or the movie's MarkerClick(i) travels, Escape / Tab / M closes.
// Fast travel is refused, in this order (HUD notification, GMST name unproven where not OpenSky's): a script block
// (Game.EnableFastTravel(false): sNoFastTravelScriptBlock), undiscovered (sNoFastTravelUndiscovered), hostile actors near
// (sNoFastTravelHostileActorsNear), guards after the player (sNoFastTravelAlarm), health damage (sFastTravelNoTravelHealthDamage), in the air (sNoFastTravelInAir), over-encumbered (sNoFastTravelOverencumbered). The trip moves the
// clock by distance / (80.1 x fFastTravelSpeedMult) x TimeScale game seconds (OpenSky: NPC_Default_MT forward walk, fitted to the
// Elder Scrolls wiki table), then the player stands at the marker (game.fasttravel, with the loading cover).
// ponytail: no 3D map view (the markers sit over the paused world, the view spans all markers: no pan / zoom), no quest targets or
// custom marker on the map, no local map, no location (sNoFastTravelCell) or combat refusal (hostiles near covers it).
void ADovahHud::TickMap(ADovahWorld* W, APlayerController* Pc)
{
	const float CM = GameXform::CM;
	const APawn* Pw = Pc->GetPawn();
	if (!bMapOpen)
	{
		if (!Boxes.IsEmpty() || !MenuStack.IsEmpty() || !bMarksFound || !Pw || !Pressed(Pc, TEXT("Quick Map"), EKeys::M)) return;
		MapIds.Reset(); FBox2f Bx(ForceInit);
		for (uint32 Id : Marks) { const FRef& R = W->Game.Refs[Id]; Bx += FVector2f(R.Pos[0], R.Pos[1]); if (Found.Contains(Id) || (R.MapFlags & 1)) MapIds.Add(Id); }
		if (MapIds.IsEmpty() || !Bx.bIsValid) { UE_LOG(LogDovahWorld, Display, TEXT("map: no marker to show")); return; }
		MapBox = Bx.ExpandBy(Bx.GetSize().GetMax() * 0.05f);
		const FVector Me = Pw->GetActorLocation() / CM; MapSel = 0; float Best = FLT_MAX;
		for (int32 i = 0; i < MapIds.Num(); ++i) { const FRef& R = W->Game.Refs[MapIds[i]]; const float D = FVector2f::DistSquared(FVector2f(R.Pos[0], R.Pos[1]), FVector2f(Me.X, -Me.Y)); if (D < Best) { Best = D; MapSel = i; } }
		bMapOpen = true; PushMenu(TEXT("MapMenu"));                                         // menu name unproven
		MapSwf = Open(W, TEXT("map")); MapAsked = 0;
		if (MapSwf)
		{
			NeedStrings(W);
			MapSwf->Call(TEXT("WorldMap.Init"), {}); MapSwf->Call(TEXT("WorldMap.SetPlatform"), {0.0, 0.0}); MapSwf->Call(TEXT("WorldMap.SetDateString"), {DateLine(W)});
			MapSwf->Call(TEXT("WorldMap.SetNumMarkers"), {double(MapIds.Num())});
			TArray<FSwfPlayer::FArg> D;
			for (uint32 Id : MapIds) { const FRef& R = W->Game.Refs[Id]; D.Add(W->Game.Text(R.Plugin, R.MapName.GetData(), R.MapName.Num())); D.Add(double(R.MapType)); D.Add(Found.Contains(Id) ? 0.0 : 1.0); }
			MapSwf->SetList(TEXT("WorldMap.MarkerData"), D);
			for (int32 b = 0; b < MapIds.Num(); b += 10) MapSwf->Call(TEXT("WorldMap.CreateMarkers"), {});
			MapAsked = MapSwf->GameCalls.Num();
		}
		UE_LOG(LogDovahWorld, Display, TEXT("map: open (%s), %d markers"), MapSwf ? TEXT("map.swf") : TEXT("text panel"), MapIds.Num());
		return;                                                                               // the map key is still down this frame
	}
	if (MenuStack.Num() && MenuStack.Last().Name != TEXT("MapMenu")) return;
	const int32 N = MapIds.Num(); int32 Go = -1; bool bClose = false;
	if (Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A)) MapSel = (MapSel + N - 1) % N;
	if (Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D)) MapSel = (MapSel + 1) % N;
	if (Pc->WasInputKeyJustPressed(EKeys::Enter) || Pc->WasInputKeyJustPressed(EKeys::E)) Go = MapSel;
	if (Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab) || Pc->WasInputKeyJustPressed(EKeys::M)) bClose = true;
	const FRef& Sel = W->Game.Refs[MapIds[MapSel]];
	if (MapSwf)
	{
		TArray<FSwfPlayer::FArg> D;
		for (uint32 Id : MapIds) { const FRef& R = W->Game.Refs[Id]; D.Add(1.0); D.Add(double((R.Pos[0] - MapBox.Min.X) / MapBox.GetSize().X)); D.Add(double((MapBox.Max.Y - R.Pos[1]) / MapBox.GetSize().Y)); D.Add(0.0); }   // north up
		MapSwf->SetList(TEXT("WorldMap.MarkerData"), D); MapSwf->Call(TEXT("WorldMap.RefreshMarkers"), {}); MapSwf->Call(TEXT("WorldMap.SetSelectedMarker"), {double(MapSel)});
		for (const TPair<FString, TArray<FString>>& C : StepMenu(*MapSwf, MapTex, Pc, MapAsked, TEXT("map"), false))
		{
			if (C.Key == TEXT("MarkerClick") && C.Value.Num()) { const int32 i = FCString::Atoi(*C.Value[0]); if (MapIds.IsValidIndex(i)) Go = i; }
			if (C.Key == TEXT("ToggleMapCallback")) bClose = true;
		}
	}
	else
	{
		const FString T = FString::Printf(TEXT("Map: %s%s  (%d / %d, A / D, Enter travels)"), *W->Game.Text(Sel.Plugin, Sel.MapName.GetData(), Sel.MapName.Num()), Found.Contains(MapIds[MapSel]) ? TEXT("") : TEXT(" (undiscovered)"), MapSel + 1, N);
		float Tw, Th; GetTextSize(T, Tw, Th, GEngine->GetMediumFont(), 1.2f);
		DrawText(T, FLinearColor::White, (Canvas->SizeX - Tw) / 2, Canvas->SizeY * 0.5f, GEngine->GetMediumFont(), 1.2f);
	}
	if (Go >= 0)
	{
		const uint32 Id = MapIds[Go]; FString No;
		bool bHostile = false; for (const TSharedPtr<ADovahWorld::FPoser>& P : W->Posers) bHostile |= P->Mind && P->Mind->bHostile && !P->bDead;
		const ACharacter* Ch = Cast<ACharacter>(Pw);
		if (!Ask(W, TEXT("game.isfasttravelenabled"), 0, {}).Truth()) No = TEXT("sNoFastTravelScriptBlock");
		else if (!Found.Contains(Id)) No = TEXT("sNoFastTravelUndiscovered");
		else if (bHostile) No = TEXT("sNoFastTravelHostileActorsNear");
		else if (W->Confronter) No = TEXT("sNoFastTravelAlarm");                         // guards after the player (OpenSky world-map.md order: hostiles, alarm, health damage, air)
		else if (FPlatformTime::Seconds() - GHurtAt < 1.5) No = TEXT("sFastTravelNoTravelHealthDamage");
		else if (Ch && Ch->GetCharacterMovement()->IsFalling()) No = TEXT("sNoFastTravelInAir");
		else if (W->bOverEncumbered) No = TEXT("sNoFastTravelOverencumbered");
		if (!No.IsEmpty())
		{
			const FString T = GmstText(W, No); UE_LOG(LogDovahWorld, Display, TEXT("map: fast travel refused (%s): %s"), *No, *T);
			if (W->Quests && !T.IsEmpty()) { FQuestRun::FHudMsg M; M.Text = T; W->Quests->HudMsgs.Add(M); }
		}
		else
		{
			const FRef& R = W->Game.Refs[Id]; const FVector Me = Pw ? Pw->GetActorLocation() / CM : FVector::ZeroVector;
			const FVector From = W->PlayerIn ? FVector(LastCheck) : FVector(Me.X, -Me.Y, Me.Z);   // from an interior: the walk from the last open-world spot (TickCompass, within 128 u of the door used; ponytail: not the door's own ref)
			const float Dist = From.X > 1e8 ? 0.f : FVector::Dist(FVector(R.Pos[0], R.Pos[1], R.Pos[2]), From);   // never outside yet: no walk known
			const float Hours = Dist / (80.1f * W->Gf(TEXT("fFastTravelSpeedMult"), 1)) * W->TimeScale / 3600.f;
			bClose = true; Go = -1;
			MapSwf.Reset(); bMapOpen = false; PopMenu(TEXT("MapMenu"));
			Ask(W, TEXT("game.fasttravel"), 0, {FPapVal::Of(FPapObj{Id, -1})});
			PassHours(W, Hours);
			UE_LOG(LogDovahWorld, Display, TEXT("map: fast travel to %08X, %.0f units, %.1f game hours"), Id, Dist, Hours);
			return;
		}
	}
	if (!bClose) return;
	MapSwf.Reset(); bMapOpen = false; PopMenu(TEXT("MapMenu"));
	UE_LOG(LogDovahWorld, Display, TEXT("map: closed"));
}

// ---- Menu mode (OpenSky menu-mode.md) ---------------------------------------------------------------------------------
// The open menus by name, top last, no name twice. While any is open, input goes to the menus (the pawn's input off, held keys
// let go so none sticks); the world pauses while any open menu pauses it (each menu says so when it opens: the dialogue menu
// would not). The loading cover's own pause stays as it is. ponytail: the start / race menus keep their own input switch.
bool ADovahHud::PushMenu(const FString& Name, bool bPause)
{
	if (MenuStack.ContainsByPredicate([&](const FMenuOpen& M) { return M.Name == Name; })) { UE_LOG(LogDovahWorld, Display, TEXT("menu: %s is open already"), *Name); return false; }
	MenuStack.Add({Name, bPause}); UE_LOG(LogDovahWorld, Display, TEXT("menu: %s opens (%s)"), *Name, bPause ? TEXT("world paused") : TEXT("world runs"));
	return true;
}
void ADovahHud::PopMenu(const FString& Name) { if (MenuStack.RemoveAll([&](const FMenuOpen& M) { return M.Name == Name; })) UE_LOG(LogDovahWorld, Display, TEXT("menu: %s closes"), *Name); }
void ADovahHud::SyncMenus(APlayerController* Pc)
{
	const bool bInput = !MenuStack.IsEmpty(), bPause = MenuStack.ContainsByPredicate([](const FMenuOpen& M) { return M.bPause; });
	if (bInput != bStackInput)
	{
		bStackInput = bInput;
		if (APawn* P = Pc->GetPawn()) { if (bInput) P->DisableInput(Pc); else P->EnableInput(Pc); }
		Pc->FlushPressedKeys();                                                            // when the input target changes, not the pause
		static float PtrX = -1, PtrY = -1;                                                 // the pointer: free and shown while a menu is open, back where the last menu left it (as the start menu's switch)
		if (bInput) { Pc->bShowMouseCursor = true; FInputModeGameAndUI Im; Im.SetHideCursorDuringCapture(false); Pc->SetInputMode(Im); if (PtrX >= 0) Pc->SetMouseLocation(int32(PtrX), int32(PtrY)); }
		else { if (!Pc->GetMousePosition(PtrX, PtrY)) PtrX = -1; Pc->bShowMouseCursor = false; Pc->SetInputMode(FInputModeGameOnly()); }
	}
	if (bPause != bStackPaused) { bStackPaused = bPause; UGameplayStatics::SetGamePaused(this, bPause || bLoadPaused); }
	if (bPause) GraphicsKnobs();                                                       // the world tick that reads them stands still while paused: a setting changed in a menu still lands
}

// ---- Lockpicking panel (OpenSky locks.md "Lockpicking menu") ----------------------------------------------------------
// While the use key's lockpicking session runs (DovahPlayer TickLockpick owns its keys and the world clock), the game's
// lockpickingmenu.swf: InitExtensions, SetPlatform(0, false), SetLockInfo(skill, next level, progress 0-100, level name,
// picks), then UpdatePickAngle(degrees), UpdateLockAngle(turn x 90), UpdatePickHealth(health x 100) when they change. Call
// places: the root first, else Lockpicking_mc (unproven: not read from the movie). No movie: the text line.
// ponytail: the 3D lock (meshes\interface\lockpicking\*.nif, its Intro / Rotate / PickBreak sequences) not drawn; next level and
// progress sent as the skill + 1 and 0 (the skill's XP to next level is not read here). Not on the menu stack: the session
// already holds the player and must keep its world tick.
void ADovahHud::TickLockMenu(ADovahWorld* W)
{
	const ADovahWorld::FLockpick& L = W->Lockpick;
	if (!L.bOn) { if (bLockTried) { LockSwf.Reset(); bLockTried = false; } return; }
	auto Call = [this](const FString& F, const TArray<FSwfPlayer::FArg>& A) { return LockSwf->Call(F, A) || LockSwf->Call(TEXT("Lockpicking_mc.") + F, A); };
	if (!bLockTried)
	{
		bLockTried = true; LockSwf = Open(W, TEXT("lockpickingmenu")); for (float& S : LockSent) S = -1e9f;
		if (LockSwf) { Call(TEXT("InitExtensions"), {}); Call(TEXT("SetPlatform"), {0.0, 0.0}); }
	}
	if (!LockSwf)
	{
		DrawText(FString::Printf(TEXT("Lockpicking (%s): pick %.0f deg, lock turned %.0f%%, pick %.0f%%, %d picks left"), *L.Level, L.Pick, L.Turn * 100, L.Health * 100, L.Picks), FLinearColor::White, Canvas->SizeX * 0.35f, Canvas->SizeY * 0.7f, GEngine->GetLargeFont(), 1.2f);
		return;
	}
	if (L.Picks != LockSent[0]) { LockSent[0] = L.Picks; Call(TEXT("SetLockInfo"), {W->SkillLv[8], W->SkillLv[8] + 1, 0.0, L.Level, double(L.Picks)}); }   // SkillLv[8]: Lockpicking
	if (L.Pick != LockSent[1]) { LockSent[1] = L.Pick; Call(TEXT("UpdatePickAngle"), {L.Pick}); }
	if (L.Turn != LockSent[2]) { LockSent[2] = L.Turn; Call(TEXT("UpdateLockAngle"), {L.Turn * 90.0}); }
	if (L.Health != LockSent[3]) { LockSent[3] = L.Health; Call(TEXT("UpdatePickHealth"), {L.Health * 100.0}); }
	LockSwf->Tick(FApp::GetDeltaTime());
	Paint(*LockSwf, LockTex);
}

// ---- Inventory menu (OpenSky inventory-menu.md) -----------------------------------------------------------------------
// The Quick Inventory key (controlmap, else I) opens Interface\inventorymenu.swf (its lists merged in from "Inventory
// components\*.swf", FSwf::LinkImports): InitExtensions + SetPlatform on Menu_mc, then the rows. Categories in the game's tab
// order (names from GMST sFavorites .. sMisc, English stand-ins), the menu opens on All; rows = the player's items of that
// category, sorted by name then FormID, gold left out (a readout under PlayerInfoCard_mc), one plain object each (text, index,
// count, weight, value, equipped, enabled). Rows go to EntriesA of both lists, then the movie's own InvalidateListData
// (GameDelegate), then the selection, then focus on the item list. Left / Right change the category here (the movie's own
// category change needs its InputDelegate); Up / Down / Enter go to the movie (FSwfPlayer::bRouteKeys). Escape, Tab, the key
// again, or the movie's CloseMenu close it. Actions and the item card: below (InvAct, SendCard). ponytail: no 3D item,
// Favorites stays empty, food = ALCH ENIT flag 0x2 (unproven).
static const TCHAR* InvCats[11][3] = {{TEXT("sFavorites"), TEXT("Favorites"), TEXT("")}, {TEXT("sAllItems"), TEXT("All"), TEXT("*")}, {TEXT("sWeapons"), TEXT("Weapons"), TEXT("WEAP AMMO")},
	{TEXT("sApparel"), TEXT("Apparel"), TEXT("ARMO")}, {TEXT("sPotions"), TEXT("Potions"), TEXT("ALCH")}, {TEXT("sScrolls"), TEXT("Scrolls"), TEXT("SCRL")}, {TEXT("sFood"), TEXT("Food"), TEXT("ALCH")},
	{TEXT("sIngredients"), TEXT("Ingredients"), TEXT("INGR")}, {TEXT("sBooks"), TEXT("Books"), TEXT("BOOK")}, {TEXT("sKeys"), TEXT("Keys"), TEXT("KEYM")}, {TEXT("sMisc"), TEXT("Misc"), TEXT("MISC SLGM APPA LIGH")}};
// The rows of one owner's items in one category (shared by the inventory, container and barter menus: OpenSky barter.md "The
// two-pane list"): gold left out (counted), sorted by name then FormID. Price: 0 = the item's value, 1 = a merchant's buy price,
// 2 = the sell price (PapNatives::BarterPrice, Merchant = TradeWith).
void ADovahHud::ItemRows(ADovahWorld* W, uint32 Holder, int32 Cat, int32 Price, TArray<FInvRow>& Got, int32& Gold, float& Carried)
{
	NeedStrings(W); Got.Reset(); Gold = 0; Carried = 0;
	for (const TPair<uint32, int32>& Iv : W->Quests ? W->Quests->ItemsOf(Holder) : W->Inventory)
	{
		const FRecordInfo* R = W->Game.Records.Find(Iv.Key); if (!R || Iv.Value <= 0) continue;
		FItem It; GameFiles::Item(*R, It); Carried += It.Weight * Iv.Value;
		if (R->Edid == TEXT("Gold001")) { Gold += Iv.Value; continue; }
		bool bFood = false; if (R->Sig == TEXT("ALCH")) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("ENIT") && L >= 8) bFood = (P[4] & 2) != 0; });   // ENIT: value, flags (UESP ALCH; unproven)
		const FString Want = InvCats[Cat][2];
		const bool bIn = Want == TEXT("*") || (!Want.IsEmpty() && Want.Contains(R->Sig) && (R->Sig != TEXT("ALCH") || bFood == (Cat == 6)));
		if (!bIn) continue;
		const int32 V = Price && W->Quests ? PapNatives::BarterPrice(*W->Quests, TradeWith, Iv.Key, Price == 1) : int32(It.Value);
		FString Name = NameOf(W, Iv.Key);
		const TMap<uint32, TArray<FQuestRun::FItemCopy>>* Own = W->Quests ? W->Quests->Copies.Find(Holder) : nullptr;
		if (const TArray<FQuestRun::FItemCopy>* Cs = Own ? Own->Find(Iv.Key) : nullptr; Cs &&Cs->Num() && (R->Sig == TEXT("WEAP") || R->Sig == TEXT("ARMO")))
		{   // tempered: "Iron Sword (Fine)": level = (health - 1) x 10, names sHealthDataPrefixWeap / Armo 1..6, past 6 "Legendary +n" (OpenSky crafting.md; UESP names when missing). ponytail: one row per item, the best copy's level
			static const TCHAR* Q[6] = {TEXT("Fine"), TEXT("Superior"), TEXT("Exquisite"), TEXT("Flawless"), TEXT("Epic"), TEXT("Legendary")};
			if (const int32 Lv = FMath::RoundToInt(((*Cs)[0].Health - 1.f) * 10.f); Lv > 0)
			{
				const int32 k = FMath::Min(Lv, 6); FString T = GmstText(W, FString::Printf(TEXT("sHealthDataPrefix%s%d"), R->Sig == TEXT("WEAP") ? TEXT("Weap") : TEXT("Armo"), k)); if (T.IsEmpty()) T = Q[k - 1];
				Name += FString::Printf(TEXT(" (%s%s)"), *T.TrimStartAndEnd(), Lv > 6 ? *FString::Printf(TEXT(" +%d"), Lv - 6) : TEXT(""));
			}
		}
		Got.Add({Name, Iv.Key, Iv.Value, It.Weight, V, bFood, Holder == PlayerRef && Ask(W, TEXT("actor.isequipped"), PlayerRef, {FPapVal::Of(FPapObj{Iv.Key, -1})}).Truth()});
	}
	Got.Sort([](const FInvRow& A, const FInvRow& B) { const int32 C = A.Name.Compare(B.Name, ESearchCase::IgnoreCase); return C ? C < 0 : A.Id < B.Id; });
}
// Rows to a list pair (inventorymenu / containermenu / bartermenu share the paths, OpenSky barter.md), then InvalidateListData, the
// selection kept (clamped), focus on the item list, the item card of the selected row.
static void SendItemRows(FSwfPlayer& M, const TArray<ADovahHud::FInvRow>& Got, int32 Cat, int32 Sel, const TArray<TArray<TPair<FString, FSwfPlayer::FArg>>>& Cats)
{
	static const FString Lists = TEXT("Menu_mc.InventoryLists_mc.");
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Rows;
	for (int32 i = 0; i < Got.Num(); ++i) Rows.Add({{TEXT("text"), Got[i].Name}, {TEXT("index"), double(i)}, {TEXT("count"), double(Got[i].N)}, {TEXT("weight"), double(Got[i].Weight)}, {TEXT("value"), double(Got[i].Value)}, {TEXT("equipped"), Got[i].bOn ? 1.0 : 0.0}, {TEXT("enabled"), 1.0}});
	M.SetRows(Lists + TEXT("CategoriesListHolder.List_mc.EntriesA"), Cats);
	M.SetRows(Lists + TEXT("ItemsListHolder.List_mc.EntriesA"), Rows);
	M.Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), {TEXT("InvalidateListData")});
	M.SetValue(Lists + TEXT("CategoriesListHolder.List_mc.iSelectedIndex"), double(Cat));
	M.SetValue(Lists + TEXT("ItemsListHolder.List_mc.iSelectedIndex"), Rows.Num() ? double(FMath::Clamp(Sel, 0, Rows.Num() - 1)) : -1.0);
	M.Focus(Lists + TEXT("ItemsListHolder.List_mc"));
}
// The item card (OpenSky inventory-menu.md "Item card": UpdateItemCardInfo with one object; ICT_* page numbers read from itemcard.swf
// by OpenSky): type, name, value, weight, damage (WEAP DATA), armor (ARMO DNAM / 100). ponytail: charge and
// skill text not filled.
// An ingredient's known effects (OpenSky inventory-menu.md itemEffect0..3; UESP Skyrim:Alchemy): eating one learns its first effect, a
// brew learns each picked ingredient's effects the potion got. Kept as bits in the player's script state (ingr_known_<FormID>),
// so the save keeps them with the rest of that state. ponytail: Experimenter perk (more effects on eating) not read.
FPapVal& IngrKnown(ADovahWorld* W, uint32 Ingr) { return W->Quests->State.FindOrAdd(FPapObj{PlayerRef, -1}).FindOrAdd(FString::Printf(TEXT("ingr_known_%08X"), Ingr)); }
void LearnIngr(ADovahWorld* W, uint32 Ingr, int32 Bits) { if (W->Quests && Bits) { FPapVal& K = IngrKnown(W, Ingr); K = FPapVal::Of(K.AsInt() | Bits); } }
void ADovahHud::SendCard(FSwfPlayer& M, ADovahWorld* W, const FInvRow& Row)
{
	const FRecordInfo* R = W->Game.Records.Find(Row.Id); if (!R) return;
	const FString& S = R->Sig; FItem It; GameFiles::Item(*R, It); FWeapon Wp; double Dmg = 0;
	if (S == TEXT("WEAP") && GameFiles::Weapon(*R, Wp)) Dmg = Wp.Damage; else if (S == TEXT("AMMO")) Dmg = It.Damage;
	const double Type = S == TEXT("ARMO") ? 1 : S == TEXT("WEAP") || S == TEXT("AMMO") ? 2 : S == TEXT("BOOK") ? 4 : S == TEXT("ALCH") ? (Row.bFood ? 5 : 6) : S == TEXT("SCRL") ? 6 : S == TEXT("INGR") ? 8 : S == TEXT("KEYM") ? 9 : S == TEXT("SLGM") ? 12 : 3;
	TArray<TPair<FString, FSwfPlayer::FArg>> Card{{TEXT("type"), Type}, {TEXT("name"), Row.Name}, {TEXT("value"), double(Row.Value)}, {TEXT("weight"), double(Row.Weight)}, {TEXT("damage"), Dmg}, {TEXT("armor"), double(It.Armor) / 100}};
	// More card fields (OpenSky InventoryMenuMovieBridgeItemCard, field names from the movie's InventoryDefines): an ingredient's
	// numItemEffects + itemEffect0..3 for the known ones (IngrKnown; the movie shows $UNKNOWN for the rest), a book's
	// empty description, else "effects" = each effect's MGEF DNAM text, <mag> / <dur> filled from EFIT (FULL when no DNAM), joined ", ";
	// a weapon / armour's EITM enchantment the same way. ponytail: no stolen field (no card field name known).
	const FRecordInfo* Fx = R; if (S == TEXT("WEAP") || S == TEXT("ARMO")) { const TArray<uint32> E = IdsIn(W, *R, TEXT("EITM")); Fx = E.Num() ? W->Game.Records.Find(E[0]) : nullptr; }
	FSpell Sp; if (Fx) GameFiles::Spell(*Fx, Sp);
	if (S == TEXT("INGR"))
	{
		Card.Add({TEXT("numItemEffects"), double(Sp.Effects.Num())});
		const int32 Known = W->Quests ? IngrKnown(W, Row.Id).AsInt() : 0;
		for (int32 e = 0; e < Sp.Effects.Num() && e < 4; ++e) if (Known & (1 << e)) if (const FRecordInfo* Mg = W->Game.Records.Find(W->Game.Global(Fx->Plugin, Sp.Effects[e].Mgef))) Card.Add({FString::Printf(TEXT("itemEffect%d"), e), SubText(W, *Mg, TEXT("FULL"))});
	}
	else if (S == TEXT("BOOK")) Card.Add({TEXT("description"), TEXT("")});
	else if (Sp.Effects.Num())
	{
		TArray<FString> Lines;
		for (const FSpell::FEffect& E : Sp.Effects)
		{
			const FRecordInfo* Mg = W->Game.Records.Find(W->Game.Global(Fx->Plugin, E.Mgef)); if (!Mg) continue;
			FString T = SubText(W, *Mg, TEXT("DNAM")); if (T.IsEmpty()) T = SubText(W, *Mg, TEXT("FULL"));
			T = T.Replace(TEXT("<mag>"), *FString::FromInt(FMath::RoundToInt(E.Magnitude))).Replace(TEXT("<dur>"), *FString::FromInt(int32(E.Duration))).Replace(TEXT("<"), TEXT("")).Replace(TEXT(">"), TEXT(""));
			if (!T.IsEmpty()) Lines.Add(T);
		}
		Card.Add({TEXT("effects"), FString::Join(Lines, TEXT(", "))});
	}
	M.Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), {TEXT("UpdateItemCardInfo")}, Card);
}
void ADovahHud::PublishInventory(ADovahWorld* W)
{
	static const FString Card = TEXT("Menu_mc.BottomBar_mc.PlayerInfoCard_mc.");
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Cats;
	for (int32 c = 0; c < 11; ++c) { const FString T = GmstText(W, InvCats[c][0]); Cats.Add({{TEXT("text"), T.IsEmpty() ? FString(InvCats[c][1]) : T}, {TEXT("index"), double(c)}, {TEXT("enabled"), 1.0}}); }
	TArray<FInvRow> Got; int32 Gold = 0; float Carried = 0;
	ItemRows(W, PlayerRef, InvCat, 0, Got, Gold, Carried);
	InvSel = Got.Num() ? FMath::Clamp(InvSel, 0, Got.Num() - 1) : -1;
	SendItemRows(*Inv, Got, InvCat, InvSel, Cats);
	if (InvSel >= 0) SendCard(*Inv, W, Got[InvSel]);
	InvRows = MoveTemp(Got);
	float Most = 300;                                                                  // UESP base carry weight as a stand-in, as DovahPlayer does
	if (const float Cw = Ask(W, TEXT("actor.getactorvalue"), PlayerRef, {FPapVal::Of(FString(TEXT("CarryWeight")))}).AsFloat(); Cw > 0) Most = Cw;
	Inv->Call(Card + TEXT("PlayerGoldValue.SetText"), {FString::FromInt(Gold)});
	Inv->Call(Card + TEXT("CarryWeightValue.SetText"), {FString::Printf(TEXT("%.0f/%.0f"), Carried, Most)});
	UE_LOG(LogDovahWorld, Display, TEXT("inventory: %s, %d rows, gold %d, weight %.0f/%.0f"), InvCats[InvCat][1], InvRows.Num(), Gold, Carried, Most);
}
// Actions (OpenSky inventory-menu.md "Actions", "Refused actions"): accept (E / Enter, or the movie's ItemSelect) equips or unequips a
// weapon / armour / ammo / light, uses a potion, food, ingredient or scroll (Papyrus EquipItem: the natives' equip store, which the
// world reads: CK wiki "EquipItem - Actor" uses a potion); a book opens the book menu; R (or DropItem) drops one copy
// (ObjectReference.DropObject; a key refuses with sNoKeyDropWarning; an equipped row is unequipped first). Every change publishes
// again. ponytail: the quantity prompt (stacks over 5), favourites, the quest-item refusal not done.
void ADovahHud::InvAct(ADovahWorld* W, bool bDrop)
{
	if (!InvRows.IsValidIndex(InvSel) || !W->Quests) return;
	const uint32 Id = InvRows[InvSel].Id; const FRecordInfo* R = W->Game.Records.Find(Id); if (!R) return;
	const FPapVal It = FPapVal::Of(FPapObj{Id, -1}); const FString& S = R->Sig;
	const bool bOn = Ask(W, TEXT("actor.isequipped"), PlayerRef, {It}).Truth();
	// Refusals (OpenSky inventory-menu.md "Refused actions"): a HUD notice from the string setting, nothing done. ponytail: quest
	// items (no Quest Object alias flag kept yet), no resident cell, non-playable unequip (no playable flag read here) not refused.
	auto Refuse = [W](const TCHAR* Edid) { const FString T = GmstText(W, Edid); W->Notice(T.IsEmpty() ? FString(Edid) : T); };
	const APawn* Pawn = W->GetWorld() && W->GetWorld()->GetFirstPlayerController() ? W->GetWorld()->GetFirstPlayerController()->GetPawn() : nullptr;
	const bool bInAir = Pawn && Pawn->GetMovementComponent() && Pawn->GetMovementComponent()->IsFalling(), bSwinging = W->AttackPhase != 0;
	if (bDrop && bInAir) { Refuse(TEXT("sNoJumpWarning")); return; }
	if (bDrop && bOn && bSwinging) { Refuse(TEXT("sDropEquippedItemWarning")); return; }
	if (!bDrop && bSwinging && FString(TEXT("WEAP ARMO AMMO LIGH")).Contains(S)) { Refuse(bOn ? TEXT("sAnimationCanNotUnequip") : S == TEXT("ARMO") ? TEXT("sAnimationCanNotEquipArmor") : TEXT("sAnimationCanNotEquipWeapon")); return; }
	if (bDrop)
	{
		if (S == TEXT("KEYM")) { const FString T = GmstText(W, TEXT("sNoKeyDropWarning")); W->Notice(T.IsEmpty() ? FString(TEXT("Keys stay in your pack.")) : T); return; }
		W->DropItem(Id, 1);   // DovahPlayer: unequips the last copy, DropObject, laid in front, putdown sound
		UE_LOG(LogDovahWorld, Display, TEXT("inventory: dropped %s"), *R->Edid);
	}
	else if (S == TEXT("BOOK")) { BookId = Id; BookRef = 0; Inv.Reset(); PopMenu(TEXT("InventoryMenu")); return; }   // the book menu opens next frame (OpenSky books.md)
	else if (FString(TEXT("WEAP ARMO AMMO LIGH ALCH INGR SCRL")).Contains(S))
	{
		if (S == TEXT("INGR")) LearnIngr(W, Id, 1);                                         // eating learns the first effect
		W->UseItem(Id);   // DovahPlayer: drink / eat (SpellLands), else the equip toggle (what comes off first, outfit seeded)
		UE_LOG(LogDovahWorld, Display, TEXT("inventory: %s %s"), bOn ? TEXT("unequip") : S == TEXT("ALCH") || S == TEXT("INGR") ? TEXT("use") : TEXT("equip"), *R->Edid);
	}
	else UE_LOG(LogDovahWorld, Display, TEXT("inventory: %s %s: nothing to do with it"), *S, *R->Edid);
	PublishInventory(W);
}
void ADovahHud::TickInventory(ADovahWorld* W, APlayerController* Pc)
{
	if (!Inv)
	{
		if (!MenuStack.IsEmpty() || !Boxes.IsEmpty() || W->Lockpick.bOn || W->InBeastForm() || !Pressed(Pc, TEXT("Quick Inventory"), EKeys::I)) return;   // a beast form: no inventory (OpenSky beast-forms.md)
		Inv = Open(W, TEXT("inventorymenu")); if (!Inv) return;
		PushMenu(TEXT("InventoryMenu")); Inv->bRouteKeys = true; InvCat = 1; InvSel = 0;
		Inv->Call(TEXT("Menu_mc.InitExtensions"), {}); Inv->Call(TEXT("Menu_mc.SetPlatform"), {0.0, 0.0});
		InvAsked = Inv->GameCalls.Num();
		PublishInventory(W);
		return;                                                                            // the opening key is not a press inside the menu
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab) || Pressed(Pc, TEXT("Quick Inventory"), EKeys::I);
	if (Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A)) { InvCat = (InvCat + 10) % 11; InvSel = 0; PublishInventory(W); }
	if (Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D)) { InvCat = (InvCat + 1) % 11; InvSel = 0; PublishInventory(W); }
	const bool bUse = Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter), bDrop = Pc->WasInputKeyJustPressed(EKeys::R);
	TSharedPtr<FSwfPlayer> Keep = Inv;                                                     // an action may close the menu (a book)
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*Keep, InvTex, Pc, InvAsked, TEXT("inventory"), false))
	{
		bClose |= C.Key == TEXT("CloseMenu");
		if (!bUse && C.Key == TEXT("ItemSelect")) InvAct(W, false);                   // a click on a row (the keys act below, once)
		if (!bDrop && C.Key == TEXT("DropItem")) InvAct(W, true);
	}
	if (!Inv) return;
	const FString Sel = Inv->Value(TEXT("Menu_mc.InventoryLists_mc.ItemsListHolder.List_mc.iSelectedIndex"));
	if (const int32 Si = FCString::Atoi(*Sel); Sel.IsNumeric() && Si != InvSel && InvRows.IsValidIndex(Si)) { InvSel = Si; SendCard(*Inv, W, InvRows[Si]); }   // the movie moved the row: its card follows
	if (bUse || bDrop) InvAct(W, bDrop);
	if (bClose && Inv) { Inv.Reset(); PopMenu(TEXT("InventoryMenu")); }
}

// ---- Magic menu (OpenSky magic.md "Magic menu") ---------------------------------------------------------------------
// The Quick Magic key (controlmap, else P) opens Interface\magicmenu.swf: the inventory movie's list clips (Menu_mc.InventoryLists_mc,
// SendItemRows). Tabs: All, Spells (SPIT type 0), Powers (2 power, 3 lesser power) (type numbers unproven); rows = ADovahWorld::KnownSpells
// minus abilities, by name. Accept (E / Enter, or the movie's ItemSelect) readies the spell in the right hand, X in the left
// (ADovahWorld::ReadySpell; a power goes on the shout key there). Escape / Tab / the key again / CloseMenu close it. Knob DK_MAGIC_MENU=0:
// no magic menu. ponytail: no item card, no active effects or shouts tabs, no favourites, English tab names.
static const TCHAR* MagTabs[3] = {TEXT("All"), TEXT("Spells"), TEXT("Powers")};
void ADovahHud::PublishMagic(ADovahWorld* W)
{
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Cats;
	for (int32 c = 0; c < 3; ++c) Cats.Add({{TEXT("text"), MagTabs[c]}, {TEXT("index"), double(c)}, {TEXT("enabled"), 1.0}});
	TArray<FInvRow> Got;
	for (const uint32 S : W->KnownSpells())
	{
		const FRecordInfo* R = W->Game.Records.Find(S); FSpell Sp; if (!R || !GameFiles::Spell(*R, Sp)) continue;
		const bool bPower = Sp.Type == 2 || Sp.Type == 3;
		if ((Sp.Type != 0 && !bPower) || (MagCat == 1 && bPower) || (MagCat == 2 && !bPower)) continue;
		const bool bOn = W->Hands[0].Id == S || W->Hands[1].Id == S || W->ShoutSpell == S;
		Got.Add({NameOf(W, S), S, 1, 0.f, int32(Sp.Cost), false, bOn});
	}
	Got.Sort([](const FInvRow& A, const FInvRow& B) { const int32 C = A.Name.Compare(B.Name, ESearchCase::IgnoreCase); return C ? C < 0 : A.Id < B.Id; });
	MagSel = Got.Num() ? FMath::Clamp(MagSel, 0, Got.Num() - 1) : -1;
	SendItemRows(*Mag, Got, MagCat, MagSel, Cats);
	MagIds.Reset(); for (const FInvRow& G : Got) MagIds.Add(G.Id);
	UE_LOG(LogDovahWorld, Display, TEXT("magic: %s, %d rows"), MagTabs[MagCat], MagIds.Num());
}
void ADovahHud::TickMagic(ADovahWorld* W, APlayerController* Pc)
{
	static const bool bOff = Knob(TEXT("DK_MAGIC_MENU"), 1) == 0;
	if (bOff) return;
	if (!Mag)
	{
		if (!MenuStack.IsEmpty() || !Boxes.IsEmpty() || W->Lockpick.bOn || W->InBeastForm() || !Pressed(Pc, TEXT("Quick Magic"), EKeys::P)) return;
		Mag = Open(W, TEXT("magicmenu")); if (!Mag) return;
		PushMenu(TEXT("MagicMenu")); Mag->bRouteKeys = true; MagCat = 0; MagSel = 0;
		Mag->Call(TEXT("Menu_mc.InitExtensions"), {}); Mag->Call(TEXT("Menu_mc.SetPlatform"), {0.0, 0.0});
		MagAsked = Mag->GameCalls.Num();
		PublishMagic(W);
		return;
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab) || Pressed(Pc, TEXT("Quick Magic"), EKeys::P);
	if (Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A)) { MagCat = (MagCat + 2) % 3; MagSel = 0; PublishMagic(W); }
	if (Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D)) { MagCat = (MagCat + 1) % 3; MagSel = 0; PublishMagic(W); }
	int32 Hand = Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter) ? 1 : Pc->WasInputKeyJustPressed(EKeys::X) ? 0 : -1;
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*Mag, MagTex, Pc, MagAsked, TEXT("magic"), false)) { bClose |= C.Key == TEXT("CloseMenu"); if (Hand < 0 && C.Key == TEXT("ItemSelect")) Hand = 1; }
	const FString Sel = Mag->Value(TEXT("Menu_mc.InventoryLists_mc.ItemsListHolder.List_mc.iSelectedIndex"));
	if (const int32 Si = FCString::Atoi(*Sel); Sel.IsNumeric() && MagIds.IsValidIndex(Si)) MagSel = Si;
	if (Hand >= 0 && MagIds.IsValidIndex(MagSel))
	{
		const bool bOk = W->ReadySpell(Hand, MagIds[MagSel]);
		UE_LOG(LogDovahWorld, Display, TEXT("magic: %s to the %s hand%s"), *NameOf(W, MagIds[MagSel]), Hand ? TEXT("right") : TEXT("left"), bOk ? TEXT("") : TEXT(" (refused)"));
		PublishMagic(W);
	}
	if (bClose) { Mag.Reset(); PopMenu(TEXT("MagicMenu")); }
}

// ---- Quest journal (OpenSky journal.md, system-menu.md) ---------------------------------------------------------------
// The Journal key (controlmap, else J) opens Interface\quest_journal.swf: SetPlatform(0), InitExtensions, ShowMenu and
// SwitchPageToFront(PAGE_QUEST 0, true) on QuestJournalFader.Menu_mc (call place unproven), then the Quests page
// (QuestJournalFader.Menu_mc.QuestsFader.Page_mc). Rows: running, not finished quests whose QUST DNAM type is not 0 and that show
// an objective (flags 1 shown, 2 done, 4 failed: failed over done over shown), misc quests (type 6) folded into one
// $MISCELLANEOUS row at the end; fields text, formID, instance, type, completed, active. The picked quest: its objectives
// (text, formID, instance, completed, failed, active), its name and the newest log entry (the first log text of its current
// stage). Rows, then InvalidateData, then iSelectedIndex; an empty objective list gets ClearList. The movie owns the
// selection: its iSelectedIndex is read back each frame. Escape or the movie's CloseMenu close it. Escape with nothing open opens the
// same movie on its System page (PAGE 2, startPage, focus on its list: paths unproven); SaveGame / LoadGame = our quicksave,
// QuitToDesktop quits. ponytail: the save list, controls, settings, help pages are not answered (the movie asks inside its call). Completed quests are
// listed after the active ones; tracking: a quest is tracked when it first shows an objective (TickMessages), ToggleQuestActiveStatus flips it (answered); alias tags filled (AliasText); no Show on map,
// log conditions not run.
void ADovahHud::PublishJournal(ADovahWorld* W, int32 Pick)
{
	static const FString Page = TEXT("QuestJournalFader.Menu_mc.QuestsFader.Page_mc.");
	if (!W->Quests) return;
	NeedStrings(W);
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Rows, Objs;
	struct FObj { FString Text; uint32 Quest; uint8 F; bool bTracked; };
	TArray<TArray<FObj>> PerRow; TArray<FObj> Misc; JrnQuests.Reset();
	TArray<uint32> Ids; W->Quests->Quests.GetKeys(Ids); Ids.Sort();
	for (const uint32 Id : Ids)
	{
		const FQuestRun::FRun& R = W->Quests->Quests[Id];
		if (!R.bRunning || R.bDone || R.Q.Type == 0) continue;
		TArray<FObj> Os;
		for (const FQuest::FObjective& O : R.Q.Objectives) if (const uint8* F = R.Objectives.Find(O.Index); F && (*F & 7)) Os.Add({O.Text, Id, *F, R.bActive});
		if (Os.IsEmpty()) continue;
		if (R.Q.Type == 6) { Misc.Append(Os); continue; }
		Rows.Add({{TEXT("text"), R.Q.Name}, {TEXT("formID"), double(Id)}, {TEXT("instance"), 0.0}, {TEXT("type"), double(R.Q.Type)}, {TEXT("completed"), 0.0}, {TEXT("active"), R.bActive ? 1.0 : 0.0}});
		PerRow.Add(Os); JrnQuests.Add(Id);
	}
	if (Misc.Num()) { Rows.Add({{TEXT("text"), TEXT("$MISCELLANEOUS")}, {TEXT("formID"), 0.0}, {TEXT("instance"), 0.0}, {TEXT("type"), 0.0}, {TEXT("completed"), 0.0}, {TEXT("active"), 0.0}}); PerRow.Add(Misc); JrnQuests.Add(0); }
	for (const uint32 Id : Ids)   // the completed list: done journal quests after the active ones, completed 1 (OpenSky journal.md; misc ones stay their own rows)
	{
		const FQuestRun::FRun& R = W->Quests->Quests[Id];
		if (!R.bDone || R.Q.Type == 0) continue;
		TArray<FObj> Os; for (const FQuest::FObjective& O : R.Q.Objectives) if (const uint8* F = R.Objectives.Find(O.Index); F && (*F & 7)) Os.Add({O.Text, Id, *F, false});
		Rows.Add({{TEXT("text"), R.Q.Name}, {TEXT("formID"), double(Id)}, {TEXT("instance"), 0.0}, {TEXT("type"), double(R.Q.Type)}, {TEXT("completed"), 1.0}, {TEXT("active"), 0.0}});
		PerRow.Add(Os); JrnQuests.Add(Id);
	}
	Pick = Rows.Num() ? FMath::Clamp(Pick, 0, Rows.Num() - 1) : -1; JrnPick = Pick;
	Jrn->SetValue(Page + TEXT("bHasMiscQuests"), Misc.Num() ? 1.0 : 0.0); Jrn->SetValue(Page + TEXT("bAllowShowOnMap"), 0.0);
	Jrn->SetRows(Page + TEXT("TitleList_mc.List_mc.EntriesA"), Rows);
	Jrn->Call(Page + TEXT("TitleList_mc.List_mc.InvalidateData"), {});
	Jrn->SetValue(Page + TEXT("TitleList_mc.List_mc.iSelectedIndex"), double(Pick));
	Jrn->SetValue(Page + TEXT("NoQuestsText._visible"), Rows.IsEmpty() ? 1.0 : 0.0);
	FString Title, Desc;
	if (Pick >= 0)
	{
		for (const FObj& O : PerRow[Pick]) Objs.Add({{TEXT("text"), AliasText(W, O.Quest, O.Text)}, {TEXT("formID"), double(O.Quest)}, {TEXT("instance"), 0.0}, {TEXT("completed"), (O.F & 2) && !(O.F & 4) ? 1.0 : 0.0}, {TEXT("failed"), (O.F & 4) ? 1.0 : 0.0}, {TEXT("active"), O.bTracked && !(O.F & 6) ? 1.0 : 0.0}});
		if (const FQuestRun::FRun* R = W->Quests->Quests.Find(JrnQuests[Pick]))
		{
			Title = R->Q.Name;
			for (const FQuest::FStage& S : R->Q.Stages) if (S.Index == R->Stage && S.Logs.Num()) Desc = AliasText(W, JrnQuests[Pick], S.Logs[0].Text);
		}
		else Title = TEXT("$MISCELLANEOUS");
	}
	Jrn->SetRows(Page + TEXT("objectiveList.EntriesA"), Objs);
	Jrn->Call(Page + (Objs.IsEmpty() ? TEXT("objectiveList.ClearList") : TEXT("objectiveList.InvalidateData")), {});
	Jrn->Call(Page + TEXT("questTitleText.SetText"), {Title}); Jrn->Call(Page + TEXT("questDescriptionText.SetText"), {Desc});
	UE_LOG(LogDovahWorld, Display, TEXT("journal: %d quests, picked %d (%s), %d objectives"), Rows.Num(), Pick, *Title, Objs.Num());
}
// The System page's Settings and Controls: quest_journal.swf builds the rows itself and hands the list over (RequestGameplayOptions /
// RequestDisplayOptions / RequestAudioOptions / RequestInputMappings), reads it back at once, and takes out every settings row the
// game gave no ID. A row's ID is our own number (the movie only hands it back in OptionChange); its value comes from the player's
// SkyrimPrefs.ini with our own changes (Mods\UE5Settings\preferences.txt; an old Saved\settings.txt is still read) over it, the game's file is never written: checkbox 0 / 1, stepper =
// index, slider 0..1. The audio page also gets one row per sound category of [AudioMenu] (uID<n> = the SNCT, fVal<n>).
// Controls: one row per remappable event (ADovahWorld::KeyList): text, buttonName (the key art's symbol), buttonID, sortIndex;
// StartRemapMode(event) waits for the next key, then the list is filled again and FinishRemapMode(ok) told (false = reserved).
// ponytail: sliders whose range no file gives (look sensitivity, brightness, the fades, DDOF) get no ID, so the movie drops them:
// measure the ranges in the real game first. fHUDOpacity and the volumes as 0..1, and the Save on Pause order, are unproven.
// Only the volumes reach the world; the other values are kept and saved, nothing reads them yet. No defaultVal (the reset key).
struct FOpt { const TCHAR* Text; const TCHAR* Key; };
static const FOpt Opts[] = {{TEXT("$Invert Y"), TEXT("bInvertYValues")}, {TEXT("$Vibration"), TEXT("bGamePadRumble")}, {TEXT("$360 Controller"), TEXT("bGamepadEnable")}, {TEXT("$Difficulty"), TEXT("iDifficulty")},
	{TEXT("$Show Floating Markers"), TEXT("bShowFloatingQuestMarkers")}, {TEXT("$Save on Rest"), TEXT("bSaveOnRest")}, {TEXT("$Save on Wait"), TEXT("bSaveOnWait")}, {TEXT("$Save on Travel"), TEXT("bSaveOnTravel")},
	{TEXT("$Crosshair"), TEXT("bCrosshairEnabled")}, {TEXT("$Dialogue Subtitles"), TEXT("bDialogueSubtitles")}, {TEXT("$General Subtitles"), TEXT("bGeneralSubtitles")}, {TEXT("$HUD Opacity"), TEXT("fHUDOpacity")},
	{TEXT("$Master"), TEXT("fAudioMasterVolume")}};
static const double SaveMins[6] = {5, 10, 15, 30, 45, 60};                         // the Save on Pause stepper's options in the movie's order, then Disabled
static TSet<FString> GOptMine;                                                     // the keys changed here
static TMap<FString, double>& OptMap()                                             // every key = number of SkyrimPrefs.ini, then ours over it
{
	static TMap<FString, double> M; static bool bRead = false;
	for (int32 f = 0; f < 3 && !bRead; ++f)
	{
		const FString P = f == 2 ? SettingsFolder() / TEXT("preferences.txt") : f == 1 ? FPaths::ProjectSavedDir() / TEXT("settings.txt") : FPaths::Combine(FPlatformProcess::UserDir(), TEXT("My Games/Skyrim Special Edition/SkyrimPrefs.ini"));
		TArray<FString> Ls; FFileHelper::LoadFileToStringArray(Ls, *P);
		for (const FString& L : Ls) { FString K, V; if (!L.StartsWith(TEXT("[")) && L.Split(TEXT("="), &K, &V)) { M.Add(K.TrimStartAndEnd(), FCString::Atod(*V)); if (f) GOptMine.Add(K.TrimStartAndEnd()); } }
	}
	bRead = true; return M;
}
static void SaveOpts()
{
	TArray<FString> Out; for (const FString& K : GOptMine) Out.Add(FString::Printf(TEXT("%s=%.4f"), *K, OptMap().FindRef(K)));
	const FString File = SettingsFolder() / TEXT("preferences.txt"), Temp = File + TEXT(".tmp");
	IFileManager::Get().MakeDirectory(*SettingsFolder(), true);
	if (!FFileHelper::SaveStringArrayToFile(Out, *Temp) || !IFileManager::Get().Move(*File, *Temp, true, true)) UE_LOG(LogDovahWorld, Error, TEXT("Could not save %s"), *File);
}
TMap<FString, double>& Ue5Prefs() { return OptMap(); }
void Ue5SavePrefs() { SaveOpts(); }

void ADovahHud::TickJournal(ADovahWorld* W, APlayerController* Pc)
{
	static const FString Base = TEXT("QuestJournalFader.Menu_mc.");
	auto KeyRows = [](ADovahWorld* W)                                                   // the Controls page's rows
	{
		TArray<TTuple<FString, FString, int32>> Ks; W->KeyList(Ks); TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> R;
		for (int32 i = 0; i < Ks.Num(); ++i) R.Add({{TEXT("text"), Ks[i].Get<0>()}, {TEXT("buttonName"), Ks[i].Get<1>()}, {TEXT("buttonID"), double(Ks[i].Get<2>())}, {TEXT("sortIndex"), double(i)}});
		return R;
	};
	if (!Jrn)
	{
		const bool bResume = SettingsResumeStep() == 1;                                    // after RESTART TO APPLY: open the System page by itself, then the UE5 SETTINGS page (Ue5MenuTick)
		const bool bSys = bResume || (bEscFree && Pc->WasInputKeyJustPressed(EKeys::Escape));   // Escape: the same movie on its System page (OpenSky system-menu.md)
		if (!MenuStack.IsEmpty() || !Boxes.IsEmpty() || W->Lockpick.bOn || !(bSys || Pressed(Pc, TEXT("Journal"), EKeys::J))) return;
		Jrn = Open(W, TEXT("quest_journal")); if (!Jrn) return;
		if (bResume) SettingsResumeStep() = 2;
		PushMenu(TEXT("Journal Menu")); Jrn->bRouteKeys = true; bJrnSystem = bSys; Ue5MenuTick(*Jrn, -1);
		Jrn->OnListAsk = [this, W, KeyRows](const FString& N, const TArray<FString>&, TArray<TArray<TPair<FString, FSwfPlayer::FArg>>>& Rows)   // a list handed over: filled inside the call (the block above)
		{
			if (Ue5MenuAsk(N, Rows)) return;                                                 // the UE5 SETTINGS lists, while that row is open
			TMap<FString, double>& M = OptMap();
			auto Put =[](TArray<TPair<FString, FSwfPlayer::FArg>>& R, const TCHAR* K, double V) { for (TPair<FString, FSwfPlayer::FArg>& F : R) if (F.Key == K) { F.Value = FSwfPlayer::FArg(V); return; } R.Add({K, FSwfPlayer::FArg(V)}); };
			if (N == TEXT("RequestInputMappings"))
			{
				for (int32 i = JrnAsked; i < Jrn->GameCalls.Num(); ++i) if (Jrn->GameCalls[i].Key == TEXT("ResetControlsToDefaults")) W->SaveKeys(true);   // asked just before, in the same script run
				Rows = KeyRows(W); return;
			}
			if (!N.StartsWith(TEXT("Request")) || !N.EndsWith(TEXT("Options"))) return;
			for (TArray<TPair<FString, FSwfPlayer::FArg>>& R : Rows)
			{
				FString T; for (const TPair<FString, FSwfPlayer::FArg>& F : R) if (F.Key == TEXT("text")) T = F.Value.S;
				for (int32 i = 0; i < int32(UE_ARRAY_COUNT(Opts)); ++i) if (T == Opts[i].Text) if (const double* V = M.Find(Opts[i].Key)) { Put(R, TEXT("ID"), i); Put(R, TEXT("value"), *V); }
				if (const double* On = M.Find(TEXT("bSaveOnPause")); On && T == TEXT("$Save on Pause"))
				{
					int32 Ix = 6; const double Mn = M.FindRef(TEXT("fAutosaveEveryXMins"));
					if (*On != 0) { Ix = 0; for (int32 k = 1; k < 6; ++k) if (FMath::Abs(SaveMins[k] - Mn) < FMath::Abs(SaveMins[Ix] - Mn)) Ix = k; }
					Put(R, TEXT("ID"), 50); Put(R, TEXT("value"), Ix);
				}
			}
			if (N == TEXT("RequestAudioOptions")) for (int32 n = 0; n < 32; ++n)
				if (const double* Id = M.Find(FString::Printf(TEXT("uID%d"), n)), *V = M.Find(FString::Printf(TEXT("fVal%d"), n)); Id && V && *Id != 0)
					Rows.Add({{TEXT("text"), NameOf(W, uint32(*Id))}, {TEXT("ID"), 200.0 + n}, {TEXT("value"), *V}});
		};
		Jrn->Call(Base + TEXT("SetPlatform"), {0.0, 0.0}); Jrn->Call(Base + TEXT("InitExtensions"), {}); Jrn->Call(Base + TEXT("ShowMenu"), {}); Jrn->Call(Base + TEXT("SwitchPageToFront"), {bSys ? 2.0 : 0.0, 1.0});
		JrnAsked = Jrn->GameCalls.Num();
		if (bSys) { Jrn->Call(Base + TEXT("SystemFader.Page_mc.startPage"), {}); Jrn->Focus(Base + TEXT("SystemFader.Page_mc.CategoryList_mc")); }   // the tab change's own startPage (adds the list's itemPress listener); paths unproven
		else PublishJournal(W, 0);
		return;
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || (!bJrnSystem && Pressed(Pc, TEXT("Journal"), EKeys::J));
	const bool bSettingsInput = JrnRemap.IsEmpty() && Ue5MenuInput(*Jrn, Pc, Canvas->SizeX, Canvas->SizeY);
	if (SettingsRestartAsked()) { if (ADovahCharacter* Me = Cast<ADovahCharacter>(Pc->GetPawn())) W->QuickSave(Me); SettingsRestart(); }   // RESTART TO APPLY: save the spot, start the game again (it loads this save and reopens the page)
	if (bSettingsInput) bClose = false;
	static const TPair<FKey, int32> Keys[] = {{EKeys::Up, 38}, {EKeys::Down, 40}, {EKeys::Left, 37}, {EKeys::Right, 39}, {EKeys::Enter, 13}, {EKeys::Tab, 9}, {EKeys::W, 38}, {EKeys::S, 40}, {EKeys::A, 37}, {EKeys::D, 39}, {EKeys::E, 13}};
	if (!JrnRemap.IsEmpty())                                                           // the Controls page waits for the next key or mouse button: none of it goes to the movie
	{
		bClose = false;
		TArray<FKey> All; EKeys::GetAllKeys(All);
		for (const FKey& K : All) if (K != EKeys::AnyKey && !K.IsGamepadKey() && !K.IsAxis1D() && !K.IsAxis2D() && Pc->WasInputKeyJustPressed(K))
		{
			const bool bOk = K != EKeys::Escape && W->Remap(JrnRemap, K);                   // Escape stays the way out
			if (bOk) { W->SaveKeys(false); Jrn->Refill(KeyRows(W)); }
			Gd(*Jrn, TEXT("FinishRemapMode"), {bOk ? 1.0 : 0.0}); JrnRemap.Reset(); break;
		}
	}
	else if (!bSettingsInput)
	{
		for (const TPair<FKey, int32>& K : Keys) { if (Pc->WasInputKeyJustPressed(K.Key)) Jrn->Key(K.Value, true); if (Pc->WasInputKeyJustReleased(K.Key)) Jrn->Key(K.Value, false); }
		if (float Mx, My; Pc->GetMousePosition(Mx, My)) Jrn->Mouse(Mx, My, Canvas->SizeX, Canvas->SizeY, Pc->IsInputKeyDown(EKeys::LeftMouseButton));
	}
	Jrn->Tick(FApp::GetDeltaTime());
	{                                                                                  // the UE5 SETTINGS row: accept on it (Enter / E, or a click on the list) opens ours
		bool bAcc = JrnRemap.IsEmpty() && (Pc->WasInputKeyJustPressed(EKeys::Enter) || Pc->WasInputKeyJustPressed(EKeys::E));
		if (float Mx, My; !bAcc && Pc->WasInputKeyJustReleased(EKeys::LeftMouseButton) && Pc->GetMousePosition(Mx, My)) bAcc = Jrn->ScreenBox(TEXT("QuestJournalFader/Menu_mc/SystemFader/Page_mc/CategoryList_mc"), Canvas->SizeX, Canvas->SizeY).IsInside(FVector2f(Mx, My));
		Ue5MenuTick(*Jrn, bAcc ? 1 : 0);
	}
	const FString Sel = Jrn->Value(TEXT("QuestJournalFader.Menu_mc.QuestsFader.Page_mc.TitleList_mc.List_mc.iSelectedIndex"));
	if (const int32 S = FCString::Atoi(*Sel); !bJrnSystem && Sel.IsNumeric() && S >= 0 && S != JrnPick) PublishJournal(W, S);   // the movie moved the pick: its objectives and text follow
	for (; JrnAsked < Jrn->GameCalls.Num(); ++JrnAsked)
	{
		const FString& N = Jrn->GameCalls[JrnAsked].Key;
		UE_LOG(LogDovahWorld, Display, TEXT("journal: the menu asks the game: %s(%s)"), *N, *FString::Join(Jrn->GameCalls[JrnAsked].Value, TEXT(", ")));
		bClose |= N == TEXT("CloseMenu");
		ADovahCharacter* Ch = Cast<ADovahCharacter>(Pc->GetPawn());                       // the System page's rows (OpenSky system-menu.md "The movie's own pages"): our one quicksave
		if (Ch && (N == TEXT("SaveGame") || N == TEXT("QuickSave"))) { W->QuickSave(Ch); bClose = true; }
		if (Ch && (N == TEXT("LoadGame") || N == TEXT("QuickLoad"))) { W->QuickLoad(Ch); bClose = true; }
		if (N == TEXT("QuitToDesktop")) UKismetSystemLibrary::QuitGame(this, Pc, EQuitPreference::Quit, false);
		const TArray<FString>& A = Jrn->GameCalls[JrnAsked].Value;
		if (N == TEXT("OptionChange") && A.Num() >= 2 && !Ue5MenuChange(*Jrn, FCString::Atoi(*A[A.Num() - 2]), FCString::Atod(*A.Last())))                                 // (ID, value) of a settings row: kept, saved to our own file at once
		{
			const int32 Id = FCString::Atoi(*A[A.Num() - 2]); const double V = FCString::Atod(*A.Last()); TMap<FString, double>& M = OptMap();
			auto Keep = [&M](const FString& K, double X) { M.Add(K, X); GOptMine.Add(K); };
			if (Id >= 200) { Keep(FString::Printf(TEXT("fVal%d"), Id - 200), V); W->MenuVolume.Add(uint32(M.FindRef(FString::Printf(TEXT("uID%d"), Id - 200))), float(V)); }
			else if (Id == 50) { Keep(TEXT("bSaveOnPause"), V < 6 ? 1 : 0); if (V < 6) Keep(TEXT("fAutosaveEveryXMins"), SaveMins[FMath::Clamp(int32(V), 0, 5)]); }
			else if (Id >= 0 && Id < int32(UE_ARRAY_COUNT(Opts))) { Keep(Opts[Id].Key, V); if (Id == int32(UE_ARRAY_COUNT(Opts)) - 1) W->MasterVolume = float(V); }
			SaveOpts();
			UE_LOG(LogDovahWorld, Display, TEXT("journal: setting %d = %.4f (%d of ours in Mods\\UE5Settings\\preferences.txt)"), Id, V, GOptMine.Num());
		}
		if (N == TEXT("ResetControlsToDefaults")) W->SaveKeys(true);
		if (N == TEXT("StartRemapMode") && A.Num() >= 2) JrnRemap = A[A.Num() - 2];        // (event, the list)
		if (N == TEXT("ToggleQuestActiveStatus") && A.Num() >= 2 && W->Quests)   // (formID, instance), a response id first when the movie wants the answer: the new state (OpenSky journal.md)
			if (const uint32 Id = uint32(FCString::Atoi64(*A[A.Num() - 2])); FQuestRun::FRun* R = W->Quests->Quests.Find(Id))
			{
				R->bActive = !R->bActive; if (R->bActive) GUntracked.Remove(Id); else GUntracked.Add(Id);   // untracked stays untracked
				if (A.Num() >= 3) Jrn->Answer(A[0], R->bActive ? 1.0 : 0.0);
				UE_LOG(LogDovahWorld, Display, TEXT("journal: %s %s"), *R->Q.Name, R->bActive ? TEXT("tracked") : TEXT("untracked"));
				PublishJournal(W, JrnPick);
			}
	}
	Paint(*Jrn, JrnTex);
	if (bClose) { Ue5MenuTick(*Jrn, -1); Jrn.Reset(); JrnPick = -1; JrnRemap.Reset(); PopMenu(TEXT("Journal Menu")); }
}

// ---- Shared steps of the menus ----------------------------------------------------------------------------------------
// One frame of a menu movie: the arrow / accept keys (W S E mirror them; A D Left Right only when bLR) to the movie's Key
// listeners, the pointer, its tick, what it asked the game (logged, returned), drawn over the screen.
TArray<TPair<FString, TArray<FString>>> ADovahHud::StepMenu(FSwfPlayer& M, TObjectPtr<UTexture2D>& T, APlayerController* Pc, int32& Asked, const TCHAR* Tag, bool bLR)
{
	static const TPair<FKey, int32> Keys[] = {{EKeys::Up, 38}, {EKeys::Down, 40}, {EKeys::Enter, 13}, {EKeys::W, 38}, {EKeys::S, 40}, {EKeys::E, 13}, {EKeys::Left, 37}, {EKeys::Right, 39}, {EKeys::A, 37}, {EKeys::D, 39}};
	for (int32 i = 0; i < (bLR ? 10 : 6); ++i) { if (Pc->WasInputKeyJustPressed(Keys[i].Key)) M.Key(Keys[i].Value, true); if (Pc->WasInputKeyJustReleased(Keys[i].Key)) M.Key(Keys[i].Value, false); }
	if (float Mx, My; Pc->GetMousePosition(Mx, My)) M.Mouse(Mx, My, Canvas->SizeX, Canvas->SizeY, Pc->IsInputKeyDown(EKeys::LeftMouseButton));
	M.Tick(FApp::GetDeltaTime());
	TArray<TPair<FString, TArray<FString>>> New;
	for (; Asked < M.GameCalls.Num(); ++Asked) { New.Add(M.GameCalls[Asked]); UE_LOG(LogDovahWorld, Display, TEXT("%s: the menu asks the game: %s(%s)"), Tag, *M.GameCalls[Asked].Key, *FString::Join(M.GameCalls[Asked].Value, TEXT(", "))); }
	Paint(M, T);
	return New;
}
FString ADovahHud::NameOf(ADovahWorld* W, uint32 Id)   // FULL, else the editor ID, else the FormID
{
	const FRecordInfo* R = W->Game.Records.Find(Id); if (!R) return FString::Printf(TEXT("%08X"), Id);
	NeedStrings(W); const FString T = SubText(W, *R, TEXT("FULL"));
	return !T.IsEmpty() ? T : !R->Edid.IsEmpty() ? R->Edid : FString::Printf(TEXT("%08X"), Id);
}
TArray<uint32> ADovahHud::IdsIn(ADovahWorld* W, const FRecordInfo& R, const TCHAR* Sig)   // every FormID in every such subrecord, load order (0s dropped)
{
	TArray<uint32> Out;
	GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sig) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 V; FMemory::Memcpy(&V, P + o, 4); if (const uint32 G = V ? W->Game.Global(R.Plugin, V) : 0) Out.Add(G); } });
	return Out;
}
FPapVal ADovahHud::Ask(ADovahWorld* W, const TCHAR* Native, uint32 Self, const TArray<FPapVal>& Args)   // a Papyrus native on a ref (the natives' own state: equip, items, perks)
{
	FPapVal Ret; float Wait = 0;
	if (W->Quests) W->Quests->Native(Native, FPapObj{Self, -1}, Args, Ret, Wait);
	return Ret;
}

// ---- Dialogue menu (OpenSky dialogue-menu.md; the talk API: DovahQuests TalkOpen / TalkSay / TalkClose) -----------------
// The use key on a live, not hostile actor asks for it (W->MenuAsk "Dialogue Menu", MenuRef = the speaker). TalkOpen says the
// greeting; a goodbye greeting is only said (subtitles), no menu. Else Interface\dialoguemenu.swf opens on the stack with the world
// running: InitExtensions + SetPlatform on DialogueMenu_mc, SpeakerName, then each line of a said set: the menu's SubtitleText +
// Speak (lips, emotion, looks at the player) for its seconds, Accept cuts it. Then the rows (text, topicIndex, topicIsNew,
// responseHash) to TopicListHolder.List_mc.EntriesA, InvalidateData, iSelectedIndex, UpdateList (the engine owns the selection:
// SetSelectedTopic's argument is not the index), eMenuState TOPIC_LIST_SHOWN (1; SHOW_GREETING 0, TOPIC_CLICKED 2: the class's
// constants as OpenSky read them). Up / Down stop at the ends; Accept says the row (an Invisible Continue line says the next row at
// once; goodbye closes after its lines); Escape / Tab back out (TalkClose(true)). A menu over it (barter) takes the keys.
// ponytail: no voice timing from the movie (OnVoiceReady / SkipText / StartProgressTimer not called), the pointer not routed, the
// dialogue camera is DovahPlayer's (dialogue-camera.md: request).
void ADovahHud::TalkLinesStart(ADovahWorld* W, const FTalkSaid& S)
{
	TalkLines = S.Lines; TalkLine = -1; TalkLeft = 0; bTalkBye = S.bGoodbye; bTalkMore = S.bContinue;
	if (Talk) Talk->SetValue(TEXT("DialogueMenu_mc.eMenuState"), 2.0);                    // TOPIC_CLICKED while the lines run
}
void ADovahHud::TalkRowsShow()
{
	if (!Talk) return;
	static const FString List = TEXT("DialogueMenu_mc.TopicListHolder.List_mc.");
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Rows;
	for (const FTalkRow& R : TalkRows) Rows.Add({{TEXT("text"), R.Text}, {TEXT("topicIndex"), double(R.Topic)}, {TEXT("topicIsNew"), R.bNew ? 1.0 : 0.0}, {TEXT("responseHash"), double(R.Info)}});
	TalkSel = Rows.Num() ? FMath::Clamp(TalkSel, 0, Rows.Num() - 1) : -1;
	Talk->SetRows(List + TEXT("EntriesA"), Rows);
	Talk->Call(List + (Rows.IsEmpty() ? TEXT("ClearList") : TEXT("InvalidateData")), {});
	Talk->SetValue(List + TEXT("iSelectedIndex"), double(TalkSel)); Talk->Call(List + TEXT("UpdateList"), {});
	Talk->SetValue(TEXT("DialogueMenu_mc.eMenuState"), 1.0);
}
void ADovahHud::TickTalk(ADovahWorld* W, APlayerController* Pc)
{
	if (!Talk)
	{
		if (W->MenuAsk != TEXT("Dialogue Menu") || !MenuStack.IsEmpty()) return;
		const uint32 Who = W->MenuRef; W->MenuAsk.Reset(); W->MenuRef = 0;
		FTalkSaid G; TalkRows.Reset();
		if (!W->TalkOpen(Who, G, TalkRows)) { UE_LOG(LogDovahWorld, Display, TEXT("dialogue: %08X has no talk (no quests)"), Who); return; }
		if (G.bGoodbye) { for (const FTalkLine& L : G.Lines) W->Speak(Who, L.Fuz, PlayerRef, L.Emotion, L.EmotionValue, L.Seconds); if (G.Lines.Num()) { W->Subtitle = G.Lines[0].Text; W->SubtitleLeft = G.Lines[0].Seconds; } W->TalkClose(false); return; }   // ponytail: a many-line goodbye greeting shows its first subtitle only
		Talk = Open(W, TEXT("dialoguemenu"));
		if (!Talk) { W->TalkClose(false); return; }                                       // ponytail: no movie = no talk (no text stand-in yet)
		PushMenu(TEXT("Dialogue Menu"), false); TalkSel = 0; TalkAsked = Talk->GameCalls.Num();
		{ Talk->Call(TEXT("DialogueMenu_mc.InitExtensions"), {}); Talk->Call(TEXT("DialogueMenu_mc.SetPlatform"), {0.0, 0.0}); Talk->Call(TEXT("DialogueMenu_mc.SpeakerName.SetText"), {NameOf(W, W->Game.Refs.Contains(Who) ? W->Game.Refs.Find(Who)->Base : Who)}); Talk->SetValue(TEXT("DialogueMenu_mc.eMenuState"), 0.0); }
		TalkLinesStart(W, G);
		return;
	}
	const bool bTop = !MenuStack.IsEmpty() && MenuStack.Last().Name == TEXT("Dialogue Menu");   // barter / training over it: no keys here
	const bool bAccept = bTop && (Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter));
	bool bClose = false, bBack = false;
	if (TalkLine < TalkLines.Num())                                                         // a line set is being said
	{
		TalkLeft -= FApp::GetDeltaTime();
		if (TalkLine < 0 || TalkLeft <= 0 || bAccept)
		{
			if (++TalkLine < TalkLines.Num())
			{
				const FTalkLine& L = TalkLines[TalkLine]; TalkLeft = FMath::Max(L.Seconds, 0.5f);
				Talk->Call(TEXT("DialogueMenu_mc.SubtitleText.SetText"), {L.Text});
				W->Speak(W->TalkingTo, L.Fuz, PlayerRef, L.Emotion, L.EmotionValue, L.Seconds);
			}
			else
			{
				Talk->Call(TEXT("DialogueMenu_mc.SubtitleText.SetText"), {TEXT("")});
				FTalkSaid S;
				if (bTalkMore && TalkRows.Num() && W->TalkSay(TalkRows[0].Topic, S, TalkRows)) TalkLinesStart(W, S);   // Invisible Continue: the next line at once
				else if (bTalkBye) bClose = true;
				else { TalkSel = 0; TalkRowsShow(); }
			}
		}
	}
	else if (bTop)
	{
		const int32 N = TalkRows.Num();
		if ((Pc->WasInputKeyJustPressed(EKeys::Up) || Pc->WasInputKeyJustPressed(EKeys::W)) && TalkSel > 0) { --TalkSel; TalkRowsShow(); }
		if ((Pc->WasInputKeyJustPressed(EKeys::Down) || Pc->WasInputKeyJustPressed(EKeys::S)) && TalkSel + 1 < N) { ++TalkSel; TalkRowsShow(); }
		if (bAccept && TalkRows.IsValidIndex(TalkSel)) { FTalkSaid S; const uint32 Topic = TalkRows[TalkSel].Topic; if (W->TalkSay(Topic, S, TalkRows)) TalkLinesStart(W, S); }
		bBack = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab);
	}
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*Talk, TalkTex, Pc, TalkAsked, TEXT("dialogue"), false)) bBack |= C.Key == TEXT("CloseMenu");
	if (bClose || bBack) { W->TalkClose(bBack); Talk.Reset(); TalkLines.Reset(); PopMenu(TEXT("Dialogue Menu")); }
}

// ---- Skills menu + level up (OpenSky skills-menu.md, character-leveling.md; UESP Skyrim:Leveling) --------------------------
// The Quick Stats key (controlmap, else /) opens Interface\statsmenu.swf (InitExtensions on the root, else StatsMenuBaseInstance:
// unproven). StatsMenu.SkillStatsA = 5 per skill (level, name, meter 0-100, colour undefined, legendary 0) in ring order: the
// six magic, six warrior, six thief skills (actor values 18-23, 6-11, 12-17: the altar list's order not read, unproven). Then the
// GameDelegate callbacks: SetPlayerInfo (name, level, level meter, race, magicka / health / stamina now, most, colour),
// UpdateSkillList(false), SetDirection(ring x 20), SetStatsMode(no pick owed, perk points), SetPerkCount, SetDescriptionCard.
// Level picks owed = level - 1 - picks taken (State "level_picks" on the player); while one is owed, Interface\levelupmenu.swf is
// drawn over it (InitExtensions; Left / Right focus HealthButton / MagickaButton / StaminaButton, Enter or the movie's addHealth /
// addMagicka / addStamina spends it): +10 to that attribute (UESP), stamina also +5 carry weight, and one perk point (State
// "perk_points", the one Game.AddPerkPoints adds to). Skills page: Left / Right turn the ring, Up / Enter open the tree. Tree:
// the skill's perks (AVIF PNAM, in order), Left / Right move, Enter buys the next rank (NNAM chain) when a point is left and its
// conditions pass on the player (actor.addperk), Down / Escape back. Escape / Tab / the key close.
// Buying asks sStatsPerkConfirm yes / no first (a message box over the menu; DK_PERK_CONFIRM=0 = at once).
// The perk sky (PerkSky.cpp) draws under the movie and sends PerkNamesA from the stars; tree arrows move on the AVIF grid. ponytail: no
// legendary skills, the level meter = character XP over fXPLevelUpBase + level x fXPLevelUpMult, skill meters = XP over the next need.
static const int32 RingAv[18] = {18, 19, 20, 21, 22, 23, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17};
// PerkSky.cpp: the 3D perk sky (SceneCapture2D, drawn under the movie), AVIF grid moves, the tree-parent / playable check before a buy.
void PerkSkyTick(ADovahHud* H, ADovahWorld* W, const int32* RingAv, int32 Slot, const TArray<uint32>& Perks, int32 Sel, bool bDirty, FSwfPlayer* Stats);
void PerkSkyClosed(ADovahWorld* W); bool PerkSkyOutro(ADovahHud* H, ADovahWorld* W); bool PerkSkyBuyOk(ADovahWorld* W, uint32 Avif, uint32 Perk);
int32 PerkSkyMove(ADovahWorld* W, uint32 Avif, const TArray<uint32>& Perks, int32 Sel, int32 Dx, int32 Dy);
void ADovahHud::PublishStats(ADovahWorld* W)
{
	NeedStrings(W);
	const int32 Owed = FMath::Max(0, W->Level - 1 - PlayerState(W, TEXT("level_picks")).AsInt()), Points = PlayerState(W, TEXT("perk_points")).AsInt();
	TArray<FSwfPlayer::FArg> Sk;
	for (const int32 Av : RingAv)
	{
		const int32 k = Av - 6; const FSkill& S = W->SkillOf[k];
		const float Need = S.ImproveMult * FMath::Pow(W->SkillLv[k], W->SkillCurve) + S.ImproveOffset;
		Sk.Append({double(W->SkillLv[k]), NameOf(W, 0x44C + k), Need > 0 ? FMath::Clamp(W->SkillXp[k] / Need * 100.0, 0.0, 100.0) : 0.0, FSwfPlayer::FArg(), double(PlayerState(W, *FString::Printf(TEXT("legendary_%d"), k)).AsInt())});
	}
	Stats->SetList(TEXT("_global.StatsMenu.SkillStatsA"), Sk);
	const float LvNeed = W->LevelBase + W->Level * W->LevelMult;
	Gd(*Stats, TEXT("SetPlayerInfo"), {NameOf(W, 0x7), double(W->Level), LvNeed > 0 ? FMath::Clamp(W->LevelXp / LvNeed * 100.0, 0.0, 100.0) : 0.0, NameOf(W, W->PlayerRace),
		W->Av[1], W->AvMax[1], FSwfPlayer::FArg(), W->Av[0], W->AvMax[0], FSwfPlayer::FArg(), W->Av[2], W->AvMax[2], FSwfPlayer::FArg()});
	Gd(*Stats, TEXT("UpdateSkillList"), {0.0});
	Gd(*Stats, TEXT("SetDirection"), {double(StatsPos * 20)});
	Gd(*Stats, TEXT("SetStatsMode"), {Owed ? 0.0 : 1.0, double(Points)});
	Gd(*Stats, TEXT("SetPerkCount"), {double(Points)});
	const int32 k = RingAv[StatsPos] - 6; const FString Skill = NameOf(W, 0x44C + k);
	if (PerkPos < 0 || !PerkIds.IsValidIndex(PerkPos))
	{
		const FRecordInfo* A = W->Game.Records.Find(0x44C + k);
		Gd(*Stats, TEXT("SetDescriptionCard"), {0.0, Skill, 0.0, A ? SubText(W, *A, TEXT("DESC")) : FString(), TEXT(""), double(W->SkillLv[k]), Skill, double(PlayerState(W, *FString::Printf(TEXT("legendary_%d"), k)).AsInt())});
		Stats->SetList(TEXT("_global.StatsMenu.PerkNamesA"), {});
	}
	else
	{
		TArray<FSwfPlayer::FArg> Names;
		for (int32 i = 0; i < PerkIds.Num(); ++i) Names.Append({(i == PerkPos ? TEXT("<b>") : TEXT("")) + NameOf(W, PerkIds[i]) + (i == PerkPos ? TEXT("</b>") : TEXT("")), (i + 1.0) / (PerkIds.Num() + 1), 0.35});   // stand-in places (no perk sky)
		Stats->SetList(TEXT("_global.StatsMenu.PerkNamesA"), Names);
		const uint32 Next = PerkNext(W, PerkIds[PerkPos]); const FRecordInfo* P = W->Game.Records.Find(Next ? Next : PerkIds[PerkPos]);
		Gd(*Stats, TEXT("SetDescriptionCard"), {1.0, NameOf(W, PerkIds[PerkPos]), 0.0, P ? SubText(W, *P, TEXT("DESC")) : FString(), Next ? TEXT("") : TEXT("$MAX"), double(W->SkillLv[k]), Skill, 0.0});
	}
	UE_LOG(LogDovahWorld, Display, TEXT("stats: %s, perk %d of %d, %d points, %d picks owed"), *Skill, PerkPos, PerkIds.Num(), Points, Owed);
}
uint32 ADovahHud::PerkNext(ADovahWorld* W, uint32 Head)   // the next rank to buy of a perk (its NNAM chain), 0 = all owned
{
	if (!W->Quests) return 0;
	uint32 P = Head; for (int32 r = PapNatives::PerkRank(*W->Quests, PlayerRef, Head); r > 0 && P; --r) { const FRecordInfo* R = W->Game.Records.Find(P); const TArray<uint32> N = R ? IdsIn(W, *R, TEXT("NNAM")) : TArray<uint32>(); P = N.Num() ? N[0] : 0; }
	return P;
}
void ADovahHud::TickStats(ADovahWorld* W, APlayerController* Pc)
{
	if (!W->Quests) return;
	if (!Stats && PerkSkyOutro(this, W)) return;                                            // closing: the sky's CameraOutro still plays, keys wait
	const int32 Owed = FMath::Max(0, W->Level - 1 - PlayerState(W, TEXT("level_picks")).AsInt());
	if (!Stats)
	{
		if (!MenuStack.IsEmpty() || !Boxes.IsEmpty() || W->Lockpick.bOn || W->InBeastForm() || !Pressed(Pc, TEXT("Quick Stats"), EKeys::Slash)) return;   // a beast form: no skills menu
		Stats = Open(W, TEXT("statsmenu")); if (!Stats) return;
		PushMenu(TEXT("StatsMenu")); StatsPos = 0; PerkPos = -1; PerkIds.Reset(); LvPick = 1;
		if (!Stats->Call(TEXT("InitExtensions"), {})) Stats->Call(TEXT("StatsMenuBaseInstance.InitExtensions"), {});
		StatsAsked = Stats->GameCalls.Num();
		PublishStats(W);
		return;
	}
	if ((GPerkAsk || GLegendAsk) && !Boxes.IsEmpty()) { PerkSkyTick(this, W, RingAv, StatsPos, PerkIds, PerkPos, false, Stats.Get()); Paint(*Stats, StatsTex); return; }                  // the perk question owns the keys until it closes
	static const TCHAR* Picks[3] = {TEXT("MagickaButton"), TEXT("HealthButton"), TEXT("StaminaButton")};
	if (Owed && !LvUp) { LvUp = Open(W, TEXT("levelupmenu")); if (LvUp) { LvUp->Call(TEXT("InitExtensions"), {}); LvUp->Call(TEXT("LevelUpMenu_mc.InitExtensions"), {}); LvUp->Focus(FString(TEXT("LevelUpMenu_mc.")) + Picks[LvPick]); LvAsked = LvUp->GameCalls.Num(); MusicMoment(TEXT("LUMS")); } }
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Tab) || Pressed(Pc, TEXT("Quick Stats"), EKeys::Slash), bDirty = false;
	const bool bL = Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A), bR = Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D);
	const bool bOk = Pc->WasInputKeyJustPressed(EKeys::Enter) || Pc->WasInputKeyJustPressed(EKeys::E), bUp = Pc->WasInputKeyJustPressed(EKeys::Up) || Pc->WasInputKeyJustPressed(EKeys::W);
	const bool bBack = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Down) || Pc->WasInputKeyJustPressed(EKeys::S);
	int32 Spend = -1;                                                                       // 0 magicka, 1 health, 2 stamina (W->Av order is health, magicka, stamina)
	if (Owed)
	{
		if (bL || bR) { LvPick = (LvPick + (bR ? 1 : 2)) % 3; if (LvUp) LvUp->Focus(FString(TEXT("LevelUpMenu_mc.")) + Picks[LvPick]); }
		if (bOk) Spend = LvPick;
		if (LvUp) for (const TPair<FString, TArray<FString>>& C : StepMenu(*LvUp, LvTex, Pc, LvAsked, TEXT("levelup"), false)) Spend = C.Key == TEXT("addMagicka") ? 0 : C.Key == TEXT("addHealth") ? 1 : C.Key == TEXT("addStamina") ? 2 : Spend;
		if (Spend >= 0)
		{
			const int32 i = Spend == 0 ? 1 : Spend == 1 ? 0 : 2;
			const float* Up = W->Gmsts.Find(TEXT("iAVDhmsLevelUp")); const float* Cw = W->Gmsts.Find(TEXT("fLevelUpCarryWeightMod"));   // GMST names unproven (OpenSky character-leveling.md); 10 / 5 if missing
			W->AvMax[i] += Up ? *Up : 10.f;
			for (int32 k = 0; k < 3; ++k) W->Av[k] = W->AvMax[k];                          // a pick fully heals health, magicka, stamina (OpenSky character-leveling.md)
			if (Spend == 2) Ask(W, TEXT("actor.modactorvalue"), PlayerRef, {FPapVal::Of(FString(TEXT("CarryWeight"))), FPapVal::Of(Cw ? *Cw : 5.f)});
			PlayerState(W, TEXT("level_picks")) = FPapVal::Of(PlayerState(W, TEXT("level_picks")).AsInt() + 1);
			PlayerState(W, TEXT("perk_points")) = FPapVal::Of(FMath::Clamp(PlayerState(W, TEXT("perk_points")).AsInt() + 1, 0, 255));
			UE_LOG(LogDovahWorld, Display, TEXT("levelup: +10 %s (now %.0f), %d picks still owed"), Picks[Spend], W->AvMax[i], Owed - 1);
			if (Owed == 1) LvUp.Reset();
			bDirty = true;
		}
		bClose = false;                                                                     // the pick first (the game's own rule: unchecked)
	}
	else if (PerkPos < 0)
	{
		if (bL || bR) { StatsPos = (StatsPos + (bR ? 1 : 17)) % 18; bDirty = true; }
		if (bUp || bOk)
		{
			const FRecordInfo* A = W->Game.Records.Find(0x44C + RingAv[StatsPos] - 6);
			PerkIds = A ? IdsIn(W, *A, TEXT("PNAM")) : TArray<uint32>(); PerkIds.RemoveAll([W](uint32 P) { const FRecordInfo* R = W->Game.Records.Find(P); return !R || R->Sig != TEXT("PERK"); });
			if (PerkIds.Num()) { PerkPos = 0; bDirty = true; }
		}
		bClose |= Pc->WasInputKeyJustPressed(EKeys::Escape);
		const int32 k = RingAv[StatsPos] - 6;   // Legendary (OpenSky skills-menu.md "Legendary key"): Space (the Jump key; controlmap has no menu event) on a skill at 100 asks sLegendaryResetConfirm
		if (Pc->WasInputKeyJustPressed(EKeys::SpaceBar) && W->SkillLv[k] >= 100.f && Knob(TEXT("DK_LEGENDARY"), 1) != 0)
		{
			const FString Q = GmstText(W, TEXT("sLegendaryResetConfirm")), Y = GmstText(W, TEXT("sYes")), N = GmstText(W, TEXT("sNo"));
			Boxes.Add({Q.IsEmpty() ? FString(TEXT("Legendary: reset this skill?")) : Q, {Y.IsEmpty() ? FString(TEXT("Yes")) : Y, N.IsEmpty() ? FString(TEXT("No")) : N}});
			GLegendAsk = k + 1; GBoxDone = -1;
		}
	}
	else
	{
		// arrows: the nearest box that way on the AVIF grid (sideways counts twice); down from the lowest box, or Escape, = back to the ring;
		// a tree with no grid (every move -1): Left / Right step through the list as before
		const bool bDn = Pc->WasInputKeyJustPressed(EKeys::Down) || Pc->WasInputKeyJustPressed(EKeys::S);
		const int32 To = (bL || bR || bUp || bDn) ? PerkSkyMove(W, 0x44C + RingAv[StatsPos] - 6, PerkIds, PerkPos, bL ? -1 : bR ? 1 : 0, (bL || bR) ? 0 : bUp ? 1 : -1) : -1;
		if (To >= 0) { PerkPos = To; bDirty = true; }
		else if (bL || bR) { PerkPos = (PerkPos + (bR ? 1 : PerkIds.Num() - 1)) % PerkIds.Num(); bDirty = true; }
		else if (bBack && !bUp) { PerkPos = -1; bDirty = true; }
		if (bOk)
		{
			const uint32 Next = PerkNext(W, PerkIds[PerkPos]); const FRecordInfo* P = W->Game.Records.Find(Next);
			const int32 Points = PlayerState(W, TEXT("perk_points")).AsInt();
			const bool bTreeOk = !P || Knob(TEXT("DK_PERK_TREE_CHECK"), 1) == 0 || PerkSkyBuyOk(W, 0x44C + RingAv[StatsPos] - 6, PerkIds[PerkPos]);   // playable + an owned tree parent when FNAM asks (DK_PERK_TREE_CHECK=0: off)
			if (!P || Points <= 0 || !bTreeOk || !W->Quests->Pass(GameFiles::Conditions(W->Game, *P), PlayerRef, 0)) { UE_LOG(LogDovahWorld, Display, TEXT("stats: %s not bought (%s)"), P ? *P->Edid : TEXT("-"), !P ? TEXT("all ranks owned") : Points <= 0 ? TEXT("no perk points") : !bTreeOk ? TEXT("not playable or no tree parent owned") : TEXT("its conditions fail")); }
			else if (FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PERK_CONFIRM")) == TEXT("0")) { Ask(W, TEXT("actor.addperk"), PlayerRef, {FPapVal::Of(FPapObj{Next, -1})}); PlayerState(W, TEXT("perk_points")) = FPapVal::Of(Points - 1); UE_LOG(LogDovahWorld, Display, TEXT("stats: perk %s bought"), *P->Edid); bDirty = true; }
			else   // sStatsPerkConfirm yes / no first (OpenSky skills-menu.md "Perk question"); DK_PERK_CONFIRM=0 buys at once
			{
				const FString Q = GmstText(W, TEXT("sStatsPerkConfirm")), Y = GmstText(W, TEXT("sYes")), N = GmstText(W, TEXT("sNo"));
				Boxes.Add({Q.IsEmpty() ? FString(TEXT("Take this perk?")) : Q, {Y.IsEmpty() ? FString(TEXT("Yes")) : Y, N.IsEmpty() ? FString(TEXT("No")) : N}});
				GPerkAsk = Next; GBoxDone = -1;
			}
		}
	}
	if (GPerkAsk && Boxes.IsEmpty() && GBoxDone >= 0)                                          // the question closed: button 0 = yes buys the rank (points and conditions read again)
	{
		const uint32 Next = GPerkAsk; GPerkAsk = 0; const int32 Points = PlayerState(W, TEXT("perk_points")).AsInt();
		if (GBoxDone == 0 && Points > 0) { Ask(W, TEXT("actor.addperk"), PlayerRef, {FPapVal::Of(FPapObj{Next, -1})}); PlayerState(W, TEXT("perk_points")) = FPapVal::Of(Points - 1); UE_LOG(LogDovahWorld, Display, TEXT("stats: perk %08X bought"), Next); bDirty = true; }
		GBoxDone = -1;
	}
	if (GLegendAsk && Boxes.IsEmpty() && GBoxDone >= 0)                                        // yes: the tree cleared, one point back per owned rank, the skill to fLegendarySkillResetValue (else 15), its count + 1
	{
		const int32 k = GLegendAsk - 1; GLegendAsk = 0;
		if (GBoxDone == 0)
		{
			const FRecordInfo* A = W->Game.Records.Find(0x44C + k); int32 Back = 0;
			for (const uint32 Head : A ? IdsIn(W, *A, TEXT("PNAM")) : TArray<uint32>())
			{
				uint32 P = Head;
				for (int32 r = PapNatives::PerkRank(*W->Quests, PlayerRef, Head); r > 0 && P; --r, ++Back)
				{
					Ask(W, TEXT("actor.removeperk"), PlayerRef, {FPapVal::Of(FPapObj{P, -1})});
					const FRecordInfo* R = W->Game.Records.Find(P); const TArray<uint32> Nx = R ? IdsIn(W, *R, TEXT("NNAM")) : TArray<uint32>(); P = Nx.Num() ? Nx[0] : 0;
				}
			}
			const float* Rv = W->Gmsts.Find(TEXT("fLegendarySkillResetValue")); const float To = Rv ? *Rv : 15.f;   // Skyrim.esm has none: 15 (OpenSky skills-menu.md)
			W->SkillLv[k] = To; W->SkillXp[k] = 0;
			if (A) Ask(W, TEXT("actor.setactorvalue"), PlayerRef, {FPapVal::Of(A->Edid), FPapVal::Of(To)});   // the script store's base too
			PlayerState(W, TEXT("perk_points")) = FPapVal::Of(PlayerState(W, TEXT("perk_points")).AsInt() + Back);
			FPapVal& C = PlayerState(W, *FString::Printf(TEXT("legendary_%d"), k)); C = FPapVal::Of(C.AsInt() + 1);
			UE_LOG(LogDovahWorld, Display, TEXT("stats: skill %d made legendary (%d ranks refunded, now %.0f, count %d)"), k, Back, To, C.AsInt());
			bDirty = true;
		}
		GBoxDone = -1;
	}
	if (bDirty) PublishStats(W);
	PerkSkyTick(this, W, RingAv, StatsPos, PerkIds, PerkPos, bDirty, Stats.Get());           // the sky first: the movie paints over it
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*Stats, StatsTex, Pc, StatsAsked, TEXT("stats"), false)) bClose |= C.Key == TEXT("CloseMenu");
	if (Owed && LvUp) Paint(*LvUp, LvTex);                                               // the pick over the stats movie (OpenSky: the overlay movie)
	if (bClose) { Stats.Reset(); LvUp.Reset(); PopMenu(TEXT("StatsMenu")); PerkSkyClosed(W); }
}

// ---- Container + barter menus (OpenSky barter.md) -------------------------------------------------------------------
// Barter: Actor.ShowBarterMenu keeps the merchant as the player's State "barter_with" (DovahNatives); the HUD opens
// Interface\bartermenu.swf (over the dialogue menu too) on the merchant's stock (PapNatives::VendorBox: its chest, else itself).
// Container: the use key on a container or a corpse asks for it (W->MenuAsk "ContainerMenu", MenuRef), containermenu.swf.
// One list at a time: Q swaps sides (stand-in key), Left / Right the category; rows as the inventory's, priced by side (the
// merchant's stock at the buy price, the player's items at the sell price). E / Enter moves one copy: PapNatives::Barter (refusals:
// playerCannotAfford = sItemTooExpensive, others logged + a notice), or PapNatives::MoveItems for a container. Escape / Tab close.
// ponytail: no quantity prompt (one copy each time), no theft mark for taking from an owned container, no
// Take All, the merchant's gold not shown.
static int32 GTradeVendorGold = 0;   // the vendor's purse at the last list (ponytail: one barter menu at a time)
static uint32 GSellForLess = 0;      // the row the vendor could not afford: a second E / Enter on it sells for all the vendor's gold (OpenSky barter.md)
static FString FillInts(FString T, const TArray<int32>& A)   // each %d in turn
{
	for (int32 V : A) { const int32 i = T.Find(TEXT("%d"), ESearchCase::CaseSensitive); if (i < 0) break; T = T.Left(i) + FString::FromInt(V) + T.Mid(i + 2); }
	return T;
}
void ADovahHud::PublishTrade(ADovahWorld* W)
{
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Cats;
	for (int32 c = 1; c < 11; ++c) { const FString T = GmstText(W, InvCats[c][0]); Cats.Add({{TEXT("text"), T.IsEmpty() ? FString(InvCats[c][1]) : T}, {TEXT("index"), double(c - 1)}, {TEXT("enabled"), 1.0}}); }
	const uint32 Holder = TradeSide ? TradeBox : PlayerRef; int32 Gold = 0, G2 = 0; float Wt = 0, W2 = 0;
	ItemRows(W, Holder, TradeCat, bTradeBarter ? (TradeSide ? 1 : 2) : 0, TradeRows, Gold, Wt);
	if (TradeSide) { TArray<FInvRow> Mine; ItemRows(W, PlayerRef, 1, 0, Mine, G2, W2); }
	else G2 = Gold;
	if (bTradeBarter)   // OpenSky barter.md: multipliers 1 (our rows already hold the priced value), the vendor's purse; paths unproven
	{
		int32 Vg = Gold; float Vw = 0; if (!TradeSide) { TArray<FInvRow> Theirs; ItemRows(W, TradeBox, 1, 0, Theirs, Vg, Vw); }
		GTradeVendorGold = Vg;
		Trade->Call(TEXT("Menu_mc.SetBarterMultipliers"), {1.0, 1.0});
		Trade->Call(TEXT("Menu_mc.BottomBar_mc.SetBarterInfo"), {double(G2), double(Vg), 0.0, NameOf(W, TradeWith)});
	}
	TradeSel = TradeRows.Num() ? FMath::Clamp(TradeSel, 0, TradeRows.Num() - 1) : -1;
	SendItemRows(*Trade, TradeRows, TradeCat - 1, TradeSel, Cats);
	if (TradeSel >= 0) SendCard(*Trade, W, TradeRows[TradeSel]);
	Trade->Call(TEXT("Menu_mc.BottomBar_mc.PlayerInfoCard_mc.PlayerGoldValue.SetText"), {FString::FromInt(G2)});
	UE_LOG(LogDovahWorld, Display, TEXT("%s: %s side, %s, %d rows"), bTradeBarter ? TEXT("barter") : TEXT("container"), TradeSide ? TEXT("their") : TEXT("player"), InvCats[TradeCat][1], TradeRows.Num());
}
void ADovahHud::TickTrade(ADovahWorld* W, APlayerController* Pc)
{
	if (!W->Quests) return;
	const TCHAR* Name = bTradeBarter ? TEXT("BarterMenu") : TEXT("ContainerMenu");
	if (!Trade)
	{
		const bool bFree = MenuStack.IsEmpty() || (MenuStack.Num() == 1 && MenuStack[0].Name == TEXT("Dialogue Menu"));
		if (!bFree || !Boxes.IsEmpty()) return;
		FPapVal& B = PlayerState(W, TEXT("barter_with")); uint32 Who = 0;
		if (B.T == FPapVal::Obj) { Who = W->Quests->RefOf(B.O); B = FPapVal(); bTradeBarter = true; }
		else if (W->MenuAsk == TEXT("ContainerMenu")) { Who = W->MenuRef; W->MenuAsk.Reset(); W->MenuRef = 0; bTradeBarter = false; }
		if (!Who) return;
		Trade = Open(W, bTradeBarter ? TEXT("bartermenu") : TEXT("containermenu")); if (!Trade) return;
		TradeWith = Who; TradeBox = bTradeBarter ? PapNatives::VendorBox(*W->Quests, Who) : Who; TradeSide = 1; TradeCat = 1; TradeSel = 0;
		PushMenu(bTradeBarter ? TEXT("BarterMenu") : TEXT("ContainerMenu")); Trade->bRouteKeys = true;
		Trade->Call(TEXT("Menu_mc.InitExtensions"), {}); Trade->Call(TEXT("Menu_mc.SetPlatform"), {0.0, 0.0});
		TradeAsked = Trade->GameCalls.Num();
		PublishTrade(W);
		return;
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab), bDirty = false;
	if (Pc->WasInputKeyJustPressed(EKeys::Q)) { TradeSide ^= 1; TradeSel = 0; bDirty = true; }
	if (Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A)) { TradeCat = TradeCat > 1 ? TradeCat - 1 : 10; TradeSel = 0; bDirty = true; }
	if (Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D)) { TradeCat = TradeCat < 10 ? TradeCat + 1 : 1; TradeSel = 0; bDirty = true; }
	const bool bMove = Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter);
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*Trade, TradeTex, Pc, TradeAsked, bTradeBarter ? TEXT("barter") : TEXT("container"), false)) bClose |= C.Key == TEXT("CloseMenu");
	const FString Sel = Trade->Value(TEXT("Menu_mc.InventoryLists_mc.ItemsListHolder.List_mc.iSelectedIndex"));
	if (const int32 Si = FCString::Atoi(*Sel); Sel.IsNumeric() && Si != TradeSel && TradeRows.IsValidIndex(Si)) { TradeSel = Si; SendCard(*Trade, W, TradeRows[Si]); }
	if (bMove && TradeRows.IsValidIndex(TradeSel))
	{
		const uint32 It = TradeRows[TradeSel].Id; FString Why; int32 Paid = 0;
		auto TeammateOutfit = [W](uint32 Ref)   // the items of the actor's default outfit (NPC_ DOFT -> OTFT INAM); ponytail: leveled entries and templates not followed
		{
			TSet<uint32> Out; const FRecordInfo* R = W->Game.Records.Find(Ref); if (!R) return Out;
			for (uint32 Base : IdsIn(W, *R, TEXT("NAME"))) if (const FRecordInfo* N = W->Game.Records.Find(Base))
				for (uint32 O : IdsIn(W, *N, TEXT("DOFT"))) if (const FRecordInfo* Of = W->Game.Records.Find(O)) Out.Append(IdsIn(W, *Of, TEXT("INAM")));
			return Out;
		};
		if (bTradeBarter) { Why = PapNatives::Barter(*W->Quests, TradeWith, It, 1, TradeSide == 1, &Paid, !TradeSide && GSellForLess == It); GSellForLess = Why == TEXT("merchantCannotAfford") ? It : 0; }
		else if (!TradeSide && TradeBox != PlayerRef && QuestItem(*W->Quests, It)) Why = TEXT("questItem");   // a quest item stays with the player (OpenSky inventory-menu.md)
		else if (const bool bMate = TradeBox != PlayerRef && Ask(W, TEXT("actor.isplayerteammate"), TradeBox, {}).Truth();   // follower trade (OpenSky barter.md "Teammates")
			bMate && TradeSide && TeammateOutfit(TradeBox).Contains(It)) Why = TEXT("sTeammateCantTakeOutfit");
		else if (bMate && !TradeSide && [&] { TArray<FInvRow> Theirs; int32 G = 0; float Wt = 0; ItemRows(W, TradeBox, 1, 0, Theirs, G, Wt);
			return Wt + TradeRows[TradeSel].Weight > Ask(W, TEXT("actor.getactorvalue"), TradeBox, {FPapVal::Of(FString(TEXT("CarryWeight")))}).AsFloat(); }()) Why = TEXT("sTeammateOverencumbered");
		else if (PapNatives::MoveItems(*W->Quests, TradeSide ? TradeBox : PlayerRef, TradeSide ? PlayerRef : TradeBox, It, 1, false, false) < 1) Why = TEXT("nothing moved");
		if (!Why.IsEmpty()) { const FString T = Why == TEXT("playerCannotAfford") ? GmstText(W, TEXT("sItemTooExpensive"))
			: Why.StartsWith(TEXT("sTeammate")) ? GmstText(W, Why) : Why == TEXT("merchantCannotAfford") ? FillInts(GmstText(W, TEXT("sNotEnoughVendorGold")), {TradeRows[TradeSel].Value, GTradeVendorGold}) : FString();   // "Transaction value: %d gold. Vendor only has %d gold." (OpenSky barter.md)
			W->Notice(!T.IsEmpty() ? T : Why == TEXT("playerCannotAfford") ? FString(TEXT("Not enough gold.")) : Why == TEXT("questItem") ? FString(TEXT("Quest item: kept.")) : TEXT("Can't: ") + Why); }
		UE_LOG(LogDovahWorld, Display, TEXT("%s: %s %s x1%s"), bTradeBarter ? TEXT("barter") : TEXT("container"), TradeSide ? (bTradeBarter ? TEXT("buy") : TEXT("take")) : (bTradeBarter ? TEXT("sell") : TEXT("store")), *NameOf(W, It), Why.IsEmpty() ? *FString::Printf(TEXT(", %d gold"), Paid) : *(TEXT(": refused, ") + Why));
		bDirty = true;
	}
	if (bDirty) PublishTrade(W);
	if (bClose) { Trade.Reset(); PopMenu(Name); }
}

// ---- Crafting stations (OpenSky crafting.md "Crafting menu", alchemy.md, enchanting.md) ----------------------------------
// ---- Training menu (OpenSky training.md "Training menu") ----------------------------------------------------------------
// Game.ShowTrainingMenu keeps the trainer as the player's train_with (DovahNatives): Interface\trainingmenu.swf, InitExtensions(0, false),
// the five text fields of TrainingMenuObj (SkillName, TrainerSkill, TimesTrained, TrainCost, CurrentGold: our own wording) and
// TrainingMenuObj.SkillMeter.SetPercent; the movie's Train (or E / Enter) = PapNatives::Train (one session; a refusal = its string
// setting on the HUD, the menu stays), Exit / Escape / Tab close it. The trainer: NPC_ CNAM class, CLAS DATA +4 skill (s8), +5 maximum
// (as PapNatives::Train; unproven offsets). The cost shown = Train's own formula. ponytail: the skill level is the script store's base
// value (what Train raises); the meter is the world's skill progress.
void ADovahHud::PublishTraining(ADovahWorld* W)
{
	const FRef* Tr = W->Quests->Ref(TrainWith); const FRecordInfo* Npc = W->Game.Records.Find(Tr && Tr->Base ? Tr->Base : TrainWith);
	const TArray<uint32> Cl = Npc ? IdsIn(W, *Npc, TEXT("CNAM")) : TArray<uint32>(); int32 Skill = -1, Top = 0;
	if (const FRecordInfo* C = Cl.Num() ? W->Game.Records.Find(Cl[0]) : nullptr)
		GameFiles::ForSub(C->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 6) { Skill = int8(P[4]); Top = P[5]; } });
	if (Skill < 0 || Skill > 17) { TrainM->SetValue(TEXT("TrainingMenuObj.SkillName.text"), TEXT("")); return; }
	const FRecordInfo* Av = W->Game.Records.Find(0x44C + Skill);
	const int32 Lvl = FMath::FloorToInt(Ask(W, TEXT("actor.getbaseactorvalue"), PlayerRef, {FPapVal::Of(Av ? Av->Edid : FString())}).AsFloat());
	auto G = [W](const TCHAR* N, float D) { const float* V = W->Gmsts.Find(N); return V ? *V : D; };
	const float Tier = Lvl > 75 ? G(TEXT("iTrainingMasterCost"), 5.f) : Lvl > 50 ? G(TEXT("iTrainingExpertCost"), 3.f) : 1.f;
	const int32 Cost = FMath::RoundToInt(G(TEXT("fTrainingMultCost"), 10.f) * Tier * Lvl + 50.f);
	const int32 PLv = FMath::Max(1, PlayerState(W, TEXT("level")).AsInt()), Done = PlayerState(W, TEXT("train_level")).AsInt() == PLv ? PlayerState(W, TEXT("train_sessions")).AsInt() : 0;
	const int32 Gold = Ask(W, TEXT("actor.getgoldamount"), PlayerRef, {}).AsInt();
	const FString Lines[5] = {FString::Printf(TEXT("%s %d"), *NameOf(W, 0x44C + Skill), Lvl), FString::Printf(TEXT("%s: up to %d"), *NameOf(W, Tr && Tr->Base ? Tr->Base : TrainWith), Top),
		FString::Printf(TEXT("%d / 5"), Done), FString::FromInt(Cost), FString::FromInt(Gold)};
	static const TCHAR* Fields[5] = {TEXT("SkillName"), TEXT("TrainerSkill"), TEXT("TimesTrained"), TEXT("TrainCost"), TEXT("CurrentGold")};
	for (int32 i = 0; i < 5; ++i) TrainM->SetValue(FString(TEXT("TrainingMenuObj.")) + Fields[i] + TEXT(".text"), Lines[i]);
	const FSkill& S = W->SkillOf[Skill]; const float Need = S.ImproveMult * FMath::Pow(W->SkillLv[Skill], W->SkillCurve) + S.ImproveOffset;
	TrainM->Call(TEXT("TrainingMenuObj.SkillMeter.SetPercent"), {Need > 0 ? FMath::Clamp(W->SkillXp[Skill] / Need * 100.0, 0.0, 100.0) : 0.0});
	UE_LOG(LogDovahWorld, Display, TEXT("training: %s, level %d, trainer max %d, %d / 5 sessions, cost %d, gold %d"), *Lines[0], Lvl, Top, Done, Cost, Gold);
}
void ADovahHud::TickTraining(ADovahWorld* W, APlayerController* Pc)
{
	if (!W->Quests) return;
	if (!TrainM)
	{
		const bool bFree = MenuStack.IsEmpty() || (MenuStack.Num() == 1 && MenuStack[0].Name == TEXT("Dialogue Menu"));
		FPapVal& B = PlayerState(W, TEXT("train_with"));
		if (!bFree || !Boxes.IsEmpty() || B.T != FPapVal::Obj || Knob(TEXT("DK_TRAINING_MENU"), 1) == 0) return;   // knob DK_TRAINING_MENU=0: no menu (ShowTrainingMenu only keeps the trainer)
		TrainWith = W->Quests->RefOf(B.O); B = FPapVal(); if (!TrainWith) return;
		TrainM = Open(W, TEXT("trainingmenu")); if (!TrainM) return;
		PushMenu(TEXT("Training Menu")); TrainM->bRouteKeys = true;
		TrainM->Call(TEXT("InitExtensions"), {0.0, 0.0});
		TrainAsked = TrainM->GameCalls.Num();
		PublishTraining(W);
		return;
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab), bTrain = Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter);
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*TrainM, TrainTex, Pc, TrainAsked, TEXT("training"), false)) { bClose |= C.Key == TEXT("Exit") || C.Key == TEXT("CloseMenu"); bTrain |= C.Key == TEXT("Train"); }
	if (bTrain && !bClose)
	{
		const FString Why = PapNatives::Train(*W->Quests, TrainWith);
		if (!Why.IsEmpty()) { const FString T = GmstText(W, Why); W->Notice(T.IsEmpty() ? Why : T); }
		UE_LOG(LogDovahWorld, Display, TEXT("training: train %s"), Why.IsEmpty() ? TEXT("done") : *Why);
		PublishTraining(W);
	}
	if (bClose) { TrainM.Reset(); TrainWith = 0; PopMenu(TEXT("Training Menu")); }
}

// The use key on a crafting furniture asks for it (W->MenuAsk "Crafting Menu", MenuRef = the station ref): Interface\craftingmenu.swf,
// Menu.Initialize + SetPlatform, the station name in Menu.MenuNameHolder.MenuName, bCanCraft. The station's keywords (FURN KWDA)
// choose: one whose editor ID has "Alchemy" = the alchemy lab, "Enchant" = the enchanter (both unproven names), else the
// recipes: COBJ whose BNAM is one of them and whose conditions pass on the player; tab 0 = can make now (parts carried), 1 = all.
// Smithing: E / Enter or the movie's CraftSelectedItem / CraftButtonPress makes it (PapNatives::Craft, Smithing use 1). Alchemy:
// the carried ingredients, E / Enter chooses or drops (up to 3, chosen = equipped), R brews (PapNatives::Brew; the ingredients are
// used up either way; the potion given is the first ALCH whose first effect is the brew's costliest one: ponytail, made potions
// need item copies). Enchanting: tab Disenchant = the carried enchanted items, E / Enter disenchants (PapNatives::Disenchant); tab
// Enchant = items, known effects, soul gems: E chooses, R enchants (PapNatives::EnchantItem, 2026-11-09). Escape / Tab close.
// ponytail: no 3D item, no material tabs, no rename / charge slider.
// Crafting (OpenSky crafting.md): the station kind comes from FURN WBDT bench type (keywords only when it has none); a sharpening
// wheel / armor table (bench 2 / 7) lists every recipe whose item the player holds (conditions not hiding it) and tempers
// (PapNatives::Temper); refusals show their string setting; a craft's skill use = count x (fConstructibleSkillUseConst + Mult x value
// ^ Exp) on the WBDT skill. ponytail: one menu open at a time, so the bench is file-static, not a member.
static uint8 GCraftBench = 0; static int8 GCraftSkill = -1;
static bool CraftTempers() { return GCraftBench == 2 || GCraftBench == 7; }   // bench types smithing weapon 2 / smithing armor 7: unproven (xEdit wbFurniture via OpenSky world-records.md)
void ADovahHud::PublishCraft(ADovahWorld* W)
{
	static const FString L = TEXT("Menu.InventoryLists.");
	TArray<TArray<TPair<FString, FSwfPlayer::FArg>>> Cats, Rows; CraftIds.Reset();
	const TCHAR* Tabs[3][2] = {{TEXT("Can make now"), TEXT("All recipes")}, {TEXT("Ingredients"), TEXT("Chosen")}, {TEXT("Disenchant"), TEXT("Enchant")}};
	for (int32 c = 0; c < 2; ++c) Cats.Add({{TEXT("text"), Tabs[CraftMode][c]}, {TEXT("index"), double(c)}, {TEXT("enabled"), 1.0}});
	TMap<uint32, int32>& Mine = W->Quests->ItemsOf(PlayerRef);
	if (CraftMode == 0)
		for (const uint32 Id : CraftAll)
		{
			const FRecordInfo& R = W->Game.Records[Id]; bool bHave = true;
			GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 Ln) { if (S == TEXT("CNTO") && Ln >= 8) { uint32 It; int32 N; FMemory::Memcpy(&It, P, 4); FMemory::Memcpy(&N, P + 4, 4); bHave &= Mine.FindRef(W->Game.Global(R.Plugin, It)) >= N; } });
			if (CraftCat == 0 && !bHave) continue;
			const TArray<uint32> Made = IdsIn(W, R, TEXT("CNAM"));
			Rows.Add({{TEXT("text"), Made.Num() ? NameOf(W, Made[0]) : R.Edid}, {TEXT("index"), double(Rows.Num())}, {TEXT("count"), 1.0}, {TEXT("equipped"), 0.0}, {TEXT("enabled"), bHave ? 1.0 : 0.0}});
			CraftIds.Add(Id);
		}
	else
		for (const TPair<uint32, int32>& It : Mine)
		{
			const FRecordInfo* R = W->Game.Records.Find(It.Key); if (!R || It.Value <= 0) continue;
			const bool bChosen = CraftPick.Contains(It.Key);
			if (CraftMode == 2 && CraftCat == 1) continue;                                  // the enchant tab: listed below
			if (CraftMode == 1 ? (R->Sig != TEXT("INGR") || (CraftCat == 1 && !bChosen)) : IdsIn(W, *R, TEXT("EITM")).IsEmpty()) continue;
			Rows.Add({{TEXT("text"), NameOf(W, It.Key)}, {TEXT("index"), double(Rows.Num())}, {TEXT("count"), double(It.Value)}, {TEXT("equipped"), bChosen ? 1.0 : 0.0}, {TEXT("enabled"), 1.0}});
			CraftIds.Add(It.Key);
		}
	if (CraftMode == 2 && CraftCat == 1)                                                    // the enchant tab: items that take one, known bases, gems with a soul (E chooses, R enchants)
	{
		auto Add = [&](uint32 Id, const FString& Kind, double N) { Rows.Add({{TEXT("text"), Kind + TEXT(": ") + NameOf(W, Id)}, {TEXT("index"), double(Rows.Num())}, {TEXT("count"), N}, {TEXT("equipped"), CraftPick.Contains(Id) ? 1.0 : 0.0}, {TEXT("enabled"), 1.0}}); CraftIds.Add(Id); };
		for (const TPair<uint32, int32>& It : Mine) if (const FRecordInfo* R = W->Game.Records.Find(It.Key); R && It.Value > 0 && (R->Sig == TEXT("WEAP") || R->Sig == TEXT("ARMO")) && IdsIn(W, *R, TEXT("EITM")).IsEmpty()) Add(It.Key, TEXT("Item"), It.Value);
		if (const TMap<FString, FPapVal>* St = W->Quests->State.Find(FPapObj{PlayerRef, -1}))
			for (const TPair<FString, FPapVal>& K : *St) if (K.Key.StartsWith(TEXT("ench_known_")) && K.Value.Truth()) Add(uint32(FParse::HexNumber(*K.Key.Mid(11))), TEXT("Effect"), 1.0);
		for (const TPair<uint32, int32>& It : Mine) if (const FRecordInfo* R = W->Game.Records.Find(It.Key); R && It.Value > 0 && R->Sig == TEXT("SLGM"))
		{
			bool bSoul = false; GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 Ln) { if (S == TEXT("SOUL") && Ln >= 1) bSoul = P[0] != 0; });
			if (const auto* Own = W->Quests->Copies.Find(PlayerRef)) if (const TArray<FQuestRun::FItemCopy>* Cp = Own->Find(It.Key)) for (const FQuestRun::FItemCopy& C : *Cp) bSoul |= C.Soul > 0;
			if (bSoul) Add(It.Key, TEXT("Soul gem"), It.Value);
		}
	}
	CraftSel = Rows.Num() ? FMath::Clamp(CraftSel, 0, Rows.Num() - 1) : -1;
	Craft->SetRows(L + TEXT("CategoriesListHolder.List_mc.EntriesA"), Cats);
	Craft->SetRows(L + TEXT("ItemsListHolder.List_mc.EntriesA"), Rows);
	Craft->Call(TEXT("_global.gfx.io.GameDelegate.receiveCall"), {TEXT("InvalidateListData")});
	Craft->SetValue(L + TEXT("CategoriesListHolder.List_mc.iSelectedIndex"), double(CraftCat));
	Craft->SetValue(L + TEXT("ItemsListHolder.List_mc.iSelectedIndex"), double(CraftSel));
	Craft->Focus(L + TEXT("ItemsListHolder.List_mc"));
	UE_LOG(LogDovahWorld, Display, TEXT("crafting: mode %d, tab %d, %d rows"), CraftMode, CraftCat, Rows.Num());
}
void ADovahHud::TickCraft(ADovahWorld* W, APlayerController* Pc)
{
	if (!W->Quests) return;
	if (!Craft)
	{
		if (W->MenuAsk != TEXT("Crafting Menu") || !MenuStack.IsEmpty()) return;
		const uint32 Station = W->MenuRef; W->MenuAsk.Reset(); W->MenuRef = 0;
		const FRef* Rf = W->Game.Refs.Find(Station); const FRecordInfo* F = Rf ? W->Game.Records.Find(Rf->Base) : nullptr;
		if (!F) return;
		const TArray<uint32> Kw = IdsIn(W, *F, TEXT("KWDA"));
		CraftMode = 0; CraftAll.Reset(); CraftPick.Reset(); CraftCat = 0; CraftSel = 0;
		FFurniture Fu; GameFiles::Furniture(*F, Fu, &W->Game); GCraftBench = Fu.Bench; GCraftSkill = Fu.Skill;
		if (Fu.Bench == 3 || Fu.Bench == 4) CraftMode = 2; else if (Fu.Bench == 5 || Fu.Bench == 6) CraftMode = 1;   // enchanting (+ experiment) 3 / 4, alchemy (+ experiment) 5 / 6: unproven
		else if (Fu.Bench == 0)
			for (const uint32 K : Kw) { const FRecordInfo* Kr = W->Game.Records.Find(K); const FString E = Kr ? Kr->Edid : FString(); if (E.Contains(TEXT("Alchemy"))) CraftMode = 1; else if (E.Contains(TEXT("Enchant"))) CraftMode = 2; }   // no WBDT: the old keyword guess
		if (CraftMode == 0)
			for (const TPair<uint32, FRecordInfo>& It : W->Game.Records)
			{
				if (It.Value.Sig != TEXT("COBJ")) continue;
				const TArray<uint32> B = IdsIn(W, It.Value, TEXT("BNAM"));
				if (!B.Num() || !Kw.Contains(B[0])) continue;
				if (CraftTempers()) { const TArray<uint32> Made = IdsIn(W, It.Value, TEXT("CNAM")); if (Made.Num() && W->Quests->ItemsOf(PlayerRef).FindRef(Made[0]) > 0) CraftAll.Add(It.Key); }   // a held item is listed even when its conditions fail
				else if (W->Quests->Pass(GameFiles::Conditions(W->Game, It.Value), PlayerRef, 0)) CraftAll.Add(It.Key);
			}
		CraftAll.Sort();
		Craft = Open(W, TEXT("craftingmenu")); if (!Craft) return;
		PushMenu(TEXT("Crafting Menu")); Craft->bRouteKeys = true;
		Craft->Call(TEXT("Menu.Initialize"), {}); Craft->Call(TEXT("Menu.SetPlatform"), {0.0, 0.0});
		Craft->Call(TEXT("Menu.MenuNameHolder.MenuName.SetText"), {NameOf(W, Rf->Base)}); Craft->SetValue(TEXT("Menu.bCanCraft"), 1.0);
		CraftAsked = Craft->GameCalls.Num();
		UE_LOG(LogDovahWorld, Display, TEXT("crafting: %s (%d keywords), mode %d, %d recipes"), *F->Edid, Kw.Num(), CraftMode, CraftAll.Num());
		PublishCraft(W);
		return;
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab), bDirty = false;
	if (Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A) || Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D)) { CraftCat ^= 1; CraftSel = 0; bDirty = true; }
	bool bMake = Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter), bBrew = Pc->WasInputKeyJustPressed(EKeys::R);
	for (const TPair<FString, TArray<FString>>& C : StepMenu(*Craft, CraftTex, Pc, CraftAsked, TEXT("crafting"), false)) { bClose |= C.Key == TEXT("CloseMenu"); bMake |= C.Key == TEXT("CraftSelectedItem") || C.Key == TEXT("CraftButtonPress"); }
	const FString Sel = Craft->Value(TEXT("Menu.InventoryLists.ItemsListHolder.List_mc.iSelectedIndex"));
	if (const int32 Si = FCString::Atoi(*Sel); Sel.IsNumeric() && CraftIds.IsValidIndex(Si)) CraftSel = Si;
	FQuestRun& Q = *W->Quests;
	if (bMake && CraftIds.IsValidIndex(CraftSel))
	{
		const uint32 Id = CraftIds[CraftSel]; FString Why;
		auto Gf = [W](const TCHAR* N, float Def) { const float* V = W->Gmsts.Find(N); return V ? *V : Def; };
		if (CraftMode == 0 && CraftTempers())
		{
			Why = PapNatives::Temper(Q, Id);                                                  // "" or the sLackRequired* setting name
			if (!Why.IsEmpty()) { const FString T = GmstText(W, Why); if (!T.IsEmpty()) W->Notice(T); }
			// ponytail: no temper skill use (OpenSky's 3.8 x sqrt(value gain) x sqrt(levels) needs the levels gained, which Temper does not return)
		}
		else if (CraftMode == 0)
		{
			Why = PapNatives::Craft(Q, Id);
			if (Why.IsEmpty() && GCraftSkill != -1)                                           // count x (25 + 3 x value ^ 0.65) on the bench's skill (UESP Skyrim:Leveling via OpenSky crafting.md)
			{
				const FRecordInfo& R = W->Game.Records[Id]; const TArray<uint32> Made = IdsIn(W, R, TEXT("CNAM"));
				FItem It; if (const FRecordInfo* M = Made.Num() ? W->Game.Records.Find(Made[0]) : nullptr) GameFiles::Item(*M, It);
				int32 N = 1; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 Ln) { if (S == TEXT("NAM1") && Ln >= 2) N = FMath::Max(1, int32(P[0] | (P[1] << 8))); });
				W->UseSkill(GCraftSkill > 0 ? GCraftSkill : 10, N * (Gf(TEXT("fConstructibleSkillUseConst"), 25) + Gf(TEXT("fConstructibleSkillUseMult"), 3) * FMath::Pow(float(It.Value), Gf(TEXT("fConstructibleSkilluseExp"), 0.65f))));
			}
			if (Why == TEXT("components")) { const FString T = GmstText(W, TEXT("sLackRequiredToCreate")); if (!T.IsEmpty()) W->Notice(T); }
		}
		else if (CraftMode == 1) { if (CraftPick.Contains(Id)) CraftPick.Remove(Id); else if (CraftPick.Num() < 3) CraftPick.Add(Id); }
		else if (CraftCat == 1)                                                               // enchant tab: choose one item, the effects, one gem (a new item or gem replaces the old pick)
		{
			const FRecordInfo* R = W->Game.Records.Find(Id); const FString S = R ? R->Sig : FString();
			if (CraftPick.Contains(Id)) CraftPick.Remove(Id);
			else { CraftPick.RemoveAll([&](uint32 P) { const FRecordInfo* Pr = W->Game.Records.Find(P); const FString Ps = Pr ? Pr->Sig : FString(); return S == TEXT("SLGM") ? Ps == S : S != TEXT("ENCH") && (Ps == TEXT("WEAP") || Ps == TEXT("ARMO")); }); CraftPick.Add(Id); }
		}
		else
		{
			FItem It; if (const FRecordInfo* M = W->Game.Records.Find(Id)) GameFiles::Item(*M, It);
			const int32 Ench = PapNatives::ItemValue(Q, Id) - int32(It.Value);                 // the enchantment's value: game value minus record value (OpenSky enchanting.md)
			Why = PapNatives::Disenchant(Q, Id);
			if (Why.IsEmpty()) W->UseSkill(23, Gf(TEXT("fDisenchantSkillUse"), 0.0025f) * FMath::Max(0, Ench));   // Enchanting = actor value 23: unproven
		}
		UE_LOG(LogDovahWorld, Display, TEXT("crafting: %s %s%s"), CraftMode == 0 ? TEXT("make") : CraftMode == 1 ? TEXT("choose") : TEXT("disenchant"), *NameOf(W, Id), Why.IsEmpty() ? TEXT("") : *(TEXT(": refused, ") + Why));
		bDirty = true;
	}
	if (bBrew && CraftMode == 2 && CraftCat == 1 && Knob(TEXT("DK_MADE_ITEMS"), 1) != 0)   // R: enchant the chosen item (OpenSky enchanting.md; PapNatives::EnchantItem)
	{
		uint32 Item = 0, Gem = 0; TArray<uint32> Bases;
		for (const uint32 P : CraftPick) if (const FRecordInfo* Pr = W->Game.Records.Find(P)) { if (Pr->Sig == TEXT("ENCH")) Bases.Add(P); else if (Pr->Sig == TEXT("SLGM")) Gem = P; else Item = P; }
		uint32 Made = 0; const FString Why = PapNatives::EnchantItem(Q, W->Game, Item, Bases, Gem, Made);
		if (Why.IsEmpty()) { W->UseSkill(23, 1.f); CraftPick.Reset(); }                     // Enchant an item: base experience 1 (UESP Skyrim:Leveling via OpenSky); Enchanting = actor value 23 (unproven)
		W->Notice(Why.IsEmpty() ? NameOf(W, Made) + TEXT(" enchanted") : TEXT("Cannot enchant: ") + Why);   // ponytail: our words (the game's setting names for these are not known)
		UE_LOG(LogDovahWorld, Display, TEXT("crafting: enchant %s with %d effects + %s: %s"), *NameOf(W, Item), Bases.Num(), *NameOf(W, Gem), Why.IsEmpty() ? *FString::Printf(TEXT("made %08X"), Made) : *Why);
		bDirty = true;
	}
	if (bBrew && CraftMode == 1 && CraftPick.Num() >= 2)
	{
		PapNatives::FBrew B; const bool bOk = PapNatives::Brew(Q, CraftPick, B);
		if (bOk) for (const uint32 In : CraftPick) if (const FRecordInfo* Ir = W->Game.Records.Find(In))   // each ingredient learns the effects the potion got
		{
			const TArray<uint32> E = IdsIn(W, *Ir, TEXT("EFID")); int32 Bits = 0;
			for (int32 e = 0; e < E.Num() && e < 4; ++e) for (const PapNatives::FBrew::FFx& F : B.Effects) if (F.Mgef == E[e]) Bits |= 1 << e;
			LearnIngr(W, In, Bits);
		}
		for (const uint32 In : CraftPick) PapNatives::MoveItems(Q, PlayerRef, 0, In, 1, true, true);   // used up either way (stolen first)
		W->UseSkill(16, B.SkillUse);                                                          // Alchemy (actor value 16)
		uint32 Made = 0;
		if (bOk) for (const TPair<uint32, FRecordInfo>& It : W->Game.Records) if (It.Value.Sig == TEXT("ALCH")) { const TArray<uint32> E = IdsIn(W, It.Value, TEXT("EFID")); if (E.Num() && E[0] == B.Effects[0].Mgef) { Made = It.Key; break; } }
		if (bOk && Knob(TEXT("DK_MADE_ITEMS"), 1) != 0)                                     // the real made item (OpenSky alchemy.md): our own record, same effects = same item
		{
			FString Pre = GmstText(W, B.bPoison ? TEXT("sCreatedPoisonNamePrefix") : TEXT("sCreatedPotionNamePrefix")).TrimEnd();   // setting names: OpenSky alchemy.md (unproven here)
			const FString Fx = NameOf(W, B.Effects[0].Mgef);
			const FRecordInfo* Mr = Made ? W->Game.Records.Find(Made) : nullptr;
			Made = PapNatives::MakePotion(W->Game, B, Pre.IsEmpty() ? Fx : Pre + TEXT(" ") + Fx, Mr ? Mr->Model : FString());
		}
		if (Made) Q.ItemsOf(PlayerRef).FindOrAdd(Made) += B.Count;
		const FString T = GmstText(W, bOk ? TEXT("sPotionCreated") : TEXT("sPotionCreationFailed")); if (!T.IsEmpty()) W->Notice(T);   // setting names unproven
		UE_LOG(LogDovahWorld, Display, TEXT("crafting: brewed %d ingredients: %s"), CraftPick.Num(), bOk ? *FString::Printf(TEXT("%d effects, given %s x%d"), B.Effects.Num(), *NameOf(W, Made), Made ? B.Count : 0) : TEXT("no shared effect"));
		CraftPick.Reset(); bDirty = true;
	}
	if (bDirty) PublishCraft(W);
	if (bClose) { Craft.Reset(); PopMenu(TEXT("Crafting Menu")); }
}

// ---- Book menu (OpenSky books.md) -----------------------------------------------------------------------------------
// A book used in the inventory (BookId, BookRef 0) or activated where it lies (W->MenuAsk "Book Menu", MenuRef = the placed ref):
// Interface\book.swf SetBookText(DESC, note) (BOOK DATA type 255 = a note: UESP, unproven), and Interface\bookmenu.swf under it
// (InitExtensions(0, false), ShowTakeButton(placed, owned by someone else = steal: not checked, false)). Reading teaches once (W->ReadBook,
// BooksRead): DATA flag 0x1 = a skill book (+1 to the skill at DATA +4, an actor value), 0x4 = a spell tome
// (LearnSpell). Left / Right turn the page (TurnPage -2 / 2, a note 1), E / Enter take a placed book (W->TakeRef), Escape / Tab
// close (PrepForClose first). No movie: the text on a dark panel.
void ADovahHud::TickBook(ADovahWorld* W, APlayerController* Pc)
{
	if (!bBookOpen)
	{
		bool bReadAlready = false;
		if (W->BookOpen && MenuStack.IsEmpty()) { BookId = W->BookOpen; BookRef = 0; W->BookOpen = 0; bReadAlready = true; }   // DovahPlayer ReadBook / UseItem read it already: just show it
		if (W->MenuAsk == TEXT("Book Menu") && MenuStack.IsEmpty()) { const FRef* Rf = W->Game.Refs.Find(W->MenuRef); BookRef = W->MenuRef; BookId = Rf ? Rf->Base : 0; W->MenuAsk.Reset(); W->MenuRef = 0; }
		if (!BookId || !MenuStack.IsEmpty()) return;
		const FRecordInfo* R = W->Game.Records.Find(BookId); if (!R || R->Sig != TEXT("BOOK")) { BookId = 0; return; }
		NeedStrings(W); BookText = SubText(W, *R, TEXT("DESC")); bBookNote = false;
		GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 8) bBookNote = P[1] == 255; });
		if (!bReadAlready) { W->ReadBook(BookId, BookRef == 0); W->BookOpen = 0; }   // DovahPlayer ReadBook: OnRead, a skill book +1 once, a tome teaches (used up when carried)
		Book = Open(W, TEXT("book")); BookBar = Open(W, TEXT("bookmenu"));
		if (Book) { Gd(*Book, TEXT("SetBookText"), {BookText, bBookNote ? 1.0 : 0.0}); BookAsked = Book->GameCalls.Num(); }
		if (BookBar) { BookBar->Call(TEXT("InitExtensions"), {0.0, 0.0}); Gd(*BookBar, TEXT("ShowTakeButton"), {BookRef ? 1.0 : 0.0, 0.0}); BookBarAsked = BookBar->GameCalls.Num(); }
		PushMenu(TEXT("Book Menu")); bBookOpen = true;
		UE_LOG(LogDovahWorld, Display, TEXT("book: %s (%s, %d letters)"), *R->Edid, bBookNote ? TEXT("note") : TEXT("book"), BookText.Len());
		return;
	}
	bool bClose = Pc->WasInputKeyJustPressed(EKeys::Escape) || Pc->WasInputKeyJustPressed(EKeys::Tab);
	const int32 Turn = bBookNote ? 1 : 2;
	if (Book && (Pc->WasInputKeyJustPressed(EKeys::Left) || Pc->WasInputKeyJustPressed(EKeys::A))) Gd(*Book, TEXT("TurnPage"), {double(-Turn)});
	if (Book && (Pc->WasInputKeyJustPressed(EKeys::Right) || Pc->WasInputKeyJustPressed(EKeys::D))) Gd(*Book, TEXT("TurnPage"), {double(Turn)});
	if (BookRef && (Pc->WasInputKeyJustPressed(EKeys::E) || Pc->WasInputKeyJustPressed(EKeys::Enter))) { W->TakeRef(BookRef); bClose = true; }
	if (Book) for (const TPair<FString, TArray<FString>>& C : StepMenu(*Book, BookTex, Pc, BookAsked, TEXT("book"), false)) bClose |= C.Key == TEXT("CloseMenu");
	else { DrawRect(FLinearColor(0.05f, 0.04f, 0.03f, 0.92f), Canvas->SizeX * 0.2f, Canvas->SizeY * 0.1f, Canvas->SizeX * 0.6f, Canvas->SizeY * 0.8f); DrawText(BookText.Left(2000), FLinearColor(0.9f, 0.85f, 0.7f), Canvas->SizeX * 0.23f, Canvas->SizeY * 0.13f, GEngine->GetMediumFont(), 1.f); }
	if (BookBar) for (const TPair<FString, TArray<FString>>& C : StepMenu(*BookBar, BookBarTex, Pc, BookBarAsked, TEXT("bookbar"), false)) { bClose |= C.Key == TEXT("CloseMenu"); if (C.Key.Contains(TEXT("Take")) && BookRef) { W->TakeRef(BookRef); bClose = true; } }
	if (bClose) { if (Book) Gd(*Book, TEXT("PrepForClose"), {}); Book.Reset(); BookBar.Reset(); BookId = 0; BookRef = 0; bBookOpen = false; PopMenu(TEXT("Book Menu")); }
}
