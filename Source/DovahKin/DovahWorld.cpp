// DovahWorld.cpp: the game world while playing, core part: knobs, script bits, start-up (BeginPlay) and the main Tick. Building (cells,
// models, textures, ground, grass) is DovahWorldBuild.cpp. See DovahWorldParts.h for the other parts and the rules they all follow.
#include "DovahWorld.h"         // first: UBT checks the file's own header comes first when it builds the file alone
#include "DovahWorldParts.h"
#include "GameFramework/WorldSettings.h"
#include "RenderTimer.h"
#include "DynamicRHI.h"
#include "ProfilingDebugging/CsvProfiler.h"

DEFINE_LOG_CATEGORY(LogDovahWorld);

// Live knobs: Saved\knobs.txt (lines "DK_NAME value", # = note), read again within 0.25 s of a save while the game runs, and winning
// over the environment; so a number can be tried without a restart. Knobs kept in a static (read once) stay start-only.
TMap<FString, FString>& LiveKnobs()
{
	static TMap<FString, FString> Live; static double Next = 0; static FDateTime Stamp;
	if (!GEngine) return Live;                                                   // too early (static start-up): environment only
	const double Now = FPlatformTime::Seconds();
	if (Now < Next) return Live;
	Next = Now + 0.25;
	const FString File = FPaths::ProjectSavedDir() / TEXT("knobs.txt");
	const FDateTime T = IFileManager::Get().GetTimeStamp(*File);
	if (T == Stamp) return Live;
	Stamp = T; Live.Reset();
	TArray<FString> Lines; FFileHelper::LoadFileToStringArray(Lines, *File);
	for (FString L : Lines) { L.TrimStartAndEndInline(); FString K, V; if (!L.StartsWith(TEXT("#")) && L.Split(TEXT(" "), &K, &V)) Live.Add(K, V.TrimStartAndEnd()); }
	UE_LOG(LogDovahWorld, Display, TEXT("knobs.txt: %d live knobs"), Live.Num());
	return Live;
}
TMap<FString, FString>& KnobEnv() { static TMap<FString, FString> M; return M; }   // 2026-11-13: environment reads kept (a Windows call each, ~350 call sites, many per actor per frame); KnobEnv().Reset() after any SetEnvironmentVar
FString KnobText(const TCHAR* Name) { if (const FString* V = SettingsOverrides().Find(Name)) return *V; if (const FString* V = LiveKnobs().Find(Name)) return *V; static FCriticalSection EnvLock; FScopeLock L(&EnvLock); if (const FString* V = KnobEnv().Find(Name)) return *V; return KnobEnv().Add(Name, FPlatformMisc::GetEnvironmentVariable(Name)); }   // locked: model workers read knobs too
float Knob(const TCHAR* Name, float Default) { const FString V = KnobText(Name); return V.IsEmpty() ? Default : FCString::Atof(*V); }
// Graphics settings, live (author's choice, 2026-11-11). DK_QUALITY = potato | low | medium | high | ultra | psycho picks a column below; a single knob
// set beside it wins over the preset. The first 10 rows are Unreal's own quality groups (BaseScalability.ini: 0 low, 1 medium, 2 high,
// 3 epic, 4 cine); the rest are single engine settings (no preset value = left as the group set it). Nothing set = the project's own
// values, nothing touched. Names checked against the UE 5.8 source; which rows change our run-time world is NOT checked in play yet
// (textures / foliage / view distance: doubtful). Reset restores the values captured before our first change; source preferences stay read-only.
// The same rows are the UE5 SETTINGS page of the pause menu (DovahHud.cpp Ue5Rows): Group = its part of the list, Label = the row's
// name, Opts "Name=value|..." = a stepper, else Min 0 / Max 1 = a tick box, else a slider Min .. Max (whole numbers when the ends are
// whole and 3 or more apart). The ranges are the ones noted per row (ours, from the UE source comments; not measured for cost).
#define Q6(a, b, c, d, e, f) {TEXT(a), TEXT(b), TEXT(c), TEXT(d), TEXT(e), TEXT(f)}
#define GQ TEXT("Potato=0|Low=1|Medium=2|High=3|Psycho=4")   // named as the presets that pick them (Unreal calls them low .. cine)
static const FGfxRow GfxRows[] = {
	{TEXT("DK_LUMEN"), TEXT("sg.GlobalIlluminationQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Light"), TEXT("Lumen light"), TEXT("Off=0|Low=1|Medium=2|High=3|Psycho=4")},     // 0 = Lumen light off
	{TEXT("DK_REFLECTIONS"), TEXT("sg.ReflectionQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Light"), TEXT("Reflections"), GQ},       // 0, 1 = Lumen reflections off
	{TEXT("DK_LUMEN_HWRT"), TEXT("r.Lumen.HardwareRayTracing"), {}, TEXT("Light"), TEXT("Lumen ray tracing"), nullptr, 0, 1},                       // 0 / 1 (project: 1)
	{TEXT("DK_LUMEN_DETAIL"), TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor"), {}, TEXT("Light"), TEXT("Lumen detail"), TEXT("Coarse=32|Normal=16|Fine=8")},     // 32 coarse .. 16 epic .. 8 cine (lower = finer light)
	{TEXT("DK_LUMEN_REFLECT_RES"), TEXT("r.Lumen.Reflections.DownsampleFactor"), {}, TEXT("Light"), TEXT("Reflection size"), TEXT("Half=2|Full=1")},      // 1 full, 2 half
	{TEXT("DK_SHADOWS"), TEXT("sg.ShadowQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Shadows"), TEXT("Shadow quality"), GQ},
	{TEXT("DK_SHADOW_RES"), TEXT("r.Shadow.Virtual.ResolutionLodBiasDirectional"), {}, TEXT("Shadows"), TEXT("Sun shadow detail"), nullptr, -1.5f, 1},    // resolution bias, not penumbra softness
	{TEXT("DK_SHADOW_RES_LAMPS"), TEXT("r.Shadow.Virtual.ResolutionLodBiasLocal"), {}, TEXT("Shadows"), TEXT("Lamp shadow detail"), nullptr, 0, 2},
	{TEXT("DK_SHADOW_SOFT"), TEXT("r.Shadow.Virtual.SMRT.RayCountDirectional"), {}, TEXT("Shadows"), TEXT("Soft edge rays"), nullptr, 0, 16},       // soft edge rays 0 .. 16
	{TEXT("DK_SHADOW_DIST"), TEXT("r.Shadow.DistanceScale"), {}, TEXT("Shadows"), TEXT("Shadow distance"), nullptr, 0.6f, 1},                          // 0.6 .. 1
	{TEXT("DK_CONTACT_SHADOWS"), TEXT("r.ContactShadows"), {}, TEXT("Shadows"), TEXT("Contact shadows"), nullptr, 0, 1},                            // 0 / 1
	{TEXT("DK_RT_SHADOWS"), TEXT("r.RayTracing.Shadows"), {}, TEXT("Shadows"), TEXT("Ray traced shadows"), nullptr, 0, 1},                             // 0 / 1
	{TEXT("DK_AA"), TEXT("sg.AntiAliasingQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Look"), TEXT("Anti-aliasing"), GQ},
	{TEXT("DK_POST"), TEXT("sg.PostProcessQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Look"), TEXT("Post effects"), GQ},
	{TEXT("DK_EFFECTS"), TEXT("sg.EffectsQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Look"), TEXT("Effects"), GQ},
	{TEXT("DK_SHADING"), TEXT("sg.ShadingQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Look"), TEXT("Shading"), GQ},
	{TEXT("DK_SHARPEN"), TEXT("r.Tonemapper.Sharpen"), {}, TEXT("Look"), TEXT("Sharpen"), nullptr, 0, 2},                                // 0 .. 2
	{TEXT("DK_FOG"), TEXT("r.VolumetricFog"), {}, TEXT("Look"), TEXT("Thick fog"), nullptr, 0, 1},                                         // 0 / 1
	{TEXT("DK_CLOUDS"), TEXT("r.VolumetricCloud"), {}, TEXT("Look"), TEXT("Thick clouds"), nullptr, 0, 1},                                    // 0 / 1
	{TEXT("DK_MOTION_BLUR"), TEXT("r.MotionBlurQuality"), {}, TEXT("Look"), TEXT("Motion blur"), nullptr, 0, 4},                             // 0 off .. 4
	{TEXT("DK_BLOOM"), TEXT("r.BloomQuality"), {}, TEXT("Look"), TEXT("Bloom"), nullptr, 0, 5},                                        // 0 off .. 5
	{TEXT("DK_DOF"), TEXT("r.DepthOfFieldQuality"), {}, TEXT("Look"), TEXT("Depth of field"), nullptr, 0, 4},                                   // 0 off .. 4
	{TEXT("DK_LENS_FLARE"), TEXT("r.LensFlareQuality"), {}, TEXT("Look"), TEXT("Lens flare"), nullptr, 0, 3},                               // 0 off .. 3
	{TEXT("DK_FILM_GRAIN"), TEXT("r.FilmGrain"), {}, TEXT("Look"), TEXT("Film grain"), nullptr, 0, 1},                                      // 0 / 1
	{TEXT("DK_TEXTURES"), TEXT("sg.TextureQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Detail"), TEXT("Textures"), GQ},
	{TEXT("DK_FOLIAGE"), TEXT("sg.FoliageQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Detail"), TEXT("Foliage"), GQ},
	{TEXT("DK_VIEW"), TEXT("sg.ViewDistanceQuality"), Q6("0", "1", "2", "3", "3", "4"), TEXT("Detail"), TEXT("View distance"), GQ},
	{TEXT("DK_ANISO"), TEXT("r.MaxAnisotropy"), {}, TEXT("Detail"), TEXT("Texture filtering"), TEXT("1x=1|2x=2|4x=4|8x=8|16x=16")},                                       // 1 .. 16
	{TEXT("DK_RENDER_SCALE"), TEXT("r.ScreenPercentage"), Q6("50", "67", "75", "85", "100", "100"), TEXT("Frame rate"), TEXT("Render scale"), nullptr, 25, 100},   // % of the window drawn, TSR fills the rest
	{TEXT("DK_VSYNC"), TEXT("r.VSync"), {}, TEXT("Frame rate"), TEXT("VSync"), nullptr, 0, 1},                                               // 0 / 1
	{TEXT("DK_FPS_LIMIT"), TEXT("t.MaxFPS"), {}, TEXT("Frame rate"), TEXT("Frame rate limit"), TEXT("No limit=0|30=30|60=60|90=90|120=120|144=144|165=165|240=240")},   // 0 = no limit
};
#undef Q6
#undef GQ
static const TCHAR* GfxNames[6] = {TEXT("potato"), TEXT("low"), TEXT("medium"), TEXT("high"), TEXT("ultra"), TEXT("psycho")};
TConstArrayView<FGfxRow> GfxTable() { return GfxRows; }
int32 GfxPreset() { const FString Q = KnobText(TEXT("DK_QUALITY")).ToLower(); for (int32 i = 0; i < 6; ++i) if (Q == GfxNames[i]) return i; return -1; }   // DK_QUALITY's column, -1 = none
static FString GfxRequest(const FGfxRow& R)
{
	if (const FString* Own = SettingsOverrides().Find(R.Knob)) return *Own;
	const int32 Col = GfxPreset();
	if (SettingsOverrides().Contains(TEXT("DK_QUALITY")) && Col >= 0 && R.Preset[Col]) return R.Preset[Col]; // a user-picked preset wins over inherited debug-file quality rows
	FString V = KnobText(R.Knob); if (V.IsEmpty() && Col >= 0 && R.Preset[Col]) V = R.Preset[Col]; return V;
}
FString GfxNow(const FGfxRow& R)                                             // the row's value now: its own knob, else the picked preset's, else what the engine has
{
	FString V = GfxRequest(R);
	if (V.IsEmpty()) if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(R.Cvar)) V = C->GetString();
	return V;
}
void SetKnob(const FString& Name, const FString& Value)                     // only this page's removable override; legacy debug knobs remain read-only
{
	if (Value.IsEmpty()) SettingsOverrides().Remove(Name); else SettingsOverrides().Add(Name, Value);
	SaveSettingsOverrides();
}
void GfxSetPreset(int32 Col)                                                 // a preset picked: its name in, every single knob out (a single knob would win over it)
{
	if (Col < 0 || Col > 5) return;
	TMap<FString, FString>& Own = SettingsOverrides(); Own.Add(TEXT("DK_QUALITY"), GfxNames[Col]); for (const FGfxRow& R : GfxRows) Own.Remove(R.Knob); SaveSettingsOverrides();
}
void GraphicsKnobs()
{
	SettingsRenderer();
	static FString Was;
	static TMap<FString, FString> Base; static TSet<FString> Applied;
	if (Base.IsEmpty()) for (const FGfxRow& R : GfxRows) if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(R.Cvar)) Base.Add(R.Cvar, C->GetString());
	const FString Q = KnobText(TEXT("DK_QUALITY")).ToLower();
	const int32 Col = GfxPreset(); const TCHAR* const* Names = GfxNames;
	FString Now = Q; TArray<FString> Val;
	for (const FGfxRow& R : GfxRows) { FString V = GfxRequest(R); Now += TEXT("|") + V; Val.Add(MoveTemp(V)); }
	for (const TCHAR* K : {TEXT("DK_UPSCALER"), TEXT("DK_UPSCALE_QUALITY")}) Now += TEXT("|") + KnobText(K);
	if (Now == Was) return;                                                      // nothing changed since the last look
	Was = Now;
	FString Said, Missing;
	// Restore removed individual overrides before a quality group reapplies its inherited child values.
	for (int32 i = 0; i < Val.Num(); ++i) if (Val[i].IsEmpty() && Applied.Remove(GfxRows[i].Cvar))
		if (IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(GfxRows[i].Cvar)) if (const FString* B = Base.Find(GfxRows[i].Cvar)) if (!C->TestFlags(ECVF_ReadOnly)) C->Set(**B, ECVF_SetByConsole);
	for (int32 i = 0; i < Val.Num(); ++i)
	{
		IConsoleVariable* C = IConsoleManager::Get().FindConsoleVariable(GfxRows[i].Cvar);
		if (!C) { Missing += FString(TEXT(" ")) + GfxRows[i].Cvar; continue; }      // an engine update renamed it: said in the log line
		if (C->TestFlags(ECVF_ReadOnly)) continue;
		if (FString(GfxRows[i].Knob) == TEXT("DK_RENDER_SCALE"))
		{
			IConsoleVariable* Fsr = IConsoleManager::Get().FindConsoleVariable(TEXT("r.FidelityFX.FSR.Enabled"));
			IConsoleVariable* Dlss = IConsoleManager::Get().FindConsoleVariable(TEXT("r.NGX.DLSS.Enable"));
			IConsoleVariable* Aa = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod"));
			if ((Fsr && Fsr->GetInt()) || (Dlss && Dlss->GetInt()) || (!KnobText(TEXT("DK_UPSCALE_QUALITY")).IsEmpty() && Aa && Aa->GetInt() == 4)) continue; // selected upscaler owns its input resolution, including an inherited TSR selection
		}
		if (!Val[i].IsEmpty()) { C->Set(*Val[i], ECVF_SetByConsole); Applied.Add(GfxRows[i].Cvar); Said += FString::Printf(TEXT(" %s=%s"), GfxRows[i].Cvar, *Val[i]); }
	}
	UE_LOG(LogDovahWorld, Display, TEXT("graphics settings (preset %s):%s%s"), Col >= 0 ? Names[Col] : TEXT("none"), Said.IsEmpty() ? TEXT(" nothing set") : *Said,
		Missing.IsEmpty() ? TEXT("") : *(TEXT("; NOT in this engine:") + Missing));
}
double PeakGB() { return FPlatformMemory::GetStats().PeakUsedVirtual / 1073741824.0; }   // Windows: the process's peak private bytes (PeakPagefileUsage, WindowsPlatformMemory.cpp:346)
FString TestLine(bool bPass, const FString& Why, double Secs) { return FString::Printf(TEXT("%s %s %.1f %.1f"), bPass ? TEXT("PASS") : TEXT("FAIL"), *Why, Secs, PeakGB()); }

// ---- Papyrus scripts as Blueprints: the helpers their graphs call (UDovahScript in DovahWorld.h) ----
void UDovahScript::PapNative(const FString& Name)
{
	static TMap<FString, int32> Calls;
	if (Calls.FindOrAdd(Name)++ == 0) UE_LOG(LogDovahWorld, Display, TEXT("script: engine command %s not built yet (%s)"), *Name, *GetClass()->GetName());
}

void UDovahScript::GotoState(const FString& NewState)
{
	auto Event = [this](const TCHAR* Name) { if (UFunction* F = FindFunction(Name); F && !F->NumParms) ProcessEvent(F, nullptr); };   // the script's own, if it has one
	Event(TEXT("onEndState"));
	PapState = NewState;
	Event(TEXT("onBeginState"));
}

UDovahScript* UDovahScript::PapGlobal(TSubclassOf<UDovahScript> Class) { return Class ? Class->GetDefaultObject<UDovahScript>() : nullptr; }

FString UDovahScript::PapObjStr(UObject* V) { return V ? FString::Printf(TEXT("[%s <%08X>]"), *V->GetClass()->GetName().LeftChop(2), V->IsA<UDovahScript>() ? uint32(Cast<UDovahScript>(V)->PapForm) : 0u) : TEXT("None"); }

int32 UDovahScript::PapFindIn(void* Arr, const FArrayProperty* P, const void* Value, int32 Start, bool bBack)
{
	FScriptArrayHelper A(P, Arr);
	if (bBack) { for (int32 i = Start < 0 || Start >= A.Num() ? A.Num() - 1 : Start; i >= 0; --i) if (P->Inner->Identical(A.GetRawPtr(i), Value)) return i; }
	else for (int32 i = FMath::Max(0, Start); i < A.Num(); ++i) if (P->Inner->Identical(A.GetRawPtr(i), Value)) return i;
	return -1;
}

DEFINE_FUNCTION(UDovahScript::execPapFind)
{
	Stack.MostRecentProperty = nullptr; Stack.StepCompiledIn<FArrayProperty>(nullptr);
	void* Arr = Stack.MostRecentPropertyAddress; const FArrayProperty* P = CastField<FArrayProperty>(Stack.MostRecentProperty);
	if (!P) { Stack.bArrayContextFailed = true; return; }
	void* Value = FMemory_Alloca(P->Inner->GetElementSize() * P->Inner->ArrayDim);   // the value is read into its own space (as the engine's Array_Find does)
	P->Inner->InitializeValue(Value);
	Stack.MostRecentPropertyAddress = nullptr; Stack.MostRecentPropertyContainer = nullptr; Stack.StepCompiledIn<FProperty>(Value);
	P_GET_PROPERTY(FIntProperty, Start); P_GET_UBOOL(bBack);
	P_FINISH;
	P_NATIVE_BEGIN;
	*(int32*)RESULT_PARAM = Arr ? PapFindIn(Arr, P, Value, Start, bBack) : -1;
	P_NATIVE_END;
	P->Inner->DestroyValue(Value);
}

FTransform UeXf(const FNifXf& X)          // game model-space transform -> UE (y mirrored on both sides: axes x, -y, z)
{
	auto Ue = [](const FVector3f& V) { return FVector(V.X, -V.Y, V.Z); };
	return FTransform(FMatrix(Ue(X.X), -Ue(X.Y), Ue(X.Z), Ue(X.T) * GameXform::CM));
}

FTransform UeLocal(const FHkBone& B)
{
	return FTransform(FQuat(-B.Q.X, B.Q.Y, -B.Q.Z, B.Q.W), FVector(B.T.X, -B.T.Y, B.T.Z) * GameXform::CM, FVector(B.S));
}

ADovahGameMode::ADovahGameMode()
{
	DefaultPawnClass = ADovahCharacter::StaticClass();
	HUDClass = ADovahHud::StaticClass();
}

// The outside eye adaptation range in EV100 (DefaultEngine.ini ExtendDefaultLuminanceRange=1), set to the old UE4 defaults so the look
// stays (UE engine source): min 0.03 / max 8 luminance, histogram log2 -8..4 (Scene.cpp:510-513). The engine turns EV100 back with
// EV100ToLuminance(Lmax, EV) = Lmax x 2^EV and EV100ToLog2(Lmax, EV) = EV + log2(Lmax) (RenderUtils.h:744-758), Lmax = 0.78 /
// r.EyeAdaptation.LensAttenuation (PostProcessEyeAdaptation.cpp:376-388; old units: Lmax 1 fixed); at the default 0.78, Lmax = 1:
// min -5.06, max 3, histogram -8..4. Not driven from the imagespace (IMGS HNAM) yet.
void OutExposureRange(FPostProcessSettings& Pp)
{
	const IConsoleVariable* Q = IConsoleManager::Get().FindConsoleVariable(TEXT("r.EyeAdaptation.LensAttenuation"));
	const float Log2Lmax = FMath::Log2(0.78f / FMath::Max(Q ? Q->GetFloat() : 0.78f, .01f));
	Pp.bOverride_AutoExposureMinBrightness = Pp.bOverride_AutoExposureMaxBrightness = Pp.bOverride_HistogramLogMin = Pp.bOverride_HistogramLogMax = true;
	Pp.AutoExposureMinBrightness = FMath::Log2(0.03f) - Log2Lmax; Pp.AutoExposureMaxBrightness = FMath::Log2(8.f) - Log2Lmax;
	Pp.HistogramLogMin = -8 - Log2Lmax; Pp.HistogramLogMax = 4 - Log2Lmax;
}

// Bloom from an imagespace's HNAM (Hdr[1] Bloom Blur Radius, [2] Bloom Threshold, [3] Bloom Scale); null = Unreal's default bloom.
// The game-to-UE conversion is NOT known: each factor is a GUESS knob, to be measured (devbench: the bloom halo round a night window).
// Start values keep today's look (UE defaults, Scene.cpp:455-459: intensity 0.675, size scale 4, threshold -1 = all light blooms) at
// SkyrimClear's day + FarmInteriorIS values (scale 4, radius 7: FILE). Other imagespaces now differ by their own file values.
void BloomFrom(FPostProcessSettings& Pp, const float* Hdr)
{
	Pp.bOverride_BloomIntensity = Pp.bOverride_BloomThreshold = Pp.bOverride_BloomSizeScale = Hdr != nullptr;
	if (!Hdr) return;
	Pp.BloomIntensity = Hdr[3] * Knob(TEXT("DK_BLOOM_SCALE"), 0.675f / 4);       // GUESS: UE intensity per game Bloom Scale
	Pp.BloomSizeScale = Hdr[1] * Knob(TEXT("DK_BLOOM_RADIUS"), 4.f / 7);         // GUESS: UE size scale per game Bloom Blur Radius
	const float T = Knob(TEXT("DK_BLOOM_THRESHOLD"), 0);                         // GUESS: UE threshold per game Bloom Threshold; 0 = off (UE -1: today)
	Pp.BloomThreshold = T > 0 ? Hdr[2] * T : -1;
}

void ADovahGameMode::StartPlay()
{
	Super::StartPlay();
	UWorld* W = GetWorld();
	ADirectionalLight* Sun = W->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-40, 30, 0));
	Sun->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	ASkyLight* Sky = W->SpawnActor<ASkyLight>();                                // its cube: the weather's ambient (ADovahWorld::TickSky)
	Sky->GetLightComponent()->SetMobility(EComponentMobility::Movable);
	if (Knob(TEXT("DK_UE_SKY"), 0) != 0)                                         // test knob: Unreal's own sky + height fog (the earlier Python version's look) instead of the game's
	{
		Cast<UDirectionalLightComponent>(Sun->GetLightComponent())->SetAtmosphereSunLight(true);
		W->SpawnActor<ASkyAtmosphere>();
		Sky->GetLightComponent()->bRealTimeCapture = true;
		Sky->GetLightComponent()->SetIntensity(0.45f);                         // the earlier Python version's outside light (clear noon): sky fill 0.45, fog 0.002, exposure -0.5
		AExponentialHeightFog* Fog = W->SpawnActor<AExponentialHeightFog>();
		Fog->GetComponent()->SetFogDensity(0.002f);
		Fog->GetComponent()->SetFogInscatteringColor(FLinearColor(0.45f, 0.55f, 0.7f));
	}
	Sky->GetLightComponent()->MarkRenderStateDirty();
	APostProcessVolume* Look = W->SpawnActor<APostProcessVolume>();
	Look->bUnbound = true;
	Look->Settings.bOverride_AutoExposureBias = true;
	Look->Settings.AutoExposureBias = -0.5f;                                     // GUESS (from the earlier Python version); r.DefaultFeature.AutoExposure.Bias (1.0, SceneView.cpp:196) only sets the default this overrides
	OutExposureRange(Look->Settings);
	W->SpawnActor<ADovahWorld>();
}

ADovahWorld::ADovahWorld()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void ADovahWorld::EndPlay(const EEndPlayReason::Type Reason)
{
	for (;;) { { FScopeLock L(&Lock); if (Workers == 0) break; } FPlatformProcess::Sleep(0.01f); }
	FCoreDelegates::OnHandleSystemError.Remove(TestFatal);
	const float MemMax = Knob(TEXT("DK_MEM_MAX"), 0);                              // every Play run ends with one line: game + wall seconds, peak private RAM (over DK_MEM_MAX = FAIL)
	UE_LOG(LogDovahWorld, Display, TEXT("run end: %.1f game s, %.0f wall s, peak private RAM %.1f GB%s"), TestNow, FPlatformTime::Seconds() - StartTime, PeakGB(), MemMax > 0 && PeakGB() > MemMax ? TEXT(" FAIL over DK_MEM_MAX") : TEXT(""));
	if (Quests && Quests->Unmeasured.Num()) UE_LOG(LogDovahWorld, Display, TEXT("run end: knobs read unmeasured (Saved\\knobs.txt): %s"), *FString::Join(Quests->Unmeasured.Array(), TEXT("; ")));   // values no file has: measure them in real Skyrim (devbench)
	Super::EndPlay(Reason);
}

FString TexPath(FString P)
{
	P = P.ToLower().Replace(TEXT("/"), TEXT("\\"));
	while (P.StartsWith(TEXT("\\"))) P.RightChopInline(1);
	const int32 In = P.Find(TEXT("\\textures\\"));    // some NIFs keep Bethesda's build path: ...\data\textures\plants\x.dds
	if (In != INDEX_NONE) P.RightChopInline(In + 1);
	return P.IsEmpty() || P.StartsWith(TEXT("textures\\")) ? P : TEXT("textures\\") + P;
}

void ADovahWorld::BeginPlay()
{
	Super::BeginPlay();
	if (AWorldSettings* Ws = GetWorld()->GetWorldSettings()) { Ws->bGlobalGravitySet = true; Ws->GlobalGravityZ = -Knob(TEXT("DK_GRAVITY"), 1400) * GameXform::CM; }   // knob DK_GRAVITY game units/s2 (1400: OpenSky walk-mode.md, unproven): NPCs, ragdolls, Chaos bodies, arrows; the player's GravityScale then comes out 1
	StartTime = FPlatformTime::Seconds();
	bTestKnobs = !KnobText(TEXT("DK_TEST_UNTIL")).IsEmpty() || !KnobText(TEXT("DK_TEST_MAX")).IsEmpty() || !KnobText(TEXT("DK_MEM_MAX")).IsEmpty();
	if (bTestKnobs || Knob(TEXT("DK_PLAYER_TEST"), -1) >= 0) IFileManager::Get().Delete(*(FPaths::ProjectSavedDir() / TEXT("test_result.txt")));   // no old verdict left over
	if (bTestKnobs)                                                                // a Fatal / check() also writes the verdict (the crash ends the game)
	{
		TestFatal = FCoreDelegates::OnHandleSystemError.AddLambda([this] { if (bTestEnded) return; bTestEnded = true; const FString L = TestLine(false, TEXT("fatal"), TestNow);
			FFileHelper::SaveStringToFile(L + TEXT("\n"), *(FPaths::ProjectSavedDir() / TEXT("test_result.txt"))); UE_LOG(LogDovahWorld, Error, TEXT("test result: %s"), *L); });
		SetTickableWhenPaused(true);                                              // ticks on through the loading holds (TickTest)
		const IConsoleVariable* Det =IConsoleManager::Get().FindConsoleVariable(TEXT("p.Chaos.Solver.Deterministic"));
		UE_LOG(LogDovahWorld, Display, TEXT("test: fixed clock %s (%.4f s a frame), p.Chaos.Solver.Deterministic %d"), FApp::UseFixedTimeStep() ? TEXT("on") : TEXT("OFF"), FApp::GetFixedDeltaTime(), Det ? Det->GetInt() : -9);
	}
	bHoldLoad = !SettingsResume() && Knob(TEXT("DK_MENU"), 1) != 0 && Knob(TEXT("DK_HUD"), 1) != 0 && FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PLAYER_TEST")).IsEmpty() && FPlatformMisc::GetEnvironmentVariable(TEXT("DK_COMPARE")).IsEmpty();   // the same rule ADovahHud opens the start menu by
	const FString Data = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GAME_DATA")), OrderFile = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_LOAD_ORDER"));
	const TArray<FString> Order = GameFiles::LoadOrder(OrderFile);
	FString Ini, Prefs;                                                         // the player's own Skyrim settings
	const FString Mine = FPaths::Combine(FPlatformProcess::UserDir(), TEXT("My Games/Skyrim Special Edition"));
	FFileHelper::LoadFileToString(Ini, *(Mine / TEXT("Skyrim.ini")));
	FFileHelper::LoadFileToString(Prefs, *(Mine / TEXT("SkyrimPrefs.ini")));
	{ const FString Tweaks = SettingsTweakLines(); Ini = Tweaks + Ini; Prefs = Tweaks + Prefs; }   // the settings page's INI tweaks (Mods\UE5Settings\tweaks.ini) go first: every reader below finds ours before the player's own line
	MenuVolume.Reset();                                                         // [AudioMenu] sliders: uID<n> = the SNCT's FormID (decimal), fVal<n> = its value; fAudioMasterVolume
	for (int32 n = 0; n < 32; ++n)
	{
		const FString Id = FString::Printf(TEXT("uID%d="), n), Val = FString::Printf(TEXT("fVal%d="), n);
		const int32 A = Prefs.Find(Id), B = Prefs.Find(Val);
		if (A != INDEX_NONE && B != INDEX_NONE) if (const uint32 F = uint32(FCString::Strtoui64(*Prefs.Mid(A + Id.Len(), 12), nullptr, 10))) MenuVolume.Add(F, FCString::Atof(*Prefs.Mid(B + Val.Len(), 16)));
	}
	MasterVolume = Prefs.Contains(TEXT("fAudioMasterVolume=")) ? FCString::Atof(*Prefs.Mid(Prefs.Find(TEXT("fAudioMasterVolume=")) + 19, 16)) : 1.f;
	UE_LOG(LogDovahWorld, Display, TEXT("sound sliders (SkyrimPrefs.ini): master %.2f, %d categories"), MasterVolume, MenuVolume.Num());
	auto Setting = [](const FString& In, const TCHAR* Key, float Default)
	{
		SettingsIniRead(Key);                                                      // the settings page marks a tweak of this key "used"
		const int32 At = In.Find(FString(Key) + TEXT("="));
		return At == INDEX_NONE ? Default : FCString::Atof(*In.Mid(At + FCString::Strlen(Key) + 1, 16));
	};
	const int32 Grids = FMath::Max(1, int32(Setting(Ini, TEXT("uGridsToLoad"), 5)));   // game default 5
	DuckS = Setting(Ini, TEXT("fMusicDuckingSeconds"), DuckS); UnduckS = Setting(Ini, TEXT("fMusicUnDuckingSeconds"), UnduckS);   // [Audio]; game defaults 6 / 8
	Reach = FMath::Max(1, int32(Knob(TEXT("DK_GRIDS"), 5))) / 2;   // knob DK_GRIDS = cells across (author's choice, 2026-11-09: 5, the game's; was max(ini, 7))
	FarLevel0 = Setting(Prefs, TEXT("fBlockLevel0Distance"), FarLevel0);
	FarLevel1 = Setting(Prefs, TEXT("fBlockLevel1Distance"), FarLevel1);
	FarMax = Setting(Prefs, TEXT("fBlockMaximumDistance"), FarMax);
	{ extern float GTreeDist; GTreeDist = Setting(Prefs, TEXT("fTreeLoadDistance"), Setting(Ini, TEXT("fTreeLoadDistance"), GTreeDist)); }   // [TerrainManager] tree LOD circle (DovahWorldBuild.cpp UpdateTrees)
	{ extern float GLargeRefGrid; GLargeRefGrid = Setting(Prefs, TEXT("uLargeRefLODGridSize"), Setting(Ini, TEXT("uLargeRefLODGridSize"), GLargeRefGrid)); }   // [General] large refs' full-model grid (DovahWorldBuild.cpp UpdateFar)
	if (Knob(TEXT("DK_LOD_SPLIT"), 1) != 0)                                     // [TerrainManager] fSplitDistanceMult (default 1) scales levels 4 and 8, each capped at the maximum;
	{                                                                           // level 4 always keeps one ring past the loaded cells (OpenSky distant-lod.md "Rings")
		const float Split = Setting(Prefs, TEXT("fSplitDistanceMult"), Setting(Ini, TEXT("fSplitDistanceMult"), 1.f));
		FarLevel0 = FMath::Min(FarMax, FMath::Max(Split * FarLevel0, (Reach + 1) * 4096.f)); FarLevel1 = FMath::Min(FarMax, FMath::Max(Split * FarLevel1, FarLevel0));
	}
	GrassStep = FMath::Max(10.f, Setting(Ini, TEXT("iMinGrassSize"), Setting(Prefs, TEXT("iMinGrassSize"), GrassStep)));   // not set in the default inis: 60, as the earlier Python version (unchecked; the game's default is in its exe)
	GrassFade = Setting(Prefs, TEXT("fGrassStartFadeDistance"), GrassFade);
	bAlwaysRunPref = Setting(Prefs, TEXT("bAlwaysRunByDefault"), 1) != 0;          // game default: on
	UE_LOG(LogDovahWorld, Display, TEXT("grass: a try every %.0f units, drawn to %.0f"), GrassStep, GrassFade);
	UE_LOG(LogDovahWorld, Display, TEXT("loading %d x %d cells round the player; far view: level 4 to %.0f, 8 to %.0f, 16 to %.0f"), Reach * 2 + 1, Reach * 2 + 1, FarLevel0, FarLevel1, FarMax);
	FString Error;
	if (Data.IsEmpty() || !Game.Load(Data, Order, Error))                     // an empty plugins.txt is fine: the base masters load without it
	{
		Note = FString::Printf(TEXT("DovahKin: cannot read the game (DK_GAME_DATA=%s, DK_LOAD_ORDER=%s) %s"), *Data, *OrderFile, *Error);
		UE_LOG(LogDovahWorld, Error, TEXT("%s"), *Note);
		return;
	}
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)                    // addon nodes (ADDN): number -> model, hung on BSValueNodes
		if (R.Value.Sig == TEXT("ADDN") && !R.Value.Model.IsEmpty())
			GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("DATA") && L >= 4) { int32 N; FMemory::Memcpy(&N, P, 4); AddonModel.Add(uint32(N), TEXT("meshes\\") + R.Value.Model.ToLower().Replace(TEXT("/"), TEXT("\\"))); }
			});
	UE_LOG(LogDovahWorld, Display, TEXT("%d addon nodes (ADDN)"), AddonModel.Num());
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)                    // ground textures (LTEX) -> their grass kinds (GRAS)
		if (R.Value.Sig == TEXT("LTEX"))
			for (uint32 Id : GameFiles::Grasses(R.Value))
			{
				FGrass Gr; const FRecordInfo* Gi = Game.Records.Find(Id);
				if (!Gi || !GameFiles::Grass(*Gi, Gr) || Gr.Model.IsEmpty()) continue;
				Gr.Model = TEXT("meshes\\") + Gr.Model.ToLower().Replace(TEXT("/"), TEXT("\\"));
				GrassOf.FindOrAdd(R.Key).Add(Gr);
			}
	UE_LOG(LogDovahWorld, Display, TEXT("%d ground textures offer grass"), GrassOf.Num());
	TArray<FString> Unlisted; GameFiles::OpenArchives(Data, Game.Plugins, Archives, InArchive, &Unlisted);   // the game's order: a mod's archive or loose file wins
	UE_LOG(LogDovahWorld, Display, TEXT("archives: %d (+ loose files: %d); not in Skyrim.ini or named by a plugin, put lowest: %s"), Archives.Num() - 1, Archives.Last().Names.Num(), *FString::Join(Unlisted, TEXT(", ")));
	{
		FString HkErr;
		const FString Exe = FPaths::Combine(FPaths::GetPath(Data), TEXT("SkyrimSE.exe"));
		if (Hk.FromExe(Exe, HkErr)) { UE_LOG(LogDovahWorld, Display, TEXT("havok layouts from %s: %d classes"), *Exe, Hk.Classes.Num()); }
		else UE_LOG(LogDovahWorld, Warning, TEXT("havok layouts from %s: %s (actors stand still)"), *Exe, *HkErr);
		TArray<uint8> Bytes; const FString Af = TEXT("meshes\\animationdatasinglefile.txt");
		if (const int32* A = InArchive.Find(Af); A && Archives[*A].Read(Af, Bytes) && AnimData.Load(Bytes, HkErr)) { UE_LOG(LogDovahWorld, Display, TEXT("animation data: %d projects"), AnimData.Projects.Num()); }
		else { UE_LOG(LogDovahWorld, Warning, TEXT("animation data not read (%s): no root motion"), *HkErr); }
	}
	GameKeys();
	{                                                                              // the player: looks of NPC_ 00000007 (checked: DumpRefs -Packages player race), its movement types, jump
		FActorLooks L;
		PlayerScale = Game.Refs.FindRef(PlayerRef).Scale;
		if (GameFiles::Looks(Game, 7, 1, ActorRand, L)) { ActorDraw(L, PlayerDraw); PlayerDraw.T.SetScale3D(FVector(L.Height * PlayerScale)); ActorDraw(L, FirstDraw, true); FirstDraw.T.SetScale3D(FVector(L.Height * PlayerScale)); }
		PlayerFootsteps = FootstepsOf(L);
		UE_LOG(LogDovahWorld, Display, TEXT("player footstep set: %s"), *Game.Records.FindRef(PlayerFootsteps).Edid);
		for (int32 Pass = 0; Pass < 2; ++Pass)                                     // SoundPlay.<name>: SNDR editor IDs first, then SOUN -> its SNDR (seen: 96 + 40 of the 140 names in the graphs; 4 neither)
			for (const TPair<uint32, FSound>& It : Game.Sounds)
				if (const FRecordInfo* R = Game.Records.Find(It.Key); R && !R->Edid.IsEmpty() && It.Value.Sig == (Pass ? TEXT("SOUN") : TEXT("SNDR")) && !SoundByName.Contains(R->Edid.ToLower()))
					SoundByName.Add(R->Edid.ToLower(), Pass ? It.Value.Descriptor : It.Key);
		FActorRec Race; if (const FRecordInfo* R = Game.Records.Find(L.Race)) GameFiles::ActorRec(*R, Race);
		auto ByEdid = [this](const TCHAR* Sig, const TCHAR* Edid) { for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == Sig && It.Value.Edid == Edid) return It.Key; return 0u; };
		const TCHAR* Own[4] = {TEXT("RNMV"), nullptr, nullptr, TEXT("SWMV")};       // the race's own run / swim types; others: the game's NPC_*_MT by name (unchecked: the exe picks them)
		const TCHAR* Named[4] = {TEXT("NPC_Default_MT"), TEXT("NPC_Sprinting_MT"), TEXT("NPC_Sneaking_MT"), TEXT("NPC_Swimming_MT")};
		TArray<FString> Bits;
		for (int32 i = 0; i < 4; ++i)
		{
			const uint32* M = Own[i] ? Race.Moves.Find(Own[i]) : nullptr;
			const uint32 Id = M ? *M : ByEdid(TEXT("MOVT"), Named[i]);
			if (const FRecordInfo* R = Game.Records.Find(Id)) { GameFiles::ActorRec(*R, MoveOf[i]); MoveName[i] = R->Edid; }
			const TArray<float>& S = MoveOf[i].Speeds;
			Bits.Add(S.Num() >= 8 ? FString::Printf(TEXT("%s walk %.1f run %.1f back %.1f/%.1f side %.1f/%.1f"), *MoveName[i], S[4], S[5], S[6], S[7], S[1], S[3]) : MoveName[i] + TEXT(" (no SPED)"));
		}
		FActorRec J; if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("GMST"), TEXT("fJumpHeightMin")))) { GameFiles::ActorRec(*R, J); JumpHeight = J.Value; }
		if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("GMST"), TEXT("fInitialPowerAttackDelay")))) { FActorRec D; GameFiles::ActorRec(*R, D); PowerDelay = D.Value; }   // hold this long = power attack (by name, unchecked)
		if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("GMST"), TEXT("fCombatDistance")))) { FActorRec D; GameFiles::ActorRec(*R, D); CombatDistance = D.Value; }   // melee reach = this x weapon Reach (by name, unchecked)
		if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("GMST"), TEXT("fPowerAttackDefaultBonus")))) { FActorRec D; GameFiles::ActorRec(*R, D); PowerBonus = D.Value; }
		auto Gmst = [&](const TCHAR* Name) { FActorRec D; if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("GMST"), Name))) GameFiles::ActorRec(*R, D); return D.Value; };
		for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("GMST")) { FActorRec D; GameFiles::ActorRec(It.Value, D); Gmsts.Add(It.Value.Edid, D.Value); }   // DetectPlayer reads these by name
		for (const TPair<const TCHAR*, float*>& S : TArray<TPair<const TCHAR*, float*>>{{TEXT("fSandboxDurationBase"), &SandboxBase}, {TEXT("fFastWalkInterpolationBetweenWalkAndRun"), &FastWalkMix}, {TEXT("fSandboxDurationMultIdleMarker"), &SandboxMultMarker}, {TEXT("fSandboxDurationMultFurniture"), &SandboxMultFurniture},
			{TEXT("fBlockWeaponBase"), &BlockWeaponBase}, {TEXT("fBlockWeaponScaling"), &BlockWeaponScaling}, {TEXT("fShieldBaseFactor"), &ShieldBase}, {TEXT("fShieldScalingFactor"), &ShieldScaling}, {TEXT("fBlockSkillMult"), &BlockSkillMult}, {TEXT("fBlockPowerAttackMult"), &BlockPowerMult},
			{TEXT("fCombatSneakHandMult"), &SneakMult[0]}, {TEXT("fCombatSneak1HSwordMult"), &SneakMult[1]}, {TEXT("fCombatSneak1HDaggerMult"), &SneakMult[2]}, {TEXT("fCombatSneak1HAxeMult"), &SneakMult[3]}, {TEXT("fCombatSneak1HMaceMult"), &SneakMult[4]},
			{TEXT("fCombatSneak2HSwordMult"), &SneakMult[5]}, {TEXT("fCombatSneak2HAxeMult"), &SneakMult[6]}, {TEXT("fDamageSneakAttackMult"), &SneakAttackMult}, {TEXT("fSneakAttackSkillUsageMelee"), &SneakSkillUse},
			{TEXT("fMoveCharWalkBase"), &WalkBase}, {TEXT("fMoveCharRunBase"), &RunBase},
			{TEXT("fSandboxDurationRangeMult"), &SandboxRange}, {TEXT("fSandboxEnergyMult"), &SandboxEnergyMult}, {TEXT("fSandboxDurationMultWandering"), &SandboxMultWander}, {TEXT("fSandboxEnergyMultWandering"), &SandboxEnergyWander}, {TEXT("fSandboxEnergyMultIdleMarker"), &SandboxEnergyMarker}, {TEXT("fSandboxEnergyMultFurniture"), &SandboxEnergyFurniture},
			{TEXT("fSandboxCylinderBottom"), &SandboxBottom}, {TEXT("fSandboxCylinderTop"), &SandboxTop}, {TEXT("fBumpReactionIdealMoveDist"), &BumpDist},
			{TEXT("fBumpReactionMinMoveDist"), &BumpMin}, {TEXT("fBumpReactionSmallDelayTime"), &BumpDelay}, {TEXT("fBumpReactionSmallWaitTimer"), &BumpWait}, {TEXT("fCombatRangedDistance"), &RangedDistance}, {TEXT("fCombatFleeDistanceExterior"), &FleeDistance}, {TEXT("fAIPowerAttackNPCChance"), &PowerChance},
			{TEXT("fCombatRangedAttackHoldTimeMin"), &BowHoldMin}, {TEXT("fCombatRangedAttackHoldTimeMax"), &BowHoldMax}})
			if (Game.Records.Contains(ByEdid(TEXT("GMST"), S.Key))) *S.Value = Gmst(S.Key);   // not in the plugins: the game's own value (header, read in the game by getgs)
		SprintDrain = Gmst(TEXT("fSprintStaminaDrainMult")); AttackStaminaBase = Gmst(TEXT("fStaminaAttackWeaponBase")); AttackStaminaMult = Gmst(TEXT("fStaminaAttackWeaponMult")); PowerStaminaMult = Gmst(TEXT("fPowerAttackStaminaPenalty"));
		{                                                                     // a per-value delay setting missing: fDamagedAVRegenDelay, else 1 s (OpenSky actor-value-store.md)
			auto Has = [&](const TCHAR* N) { return Game.Records.Contains(ByEdid(TEXT("GMST"), N)); };
			const float AvDelay = Has(TEXT("fDamagedAVRegenDelay")) ? Gmst(TEXT("fDamagedAVRegenDelay")) : 1.f;
			const TCHAR* Names[3] = {TEXT("fDamagedHealthRegenDelay"), TEXT("fDamagedMagickaRegenDelay"), TEXT("fDamagedStaminaRegenDelay")};
			for (int32 i = 0; i < 3; ++i) RegenDelay[i] = Has(Names[i]) ? Gmst(Names[i]) : AvDelay;
		}
		BlockMax = Gmst(TEXT("fBlockMax"));
		DeathReload = Gmst(TEXT("fPlayerDeathReloadTime")); SkillDamageMax = Gmst(TEXT("fDamagePCSkillMax")); CombatRegen[0] = Gmst(TEXT("fCombatHealthRegenRateMult")); CombatRegen[1] = Gmst(TEXT("fCombatMagickaRegenRateMult")); CombatRegen[2] = Gmst(TEXT("fCombatStaminaRegenRateMult"));
		UE_LOG(LogDovahWorld, Display, TEXT("player death reload %.1f s; regen in combat x %.2f / %.2f / %.2f"), DeathReload, CombatRegen[0], CombatRegen[1], CombatRegen[2]);
		FActorRec Me; if (const FRecordInfo* R = Game.Records.Find(7)) GameFiles::ActorRec(*R, Me);   // the player's own health / magicka / stamina (NPC_ DNAM; checked vs xEdit)
		AvMax[0] = Av[0] = Me.Health; AvMax[1] = Av[1] = Me.Magicka; AvMax[2] = Av[2] = Me.Stamina;
		ArmorScale = Gmst(TEXT("fArmorScalingFactor")); ArmorMax = Gmst(TEXT("fMaxArmorRating"));
		UE_LOG(LogDovahWorld, Display, TEXT("player armor %.0f: hits cut to %.0f %% (fArmorScalingFactor %.2f, most %.0f %%)"), PlayerDraw.Armor, ArmorCut(PlayerDraw.Armor) * 100, ArmorScale, ArmorMax);
		for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("RELA")) { FRelation Ra; if (GameFiles::Relation(It.Value, Ra)) { Rel.Add(uint64(Ra.Parent) << 32 | Ra.Child, Ra.Rank); Rel.Add(uint64(Ra.Child) << 32 | Ra.Parent, Ra.Rank); } }
		SkillCurve = Gmst(TEXT("fSkillUseCurve")); LevelBase = Gmst(TEXT("fXPLevelUpBase")); LevelMult = Gmst(TEXT("fXPLevelUpMult"));
		for (int32 k = 0; k < 18; ++k) { SkillLv[k] = Me.Skills.IsValidIndex(k) ? Me.Skills[k] : 15; if (const FRecordInfo* R = Game.Records.Find(0x44C + k)) GameFiles::Skill(*R, SkillOf[k]); }
		UE_LOG(LogDovahWorld, Display, TEXT("player skills (NPC_ DNAM): %s; level %d, next at %.0f XP (fXPLevelUpBase %.0f + level x fXPLevelUpMult %.0f), skill curve %.2f"),
			*FString::JoinBy(TArray<int32>{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17}, TEXT(" "), [&](int32 k) { return FString::Printf(TEXT("%s=%.0f"), *Game.Records.FindRef(0x44C + k).Edid.Mid(2), SkillLv[k]); }), Level, LevelBase + Level * LevelMult, LevelBase, LevelMult, SkillCurve);
		for (int32 i = 0; i < 3; ++i) Regen[i] = Race.Stats.IsValidIndex(12 + i) ? Race.Stats[12 + i] : 0;
		UE_LOG(LogDovahWorld, Display, TEXT("player health / magicka / stamina %.0f / %.0f / %.0f, regen %.1f / %.1f / %.1f %% a second after %.1f / %.1f / %.1f s; sprint drain %.1f, power attack %.0f + weight x %.1f"),
			Av[0], Av[1], Av[2], Regen[0], Regen[1], Regen[2], RegenDelay[0], RegenDelay[1], RegenDelay[2], SprintDrain, AttackStaminaBase, AttackStaminaMult);
		const FString Wn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_WEAPON")).IsEmpty() ? FString(TEXT("IronSword")) : FPlatformMisc::GetEnvironmentVariable(TEXT("DK_WEAPON"));
		if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("WEAP"), *Wn)); R && GameFiles::Weapon(*R, Weapon) && !Weapon.Model.IsEmpty())
		{
			WeaponModel = TEXT("meshes\\") + Weapon.Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(WeaponModel);
			if (const FRecordInfo* F = Game.Records.Find(Weapon.FirstObject); F && !F->Model.IsEmpty()) { FirstWeaponModel = TEXT("meshes\\") + F->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(FirstWeaponModel); }
		}
		UE_LOG(LogDovahWorld, Display, TEXT("player first person: skeleton %s, graph %s, %d models (%s); weapon first-person model %s"), *FirstDraw.Skeleton, *FirstDraw.Behavior, FirstDraw.Models.Num(), *FString::Join(FirstDraw.Models, TEXT(", ")), *FirstWeaponModel);
		if (Weapon.AnimType == 7)                                                 // a bow (WEAP animation type 7): its arrows (AMMO -> PROJ: speed, gravity, range, flight model)
		{
			AmmoName = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_AMMO")).IsEmpty() ? FString(TEXT("IronArrow")) : FPlatformMisc::GetEnvironmentVariable(TEXT("DK_AMMO"));
			if (const FRecordInfo* R = Game.Records.Find(ByEdid(TEXT("AMMO"), *AmmoName))) GameFiles::Item(*R, Ammo);
			if (const FRecordInfo* R = Game.Records.Find(Ammo.Projectile)) { GameFiles::Projectile(*R, ArrowProj); if (!R->Model.IsEmpty()) { ArrowModel = TEXT("meshes\\") + R->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); StartModel(ArrowModel); } }
			UE_LOG(LogDovahWorld, Display, TEXT("player bow: arrows %s (damage %.1f), projectile %s speed %.0f gravity %.2f range %.0f, model %s"), *AmmoName, Ammo.Damage, *Game.Records.FindRef(Ammo.Projectile).Edid, ArrowProj.Speed, ArrowProj.Gravity, ArrowProj.Range, *ArrowModel);
		}
		for (int32 h = 0; h < 2; ++h)   // knobs DK_LEFT_HAND / DK_RIGHT_HAND=<SPEL editor id>: that spell readied in the hand (DovahPlayer.cpp ReadySpell logs it)
			if (const FString Sn = FPlatformMisc::GetEnvironmentVariable(h ? TEXT("DK_RIGHT_HAND") : TEXT("DK_LEFT_HAND")); !Sn.IsEmpty()) ReadySpell(h, ByEdid(TEXT("SPEL"), *Sn));
		UE_LOG(LogDovahWorld, Display, TEXT("player weapon %s: %s, damage %d, speed %.2f, reach %.2f, type %d, stagger %.2f; power attack after %.2f s (fInitialPowerAttackDelay)"), *Wn, *WeaponModel, Weapon.Damage, Weapon.Speed, Weapon.Reach, Weapon.AnimType, Weapon.Stagger, PowerDelay);
		TArray<FString> RaceMoves; for (const TPair<FString, uint32>& It : Race.Moves) RaceMoves.Add(FString::Printf(TEXT("%s %08X"), *It.Key, It.Value));
		UE_LOG(LogDovahWorld, Display, TEXT("player: race %s (own movement types: %s), %d models, skeleton %s, graph %s; %s; jump fJumpHeightMin %.1f units"),
			*Game.Records.FindRef(L.Race).Edid, RaceMoves.Num() ? *FString::Join(RaceMoves, TEXT(", ")) : TEXT("none"), PlayerDraw.Models.Num(), *L.Skeleton, *L.Behavior, *FString::Join(Bits, TEXT("; ")), JumpHeight);
	}
	if (FString ClipPath = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_CLIP")).ToLower(); !ClipPath.IsEmpty())   // test knob: one clip for every actor of that folder
	{
		TArray<uint8> Bytes; FHavok H; FString E;
		if (!InArchive.Contains(ClipPath))                                       // a bare file name: the shortest archive path ending in it
		{
			const FString End = TEXT("\\") + FPaths::GetCleanFilename(ClipPath);
			TArray<FString> Hits; for (const TPair<FString, int32>& N : InArchive) if (N.Key.EndsWith(End)) Hits.Add(N.Key);
			Hits.Sort([](const FString& X, const FString& Y) { return X.Len() < Y.Len(); });
			UE_LOG(LogDovahWorld, Display, TEXT("clip %s: %d archive paths end in it: %s"), *ClipPath, Hits.Num(), *FString::Join(Hits, TEXT(", ")));
			if (Hits.Num()) ClipPath = Hits[0];
		}
		Clip = MakeShared<FHavok::FAnim>();
		const int32* A = InArchive.Find(ClipPath);
		if (!A || !Archives[*A].Read(ClipPath, Bytes) || !H.Load(Bytes, E) || !H.Animation(*Clip, E) || Clip->Frames.Num() < 2)
		{ UE_LOG(LogDovahWorld, Warning, TEXT("clip %s: not read (%s)"), *ClipPath, A ? *E : TEXT("not in any archive")); Clip.Reset(); }
		else
		{
			ClipKind = ClipPath.Left(FMath::Max(0, ClipPath.Find(TEXT("\\animations\\"))));
			UE_LOG(LogDovahWorld, Display, TEXT("clip %s: %.2f s, %d frames, %d tracks, for %s"), *ClipPath, Clip->Duration, Clip->Frames.Num(), Clip->Tracks, *ClipKind);
		}
	}

	Tamriel = 0;
	for (const TPair<uint32, FRecordInfo>& R : Game.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) Tamriel = R.Key;
	bSunT = GameFiles::SunTimes(Game, Tamriel, SunT);
	UE_LOG(LogDovahWorld, Display, TEXT("sun: climate sunrise %.2f-%.2f h, sunset %.2f-%.2f h%s"), SunT[0], SunT[1], SunT[2], SunT[3], bSunT ? TEXT("") : TEXT(" (NOT found: the sun stays still)"));
	TMap<FIntPoint, int32> CellOf;
	auto CellAt = [&](const FIntPoint& Key) -> FCell&
	{
		int32& Ci = CellOf.FindOrAdd(Key, INDEX_NONE);
		if (Ci == INDEX_NONE) { Ci = Cells.Num(); Cells.AddDefaulted_GetRef().Key = Key; }
		return Cells[Ci];
	};
	uint32 WorldWaterType = 0; float WorldWater = FLT_MAX;                                                 // WRLD DNAM: default land height, default water height
	if (const FRecordInfo* W = Game.Records.Find(Tamriel))
		GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DNAM") && L >= 8) FMemory::Memcpy(&WorldWater, P + 4, 4); if (S == TEXT("NAM2") && L >= 4) FMemory::Memcpy(&WorldWaterType, P, 4); });
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)                    // ground + water per cell
	{
		if (R.Value.Sig != TEXT("CELL") || R.Value.World != Tamriel) continue;
		FIntPoint Grid; uint32 Flags; float Water;
		if (!GameFiles::Cell(R.Value, Grid, Flags, Water)) continue;
		FCell& C = CellAt(Grid);
		if (Game.Land.Contains(R.Key)) C.LandCell = R.Key;
		if (Flags & 0x2) C.Water = Water == FLT_MAX ? WorldWater : Water;       // "has water": own height or the world's
		C.Rec = R.Key; C.WaterType = WorldWaterType;
		GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XCWT") && L >= 4) FMemory::Memcpy(&C.WaterType, P, 4); });
	}
	int32 Odd[2] = {};                                                          // points left out of interior boxes: refs, navmesh points
	auto Sane = [](const float* P) { return FMath::Abs(P[0]) < 1e7f && FMath::Abs(P[1]) < 1e7f && FMath::Abs(P[2]) < 1e7f; };   // some data points are -107,374,176 = the float of bytes CC CC CC CC (an unset fill)
	for (const TPair<uint32, FRef>& It : Game.Refs)
	{
		const FRef& R = It.Value;
		const FRecordInfo* Cell = Game.Records.Find(R.Cell);
		const FRecordInfo* Base = Game.Records.Find(R.Base);
		if (!Cell || !Base || (R.Flags & 0x20) || !GameFiles::StartsOn(Game, R)) continue;   // deleted / off at a new game (own flag or enable parents)
		const bool bInside = Cell->Sig == TEXT("CELL") && !Cell->World;             // interior: its own lists (its actors: below, kept with the cell outside their door)
		if (!bInside && Cell->World != Tamriel) continue;
		if (bInside) { FInterior& In = Interiors.FindOrAdd(R.Cell); if (Sane(R.Pos)) In.Box += FVector3f(R.Pos[0], R.Pos[1], R.Pos[2]); else ++Odd[0]; }
		if (Base->Sig == TEXT("HAZD")) { CellHazards.FindOrAdd(R.Cell).Add(R.Form); continue; }   // placed hazard (PHZD): SpawnHazard when its cell is built
		const FIntPoint Key(FMath::FloorToInt(R.Pos[0] / CellUnits), FMath::FloorToInt(R.Pos[1] / CellUnits));
		if (Base->Sig == TEXT("NPC_") || Base->Sig == TEXT("LVLN"))               // actor; placed dead (ACHR flag 0x200): hidden until bodies can lie down (author's choice)
		{
			if (!(R.Flags & 0x200) && !bInside) { CellAt(Key).Actors.Add(ActorRef.Num()); ActorRef.Add(R); }
			continue;
		}
		TArray<int32>& Refs = bInside ? Interiors[R.Cell].Refs : CellAt(Key).Refs;
		TArray<int32>& Lights = bInside ? Interiors[R.Cell].Lights : CellAt(Key).Lights;
		const FSound* Marker = Game.Sounds.Find(R.Base);                           // sound marker (SOUN -> its SNDR), or a fire / stream / torch with its own looping sound (SNAM)
		if (const uint32 Snd = Marker && Marker->Sig == TEXT("SOUN") ? Marker->Descriptor : Base->Sound)
		{
			(bInside ? Interiors[R.Cell].Sounds : CellAt(Key).Sounds).Add(Heard.Num());
			Heard.Emplace(R.Form, Snd);
		}
		FLight L;
		if (Base->Sig == TEXT("LIGH") && GameFiles::Light(*Base, L) && !(L.Flags & (GameFiles::LightNegative | GameFiles::LightOff)))   // not negative (Unreal has none) / off by default
		{
			Lights.Add(Lit.Num());
			Lit.Add(R);
		}
		if (Base->Model.IsEmpty()) continue;
		FString Model = TEXT("meshes\\") + Base->Model.ToLower().Replace(TEXT("/"), TEXT("\\"));
		{
			bool* Has = SwapBases.Find(R.Base);
			if (!Has) Has = &SwapBases.Add(R.Base, GameFiles::AltTextures(Game, *Base, TEXT("MODS")).Num() > 0);
			if (*Has) Model += FString::Printf(TEXT("@%08X"), R.Base);             // MODS texture swaps: its own copy of the model (StartModel applies them)
		}
		if (Model.StartsWith(TEXT("meshes\\markers\\")) || FPaths::GetCleanFilename(Model).StartsWith(TEXT("marker"))) continue;   // editor-only shapes (rule from the earlier Python version)
		if (const FRef* To = R.Door ? Game.Refs.Find(R.Door) : nullptr)           // a load door to the open world or an interior: a doorway, its model not drawn (author's choice)
			if (const FRecordInfo* Tc = Game.Records.Find(To->Cell); Tc && Tc->Sig == TEXT("CELL") && (!Tc->World || Tc->World == Tamriel) && !(To->Flags & 0x20))
			{
				FDoorway& D = Doorways.AddDefaulted_GetRef();
				D.Ref = R.Form; D.To = To->Form; D.Space = bInside ? R.Cell : 0; D.ToSpace = Tc->World ? 0 : To->Cell; D.Model = Model;
				if (Knob(TEXT("DK_PORTALS"), 0) != 0) continue;                    // knob DK_PORTALS=1: walk-through doorways with a live view (its own later step, author's choice); else drawn, used with E (the game's way)
			}
		Refs.Add(Placed.Num());
		PlacedIndex.Add(R.Form, Placed.Num()); Placed.Add(R); PlacedModel.Add(Model);
	}
	{                                                                             // doorways: each door's near side = where the door it leads to sends you (XTEL)
		TMap<uint32, int32> Of; for (int32 i = 0; i < Doorways.Num(); ++i) Of.Add(Doorways[i].Ref, i);
		TArray<float> Far; int32 NoPair = 0;
		for (FDoorway& D : Doorways)
		{
			const FRef& A = Game.Refs[D.Ref]; const FRef& B = Game.Refs[D.To];
			if (const int32* O = Of.Find(D.To)) D.Other = *O; else ++NoPair;
			if (B.Door != D.Ref) ++NoPair;                                          // check: the other door leads back to this one
			const FVector3f Near = FVector3f(B.DoorPos[0], B.DoorPos[1], B.DoorPos[2]) - FVector3f(A.Pos[0], A.Pos[1], A.Pos[2]);
			D.Front = FVector3f(Near.X, Near.Y, 0).GetSafeNormal();
			Far.Add(Near.Size());
		}
		Far.Sort();
		UE_LOG(LogDovahWorld, Display, TEXT("doorways: %d load doors (models not drawn), %d without a door leading back; door to its near-side spot: min %.0f / median %.0f / max %.0f units"),
			Doorways.Num(), NoPair, Far.Num() ? Far[0] : 0.f, Far.Num() ? Far[Far.Num() / 2] : 0.f, Far.Num() ? Far.Last() : 0.f);
	}
	{                                                                             // each interior's spot under the map: rows in FormID order, a gap all round
		const double T0 = FPlatformTime::Seconds();
		for (const TPair<uint32, FNavmesh>& N : Game.Navmesh)
			if (!N.Value.World) if (FInterior* In = Interiors.Find(N.Value.Cell)) for (const FVector3f& V : N.Value.Verts) { if (Sane(&V.X)) In->Box += V; else ++Odd[1]; }
		float Low = FLT_MAX, High = -FLT_MAX;                                     // the open world's lowest / highest ground and placed object
		for (const TPair<uint32, FRecordInfo>& R : Game.Records)
		{
			FLandCell L;
			if (R.Value.Sig != TEXT("CELL") || R.Value.World != Tamriel || !Game.Land.Contains(R.Key) || !GameFiles::Land(Game.Land[R.Key], L)) continue;
			for (float Z : L.Height) { Low = FMath::Min(Low, Z); High = FMath::Max(High, Z); }
		}
		for (const FRef& R : Placed) if (const FRecordInfo* C = Game.Records.Find(R.Cell); C && C->World == Tamriel && Sane(R.Pos)) Low = FMath::Min(Low, R.Pos[2]);   // High: ground only (one open-world object sits at z 5,920,000)
		// ponytail: the gap stands in for model sizes (refs give only their centres); measure models if one ever pokes out
		constexpr float Gap = 4096, RowWidth = 400000;
		const bool bUp = !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_INTERIORS_UP")).IsEmpty();   // test knob: above the map instead (fog test)
		TArray<uint32> Ids; Interiors.GetKeys(Ids); Ids.Sort();
		{                                                                         // check: the biggest interiors (xEdit's refs: at most ~50,000 units across)
			TArray<uint32> Big = Ids; Big.Sort([&](uint32 A, uint32 B) { return Interiors[A].Box.GetSize().Size2D() > Interiors[B].Box.GetSize().Size2D(); });
			for (int32 i = 0; i < 5 && i < Big.Num(); ++i) UE_LOG(LogDovahWorld, Display, TEXT("  interior box %d: %s %08X %s"), i, *Game.Records.FindRef(Big[i]).Edid, Big[i], *Interiors[Big[i]].Box.ToString());
		}
		float X = -RowWidth / 2, Y = -RowWidth / 2, RowDeep = 0; int32 N = 0;
		for (uint32 Id : Ids)
		{
			FInterior& In = Interiors[Id];
			if (!In.Box.IsValid) continue;
			const FVector3f S = In.Box.GetSize();
			if (X + S.X > RowWidth / 2) { X = -RowWidth / 2; Y += RowDeep + Gap; RowDeep = 0; }
			In.Shift = FVector3f(X - In.Box.Min.X, Y - In.Box.Min.Y, bUp ? High + Gap - In.Box.Min.Z : Low - Gap - In.Box.Max.Z);
			X += S.X + Gap; RowDeep = FMath::Max(RowDeep, S.Y); ++N;
			if (const FRecordInfo* C = Game.Records.Find(Id); C && GameFiles::CellLight(*C, In.Light) && In.Light.Template)   // the template's values where the cell inherits (bits learned by DumpRefs -Lighting)
				if (const FRecordInfo* T = Game.Records.Find(In.Light.Template); T)
				{
					FCellLight Tl; GameFiles::CellLight(*T, Tl); const uint32 B = In.Light.Inherit; FCellLight& O = In.Light;
					if (B & 1) O.Ambient = Tl.Ambient;            if (B & 2) O.Directional = Tl.Directional;   if (B & 4) { O.FogNear = Tl.FogNear; O.FogFar = Tl.FogFar; }
					if (B & 8) O.FogNearDist = Tl.FogNearDist;    if (B & 16) O.FogFarDist = Tl.FogFarDist;     if (B & 32) { O.RotXY = Tl.RotXY; O.RotZ = Tl.RotZ; }
					if (B & 64) O.DirFade = Tl.DirFade;           if (B & 128) O.FogClip = Tl.FogClip;          if (B & 256) O.FogPower = Tl.FogPower;
					if (B & 512) O.FogMax = Tl.FogMax;            if (B & 1024) { O.FadeBegin = Tl.FadeBegin; O.FadeEnd = Tl.FadeEnd; }
				}   // unchecked: whether "Fog Color" also covers the far colour; the directional ambient colours have no inherit bit (cell's own kept)
			if (const FRecordInfo* C = Game.Records.Find(Id)) GameFiles::ForSub(C->Raw, [&In](const FString& Sb, const uint8* P, int32 L) { if (Sb == TEXT("XCIM") && L >= 4) FMemory::Memcpy(&In.Imagespace, P, 4); });   // its own imagespace (checked: DumpRefs -Weather)
		}
		UE_LOG(LogDovahWorld, Display, TEXT("interiors: %d placed %s the map (ground + objects %.0f .. %.0f), rows %.0f units wide, last row at y %.0f; left out of the boxes: %d refs, %d navmesh points past 10,000,000 units), %.2f s"),
			N, bUp ? TEXT("above") : TEXT("under"), Low, High, RowWidth, Y, Odd[0], Odd[1], FPlatformTime::Seconds() - T0);
	}
	auto IsInterior = [&](uint32 Cell) { const FRecordInfo* C = Game.Records.Find(Cell); return C && C->Sig == TEXT("CELL") && !C->World; };
	for (const TPair<uint32, FRef>& It : Game.Refs)                             // interior doors whose other side is in the open world
	{
		const FRef& R = It.Value; const FRef* To = R.Door ? Game.Refs.Find(R.Door) : nullptr;
		const FRecordInfo* ToCell = To ? Game.Records.Find(To->Cell) : nullptr;
		if (To && !(R.Flags & 0x20) && IsInterior(R.Cell) && ToCell && ToCell->World == Tamriel) DoorsOut.FindOrAdd(R.Cell).Add(R.Form);
	}
	for (TPair<uint32, TArray<uint32>>& D : DoorsOut) D.Value.Sort();
	int32 Inside = 0;
	for (const TPair<uint32, FRef>& It : Game.Refs)                             // actors placed in those interiors: kept with the cell outside their door, hidden while inside
	{
		const FRef& R = It.Value; const FRecordInfo* Base = Game.Records.Find(R.Base);
		const TArray<uint32>* Ds = DoorsOut.Find(R.Cell);
		if (!Ds || !Base || (R.Flags & (0x20 | 0x200)) || !GameFiles::StartsOn(Game, R) || (Base->Sig != TEXT("NPC_") && Base->Sig != TEXT("LVLN"))) continue;
		const FRef& D = Game.Refs[(*Ds)[0]];
		CellAt(FIntPoint(FMath::FloorToInt(D.DoorPos[0] / CellUnits), FMath::FloorToInt(D.DoorPos[1] / CellUnits))).Actors.Add(ActorRef.Num());
		ActorRef.Add(R); ++Inside;
	}
	for (const TPair<uint32, FRef>& It : Game.Refs)                             // sandbox spots: furniture and idle markers
	{
		const FRef& R = It.Value; const FRecordInfo* Base = Game.Records.Find(R.Base); const FRecordInfo* Cell = Game.Records.Find(R.Cell);
		if (Base && Cell && (Base->Sig == TEXT("FURN") || Base->Sig == TEXT("IDLM")) && !(R.Flags & 0x20) && (Cell->World == Tamriel || !Cell->World) && GameFiles::StartsOn(Game, R)) SandboxSpots.Add(R.Form);
	}
	Nav.Build(Game);
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)                    // the clock the game starts with
	{
		if (R.Value.Sig != TEXT("GLOB")) continue;
		FActorRec G; GameFiles::ActorRec(R.Value, G);
		if (R.Value.Edid == TEXT("GameHour")) Hour = G.Value; else if (R.Value.Edid == TEXT("TimeScale")) TimeScale = G.Value;
		else if (R.Value.Edid == TEXT("GameDay")) StartDate[0] = G.Value; else if (R.Value.Edid == TEXT("GameMonth")) StartDate[1] = G.Value;   // the calendar's start (GameDate)
		else if (R.Value.Edid == TEXT("GameYear")) StartDate[2] = G.Value; else if (R.Value.Edid == TEXT("GameDaysPassed")) StartDate[3] = G.Value;
	}
	{ int32 D, M, Y, Wd; GameDate(D, M, Y, Wd); UE_LOG(LogDovahWorld, Display, TEXT("calendar: day %d of month %d (0 = Morning Star), year 4E %d, weekday %d (0 = Sundas); GLOB GameDaysPassed %.0f"), D, M, Y, Wd, StartDate[3]); }
	if (FString H = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_HOUR")); !H.IsEmpty()) Hour = FCString::Atof(*H);   // test knob: start the clock at another hour
	UE_LOG(LogDovahWorld, Display, TEXT("AI: clock %.2f h, time scale %.0f; %d interiors with doors out, %d actors placed inside them; %d sandbox spots (furniture, idle markers); sandbox %.2f h x %.1f / %.1f, cylinder %.0f..%.0f, keep apart %.0f"), Hour, TimeScale, DoorsOut.Num(), Inside, SandboxSpots.Num(), SandboxBase, SandboxMultMarker, SandboxMultFurniture, SandboxBottom, SandboxTop, BumpDist);
	MaxWorkers = FMath::Max(1, int32(FPlatformMisc::NumberOfCoresIncludingHyperthreads() * Limit));
	ActorRand.Initialize(int32(FDateTime::Now().GetTicks()));
	UE_LOG(LogDovahWorld, Display, TEXT("%d plugins, %d archives, %d open-world objects + %d lights + %d actors in %d cells, %d workers, %.1f s"),
		Game.Plugins.Num(), Archives.Num(), Placed.Num(), Lit.Num(), ActorRef.Num(), Cells.Num(), MaxWorkers, FPlatformTime::Seconds() - StartTime);

	for (const TPair<uint32, FRecordInfo>& R : Game.Records)                    // start: where the Riverwood inn's inside door sends you
		if (R.Value.Sig == TEXT("CELL") && R.Value.Edid == TEXT("RiverwoodSleepingGiantInn"))
			for (const TPair<uint32, FRef>& F : Game.Refs)
				if (F.Value.Cell == R.Key && F.Value.Door)
				{
					const float CM = GameXform::CM;
					const double Deg[3] = {FMath::RadiansToDegrees(F.Value.DoorRot[0]), FMath::RadiansToDegrees(F.Value.DoorRot[1]), FMath::RadiansToDegrees(F.Value.DoorRot[2])};
					double Loc[3], Ro[3];
					GameXform::ToUE(F.Value.DoorPos, Deg, Loc, Ro);
					Start = FVector(Loc[0], Loc[1], Loc[2]);
					StartTurn = FRotator(0, Ro[1], 0);
					UE_LOG(LogDovahWorld, Display, TEXT("start: outside the Riverwood inn door, game %.0f %.0f %.0f"), F.Value.DoorPos[0], F.Value.DoorPos[1], F.Value.DoorPos[2]);
				}
	if (Knob(TEXT("DK_START_HELGEN"), 1) != 0)                                   // author's choice, 2026-11-09: the world loads around Helgen: start at the intro quest's player marker
		for (const TPair<uint32, FRecordInfo>& Q : Game.Records)                // (QUST MQ101's alias "PlayerStartMarker": its ALFR forced ref, xEdit's quest export); knob DK_START_HELGEN=0: Riverwood
			if (Q.Value.Sig == TEXT("QUST") && Q.Value.Edid == TEXT("MQ101"))
			{
				uint32 Mk = 0; FString Last;
				GameFiles::ForSub(Q.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("ALID")) Last = Game.Text(-1, P, L); else if (S == TEXT("ALFR") && L >= 4 && !Mk && Last == TEXT("PlayerStartMarker")) { uint32 V; FMemory::Memcpy(&V, P, 4); Mk = Game.Global(Q.Value.Plugin, V); } });
				const FRef* F = Mk ? Game.Refs.Find(Mk) : nullptr;
				if (!F) { UE_LOG(LogDovahWorld, Warning, TEXT("start: MQ101's PlayerStartMarker alias has no placed ref (%08X): Riverwood"), Mk); break; }
				const TPair<uint32, FRecordInfo> R(Mk, FRecordInfo());
				const double Deg[3] = {FMath::RadiansToDegrees(F->Rot[0]), FMath::RadiansToDegrees(F->Rot[1]), FMath::RadiansToDegrees(F->Rot[2])};
				double Loc[3], Ro[3]; GameXform::ToUE(F->Pos, Deg, Loc, Ro);
				Start = FVector(Loc[0], Loc[1], Loc[2]); StartTurn = FRotator(0, Ro[1], 0);
				UE_LOG(LogDovahWorld, Display, TEXT("start: Helgen, the intro's player marker %08X, game %.0f %.0f %.0f"), R.Key, F->Pos[0], F->Pos[1], F->Pos[2]);
				break;
			}
	if (Start.IsZero()) UE_LOG(LogDovahWorld, Warning, TEXT("start: Riverwood inn door not found, starting at 0 0"));
	TArray<FString> At;                                                         // test knob DK_START="x y z" (game units): start there instead
	FPlatformMisc::GetEnvironmentVariable(TEXT("DK_START")).ParseIntoArrayWS(At);
	if (At.Num() >= 4) StartTurn.Pitch = FCString::Atof(*At[3]);              // optional 4th word: look down/up (degrees)
	if (At.Num() >= 5) StartTurn.Yaw = FCString::Atof(*At[4]);                // optional 5th word: turn (UE yaw degrees, 0 = game +x)
	if (At.Num() >= 3) { const float CM = GameXform::CM; Start = FVector(FCString::Atof(*At[0]) * CM, -FCString::Atof(*At[1]) * CM, FCString::Atof(*At[2]) * CM); }
	if (const FString Name = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_INSIDE")); !Name.IsEmpty())   // test knob: start in this interior (editor ID), where its door from outside sends you
		for (const TPair<uint32, TArray<uint32>>& D : DoorsOut)
			if (Game.Records.FindRef(D.Key).Edid == Name)
				if (const FRef* Out = Game.Refs.Find(Game.Refs[D.Value[0]].Door))
				{
					const bool bSpot = At.Num() >= 3;                                  // with DK_START: that spot (the interior's own game units) and its turn
					const FVector3f P = (bSpot ? FVector3f(FCString::Atof(*At[0]), FCString::Atof(*At[1]), FCString::Atof(*At[2])) : FVector3f(Out->DoorPos[0], Out->DoorPos[1], Out->DoorPos[2])) + ShiftOf(D.Key);
					const FRotator Keep = StartTurn;
					const float Pp[3] = {P.X, P.Y, P.Z};
					const double Deg[3] = {FMath::RadiansToDegrees(Out->DoorRot[0]), FMath::RadiansToDegrees(Out->DoorRot[1]), FMath::RadiansToDegrees(Out->DoorRot[2])};
					double Loc[3], Ro[3];
					GameXform::ToUE(Pp, Deg, Loc, Ro);
					Start = FVector(Loc[0], Loc[1], Loc[2]); StartTurn = bSpot ? Keep : FRotator(0, Ro[1], 0); PlayerIn = D.Key;
					UE_LOG(LogDovahWorld, Display, TEXT("start: inside %s, game %.0f %.0f %.0f (+ its shift)"), *Name, Out->DoorPos[0], Out->DoorPos[1], Out->DoorPos[2]);
				}
#if WITH_EDITOR
	if (GEditor && GetWorld()->WorldType == EWorldType::PIE && At.Num() < 3 && FPlatformMisc::GetEnvironmentVariable(TEXT("DK_INSIDE")).IsEmpty())   // Play in the editor (no DK_START / DK_INSIDE): the editor's play spot, else its camera (when Play stops the editor moves its camera to the player, or keeps the F8 fly camera)
	{
		const TOptional<FPlayInEditorSessionInfo> Info = GEditor->GetPlayInEditorSessionInfo();
		const bool bSpot = Info.IsSet() && Info->OriginalRequestParams.StartLocation.IsSet();
		if (bSpot || GCurrentLevelEditingViewportClient)
		{
			Start = bSpot ? Info->OriginalRequestParams.StartLocation.GetValue() : GCurrentLevelEditingViewportClient->GetViewLocation();
			StartTurn = FRotator(0, (bSpot ? Info->OriginalRequestParams.StartRotation.Get(FRotator::ZeroRotator) : GCurrentLevelEditingViewportClient->GetViewRotation()).Yaw, 0); PlayerIn = 0;
			UE_LOG(LogDovahWorld, Display, TEXT("start: the editor's %s, game %.0f %.0f %.0f"), bSpot ? TEXT("play spot") : TEXT("camera"), Start.X / GameXform::CM, -Start.Y / GameXform::CM, Start.Z / GameXform::CM);
		}
	}
#endif
	SetActorLocation(FVector(Start.X, Start.Y, 0));                             // the loader's own spot
	InitScripts(); // normal play also needs attached scripts / Blueprint natives; this does not start a quest
}


bool ADovahWorld::OverLimit(FString& Why) const
{
	const FPlatformMemoryStats S = FPlatformMemory::GetStats();
	const double Ram = S.TotalPhysical ? 1.0 - double(S.AvailablePhysical) / double(S.TotalPhysical) : 0;
	FTextureMemoryStats T;
	RHIGetTextureMemoryStats(T);
	const double Gpu = T.DedicatedVideoMemory > 0 ? double(T.StreamingMemorySize + T.NonStreamingMemorySize) / double(T.DedicatedVideoMemory) : 0;
	const double Own = double(S.UsedPhysical) / 1073741824.0, Cap = Knob(TEXT("DK_RAM_GB"), 32.f);   // this process's RAM vs the cap (knob DK_RAM_GB, default 32 GB)
	Why = FString::Printf(TEXT("RAM %.0f%% (game %.1f of %.0f GB), texture memory %.0f%% of %lld MB, %d models held"), Ram * 100, Own, Cap, Gpu * 100, T.DedicatedVideoMemory >> 20, Waiting.Num());
	return Ram >= Limit || Gpu >= Limit || Own >= Cap;
}

// Nothing left to load round the player: no cell waiting for models, no model being read or waiting to be built, no texture
// still streaming in. Unchecked: Lumen lighting still settles a moment after this (the compare waits DK_COMPARE_LIGHT on top).
bool ADovahWorld::Loaded()
{
	{
		FScopeLock L(&Lock);
		if (Workers || Pending.Num() || Parsed.Num()) return false;                 // Pending holds the brake's Waiting ones too
	}
	return !Queue.Num() && !FarPending.Num() && IStreamingManager::Get().GetNumWantingResources() == 0;
}

void FrameSplit::Report(float Dt)   // DovahWorldParts.h
{
	static TMap<FName, double> Sum; static double Frames = 0, Time = 0, Worst = 0, GameMs = 0, RenderMs = 0, GpuMs = 0, ReportAt = 0;
	TMap<FName, double>& P = Parts();
	auto Line = [](const TMap<FName, double>& M, double Div)
	{
		TArray<TPair<FName, double>> A = M.Array(); A.Sort([](const TPair<FName, double>& X, const TPair<FName, double>& Y) { return X.Value > Y.Value; });
		FString S; for (const TPair<FName, double>& X : A) if (X.Value / Div >= 0.00005) S += FString::Printf(TEXT(", %s %.1f"), *X.Key.ToString(), X.Value / Div * 1000);
		return S.Mid(2);
	};
	const double Now = FPlatformTime::Seconds();
	{ double Ours = 0; for (const TPair<FName, double>& X : P) Ours += X.Value; if (Dt > Ours) P.Add(TEXT("engine"), Dt - Ours); }   // the rest of the frame: Unreal's own work (movement, mesh updates, draw set-up, waits)
	if (ReportAt > 0 && Dt > 0.1f) UE_LOG(LogDovahWorld, Display, TEXT("slow frame %.0f ms: %s"), Dt * 1000.f, *Line(P, 1));
#if CSV_PROFILER
	if (FCsvProfiler::Get()->IsCapturing()) for (const TPair<FName, double>& X : P) FCsvProfiler::RecordCustomStat(FName(*(TEXT("DK/") + X.Key.ToString())), CSV_CATEGORY_INDEX_GLOBAL, float(X.Value * 1000), ECsvCustomStatOp::Set);
#endif
	for (const TPair<FName, double>& X : P) Sum.FindOrAdd(X.Key) += X.Value;
	++Frames; Time += Dt; Worst = FMath::Max(Worst, double(Dt));
	GameMs += FPlatformTime::ToMilliseconds(GGameThreadTime); RenderMs += FPlatformTime::ToMilliseconds(GRenderThreadTime); GpuMs += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
	if (ReportAt == 0) ReportAt = Now + 5;
	if (Now >= ReportAt)
	{
		UE_LOG(LogDovahWorld, Display, TEXT("frame: %.1f ms (%.0f fps), worst %.0f ms | game thread %.1f, render %.1f, GPU %.1f | parts: %s"), Time / Frames * 1000, Frames / FMath::Max(Time, 1e-6),
			Worst * 1000, GameMs / Frames, RenderMs / Frames, GpuMs / Frames, *Line(Sum, Frames));
		Sum.Reset(); Frames = Time = Worst = GameMs = RenderMs = GpuMs = 0; ReportAt = Now + 5;
	}
	P.Reset(); LastLap() = Now;
}

void ADovahWorld::Tick(float Dt)
{
	FrameSplit::Report(Dt);
	Super::Tick(Dt);
	{ static double Next = 0; const double Now = FPlatformTime::Seconds(); if (Now >= Next) { Next = Now + 0.25; GraphicsKnobs(); } }   // 4 a second, as knobs.txt is read (it does disk checks: OptiScaler files); the settings page calls it at once on a change
	TickTest(Dt);
	FrameSplit::Lap(TEXT("start"));
	if (Cells.IsEmpty())
	{
		if (!Note.IsEmpty() && GEngine) GEngine->AddOnScreenDebugMessage(1, 5.f, FColor::Red, Note);
		return;
	}
	ACharacter* Pawn = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0));
	if (Pawn && !bMovedPawn)                                                       // first tick with a pawn: hold it at the start until the ground there is solid
	{
		bMovedPawn = true;
		if (ADovahCharacter* Pc = Cast<ADovahCharacter>(Pawn)) Pc->bAlwaysRun = bAlwaysRunPref;
		Pawn->SetActorLocation(Start + FVector(0, 0, 150));
		if (Pawn->GetController()) Pawn->GetController()->SetControlRotation(StartTurn);    // facing the way the door sends you
		Pawn->GetCharacterMovement()->SetMovementMode(MOVE_None);
	}
	if (ADovahCharacter* Pc = Cast<ADovahCharacter>(Pawn)) PlayerMove(Pc, Dt);
	FrameSplit::Lap(TEXT("player"));
	FVector Here = Pawn ? Pawn->GetActorLocation() : GetActorLocation();
	bool bFree = false;                                                            // Play in the editor + F8 (let go of the player): load round the editor's fly camera instead
#if WITH_EDITOR
	if (GEditor && GEditor->bIsSimulatingInEditor && GetWorld()->WorldType == EWorldType::PIE)
		for (const FLevelEditorViewportClient* V : GEditor->GetLevelViewportClients())
			if (V && V->IsSimulateInEditorViewport()) { Here = V->GetViewLocation(); bFree = true; break; }
#endif
	{                                                                              // which interior the player is in: inside a built one's box (a quarter of the gap round it)
		const FVector3f G(Here.X / GameXform::CM, -Here.Y / GameXform::CM, Here.Z / GameXform::CM);
		uint32 Now = 0;
		for (const TPair<uint32, FInterior>& It : Interiors)
			if (Built(It.Key) && It.Value.Box.ExpandBy(1024).IsInside(G - It.Value.Shift)) Now = It.Key;
		if (Now || !PlayerIn || Built(PlayerIn)) PlayerIn = Now;                    // a start inside (DK_INSIDE) holds until that interior is built
		JailTick(Dt);                                                              // DovahTown.cpp: a waiting jail move / escape (after PlayerIn, so its move into a cell holds this frame)
		if (Pawn && bWalking && !bFree) { Doorway(Pawn, Here); Here = Pawn->GetActorLocation(); if (Knob(TEXT("DK_PORTALS"), 0) != 0) UpdateViews(Pawn); }   // where a crossing put the player: the old spot (under the map) with PlayerIn = outside dropped every open-world cell for a frame (3 broken frames walking out: seen)
		// test knob DK_AUTOWALK=<after s>: walk to the nearest doorway, through it, 3 s on
		if (WalkAt < 0) { const FString W = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_AUTOWALK")); WalkAt = W.IsEmpty() ? 1e9f : FCString::Atof(*W); WalkFrom = PlayerIn; }
		if (Pawn && bWalking && FPlatformTime::Seconds() - StartTime > WalkAt && WalkOn > 0)
		{
			AController* Pc = Pawn->GetController();
			const FVector3f Me = FVector3f(Pawn->GetActorLocation().X, -Pawn->GetActorLocation().Y, 0) / GameXform::CM - ShiftOf(PlayerIn);
			const FDoorway* Best = nullptr;
			for (const FDoorway& D : Doorways) if (D.Space == PlayerIn && D.bShape && (!Best || FVector2f::DistSquared(FVector2f(Me), FVector2f(D.Centre)) < FVector2f::DistSquared(FVector2f(Me), FVector2f(Best->Centre)))) Best = &D;
			if (Best && PlayerIn == WalkFrom && FVector2f::Distance(FVector2f(Me), FVector2f(Best->Centre)) < 120) GUseDoor = true;   // the game's way: E at the door
			if (PlayerIn != WalkFrom) WalkOn -= GetWorld()->GetDeltaSeconds();     // through: straight on for a while
			else if (Best && Pc) { const FVector3f To = Best->Centre - Best->Front * 100 - Me; Pc->SetControlRotation(FRotator(0, -FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)), 0)); }   // aim past the door's line
			if (Best && FPlatformTime::Seconds() > NextNote)
			{
				NextNote = FPlatformTime::Seconds() + 1;
				FHitResult Hit; const FVector Eye = Pawn->GetActorLocation(), Ahead = FRotator(0, Pawn->GetControlRotation().Yaw, 0).Vector();
				FCollisionQueryParams Q; Q.AddIgnoredActor(Pawn);
				const bool bHit = GetWorld()->LineTraceSingleByChannel(Hit, Eye, Eye + Ahead * 400, ECC_Pawn, Q);
				UE_LOG(LogDovahWorld, Display, TEXT("autowalk: at game %.0f %.0f, door %08X centre %.0f %.0f %.0f front %.2f %.2f wide %.0f high %.0f, side %.0f; ahead: %s"), Me.X, Me.Y, Best->Ref,
					Best->Centre.X, Best->Centre.Y, Best->Centre.Z, Best->Front.X, Best->Front.Y, Best->HalfWide, Best->HalfHigh, Best->Side,
					bHit ? *FString::Printf(TEXT("%s at %.0f units"), *GetNameSafe(Hit.GetComponent()), Hit.Distance / GameXform::CM) : TEXT("nothing in 280 units"));
			}
			Pawn->AddMovementInput(FRotator(0, Pawn->GetControlRotation().Yaw, 0).Vector(), 1.f);
		}
		if (PlayerIn != LitFor && FPlatformMisc::GetEnvironmentVariable(TEXT("DK_OUTSIDE_LIGHT")).IsEmpty()) LightFor(PlayerIn);   // test knob: keep the open world's light + fog inside
	}
	WantInteriors();
	const TArray<uint32>* InDoors = PlayerIn ? DoorsOut.Find(PlayerIn) : nullptr;  // inside: the open world loads round the interior's door outside
	const FVector2D Spot = InDoors && InDoors->Num() ? FVector2D(Game.Refs[(*InDoors)[0]].DoorPos[0], Game.Refs[(*InDoors)[0]].DoorPos[1]) : FVector2D(Here.X / GameXform::CM, -Here.Y / GameXform::CM);
	const FIntPoint MyCell(FMath::FloorToInt(Spot.X / CellUnits), FMath::FloorToInt(Spot.Y / CellUnits));
	auto Away = [&MyCell](const FCell& C) { return FMath::Max(FMath::Abs(C.Key.X - MyCell.X), FMath::Abs(C.Key.Y - MyCell.Y)); };
	for (int32 i = 0; i < Cells.Num(); ++i)                                         // the game's way: load the grid round the player, drop cells a step past it
	{
		FCell& C = Cells[i];
		if (C.bQueued && !C.Interior && Away(C) > Reach + 1)
		{
			// ponytail: retain occupied vehicles' source cells so their actors stay alive while travelling; transfer component ownership if long journeys make retained cells costly.
			if (!Posers.ContainsByPredicate([&](const TSharedPtr<FPoser>& P) { return P->Cell == C.Key && (Rides.Contains(P->Ref) || Tether.FindKey(P->Ref)); })) { Queue.Remove(i); Unload(C); }
		}
		else if (C.bDone && !C.bHit) AddCollision(C);
	}
	if (MyCell != FarCell) { FarCell = MyCell; UpdateFar(Spot, MyCell); }
	for (auto It = FarPending.CreateIterator(); It; ++It)                           // far-view blocks whose mesh is made
		if (const TObjectPtr<UStaticMesh>* SM = Meshes.Find(It.Key()))
		{
			UStaticMeshComponent* F = nullptr;
			if (*SM)
			{
				F = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), (*SM)->GetFName()));
				F->SetMobility(EComponentMobility::Movable);
				F->SetStaticMesh(*SM);
				F->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				F->SetCastShadow(false);
				F->SetupAttachment(GetRootComponent());
				F->SetAbsolute(true, true, true);
				F->SetWorldLocation(It.Value());
				F->RegisterComponent();
			}
			FarShown.Add(It.Key(), F);
			It.RemoveCurrent();
		}
	{                                                                                  // no-hole far swap (DovahWorldBuild.cpp UpdateFar): new blocks made + cells in reach built (or 8 s): hole box and old blocks swap together
		extern TArray<TWeakObjectPtr<UStaticMeshComponent>> GFarOld; extern FLinearColor GFarNext[2]; extern bool GFarWait; extern double GFarSince;
		bool bIn = GFarWait && !FarPending.Num();
		if (bIn) for (const FCell& C : Cells) if (!C.Interior && !C.bDone && Away(C) <= Reach) { bIn = false; break; }
		if (GFarWait && (bIn || FPlatformTime::Seconds() - GFarSince > 8))
		{
			GFarWait = false; HideMin = GFarNext[0]; HideMax = GFarNext[1];
			for (UMaterialInstanceDynamic* MI : FarLooks) { MI->SetVectorParameterValue(TEXT("HideMin"), HideMin); MI->SetVectorParameterValue(TEXT("HideMax"), HideMax); }
			for (TWeakObjectPtr<UStaticMeshComponent>& O : GFarOld) if (O.IsValid()) O->DestroyComponent();
			GFarOld.Reset();
		}
	}
	if (Pawn && !bWalking)
		for (const FCell& C : Cells)
			if ((PlayerIn ? C.Interior == PlayerIn : C.Key == MyCell && !C.Interior) && C.bHit) { bWalking = true; Pawn->GetCharacterMovement()->SetMovementMode(FPlatformMisc::GetEnvironmentVariable(TEXT("DK_FLY")).IsEmpty() ? MOVE_Walking : MOVE_Flying); UE_LOG(LogDovahWorld, Display, TEXT("ground under the player is solid: walking (%.0f s)"), FPlatformTime::Seconds() - StartTime);
					FHitResult Hit; FCollisionQueryParams Q; Q.AddIgnoredActor(Pawn); const FVector P = Pawn->GetActorLocation();   // outside: stand on the top surface (an editor camera start was 400,000 units under the map and fell: seen)
					if (!PlayerIn && !GetWorld()->LineTraceSingleByChannel(Hit, P, P - FVector(0, 0, 1e5), ECC_Visibility, Q)   // only with nothing under the start (from far above it took the inn's roof over its door: seen)
						&& GetWorld()->LineTraceSingleByChannel(Hit, FVector(P.X, P.Y, 1e6), FVector(P.X, P.Y, -1e6), ECC_Visibility, Q))
					{
						Pawn->SetActorLocation(Hit.ImpactPoint + FVector(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2), false, nullptr, ETeleportType::TeleportPhysics);
						UE_LOG(LogDovahWorld, Display, TEXT("start: put on the ground at game height %.0f (was %.0f)"), Hit.ImpactPoint.Z / GameXform::CM, P.Z / GameXform::CM);
					} }
	if (Pawn && bWalking && !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_CINE")).IsEmpty())   // test knob for videos: circle the start once a minute, 25 m out, 6 m up, looking at it
	{
		const double A = GetWorld()->GetTimeSeconds() * UE_TWO_PI / 60;
		Pawn->GetCharacterMovement()->SetMovementMode(MOVE_None);
		Pawn->SetActorLocation(Start + FVector(FMath::Cos(A) * 2500, FMath::Sin(A) * 2500, 600));
		if (Pawn->GetController()) Pawn->GetController()->SetControlRotation((Start + FVector(0, 0, 150) - Pawn->GetActorLocation()).Rotation());
	}
	const FString LookAt = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_LOOK"));   // test knob: follow this actor (AI name, e.g. Embry) from 250 units, turning round it once in 20 s
	if (Pawn && bWalking && !LookAt.IsEmpty())
		for (const TSharedPtr<FPoser>& P : Posers)
			if (P->Mind && P->Mind->Name == LookAt && P->Lead && P->Lead->IsVisible())
			{
				const FVector At = P->Lead->Bounds.Origin;
				const double A = GetWorld()->GetTimeSeconds() * UE_TWO_PI / 20;
				Pawn->GetCharacterMovement()->SetMovementMode(MOVE_None);
				Pawn->SetActorLocation(At + FVector(FMath::Cos(A), FMath::Sin(A), 0.2) * 250 * GameXform::CM);
				if (Pawn->GetController()) Pawn->GetController()->SetControlRotation((At - EyeAt(Pawn)).Rotation());
				break;
			}
	if (Pawn && bWalking) CompareTick(Pawn);

	FString Why;
	bLimit = OverLimit(Why);
	int32 Busy; { FScopeLock L(&Lock); Busy = Workers; }
	if (!bLimit && Busy < MaxWorkers && !bHoldLoad)                                           // start the nearest cells not started yet
	{
		int32 Best = INDEX_NONE; double BestD = 0;
		for (int32 i = 0; i < Cells.Num(); ++i)
		{
			if (Cells[i].bQueued || Away(Cells[i]) > Reach) continue;
			const double D = FVector2D::DistSquared(Spot, FVector2D((Cells[i].Key.X + 0.5) * CellUnits, (Cells[i].Key.Y + 0.5) * CellUnits));
			if (Best == INDEX_NONE || D < BestD) { Best = i; BestD = D; }
		}
		if (Best != INDEX_NONE)
		{
			Cells[Best].bQueued = true;
			Queue.Add(Best);
			FCell& Cb = Cells[Best];
			ResetCell(Cb);                                                         // left long enough ago: back to its plugin state (before its actors roll)
			for (int32 r : Cb.Refs) StartModel(PlacedModel[r]);
			RollActors(Cb);
			FLandCell L;                                                           // the grass its painted ground offers
			const TArray<uint8>* D = Cb.LandCell ? Game.Land.Find(Cb.LandCell) : nullptr;
			if (D && GameFiles::Land(*D, L))
			{
				TSet<FString> Want;
				auto Offer = [&](uint32 T) { if (const TArray<FGrass>* K = GrassOf.Find(T)) for (const FGrass& Gr : *K) Want.Add(Gr.Model); };
				for (uint32 B : L.Base) Offer(B);
				for (const FLandCell::FLayer& Y : L.Layers) Offer(Y.Tex);
				Cb.Grass = Want.Array();
				for (const FString& M : Cb.Grass) StartModel(M);
			}
		}
	}
	FrameSplit::Lap(TEXT("cells"));
	TickFx(Dt);
	FrameSplit::Lap(TEXT("effects"));
	TickShaderAnims();
	FrameSplit::Lap(TEXT("shader anims"));
	if (Knob(TEXT("DK_AUDIO"), 1) != 0)   // DK_AUDIO=0: audio processing disabled, not merely muted; restart when changing this switch
	{
		TickSounds(Dt);
		TickMusic(Dt);
		TickAmbience(Dt);                                                        // region / acoustic-space ambience, dialogue duck (DovahFx.cpp)
	}
	FrameSplit::Lap(TEXT("audio"));
	const float Now_ = float(FPlatformTime::Seconds() - StartTime);              // moving parts: every copy follows its node's keys
	TArray<FTransform> Moved;
	const APlayerCameraManager* Cm = GetWorld()->GetFirstPlayerController() ? GetWorld()->GetFirstPlayerController()->PlayerCameraManager.Get() : nullptr;
	for (const TSharedPtr<FMover>& Mv : Movers)
	{
		const FTransform L = UeXf(Mv->Anims->AnimAt(Mv->Anim, Now_));
		const int32 Board = Mv->Anims->Anims[Mv->Anim].Billboard;
		Moved.Reset();
		for (int32 k = 0; k < Mv->Where.Num(); ++k)
		{
			const FTransform& W = Mv->Where[k];
			const TPair<FString, float>* Pl = RefSeqs.IsEmpty() || !Mv->Refs.IsValidIndex(k) ? nullptr : RefSeqs.Find(Mv->Refs[k]);   // this copy plays its own sequence (Open / Close ...)
			FTransform X = (Pl ? UeXf(Mv->Anims->AnimAt(Mv->Anim, Now_ - Pl->Value, Pl->Key)) : L) * W;
			// from NifSkope src/gl/glnode.cpp BillboardNode::viewTrans (BSD-3), used and edited: may differ from the source; checked against the game's files.
			// NifSkope sets the node's turn in view space to none: its X = view right, Y = view up, Z = toward the eye (game axes; UE y is game -y).
			// Rotate-about-up modes (nif.xml 1, 5, 9) keep the node's own Z and turn its -Y to the eye. Which axis faces the eye there: unchecked.
			if (Board >= 0 && Cm)
			{
				const FRotationMatrix V(Cm->GetCameraRotation());
				const FVector F = V.GetUnitAxis(EAxis::X), Up = V.GetUnitAxis(EAxis::Z);
				const FVector ToEye = (Cm->GetCameraLocation() - X.GetLocation()).GetSafeNormal();
				if (Board == 1 || Board == 5 || Board == 9)
				{
					const FVector Z = X.GetUnitAxis(EAxis::Z);
					const FVector Y = (ToEye - Z * FVector::DotProduct(ToEye, Z)).GetSafeNormal();
					if (!Y.IsNearlyZero()) X.SetRotation(FMatrix(FVector::CrossProduct(Y, Z), Y, Z, FVector::ZeroVector).ToQuat());
				}
				else
				{
					const FVector Z = Board == 3 || Board == 4 ? ToEye : -F;      // face the eye's spot (centre modes) or the view direction
					const FVector Y = (-Up - Z * FVector::DotProduct(-Up, Z)).GetSafeNormal();   // UE y = game -y = view down
					X.SetRotation(FMatrix(FVector::CrossProduct(Y, Z), Y, Z, FVector::ZeroVector).ToQuat());
				}
			}
			Moved.Add(X);
		}
		Mv->Draw->BatchUpdateInstancesTransforms(0, Moved, true, true);
	}
	FrameSplit::Lap(TEXT("moving parts"));
	TimeScale = FMath::Min(TimeScale, 10000.f);                                     // ceiling 10000 (OpenSky game-clock.md)
	Hour += Dt * FMath::Max(0.f, TimeScale) / 3600.0;                             // the game clock; past midnight: the next day (GameDate). TimeScale 0 stops it (OpenSky game-clock.md)
	if (Hour >= 24) { DaysGone += FMath::FloorToDouble(Hour / 24); Hour = FMath::Fmod(Hour, 24.0); }
	{ static FString H = KnobText(TEXT("DK_HOUR")); const FString Hn = KnobText(TEXT("DK_HOUR")); if (Hn != H) { H = Hn; if (!Hn.IsEmpty()) Hour = FCString::Atof(*Hn); } }   // live: a new DK_HOUR in knobs.txt sets the clock
	if (!SunLight.IsValid()) for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It) { SunLight = *It; break; }
	if (SunLight.IsValid() && bSunT)                                               // the sun follows the clock, measured in real Skyrim (2026-11-04, sun disc over Riverwood, 7 hours):
	{                                                                              // one flat arc east -> up -> west, tilted north (north part 0.115 at every hour), up at the climate's sunrise MIDPOINT,
		const float Rm = (SunT[0] + SunT[1]) / 2, Sm = (SunT[2] + SunT[3]) / 2;    // down at its sunset midpoint (7.75 / 18.25 in Tamriel): all 7 within 5 deg. Why (fSunXExtreme 400 / fSunZExtreme -150?): unknown
		auto Arc = [&](float H, FVector& To) { const float T = (H - Rm) / FMath::Max(0.1f, Sm - Rm); const float A = PI * T;   // To: toward the sun, UE axes (game y mirrored)
			To = FVector(FMath::Cos(A) * 0.993f, -0.115f, FMath::Sin(A) * 0.993f); return T > 0 && T < 1; };
		FVector To;
		const bool bDay = Arc(float(Hour), To);
		FVector ToN; const bool bNight = !bDay && Arc(FMath::Fmod(float(Hour) + 12.f, 24.f), ToN) && Knob(TEXT("DK_UE_SKY"), 0) == 0;   // ponytail: at night the light comes from the arc 12 h on, in the weather's
		SunLight->SetActorRotation((-(bDay ? To : bNight ? ToN : FVector(0, 0, 1))).Rotation());               // night "Sunlight" colour (at 23h east 56 up; Masser measured az 70 el 51); the game's night light rule: unchecked
		SunLight->GetLightComponent()->SetVisibility((bDay || bNight) && Knob(TEXT("DK_SUN_OFF"), 0) == 0);   // test knob DK_SUN_OFF=1: no sun / night light
		if (Knob(TEXT("DK_SUN_GMST"), 0) != 0)                                     // knob DK_SUN_GMST=1 (off by default: the arc above is measured): the light from the GMST path
		{                                                                          // (OpenSky celestial-sky.md "The sun path"): a triangle, s 1 east .. -1 west by day, back east by night;
			auto Gm = [&](const TCHAR* N, float Def) { const float* V = Gmsts.Find(N); return V ? *V : Def; };   // the source sits at a fixed height (about 37 deg with Skyrim.esm)
			const float X = Gm(TEXT("fSunXExtreme"), 400), Y = Gm(TEXT("fSunYExtreme"), 40), Zx = Gm(TEXT("fSunZExtreme"), -150), D = Gm(TEXT("fSunDirXExtreme"), 200), Hh = Gm(TEXT("fSunAlphaTransTime"), 0.5f) / 2;
			const float Rise0 = Rm - Hh, Set0 = Sm + Hh, Day = FMath::Max(0.1f, Set0 - Rise0), T = float(Hour);
			const bool bUp = T >= Rise0 && T < Set0;
			const float S = bUp ? 1 - 2 * (T - Rise0) / Day : 2 * FMath::Fmod(T - Set0 + 24.f, 24.f) / FMath::Max(0.1f, 24 - Day) - 1;
			const FVector ToG = FVector(S * D, -(FMath::IsNearlyZero(X) ? 0.f : Y * D / X), -Zx).GetSafeNormal();   // game +y north mirrored to UE
			SunLight->SetActorRotation((-ToG).Rotation());
			SunLight->GetLightComponent()->SetVisibility((bUp || Knob(TEXT("DK_UE_SKY"), 0) == 0) && Knob(TEXT("DK_SUN_OFF"), 0) == 0);
		}
	}
	if (Knob(TEXT("DK_UE_SKY"), 0) == 0) TickSky(Dt);
	TickPrecip(Dt);   // after TickSky (this frame's WeatherFade / SunColor)
	TickLights(Dt);
	FrameSplit::Lap(TEXT("sky and lights"));
	{
		double AiT = FPlatformTime::Seconds(), Worst = 0; const FPoser* Slow = nullptr; int32 Minds = 0;   // frame split: the slowest actor of a slow AI frame
		for (const TSharedPtr<FPoser>& P : Posers) if (P->Mind) { const double T0 = FPlatformTime::Seconds(); Think(*P, Dt); const double T = FPlatformTime::Seconds() - T0; ++Minds; if (T > Worst) { Worst = T; Slow = P.Get(); } }
		if (FPlatformTime::Seconds() - AiT > 0.02 && Slow && Slow->Mind)
			UE_LOG(LogDovahWorld, Display, TEXT("slow AI %.0f ms (%d actors): slowest %s %.0f ms, package %s, doing %s"), (FPlatformTime::Seconds() - AiT) * 1000, Minds, *Slow->Mind->Name, Worst * 1000,
				*Game.Packages.FindRef(Slow->Mind->Pack).Edid, *Slow->Mind->Proc);
	}
	FrameSplit::Lap(TEXT("AI"));
	if (!bHoldLoad)
	{
		if (QuestToStart.IsEmpty() && !Quests) QuestToStart = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_QUEST"));   // knob DK_QUEST=<QUST edid>: start that quest at Play (tests; with DK_MENU=0)
		static double ReadyAt = -1; if (bWalking && ReadyAt < 0) ReadyAt = GetWorld()->GetTimeSeconds();   // the ground under the player is solid
		const float StartWait = Knob(TEXT("DK_MENU"), 1) != 0 ? Knob(TEXT("DK_NEWGAME_WAIT"), 0) : Knob(TEXT("DK_START_WAIT"), 10);   // New Game from the menu (2026-11-09): at once, under its held cover (DovahHud TickCover), so the quest moves the player to Helgen while it loads
		if (!QuestToStart.IsEmpty() && ReadyAt >= 0 && GetWorld()->GetTimeSeconds() - ReadyAt >= StartWait)   // knob DK_START_WAIT=<s> (author's choice: 10): the quest starts that long after, so the start-up loading is done before the carts go
		{ const FString Q = QuestToStart; QuestToStart.Reset(); StartQuest(Q); }
		TickQuests(Dt);
	}
	FrameSplit::Lap(TEXT("quests"));
	if (static bool bAudited = false; !bAudited && Knob(TEXT("DK_AI_CHECK"), 0) != 0 && GetWorld()->GetTimeSeconds() > 20) { bAudited = true; AuditAI(); }   // after the nearby cells are built (~13 s)
	static float SpacingAt = 30;                                                    // check every 30 s: drawn actors outside, each one's nearest other actor and the player (game units; the game measured with devbench)
	if (ACharacter* Me = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0)); Me && (SpacingAt -= Dt) <= 0)
	{
		SpacingAt = 30;
		const FVector L = Me->GetActorLocation() / GameXform::CM; const FVector2f Pl(L.X, -L.Y);
		TArray<FString> Out;
		for (const TSharedPtr<FPoser>& A : Posers)
		{
			if (!A->Mind || A->Mind->Cell || A->bDead || FVector2f::Distance(FVector2f(A->Mind->Pos), Pl) > 5000) continue;
			float Near = FLT_MAX; FString Who;
			for (const TSharedPtr<FPoser>& B : Posers) if (B != A && B->Mind && !B->Mind->Cell && !B->bDead) if (const float D = FVector2f::Distance(FVector2f(A->Mind->Pos), FVector2f(B->Mind->Pos)); D < Near) { Near = D; Who = B->Mind->Name; }
			Out.Add(FString::Printf(TEXT("%s %.0f (%s) player %.0f"), *A->Mind->Name, Near, *Who, FVector2f::Distance(FVector2f(A->Mind->Pos), Pl)));
		}
		UE_LOG(LogDovahWorld, Display, TEXT("AI spacing %02d:%02d: %s"), int32(Hour), int32(FMath::Fmod(Hour, 1.0) * 60), *FString::Join(Out, TEXT("; ")));
	}
	for (const TSharedPtr<FPoser>& P : Posers)                                     // check: a ragdoll's pelvis vs the ground below it, at 1 and 2 s
		if (P->Rag && P->DeadFor < 2.5f)
		{
			const float Was = P->DeadFor; P->DeadFor += Dt;
			if (FMath::FloorToInt(Was) != FMath::FloorToInt(P->DeadFor))
			{
				const FVector Com = P->Rag->GetBoneLocation(TEXT("NPC COM [COM ]")); FHitResult G; FCollisionQueryParams Q; Q.AddIgnoredComponent(P->Rag);
				const bool bG = GetWorld()->LineTraceSingleByChannel(G, Com + FVector(0, 0, 200), Com - FVector(0, 0, 2000), ECC_WorldStatic, Q);
				UE_LOG(LogDovahWorld, Display, TEXT("ragdoll after %d s: pelvis fell %.1f game units, now %.1f above the ground%s"), FMath::FloorToInt(P->DeadFor), (P->DeadZ - Com.Z) / GameXform::CM, bG ? (Com.Z - G.ImpactPoint.Z) / GameXform::CM : -1.f, bG ? TEXT("") : TEXT(" (no ground found)"));
			}
		}
	static float NextSum = 60;                                                     // check: who runs what, every real minute
	if (Now_ > NextSum)
	{
		NextSum = Now_ + 60;
		TArray<FString> Bits;
		for (const TSharedPtr<FPoser>& P : Posers) if (P->Mind && P->Mind->HomeCell)
		{
			const FMind& M = *P->Mind; const FPackage* K = Game.Packages.Find(M.Pack);
			Bits.Add(FString::Printf(TEXT("%s: %s / %s, %s, walked %.0f (body %.0f)"), *M.Name, K ? *K->Edid : TEXT("-"), *M.Proc, M.Cell ? *(TEXT("inside ") + Game.Records.FindRef(M.Cell).Edid) : TEXT("outside"), M.Walked, P->Moved / GameXform::CM));
		}
		UE_LOG(LogDovahWorld, Display, TEXT("AI summary %02d:%02d (%.0f s): %s"), int32(Hour), int32(FMath::Fmod(Hour, 1.0) * 60), Now_, *FString::Join(Bits, TEXT(" | ")));
	}
	FrameSplit::Lap(TEXT("checks"));
	for (const TSharedPtr<FPoser>& P : Posers)                                     // poses: the behavior graph's clips (or the DK_CLIP test clip), blended by weight
	{
		if (!P->Lead || !P->Sk || P->bDead) continue;
		TArray<FHkBehavior::FClip> Play;
		if (Clip && P->Sk->Kind == ClipKind) Play.Add({FString(), FMath::Fmod(Now_ + P->Phase, Clip->Duration), 1.f});
		else if (P->Beh) P->Beh->Tick(P->Run, Dt, [this](const FString& C) { const FHavok::FAnim* A = ClipFor(C); return A ? A->Duration : 0.f; }, Play);
		else continue;
		if (P->Beh && Quests && P->Ref && Quests->AnimRegs.Num()) { TArray<FString> Ev; P->Beh->TickEvents(P->Run, Ev); Quests->AnimEvents(P->Ref, Ev); }   // OnAnimationEvent: this tick's clip notes + graph events, each once (all actors, not only near ones)
		if (P->Mo && !P->bPlayer && !MountOf.Contains(P->Ref) && !Rides.Contains(P->Ref) && !PendingRides.Contains(P->Ref) && !(PlayerMount && P->Ref == PlayerMount) && P->Fly.Phase == 0 && P->DownFor < 0)                                                // root motion: each playing clip's move since last tick (animation data), by weight; vehicles move seated roots
		{                                                                          // unchecked: scaled with the actor; turn order; the bone-0 mask weight for layered clips
			FVector3f D(0); float Yaw = 0;
			for (const FHkBehavior::FClip& Pc : Play)
			{
				const int32* Ix = P->Beh->ClipIndex.Find(Pc.Path);
				const FHkAnimData::FMotion* M = P->Mo->MotionFor(P->Beh->NodeName(Pc.Node), Ix ? *Ix : -1);
				const FHavok::FAnim* A = ClipFor(Pc.Path);
				if (!M || (A && A->bAdditive)) continue;
				if (Pc.RootW >= 0 && Knob(TEXT("DK_ROOT_W"), 0) != 0)   // knob DK_ROOT_W=1: root travel by the blender's worldFromModelWeight (HavokFile RootW, 0 = phase-forced follower this tick); off by default: cart travel is still being tuned (the cart horse walks by root motion)
				{
					const float Wr = Pc.RootW * (Pc.Mask.Num() ? Pc.Mask[0] : 1.f);
					const FHkBehavior::FClip* Was = P->Playing.FindByPredicate([&Pc](const FHkBehavior::FClip& X) { return X.Node == Pc.Node; });
					const float T0 = Was ? Was->Time : FMath::Max(0.f, Pc.Time - Dt), T1 = Pc.Time;
					if (T1 >= T0) { D += Wr * (M->MoveAt(T1) - M->MoveAt(T0)); Yaw += Wr * (M->YawAt(T1) - M->YawAt(T0)); }
					else { D += Wr * (M->MoveAt(M->Dur) - M->MoveAt(T0) + M->MoveAt(T1)); Yaw += Wr * (M->YawAt(M->Dur) - M->YawAt(T0) + M->YawAt(T1)); }
					continue;
				}
				const float W = Pc.Weight * (Pc.Mask.Num() ? Pc.Mask[0] : 1.f);
				const FHkBehavior::FClip* Was = P->Playing.FindByPredicate([&Pc](const FHkBehavior::FClip& X) { return X.Node == Pc.Node; });
				const float T0 = Was ? Was->Time : FMath::Max(0.f, Pc.Time - Dt), T1 = Pc.Time;
				if (T1 >= T0) { D += W * (M->MoveAt(T1) - M->MoveAt(T0)); Yaw += W * (M->YawAt(T1) - M->YawAt(T0)); }
				else { D += W * (M->MoveAt(M->Dur) - M->MoveAt(T0) + M->MoveAt(T1)); Yaw += W * (M->YawAt(M->Dur) - M->YawAt(T0) + M->YawAt(T1)); }   // looped
			}
			if (P->Beh && P->Run.Turn != 0) Yaw += FMath::DegreesToRadians(P->Run.Turn) * Dt;   // hkbRotateCharacterModifier (sign as the clips' yaw: unchecked)
			if (P->Mind && P->Mind->bMoving && P->Beh && P->Beh->GetVar(P->Run, TEXT("bAnimationDriven"), 1) == 0)   // the graph says not animation-driven: walks at its movement-type speed, the clip only shows
			{ D = FVector3f(0, P->Mind->Speed * Dt, 0); Yaw = 0; }   // (game +y = forward; the horse's WalkForwardSlow plays at 0.04: its root motion barely moves)
			if (!D.IsNearlyZero() || FMath::Abs(Yaw) > 1e-5f)
			{
				FTransform X = P->Lead->GetComponentTransform();
				if (P->Mind && P->Mind->bMoving && P->Mind->Route.IsValidIndex(P->Mind->Next) && D.SizeSquared() > 1e-8f)   // AI route: turn so the clip's own step points at the next route point
				{
					// Steers at the route point a look-ahead distance on (2 x its turning radius, knob DK_LOOK), not at the next corner: real
					// Skyrim's cart horse rounds bends (at most 43 deg/s measured, devbench 2026-11-06); corner to corner it snapped 90 deg/s
					// and threw its cart. ponytail: the exe's own path smoothing is not read; DK_LOOK fitted against that 43 deg/s.
					const FVector3f Sh = ShiftOf(P->Mind->Cell);   // inside: the interior is drawn moved
					const FVector3f Me3(X.GetLocation().X / GameXform::CM, -X.GetLocation().Y / GameXform::CM, X.GetLocation().Z / GameXform::CM);
					float Left = Knob(TEXT("DK_LOOK"), 2) * (P->Mind->MoveTurn > 0 ? P->Mind->Speed / FMath::DegreesToRadians(P->Mind->MoveTurn) : 0.f);
					FVector3f From3 = Me3, G = P->Mind->Route[P->Mind->Next] + Sh;
					for (int32 i = P->Mind->Next; i < P->Mind->Route.Num() && Left > 0; ++i)
					{
						const FVector3f To3 = P->Mind->Route[i] + Sh; const float Seg = FVector2f::Distance(FVector2f(From3), FVector2f(To3));
						if (Seg >= Left) { G = From3 + (To3 - From3) * (Left / Seg); Left = 0; break; }
						Left -= Seg; G = From3 = To3;
					}
					if (Left > 0 && !P->Mind->After.IsZero())                        // past the route's end: on towards the patrol's next marker
					{
						const FVector3f To3 = P->Mind->After + Sh; const float Seg = FVector2f::Distance(FVector2f(From3), FVector2f(To3));
						G = Seg > Left ? From3 + (To3 - From3) * (Left / Seg) : To3;
					}
					const FVector Want = FVector(G.X, -G.Y, G.Z) * GameXform::CM - X.GetLocation(), Now = X.TransformVector(FVector(D.X, -D.Y, D.Z));
					const float Turn = FMath::Atan2(Now.X * Want.Y - Now.Y * Want.X, Now.X * Want.X + Now.Y * Want.Y);
					const float Most = FMath::DegreesToRadians(P->Mind->MoveTurn) * Dt;
					X.SetRotation(FQuat(FVector::UpVector, FMath::Clamp(Turn, -Most, Most)) * X.GetRotation());
					Yaw = 0;
				}
				FVector Step = X.TransformVector(FVector(D.X, -D.Y, D.Z) * GameXform::CM);   // game x, -y, z (as UeLocal)
				FVector L = X.GetLocation() + Step;
				FHitResult Hit; FCollisionQueryParams Floor(TEXT("ActorFloor"), false);
				if (const uint32* Cart = Tether.FindKey(P->Ref)) if (const auto* Bodies = CartBodies.Find(*Cart)) Floor.AddIgnoredComponents(*Bodies);
				const FMind* Mind = P->Mind.Get();
				if (Mind && Mind->Proc == TEXT("Patrol") && PackInput(*Mind, TEXT("Static Pathing?"), 0) != 0 && Mind->Route.IsValidIndex(Mind->Next) && Mind->Next > 0)
				{
					const FVector3f A = Mind->Route[Mind->Next - 1], B = Mind->Route[Mind->Next];
					const FVector2f At = FVector2f(float(L.X / GameXform::CM), float(-L.Y / GameXform::CM)) - FVector2f(ShiftOf(Mind->Cell));
					const FVector2f Leg(B.X - A.X, B.Y - A.Y);
					const float T = FMath::Clamp(FVector2f::DotProduct(At - FVector2f(A), Leg) / FMath::Max(Leg.SizeSquared(), 1e-6f), 0.f, 1.f);
					const float Height = (FMath::Lerp(A.Z, B.Z, T) + ShiftOf(Mind->Cell).Z) * GameXform::CM, StepHeight = Knob(TEXT("DK_STEP"), 45);
					const FVector Probe(L.X, L.Y, Height);
					L.Z = GetWorld()->LineTraceSingleByChannel(Hit, Probe + FVector(0, 0, StepHeight), Probe - FVector(0, 0, StepHeight), ECC_WorldStatic, Floor) && Hit.ImpactNormal.Z > 0.5f ? Hit.ImpactPoint.Z : Height;
					// Static patrols follow their authored leg even off navmesh; a roof or rock above that leg cannot ratchet the actor into the air.
				}
				else if (GetWorld()->LineTraceSingleByChannel(Hit, L + FVector(0, 0, 150), L - FVector(0, 0, 300), ECC_WorldStatic, Floor)) L.Z = Hit.ImpactPoint.Z;
				if (P->Mind && P->Mind->bMoving)                                   // blocked like the game's actors: no step into a physics body in front (another cart; its own cart left out): it waits
				{                                                                  // (MQ101: cart horse 2 drove its cart into cart 1 on a bend: both flipped). ponytail: no going round it
					FCollisionQueryParams Qp; if (const TArray<UPrimitiveComponent*>* Own = CartBodies.Find(Tether.FindKey(P->Ref) ? *Tether.FindKey(P->Ref) : 0)) for (UPrimitiveComponent* B : *Own) Qp.AddIgnoredComponent(B);
					const FVector Front = L + Step.GetSafeNormal2D() * P->Lead->Bounds.BoxExtent.GetMax() + FVector(0, 0, 80);
					TArray<FOverlapResult> Ov;
					if (GetWorld()->OverlapMultiByObjectType(Ov, Front, FQuat::Identity, FCollisionObjectQueryParams(ECC_PhysicsBody), FCollisionShape::MakeSphere(60), Qp) && Ov.Num())   // physics objects only (carts, clutter): not capsules or buildings
					{
						L = X.GetLocation(); Step = FVector::ZeroVector;
						static TMap<uint32, double> Said; if (FPlatformTime::Seconds() > Said.FindRef(P->Ref)) { Said.Add(P->Ref, FPlatformTime::Seconds() + 5);   // check: what it waits for
							const UPrimitiveComponent* W = Ov[0].GetComponent(); const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(W);
							UE_LOG(LogDovahWorld, Display, TEXT("AI %s waits: %s (%s) in its way"), P->Mind ? *P->Mind->Name : TEXT("-"), W ? *W->GetName() : TEXT("?"), Sm && Sm->GetStaticMesh() ? *Sm->GetStaticMesh()->GetName() : TEXT("-")); }
					}
				}
				P->Moved += Step.Size2D();
				X.SetLocation(L);
				X.SetRotation(FQuat(FVector::UpVector, -Yaw) * X.GetRotation());
				if (const uint32* Cart = Tether.FindKey(P->Ref); Cart && Knob(TEXT("DK_HORSE_TILT"), 1))   // a cart horse leans with the ground (real Skyrim, devbench 2026-11-08: cart horses pitch up to 27 deg on the intro road; ours stayed level). ponytail: cart horses only, other actors' tilt not measured
				{
					const FVector Fw = (-X.GetRotation().GetRightVector()).GetSafeNormal2D(); const float Half = 80.f * GameXform::CM;   // model forward = UE local -y; ponytail: half body length 80 units is ours (hooves not traced)
					FCollisionQueryParams Qp; if (const TArray<UPrimitiveComponent*>* Own = CartBodies.Find(*Cart)) for (UPrimitiveComponent* B : *Own) Qp.AddIgnoredComponent(B);
					FHitResult Hf, Hb; const FVector Pf = L + Fw * Half, Pb = L - Fw * Half;
					if (!Fw.IsNearlyZero() && GetWorld()->LineTraceSingleByChannel(Hf, Pf + FVector(0, 0, 150), Pf - FVector(0, 0, 300), ECC_WorldStatic, Qp) && GetWorld()->LineTraceSingleByChannel(Hb, Pb + FVector(0, 0, 150), Pb - FVector(0, 0, 300), ECC_WorldStatic, Qp))
					{
						const float Pitch = FMath::Atan2(Hf.ImpactPoint.Z - Hb.ImpactPoint.Z, 2 * Half);   // front higher = nose up
						X.SetRotation(FQuat(FVector::CrossProduct(Fw, FVector::UpVector).GetSafeNormal(), Pitch) * FRotationMatrix::MakeFromYZ(-Fw, FVector::UpVector).ToQuat());
					}
				}
				for (USkinnedMeshComponent* K : P->Parts) K->SetWorldTransform(X);
			}
		}
		static const bool bCues = Knob(TEXT("DK_NPC_SOUND_CUES"), 1) != 0;   // knob DK_NPC_SOUND_CUES=0: NPCs play only Foot* / Jump* notes (the old way)
		auto SetHasTag = [this](uint32 Fsts, const FString& Tag)              // a footstep set (FSTS) holds a step (FSTP) with this tag, any gait list
		{
			static TMap<uint32, TSet<FString>> Tags;
			if (!Tags.Contains(Fsts)) { TSet<FString>& T = Tags.Add(Fsts); FActorRec Set; if (const FRecordInfo* R = Game.Records.Find(Fsts)) GameFiles::ActorRec(*R, Set); for (uint32 F : Set.List) { FActorRec St; if (const FRecordInfo* R = Game.Records.Find(F)) GameFiles::ActorRec(*R, St); if (!St.Tag.IsEmpty()) T.Add(St.Tag); } }
			return Tags[Fsts].Contains(Tag);
		};
		if ((P->Footsteps || bCues) && !P->bPlayer && P->Lead->IsVisible() && FVector::DistSquared(P->Lead->GetComponentLocation(), Here) < FMath::Square(2000 * GameXform::CM))   // NPC footsteps: its clips' notes (as the player's), within 2,000 units of the player (ponytail: the exe's own range is not read)
		{
			TSet<FString> Done;
			for (const FHkBehavior::FClip& Pc : Play)
			{
				const FHkBehavior::FClip* Was = P->Playing.FindByPredicate([&Pc](const FHkBehavior::FClip& X) { return X.Node == Pc.Node; });
				const FHavok::FAnim* A = Pc.Weight > 0.5f && Was ? ClipFor(Pc.Path) : nullptr;
				if (A) for (const TPair<float, FString>& Nt : A->Notes)
					if (P->Footsteps && (Nt.Value.StartsWith(TEXT("Foot")) || Nt.Value.StartsWith(TEXT("Jump"))) && !Done.Contains(Nt.Value) && (Pc.Time >= Was->Time ? Nt.Key > Was->Time && Nt.Key <= Pc.Time : Nt.Key > Was->Time || Nt.Key <= Pc.Time))
					{ Done.Add(Nt.Value); FString Said; Footstep(P->Footsteps, P->Mind && P->Mind->Speed >= 200 ? 2 : 3, Nt.Value, P->Lead->GetComponentLocation(), &Said); static int32 Logged = 0; if (Logged++ < 6) UE_LOG(LogDovahWorld, Display, TEXT("NPC footstep %s (%s): %s"), *Nt.Value, P->Mind ? *P->Mind->Name : TEXT("-"), *Said); }   // run group when its package speed is a run (ponytail: 200 units/s)
					else if (bCues && !Done.Contains(Nt.Value) && (Pc.Time >= Was->Time ? Nt.Key > Was->Time && Nt.Key <= Pc.Time : Nt.Key > Was->Time || Nt.Key <= Pc.Time))
					{
						// the clip's other notes. SoundPlay.<edid> = that sound at the actor; a cue with no prefix (NPCWolfAttackA)
						// = a tag in the actor's own footstep set, any gait list (OpenSky actor-sounds.md / animation-events.md)
						Done.Add(Nt.Value);
						if (Nt.Value.StartsWith(TEXT("SoundPlay."))) { if (const uint32* Sd = SoundByName.Find(Nt.Value.Mid(10).ToLower())) { bool bLoop = false; if (UAudioComponent* Ac = MakeSound(*Sd, P->Lead->GetComponentLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(P->Lead->GetComponentLocation()); Ac->RegisterComponent(); Ac->Play(); } } }
						else if (P->Footsteps && SetHasTag(P->Footsteps, Nt.Value)) for (int32 g = 0; g < 5; ++g) if (Footstep(P->Footsteps, g, Nt.Value, P->Lead->GetComponentLocation())) break;
					}
			}
			if (bCues && P->Beh) for (int32 e : P->Run.Fired)                   // graph events SoundPlay.<edid> (the player had them; now NPCs and creatures too)
				if (P->Beh->EventNames.IsValidIndex(e) && P->Beh->EventNames[e].StartsWith(TEXT("SoundPlay.")) && !Done.Contains(P->Beh->EventNames[e]))
					if (const uint32* Sd = SoundByName.Find(P->Beh->EventNames[e].Mid(10).ToLower()))
					{
						Done.Add(P->Beh->EventNames[e]); bool bLoop = false;
						if (UAudioComponent* Ac = MakeSound(*Sd, P->Lead->GetComponentLocation(), bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(P->Lead->GetComponentLocation()); Ac->RegisterComponent(); Ac->Play(); }
					}
		}
		if (P->Body)                                                               // only while drawn (a hidden body waits at its interior's door: it blocked the doorway once)
		{
			const bool bOn = P->Lead->IsVisible();
			if (bOn != (P->Body->GetCollisionEnabled() != ECollisionEnabled::NoCollision)) P->Body->SetCollisionEnabled(bOn ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision);
			static const bool bBbxLift = Knob(TEXT("DK_NPC_BBX"), 1) != 0;          // capsule from the skeleton's BBX (DovahActors MakeBody): lift by its own half height; DK_NPC_BBX=0 = the old 88 cm line below
			if (bOn && bBbxLift) P->Body->SetWorldLocation(P->Lead->GetComponentLocation() + FVector(0, 0, P->Body->GetScaledCapsuleHalfHeight())); else
			if (bOn) P->Body->SetWorldLocation(P->Lead->GetComponentLocation() + FVector(0, 0, 88.f));
		}
		if (!P->WeaponModel.IsEmpty() && !P->Weapon)                              // a fighting NPC's weapon, once its model is made
			if (UStaticMesh* Wm = Meshes.Contains(P->WeaponModel + TEXT("|blade")) ? Meshes.FindRef(P->WeaponModel + TEXT("|blade")) : Meshes.FindRef(P->WeaponModel))
			{
				P->Weapon = NewObject<UStaticMeshComponent>(this); KeepAlive.Add(P->Weapon);
				P->Weapon->SetStaticMesh(Wm); P->Weapon->SetCollisionEnabled(ECollisionEnabled::NoCollision); P->Weapon->RegisterComponent();
				P->Weapon->AttachToComponent(P->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, FName(*PrnOf.FindRef(P->WeaponModel)));
			}
		if (P->Weapon)
			for (const FHkBehavior::FClip& Pc : Play)
			{
				const FHkBehavior::FClip* Was = P->Playing.FindByPredicate([&Pc](const FHkBehavior::FClip& X) { return X.Node == Pc.Node; });
				const FHavok::FAnim* A = Was ? ClipFor(Pc.Path) : nullptr;
				if (A) for (const TPair<float, FString>& Nt : A->Notes)
					if ((Nt.Value.Equals(TEXT("weaponDraw"), ESearchCase::IgnoreCase) || Nt.Value.Equals(TEXT("weaponSheathe"), ESearchCase::IgnoreCase)) && (Pc.Time >= Was->Time ? Nt.Key > Was->Time && Nt.Key <= Pc.Time : Nt.Key > Was->Time || Nt.Key <= Pc.Time))
						P->Weapon->AttachToComponent(P->Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, Nt.Value.Equals(TEXT("weaponDraw"), ESearchCase::IgnoreCase) ? FName(TEXT("WEAPON")) : FName(*PrnOf.FindRef(P->WeaponModel)));
			}
		P->Playing = Play;
		const int32 NB = P->Sk->Names.Num();
		TArray<FVector3f> T; T.SetNumZeroed(NB); TArray<FVector4f> Q; Q.SetNumZeroed(NB); TArray<float> S, W; S.SetNumZeroed(NB); W.SetNumZeroed(NB);
		for (const FHkBehavior::FClip& Pc : Play)                                // bone i = Havok skeleton bone i (MakeSkin keeps the skeleton's order); track -> bone from the clip's binding
		{
			if (Pc.Path == TEXT("@rest"))                                          // hkbReferencePoseGenerator: the skeleton's rest pose at this weight
			{
				for (int32 b = 0; b < NB; ++b)
				{
					const float Wb = Pc.Weight * (b < Pc.Mask.Num() ? Pc.Mask[b] : 1.f); if (Wb <= 1e-4f) continue;
					const FHkBone& K0 = P->Sk->Rest[b]; FVector4f Qv(K0.Q.X, K0.Q.Y, K0.Q.Z, K0.Q.W); if (Dot4(Q[b], Qv) < 0) Qv = -Qv;
					Q[b] += Qv * Wb; T[b] += K0.T * Wb; S[b] += K0.S * Wb; W[b] += Wb;
				}
				continue;
			}
			const FHavok::FAnim* A = Pc.Path.IsEmpty() ? Clip.Get() : ClipFor(Pc.Path);
			if (!A || A->Frames.IsEmpty() || A->Duration <= 0 || A->bAdditive) continue;   // additive clips go on top afterwards
			const float X = FMath::Clamp(Pc.Time / A->Duration, 0.f, 1.f) * (A->Frames.Num() - 1);
			const int32 F0 = FMath::Min(int32(X), FMath::Max(0, A->Frames.Num() - 2)), F1 = FMath::Min(F0 + 1, A->Frames.Num() - 1); const float Al = X - F0;
			for (int32 t = 0; t < A->Tracks; ++t)
			{
				const int32 b = A->Bones.IsValidIndex(t) ? A->Bones[t] : t;
				const float Wb = b >= 0 && b < NB ? Pc.Weight * (b < Pc.Mask.Num() ? Pc.Mask[b] : 1.f) : 0.f;   // this clip's weight on this bone
				if (Wb <= 1e-4f) continue;
				const FHkBone& K0 = A->Frames[F0][t]; const FHkBone& K1 = A->Frames[F1][t];
				const FQuat4f Kq = FQuat4f::Slerp(K0.Q, K1.Q, Al);
				FVector4f Qv(Kq.X, Kq.Y, Kq.Z, Kq.W);
				if (Dot4(Q[b], Qv) < 0) Qv = -Qv;
				Q[b] += Qv * Wb; T[b] += FMath::Lerp(K0.T, K1.T, Al) * Wb; S[b] += FMath::Lerp(K0.S, K1.S, Al) * Wb; W[b] += Wb;
			}
		}
		TArray<FTransform>& Bs = P->Lead->BoneSpaceTransforms;
		TArray<FHkBone> Base; Base.SetNum(NB);
		for (int32 b = 0; b < NB; ++b)
		{
			const FHkBone& R = P->Sk->Rest[b];
			const float Rw = W[b] > 1e-4f ? 0.f : 1.f;                              // a bone no clip moves: rest pose; else the clips' mix (made to add to 1; additive layers don't count)
			FVector4f Rq(R.Q.X, R.Q.Y, R.Q.Z, R.Q.W); if (Dot4(Q[b], Rq) < 0) Rq = -Rq;
			const float Tot = W[b] + Rw;
			FHkBone K; K.T = (T[b] + R.T * Rw) / Tot; K.S = (S[b] + R.S * Rw) / Tot;
			const FVector4f Qs = Q[b] + Rq * Rw;
			K.Q = FQuat4f(Qs.X, Qs.Y, Qs.Z, Qs.W).GetNormalized();
			Base[b] = K;
		}
		for (const FHkBehavior::FClip& Pc : Play)                                // additive clips (binding blendHint ADDITIVE): their change added on top, by weight (unchecked: turn applied after the base turn)
		{
			const FHavok::FAnim* A = Pc.Path.IsEmpty() ? nullptr : ClipFor(Pc.Path);
			if (!A || !A->bAdditive || A->Frames.IsEmpty() || A->Duration <= 0) continue;
			const float X = FMath::Clamp(Pc.Time / A->Duration, 0.f, 1.f) * (A->Frames.Num() - 1);
			const int32 F0 = FMath::Min(int32(X), FMath::Max(0, A->Frames.Num() - 2)), F1 = FMath::Min(F0 + 1, A->Frames.Num() - 1); const float Al = X - F0;
			for (int32 t = 0; t < A->Tracks; ++t)
			{
				const int32 b = A->Bones.IsValidIndex(t) ? A->Bones[t] : t;
				const float Wb = b >= 0 && b < NB ? Pc.Weight * (b < Pc.Mask.Num() ? Pc.Mask[b] : 1.f) : 0.f;
				if (Wb <= 1e-4f) continue;
				const FHkBone& K0 = A->Frames[F0][t]; const FHkBone& K1 = A->Frames[F1][t];
				const FQuat4f Dq = FQuat4f::Slerp(FQuat4f::Identity, FQuat4f::Slerp(K0.Q, K1.Q, Al), Wb);
				Base[b].Q = (Base[b].Q * Dq).GetNormalized(); Base[b].T += FMath::Lerp(K0.T, K1.T, Al) * Wb;
			}
		}
		if (P->Beh) PoseMods(*P, Base);                                            // twist, foot IK (FRun::Poses)
		if (P->Beh) for (const TPair<FString, int32>& Wt : P->Run.Waits) { static TSet<FString> Told; if (!Told.Contains(Wt.Key)) { Told.Add(Wt.Key); UE_LOG(LogDovahWorld, Display, TEXT("behavior modifier %s active on %s: read, waits for its input (ragdoll while alive / engine target): unchecked"), *Wt.Key, P->Mind ? *P->Mind->Name : TEXT("an actor")); } }
		for (int32 b = 0; b < NB && b < Bs.Num(); ++b) Bs[b] = UeLocal(Base[b]);
		P->Lead->MarkRefreshTransformDirty();
		for (UPoseableMeshComponent* L : P->Loose) if (L) { for (int32 b = 0; b < NB && b < Bs.Num() && b < L->BoneSpaceTransforms.Num(); ++b) L->BoneSpaceTransforms[b] = Bs[b]; L->MarkRefreshTransformDirty(); }   // same bone order up to the skeleton's end; the extra bones keep what their owner set
		P->Lead->InvalidateCachedBounds();                                         // the other parts' culling box = the lead's posed one (last frame's pose); UE caches it per part
		for (USkinnedMeshComponent* K : P->Parts) if (K && K != P->Lead) { K->UpdateBounds(); K->MarkRenderTransformDirty(); }
	}
	FrameSplit::Lap(TEXT("poses"));
	static bool bWalkSent = false;                                                 // test knob: DK_VARS="Name=1,..." then DK_EVENTS="a,b" to every graph, once at 30 s
	if (!bWalkSent && Now_ > 30)                                                   // (unchecked timing: the game's exe decides when it sends these)
	{
		bWalkSent = true;
		TArray<FString> Vars, Events;
		FPlatformMisc::GetEnvironmentVariable(TEXT("DK_VARS")).ParseIntoArray(Vars, TEXT(","));
		FPlatformMisc::GetEnvironmentVariable(TEXT("DK_EVENTS")).ParseIntoArray(Events, TEXT(","));
		if (Vars.Num() || Events.Num())
		{
			int32 Actors = 0, VarHits = 0; TMap<FString, int32> Took;
			for (const TSharedPtr<FPoser>& P : Posers)
			{
				if (!P->Beh) continue;
				++Actors;
				for (const FString& V : Vars)
				{
					FString K, X; V.Split(TEXT("="), &K, &X);
					VarHits += P->Beh->VarNames.Contains(K);
					P->Beh->SetVar(P->Run, K, FCString::Atof(*X));
				}
				for (const FString& E : Events)
				{
					static TSet<const FHkBehavior*> Traced;                    // once per graph: why an event did or did not move it
					if (!Traced.Contains(P->Beh.Get())) { Traced.Add(P->Beh.Get()); UE_LOG(LogDovahWorld, Display, TEXT("walk knob trace %s"), *P->Beh->Trace(P->Run, E).Left(6000)); }
					Took.FindOrAdd(E) += P->Beh->Event(P->Run, E);
				}
			}
			TArray<FString> Bits; for (const TPair<FString, int32>& It : Took) Bits.Add(FString::Printf(TEXT("%s %d"), *It.Key, It.Value));
			UE_LOG(LogDovahWorld, Display, TEXT("walk knob (%.0f s): %d actors, variables found %d of %d, transitions taken per event: %s"), Now_, Actors, VarHits, Actors * Vars.Num(), *FString::Join(Bits, TEXT(", ")));
		}
	}
	if (!bClipChecked && Now_ > 45)                                                // check: bones move (two samples 0.5 s apart), once
	{
		static float FirstAt = -1;
		const bool bSecond = FirstAt >= 0;
		if (!bSecond || Now_ > FirstAt + 0.5f)
		{
			if (!bSecond) FirstAt = Now_;
			int32 Playing = 0, Stirred = 0; float Most = 0; FString MostBone;
			for (const TSharedPtr<FPoser>& P : Posers)
			{
				if (!P->Lead) continue;
				const TArray<FTransform>& Cs = P->Lead->GetComponentSpaceTransforms();
				if (!bSecond) { for (const FTransform& T : Cs) P->Prev.Add(T.GetLocation()); P->PrevPlay = P->Playing; P->PrevMoved = P->Moved; continue; }
				if (Clip && P->Sk && P->Sk->Kind == ClipKind) ++Playing;
				float Far = 0;
				for (int32 b = 0; b < Cs.Num() && b < P->Prev.Num(); ++b)
				{
					const float D = FVector::Dist(Cs[b].GetLocation(), P->Prev[b]);
					Far = FMath::Max(Far, D);
					if (D > Most) { Most = D; MostBone = P->Lead->GetBoneName(b).ToString(); }
				}
				Stirred += Far > 1.f;
			}
			if (bSecond)
			{
				bClipChecked = true;
				int32 Parts = 0; TArray<float> Tall, Heads;                    // check: skinned part heights and head height above the feet (game units)
				for (const FCell& C : Cells) for (USceneComponent* S : C.Parts) if (S && S->IsA<USkinnedMeshComponent>()) { ++Parts; Tall.Add(S->Bounds.BoxExtent.Z * 2 / GameXform::CM); }
				for (const TSharedPtr<FPoser>& P : Posers)
					if (P->Lead && P->Lead->GetBoneIndex(TEXT("NPC Head [Head]")) != INDEX_NONE)
						Heads.Add((P->Lead->GetBoneLocation(TEXT("NPC Head [Head]")).Z - P->Lead->GetComponentLocation().Z) / GameXform::CM);
				Tall.Sort(); Heads.Sort();
				TMap<FString, int32> Top; int32 WithBeh = 0, NoClip = 0, Masked = 0; TSet<FString> Additive;          // check: what the behavior graphs chose
				for (const TSharedPtr<FPoser>& P : Posers)
				{
					if (!P->Beh) continue;
					++WithBeh;
					if (P->Playing.IsEmpty()) { ++NoClip; continue; }
					for (const FHkBehavior::FClip& Pc : P->Playing) { Masked += Pc.Mask.Num() > 0; if (const FHavok::FAnim* A = ClipFor(Pc.Path); A && A->bAdditive) Additive.Add(FPaths::GetBaseFilename(Pc.Path)); }
					TArray<FHkBehavior::FClip> Pl = P->Playing; Pl.Sort([](const FHkBehavior::FClip& A, const FHkBehavior::FClip& B2) { return A.Weight > B2.Weight; });
					TArray<FString> Bits; for (int32 k = 0; k < Pl.Num() && k < 3; ++k) Bits.Add(FString::Printf(TEXT("%s %.2f"), *FPaths::GetBaseFilename(Pl[k].Path), Pl[k].Weight));
					Top.FindOrAdd(FPaths::GetBaseFilename(FPaths::GetPath(FPaths::GetPath(Pl[0].Path))) + TEXT(": ") + FString::Join(Bits, TEXT(", ")))++;
				}
				UE_LOG(LogDovahWorld, Display, TEXT("behavior: %d actors run their race's graph, %d play no clip; %d playing clips have bone weights; additive clips playing: %s"), WithBeh, NoClip, Masked, *FString::Join(Additive.Array(), TEXT(", ")));
				{ TArray<float> Mv; for (const TSharedPtr<FPoser>& P : Posers) if (P->Moved > 1) Mv.Add(P->Moved); Mv.Sort();   // check: root motion so far
				  for (const TSharedPtr<FPoser>& P : Posers) if (P->Beh && P->Mo && P->Lead->GetBoneIndex(TEXT("NPC Head [Head]")) != INDEX_NONE)   // check: one person's clips and their motion
				  {
					  TArray<FString> Bits;
					  for (const FHkBehavior::FClip& Pc : P->Playing)
					  {
						  const int32* Ix = P->Beh->ClipIndex.Find(Pc.Path); const FHkAnimData::FMotion* M = P->Mo->MotionFor(P->Beh->NodeName(Pc.Node), Ix ? *Ix : -1);
						  const int32 k = &Pc - P->Playing.GetData();
						  Bits.Add(FString::Printf(TEXT("%s time %.3f -> %.3f in 0.5 s, w %.2f mask0 %.2f (of %d) id %d motion %s"), *FPaths::GetBaseFilename(Pc.Path), P->PrevPlay.IsValidIndex(k) ? P->PrevPlay[k].Time : -1.f, Pc.Time, Pc.Weight, Pc.Mask.Num() ? Pc.Mask[0] : -1.f, Pc.Mask.Num(), Ix ? *Ix : -1,
							  M ? *FString::Printf(TEXT("%.1f units in %.2f s"), M->MoveAt(M->Dur).Size(), M->Dur) : TEXT("none")));
					  }
					  UE_LOG(LogDovahWorld, Display, TEXT("walk clip bindings: %s"), *P->Beh->ClipBinds(P->Run, P->Playing.Num() ? P->Playing[0].Path : FString()));
					  UE_LOG(LogDovahWorld, Display, TEXT("root motion of one person (moved %.0f cm, %.1f cm in the last 0.5 s, scale %.2f): %s"), P->Moved, P->Moved - P->PrevMoved, P->Lead->GetComponentScale().X, *FString::Join(Bits, TEXT("; ")));
					  break;
				  }
				  for (const TSharedPtr<FPoser>& P : Posers) if (P->Moved > 5000)                                // check: far movers and what they play
				  {
					  TArray<FString> Bits; for (const FHkBehavior::FClip& Pc : P->Playing) { const int32* Ix = P->Beh ? P->Beh->ClipIndex.Find(Pc.Path) : nullptr; const FHkAnimData::FMotion* M = P->Beh && P->Mo ? P->Mo->MotionFor(P->Beh->NodeName(Pc.Node), Ix ? *Ix : -1) : nullptr;
						  Bits.Add(FString::Printf(TEXT("%s w %.2f %s"), *Pc.Path, Pc.Weight, M ? *FString::Printf(TEXT("%.1f units in %.2f s, %d keys"), M->MoveAt(M->Dur).Size(), M->Dur, M->Move.Num()) : TEXT("no motion"))); }
					  UE_LOG(LogDovahWorld, Display, TEXT("root motion far mover (%.0f cm, %.1f in 0.5 s): %s"), P->Moved, P->Moved - P->PrevMoved, *FString::Join(Bits, TEXT("; ")));
				  }
				  UE_LOG(LogDovahWorld, Display, TEXT("root motion: %d of %d actors moved; cm moved min %.0f / median %.0f / max %.0f (%.1f s since start)"), Mv.Num(), Posers.Num(), Mv.Num() ? Mv[0] : 0.f, Mv.Num() ? Mv[Mv.Num() / 2] : 0.f, Mv.Num() ? Mv.Last() : 0.f, Now_); }
				for (const TPair<FString, int32>& It : Top) UE_LOG(LogDovahWorld, Display, TEXT("  x%d %s"), It.Value, *It.Key);
				UE_LOG(LogDovahWorld, Display, TEXT("bones: skinned part heights min %.0f / median %.0f / max %.0f; head above feet (%d people): min %.0f / max %.0f"),
					Tall.Num() ? Tall[0] : 0.f, Tall.Num() ? Tall[Tall.Num() / 2] : 0.f, Tall.Num() ? Tall.Last() : 0.f, Heads.Num(), Heads.Num() ? Heads[0] : 0.f, Heads.Num() ? Heads.Last() : 0.f);
				UE_LOG(LogDovahWorld, Display, TEXT("bones: %d actors with a skeleton (%d skinned parts), %d play the clip; in 0.5 s %d moved more than 1 cm, most %.1f cm (%s)"),
					Posers.Num(), Parts, Playing, Stirred, Most, *MostBone);
			}
		}
	}
	FrameSplit::Lap(TEXT("checks"));
	{ int32 n = 0; while (n < Waiting.Num() && !ModelBrake()) LaunchModel(Waiting[n++]); if (n) Waiting.RemoveAt(0, n); }   // models the RAM brake held: in order, while it is off
	const double Budget = FPlatformTime::Seconds() + 0.008;                        // 8 ms a frame for making meshes
	TArray<FString> Ready;
	{ FScopeLock L(&Lock); Parsed.GetKeys(Ready); }
	for (const FString& K : Ready)
	{
		if (FPlatformTime::Seconds() > Budget) break;
		TSharedPtr<FModel> M;
		{ FScopeLock L(&Lock); Parsed.RemoveAndCopyValue(K, M); }
		const TSharedPtr<FSkel> Sk = SkinOf.Contains(K) ? Skels.FindRef(SkinOf[K]) : nullptr;   // actor part: parts with bones become a skeletal mesh
		USkeletalMesh* Skin = Sk && M->Error.IsEmpty() ? MakeSkin(*M, *Sk) : nullptr;
		if (Skin) Skins.Add(K, Skin);
		Meshes.Add(K, M->Error.IsEmpty() ? MakeMesh(*M, -1, Skin != nullptr) : nullptr);
		// Havok bodies that move (mass > 0, motion system dynamic .. box stabilized / thin box: nif.xml hkMotionType 1-5, 8): kept
		// with their joints, and one mesh per body - the parts whose nearest node above (or own node) is that body's node, the
		// root body taking the rest - with the body's convex parts as its collision. Any model, any mod's model: no per-object code.
		if (M->Error.IsEmpty() && Knob(TEXT("DK_PHYSICS"), 1) != 0 && M->Nif.Bodies.ContainsByPredicate([](const FNif::FBody& B) { return B.Mass > 0 && ((B.Motion >= 1 && B.Motion <= 5) || B.Motion == 8); }))
		{
			TSharedPtr<FNif> Ph = MakeShared<FNif>(); Ph->Bodies = M->Nif.Bodies; Ph->Joints = M->Nif.Joints; Ph->NodeAt = M->Nif.NodeAt;   // harness attachment nodes must survive the model build too
			auto BodyOf = [&](const FNifShape& S)
			{
				for (int32 u = S.Up.Num(); u >= 0; --u) { const FString& Nm = u == S.Up.Num() ? S.Name : S.Up[u];
					for (int32 b = 0; b < Ph->Bodies.Num(); ++b) if (Ph->Bodies[b].Node == Nm) return b; }
				return 0;
			};
			TArray<UStaticMesh*>& Bm = BodyMeshes.Add(K);
			for (int32 b = 0; b < Ph->Bodies.Num(); ++b)
			{
				UStaticMesh* SM = MakeMesh(*M, -1, false, -1, [&](const FNifShape& S) { return BodyOf(S) == b; });
				if (SM && Ph->Bodies[b].Hulls.Num())
				{
					SM->CreateBodySetup(); UBodySetup* BS = SM->GetBodySetup();
					int32 Jn = 0; bool bPlain = false; for (const FNif::FJoint& J : Ph->Joints) if (J.A == b || J.B == b) { ++Jn; bPlain = J.Kind == TEXT("bhkHingeConstraint"); }
					const bool bWheel = Jn == 1 && bPlain;                                 // a wheel: one joint only, a plain hinge (the axle bar has three, its own limited hinge among them)
					if (bWheel)
					{
						// ponytail: a wheel rolls as a sphere of its rim's radius, not its many-sided hull: in UE
						// (Chaos) the hull's facets caught on the seam between two road pieces (MQ101: the cart stalled 1.5 s on
						// roadcurvelong45lramp01 while the horse pulled on, then was thrown at 20 m/s and flipped). Havok's own rule for that is not read.
						FVector C = FVector::ZeroVector; int32 N = 0; float R = 0;
						for (const TArray<FVector3f>& H : Ph->Bodies[b].Hulls) for (const FVector3f& P : H) { C += FVector(P.X, -P.Y, P.Z) * GameXform::CM; ++N; }
						C /= FMath::Max(N, 1);
						for (const TArray<FVector3f>& H : Ph->Bodies[b].Hulls) for (const FVector3f& P : H) R = FMath::Max(R, float(FVector::Dist(C, FVector(P.X, -P.Y, P.Z) * GameXform::CM)));
						FKSphereElem E; E.Center = C; E.Radius = R; BS->AggGeom.SphereElems.Add(E);
						UE_LOG(LogDovahWorld, Display, TEXT("physics %s: body %d (%s) is a wheel: a sphere of radius %.0f cm"), *K, b, *Ph->Bodies[b].Node, R);
					}
					else for (const TArray<FVector3f>& H : Ph->Bodies[b].Hulls)
					{
						FKConvexElem E; for (const FVector3f& P : H) E.VertexData.Add(FVector(P.X, -P.Y, P.Z) * GameXform::CM);   // game -> UE (as the drawn points)
						E.UpdateElemBox(); BS->AggGeom.ConvexElems.Add(E);
					}
					BS->CollisionTraceFlag = CTF_UseSimpleAsComplex; BS->InvalidatePhysicsData(); BS->CreatePhysicsMeshes();
				}
				Bm.Add(SM);
			}
			PhysOf.Add(K, Ph);
			UE_LOG(LogDovahWorld, Display, TEXT("physics %s: %d bodies (%d with a mesh), %d joints"), *K, Ph->Bodies.Num(), Bm.FilterByPredicate([](UStaticMesh* X) { return X != nullptr; }).Num(), Ph->Joints.Num());
		}
		if ((K == WeaponModel || K == FirstWeaponModel || K.StartsWith(TEXT("meshes\\weapons\\"))) && M->Error.IsEmpty())   // weapons: blade and scabbard apart (parts under the nif's "Scb" node), and its Prn node
		{ Meshes.Add(K + TEXT("|blade"), MakeMesh(*M, -1, false, 0)); Meshes.Add(K + TEXT("|scb"), MakeMesh(*M, -1, false, 1)); PrnOf.Add(K, M->Nif.Prn); }
		if (!M->Error.IsEmpty()) UE_LOG(LogDovahWorld, Warning, TEXT("missing model: %s: %s"), *K, *M->Error);   // check (author's choice): models not drawn
		if (M->Nif.Anims.Num())                                                    // moving nodes: one mesh per node that has parts; the still mesh above has the rest
		{
			TSharedPtr<FNif> A = MakeShared<FNif>();
			A->Anims = MoveTemp(M->Nif.Anims); A->SeqTracks = M->Nif.SeqTracks;   // played sequences (Open / Close ...): ADovahWorld::RefSeqs
			AnimsOf.Add(K, A);
			M->Nif.Anims = A->Anims;                                               // MakeMesh still reads the part lists
			for (int32 a = 0; a < A->Anims.Num(); ++a)
				if (M->Nif.Shapes.ContainsByPredicate([a](const FNifShape& S) { return S.Anim == a; })) Meshes.Add(FString::Printf(TEXT("%s#%d"), *K, a), MakeMesh(*M, a));
		}
		if (M->Nif.Hit.Num()) HitTris.Add(K, MoveTemp(M->Nif.Hit));
		if (M->Nif.Markers.Num()) MarkersOf.Add(K, M->Nif.Markers);
		if (!M->Nif.BehaviorGraph.IsEmpty()) GraphOf.Add(K, M->Nif.BehaviorGraph);   // the model's own behavior graph (ObjGraphFor / AddSubGraph start it on first use)
		{                                                                          // one line per new model part kind at load (added 2026-11-07)
			static TSet<FString> Told;
			auto Tell = [&](bool bHas, const TCHAR* Kind) { if (bHas && !Told.Contains(Kind)) { Told.Add(Kind); UE_LOG(LogDovahWorld, Display, TEXT("model parts: first %s in %s"), Kind, *K); } };
			Tell(M->Nif.Markers.Num() > 0, TEXT("furniture spots (BSFurnitureMarkerNode)"));
			Tell(!M->Nif.BehaviorGraph.IsEmpty(), TEXT("own behavior graph (BSBehaviorGraphExtraData)"));
			Tell(M->Nif.Sequences.ContainsByPredicate([](const FNif::FSequence& Q) { return Q.Keys.Num() > 0; }), TEXT("sequence text keys (NiTextKeyExtraData)"));
			Tell(M->Nif.Anims.ContainsByPredicate([](const FNifAnim& A) { return A.Billboard >= 0; }), TEXT("camera-facing node (NiBillboardNode)"));
			Tell(M->Nif.FxNotes.Contains(TEXT("switch node: only its active child drawn")), TEXT("switch node (NiSwitchNode: active child only)"));
			for (const FNifParticles& P : M->Nif.Particles)
			{
				Tell(P.DeathSpawn.bOn, TEXT("particle spawn on death")); Tell(P.Bombs.Num() > 0, TEXT("particle bomb")); Tell(P.Colliders.Num() > 0, TEXT("particle collider"));
				Tell(P.SphereGravity != 0, TEXT("spherical particle gravity")); Tell(P.InheritChance > 0, TEXT("particle inherit velocity")); Tell(P.bStrip, TEXT("strip particles (drawn as single quads: the ribbon join is not drawn)"));
			}
		}
		for (int32 p = 0; p < M->Nif.Particles.Num(); ++p)                       // particle looks: see-through / glow with per-particle colour + atlas piece
		{
			const FNifShape& S = M->Nif.Particles[p].Look;
			UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, *DovahLooks::ForParticles(S).Path());
			if (!Parent) continue;
			UMaterialInstanceDynamic* MI = UMaterialInstanceDynamic::Create(Parent, this);
			const FString Tex0 = S.Textures.Num() ? TexPath(S.Textures[0]) : FString();
			const FString Pal = (S.Flags1 & 0x30) && S.Textures.Num() > 1 ? TexPath(S.Textures[1]) : FString();
			if (UTexture2D* T = Tex0.IsEmpty() ? nullptr : Texture(Tex0, M->Tex.Find(Tex0), false)) MI->SetTextureParameterValue(TEXT("BaseColor"), T);
			if (UTexture2D* T = Pal.IsEmpty() ? nullptr : Texture(Pal, M->Tex.Find(Pal), false))
			{
				MI->SetTextureParameterValue(TEXT("Palette"), T);
				MI->SetVectorParameterValue(TEXT("PaletteOn"), FLinearColor(S.Flags1 & 0x10 ? 1 : 0, S.Flags1 & 0x20 ? 1 : 0, 0, 0));
				MI->SetScalarParameterValue(TEXT("BaseScale"), FMath::Max(S.BaseScale, 1e-3f));
			}
			if (S.Shader == TEXT("BSEffectShaderProperty"))
			{
				MI->SetVectorParameterValue(TEXT("Tint"), FLinearColor(S.BaseColor.R * S.BaseScale, S.BaseColor.G * S.BaseScale, S.BaseColor.B * S.BaseScale, S.BaseColor.A));
				MI->SetVectorParameterValue(TEXT("UVMove"), FLinearColor(S.UVScale.X, S.UVScale.Y, S.UVOffset.X, S.UVOffset.Y));
				if (S.Flags1 & (1u << 30)) MI->SetScalarParameterValue(TEXT("SoftDepth"), S.SoftDepth * GameXform::CM);   // SLSF1 Soft_Effect
			}
			Looks.Add(FString::Printf(TEXT("fx|%s|%d"), *K, p), MI);
		}
		if (M->Nif.Addons.Num())
		{
			for (const FNifAddon& A : M->Nif.Addons) if (const FString* Am = AddonModel.Find(A.Index)) StartModel(*Am);
			AddonsOf.Add(K, MoveTemp(M->Nif.Addons));
		}
		if (M->Nif.Particles.Num()) FxOf.Add(K, MakeShared<TArray<FNifParticles>>(MoveTemp(M->Nif.Particles)));
		if (!M->Error.IsEmpty()) UE_LOG(LogDovahWorld, Warning, TEXT("%s: %s"), *K, *M->Error);
	}
	for (int32 q = 0; q < Queue.Num(); ++q)                                        // place cells whose models are all made
	{
		FCell& C = Cells[Queue[q]];
		bool bReady = true;
		for (int32 r : C.Refs)
		{
			bReady = Meshes.Contains(PlacedModel[r]);
			if (const TArray<FNifAddon>* Ad = AddonsOf.Find(PlacedModel[r]))
				for (const FNifAddon& A : *Ad) if (const FString* Am = AddonModel.Find(A.Index)) bReady &= Meshes.Contains(*Am);
			if (!bReady) break;
		}
		for (const FString& M : C.Grass) bReady &= Meshes.Contains(M);
		for (const FCell::FActorDraw& A : C.ActorDraws) for (const FString& M : A.Models) bReady &= Meshes.Contains(M);
		if (bReady && FPlatformTime::Seconds() < Budget + 0.008) { PlaceCell(C); Queue.RemoveAt(q--); }
	}
	FrameSplit::Lap(TEXT("models"));
	const double Now = FPlatformTime::Seconds();
	if (Now - LastNote > 1)
	{
		LastNote = Now;
		int32 Done = 0; for (const FCell& C : Cells) Done += C.bDone;
		int32 Bits = 0; for (const TSharedPtr<FFx>& F : Fx) Bits += F->Bits.Num();
		Note = FString::Printf(TEXT("DovahKin: %d / %d cells (%d solid), %d models, %d textures, %d effects (%d particles), %d grass, %d actors, %.0f s | %s%s%s"), Done, Cells.Num(), HitCells, Meshes.Num(), Textures.Num(), Fx.Num(), Bits, GrassCount, ActorCount,
			Now - StartTime, *Why, bLimit ? TEXT(" | LIMIT: loading paused") : TEXT(""), bWalking ? TEXT("") : TEXT(" | waiting for the ground"));
		UE_LOG(LogDovahWorld, Display, TEXT("%s"), *Note);
		if (GEngine) if (!bHoldLoad) GEngine->AddOnScreenDebugMessage(1, 2.f, bLimit ? FColor::Orange : FColor::Green, Note);   // no status line over the start menu
	}
}

ADovahWorld::FPoser* ADovahWorld::PoserOf(uint32 Ref)
{
	for (const TSharedPtr<FPoser>& P : Posers) if (P->Ref == Ref && !P->bDead) return P.Get();
	return nullptr;
}

bool ADovahWorld::MoveRef(uint32 Ref, const FVector3f& Pos, float Yaw)
{
	const float CM = GameXform::CM;
	const FVector Ue(Pos.X * CM, -Pos.Y * CM, Pos.Z * CM);
	const float P0[3] = {Pos.X, Pos.Y, Pos.Z}; const double Deg[3] = {0, 0, FMath::RadiansToDegrees(Yaw)}; double Lo[3], Ro[3]; GameXform::ToUE(P0, Deg, Lo, Ro);
	const FRotator Turn(0, Ro[1], 0);                                                  // the game's turn the way GameXform::ToUE makes it
	if (Ref == PlayerRef)
	{
		ACharacter* Pawn = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0));
		if (!Pawn) return false;
		Pawn->SetActorLocation(Ue + FVector(0, 0, Pawn->GetSimpleCollisionHalfHeight()), false, nullptr, ETeleportType::TeleportPhysics);
		if (Pawn->GetController()) Pawn->GetController()->SetControlRotation(Turn);
		PlayerIn = 0; return true;
	}
	const FIntPoint To(FMath::FloorToInt(Pos.X / CellUnits), FMath::FloorToInt(Pos.Y / CellUnits));
	if (!ActorRef.ContainsByPredicate([&](const FRef& R) { return R.Form == Ref; }))   // an actor from another cell (an interior, another world): it comes here
		if (const FRef* R = Game.Refs.Find(Ref)) if (const FRecordInfo* B = Game.Records.Find(R->Base); B && (B->Sig == TEXT("NPC_") || B->Sig == TEXT("LVLN")) && !(R->Flags & 0x220))
			ActorRef.Add(*R);
	for (int32 a = 0; a < ActorRef.Num(); ++a)                                         // its next roll (cell load) starts there: into the new spot's cell list
	{
		FRef& R = ActorRef[a]; if (R.Form != Ref) continue;
		R.Pos[0] = Pos.X; R.Pos[1] = Pos.Y; R.Pos[2] = Pos.Z; R.Rot[2] = Yaw; R.Cell = 0;
		for (FCell& C : Cells) if (!C.Interior) { if (C.Key == To) C.Actors.AddUnique(a); else C.Actors.Remove(a); }
	}
	if (FPoser* P = PoserOf(Ref))
	{
		if (P->Lead) P->Lead->SetWorldLocationAndRotation(Ue, Turn, false, nullptr, ETeleportType::TeleportPhysics);
		if (P->Body) P->Body->SetWorldLocation(Ue + FVector(0, 0, P->Body->GetScaledCapsuleHalfHeight()));
		if (P->Mind) { P->Mind->Pos = Pos; P->Mind->Cell = 0; P->Mind->BodyIn = 0; P->Mind->Route.Reset(); }
		return true;
	}
	if (const int32* Pi = Knob(TEXT("DK_MOVE_PLACED"), 0) != 0 ? PlacedIndex.Find(Ref) : nullptr)   // a placed open-world object (not an actor): relocated into its new cell's list,
	{                                                                                  // the cells it leaves and joins draw again (OpenSky reference-identity.md "relocation"). DK_MOVE_PLACED=1: on (default off while cart travel is tuned: MQ101 may MoveTo the cart)
		FRef& R = Placed[*Pi];                                                         // ponytail: interior refs stay put (their list is the interior's); not saved (no RLOC)
		const FRecordInfo* Cr = Game.Records.Find(R.Cell);
		if (Cr && Cr->World == Tamriel)
		{
			const FIntPoint From(FMath::FloorToInt(R.Pos[0] / CellUnits), FMath::FloorToInt(R.Pos[1] / CellUnits));
			R.Pos[0] = Pos.X; R.Pos[1] = Pos.Y; R.Pos[2] = Pos.Z; R.Rot[2] = Yaw;
			for (int32 i = 0; i < Cells.Num(); ++i)
			{
				FCell& C = Cells[i]; if (C.Interior || (C.Key != From && C.Key != To)) continue;
				if (C.Key == From) C.Refs.Remove(*Pi);
				if (C.Key == To) C.Refs.AddUnique(*Pi);
				if (C.bDone) { Queue.Remove(i); Unload(C); }
			}
			StartModel(PlacedModel[*Pi]);
			UE_LOG(LogDovahWorld, Display, TEXT("quests: placed %08X moved from cell %d %d to %d %d"), Ref, From.X, From.Y, To.X, To.Y);
			return true;
		}
	}
	for (int32 i = 0; i < Cells.Num(); ++i)                                             // not drawn: its new cell, if built already, loads again with it (ponytail: the whole cell redrawn)
		if (Cells[i].Key == To && !Cells[i].Interior && Cells[i].bDone) { Queue.Remove(i); Unload(Cells[i]); UE_LOG(LogDovahWorld, Display, TEXT("quests: %08X moved into a built cell: it loads again"), Ref); }
	return ActorRef.ContainsByPredicate([&](const FRef& R) { return R.Form == Ref; });   // drawn there when that cell loads
}


// The Tamriel calendar (OpenSky game-clock.md): the start date from the GLOBs GameDay / GameMonth / GameYear, + whole days passed (DaysGone).
// Month lengths: UESP Lore:Calendar, no leap years. GameMonth counts from 0: Skyrim.esm stores 7 for the start UESP Skyrim:Time gives as
// "17th of Last Seed" (the 8th month), so 0 = Morning Star (OpenSky reads the console's 1-12; the data says 0-11). Weekday: 0 Sundas,
// the start day (UESP Skyrim:Calendar, via OpenSky; unchecked). Not yet fed back to the script globals (the quest runner owns those).
void ADovahWorld::GameDate(int32& Day, int32& Month, int32& Year, int32& Weekday) const
{
	static const int32 Len[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	Month = FMath::Clamp(int32(StartDate[1]), 0, 11); Year = int32(StartDate[2]);
	Day = FMath::Clamp(int32(StartDate[0]), 1, Len[Month]);
	const int64 Gone = int64(DaysGone);
	Weekday = int32(Gone % 7);
	for (int64 Left = Gone; Left > 0;)
	{
		const int64 Step = FMath::Min<int64>(Left, Len[Month] - Day + 1);          // to the 1st of the next month, or what is left
		Left -= Step; Day += int32(Step);
		if (Day > Len[Month]) { Day = 1; if (++Month == 12) { Month = 0; ++Year; } }
	}
}
