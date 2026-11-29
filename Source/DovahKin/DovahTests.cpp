// DovahTests.cpp: same-spot compare (devbench), the self-ending tests (part of ADovahWorld; see DovahWorldParts.h). Test tooling only.
#include "DovahWorldParts.h"

void ADovahWorld::Dev(const FString& Tool, const FString& Json)
{
	bCmpBusy = true;
	TSharedRef<IHttpRequest, ESPMode::ThreadSafe> R = FHttpModule::Get().CreateRequest();
	R->SetURL(FString::Printf(TEXT("http://127.0.0.1:%d/api/tool/%s"), int32(Knob(TEXT("DK_DEVBENCH_PORT"), 8920)), *Tool));
	R->SetVerb(TEXT("POST")); R->SetHeader(TEXT("Content-Type"), TEXT("application/json")); R->SetContentAsString(Json);
	R->OnProcessRequestComplete().BindWeakLambda(this, [this, Tool, Json](FHttpRequestPtr, FHttpResponsePtr Res, bool bOk)
	{
		bCmpBusy = false;
		CmpReply = Res ? Res->GetContentAsString() : FString();
		static bool bToldGrade = false;
		if (!bToldGrade && Res && Res->GetContentAsString().Contains(TEXT("gradeOverridden"))) { bToldGrade = true; UE_LOG(LogDovahWorld, Warning, TEXT("compare: the game's picture grade was changed by console scp / stp; restart Skyrim for true pictures")); }
		if (!bOk || !Res || Res->GetResponseCode() != 200)
			UE_LOG(LogDovahWorld, Warning, TEXT("compare: devbench %s %s failed: %s"), *Tool, *Json, Res ? *Res->GetContentAsString().Left(300) : TEXT("no answer (is the game running with devbench?)"));
	});
	R->ProcessRequest();
}

// Knob DK_COMPARE=<spot list>: the same pictures in the real game (through devbench, which must be running in it, its window
// clicked once) and here, for DumpRefs -Compare. A spot line (game units): name x y z look-down-degrees heading-degrees hour slide
// (heading as the game's: clockwise from north; slide 1 = also a picture 200 units along +x and +y, for -Repeat). Both: that hour,
// grass off, no HUD, people and animals hidden; the same weather (more words: clear cloudy fog rain storm snow blizzard or a WTHR editor ID, else
// DK_WEATHER, default SkyrimClear; the game by fw: instant, weatherPct 1 at once, measured), the real game a free camera, its time frozen per spot (clouds,
// water still: sky 0.84 -> 0.96 alike over 5 s). All the game's pictures first, then ours with the
// FOV measured on the game's first slide pair (else DK_COMPARE_FOV, 80). Pictures: Saved\Compare\game\adhoc\default\<name>_0|_x|_y.png and Saved\Compare\ue\.
// Unchecked: toggles tm / tg assume the game had its HUD and grass on; ours: clouds still drift while a spot is shot.
float CompareSlide(const FString& FileA, const FString& FileB, float& Match, int32& Width);   // DumpRefsCommandlet.cpp

void ADovahWorld::CompareTick(ACharacter* Pawn)
{
	if (Knob(TEXT("DK_COMPARE_LIVE"), 0) != 0 && CmpAt >= CmpSteps.Num() && !bCmpBusy)   // live (knobs.txt or env): the game stays open; saving the spot list runs it again
	{
		static FDateTime Seen = IFileManager::Get().GetTimeStamp(*FPlatformMisc::GetEnvironmentVariable(TEXT("DK_COMPARE")));
		const FDateTime T = IFileManager::Get().GetTimeStamp(*FPlatformMisc::GetEnvironmentVariable(TEXT("DK_COMPARE")));
		if (T != Seen) { Seen = T; CmpSteps.Reset(); CmpAt = -1; }
	}
	if (CmpAt < 0)
	{
		CmpAt = 0;
		const FString File = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_COMPARE"));
		TArray<FString> Lines;
		if (File.IsEmpty() || !FFileHelper::LoadFileToStringArray(Lines, *File)) { if (!File.IsEmpty()) UE_LOG(LogDovahWorld, Error, TEXT("compare: no spot list %s"), *File); return; }
		const FString Out = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Compare"));
		const FString GameDir = Out / TEXT("game"), UeDir = Out / TEXT("ue");     // forward slashes: fine in JSON and for devbench
		FString Wn = KnobText(TEXT("DK_WEATHER")); if (Wn.IsEmpty()) Wn = TEXT("SkyrimClear");   // the weather of spots that name none
		const TMap<FString, FString> Short = {{TEXT("clear"), TEXT("SkyrimClear")}, {TEXT("cloudy"), TEXT("SkyrimCloudy")}, {TEXT("fog"), TEXT("SkyrimFog")},
			{TEXT("rain"), TEXT("SkyrimOvercastRain")}, {TEXT("storm"), TEXT("SkyrimStormRain")}, {TEXT("snow"), TEXT("SkyrimOvercastSnow")}, {TEXT("blizzard"), TEXT("SkyrimStormSnow")}};
		auto WthrOf = [&](const FString& E) { for (const TPair<uint32, FRecordInfo>& R : Game.Records) if (R.Value.Sig == TEXT("WTHR") && R.Value.Edid == E) return R.Key; return 0u; };
		const float Settle = Knob(TEXT("DK_COMPARE_WAIT"), 6);
		const float Stable = Knob(TEXT("DK_COMPARE_STABLE"), 0.98f);                    // the game's picture: taken once two shots in a row score this alike (0 = old fixed 2.5 s wait)
		auto Step = [this](TFunction<void()> Do, float After = 0, float Max = 0) { CmpSteps.Add({MoveTemp(Do), After, Max}); };   // Max: wait past After until Loaded(), at most Max
		const float Light = Knob(TEXT("DK_COMPARE_LIGHT"), 1);                       // our picture: at least this long after the move (lighting settles), then once all is loaded
		auto Con = [&](const FString& C) { Step([this, C] { Dev(TEXT("console"), FString::Printf(TEXT("{\"command\":\"%s\"}"), *C)); }); };
		struct FSpot { FString Name, Cell, Weather; uint32 Id = 0, WeatherId = 0; bool bGo = false; FVector3f At; float Down, Head, Hour; TArray<TPair<FString, FVector3f>> Shots; };
		TArray<FSpot> Spots;
		for (FString L : Lines)
		{
			L.TrimStartAndEndInline();
			TArray<FString> W; L.ParseIntoArrayWS(W);
			if (L.IsEmpty() || L.StartsWith(TEXT("#")) || W.Num() < 8) continue;
			FSpot& S = Spots.AddDefaulted_GetRef();
			S.Name = W[0]; S.At = FVector3f(FCString::Atof(*W[1]), FCString::Atof(*W[2]), FCString::Atof(*W[3]));
			S.Down = FCString::Atof(*W[4]); S.Head = FCString::Atof(*W[5]); S.Hour = FCString::Atof(*W[6]);
			S.Shots = {{TEXT("_0"), S.At}};
			S.Weather = Wn;
			for (int32 i = 8; i < W.Num(); ++i)                                         // more words: a weather (short word or WTHR editor ID), else an interior CELL
			{
				if (W[i] == TEXT("go")) { S.bGo = true; continue; }                     // far in the open world: the game travels there first (cow to its cell)
				const FString E = Short.Contains(W[i].ToLower()) ? Short[W[i].ToLower()] : W[i];
				if (WthrOf(E)) { S.Weather = E; continue; }
				S.Cell = W[i]; for (const TPair<uint32, FRecordInfo>& R : Game.Records) if (R.Value.Sig == TEXT("CELL") && R.Value.Edid == S.Cell) S.Id = R.Key; if (!S.Id) UE_LOG(LogDovahWorld, Error, TEXT("compare %s: no CELL or WTHR %s"), *S.Name, *S.Cell);
			}
			S.WeatherId = WthrOf(S.Weather);
			if (!S.WeatherId) UE_LOG(LogDovahWorld, Error, TEXT("compare %s: no WTHR %s"), *S.Name, *S.Weather);
			if (FCString::Atoi(*W[7])) { S.Shots.Add({TEXT("_x"), S.At + FVector3f(200, 0, 0)}); S.Shots.Add({TEXT("_y"), S.At + FVector3f(0, 200, 0)}); }
		}
		const bool bGame = KnobText(TEXT("DK_COMPARE_GAME")) != TEXT("0");             // DK_COMPARE_GAME=0: keep the game's pictures from before (same spots, hours, weather), ours only
		if (bGame) {
		Con(TEXT("tm")); Con(TEXT("tg"));                                              // the game's pictures first, all spots
		const bool bInside = Spots.ContainsByPredicate([](const FSpot& S) { return !S.Cell.IsEmpty() || S.bGo; });
		// interior spots: coc there; at the end the save that was newest at the start is loaded back by name (devbench save failed 2026-11-01:
		// no SaveGame on Game). Not loadLast: a coc into a cell can autosave there (seen 2026-11-06: Autosave2 in WhiterunJorrvaskrBasement),
		// and loadLast then left the game in that room.
		if (bInside)
		{
			Step([this] { Dev(TEXT("game"), TEXT("{\"action\":\"list\",\"limit\":1}")); });
			Step([this] { CmpSave.Reset(); const int32 At = CmpReply.Find(TEXT("\"name\":\"")); if (At >= 0) { CmpSave = CmpReply.Mid(At + 8); CmpSave.LeftInline(CmpSave.Find(TEXT("\""))); }
				UE_LOG(LogDovahWorld, Display, TEXT("compare: the game's save to come back to: %s"), CmpSave.IsEmpty() ? TEXT("none found (newest at the end)") : *CmpSave); });
		}
		auto Alpha = [&](float A) { Step([this, A] { Dev(TEXT("papyrus"), FString::Printf(TEXT("{\"action\":\"call\",\"script\":\"Actor\",\"function\":\"SetAlpha\",\"self\":{\"form\":\"0x14\"},\"args\":[%.1f,false]}"), A)); }); };
		Alpha(0);                                                                      // the player out of the picture: inside, the free camera starts in their head
		Step([this] { Dev(TEXT("camera"), TEXT("{\"action\":\"freecam\",\"on\":true}")); });
		FString In;
		for (const FSpot& Sp : Spots)
		{
			if (Sp.Cell != In || Sp.bGo)                                               // spot lines with a cell or go: put them last (the start area is not loaded back between)
			{
				In = Sp.Cell;
				Step([this] { Dev(TEXT("camera"), TEXT("{\"action\":\"freecam\",\"on\":false}")); });
				const FString Go = Sp.Cell.IsEmpty() ? FString::Printf(TEXT("cow Tamriel %d %d"), FMath::FloorToInt(Sp.At.X / 4096), FMath::FloorToInt(Sp.At.Y / 4096)) : TEXT("coc ") + Sp.Cell;
				Step([this, Go] { Dev(TEXT("console"), FString::Printf(TEXT("{\"command\":\"%s\"}"), *Go)); });
				Step([this] { Dev(TEXT("scenario"), TEXT("{\"steps\":[{\"wait\":500},{\"waitUntil\":\"noBlockingMenu\"},{\"waitUntil\":\"playerLoaded\"},{\"wait\":3000}]}")); });   // a load (seen 5-10 s): the loading screen gone, then 3 s (author's choice)
				Step([this] { Dev(TEXT("menu"), TEXT("{\"action\":\"close\",\"name\":\"Dialogue Menu\"}")); });   // a guard may start talking on arrival (seen at Whiterun's gate)
				Alpha(0);
				Step([this] { Dev(TEXT("camera"), TEXT("{\"action\":\"freecam\",\"on\":true}")); });
			}
			Con(FString::Printf(TEXT("set gamehour to %.2f"), Sp.Hour));
			if (Sp.WeatherId) Con(FString::Printf(TEXT("fw %08X"), Sp.WeatherId));     // 8 digits: "fw 81A" did not switch, "fw 0000081A" did
			Step([this] { Dev(TEXT("scenario"), TEXT("{\"steps\":[{\"waitUntil\":\"weatherSettled\"}]}")); });   // fw: at once (measured); a blend would wait here
			Step([this] { Dev(TEXT("game"), TEXT("{\"action\":\"hideActors\",\"on\":true}")); });                 // again each spot: actors that came in since
			Step([this] { Dev(TEXT("game"), TEXT("{\"action\":\"setTimeScale\",\"scale\":0,\"freeze\":true,\"holdMs\":60000,\"waitMs\":200,\"allowTimeScale\":true}")); });   // still clouds and water: sky 0.84 -> 0.96 alike over 5 s
			for (const TPair<FString, FVector3f>& S : Sp.Shots)
			{
				const FVector3f P = S.Value; const FString Id = Sp.Name + S.Key; const float Down = Sp.Down, Head = Sp.Head;
				Step([this, P, Down, Head] { Dev(TEXT("camera"), FString::Printf(TEXT("{\"action\":\"drive\",\"x\":%f,\"y\":%f,\"z\":%f,\"pitch\":%f,\"yaw\":%f}"),
					P.X, P.Y, P.Z, FMath::DegreesToRadians(Down), FMath::DegreesToRadians(Head))); }, Stable > 0 ? 0.3f : 2.5f);   // the free camera arrives late: seen
				Step([this, Id, GameDir, Stable] { Dev(TEXT("capture"), FString::Printf(TEXT("{\"kind\":\"native\",\"checkpointId\":\"%s\",\"outDir\":\"%s\",\"cleanup\":true,\"allowTimeScale\":true%s}"), *Id, *GameDir,
					Stable > 0 ? *FString::Printf(TEXT(",\"untilStable\":%.4f"), Stable) : TEXT(""))); });   // devbench shoots until two in a row match (needs a locally changed DevBench; DK_COMPARE_STABLE=0 = the old fixed wait)
			}
			Step([this] { Dev(TEXT("game"), TEXT("{\"action\":\"setTimeScale\",\"scale\":1,\"waitMs\":200,\"allowTimeScale\":true}")); });
			Step([this] { Dev(TEXT("scenario"), TEXT("{\"steps\":[{\"waitUntil\":\"normalSpeed\"}]}")); });   // back at speed 1 before anything loads (a load at ~0 speed hung: seen)
		}
		Step([this] { Dev(TEXT("camera"), TEXT("{\"action\":\"freecam\",\"on\":false}")); });
		Alpha(1);
		Step([this] { Dev(TEXT("game"), TEXT("{\"action\":\"hideActors\",\"on\":false}")); });
		Con(TEXT("tg")); Con(TEXT("tm"));
		if (bInside) Step([this] { Dev(TEXT("game"), CmpSave.IsEmpty() ? FString(TEXT("{\"action\":\"loadLast\"}")) : FString::Printf(TEXT("{\"action\":\"load\",\"name\":\"%s\"}"), *CmpSave)); });
		}
		CmpFov = Knob(TEXT("DK_COMPARE_FOV"), 80);                                     // used only if no slide spot measures it
		if (const FSpot* Sp = Spots.FindByPredicate([](const FSpot& S) { return S.Shots.Num() > 1; }))   // the game's FOV from its own slide pair: centre px/unit s at height h over the ground, s = (W/2) / (h tan(fov/2))
			Step([this, Name = Sp->Name, At = Sp->At, GameDir]
			{
				float Match; int32 W;
				const float Px = FMath::Abs(CompareSlide(GameDir / TEXT("adhoc/default") / (Name + TEXT("_0.png")), GameDir / TEXT("adhoc/default") / (Name + TEXT("_x.png")), Match, W));
				const FVector Top(At.X * GameXform::CM, -At.Y * GameXform::CM, At.Z * GameXform::CM); FHitResult H;
				const bool bGround = GetWorld()->LineTraceSingleByChannel(H, Top, Top - FVector(0, 0, 1e6), ECC_WorldStatic);
				const float Hgt = bGround ? (Top.Z - H.ImpactPoint.Z) / GameXform::CM : 0.f;
				if (Px > 0 && Match > 0.6f && Hgt > 0) CmpFov = FMath::RadiansToDegrees(2 * FMath::Atan(W / (2 * (Px / 200) * Hgt)));
				UE_LOG(LogDovahWorld, Display, TEXT("compare: the game's FOV from %s slide: %.3f px/unit (match %.2f), %.0f units over the ground -> %.1f degrees wide%s"),
					*Name, Px / 200, Match, Hgt, CmpFov, Px > 0 && Match > 0.6f && Hgt > 0 ? TEXT("") : TEXT(" (NOT measured: DK_COMPARE_FOV)"));
			});
		for (int32 N = 0; N < Spots.Num(); ++N)                                       // then ours
		{
			const FSpot& Sp = Spots[N];
			Step([this, H = Sp.Hour, Wt = Sp.Weather] { Hour = H; CmpWeather = Wt; HideActors(true); });   // that spot's hour and weather; people and animals hidden as in the game
			for (const TPair<FString, FVector3f>& S : Sp.Shots)
			{
				const FVector3f P = S.Value + ShiftOf(Sp.Id); const FString Id = Sp.Name + S.Key;   // an interior: drawn at its shift
				const FVector Ue(P.X * GameXform::CM, -P.Y * GameXform::CM, P.Z * GameXform::CM);
				const FRotator Turn(-Sp.Down, Sp.Head - 90, 0);                        // game heading (clockwise from +y) -> UE yaw (game y mirrored)
				const bool bFirst = S.Key == TEXT("_0") && (N == 0 || Spots[N - 1].Cell != Sp.Cell || Sp.bGo);   // cells round it load / the interior builds
				for (int32 Pass = 0; Pass < 2; ++Pass)                                     // put the pawn there, then once more so its camera (not its feet) is on the spot
					Step([this, Pawn, Ue, Turn, Cell = Sp.Id]
					{
						if (Cell) PlayerIn = Cell;                                         // as DK_INSIDE: held until it is built
						Pawn->GetCharacterMovement()->SetMovementMode(MOVE_None);
						Pawn->SetActorHiddenInGame(true);
						APlayerController* Pc = Cast<APlayerController>(Pawn->GetController());
						if (!Pc) return;
						Pc->SetControlRotation(Turn);
						Pc->PlayerCameraManager->SetFOV(CmpFov);
						const FVector Off = Pc->PlayerCameraManager->GetCameraLocation() - Pawn->GetActorLocation();
						Pawn->SetActorLocation(Ue - Off, false, nullptr, ETeleportType::TeleportPhysics);
					}, Pass ? Light : 0.3f, Pass ? (bFirst ? Settle * 2 : S.Key == TEXT("_0") ? Settle : 3.f) : 0);   // the old fixed waits are now the most (a slide: 3 s, 1 s was too short once: road_x)
				Step([this, Id, UeDir] { FScreenshotRequest::RequestScreenshot(UeDir / (Id + TEXT(".png")), false, false); UE_LOG(LogDovahWorld, Display, TEXT("compare: picture %s"), *Id); }, 1.f);
			}
		}
		const int32 N = Spots.Num();
		Step([this] { UE_LOG(LogDovahWorld, Display, TEXT("compare: done, %d steps; next: DumpRefs -Compare=Saved\\Compare"), CmpSteps.Num()); if (Knob(TEXT("DK_COMPARE_LIVE"), 0) == 0) if (APlayerController* Pc = GetWorld()->GetFirstPlayerController()) Pc->ConsoleCommand(TEXT("quit")); });
		UE_LOG(LogDovahWorld, Display, TEXT("compare: %d spots, %d steps, default weather %s"), N, CmpSteps.Num(), *Wn);
	}
	const double Now = FPlatformTime::Seconds();
	if (bCmpBusy || CmpAt >= CmpSteps.Num() || Now < CmpNext) return;
	if (Now < CmpUntil && !Loaded()) return;                                        // a step with a Max: on once all is loaded, or at Max
	CmpSteps[CmpAt].Do();
	CmpNext = Now + CmpSteps[CmpAt].After;
	CmpUntil = CmpSteps[CmpAt].Max > CmpSteps[CmpAt].After ? Now + CmpSteps[CmpAt].Max : 0;
	++CmpAt;
}

// Every actor's body drawn or not (the compare hides them, as the game's side by devbench hideActors). Ceiling: actor parts with
// no bones (placed as plain models) stay.
void ADovahWorld::HideActors(bool bHide)
{
	for (const TSharedPtr<FPoser>& P : Posers)
	{
		if (!P || P->bPlayer) continue;
		if (P->Lead) P->Lead->SetHiddenInGame(bHide);
		for (USkinnedMeshComponent* K : P->Parts) if (K) K->SetHiddenInGame(bHide);
	}
}

void ADovahWorld::TickTest(float& Dt)
{
	if (TestQuitAt > 0 && FPlatformTime::Seconds() > TestQuitAt)                 // 1 s after the verdict (the cart picture gets saved): hard exit. A normal
	{                                                                             // "quit" while cells still load hung in shutdown (2026-11-06, log stopped after
		UE_LOG(LogDovahWorld, Display, TEXT("run end: %.1f game s, %.0f wall s (%.0f held for loading, %d holds), peak private RAM %.1f GB"), TestNow, FPlatformTime::Seconds() - StartTime, TestHeld, TestHolds, PeakGB());   // "Engine exit requested"; cause unchecked)
		GLog->Flush(); FPlatformMisc::RequestExit(true, TEXT("DovahKin test end"));   // Force = TerminateProcess (WindowsPlatformMisc.cpp:1482)
	}
	if (bTestEnded) return;
	TestNow = GetWorld()->GetTimeSeconds();
	if (!bTestKnobs) return;
	// Same world every run: while models or cells still load (worker threads, as fast as the PC is), the game is paused (no actor
	// ticks, no physics step: LevelTick.cpp:1650-1740) and our own tick runs with Dt 0, so each game frame sees the same loaded world.
	bool bLoading; { FScopeLock L(&Lock); bLoading = Workers || Pending.Num() || Parsed.Num(); } bLoading |= Queue.Num() > 0;   // far view + texture streaming: looks only, not held
	if (bLoading != UGameplayStatics::IsGamePaused(this))
	{
		UGameplayStatics::SetGamePaused(this, bLoading);
		if (bLoading) { ++TestHolds; TestHoldAt = FPlatformTime::Seconds(); } else TestHeld += FPlatformTime::Seconds() - TestHoldAt;
	}
	if (bLoading) { Dt = 0; if (FPlatformTime::Seconds() - TestHoldAt > 60) EndTest(false, FString::Printf(TEXT("load_stuck_60s_stage_%d"), TestStage)); return; }
	const float Until = Knob(TEXT("DK_TEST_UNTIL"), -1), MaxS = Knob(TEXT("DK_TEST_MAX"), 0), MemMax = Knob(TEXT("DK_MEM_MAX"), 0);
	int32 Stage = -1;
	if (Quests) { const FString Want = KnobText(TEXT("DK_QUEST")); for (const TPair<uint32, FQuestRun::FRun>& Q : Quests->Quests) if (Want.IsEmpty() || Q.Value.Q.Edid == Want) Stage = FMath::Max(Stage, Q.Value.Stage); }
	FVector Carts(0); for (const TPair<uint32, TArray<UPrimitiveComponent*>>& Cb : CartBodies) if (const UPrimitiveComponent* M = Moveable.FindRef(Cb.Key)) Carts += M->GetComponentLocation();
	if (Stage != TestStage || FVector::Dist(Carts, TestCartAt) > 10) { TestStage = Stage; TestCartAt = Carts; TestIdle = 0; } else TestIdle += Dt;   // 10 cm: still carts jitter less (GUESS, unmeasured)
	if (Until >= 0 && Stage >= Until) EndTest(true, FString::Printf(TEXT("stage_%d"), Stage));
	else if (MemMax > 0 && PeakGB() > MemMax) EndTest(false, FString::Printf(TEXT("ram_over_%.0fGB_stage_%d"), MemMax, Stage));
	else if (MaxS > 0 && TestNow > MaxS) EndTest(false, FString::Printf(TEXT("timeout_stage_%d"), Stage));
	else if (Quests && TestIdle > 60) EndTest(false, FString::Printf(TEXT("stuck_60s_stage_%d"), Stage));
}

void ADovahWorld::EndTest(bool bPass, const FString& Why)
{
	if (bTestEnded) return;
	bTestEnded = true;
	const FString Line = TestLine(bPass, Why, TestNow);
	FFileHelper::SaveStringToFile(Line + TEXT("\n"), *(FPaths::ProjectSavedDir() / TEXT("test_result.txt")));
	UE_LOG(LogDovahWorld, Display, TEXT("test result: %s (wall %.0f s)"), *Line, FPlatformTime::Seconds() - StartTime);
	TestQuitAt = FPlatformTime::Seconds() + 1;                                     // TickTest ends the game then
}

