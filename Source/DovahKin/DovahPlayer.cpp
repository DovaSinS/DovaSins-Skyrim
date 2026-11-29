// DovahPlayer.cpp: the player: keys, moves, combat, pick-up, quicksave (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"
#include "PhysicsEngine/PhysicsSettings.h"
#include "TimerManager.h"   // arrows stuck in a body (fAttachedArrowAgeMax)

// Third-person framing (OpenSky player-camera.md): the game's own numbers are in its exe and the user's ini, not the data. OpenSky's
// framing from the capsule: orbit (128 / 2 / 0.6) / tan(65 / 2) = about 167 units, shoulder offset 24 (one capsule radius), probe radius
// about 16.4 (the eye to a corner of the 10-unit near plane at 16:9). The pivot is the head bone, as in first person (PlayerMove).
float ThirdPersonArm() { return Knob(TEXT("DK_CAM_DIST"), 167) * GameXform::CM; }   // knob DK_CAM_DIST: orbit distance, game units (was a 300 cm stand-in)

static uint32 FindEdid(const FGameData& G, const TCHAR* Sig, const TCHAR* Edid)   // the record of that kind with that editor id (cached: one load order a run)
{
	static TMap<FString, uint32> Seen; const FString K = FString(Sig) + TEXT(" ") + Edid;
	if (const uint32* V = Seen.Find(K)) return *V;
	uint32 Id = 0; for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Sig == Sig && It.Value.Edid == Edid) { Id = It.Key; break; }
	return Seen.Add(K, Id);
}
static uint32 Lockpicks(const FGameData& G) { return FindEdid(G, TEXT("MISC"), TEXT("Lockpick")); }   // the CK default object LKPK names it (editor id: unproven)
static const TCHAR* LockSuffix[6] = {TEXT("VeryEasy"), TEXT("Easy"), TEXT("Average"), TEXT("Hard"), TEXT("VeryHard"), TEXT("Impossible")};   // GMST name parts by band (OpenSky locks.md)

ADovahCharacter::ADovahCharacter()
{
	Arm = CreateDefaultSubobject<USpringArmComponent>(TEXT("Arm"));
	Arm->SetupAttachment(GetCapsuleComponent());
	Arm->SetRelativeLocation(FVector(0, 0, BaseEyeHeight));
	Arm->bUsePawnControlRotation = true;
	Arm->TargetArmLength = 0;
	Arm->ProbeSize = 16.4f * GameXform::CM;                                         // the collision zoom's probe (OpenSky player-camera.md)
	Eye = CreateDefaultSubobject<UCameraComponent>(TEXT("Eye"));
	Eye->SetupAttachment(Arm);
	GetCharacterMovement()->MaxWalkSpeed = 500.f;
	GetCharacterMovement()->GravityScale = 1400.f * GameXform::CM / -UPhysicsSettings::Get()->DefaultGravityZ;   // 1,400 game units/s2 (OpenSky walk-mode.md, unproven) over the project gravity; knob DK_GRAVITY overrides
	GetCharacterMovement()->MaxFlySpeed = 6000.f;
	GetCharacterMovement()->BrakingDecelerationFlying = 8000.f;
}

void ADovahCharacter::SetupPlayerInputComponent(UInputComponent* In)
{
	Super::SetupPlayerInputComponent(In);
	static bool bKeys = false;
	if (!bKeys)                                                                    // ours, not the game's (the game's keys: ADovahWorld::GameKeys)
	{
		bKeys = true;
		UPlayerInput::AddEngineDefinedAxisMapping(FInputAxisKeyMapping("Dk_Turn", EKeys::MouseX, 1.f));
		UPlayerInput::AddEngineDefinedAxisMapping(FInputAxisKeyMapping("Dk_Look", EKeys::MouseY, -1.f));
		UPlayerInput::AddEngineDefinedActionMapping(FInputActionKeyMapping("Dk_Fly", EKeys::K));
	}
	In->BindAxis("Dk_Forward", this, &ADovahCharacter::Forward);
	In->BindAxis("Dk_Right", this, &ADovahCharacter::Right);
	In->BindAxis("Dk_Up", this, &ADovahCharacter::Up);
	In->BindAxis("Dk_Turn", this, &APawn::AddControllerYawInput);
	In->BindAxis("Dk_Look", this, &APawn::AddControllerPitchInput);
	In->BindAction("Dk_Fly", IE_Pressed, this, &ADovahCharacter::Fly);
	auto Key = [In](const TCHAR* Name, EInputEvent E, TFunction<void()> Fn)       // DkG_<the game's event name> (controlmap.txt)
	{
		FInputActionBinding B(FName(FString(TEXT("DkG_")) + Name), E);
		B.ActionDelegate.GetDelegateForManualSet().BindLambda(MoveTemp(Fn));
		B.bConsumeInput = false;
		In->AddActionBinding(B);
	};
	Key(TEXT("Jump"), IE_Pressed, [this] { if (!GetCharacterMovement()->IsFlying()) { Jump(); ++Jumps; } });
	Key(TEXT("Jump"), IE_Released, [this] { StopJumping(); });
	Key(TEXT("Sprint"), IE_Pressed, [this] { bSprint = true; });
	Key(TEXT("Sprint"), IE_Released, [this] { bSprint = false; });
	Key(TEXT("Run"), IE_Pressed, [this] { bRunHeld = true; });
	Key(TEXT("Run"), IE_Released, [this] { bRunHeld = false; });
	Key(TEXT("Sneak"), IE_Pressed, [this] { bSneak = !bSneak; });
	Key(TEXT("Toggle Always Run"), IE_Pressed, [this] { bAlwaysRun = !bAlwaysRun; });
	Key(TEXT("Auto-Move"), IE_Pressed, [this] { bAutoMove = !bAutoMove; });
	Key(TEXT("Ready Weapon"), IE_Pressed, [this] { bDrawn = !bDrawn; });
	Key(TEXT("Right Attack/Block"), IE_Pressed, [this] { bAttack = true; });
	Key(TEXT("Right Attack/Block"), IE_Released, [this] { bAttack = false; });
	Key(TEXT("Left Attack/Block"), IE_Pressed, [this] { bBlock = true; });
	Key(TEXT("Left Attack/Block"), IE_Released, [this] { bBlock = false; });
	Key(TEXT("Toggle POV"), IE_Pressed, [this] { if (bNoPovSwitch) return; bThird = !bThird; Arm->TargetArmLength = bThird ? ThirdPersonArm() : 0.f; });   // bNoPovSwitch: DisablePlayerControls cam switch (4) or a kill cam (PlayerMove)
}

void ADovahCharacter::Forward(float V)
{
	if (bTest) V = Test.X;
	if (bAutoMove && V == 0) V = 1;
	Wish.X = V;
	if (V == 0) return;
	const bool bFly = GetCharacterMovement()->IsFlying();
	const FRotator R = GetControlRotation();
	AddMovementInput(bFly ? R.Vector() : FRotator(0, R.Yaw, 0).Vector(), V);
}
void ADovahCharacter::Right(float V) { if (bTest) V = Test.Y; Wish.Y = V; if (V != 0) AddMovementInput(FRotator(0, GetControlRotation().Yaw, 0).RotateVector(FVector::RightVector), V); }
void ADovahCharacter::Up(float V) { if (V != 0 && GetCharacterMovement()->IsFlying()) AddMovementInput(FVector::UpVector, V); }
void ADovahCharacter::Fly() { GetCharacterMovement()->SetMovementMode(GetCharacterMovement()->IsFlying() ? MOVE_Falling : MOVE_Flying); }

#if PLATFORM_WINDOWS
extern "C" __declspec(dllimport) unsigned int __stdcall MapVirtualKeyW(unsigned int Code, unsigned int MapType);
#endif
static FKey ScanKey(uint32 Sc)                                                      // DirectInput scan code (0x80+ = E0 keys) -> Unreal key, through Windows' key codes
{
#if PLATFORM_WINDOWS
	static const TMap<uint32, uint32> Pad = {{0x47, 0x67}, {0x48, 0x68}, {0x49, 0x69}, {0x4b, 0x64}, {0x4c, 0x65}, {0x4d, 0x66}, {0x4f, 0x61}, {0x50, 0x62}, {0x51, 0x63}, {0x52, 0x60}};   // number pad: Windows gives the arrow-key codes
	const uint32 Vk = Pad.Contains(Sc) ? Pad[Sc] : MapVirtualKeyW(Sc < 0x80 ? Sc : (0xE000 | (Sc & 0x7f)), 3);   // 3 = MAPVK_VSC_TO_VK_EX (left/right Shift, Ctrl, Alt)
	if (!Vk) return FKey();
	const FKey K = FInputKeyManager::Get().GetKeyFromCodes(Vk, 0);
	return K.IsValid() ? K : FInputKeyManager::Get().GetKeyFromCodes(0, Vk);      // letters and digits: by character (their key code is the character)
#else
	return FKey();
#endif
}

// The game's PC key map (Interface\Controls\PC\controlmap.txt, columns as its own header says: event, keyboard, mouse,
// gamepad, then remappable: keyboard, mouse, gamepad): the Main Gameplay block's keys become DkG_<event> (moves: Dk_Forward /
// Dk_Right; Jump and Sneak also fly up / down). Key chords (a+b) are left out. Each event's first key is kept as a row for the
// journal's Controls page: KeyList gives the remappable ones with the key's name from keyboard_english.txt / mouse_english.txt
// (the name is also the key art's symbol in the movie, OpenSky controlmap.md), Remap moves an event to another key, SaveKeys
// keeps the changed ones in our own Saved\keys.txt (the game's files are never written).
struct FKeyRow { FString Ev; int32 Dev = 0, Dev0 = 0; uint32 Code = 0xff, Code0 = 0xff; bool bRemap = false; };   // Dev 0 = keyboard (scan code), 1 = mouse (button id); Dev0 / Code0 = the file's own
static TArray<FKeyRow> GKeyRows;
static TMap<uint32, FString> GKeyNames[2];                                          // code -> name, keyboard / mouse
static const TMap<uint32, FKey> GMouseKeys = {{0, EKeys::LeftMouseButton}, {1, EKeys::RightMouseButton}, {2, EKeys::MiddleMouseButton}, {8, EKeys::MouseScrollUp}, {9, EKeys::MouseScrollDown}};   // mouse button ids (0xa = mouse move: Look)
static FKey RowKey(int32 Dev, uint32 Code) { if (Dev) { const FKey* K = GMouseKeys.Find(Code); return K ? *K : FKey(); } return Code == 0xff ? FKey() : ScanKey(Code); }
static void MapKey(const FString& Ev, const FKey& K, bool bOn)                      // one key onto an event, or off it (the engine-wide lists have no remove of their own: taken out by hand)
{
	if (!K.IsValid()) return;
	auto Axis = [&](const TCHAR* N, float S) { const FInputAxisKeyMapping M(N, K, S); if (bOn) UPlayerInput::AddEngineDefinedAxisMapping(M); else const_cast<TArray<FInputAxisKeyMapping>&>(UPlayerInput::GetEngineDefinedAxisMappings()).Remove(M); };
	if (Ev == TEXT("Forward") || Ev == TEXT("Back")) Axis(TEXT("Dk_Forward"), Ev == TEXT("Forward") ? 1.f : -1.f);
	else if (Ev == TEXT("Strafe Left") || Ev == TEXT("Strafe Right")) Axis(TEXT("Dk_Right"), Ev == TEXT("Strafe Right") ? 1.f : -1.f);
	else { const FInputActionKeyMapping M(FName(TEXT("DkG_") + Ev), K); if (bOn) UPlayerInput::AddEngineDefinedActionMapping(M); else const_cast<TArray<FInputActionKeyMapping>&>(UPlayerInput::GetEngineDefinedActionMappings()).Remove(M); }
	if (Ev == TEXT("Jump") || Ev == TEXT("Sneak")) Axis(TEXT("Dk_Up"), Ev == TEXT("Jump") ? 1.f : -1.f);
}
static void RebuildKeys(UWorld* W) { if (APlayerController* Pc = W ? W->GetFirstPlayerController() : nullptr; Pc && Pc->PlayerInput) Pc->PlayerInput->ForceRebuildingKeyMaps(true); }
void ADovahWorld::GameKeys()
{
	static bool bDone = false;                                                     // engine-wide list: once per editor run
	if (bDone) return;
	const FString Dir = TEXT("interface\\controls\\pc\\"), Path = Dir + TEXT("controlmap.txt");
	auto ReadText = [this](const FString& P, FString& Out) { TArray<uint8> B; const int32* A = InArchive.Find(P); if (!A || !Archives[*A].Read(P, B)) return false; FFileHelper::BufferToString(Out, B.GetData(), B.Num()); return true; };
	FString Text;
	if (!ReadText(Path, Text)) { UE_LOG(LogDovahWorld, Warning, TEXT("key map %s not read: no game keys"), *Path); return; }
	bDone = true;
	for (int32 d = 0; d < 2; ++d)                                                   // key names: name, code (hex), then an optional Flash code
	{
		FString T; TArray<FString> Ls; if (!ReadText(Dir + (d ? TEXT("mouse_english.txt") : TEXT("keyboard_english.txt")), T)) continue;
		T.ParseIntoArrayLines(Ls);
		for (const FString& L : Ls) { TArray<FString> F; L.ParseIntoArray(F, TEXT("\t"), true); if (F.Num() >= 2 && !L.StartsWith(TEXT("//"))) GKeyNames[d].Add(uint32(FParse::HexNumber(*F[1].TrimStartAndEnd())), F[0].TrimStartAndEnd()); }
	}
	TArray<FString> Lines; Text.ParseIntoArrayLines(Lines, false);
	TArray<FString> Said; bool bIn = false;
	for (FString L : Lines)
	{
		L.TrimStartAndEndInline();
		if (L.StartsWith(TEXT("//"))) continue;
		if (L.IsEmpty()) { if (bIn) break; continue; }                             // a blank line ends the block (the file says so)
		bIn = true;
		TArray<FString> F; L.ParseIntoArray(F, TEXT("\t"), true);
		if (F.Num() < 2) continue;
		FKeyRow Row; Row.Ev = F[0].TrimStartAndEnd(); const FString& Ev = Row.Ev;
		Row.bRemap = F.Num() >= 6 && (F[4].TrimStartAndEnd() == TEXT("1") || F[5].TrimStartAndEnd() == TEXT("1"));
		TArray<FString> Codes; F[1].ParseIntoArray(Codes, TEXT(","));
		for (const FString& C : Codes)
		{
			const uint32 Sc = uint32(FParse::HexNumber(*C.TrimStartAndEnd()));
			if (C.Contains(TEXT("+")) || Sc == 0xff) continue;
			const FKey K = ScanKey(Sc);
			if (!K.IsValid()) { Said.Add(FString::Printf(TEXT("%s=?%s"), *Ev, *C)); continue; }
			MapKey(Ev, K, true); if (Row.Code == 0xff) Row.Code = Sc;
			Said.Add(Ev + TEXT("=") + K.ToString());
		}
		if (F.Num() >= 3 && !F[2].Contains(TEXT("+")) && F[2].TrimStartAndEnd() != TEXT("0xff"))
			if (const uint32 Mb = uint32(FParse::HexNumber(*F[2].TrimStartAndEnd())); GMouseKeys.Contains(Mb))
			{ MapKey(Ev, GMouseKeys[Mb], true); if (Row.Code == 0xff) { Row.Dev = 1; Row.Code = Mb; } Said.Add(Ev + TEXT("=") + GMouseKeys[Mb].ToString()); }
		Row.Dev0 = Row.Dev; Row.Code0 = Row.Code; GKeyRows.Add(Row);
	}
	TArray<FString> Mine; FFileHelper::LoadFileToStringArray(Mine, *(FPaths::ProjectSavedDir() / TEXT("keys.txt")));   // the player's own changes (SaveKeys): event, device, code
	for (const FString& L : Mine)
	{
		TArray<FString> F; L.ParseIntoArray(F, TEXT("\t"));
		if (F.Num() == 3) for (FKeyRow& R : GKeyRows) if (R.Ev == F[0]) { MapKey(R.Ev, RowKey(R.Dev, R.Code), false); R.Dev = FCString::Atoi(*F[1]); R.Code = uint32(FCString::Atoi(*F[2])); MapKey(R.Ev, RowKey(R.Dev, R.Code), true); Said.Add(R.Ev + TEXT(" -> ") + RowKey(R.Dev, R.Code).ToString()); }
	}
	RebuildKeys(GetWorld());
	UE_LOG(LogDovahWorld, Display, TEXT("game keys (%s, Main Gameplay): %s; ours: K fly"), *Path, *FString::Join(Said, TEXT(", ")));
}
void ADovahWorld::KeyList(TArray<TTuple<FString, FString, int32>>& Out)             // the Controls page: event, key name, code (mouse: 256 + button; that offset is ours, only shown when a key has no art)
{
	for (const FKeyRow& R : GKeyRows) if (R.bRemap) { const FString* N = GKeyNames[R.Dev].Find(R.Code); Out.Add(MakeTuple(R.Ev, N ? *N : R.Dev ? FString::Printf(TEXT("Mouse%d"), R.Code + 1) : FString(), int32(R.Code) + R.Dev * 256)); }
}
bool ADovahWorld::Remap(const FString& Event, const FKey& Key)                      // false: no such event, a key the game's map cannot name, or one held by an event that cannot move
{
	int32 Dev = 0; uint32 Code = 0xff;
	for (const TPair<uint32, FKey>& M : GMouseKeys) if (M.Value == Key) { Dev = 1; Code = M.Key; }
	if (!Dev) for (uint32 Sc = 1; Sc < 0xff && Code == 0xff; ++Sc) if (ScanKey(Sc) == Key) Code = Sc;
	FKeyRow* Row = GKeyRows.FindByPredicate([&](const FKeyRow& R) { return R.bRemap && R.Ev == Event; });
	if (!Row || Code == 0xff) return false;
	auto Put = [](FKeyRow& R, int32 D, uint32 C) { MapKey(R.Ev, RowKey(R.Dev, R.Code), false); R.Dev = D; R.Code = C; MapKey(R.Ev, RowKey(D, C), true); };
	for (const FKeyRow& R : GKeyRows) if (&R != Row && R.Dev == Dev && R.Code == Code && !R.bRemap) return false;
	for (FKeyRow& R : GKeyRows) if (&R != Row && R.Dev == Dev && R.Code == Code) Put(R, Row->Dev, Row->Code);   // the key's old event takes this one's key, so none is left without (OpenSky's rule; the game's own unproven)
	Put(*Row, Dev, Code); RebuildKeys(GetWorld());
	UE_LOG(LogDovahWorld, Display, TEXT("game keys: %s -> %s"), *Event, *Key.ToString());
	return true;
}
void ADovahWorld::SaveKeys(bool bReset)                                             // the changed keys to Saved\keys.txt; bReset: the file's own keys back first
{
	TArray<FString> Out;
	for (FKeyRow& R : GKeyRows)
	{
		if (bReset && (R.Dev != R.Dev0 || R.Code != R.Code0)) { MapKey(R.Ev, RowKey(R.Dev, R.Code), false); R.Dev = R.Dev0; R.Code = R.Code0; MapKey(R.Ev, RowKey(R.Dev, R.Code), true); }
		if (R.Dev != R.Dev0 || R.Code != R.Code0) Out.Add(FString::Printf(TEXT("%s\t%d\t%u"), *R.Ev, R.Dev, R.Code));
	}
	FFileHelper::SaveStringArrayToFile(Out, *(FPaths::ProjectSavedDir() / TEXT("keys.txt")));
	RebuildKeys(GetWorld());
	UE_LOG(LogDovahWorld, Display, TEXT("game keys: %d changed keys saved%s"), Out.Num(), bReset ? TEXT(" (reset to the game's own)") : TEXT(""));
}

// The player the game's way (not yet checked against the running game). State -> movement type: sneak, sprint (forward
// only), else default; walk or run = always-run (Caps Lock, SkyrimPrefs.ini bAlwaysRunByDefault) flipped while Run is held.
// Speed: the MOVT's Forward / Back / Left / Right for walk or run (ponytail: an ellipse between them; the exe's own blend
// is not in the data), game units x CM. Jump: v = sqrt(2 g h), h = GMST fJumpHeightMin, g = DK_GRAVITY (OpenSky walk-mode.md: 461 units/s at 76).
// The body: the race's skinned parts on the capsule's feet, posed by its behavior graph (Speed, SpeedSampled, Direction;
// moveStart/Stop, SprintStart/Stop, SneakStart/Stop, Jump*Start, JumpLand, JumpFall: names from the graph, when they are
// sent is the exe's: unchecked). First person: the body hidden (its shadow kept), the camera at its head bone.
void ADovahWorld::PlayerMove(ADovahCharacter* Pc, float Dt)
{
	const float ConfiguredFov = SettingsFov(Pc->Eye);
	Pc->Eye->SetFieldOfView(ConfiguredFov);
	UCharacterMovementComponent* Cm = Pc->GetCharacterMovement();
	bTestLog = Knob(TEXT("DK_PLAYER_TEST"), -1) >= 0;                               // the step-by-step graph / clip logs only while testing
	UpdatePlayerBody(Pc);
	FrameSplit::Lap(TEXT("player body update"));
	for (int32 i = Arrows.Num() - 1; i >= 0; --i)                                   // flying arrows: speed, gravity (PROJ Gravity x the player's gravity DK_GRAVITY: OpenSky projectiles.md uses the world's 1,400), hits
	{
		FArrow& A = Arrows[i];
		if (A.bStuck) continue;
		const FVector Next = A.Pos + A.Vel * Dt; A.Vel.Z += Cm->GetGravityZ() * A.Gravity * Dt; A.Flown += FVector::Dist(A.Pos, Next);
		FPoser* Hit = nullptr; float Hd = 1e9f;
		if (A.bAtPlayer)                                                              // an NPC's arrow: the player's capsule
		{
			const UCapsuleComponent* Cap = Pc->GetCapsuleComponent(); const FVector C = Cap->GetComponentLocation(), Up(0, 0, Cap->GetScaledCapsuleHalfHeight() - Cap->GetScaledCapsuleRadius());
			FVector N, Nc; FMath::SegmentDistToSegmentSafe(A.Pos, Next, C - Up, C + Up, N, Nc);
			if (FVector::Dist(N, Nc) < Cap->GetScaledCapsuleRadius())
			{
				const float Raw = A.Dmg * ArmorCut(PlayerDraw.Armor), Dmg = Raw * BlockCut(Cast<ACharacter>(Pc), -A.Vel, 0, false, Raw); Av[0] = FMath::Max(0.f, Av[0] - Dmg);   // weapon damage 0: the bow's own damage is not kept on the arrow (flat fBlockWeaponBase only: unchecked)
				UE_LOG(LogDovahWorld, Display, TEXT("an arrow hits the player after %.0f game units: %.1f damage, player health %.1f"), A.Flown / GameXform::CM, Dmg, Av[0]);
				if (Quests && Knob(TEXT("DK_PLAYER_ONHIT"), 1) != 0) Quests->Event(FPapObj{PlayerRef, -1}, TEXT("OnHit"), {FPapVal(), FPapVal(), FPapVal(), FPapVal::Of(false), FPapVal::Of(false), FPapVal::Of(false), FPapVal::Of(Dmg < Raw)});   // ponytail: aggressor / source None (FArrow keeps no shooter)
				if (A.Draw) A.Draw->DestroyComponent(); Arrows.RemoveAt(i); continue;
			}
		}
		else for (const TSharedPtr<FPoser>& P : Posers)
		{
			if (P->bPlayer || P->bDead || !P->Body) continue;
			const FVector C = P->Body->GetComponentLocation(), Up(0, 0, P->Body->GetScaledCapsuleHalfHeight() - P->Body->GetScaledCapsuleRadius());
			FVector N, Nc; FMath::SegmentDistToSegmentSafe(A.Pos, Next, C - Up, C + Up, N, Nc);   // the arrow's step vs the body capsule (ponytail: capsule, not the game's hit shapes)
			if (FVector::Dist(N, Nc) < P->Body->GetScaledCapsuleRadius() && FVector::Dist(A.Pos, N) < Hd) { Hd = FVector::Dist(A.Pos, N); Hit = P.Get(); }
		}
		FHitResult Wh; FCollisionQueryParams Q; Q.AddIgnoredActor(Pc);
		const bool bWall = GetWorld()->LineTraceSingleByChannel(Wh, A.Pos, Next, ECC_WorldStatic, Q);
		if (A.Spell && ((Hit && (!bWall || Hd < Wh.Distance)) || bWall))               // a spell projectile lands on the actor or the wall it reached (OpenSky spell-delivery.md: one projectile path)
		{
			FHand Sh; if (LoadHand(Sh, A.Spell))
			{
				const FVector Land = Hit && (!bWall || Hd < Wh.Distance) ? A.Pos + A.Vel.GetSafeNormal() * Hd : FVector(Wh.ImpactPoint);
				SpellLands(Sh, A.Mult, Hit && (!bWall || Hd < Wh.Distance) ? Hit : nullptr, false, Land);
				if (Sh.Proj.Flags & 0x2) Explode(Sh.Proj.Explosion, Land, bWall ? Wh.GetComponent() : nullptr);   // PROJ flag 0x02 Explosion (OpenSky traps.md; unproven)
				ImpactFx(Sh.Effect.ImpactSet, 0, Land);                                                              // MGEF impact data set on the ground's material
			}
			if (A.Draw) A.Draw->DestroyComponent(); Arrows.RemoveAt(i); continue;
		}
		if (Hit && (!bWall || Hd < Wh.Distance))
		{
			const float Dmg = HitActor(*Hit, A.Dmg, TEXT("arrow"));
			UE_LOG(LogDovahWorld, Display, TEXT("player arrow hits %s after %.0f game units: %.1f damage, health %.1f%s"), Hit->Mind ? *Hit->Mind->Name : TEXT("an actor"), A.Flown / GameXform::CM, Dmg, Hit->Health, Hit->Health <= 0 ? TEXT(": dead") : TEXT(""));
			if (Hit->Health <= 0)                                                     // a bow kill of the last enemy: the kill cam after the death (OpenSky kill-cam.md; 1.5 s = a shot with no track or max time)
			{                                                                         // knob DK_KILLCAM_ODDS = the game's frequency option; DK_KILLCAM_SLOW = the world's pace (ours: CAMS time mults not read)
				const bool bCam = KillCamOn() && LastEnemy(*Hit) && FMath::FRand() < Gf(TEXT("fKillCamBaseOdds"), 1) * Knob(TEXT("DK_KILLCAM_ODDS"), 1);
				Die(*Hit); if (Hit->bDead) Hit->Mind.Reset();   // the mind goes only on a real death (an essential kneels in bleedout and keeps it)
				if (bCam) StartKillCam(Pc, *Hit, 1.5f, FMath::Clamp(Knob(TEXT("DK_KILLCAM_SLOW"), 0.3f), 0.01f, 1.f));
			}
			const uint32 RecSub[2] = {PlayerRef, Hit->Ref};   // Mod Recover Arrow Chance (21, unproven; Hunter's Discipline) on iArrowInventoryChance
			if (Quests && Hit->Ref && FMath::FRand() * 100 < PapNatives::PerkValue(*Quests, PlayerRef, 21, Gf(TEXT("iArrowInventoryChance"), 33), RecSub)) if (const uint32 Ab = FindEdid(Game, TEXT("AMMO"), *AmmoName)) ++Quests->ItemsOf(Hit->Ref).FindOrAdd(Ab);   // UESP: 33% of the arrows that hit join the target's inventory
			// An arrow that hits a body stays in it, on the nearest bone, and goes after fAttachedArrowAgeMax (10 s) (OpenSky projectiles.md).
			// Knob DK_ARROW_STAY=0: removed at once (old way). ponytail: a world timer holds it, not the Arrows list (no cap, not saved).
			if (A.Draw && Hit->Lead && Knob(TEXT("DK_ARROW_STAY"), 1) != 0)
			{
				const FVector Tip = A.Pos + A.Vel.GetSafeNormal() * Hd; A.Draw->SetWorldLocation(Tip);
				A.Draw->AttachToComponent(Hit->Lead, FAttachmentTransformRules::KeepWorldTransform, Hit->Lead->FindClosestBone(Tip));
				TWeakObjectPtr<UStaticMeshComponent> W = A.Draw; FTimerHandle Th;
				GetWorldTimerManager().SetTimer(Th, FTimerDelegate::CreateWeakLambda(this, [W] { if (W.IsValid()) W->DestroyComponent(); }), FMath::Max(0.1f, Gf(TEXT("fAttachedArrowAgeMax"), 10)), false);
			}
			else if (A.Draw) A.Draw->DestroyComponent();
			Arrows.RemoveAt(i); continue;
		}
		if (bWall)                                                                     // it stays in the wall, fCombatMissileStickDepth (20) past the contact along its flight (OpenSky's reading; where the AMMO model's origin is: unchecked)
		{
			A.Pos = Wh.ImpactPoint + (Next - A.Pos).GetSafeNormal() * Gf(TEXT("fCombatMissileStickDepth"), 20) * GameXform::CM; A.bStuck = true;
			UE_LOG(LogDovahWorld, Display, TEXT("%s arrow stuck after %.0f game units"), A.bAtPlayer ? TEXT("an NPC's") : TEXT("player"), A.Flown / GameXform::CM);
		}
		else A.Pos = Next;
		if (A.Draw) A.Draw->SetWorldLocationAndRotation(A.Pos, (A.Vel.Rotation() + FRotator(0, 90, 0)).Quaternion());   // flight model faces game +y (UE -y): +90 (unchecked)
		if (A.Flown > A.Range * GameXform::CM) { if (A.Draw) A.Draw->DestroyComponent(); Arrows.RemoveAt(i); }
	}
	{                                                                                 // at most 15 stuck arrows: the oldest goes (UESP Skyrim:Archery; ponytail: kept when their cell unloads)
		int32 Stuck = 0; for (const FArrow& X : Arrows) Stuck += X.bStuck ? 1 : 0;
		for (int32 k = 0; k < Arrows.Num() && Stuck > 15;) if (Arrows[k].bStuck) { if (Arrows[k].Draw) Arrows[k].Draw->DestroyComponent(); Arrows.RemoveAt(k); --Stuck; } else ++k;
	}
	for (int32 i = Sprays.Num() - 1; i >= 0; --i)                                 // flying sprays: move, then go at the end of their range
	{
		FSpray& Sp = Sprays[i]; Sp.Left -= Dt;
		for (const TSharedPtr<FFx>& F : Sp.Fx) F->Post.AddToTranslation(Sp.Vel * Dt);
		if (Sp.Left <= 0) { for (const TSharedPtr<FFx>& F : Sp.Fx) { Fx.Remove(F); if (F->Draw) F->Draw->DestroyComponent(); } Sprays.RemoveAt(i); }
	}
	FrameSplit::Lap(TEXT("player arrows"));
	if (Knob(TEXT("DK_PLAYER_TEST"), -1) >= 0) TestClock += FMath::Min(Dt, 0.1f);     // the test's clock: a hitch (cells loading after the swim jump: 2-3 min seen) does not skip steps
	if (const float After = Knob(TEXT("DK_PLAYER_TEST"), -1); After >= 0 && (Cm->MovementMode == MOVE_Walking || bSwimming))   // test knob DK_PLAYER_TEST=<after s>: 3 s of each, then stop; swimming too (the swim step never left the water)
	{
		struct FStep { const TCHAR* Name; float X, Y; bool bRun, bSprint, bSneak, bJump, bThird; };
		static const FStep Steps[] = { // moving first, then fighting (Riverwood NPCs are out by then)
			{TEXT("walk"), 1, 0, true, false, false, false, false}, {TEXT("sprint"), 1, 0, false, true, false, false, true}, {TEXT("run"), 1, 0, false, false, false, false, false}, {TEXT("run back"), -1, 0, false, false, false, false, true}, {TEXT("run left"), 0, -1, false, false, false, false, true}, {TEXT("run right"), 0, 1, false, false, false, false, true}, {TEXT("sneak walk"), 1, 0, true, false, true, false, true}, {TEXT("sneak run"), 1, 0, false, false, true, false, true}, {TEXT("stand"), 0, 0, false, false, false, false, true}, {TEXT("standing jump"), 0, 0, false, false, false, true, true}, {TEXT("running jump"), 1, 0, false, false, false, true, true},
			{TEXT("swim"), 1, 0, false, false, false, false, true}, {TEXT("pick"), 0, 0, false, false, false, false, false}, {TEXT("use"), 0, 0, false, false, false, false, true}, {TEXT("save"), 0, 0, false, false, false, false, false}, {TEXT("draw"), 0, 0, false, false, false, false, false}, {TEXT("ready"), 0, 0, false, false, false, false, false}, {TEXT("attack"), 0, 0, false, false, false, false, false}, {TEXT("defend"), 0, 0, false, false, false, false, true}, {TEXT("defend"), 0, 0, false, false, false, false, true}, {TEXT("finish"), 0, 0, false, false, false, false, true}, {TEXT("watch"), 0, 0, false, false, false, false, true}, {TEXT("power attack"), 0, 0, false, false, false, false, true}, {TEXT("block"), 0, 0, false, false, false, false, true}, {TEXT("sheathe"), 0, 0, false, false, false, false, true}, {TEXT("load"), 0, 0, false, false, false, false, true}, {TEXT("stop"), 0, 0, false, false, false, false, true} };
		const float Now = TestClock;
		if (TestT0 < 0) TestT0 = Now + After;
		const int32 From = FMath::Clamp(int32(Knob(TEXT("DK_PLAYER_TEST_FROM"), 0)), 0, int32(UE_ARRAY_COUNT(Steps)) - 1);   // test knob: start at this step (0-based; 13 = use), e.g. to stay inside a DK_INSIDE room
		const int32 Step = Now < TestT0 ? -1 : FMath::Min(From + int32((Now - TestT0) / 3.f), int32(UE_ARRAY_COUNT(Steps)) - 1);
		if (Now >= TestT0 + 3.f * (UE_ARRAY_COUNT(Steps) - From)) EndTest(true, TEXT("player_test_done"));   // the last step's 3 s are over: verdict + quit
		if (Step != TestStep && Step >= 0)
		{
			const FStep& T = Steps[Step]; TestStep = Step;
			float Best = -1, BestYaw = 0;
			for (int32 k = 0; k < 16; ++k)                                         // 16 ways: walk 60-unit steps while the ground below rises or falls under 20 units a step and the capsule fits
			{
				const FVector Way = FRotator(0, k * 22.5f, 0).Vector();
				FCollisionQueryParams Q; Q.AddIgnoredActor(Pc);
				const FCollisionShape Cap = Pc->GetCapsuleComponent()->GetCollisionShape();
				FVector At = Pc->GetActorLocation(); float Free = 0;
				for (int32 n = 0; n < 40; ++n)
				{
					const FVector Next = At + Way * 60 * GameXform::CM;
					FHitResult Hit;
					if (GetWorld()->SweepSingleByChannel(Hit, At + FVector(0, 0, 30), Next + FVector(0, 0, 30), FQuat::Identity, ECC_Pawn, Cap, Q)) break;
					if (!GetWorld()->LineTraceSingleByChannel(Hit, Next + FVector(0, 0, 200), Next - FVector(0, 0, 400), ECC_Pawn, Q)) break;
					const float Z = Hit.ImpactPoint.Z + Cap.GetCapsuleHalfHeight();
					if (FMath::Abs(Z - At.Z) > 20 * GameXform::CM) break;
					At = FVector(Next.X, Next.Y, Z); Free += 60 * GameXform::CM;
				}
				if (Free > Best) { Best = Free; BestYaw = k * 22.5f; }
			}
			if (Pc->GetController() && (T.X != 0 || T.Y != 0)) Pc->GetController()->SetControlRotation(FRotator(0, BestYaw - FMath::RadiansToDegrees(FMath::Atan2(T.Y, T.X)), 0));   // the step's move (back, left...) points the open way; only steps that move
			UE_LOG(LogDovahWorld, Display, TEXT("player test: facing yaw %.0f, %.0f game units free"), BestYaw, Best / GameXform::CM);
			Pc->bTest = true; Pc->Test = FVector2D(T.X, T.Y); Pc->bRunHeld = T.bRun; Pc->bSprint = T.bSprint; Pc->bSneak = T.bSneak; Pc->bAlwaysRun = bAlwaysRunPref;
			if (T.bThird != Pc->bThird) { Pc->bThird = T.bThird; Pc->Arm->TargetArmLength = T.bThird ? ThirdPersonArm() : 0.f; }
			if (T.bJump) { Pc->Jump(); ++Pc->Jumps; }
			const FString Nm = T.Name;
			if (Nm == TEXT("swim"))                                                  // test only: the nearest spot where the ground is 150+ units under a cell's water: drop in there
			{
				FVector Deep(0); float Bd = 1e12f;
				for (const FCell& C : Cells) if (C.bHit && !C.Interior && C.Water < FLT_MAX)
					for (int32 y = 0; y < 16; ++y) for (int32 x = 0; x < 16; ++x)
					{
						const FVector P((C.Key.X * CellUnits + (x + 0.5f) * CellUnits / 16) * GameXform::CM, -(C.Key.Y * CellUnits + (y + 0.5f) * CellUnits / 16) * GameXform::CM, C.Water * GameXform::CM);
						FHitResult H; if (!GetWorld()->LineTraceSingleByChannel(H, P + FVector(0, 0, 50), P - FVector(0, 0, 3000), ECC_WorldStatic)) continue;
						if (P.Z - H.ImpactPoint.Z < 150 * GameXform::CM) continue;
						const float D = FVector::DistSquared(P, Pc->GetActorLocation()); if (D < Bd) { Bd = D; Deep = P; }
					}
				if (Bd < 1e12f) { Pc->SetActorLocation(Deep + FVector(0, 0, 30), false, nullptr, ETeleportType::TeleportPhysics); UE_LOG(LogDovahWorld, Display, TEXT("player test: into water %.0f game units away"), FMath::Sqrt(Bd) / GameXform::CM); }
				else UE_LOG(LogDovahWorld, Display, TEXT("player test: no deep water in the loaded cells"));
			}
			if (Nm == TEXT("pick"))                                                  // test only: the nearest placed item: stand 80 units away, look at it, Activate
			{
				int32 Bi = -1; float Bd = 1e9f; FVector BAt;
				for (const FCell& C : Cells) if (C.bDone && !C.Interior) for (int32 i : C.Refs)
				{
					const FRecordInfo* B = Game.Records.Find(Placed[i].Base); if (!B || !GameFiles::IsItem(B->Sig) || Taken.Contains(i)) continue;
					const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(Placed[i].Pos, Deg, L, Ro);
					const FVector At(L[0], L[1], L[2]); const float D = FVector::Dist(At, Pc->GetActorLocation());
					if (D < Bd) { Bd = D; Bi = i; BAt = At; }
				}
				if (Bi >= 0)
				{
					const FVector Stand = BAt + FVector(80 * GameXform::CM, 0, 0);
					Pc->SetActorLocation(Stand + FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 10), false, nullptr, ETeleportType::TeleportPhysics);
					PlayerBody->Lead->GetBoneIndex(TEXT("NPC Head [Head]"));
					if (Pc->GetController()) Pc->GetController()->SetControlRotation((BAt - Pc->Arm->GetComponentLocation()).Rotation());
					UE_LOG(LogDovahWorld, Display, TEXT("player test: next to item %s (was %.0f game units away)"), *Game.Records.FindRef(Placed[Bi].Base).Edid, Bd / GameXform::CM);
					TestPick = Now + 0.3f; TestPickAt = BAt;
				}
			}
			if (Nm == TEXT("use"))                                                   // test only: the nearest door / chest (not a load door) whose model has an Open sequence: stand before it, look at it, Activate
			{
				int32 Bi = -1; float Bd = 1e9f; FVector BAt; float BR = 0;
				for (const FCell& C : Cells) if (C.bDone) for (int32 i : C.Refs)                // interiors too (DK_INSIDE: a room door); interiors sit far off by their shift, so outside the nearest is still outside
				{
					const FRef& R = Placed[i]; const FRecordInfo* B = Game.Records.Find(R.Base);
					if (!B || R.Door || (B->Sig != TEXT("DOOR") && B->Sig != TEXT("CONT"))) continue;
					const TSharedPtr<FNif> N = AnimsOf.FindRef(PlacedModel[i]); UStaticMesh* SM = Meshes.FindRef(PlacedModel[i]); if (!SM) SM = Meshes.FindRef(PlacedModel[i] + TEXT("#0"));
					if (!N || !N->HasSeq(TEXT("Open")) || !SM) continue;
					const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])}; double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);
					const FTransform Tu(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]) + C.Shift, FVector(R.Scale));
					const FVector At = Tu.TransformPosition(SM->GetBounds().Origin); const float D = FVector::Dist(At, Pc->GetActorLocation());
					if (D < Bd) { Bd = D; Bi = i; BAt = At; BR = SM->GetBounds().SphereRadius * R.Scale; }
				}
				if (Bi >= 0)
				{
					const FVector Away = FVector(Pc->GetActorLocation() - BAt).GetSafeNormal2D();   // on the side the player comes from (open ground: the far side may be a wall)
					const FVector Stand = BAt + Away * (BR + 60 * GameXform::CM);
					Pc->SetActorLocation(Stand + FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 10), false, nullptr, ETeleportType::TeleportPhysics);
					if (Pc->GetController()) Pc->GetController()->SetControlRotation((BAt - Pc->Arm->GetComponentLocation()).Rotation());
					UE_LOG(LogDovahWorld, Display, TEXT("player test: before %s %s %08X (was %.0f game units away)"), *Game.Records.FindRef(Placed[Bi].Base).Sig, *Game.Records.FindRef(Placed[Bi].Base).Edid, Placed[Bi].Form, Bd / GameXform::CM);
					TestPick = Now + 0.3f; TestPickAt = BAt; TestUse = Placed[Bi].Form;
				}
				else UE_LOG(LogDovahWorld, Display, TEXT("player test: no door / chest with an Open sequence in the loaded cells"));
			}
			if (Nm == TEXT("save") && TestUse)                                       // check: the used ref plays its sequence and its moving part has left its closed pose
			{
				const int32* Pi = PlacedIndex.Find(TestUse); const TSharedPtr<FNif> N = Pi ? AnimsOf.FindRef(PlacedModel[*Pi]) : nullptr; const TPair<FString, float>* Pl = RefSeqs.Find(TestUse);
				float Moved = 0, Turned = 0;
				for (int32 a = 0; N && Pl && a < N->Anims.Num(); ++a)
				{
					const FTransform A0 = UeXf(N->AnimAt(a, 0, FString())), A1 = UeXf(N->AnimAt(a, float(FPlatformTime::Seconds() - StartTime) - Pl->Value, Pl->Key));
					Moved = FMath::Max(Moved, float(FVector::Dist(A0.GetLocation(), A1.GetLocation()))); Turned = FMath::Max(Turned, float(FMath::RadiansToDegrees(A0.GetRotation().AngularDistance(A1.GetRotation()))));
				}
				UE_LOG(LogDovahWorld, Display, TEXT("player test: use %08X: %s, part moved %.1f cm, turned %.1f deg"), TestUse, Pl ? *Pl->Key : TEXT("NOT PLAYING"), Moved, Turned);
			}
			if (Nm == TEXT("save")) QuickSave(Pc);
			if (Nm == TEXT("load")) { UE_LOG(LogDovahWorld, Display, TEXT("player test: before load: health %.1f, at %s"), Av[0], *Pc->GetActorLocation().ToString()); QuickLoad(Pc); UE_LOG(LogDovahWorld, Display, TEXT("player test: after load: health %.1f, at %s"), Av[0], *Pc->GetActorLocation().ToString()); }
			if (Nm == TEXT("draw")) Pc->bDrawn = true;
			if (Nm == TEXT("attack") || Nm == TEXT("finish"))                         // test only: stand 100 units in front of the nearest NPC, facing it
			{
				const FPoser* Near = nullptr; float ND = 1e9f;
				const FString Want = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_TEST_TARGET"));   // test knob: only NPCs whose name has this in it
				for (const TSharedPtr<FPoser>& P : Posers) if (!P->bPlayer && P->Lead && P->Lead->IsVisible() && P->Mind && !P->bDead && (Want.IsEmpty() || P->Mind->Name.Contains(Want)))   // the nearest one that is not Cowardly (to see it fight back)
				{
					FActorRec N; if (const FRecordInfo* R = Game.Records.Find(P->Mind->Npc)) GameFiles::ActorRec(*R, N);
					const float Raw = FVector::Dist(P->Lead->GetComponentLocation(), Pc->GetActorLocation());
					if (Raw > 8000 * GameXform::CM) continue;                             // only loaded ones (7 x 7 cells round the player)
					const float D = Raw + (N.Confidence == 0 ? 1e6f : 0.f);
					if (D < ND) { ND = D; Near = P.Get(); }
				}
				if (Near)
				{
					const FVector At = Near->Lead->GetComponentLocation(), Dir = (Pc->GetActorLocation() - At).GetSafeNormal2D();
					Pc->SetActorLocation(At + Dir * 100 * GameXform::CM + FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5), false, nullptr, ETeleportType::TeleportPhysics);
					if (Pc->GetController()) Pc->GetController()->SetControlRotation(Weapon.AnimType == 7 && Near->Body ? (Near->Body->GetComponentLocation() - Pc->Arm->GetComponentLocation()).Rotation() : (-Dir).Rotation());   // a bow aims at the body's middle
					UE_LOG(LogDovahWorld, Display, TEXT("player test: next to %s (was %.0f game units away)"), *Near->Mind->Name, FMath::Fmod(ND, 1e6f) / GameXform::CM);
				}
			}
			else if (Nm == TEXT("sheathe")) Pc->bDrawn = false;
			Pc->bAttack = Nm == TEXT("attack") || Nm == TEXT("power attack") || Nm == TEXT("finish"); Pc->bBlock = Nm == TEXT("block"); bTestFinish = Nm == TEXT("finish");
			UE_LOG(LogDovahWorld, Display, TEXT("player test: %s"), T.Name);
			if (Nm == TEXT("defend") && TestShotName != TEXT("player_defend") && Knob(TEXT("DK_PLAYER_DIE"), 0) != 0) Av[0] = FMath::Min(Av[0], 5.f);   // test knob DK_PLAYER_DIE=1: low health, to see the player die (the moving steps then do nothing)
			if (Nm == TEXT("defend") && TestShotName != TEXT("player_defend")) { TestShot = Now + 2.5f; TestShotName = TEXT("player_defend"); if (!Pc->bThird) { Pc->bThird = true; Pc->Arm->TargetArmLength = ThirdPersonArm(); } }
			if (Nm == TEXT("watch")) { TestShot = Now + 2.0f; TestShotName = TEXT("player_ragdoll"); Pc->Arm->bDoCollisionTest = false; Pc->Arm->TargetArmLength = 450.f; if (Pc->GetController()) Pc->GetController()->SetControlRotation(Pc->GetControlRotation() + FRotator(-35, 0, 0)); }   // test picture: from above, behind
			if (Nm == TEXT("power attack") && Hands[1].Id) { TestShot = Now + 0.6f; TestShotName = TEXT("player_cast"); Pc->bThird = true; Pc->Arm->TargetArmLength = ThirdPersonArm(); if (Pc->GetController()) Pc->GetController()->SetControlRotation(FRotator(-10, Pc->GetControlRotation().Yaw, 0)); }
			else if (Nm == TEXT("attack") || Nm == TEXT("block") || Nm == TEXT("power attack")) { TestShot = Now + 0.45f; TestShotName = FString(TEXT("player_")) + Nm.Replace(TEXT(" "), TEXT("_")); }
			PlayerLog = 1.5f;                                                        // its numbers 0.5 s in
		}
		else if (Step >= 0 && Steps[Step].bJump) Pc->StopJumping();
		if (TestPick > 0 && Now >= TestPick) { TestPick = 0; if (Pc->GetController()) Pc->GetController()->SetControlRotation((TestPickAt - Pc->Arm->GetComponentLocation()).Rotation()); if (!PickUp(Pc)) UE_LOG(LogDovahWorld, Display, TEXT("player test: nothing to pick up in reach")); }
		if (TestShot > 0 && Now >= TestShot) { TestShot = 0; FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("Screenshots") / (TestShotName + TEXT(".png")), true, false); UE_LOG(LogDovahWorld, Display, TEXT("player test: picture %s"), *TestShotName); }
		if (Step >= 0 && Pc->bAttack && Now - (TestT0 + Step * 3.f) > (FString(Steps[Step].Name) == TEXT("power attack") ? 1.f : 0.15f)) Pc->bAttack = false;   // tap / hold
	}
	FrameSplit::Lap(TEXT("player test"));
	const FVector2D W = Pc->Wish.GetSafeNormal();
	const float Water = WaterAt(Pc->GetActorLocation());                          // swimming: starts with the feet 90 units under the surface, stops when they are within 70 (OpenSky walk-mode.md: their own picks, no game setting)
	const float Deep = Water < FLT_MAX ? Water - (Pc->GetActorLocation().Z - Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight()) : -FLT_MAX;   // feet under the surface, cm
	if (!bSwimming && Deep > 90 * GameXform::CM && !Cm->IsFlying()) { bSwimming = true; Cm->SetMovementMode(MOVE_Flying); UE_LOG(LogDovahWorld, Display, TEXT("player swims: water at game height %.0f"), Water / GameXform::CM); }
	else if (bSwimming && Deep < 70 * GameXform::CM) { bSwimming = false; Cm->SetMovementMode(MOVE_Falling); UE_LOG(LogDovahWorld, Display, TEXT("player leaves the water")); }
	if (bSwimming)   // the eye held at the surface, at most 200 units/s up or down (same note); jump swims up, sneak dives, both at that 200 (OpenSky walk-mode.md)
	{
		const float Hold = (Water - Pc->BaseEyeHeight - Pc->GetActorLocation().Z) * 4.f, Up = Pc->bPressedJump ? 200 * GameXform::CM : Pc->bSneak ? -200 * GameXform::CM : Hold;
		Cm->Velocity.Z = FMath::Clamp(Pc->bPressedJump ? FMath::Min(Up, Hold) : Up, -200 * GameXform::CM, 200 * GameXform::CM); Cm->MaxFlySpeed = Cm->MaxWalkSpeed;   // up stops at the surface hold
	}
	// Breath (OpenSky walk-mode.md "Breath and drowning"): under water = the eye below the surface; fActorSwimBreathBase s (10: CK wiki default,
	// Skyrim.esm lacks it), then fActorSwimBreathDamage x max health a second; Water Breathing AV > 0 keeps it full; above water full at once.
	if (Knob(TEXT("DK_DROWN"), 1) != 0)   // knob DK_DROWN=0: no breath / drowning
	{
		const float BreathMax = Gf(TEXT("fActorSwimBreathBase"), 10);
		float Wb = 0; if (Quests && Water < FLT_MAX) { FPapVal Ret; float Wait = 0; if (PapNatives::Run(*Quests, TEXT("actor.getactorvalue"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FString(TEXT("WaterBreathing")))}, Ret, Wait)) Wb = Ret.AsFloat(); }
		if (Water < FLT_MAX && Pc->GetActorLocation().Z + Pc->BaseEyeHeight < Water && Wb <= 0 && (!PlayerBody || !PlayerBody->bDead))
		{
			if ((Breath = FMath::Max(0.f, (Breath < 0 ? BreathMax : Breath) - Dt)) <= 0) Av[0] = FMath::Max(0.f, Av[0] - Gf(TEXT("fActorSwimBreathDamage"), 0.08f) * AvMax[0] * Dt);
		}
		else Breath = BreathMax;
	}
	// Fall damage (OpenSky combat.md "Fall damage"): the highest point of the fall; landing faster than fJumpFallVelocityMin with a drop over
	// fJumpFallHeightMin hurts ((drop - min) x fJumpFallHeightMult) ^ fJumpFallHeightExponent. Defaults = OpenSky's install reads (600, 0.1, 1.45, 700).
	// FallTop FLT_MAX = not armed (start-up drop, a load): only a fall that left the ground counts; -FLT_MAX = on the ground.
	if (Cm->IsFalling()) { if (FallTop < FLT_MAX) FallTop = FMath::Max(FallTop, Pc->GetActorLocation().Z); FallSpeed = -Cm->Velocity.Z; }
	else
	{
		if (FallTop > -FLT_MAX && FallTop < FLT_MAX && Cm->IsMovingOnGround() && !bSwimming && Knob(TEXT("DK_FALL_DAMAGE"), 1) != 0)   // knob DK_FALL_DAMAGE=0: falls do not hurt
		{
			const float Drop = (FallTop - Pc->GetActorLocation().Z) / GameXform::CM, Excess = (Drop - Gf(TEXT("fJumpFallHeightMin"), 600)) * Gf(TEXT("fJumpFallHeightMult"), 0.1f);
			if (Excess > 0 && FallSpeed / GameXform::CM >= Gf(TEXT("fJumpFallVelocityMin"), 700))
			{
				float Dmg = FMath::Pow(Excess, Gf(TEXT("fJumpFallHeightExponent"), 1.45f));   // ponytail: difficulty mult not applied (no difficulty setting yet: = normal, x1)
				if (const uint32 Fs[1] = {PlayerRef}; Quests && Knob(TEXT("DK_FALL_PERK"), 1) != 0) Dmg = FMath::Max(0.f, PapNatives::PerkValue(*Quests, PlayerRef, 58, Dmg, Fs));   // Mod Falling Damage (58, unproven: OpenSky's enum; Acrobatics-type perks)
				Av[0] = FMath::Max(0.f, Av[0] - Dmg);
				UE_LOG(LogDovahWorld, Display, TEXT("player falls %.0f game units (%.0f u/s): %.1f damage, health %.1f"), Drop, FallSpeed / GameXform::CM, Dmg, Av[0]);
			}
		}
		FallTop = -FLT_MAX;   // flying / swimming / riding end a fall without damage
	}
	if (Knob(TEXT("DK_WATER_PUSH"), 1) != 0)   // water currents push the player (OpenSky water-physics.md; knob DK_WATER_PUSH=0: off)
	{
		bool bKnock = false; const FVector Feet = Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		const FVector Push = WaterPush(Feet, Cm->Velocity - LastPush, Cm->MaxWalkSpeed, bSwimming, Gf(TEXT("fWaterKnockdownSizeNormal"), 0.75f), bKnock);   // ponytail: the player's race = Normal size; knock down on bKnock = later
		Cm->Velocity += Push - LastPush; LastPush = Push;   // the push rides on the player's own movement; last step's push taken off first so it does not pile up
	}
	FrameSplit::Lap(TEXT("player water and falls"));
	static double WeighAt = 0; static float Weighed = 0;                          // the item sum: 4 times a second, not each frame (it reads every record + perk: 7 ms) (ponytail: a change shows up to 0.25 s late; an inventory-changed flag if that matters)
	if (const double Tw = FPlatformTime::Seconds(); Tw >= WeighAt) { WeighAt = Tw + 0.25; Weighed = CarriedWeight(); }
	if (const float Wt = Weighed; true)                                            // carry weight (OpenSky inventory-equipment.md, UESP Carry Weight): over the CarryWeight actor value = walk only; checked every frame (a script's ModAV counts at once)
	{
		LastCarried = Wt; float Most = Knob(TEXT("DK_CARRY"), 300);                // without the script side: UESP's base 300 (unproven stand-in)
		if (Quests) { FPapVal Ret; float Wait = 0; if (PapNatives::Run(*Quests, TEXT("actor.getactorvalue"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FString(TEXT("CarryWeight")))}, Ret, Wait) && Ret.AsFloat() > 0) Most = Ret.AsFloat(); }
		if (Wt > Most && !bOverEncumbered) Notice(GsText(TEXT("sOverEncumbered"), TEXT("Too heavy to run.")));
		bOverEncumbered = Wt > Most;                                               // ponytail: fast travel not built
	}
	FrameSplit::Lap(TEXT("player carry weight"));
	const int32 St = bSwimming ? 3 : Pc->bSneak ? 2 : Pc->bSprint && !bOverEncumbered && W.X > 0.5f && Av[2] > 0 ? 1 : 0;   // no sprint without stamina or over-encumbered
	const bool bRun = !bOverEncumbered && (St == 1 || Pc->bAlwaysRun != Pc->bRunHeld);
	const TArray<float>& S = MoveOf[St].Speeds;
	float Want = 0;
	if (S.Num() >= 8 && !W.IsNearlyZero())
	{
		const int32 r = bRun ? 1 : 0;
		const float Fb = W.X >= 0 ? S[4 + r] : S[6 + r], Lr = W.Y >= 0 ? S[2 + r] : S[0 + r];
		auto Part = [](float c, float v) { return FMath::IsNearlyZero(c, 1e-3f) ? 0.f : v > 0 ? FMath::Square(c / v) : 1e12f; };
		const float Sum = Part(W.X, Fb) + Part(W.Y, Lr);
		Want = Sum > 0 ? 1.f / FMath::Sqrt(Sum) : 0.f;
	}
	else if (!W.IsNearlyZero()) Want = bRun ? RunBase : WalkBase;                 // a movement type with no SPED: GMST fMoveCharRunBase / fMoveCharWalkBase (OpenSky walk-mode.md)
	if (!Cm->IsFlying() || bSwimming) Cm->MaxWalkSpeed = Want * GameXform::CM;
	if (JumpHeight > 0) Cm->JumpZVelocity = FMath::Sqrt(2.f * -Cm->GetGravityZ() * JumpHeight * GameXform::CM);
	if (!PlayerBody && !bPlayerTried && PlayerDraw.Models.Num() && !PlayerDraw.Models.ContainsByPredicate([this](const FString& M) { return !Meshes.Contains(M); }))
	{
		bPlayerTried = true;
		PlayerBody = MakeBody(PlayerDraw, FIntPoint(MAX_int32, MAX_int32), PlayerParts);
		if (PlayerBody)
		{
			PlayerBody->bPlayer = true; PlayerBody->Run.bRestart = Knob(TEXT("DK_RESTART"), 1) != 0;   // knob DK_RESTART=0 turns it off: an entered state's machines start again at their start state (Havok activates its generator), or at toNestedStateId (flag 8192, exe enum); weapon draw, attacks, sneak / sprint clips right with it
			Posers.Add(PlayerBody);
			RestorePlayerAnimation(*PlayerBody);
			// no OnLoad for the player: CK wiki OnLoad notes say it never fires on the player (only OnCellLoad)
			for (USkinnedMeshComponent* K : PlayerBody->Parts) K->bCastHiddenShadow = true;
			TArray<FString> Missing; if (PlayerBody->Beh) for (const TCHAR* E : {TEXT("moveStart"), TEXT("moveStop"), TEXT("SprintStart"), TEXT("SprintStop"), TEXT("SneakStart"), TEXT("SneakStop"), TEXT("JumpStandingStart"), TEXT("JumpDirectionalStart"), TEXT("JumpLand"), TEXT("JumpFall")}) if (!PlayerBody->Beh->EventNames.Contains(E)) Missing.Add(E);
			TArray<FString> NoVar; if (PlayerBody->Beh) for (const TCHAR* V : {TEXT("Speed"), TEXT("SpeedSampled"), TEXT("Direction")}) if (!PlayerBody->Beh->VarNames.Contains(V)) NoVar.Add(V);
			UE_LOG(LogDovahWorld, Display, TEXT("player body: %d skinned parts, graph %s; events not in it: %s; variables not in it: %s"), PlayerBody->Parts.Num(), PlayerBody->Beh ? TEXT("running") : TEXT("NONE"),
				Missing.Num() ? *FString::Join(Missing, TEXT(", ")) : TEXT("none"), NoVar.Num() ? *FString::Join(NoVar, TEXT(", ")) : TEXT("none"));
		}
		else UE_LOG(LogDovahWorld, Warning, TEXT("player body: no skinned parts (%d models)"), PlayerDraw.Models.Num());
	}
	if (!FirstBody && !bFirstTried && FirstDraw.Models.Num() && !FirstDraw.Models.ContainsByPredicate([this](const FString& M) { return !Meshes.Contains(M); }))
	{
		bFirstTried = true;
		FirstBody = MakeBody(FirstDraw, FIntPoint(MAX_int32, MAX_int32 - 1), PlayerParts);
		if (FirstBody)
		{
			FirstBody->bPlayer = true; Posers.Add(FirstBody);
			RestorePlayerAnimation(*FirstBody);
			Pc->Eye->bEnableFirstPersonScale = true; Pc->Eye->SetFirstPersonScale(Knob(TEXT("DK_FP_SCALE"), 0.5f));   // the arms (15-45 units out) drawn pulled toward the eye, so a wall at the capsule (24) never covers them; OpenSky squeezes depth instead. Knob DK_FP_SCALE (ours: no source)
			for (USkinnedMeshComponent* K : FirstBody->Parts) { K->SetCastShadow(false); K->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson); }   // the arms throw no shadow (the body does); UE first-person rendering keeps them in front of walls
			UE_LOG(LogDovahWorld, Display, TEXT("player first-person body: %d skinned parts, graph %s, camera bone %s"), FirstBody->Parts.Num(), FirstBody->Beh ? TEXT("running") : TEXT("NONE"),
				FirstBody->Lead && FirstBody->Lead->GetBoneIndex(TEXT("Camera1st [Cam1]")) != INDEX_NONE ? TEXT("found") : TEXT("MISSING"));
		}
		else UE_LOG(LogDovahWorld, Warning, TEXT("player first-person body: no skinned parts (%d models)"), FirstDraw.Models.Num());
	}
	FrameSplit::Lap(TEXT("player make body"));
	if (APlayerController* Ctl = Cast<APlayerController>(Pc->GetController()); Ctl && Ctl->PlayerInput)   // Activate (the game's key): pick up an item in reach
	{
		auto Pressed = [Ctl](const TCHAR* Act) { bool b = false; for (const FInputActionKeyMapping& K : Ctl->PlayerInput->GetKeysForAction(Act)) b |= Ctl->WasInputKeyJustPressed(K.Key); return b; };
		TickLockpick(Pc, Dt);
		if (Pressed(TEXT("DkG_Activate"))) PickUp(Pc);
		if (const double Now = FPlatformTime::Seconds(); Now >= PromptAt)            // the crosshair prompt "<verb> <name>", 10 a second (DovahHud shows HudPrompt)
		{
			PromptAt = Now + 0.1; const FUseTarget T = UseTarget(Pc);
			HudPrompt = Lockpick.bOn || PlayerMount || (T.Placed < 0 && !T.Actor) ? FString() : T.Verb + TEXT(" ") + T.Name;
		}
		if (Pressed(TEXT("DkG_Quicksave"))) QuickSave(Pc);
		if (Pressed(TEXT("DkG_Quickload"))) QuickLoad(Pc);
	}
	for (int32 d = DueUses.Num() - 1; d >= 0; --d)                                  // activate children whose delay is up
		if (GetWorld()->GetTimeSeconds() >= DueUses[d].At) { const FDueUse U = DueUses[d]; DueUses.RemoveAt(d); ActivateRef(U.Ref, U.By, true); }
	SyncPlayer();                                                                   // a script's EquipItem / SetRace reaches the body (before it is used: this can make it again)
	FrameSplit::Lap(TEXT("player input"));
	if (InBeastForm() && !Pc->bThird) { Pc->bThird = true; Pc->Arm->TargetArmLength = ThirdPersonArm(); }   // a beast form has no first-person graph: third person only (OpenSky beast-forms.md)
	if (!PlayerBody || !PlayerBody->Lead) return;
	if (Quests) if (const TMap<FString, FPapVal>* Gm = Quests->State.Find(FPapObj{PlayerRef, -1})) if (const FPapVal* G = Gm->Find(TEXT("god_mode")); G && G->Truth()) Av[0] = AvMax[0];   // Debug.SetGodMode (DovahNatives god_mode): no damage sticks
	if (Av[0] <= 0 && !PlayerBody->bDead)                                        // the player dies: its own body becomes the race ragdoll (as an NPC's), third person, no more input (ponytail: the game's death camera / load menu are not done)
	{
		Die(*PlayerBody); Pc->bThird = true; Pc->Arm->TargetArmLength = ThirdPersonArm(); Pc->DisableInput(nullptr); Cm->DisableMovement();
		if (FirstBody) for (USkinnedMeshComponent* K : FirstBody->Parts) K->SetHiddenInGame(true);
		if (WeaponPart) WeaponPart->SetHiddenInGame(true); if (FirstWeapon) FirstWeapon->SetHiddenInGame(true);
		if (Knob(TEXT("DK_DEAD_NOTICE"), 1) != 0) Notice(GsText(TEXT("sMiscPlayerDeadMessage"), TEXT("You died.")));   // OpenSky ragdoll.md (GMST name unproven). DK_DEAD_NOTICE=0: none
		UE_LOG(LogDovahWorld, Display, TEXT("player died: ragdoll on"));
	}
	if (PlayerBody->bDead && (DeathWait += Dt) >= DeathReload)                      // the game: fPlayerDeathReloadTime after death the newest save loads (seen: ~3.7 s with the load); here: the quicksave
	{
		FPoser& P = *PlayerBody; DeathWait = 0;
		if (P.Rag) { P.Rag->DestroyComponent(); P.Rag = nullptr; }
		for (USkinnedMeshComponent* K : P.Parts) if (K != P.Lead) K->SetLeaderPoseComponent(P.Lead);
		P.Lead->SetVisibility(true); P.bDead = false;
		if (FirstBody) for (USkinnedMeshComponent* K : FirstBody->Parts) K->SetHiddenInGame(false);
		if (WeaponPart) WeaponPart->SetHiddenInGame(false); if (FirstWeapon) FirstWeapon->SetHiddenInGame(false);
		if (APlayerController* Ctl = Cast<APlayerController>(Pc->GetController())) Pc->EnableInput(Ctl);
		Cm->SetMovementMode(MOVE_Walking); Pc->bThird = false; Pc->Arm->TargetArmLength = 0.f;
		QuickLoad(Pc);
		if (Av[0] <= 0) Av[0] = AvMax[0];                                           // no quicksave yet: stand up where it fell (ponytail: the game would load its newest save)
		UE_LOG(LogDovahWorld, Display, TEXT("player died: loaded after %.1f s (fPlayerDeathReloadTime)"), DeathReload);
	}
	if (PlayerBody->bDead) return;
	TickRide(Pc, Dt);                                                               // on a horse: it carries the capsule (OpenSky riding.md)
	FrameSplit::Lap(TEXT("player ride"));
	const FVector Feet = Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
	FTransform X(FRotator(0, Pc->GetActorRotation().Yaw + 90, 0), Feet, PlayerDraw.T.GetScale3D() * Pc->GetActorScale3D());   // reference/race scale + Blueprint pawn scale; body faces +90 to the capsule's front
	if (const FRide* Rd = Rides.Find(PlayerRef); Rd && !Cm->IsFlying()) if (const UStaticMeshComponent* V = Moveable.FindRef(Rd->Vehicle)) X.SetRotation(V->GetComponentQuat());   // seated: turned with the cart (the seat idle places it); the mouse turns only the view
	if (FPoser* Hm = PlayerMount ? PoserOf(PlayerMount) : nullptr; Hm && Hm->Lead) X.SetRotation(Hm->Lead->GetComponentQuat());   // riding: turned with the horse
	for (USkinnedMeshComponent* K : PlayerBody->Parts) { K->SetWorldTransform(X); K->SetHiddenInGame(!Pc->bThird); }
	static const FName Head(TEXT("NPC Head [Head]"));
	const TSharedPtr<FPoser>* Dead = TestShotName == TEXT("player_ragdoll") ? Posers.FindByPredicate([](const TSharedPtr<FPoser>& P) { return P->Rag != nullptr; }) : nullptr;
	if (Dead) { Pc->Arm->SetWorldLocation((*Dead)->Rag->GetBoneLocation(TEXT("NPC COM [COM ]"))); if (Pc->GetController()) Pc->GetController()->SetControlRotation(FRotator(-60, Pc->GetControlRotation().Yaw, 0)); }   // test picture: look down at the body
	else if (PlayerBody->Lead->GetBoneIndex(Head) != INDEX_NONE) Pc->Arm->SetWorldLocation(PlayerBody->Lead->GetBoneLocation(Head));
	Pc->Arm->SocketOffset = FVector(0, Pc->Arm->TargetArmLength > 0 ? Knob(TEXT("DK_CAM_SHOULDER"), 24) * GameXform::CM : 0.f, 0);   // third person: over the right shoulder (OpenSky 24 units); knob DK_CAM_SHOULDER
	{ const float T = float(FPlatformTime::Seconds() - ShakeAt), F = ShakeTime > 0 ? FMath::Max(0.f, 1 - T / ShakeTime) : 0.f; Pc->Eye->SetRelativeLocation(FVector(FMath::Sin(T * 61), FMath::Sin(T * 83 + 1), FMath::Sin(T * 47 + 2)) * ShakeSize * F * GameXform::CM); }   // Game.ShakeCamera (ShakeCamera)
	if (FirstBody && FirstBody->Lead && FirstBody->Sk)                             // first person: its Camera1st bone (rest pose) at the camera, turned with the view (ponytail: the exe's own camera / arm sway rules are not read)
	{
		const int32 Cb = FirstBody->Sk->Names.IndexOfByKey(FName(TEXT("Camera1st [Cam1]")));
		const FRotator V = Pc->GetControlRotation();
		const FQuat Q = FRotator(0, V.Yaw + 90, 0).Quaternion() * FQuat(FVector::XAxisVector, FMath::DegreesToRadians(-V.Pitch));   // the body faces game +y (UE -y); pitch about its own side axis
		const FTransform Cam(Q, Pc->Arm->GetComponentLocation(), FirstDraw.T.GetScale3D() * Pc->GetActorScale3D());
		const FTransform Root = FirstBody->Sk->Model.IsValidIndex(Cb) ? FTransform(Q, Cam.GetLocation() - Q.RotateVector(FirstBody->Sk->Model[Cb].GetLocation() * Cam.GetScale3D()), Cam.GetScale3D()) : Cam;
		const FPapVal* Geo = Quests && Quests->State.Contains(FPapObj{PlayerRef, -1}) ? Quests->State[FPapObj{PlayerRef, -1}].Find(TEXT("showfirstpersongeometry")) : nullptr; const bool bArmsOff = Geo && !Geo->Truth() && Knob(TEXT("DK_FP_GEOMETRY"), 0) != 0;   // Game.ShowFirstPersonGeometry(false) hides the arms (DovahNatives flag; never called = shown). Knob DK_FP_GEOMETRY=1 turns it on: off by default (MQ101 hides them at 0.10 s; how the game shows them again is not known)
		for (USkinnedMeshComponent* K : FirstBody->Parts) { K->SetWorldTransform(Root); K->SetHiddenInGame(Pc->bThird || bArmsOff); }
		if (FirstWeapon) FirstWeapon->SetHiddenInGame(Pc->bThird || Hands[1].Id || bArmsOff);
		if (FirstScabbard) FirstScabbard->SetHiddenInGame(Pc->bThird);
	}
	TickKillCam(Pc);                                                                // a kill cam's eye writes over the view (below: OpenSky kill-cam.md)
	FrameSplit::Lap(TEXT("player camera"));
	Pc->bNoPovSwitch = bKillCamOn || (Quests && !(Quests->Controls & 4));          // DisablePlayerControls cam switch bit (4): the POV key does nothing
	if (!PlayerBody->Beh) return;
	const FHkBehavior& G = *PlayerBody->Beh; FHkBehavior::FRun& R = PlayerBody->Run;
	const FVector Local = FRotator(0, Pc->GetActorRotation().Yaw, 0).UnrotateVector(Cm->Velocity);
	const float Gs = Local.Size2D() / GameXform::CM;                               // game units / s
	const float Dir = Gs > 1 ? FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Local.Y, Local.X)) + 360.f, 360.f) / 360.f : 0.f;   // 0 front, 0.25 right (unchecked)
	G.SetVar(R, TEXT("Speed"), Gs); G.SetVar(R, TEXT("SpeedSampled"), Gs); G.SetVar(R, TEXT("Direction"), Dir);
	if (Knob(TEXT("DK_DRIVE"), 0) != 0) { FHkBehavior::FDrive D = G.Current(R); D.bEdges = false; D.bPlayer = true; D.bRiding = PlayerMount != 0; D.Speed = Gs; D.Direction = Dir; G.Drive(R, D); }   // knob DK_DRIVE=1: the engine's graph variables through Drive (off until a Helgen test)
	const int32 Is = G.VarNames.IndexOfByKey(TEXT("iState_") + MoveOf[St].Mnam);   // the movement type's own state number: the graph's iState_<MOVT MNAM> (names match in both files)
	if (R.Vars.IsValidIndex(Is)) G.SetVar(R, TEXT("iState"), R.Vars[Is]);
	G.SetVar(R, TEXT("bIsRiding"), PlayerMount != 0);   // OpenSky actor-state-graph.md
	{ const TSet<FString> F = Quests ? PapNatives::PerkGraphFlags(*Quests, PlayerRef) : TSet<FString>(); for (const TCHAR* N : {TEXT("bPerkShieldCharge"), TEXT("bPerkQuickdraw"), TEXT("bPerkQuickShot")}) G.SetVar(R, N, F.Contains(N)); for (const FString& N : F) G.SetVar(R, *N, true); }   // perk entry 54 graph bools
	if (PlayerMount) { const int32 Ih = G.VarNames.IndexOfByKey(bMountSprint ? TEXT("iState_HorseSprint") : TEXT("iState_NPCHorse")); if (R.Vars.IsValidIndex(Ih)) G.SetVar(R, TEXT("iState"), R.Vars[Ih]); G.SetVar(R, TEXT("Speed"), MountSpeed); }   // riding: the rider's graph follows the mount (OpenSky riding.md)
	G.SetVar(R, TEXT("IsSprinting"), St == 1);   // by name (unchecked)
	for (const TCHAR* V : {TEXT("IsFirstPerson"), TEXT("i1stPerson"), TEXT("fIsFirstPerson")}) G.SetVar(R, V, 0.f);   // the perspective is the graph's own: 0 on the third-person graph always, 1 on the first-person one (OpenSky first-person.md)
	G.SetVar(R, TEXT("bInSwimState"), St == 3); G.SetVar(R, TEXT("SwimDirection"), Dir);   // by name (unchecked: SwimDirection = Direction)
	auto Send = [this](const TCHAR* E) { SendPlayer(E); };
	if (!WeaponPart && !WeaponModel.IsEmpty())                                  // the weapon on its Prn node (the nif's own "Prn" string, e.g. WeaponSword); its scabbard stays there when drawn
		if (UStaticMesh* Wm = Meshes.Contains(WeaponModel + TEXT("|blade")) ? Meshes.FindRef(WeaponModel + TEXT("|blade")) : Meshes.FindRef(WeaponModel))
		{
			WeaponPart = NewObject<UStaticMeshComponent>(this, TEXT("PlayerWeapon"));
			WeaponPart->SetStaticMesh(Wm); WeaponPart->SetCollisionEnabled(ECollisionEnabled::NoCollision); WeaponPart->bCastHiddenShadow = true;
			WeaponPart->RegisterComponent();
			static const TCHAR* Sheath[] = {TEXT("WEAPON"), TEXT("WeaponSword"), TEXT("WeaponDagger"), TEXT("WeaponAxe"), TEXT("WeaponMace"), TEXT("WeaponBack"), TEXT("WeaponBack"), TEXT("WeaponBow"), TEXT("WeaponStaff"), TEXT("WeaponBow")};   // by WEAP animation type 0..9
			const FName Node = !PrnOf.FindRef(WeaponModel).IsEmpty() ? FName(*PrnOf.FindRef(WeaponModel)) : FName(Sheath[FMath::Min<int32>(Weapon.AnimType, 9)]);
			WeaponPart->AttachToComponent(PlayerBody->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Node);
			if (UStaticMesh* Sm = Meshes.FindRef(WeaponModel + TEXT("|scb")))
			{
				ScabbardPart = NewObject<UStaticMeshComponent>(this, TEXT("PlayerScabbard")); ScabbardPart->SetStaticMesh(Sm); ScabbardPart->SetCollisionEnabled(ECollisionEnabled::NoCollision); ScabbardPart->bCastHiddenShadow = true;
				ScabbardPart->RegisterComponent(); ScabbardPart->AttachToComponent(PlayerBody->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Node);
			}
			UE_LOG(LogDovahWorld, Display, TEXT("player weapon model on %s (Prn \"%s\", scabbard part %s, bone %s), WEAPON bone %s"), *Node.ToString(), *PrnOf.FindRef(WeaponModel), Meshes.FindRef(WeaponModel + TEXT("|scb")) ? TEXT("yes") : TEXT("none"), PlayerBody->Lead->GetBoneIndex(Node) != INDEX_NONE ? TEXT("found") : TEXT("MISSING"), PlayerBody->Lead->GetBoneIndex(TEXT("WEAPON")) != INDEX_NONE ? TEXT("found") : TEXT("MISSING"));
		}
	if (!FirstWeapon && FirstBody && FirstBody->Lead && !FirstWeaponModel.IsEmpty())   // the weapon's first-person model (WEAP WNAM STAT) on the first-person skeleton
		if (UStaticMesh* Fm = Meshes.Contains(FirstWeaponModel + TEXT("|blade")) ? Meshes.FindRef(FirstWeaponModel + TEXT("|blade")) : Meshes.FindRef(FirstWeaponModel))
		{
			FirstWeapon = NewObject<UStaticMeshComponent>(this, TEXT("PlayerFirstWeapon"));
			FirstWeapon->SetStaticMesh(Fm); FirstWeapon->SetCollisionEnabled(ECollisionEnabled::NoCollision); FirstWeapon->SetCastShadow(false); FirstWeapon->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson);
			FirstWeapon->RegisterComponent();
			const FName Pn = !PrnOf.FindRef(FirstWeaponModel).IsEmpty() ? FName(*PrnOf.FindRef(FirstWeaponModel)) : FName(TEXT("WeaponSword"));
			FirstWeapon->AttachToComponent(FirstBody->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, bInHand ? FName(TEXT("WEAPON")) : Pn);
			if (UStaticMesh* Sm = Meshes.FindRef(FirstWeaponModel + TEXT("|scb")))
			{ FirstScabbard = NewObject<UStaticMeshComponent>(this, TEXT("PlayerFirstScabbard")); FirstScabbard->SetStaticMesh(Sm); FirstScabbard->SetCollisionEnabled(ECollisionEnabled::NoCollision); FirstScabbard->SetCastShadow(false); FirstScabbard->SetFirstPersonPrimitiveType(EFirstPersonPrimitiveType::FirstPerson); FirstScabbard->RegisterComponent(); FirstScabbard->AttachToComponent(FirstBody->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Pn); }
		}
	if (WeaponPart) WeaponPart->SetHiddenInGame(!Pc->bThird || Hands[1].Id);   // a spell in the right hand: the weapon stays away (ponytail: not unequipped, just not drawn)
	if (ScabbardPart) ScabbardPart->SetHiddenInGame(!Pc->bThird);
	{ const int32 Rh = GraphHand(Weapon.AnimType); G.SetVar(R, TEXT("iRightHandType"), Hands[1].Id ? 9 : Rh); G.SetVar(R, TEXT("iLeftHandType"), Hands[0].Id ? 9 : Rh == 5 || Rh == 6 || Rh == 7 || Rh == 12 ? Rh : 0); }   // two-handers report on both hands (OpenSky combat-graph-names.md "The left hand"; ponytail: no shield 10 / off-hand weapon yet);   // a spell in the right hand: 9 (the graph's own selectors: child 9 = MRh_PreAimedCon, 8 = staff, 12 = crossbow)
	G.SetVar(R, TEXT("weaponSpeedMult"), Weapon.Speed > 0 ? Weapon.Speed : 1.f);   // by name: WEAP speed (unchecked)
	if (Pc->bDrawn != bWasDrawn)
	{
		if (Hands[0].Id || Hands[1].Id) Send(Pc->bDrawn ? TEXT("Magic_Equip") : TEXT("Unequip"));   // a spell in the right hand: the graph's magic way in (Default_Behavior MT_LeftHandOverride -> Magic_EquipModifierGenerator)
		else Send(Pc->bDrawn ? TEXT("WeapEquip") : TEXT("Unequip"));
		bWasDrawn = Pc->bDrawn;   // the graph's own way in (MT_LeftHandOverride -> WeapEquip..., then the clip's WeapEquip_Out: seen)
	}
	if (St == 1 && Cm->Velocity.Size2D() > GameXform::CM) { Av[2] = FMath::Max(0.f, Av[2] - SprintDrain * Dt); SinceUse[2] = 0; }   // sprinting: fSprintStaminaDrainMult a second (unchecked: weight terms left out)
	const bool bInCombat = Posers.ContainsByPredicate([](const TSharedPtr<FPoser>& P) { return P->Mind && P->Mind->bHostile && !P->bDead; });   // someone fights the player (ponytail: the exe's combat state, e.g. detection, not read)
	for (int32 i = 0; i < 3; ++i) if ((SinceUse[i] += Dt) > RegenDelay[i]) Av[i] = FMath::Min(AvMax[i], Av[i] + AvMax[i] * Regen[i] / 100.f * (bInCombat ? CombatRegen[i] : 1.f) * Dt);   // regen: race % of most a second, x fCombat...RegenRateMult in a fight (game, stamina: 1.86 / s in a fight)
	TickCasting(Pc, Dt); TickShout(Pc); TickTimedFx(Dt);                                             // spells in either hand, the shout key (below: OpenSky spellcasting.md, shouts.md)
	FrameSplit::Lap(TEXT("player magic"));
	const double NowS = FPlatformTime::Seconds();
	auto Fired = [&G, &R](const TCHAR* N) { return R.Fired.ContainsByPredicate([&G, N](int32 e) { return G.EventNames.IsValidIndex(e) && G.EventNames[e] == N; }); };
	if (PlayerMount && Knob(TEXT("DK_MOUNTED_RULES"), 1) != 0)                     // mounted combat (OpenSky riding.md, UESP Horse-Mounted Combat): melee, bow, crossbow stay; no sneak, no block, no fists, no staff (WEAP anim type 0 hand / 8 staff, as the sheath table)
	{
		Pc->bSneak = Pc->bBlock = false;
		if (!Hands[1].Id && (Weapon.AnimType == 0 || Weapon.AnimType == 8)) Pc->bAttack = false;
	}
	auto SwingTarget = [&](float Reach, float& BestD) -> FPoser*                   // ponytail: the nearest living actor within reach in a 60-degree cone; OpenSky's swept capsule (0.25 x height, 0.75 x radius) not built
	{
		const FVector From = Pc->GetActorLocation(), Ahead = FRotator(0, Pc->GetActorRotation().Yaw, 0).Vector();
		FPoser* Best = nullptr; BestD = Reach;
		for (const TSharedPtr<FPoser>& P : Posers)
		{
			if (P->bPlayer || P->bDead || !P->Lead || !P->Lead->IsVisible()) continue;
			const FVector To = P->Lead->GetComponentLocation() + FVector(0, 0, 90) - From; const float D = To.Size2D();
			if (D < BestD && FVector::DotProduct(To.GetSafeNormal2D(), Ahead) > 0.866f) { BestD = D; Best = P.Get(); }
		}
		return Best;
	};
	auto SwingDmg = [&](bool bPower)                                               // 1 (fDamagePCSkillMin: not in the files) .. fDamagePCSkillMax (1.5) by skill; game (devbench 2026-11-01): Iron Sword 7 -> 7.7 at OneHanded 20
	{
		const float SkillMult = Weapon.Skill >= 6 && Weapon.Skill < 24 ? 1.f + (SkillDamageMax - 1.f) * SkillLv[Weapon.Skill - 6] / 100.f : 1.f;
		return Weapon.Damage * SkillMult * (bPower ? 1.f + PowerBonus : 1.f);   // x (1 + fPowerAttackDefaultBonus) for a power attack (game: 15.4 = 2 x 7.7)
	};
	auto Strike = [&](bool bPower)                                                 // a resolved press: bash, kill move, power attack or swing (OpenSky melee-damage.md "Power attacks and bashes")
	{
		bComboQueued = false;
		if (Quests && !(Quests->Controls & 2)) return;                              // DisablePlayerControls fighting bit (2): no swing
		bBashSwing = Pc->bBlock && !Hands[0].Id;                                     // the guard up: a bash; held with the Power Bash perk: a power bash (OpenSky melee-damage.md; perk editor id PowerBash: unproven)
		bPowerSwing = (!bBashSwing || (Quests && PapNatives::PerkRank(*Quests, PlayerRef, FindEdid(Game, TEXT("PERK"), TEXT("PowerBash"))) > 0)) && bPower && Av[2] >= 1 && NowS >= PowerReadyAt;   // below one point of stamina a held press plays the plain swing; so does one inside fPowerAttackCoolDownTime (OpenSky melee-damage.md; 0 on the install)
		if (bPowerSwing) PowerReadyAt = NowS + Gf(TEXT("fPowerAttackCoolDownTime"), 0);
		float D = 0;
		if (!bBashSwing) if (FPoser* T = SwingTarget(CombatDistance * (Weapon.Reach > 0 ? Weapon.Reach : 1.f) * PlayerDraw.T.GetScale3D().X * GameXform::CM, D); T && StartKillMove(Pc, *T, SwingDmg(bPowerSwing)))
		{ AttackPhase = 1; SwingAt = NowS; return; }                                 // the pair plays instead of the swing (OpenSky paired-animations.md "Kill moves")
		if (bBashSwing)
		{
			Send(bPowerSwing && G.EventNames.Contains(TEXT("bashPowerStart")) ? TEXT("bashPowerStart") : TEXT("bashStart")); Av[2] = FMath::Max(0.f, Av[2] - (bPowerSwing ? Gf(TEXT("fStaminaPowerBashBase"), 55) : Gf(TEXT("fStaminaBashBase"), 35))); SinceUse[2] = 0;
		}
		else if (bPowerSwing)                                                        // the event follows the movement keys; all five are 0_master.hkx's (OpenSky melee-damage.md); one the graph lacks: Forward
		{
			const TCHAR* Ev = Gs <= 1 ? TEXT("attackPowerStartInPlace") : Dir < 0.125f || Dir >= 0.875f ? TEXT("attackPowerStartForward") : Dir < 0.375f ? TEXT("attackPowerStartRight") : Dir < 0.625f ? TEXT("attackPowerStartBackward") : TEXT("attackPowerStartLeft");
			if (!G.EventNames.Contains(Ev)) Ev = TEXT("attackPowerStartForward");
			Send(Ev);
			const float Cost = (AttackStaminaBase + Weapon.Weight * AttackStaminaMult) * PowerStaminaMult;   // game (devbench 2026-11-01): iron dagger 44, sword 58, war axe 62 = (20 + weight) x 2
			Av[2] = FMath::Max(0.f, Av[2] - Cost); SinceUse[2] = 0;
			UE_LOG(LogDovahWorld, Display, TEXT("player power attack %s: stamina -%.1f -> %.1f"), Ev, Cost, Av[2]);
		}
		else { Send(TEXT("attackStart")); CommentOnPlayer(TEXT("SWMW")); }
		AttackPhase = 1; SwingAt = NowS;
	};
	if (Hands[1].Id) {}                                                             // a spell takes the attack button
	else if (Weapon.AnimType == 7)                                                 // a bow (OpenSky archery.md): press draws (bowAttackStart), release looses (attackRelease); the arrow leaves on the graph's arrowRelease (below)
	{
		if (Pc->bAttack != bWasAttack)
		{
			const uint32 Ab = FindEdid(Game, TEXT("AMMO"), *AmmoName);
			const bool bCounted = Ab && (Inventory.Contains(Ab) || (Quests && Quests->ItemsOf(PlayerRef).Contains(Ab)));   // ponytail: the knob's arrows (DK_AMMO) are endless until the player carries some
			if (Pc->bAttack && Pc->bDrawn) { if (bCounted && HasItem(Ab) <= 0) Notice(GsText(TEXT("sNoArrows"), TEXT("Out of arrows."))); else { Send(TEXT("bowAttackStart")); BowPressAt = FPlatformTime::Seconds(); } }   // an empty quiver: no draw
			else if (!Pc->bAttack && Pc->bDrawn && BowPressAt > 0)
			{
				Send(TEXT("BowRelease")); Send(TEXT("attackRelease"));
				const float Spd = FMath::Max(0.01f, Weapon.Speed), t = float(FPlatformTime::Seconds() - BowPressAt) * 60;   // the draw curve (UESP Skyrim:Archery "Draw Time and Damage Dealt"): t in 1/60 s frames, WEAP DNAM speed
				ShotDraw = t < 50 + 12 / Spd ? 0.35f : t > 50 + 52 / Spd ? 1.f : 1.25f * (28 + Spd * (t - 50)) / 100;   // the middle branch is UESP's approximation
				ShotDueAt = FPlatformTime::Seconds(); BowPressAt = 0;
			}
			bWasAttack = Pc->bAttack;
		}
		// Bow zoom (OpenSky archery.md; UESP Eagle Eye / Steady Hand): block held while a shot is drawn, Mod Bow Zoom (20) under 1 and
		// stamina left: the view's half-angle tangent x that share, stamina drained by Mod Power Attack Stamina (27) a second, the world
		// at the Bow Speed Bonus actor value (Steady Hand), stamina regen paused until fBowZoomStaminaRegenDelay (3) after. Ends when one
		// stops or on bowZoomStop (then waits for block to come up). Knob DK_BOW_ZOOM=0: off. ponytail: Slow Time shout not checked.
		static bool bZoom = false, bZoomWait = false; const float BaseFov = ConfiguredFov;
		if (!Pc->bBlock) bZoomWait = false;
		const uint32 Sub[3] = {PlayerRef, WeaponBase, 0};   // tab subjects: player, weapon (unproven)
		const float Share = Quests && Knob(TEXT("DK_BOW_ZOOM"), 1) != 0 ? PapNatives::PerkValue(*Quests, PlayerRef, 20, 1.f, Sub) : 1.f;
		if (Fired(TEXT("bowZoomStop"))) bZoomWait = true;
		const bool bWant = Pc->bBlock && !bZoomWait && Pc->bDrawn && BowPressAt > 0 && Share > 0 && Share < 1 && Av[2] > 0 && !PlayerMount;
		if (bWant != bZoom)
		{
			bZoom = bWant; float Speed = 1;
			if (bZoom && Quests) { FPapVal Ret; float Wait = 0; if (PapNatives::Run(*Quests, TEXT("actor.getactorvalue"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FString(TEXT("BowSpeedBonus")))}, Ret, Wait)) Speed = FMath::Clamp(Ret.F > 0 ? Ret.F : 1.f, 0.05f, 1.f); }
			if (!KillCamTarget) UGameplayStatics::SetGlobalTimeDilation(this, bZoom ? Speed : 1.f);
			if (!bZoom) SinceUse[2] = FMath::Min(SinceUse[2], RegenDelay[2] - Gf(TEXT("fBowZoomStaminaRegenDelay"), 3));
			UE_LOG(LogDovahWorld, Display, TEXT("player bow zoom %s (view share %.2f, time x%.2f)"), bZoom ? TEXT("on") : TEXT("off"), Share, Speed);
		}
		Pc->Eye->SetFieldOfView(bZoom ? FMath::RadiansToDegrees(2 * FMath::Atan(Share * FMath::Tan(FMath::DegreesToRadians(BaseFov / 2)))) : BaseFov);
		if (bZoom) { const float Drain = PapNatives::PerkValue(*Quests, PlayerRef, 27, 0.f, Sub); Av[2] = FMath::Max(0.f, Av[2] - Drain * Dt); SinceUse[2] = 0; }
	}
	else                                                                            // melee (OpenSky melee-combat.md, melee-damage.md): the graph's events move the swing phase
	{
		if (Fired(TEXT("attackStop")) || Fired(TEXT("bashStop")) || !Pc->bDrawn || (AttackPhase && NowS - SwingAt > 3)) { AttackPhase = 0; bComboWindow = bComboQueued = false; }   // the swing's end; 3 s: ours, for a clip with no attackStop
		if (Fired(TEXT("AttackWinStart"))) bComboWindow = true;                    // the combo window (the graph's own marks; it chains the next swing on an attackStart inside it)
		if (Fired(TEXT("AttackWinEnd"))) bComboWindow = false;
		if (bComboQueued && bComboWindow) Strike(bQueuedPower);                       // a strike pressed earlier in the swing goes when the window opens
		auto Resolve = [&](bool bPower) { if (AttackPhase && !bComboWindow && Knob(TEXT("DK_COMBO"), 1) != 0) { bComboQueued = true; bQueuedPower = bPower; } else Strike(bPower); };   // knob DK_COMBO=0: a press mid-swing goes at once (the old way)
		if (Pc->bAttack != bWasAttack)
		{
			if (Pc->bAttack && Pc->bDrawn) { AttackHeld = 0; bPressWait = !(Pc->bBlock && !Hands[0].Id); if (!bPressWait) Resolve(false); }   // a press waits (tap or hold); with the guard up it is a bash at once
			else if (!Pc->bAttack) { if (bPressWait) Resolve(false); else if (bPowerSwing) Send(TEXT("attackRelease")); bPressWait = false; }
			bWasAttack = Pc->bAttack;
		}
		if (bPressWait && Pc->bAttack && (AttackHeld += Dt) >= PowerDelay) { bPressWait = false; Resolve(true); }   // held fInitialPowerAttackDelay: a power attack
	}
	if (!Hands[0].Id && Pc->bBlock != bWasBlock) { if (Pc->bDrawn || !Pc->bBlock) Send(Pc->bBlock ? TEXT("blockStart") : TEXT("blockStop")); bWasBlock = Pc->bBlock; }
	TSet<FString> StepsNow;
	TMap<int32, float> NoteNow;                                                     // the animations' own notes (annotation tracks) passed since last tick: weaponDraw / weaponSheathe move the weapon
	for (const FHkBehavior::FClip& Pc2 : PlayerBody->Playing)
	{
		NoteNow.Add(Pc2.Node, Pc2.Time);
		const FHavok::FAnim* A = ClipFor(Pc2.Path); const float* Was = NoteTime.Find(Pc2.Node);
		if (!A || !Was) continue;
		for (const TPair<float, FString>& Nt : A->Notes)
		{
			if (!(Pc2.Time >= *Was ? Nt.Key > *Was && Nt.Key <= Pc2.Time : Nt.Key > *Was || Nt.Key <= Pc2.Time)) continue;
			if (Pc2.Weight > 0.5f && PlayerFootsteps && (Nt.Value.StartsWith(TEXT("Foot")) || Nt.Value.StartsWith(TEXT("Jump"))) && !StepsNow.Contains(Nt.Value) && (StepsNow.Add(Nt.Value), true))   // footsteps: the note is the FSTP tag; group by state (from the FSTP editor ids: 0 sneak, 1 sprint, 2 run, 3 walk); once a tick (the graph plays the same clip on several layers)
			{
				FString Said; const int32 Grp = St == 2 ? 0 : St == 1 ? 1 : bRun ? 2 : 3;
				Footstep(PlayerFootsteps, Grp, Nt.Value, Feet, &Said);
				static int32 Logged = 0; if (Logged++ < 12) UE_LOG(LogDovahWorld, Display, TEXT("player footstep %s: %s"), *Nt.Value, *Said);
			}
			else if (Pc2.Weight > 0.5f && (Nt.Value.StartsWith(TEXT("SoundPlay.")) || Nt.Value.StartsWith(TEXT("SoundPlayAt.")) || Nt.Value.StartsWith(TEXT("SoundStop.")) || Nt.Value.StartsWith(TEXT("SoundRelease."))) && !StepsNow.Contains(Nt.Value) && (StepsNow.Add(Nt.Value), true))
			{
				// The animation's own sound (OpenSky animation-events.md): SoundPlay.<SNDR> at the feet, SoundPlayAt.<SNDR>.<bone> at that bone (no such
				// bone: at the feet), SoundStop / SoundRelease.<SNDR> end the player's loop of that sound (one-shots are not tracked). Knob DK_SOUND_NOTES=0:
				// only SoundPlay, as before. ponytail: SoundRelease stops at once (no "finish the current pass"); loops kept for the player only (file static).
				static TMap<uint32, TWeakObjectPtr<UAudioComponent>> PlayerLoops;
				FString Key, Rest; Nt.Value.Split(TEXT("."), &Key, &Rest);
				FString Name = Rest, Bone; if (Key != TEXT("SoundPlay") && Rest.Contains(TEXT("."))) Rest.Split(TEXT("."), &Name, &Bone);
				const uint32* Sd = SoundByName.Find(Name.ToLower()); bool bLoop = false;
				const bool bNotes = Knob(TEXT("DK_SOUND_NOTES"), 1) != 0;
				if (Sd && (Key == TEXT("SoundStop") || Key == TEXT("SoundRelease")) && bNotes) { if (UAudioComponent* Old = PlayerLoops.FindRef(*Sd).Get()) Old->Stop(); PlayerLoops.Remove(*Sd); }
				else if (Sd && (Key == TEXT("SoundPlay") || bNotes))
					if (UAudioComponent* Ac = MakeSound(*Sd, Pc->GetActorLocation(), bLoop))
					{
						const FName Bn(*Bone); const bool bBone = !Bone.IsEmpty() && PlayerBody->Lead && PlayerBody->Lead->GetBoneIndex(Bn) != INDEX_NONE;
						Ac->bAutoDestroy = true; Ac->SetWorldLocation(bBone ? PlayerBody->Lead->GetBoneLocation(Bn) : Pc->GetActorLocation()); Ac->RegisterComponent();
						if (bBone) Ac->AttachToComponent(PlayerBody->Lead, FAttachmentTransformRules::KeepWorldTransform, Bn);
						Ac->Play();
						if (bLoop && bNotes) { if (UAudioComponent* Old = PlayerLoops.FindRef(*Sd).Get()) Old->Stop(); PlayerLoops.Add(*Sd, Ac); }   // one loop of a sound per source
					}
				static int32 Logged = 0; if (Logged++ < 12) UE_LOG(LogDovahWorld, Display, TEXT("player sound note %s -> %s"), *Nt.Value, Sd ? *Game.Records.FindRef(*Sd).Edid : TEXT("(no sound record of that name)"));
			}
			else if (Nt.Value.StartsWith(TEXT("CameraShake.")) && Knob(TEXT("DK_SHAKE_NOTES"), 1) != 0 && !StepsNow.Contains(Nt.Value) && (StepsNow.Add(Nt.Value), true))
				ShakeCamera(PlayerRef, FCString::Atof(*Nt.Value.Mid(12)), 1);   // CameraShake.<strength>: 1 s (OpenSky's CameraShake default; no setting names the length)
			else if (bTestLog && !Nt.Value.StartsWith(TEXT("SoundPlay")) && !Nt.Value.StartsWith(TEXT("Foot"))) UE_LOG(LogDovahWorld, Display, TEXT("player clip note %s (%s at %.2f s)"), *Nt.Value, *FPaths::GetBaseFilename(Pc2.Path), Nt.Key);
			if (WeaponPart && (Nt.Value.Equals(TEXT("weaponDraw"), ESearchCase::IgnoreCase) || Nt.Value.Equals(TEXT("weaponSheathe"), ESearchCase::IgnoreCase)) && !StepsNow.Contains(Nt.Value) && (StepsNow.Add(Nt.Value), true))
			{
				static const TCHAR* Sheath[] = {TEXT("WEAPON"), TEXT("WeaponSword"), TEXT("WeaponDagger"), TEXT("WeaponAxe"), TEXT("WeaponMace"), TEXT("WeaponBack"), TEXT("WeaponBack"), TEXT("WeaponBow"), TEXT("WeaponStaff"), TEXT("WeaponBow")};
				bInHand = Nt.Value.Equals(TEXT("weaponDraw"), ESearchCase::IgnoreCase);
				bool bLoop = false;                                                     // the weapon's own draw / sheathe sound (WEAP NAM9 / NAM8)
				if (const uint32 Sd = bInHand ? Weapon.EquipSound : Weapon.UnequipSound) if (UAudioComponent* Ac = MakeSound(Sd, Pc->GetActorLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(Pc->GetActorLocation()); Ac->RegisterComponent(); Ac->Play(); }
				UE_LOG(LogDovahWorld, Display, TEXT("player weapon %s: sound %s"), bInHand ? TEXT("drawn") : TEXT("sheathed"), *Game.Records.FindRef(bInHand ? Weapon.EquipSound : Weapon.UnequipSound).Edid);
				const FName Back = !PrnOf.FindRef(WeaponModel).IsEmpty() ? FName(*PrnOf.FindRef(WeaponModel)) : FName(Sheath[FMath::Min<int32>(Weapon.AnimType, 9)]);
				WeaponPart->AttachToComponent(PlayerBody->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, bInHand ? FName(TEXT("WEAPON")) : Back);
				if (FirstWeapon && FirstBody && FirstBody->Lead) FirstWeapon->AttachToComponent(FirstBody->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, bInHand ? FName(TEXT("WEAPON")) : Back);
			}
		}
	}
	NoteTime = MoveTemp(NoteNow);
	if (Quests && PlayerBody->Beh) { TArray<FString> Ev; PlayerBody->Beh->TickEvents(PlayerBody->Run, Ev); Quests->AnimEvents(PlayerRef, Ev); }   // OnAnimationEvent: the player's clip notes + graph events, each name once a tick (PexFile AnimEvents)
	if (ShotDueAt > 0 && (R.Fired.ContainsByPredicate([&G](int32 e) { return G.EventNames.IsValidIndex(e) && G.EventNames[e] == TEXT("arrowRelease"); }) || FPlatformTime::Seconds() - ShotDueAt > 0.5))   // the graph's spawn frame (ponytail: 0.5 s after the release if it never fires: ours)
	{
		ShotDueAt = 0;
		FVector Aim = Pc->GetControlRotation().Vector();
		const float Tilt = FMath::DegreesToRadians(Pc->bThird ? Gf(TEXT("f3PArrowTiltUpAngle"), 2.5f) : Gf(TEXT("f1PArrowTiltUpAngle"), 2.f));   // UESP "Range and Trajectory" defaults (no GMST in Skyrim.esm: OpenSky projectiles.md)
		if (const FVector Up = (FVector::UpVector - Aim * Aim.Z).GetSafeNormal(); !Up.IsNearlyZero()) Aim = Aim * FMath::Cos(Tilt) + Up * FMath::Sin(Tilt);   // the aim ray turned up about its own level axis (straight up: left alone)
		FProjectile Pj = ArrowProj; Pj.Speed *= ShotDraw;                          // a quick shot flies slower as well as hitting softer
		Shoot(Pc->Arm->GetComponentLocation() + Aim * 40.f, Aim, Pj, ArrowModel, (Weapon.Damage + Ammo.Damage) * ShotDraw, false);   // from the eye (ponytail: the game's arrow node); bow + arrow damage (UESP)
		CommentOnPlayer(TEXT("FIWE"));
		if (const uint32 Ab = FindEdid(Game, TEXT("AMMO"), *AmmoName); Ab && (Inventory.Contains(Ab) || (Quests && Quests->ItemsOf(PlayerRef).Contains(Ab)))) LoseItem(Ab, 1);
	}
	if (bInHand && Weapon.AnimType != 7 && R.Fired.ContainsByPredicate([&G](int32 e) { return G.EventNames.IsValidIndex(e) && G.EventNames[e] == TEXT("HitFrame"); }))   // the swing's own hit moment (clip trigger); a bow's HitFrame: ponytail, bow bash not done
	{
		const float SwingReach = (bBashSwing ? Gf(TEXT("fCombatBashReach"), 141) : CombatDistance * (Weapon.Reach > 0 ? Weapon.Reach : 1.f)) * PlayerDraw.T.GetScale3D().X * GameXform::CM;   // a bash reaches fCombatBashReach whatever the weapon (OpenSky melee-damage.md)
		AttackPhase = 3; float BestD = 0; FPoser* Best = SwingTarget(SwingReach, BestD);   // contact, then recovery (only this frame can hit)
		{ TArray<FString> Cl; for (const FHkBehavior::FClip& C2 : PlayerBody->Playing) if (C2.Weight > 0.05f) { const FHavok::FAnim* A = ClipFor(C2.Path); FString Nn; if (A) for (const TPair<float, FString>& Nt : A->Notes) if (!Nt.Value.StartsWith(TEXT("Foot")) && !Nt.Value.StartsWith(TEXT("Sound"))) Nn += FString::Printf(TEXT(" %s@%.2f"), *Nt.Value, Nt.Key); Cl.Add(FString::Printf(TEXT("%s %.2f/%.2f w%.2f%s"), *FPaths::GetBaseFilename(C2.Path), C2.Time, A ? A->Duration : 0.f, C2.Weight, *Nn)); }
		  UE_LOG(LogDovahWorld, Display, TEXT("player HitFrame: clips %s"), *FString::Join(Cl, TEXT(" | "))); }   // check: where in the swing the hit is
		float Dmg = SwingDmg(bPowerSwing);
		if (bBashSwing) Dmg = Weapon.Damage * 0.5f * (Gf(TEXT("fWeaponBashPCMin"), 0.1f) + SkillLv[3] / 100.f * (Gf(TEXT("fWeaponBashPCMax"), 0.5f) - Gf(TEXT("fWeaponBashPCMin"), 0.1f))) * (bPowerSwing ? 3.f : 1.f);   // weapon bash (UESP Skyrim:Block via OpenSky melee-damage.md; defaults OpenSky's, Skyrim.esm lacks the PC pair); shield bash: no shield yet
		if (Best)
		{
			Dmg = HitActor(*Best, Dmg, TEXT("player"));
			// Reflect Damage (AV 163 ReflectDamage, by name): that percent chance sends the same hit (after armour / block) back to the player;
			// the defender still takes it all (OpenSky melee-damage.md). Melee only. DK_REFLECT=0: off.
			if (FPapVal Rv; Quests && Best->Ref && Dmg > 0 && Knob(TEXT("DK_REFLECT"), 1) != 0) { float RvWait = 0; if (Quests->Native(TEXT("actor.getactorvalue"), FPapObj{Best->Ref, -1}, {FPapVal::Of(FString(TEXT("ReflectDamage")))}, Rv, RvWait) && FMath::FRandRange(0.f, 100.f) < Rv.AsFloat()) { Av[0] = FMath::Max(0.f, Av[0] - Dmg); UE_LOG(LogDovahWorld, Display, TEXT("reflect: %.1f back to the player"), Dmg); } }
			UE_LOG(LogDovahWorld, Display, TEXT("player hit %s at %.0f game units (reach %.0f): %.1f damage%s, health now %.1f%s"), Best->Mind ? *Best->Mind->Name : TEXT("an actor"), BestD / GameXform::CM, SwingReach / GameXform::CM, Dmg, bBashSwing ? TEXT(" (bash)") : bPowerSwing ? TEXT(" (power)") : TEXT(""), Best->Health, Best->Health <= 0 ? TEXT(": dead") : TEXT(""));
			if (bBashSwing) UseSkill(9, Gf(TEXT("fWeaponBashSkillUseBase"), 1));     // Block XP for a weapon bash (OpenSky skill-advancement.md: CK wiki / UESP value, unproven; not in Skyrim.esm)
			uint32 ImpSet = Weapon.ImpactSet;                                         // a bash: the WEAP BIDS block bash impact set instead (OpenSky melee-combat.md; BIDS: unproven), when it has one
			if (const FRecordInfo* Wb = bBashSwing ? Game.Records.Find(WeaponBase) : nullptr) GameFiles::ForSub(Wb->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("BIDS") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); if (V) ImpSet = Game.Global(Wb->Plugin, V); } });
			FActorRec Ip; if (const FRecordInfo* Ri = Game.Records.Find(ImpSet)) GameFiles::ActorRec(*Ri, Ip);   // impact sound: WEAP INAM -> IPDS -> its default entry (the most frequent IPCT: actors have no material here) -> SNDR (OpenSky melee-combat.md)
			TMap<uint32, int32> Uses; uint32 Ic = 0; for (const TPair<uint32, uint32>& P : Ip.Impacts) if (++Uses.FindOrAdd(P.Value) > Uses.FindRef(Ic)) Ic = P.Value;
			FActorRec Ir; if (const FRecordInfo* Ri = Game.Records.Find(Ic)) GameFiles::ActorRec(*Ri, Ir);
			bool bLoop = false; const FVector At = Best->Lead->GetComponentLocation() + FVector(0, 0, 90);
			if (Ir.Sound1) if (UAudioComponent* Ac = MakeSound(Ir.Sound1, At, bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(At); Ac->RegisterComponent(); Ac->Play(); }   // a missing link: a silent hit
			if (Best->Health <= 0) { Die(*Best); if (Best->bDead) Best->Mind.Reset(); }   // bleedout keeps the mind
			// Set Sweep Attack (50, unproven; Two-Handed Sweep): the swing also strikes every other living actor in the same reach / cone,
			// nearest first (OpenSky melee-combat.md). Same damage, no impact sound of its own. DK_SWEEP=0: the nearest only (old).
			if (const uint32 Sw[2] = {PlayerRef, Best->Ref}; !bBashSwing && Quests && Knob(TEXT("DK_SWEEP"), 1) != 0 && PapNatives::PerkValue(*Quests, PlayerRef, 50, 0.f, Sw) > 0)
			{
				const FVector From = Pc->GetActorLocation(), Ahead = FRotator(0, Pc->GetActorRotation().Yaw, 0).Vector();
				TArray<TPair<float, FPoser*>> More;
				for (const TSharedPtr<FPoser>& P : Posers)
				{
					if (P.Get() == Best || P->bPlayer || P->bDead || !P->Lead || !P->Lead->IsVisible()) continue;
					const FVector To = P->Lead->GetComponentLocation() + FVector(0, 0, 90) - From;
					if (To.Size2D() < SwingReach && FVector::DotProduct(To.GetSafeNormal2D(), Ahead) > 0.866f) More.Add({float(To.Size2D()), P.Get()});
				}
				More.Sort([](const TPair<float, FPoser*>& A, const TPair<float, FPoser*>& B) { return A.Key < B.Key; });
				for (const TPair<float, FPoser*>& M : More) { HitActor(*M.Value, SwingDmg(bPowerSwing), TEXT("player")); if (M.Value->Health <= 0) { Die(*M.Value); if (M.Value->bDead) M.Value->Mind.Reset(); } }
				UE_LOG(LogDovahWorld, Display, TEXT("player sweep: %d more actors struck"), More.Num());
			}
		}
		else
		{
			bool bLoop = false;                                                       // a miss: the weapon's attack fail sound (WEAP TNAM)
			if (Weapon.MissSound) if (UAudioComponent* Ac = MakeSound(Weapon.MissSound, Pc->GetActorLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(Pc->GetActorLocation()); Ac->RegisterComponent(); Ac->Play(); }
			UE_LOG(LogDovahWorld, Display, TEXT("player swing: nobody within %.0f game units in front; sound %s"), SwingReach / GameXform::CM, *Game.Records.FindRef(Weapon.MissSound).Edid);
		}
	}
	for (int32 e : R.Fired)                                                         // check: the clips' own fight and equip events, in order
		if (G.EventNames.IsValidIndex(e) && !G.EventNames[e].StartsWith(TEXT("Foot")) && !G.EventNames[e].StartsWith(TEXT("SoundPlay")))
			if (bTestLog) UE_LOG(LogDovahWorld, Display, TEXT("player clip event %s at %.2f s"), *G.EventNames[e], GetWorld()->GetTimeSeconds());
	const bool bAir = Cm->IsFalling(), bMoving = Gs > 1 && !bAir;
	if (St != PlayerState)
	{
		if (PlayerState == 1) Send(TEXT("SprintStop")); if (PlayerState == 2) Send(TEXT("SneakStop")); if (PlayerState == 3) Send(TEXT("SwimStop"));
		if (St == 1) Send(TEXT("SprintStart")); if (St == 2) Send(TEXT("SneakStart")); if (St == 3) { Send(TEXT("SwimStart")); if (bPlayerMoving) Send(TEXT("moveStart")); }   // swimming in while moving: its moving too (unchecked)
		PlayerState = St;
	}
	if (bMoving != bPlayerMoving && !bAir)
	{
		Send(bMoving ? TEXT("moveStart") : TEXT("moveStop")); bPlayerMoving = bMoving;
		if (bMoving && St == 1) Send(TEXT("SprintStart")); if (bMoving && St == 2) Send(TEXT("SneakStart"));   // walking starts fresh (restart rule): its movement type again (unchecked: when the exe resends it)
	}
	if (Pc->Jumps != PlayerJumps && bAir) { PlayerJumps = Pc->Jumps; Send(Cm->Velocity.Size2D() > GameXform::CM ? TEXT("JumpDirectionalStart") : TEXT("JumpStandingStart")); }
	else if (bAir && !bPlayerAir) Send(TEXT("JumpFall"));
	if (bAir) JumpTop = FMath::Max(JumpTop, float(Pc->GetActorLocation().Z));
	if (!bAir && bPlayerAir)
	{
		Send(TEXT("JumpLand"));
		if (JumpTop > JumpFrom) UE_LOG(LogDovahWorld, Display, TEXT("player jump/fall: rose %.1f game units (fJumpHeightMin %.1f), JumpZVelocity %.0f cm/s"), (JumpTop - JumpFrom) / GameXform::CM, JumpHeight, Cm->JumpZVelocity);
	}
	bPlayerAir = bAir;
	if (!bAir) JumpFrom = JumpTop = Pc->GetActorLocation().Z;                       // the ground height a jump starts from
	if (FirstBody && FirstBody->Beh)                                              // the first-person graph gets the same variables and events (its own copy of the names; ones it lacks do nothing)
	{
		const FHkBehavior& G1 = *FirstBody->Beh; FHkBehavior::FRun& R1 = FirstBody->Run;
		for (const TCHAR* V : {TEXT("Speed"), TEXT("SpeedSampled"), TEXT("Direction"), TEXT("iState"), TEXT("IsSprinting"), TEXT("iRightHandType"), TEXT("iLeftHandType"), TEXT("weaponSpeedMult"), TEXT("bInSwimState"), TEXT("SwimDirection"),
			TEXT("IsInCastState"), TEXT("bWantCastVoice"), TEXT("bWantCastLeft"), TEXT("bWantCastRight"), TEXT("IsCastingLeft"), TEXT("IsCastingRight")})   // every variable this file writes goes to both graphs (OpenSky first-person.md); the graph's own stay its own
		{ const int32 I = G.VarNames.IndexOfByKey(V); if (R.Vars.IsValidIndex(I)) G1.SetVar(R1, V, R.Vars[I]); }
		for (const TCHAR* V : {TEXT("IsFirstPerson"), TEXT("i1stPerson"), TEXT("fIsFirstPerson")}) G1.SetVar(R1, V, 1.f);
		for (int32 i = FirstEvents.Num() - 1; i >= 0; --i)
		{
			TPair<FString, float>& E = FirstEvents[i];
			if (G1.Event(R1, E.Key) > 0 || (E.Value += Dt) > 1.f) FirstEvents.RemoveAt(i);
		}
	}
	for (int32 e : R.Fired)                                                       // graph sound events (clip triggers "SoundPlay.<name>"): the sound record of that editor ID
		if (G.EventNames.IsValidIndex(e) && G.EventNames[e].StartsWith(TEXT("SoundPlay.")))
		{
			const uint32* Sd = SoundByName.Find(G.EventNames[e].Mid(10).ToLower()); bool bLoop = false;
			if (Sd) if (UAudioComponent* Ac = MakeSound(*Sd, Pc->GetActorLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(Pc->GetActorLocation()); Ac->RegisterComponent(); Ac->Play(); }
			UE_LOG(LogDovahWorld, Display, TEXT("player sound event %s -> %s"), *G.EventNames[e], Sd ? *Game.Records.FindRef(*Sd).Edid : TEXT("(no sound record of that name)"));
		}
	for (int32 e : R.Fired) if (G.EventNames.IsValidIndex(e)) PlayerFired.Add(G.EventNames[e]);
	for (int32 i = PlayerEvents.Num() - 1; i >= 0; --i)                           // sent each tick until a transition takes it (as for NPCs), 1 s at most
	{
		TPair<FString, float>& E = PlayerEvents[i];
		const int32 Took = G.Event(R, E.Key);
		if (Took > 0 || (E.Value += Dt) > 1.f)
		{
			if (bTestLog) UE_LOG(LogDovahWorld, Display, TEXT("player graph: %s %s after %.2f s"), *E.Key, Took > 0 ? *FString::Printf(TEXT("took %d transitions"), Took) : TEXT("taken by none"), E.Value);
			static TSet<FString> Told;                                              // check: why nobody took it, once per event
			if (Took == 0 && !Told.Contains(E.Key)) { Told.Add(E.Key); const FString Tr = G.Trace(R, E.Key); TArray<FString> Bits; Tr.ParseIntoArray(Bits, TEXT("; ")); UE_LOG(LogDovahWorld, Display, TEXT("player graph why not %s: %s"), *E.Key, *FString::Join(Bits.FilterByPredicate([](const FString& X) { return X.Contains(TEXT("path:")) || X.StartsWith(TEXT("*")) || X.Contains(TEXT(": *")); }), TEXT("; ")).Left(4000)); }
			PlayerEvents.RemoveAt(i);
		}
	}
	if (bMoving && (PlayerLog += Dt) > 2.f)
	{
		PlayerLog = 0;
		TArray<FHkBehavior::FClip> Pl = PlayerBody->Playing; Pl.Sort([](const FHkBehavior::FClip& A, const FHkBehavior::FClip& B) { return A.Weight > B.Weight; });
		TArray<FString> Top; for (int32 i = 0; i < Pl.Num() && i < 3; ++i) Top.Add(FString::Printf(TEXT("%s %.2f"), *FPaths::GetBaseFilename(Pl[i].Path), Pl[i].Weight));
		UE_LOG(LogDovahWorld, Display, TEXT("player stamina %.1f"), Av[2]);
		UE_LOG(LogDovahWorld, Display, TEXT("player: %s (iState %.0f) %s, keys %.0f %.0f -> wanted %.1f game units/s, moving %.1f, direction %.2f; clips %s; clip events %s"), *MoveName[St], R.Vars.IsValidIndex(G.VarNames.IndexOfByKey(TEXT("iState"))) ? R.Vars[G.VarNames.IndexOfByKey(TEXT("iState"))] : -1.f, bRun ? TEXT("run") : TEXT("walk"),
			Pc->Wish.X, Pc->Wish.Y, Want, Gs, Dir, *FString::Join(Top, TEXT(", ")), *FString::Join(PlayerFired.Array(), TEXT(" ")));
		PlayerFired.Reset();
		static bool bTraced = false;                                                // check: a default-state clip from the sneak set, once: which machines hold it
		static bool bSprintTraced = false;
		if (!bSprintTraced && St == 1 && !Top.ContainsByPredicate([](const FString& X) { return X.Contains(TEXT("sprint")); })) { bSprintTraced = true; const FString Tr = G.Trace(R, TEXT("SprintStart")); UE_LOG(LogDovahWorld, Display, TEXT("player graph trace (sprinting without a sprint clip): %s"), *Tr.Left(Tr.Find(TEXT(" | ")))); }
		const bool bSneakClip = Top.ContainsByPredicate([](const FString& X) { return X.StartsWith(TEXT("sneak")); });
		if (!bTraced && ((St == 2 && !bSneakClip) || (St == 0 && bSneakClip))) { bTraced = true; UE_LOG(LogDovahWorld, Display, TEXT("player graph trace (%s): %s"), St == 2 ? TEXT("sneaking without a sneak clip") : TEXT("sneak clip in default"), *G.Trace(R, St == 2 ? TEXT("SneakStart") : TEXT("SneakStop"))); }
	}
}

// ---- The use key: target, locks, lockpicking, pickpocket, take, harvest, carry weight (OpenSky interaction.md, locks.md,
// pickpocket.md, inventory-equipment.md; UESP Skyrim:Lockpicking / Pickpocket / Carry Weight; CK wiki Settings) ----

// A string GMST (sXxx) in the load order's words once the string tables are read (quest start or the HUD), else the English stand-in.
const FString& ADovahWorld::GsText(const TCHAR* Name, const TCHAR* Default)
{
	if (SettingText.IsEmpty() && !Game.Strings.IsEmpty())
		for (const TPair<uint32, FRecordInfo>& It : Game.Records)
			if (It.Value.Sig == TEXT("GMST") && It.Value.Edid.StartsWith(TEXT("s"), ESearchCase::CaseSensitive))
				GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA")) SettingText.Add(It.Value.Edid.ToLower(), Game.Text(It.Value.Plugin, P, L)); });
	const FString Key = FString(Name).ToLower();
	if (const FString* T = SettingText.Find(Key); T && !T->IsEmpty() && !T->StartsWith(TEXT("<string"))) return *T;
	static TMap<FString, FString> Stand; return Stand.FindOrAdd(Key, FString(Default));   // ponytail: English stand-ins (ours where OpenSky gives no text)
}
float ADovahWorld::Gf(const TCHAR* Name, float Default) const { const float* V = Gmsts.Find(Name); return V ? *V : Default; }   // a plugin's GMST, else the default named where it is used
FString ADovahWorld::NameOf(uint32 Base)                                            // base FULL (an lstring), else its editor id
{
	const FRecordInfo* B = Game.Records.Find(Base); if (!B) return FString::Printf(TEXT("%08X"), Base);
	FString N; GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("FULL")) N = Game.Text(B->Plugin, P, L); });
	return N.IsEmpty() || N.StartsWith(TEXT("<string")) ? B->Edid : N;
}
void ADovahWorld::Notice(const FString& Text) { HudNotice = Text; HudNoticeAt = FPlatformTime::Seconds(); if (Quests) { FQuestRun::FHudMsg M; M.Text = Text; Quests->HudMsgs.Add(M); } UE_LOG(LogDovahWorld, Display, TEXT("hud notice: %s"), *Text); }   // shown as a HUD notification (DovahHud TickMessages)
void ADovahWorld::UiSound(const TCHAR* Edid)                                        // a sound by its SNDR editor id at the player
{
	const APawn* P = GetWorld()->GetFirstPlayerController() ? GetWorld()->GetFirstPlayerController()->GetPawn() : nullptr; bool bLoop = false;
	if (const uint32* Sd = SoundByName.Find(FString(Edid).ToLower()); Sd && P) if (UAudioComponent* Ac = MakeSound(*Sd, P->GetActorLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(P->GetActorLocation()); Ac->RegisterComponent(); Ac->Play(); }
}

// The player's items: the engine's list and the script side's (FQuestRun::ItemsOf), kept in step. A count stays at 0 (a known empty stack).
int32 ADovahWorld::HasItem(uint32 Base) { return FMath::Max(Inventory.FindRef(Base), Quests ? Quests->ItemsOf(PlayerRef).FindRef(Base) : 0); }
void ADovahWorld::GainItem(uint32 Base, int32 N, uint32 ItemRef, uint32 From)
{
	Inventory.FindOrAdd(Base) += N;
	if (!Quests) return;
	Quests->ItemsOf(PlayerRef).FindOrAdd(Base) += N;
	Quests->Event(FPapObj{PlayerRef, -1}, TEXT("OnItemAdded"), {FPapVal::Of(FPapObj{Base, -1}), FPapVal::Of(N), FPapVal::Of(FPapObj{ItemRef, -1}), FPapVal::Of(FPapObj{From, -1})});   // ObjectReference Script OnItemAdded
}
void ADovahWorld::LoseItem(uint32 Base, int32 N)
{
	if (int32* C = Inventory.Find(Base)) *C = FMath::Max(0, *C - N);
	if (Quests) if (int32* C = Quests->ItemsOf(PlayerRef).Find(Base)) { *C = FMath::Max(0, *C - N); Quests->Event(FPapObj{PlayerRef, -1}, TEXT("OnItemRemoved"), {FPapVal::Of(FPapObj{Base, -1}), FPapVal::Of(N), FPapVal(), FPapVal()}); }
}
float ADovahWorld::CarriedWeight()
{
	float W = 0;
	for (const TPair<uint32, int32>& Iv : Quests ? Quests->ItemsOf(PlayerRef) : Inventory) { FItem X; if (const FRecordInfo* Rb = Game.Records.Find(Iv.Key)) if (GameFiles::Item(*Rb, X)) W += X.Weight * Iv.Value;
		if (Quests && PlayerWornNow.Contains(Iv.Key)) { const uint32 Sub[2] = {PlayerRef, Iv.Key}; W += PapNatives::PerkValue(*Quests, PlayerRef, 32, X.Weight, Sub) - X.Weight; } }   // Mod Armor Weight (32) on a worn piece
	return W;
}

// Lock bands: XLOC level <= GMST iLockLevelMax<band> (1, 25, 50, 75, 100: OpenSky locks.md) -> 0 Novice .. 4 Master; above (255): 5, needs its key.
// A leveled lock (XLOC flag 4: unproven) rises one band every 10 player levels above 1, up to Master (OpenSky's own step: no source gives it).
int32 ADovahWorld::LockBand(const FRef& R)
{
	int32 Lv = R.LockLevel; bool bLeveled = (R.LockFlags & 4) != 0;
	if (Quests) if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{R.Form, -1})) if (const FPapVal* V = St->Find(TEXT("lock_level")); V && V->T != FPapVal::None) { Lv = V->AsInt(); bLeveled = false; }   // Papyrus SetLockLevel: stops the scaling
	static const float Max[5] = {1, 25, 50, 75, 100};
	int32 b = 5; for (int32 k = 0; k < 5; ++k) if (Lv <= Gf(*(FString(TEXT("iLockLevelMax")) + LockSuffix[k]), Max[k])) { b = k; break; }
	return b < 5 && bLeveled ? FMath::Min(4, b + (Level - 1) / 10) : b;
}
FString ADovahWorld::LockName(int32 Band) { static const TCHAR* En[6] = {TEXT("Novice"), TEXT("Apprentice"), TEXT("Adept"), TEXT("Expert"), TEXT("Master"), TEXT("Requires Key")}; return GsText(*(FString(TEXT("sLockLevelName")) + LockSuffix[Band]), En[Band]); }
bool ADovahWorld::IsLocked(uint32 Ref)
{
	const FRef* R = Game.Refs.Find(Ref); if (!R) return false;
	if (Quests) if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{Ref, -1})) if (const FPapVal* V = St->Find(TEXT("locked"))) return V->Truth();   // a script's Lock() (DovahNatives objectreference.lock) wins
	return R->bLocked && !Unlocked.Contains(Ref);
}
void ADovahWorld::Unlock(uint32 Ref)
{
	Unlocked.Add(Ref);
	if (Quests) { FPapVal Ret; float Wait = 0; Quests->Native(TEXT("objectreference.lock"), FPapObj{Ref, -1}, {FPapVal::Of(false), FPapVal::Of(false)}, Ret, Wait); }   // the script side's state + OnLockStateChanged
}

// The gate every use-key press on a door / container passes (OpenSky locks.md): unlocked -> on; its key carried -> it opens for good (sOpenWithKey)
// and the press goes on; a key-only lock -> sImpossibleLock; lockpicks carried -> the lockpicking session (its success runs the press again);
// else sOutOfLockpicks. ponytail: Filter Activation perks and sNoLockPickIfCrimeAlert (no crime system yet) are not read.
bool ADovahWorld::LockGate(uint32 Ref)
{
	if (!IsLocked(Ref)) return true;
	const FRef& R = Game.Refs[Ref];
	if (R.LockKey && HasItem(R.LockKey) > 0) { const FRecordInfo* Rb = Game.Records.Find(R.Base); Unlock(Ref); Notice(GsText(Rb && Rb->Sig == TEXT("CONT") ? TEXT("sOpenedContainer") : TEXT("sOpenWithKey"), TEXT("Opened with %s.")).Replace(TEXT("%s"), *NameOf(R.LockKey))); return true; }
	const int32 b = LockBand(R);
	if (b >= 5) { Notice(GsText(TEXT("sImpossibleLock"), TEXT("Only a key opens this."))); return false; }
	const bool bLockRules = Knob(TEXT("DK_LOCK_RULES"), 1) != 0;                    // lock rules (alert refusal, starting arc, key reward, crime); 0 = the old way
	if (bLockRules && (Confronter || CrimeReports.Num())) { Notice(GsText(TEXT("sNoLockPickIfCrimeAlert"), TEXT("Not while guards are chasing you."))); return false; }   // guards chasing / a report running (OpenSky locks.md)
	const uint32 Pick = Lockpicks(Game);
	if (!Pick || HasItem(Pick) <= 0) { Notice(GsText(TEXT("sOutOfLockpicks"), TEXT("Out of lockpicks."))); return false; }
	FLockpick& K = Lockpick; const float L = FMath::Clamp(SkillLv[8], 0.f, 100.f);   // Lockpicking (actor value 14)
	static const float Sweet[5] = {30, 15, 7.5f, 3.75f, 1.875f}, Partial[5] = {22, 18, 14, 10, 6}, Life[5] = {2, 1, 0.75f, 0.5f, 0.25f};   // GMST fSweetSpot<band>, fPartialPick<band> (install values, OpenSky); pick life s (UESP, no GMST)
	K.SweetW = Gf(*(FString(TEXT("fSweetSpot")) + LockSuffix[b]), Sweet[b]) * (0.82f + Gf(TEXT("fLockpickSkillSweetSpotMult"), 0.006f) * L);   // degrees; 0.82 has no GMST (UESP)
	if (Quests) { const uint32 Sub[2] = {PlayerRef, Ref}; K.SweetW = PapNatives::PerkValue(*Quests, PlayerRef, 59, K.SweetW, Sub); }   // Mod Lockpick Sweet Spot (59, unproven; tab 1 = the lock ref: unproven)
	K.PartialW = Gf(*(FString(TEXT("fPartialPick")) + LockSuffix[b]), Partial[b]) * (Gf(TEXT("fLockpickSkillPartialPickBase"), 0.775f) + Gf(TEXT("fLockpickSkillPartialPickMult"), 0.015f) * L);
	K.Life = Life[b] * (1 + 0.5f * L / 100);
	K.Sweet = FMath::FRandRange(-90 + K.SweetW / 2, 90 - K.SweetW / 2); K.Pick = 0; K.Turn = 0;   // pick health carries over from the last lock (UESP)
	if (const uint32 Sub[2] = {PlayerRef, Ref}; Quests && bLockRules)               // Set Lockpick Starting Arc (63, unproven; Locksmith 45): the pick starts within half that many degrees of the sweet spot
		if (const float Arc = PapNatives::PerkValue(*Quests, PlayerRef, 63, 0.f, Sub); Arc > 0) K.Pick = FMath::Clamp(K.Sweet + FMath::FRandRange(-Arc / 2, Arc / 2), -90.f, 90.f);
	K.Ref = Ref; K.Band = b; K.Level = LockName(b); K.Picks = HasItem(Pick); K.bOn = true; K.bTurning = false;
	UiSound(TEXT("UILockpickingEnter"));
	UE_LOG(LogDovahWorld, Display, TEXT("lockpicking %08X: %s (level %u%s), skill %.0f: sweet spot %.1f deg at %.1f, partial %.1f, pick life %.2f s, %d picks"), Ref, *K.Level, R.LockLevel, R.LockFlags & 4 ? TEXT(", leveled") : TEXT(""), L, K.SweetW, K.Sweet, K.PartialW, K.Life, K.Picks);
	return false;
}

// The lockpicking session: the pick on a 180-degree arc (mouse, A / D, arrows; it moves while the lock rests: ours), W / Up turns the lock.
// In the sweet spot it opens; in the partial zone beside it the lock turns part way (ponytail: linear to the zone's edge, our reading), then
// strains the pick; outside it strains at once. Turn 1.5 / s, back 3 / s (OpenSky's own picks). Escape / Tab leave. DovahHud draws it.
void ADovahWorld::TickLockpick(ADovahCharacter* Pc, float Dt)
{
	FLockpick& K = Lockpick; APlayerController* Ctl = Cast<APlayerController>(Pc->GetController());
	if (!K.bOn || !Ctl) return;
	if (!K.bInput) { K.bInput = true; Ctl->SetIgnoreMoveInput(true); Ctl->SetIgnoreLookInput(true); }   // the player stands still while picking
	auto End = [&] { K.bOn = false; K.bInput = false; Ctl->SetIgnoreMoveInput(false); Ctl->SetIgnoreLookInput(false); };
	// A seen success or seen broken pick on a lock the player may not open: trespass (iCrimeGoldTrespass 5, PlayerCrime), reported on a
	// Mod Lockpicking Crime Chance (86, unproven) roll: base 1, Quick Hands 0 = never (OpenSky locks.md, crime.md). Seen = DovahTown's
	// witness rule (an actor that has detected the player). True = reported. Knob DK_LOCK_RULES=0: no lock crime.
	auto LockCrime = [&]() -> bool
	{
		if (!Quests || Knob(TEXT("DK_LOCK_RULES"), 1) == 0) return false;
		uint32 CellRec = 0; if (const int32* Pi = PlacedIndex.Find(K.Ref)) for (const FCell& C : Cells) if (C.bDone && C.Refs.Contains(*Pi)) CellRec = C.Rec;
		if (PlayerMayUseRef(K.Ref, CellRec)) return false;
		bool bSeen = false; for (const TSharedPtr<FPoser>& X : Posers) bSeen |= X->Mind && !X->bDead && X->Ref && X->Mind->Detect >= DetectedLevel;
		const uint32 Sub[2] = {PlayerRef, K.Ref};
		if (!bSeen || FMath::FRand() >= PapNatives::PerkValue(*Quests, PlayerRef, 86, 1.f, Sub)) return false;
		PlayerCrime(CrimeTrespass, 0, CellRec, 0); UE_LOG(LogDovahWorld, Display, TEXT("lockpicking %08X: seen on a lock the player may not open: trespass"), K.Ref);
		return true;
	};
	if (Ctl->WasInputKeyJustPressed(EKeys::Escape) || Ctl->WasInputKeyJustPressed(EKeys::Tab)) { End(); UE_LOG(LogDovahWorld, Display, TEXT("lockpicking %08X: left"), K.Ref); return; }
	float Mx = 0, My = 0; Ctl->GetInputMouseDelta(Mx, My);
	const float Keys = (Ctl->IsInputKeyDown(EKeys::D) || Ctl->IsInputKeyDown(EKeys::Right) ? 1.f : 0.f) - (Ctl->IsInputKeyDown(EKeys::A) || Ctl->IsInputKeyDown(EKeys::Left) ? 1.f : 0.f);
	if (K.Turn <= 0) K.Pick = FMath::Clamp(K.Pick + Mx * Knob(TEXT("DK_PICK_MOUSE"), 2) + Keys * 90 * Dt, -90.f, 90.f);   // knob DK_PICK_MOUSE: degrees per mouse step
	const float D = FMath::Abs(K.Pick - K.Sweet), Half = K.SweetW / 2;
	const float Can = D <= Half ? 1.f : D < Half + K.PartialW ? 1.f - (D - Half) / K.PartialW : 0.f;   // how far the lock turns with the pick here
	const bool bTurn = Ctl->IsInputKeyDown(EKeys::W) || Ctl->IsInputKeyDown(EKeys::Up);
	if (bTurn && !K.bTurning) UiSound(TEXT("UILockpickingCylinderTurn"));
	if (!bTurn && K.bTurning) UiSound(TEXT("UILockpickingCylinderStop"));         // editor id, unproven
	K.bTurning = bTurn;
	if (!bTurn) { K.Turn = FMath::Max(0.f, K.Turn - 3 * Dt); return; }
	if (K.Turn < Can) { K.Turn = FMath::Min(Can, K.Turn + 1.5f * Dt); if (K.Turn < 1) return; }
	if (K.Turn >= 1)                                                                // open: Lockpicking use fSkillUsageLockPick<band> (2, 3, 5, 8, 13), the press runs again
	{
		static const float Use[5] = {2, 3, 5, 8, 13};
		End(); Unlock(K.Ref); UiSound(TEXT("UILockpickingUnlock"));
		UseSkill(14, Gf(*(FString(TEXT("fSkillUsageLockPick")) + LockSuffix[K.Band]), Use[K.Band]));
		UE_LOG(LogDovahWorld, Display, TEXT("lockpicking %08X: opened (%s)"), K.Ref, *K.Level);
		if (Quests && Knob(TEXT("DK_LOCK_RULES"), 1) != 0)
		{
			++Quests->Stats.FindOrAdd(TEXT("locks picked"));                          // the "Locks Picked" misc stat (Game.QueryStat)
			const FRef* Lr = Game.Refs.Find(K.Ref); const uint32 Sub[2] = {PlayerRef, K.Ref};
			if (Lr && Lr->LockKey && HasItem(Lr->LockKey) <= 0 && FMath::FRandRange(0.f, 100.f) < PapNatives::PerkValue(*Quests, PlayerRef, 90, 0.f, Sub))   // Mod Lockpicking Key Reward Chance (90, unproven; Wax Key 100)
			{ GainItem(Lr->LockKey, 1, 0, 0); Notice(NameOf(Lr->LockKey) + TEXT(" ") + GsText(TEXT("sAddedNotification"), TEXT("added"))); }
			LockCrime();
		}
		ActivateRef(K.Ref, PlayerRef);                                              // ponytail: a load door (DovahSky Doorway) needs a second press
		return;
	}
	{ const uint32 Sub[2] = {PlayerRef, K.Ref}; if (Quests && PapNatives::PerkValue(*Quests, PlayerRef, 65, 0.f, Sub) > 0) return; }   // Make Lockpick Unbreakable (65, unproven): the pick only strains
	K.Health -= Dt / K.Life;                                                        // straining
	if (K.Health > 0) return;
	const uint32 Pick = Lockpicks(Game);
	LoseItem(Pick, 1); K.Health = 1; K.Pick = 0; K.Turn = 0; K.Picks = HasItem(Pick); UiSound(TEXT("UILockpickingPickBreak"));
	UseSkill(14, Gf(TEXT("fSkillUsageLockPickBroken"), 0.25f));
	UE_LOG(LogDovahWorld, Display, TEXT("lockpicking %08X: pick broke, %d left"), K.Ref, K.Picks);
	if (LockCrime()) { End(); return; }                                             // a reported broken pick closes the menu (OpenSky locks.md)
	if (K.Picks <= 0) { End(); Notice(GsText(TEXT("sOutOfLockpicks"), TEXT("Out of lockpicks."))); }
}

// Pickpocket (OpenSky pickpocket.md, UESP Skyrim:Pickpocket): chance % = (fPickPocketActorSkillBase + thief's Pickpocket) x ActorSkillMult +
// (TargetSkillBase + target's Pickpocket) x TargetSkillMult + AmountBase + coins x AmountMult + WeightBase + weight x WeightMult - fPickPocketDetected
// (when it has detected the thief), clamped fPickPocketMinChance..MaxChance. Defaults: CK wiki Settings via OpenSky. A catch: sPickpocketFail,
// and the target refuses for 2 game days (name + sNoPickPocketAgain). ponytail: no pockets menu yet (the container menu is not built): the use key
// takes its most valuable item that is not a weapon or armour (an equipped one needs a perk); perks, the crime and the stats are not done.
void ADovahWorld::Pickpocket(FPoser& T)
{
	const FRef* Tr = Game.Refs.Find(T.Ref);
	if (!Quests || !Tr) { UE_LOG(LogDovahWorld, Display, TEXT("pickpocket %08X: no script side running (its items are not known)"), T.Ref); return; }
	const FString Who = NameOf(Tr->Base);
	if (const double* At = CaughtPick.Find(T.Ref); At && Quests->GameDays - *At < 2) { Notice(Who + GsText(TEXT("sNoPickPocketAgain"), TEXT(" is watching you now."))); return; }
	TMap<uint32, int32>& Its = Quests->ItemsOf(T.Ref);
	const bool bPickPerks = Knob(TEXT("DK_PICK_PERKS"), 1) != 0;                     // pickpocket perk entries 56 / 61 and the misc stats; 0 = old way
	uint32 Best = 0; FItem Bi; for (const TPair<uint32, int32>& I : Its)
	{
		const FRecordInfo* Ri = Game.Records.Find(I.Key); FItem X; const uint32 Sub3[3] = {PlayerRef, T.Ref, I.Key};
		const bool bWorn = Ri && (Ri->Sig == TEXT("WEAP") || Ri->Sig == TEXT("ARMO")) && !(bPickPerks && PapNatives::PerkValue(*Quests, PlayerRef, 61, 0.f, Sub3) > 0);   // Can Pickpocket Equipped Item (61, unproven; Misdirection / Perfect Touch)
		if (I.Value > 0 && Ri && !bWorn && GameFiles::Item(*Ri, X) && (!Best || X.Value * I.Value > Bi.Value * Its.FindRef(Best))) { Best = I.Key; Bi = X; }
	}
	if (!Best) { UE_LOG(LogDovahWorld, Display, TEXT("pickpocket %s: nothing to take"), *Who); return; }
	const bool bGold = Game.Records.FindRef(Best).Edid == TEXT("Gold001");          // coins (editor id: unproven) go all at once and count by number
	const int32 N = bGold ? Its.FindRef(Best) : 1;
	float Ts = 0; { FPapVal Ret; float Wait = 0; if (Quests->Native(TEXT("actor.getactorvalue"), FPapObj{T.Ref, -1}, {FPapVal::Of(FString(TEXT("Pickpocket")))}, Ret, Wait)) Ts = Ret.AsFloat(); }
	const uint32 PickSub[3] = {PlayerRef, T.Ref, Best};
	const float Raw =   // then Mod Pickpocket Chance (56, unproven; item bound) on the sum, then the clamp
		(Gf(TEXT("fPickPocketActorSkillBase"), 20) + SkillLv[7]) * Gf(TEXT("fPickPocketActorSkillMult"), 1)
		+ (Gf(TEXT("fPickPocketTargetSkillBase"), 20) + Ts) * Gf(TEXT("fPickPocketTargetSkillMult"), -0.25f)
		+ Gf(TEXT("fPickPocketAmountBase"), 0) + (bGold ? N : 0) * Gf(TEXT("fPickPocketAmountMult"), -0.1f)
		+ Gf(TEXT("fPickPocketWeightBase"), 0) + Bi.Weight * N * Gf(TEXT("fPickPocketWeightMult"), -4)
		- (T.Mind && T.Mind->Detect >= 100 ? Gf(TEXT("fPickPocketDetected"), 25) : 0);
	const float Chance = FMath::Clamp(bPickPerks ? PapNatives::PerkValue(*Quests, PlayerRef, 56, Raw, PickSub) : Raw, Gf(TEXT("fPickPocketMinChance"), 0), Gf(TEXT("fPickPocketMaxChance"), 90));   // detected = level 100 (DovahActors DetectedLevel)
	if (FMath::FRand() * 100 < Chance)
	{
		Its.FindOrAdd(Best) -= N; GainItem(Best, N, 0, T.Ref);
		if (!bGold) PapNatives::MarkStolen(*Quests, PlayerRef, Best, N);            // a pocketed item is stolen (OpenSky pickpocket.md; coins carry no mark)
		UseSkill(13, bGold ? float(N) : float(Bi.Value) * N);                       // Pickpocket use = the item's value x count, or the coins
		if (bPickPerks) { Quests->Stats.FindOrAdd(TEXT("items pickpocketed")) += N; TMap<FString, FPapVal>& Ts2 = Quests->State.FindOrAdd(FPapObj{T.Ref, -1}); if (!Ts2.FindRef(TEXT("pickpocketed")).Truth()) { Ts2.Add(TEXT("pickpocketed"), FPapVal::Of(true)); ++Quests->Stats.FindOrAdd(TEXT("pockets picked")); } }   // misc stats (OpenSky pickpocket.md; per target once: our reading)
		UE_LOG(LogDovahWorld, Display, TEXT("pickpocket %s: took %d %s (chance %.1f%%)"), *Who, N, *NameOf(Best), Chance);
	}
	else
	{
		CaughtPick.Add(T.Ref, Quests->GameDays); Notice(GsText(TEXT("sPickpocketFail"), TEXT("Caught stealing!")));
		UE_LOG(LogDovahWorld, Display, TEXT("pickpocket %s: caught taking %s (chance %.1f%%)"), *Who, *NameOf(Best), Chance);
		PlayerCrime(CrimePickpocket, T.Ref, CellRecOf(T.Cell), 0);                   // the target is the witness (OpenSky pickpocket.md / crime.md)
	}
}

// The use key's target (OpenSky interaction.md): the nearest usable thing on the view ray within reach (knob DK_USE_REACH = the game's
// fActivatePickLength, 180 units measured; OpenSky: 192); a wall nearer on the ray hides it; a body capsule is a target too (Talk /
// Pickpocket while sneaking / Search when dead). None in fly mode. Not usable: automatic doors (DOOR FNAM 2: unproven), load doors
// (DovahSky Doorway), trees / flora with no produce. Owned items / containers say sSteal / sStealFrom, beds / seats sFurnitureSleep / sSit
// (knob DK_USE_WORDS=0: old words). ponytail: ACTI "ignore object interaction", FURN marker flags are not done.
ADovahWorld::FUseTarget ADovahWorld::UseTarget(ADovahCharacter* Pc)
{
	FUseTarget Out;
	if (Pc->GetCharacterMovement()->IsFlying() && !bSwimming) return Out;
	const float UseReach = Knob(TEXT("DK_USE_REACH"), 180) * GameXform::CM;
	const FVector From = Pc->Arm->GetComponentLocation(), Dir = Pc->GetControlRotation().Vector();
	FHitResult Wh; FCollisionQueryParams Q; Q.AddIgnoredActor(Pc);
	const float Wall = GetWorld()->LineTraceSingleByChannel(Wh, From, From + Dir * UseReach * 4, ECC_WorldStatic, Q) ? Wh.Distance : 1e9f;
	auto Sub = [](const FRecordInfo& B, const TCHAR* Sig) { const uint8* At = nullptr; int32 Len = 0; GameFiles::ForSub(B.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sig) { At = P; Len = L; } }); return TPair<const uint8*, int32>(At, Len); };
	auto Produce = [&](const FRecordInfo& B) { const TPair<const uint8*, int32> P = Sub(B, TEXT("PFIG")); uint32 V = 0; if (P.Value >= 4) FMemory::Memcpy(&V, P.Key, 4); return V ? Game.Global(B.Plugin, V) : 0u; };   // FLOR / TREE PFIG: its produce
	static const TSet<FString> UsedSigs = {TEXT("DOOR"), TEXT("CONT"), TEXT("ACTI"), TEXT("FLOR"), TEXT("TREE"), TEXT("TACT"), TEXT("FURN")};
	float BestD = 1e9f; uint32 BestCell = 0;
	for (const FCell& C : Cells)
	{
		if (!C.bDone) continue;
		for (int32 i : C.Refs)
		{
			if (Taken.Contains(i)) continue;
			const FRef& R = Placed[i]; const FRecordInfo* B = Game.Records.Find(R.Base);
			if (!B) continue;
			const bool bItem = GameFiles::IsItem(B->Sig), bUse = !bItem && !R.Door && UsedSigs.Contains(B->Sig);
			if (!bItem && !bUse) continue;
			const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])}; double L[3], Ro[3];
			GameXform::ToUE(R.Pos, Deg, L, Ro);
			const FTransform T(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]) + C.Shift, FVector(R.Scale));
			if (FVector::DistSquared(T.GetLocation(), From) > FMath::Square(UseReach + 1000 * GameXform::CM)) continue;   // far: no model lookup
			FVector At = T.GetLocation(); float Within = 30 * GameXform::CM;             // items: their spot
			if (bUse)                                                                  // used objects: aimed at anywhere on their drawn shape (its bounds' ball)
			{
				if (B->Sig == TEXT("DOOR")) { const TPair<const uint8*, int32> F = Sub(*B, TEXT("FNAM")); if (F.Value >= 1 && (F.Key[0] & 2)) continue; }   // automatic door: opens on walking in (not done)
				if ((B->Sig == TEXT("FLOR") || B->Sig == TEXT("TREE")) && !Produce(*B)) continue;
				const FString& M = PlacedModel.IsValidIndex(i) ? PlacedModel[i] : FString();
				UStaticMesh* SM = Meshes.FindRef(M); if (!SM) SM = Meshes.FindRef(M + TEXT("#0"));
				if (!SM) continue;
				const FBoxSphereBounds Bo = SM->GetBounds(); At = T.TransformPosition(Bo.Origin); Within = Bo.SphereRadius * R.Scale;
			}
			const float Along = FVector::DotProduct(At - From, Dir);
			if (Along < 0 || Along > UseReach + (bUse ? Within : 0) || Along - Within > Wall) continue;   // a wall nearer on the ray hides it
			if (FVector::Dist(At, From + Dir * Along) < Within && Along < BestD) { BestD = Along; Out.Placed = i; Out.At = T.GetLocation(); BestCell = C.Rec; }
		}
	}
	for (const TSharedPtr<FPoser>& P : Posers)                                     // actors: the view ray against their body capsule, nearer than any wall
	{
		if (P->bPlayer || !P->Body || !P->Ref) continue;
		const float Rr = P->Body->GetScaledCapsuleRadius(); const FVector C = P->Body->GetComponentLocation(), Up(0, 0, P->Body->GetScaledCapsuleHalfHeight() - Rr);
		FVector N, Nc; FMath::SegmentDistToSegmentSafe(From, From + Dir * UseReach, C - Up, C + Up, N, Nc);
		const float Along = FVector::Dist(From, N);
		if (FVector::Dist(N, Nc) < Rr && Along < BestD && Along < Wall) { BestD = Along; Out.Placed = -1; Out.Actor = P.Get(); Out.At = C; }
	}
	Out.Dist = BestD;
	if (Out.Actor)
	{
		const FRef* Ar = Game.Refs.Find(Out.Actor->Ref); Out.Name = Ar ? NameOf(Ar->Base) : FString();
		Out.Verb = Out.Actor->bDead ? GsText(TEXT("sSearch"), TEXT("Search")) : Pc->bSneak ? GsText(TEXT("sPickpocket"), TEXT("Pickpocket")) : CanMount(*Out.Actor) ? GsText(TEXT("sRide"), TEXT("Ride")) : GsText(TEXT("sTalk"), TEXT("Talk"));
	}
	else if (Out.Placed >= 0)                                                       // the action word (GMST sXxx), a record's own RNAM verb (ACTI / FLOR), then lock / harvest labels
	{
		const FRef& R = Placed[Out.Placed]; const FRecordInfo& B = Game.Records[R.Base]; const FString& S = B.Sig; Out.Name = NameOf(R.Base);
		Out.Verb = S == TEXT("DOOR") ? GsText(TEXT("sOpen"), TEXT("Open")) : S == TEXT("CONT") ? GsText(TEXT("sSearch"), TEXT("Search")) : S == TEXT("FLOR") || S == TEXT("TREE") ? GsText(TEXT("sHarvest"), TEXT("Harvest"))
			: S == TEXT("TACT") ? GsText(TEXT("sTalk"), TEXT("Talk")) : S == TEXT("ACTI") || S == TEXT("FURN") ? GsText(TEXT("sActivate"), TEXT("Activate")) : S == TEXT("BOOK") ? GsText(TEXT("sRead"), TEXT("Read")) : GsText(TEXT("sTake"), TEXT("Take"));
		if (S == TEXT("ACTI") || S == TEXT("FLOR")) if (const TPair<const uint8*, int32> Rn = Sub(B, TEXT("RNAM")); Rn.Key) { const FString V = Game.Text(B.Plugin, Rn.Key, Rn.Value); if (!V.IsEmpty() && !V.StartsWith(TEXT("<string"))) Out.Verb = V; }
		if (S == TEXT("FURN") && Knob(TEXT("DK_USE_WORDS"), 1) != 0)                    // beds and seats by their model's markers (BSFurnitureMarkerNode type 2 sleep, 1 sit; others keep sActivate)
			if (const TArray<FNif::FMarker>* Mk = B.Model.IsEmpty() ? nullptr : MarkersOf.Find(TEXT("meshes\\") + B.Model.ToLower().Replace(TEXT("/"), TEXT("\\"))); Mk && Mk->Num())
			{
				if (Mk->ContainsByPredicate([](const FNif::FMarker& K) { return K.Type == 2; })) Out.Verb = GsText(TEXT("sFurnitureSleep"), TEXT("Sleep"));
				else if (!Mk->ContainsByPredicate([](const FNif::FMarker& K) { return K.Type != 1; })) Out.Verb = GsText(TEXT("sSit"), TEXT("Sit"));
			}
		if ((GameFiles::IsItem(S) || S == TEXT("CONT")) && Knob(TEXT("DK_USE_WORDS"), 1) != 0 && !PlayerMayUseRef(R.Form, BestCell))   // owned: the theft words (OpenSky interaction.md;
			Out.Verb = S == TEXT("CONT") ? GsText(TEXT("sStealFrom"), TEXT("Steal from")) : GsText(TEXT("sSteal"), TEXT("Steal"));   // ponytail: no red markup, the HUD prompt is plain text)
		if (Harvested.Contains(R.Form)) Out.Verb = TEXT("Harvested");                 // shown in place of the action word (OpenSky: no setting named)
		if ((S == TEXT("DOOR") || S == TEXT("CONT")) && IsLocked(R.Form)) { Out.Verb = GsText(TEXT("sUnlock"), TEXT("Unlock")); Out.Name += TEXT(" (") + LockName(LockBand(R)) + TEXT(")"); }
	}
	return Out;
}

// The use key (Activate): one target, then in order: XAPD refusal (sRemoteActivation), the lock gate, then OnActivate to its scripts (ActivateRef)
// and the engine's own result: take an item, harvest a plant (PFIG into the inventory, marked harvested), pickpocket a sneaked-up actor.
// Talk / Search / crafting / a placed book ask DovahHud for its menu (MenuAsk; never in a self-ending test). ponytail: the PFPC season chance, a produce LVLI, XCNT counts,
// the activation sound and the refusal table (unconscious / calmed / fleeing / in a scene / seat taken / combat / child) are not done.
static bool IsBed(const TMap<FString, TArray<FNif::FMarker>>& Markers, const FRecordInfo& B)   // a FURN whose model has a sleep marker (BSFurnitureMarkerNode type 2; loaded models only)
{
	const TArray<FNif::FMarker>* M = B.Model.IsEmpty() ? nullptr : Markers.Find(TEXT("meshes\\") + B.Model.ToLower().Replace(TEXT("/"), TEXT("\\")));
	return M && M->ContainsByPredicate([](const FNif::FMarker& K) { return K.Type == 2; });
}
static bool IsCraftStation(const FGameData& G, const FRecordInfo& B)   // a FURN with a keyword some COBJ's BNAM names (smithing, tanning ...), or an Alchemy / Enchant keyword (DovahHud TickCraft's own rule)
{
	TArray<uint32> Kw; GameFiles::ForSub(B.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 V; FMemory::Memcpy(&V, P + o, 4); Kw.Add(G.Global(B.Plugin, V)); } });
	for (const uint32 K : Kw) { const FString E = G.Records.FindRef(K).Edid; if (E.Contains(TEXT("Alchemy")) || E.Contains(TEXT("Enchant"))) return true; }
	if (Kw.IsEmpty()) return false;
	for (const TPair<uint32, FRecordInfo>& It : G.Records)   // ponytail: every record walked per press (the use key only); a bench set built once if it shows
		if (It.Value.Sig == TEXT("COBJ")) { bool bHit = false; GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("BNAM") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); bHit |= Kw.Contains(G.Global(It.Value.Plugin, V)); } }); if (bHit) return true; }
	return false;
}
// Activate on an item: the nearest placed item near the view line within reach (DK_USE_REACH, as the doors; ponytail: no exact
// shape hit), its drawn copy hidden, its base counted in the inventory, its own pickup sound (YNAM).
bool ADovahWorld::PickUp(ADovahCharacter* Pc)
{
	// Test guard: a self-ending test (DK_TEST_UNTIL / DK_TEST_MAX / DK_MEM_MAX = bTestKnobs, or DK_PLAYER_TEST >= 0) never opens a menu
	// from the use key (dialogue, container, barter, crafting, book): the test presses no Escape, so a menu would hold it until timeout.
	const bool bMenus = !bTestKnobs && Knob(TEXT("DK_PLAYER_TEST"), -1) < 0;
	auto AskMenu = [&](const TCHAR* Name, uint32 Ref) { if (bMenus) { MenuAsk = Name; MenuRef = Ref; } };
	if (Lockpick.bOn) return false;
	if (PlayerMount)   // riding: the use key gets off (OpenSky riding.md), but a door in view is refused instead (OpenSky interaction.md / riding.md)
	{
		const FUseTarget Ud = UseTarget(Pc); const FRecordInfo* Bd = Ud.Placed >= 0 ? Game.Records.Find(Placed[Ud.Placed].Base) : nullptr;
		if (Bd && Bd->Sig == TEXT("DOOR")) { Notice(GsText(TEXT("sNotAllowedToUseAutoDoorsWhileonHorse"), TEXT("Get off the horse first."))); return true; }
		if (!MountExitAt) Dismount(Pc); return true;
	}
	const FUseTarget U = UseTarget(Pc);
	if (FavorOrder(U.Placed >= 0 ? Placed[U.Placed].Form : 0, Pc->Arm->GetComponentLocation(), Pc->GetControlRotation().Vector())) return true;   // a follower in command mode takes the use key (OpenSky follower-commands.md)
	if (U.Placed < 0 && !U.Actor) return false;
	if (Quests && !(Quests->Controls & 64)) return false;                         // DisablePlayerControls activate bit (64): no use
	if (U.Actor)
	{
		if (!U.Actor->bDead && Pc->bSneak) Pickpocket(*U.Actor);
		else if (CanMount(*U.Actor))
		{
			ActivateRef(U.Actor->Ref, PlayerRef); Mount(Pc, *U.Actor);
			if (Knob(TEXT("DK_HORSE_THEFT"), 1) != 0 && !PlayerMayUseRef(U.Actor->Ref, CellRecOf(U.Actor->Cell))) { Notice(GsText(TEXT("sStealHorse"), TEXT("Steal this horse?"))); PlayerCrime(CrimeSteal, 0, CellRecOf(U.Actor->Cell), int32(Gf(TEXT("iCrimeGoldStealHorse"), 100))); }   // an owned horse: theft worth iCrimeGoldStealHorse (OpenSky riding.md; ponytail: no yes / no box, riding it is the yes)
		}   // a horse: OnActivate, then it is ridden (OpenSky riding.md)
		else if (!U.Actor->bDead && InBeastForm()) { UE_LOG(LogDovahWorld, Display, TEXT("use: %s: a beast form cannot talk (OpenSky beast-forms.md)"), *U.Name); }
		else
		{
			ActivateRef(U.Actor->Ref, PlayerRef);
			if (U.Actor->bDead) AskMenu(TEXT("ContainerMenu"), U.Actor->Ref);                  // a corpse: its inventory (DovahHud TickTrade)
			else if (!(U.Actor->Mind && U.Actor->Mind->bHostile)) AskMenu(TEXT("Dialogue Menu"), U.Actor->Ref);   // a live, not hostile actor: talk (DovahHud TickTalk)
			UE_LOG(LogDovahWorld, Display, TEXT("use: %s %s (%s)"), *U.Verb, *U.Name, MenuAsk.IsEmpty() ? TEXT("OnActivate only") : *MenuAsk);
		}
		return true;
	}
	const FRef& R = Placed[U.Placed]; const FRecordInfo* B = Game.Records.Find(R.Base);
	if (R.bParentActivateOnly) { Notice(GsText(TEXT("sRemoteActivation"), TEXT("This works from somewhere else."))); return true; }   // XAPD (CK wiki Settings)
	if (const uint32 Sub[2] = {PlayerRef, R.Form}; Quests && Knob(TEXT("DK_LOCK_RULES"), 1) != 0 && PapNatives::PerkValue(*Quests, PlayerRef, 74, 0.f, Sub) != 0)   // Filter Activation (74, unproven; werewolf doors):
	{ UE_LOG(LogDovahWorld, Display, TEXT("use: %s refused by a Filter Activation perk"), *U.Name); return true; }   // refused before the lock, no event, no notice (OpenSky perk-entry-points.md)
	if (B->Sig == TEXT("FURN") && !PlayerCanUseFurn(*B)) return true;   // FURN MNAM 0x02000000 player cannot activate (Procedures.cpp)
	if ((B->Sig == TEXT("DOOR") || B->Sig == TEXT("CONT")) && !LockGate(R.Form)) return true;
	if (Harvested.Contains(R.Form)) return true;                                   // a harvested plant: the press does nothing (OpenSky interaction.md)
	if (!GameFiles::IsItem(B->Sig))
	{
		ActivateRef(R.Form, PlayerRef);
		if (B->Sig == TEXT("CONT")) AskMenu(TEXT("ContainerMenu"), R.Form);           // past the lock gate: its inventory (DovahHud TickTrade)
		if (B->Sig == TEXT("FURN") && !IsBed(MarkersOf, *B) && IsCraftStation(Game, *B)) AskMenu(TEXT("Crafting Menu"), R.Form);   // DovahHud TickCraft
		if (B->Sig == TEXT("FURN") && IsBed(MarkersOf, *B))                        // a bed: the rest menu (DovahHud TickWait), unless someone else owns it (OpenSky furniture.md, sleep-wait.md)
		{
			uint32 CellRec = 0; for (const FCell& C : Cells) if (C.bDone && C.Refs.Contains(U.Placed)) CellRec = C.Rec;
			if (PlayerMayUseRef(R.Form, CellRec)) bSleepAsk = true; else Notice(GsText(TEXT("sNoSleepInOwnedBed"), TEXT("This bed belongs to someone.")));
		}
		if ((B->Sig == TEXT("FLOR") || B->Sig == TEXT("TREE")) && !Harvested.Contains(R.Form))
		{
			uint32 Prod = 0; uint8 Pf[4] = {}; bool bPf = false;
			GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("PFIG") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); Prod = Game.Global(B->Plugin, V); } if (S == TEXT("PFPC") && L >= 4) { FMemory::Memcpy(Pf, P, 4); bPf = true; } });
			const FRecordInfo* Pr = Game.Records.Find(Prod);
			Harvested.Add(R.Form);
			// PFPC: the chance for the game date's season (spring First Seed..Second Seed, summer Midyear..Last Seed, fall Hearthfire..Sun's Dusk,
			// winter Evening Star..Sun's Dawn); all four 0 = always yields (OpenSky interaction.md; PFPC byte order spring, summer, fall, winter: unproven).
			int32 Dy = 0, Mo = 0, Yr = 0, Wd = 0; GameDate(Dy, Mo, Yr, Wd);
			const int32 Sn = Mo >= 2 && Mo <= 4 ? 0 : Mo >= 5 && Mo <= 7 ? 1 : Mo >= 8 && Mo <= 10 ? 2 : 3;
			const bool bYield = !bPf || (Pf[0] | Pf[1] | Pf[2] | Pf[3]) == 0 || FMath::RandRange(0, 99) < Pf[Sn];
			TArray<TPair<uint32, int32>> Got;
			// Mod Ingredients Harvested (87, unproven; Green Thumb = 2): how many times the produce is granted, produce bound as the item. DK_HARVEST_PERK=0: once (old).
			const uint32 HSub[2] = {PlayerRef, Prod};
			const int32 Times = Pr && bYield && Quests && Knob(TEXT("DK_HARVEST_PERK"), 1) != 0 ? FMath::Max(1, FMath::RoundToInt(PapNatives::PerkValue(*Quests, PlayerRef, 87, 1.f, HSub))) : 1;
			for (int32 t = 0; t < Times; ++t)
				if (Pr && bYield && Pr->Sig == TEXT("LVLI")) { FRandomStream Rs(FMath::Rand()); GameFiles::Roll(Game, Prod, Level, 1, Rs, Got, 0); }   // produce lists rolled at the player's level
				else if (Pr && bYield) Got.Add({Prod, 1});
			for (const TPair<uint32, int32>& Gi : Got) GainItem(Gi.Key, Gi.Value, 0, R.Form);
			UE_LOG(LogDovahWorld, Display, TEXT("harvest %s %08X: %s (season %d chance %d%%: %s)"), *B->Edid, R.Form, Pr ? *Pr->Edid : TEXT("no produce"), Sn, bPf ? int32(Pf[Sn]) : 100, bYield ? TEXT("yields") : TEXT("nothing"));
		}
		return true;
	}
	if (!RaceCanPickUp()) { UE_LOG(LogDovahWorld, Display, TEXT("use: %s: this race cannot pick up items"), *U.Name); return true; }   // a beast form (OpenSky beast-forms.md)
	if (B->Sig == TEXT("BOOK") && bMenus) { AskMenu(TEXT("Book Menu"), R.Form); return true; }   // read where it lies, Take from the book menu (OpenSky books.md; DovahHud TickBook -> TakeRef)
	TakeRef(R.Form);
	if (B->Sig == TEXT("BOOK")) { ReadBook(R.Base, false); BookOpen = 0; }       // the test guard: taken and read at once, no book menu
	return true;
}
void ADovahWorld::TakeRef(uint32 Ref)                                              // the use key's take, shared with the book menu's Take
{
	const int32 Pi = Placed.IndexOfByPredicate([Ref](const FRef& X) { return X.Form == Ref; });
	if (Pi < 0 || Taken.Contains(Pi)) return;
	const FRef& R = Placed[Pi]; const FRecordInfo* B = Game.Records.Find(R.Base); if (!B) return;
	const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0); const FVector At = Pw ? Pw->GetActorLocation() : FVector::ZeroVector;
	HideTaken(Pi); Taken.Add(Pi);
	FItem It; GameFiles::Item(*B, It);
	{ uint32 CellRec = 0; for (const FCell& C : Cells) if (C.bDone && C.Refs.Contains(Pi)) CellRec = C.Rec; PlayerTakes(R.Form, CellRec, int32(It.Value)); }   // theft when the owner forbids it (OpenSky crime.md)
	if (Quests) Quests->Event(FPapObj{R.Form, -1}, TEXT("OnActivate"), {FPapVal::Of(FPapObj{PlayerRef, -1})});   // OnActivate to the item's scripts, OnItemAdded to the player's
	if (Quests) PapNatives::CarryCopies(*Quests, R.Form, PlayerRef, R.Base, 1, 1);   // a placed copy's temper / soul / charge comes along (DovahNatives item copies)
	GainItem(R.Base, R.Count > 0 ? R.Count : 1, R.Form);                           // a placed stack: XCNT copies, <= 0 = 1 (OpenSky interaction.md; FRef::Count)
	if (Quests) Quests->Event(FPapObj{R.Form, -1}, TEXT("OnContainerChanged"), {FPapVal::Of(FPapObj{PlayerRef, -1}), FPapVal()});   // (new container, old = None) on the taken ref (ObjectReference Script)
	bool bLoop = false;
	if (It.Pickup) if (UAudioComponent* Ac = MakeSound(It.Pickup, At, bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(At); Ac->RegisterComponent(); Ac->Play(); }
	UE_LOG(LogDovahWorld, Display, TEXT("player picks up %s %s: value %u, weight %.1f, sound %s; carrying %d kinds, weight %.1f"), *B->Sig, *B->Edid, It.Value, It.Weight, *Game.Records.FindRef(It.Pickup).Edid, Inventory.Num(), CarriedWeight());
}

void ADovahWorld::ActivateRef(uint32 Ref, uint32 By, bool bByParent)
{
	const FRef* R = Game.Refs.Find(Ref);
	if (!R || (R->bParentActivateOnly && !bByParent)) return;                    // XAPD "parent activate only" (xEdit REFR): only its activate parent uses it
	if (Quests)                                                                    // OnActivate to its scripts, BlockActivation (DovahNatives objectreference.activate), then UseDefault back here
	{
		FPapVal Ret; float Wait = 0;
		Quests->Native(TEXT("objectreference.activate"), FPapObj{Ref, -1}, {FPapVal::Of(FPapObj{By, -1}), FPapVal::Of(false)}, Ret, Wait);
	}
	else UseDefault(Ref, By);
}

void ADovahWorld::UseDefault(uint32 Ref, uint32 By)
{
	const FRef* R = Game.Refs.Find(Ref); const FRecordInfo* B = R ? Game.Records.Find(R->Base) : nullptr;
	if (!B) return;
	if (B->Sig == TEXT("DOOR") || B->Sig == TEXT("CONT"))                          // the model's own Open / Close sequence (167 door, 47 chest models have them: DumpRefs -Models "used objects")
	{
		bool bOpen = !OpenRefs.Contains(Ref);
		if (Quests && B->Sig == TEXT("DOOR"))                                      // the script side already turned the door (its "open" state, OnOpen / OnClose): follow it
			if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{Ref, -1})) if (const FPapVal* V = St->Find(TEXT("open"))) bOpen = V->Truth();
		if (bOpen) OpenRefs.Add(Ref); else OpenRefs.Remove(Ref);
		const int32* Pi = PlacedIndex.Find(Ref);
		const TSharedPtr<FNif> N = Pi && PlacedModel.IsValidIndex(*Pi) ? AnimsOf.FindRef(PlacedModel[*Pi]) : nullptr;
		const FString Seq = bOpen ? TEXT("Open") : TEXT("Close");
		const bool bPlays = N && N->HasSeq(Seq);
		if (bPlays) RefSeqs.Add(Ref, {Seq, float(FPlatformTime::Seconds() - StartTime)});
		if (UStaticMesh* Hm = bPlays && B->Sig == TEXT("DOOR") && Knob(TEXT("DK_DOOR_COLLIDE"), 1) != 0 ? HitMeshes.FindRef(PlacedModel[*Pi]) : nullptr)   // an open sequence door blocks nothing,
		{   // as setopen does (DovahQuests; OpenSky object-animation.md): its collision copy goes while open. Knob DK_DOOR_COLLIDE=0: kept (old way)
			const double D0[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(Placed[*Pi].Pos, D0, L, Ro);
			for (const FCell& C : Cells) if (C.bDone && C.Refs.Contains(*Pi))
				for (USceneComponent* Part : C.Parts) if (UInstancedStaticMeshComponent* H = Cast<UInstancedStaticMeshComponent>(Part); H && H->GetStaticMesh() == Hm)
					for (int32 k = 0; k < H->GetInstanceCount(); ++k) { FTransform X; H->GetInstanceTransform(k, X, true); if (FVector::Dist(X.GetLocation(), FVector(L[0], L[1], L[2]) + C.Shift) < 1.f) { X.SetScale3D(FVector(bOpen ? 0.0001f : Placed[*Pi].Scale)); H->UpdateInstanceTransform(k, X, true, true); } }
		}
		UE_LOG(LogDovahWorld, Display, TEXT("use: %s %s %08X by %08X -> %s (%s)"), *B->Sig, *B->Edid, Ref, By, *Seq, bPlays ? *FString::Printf(TEXT("%.2f s"), N->SeqLength(Seq)) : TEXT("its model has no such sequence"));
	}
	else UE_LOG(LogDovahWorld, Display, TEXT("use: %s %s %08X by %08X (scripts only; own behavior graph not run yet)"), *B->Sig, *B->Edid, Ref, By);
	// The player's use sound at the object (DovahFx.cpp UseSound picks the field): ACTI, CONT open / close, and (DK_USE_SOUNDS_ALL, default on)
	// FLOR / TREE harvest and non-load DOOR open / close / loop. Load doors play theirs in DovahSky Doorway. DK_USE_SOUNDS_ALL=0: ACTI / CONT only (old).
	const bool bOpenClose = B->Sig == TEXT("CONT") || (B->Sig == TEXT("DOOR") && !R->Door);
	if (By == PlayerRef && (B->Sig == TEXT("ACTI") || B->Sig == TEXT("CONT") || (Knob(TEXT("DK_USE_SOUNDS_ALL"), 1) != 0 && (bOpenClose || B->Sig == TEXT("FLOR") || B->Sig == TEXT("TREE")))))
	{ const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R->Pos, Deg, L, Ro); UseSound(Ref, bOpenClose && !OpenRefs.Contains(Ref), FVector(L[0], L[1], L[2])); }
	if (const TArray<TPair<uint32, float>>* Kids = Game.ActivateChildren.Find(Ref))   // refs with this one as activate parent (XAPR), after their delay
		for (const TPair<uint32, float>& K : *Kids) DueUses.Add({K.Key, Ref, GetWorld()->GetTimeSeconds() + K.Value});   // world time: a menu pause / time dilation holds it (OpenSky interaction.md)
}

void ADovahWorld::HideTaken(int32 i, bool bShow)
{
	const FRef& R = Placed[i];
	const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);
	for (const FCell& C : Cells)
	{
		if (!C.bDone || !C.Refs.Contains(i)) continue;
		const FVector At = FVector(L[0], L[1], L[2]) + C.Shift;
		for (USceneComponent* Part : C.Parts)                                      // its drawn copy: the instance of its model at its spot
			if (UHierarchicalInstancedStaticMeshComponent* H = Cast<UHierarchicalInstancedStaticMeshComponent>(Part); H && H->GetStaticMesh() == Meshes.FindRef(PlacedModel[i]))
				for (int32 k = 0; k < H->GetInstanceCount(); ++k) { FTransform X; H->GetInstanceTransform(k, X, true); if (FVector::Dist(X.GetLocation(), At) < 1.f) { X.SetScale3D(FVector(bShow ? R.Scale : 0.0001f)); H->UpdateInstanceTransform(k, X, true, true); return; } }
	}
}

// Quicksave / Quickload (the game's own keys from controlmap.txt): a plain text file of our own (not the game's .ess).
void ADovahWorld::QuickSave(ADovahCharacter* Pc)
{
	TArray<FString> Out;
	const FVector P = Pc->GetActorLocation(); const FRotator V = Pc->GetControlRotation();
	Out.Add(FString::Printf(TEXT("at %f %f %f %f %f %u"), P.X, P.Y, P.Z, V.Pitch, V.Yaw, PlayerIn));
	Out.Add(FString::Printf(TEXT("av %f %f %f"), Av[0], Av[1], Av[2]));
	for (const TPair<uint32, FRecordInfo>& M : Game.Records) if ((M.Key >> 24) == 0xFF) Out.Add(FString::Printf(TEXT("made %08X %s %d %s %s"), M.Key, *M.Value.Sig, M.Value.Plugin, *BytesToHex(M.Value.Raw.GetData(), M.Value.Raw.Num()), M.Value.Model.IsEmpty() ? TEXT("-") : *M.Value.Model.Replace(TEXT(" "), TEXT("|"))));   // made items (brewed potions, made enchantments: the game's Created Objects), before the items that name them; ponytail: a scan of every record per save
	for (const TPair<uint32, int32>& It : Inventory) Out.Add(FString::Printf(TEXT("item %08X %d"), It.Key, It.Value));
	for (int32 i : Taken) Out.Add(FString::Printf(TEXT("taken %08X"), Placed[i].Form));
	for (uint32 D : Unlocked) Out.Add(FString::Printf(TEXT("unlocked %08X"), D));
	for (uint32 D : Harvested) Out.Add(FString::Printf(TEXT("harvested %08X"), D));
	for (const TPair<uint32, double>& C : CaughtPick) Out.Add(FString::Printf(TEXT("caught %08X %f"), C.Key, C.Value));
	for (uint32 D : DeadRefs) Out.Add(FString::Printf(TEXT("dead %08X"), D));
	Out.Add(FString::Printf(TEXT("hands %08X %08X"), Hands[0].Id, Hands[1].Id));   // readied spells (OpenSky spellcasting.md), shout time left, greater-power days
	Out.Add(FString::Printf(TEXT("shout %f"), FMath::Max(0.0, ShoutFree - FPlatformTime::Seconds())));
	for (const TPair<uint32, double>& Pd : PowerDay) Out.Add(FString::Printf(TEXT("powerday %08X %f"), Pd.Key, Pd.Value));
	const FString File = FPaths::ProjectSavedDir() / TEXT("DovahKin") / TEXT("quicksave.txt");
	const bool bOk = FFileHelper::SaveStringArrayToFile(Out, *File);
	UE_LOG(LogDovahWorld, Display, TEXT("quicksave %s: %s; health %.1f, %d item kinds, %d taken, %d dead"), bOk ? TEXT("written") : TEXT("FAILED"), *File, Av[0], Inventory.Num(), Taken.Num(), DeadRefs.Num());
}

void ADovahWorld::QuickLoad(ADovahCharacter* Pc)
{
	TArray<FString> In;
	const FString File = FPaths::ProjectSavedDir() / TEXT("DovahKin") / TEXT("quicksave.txt");
	if (!FFileHelper::LoadFileToStringArray(In, *File)) { UE_LOG(LogDovahWorld, Display, TEXT("quickload: no %s"), *File); return; }
	if (PlayerMount) { MountOf.Remove(PlayerRef); RiderOf.Remove(PlayerMount); PlayerMount = 0; MountExitAt = 0; Pc->GetCharacterMovement()->SetMovementMode(MOVE_Falling); }   // a load puts the player back on foot
	FallTop = FLT_MAX; Breath = -1; TimedFx.Reset();   // a load's drop is no fall; breath full; timed spell entries end (not saved)
	TMap<uint32, int32> FormToPlaced; for (int32 i = 0; i < Placed.Num(); ++i) FormToPlaced.Add(Placed[i].Form, i);
	Inventory.Reset();
	TSet<int32> SavedTaken;
	for (const FString& Line : In) { TArray<FString> W; Line.ParseIntoArrayWS(W); if (W.Num() >= 2 && W[0] == TEXT("taken")) if (const int32* I = FormToPlaced.Find(uint32(FParse::HexNumber(*W[1])))) SavedTaken.Add(*I); }
	for (int32 i : Taken.Array()) if (!SavedTaken.Contains(i)) { HideTaken(i, true); Taken.Remove(i); }   // picked up after the save: back in the world
	for (const FString& Line : In)
	{
		TArray<FString> W; Line.ParseIntoArrayWS(W);
		if (W.Num() >= 7 && W[0] == TEXT("at"))
		{
			Pc->SetActorLocation(FVector(FCString::Atod(*W[1]), FCString::Atod(*W[2]), FCString::Atod(*W[3])), false, nullptr, ETeleportType::TeleportPhysics);
			if (Pc->GetController()) Pc->GetController()->SetControlRotation(FRotator(FCString::Atof(*W[4]), FCString::Atof(*W[5]), 0));
			PlayerIn = uint32(FCString::Strtoui64(*W[6], nullptr, 10)); Pc->GetCharacterMovement()->Velocity = FVector::ZeroVector;
			Cover(true);                                                           // a load shows the loading cover (DovahHud TickCover)
		}
		else if (W.Num() >= 4 && W[0] == TEXT("av")) for (int32 k = 0; k < 3; ++k) Av[k] = FCString::Atof(*W[1 + k]);
		else if (W.Num() >= 6 && W[0] == TEXT("made")) { FRecordInfo& M = Game.Records.FindOrAdd(uint32(FParse::HexNumber(*W[1]))); M.Sig = W[2]; M.Plugin = FCString::Atoi(*W[3]); M.Raw.SetNumUninitialized(W[4].Len() / 2); HexToBytes(W[4], M.Raw.GetData()); M.Model = W[5] == TEXT("-") ? FString() : W[5].Replace(TEXT("|"), TEXT(" ")); }
		else if (W.Num() >= 3 && W[0] == TEXT("item")) Inventory.Add(uint32(FParse::HexNumber(*W[1])), FCString::Atoi(*W[2]));
		else if (W.Num() >= 2 && W[0] == TEXT("taken")) { if (const int32* I = FormToPlaced.Find(uint32(FParse::HexNumber(*W[1])))) if (!Taken.Contains(*I)) { Taken.Add(*I); HideTaken(*I); } }
		else if (W.Num() >= 2 && W[0] == TEXT("unlocked")) Unlocked.Add(uint32(FParse::HexNumber(*W[1])));
		else if (W.Num() >= 2 && W[0] == TEXT("harvested")) Harvested.Add(uint32(FParse::HexNumber(*W[1])));
		else if (W.Num() >= 3 && W[0] == TEXT("caught")) CaughtPick.Add(uint32(FParse::HexNumber(*W[1])), FCString::Atod(*W[2]));
		else if (W.Num() >= 2 && W[0] == TEXT("dead")) { const uint32 D = uint32(FParse::HexNumber(*W[1])); DeadRefs.Add(D); for (const TSharedPtr<FPoser>& P : Posers) if (P->Ref == D && !P->bDead) { P->Mind.Reset(); Die(*P); } }
		else if (W.Num() >= 3 && W[0] == TEXT("hands")) for (int32 h = 0; h < 2; ++h) ReadySpell(h, uint32(FParse::HexNumber(*W[1 + h])));
		else if (W.Num() >= 2 && W[0] == TEXT("shout")) ShoutFree = FPlatformTime::Seconds() + FCString::Atod(*W[1]);
		else if (W.Num() >= 3 && W[0] == TEXT("powerday")) PowerDay.Add(uint32(FParse::HexNumber(*W[1])), FCString::Atod(*W[2]));
	}
	UE_LOG(LogDovahWorld, Display, TEXT("quickload: %s; health %.1f, %d item kinds, %d taken, %d dead"), *File, Av[0], Inventory.Num(), Taken.Num(), DeadRefs.Num());
	// ponytail: things changed after the save (items taken, people killed) are not undone yet
}

// The player hits an actor (sword, arrow, spell): its health (NPC_ DNAM at the first hit), damage, then it fights back or
// runs (AIDT confidence), staggers; at 0 its ragdoll. ponytail: the exe's crime, stagger and combat rules are not read.
void ADovahWorld::Provoke(FPoser& T, const FString& Why, bool bCallHelp)
{
	if (!T.Mind) return;
	FMind& Mi = *T.Mind; FActorRec Npc, Race; if (const FRecordInfo* Rn = Game.Records.Find(Mi.Npc)) GameFiles::ActorRec(*Rn, Npc);
	if (const FRecordInfo* Rr = Game.Records.Find(Mi.Race)) GameFiles::ActorRec(*Rr, Race);
	FWeapon Nw; uint32 Wid = 0;
	const bool bArrows = Npc.Items.ContainsByPredicate([&](const TPair<uint32, int32>& It) { const FRecordInfo* Ri = Game.Records.Find(It.Key); return Ri && Ri->Sig == TEXT("AMMO"); });
	for (int32 Pass = bArrows ? 0 : 1; Pass < 2 && !Wid; ++Pass)                 // with arrows: its bow first, else its first weapon (ponytail: the exe picks by combat style, CSTY not read)
		for (const TPair<uint32, int32>& It : Npc.Items) if (FWeapon Cw; [&] { const FRecordInfo* Ri = Game.Records.Find(It.Key); return Ri && Ri->Sig == TEXT("WEAP") && GameFiles::Weapon(*Ri, Cw); }() && (Pass == 1 || Cw.AnimType == 7))
			if (!Wid || (Knob(TEXT("DK_BEST_WEAPON"), 1) != 0 && Cw.Damage > Nw.Damage)) { Wid = It.Key; Nw = Cw; } else if (Knob(TEXT("DK_BEST_WEAPON"), 1) == 0) break;   // the highest DNAM damage in that pass (OpenSky actor-resolution.md; ponytail: CSTY CSGD equipment score mults not applied, the style lives in DovahActors). DK_BEST_WEAPON=0: the first (old)
	Mi.bHostile = Npc.Confidence > 0; Mi.bFlee = !Mi.bHostile;                   // measured (QASmoke bandit, confidence set): 0 Cowardly flees at once; 1-4 fight on to 10% health
	// ponytail: Cautious (1) kept ~1000 off a far stronger player (3000 health) without fleeing; the game's own strength test is not known (not modelled)
	if (Wid && Mi.bHostile && !Nw.Model.IsEmpty()) { T.WeaponModel = TEXT("meshes\\") + Nw.Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(T.WeaponModel); }
	Mi.HandType = Wid ? Nw.AnimType : 0;
	const float Size = T.Lead ? T.Lead->GetComponentScale().X : 1.f;          // its height (race x ref scale)
	Mi.Reach = Size * (Wid ? CombatDistance * FMath::Max(0.1f, Nw.Reach) : (Race.Stats.IsValidIndex(16) ? Race.Stats[16] : CombatDistance));   // CK wiki: fCombatDistance x NPC scale x weapon Reach; unarmed: the race's Unarmed Reach (64-96: an arm)
	Mi.Damage = Wid ? Nw.Damage : (Race.Stats.IsValidIndex(15) ? Race.Stats[15] : 0.f);
	Mi.Stagger = Wid ? Nw.Stagger : 0.f;                                          // WEAP DNAM stagger: the player's stagger / recoil from its blows (PlayerStruck; ponytail: unarmed 0)
	Mi.Stamina = Mi.StaminaMax = Npc.Stamina; Mi.StaminaRegen = Race.Stats.IsValidIndex(14) ? Race.Stats[14] : 0; Mi.PowerCost = (AttackStaminaBase + (Wid ? Nw.Weight : 0.f) * AttackStaminaMult) * PowerStaminaMult;   // game bandit: 70, power with an iron sword 58
	Mi.ArrowProj = FProjectile(); Mi.BowDraw = -1;
	const FRecordInfo* BestAmmo = nullptr; float BestAd = -1;                     // a bow brings its best arrows (highest AMMO damage; DK_BEST_WEAPON=0: the first)
	if (Wid && Nw.AnimType == 7)
		for (const TPair<uint32, int32>& It : Npc.Items) if (const FRecordInfo* Ri = Game.Records.Find(It.Key); Ri && Ri->Sig == TEXT("AMMO"))
		{ FItem Am; GameFiles::Item(*Ri, Am); if (Am.Damage > BestAd) { BestAd = Am.Damage; BestAmmo = Ri; } if (Knob(TEXT("DK_BEST_WEAPON"), 1) == 0) break; }
	if (Wid && Nw.AnimType == 7)                                                  // a bow: those arrows -> shoots from afar
		for (const FRecordInfo* Ri : {BestAmmo}) if (Ri)
		{
			FItem Am; GameFiles::Item(*Ri, Am);
			if (const FRecordInfo* Rp = Game.Records.Find(Am.Projectile)) { GameFiles::Projectile(*Rp, Mi.ArrowProj); if (!Rp->Model.IsEmpty()) { Mi.ArrowModel = TEXT("meshes\\") + Rp->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(Mi.ArrowModel); } }
			Mi.ArrowDamage = Nw.Damage + Am.Damage; Mi.Reach = RangedDistance;      // stand-off: GMST fCombatRangedDistance (Skyrim's CSTY has no distance field)
			break;
		}
	Mi.CombatTick = 0; Mi.AttackWait = 0.5f; Mi.bSees = true; Mi.Unseen = 0;
	if (Quests && T.Ref)                                                               // OnCombatStateChanged(target, 1) (Actor Script); IsInCombat / GetCombatTarget read the same state
	{
		TMap<FString, FPapVal>& St = Quests->State.FindOrAdd(FPapObj{T.Ref, -1});
		if (St.FindRef(TEXT("combat")).AsInt() != 1) { St.Add(TEXT("combat"), FPapVal::Of(1)); St.Add(TEXT("combat_target"), FPapVal::Of(FPapObj{PlayerRef, -1})); Quests->Event(FPapObj{T.Ref, -1}, TEXT("OnCombatStateChanged"), {FPapVal::Of(FPapObj{PlayerRef, -1}), FPapVal::Of(1)}); }
	}
	if (T.Beh) { T.Beh->SetVar(T.Run, TEXT("iRightHandType"), GraphHand(Mi.HandType)); T.Beh->Event(T.Run, TEXT("WeapEquip")); }
	UE_LOG(LogDovahWorld, Display, TEXT("AI %s: %s -> %s (aggression %u, confidence %u, assistance %u); weapon %s, reach %.0f, damage %.1f; armor %.0f (hits x %.2f)"), *Mi.Name, *Why, Mi.bHostile ? TEXT("fights") : TEXT("runs"),
		Npc.Aggression, Npc.Confidence, Npc.Assistance, Wid ? *Game.Records.FindRef(Wid).Edid : TEXT("none (unarmed)"), Mi.Reach, Mi.Damage, T.Armor, ArmorCut(T.Armor));
	if (!bCallHelp || !T.Lead) return;
	const FVector At = T.Lead->GetComponentLocation();
	for (const TSharedPtr<FPoser>& P : Posers)                                   // helpers: AIDT Assistance 1+ helps RELA Lover..Friend; a helper calls its own helpers. Measured (Riverwood, player hits Hod):
	{                                                                              // Gerdur (Lover), Alvor (Friend, assistance 1), Hadvar (Alvor's Ally, 2591 off) join; Faendal (Gerdur's Acquaintance), guards, Sven don't; no bounty
		                                                                           // ponytail: within 2,048 units of the one helped, no line of sight, factions not used
		if (P.Get() == &T || !P->Mind || P->bDead || P->Mind->bHostile || P->Mind->bFlee || !P->Lead || FVector::Dist(P->Lead->GetComponentLocation(), At) > 2048 * GameXform::CM) continue;   // 2048: OpenSky combat-behavior.md join radius
		const int32* Rank = Rel.Find(uint64(P->Mind->Npc) << 32 | T.Mind->Npc);
		FActorRec Hn; if (const FRecordInfo* Rn = Game.Records.Find(P->Mind->Npc)) GameFiles::ActorRec(*Rn, Hn);
		if (Rank && Hn.Assistance >= 1 && *Rank <= 3) Provoke(*P, FString::Printf(TEXT("helps %s (relationship rank %d, assistance %u)"), *T.Mind->Name, *Rank, Hn.Assistance), true);
	}
}

float ADovahWorld::HitActor(FPoser& T, float Dmg, const TCHAR* By)
{
	const bool bSpell = FCString::Strcmp(By, TEXT("spell")) == 0;   // a spell: no weapon skill, sneak multiplier or armour (its school grew at the cast)
	const bool bBash = bBashSwing && FCString::Strcmp(By, TEXT("player")) == 0;   // a weapon bash: Block XP (the HitFrame), not the weapon skill
	if (T.Health < 0)
	{
		FActorRec Npc; if (const FRecordInfo* Rn = Game.Records.Find(T.Mind ? T.Mind->Npc : 0)) GameFiles::ActorRec(*Rn, Npc);
		T.Health = Npc.Health;                                             // NPC_ DNAM Health (the player's: 100 = race Starting Health 50 + ACBS offset 50; checked vs xEdit)
	}
	if (bTestFinish) { T.Health = FMath::Min(T.Health, 1.f); bTestFinish = false; }
	if (Weapon.Skill >= 0 && !bSpell && !bBash && T.Health > 0) UseSkill(Weapon.Skill, Weapon.Damage);   // weapon XP: the weapon's BASE damage, only on a target with health (OpenSky skill-advancement.md)
	const ADovahCharacter* Me = GetWorld()->GetFirstPlayerController() ? Cast<ADovahCharacter>(GetWorld()->GetFirstPlayerController()->GetPawn()) : nullptr;
	const bool bSneakHit = !bSpell && Me && Me->bSneak && (!T.Mind || !T.Mind->bHostile);   // sneak attack: a target that has not detected the attacker; one already fighting is never surprised (OpenSky melee-damage.md, UESP Skyrim:Sneak). ponytail: "not detected" = player sneaking + target not in combat; no detection system yet
	float SneakF = 0;   // the sneak factor, handed to StrikePerks (Mod Sneak Attack Mult perks)
	if (bSneakHit)
	{
		const bool bArrow = FCString::Strcmp(By, TEXT("arrow")) == 0;
		const float Mult = (bArrow ? 2.f : SneakMult[FMath::Clamp<int32>(Weapon.AnimType, 0, 9)]) * SneakAttackMult * Gf(TEXT("fCombatSneakAttackBonusMult"), 100) / 100.f;   // fCombatSneakAttackBonusMult read as a percent (OpenSky melee-damage.md); by AnimType: hand, 1H sword / dagger / axe / mace, greatsword, battleaxe + warhammer (GMST fCombatSneak*Mult); bow 2: no setting (OpenSky melee-damage.md, UESP: unproven)
		SneakF = Mult; if (!Quests) Dmg *= Mult;
		UseSkill(15, bArrow ? SneakSkillUse / 12.f : SneakSkillUse);           // Sneak XP: GMST fSneakAttackSkillUsageMelee; ranged = melee / 12 (UESP "12x as much", OpenSky melee-damage.md: unproven)
		Notice(GsText(TEXT("sSuccessfulSneakAttackMain"), TEXT("Sneak hit:")) + FString::Printf(TEXT(" %.1fX "), Mult) + GsText(TEXT("sSuccessfulSneakAttackEnd"), TEXT("damage")));   // "Sneak hit: 3.0X damage" (OpenSky melee-damage.md; ponytail: the perk-changed factor is not shown)
		UE_LOG(LogDovahWorld, Display, TEXT("player sneak attack for %.1fX damage"), Mult);
	}
	float Crit = 0;   // critical damage from WEAP CRDT + perks, added after armour (PapNatives::StrikePerks)
	if (Quests && !bSpell) Dmg = PapNatives::StrikePerks(*Quests, PlayerRef, WeaponBase, T.Ref, Dmg, SneakF, bBash ? 2 : FCString::Strcmp(By, TEXT("arrow")) == 0 ? 3 : bPowerSwing ? 1 : 0, Crit);   // both sides' weapon-hit perk entry points (DovahNatives.cpp)
	if (!bSpell) Dmg = Dmg * ArmorCut(Quests ? PapNatives::TargetArmorPerks(*Quests, PlayerRef, WeaponBase, T.Ref, T.Armor) : T.Armor) + Crit;   // its worn armor (Mod Target Damage Resistance 37), then the critical part
	if (Quests && T.Ref && Quests->State.FindOrAdd(FPapObj{T.Ref, -1}).FindRef(TEXT("ghost")).Truth()) return 0;   // Actor.SetGhost: a ghost takes no damage (Actor Script; unchecked)
	if (!bSpell && Me) Dmg *= NpcBlockCut(T, Me->GetActorLocation(), Weapon.Damage, bPowerSwing, Dmg);   // a blocking NPC (DovahActors.cpp)
	T.Health -= Dmg;
	T.HitDmg = Dmg; T.HitAt = GetWorld()->GetTimeSeconds(); T.HitKind = FCString::Strcmp(By, TEXT("arrow")) == 0 ? 1 : bSpell ? 2 : 0;   // the last hit: Die's push
	if (const APawn* HitPw = UGameplayStatics::GetPlayerPawn(this, 0)) T.HitFrom = HitPw->GetActorLocation();
	if (T.HitKind == 0 && T.Health > 0) HitKnock(T, Dmg, T.HitFrom);   // melee that does not kill: knockback / knockdown (DovahActors.cpp)
	if (Quests && T.Ref) Quests->Event(FPapObj{T.Ref, -1}, TEXT("OnHit"), {FPapVal::Of(FPapObj{PlayerRef, -1}), !bSpell && WeaponBase ? FPapVal::Of(FPapObj{WeaponBase, -1}) : FPapVal(), FPapVal(), FPapVal::Of(bPowerSwing && FCString::Strcmp(By, TEXT("player")) == 0), FPapVal::Of(bSneakHit), FPapVal::Of(bBash), FPapVal::Of(false)});   // OnHit(aggressor, source, projectile, power, sneak, bash, blocked) (ObjectReference Script; source = the WEAP for melee / arrows, None for spells; projectile None)
	const bool bKneel = Quests && T.Ref && Quests->State.FindOrAdd(FPapObj{T.Ref, -1}).FindRef(TEXT("isbleedingout")).Truth();   // an essential kneeling in bleedout: no assault, no fight back
	if (!bKneel && T.Mind && !T.Mind->bHostile && !T.Mind->bFlee) PlayerCrime(CrimeAssault, T.Ref, CellRecOf(T.Cell), 0);   // the first blow on an actor not hostile already (OpenSky crime.md)
	if (Quests && T.Ref && T.Mind && !T.Mind->bHostile) { FPapVal& Fh = Quests->State.FindOrAdd(FPapObj{T.Ref, -1}).FindOrAdd(TEXT("friendhit")); Fh = FPapVal::Of(Fh.AsInt() + 1); }   // GetFriendHit (288) counts blows while not hostile (DovahActors Ask)
	if (!bKneel && T.Mind && !T.Mind->bHostile && !T.Mind->bFlee) Provoke(T, TEXT("hit by the player"), true);   // fight back unless Cowardly (ponytail: the exe's crime / combat rules)
	// The weapon's enchantment on a landed blow or arrow (OpenSky item-enchantments.md): WEAP EITM -> ENCH; its charge is spent once before
	// the effects (PapNatives::UseCharge on the worn copy), a blow that cannot pay applies nothing (sMagicCastInsufficientItemCharge), cost 0 =
	// unmetered. The effects go through the spell path (SpellLands: resistance, Mod Spell Magnitude, area reaching others, script-side entries).
	// Knob DK_WEAPON_ENCH=0: no enchantment (old way). ponytail: a bow's enchantment is the one equipped when the arrow lands (not frozen at loose).
	if (Quests && !bSpell && !bBash && WeaponBase && T.Ref && Knob(TEXT("DK_WEAPON_ENCH"), 1) != 0)
		if (const FRecordInfo* Wr = Game.Records.Find(WeaponBase))
		{
			uint32 Ench = 0; GameFiles::ForSub(Wr->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("EITM") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); Ench = Game.Global(Wr->Plugin, V); } });
			if (const FRecordInfo* Er = Ench ? Game.Records.Find(Ench) : nullptr; Er && Er->Sig == TEXT("ENCH"))
			{
				int32 Cost = 0; GameFiles::ForSub(Er->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("ENIT") && L >= 4) FMemory::Memcpy(&Cost, P, 4); });   // ENIT +0 enchantment cost (unproven)
				FHand Eh; GameFiles::Spell(*Er, Eh.Spell);                           // ENCH has no SPIT: only its EFID / EFIT list is read (fire-and-forget, contact)
				for (FSpell::FEffect& E : Eh.Spell.Effects) E.Mgef = Game.Global(Er->Plugin, E.Mgef);
				Eh.Id = Ench; Eh.Name = Er->Edid; Eh.Spell.CastType = 0;
				const bool bPaid = Cost <= 0 || PapNatives::UseCharge(*Quests, PlayerRef, WeaponBase, float(Cost));
				if (!bPaid) Notice(GsText(TEXT("sMagicCastInsufficientItemCharge"), TEXT("Out of charge.")));
				else if (Eh.Spell.Effects.Num()) SpellLands(Eh, 1, &T, false, T.Body ? T.Body->GetComponentLocation() : T.HitFrom);
			}
		}
	// Stagger (OpenSky melee-combat.md): magnitude = source x block factor x mass factor; source = WEAP DNAM stagger, a weapon bash
	// x (1 + fStaggerBlockAttackMult x Block); an NPC's mass factor is 1. Staggers above fStaggerMin on an iStaggerAttackChance roll.
	// Measured (bandit, iron sword): normal hits 0 of 9 stagger, power hits 2 of 5: so only power attacks and bashes try (that measure
	// wins over OpenSky's reading, which tries every hit). Knob DK_STAGGER=0: the old way (every power hit staggers).
	if (T.Beh && (bPowerSwing || bBash) && FCString::Strcmp(By, TEXT("player")) == 0)
	{
		if (Knob(TEXT("DK_STAGGER"), 1) == 0) { if (bPowerSwing) T.Beh->Event(T.Run, TEXT("staggerStart")); }
		else
		{
			float Mag = bBash ? Weapon.Stagger * (1.f + Gf(TEXT("fStaggerBlockAttackMult"), -0.0001f) * SkillLv[3]) : Weapon.Stagger;
			if (const uint32 Ss[2] = {PlayerRef, T.Ref}; Quests && Knob(TEXT("DK_STAGGER_PERKS"), 1) != 0) Mag = PapNatives::PerkValue(*Quests, PlayerRef, 34, Mag, Ss);   // Mod Target Stagger (34, unproven), target bound
			StaggerRoll(*T.Beh, T.Run, Mag, TEXT("staggerStart"), TEXT("staggerMagnitude"));
		}
	}
	return Dmg;
}

// One stagger / recoil try: above fStaggerMin and under the iStaggerAttackChance (50) percent roll, the magnitude is written first,
// then the event raised, so the clip reads this hit's number (OpenSky melee-combat.md; defaults OpenSky's install reads). False: none.
bool ADovahWorld::StaggerRoll(const FHkBehavior& G, FHkBehavior::FRun& R, float Mag, const TCHAR* Event, const TCHAR* Var)
{
	if (Mag <= Gf(TEXT("fStaggerMin"), 0) || FMath::RandRange(0, 99) >= Gf(TEXT("iStaggerAttackChance"), 50)) return false;
	G.SetVar(R, Var, Mag);
	return G.Event(R, Event) > 0;
}

// An NPC's blow landed on the player (DovahActors.cpp, its HitFrame): the player tries a stagger first (the attacker's WEAP stagger x
// the player's mass factor fStaggerMassOffsetBase / (base + fStaggerPlayerMassMult - 1), x fStaggerBlockingMult (0) when blocked and not
// a power attack), else recoils (recoilMagnitude, recoilStart). A blocked swing may recoil its attacker: fStaggerBlockBase + fStaggerBlockMult
// x the player's Block, same roll (OpenSky melee-combat.md "Stagger", combat-behavior.md "Hit reactions"; defaults OpenSky's).
void ADovahWorld::PlayerStruck(FPoser& By, float WeaponStagger, bool bPower, bool bBlocked)
{
	// OnHit(aggressor, source, projectile, power, sneak, bash, blocked) on the player's scripts (ObjectReference Script; source None: the
	// NPC's WEAP is not kept on its poser). DK_PLAYER_ONHIT=0: none (old).
	if (Quests && Knob(TEXT("DK_PLAYER_ONHIT"), 1) != 0) Quests->Event(FPapObj{PlayerRef, -1}, TEXT("OnHit"), {FPapVal::Of(FPapObj{By.Ref, -1}), FPapVal(), FPapVal(), FPapVal::Of(bPower), FPapVal::Of(false), FPapVal::Of(false), FPapVal::Of(bBlocked)});
	// Reflect Damage on the player (AV ReflectDamage: Reflect Blows, Ebony Mail): that percent chance sends the blow (after armour / block)
	// back to the attacker; the player still takes it (OpenSky melee-damage.md). DK_REFLECT=0: off.
	if (FPapVal Rv; Quests && PlayerBody && PlayerBody->HitDmg > 0 && !By.bDead && Knob(TEXT("DK_REFLECT"), 1) != 0)
		if (float W = 0; Quests->Native(TEXT("actor.getactorvalue"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FString(TEXT("ReflectDamage")))}, Rv, W) && FMath::FRandRange(0.f, 100.f) < Rv.AsFloat())
		{
			if (By.Health < 0 && By.Mind) { FActorRec Npc; if (const FRecordInfo* Rn = Game.Records.Find(By.Mind->Npc)) GameFiles::ActorRec(*Rn, Npc); By.Health = Npc.Health; }   // as HitActor: NPC_ DNAM at the first hit
			By.Health -= PlayerBody->HitDmg; UE_LOG(LogDovahWorld, Display, TEXT("reflect: %.1f back to the attacker (health %.1f)"), PlayerBody->HitDmg, By.Health);
			if (By.Health <= 0) Die(By);   // the mind is NOT reset here: DovahActors still uses it after this call (dead posers are skipped by bDead)
		}
	// Armour XP, the slot roll (OpenSky skill-advancement.md "Armor: the slot roll", UESP Heavy Armor talk): count worn light / heavy
	// pieces (keywords ArmorLight / ArmorHeavy; a cuirass ArmorCuirass x2; shields ArmorShield and 0-rating DNAM pieces skipped), roll 0..5:
	// below light = Light Armor, below light + heavy = Heavy Armor, else nothing; XP = the blow's damage. Knob DK_ARMOR_XP=0: off.
	// ponytail: the blow after armour and block (PlayerBody->HitDmg), not the raw one; the start outfit counts only after an armour change.
	if (TArray<uint32> Worn; PlayerBody && PlayerBody->HitDmg > 0 && Knob(TEXT("DK_ARMOR_XP"), 1) != 0 && PlayerWorn(Worn))
	{
		int32 Light = 0, Heavy = 0;
		for (const uint32 A : Worn)
		{
			const FRecordInfo* B = Game.Records.Find(A); if (!B) continue;
			bool bL = false, bH = false, bBody = false, bShield = false; int32 Rating = 0;
			GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("DNAM") && L >= 4) FMemory::Memcpy(&Rating, P, 4);
				if (S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) { uint32 V; FMemory::Memcpy(&V, P + o, 4); const FString E = Game.Records.FindRef(Game.Global(B->Plugin, V)).Edid; bL |= E == TEXT("ArmorLight"); bH |= E == TEXT("ArmorHeavy"); bBody |= E == TEXT("ArmorCuirass"); bShield |= E == TEXT("ArmorShield"); }
			});
			if (bShield || Rating == 0) continue;
			if (bH) Heavy += bBody ? 2 : 1; else if (bL) Light += bBody ? 2 : 1;
		}
		static int32 Sk[2] = {-1, -1};   // Light Armor, Heavy Armor skill indexes by the AVIF editor ids
		if (Sk[0] < 0) for (int32 k = 0; k < 18; ++k) { const FString E = Game.Records.FindRef(0x44C + k).Edid; if (E == TEXT("AVLightArmor")) Sk[0] = k + 6; if (E == TEXT("AVHeavyArmor")) Sk[1] = k + 6; }
		const int32 Roll = FMath::RandRange(0, 5);
		if (Roll < Light) UseSkill(Sk[0], PlayerBody->HitDmg); else if (Roll < Light + Heavy) UseSkill(Sk[1], PlayerBody->HitDmg);
	}
	if (!PlayerBody || !PlayerBody->Beh || Knob(TEXT("DK_STAGGER"), 1) == 0) return;
	const FHkBehavior& G = *PlayerBody->Beh; FHkBehavior::FRun& R = PlayerBody->Run;
	const float Base = Gf(TEXT("fStaggerMassOffsetBase"), 2.1f), Mass = Gf(TEXT("fStaggerPlayerMassMult"), 2.5f);
	float Mag = WeaponStagger * (bBlocked && !bPower ? Gf(TEXT("fStaggerBlockingMult"), 0) : 1.f) * Base / (Base + Mass - 1);
	if (const uint32 Ss[2] = {PlayerRef, By.Ref}; Quests && Knob(TEXT("DK_STAGGER_PERKS"), 1) != 0) Mag = PapNatives::PerkValue(*Quests, PlayerRef, 33, Mag, Ss);   // Mod Incoming Stagger (33, unproven), attacker bound
	if (StaggerRoll(G, R, Mag, TEXT("staggerStart"), TEXT("staggerMagnitude"))) { AttackPhase = 0; bComboQueued = bPressWait = false; UE_LOG(LogDovahWorld, Display, TEXT("player staggered (magnitude %.3f)"), Mag); }   // a stagger takes the swing away
	else if (!bBlocked) { G.SetVar(R, TEXT("recoilMagnitude"), Mag); G.Event(R, TEXT("recoilStart")); }   // ponytail: recoilLargeStart never raised (no source says which magnitude picks it)
	if (bBlocked && By.Beh && StaggerRoll(*By.Beh, By.Run, Gf(TEXT("fStaggerBlockBase"), 0.001f) + Gf(TEXT("fStaggerBlockMult"), 0.005f) * SkillLv[3], TEXT("recoilStart"), TEXT("recoilMagnitude")))
		UE_LOG(LogDovahWorld, Display, TEXT("player's block recoils %s"), By.Mind ? *By.Mind->Name : TEXT("the attacker"));
}

void ADovahWorld::Shoot(const FVector& From, const FVector& Dir, const FProjectile& Pj, const FString& Model, float Dmg, bool bAtPlayer)
{
	if (Pj.Speed <= 0) return;
	{ int32 Flying = 0; for (const FArrow& X : Arrows) Flying += X.bStuck ? 0 : 1;   // at most 12 in flight: the oldest flying one goes (OpenSky projectiles.md, its own cap)
	  for (FArrow& X : Arrows) if (Flying >= 12 && !X.bStuck && X.Range > 0) { X.Range = 0; --Flying; } }   // range 0: the arrow tick drops it (no removal here: Shoot may run inside that loop)
	FArrow A; A.Pos = From; A.Vel = Dir * Pj.Speed * GameXform::CM; A.Gravity = Pj.Gravity; A.Range = FMath::Min(Pj.Range, Gf(TEXT("fVisibleNavmeshMoveDist"), 4096)); A.Dmg = Dmg; A.bAtPlayer = bAtPlayer;   // path length past which a shot ends: the shorter of PROJ range and fVisibleNavmeshMoveDist (UESP default, OpenSky projectiles.md; vanilla arrows: 60000)
	if (Pj.Lifetime > 0 && Knob(TEXT("DK_PROJ_LIFE"), 1) != 0) A.Range = FMath::Min(A.Range, Pj.Speed * Pj.Lifetime);   // PROJ lifetime ends the shot (OpenSky projectiles.md); ponytail: as path length at launch speed (no age kept); knob DK_PROJ_LIFE=0: off
	if (UStaticMesh* M = Meshes.FindRef(Model))
	{
		A.Draw = NewObject<UStaticMeshComponent>(this); KeepAlive.Add(A.Draw); A.Draw->SetStaticMesh(M); A.Draw->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		A.Draw->SetupAttachment(GetRootComponent()); A.Draw->SetAbsolute(true, true, true); A.Draw->RegisterComponent();
	}
	Arrows.Add(A);
	if (!bAtPlayer) UE_LOG(LogDovahWorld, Display, TEXT("player shoots %s at %.0f game units/s"), *AmmoName, Pj.Speed);
}

// Skill use: XP = AVSK Use Mult x base + Offset Mult; the skill goes up when XP reaches Improve Mult x level ^ fSkillUseCurve + Improve Offset;
// each skill up gives the new skill level as character XP; a level up needs fXPLevelUpBase + level x fXPLevelUpMult.
// ponytail: these formulas are the exe's (UESP), not in the data: unchecked until the real-game check.
void ADovahWorld::UseSkill(int32 AvIndex, float Base)
{
	const int32 k = AvIndex - 6;                                                    // actor values 6..23 = the 18 skills (One-Handed first) = AVIF 0x44C + k
	if (k < 0 || k >= 18 || SkillLv[k] >= 100) return;
	const FSkill& S = SkillOf[k];
	const float Gain = S.UseMult * Base + S.OffsetMult; { const uint32 Sub[2] = {PlayerRef, 0x44Cu + uint32(k)}; SkillXp[k] += Quests ? PapNatives::PerkValue(*Quests, PlayerRef, 22, Gain, Sub) : Gain; }   // Mod Skill Use (22, unproven; tab 1 = the skill AVIF 0x44C + k, conditions 681 / 692) - Rested, Lover's Comfort, stones
	for (float Need = S.ImproveMult * FMath::Pow(SkillLv[k], SkillCurve) + S.ImproveOffset; Need > 0 && SkillXp[k] >= Need && SkillLv[k] < 100; Need = S.ImproveMult * FMath::Pow(SkillLv[k], SkillCurve) + S.ImproveOffset)
	{
		SkillXp[k] -= Need; SkillLv[k] += 1; LevelXp += SkillLv[k];
		Notice(FString(GsText(TEXT("sSkillIncreased"), TEXT("%s is now %i"))).Replace(TEXT("%s"), *NameOf(0x44C + k)).Replace(TEXT("%i"), *FString::FromInt(int32(SkillLv[k]))));   // "%s is now %i" (OpenSky skill-advancement.md)
		UE_LOG(LogDovahWorld, Display, TEXT("player skill %s up to %.0f (needed %.1f XP); character XP %.0f of %.0f"), *Game.Records.FindRef(0x44C + k).Edid.Mid(2), SkillLv[k], Need, LevelXp, LevelBase + Level * LevelMult);
		if (Quests && Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { FQuestRun::FStory E; E.Code = TEXT("SKIL"); E.R1 = PlayerRef; E.V1 = float(k + 6); Quests->StoryEvent(E); }   // story manager Skill Increase (V1 = actor value; OpenSky story-manager.md); knob DK_STORY_PLAY=0: no story events from play
		while (LevelXp >= LevelBase + Level * LevelMult) { LevelXp -= LevelBase + Level * LevelMult; ++Level; Notice(GsText(TEXT("sLevelUpAvailable"), TEXT("Level up ready"))); UE_LOG(LogDovahWorld, Display, TEXT("player level up: level %d"), Level); if (Quests && Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { FQuestRun::FStory E; E.Code = TEXT("LEVL"); E.R1 = PlayerRef; E.V1 = float(Level); Quests->StoryEvent(E); } }   // ponytail: no level-up menu (health / magicka / stamina pick) yet
	}
	if (bTestLog) UE_LOG(LogDovahWorld, Display, TEXT("player skill %s: +%.1f XP (%.1f x %.1f + %.1f), now %.1f at level %.0f"), *Game.Records.FindRef(0x44C + k).Edid.Mid(2), S.UseMult * Base + S.OffsetMult, S.UseMult, Base, S.OffsetMult, SkillXp[k], SkillLv[k]);
}

// Blocking with a weapon, the attacker in front: MEASURED in the game (devbench 2026-11-04, bandit's 7.0 hit, the player's iron
// sword): Block 0 / 20 / 50 / 100 -> 4.76 / 4.72 / 4.66 / 4.55 = 32% + 0.03% a skill point off, at most fBlockMax. The data's
// fBlockWeaponBase 0.3 / fBlockWeaponScaling 0.2 / fBlockSkillMult 2 don't give these alone (0.3 + 0.2 x skill/100 = 30..50%): how
// the exe mixes them is unchecked. Unchecked too: shields, power attacks (fBlockPowerAttackMult 0.66), the front arc (here 60 degrees).
// Block (OpenSky melee-damage.md, UESP Skyrim:Block): weapon fBlockWeaponBase + fBlockWeaponScaling x the ATTACKER's weapon base damage
// x (1 + Block skill x fBlockSkillMult / 100) / 100; shield fShieldBaseFactor + fShieldScalingFactor x shield base armour x same / 100;
// x fBlockPowerAttackMult on a power attack; at most fBlockMax. Old devbench fit 0.32 + 0.0003 x skill: iron sword (7) at Block 15 -> 0.318 here.
// Block XP: the damage the block took x 2 with a shield / 1 with a weapon (fBlockSkillUseMult / fWeaponBlockSkillUseMult, not in Skyrim.esm:
// CK wiki / UESP values via OpenSky skill-advancement.md, unproven).
float ADovahWorld::BlockCut(const ACharacter* Me, const FVector& ToAttacker, float WeaponDamage, bool bPower, float Hit)
{
	const ADovahCharacter* Pc = Cast<ADovahCharacter>(Me);
	if (!Pc || !Pc->bBlock || !Pc->bDrawn || Hands[0].Id || FVector::DotProduct(Pc->GetActorForwardVector().GetSafeNormal2D(), ToAttacker.GetSafeNormal2D()) < 0.5f) return 1.f;
	const float Shield = 0;                                                       // ponytail: the shield's base armour rating; nobody equips a shield yet (left hand not built), so the weapon branch runs
	const float Skill = 1.f + SkillLv[3] * BlockSkillMult / 100.f;               // SkillLv[3] = Block (AVIF order from OneHanded)
	float F = Shield > 0 ? ShieldBase + ShieldScaling * Shield * Skill / 100.f : BlockWeaponBase + BlockWeaponScaling * WeaponDamage * Skill / 100.f;
	F = FMath::Min(BlockMax, bPower ? F * BlockPowerMult : F);
	if (Quests) F = FMath::Min(BlockMax, F * PapNatives::BlockFortify(*Quests, PlayerRef));   // Block Modifier / Block Power Modifier (DovahNatives.cpp)
	if (Hit > 0) UseSkill(9, Hit * F * (Shield > 0 ? 2.f : 1.f));               // actor value 9 = Block
	if (Hit > 0) { Av[2] = FMath::Max(0.f, Av[2] - Gf(TEXT("fStaminaBlockBase"), 0) - Gf(TEXT("fStaminaBlockDmgMult"), 0.25f) * Hit); SinceUse[2] = 0; }   // a blocked blow costs stamina (OpenSky actor-value-store.md; defaults OpenSky's install reads); NPC blockers: DovahActors
	return 1.f - F;
}


// ---- Spells (OpenSky spellcasting.md, spell-delivery.md; UESP Magic Overview, Magicka). Bits, enums and layouts are xEdit's
// (wbDefinitionsTES5.pas SPEL SPIT, MGEF DATA, BOOK DATA, SHOU SNAM; wbDefinitionsCommon.pas MGEF SNDD kinds): proven.
// A hand holds a spell: the left takes the block button, the right the attack button. Fire and forget: the press charges for the
// SPIT charge time, the release checks and takes the cost, the spell leaves on the throw clip's <hand>_SpellFire_Event (0.4 s
// fallback: OpenSky's); an early release casts nothing. Concentration: cost x delta, effects at the start and each whole second,
// the SPIT cast duration is a minimum. Dual cast: the same spell in both hands within 0.25 s (OpenSky's pick) and a perk passing
// Can Dual Cast Spell (75): cost x fMagicDualCastingCostMult, magnitude / duration x fMagicDualCastingEffectivenessBase where the
// MGEF says Power Affects Magnitude / Duration, unless SPIT No Dual Cast Modification. Cost: x (1 - (skill x
// fMagicCasterPCSkillCostBase) ^ fMagicPCSkillCostScale) (UESP "Spell Cost"), then Mod Spell Cost (38).
enum : uint32 { SpitIgnoreLos = 1u << 19, SpitNoDualMod = 1u << 23, MgefHostile = 1u << 0, MgefBad = 1u << 2, MgefPowerMag = 1u << 21, MgefPowerDur = 1u << 22 };
enum : uint32 { TypeSpell = 0, TypeGreaterPower = 2, CastConc = 2, DelSelf = 0, DelTouch = 1, DelAimed = 2, DelActor = 3, DelLocation = 4 };
enum : uint32 { SndCharge = 1, SndReady = 2, SndRelease = 3, SndLoop = 4, SndHit = 5 };

void ADovahWorld::SendPlayer(const TCHAR* E) { for (TArray<TPair<FString, float>>* Q : {&PlayerEvents, &FirstEvents}) { Q->RemoveAll([E](const TPair<FString, float>& P) { return P.Key == E; }); Q->Add({E, 0.f}); } }   // both graphs, sent each tick until taken (PlayerMove)
void ADovahWorld::HandSound(const FMagicEffect& M, uint32 Kind, const FVector& At)   // a one-shot SNDD sound of that kind
{
	for (const TPair<uint32, uint32>& Sd : M.Sounds) if (Sd.Key == Kind) { bool bLoop = false; if (UAudioComponent* Ac = MakeSound(Sd.Value, At, bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(At); Ac->RegisterComponent(); Ac->Play(); } }
}

TArray<uint32> ADovahWorld::KnownSpells()                                        // the spellbook: NPC_ + race SPLO, Flames + Healing, the scripts' AddSpell / RemoveSpell and tomes read (Has)
{
	TArray<uint32> L; FActorRec Me, Rc;
	if (const FRecordInfo* R7 = Game.Records.Find(7)) GameFiles::ActorRec(*R7, Me);
	if (const FRecordInfo* Rr = Game.Records.Find(PlayerRace ? PlayerRace : Me.Race)) GameFiles::ActorRec(*Rr, Rc);
	for (const TArray<uint32>* Sl : {&Me.Spells, &Rc.Spells}) for (uint32 S : *Sl) L.AddUnique(S);
	for (const TCHAR* E : {TEXT("Flames"), TEXT("Healing")}) if (const uint32 S = FindEdid(Game, TEXT("SPEL"), E)) L.AddUnique(S);   // UESP: every player knows them (the intro quest's script gives them; OpenSky names them by editor id)
	if (Quests) if (const TMap<uint32, int8>* H = Quests->Has.Find(PlayerRef)) for (const TPair<uint32, int8>& It : *H) if (Game.Records.FindRef(It.Key).Sig == TEXT("SPEL")) { if (It.Value > 0) L.AddUnique(It.Key); else L.Remove(It.Key); }
	return L.FilterByPredicate([this](uint32 S) { return Game.Records.FindRef(S).Sig == TEXT("SPEL"); });   // SPLO lists shouts too
}
void ADovahWorld::LearnSpell(uint32 S)
{
	if (!S || !Quests || KnownSpells().Contains(S)) return;
	Quests->Has.FindOrAdd(PlayerRef).Add(S, 1);
	Notice(FString::Printf(TEXT("%s %s"), *GsText(TEXT("sLearnedSpell"), TEXT("Learned spell:")), *NameOf(S)));   // GMST name unproven: English stand-in
}

bool ADovahWorld::LoadHand(FHand& H, uint32 Id)                                  // the spell and its costliest effect (school, art, sounds, projectile)
{
	H = FHand(); const FRecordInfo* R = Game.Records.Find(Id);
	if (!R || R->Sig != TEXT("SPEL") || !GameFiles::Spell(*R, H.Spell) || H.Spell.Effects.IsEmpty()) return false;
	H.Id = Id; H.Name = R->Edid; float Most = -1;
	for (const FSpell::FEffect& E : H.Spell.Effects)
		if (FMagicEffect M; Game.Records.Contains(E.Mgef) && GameFiles::MagicEffect(Game.Records[E.Mgef], M))
			if (const float C = M.BaseCost * FMath::Max(1.f, E.Magnitude) * FMath::Max(1u, E.Duration); C > Most) { Most = C; H.Effect = M; }   // ponytail: base x magnitude x duration ranks them (the exe's cost curve not applied)
	if (const FRecordInfo* Pj = Game.Records.Find(H.Effect.Projectile)) { GameFiles::Projectile(*Pj, H.Proj); if (!Pj->Model.IsEmpty()) H.ProjModel = TEXT("meshes\\") + Pj->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); }
	if (const FRecordInfo* X = H.Proj.Explosion ? Game.Records.Find(H.Proj.Explosion) : nullptr; X && !X->Model.IsEmpty()) StartModel(TEXT("meshes\\") + X->Model.ToLower().Replace(TEXT("/"), TEXT("\\")));   // preload the blast model
	return true;
}
static int32 HandsOf(const FGameData& G, const FRecordInfo& R);                 // the hands an item holds (equipment, end of file)
bool ADovahWorld::ReadySpell(int32 h, uint32 Id)                                 // 0 clears the hand; false: not a hand spell (powers go on the shout key, abilities are carried)
{
	if (h < 0 || h > 1) return false;
	if (!Id) { Hands[h] = FHand(); return true; }
	FHand H; if (!LoadHand(H, Id) || H.Spell.Type != TypeSpell) { UE_LOG(LogDovahWorld, Display, TEXT("spell %s: not hand-equippable (type %u)"), *Game.Records.FindRef(Id).Edid, H.Spell.Type); return false; }   // ponytail: the ETYP / EQUP hand rule is not walked: any type-0 spell fits either hand
	Hands[h] = MoveTemp(H);
	for (uint32 E : PlayerEquipped()) if (const FRecordInfo* Eb = Game.Records.Find(E); Eb && (HandsOf(Game, *Eb) & (h ? 1 : 2))) UnequipItem(E);   // readying a spell takes off the weapon / shield in that hand (OpenSky inventory-equipment.md)
	if (h == 1 || !Hands[1].Id)                                                  // one casting art: the right hand's, else the left's (ponytail: HandFx draws one)
	{
		const FRecordInfo* Art = Game.Records.Find(Hands[h].Effect.CastingArt);
		CastArtModel = Art && !Art->Model.IsEmpty() ? TEXT("meshes\\") + Art->Model.ToLower().Replace(TEXT("/"), TEXT("\\")) : FString(); SprayModel = Hands[h].ProjModel;
		if (!CastArtModel.IsEmpty()) StartModel(CastArtModel);
		if (!SprayModel.IsEmpty()) StartModel(SprayModel);
	}
	const FHand& Hd = Hands[h];
	UE_LOG(LogDovahWorld, Display, TEXT("player %s hand: spell %s (%s), cost %u (%.1f after skill / perks), cast type %u, delivery %u, charge %.2f s; effect %s on actor value %d; projectile %s speed %.0f"),
		h ? TEXT("right") : TEXT("left"), *Hd.Name, KnownSpells().Contains(Id) ? TEXT("known") : TEXT("not in the spellbook"), Hd.Spell.Cost, SpellCost(Hd), Hd.Spell.CastType, Hd.Spell.Delivery, Hd.Spell.ChargeTime,
		*Game.Records.FindRef(Hd.Spell.Effects[0].Mgef).Edid, Hd.Effect.ActorValue, *Game.Records.FindRef(Hd.Effect.Projectile).Edid, Hd.Proj.Speed);
	return true;
}
float ADovahWorld::SpellCost(const FHand& H)
{
	const int32 k = H.Effect.Skill - 6; const float Skill = k >= 0 && k < 18 ? SkillLv[k] : 0;
	float C = H.Spell.Cost * (1.f - FMath::Pow(FMath::Clamp(Skill * Gf(TEXT("fMagicCasterPCSkillCostBase"), 0.0025f), 0.f, 1.f), Gf(TEXT("fMagicPCSkillCostScale"), 0.65f)));
	if (Quests) { const uint32 Sub[3] = {PlayerRef, H.Id, 0}; C = PapNatives::PerkValue(*Quests, PlayerRef, 38, C, Sub); }   // Mod Spell Cost (38: OpenSky perk-entry-points.md)
	return FMath::Max(0.f, C);
}

ADovahWorld::FPoser* ADovahWorld::AimedActor(ADovahCharacter* Pc, float Dist, FVector& At)   // the first living actor's capsule on the view ray within Dist cm; a wall nearer hides it; At: where the ray ends
{
	const FVector From = Pc->Arm->GetComponentLocation(), Dir = Pc->GetControlRotation().Vector();
	FHitResult Wh; FCollisionQueryParams Q; Q.AddIgnoredActor(Pc);
	float Best = GetWorld()->LineTraceSingleByChannel(Wh, From, From + Dir * Dist, ECC_WorldStatic, Q) ? Wh.Distance : Dist; At = From + Dir * Best;
	FPoser* Out = nullptr;
	for (const TSharedPtr<FPoser>& P : Posers)
	{
		if (P->bPlayer || P->bDead || !P->Body || (PlayerMount && P->Ref == PlayerMount)) continue;
		const float Rr = P->Body->GetScaledCapsuleRadius(); const FVector C = P->Body->GetComponentLocation(), Up(0, 0, P->Body->GetScaledCapsuleHalfHeight() - Rr);
		FVector N, Nc; FMath::SegmentDistToSegmentSafe(From, From + Dir * Dist, C - Up, C + Up, N, Nc);
		if (const float Along = FVector::Dist(From, N); FVector::Dist(N, Nc) < Rr && Along < Best) { Best = Along; Out = P.Get(); At = N; }
	}
	return Out;
}

// Restoration XP (OpenSky skill-advancement.md "Restoration", UESP Leveling): a healing effect (beneficial Value Modifier / Dual on
// Health with a skill) earns the health it really restored x the MGEF skill usage mult, and nothing for its magicka cost; every other
// effect earns the spell's base cost x its own usage mult, once per school (CastXp). Knob DK_SPELL_XP=0: the old rule (cost paid, one school).
static bool IsHeal(const FMagicEffect& M) { return !(M.Flags & MgefBad) && (M.Archetype == 0 || M.Archetype == 5) && M.ActorValue == 24 && M.Skill >= 6 && M.Skill < 24 && Knob(TEXT("DK_SPELL_XP"), 1) != 0; }
void ADovahWorld::HealXp(const FMagicEffect& M, float Healed) { if (Healed > 0) UseSkill(M.Skill, Healed * M.SkillUsageMult); }
void ADovahWorld::CastXp(const FHand& H, float Paid)
{
	if (Knob(TEXT("DK_SPELL_XP"), 1) == 0) { UseSkill(H.Effect.Skill, Paid); return; }
	TArray<int32> Done;
	for (const FSpell::FEffect& E : H.Spell.Effects)
	{
		FMagicEffect M; const FRecordInfo* I = Game.Records.Find(E.Mgef); if (!I || !GameFiles::MagicEffect(*I, M) || IsHeal(M) || Done.Contains(M.Skill)) continue;
		Done.Add(M.Skill); UseSkill(M.Skill, Paid * M.SkillUsageMult);
	}
}

// One effect on one actor (T null = the player). World side: Value Modifier (0) and Dual Value Modifier (5) on health, magicka,
// stamina (an NPC: health only), Detrimental = down; a hostile effect angers through HitActor. Every other archetype is only logged
// (the other archetypes start as script-side active effects in SpellLands: PapNatives::CastSpellFx).
void ADovahWorld::EffectOn(FPoser* T, const FMagicEffect& M, float Mag, TArray<FString>& Said)
{
	const bool bBad = (M.Flags & MgefBad) != 0; bool bDone = false;
	auto One = [&](int32 AvI, float V)
	{
		const int32 k = AvI - 24; if (k < 0 || k > 2 || V <= 0 || (T && k != 0)) return;
		bDone = true;
		if (!T) { const float Was = Av[k]; Av[k] = FMath::Clamp(Av[k] + (bBad ? -V : V), 0.f, AvMax[k]); if (k == 0 && IsHeal(M)) HealXp(M, Av[0] - Was); return; }
		if (bBad)
		{
			HitActor(*T, V, TEXT("spell"));
			if (T->Health <= 0 && !T->bDead)
			{
				// A spell kill of the last enemy rolls the kill cam as a bow kill does (OpenSky kill-cam.md: spells too). Knob DK_SPELL_KILLCAM=0: none.
				ADovahCharacter* Pc = GetWorld()->GetFirstPlayerController() ? Cast<ADovahCharacter>(GetWorld()->GetFirstPlayerController()->GetPawn()) : nullptr;
				const bool bCam = Pc && Knob(TEXT("DK_SPELL_KILLCAM"), 1) != 0 && KillCamOn() && LastEnemy(*T) && FMath::FRand() < Gf(TEXT("fKillCamBaseOdds"), 1) * Knob(TEXT("DK_KILLCAM_ODDS"), 1);
				Die(*T); if (T->bDead) T->Mind.Reset();   // bleedout keeps the mind
				if (bCam && T->bDead) StartKillCam(Pc, *T, 1.5f, FMath::Clamp(Knob(TEXT("DK_KILLCAM_SLOW"), 0.3f), 0.01f, 1.f));
			}
			return;
		}
		FActorRec Npc; if (const FRecordInfo* Rn = Game.Records.Find(T->Mind ? T->Mind->Npc : 0)) GameFiles::ActorRec(*Rn, Npc);
		const float Was = T->Health < 0 ? float(Npc.Health) : T->Health;
		T->Health = FMath::Min(Was + V, float(Npc.Health)); if (IsHeal(M)) HealXp(M, T->Health - Was);
	};
	if (M.Archetype == 0 || M.Archetype == 5) { One(M.ActorValue, Mag); if (M.Archetype == 5) One(M.SecondAv, Mag * M.SecondWeight); }
	if (!bDone && T && (M.Flags & MgefHostile)) HitActor(*T, 0, TEXT("spell"));   // a hostile effect angers even when it moves nothing here
	const FVector At = T && T->Body ? T->Body->GetComponentLocation() : PlayerBody && PlayerBody->Lead ? PlayerBody->Lead->GetComponentLocation() : FVector::ZeroVector;
	HandSound(M, SndHit, At);
	Said.Add(FString::Printf(TEXT("%s %.1f (archetype %u, actor value %d%s)"), T ? (T->Mind ? *T->Mind->Name : TEXT("an actor")) : TEXT("player"), Mag, M.Archetype, M.ActorValue, bDone ? TEXT("") : TEXT(": carried only")));
}

// A landing: the struck actor takes every entry; bystanders within an entry's own EFIT area (feet x DK_FOOT game units, 128/6:
// OpenSky's pick, no source gives the foot) take that entry, a wall between hiding them unless SPIT Area Effect Ignores LOS; the
// caster is never caught; a self cast with an area reaches those around it. Timed value entries tick once a second (TickTimedFx).
void ADovahWorld::SpellLands(const FHand& H, float Mult, FPoser* Hit, bool bSelf, const FVector& At)
{
	const float Foot = Knob(TEXT("DK_FOOT"), 128.f / 6) * GameXform::CM; const bool bMods = !(H.Spell.Flags & SpitNoDualMod);
	TArray<FString> Said;
	for (int32 Ei = 0; Ei < H.Spell.Effects.Num(); ++Ei)
	{
		const FSpell::FEffect& E = H.Spell.Effects[Ei];
		FMagicEffect M; const FRecordInfo* I = Game.Records.Find(E.Mgef); if (!I || !GameFiles::MagicEffect(*I, M)) continue;
		// Lasting effects (OpenSky magic.md, soul-trap.md): the world moves only health / magicka / stamina (Value Modifier 0, Dual 5); every other
		// entry (Soul Trap, Invisibility, Paralysis, fortify / resist, cloaks ...) starts as an active effect in the script runtime with its own
		// duration (DovahNatives CastSpell, TickEffects). Knob DK_SPELL_EFFECTS=0: logged only (the old way).
		const bool bToScripts = Quests && Ei < 32 && (H.Spell.CastType != CastConc || Knob(TEXT("DK_CONC_FX"), 1) != 0) && Knob(TEXT("DK_SPELL_EFFECTS"), 1) != 0 && !((M.Archetype == 0 || M.Archetype == 5) && M.ActorValue >= 24 && M.ActorValue <= 26);
		float Mag = E.Magnitude * (bMods && (M.Flags & MgefPowerMag) ? Mult : 1.f); const float Dur = E.Duration * (bMods && (M.Flags & MgefPowerDur) ? Mult : 1.f);
		// A timed value entry (health / magicka / stamina, duration over 1 s): the first second lands now, the rest once a second in
		// TickTimedFx (OpenSky magic.md: an active effect over its duration). Knob DK_TIMED_FX=0: all at once (magnitude x duration, the old way).
		const bool bTimed = Dur > 1 && H.Spell.CastType != CastConc && !bToScripts && (M.Archetype == 0 || M.Archetype == 5) && Knob(TEXT("DK_TIMED_FX"), 1) != 0;
		if (Dur > 0 && H.Spell.CastType != CastConc && !bTimed) Mag *= Dur;
		auto On = [&](FPoser* T) { const uint32 Sub[3] = {PlayerRef, H.Id, T ? T->Ref : PlayerRef}; const float V = Quests ? PapNatives::PerkValue(*Quests, PlayerRef, 29, Mag, Sub) * PapNatives::SpellResist(*Quests, E.Mgef, H.Id, T ? T->Ref : PlayerRef) : Mag; EffectOn(T, M, V, Said);
			if (bTimed) { FTimedFx F; F.Mgef = E.Mgef; F.PerSec = V; F.Ticks = FMath::RoundToInt(Dur) - 1; F.bPlayer = !T; for (const TSharedPtr<FPoser>& P : Posers) if (P.Get() == T) F.Who = P; TimedFx.Add(F); }
			bool bRunning = false;   // a held spell starts its script-side entry once per target, ended by TickCasting's Stop (actor.dispelspell)
			if (bToScripts && H.Spell.CastType == CastConc) { const uint32 Tg = T ? T->Ref : PlayerRef; for (const TPair<FPapObj, FQuestRun::FEffect>& Fe : Quests->Effects) bRunning |= Fe.Value.Target == Tg && Fe.Value.Spell == H.Id && Fe.Value.Mgef == E.Mgef; }
			if (bToScripts && (!T || T->Ref) && !bRunning) PapNatives::CastSpellFx(*Quests, H.Id, PlayerRef, T ? T->Ref : PlayerRef, ~(1u << Ei));   // an entry the world does not move (not health / magicka / stamina): a real active effect on the script side, this entry only
		};   // Mod Spell Magnitude (29), then the target's resistances
		if (bSelf && E.Area == 0) On(nullptr);
		if (!bSelf && Hit) On(Hit);
		if (E.Area > 0)
			for (const TSharedPtr<FPoser>& P : Posers)
			{
				if (P->bPlayer || P->bDead || !P->Body || P.Get() == Hit || (PlayerMount && P->Ref == PlayerMount)) continue;
				const float Rr = P->Body->GetScaledCapsuleRadius(); const FVector C = P->Body->GetComponentLocation(), Up(0, 0, P->Body->GetScaledCapsuleHalfHeight() - Rr);
				if (FVector::Dist(At, FMath::ClosestPointOnSegment(At, C - Up, C + Up)) - Rr > E.Area * Foot) continue;   // to the capsule, not the feet
				FHitResult Wh; FCollisionQueryParams Q; if (!(H.Spell.Flags & SpitIgnoreLos) && GetWorld()->LineTraceSingleByChannel(Wh, At, C, ECC_WorldStatic, Q)) continue;
				On(P.Get());
			}
	}
	UE_LOG(LogDovahWorld, Display, TEXT("player spell %s lands%s: %s"), *H.Name, Mult != 1 ? *FString::Printf(TEXT(" (dual x%.1f)"), Mult) : TEXT(""), Said.Num() ? *FString::Join(Said, TEXT("; ")) : TEXT("nobody reached"));
}

// Timed value entries (SpellLands): one more second of the entry on its actor each second, without the landing's events (OnHit,
// provoke, sound: those came with the first second). Ends with its ticks, on a dead / gone actor, or at a cell's unload of it.
// ponytail: whole-second steps (the game moves the value smoothly); no dispel, no stacking rule (the same spell cast twice runs twice).
void ADovahWorld::TickTimedFx(float Dt)
{
	for (int32 i = TimedFx.Num() - 1; i >= 0; --i)
	{
		FTimedFx& F = TimedFx[i]; const TSharedPtr<FPoser> T = F.Who.Pin();
		FMagicEffect M; const FRecordInfo* I = Game.Records.Find(F.Mgef);
		if ((!F.bPlayer && (!T || T->bDead)) || F.Ticks <= 0 || !I || !GameFiles::MagicEffect(*I, M)) { TimedFx.RemoveAt(i); continue; }
		if ((F.Wait -= Dt) > 0) continue;
		F.Wait += 1; --F.Ticks;
		const bool bBad = (M.Flags & MgefBad) != 0;
		auto One = [&](int32 AvI, float V)
		{
			const int32 k = AvI - 24; if (k < 0 || k > 2 || V <= 0) return;
			if (F.bPlayer) { const float Was = Av[k]; Av[k] = FMath::Clamp(Av[k] + (bBad ? -V : V), 0.f, AvMax[k]); if (bBad) SinceUse[k] = 0; if (k == 0 && IsHeal(M)) HealXp(M, Av[0] - Was); return; }
			if (k != 0) return;                                                        // an NPC: health only (as EffectOn)
			FActorRec Npc; if (const FRecordInfo* Rn = Game.Records.Find(T->Mind ? T->Mind->Npc : 0)) GameFiles::ActorRec(*Rn, Npc);
			const float Was = T->Health < 0 ? float(Npc.Health) : T->Health;
			T->Health = bBad ? Was - V : FMath::Min(Was + V, float(Npc.Health)); if (!bBad && IsHeal(M)) HealXp(M, T->Health - Was);
			if (bBad && T->Health <= 0 && !T->bDead) { Die(*T); if (T->bDead) T->Mind.Reset(); }   // bleedout keeps the mind
		};
		One(M.ActorValue, F.PerSec); if (M.Archetype == 5) One(M.SecondAv, F.PerSec * M.SecondWeight);
	}
}

// Where a cast goes by its delivery (0 self, 1 touch: fCombatDistance, 2 aimed: a fire-and-forget fires its PROJ through the arrow
// path, concentration applies to what the view ray reaches within the PROJ range, 3 target actor / 4 target location: within the
// SPIT range in feet; concentration at a target actor / location is refused, as OpenSky does). ponytail: no runes, explosions, wards.
void ADovahWorld::Deliver(ADovahCharacter* Pc, const FHand& H, float Mult, const FVector& From)
{
	const FVector Aim = Pc->GetControlRotation().Vector(); const uint32 D = H.Spell.Delivery; const bool bConc = H.Spell.CastType == CastConc;
	const float Foot = Knob(TEXT("DK_FOOT"), 128.f / 6) * GameXform::CM;
	if (D == DelSelf) { SpellLands(H, Mult, nullptr, true, Pc->GetActorLocation()); return; }
	if (bConc && (D == DelActor || D == DelLocation)) { UE_LOG(LogDovahWorld, Display, TEXT("player spell %s: concentration at a target is not carried out"), *H.Name); return; }
	if (D == DelAimed && !bConc)
	{
		if (H.Proj.Speed <= 0) { UE_LOG(LogDovahWorld, Display, TEXT("player spell %s: no projectile with a speed: nothing launched"), *H.Name); return; }
		const int32 Was = Arrows.Num(); Shoot(From + Aim * 20.f, Aim, H.Proj, H.ProjModel, 0, false);
		if (Arrows.Num() > Was) { Arrows.Last().Spell = H.Id; Arrows.Last().Mult = Mult; }
		if (!H.ProjModel.IsEmpty())                                                  // its particles fly along until the first wall on the aim (ponytail: they do not stop at an actor)
		{
			FHitResult Wh; FCollisionQueryParams Q; Q.AddIgnoredActor(Pc); const float Range = FMath::Min(H.Proj.Range, Gf(TEXT("fVisibleNavmeshMoveDist"), 4096)) * GameXform::CM;
			const float Far = GetWorld()->LineTraceSingleByChannel(Wh, From, From + Aim * Range, ECC_WorldStatic, Q) ? Wh.Distance : Range;
			FSpray Sp; Sp.Fx = MakeFx(H.ProjModel, FTransform(Aim.Rotation().Quaternion() * FRotator(0, 90, 0).Quaternion(), From)); Sp.Vel = Aim * H.Proj.Speed * GameXform::CM; Sp.Left = Far / Sp.Vel.Size();
			Sprays.Add(MoveTemp(Sp));
		}
		return;
	}
	float Dist = D == DelTouch ? CombatDistance * GameXform::CM : D == DelAimed ? H.Proj.Range * GameXform::CM : H.Spell.Range * Foot;
	if (D == DelLocation && Quests) { const uint32 Sub[3] = {PlayerRef, H.Id, 0}; Dist = PapNatives::PerkValue(*Quests, PlayerRef, 88, Dist, Sub); }   // Mod Spell Range (Target Loc.) (88)
	FVector At; FPoser* T = AimedActor(Pc, Dist, At);
	if (T || D == DelLocation) SpellLands(H, Mult, T, false, At);
	if (T || D == DelLocation) { if (H.Proj.Flags & 0x2) Explode(H.Proj.Explosion, At); ImpactFx(H.Effect.ImpactSet, 0, At); }
}

void ADovahWorld::TickCasting(ADovahCharacter* Pc, float Dt)
{
	const FHkBehavior& G = *PlayerBody->Beh; FHkBehavior::FRun& R = PlayerBody->Run; const double Now = FPlatformTime::Seconds();
	static uint32 Seen[2] = {};                                                    // a script's EquipSpell on the player (DovahNatives eq_spell_<source>: 0 left, 1 right), taken when it changes
	if (Quests) if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{PlayerRef, -1})) for (int32 h = 0; h < 2; ++h) if (const FPapVal* V = St->Find(FString::Printf(TEXT("eq_spell_%d"), h)); V && V->O.Form != Seen[h]) { Seen[h] = V->O.Form; ReadySpell(h, Seen[h]); }
	if (!Hands[0].Id && !Hands[1].Id) return;
	static const TCHAR* Pre[2] = {TEXT("MLh"), TEXT("MRh")}; static const FName Node[2] = {FName(TEXT("NPC L MagicNode [LMag]")), FName(TEXT("NPC R MagicNode [RMag]"))};   // the left names: the right's mirrored (unproven)
	auto HandAt = [&](int32 h) { return PlayerBody->Lead->GetBoneIndex(Node[h]) != INDEX_NONE ? PlayerBody->Lead->GetBoneLocation(Node[h]) : Pc->Arm->GetComponentLocation(); };
	auto Ev = [&](int32 h, const TCHAR* Rest) { SendPlayer(*FString::Printf(TEXT("%s_%s"), Pre[h], Rest)); };
	auto NoMagicka = [&](const FHand& H) { Notice(GsText(TEXT("sMagicCastInsufficientMagicka"), TEXT("Not enough Magicka."))); UE_LOG(LogDovahWorld, Display, TEXT("player spell %s refused: magicka %.1f"), *H.Name, Av[1]); };
	auto Stop = [&](int32 h) { FHand& H = Hands[h]; if (H.bCasting) { Ev(h, TEXT("SpellRelease_Event")); SendPlayer(TEXT("MagicCastStop")); }
		if (Quests && H.Spell.CastType == CastConc)                                  // a held spell's script-side entries end with the hold (SpellLands; DK_CONC_FX=0: none started)
		{
			TSet<uint32> On; for (const TPair<FPapObj, FQuestRun::FEffect>& Fe : Quests->Effects) if (Fe.Value.Caster == PlayerRef && Fe.Value.Spell == H.Id) On.Add(Fe.Value.Target);
			for (const uint32 Tg : On) { FPapVal Ret; float Wait = 0; PapNatives::Run(*Quests, TEXT("actor.dispelspell"), FPapObj{Tg, -1}, {FPapVal::Of(FPapObj{H.Id, -1})}, Ret, Wait); }
		}
		H.bCasting = H.bCharged = H.bDual = false; H.EndAt = 0; Hands[1 - h].bFollow = false; };   // ponytail: SpellRelease_Event + MagicCastStop end any cast (unproven)
	const float DualCost = Gf(TEXT("fMagicDualCastingCostMult"), 2.8f), DualPower = Gf(TEXT("fMagicDualCastingEffectivenessBase"), 2.2f);
	auto Release = [&](int32 h)
	{
		FHand& H = Hands[h]; if (!H.bCasting) return;
		if (H.Spell.CastType == CastConc) { if (Now - H.PressAt < H.Spell.CastDuration) H.EndAt = H.PressAt + H.Spell.CastDuration; else Stop(h); return; }   // the SPIT cast duration is a minimum
		if (!H.bCharged) { Stop(h); UE_LOG(LogDovahWorld, Display, TEXT("player spell %s: released before its %.2f s charge: nothing cast"), *H.Name, H.Spell.ChargeTime); return; }
		const float Cost = SpellCost(H) * (H.bDual ? DualCost : 1.f);
		if (Av[1] < Cost) { NoMagicka(H); Stop(h); return; }                       // checked again: magicka can fall during the charge
		Av[1] -= Cost; SinceUse[1] = 0; CastXp(H, Knob(TEXT("DK_SPELL_XP"), 1) != 0 ? float(H.Spell.Cost) : Cost / (H.bDual ? DualCost : 1.f));   // one cast's XP even when dual (UESP): the SPIT base cost x each school's MGEF usage mult (OpenSky skill-advancement.md)
		if (Quests) Quests->Event(FPapObj{PlayerRef, -1}, TEXT("OnSpellCast"), {FPapVal::Of(FPapObj{H.Id, -1})});   // OnSpellCast(akSpell) on the caster's scripts (ObjectReference Script; ponytail: concentration not sent)
		if (Quests && Knob(TEXT("DK_INVIS_BREAK"), 1) != 0)                           // casting ends the caster's Invisibility (OpenSky magic-archetypes.md): every player effect of archetype 11 (unproven) dispelled
		{
			TSet<uint32> Gone;
			for (const TPair<FPapObj, FQuestRun::FEffect>& Fe : Quests->Effects)
				if (FMagicEffect Me; Fe.Value.Target == PlayerRef && Fe.Value.Spell != H.Id && Game.Records.Contains(Fe.Value.Mgef) && GameFiles::MagicEffect(Game.Records[Fe.Value.Mgef], Me) && Me.Archetype == 11) Gone.Add(Fe.Value.Spell);
			for (const uint32 Sp : Gone) { FPapVal Ret; float Wait = 0; PapNatives::Run(*Quests, TEXT("actor.dispelspell"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{Sp, -1})}, Ret, Wait); UE_LOG(LogDovahWorld, Display, TEXT("player cast %s: invisibility %08X ends"), *H.Name, Sp); }
		}
		H.bCasting = false; H.FireAt = Now; HandSound(H.Effect, SndRelease, HandAt(h));   // bWantCast off: the graph plays the throw
		Hands[1 - h].bFollow = false;
	};
	const bool bDown[2] = {Pc->bBlock && Pc->bDrawn && !PlayerMount, Pc->bAttack && Pc->bDrawn && !PlayerMount};   // riding drops spells (UESP Horse-Mounted Combat)
	for (int32 h = 0; h < 2; ++h)
	{
		FHand& H = Hands[h]; FHand& O = Hands[1 - h];
		if (!H.Id || bDown[h] == H.bHeld) continue;
		H.bHeld = bDown[h];
		if (!H.bHeld) { const bool bF = H.bFollow; H.bFollow = false; Release(bF ? 1 - h : h); continue; }   // letting go of either dual hand releases the cast
		if (ShoutAt > 0 || ShoutDue > 0) { Notice(GsText(TEXT("sMagicCastCastWhileShouting"), TEXT("Not while shouting."))); continue; }
		const uint32 Sub[3] = {PlayerRef, H.Id, 0};
		if (O.Id == H.Id && O.bCasting && !O.bDual && Now - O.PressAt <= 0.25 && Quests && PapNatives::PerkValue(*Quests, PlayerRef, 75, 0.f, Sub) > 0) { O.bDual = true; H.bFollow = true; UE_LOG(LogDovahWorld, Display, TEXT("player dual casts %s"), *H.Name); continue; }   // the first hand leads, the second holds
		if (H.Spell.CastType == CastConc ? Av[1] <= 0 : Av[1] < SpellCost(H)) { NoMagicka(H); continue; }
		H.bCasting = true; H.bCharged = H.Spell.ChargeTime <= 0; H.PressAt = Now; H.Tick = 0; H.SprayWait = 0; H.EndAt = 0;
		SendPlayer(h ? TEXT("BeginCastRight") : TEXT("BeginCastLeft"));
		const bool bSelf = H.Spell.Delivery == DelSelf;
		Ev(h, H.Spell.CastType == CastConc ? (bSelf ? TEXT("SpellSelfConcentrationStart") : TEXT("SpellAimedConcentrationStart")) : (bSelf ? TEXT("SpellSelfStart") : TEXT("SpellAimedStart")));
		if (H.Spell.CastType != CastConc) HandSound(H.Effect, SndCharge, HandAt(h));
	}
	bool bAny = false;
	for (int32 h = 0; h < 2; ++h)
	{
		FHand& H = Hands[h]; if (!H.Id) continue;
		const float Mult = H.bDual ? DualPower : 1.f;
		if (H.FireAt > 0)                                                            // the throw clip's spell-fire frame, by its hand prefix
		{
			const FString Fire = FString(Pre[h]) + TEXT("_SpellFire_Event");
			if (R.Fired.ContainsByPredicate([&](int32 e) { return G.EventNames.IsValidIndex(e) && G.EventNames[e].Equals(Fire, ESearchCase::IgnoreCase); }) || Now - H.FireAt > 0.4) { H.FireAt = 0; Deliver(Pc, H, Mult, HandAt(h)); H.bDual = false; }
		}
		if (!H.bCasting) continue;
		bAny = true; SinceUse[1] = 0;                                                // no magicka regen while casting (UESP Magicka)
		if (H.Spell.CastType != CastConc)
		{
			if (!H.bCharged && Now - H.PressAt >= H.Spell.ChargeTime * (H.bDual ? Gf(TEXT("fMagicDualCastingTimeMult"), 1.f) : 1.f)) { H.bCharged = true; HandSound(H.Effect, SndReady, HandAt(h)); }
			continue;
		}
		const float Cost = SpellCost(H) * (H.bDual ? DualCost : 1.f) * Dt;
		Av[1] = FMath::Max(0.f, Av[1] - Cost); CastXp(H, Cost / (H.bDual ? DualCost : 1.f));   // held: magicka spent x the usage mult
		if ((H.Tick -= Dt) <= 0.001f) { H.Tick += 1; Deliver(Pc, H, Mult, HandAt(h)); }   // at the start, then each whole second (1 ms slack)
		if (H.Spell.Delivery != DelSelf && !H.ProjModel.IsEmpty() && H.Proj.Speed > 0 && (H.SprayWait -= Dt) <= 0)   // the spray's particles every relaunch interval, flying to the PROJ range
		{
			H.SprayWait = H.Proj.Relaunch > 0 ? H.Proj.Relaunch : 0.2f;
			const FVector From = HandAt(h), To = Pc->Arm->GetComponentLocation() + Pc->GetControlRotation().Vector() * H.Proj.Range * GameXform::CM;
			FSpray Sp; Sp.Fx = MakeFx(H.ProjModel, FTransform(Pc->GetControlRotation().Quaternion() * FRotator(0, 90, 0).Quaternion(), From));
			Sp.Vel = (To - From).GetSafeNormal() * H.Proj.Speed * GameXform::CM; Sp.Left = H.Proj.Range / H.Proj.Speed; Sprays.Add(MoveTemp(Sp));
		}
		if (Av[1] <= 0) { NoMagicka(H); Stop(h); }
		else if (H.EndAt > 0 && Now >= H.EndAt) Stop(h);
	}
	for (int32 h = 0; h < 2; ++h) { G.SetVar(R, h ? TEXT("bWantCastRight") : TEXT("bWantCastLeft"), Hands[h].bCasting); G.SetVar(R, h ? TEXT("IsCastingRight") : TEXT("IsCastingLeft"), Hands[h].bCasting); }   // by name (OpenSky spellcasting.md)
	G.SetVar(R, TEXT("IsInCastState"), bAny);
	HandFx(bAny, FTransform(Pc->GetControlRotation().Quaternion() * FRotator(0, 90, 0).Quaternion(), HandAt(Hands[1].bCasting ? 1 : 0)));   // aimed along the view (the art faces game +y = UE -y: +90; unchecked)
	const FHand* Loop = Hands[1].bCasting && Hands[1].Spell.CastType == CastConc ? &Hands[1] : Hands[0].bCasting && Hands[0].Spell.CastType == CastConc ? &Hands[0] : nullptr;
	if ((Loop != nullptr) != (CastLoop != nullptr))                                // the concentration loop sound while held (ponytail: one loop for both hands)
	{
		if (Loop) { for (const TPair<uint32, uint32>& Sd : Loop->Effect.Sounds) if (Sd.Key == SndLoop) { bool bL = false; CastLoop = MakeSound(Sd.Value, Pc->GetActorLocation(), bL); if (CastLoop) { CastLoop->SetWorldLocation(Pc->GetActorLocation()); CastLoop->RegisterComponent(); CastLoop->Play(); } break; } }
		else { CastLoop->Stop(); CastLoop->DestroyComponent(); CastLoop = nullptr; }
	}
}

// ---- Shouts (OpenSky shouts.md; UESP Dragon Shouts). The equipped shout: a script's EquipShout (DovahNatives eq_shout), else knob
// DK_SHOUT=<SHOU or power SPEL editor id>. SHOU SNAM = WOOP, SPEL, recovery s (xEdit). A word counts when the player knows it
// (TeachWord) and it is unlocked (UnlockWord), in order (knob DK_SHOUT_WORDS=<n> stands in). The key: bWantCastVoice while held
// (the graph's inhale); a hold under fShoutTime1 is one word, under fShoutTime2 two, longer three, never past the unlocked ones (the
// last unlocked one releases by itself); shoutRelease, then the word's spell leaves on Voice_SpellFire_Event (1.5 s fallback: OpenSky's)
// at no cost; recovery x ShoutRecoveryMult. Mod Shout OK (82) must be above 0. A greater power (SPEL type 2): once per game day.
void ADovahWorld::TickShout(ADovahCharacter* Pc)
{
	APlayerController* Ctl = Cast<APlayerController>(Pc->GetController());
	if (!Ctl || !Ctl->PlayerInput || !PlayerBody || !PlayerBody->Beh) return;
	const FHkBehavior& G = *PlayerBody->Beh; FHkBehavior::FRun& R = PlayerBody->Run; const double Now = FPlatformTime::Seconds();
	if (ShoutDue > 0 && (R.Fired.ContainsByPredicate([&G](int32 e) { return G.EventNames.IsValidIndex(e) && G.EventNames[e].Equals(TEXT("Voice_SpellFire_Event"), ESearchCase::IgnoreCase); }) || Now - ShoutDue > 1.5))   // two clips spell it Voice_Spellfire_Event
	{
		ShoutDue = 0; float Mult = 1;
		if (Quests) { FPapVal Ret; float Wait = 0; if (Quests->Native(TEXT("actor.getactorvalue"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FString(TEXT("ShoutRecoveryMult")))}, Ret, Wait)) Mult = Ret.AsFloat(); }   // base 1 (UESP Fortify Shouts)
		ShoutFree = Now + ShoutRecovery * Mult;
		FHand H; if (LoadHand(H, ShoutSpell)) Deliver(Pc, H, 1, Pc->Arm->GetComponentLocation() + Pc->GetControlRotation().Vector() * 20.f);
		UE_LOG(LogDovahWorld, Display, TEXT("player shout: %s fires, recovery %.1f s"), *Game.Records.FindRef(ShoutSpell).Edid, ShoutRecovery * Mult);
	}
	bool bDown = false; for (const FInputActionKeyMapping& K : Ctl->PlayerInput->GetKeysForAction(TEXT("DkG_Shout"))) bDown |= Ctl->IsInputKeyDown(K.Key);
	if (!bDown && !bShoutHeld && ShoutAt <= 0) return;
	uint32 Sh = 0;
	if (Quests) if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{PlayerRef, -1})) if (const FPapVal* V = St->Find(TEXT("eq_shout"))) Sh = V->O.Form;
	if (!Sh) { static uint32 Kn = ~0u; if (Kn == ~0u) { const FString E = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SHOUT")); const uint32 S1 = E.IsEmpty() ? 0 : FindEdid(Game, TEXT("SHOU"), *E); Kn = S1 ? S1 : E.IsEmpty() ? 0 : FindEdid(Game, TEXT("SPEL"), *E); } Sh = Kn; }
	const FRecordInfo* I = Game.Records.Find(Sh); const bool bShout = I && I->Sig == TEXT("SHOU");
	struct FWord { uint32 Word = 0, Spell = 0; float Rec = 0; }; TArray<FWord> W;
	if (bShout) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("SNAM") && L >= 12) { uint32 A, B; float F; FMemory::Memcpy(&A, P, 4); FMemory::Memcpy(&B, P + 4, 4); FMemory::Memcpy(&F, P + 8, 4); W.Add({Game.Global(I->Plugin, A), Game.Global(I->Plugin, B), F}); } });
	else if (I && I->Sig == TEXT("SPEL")) W.Add({0, Sh, 0});
	int32 Open = 0; const int32 Kw = int32(Knob(TEXT("DK_SHOUT_WORDS"), -1));
	for (const FWord& X : W)
	{
		const TMap<uint32, int8>* Hs = Quests ? Quests->Has.Find(PlayerRef) : nullptr; const TMap<FString, FPapVal>* Ws = Quests && X.Word ? Quests->State.Find(FPapObj{X.Word, -1}) : nullptr;
		const FPapVal* U = Ws ? Ws->Find(TEXT("unlocked")) : nullptr;
		if (!X.Spell || (X.Word && (Kw >= 0 ? Open >= Kw : !(Hs && Hs->FindRef(X.Word) > 0 && U && U->Truth())))) break;
		++Open;
	}
	if (bDown && !bShoutHeld)                                                       // the press: refusals, else the inhale
	{
		bShoutHeld = true;
		FSpell Ps; const bool bGreater = !bShout && I && GameFiles::Spell(*I, Ps) && Ps.Type == TypeGreaterPower; const double Day = FMath::FloorToDouble(DaysGone);
		const uint32 Sub[3] = {PlayerRef, 0, 0};
		FString Why = !I ? FString(TEXT("no shout or power equipped")) : PlayerMount ? FString(TEXT("riding")) : Quests && !(Quests->Controls & 2) ? FString(TEXT("fighting controls off (DisablePlayerControls)")) : Open == 0 ? FString(TEXT("no word unlocked")) : Now < ShoutFree ? FString::Printf(TEXT("recovering, %.1f s left"), ShoutFree - Now)
			: bShout && Quests && PapNatives::PerkValue(*Quests, PlayerRef, 82, 0.f, Sub) <= 0 ? FString(TEXT("Mod Shout OK is 0 (AllowShoutingPerk not given yet)")) : FString();
		if (Why.IsEmpty() && (Hands[0].bCasting || Hands[1].bCasting)) { Notice(GsText(TEXT("sMagicCastShoutWhileCasting"), TEXT("Not while casting."))); Why = TEXT("casting"); }
		if (Why.IsEmpty() && bGreater && PowerDay.Contains(Sh) && PowerDay[Sh] >= Day) { Notice(GsText(TEXT("sMagicCastPowerUsed"), TEXT("Power used today: wait a day."))); Why = TEXT("power used today"); }
		if (!Why.IsEmpty()) { UE_LOG(LogDovahWorld, Display, TEXT("player shout %s refused: %s"), I ? *I->Edid : TEXT("-"), *Why); }
		else { ShoutAt = Now; G.SetVar(R, TEXT("bWantCastVoice"), 1.f); if (bGreater) PowerDay.Add(Sh, Day); }   // the graph turns the rise into BeginCastVoice (0_master.hkx)
	}
	if (!bDown) bShoutHeld = false;
	if (ShoutAt <= 0) return;
	const float Hold = float(Now - ShoutAt); const int32 Words = Hold < Gf(TEXT("fShoutTime1"), 0.2f) ? 1 : Hold < Gf(TEXT("fShoutTime2"), 0.9f) ? 2 : 3;   // OpenSky's reading of the two settings (no source states it)
	if (bDown && Words < Open) return;
	const int32 N = FMath::Clamp(FMath::Min(Words, Open), 1, FMath::Max(1, W.Num()));
	ShoutAt = 0; G.SetVar(R, TEXT("bWantCastVoice"), 0.f); SendPlayer(TEXT("shoutRelease")); CommentOnPlayer(TEXT("PCSH"));
	if (Knob(TEXT("DK_RUMBLE"), 1) != 0)                                           // the pad rumbles per word count: fShoutRumble{Big,Small}Motor{Duration,Frequency}V1..V3, big = left, small = right, frequency read as strength (OpenSky shouts.md)
		for (int32 m = 0; m < 2; ++m)
		{
			const FString Mo = FString::Printf(TEXT("fShoutRumble%sMotor"), m ? TEXT("Small") : TEXT("Big")), V = FString::Printf(TEXT("V%d"), N);
			const float Sec = Gf(*(Mo + TEXT("Duration") + V), 0), Str = Gf(*(Mo + TEXT("Frequency") + V), 0);
			if (Sec > 0 && Str > 0) Ctl->PlayDynamicForceFeedback(FMath::Clamp(Str, 0.f, 1.f), Sec, m == 0, false, false, m == 1);   // big = left large motor, small = right small motor
		}
	if (W.IsValidIndex(N - 1)) { ShoutSpell = W[N - 1].Spell; ShoutRecovery = W[N - 1].Rec; ShoutDue = Now; }
	UE_LOG(LogDovahWorld, Display, TEXT("player shouts %s: %d of %d unlocked words after %.2f s"), I ? *I->Edid : TEXT("-"), N, Open, Hold);
}

// ---- Riding (OpenSky riding.md). The use key on a living actor whose skeleton has a SaddleBone and no rider mounts it (ponytail:
// HorseEnterInstant as NPC riders, no paired HorseEnter / pa_HorseEnter clip; no dragons). While seated the move keys
// name a direction from the camera; the horse turns toward it, its turn rate growing iHorseTurnDegreesRampUpPerSecond to at most
// iHorseTurnDegreesPerSecond (CK defaults 80 / 45), and moves forward at Horse_Default_MT walk / run, Horse_Sprint_MT run when
// sprinting on its own stamina (fSprintStaminaDrainMult x fSprintStaminaWeightBase a second). Jump: forwardJumpStart / standingRearUp.
// The use key gets off: HorseExit, then on HorseExitOut (or 4 s) the player stands at the horse's left (ponytail: the race's
// dismount offset is not read: knob DK_DISMOUNT 70 units). The capsule sits on the saddle bone (MOVE_None); the horse follows the
// ground by a line trace (ponytail: no capsule sweep, it walks through walls). Spells, shouts and block are dropped while riding.
bool ADovahWorld::CanMount(const FPoser& P) const { return P.Lead && P.Ref && !P.bDead && !RiderOf.Contains(P.Ref) && P.Lead->GetBoneIndex(TEXT("SaddleBone")) != INDEX_NONE; }
void ADovahWorld::Mount(ADovahCharacter* Pc, FPoser& H)
{
	PlayerMount = H.Ref; MountOf.Add(PlayerRef, H.Ref); RiderOf.Add(H.Ref, PlayerRef); MountTurn = 0; MountExitAt = 0; MountSpeed = 0;
	Pc->GetCharacterMovement()->SetMovementMode(MOVE_None); Pc->bSneak = false;
	SendPlayer(TEXT("HorseEnterInstant"));
	if (H.Mind) H.Mind->bMoving = false;
	UE_LOG(LogDovahWorld, Display, TEXT("player mounts %s %08X"), H.Mind ? *H.Mind->Name : TEXT("an actor"), H.Ref);
}
void ADovahWorld::Dismount(ADovahCharacter* Pc) { SendPlayer(TEXT("HorseExit")); MountExitAt = FPlatformTime::Seconds(); }
void ADovahWorld::TickRide(ADovahCharacter* Pc, float Dt)
{
	if (!PlayerMount) return;
	if (AController* Ct = Pc->GetController())   // a rider looks down at most fMountedMaxLookingDown (40) degrees (OpenSky riding.md)
	{ FRotator V = Ct->GetControlRotation(); const float P = FRotator::NormalizeAxis(V.Pitch), Most = Gf(TEXT("fMountedMaxLookingDown"), 40); if (P < -Most) { V.Pitch = -Most; Ct->SetControlRotation(V); } }
	UCharacterMovementComponent* Cm = Pc->GetCharacterMovement(); FPoser* H = PoserOf(PlayerMount);
	auto Off = [&](bool bPlace)
	{
		if (H && H->Beh) { H->Beh->SetVar(H->Run, TEXT("Speed"), 0.f); H->Beh->Event(H->Run, TEXT("moveStop")); }
		if (bPlace && H && H->Lead) Pc->SetActorLocation(H->Lead->GetComponentLocation() + FRotator(0, MountYaw - 90, 0).Vector() * Knob(TEXT("DK_DISMOUNT"), 70) * GameXform::CM + FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 10));
		UE_LOG(LogDovahWorld, Display, TEXT("player off the horse %08X%s"), PlayerMount, bPlace ? TEXT("") : TEXT(" (dropped)"));
		MountOf.Remove(PlayerRef); RiderOf.Remove(PlayerMount); PlayerMount = 0; MountExitAt = 0; MountSpeed = 0; bMountSprint = false;
		if (Cm->MovementMode == MOVE_None) Cm->SetMovementMode(MOVE_Falling);
	};
	if (!H || !H->Lead || Cm->MovementMode != MOVE_None || !MountOf.Contains(PlayerRef)) { Off(H && H->Lead && Cm->MovementMode == MOVE_None); return; }   // the mount died or unloaded, the player was moved, or a script's Dismount: off at once
	if (H->Beh && Knob(TEXT("DK_MOUNTED_RULES"), 1) != 0)                          // the rider's drawn weapon puts the horse in its combat stance: iCombatStance 0 / 1, combatStanceStart / Stop on the edge (OpenSky actor-state-graph.md)
	{ static int32 WasStance = -1; const int32 St = Pc->bDrawn ? 1 : 0; H->Beh->SetVar(H->Run, TEXT("iCombatStance"), float(St)); if (WasStance >= 0 && WasStance != St) H->Beh->Event(H->Run, St ? TEXT("combatStanceStart") : TEXT("combatStanceStop")); WasStance = St; }
	const double Now = FPlatformTime::Seconds();
	if (MountExitAt > 0 && PlayerBody && PlayerBody->Beh)
	{
		const FHkBehavior& G = *PlayerBody->Beh;
		const bool bOut = PlayerBody->Run.Fired.ContainsByPredicate([&G](int32 e) { return G.EventNames.IsValidIndex(e) && G.EventNames[e] == TEXT("HorseExitOut"); });
		if (bOut || Now - MountExitAt > 4) { if (!bOut) SendPlayer(TEXT("HorseExitOut")); Off(true); return; }   // a phase whose end never comes ends after 4 s (OpenSky)
	}
	const FTransform X = H->Lead->GetComponentTransform(); MountYaw = X.Rotator().Yaw - 90;   // the body faces game +y (UE -y)
	FMind* Mi = H->Mind.Get(); const FVector2D W = Pc->Wish.GetSafeNormal(); float Speed = 0; bool bSprint = false;
	if (MountExitAt == 0 && !W.IsNearlyZero())
	{
		const float Want = Pc->GetControlRotation().Yaw + FMath::RadiansToDegrees(FMath::Atan2(W.Y, W.X)), D = FMath::FindDeltaAngleDegrees(MountYaw, Want);
		MountTurn = FMath::Min(MountTurn + Gf(TEXT("iHorseTurnDegreesRampUpPerSecond"), 80) * Dt, Gf(TEXT("iHorseTurnDegreesPerSecond"), 45));
		MountYaw += FMath::Clamp(D, -MountTurn * Dt, MountTurn * Dt); if (FMath::Abs(D) < 1) MountTurn = 0;
		static FActorRec Walk, Fast; static bool bRead = false;
		if (!bRead) { bRead = true; if (const FRecordInfo* M = Game.Records.Find(FindEdid(Game, TEXT("MOVT"), TEXT("Horse_Default_MT")))) GameFiles::ActorRec(*M, Walk); if (const FRecordInfo* M = Game.Records.Find(FindEdid(Game, TEXT("MOVT"), TEXT("Horse_Sprint_MT")))) GameFiles::ActorRec(*M, Fast); }
		bSprint = Pc->bSprint && (!Mi || Mi->StaminaMax <= 0 || Mi->Stamina > 0);
		Speed = bSprint && Fast.Speeds.Num() > 5 ? Fast.Speeds[5] : Walk.Speeds.Num() > 5 ? Walk.Speeds[Pc->bAlwaysRun != Pc->bRunHeld ? 5 : 4] : 125.f;   // SPED 4 forward walk, 5 forward run
	}
	else MountTurn = 0;
	if (Mi && Mi->StaminaMax > 0) Mi->Stamina = bSprint ? FMath::Max(0.f, Mi->Stamina - SprintDrain * Gf(TEXT("fSprintStaminaWeightBase"), 1) * Dt) : FMath::Min(Mi->StaminaMax, Mi->Stamina + Mi->StaminaMax * Mi->StaminaRegen / 100.f * Dt);   // its own stamina, not the rider's (UESP Horses)
	FVector At = X.GetLocation() + FRotator(0, MountYaw, 0).Vector() * Speed * GameXform::CM * Dt;
	FHitResult Gh; FCollisionQueryParams Q; Q.AddIgnoredActor(Pc);
	if (GetWorld()->LineTraceSingleByChannel(Gh, At + FVector(0, 0, 150 * GameXform::CM), At - FVector(0, 0, 300 * GameXform::CM), ECC_WorldStatic, Q)) At.Z = Gh.ImpactPoint.Z;
	const FQuat Qh = FRotator(0, MountYaw + 90, 0).Quaternion();
	H->Lead->SetWorldLocationAndRotation(At, Qh); for (USkinnedMeshComponent* K : H->Parts) if (K) K->SetWorldLocationAndRotation(At, Qh);
	if (H->Body) H->Body->SetWorldLocation(At + FVector(0, 0, H->Body->GetScaledCapsuleHalfHeight()));
	if (Mi) { const FVector L = At / GameXform::CM; Mi->Pos = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(Mi->Cell); }
	if (H->Beh)                                                                     // the horse's own graph walks it (event names as the NPC horses': unproven for a ridden one)
	{
		H->Beh->SetVar(H->Run, TEXT("Speed"), Speed); H->Beh->SetVar(H->Run, TEXT("Direction"), 0.f);
		if ((Speed > 0) != (MountSpeed > 0)) H->Beh->Event(H->Run, Speed > 0 ? TEXT("moveStart") : TEXT("moveStop"));
		if (bSprint != bMountSprint) H->Beh->Event(H->Run, bSprint ? TEXT("SprintStart") : TEXT("SprintStop"));
		if (Pc->Jumps != PlayerJumps) { PlayerJumps = Pc->Jumps; H->Beh->Event(H->Run, Speed > 0 ? TEXT("forwardJumpStart") : TEXT("standingRearUp")); }
	}
	MountSpeed = Speed; bMountSprint = bSprint;
	static const FName Saddle(TEXT("SaddleBone"));
	Pc->SetActorLocation((H->Lead->GetBoneIndex(Saddle) != INDEX_NONE ? H->Lead->GetBoneLocation(Saddle) : At) + FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())); Cm->Velocity = FVector::ZeroVector;
}

// ---- Equipment, use, drop, books, beds, beast forms (OpenSky inventory-equipment.md, inventory-state.md, books.md,
// furniture.md, sleep-wait.md, beast-forms.md). The worn set is the script side's state on the player (DovahNatives Equip:
// "eq:<id>", eq_weapon_r, eq_shield), so a script's EquipItem and the menu's are one set; SyncPlayer (each tick) makes the
// body follow it. Once any armour key is there it is the whole worn set (a full override); the NPC_ outfit is copied in on
// the first change. An equip works out everything it takes off first, then writes (one weapon: the right hand; ponytail: no
// dual wield, no left-hand weapon). The inventory menu calls UseItem (equip / unequip / drink / eat / read) and DropItem.
static int32 HandsOf(const FGameData& G, const FRecordInfo& R)                     // 1 right, 2 left, 3 both, 0 none: the ETYP equip slot's editor id (EQUP)
{
	uint32 E = 0; GameFiles::ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("ETYP") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); E = G.Global(R.Plugin, V); } });
	const FRecordInfo* Q = G.Records.Find(E); const FString Slot = Q ? Q->Edid : FString();
	if (R.Sig == TEXT("WEAP")) return Slot == TEXT("BothHands") ? 3 : 1;          // EitherHand, RightHand or unresolved: the right hand
	return Slot == TEXT("Shield") ? 2 : 0;                                         // the shield is the one armour with an ETYP
}
TArray<uint32> ADovahWorld::PlayerEquipped()
{
	TArray<uint32> Out;
	if (const TMap<FString, FPapVal>* St = Quests ? Quests->State.Find(FPapObj{PlayerRef, -1}) : nullptr)
		for (const TPair<FString, FPapVal>& P : *St) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth()) Out.Add(FParse::HexNumber(*P.Key.Mid(3)));
	Out.Sort(); return Out;
}
bool ADovahWorld::IsEquipped(uint32 Base) { return PlayerEquipped().Contains(Base); }
bool ADovahWorld::PlayerWorn(TArray<uint32>& Out)                                  // the worn armour; false: no armour change yet (the outfit is worn)
{
	bool bTouched = false;
	if (const TMap<FString, FPapVal>* St = Quests ? Quests->State.Find(FPapObj{PlayerRef, -1}) : nullptr)
		for (const TPair<FString, FPapVal>& P : *St)
			if (P.Key.StartsWith(TEXT("eq:"))) { const uint32 F = FParse::HexNumber(*P.Key.Mid(3)); const FRecordInfo* R = Game.Records.Find(F); if (R && R->Sig == TEXT("ARMO")) { bTouched = true; if (P.Value.Truth()) Out.Add(F); } }
	Out.Sort(); return bTouched;
}
void ADovahWorld::DropWeaponParts()                                                // made again from WeaponModel / FirstWeaponModel by PlayerMove
{
	for (TObjectPtr<UStaticMeshComponent>* C : {&WeaponPart, &ScabbardPart, &FirstWeapon, &FirstScabbard}) { if (*C) (*C)->DestroyComponent(); *C = nullptr; }
}
void ADovahWorld::SetPlayerWeapon(uint32 Id)                                       // 0: fists (ponytail: unarmed damage from the race not read)
{
	WeaponBase = Id; Weapon = FWeapon(); WeaponModel.Reset(); FirstWeaponModel.Reset(); DropWeaponParts();
	if (const FRecordInfo* R = Game.Records.Find(Id); R && GameFiles::Weapon(*R, Weapon) && !Weapon.Model.IsEmpty())
	{
		WeaponModel = TEXT("meshes\\") + Weapon.Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(WeaponModel);
		if (const FRecordInfo* F = Game.Records.Find(Weapon.FirstObject); F && !F->Model.IsEmpty()) { FirstWeaponModel = TEXT("meshes\\") + F->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(FirstWeaponModel); }
	}
	UE_LOG(LogDovahWorld, Display, TEXT("player weapon now %s (%s), damage %d, type %d"), Id ? *Game.Records.FindRef(Id).Edid : TEXT("fists"), *WeaponModel, Weapon.Damage, Weapon.AnimType);
}
bool ADovahWorld::EquipItem(uint32 Base)
{
	const FRecordInfo* B = Game.Records.Find(Base);
	if (!B || !Quests) return false;
	if (B->Sig == TEXT("ALCH") || B->Sig == TEXT("INGR") || B->Sig == TEXT("BOOK")) return UseItem(Base);
	if (HasItem(Base) <= 0) { UE_LOG(LogDovahWorld, Display, TEXT("equip %s: refused, not carried"), *B->Edid); return false; }   // an item from nowhere is how a duplication bug hides
	const bool bArmo = B->Sig == TEXT("ARMO");
	if (!bArmo && B->Sig != TEXT("WEAP") && B->Sig != TEXT("AMMO")) { UE_LOG(LogDovahWorld, Display, TEXT("equip %s: refused, no slots (%s)"), *B->Edid, *B->Sig); return false; }
	if (IsEquipped(Base)) return true;
	TArray<uint32> Seed; if (bArmo && !PlayerWorn(Seed)) SeedOutfit();
	FActorRec A; if (bArmo) GameFiles::ActorRec(*B, A);
	const int32 H = HandsOf(Game, *B); TArray<uint32> Off;
	for (uint32 E : PlayerEquipped())                                              // what it takes off: same body slots, same hands, the other weapon / arrows
	{
		const FRecordInfo* Eb = Game.Records.Find(E); if (!Eb || E == Base) continue;
		FActorRec Ea; if (bArmo && Eb->Sig == TEXT("ARMO")) GameFiles::ActorRec(*Eb, Ea);
		if ((Eb->Sig == B->Sig && !bArmo) || (A.Slots & Ea.Slots) || (HandsOf(Game, *Eb) & H)) Off.Add(E);
	}
	FPapVal Ret; float Wait = 0;
	for (uint32 E : Off) Quests->Native(TEXT("actor.unequipitem"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{E, -1})}, Ret, Wait);
	Quests->Native(TEXT("actor.equipitem"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{Base, -1})}, Ret, Wait);
	for (int32 h = 0; h < 2; ++h) if (H & (h ? 1 : 2)) ReadySpell(h, 0);           // a worn item empties the hands it holds (OpenSky inventory-equipment.md)
	if (B->Sig == TEXT("AMMO"))                                                    // the bow's arrows now
	{
		AmmoName = B->Edid; Ammo = FItem(); ArrowProj = FProjectile(); ArrowModel.Reset(); GameFiles::Item(*B, Ammo);
		if (const FRecordInfo* P = Game.Records.Find(Ammo.Projectile)) { GameFiles::Projectile(*P, ArrowProj); if (!P->Model.IsEmpty()) { ArrowModel = TEXT("meshes\\") + P->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(ArrowModel); } }
	}
	UE_LOG(LogDovahWorld, Display, TEXT("equip %s %s: took off %d (%s)"), *B->Sig, *B->Edid, Off.Num(), *FString::JoinBy(Off, TEXT(" "), [&](uint32 E) { return Game.Records.FindRef(E).Edid; }));
	SyncPlayer();
	return true;
}
void ADovahWorld::UnequipItem(uint32 Base)                                         // not worn: nothing to do (the state asked for already holds)
{
	if (!Quests || !IsEquipped(Base)) return;
	TArray<uint32> Seed; if (!PlayerWorn(Seed)) SeedOutfit();
	FPapVal Ret; float Wait = 0;
	Quests->Native(TEXT("actor.unequipitem"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{Base, -1})}, Ret, Wait);
	SyncPlayer();
}
void ADovahWorld::SeedOutfit()                                                     // the first armour change: the outfit worn so far becomes the worn set (carried, no events: it was already on)
{
	FActorLooks L; if (!Quests || !GameFiles::Looks(Game, 7, 1, ActorRand, L, PlayerRace, bPlayerFemale ? 1 : 0)) return;
	for (uint32 A : L.Worn)
	{
		Quests->State.FindOrAdd(FPapObj{PlayerRef, -1}).Add(FString::Printf(TEXT("eq:%08X"), A), FPapVal::Of(true));
		if (HasItem(A) <= 0) { Inventory.FindOrAdd(A) += 1; Quests->ItemsOf(PlayerRef).FindOrAdd(A) += 1; }
	}
}
void ADovahWorld::SyncPlayer()                                                     // the body follows the script side: its weapon, worn armour and race (SetRace: beast forms)
{
	if (!Quests || Knob(TEXT("DK_EQUIP_SYNC"), 1) == 0) return;                   // knob DK_EQUIP_SYNC=0: the body stays as made (the old way)
	const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{PlayerRef, -1});
	const FPapVal* Wv = St ? St->Find(TEXT("eq_weapon_r")) : nullptr; const uint32 Want = Wv ? Wv->O.Form : 0;
	if (Want != WeaponBase && (Want || WeaponBase)) SetPlayerWeapon(Want);       // the knob's start weapon (DK_WEAPON, WeaponBase 0) stays until something is equipped
	const FPapVal* Rv = St ? St->Find(TEXT("race")) : nullptr; const uint32 Race = Rv ? Rv->O.Form : 0;
	TArray<uint32> Worn; PlayerWorn(Worn);
	if ((Race && Race != ScriptRace) || Worn != PlayerWornNow)
	{
		UE_LOG(LogDovahWorld, Display, TEXT("player body made again: race %s, worn %s"), *Game.Records.FindRef(Race ? Race : PlayerRace).Edid, *FString::JoinBy(Worn, TEXT(" "), [&](uint32 E) { return Game.Records.FindRef(E).Edid; }));
		PlayerWornNow = Worn; if (Race) ScriptRace = Race;
		DropWeaponParts(); SetPlayerLooks(Race ? Race : PlayerRace, bPlayerFemale ? 1 : 0);   // SetPlayerLooks wears PlayerWorn when it is set
	}
}
bool ADovahWorld::UseItem(uint32 Base)                                             // the menu's use: read a book, drink / eat, else equip or take off
{
	const FRecordInfo* B = Game.Records.Find(Base);
	if (!B || HasItem(Base) <= 0) return false;
	if (B->Sig == TEXT("BOOK")) return ReadBook(Base, true);
	if (B->Sig == TEXT("ALCH") || B->Sig == TEXT("INGR"))                          // its EFID / EFIT entries land on the player as a self cast
	{
		FHand H; H.Id = Base; H.Name = B->Edid; GameFiles::Spell(*B, H.Spell);    // no SPIT here: the effect list is what counts
		if (B->Sig == TEXT("INGR") && H.Spell.Effects.Num() > 1) H.Spell.Effects.SetNum(1);   // eating an ingredient: its first effect (UESP Skyrim:Ingredients)
		LoseItem(Base, 1);
		if (B->Sig == TEXT("INGR") && Quests) PapNatives::EatLearn(*Quests, Base);
		SpellLands(H, 1, nullptr, true, PlayerBody && PlayerBody->Lead ? PlayerBody->Lead->GetComponentLocation() : FVector::ZeroVector);   // ponytail: Mod Spell Magnitude perks, timed entries at once (as spells)
		return true;
	}
	if (IsEquipped(Base)) { UnequipItem(Base); return true; }
	return EquipItem(Base);
}
bool ADovahWorld::DropItem(uint32 Base, int32 N)                                   // one stack in front of the player (OpenSky inventory-state.md DropObject)
{
	const int32 Had = HasItem(Base); N = FMath::Min(N, Had);
	ACharacter* Pw = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0));
	if (N <= 0 || !Quests || !Pw) return false;
	if (N >= Had) UnequipItem(Base);                                               // an owner never wears what it does not hold
	if (int32* C = Inventory.Find(Base)) *C = FMath::Max(0, *C - N);
	FPapVal Ret; float Wait = 0;
	Quests->Native(TEXT("objectreference.dropobject"), FPapObj{PlayerRef, -1}, {FPapVal::Of(FPapObj{Base, -1}), FPapVal::Of(N)}, Ret, Wait);   // out of the script side's list, OnItemRemoved, a made ref
	const FVector At = Pw->GetActorLocation() + FRotator(0, Pw->GetActorRotation().Yaw, 0).Vector() * Knob(TEXT("DK_DROP_AHEAD"), 64) * GameXform::CM - FVector(0, 0, Pw->GetSimpleCollisionHalfHeight());   // ponytail: OpenSky's camera-front spot not measured; knob DK_DROP_AHEAD game units
	if (const FVector Gu = At / GameXform::CM; Ret.O.Form) MoveRef(Ret.O.Form, FVector3f(float(Gu.X), float(-Gu.Y), float(Gu.Z)), float(FMath::DegreesToRadians(-Pw->GetActorRotation().Yaw)));   // game units (y flipped), radians
	FItem It; if (const FRecordInfo* B = Game.Records.Find(Base); B && GameFiles::Item(*B, It) && It.Putdown) { bool bLoop = false; if (UAudioComponent* Ac = MakeSound(It.Putdown, At, bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(At); Ac->RegisterComponent(); Ac->Play(); } }
	UE_LOG(LogDovahWorld, Display, TEXT("player drops %d x %s: ref %08X"), N, *Game.Records.FindRef(Base).Edid, Ret.O.Form);
	return true;
}
// A book read (OpenSky books.md): BookOpen asks DovahHud's book menu (book.swf SetBookText(BookText, note)); OnRead to its scripts;
// a skill book raises its skill once, a spell tome teaches its spell (read from the inventory: the tome is used up, UESP Skyrim:Spell
// Tomes). BOOK DATA flags 0x01 teaches skill (actor value 6-23 at +4), 0x04 teaches spell (at +4), type 255 note: proven, xEdit wbBOOK.
bool ADovahWorld::ReadBook(uint32 Book, bool bCarried)
{
	const FRecordInfo* B = Game.Records.Find(Book); if (!B || B->Sig != TEXT("BOOK")) return false;
	uint8 Flags = 0, Type = 0; int32 Teach = -1;
	GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 8) { Flags = P[0]; Type = P[1]; FMemory::Memcpy(&Teach, P + 4, 4); } });
	BookOpen = Book; bBookNote = Type == 255;
	if (Quests) Quests->Event(FPapObj{Book, -1}, TEXT("OnRead"));                  // ObjectReference Script OnRead (CK wiki)
	if ((Flags & 1) && Teach >= 6 && Teach <= 23 && !BooksRead.Contains(Book))
	{
		const uint32 BSub[2] = {PlayerRef, Book};                                  // Adjust Book Skill Points (5, unproven; Scholar-type perks), book bound as the item
		const float Pts = Quests && Knob(TEXT("DK_BOOK_PERK"), 1) != 0 ? FMath::Max(0.f, PapNatives::PerkValue(*Quests, PlayerRef, 5, 1.f, BSub)) : 1.f;
		const int32 k = Teach - 6; SkillLv[k] = FMath::Min(100.f, SkillLv[k] + FMath::RoundToFloat(Pts));
		Notice(FString::Printf(TEXT("%s %.0f"), PapNatives::SkillName(k), SkillLv[k]));   // ponytail: the game's skill-up line (GMST) not looked up
	}
	BooksRead.Add(Book);
	if (Flags & 4) { const uint32 S = Game.Global(B->Plugin, uint32(Teach)); if (S && !KnownSpells().Contains(S)) { LearnSpell(S); if (bCarried) LoseItem(Book, 1); } }
	UE_LOG(LogDovahWorld, Display, TEXT("player reads %s %s (flags %u, teaches %d)"), bBookNote ? TEXT("note") : TEXT("book"), *B->Edid, Flags, Teach);
	return true;
}
FString ADovahWorld::BookText(uint32 Book)                                         // BOOK DESC (.dlstrings in a localized plugin), the game's HTML tags kept
{
	FString T; if (const FRecordInfo* B = Game.Records.Find(Book)) GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DESC")) T = Game.Text(B->Plugin, P, L); });
	return T;
}
bool ADovahWorld::InBeastForm()                                                    // Game.SetBeastForm(true) on the player (DovahNatives "setbeastform")
{
	const TMap<FString, FPapVal>* St = Quests ? Quests->State.Find(FPapObj{PlayerRef, -1}) : nullptr; const FPapVal* V = St ? St->Find(TEXT("setbeastform")) : nullptr;
	return V && V->Truth();
}
bool ADovahWorld::RaceCanPickUp()                                                  // RACE DATA flags (byte 32) 0x10000000 Can Pickup Items: proven, xEdit wbRACE_DATAFlags01; both beast races lack it
{
	uint32 F = ~0u; if (const FRecordInfo* R = Game.Records.Find(PlayerRace)) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 36) FMemory::Memcpy(&F, P + 32, 4); });
	return (F & 0x10000000u) != 0;
}
// Game.ShakeCamera (OpenSky kill-cam.md): three sines fading to 0 over the duration (none: 1 s), at most 6 units at full strength,
// falling linearly to 0 at 2,048 units from the source. The sines' rates (61, 83, 47 a second) are ours: no source gives them.
void ADovahWorld::ShakeCamera(uint32 Source, float Strength, float Seconds)
{
	float Far = 0; const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0);
	if (FPoser* P = Source && Source != PlayerRef ? PoserOf(Source) : nullptr; P && P->Body && Pw) Far = float(FVector::Dist(P->Body->GetComponentLocation(), Pw->GetActorLocation()) / GameXform::CM);
	ShakeSize = FMath::Clamp(Strength, 0.f, 1.f) * 6 * FMath::Max(0.f, 1 - Far / 2048); ShakeTime = Seconds > 0 ? Seconds : 1; ShakeAt = FPlatformTime::Seconds();
	UE_LOG(LogDovahWorld, Display, TEXT("camera shake: %.1f units for %.1f s (source %.0f units away)"), ShakeSize, ShakeTime, Far);
}

// ---- Kill moves and the kill cam (OpenSky kill-cam.md, paired-animations.md "Kill moves", camera-records.md). Knob DK_KILLCAM=0 turns
// both off; a self-ending test (bTestKnobs, DK_PLAYER_TEST) never plays them. A kill move: a swing that would kill the last hostile actor
// in front plays a paired kill idle instead; the victim dies on its half's 2_KillActor (DovahQuests pairs) or when the pair ends. It always
// shows the kill cam, for as long as the pair plays. A bow kill of the last enemy rolls fKillCamBaseOdds x DK_KILLCAM_ODDS (PlayerMove).
// A melee kill without a kill move: no kill cam (OpenSky: it ends on an Exit path).
// ponytail: the IDLE tree's conditions (angle, height, weapon type, the KillMove global) are not run for the player: a candidate is an
// IDLE whose event is pa_...Kill... with the lead event in the player's graph and the partner half in the victim's; the first one the
// player's graph takes plays. The CPTH / CAMS shot walk (VATS conditions) and the NIF camera tracks are not built: the eye sits beside the
// victim on the attacker's free side (right, left, back with 150 units of room: GetVATS*AreaFree >= 150 in the vanilla paths) and looks at
// its chest; the world runs at the knob's pace. The probe is the camera's (16.4 units), so the eye does not end inside a wall.
bool ADovahWorld::KillCamOn() const { return Knob(TEXT("DK_KILLCAM"), 1) != 0 && !bTestKnobs && Knob(TEXT("DK_PLAYER_TEST"), -1) < 0; }
bool ADovahWorld::LastEnemy(const FPoser& T) const   // hostile to the player, and no other hostile actor alive (vanilla: kill cams on the last enemy only)
{
	return T.Mind && T.Mind->bHostile && !Posers.ContainsByPredicate([&T](const TSharedPtr<FPoser>& P) { return P.Get() != &T && P->Mind && P->Mind->bHostile && !P->bDead; });
}

bool ADovahWorld::StartKillMove(ADovahCharacter* Pc, FPoser& T, float Dmg)
{
	if (!KillCamOn() || bKillCamOn || !LastEnemy(T) || !T.Beh || !T.Lead || !T.Ref || !PlayerBody || !PlayerBody->Beh) return false;
	if (T.Health < 0) { FActorRec Npc; if (const FRecordInfo* Rn = Game.Records.Find(T.Mind->Npc)) GameFiles::ActorRec(*Rn, Npc); T.Health = Npc.Health; }   // as HitActor: NPC_ DNAM at the first hit
	if (Dmg * ArmorCut(T.Armor) < T.Health) return false;                         // ponytail: sneak, perks and difficulty left out of the "would kill" test
	if (Quests && Quests->State.FindOrAdd(FPapObj{T.Ref, -1}).FindRef(TEXT("ghost")).Truth()) return false;   // SetGhost: takes no damage (ponytail: essential / protected not read)
	static TArray<TPair<uint32, FString>> Kills; static bool bRead = false;       // ponytail: read once a run (one load order)
	if (!bRead) { bRead = true; for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("IDLE")) { FIdle I; if (GameFiles::Idle(Game, It.Value, I) && I.Event.StartsWith(TEXT("pa_"), ESearchCase::IgnoreCase) && I.Event.Contains(TEXT("Kill"))) Kills.Add({It.Key, I.Event}); } }
	TArray<int32> Order;
	for (int32 i = 0; i < Kills.Num(); ++i) if (PlayerBody->Beh->EventNames.Contains(Kills[i].Value) && T.Beh->EventNames.Contains(FHkBehavior::PairedPartnerEvent(Kills[i].Value))) Order.Add(i);
	for (int32 i = Order.Num() - 1; i > 0; --i) Order.Swap(i, FMath::RandRange(0, i));   // a random one of those that fit
	for (const int32 k : Order)
	{
		const FString& Ev = Kills[k].Value;
		if (PlayerBody->Beh->Event(PlayerBody->Run, Ev) <= 0) continue;            // the player's graph did not take it (its weapon or state): the next
		const FVector Feet = Pc->GetActorLocation() - FVector(0, 0, Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
		T.Lead->SetWorldLocationAndRotation(Feet, FRotator(0, Pc->GetActorRotation().Yaw + 90, 0), false, nullptr, ETeleportType::TeleportPhysics);   // the mark: the lead's feet and heading, at once (ponytail: m_fGetToMarkTime slide not read; OpenSky keeps the lead still too)
		if (T.Body) { T.Body->SetWorldLocation(Feet + FVector(0, 0, T.Body->GetScaledCapsuleHalfHeight())); T.Body->SetCollisionEnabled(ECollisionEnabled::NoCollision); }   // on the mark its capsule would push the player's
		const int32 Took = T.Beh->Event(T.Run, FHkBehavior::PairedPartnerEvent(Ev));
		Pairs.Add({PlayerRef, T.Ref, Ev, 30.f});
		UE_LOG(LogDovahWorld, Display, TEXT("player kill move %s on %s (%s, %.1f damage vs %.1f health): partner half %d transitions"), *Game.Records.FindRef(Kills[k].Key).Edid, T.Mind ? *T.Mind->Name : TEXT("an actor"), *Ev, Dmg, T.Health, Took);
		if (Weapon.Skill >= 0) UseSkill(Weapon.Skill, Weapon.Damage);   // base damage (as HitActor)
		if (T.Mind) { T.Mind->bHostile = false; T.Mind->bFlee = false; T.Mind->Route.Reset(); }   // it leaves the fight; the mind goes when it really dies (below)
		KillMoveVictim = T.Ref; StartKillCam(Pc, T, Knob(TEXT("DK_KILLCAM_MAX"), 10), 1.f);   // world pace 1: no CAMS time mults read; knob DK_KILLCAM_MAX s: the most it lasts (ours)
		return true;
	}
	return false;
}

void ADovahWorld::StartKillCam(ADovahCharacter* Pc, FPoser& T, float Seconds, float Slow)
{
	if (!T.Lead || !T.Ref || bKillCamOn) return;
	KillCamTarget = T.Ref; KillCamUntil = FPlatformTime::Seconds() + Seconds; KillCamSlow = Slow;
	const FVector C = Pc->GetActorLocation(), Rt = Pc->GetActorRightVector(); KillCamSide = Rt;
	FCollisionQueryParams Q(TEXT("KillCam"), false, Pc); FHitResult H;
	for (const FVector& S : {Rt, -Rt, -Pc->GetActorForwardVector()})
		if (!GetWorld()->SweepSingleByChannel(H, C, C + S * 150 * GameXform::CM, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(16.4f * GameXform::CM), Q)) { KillCamSide = S; break; }
}

void ADovahWorld::TickKillCam(ADovahCharacter* Pc)
{
	const double Now = FPlatformTime::Seconds();
	if (KillMoveVictim && !Pairs.ContainsByPredicate([this](const FPairRun& P) { return P.Partner == KillMoveVictim; }))   // the pair ended: a victim its half never killed dies now; the eye stays half a second (ours)
	{
		if (FPoser* V = PoserOf(KillMoveVictim); V && !V->bDead) { V->Health = 0; Die(*V); if (V->bDead) V->Mind.Reset(); }
		KillMoveVictim = 0; KillCamUntil = FMath::Min(KillCamUntil, Now + 0.5);
	}
	FPoser* T = KillCamTarget ? PoserOf(KillCamTarget) : nullptr;
	const bool bOn = KillCamUntil > Now && T && T->Lead;
	if (bOn != bKillCamOn)
	{
		bKillCamOn = bOn; APlayerController* Ctl = Cast<APlayerController>(Pc->GetController());
		UGameplayStatics::SetGlobalTimeDilation(this, bOn ? KillCamSlow : 1.f);    // the camera runs at real time (FPlatformTime), the world slower
		if (bOn) { bKillCamThird = Pc->bThird; Pc->bThird = true; if (Ctl) Pc->DisableInput(Ctl); Pc->Wish = FVector2D::ZeroVector; Pc->bAttack = Pc->bBlock = false; }   // the body drawn; no keys while it plays (held keys let go: their release would be lost)
		else { Pc->bThird = bKillCamThird; Pc->Eye->SetRelativeRotation(FRotator::ZeroRotator); KillCamTarget = 0; if (Ctl) Pc->EnableInput(Ctl); }   // the player's own view back
		UE_LOG(LogDovahWorld, Display, TEXT("kill cam %s (world pace %.2f)"), bOn ? TEXT("on") : TEXT("off"), bOn ? KillCamSlow : 1.f);
	}
	if (!bOn) return;
	static const FName Com(TEXT("NPC COM [COM ]"));
	const FVector Chest = (T->Rag ? T->Rag->GetBoneLocation(Com) : T->Lead->GetBoneIndex(Com) != INDEX_NONE ? T->Lead->GetBoneLocation(Com) : T->Lead->GetComponentLocation() + FVector(0, 0, 70)) + FVector(0, 0, 20 * GameXform::CM);   // ponytail: COM + 20 units for the chest
	const FVector Want = Chest + KillCamSide * Knob(TEXT("DK_KILLCAM_DIST"), 167) * GameXform::CM + FVector(0, 0, 20 * GameXform::CM);   // knob DK_KILLCAM_DIST: eye to chest, game units (ours: the orbit distance)
	FCollisionQueryParams Q(TEXT("KillCam"), false, Pc); if (T->Body) Q.AddIgnoredComponent(T->Body); if (T->Rag) Q.AddIgnoredComponent(T->Rag); FHitResult H;
	const FVector Eye = GetWorld()->SweepSingleByChannel(H, Chest, Want, FQuat::Identity, ECC_Camera, FCollisionShape::MakeSphere(16.4f * GameXform::CM), Q) ? H.Location : Want;
	Pc->Eye->SetWorldLocationAndRotation(Eye, (Chest - Eye).Rotation());
}
