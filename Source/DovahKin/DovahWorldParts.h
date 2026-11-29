// DovahWorldParts.h: what every part of ADovahWorld shares (split of DovahWorld.cpp into area files, 2026-11-07, mechanical: no logic
// changed). The parts: DovahWorld.cpp (start-up, Tick), DovahWorldBuild.cpp (cells, models, ground, grass), DovahSky.cpp (light, sky, weather, doorways), DovahActors.cpp (bodies, AI),
// DovahPlayer.cpp (keys, moves, combat, saves), DovahQuests.cpp (quests, scenes, the world natives), DovahHud.cpp (HUD, menus),
// DovahFx.cpp (particles, sounds), DovahTests.cpp (compare spots, self-ending tests). Rules for all of them: facts only (values from
// the records, or measured), mods work automatically (general readers, no per-object code), one natives table (DovahNatives.cpp).
#pragma once
#include "DovahWorld.h"
#if WITH_EDITOR
#include "Editor.h"
#include "LevelEditorViewport.h"
#endif
#include "DovahLooks.h"
#include "NifFile.h"
#include "Async/Async.h"
#include "DDSFile.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/TextureCube.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "ContentStreaming.h"
#include "Engine/Engine.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/LightComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerInput.h"
#include "Camera/CameraComponent.h"
#include "Misc/ScopeExit.h"
#include "Engine/OverlapResult.h"
#include "UnrealClient.h"
#include "GameFramework/SpringArmComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "Components/CapsuleComponent.h"
#include "Components/InputComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/AudioComponent.h"
#include "Sound/SoundWaveProcedural.h"
#include "Components/StaticMeshComponent.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Components/BoxComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "Engine/Canvas.h"
#include "SwfFile.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "HAL/FileManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RHIStats.h"
#include "DynamicRHI.h"
#include "StaticMeshAttributes.h"
#include "TextureResource.h"
#include "StaticMeshResources.h"
#include "SkeletalMeshAttributes.h"
#include "SkeletalMeshTypes.h"
#include "SkinnedAssetCompiler.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "BoneWeights.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/LocalFogVolumeComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/GameViewportClient.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "ImageUtils.h"
DECLARE_LOG_CATEGORY_EXTERN(LogDovahWorld, Log, All);

// Shared helpers (defined in DovahWorld.cpp unless said).
TMap<FString, FString>& LiveKnobs();
FString KnobText(const TCHAR* Name);
TMap<FString, FString>& KnobEnv();   // cached environment reads (DovahWorld.cpp): Reset() after SetEnvironmentVar
float Knob(const TCHAR* Name, float Default);
struct FGfxRow { const TCHAR* Knob; const TCHAR* Cvar; const TCHAR* Preset[6]; const TCHAR* Group; const TCHAR* Label; const TCHAR* Opts; float Min, Max; };   // one live graphics setting (the table in DovahWorld.cpp)
TConstArrayView<FGfxRow> GfxTable(); FString GfxNow(const FGfxRow& R); int32 GfxPreset(); void GfxSetPreset(int32 Col); void SetKnob(const FString& Name, const FString& Value); void GraphicsKnobs();
FString SettingsFolder(); TMap<FString, FString>& SettingsOverrides(); bool SaveSettingsOverrides();
void SettingsRenderer(); float SettingsFov(class UCameraComponent* Eye);
FString SettingsTweakLines(); void SettingsIniRead(const TCHAR* Key);   // the page's INI tweaks as "key=value" lines (put in front of the INI text at start); a key the world asked for
bool SettingsRestartAsked(); void SettingsRestart();                    // RESTART TO APPLY clicked: quicksave first, then SettingsRestart starts the game again and quits this one
bool SettingsResume(); int32& SettingsResumeStep();                    // started by RESTART TO APPLY (DK_RESUME=1): no start menu; step 0 load the quicksave, 1 open the Journal's System page, 2 open the page, 3 done
bool Ue5MenuInput(class FSwfPlayer& M, class APlayerController* Pc, int32 Width, int32 Height); // true: custom System sidebar/page consumed this frame's input
TMap<FString, double>& Ue5Prefs(); void Ue5SavePrefs();
void Ue5MenuTick(class FSwfPlayer& M, int32 Do);   // the pause menu's UE5 SETTINGS row (DovahHud.cpp): Do 0 = each frame, 1 = accept pressed, 2 = open it now (check), -1 = a new movie
bool Ue5MenuAsk(const FString& Name, TArray<TArray<TPair<FString, FSwfPlayer::FArg>>>& Rows);   // its lists, when the movie asks for options while it is open
bool Ue5MenuChange(class FSwfPlayer& M, int32 Id, double Value);   // one of its rows changed (true = it was ours)
float PackInputNumber(const FPackage::FInput* I);   // a package input's number (DovahActors.cpp InputNumber; Procedures.cpp uses it too)
void MusicMoment(const FString& TagOrEdid);   // a special music moment: DOBJ tag (DTMS / LUMS / DCMS) or MUSC editor ID (DovahFx.cpp)
void MusicDiscovered(uint32 MarkerType);      // discovery music by map marker TNAM type (DovahFx.cpp)
void MusicCleared(uint32 Location);           // DCMS when this LCTN (LocTypeClearable) turns cleared (DovahFx.cpp)
bool QuestItem(struct FQuestRun& R, uint32 Item);   // held by a running quest's Quest Object alias (DovahNatives.cpp)
float ThirdPersonArm();   // the third-person orbit distance, cm (DovahPlayer.cpp; OpenSky player-camera.md)
double PeakGB();
FString TestLine(bool bPass, const FString& Why, double Secs);
FTransform UeXf(const FNifXf& X);
FTransform UeLocal(const FHkBone& B);
void OutExposureRange(FPostProcessSettings& Pp);
void BloomFrom(FPostProcessSettings& Pp, const float* Hdr);
FString TexPath(FString P);
EPixelFormat PixelFormat(UE::DDS::EDXGIFormat F);
void BuildMesh(UStaticMesh* SM, FMeshDescription& MD, bool bHit);
FLinearColor Lin(const FColor& C);
void LampLook(class UPointLightComponent* P, float Fade, const FLinearColor& Col, float RadiusCm);   // a lamp / torch / fire light's strength, colour and reach (DovahWorldBuild.cpp)
void InSpace(USceneComponent* C, bool bInside);
FVector EyeAt(ACharacter* Pawn);                                                 // DovahSky.cpp
extern bool GUseDoor;                                                          // DovahSky.cpp (Doorway); set by the DK_AUTOWALK test in Tick

static constexpr float CellUnits = 4096.f;    // one exterior cell, game units
static constexpr float DecalLift = 3.f;       // decals lifted off the surface below, game units (as the earlier Python version)
static constexpr double Limit = 0.90;         // stop loading at 90% RAM / graphics memory (author's choice)
static const float BinormalSign = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_FLIP_GREEN")).IsEmpty() ? -1.f : 1.f;   // test knob: bump direction A/B
static constexpr float GroundRepeats = 24.f;  // ground textures repeat this often per cell: game measured 24.1 (DumpRefs -Compare, field spot, 2026-11-01; the road spot's 22.6 is the road models, not ground)
static int32 GraphHand(int32 DnamAnim) { return DnamAnim == 9 ? 12 : DnamAnim; }   // WEAP DNAM anim type -> the graph's hand number: same 0-8, DNAM 9 crossbow = graph 12 (graph 9 = spell; OpenSky combat-graph-names.md; DNAM 9 = crossbow: unproven)
static const float EmitScale = Knob(TEXT("DK_EMIT"), 0.2f);   // the one game-to-UE glow unit (lit parts' emit x glow map): fitted 2026-11-02 on Riverwood windows at 20.5h, before the grade (game pane up to 196 172 117; ours at 1: 244 243 226)
static float OutCubeScale() { return Knob(TEXT("DK_OUT_CUBE"), 6); }   // the weather's ambient cube outside at night (TickSky): fitted 2026-11-03 on the Riverwood right-house wall, 20.5h SkyrimClear, grade on (game 18 35 46; 4: 5 12 19, 6: 16 30 38, 8: 31 48 58)
static float OutCubeDay() { return Knob(TEXT("DK_OUT_CUBE_DAY"), 2); } // ... by day and sunrise: 6 drowned the sun (fixed exposure, sun x3 lit the road only +18%: 85% was the cube) -> flat, cyan;
	// 2 (2026-11-04, ours/game mean): road 0.90, street 1.14, street_8 1.0-1.3 (blue), road_am 1.0, river_eye 1.15. Sunset kept at the night number (dusk fit 6: 0.9-1.1).
static const float LightScale = Knob(TEXT("DK_LIGHT"), 2.8f);   // the one game-to-UE light unit: UE strength per game light "fade" (all else from the files). Fitted 2026-11-02 on the inn (inn_n + inn_e, fixed exposure inside): at 4 ours was 1.43x the game's light
static const TCHAR* GroundDefault = TEXT("textures\\landscape\\dirt02.dds");   // quadrants with no base layer (as the earlier Python version)
static const TMap<FString, FPapVal>* StateOf(const FQuestRun* Q, uint32 Form) { return Q ? Q->State.Find(FPapObj{Form, -1}) : nullptr; }   // a form's script state (DovahTown, DovahActors PoseMods)
// Detection level per observer (OpenSky detection-constants.md, its own constants: no game setting holds them).
static constexpr float FullDetectionValue = 25, DetectGain = 100, DetectDecay = 20, SuspiciousLevel = 25, DetectedLevel = 100;
static constexpr uint32 PlayerRef = 0x14;                                    // the player's REFR

struct ADovahWorld::FModel
{
	FNif Nif;
	TMap<FString, TArray<uint8>> Tex;          // texture path -> DDS bytes
	FString Model;
	FString Error;
};

// The moving parts of one model in one cell: one instance per placed copy, moved every frame.
struct ADovahWorld::FMover
{
	UInstancedStaticMeshComponent* Draw = nullptr;
	TSharedPtr<FNif> Anims; int32 Anim = -1;
	TArray<FTransform> Where;                  // each copy's placement
	TArray<uint32> Refs;                       // each copy's placed ref (ADovahWorld::RefSeqs picks its sequence)
	FIntPoint Cell;
};

struct ADovahWorld::FFx
{
	struct FBit { FVector Pos, Vel; float Age, Life, Size, Angle, Spin; int32 Frame; uint16 Gen = 0; };   // world, UE cm; Gen: spawn generation (NiPSysSpawnModifier)
	TSharedPtr<TArray<FNifParticles>> Defs; int32 Def = 0;
	const FNifParticles& P() const { return (*Defs)[Def]; }
	TSharedPtr<FNif> Own;                      // the system's model's moving nodes (P().Anim)
	TSharedPtr<FNif> Holder; int32 HolderAnim = -1;   // addon: the moving node of the model it hangs on
	FTransform Pre, Post;                      // world = Pre * (holder node now) * Post; Pre = the addon spot, Post = the placed object
	FIntPoint Cell;
	UInstancedStaticMeshComponent* Draw = nullptr;
	float Carry = 0;                           // part of a particle owed by the birth rate
	FVector LastAt = FVector::ZeroVector; bool bLastAt = false;   // the emitter spot last frame (BSPSysInheritVelocityModifier)
	bool bAlwaysOn = false;                    // made by MakeFx (casting, sprays): emits while it lives (ponytail: when the game starts their sequences is not known yet)
	bool bOwnView = false; FRotator View;   // faces this view, not the player's camera (the start menu's logo camera)
	FRandomStream Rng;
	TArray<FBit> Bits;
};

// A race's Havok skeleton, in UE space (y mirrored like UeXf: turn (-x, y, -z, w), spot (x, -y, z) cm).
struct ADovahWorld::FSkel
{
	FString Kind;                               // actor folder (before "\character assets"): its animations live under Kind\animations
	TArray<FName> Names; TArray<int32> Parents; // parents always come before children (DumpRefs -Hkx)
	TArray<FTransform> Model;                   // rest pose, model space
	TArray<FHkBone> Rest;                       // rest pose, parent space, game units (Havok's own)
	FString Hkx; class UPhysicsAsset* Phys = nullptr; bool bPhysTried = false;   // the skeleton .hkx (its ragdoll), the UE physics asset made from it (held in ADovahWorld::KeepAlive)
};

// One actor's AI packages (Think, at the end of this file).
struct ADovahWorld::FMind
{
	uint32 Ref = 0, Npc = 0, Race = 0;
	bool bHostile = false, bFlee = false;        // after the player hit it: fights (AIDT confidence above Cowardly) or runs (ponytail: the game's own rule is not known yet)
	float CombatTick = 0, AttackWait = 0, Reach = 0, Damage = 0, StallAt = -1; int32 HandType = 0;   // its weapon (CNTO) or the race's unarmed damage / reach
	float Stamina = 0, StaminaMax = 0, StaminaRegen = 0, SinceStamina = 0, PowerCost = 0; bool bPower = false;
	float Stagger = 0;                            // its weapon's WEAP DNAM stagger (Provoke; PlayerStruck)
	bool bSees = true; FVector3f LastSeen = FVector3f::ZeroVector; float Unseen = 0;   // the player in its line of sight (combat tick), where it last saw the player (game units)   // NPC_ DNAM stamina, race regen %/s; power attack cost (as the player's); this swing is one
	FProjectile ArrowProj; FString ArrowModel; float ArrowDamage = 0, BowDraw = -1, BowHold = 0;   // a bow with arrows in its items: shoots (BowDraw: s drawn, -1 = not; BowHold: release at)
	FString Name;
	TArray<uint32> List;                        // NPC_ packages, in order
	uint32 Pack = 0; FString Proc;              // running package and procedure
	uint32 Cell = 0;                            // interior the actor is in (hidden), 0 = the open world
	FVector3f Pos = FVector3f::ZeroVector;      // game units (open world: the body; inside: its spot in Cell)
	FVector3f StartPos = FVector3f::ZeroVector; uint32 StartCell = 0;   // where the package started
	uint32 HomeCell = 0; FVector3f Home = FVector3f::ZeroVector;     // the editor location (ACHR spot)
	TArray<FVector3f> Route; int32 Next = 0; uint32 RouteCell = 0;    // RouteCell: a walk inside that interior (hidden unless it is built)
	FVector3f After = FVector3f::ZeroVector;    // a patrol: the marker after the route's end (steered at past the end, so the turn starts before the marker, as real Skyrim's cart horse turns)
	uint32 Door = 0; bool bOut = false;         // at the route's end go through this door (interior side ref), out or in
	struct FGoal { uint32 Cell = 0; FVector3f At = FVector3f::ZeroVector; float Radius = 0; bool bOk = false; uint32 Ref = 0; FString What; } Goal;
	TArray<int32> Steps; int32 Step = 0;        // the package's procedures (tree branches) in run order, and which runs
	float Energy = 50;      // the Sandbox procedure's Energy input, 0-100 (default 50: OpenSky sandbox.md)
	bool bWander = false, bDone = false, bMoving = false, bSent = true; uint32 BodyIn = 0;   // BodyIn: where the body is drawn: 0 outside, an interior (at its shift), Hidden
	float SentFor = 0, BodyAt = 0;
	static constexpr uint32 Hidden = ~0u;
	float Pause = 0, Speed = 80, TurnRate = 180, MoveTurn = 180, Walked = 0, Since = 0, Repick = 0;   // units/s, degrees/s
	bool bRepeat = false, bPlanWait = false; double PlannedAt = -1e9; FVector3f PlannedPos = FVector3f::ZeroVector;   // a "Repeat when Complete" tree waits Pause s before its next round; a route waits for the AI limit (Plan); when and where its last route was made
	float PatrolWait = 0; uint32 Waited = 0;    // at a patrol marker with patrol data (REFR XPRD idle time, s): waiting there; the marker it last waited at
	uint32 Spot = 0;                            // the furniture / idle marker it sandboxes at (0 = a plain navmesh spot)
	float BumpFor = 0; bool bBump = false;      // s the player has stood too close; walking aside
	uint32 ScriptPack = 0;                      // AddScriptPackage's package: picked first, no schedule / conditions (OpenSky package-schedules.md); no native sets it yet
	uint32 Lists[5] = {}; bool bLists = false;  // NPC_ ECOR combat, SPOR spectator, OCOR observe dead body, GWOR guard warn, DPLT default (FLST), read on the first pick
	bool bOverride = false;                     // its package is a combat override (ECOR): runs it in place of the built-in fight
	int32 Seat = -1; uint8 Sitting = 0, SeatType = 0; uint16 Entry = 0;   // furniture: marker index; GetSitting 0 / 2 / 3 / 4 (CK wiki); marker type 1 sit 2 sleep 4 lean; entry side bit (1 front 2 behind 4 right 8 left 16 up)
	bool bAtSpot = false, bFaced = false, bIdleTimed = true;   // stopped at its sandbox spot (SpotIdle); faced it; the started idle's clip length read
	float IdleWait = 0, StandMoved = 0; int32 IdleLast = -1; TArray<uint32> IdlesDone;   // s to the next idle pick / end of getting up; P.Moved when it got up; IDLA entry last played; do-once idles played here
	FVector3f Came = FVector3f::ZeroVector;     // where its last route leg started (a seat's entry side)
	float Detect = 0, DetectFor = 0; bool bLos = false; FVector3f Search = FVector3f::ZeroVector;   // detection level of the player 0-100 (DetectPlayer), s since the last evaluation, its last sight ray, place to look
	float GuardHold = 0;                        // s a guard waits before it confronts the player again (no dialogue menu: one game hour; GuardTick)
	float SocialWait = -1, SocialFor = 0; FVector3f SocialAt = FVector3f::ZeroVector;   // s to its next random-conversation try (-1 = not rolled), s since its last social pass, where it stood then (SocialTick)
	uint8 Favor = 0; uint32 FavorRef = 0; float FavorWait = 0;   // follower command mode: 0 off, 1 waits for an order, 2 walks to it, 3 waits at a ground spot; the target ref (0 = ground); s left there (FavorTick)
	TArray<uint32> Spells; bool bSpellsRead = false; float Magicka = 0, MagickaMax = 0, MagickaRegen = 0, CastFor = -1; uint32 CastSpell = 0;   // AI spell use (Think): combat spells (SPEL), read on the first fight tick; magicka; s into the cast (-1 none) and its spell
};

struct ADovahWorld::FPoser
{
	UPoseableMeshComponent* Lead = nullptr;     // the actor's bones; its other skinned parts follow it
	TSharedPtr<FSkel> Sk;
	FIntPoint Cell;
	float Phase = 0;                            // clip start offset (s)
	TArray<FVector> Prev;                       // check: bone spots at the first sample
	TSharedPtr<FHkBehavior> Beh; FHkBehavior::FRun Run;   // the race's behavior graph and this actor's place in it
	FString VehicleIdle;                         // seat event applied to this body (a rebuilt body starts empty)
	const FHkAnimData::FProject* Mo = nullptr;  // the project's root motion
	TArray<USkinnedMeshComponent*> Parts;       // every skinned part (all move with the root motion)
	TArray<UPoseableMeshComponent*> Loose;      // parts with bones not in the skeleton (horse harness straps): own copy of the lead's pose; their extra bones set by whoever owns them (cart shafts)
	float Moved = 0;                            // check: cm moved by root motion
	TArray<FHkBehavior::FClip> PrevPlay; float PrevMoved = 0;   // check: clips and distance at the first sample
	TArray<FHkBehavior::FClip> Playing;         // last tick's clips (check log)
	TSharedPtr<FMind> Mind;              // its AI packages (none for actors without a package list)
	bool bPlayer = false;                       // the player: moved by its capsule, not root motion
	uint32 Ref = 0;                             // its placed ref (ACHR), 0 = the player
	float Armor = 0;                            // worn armor rating (ARMO DNAM added)
	uint32 Footsteps = 0;                       // its footstep set (FSTS), 0 = silent
	UCapsuleComponent* Body = nullptr;          // blocks the player (ponytail: the player's capsule size; the game's character controller size is not read)
	UStaticMeshComponent* Weapon = nullptr; FString WeaponModel;   // a fighting NPC's weapon (held in ADovahWorld::KeepAlive): on its Prn node, in the hand after its weaponDraw note
	float Health = -1;                          // -1 = not hit yet (then: its NPC_ DNAM Health)
	bool bDead = false; USkeletalMeshComponent* Rag = nullptr; float DeadFor = 0, DeadZ = 0;   // ragdoll: physics poses the body (Rag held in ADovahWorld::KeepAlive)
	double DiedAt = 0;                          // world time of death (Die: the excess-dead rule takes the oldest)
	float HitDmg = 0; double HitAt = -1e9; uint8 HitKind = 0; FVector HitFrom = FVector::ZeroVector;   // the last landed hit (HitActor; the player's: Think): damage, world time, 0 melee / 1 arrow / 2 spell, the attacker's spot (UE) -> Die's push
	float DownFor = -1; FVector PushVel = FVector::ZeroVector; float PushFor = 0;   // knocked down: s on the ground (-1 standing; Rag is set while down); knockback slide (cm/s) and its s left (KnockTick)
	struct FFlight { uint8 Phase = 0; int8 Flyer = -1; bool bLandSent = false; float T = 0, Speed = 0, Radius = 0, Breath = 6; FVector Centre = FVector::ZeroVector, LandAt = FVector::ZeroVector; uint32 Perch = 0; } Fly;   // dragon flight (DovahTown FlyTick): GetFlyingState phase, graph flies (-1 unknown), landing event raised; s in phase, game units/s, circle radius (game units), s to the next breath; circle centre / landing spot (UE); perch FURN ref
	USkinnedMeshComponent* Face = nullptr;      // the part with face morphs (MakeBody: a poseable follower; FaceTick sets its weights)
	float LookYaw = 0, LookPitch = 0, LookHold = 0, LookFor = 0; bool bLookTurning = false; uint32 LookAt = 0;   // head tracking (PoseMods): turn now (degrees, + left / up), s left on the player, s left on a given target (Speak)
	TMap<FName, float> Expr; float BlinkIn = 1, BlinkT = -1;   // face: automatic weights now; s to the next blink, s into it (-1 none)
	FLipTrack Lip; float LipT = -1, SpeakFor = 0, EmotionValue = 0; uint32 Emotion = 0; FVector3f LipHead = FVector3f::ZeroVector;   // the line said now (Speak): lip track + its time (-1 none), s left, TRDT emotion; the track's head pitch, roll, yaw (radians)
};


namespace Pk   // numbers behind the names xEdit shows, learned from the player's game files by DumpRefs -Packages ("names" / "flags" lines)
{
	enum ELoc : int32 { NearRef = 0, InCell = 1, NearPackStart = 2, NearEditor = 3, LinkedRef = 6 };
	enum ETarget : int32 { SpecificRef = 0, TObjectID = 1, TObjectType = 2, TLinkedRef = 3, TSelf = 6 };
	enum EFunc : uint16 { GetDistance = 1, GetCurrentTime = 18, GetDisabled = 35, GetDead = 46, GetStage = 58, GetStageDone = 59, IsRaining = 62, GetInFaction = 71, GetGlobalValue = 74, GetIsID = 72, GetFactionRank = 73, IsSnowing = 75,
		GetDestroyed = 203, IsScenePlaying = 248, IsInInterior = 300, HasLinkedRef = 362, GetQuestCompleted = 543, IsInScene = 590, GetNumericPackageData = 612
		, GetLineOfSight = 27, GetDetected = 45, GetSitting = 159, IsCurrentFurnitureRef = 162,   // proven: DumpRefs check against xEdit's names
		IsFurnitureAnimType = 613, IsFurnitureEntryType = 614 };   // proven: xEdit wbDefinitionsTES5.pas condition table
	constexpr uint32 RunSubject = 0, RunReference = 2, RunCombatTarget = 3;   // Run On (OpenSky conditions.md: 3 combat target, 5 quest alias, 7 event data; 4 Linked Reference, 6 Package Data: not run)
	constexpr uint32 FlagPreferredSpeed = 13;               // PKDT general flag "Preferred Speed"
	constexpr uint8 SpeedRun = 2;                           // Preferred Speed: 0 Walk, 2 Run, 3 Fast Walk
}



// Frame split (author's choice, 2026-11-13): where each frame's time goes. FrameSplit::Lap("part") books the time since the last lap to that
// part (the world's Tick laps its parts in order); FrameSplit::FScope times one block (the HUD). FrameSplit::Report(Dt), first in
// the world's Tick, books the frame just done: every 5 s a "frame:" log line (ms per part, biggest first), a "slow frame" line for
// any frame over 100 ms (its parts), and each part as CSV stat "DK/<part>" while csvprofile records (DovahWorld.cpp).
namespace FrameSplit
{
	inline TMap<FName, double>& Parts() { static TMap<FName, double> M; return M; }   // this frame: seconds by part
	inline double& LastLap() { static double T = 0; return T; }
	inline void Lap(const TCHAR* Part) { const double T = FPlatformTime::Seconds(); Parts().FindOrAdd(Part) += T - LastLap(); LastLap() = T; }
	struct FScope { FName Part; double T0; explicit FScope(const TCHAR* In) : Part(In), T0(FPlatformTime::Seconds()) {} ~FScope() { Parts().FindOrAdd(Part) += FPlatformTime::Seconds() - T0; } };
	void Report(float Dt);
}
