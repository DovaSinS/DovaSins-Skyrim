// The game world while playing: reads the game's plugins and archives, then loads the open world (Tamriel) cell by
// cell, nearest to the player first, outward until done or until the PC reaches 90% of RAM or graphics memory.
// Each cell: ground (LAND heights, texture layers, colours), water, placed models, lights. Cells near the player also
// get collision: the ground itself and each model's own Havok shapes. Models and textures come straight from the
// archives (nothing copied). Paths (this PC, from Edit.bat):
//   DK_GAME_DATA = the game's Data folder, DK_LOAD_ORDER = a plugins.txt with the load order.
#pragma once
#include "GameFramework/GameModeBase.h"
#include "GameFramework/Character.h"
#include "GameFramework/Actor.h"
#include "GameFramework/HUD.h"
#include "ShowFlags.h"
#include "Engine/Scene.h"
#include "GameFiles.h"
#include "NifFile.h"
#include "HavokFile.h"
#include "PexFile.h"
#include "DovahWorld.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UTexture2D;
class UMaterialInstanceDynamic;
class UCameraComponent;
class USkeletalMesh;
class UAudioComponent;

struct FSoundWav { int32 Rate = 0, Channels = 0; TArray<uint8> Pcm; };   // one wav file: 16-bit PCM (Rate 0 = not read)

// Base of every Papyrus script turned into a Blueprint (FPex::MakeBlueprints, DumpRefs -Scripts= -Make): one object per
// form a script is attached to. The helpers below are the Papyrus rules the generated graphs call (as in the author's earlier Python VM).
UCLASS(Blueprintable, BlueprintType)
class UDovahScript : public UObject
{
	GENERATED_BODY()
public:
	UPROPERTY(BlueprintReadOnly, Category = Papyrus) int32 PapForm = 0;        // the form (placed ref, quest...) it is attached to
	UPROPERTY(BlueprintReadOnly, Category = Papyrus) int32 PapAlias = -1;      // or a quest's alias (PapForm = the quest), as FPapObj
	UPROPERTY(BlueprintReadWrite, Category = Papyrus) FString PapState;        // Papyrus state ("" = the empty state)

	// The compiler puts the same GotoState / GetState in every script (14,618 of 14,619, checked): kept once, here.
	UFUNCTION(BlueprintCallable, Category = Papyrus) void GotoState(const FString& NewState);   // onEndState, the new state, onBeginState
	UFUNCTION(BlueprintCallable, Category = Papyrus) FString GetState() const { return PapState; }
	UFUNCTION(BlueprintCallable, Category = Papyrus) void PapNative(const FString& Name);   // a game engine command not built yet: counted, logged once
	UFUNCTION(BlueprintPure, Category = Papyrus, meta = (DeterminesOutputType = "Class")) static UDovahScript* PapGlobal(TSubclassOf<UDovahScript> Class);   // a global function's owner (the class default)
	UFUNCTION(BlueprintPure, Category = Papyrus) static int32 PapIDiv(int32 A, int32 B) { return B ? A / B : 0; }   // Papyrus: no error on /0
	UFUNCTION(BlueprintPure, Category = Papyrus) static int32 PapIMod(int32 A, int32 B) { return B ? A % B : 0; }   // sign of A, like C
	UFUNCTION(BlueprintPure, Category = Papyrus) static double PapFDiv(double A, double B) { return B ? A / B : 0; }
	UFUNCTION(BlueprintPure, Category = Papyrus) static bool PapStrEq(const FString& A, const FString& B) { return A.Equals(B, ESearchCase::IgnoreCase); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static int32 PapStrCmp(const FString& A, const FString& B) { return A.Compare(B, ESearchCase::IgnoreCase); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static FString PapIntStr(int32 V) { return FString::FromInt(V); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static FString PapFloatStr(double V) { return FString::Printf(TEXT("%f"), V); }   // unchecked: the game's float text
	UFUNCTION(BlueprintPure, Category = Papyrus) static FString PapBoolStr(bool V) { return V ? TEXT("True") : TEXT("False"); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static FString PapObjStr(UObject* V);   // unchecked: the game's "[Script <form>]" text
	UFUNCTION(BlueprintPure, Category = Papyrus) static int32 PapStrInt(const FString& V) { return FCString::Atoi(*V); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static double PapStrFloat(const FString& V) { return FCString::Atod(*V); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static int32 PapFloatInt(double V) { return int32(V); }   // towards 0
	UFUNCTION(BlueprintPure, Category = Papyrus) static bool PapObjBool(UObject* V) { return V != nullptr; }
	UFUNCTION(BlueprintPure, Category = Papyrus) static bool PapStrBool(const FString& V) { return !V.IsEmpty(); }
	UFUNCTION(BlueprintPure, Category = Papyrus) static bool PapObjEq(UObject* A, UObject* B);   // the same form (one form can be several script objects + handles)
	// Scripts in play as Blueprints (FBlueprintHost, DovahScriptHost.cpp):
	UFUNCTION(BlueprintPure, Category = Papyrus, meta = (DeterminesOutputType = "Class")) static UDovahScript* PapCast(UObject* Obj, TSubclassOf<UDovahScript> Class);   // Papyrus "as": None when the form is not that script
	UFUNCTION(BlueprintCallable, Category = Papyrus, meta = (Latent, LatentInfo = "LatentInfo", HidePin = "Ctx", DefaultToSelf = "Ctx")) static void PapWait(UObject* Ctx, const FString& Name, double Seconds, FName Frame, FLatentActionInfo LatentInfo);   // a native that waits (Utility.Wait ...): the library call, then the wait it asks for
	// A script function that can wait is an event (author's choice, 2026-11-07). Its run count tells a caller when it is done:
	// N = PapBefore(callee, F); call F; PapAwait(callee, F, N) goes on once the count is back to N (at once if it already is).
	// A loop gives way each time round: Cost = its body's Papyrus instructions, paid from the VM's per-tick budget; once that is spent the run goes on next tick.
	UFUNCTION(BlueprintCallable, Category = Papyrus, meta = (Latent, LatentInfo = "LatentInfo", HidePin = "Ctx", DefaultToSelf = "Ctx")) static void PapYield(UObject* Ctx, int32 Cost, FName Frame, FLatentActionInfo LatentInfo);
	UFUNCTION(BlueprintCallable, Category = Papyrus) void PapEnter(FName Fn, FName Frame);   // Frame: its members' prefix: locals start at their defaults each run
	UFUNCTION(BlueprintCallable, Category = Papyrus) void PapLeave(FName Fn);   // and its callers waiting for it go on now (as a Papyrus call returns)
	UFUNCTION(BlueprintCallable, Category = Papyrus) static int32 PapBefore(UDovahScript* Callee, FName Fn);   // with the host: a new call id, taken by the callee's next PapEnter (a caller waits for its own call, not a count)
	UFUNCTION(BlueprintCallable, Category = Papyrus, meta = (Latent, LatentInfo = "LatentInfo", HidePin = "Ctx", DefaultToSelf = "Ctx")) static void PapAwait(UObject* Ctx, UDovahScript* Callee, FName Fn, int32 Before, FName Frame, FLatentActionInfo LatentInfo);   // Frame: the waiting event's member prefix (its per-run notebook, FBlueprintHost::FFrame)
	TMap<FName, int32> PapRunning;                   // event -> how many runs of it are going on
	// Array Find / RFind with a start index (Papyrus Find(value, start)): any element type, compared like ==.
	UFUNCTION(BlueprintPure, CustomThunk, Category = Papyrus, meta = (ArrayParm = "Arr", ArrayTypeDependentParams = "Value")) static int32 PapFind(const TArray<int32>& Arr, const int32& Value, int32 Start, bool bBack);
	DECLARE_FUNCTION(execPapFind);
	static int32 PapFindIn(void* Arr, const FArrayProperty* P, const void* Value, int32 Start, bool bBack);
};

UCLASS()
class ADovahGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ADovahGameMode();
	virtual void StartPlay() override;   // sky, sun, fog, then the world loader
};

// The player: keys from the game's own key map (Interface\Controls\PC\controlmap.txt, added by ADovahWorld::GameKeys),
// mouse to look, K = fly (ours, not in the game). ADovahWorld::PlayerMove sets the speeds, jump and body from the game data.
UCLASS()
class ADovahCharacter : public ACharacter
{
	GENERATED_BODY()
public:
	ADovahCharacter();
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Skyrim|Player") bool bUseSkyrimBody = true; // race BBX + reference scale; false leaves capsule dimensions to Blueprint
	virtual void SetupPlayerInputComponent(UInputComponent* In) override;
	bool bRunHeld = false, bSprint = false, bSneak = false, bAlwaysRun = true, bThird = false, bAutoMove = false;
	int32 Jumps = 0;                             // jump key presses (PlayerMove sends the graph its jump event)
	bool bDrawn = false, bAttack = false, bBlock = false;   // Ready Weapon (toggle), Right Attack/Block and Left Attack/Block held (the game's key names)
	bool bNoPovSwitch = false;                    // the POV key does nothing (DisablePlayerControls cam switch, a kill cam: PlayerMove)
	FVector2D Wish = FVector2D::ZeroVector;      // this tick's move keys: x forward, y right (-1..1)
	bool bTest = false; FVector2D Test = FVector2D::ZeroVector;   // knob DK_PLAYER_TEST: keys pressed by the test instead
	UPROPERTY() TObjectPtr<class USpringArmComponent> Arm;   // camera boom: length 0 = first person
	UPROPERTY() TObjectPtr<UCameraComponent> Eye;            // public: DovahPlayer sets first-person scale and the camera shake on it
private:
	void Forward(float V);
	void Right(float V);
	void Up(float V);
	void Fly();
};

// Dialogue menu rows and lines (DovahQuests.cpp TalkOpen / TalkSay; file scope so ADovahHud, declared first, can hold them)
struct FTalkRow { uint32 Topic = 0, Info = 0; FString Text; bool bNew = true; };   // one dialoguemenu.swf row: text, topicIndex (= Topic), topicIsNew, responseHash (= Info)
struct FTalkLine { FString Text, Fuz; uint32 Emotion = 0, EmotionValue = 0; float Seconds = 0; };   // one response: subtitle, voice file (may be empty), emotion, its time (voice length or reading time)
struct FTalkSaid { uint32 Topic = 0, Info = 0; TArray<FTalkLine> Lines; bool bGoodbye = false, bContinue = false; };   // a line said; bGoodbye: close after it; bContinue (Invisible Continue): say Rows[0] at once after it

// The game's own HUD: Interface\hudmenu.swf from the game's archives (a mod's copy wins: GameFiles::OpenArchives), its own
// ActionScript run by FSwfPlayer, drawn by FSwf into a screen-size texture when something on it changed. Fed the calls the
// game makes (names from SkyrimSE.exe; when and with what: unchecked): Set*MeterPercent(percent, force) on change, SetCompassAngle.
UCLASS()
class ADovahHud : public AHUD
{
	GENERATED_BODY()
public:
	virtual void DrawHUD() override;
	struct FInvRow { FString Name; uint32 Id = 0; int32 N = 0; float Weight = 0; int32 Value = 0; bool bFood = false, bOn = false; };   // one item row of the inventory / container / barter lists
private:
	TWeakObjectPtr<class ADovahWorld> World;
	TSharedPtr<class FSwfPlayer> Swf; bool bTried = false;
	FString ShownSubtitle; bool bSubtitleSwf = false;
	TSharedPtr<class FSwfPlayer> Race; int32 RaceAsked = 0; TArray<uint32> RaceIds;   // the character menu (racesex_menu.swf), what it asked so far, its race list
	UPROPERTY() TObjectPtr<class UTexture2D> RaceTex;
	void TickRaceMenu(class ADovahWorld* W, class APlayerController* Pc);   // the subtitle the HUD shows; whether hudmenu.swf took it
	float Last[4] = {-1, -1, -1, -1};                 // the last health, magicka, stamina percent and heading sent
	TArray<FLinearColor> Px; double DrawMs = 0; int32 Draws = 0; int64 SentRows = 0;
	TBitArray<> PxRows; TMap<const class UTexture2D*, TBitArray<>> TexRows;   // rows of Px that hold pixels; per texture, the rows it got last (Paint redraws and sends only those rows)
	UPROPERTY() TObjectPtr<class UTexture2D> Tex;
	// The game's start menu (Interface\startmenu.swf) over Play's first frames: keys in, its game calls (CONTINUE, NEW, LOAD, QUIT) out.
	TSharedPtr<class FSwfPlayer> Menu; bool bMenuTried = false; int32 MenuAsked = 0;
	UPROPERTY() TObjectPtr<class UTexture2D> MenuTex;
	UPROPERTY() TObjectPtr<class UTextureRenderTarget2D> SRt;     // the game's 3D logo (meshes\interface\logo\logo.nif, the classic one) seen by SCam, drawn behind the menu
	UPROPERTY() TObjectPtr<class USceneCaptureComponent2D> SCam;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> SMesh;
	UPROPERTY() TObjectPtr<class UStaticMeshComponent> SBack;   // the same logo turned round, so its back shows something
	UPROPERTY() TObjectPtr<class UPointLightComponent> SLight;
	bool bSTold = false; bool bOwnMenu = true; bool bMistTried = false; TArray<UPrimitiveComponent*> MistDraws;   // the game's menu mist (its particle systems), drawn in SCam   // the game's own menu files (no menu mod): our own logo, mist and spin are on
	float SYaw = 0, SVel = 0, SLastX = 0; bool bSDrag = false; float SStir = 0;   // the logo's turn (degrees), spin speed, grab with the mouse
	FVector SAt = FVector::ZeroVector, SC = FVector::ZeroVector; FVector SBackAt = FVector::ZeroVector;     // the logo model's spot and its middle (it turns round its middle)
	UPROPERTY() TObjectPtr<class ULocalFogVolumeComponent> SFog;   // the mist round the logo: Unreal's Local Fog Volume (not the game's Interface/INTMenuFogParticles.nif)
	UPROPERTY() TObjectPtr<class UTexture2D> LogoTex;    // our own studio logo (Content/DovahKin/UI/dovahslop_logo.png) over the menu's Bethesda one
	TSharedPtr<class FSwfPlayer> Open(class ADovahWorld* W, const FString& Name);   // a menu movie from the game's archives, its fonts and words linked, started
	void Paint(class FSwfPlayer& P, TObjectPtr<class UTexture2D>& T);               // redrawn when changed, then over the screen
	void TickMenu(class ADovahWorld* W, class APlayerController* Pc);
	// Loading cover, messages, compass, wait (DovahHud.cpp; OpenSky loading-screens / messages / world-map / sleep-wait .md)
	bool TickCover(class ADovahWorld* W, bool bDraw);   // true while the cover (or its fade) shows: no HUD under it
	TSharedPtr<class FSwfPlayer> LoadSwf; int32 LoadAsked = 0; FString LoadTip; double LoadReady = 0, LoadFade = 0; bool bLoadPaused = false;
	UPROPERTY() TObjectPtr<class UTexture2D> LoadTex;
	void TickMessages(class ADovahWorld* W, class APlayerController* Pc); void DrawMessages(class ADovahWorld* W, class APlayerController* Pc);
	TArray<TPair<FString, float>> Notes;              // notifications drawn as plain text (no movie call): text, seconds left
	struct FBoxMsg { FString Text; TArray<FString> Buttons; }; TArray<FBoxMsg> Boxes; int32 BoxPick = 0; bool bBoxInput = false;
	FString HelpEvent, HelpText; float HelpDur = 0, HelpGap = 0, HelpLeft = 0; int32 HelpTimes = 0, HelpShown = 0; bool bHelpOn = false; TSet<FString> HelpDone;
	void TickCompass(class ADovahWorld* W, class APlayerController* Pc);
	int32 CompassFrame = 0; bool bMarksFound = false; TArray<uint32> Marks; TSet<uint32> Found; FVector3f LastCheck = FVector3f(1e9f); TArray<double> LastMarks;
	void TickWait(class ADovahWorld* W, class APlayerController* Pc);
	TSharedPtr<class FSwfPlayer> WaitSwf; int32 WaitAsked = 0, WaitHours = 1; bool bWaitOpen = false;
	UPROPERTY() TObjectPtr<class UTexture2D> WaitTex;
	// Menu mode + game menus (DovahHud.cpp; OpenSky menu-mode / locks / inventory-menu / journal .md)
	struct FMenuOpen { FString Name; bool bPause = true; };
	TArray<FMenuOpen> MenuStack; bool bStackPaused = false, bStackInput = false;   // open menus (top last); the pause and input switch they set
	bool PushMenu(const FString& Name, bool bPause = true); void PopMenu(const FString& Name); void SyncMenus(class APlayerController* Pc);
	void TickLockMenu(class ADovahWorld* W); TSharedPtr<class FSwfPlayer> LockSwf; bool bLockTried = false; float LockSent[4] = {-1, -1, -1, -1};
	UPROPERTY() TObjectPtr<class UTexture2D> LockTex;
	void TickInventory(class ADovahWorld* W, class APlayerController* Pc); void PublishInventory(class ADovahWorld* W);
	TSharedPtr<class FSwfPlayer> Inv; int32 InvAsked = 0, InvCat = 1;
	UPROPERTY() TObjectPtr<class UTexture2D> InvTex;
	void TickJournal(class ADovahWorld* W, class APlayerController* Pc); void PublishJournal(class ADovahWorld* W, int32 Pick);
	TSharedPtr<class FSwfPlayer> Jrn; int32 JrnAsked = 0, JrnPick = -1; TArray<uint32> JrnQuests;
	UPROPERTY() TObjectPtr<class UTexture2D> JrnTex;
	// Menus (DovahHud.cpp; OpenSky dialogue-menu / inventory-menu / skills-menu / barter / crafting / books / messages / system-menu .md)
	TArray<TPair<FString, TArray<FString>>> StepMenu(class FSwfPlayer& M, TObjectPtr<class UTexture2D>& T, class APlayerController* Pc, int32& Asked, const TCHAR* Tag, bool bLR);
	static FString NameOf(class ADovahWorld* W, uint32 Id); static TArray<uint32> IdsIn(class ADovahWorld* W, const FRecordInfo& R, const TCHAR* Sig);
	static FPapVal Ask(class ADovahWorld* W, const TCHAR* Native, uint32 Self, const TArray<FPapVal>& Args); static FPapVal& PlayerState(class ADovahWorld* W, const TCHAR* Key);
	void ItemRows(class ADovahWorld* W, uint32 Owner, int32 Cat, int32 Price, TArray<FInvRow>& Got, int32& Gold, float& Carried); void SendCard(class FSwfPlayer& M, class ADovahWorld* W, const FInvRow& Row);
	TArray<FInvRow> InvRows; int32 InvSel = -1; void InvAct(class ADovahWorld* W, bool bDrop);
	// Magic menu (DovahHud.cpp; OpenSky magic.md "Magic menu")
	void TickMagic(class ADovahWorld* W, class APlayerController* Pc); void PublishMagic(class ADovahWorld* W);
	TSharedPtr<class FSwfPlayer> Mag; int32 MagAsked = 0, MagCat = 0, MagSel = -1; TArray<uint32> MagIds;
	UPROPERTY() TObjectPtr<class UTexture2D> MagTex;
	bool bEscFree = false, bJrnSystem = false; FString JrnRemap;   // JrnRemap: the event the Controls page waits to give a key
	TSharedPtr<class FSwfPlayer> BoxSwf; int32 BoxAsked = 0; bool bBoxTried = false; UPROPERTY() TObjectPtr<class UTexture2D> BoxTex;
	void TickTalk(class ADovahWorld* W, class APlayerController* Pc); void TalkLinesStart(class ADovahWorld* W, const FTalkSaid& S); void TalkRowsShow();
	TSharedPtr<class FSwfPlayer> Talk; int32 TalkAsked = 0, TalkSel = 0, TalkLine = 0; float TalkLeft = 0; bool bTalkBye = false, bTalkMore = false; TArray<FTalkLine> TalkLines; TArray<FTalkRow> TalkRows;
	UPROPERTY() TObjectPtr<class UTexture2D> TalkTex;
	void TickStats(class ADovahWorld* W, class APlayerController* Pc); void PublishStats(class ADovahWorld* W); uint32 PerkNext(class ADovahWorld* W, uint32 Head);
	TSharedPtr<class FSwfPlayer> Stats, LvUp; int32 StatsAsked = 0, LvAsked = 0, StatsPos = 0, PerkPos = -1, LvPick = 1; TArray<uint32> PerkIds;
	UPROPERTY() TObjectPtr<class UTexture2D> StatsTex; UPROPERTY() TObjectPtr<class UTexture2D> LvTex;
	friend struct FPerkSky;   // PerkSky.cpp reads NameOf
	void TickTrade(class ADovahWorld* W, class APlayerController* Pc); void PublishTrade(class ADovahWorld* W);
	TSharedPtr<class FSwfPlayer> Trade; int32 TradeAsked = 0, TradeSide = 1, TradeCat = 1, TradeSel = 0; uint32 TradeWith = 0, TradeBox = 0; bool bTradeBarter = false; TArray<FInvRow> TradeRows;
	UPROPERTY() TObjectPtr<class UTexture2D> TradeTex;
	void TickTraining(class ADovahWorld* W, class APlayerController* Pc); void PublishTraining(class ADovahWorld* W);   // DovahHud.cpp training menu
	TSharedPtr<class FSwfPlayer> TrainM; int32 TrainAsked = 0; uint32 TrainWith = 0;
	UPROPERTY() TObjectPtr<class UTexture2D> TrainTex;
	void TickCraft(class ADovahWorld* W, class APlayerController* Pc); void PublishCraft(class ADovahWorld* W);
	TSharedPtr<class FSwfPlayer> Craft; int32 CraftAsked = 0, CraftMode = 0, CraftCat = 0, CraftSel = 0; TArray<uint32> CraftAll, CraftIds, CraftPick;
	UPROPERTY() TObjectPtr<class UTexture2D> CraftTex;
	void TickBook(class ADovahWorld* W, class APlayerController* Pc);
	TSharedPtr<class FSwfPlayer> Book, BookBar; int32 BookAsked = 0, BookBarAsked = 0; uint32 BookId = 0, BookRef = 0; bool bBookOpen = false, bBookNote = false; FString BookText;
	UPROPERTY() TObjectPtr<class UTexture2D> BookTex; UPROPERTY() TObjectPtr<class UTexture2D> BookBarTex;
	// Text entry + world map (DovahHud.cpp; OpenSky text-entry / world-map .md)
	void TickText(class ADovahWorld* W, class APlayerController* Pc); TSharedPtr<class FSwfPlayer> TextSwf; FString TextNow; bool bTextOpen = false;
	UPROPERTY() TObjectPtr<class UTexture2D> TextTex;
	void TickMap(class ADovahWorld* W, class APlayerController* Pc); TSharedPtr<class FSwfPlayer> MapSwf; int32 MapAsked = 0, MapSel = 0; bool bMapOpen = false; TArray<uint32> MapIds; FBox2f MapBox = FBox2f(ForceInit);
	UPROPERTY() TObjectPtr<class UTexture2D> MapTex;
	bool bWaitSleep = false;   // the open wait menu is a bed's sleep (TickWait: OnSleepStart / OnSleepStop)
};

UCLASS()
class ADovahWorld : public AActor
{
	GENERATED_BODY()
public:
	ADovahWorld();
	UFUNCTION() void BodyHit(UPrimitiveComponent* Me, AActor* Other, UPrimitiveComponent* What, FVector Impulse, const FHitResult& Hit);   // logs what a physics body hits (a check for carts that flip)
	virtual void BeginPlay() override;
	virtual void Tick(float Dt) override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;   // waits for running workers

private:
	friend class ADovahHud;
	friend int32 CheckPlayerProfile(const FString& Data); // headless regression check; no gameplay run
	friend void NeedStrings(ADovahWorld* W); friend FString SubText(ADovahWorld* W, const FRecordInfo& R, const TCHAR* Sig); friend FString GmstText(ADovahWorld* W, const FString& Edid);   // DovahHud.cpp text helpers
	friend void FloatBodies(ADovahWorld* W, const FVector& Player, float Dt);   // DovahSky.cpp: dropped weapons float
	friend FString DateLine(ADovahWorld* W); friend void PassHours(ADovahWorld* W, float Hours);   // DovahHud.cpp: wait / map menus
	friend void RaceSliders(ADovahWorld* W, class FSwfPlayer& M); friend void RaceList(ADovahWorld* W, class FSwfPlayer& M, const TArray<uint32>& Ids);   // DovahHud.cpp: race menu rows
	friend void UiSound(ADovahWorld* W, class APlayerController* Pc, const FString& Edid); friend void BigNotice(class FSwfPlayer* Swf, ADovahWorld* W, class APlayerController* Pc, const FString& Title, const FString& Status, const TCHAR* Sound);   // DovahHud.cpp: quest notices
	friend struct FPerkSky;   // PerkSky.cpp: the 3D perk sky + AVIF perk tree
	friend FString AliasText(ADovahWorld* W, uint32 Quest, const FString& T); friend FPapVal& IngrKnown(ADovahWorld* W, uint32 Ingr); friend void LearnIngr(ADovahWorld* W, uint32 Ingr, int32 Bits);   // DovahHud.cpp: alias tags, known ingredient effects
	struct FModel;          // parsed NIF + textures, made on a worker thread
	struct FFx;             // one running particle system (a placed model's NiParticleSystem)
	struct FMover;          // the moving parts of one model in one cell
	struct FShaderAnim { UMaterialInstanceDynamic* MI = nullptr; TArray<FNifTrack> Tracks; FLinearColor Emit, Tint, Fall, UVMove; float EmitMult = 1, BaseScale = 1, Threshold = 0; bool bEffect = false; };   // one look whose shader values play by themselves (FNifShape::Tracks)
	struct FCell
	{
		FIntPoint Key;
		TArray<int32> Refs, Lights;                   // indexes into Placed / Lit
		TArray<int32> Sounds;                         // indexes into Heard
		uint32 LandCell = 0;                          // CELL FormID with the ground (0 = none)
		uint32 Rec = 0, WaterType = 0;                // the CELL record; its water kind (XCWT, else the world's NAM2; WATR)
		float Water = FLT_MAX;                        // water height, game units (FLT_MAX = none)
		bool bQueued = false, bDone = false, bHit = false;
		UStaticMeshComponent* Ground = nullptr;
		TArray<USceneComponent*> Parts;               // everything placed for this cell (removed when it unloads)
		TMap<FString, TArray<FTransform>> Where;      // model -> instances, kept for adding collision later
		TArray<FString> Grass;                        // grass models its painted ground offers
		int32 GrassN = 0;                             // grass instances placed
		TArray<int32> Actors;                         // indexes into ActorRef
		struct FActorDraw { FTransform T; FString Skeleton, Behavior; TArray<FString> Models; uint32 Ref = 0, Npc = 0, Race = 0, Footsteps = 0; float Armor = 0; };   // Footsteps: its footstep set (FSTS); Armor: worn ARMO ratings added
		TArray<FActorDraw> ActorDraws;                // this load's actors (rolled again each load): where, race skeleton (meshes\...nif), models
		int32 ActorN = 0;                             // actors drawn
		uint32 Interior = 0;                          // interior CELL FormID (0 = open-world cell); drawn moved by Shift (UE cm)
		FVector Shift = FVector::ZeroVector;
	};
	// Interiors: drawn in this level, each moved to its own spot under the map (the records are never changed: Shift is
	// added while drawing). Built only while the player or an actor of a loaded cell is in it.
	struct FInterior
	{
		TArray<int32> Refs, Lights;                   // indexes into Placed / Lit
		TArray<int32> Sounds;                         // indexes into Heard
		FBox3f Box = FBox3f(ForceInit);               // its refs + navmesh points, game units, before the shift
		FVector3f Shift = FVector3f::ZeroVector;      // game units
		int32 Cell = INDEX_NONE;                      // its FCell once first wanted
		FCellLight Light;                             // XCLL with the template's values filled in where it inherits
		uint32 Imagespace = 0;                        // CELL XCIM (IMGS, load order): its grade (LightFor)
		class UTextureCube* Ambient = nullptr;        // its 6 directional ambient colours (DALC) as a cube, made on first look
	};
	TMap<uint32, FInterior> Interiors;
	// Doorways: load doors (XTEL) between the open world and interiors, or interior to interior. Their models are not
	// drawn; crossing the door's line moves you to the other side (Doorway), which is built when you come near.
	struct FDoorway
	{
		uint32 Ref = 0, To = 0, Space = 0, ToSpace = 0;   // this door, the door it leads to; spaces: interior CELL or 0 (open world)
		int32 Other = INDEX_NONE;                          // the doorway of the door it leads to
		FString Model;
		FVector3f Front = FVector3f::ZeroVector;           // flat unit vector from the door to where the other door sends you (its near side)
		bool bShape = false; FVector3f Centre; float HalfWide = 0, HalfHigh = 0, HalfThick = 0;   // the door model's own box (game units, placed)
		float Side = 0;                                    // last tick: the player's distance in front (+) / behind (-), 0 = not near
		float EyeSide = 0;                                 // last tick: the camera's distance in front of the doorway's pane (0 = not near)
	};
	TArray<FDoorway> Doorways;
	TSet<uint32> NearDoors;                           // interiors behind doorways near the player (built before you step in)
	float DoorCooldown = 0;
	void Doorway(class ACharacter* Pawn, const FVector& Here);
	bool DoorShape(FDoorway& D);                      // the door model's box (false until its model is read)
	FVector3f OtherSide(const FDoorway& D, const FVector3f& At, float& Turn) const;   // the matching spot through doorway D (game units, other space's shift added), turn in radians
	// Live views through doorways (author's choice: only the one you face, or ones very near): a pane in the doorway shows what a
	// second camera sees from the matching spot behind the other door. A few panes, handed to doorways each tick.
	struct FView { UStaticMeshComponent* Pane = nullptr; class USceneCaptureComponent2D* Eye = nullptr; int32 Door = INDEX_NONE; };
	TArray<FView> Views;
	UPROPERTY() TArray<TObjectPtr<class UTextureRenderTarget2D>> ViewTargets;
	void UpdateViews(class ACharacter* Pawn);
	uint32 PlayerIn = 0, LitFor = 0, SideLitFor = 0;  // interior the player is in; interior lighting the main view; interior the side light shows (0 = outside)
	bool Built(uint32 Interior) const;
	FVector3f ShiftOf(uint32 Interior) const;         // game units (0 for the open world)
	void WantInteriors();
	void LightFor(uint32 Interior);
	// Lighting box: each space keeps its own light. Interior parts and lights are on lighting channel 1, the open world's on 0
	// (the sun lights channel 0 only); a view into an interior has no sky light, sky or height fog, but its ambient cube and fog.
	void SpaceLook(uint32 Space, FEngineShowFlags& Flags, FPostProcessSettings& Pp);
	void SideLight(uint32 Interior);
	UPROPERTY() TArray<TObjectPtr<class UTextureCube>> AmbientCubes;
	UPROPERTY() TObjectPtr<class UDirectionalLightComponent> SideSun;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> RoomFog;
	// The sky and weather (StartSky, PickWeather, TickSky): climate, weather now, the game's sky model parts round the camera (SkyKind: -1 dome, -2 stars, k = cloud layer).
	FClimate Clim; FWeather Wthr; FImagespace Ims[4]; uint32 WeatherId = 0; FIntPoint WeatherGrid = FIntPoint(MAX_int32, 0); bool bSkyTried = false, bWeatherTried = false; float NextAmbient = 0;
	FWeather WthrFrom; FImagespace ImsFrom[4]; FString WeatherList; float WeatherAge = 0, WeatherFade = 1, WeatherFadeHours = 0;   // weather over time (PickWeather, TickSky): the weather fading out, the list the pick came from, game hours since the pick, fade 0..1, its length (game h)
	UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> SkyParts;
	UPROPERTY() TArray<TObjectPtr<UMaterialInstanceDynamic>> SkyLooks;
	TArray<int32> SkyKind;
	UPROPERTY() TObjectPtr<class UTextureCube> OutCube;
	UPROPERTY() TObjectPtr<UMaterialInstanceDynamic> Grade;   // the weather's imagespace grade (M_Grade) on the main view outside
	void AddSky(const FString& Nif, int32 Kind); void StartSky(); void PickWeather(const FIntPoint& Grid); void TimeWeights(float H, float W[4]) const; void TickSky(float Dt);
	struct FSkel;           // a race's Havok skeleton (its .hkx next to the skeleton .nif)
	struct FPoser;          // one actor's leader body: the bones every part of that actor follows
	TMap<FString, TSharedPtr<FSkel>> Skels;       // skeleton .nif -> its Havok skeleton (null = none read)
	TMap<FString, FString> SkinOf;                // actor model -> the skeleton its skinned parts are built on
	TMap<FString, FString> HkxOf;                 // skeleton .nif -> its Havok skeleton when a graph names it (else the .hkx next to the .nif)
	TArray<TSharedPtr<FPoser>> Posers;
	struct FMind;           // one actor's AI packages: which runs, where it goes (Think)
	FNavGraph Nav;
	uint32 Tamriel = 0;
	float SunT[4] = {}; bool bSunT = false; float SunTop = 60; TWeakObjectPtr<class ADirectionalLight> SunLight;   // the climate's sunrise / sunset hours (CLMT TNAM); the sun's noon height (degrees, unchecked)
	double Hour = 0; float TimeScale = 20;        // the game clock: GLOB GameHour, TimeScale (game hours, game seconds per real second)
	double DaysGone = 0; float StartDate[4] = {};   // the calendar: whole game days since the start; the GLOBs GameDay, GameMonth (0-11), GameYear, GameDaysPassed the game starts with
	void GameDate(int32& Day, int32& Month, int32& Year, int32& Weekday) const;   // today (DovahWorld.cpp): day 1.., month 0 = Morning Star, year (4E), weekday 0 = Sundas
	TMap<uint32, double> CellLeft;                 // cell reset (ResetCell, DovahWorldBuild.cpp): CELL -> game hour (DaysGone * 24 + Hour) the player's view left it
	void ResetCell(FCell& C);
	TMap<uint32, TArray<uint32>> DoorsOut;        // interior cell -> its doors whose other side is in the open world
	TArray<uint32> SandboxSpots;                  // furniture and idle markers (FURN / IDLM refs on at a new game): where sandboxing actors go
	TMap<uint32, TArray<FString>> SpotEvents;     // IDLM base -> its idles' (IDLA -> IDLE ENAM) graph events: only actors whose graph has one use it
	float SandboxRange = 0.25f, SandboxEnergyMult = 0.05f, SandboxMultWander = 0.5f, SandboxEnergyWander = 0.2f, SandboxEnergyMarker = -0.05f, SandboxEnergyFurniture = -0.1f;   // fSandboxDurationRangeMult, fSandboxEnergyMult, fSandboxDurationMultWandering, fSandboxEnergyMult<Kind>: CK wiki Settings defaults (OpenSky sandbox.md), a plugin's GMST wins
	float SandboxBase = 0.2f, SandboxMultMarker = 1.5f, SandboxMultFurniture = 3, SandboxBottom = -100, SandboxTop = 150, BumpDist = 125, BumpMin = 75, BumpDelay = 1, BumpWait = 3;   // GMST fSandboxDurationBase, fSandboxDurationMultIdleMarker / Furniture, fSandboxCylinderBottom / Top, fBumpReactionIdealMoveDist, fBumpReactionMinMoveDist, fBumpReactionSmallDelayTime, fBumpReactionSmallWaitTimer (game values; read at load)
	float FastWalkMix = 0.15f;                         // GMST fFastWalkInterpolationBetweenWalkAndRun: a package's Fast Walk = walk + this x (run - walk) (MQ101 cart horse: 173.8, real game 173.7)
	TMap<FString, uint32> MoveByName;                  // MOVT by its MNAM name (HorseDefault ...): the movement type named like the graph's state tag
	const FPackage* TreeOf(const FPackage& P) const;
	const FPackage::FInput* InputOf(const FPackage& P, int8 Index) const;
	float Ask(const FCondition& C, const FMind& M, const FPackage* P, bool& bKnown) const;
	bool Pass(const TArray<FCondition>& Cs, const FMind& M, const FPackage* P) const;
	bool OnSchedule(const FPackage& P) const;
	void Choose(FMind& M);
	void StartStep(FMind& M);
	bool bAudit = false;    // AuditAI running: Choose / StartStep only pick, no logs, no route
	void AuditAI();         // test knob DK_AI_CHECK=1: every loaded actor, each half hour of the day: no package, or a package with no place to go
	void Plan(FMind& M);
	void Think(FPoser& P, float Dt);
	void SpotIdle(FPoser& P, float Dt);         // at a sandbox spot: face it, play an idle marker's idles, sit / get up at furniture (DovahActors.cpp)
	bool LeaveSpot(FPoser& P);                  // the spot's time is up: false while it still gets up
	int32 SeatFor(FMind& M, uint32 Spot);       // a free seat of that furniture for this actor (sets SeatType), -1 none (DovahActors.cpp)
	// Procedures.cpp: AI package details (sandbox rules, meals, repick clock, Follow gait, package idles, Say, idle marker claim)
	float PackInput(const FMind& M, const TCHAR* Name, float Def) const;
	bool SandboxAllows(const FMind& M, const FRef& X, uint32 Spot);
	void SandboxArrived(FMind& M, bool bFurn, float& Dur, float& En);
	bool MealNow(const FMind& M);
	float InsideSlack(const FMind& M) const;
	float RepickEvery() const;
	void RepickClock(FMind& M);
	void StartProc(FMind& M, const FPackage& P, const FPackage::FBranch& B);
	void ProcTick(FPoser& P, float Dt);
	bool PlayerCanUseFurn(const FRecordInfo& B);
	uint32 IdleFor(uint32 Idle, const FMind& M, int32 Depth = 0);   // the IDLE that plays for this candidate (first passing child, else itself); 0 = the ActionActivate tree
	uint32 PickIdle(const TArray<uint32>& List, uint8 Flags, FMind& M);   // an idle marker's IDLA pick (IDLF 0x01 in order, 0x04 once)
	void DetectPlayer(FPoser& P, float Dt);     // this observer's detection of the player (OpenSky detection.md): M.Detect, M.bLos
	bool PlayerHidden = false;                  // stealth points refilling: hostile observers lost the player (DovahTown DetectPlayer; Think's sight ray reads it)
	enum ECrime : uint8 { CrimeSteal, CrimePickpocket, CrimeAssault, CrimeMurder, CrimeTrespass, CrimeEscape, CrimeWerewolf };   // OpenSky crime.md (DovahActors.cpp PlayerCrime)
	void PlayerCrime(uint8 Kind, uint32 Victim, uint32 CellRec, int32 Value);   // a crime by the player: counted; charged to the place's crime faction when seen
	void PlayerTakes(uint32 Ref, uint32 CellRec, int32 Value);   // the player took a placed item: theft when its owner forbids it
	bool HostileOnSight(const FMind& M);        // this actor attacks the player on sight (OpenSky hostility.md)
	uint32 CellRecOf(const FIntPoint& Key) const;   // a loaded cell's CELL record
	void GuardTick(FPoser& P, float Dt);        // crime reporting chain + a guard confronting the player over a bounty
	void SocialTick(FPoser& P, float Dt);       // ADIA / AHEL / DEAD story events
	void FavorTick(FPoser& P, float Dt);        // follower command mode
	bool FavorOrder(uint32 Target, const FVector& From, const FVector& Dir);   // the use key in command mode: true = used
	bool SayType(uint32 Ref, const TCHAR* Sub); // the speaker's line of a DIAL subtype (SHOW, AGRE, REFU, MREF, FEXT ...)
	void CommentOnPlayer(const TCHAR* Code);   // a nearby NPC comments on a player act: PCSH, SWMW, FIWE, KNOO (DovahTown.cpp)
	// Dialogue menu side (DovahQuests.cpp; OpenSky dialogue.md, dialogue-menu.md; rows / lines = the file-scope FTalk* structs)
	uint32 TalkingTo = 0;                            // the speaker ref the player talks to (0 = nobody): IsInDialogueWithPlayer, GetDialogueTarget
	uint32 TalkWalkAway = 0;                         // the last line's Walk Away topic (TWAT), said if the player backs out
	TMap<uint32, uint32> TalkBranch;                 // speaker -> the exclusive dialogue branch it is in
	bool TalkOpen(uint32 Speaker, FTalkSaid& Greeting, TArray<FTalkRow>& Rows);   // open a conversation: greeting said, Rows = the offered topics; false = no quests yet / no speaker
	bool TalkSay(uint32 Topic, FTalkSaid& Said, TArray<FTalkRow>& Rows);          // the player picked a row: its line said, Rows = the next list; false = nothing passes now
	void TalkClose(bool bBackedOut);                 // the menu closes; bBackedOut = Cancel (a Walk Away line is then said as a subtitle)
	TArray<FTalkRow> TalkRows(const TArray<uint32>* Links, uint32 Who);   // the rows (Links = TCLT topics; nullptr = the general list)
	void TalkLines(uint32 Info, const FInfo& I, TArray<FTalkLine>& Out);   // an INFO's responses (shared DNAM ones), voice file + time
	struct FPairRun { uint32 Lead = 0, Partner = 0; FString Event; float Left = 30; };   // a paired animation playing (OpenSky paired-animations.md)
	TArray<FPairRun> Pairs;
	struct FObjGraph { TSharedPtr<FHkBehavior> Beh; FHkBehavior::FRun Run; TArray<FHkBehavior::FClip> Playing; uint32 Actor = 0; FString Model; TSet<int32> Kept; };   // an object's own graph or an actor's sub-graph; Kept = variables a script set
	TMap<uint32, FObjGraph> ObjGraphs;               // object ref -> its mesh's own behavior graph (ObjGraphFor)
	TMap<uint32, TArray<FObjGraph>> SubGraphs;       // actor ref -> effect art / armour addon graphs on it
	TMap<FString, FString> GraphOf;                  // model (meshes\..., lower) -> its BSBehaviorGraphExtraData project
	FObjGraph* ObjGraphFor(uint32 Ref);
	bool AddSubGraph(uint32 Actor, const FString& Model);   // false = the model names no graph
	void RemoveSubGraph(uint32 Actor, const FString& Model);
	void TickObjGraphs(float Dt);
	struct FCrimeReport { uint32 Fac = 0; int32 Gold = 0; bool bViolent = false; TArray<uint32> Witnesses; };   // a charged crime no witness has told a guard yet
	TArray<FCrimeReport> CrimeReports; uint32 Confronter = 0;   // open reports; the guard confronting the player now
	void SendPlayerToJail(uint32 Fac, bool bRemoveInventory = true, bool bRealJail = true); bool ServeTime(); void JailTick(float Dt); uint32 JailWant = 0;   // DovahTown.cpp jail (OpenSky jail.md); JailWant: the jail interior to build
	TMap<uint64, double> SocialPairs;           // (a << 32 | b) -> real time of their last social event (DEAD: far future = once)
	TMap<uint32, TArray<uint32>> IdleKids;      // IDLE / AACT -> its child idles in sibling order (built on first use; key ~0u = built)
	uint32 ActivateAction = 0;                  // AACT ActionActivate: the furniture entry / exit idle tree
	TMap<FString, float> Gmsts;                 // every GMST by editor id (float / int value), filled at load
	TSharedPtr<FHavok::FAnim> Clip; FString ClipKind;   // test knob DK_CLIP=<.hkx path>: actors whose skeleton is in folder ClipKind play it
	bool bClipChecked = false;
	FHkAnimData AnimData;                        // clip ids + root motion (meshes\animationdatasinglefile.txt)
	FHkClasses Hk;                                // Havok class layouts from the game's exe (behavior files and clip bindings)
	TMap<FString, TSharedPtr<FHkBehavior>> Behaviors;   // behavior project -> its graph (null = not read)
	TMap<FString, TSharedPtr<FHavok::FAnim>> Clips;     // clip -> decoded (null = not read)
	TSharedPtr<FHkBehavior> BehaviorFor(const FString& Project);
	const FHavok::FAnim* ClipFor(const FString& Path);
	TSharedPtr<FSkel> SkelFor(const FString& SkeletonNif);
	USkeletalMesh* MakeSkin(const FModel& M, const FSkel& Sk);
	TSharedPtr<FPoser> MakeBody(const FCell::FActorDraw& A, const FIntPoint& Key, TArray<USceneComponent*>& Parts);
	void PoseMods(FPoser& P, TArray<FHkBone>& Base);   // the graph's pose modifiers on the blended pose (twist, foot IK; look-at / limb IK wait for a target): DovahActors.cpp
	void FaceTick(FPoser& P, float Dt);   // face morphs: automatic expressions, blinks, the lip track (DovahActors.cpp; from PoseMods)
	TMap<FString, FString> ExprTri;       // HDPT editor id / model (meshes\..., lower case) -> its expression TRI (MakeSkin; "" key = read)
	void Speak(uint32 Ref, const FString& Fuz, uint32 LookAt, uint32 Emotion, uint32 EmotionValue, float Seconds);   // a line said: lip track, emotion, who it looks at (DovahActors.cpp)
	void PlayVoice(uint32 Ref, const FVector& At, const TArray<uint8>& Fuz);   // the .fuz voice at the speaker's head (DovahFx.cpp; knob DK_VOICE)
	TArray<FString> HeadParts(const FActorLooks& L);   // head part models when there is no baked FaceGen head (DovahActors.cpp)
	void Die(FPoser& P);
	void Provoke(FPoser& T, const FString& Why, bool bCallHelp);   // turns on the player (fights or runs by AIDT confidence, picks a weapon); bCallHelp: its helpers too
	TMap<uint64, int32> Rel;                      // RELA rank between two NPC_ (both ways): key = a << 32 | b
	float HitActor(FPoser& T, float Dmg, const TCHAR* By);   // returns the damage after armor; health, fight back / run, stagger (death: the caller)
	USkeletalMeshComponent* StartRagdoll(FPoser& P);                   // DovahActors.cpp: the race ragdoll (skeleton.hkx bodies + joints) takes the body at its pose (Die, Knockdown); one lying wakes
	bool Knockdown(FPoser& P, const FVector& From, float Magnitude);   // ragdoll + push away from From (UE), Havok m/s; false: no-knockdown race (staggers), dead, flying, player
	void HitKnock(FPoser& T, float Dmg, const FVector& From);          // a landed melee hit that did not kill: knockback slide or knockdown (OpenSky impulses.md)
	bool KnockTick(FPoser& P, float Dt);                               // the slide; a knocked-down body's get-up; true while it lies (Think returns)
	bool FlyTick(FPoser& P, float Dt);                                 // DovahTown.cpp: dragon flight; true while it flies (Think returns)
	bool AllyTick(FPoser& P, float Dt);         // a summoned / commanded actor follows and fights for the player; true = it ran instead of the packages (DovahActors.cpp)
	void BeastTick(FPoser& P);                                         // DovahTown.cpp: Actor.SetRace -> the body made again for the new race
	TMap<uint32, FCell::FActorDraw> RaceSwaps;                         // BeastTick: ACHR -> the new race's draw while its models load
	class UPhysicsAsset* RagdollAsset(FSkel& Sk, const FString& SkeletonNif);
	UPROPERTY() TArray<TObjectPtr<UObject>> KeepAlive;   // runtime physics assets and ragdoll bodies (kept from garbage collection)
	FCell::FActorDraw PlayerDraw;                 // the player's looks (NPC_ 00000007 through GameFiles::Looks)
	FCell::FActorDraw FirstDraw;                  // the player's first-person body: skeleton + graph named in the exe (Actors\Character\_1stPerson\Skeleton.NIF, FirstPerson.hkx), ARMA first-person models
	TSharedPtr<FPoser> FirstBody; bool bFirstTried = false; FString FirstWeaponModel;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> FirstWeapon;
	TArray<TPair<FString, float>> FirstEvents;   // the same graph events for the first-person graph
	TSharedPtr<FPoser> PlayerBody;
	TArray<USceneComponent*> PlayerParts;
	void ActorDraw(const FActorLooks& L, FCell::FActorDraw& D, bool bFirstPerson = false);   // looks -> skeleton, graph and models to draw (models started)
	uint32 FootstepsOf(const FActorLooks& L) const;   // the worn feet armour's footstep set (ARMA SNDD, slot 37), else the skin's
	float WaterAt(const FVector& Ue) const;       // the open-world cell's water height there (UE cm), FLT_MAX = none
	FVector WaterFlow(const FVector& Ue, float& Top) const;   // the water box over that point: its surface (Top, UE cm, FLT_MAX = none) and its current (UE cm/s) (DovahSky.cpp, OpenSky water-physics.md)
	FVector WaterPush(const FVector& Feet, const FVector& Vel, float MaxSpeed, bool bSwim, float SizeMult, bool& bKnock) const;   // a current's push on one actor this step (UE cm/s); bKnock: over the knockdown speed
	uint32 GroundTexAt(const FVector& Ue) const;  // the ground texture (LTEX) with the most weight under this spot, 0 = none / the default
	uint32 Footstep(uint32 Fsts, int32 Group, const FString& Tag, const FVector& At, FString* Said = nullptr);   // play the footstep sound for a clip note; returns the SNDR (0 = none)
	TMap<FString, uint32> SoundByName;            // animation note "SoundPlay.<name>": the SNDR with that editor ID, else the SOUN's descriptor (lower case)
	TSet<uint32> Unlocked;                        // locked doors opened with their key
	TSet<uint32> DeadRefs;                        // actors killed (placed ref): stay dead when their cell loads again
	void QuickSave(class ADovahCharacter* Pc); void QuickLoad(class ADovahCharacter* Pc);   // the game's Quicksave / Quickload keys: Saved\DovahKin\quicksave.txt
	// Quests run live (FQuestRun, PexFile.h: the game's own records + .pex): New game starts MQ101; knob DK_QUEST=<QUST edid> starts one at Play.
	TSharedPtr<FQuestRun> Quests; FString QuestToStart; int32 QuestTraced = 0;
	TMap<uint64, double> SaidDay;                      // dialogue said-state: (INFO << 32 | speaker ref) -> game day it was said (Say Once, Hours Until Reset; DovahQuests.cpp PickInfo)
	void StartQuest(const FString& Edid);
	void InitScripts(); // native bridge + existing Blueprint host, independent of starting a quest
	void TickQuests(float Dt);
	bool QuestNative(const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait);   // the world's engine commands
	struct FSceneRun; TArray<TSharedPtr<FSceneRun>> Scenes;
	void StartScene(uint32 Scene); void TickScenes(float Dt); bool ScenePlaying(uint32 Scene) const;
	FString Subtitle; float SubtitleLeft = 0;          // the line spoken now (the HUD's subtitle box), its time (s)
	TMap<uint32, TArray<uint32>> AliasPacks, ScenePacks;   // ref -> packages tried before its own (scene package actions, then alias packages)
	TMap<uint32, bool> RefOn;                          // refs a script enabled / disabled (trigger boxes stop when off)
	TMap<uint32, TArray<uint32>> CellHazards;          // CELL record -> its placed hazards (PHZD FormIDs, on at a new game); PlaceCell spawns them
	TMap<uint32, uint32> MountOf, RiderOf;             // rider -> its horse (XHOR when placed: Hadvar, Tullius), horse -> rider: the horse runs the rider's package, the rider sits on it
	TMap<uint32, uint32> Tether;                       // cart -> the horse pulling it (TetherToHorse)
	struct FRide { uint32 Vehicle = 0; FTransform Rel; }; TMap<uint32, FRide> Rides;
	TMap<uint32, FString> ScriptIdles;                 // last requested idle, restored for a vehicle rider when its body is rebuilt
	struct FCartFloat
	{
		struct FPart { int32 Parent = -1; FVector Pivot = FVector::ZeroVector, Axis = FVector::ZeroVector, Last = FVector::ZeroVector; float Min = 0, Max = 0, Radius = 0, Roll = 0, Steer = 0; bool bSampled = false; };
		TArray<FTransform> Rel; TArray<FVector> WheelLow, Trail; TArray<int32> WheelBody, Order; TArray<FPart> Parts;
		FQuat Support = FQuat::Identity; float GroundZ = 0; bool bSet = false, bGround = false;
	};
	TMap<uint32, FCartFloat> FloatingCarts;           // per-world state: a new game never inherits another world's trail
	TMap<uint32, uint32> PendingRides;                 // actor -> the cart it rides: SetVehicle called before the cart was drawn
	TMap<uint32, UStaticMeshComponent*> Moveable;      // placed objects drawn on their own so they can move (carts)
	bool bCartFlipped = false;                         // test stop: a tethered cart tipped past 60 degrees (game paused)
	TMap<uint32, UPrimitiveComponent*> HitchBar;       // test log: the cart body locked to the hitch (its front bar)
	TMap<UPrimitiveComponent*, FVector> HitchAt;       // a hitch point's spot in its horse's body frame (set once at hitching)
	TMap<uint32, TArray<UPrimitiveComponent*>> CartBodies, Hitches;   // a tethered cart's physics bodies (MakePhysics); the points on its horse's harness bones its front body hangs on (moved with the horse)
	TMap<FString, FString> VoiceOf;                    // "<info id>_<response>" -> its voice file (sound\voice\...fuz)
	TSet<uint32> CellTold;                             // alias refs sent OnCellLoad
	TSet<TPair<uint32, uint32>> InTrigNow;             // (trigger box, body) pairs inside now (TickQuests; GetTriggerObjectCount)
	TMap<int32, TWeakObjectPtr<UAudioComponent>> SoundInstances; int32 SoundSeq = 0;   // Sound.Play instances by id
	float VoiceSeconds(const FString& Fuz);            // a voice line's length from its .fuz (xWMA dpds)
	struct FPoser* PoserOf(uint32 Ref);
	bool bRaceMenu = false; uint32 PlayerRace = 0; bool bPlayerFemale = false;   // the character menu is asked for (Game.ShowRaceMenu, knob DK_RACEMENU=1); the player's race and sex now
	void SetPlayerLooks(uint32 Race, int32 Female);   // the player's body made again with this race / sex (the character menu)
	float PlayerWeight = -1; bool bRaceLimited = false;   // race menu: the chosen body weight 0..100 (-1 = the Player record's NAM7); Game.ShowLimitedRaceMenu (no name / sex rows)
	TArray<uint32> PlayableRaces() const;
	bool MoveRef(uint32 Ref, const FVector3f& Pos, float Yaw);   // game units, radians
	// The start menu's mist: a model's particle systems at At, facing View (its own camera); the parts that draw them, for a capture's show-only list. DropMenuFx removes them.
	TArray<UPrimitiveComponent*> MenuFx(const FString& Model, const FTransform& At, const FRotator& View); void DropMenuFx(const TArray<UPrimitiveComponent*>& Draws);
	void HideTaken(int32 Placed, bool bShow = false);   // a picked-up item's drawn copy off (scale 0), or back (bShow)
	TMap<uint32, int32> Inventory; TSet<int32> Taken;   // the player's carried items (base -> count) and the placed ones picked up (Placed index)
	bool bSleepAsk = false;   // a bed asks for the rest menu (the furniture code sets it; DovahHud TickWait opens sleepwaitmenu.swf with SetSleeping(true), sNoSleep* refusals)
	FString TextAsk, TextGot; int32 TextDone = 0;   // text entry: set TextAsk (start text, " " = empty) to open it; DovahHud TickText sets TextGot + TextDone (1 accepted, -1 cancelled)
	FString MenuAsk; uint32 MenuRef = 0;   // the use key asks the HUD for a menu: "Dialogue Menu", "ContainerMenu", "Crafting Menu", "Book Menu"; MenuRef = that ref. DovahHud takes it (or drops it, logged)
	void TakeRef(uint32 Ref);   // take one placed item as the use key does (hide, Taken, theft rule, OnActivate, GainItem): the book menu's Take
	// Equipment, use, drop, books, beast forms, camera shake (DovahPlayer.cpp; OpenSky inventory-equipment.md, inventory-state.md, books.md, beast-forms.md, kill-cam.md)
	bool EquipItem(uint32 Base); void UnequipItem(uint32 Base); bool IsEquipped(uint32 Base); TArray<uint32> PlayerEquipped();   // the inventory menu: equip / take off; "is equipped" (row flag)
	bool UseItem(uint32 Base); bool DropItem(uint32 Base, int32 N);   // the menu's use (equip toggle, drink, eat, read) and drop (one stack in front)
	bool PlayerWorn(TArray<uint32>& Out); void SeedOutfit(); void SyncPlayer(); void SetPlayerWeapon(uint32 Weap); void DropWeaponParts();
	uint32 WeaponBase = 0, ScriptRace = 0; TArray<uint32> PlayerWornNow;   // the equipped weapon (0: the DK_WEAPON knob's, or fists), the race a script set, the worn set the body was made with
	bool ReadBook(uint32 Book, bool bCarried); FString BookText(uint32 Book);
	uint32 BookOpen = 0; bool bBookNote = false; TSet<uint32> BooksRead;   // the book menu's book (DovahHud opens book.swf on it, sets 0 on close); skill books read
	bool InBeastForm(); bool RaceCanPickUp();
	void ShakeCamera(uint32 Source, float Strength, float Seconds); float ShakeSize = 0, ShakeTime = 0; double ShakeAt = 0;   // Game.ShakeCamera
	bool PlayerMayUseRef(uint32 Ref, uint32 CellRec);   // DovahTown.cpp: false when its owner forbids the player (beds)
	bool PickUp(class ADovahCharacter* Pc);       // the use key: the target (UseTarget), its lock, then take / harvest / pickpocket / ActivateRef
	// The game's Activate (CK wiki "Activate - ObjectReference"): OnActivate to the ref's scripts, then its default processing (UseDefault).
	// bByParent: sent by its activate parent (XAPR); a ref with XAPD "parent activate only" takes no other activation.
	void ActivateRef(uint32 Ref, uint32 By, bool bByParent = false);
	void UseDefault(uint32 Ref, uint32 By);       // doors / chests: Open or Close plays (the model's own sequence); then every ref with this one as activate parent, after its delay
	TMap<uint32, TPair<FString, float>> RefSeqs;  // placed ref -> (its model's played sequence, start in s since StartTime): held at the end (cycle once)
	TSet<uint32> OpenRefs;                        // doors / chests now open
	struct FDueUse { uint32 Ref = 0, By = 0; double At = 0; }; TArray<FDueUse> DueUses;   // activate children waiting for their XAPR delay
	// The use key: target, locks, lockpicking, pickpocket, harvest, carry weight (DovahPlayer.cpp; OpenSky interaction.md, locks.md, pickpocket.md)
	struct FUseTarget { int32 Placed = -1; FPoser* Actor = nullptr; float Dist = 0; FVector At = FVector::ZeroVector; FString Verb, Name; };
	FUseTarget UseTarget(class ADovahCharacter* Pc);    // the nearest usable thing on the view ray (a wall hides what is behind it); Verb + Name = the HUD prompt
	FString HudPrompt, HudNotice; double HudNoticeAt = -1e9, PromptAt = 0;   // the crosshair prompt and the last notice + when (DovahHud shows them)
	void Notice(const FString& Text);
	TMap<FString, FString> SettingText; const FString& GsText(const TCHAR* Name, const TCHAR* Default);   // string GMSTs (sXxx) in the load order's words
	float Gf(const TCHAR* Name, float Default) const;   // a GMST number, else Default
	FString NameOf(uint32 Base);                         // base FULL, else its editor id
	void UiSound(const TCHAR* Edid);                     // a sound by its SNDR editor id at the player
	int32 HasItem(uint32 Base); void GainItem(uint32 Base, int32 N, uint32 ItemRef = 0, uint32 From = 0); void LoseItem(uint32 Base, int32 N); float CarriedWeight();   // the player's items (engine + script side)
	TSet<uint32> Harvested; TMap<uint32, double> CaughtPick;   // flora the player picked; actor ref -> game day of its pickpocket catch
	int32 LockBand(const FRef& R); FString LockName(int32 Band); bool IsLocked(uint32 Ref); void Unlock(uint32 Ref);
	bool LockGate(uint32 Ref);                           // true: the press goes on (unlocked, or opened with its key); else a notice or the lockpicking session
	struct FLockpick { uint32 Ref = 0; int32 Band = 0, Picks = 0; float Sweet = 0, SweetW = 0, PartialW = 0, Life = 1, Pick = 0, Turn = 0, Health = 1; FString Level; bool bOn = false, bInput = false, bTurning = false; } Lockpick;   // Pick: degrees -90..90; Turn 0..1; Health 0..1 (carries to the next lock)
	void TickLockpick(class ADovahCharacter* Pc, float Dt);
	void Pickpocket(FPoser& T);
	bool bOverEncumbered = false; float LastCarried = -1;   // carried weight over CarryWeight: walk only
	FVector LastPush = FVector::ZeroVector;   // the water current's push added last step (DovahPlayer swim block takes it off before adding the new one)
	double BowPressAt = 0, ShotDueAt = 0; float ShotDraw = 1;   // the bow: draw press time, release waiting for the graph's arrowRelease, draw fraction (UESP curve)
	TMap<uint32, int32> PlacedIndex;              // placed ref -> index in Placed
	uint32 PlayerFootsteps = 0;                   // the player's footstep set (FSTS): the worn feet armour's ARMA SNDD, else the skin's
	FActorRec MoveOf[4];                          // the player's MOVT per state: 0 default, 1 sprint, 2 sneak, 3 swim
	int32 PlayerState = 0, PlayerJumps = 0; bool bPlayerMoving = false, bPlayerAir = false, bPlayerTried = false;
	float PlayerLog = 0, JumpFrom = 0, JumpTop = 0;
	bool bAlwaysRunPref = true;                   // SkyrimPrefs.ini bAlwaysRunByDefault
	float TestT0 = -1, TestClock = 0, TestShot = 0, TestPick = 0; int32 TestStep = -1; FString TestShotName; FVector TestPickAt; uint32 TestUse = 0;   // knob DK_PLAYER_TEST (+ a picture in Saved\Screenshots at fight steps)
	bool bTestKnobs = false, bTestEnded = false; int32 TestStage = -2, TestHolds = 0; float TestIdle = 0; double TestNow = 0, TestQuitAt = 0, TestHoldAt = 0, TestHeld = 0; FVector TestCartAt = FVector::ZeroVector; FDelegateHandle TestFatal;   // knobs DK_TEST_UNTIL / DK_TEST_MAX / DK_MEM_MAX: the test ends itself (TickTest)
	void TickTest(float& Dt);                     // Dt = 0 while the test holds the game for loading
	void EndTest(bool bPass, const FString& Why);   // one line "PASS|FAIL <why> <game s> <peak GB>" to Saved\test_result.txt + the log, then quit
	struct FCmpStep { TFunction<void()> Do; float After = 0, Max = 0; };   // knob DK_COMPARE: same-spot pictures, real game (devbench) and here
	TArray<FCmpStep> CmpSteps; int32 CmpAt = -1; double CmpNext = 0, CmpUntil = 0; bool bCmpBusy = false; float CmpFov = 80;
	bool Loaded();                                               // nothing left to load round the player (models, textures)
	FString CmpWeather;                                          // the compare spot's weather (WTHR editor ID): wins over DK_WEATHER
	FString CmpReply, CmpSave;                                   // the last devbench answer; the game's newest save when the compare started (loaded back by name at the end)
	FString WantWeather() const;
	void HideActors(bool bHide);
	void CompareTick(class ACharacter* Pawn);
	void Dev(const FString& Tool, const FString& Json);          // one devbench call (its local port), CmpSteps wait for the answer
	bool bTestLog = false;                        // knob DK_PLAYER_TEST set: the noisy step-by-step logs
	TSet<FString> PlayerFired;                    // check log: clip events the player's clips sent
	FWeapon Weapon; FString WeaponModel;          // the player's weapon (knob DK_WEAPON=<WEAP editor ID>, default IronSword: the game's player starts with none)
	UPROPERTY() TObjectPtr<UStaticMeshComponent> WeaponPart;
	UPROPERTY() TObjectPtr<UStaticMeshComponent> ScabbardPart; UPROPERTY() TObjectPtr<UStaticMeshComponent> FirstScabbard;
	TMap<FString, FString> PrnOf;                 // weapon / armour model -> its Prn node (where it hangs on the body)
	bool bWasDrawn = false, bWasAttack = false, bWasBlock = false, bInHand = false; float AttackHeld = 0, PowerDelay = 0.3f;
	TMap<int32, float> NoteTime;                  // player clip node -> its time last tick (animation notes passed)
	bool bTestFinish = false;                     // knob DK_PLAYER_TEST "finish" step: the next hit leaves 1 health first
	float CombatDistance = 0, PowerBonus = 0; bool bPowerSwing = false;   // GMST fCombatDistance, fPowerAttackDefaultBonus; this swing is a power attack
	int32 AttackPhase = 0; double SwingAt = 0; bool bComboWindow = false, bComboQueued = false, bQueuedPower = false, bPressWait = false, bBashSwing = false;   // melee: 0 idle, 1 swing, 3 after contact; the combo window; a strike waiting for it; a press waiting (tap / hold); this swing is a bash
	bool StaggerRoll(const FHkBehavior& G, FHkBehavior::FRun& R, float Mag, const TCHAR* Event, const TCHAR* Var);   // stagger / recoil try (fStaggerMin, iStaggerAttackChance)
	void PlayerStruck(FPoser& By, float WeaponStagger, bool bPower, bool bBlocked);   // an NPC blow landed on the player: stagger or recoil; a block may recoil the attacker
	bool KillCamOn() const; bool LastEnemy(const FPoser& T) const;
	bool StartKillMove(class ADovahCharacter* Pc, FPoser& T, float Dmg); void StartKillCam(class ADovahCharacter* Pc, FPoser& T, float Seconds, float Slow); void TickKillCam(class ADovahCharacter* Pc);
	uint32 KillMoveVictim = 0, KillCamTarget = 0; double KillCamUntil = 0; float KillCamSlow = 1; FVector KillCamSide = FVector::ZeroVector; bool bKillCamOn = false, bKillCamThird = false;   // kill move / kill cam (DovahPlayer.cpp)
	float SkillLv[18] = {}, SkillXp[18] = {}; FSkill SkillOf[18]; int32 Level = 1; float LevelXp = 0, SkillCurve = 0, LevelBase = 0, LevelMult = 0;   // the player's skills (NPC_ DNAM order, AVIF AVSK), level (GMST fXPLevelUp*)
	float ArmorScale = 0, ArmorMax = 0;           // GMST fArmorScalingFactor (% cut per armor point), fMaxArmorRating (most %)
	float BlockMax = 0.7f;                         // GMST fBlockMax: the most a block takes off
	float BlockWeaponBase = 0.3f, BlockWeaponScaling = 0.2f, ShieldBase = 0.45f, ShieldScaling = 0.2f, BlockSkillMult = 2, BlockPowerMult = 0.66f;   // GMST fBlockWeaponBase, fBlockWeaponScaling, fShieldBaseFactor, fShieldScalingFactor, fBlockSkillMult, fBlockPowerAttackMult
	float SneakMult[10] = {2, 3, 3, 3, 3, 2, 2, 2, 1, 2}, SneakAttackMult = 1, SneakSkillUse = 30;   // sneak attack x by weapon AnimType: fCombatSneak*Mult (bow / crossbow 2: UESP, staff 1), fDamageSneakAttackMult, fSneakAttackSkillUsageMelee
	float BowHoldMin = 0.25f, BowHoldMax = 1.5f;     // GMST fCombatRangedAttackHoldTimeMin / Max (game values, getgs)
	float RangedDistance = 1024, FleeDistance = 4096, PowerChance = 20;   // GMST fCombatRangedDistance (an archer's stand-off), fCombatFleeDistanceExterior, fAIPowerAttackNPCChance (% a swing; game values, getgs; a plugin's wins)
	float BlockCut(const ACharacter* Me, const FVector& ToAttacker, float WeaponDamage = 0, bool bPower = false, float Hit = 0);   // what is left of a hit on the blocking player (1 = not blocking); WeaponDamage: the attacker's WEAP base damage; Hit: the damage before the block (Block XP)
	float NpcBlockCut(FPoser& T, const FVector& From, float WeaponDamage, bool bPower, float Hit);   // what is left of the player's blow on a blocking NPC (1 = not blocking); costs its stamina (DovahActors.cpp)
	float ArmorCut(float Rating) const { return FMath::Clamp(1.f - Rating * ArmorScale / 100.f, 1.f - ArmorMax / 100.f, 1.f); }   // ponytail: base ratings only (the exe adds skill and perks: unchecked)
	void UseSkill(int32 Av, float Base);          // skill use by actor value (WEAP / MGEF skill): XP, skill up, level up (formulas: the exe's, unchecked)
	float Av[3] = {}, AvMax[3] = {}, Regen[3] = {}, SinceUse[3] = {}, RegenDelay[3] = {};   // the player's health, magicka, stamina: now, most (NPC_ DNAM), regen % of most per s (RACE DATA), s since last spent, wait before regen (GMST fDamaged*RegenDelay)
	FItem Ammo; FProjectile ArrowProj; FString AmmoName, ArrowModel;   // a bow's arrows: knob DK_AMMO=<AMMO editor id> (IronArrow)
	struct FArrow { UStaticMeshComponent* Draw = nullptr; FVector Pos, Vel; float Flown = 0, Gravity = 0, Range = 0, Dmg = 0; bool bStuck = false, bAtPlayer = false; uint32 Spell = 0; float Mult = 1; };   // bAtPlayer: an NPC's arrow; Spell: a spell projectile (its SPEL) and the dual-cast multiplier
	TArray<FArrow> Arrows;
	void Shoot(const FVector& From, const FVector& Dir, const FProjectile& Pj, const FString& Model, float Dmg, bool bAtPlayer);   // one arrow along Dir at the PROJ speed
	// Spells, shouts, riding (DovahPlayer.cpp; OpenSky spellcasting.md, spell-delivery.md, shouts.md, riding.md)
	struct FHand { uint32 Id = 0; FSpell Spell; FMagicEffect Effect; FProjectile Proj; FString Name, ProjModel; bool bHeld = false, bCasting = false, bCharged = false, bDual = false, bFollow = false; double PressAt = 0, FireAt = 0, EndAt = 0; float Tick = 0, SprayWait = 0; };
	FHand Hands[2];                                    // 0 left (block button), 1 right (attack button); Id 0 = empty
	UPROPERTY() TObjectPtr<UAudioComponent> CastLoop;
	bool LoadHand(FHand& H, uint32 Spell); bool ReadySpell(int32 Hand, uint32 Spell); float SpellCost(const FHand& H);
	TArray<uint32> KnownSpells(); void LearnSpell(uint32 Spell);
	void TickCasting(class ADovahCharacter* Pc, float Dt);
	void Deliver(class ADovahCharacter* Pc, const FHand& H, float Mult, const FVector& From);
	void SpellLands(const FHand& H, float Mult, FPoser* Hit, bool bSelf, const FVector& At);
	void EffectOn(FPoser* T, const FMagicEffect& M, float Mag, TArray<FString>& Said);
	struct FTimedFx { TWeakPtr<FPoser> Who; bool bPlayer = false; uint32 Mgef = 0; float PerSec = 0, Wait = 1; int32 Ticks = 0; };   // a timed health / magicka / stamina spell entry: PerSec more each second, Ticks seconds left (SpellLands -> TickTimedFx)
	TArray<FTimedFx> TimedFx; void TickTimedFx(float Dt); void HealXp(const FMagicEffect& M, float Healed); void CastXp(const FHand& H, float Paid);
	FPoser* AimedActor(class ADovahCharacter* Pc, float Reach, FVector& At);
	void HandSound(const FMagicEffect& M, uint32 Kind, const FVector& At);
	void SendPlayer(const TCHAR* Event);              // a graph event for both player graphs (PlayerMove sends it until taken)
	TMap<uint32, double> PowerDay;                     // greater power -> the game day it was last used
	double ShoutAt = 0, ShoutDue = 0, ShoutFree = 0; uint32 ShoutSpell = 0; float ShoutRecovery = 0; bool bShoutHeld = false;
	void TickShout(class ADovahCharacter* Pc);
	uint32 PlayerMount = 0; float MountTurn = 0, MountYaw = 0, MountSpeed = 0; double MountExitAt = 0; bool bMountSprint = false;
	bool CanMount(const FPoser& P) const; void Mount(class ADovahCharacter* Pc, FPoser& Horse); void Dismount(class ADovahCharacter* Pc); void TickRide(class ADovahCharacter* Pc, float Dt);
	FString CastArtModel, SprayModel;             // the effect's casting art (ARTO model) and its projectile's model: their particle systems on the hand while casting
	TArray<TSharedPtr<FFx>> CastFx;
	struct FSpray { TArray<TSharedPtr<FFx>> Fx; FVector Vel; float Left = 0; };   // one flying projectile's particle systems (speed / range from PROJ)
	TArray<FSpray> Sprays;
	TArray<TSharedPtr<FFx>> MakeFx(const FString& Model, const FTransform& At);   // a model's particle systems at a spot (not tied to a cell)
	void HandFx(bool bOn, const FTransform& At);  // start / move / stop the casting particle systems
	float SprintDrain = 0, AttackStaminaBase = 0, AttackStaminaMult = 0, PowerStaminaMult = 0;   // GMST fSprintStaminaDrainMult, fStaminaAttackWeaponBase, fStaminaAttackWeaponMult, fPowerAttackStaminaPenalty
	float DeathReload = 3, DeathWait = 0, CombatRegen[3] = {1, 1, 1}, SkillDamageMax = 1;   // GMST fPlayerDeathReloadTime; fCombatHealth / Magicka / StaminaRegenRateMult; fDamagePCSkillMax
	TArray<TPair<FString, float>> PlayerEvents;   // graph events waiting for a transition to take them, with how long
	FString MoveName[4]; bool bSwimming = false;   // swimming: held at the water surface (the start depth is a stand-in: the exe's own)
	float FallTop = FLT_MAX, FallSpeed = 0, Breath = -1; double PowerReadyAt = 0;   // fall top Z (FLT_MAX not armed, -FLT_MAX grounded), last falling speed cm/s; breath s left (-1 = full); next power attack allowed (fPowerAttackCoolDownTime)
	float JumpHeight = 0;                         // GMST fJumpHeightMin (game units)
	float WalkBase = 100, RunBase = 370;          // GMST fMoveCharWalkBase, fMoveCharRunBase (not in Skyrim.esm: 370, OpenSky walk-mode.md, unproven): a MOVT with no SPED
	float BodyR = -1, BodyHalf = 0, PlayerScale = 1; // BBX at scale 1, cm; PlayerScale is the reference multiplier, separate from race height
	FString BodySkeleton; FVector2D BodySize = FVector2D::ZeroVector; // cached source and last requested dimensions, not the Blueprint's current capsule
	TWeakObjectPtr<ADovahCharacter> BodyPawn; // a replacement/respawned pawn must receive the profile too
	void UpdatePlayerBody(ADovahCharacter* Pc); // only reread on skeleton change, resize on source/override change; preserve feet and Blueprint edits between updates
	void RestorePlayerAnimation(FPoser& P); // script variables survive a delayed load or appearance rebuild, on both graphs
	void GameKeys();                              // the game's PC key map -> our key names
	void KeyList(TArray<TTuple<FString, FString, int32>>& Out); bool Remap(const FString& Event, const FKey& Key); void SaveKeys(bool bReset);   // the journal's Controls page (by GameKeys in DovahPlayer.cpp)
	void PlayerMove(class ADovahCharacter* Pc, float Dt);
	TArray<FRef> ActorRef;                        // the open-world actors (ACHR), not dead
	FRandomStream ActorRand;                      // pick-list rolls
	int32 ActorCount = 0;                         // actors in loaded cells
	void RollActors(FCell& C);
	void RollActor(FCell& C, int32 a);
	int32 Reach = 2;                              // cells loaded each way from the player's cell (Skyrim.ini uGridsToLoad / 2)
	float FarLevel0 = 60000, FarLevel1 = 90000, FarMax = 250000;   // far view: level 4 / 8 / 16 blocks by distance (SkyrimPrefs.ini fBlockLevel0/1Distance, fBlockMaximumDistance)
	TMap<FString, UStaticMeshComponent*> FarShown;   // far-view file -> its component
	TMap<FString, FVector> FarPending;               // far-view files being read -> where they go (UE cm)
	TArray<UMaterialInstanceDynamic*> FarLooks;      // looks of far-view parts (kept alive by Looks); get the hole over the loaded cells
	TArray<UMaterialInstanceDynamic*> GlowLooks; TArray<FLinearColor> GlowEmit;   // External_Emittance glow parts (kept alive by Looks) + their own Emit: x the outside emittance (TickSky)
	FWeather WarmEmit; bool bWarmTried = false;                                   // that emittance: FXWthrInvertDayNighWarm's Sunlight (TickSky)
	TArray<FIntPoint> FarRoots;                      // level-32 blocks that exist (cell coords)
	float GrassStep = 60, GrassFade = 7000;       // grass: a try every GrassStep units (Skyrim.ini iMinGrassSize), drawn to GrassFade (SkyrimPrefs.ini fGrassStartFadeDistance)
	TMap<uint32, TArray<FGrass>> GrassOf;         // LTEX -> the grass kinds it offers (models as meshes\...)
	int32 GrassCount = 0;                         // grass instances in loaded cells
	FIntPoint FarCell = FIntPoint(MAX_int32, MAX_int32);
	FLinearColor HideMin, HideMax;

	FGameData Game;
	TArray<FBsa> Archives;
	TMap<FString, int32> InArchive;               // file name -> archive index (first archive that has it)
	TArray<FRef> Placed;                          // the open-world objects to draw
	TArray<FString> PlacedModel;                  // their model path (meshes\...)
	TArray<FRef> Lit;                             // the open-world lights
	struct FLiveLight { TWeakObjectPtr<class UPointLightComponent> L; FVector At = FVector::ZeroVector; float Base = 0; FLight Li; bool bRegion = false; float Seed = 0; };
	TArray<FLiveLight> LiveLights;                // loaded lights that flicker / pulse (LIGH flags) or take the weather's sunlight (XEMI region): TickLights
	FLinearColor SunColor = FLinearColor::Black;  // the weather's Sunlight colour now (TickSky), for XEMI region lights
	void TickLights(float Dt);
	TArray<TPair<uint32, uint32>> Heard;          // placed things that sound: ref, its SNDR
	struct FPlaying { TWeakObjectPtr<UAudioComponent> C; uint32 Sndr = 0; bool bLoop = false, bPlayed = false; FVector A = FVector::ZeroVector, B = FVector::ZeroVector; };   // A..B: a line sound (UE cm), heard from its point nearest the listener
	TArray<FPlaying> Sounding;                    // sounds of loaded cells (conditions asked every 2 s)
	TMap<FString, TSharedPtr<FSoundWav>> Wavs;    // sound\... -> its samples, read once
	float SoundClock = 0;
	TMap<uint32, float> MenuVolume; float MasterVolume = 1;   // SkyrimPrefs.ini [AudioMenu]: SNCT -> slider value; fAudioMasterVolume
	UAudioComponent* MakeSound(uint32 Sndr, const FVector& At, bool& bLoop);
	void TickSounds(float Dt);
	uint32 MusicOn = 0, MusicFlags = 0; int32 MusicTrack = -1; float MusicClock = 0, MusicFadeS = 2; double MusicEnd = 0;   // music (TickMusic, DovahFx.cpp): the MUSC picked, its FNAM flags, the playing track (-1 none yet), check timer, fade (s), the track's end (world s)
	TArray<FString> MusicList; TWeakObjectPtr<UAudioComponent> MusicNow, MusicOld;   // its playlist (music\... files); the playing track, the one fading out
	void TickMusic(float Dt);
	TArray<FCell> Cells;
	TArray<int32> Queue;                          // cells waiting for their models
	TMap<FString, TSharedPtr<FModel>> Parsed;     // finished worker results, not yet turned into Unreal meshes
	TSet<FString> Pending;                        // models a worker is reading (or waiting below for one)
	TArray<FString> Waiting;                      // models held back by the RAM brake (ModelBrake), started in order as it lifts (game thread)
	TSet<FString> TexAsked;                       // texture files a worker has read once (under Lock): later models skip them, Texture() shares the one made
	bool ModelBrake(); void LaunchModel(const FString& Model);
	TMap<FString, TSharedPtr<TArray<FNifParticles>>> FxOf;   // model -> its particle systems (none = not in the map)
	TMap<uint32, FString> AddonModel;             // ADDN number -> its model (meshes\...)
	TMap<uint32, bool> SwapBases;                 // base record -> has MODS texture swaps (its placed model key gets "@<FormID>")
	TMap<FString, TArray<FNifAddon>> AddonsOf;    // model -> its addon nodes
	TArray<TSharedPtr<FFx>> Fx;                   // particle systems running in loaded cells
	TMap<FString, TSharedPtr<FNif>> AnimsOf;      // model -> its moving nodes
	TArray<TSharedPtr<FMover>> Movers;                   // the moving parts of models in loaded cells
	TArray<FShaderAnim> ShaderAnims;             // looks with animated shader values (glow, colour, alpha test, fades), set every frame (TickShaderAnims)
	TMap<FString, TArray<FNif::FMarker>> MarkersOf;   // model -> its furniture spots (BSFurnitureMarkerNode), for AI furniture use
	TMap<FString, TArray<FVector3f>> HitTris;     // model -> its Havok collision triangles (model space, game units)
	int32 Workers = 0, MaxWorkers = 1, HitCells = 0;
	FCriticalSection Lock;
	double StartTime = 0, LastNote = 0;
	bool bLimit = false, bMovedPawn = false, bWalking = false;
	bool bHoldLoad = false;                       // the start menu is up: no world loading behind it (the real game waits for a choice); ADovahHud clears it when the menu closes
	bool bCover = true, bCoverWait = true; double CoverAt = 0;   // the loading cover (DovahHud.cpp TickCover): up from the start; CoverAt 0 = new (the HUD picks its tip)
	void Cover(bool bWaitCells);                  // a loading cover over a move: bWaitCells = until the cells round the player are in (load, far move), else a door (world paused, 1.5 s)
	void UseSound(uint32 Ref, bool bClose, const FVector& At);   // DovahFx.cpp: a used object's open / activate (bClose: close) sound, once at At (UE cm)
	uint32 PlayerCell() const;                    // DovahFx.cpp: the player's CELL record (interior, else the open-world cell under the pawn)
	void TickAmbience(float Dt); TMap<uint32, TWeakObjectPtr<UAudioComponent>> AmbLoops; float AmbClock = 0; bool bDucked = false;   // DovahFx.cpp: the ambience bed (SNDR -> its loop), roll timer, dialogue duck on
	float DuckS = 6, UnduckS = 8;   // Skyrim.ini [Audio] fMusicDuckingSeconds / fMusicUnDuckingSeconds (DovahFx TickAmbience)
	float WalkAt = -1, WalkOn = 3; uint32 WalkFrom = 0; double NextNote = 0, NextProbe = 0;   // test knobs DK_AUTOWALK, DK_VIEW_PROBE: fresh each Play (the editor plays many times)
	FVector Start = FVector::ZeroVector;          // where the player starts (UE cm)
	FRotator StartTurn = FRotator::ZeroRotator;
	FString Note;

	UPROPERTY() TMap<FString, TObjectPtr<UStaticMesh>> Meshes;      // model path -> mesh (null = model has nothing to draw)
	UPROPERTY() TMap<FString, TObjectPtr<UStaticMesh>> HitMeshes;   // model path -> collision mesh (null = none)
	UPROPERTY() TMap<FString, TObjectPtr<USkeletalMesh>> Skins;     // actor model -> its skinned parts on its race skeleton (null = none)
	UPROPERTY() TMap<FString, TObjectPtr<UTexture2D>> Textures;
	UPROPERTY() TMap<FString, TObjectPtr<UMaterialInstanceDynamic>> Looks;

	void StartModel(const FString& Model);
	UStaticMesh* MakeMesh(const FModel& M, int32 Anim, bool bNoSkinned = false, int32 Scb = -1, TFunction<bool(const FNifShape&)> Only = nullptr);   // Only: a further part filter (one physics body's parts); Scb: -1 all parts, 0 not under a "Scb" node (a blade), 1 only those (its scabbard); Anim -1: the still parts; else the parts of that moving node; bNoSkinned: leave out parts with bones
	TMap<FString, TSharedPtr<FNif>> PhysOf;            // model -> its moving Havok bodies + joints (FNif Bodies / Joints), when it has any (carts, cabbages, buckets ...)
	TMap<FString, TArray<UStaticMesh*>> BodyMeshes;    // model -> one mesh per body: the parts under that body's node, with its convex parts as collision
	TArray<UPrimitiveComponent*> MakePhysics(const FString& Model, const FTransform& At);   // a placed copy as simulated bodies + joints (index = body); empty when the model has none
	void FillMesh(const FModel& M, struct FMeshDescription& MD, TArray<UMaterialInterface*>& Mats, TArray<FName>& SlotNames, TFunctionRef<bool(const FNifShape&)> Use,
		TFunction<void(const FNifShape&, const TArray<struct FVertexID>&)> OnPoints);
	UStaticMesh* HitMesh(const FString& Model);
	UTexture2D* Texture(const FString& Path, const TArray<uint8>* Bytes, bool bNormal);
	UTexture2D* TextureNow(const FString& Path, bool bNormal = false);
	void MakeGround(FCell& C);
	void PlaceCell(FCell& C);
	void PlaceGrass(FCell& C);
	void AddCollision(FCell& C);
	void Unload(FCell& C);
	bool PlaySeq(uint32 Ref, const FString& Seq);   // the ref's model sequence (Open / Close ...) held at its end; false = none (DovahWorldBuild.cpp)
	void ShowRef(uint32 Form, bool bOn);   // a script's Disable / Enable on a plain placed ref: its drawn + collision copies hidden / shown in a built cell (DovahWorldBuild.cpp)
	void UpdateFar(const FVector2D& Spot, const FIntPoint& MyCell);
	void UpdateTrees(const FVector2D& Spot, const FString& Ws, const FString& FarDir);   // tree LOD (.lst / .btt) in the fTreeLoadDistance circle (DovahWorldBuild.cpp)
	bool OverLimit(FString& Why) const;
	void TickFx(float Dt);
	struct FHazard;                                   // one live hazard (DovahFx.cpp)
	TArray<TSharedPtr<FHazard>> Hazards;
	class UPointLightComponent* FxLight(uint32 Ligh, const FVector& At);   // a LIGH as a point light at a spot (DovahFx.cpp)
	uint32 ImpactFx(uint32 Ipds, uint32 Mat, const FVector& At);    // an impact data set's IPCT for this material (0: the ground's): sound + particles (DovahFx.cpp)
	void Explode(uint32 Expl, const FVector& At, class UPrimitiveComponent* Struck = nullptr, int32 Depth = 0);   // an EXPL goes off (DovahFx.cpp)
	void SpawnHazard(uint32 Hazd, const FVector& At, bool bPlaced);  // a HAZD: placed (PHZD) or spawned (DovahFx.cpp)
	void EndHazard(FHazard& H);
	void TickHazards(float Dt);
	void TickPrecip(float Dt);   // Precipitation.cpp: rain, snow, lightning, thunder from the weather (knob DK_PRECIP=0 off)
	void TickShaderAnims();
};
