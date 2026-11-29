// Skyrim's Journal frame/fonts, with one searchable, folding UE settings list. No Bethesda file or shared engine DLL is written.
#include "DovahWorld.h"
#include "DovahWorldParts.h"
#include "Camera/CameraComponent.h"
#include "EngineUtils.h"
#include "Misc/App.h"
#include "DesktopPlatformModule.h"
#include "IDesktopPlatform.h"
#include "RHI.h"
#include "Misc/ConfigCacheIni.h"

static FString SettingsTestFolder;
FString SettingsFolder() { static const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Mods/UE5Settings")); return SettingsTestFolder.IsEmpty() ? Folder : SettingsTestFolder; }
TMap<FString, FString>& SettingsOverrides()
{
	static TMap<FString, FString> Values; static FDateTime Stamp; static double Next = 0; static FString PreviousFile, PreviousTestFolder;
	if (!GEngine || (!PreviousFile.IsEmpty() && PreviousTestFolder == SettingsTestFolder && FPlatformTime::Seconds() < Next)) return Values;
	const FString File = SettingsFolder() / TEXT("overrides.txt"); const bool NewFile = File != PreviousFile; PreviousTestFolder = SettingsTestFolder;
	Next = FPlatformTime::Seconds() + .25;
	const FDateTime Now = IFileManager::Get().GetTimeStamp(*File);
	if (NewFile || Now != Stamp)
	{
		PreviousFile = File; Stamp = Now; Values.Reset(); TArray<FString> Lines; FFileHelper::LoadFileToStringArray(Lines, *File);
		for (FString L : Lines) { L.TrimStartAndEndInline(); FString K, V; if (!L.StartsWith(TEXT("#")) && L.Split(TEXT(" "), &K, &V) && K.StartsWith(TEXT("DK_"))) Values.Add(K, V.TrimStartAndEnd()); }
	}
	return Values;
}
bool SaveSettingsOverrides()
{
	const FString File = SettingsFolder() / TEXT("overrides.txt"), Temp = File + TEXT(".tmp");
	TMap<FString, FString>& Values = SettingsOverrides(); TArray<FString> Keys, Lines; Values.GetKeys(Keys); Keys.Sort();
	Lines.Add(TEXT("# DovahKin UE5 settings overrides. Remove a line to inherit source settings; originals are never written."));
	for (const FString& K : Keys) Lines.Add(K + TEXT(" ") + Values[K]);
	const bool Ok = IFileManager::Get().MakeDirectory(*SettingsFolder(), true) && FFileHelper::SaveStringArrayToFile(Lines, *Temp) && IFileManager::Get().Move(*File, *Temp, true, true);
	if (!Ok) UE_LOG(LogDovahWorld, Error, TEXT("UE5 settings could not save %s; current changes are session-only"), *File);
	return Ok;
}

// INI tweaks: Mods/UE5Settings/tweaks.ini, a plain INI the player may also edit by hand. At start its lines go in front of the
// Skyrim.ini / SkyrimPrefs.ini text (DovahWorld.cpp), so every reader finds ours first; Skyrim's own files are never written.
struct FIniTweak { FString Section, Key, Value; };
static TArray<FIniTweak>& Tweaks()
{
	static TArray<FIniTweak> T; static FString Read;
	const FString File = SettingsFolder() / TEXT("tweaks.ini"); if (Read == File) return T;
	Read = File; T.Reset(); TArray<FString> Lines; FFileHelper::LoadFileToStringArray(Lines, *File); FString Section;
	for (FString L : Lines)
	{
		L.TrimStartAndEndInline(); FString K, V;
		if (L.StartsWith(TEXT("["))) Section = L.Mid(1).LeftChop(1).TrimStartAndEnd();
		else if (!L.StartsWith(TEXT(";")) && !L.StartsWith(TEXT("#")) && L.Split(TEXT("="), &K, &V) && !K.TrimStartAndEnd().IsEmpty()) T.Add({Section, K.TrimStartAndEnd(), V.TrimStartAndEnd()});
	}
	return T;
}
static bool SaveTweaks()
{
	TArray<FIniTweak> Sorted = Tweaks(); Sorted.StableSort([](const FIniTweak& A, const FIniTweak& B) { return A.Section < B.Section; });   // no-section lines first, then one block a section
	TArray<FString> Lines; FString Section; Lines.Add(TEXT("; DovahKin INI tweaks (the UE5 SETTINGS page). They win over Skyrim.ini / SkyrimPrefs.ini at the next start."));
	for (const FIniTweak& T : Sorted) { if (T.Section != Section) { Section = T.Section; Lines.Add(TEXT("[") + Section + TEXT("]")); } Lines.Add(T.Key + TEXT("=") + T.Value); }
	const FString File = SettingsFolder() / TEXT("tweaks.ini"), Temp = File + TEXT(".tmp");
	const bool Ok = IFileManager::Get().MakeDirectory(*SettingsFolder(), true) && FFileHelper::SaveStringArrayToFile(Lines, *Temp) && IFileManager::Get().Move(*File, *Temp, true, true);
	if (!Ok) UE_LOG(LogDovahWorld, Error, TEXT("INI tweaks could not save %s"), *File);
	return Ok;
}
FString SettingsTweakLines() { FString Out; for (const FIniTweak& T : Tweaks()) Out += T.Key + TEXT("=") + T.Value + TEXT("\n"); return Out; }
static TSet<FString>& IniRead() { static TSet<FString> Keys; return Keys; }             // every INI key the world asked for at start: a tweak of one of these is "used"
void SettingsIniRead(const TCHAR* Key) { IniRead().Add(FString(Key).ToLower()); }
// RESTART TO APPLY (tweaks and AMDNR are read once at start): quicksave, start the game again with the same command line and DK_RESUME=1, quit.
// The new game skips the start menu, loads the quicksave and opens this page again.
bool SettingsResume() { static const bool B = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_RESUME")) == TEXT("1"); return B; }
int32& SettingsResumeStep() { static int32 Step = SettingsResume() ? 0 : 3; return Step; }   // 0 load the quicksave, 1 open the Journal's System page, 2 open this page, 3 done
static FString RestartState() { return SettingsTweakLines() + KnobText(TEXT("DK_AMDNR")) + TEXT("|") + KnobText(TEXT("DK_AMDNR_FAST")); }
static const FString& RestartAtStart() { static const FString State = RestartState(); return State; }   // first asked in SettingsRenderer (world start)
static bool GRestartAsked = false;                                                // the page's RESTART TO APPLY was clicked: the HUD quicksaves (the world's own QuickSave), then calls SettingsRestart
bool SettingsRestartAsked() { return GRestartAsked; }
void SettingsRestart()
{
	GRestartAsked = false; SaveSettingsOverrides(); SaveTweaks();
	FPlatformMisc::SetEnvironmentVar(TEXT("DK_RESUME"), TEXT("1")); KnobEnv().Reset();                    // the new game inherits it
	// ponytail: the new game starts while this one is still closing (both alive for a few seconds); wait for our exit in a helper if RAM ever runs short
	FProcHandle New = FPlatformProcess::CreateProc(FPlatformProcess::ExecutablePath(), FCommandLine::GetOriginal(), true, false, false, nullptr, 0, nullptr, nullptr);
	if (!New.IsValid()) { UE_LOG(LogDovahWorld, Error, TEXT("restart to apply: could not start %s"), FPlatformProcess::ExecutablePath()); return; }
	FPlatformProcess::CloseProc(New); FPlatformMisc::RequestExit(false);
}

namespace
{
IConsoleVariable* Cvar(const TCHAR* Name) { return IConsoleManager::Get().FindConsoleVariable(Name); }
bool Writable(const TCHAR* Name) { const IConsoleVariable* C = Cvar(Name); return C && !C->TestFlags(ECVF_ReadOnly); }
bool On(const TCHAR* Name) { const IConsoleVariable* C = Cvar(Name); return C && C->GetInt() != 0; }
FString GpuReason() { return GRHIVendorId == 0x10de ? TEXT("DLSS plugin not loaded") : TEXT("Requires NVIDIA RTX and the DLSS plugin"); }
const TCHAR* FsrEnable = TEXT("r.FidelityFX.FSR.Enabled");
const TCHAR* DlssEnable = TEXT("r.NGX.DLSS.Enable");
FString AmdnrFolder() { return SettingsFolder() / TEXT("AMDNR/0.3.5.6"); }
bool AmdnrInstalled()
{
	const FString Dir = AmdnrFolder();
	return IFileManager::Get().FileSize(*(Dir / TEXT("OptiScaler.dll"))) > 0 && IFileManager::Get().FileSize(*(Dir / TEXT("LmxxfNrRuntime.dll"))) > 0 && IFileManager::Get().FileSize(*(Dir / TEXT("LmxxfNrRuntime.pak"))) > 0;
}
bool AmdnrRequested() { return KnobText(TEXT("DK_AMDNR")) == TEXT("1"); }
bool AmdnrFastRequested() { return KnobText(TEXT("DK_AMDNR_FAST")) != TEXT("0"); }
FString AmdnrState()
{
	if (!AmdnrInstalled()) return TEXT("AMDNR matched runtime/model set is missing");
	if ((AmdnrRequested() != On(TEXT("dk.AMDNR.EnabledAtStart"))) || (AmdnrRequested() && AmdnrFastRequested() != On(TEXT("dk.AMDNR.FastAtStart")))) return TEXT("Saved for next launch - restart required for AMDNR / fast mode");
	return On(TEXT("dk.AMDNR.Loaded")) ? TEXT("AMDNR loaded for this session; see its log for GPU/runtime status") : TEXT("AMDNR off. On/Off and fast mode take effect at the next launch.");
}
void SaveAmdnrConfig()
{
	// The external binary has no public live configuration ABI. Save its supported startup INI, never claim an immediate toggle.
	static FString Previous; const FString Signature = AmdnrFolder() + (AmdnrRequested() ? TEXT("1") : TEXT("0")) + (AmdnrFastRequested() ? TEXT("1") : TEXT("0"));
	const FString File = AmdnrFolder() / TEXT("OptiScaler.ini"), Temp = File + TEXT(".tmp");
	if (Signature == Previous || !FPaths::FileExists(File)) return;
	FConfigFile Config; Config.Read(File);
	if (Config.IsEmpty()) return;
	Config.SetString(TEXT("DlssNr"), TEXT("Enabled"), AmdnrRequested() ? TEXT("true") : TEXT("false"));
	Config.SetString(TEXT("DlssNr"), TEXT("AmdLmxxfFastMode"), AmdnrFastRequested() ? TEXT("true") : TEXT("false"));
	if (Config.Write(Temp) && IFileManager::Get().Move(*File, *Temp, true, true)) Previous = Signature;
	else UE_LOG(LogDovahWorld, Error, TEXT("Could not save project-local AMDNR configuration: %s"), *File);
}
FString Upscaler()
{
	if (On(FsrEnable)) return TEXT("fsr"); if (On(DlssEnable)) return TEXT("dlss");
	const IConsoleVariable* AA = Cvar(TEXT("r.AntiAliasingMethod")); return AA && AA->GetInt() == 4 ? TEXT("tsr") : TEXT("native");
}
struct FRestore { FString Value; };
TMap<FString, FRestore> RenderBase;
TSet<FString> RenderApplied;
void RenderSet(const TCHAR* Name, const FString& Value)
{
	IConsoleVariable* C = Cvar(Name); if (!C || C->TestFlags(ECVF_ReadOnly)) return;
	if (!RenderBase.Contains(Name)) RenderBase.Add(Name, {C->GetString()});
	if (!FMath::IsNearlyEqual(C->GetFloat(), FCString::Atof(*Value), .0001f)) C->Set(*Value, ECVF_SetByConsole); // numeric comparison avoids resetting temporal-renderer callbacks every frame
	RenderApplied.Add(Name);
}
void RenderRestore(const TCHAR* Name)
{
	if (!RenderApplied.Remove(Name)) return;
	if (IConsoleVariable* C = Cvar(Name)) if (const FRestore* B = RenderBase.Find(Name)) C->Set(*B->Value, ECVF_SetByConsole);
}
}
void SettingsRenderer()
{
	RestartAtStart();
	SaveAmdnrConfig();
	const FString Want = AmdnrRequested() && AmdnrInstalled() ? TEXT("fsr") : KnobText(TEXT("DK_UPSCALER")).ToLower();
	if (Want == TEXT("native") || Want == TEXT("tsr") || Want == TEXT("fsr") || Want == TEXT("dlss"))
	{
		const bool Fsr = Want == TEXT("fsr"), Dlss = Want == TEXT("dlss");
		// A missing backend must not disable the currently working renderer.
		if ((!Fsr || Writable(FsrEnable)) && (!Dlss || (GRHIVendorId == 0x10de && Writable(DlssEnable))))
		{
			if (!Fsr) RenderSet(FsrEnable, TEXT("0")); if (!Dlss) RenderSet(DlssEnable, TEXT("0"));
			RenderSet(TEXT("r.AntiAliasingMethod"), Want == TEXT("tsr") || Fsr ? TEXT("4") : TEXT("2"));
			if (Fsr) RenderSet(TEXT("r.TemporalAA.Upsampling"), TEXT("1")); else RenderRestore(TEXT("r.TemporalAA.Upsampling"));
			if (Fsr) RenderSet(FsrEnable, TEXT("1")); if (Dlss) RenderSet(DlssEnable, TEXT("1"));
		}
	}
	else { RenderRestore(FsrEnable); RenderRestore(DlssEnable); RenderRestore(TEXT("r.AntiAliasingMethod")); RenderRestore(TEXT("r.TemporalAA.Upsampling")); }
	const FString Provider = KnobText(TEXT("DK_FSR_PROVIDER"));
	if (!Provider.IsEmpty() && On(FsrEnable)) RenderSet(TEXT("r.FidelityFX.FSR.RequestProvider"), Provider); else RenderRestore(TEXT("r.FidelityFX.FSR.RequestProvider"));
	const FString Quality = KnobText(TEXT("DK_UPSCALE_QUALITY"));
	if (!Quality.IsEmpty() && On(FsrEnable)) RenderSet(TEXT("r.FidelityFX.FSR.QualityMode"), Quality); else RenderRestore(TEXT("r.FidelityFX.FSR.QualityMode"));
	if (!Quality.IsEmpty() && Upscaler() == TEXT("tsr"))
	{
		const float Scales[] = {100, 66.67f, 58.82f, 50, 33.33f}; const int32 I = FMath::Clamp(FCString::Atoi(*Quality), 0, 4);
		RenderSet(TEXT("r.ScreenPercentage"), FString::SanitizeFloat(Scales[I]));
	}
	else RenderRestore(TEXT("r.ScreenPercentage"));
	const FString FG = KnobText(TEXT("DK_FRAME_GENERATION"));
	if (FG == TEXT("off") || (FG == TEXT("fsr") && On(FsrEnable))) RenderSet(TEXT("r.FidelityFX.FI.Enabled"), FG == TEXT("fsr") ? TEXT("1") : TEXT("0"));
	else RenderRestore(TEXT("r.FidelityFX.FI.Enabled"));
}
float SettingsFov(UCameraComponent* Eye)
{
	static TWeakObjectPtr<UCameraComponent> Previous; static float Source = 90;
	if (Previous.Get() != Eye) { Previous = Eye; Source = Eye ? Eye->FieldOfView : 90; }
	return FMath::Clamp(Knob(TEXT("DK_CAMERA_FOV"), Source), 60.f, 120.f);
}

namespace
{
const FString Page = TEXT("QuestJournalFader.Menu_mc.SystemFader.Page_mc.");
const FString PageClip = TEXT("QuestJournalFader/Menu_mc/SystemFader/Page_mc/");
struct FChoice { FString Label, Value, Reason; };
struct FRow
{
	FString Label, Key, Cvar, Value, Reason, Hint; TArray<FChoice> Choices; float Min = 0, Max = 1, Step = .01f, DisplayScale = 1; bool Header = false, Open = false, Reverse = false; int32 Tweak = -1;   // Tweak: index in Tweaks(), -2 = the add line
};
struct FHit { FBox2f Box; int32 Row = -1, Choice = -1; FString Action; };
struct FSettingsPage
{
	bool Open = false, SearchFocus = false, NumberFocus = false, NumberFresh = false, Dirty = true, SaveDirty = false, TweakFocus = false;
	FString Tweak;                                                                 // the add line's text: [Section] key = value
	int32 Side = 0, Scroll = 0, Selected = 0, Drag = -1, Module = 0; double LastStep = 0;
	FString Search, Number, Message, Signature; TSet<FString> Folded;
	TArray<FRow> Rows; TArray<FHit> Hits; TArray<TPair<FString, int32>> Sidebar;
	TArray<FString> Packages; TArray<uint16> Characters; TSharedPtr<FSwf::FInst> Overlay;
	TWeakPtr<FSwf> Movie;
} S;
constexpr int32 VisibleRows = 12;
constexpr float RowHeight = 22.5f;
FString Escape(FString X) { X.ReplaceInline(TEXT("&"), TEXT("&amp;")); X.ReplaceInline(TEXT("<"), TEXT("&lt;")); X.ReplaceInline(TEXT(">"), TEXT("&gt;")); return X; }
void Flush()
{
	if (S.SaveDirty) { S.SaveDirty = false; S.Message = SaveSettingsOverrides() ? TEXT("Saved in Mods/UE5Settings/") : TEXT("Save failed - changes are session-only"); }
}
void Change(const FString& Key, const FString& Value)
{
	TMap<FString, FString>& Own = SettingsOverrides(); if (Value.IsEmpty()) Own.Remove(Key); else Own.Add(Key, Value);
	if (Key == TEXT("DK_AMDNR") && Value == TEXT("1")) Own.Add(TEXT("DK_UPSCALER"), TEXT("fsr"));
	if (Key == TEXT("DK_UPSCALER") && Value != TEXT("fsr") && !Value.IsEmpty()) Own.Add(TEXT("DK_AMDNR"), TEXT("0"));
	S.SaveDirty = true; S.Dirty = true; GraphicsKnobs();
}
FString Current(const TCHAR* Key, const TCHAR* Cv, const TCHAR* Default = TEXT("0"))
{
	const FString V = KnobText(Key); if (!V.IsEmpty()) return V;
	if (Cv && Cvar(Cv)) return Cvar(Cv)->GetString(); return Default;
}
TArray<FChoice> Choices(const FString& Text)
{
	TArray<FChoice> Out; TArray<FString> Parts; Text.ParseIntoArray(Parts, TEXT("|"));
	for (const FString& P : Parts) { FString N, V; if (P.Split(TEXT("="), &N, &V)) Out.Add({N, V, {}}); } return Out;
}
bool Group(const TCHAR* Label)
{
	FRow R; R.Label = Label; R.Header = true; R.Open = !S.Folded.Contains(Label) || !S.Search.IsEmpty();
	S.Rows.Add(R); return R.Open;
}
void Add(FRow R)
{
	if (!S.Search.IsEmpty() && !R.Label.Contains(S.Search) && !R.Key.Contains(S.Search)) return;
	if (!R.Cvar.IsEmpty() && !Writable(*R.Cvar) && R.Reason.IsEmpty()) R.Reason = Cvar(*R.Cvar) ? TEXT("Restart required / read-only") : TEXT("Not available in this renderer");
	S.Rows.Add(MoveTemp(R));
}
void BuildRows()
{
	S.Rows.Reset();
	if (Group(TEXT("UPSCALING & FRAME GENERATION")))
	{
		FRow R; R.Label = TEXT("Upscaler"); R.Key = TEXT("DK_UPSCALER"); R.Value = Upscaler(); R.Choices = Choices(TEXT("Native=native|TSR=tsr|FSR=fsr|DLSS=dlss"));
		if (!Writable(FsrEnable)) R.Choices[2].Reason = TEXT("FSR plugin not loaded");
		R.Choices[3].Reason = GRHIVendorId == 0x10de && Writable(DlssEnable) ? TEXT("DLSS capability integration required") : GpuReason(); Add(R);
		R = {}; R.Label = TEXT("FSR version"); R.Key = TEXT("DK_FSR_PROVIDER"); R.Cvar = TEXT("r.FidelityFX.FSR.RequestProvider"); R.Value = Current(*R.Key, *R.Cvar); R.Choices = Choices(TEXT("Auto (4.1.2)=0|3.1.6=3")); if (Upscaler() != TEXT("fsr")) R.Reason = TEXT("Select FSR first"); Add(R); // vendor 4.1.2 code accepts forced majors 1..3 only; Auto chooses the supported newest provider
		R = {}; R.Label = TEXT("Upscaling quality"); R.Key = TEXT("DK_UPSCALE_QUALITY"); R.Value = Current(*R.Key, Upscaler() == TEXT("fsr") ? TEXT("r.FidelityFX.FSR.QualityMode") : nullptr, TEXT("1")); R.Choices = Choices(TEXT("Native AA=0|Quality=1|Balanced=2|Performance=3|Ultra perf.=4"));
		if (Upscaler() == TEXT("tsr") && KnobText(*R.Key).IsEmpty())
		{
			const float Scale = Cvar(TEXT("r.ScreenPercentage")) ? Cvar(TEXT("r.ScreenPercentage"))->GetFloat() : 100;
			const float Scales[] = {100, 66.67f, 58.82f, 50, 33.33f}; R.Value = TEXT("custom");
			for (int32 I = 0; I < 5; ++I) if (FMath::IsNearlyEqual(Scale, Scales[I], .05f)) R.Value = FString::FromInt(I);
			if (R.Value == TEXT("custom")) R.Choices.Add({TEXT("Custom"), TEXT("custom"), TEXT("Use the render-scale slider for a custom resolution")});
		}
		if (Upscaler() != TEXT("fsr") && Upscaler() != TEXT("tsr")) R.Reason = TEXT("Select TSR or FSR first"); Add(R);
		R = {}; R.Label = TEXT("Frame generation"); R.Key = TEXT("DK_FRAME_GENERATION"); R.Value = On(TEXT("r.FidelityFX.FI.Enabled")) ? TEXT("fsr") : TEXT("off"); R.Choices = Choices(TEXT("Off=off|FSR=fsr|XeSS=xess"));
		if (!Writable(TEXT("r.FidelityFX.FI.Enabled")) || Upscaler() != TEXT("fsr")) R.Choices[1].Reason = TEXT("Requires the FSR frame-generation plugin and FSR upscaling"); R.Choices[2].Reason = TEXT("XeSS frame-generation integration not installed"); Add(R);
		R = {}; R.Label = TEXT("DLSS version"); R.Choices = Choices(TEXT("4.1=4.1|4.5=4.5")); R.Reason = GRHIVendorId == 0x10de ? TEXT("Version is supplied by the installed DLSS plugin") : TEXT("RTX required"); Add(R);
		for (const FGfxRow& G : GfxTable()) if (FString(G.Knob) == TEXT("DK_SHARPEN")) { R = {}; R.Label = TEXT("Sharpening"); R.Key = G.Knob; R.Cvar = G.Cvar; R.Value = GfxNow(G); R.Max = G.Max; Add(R); }
	}
	if (Group(TEXT("NEURAL RENDERING")))
	{
		FRow R; R.Label = TEXT("AMDNR / DLSS 5 (restart)"); R.Key = TEXT("DK_AMDNR"); R.Choices = Choices(TEXT("Off=0|On=1")); R.Value = AmdnrRequested() ? TEXT("1") : TEXT("0"); R.Hint = AmdnrState();
		if (!AmdnrInstalled()) R.Reason = TEXT("Install the matched AMDNR runtime/model package"); else if (GRHIVendorId != 0 && GRHIVendorId != 0x1002) R.Reason = TEXT("This lmxxf installation targets AMD Radeon GPUs"); else if (!Writable(FsrEnable)) R.Reason = TEXT("FSR input plugin must be loaded"); Add(R);
		R.Label = TEXT("AMDNR fast mode (restart)"); R.Key = TEXT("DK_AMDNR_FAST"); R.Value = AmdnrFastRequested() ? TEXT("1") : TEXT("0"); if (!AmdnrRequested() && R.Reason.IsEmpty()) R.Reason = TEXT("Enable AMDNR first"); Add(R);
	}
	auto Gfx = [](const FGfxRow& G)                                                 // one table row as a page row: every choice on the line, else a slider
	{
		FRow R; R.Label = G.Label; R.Key = G.Knob; R.Cvar = G.Cvar; R.Value = GfxNow(G); R.Min = G.Min; R.Max = G.Max;
		if (R.Key == TEXT("DK_FPS_LIMIT")) { R.Min = 0; R.Max = 240; R.Step = 1; }
		else if (R.Key == TEXT("DK_SHADOW_RES")) R.Reverse = true;
		else if (R.Key == TEXT("DK_SHADOW_DIST")) R.DisplayScale = 100;
		else if (R.Key == TEXT("DK_RENDER_SCALE"))
		{
			if (Upscaler() == TEXT("fsr") || Upscaler() == TEXT("dlss") || !KnobText(TEXT("DK_UPSCALE_QUALITY")).IsEmpty())
			{
				R.Reason = TEXT("Owned by upscaling quality"); if (Cvar(*R.Cvar)) R.Value = Cvar(*R.Cvar)->GetString();
				if (Upscaler() == TEXT("fsr") && Cvar(TEXT("r.FidelityFX.FSR.QualityMode"))) { const float Scales[] = {100, 66.67f, 58.82f, 50, 33.33f}; R.Value = FString::SanitizeFloat(Scales[FMath::Clamp(Cvar(TEXT("r.FidelityFX.FSR.QualityMode"))->GetInt(), 0, 4)]); } // FSR owns the view's input percentage, not the legacy screen-percentage CVar
			}
		}
		else if (G.Opts) R.Choices = Choices(G.Opts); else if (G.Min == 0 && G.Max == 1) R.Choices = Choices(TEXT("Off=0|On=1")); else if (G.Max - G.Min >= 3) R.Step = 1;
		return R;
	};
	for (const TCHAR* Name : {TEXT("Light"), TEXT("Shadows"), TEXT("Look"), TEXT("Detail"), TEXT("Frame rate")}) if (Group(*FString(Name).ToUpper()))   // the table's own groups, in its order
	{
		for (const FGfxRow& G : GfxTable()) if (FString(G.Group) == Name && FString(G.Knob) != TEXT("DK_SHARPEN")) Add(Gfx(G));   // Sharpen sits with the upscaler
		if (FString(Name) == TEXT("Look")) { FRow Fov; Fov.Label = TEXT("Camera field of view"); Fov.Key = TEXT("DK_CAMERA_FOV"); Fov.Value = Current(*Fov.Key, nullptr, TEXT("90")); Fov.Min = 60; Fov.Max = 120; Fov.Step = 1; Add(Fov); }
	}
	if (Group(TEXT("SKYRIM PREFS")))
	{
		TArray<FString> Keys; Ue5Prefs().GetKeys(Keys); Keys.Sort();
		for (const FString& K : Keys) { FRow R; R.Label = K; R.Value = FString::SanitizeFloat(Ue5Prefs()[K]); R.Reason = TEXT("Source preference - use the native Settings page where mapped"); Add(R); }
	}
	if (Group(TEXT("INI TWEAKS")))                                                  // tweaks.ini: one add line, then each tweak with its value and Remove
	{
		FRow A; A.Label = TEXT("Add tweak"); A.Tweak = -2; S.Rows.Add(A);
		for (int32 I = 0; I < Tweaks().Num(); ++I)
		{
			const FIniTweak& T = Tweaks()[I]; FRow R; R.Tweak = I; R.Value = T.Value; R.Label = (T.Section.IsEmpty() ? FString() : TEXT("[") + T.Section + TEXT("]  ")) + T.Key;
			R.Hint = IniRead().Contains(T.Key.ToLower()) ? TEXT("used") : TEXT("not read yet"); Add(R);
		}
	}
	S.Scroll = FMath::Clamp(S.Scroll, 0, FMath::Max(0, S.Rows.Num() - VisibleRows)); S.Selected = FMath::Clamp(S.Selected, 0, FMath::Max(0, S.Rows.Num() - 1));
}
void RefreshPackages()
{
	S.Packages.Reset(); IFileManager::Get().FindFiles(S.Packages, *(SettingsFolder() / TEXT("Modules/*")), true, false); S.Packages.Sort();
	S.Module = FMath::Clamp(S.Module, 0, FMath::Max(0, S.Packages.Num() - 1)); S.Dirty = true;
}
void ModuleAction(bool AddModule)
{
	const FString Folder = SettingsFolder() / TEXT("Modules"); IFileManager::Get().MakeDirectory(*Folder, true);
	if (AddModule)
	{
		TArray<FString> Files; IDesktopPlatform* Desktop = FDesktopPlatformModule::Get();
		if (!Desktop || !Desktop->OpenFileDialog(nullptr, TEXT("Add renderer module package (staged only; not executed)"), FPlatformProcess::UserDir(), TEXT(""), TEXT("Renderer packages (*.zip;*.dll)|*.zip;*.dll"), 0, Files) || Files.IsEmpty()) return;
		const FString Name = FPaths::GetCleanFilename(Files[0]), Target = Folder / Name;
		if (IFileManager::Get().FileExists(*Target)) S.Message = TEXT("That package is already staged");
		else S.Message = IFileManager::Get().Copy(*Target, *Files[0], false, true) == COPY_OK ? TEXT("Package added - renderer integration/restart required") : TEXT("Could not copy module package");
	}
	else if (S.Packages.IsValidIndex(S.Module))
	{
		const FString Name = FPaths::GetCleanFilename(S.Packages[S.Module]), Disabled = SettingsFolder() / TEXT("Disabled"); IFileManager::Get().MakeDirectory(*Disabled, true);
		FString Target = Disabled / Name; if (IFileManager::Get().FileExists(*Target)) Target += TEXT(".") + FDateTime::Now().ToString(TEXT("%Y%m%d%H%M%S"));
		S.Message = IFileManager::Get().Move(*Target, *(Folder / Name), false, true) ? TEXT("Package removed to Disabled/ - originals preserved") : TEXT("Could not remove module package");
	}
	else S.Message = TEXT("No module package selected");
	RefreshPackages();
}
uint16 Character(FSwf& Movie)
{
	for (int32 Id = 65000; Id > 1; --Id) if (!Movie.Defined(uint16(Id))) { S.Characters.Add(uint16(Id)); Movie.Others.Add(uint16(Id)); return uint16(Id); } return 0;
}
void Text(FSwfPlayer& M, float X, float Y, float Width, const FString& Value, int32 Size = 15, FColor Color = FColor(205, 205, 205))
{
	const uint16 Id = Character(*M.Swf); if (!Id) return;
	FSwf::FText T; T.Bounds = FBox2f(FVector2f(0, 0), FVector2f(Width * 20, (Size + 8) * 20)); T.Height = uint16(Size * 20); T.Color = Color; T.bHtml = true;
	T.Initial = FString::Printf(TEXT("<font face=\"$EverywhereMediumFont\" size=\"%d\" color=\"#%02X%02X%02X\">%s</font>"), Size, Color.R, Color.G, Color.B, *Escape(Value)); M.Swf->Texts.Add(Id, T);
	TSharedPtr<FSwf::FInst> I = MakeShared<FSwf::FInst>(); I->Char = Id; I->Text = T.Initial; I->M.Tx = X * 20; I->M.Ty = Y * 20; I->Parent = S.Overlay.Get(); I->bScriptMade = I->bMoved = true; S.Overlay->Kids.Add(I);
}
void Line(FSwfPlayer& M, float X, float Y, float X2, float Y2, FColor Color, float Width = 1)
{
	const uint16 Id = Character(*M.Swf); if (!Id) return; FSwf::FShape Shape; Shape.Bounds = FBox2f(FVector2f(FMath::Min(X, X2) * 20, FMath::Min(Y, Y2) * 20), FVector2f(FMath::Max(X, X2) * 20 + 20, FMath::Max(Y, Y2) * 20 + 20));
	Shape.Lines.Add({uint16(Width * 20), Color}); FSwf::FEdge E; E.From = {X * 20, Y * 20}; E.To = {X2 * 20, Y2 * 20}; E.Line = 1; Shape.Edges.Add(E); M.Swf->Shapes.Add(Id, Shape);
	TSharedPtr<FSwf::FInst> I = MakeShared<FSwf::FInst>(); I->Char = Id; I->Parent = S.Overlay.Get(); I->bScriptMade = I->bMoved = true; S.Overlay->Kids.Add(I);
}
void Hit(float X, float Y, float Width, float Height, const FString& Action, int32 Row = -1, int32 Choice = -1) { S.Hits.Add({FBox2f(FVector2f(X, Y), FVector2f(X + Width, Y + Height)), Row, Choice, Action}); }
void ClearOverlay(FSwfPlayer& M)
{
	if (S.Overlay) if (FSwf::FInst* Root = M.Find(TEXT(""))) Root->Kids.Remove(S.Overlay);
	for (uint16 Id : S.Characters) { M.Swf->Shapes.Remove(Id); M.Swf->Texts.Remove(Id); M.Swf->Others.Remove(Id); }
	S.Characters.Reset(); S.Overlay.Reset(); S.Hits.Reset();
}
bool SystemVisible(FSwfPlayer& M)
{
	FSwf::FInst* P = M.Find(PageClip.LeftChop(1)); if (!P) return false;
	for (; P; P = P->Parent) if (!P->bVisible || P->Cx.Mul[3] <= .01f) return false; return true;
}
void Draw(FSwfPlayer& M)
{
	ClearOverlay(M); FSwf::FInst* Root = M.Find(TEXT("")); if (!Root) return;
	S.Overlay = MakeShared<FSwf::FInst>(); S.Overlay->Name = TEXT("UE5SettingsOverlay"); S.Overlay->Depth = 900000; S.Overlay->Parent = Root; S.Overlay->bScriptMade = S.Overlay->bMoved = true; Root->Kids.Add(S.Overlay);
	// Work in the movie's 1280x720 design coordinates; native frame/corner artwork remains underneath.
	S.Overlay->M.A = M.Swf->Stage.GetSize().X / (1280 * 20); S.Overlay->M.D = M.Swf->Stage.GetSize().Y / (720 * 20); S.Overlay->M.Tx = M.Swf->Stage.Min.X; S.Overlay->M.Ty = M.Swf->Stage.Min.Y;
	for (int32 I = 0; I < S.Sidebar.Num(); ++I) { Text(M, 233, 147 + I * 29, 174, S.Sidebar[I].Key, 19, I == S.Side ? FColor::White : FColor(170, 170, 170)); Hit(226, 146 + I * 29, 181, 29, TEXT("side"), I); }
	if (!S.Open) { S.Dirty = false; M.bDirty = true; return; }
	Text(M, 437, 114, 400, TEXT("UE5 SETTINGS"), 23, FColor::White);
	if (RestartState() != RestartAtStart()) { Text(M, 965, 120, 130, TEXT("RESTART TO APPLY"), 15, FColor(235, 190, 90)); Hit(960, 116, 135, 26, TEXT("restart")); }   // only after a change that is read at start (INI tweaks, AMDNR)
	Text(M, 437, 147, 420, TEXT("Search: ") + S.Search + (S.SearchFocus ? TEXT("|") : TEXT("")), 15); Hit(435, 146, 650, 24, TEXT("search"));
	Text(M, 437, 174, 102, TEXT("Add module")); Hit(435, 173, 103, 24, TEXT("add"));
	Text(M, 551, 174, 116, TEXT("Remove module")); Hit(548, 173, 117, 24, TEXT("remove"));
	Text(M, 678, 174, 110, TEXT("Open folder")); Hit(675, 173, 110, 24, TEXT("folder"));
	const FString Package = S.Packages.IsValidIndex(S.Module) ? S.Packages[S.Module] : TEXT("No staged modules"); Text(M, 796, 174, 293, Package, 13); Hit(794, 173, 295, 24, TEXT("package"));
	Text(M, 437, 202, 70, TEXT("Preset"));
	const TCHAR* Names[] = {TEXT("Potato"), TEXT("Low"), TEXT("Medium"), TEXT("High"), TEXT("Ultra"), TEXT("Psycho"), TEXT("Custom")};
	int32 Preset = GfxPreset(); for (const FGfxRow& R : GfxTable()) if (SettingsOverrides().Contains(R.Knob) || (!SettingsOverrides().Contains(TEXT("DK_QUALITY")) && !KnobText(R.Knob).IsEmpty())) Preset = -1;
	float X = 505; for (int32 I = 0; I < 7; ++I) { const float W = I == 2 ? 90 : 80; Text(M, X, 202, W, Names[I], 15, (Preset == I || (I == 6 && Preset < 0)) ? FColor::White : FColor(150, 150, 150)); Hit(X, 201, W, 23, TEXT("preset"), I); X += W; }
	Line(M, 438, 229, 1090, 229, FColor(130, 130, 130));
	BuildRows();
	for (int32 N = S.Scroll; N < FMath::Min(S.Scroll + VisibleRows, S.Rows.Num()); ++N)
	{
		const FRow& R = S.Rows[N]; const float Y = 236 + (N - S.Scroll) * RowHeight;
		if (R.Header)
		{
			for (int32 I = 0; I < 5; ++I) if (R.Open) Line(M, 438 + I, Y + 9 + I, 448 - I, Y + 9 + I, FColor::White); else Line(M, 440 + I, Y + 6 + I, 440 + I, Y + 16 - I, FColor::White);   // fold mark: a small arrow, down = open
			Text(M, 454, Y, 630, R.Label, 16, FColor::White); Hit(435, Y, 650, RowHeight, TEXT("fold"), N); continue;
		}
		if (R.Tweak == -2)                                                           // the add line: a text field and ADD
		{
			Text(M, 452, Y, 85, R.Label, 14, N == S.Selected ? FColor::White : FColor(200, 200, 200)); Line(M, 540, Y + 20, 930, Y + 20, FColor(200, 200, 200));
			Text(M, 544, Y, 385, S.TweakFocus ? S.Tweak + TEXT("|") : S.Tweak.IsEmpty() ? FString(TEXT("[Section] key = value")) : S.Tweak, 14, S.TweakFocus || !S.Tweak.IsEmpty() ? FColor::White : FColor(120, 120, 120));
			Text(M, 1055, Y, 40, TEXT("ADD"), 14, FColor::White); Hit(540, Y, 395, RowHeight, TEXT("tweakbox"), N); Hit(1045, Y, 50, RowHeight, TEXT("tweakadd"), N); continue;
		}
		if (R.Tweak >= 0)                                                            // one tweak: its value (click to type), is it read, Remove
		{
			Text(M, 452, Y, 300, R.Label, 14, N == S.Selected ? FColor::White : FColor(200, 200, 200)); Text(M, 760, Y, 115, S.NumberFocus && N == S.Selected ? S.Number + TEXT("|") : R.Value, 14, FColor::White);
			Text(M, 880, Y, 110, R.Hint, 13, R.Hint == TEXT("used") ? FColor(160, 160, 160) : FColor(110, 110, 110)); Text(M, 1035, Y, 60, TEXT("Remove"), 14, FColor(160, 160, 160));
			Hit(450, Y, 300, RowHeight, TEXT("select"), N); Hit(755, Y, 120, RowHeight, TEXT("tweakvalue"), N); Hit(1030, Y, 65, RowHeight, TEXT("tweakremove"), N); continue;
		}
		const bool Enabled = R.Reason.IsEmpty(); const FColor Bright = N == S.Selected ? FColor::White : FColor(200, 200, 200), Grey(120, 120, 120);
		Text(M, 452, Y, 235, R.Label, 14, Enabled ? Bright : Grey); Hit(450, Y, 235, RowHeight, TEXT("select"), N);
		if (!R.Choices.IsEmpty())
		{
			const float Width = FMath::Min(100.f, 400.f / R.Choices.Num());
			for (int32 I = 0; I < R.Choices.Num(); ++I) { const FChoice& C = R.Choices[I]; const bool Active = C.Value == R.Value; Text(M, 690 + I * Width, Y, Width, C.Label, 14, Enabled && C.Reason.IsEmpty() ? (Active ? FColor::White : FColor(160, 160, 160)) : Grey); Hit(689 + I * Width, Y, Width, RowHeight, TEXT("choice"), N, I); }
		}
		else if (!R.Key.IsEmpty())
		{
			const float Value = FCString::Atof(*R.Value), Fraction = FMath::Clamp((Value - R.Min) / FMath::Max(.001f, R.Max - R.Min), 0.f, 1.f), T = R.Reverse ? 1 - Fraction : Fraction;
			Line(M, 699, Y + 13, 986, Y + 13, Grey); Line(M, 699, Y + 13, 699 + 287 * T, Y + 13, Enabled ? Bright : Grey, 2); Line(M, 699 + 287 * T, Y + 6, 699 + 287 * T, Y + 20, Enabled ? Bright : Grey, 2);
			FString V = R.Step >= 1 ? FString::FromInt(FMath::RoundToInt(Value)) : FString::Printf(TEXT("%.2f"), Value);
			if (R.Key == TEXT("DK_FPS_LIMIT")) V = Value <= 0 ? TEXT("Unlimited") : V + TEXT(" FPS"); if (R.Key == TEXT("DK_CAMERA_FOV")) V += TEXT(" deg");
			if (R.DisplayScale == 100) V = FString::FromInt(FMath::RoundToInt(Value * 100)) + TEXT("%"); if (R.Key == TEXT("DK_RENDER_SCALE")) V += TEXT("%");
			Text(M, 1000, Y, 95, S.NumberFocus && N == S.Selected ? S.Number + TEXT("|") : V, 14, Enabled ? Bright : Grey); Hit(690, Y, 300, RowHeight, TEXT("slider"), N); Hit(997, Y, 96, RowHeight, TEXT("number"), N);
		}
		else Text(M, 690, Y, 400, R.Value, 14, Grey);
	}
	if (S.Rows.Num() > VisibleRows) { const float Thumb = 270.f * VisibleRows / S.Rows.Num(), Top = 236 + (270 - Thumb) * S.Scroll / FMath::Max(1, S.Rows.Num() - VisibleRows); Line(M, 1102, 236, 1102, 506, FColor(85, 85, 85)); Line(M, 1102, Top, 1102, Top + Thumb, FColor(200, 200, 200), 2); Hit(1094, 236, 16, 270, TEXT("scrollbar")); }
	FString Help = S.Message; if (S.Rows.IsValidIndex(S.Selected) && !S.Rows[S.Selected].Reason.IsEmpty()) Help = S.Rows[S.Selected].Reason;
	else if (S.Rows.IsValidIndex(S.Selected) && !S.Rows[S.Selected].Hint.IsEmpty() && S.Rows[S.Selected].Tweak == -1) Help = S.Rows[S.Selected].Hint;
	else if (Help.IsEmpty() && S.Rows.IsValidIndex(S.Selected) && S.Rows[S.Selected].Tweak != -1) Help = TEXT("INI tweaks apply at the next start. They are saved in tweaks.ini; Skyrim's own INI files are never written.");
	if (Help.IsEmpty()) Help = TEXT("Drag sliders / arrow keys. Click a number to type. Wheel to scroll.");
	Text(M, 437, 516, 655, Help, 13); Text(M, 437, 543, 655, TEXT("Overrides: Mods/UE5Settings/    |    R Reset row    T Defaults    Esc Back"), 13);
	S.Dirty = false; M.bDirty = true;
}
void Close(FSwfPlayer& M)
{
	Flush(); S.Open = S.SearchFocus = S.NumberFocus = false; S.Drag = -1; S.Dirty = true;
	M.Focus(Page + TEXT("CategoryList_mc"));
}
void SelectSide(FSwfPlayer& M, int32 Index)
{
	if (!S.Sidebar.IsValidIndex(Index)) return; Flush(); S.Side = Index; S.Dirty = true;
	const int32 Original = S.Sidebar[Index].Value;
	if (Original < 0) { GraphicsKnobs(); S.Open = true; S.SearchFocus = S.NumberFocus = false; RefreshPackages(); return; }
	S.Open = false; M.PressListEntry(Page + TEXT("CategoryList"), Page + TEXT("onCategoryButtonPress"), Original);
}
void ValueAt(int32 Index, float Value)
{
	if (!S.Rows.IsValidIndex(Index)) return; const FRow R = S.Rows[Index]; if (!R.Reason.IsEmpty() || R.Key.IsEmpty()) { S.Message = R.Reason; S.Dirty = true; return; }
	if (!FMath::IsFinite(Value)) return;
	Value = FMath::Clamp(FMath::GridSnap(Value, R.Step), R.Min, R.Max);
	if (R.Key == TEXT("DK_FPS_LIMIT") && Value > 0 && Value < 30) Value = 30; // unlimited is 0; keep the menu responsive while dragging
	if (FMath::IsNearlyEqual(Value, FCString::Atof(*R.Value))) return;
	Change(R.Key, R.Step >= 1 ? FString::FromInt(FMath::RoundToInt(Value)) : FString::Printf(TEXT("%.2f"), Value));
}
void AddTweak()                                                                  // the add line's text -> a tweak: "[Section] key = value", the section optional; a key already there gets the new value
{
	FString T = S.Tweak.TrimStartAndEnd(), Section, K, V, Rest;
	if (T.StartsWith(TEXT("[")) && T.Split(TEXT("]"), &Section, &Rest)) { Section = Section.Mid(1).TrimStartAndEnd(); T = Rest.TrimStartAndEnd(); }
	if (!T.Split(TEXT("="), &K, &V) || K.TrimStartAndEnd().IsEmpty() || V.TrimStartAndEnd().IsEmpty()) { S.Message = TEXT("Type it as  [Section] key = value   (the section is optional)"); S.Dirty = true; return; }
	K.TrimStartAndEndInline(); V.TrimStartAndEndInline();
	if (FIniTweak* Old = Tweaks().FindByPredicate([&](const FIniTweak& X) { return X.Key.Equals(K, ESearchCase::IgnoreCase); })) { Old->Value = V; if (!Section.IsEmpty()) Old->Section = Section; }
	else Tweaks().Add({Section, K, V});
	S.Message = SaveTweaks() ? TEXT("Tweak saved in Mods/UE5Settings/tweaks.ini - it applies at the next start") : TEXT("Could not save tweaks.ini");
	S.Tweak.Reset(); S.TweakFocus = false; S.Dirty = true;
}
void Step(int32 Direction)
{
	if (!S.Rows.IsValidIndex(S.Selected)) return; const FRow R = S.Rows[S.Selected];
	if (R.Header) { if (Direction > 0) S.Folded.Remove(R.Label); else S.Folded.Add(R.Label); S.Dirty = true; return; }
	if (!R.Reason.IsEmpty()) { S.Message = R.Reason; S.Dirty = true; return; }
	if (R.Choices.IsEmpty()) { ValueAt(S.Selected, FCString::Atof(*R.Value) + Direction * R.Step * (R.Reverse ? -1 : 1)); return; }
	int32 At = -1; for (int32 I = 0; I < R.Choices.Num(); ++I) if (R.Choices[I].Value == R.Value) At = I;
	for (int32 I = 1; I <= R.Choices.Num(); ++I) { const FChoice C = R.Choices[(At + Direction * I + R.Choices.Num() * 2) % R.Choices.Num()]; if (C.Reason.IsEmpty() && !R.Key.IsEmpty()) { Change(R.Key, C.Value); break; } }
}
}

void Ue5MenuTick(FSwfPlayer& M, int32 Do)
{
	if (Do >= 0 && S.Movie.Pin() != M.Swf) Ue5MenuTick(M, -1);
	static TSet<FString> Kept = {TEXT("UPSCALING & FRAME GENERATION"), TEXT("NEURAL RENDERING"), TEXT("LIGHT"), TEXT("SHADOWS"), TEXT("LOOK"), TEXT("DETAIL"), TEXT("FRAME RATE"), TEXT("SKYRIM PREFS")};   // at first every group shows as one line (INI TWEAKS open); the folds are kept for the session
	if (Do < 0) { if (S.Movie.Pin() == M.Swf) ClearOverlay(M); Flush(); if (S.Movie.IsValid()) Kept = S.Folded; S = FSettingsPage(); S.Movie = M.Swf; S.Folded = Kept; return; }
	if (!SystemVisible(M)) { if (S.Overlay) { ClearOverlay(M); S.Dirty = true; } return; }
	const int32 State = FCString::Atoi(*M.Value(Page + TEXT("iCurrentState")));
	if (S.Sidebar.IsEmpty())
	{
		const int32 Count = FCString::Atoi(*M.Value(Page + TEXT("CategoryList.entryList.length"))); if (Count <= 0) return;
		for (int32 I = 0; I < Count; ++I)
		{
			FString Label = M.Value(Page + FString::Printf(TEXT("CategoryList.entryList.%d.text"), I)); if (const FString* Word = M.Words.Find(Label)) Label = *Word;
			S.Sidebar.Add({Label.ToUpper(), I});
			if (Label.Equals(TEXT("Settings"), ESearchCase::IgnoreCase) || Label.Equals(TEXT("$Settings"), ESearchCase::IgnoreCase)) S.Sidebar.Add({TEXT("UE5 SETTINGS"), -1});
		}
		if (!S.Sidebar.ContainsByPredicate([](const TPair<FString, int32>& P) { return P.Value < 0; })) S.Sidebar.Add({TEXT("UE5 SETTINGS"), -1});
		S.Side = 0; S.Dirty = true;
	}
	const bool Resume = SettingsResumeStep() == 2; if (Resume) SettingsResumeStep() = 3;   // after RESTART TO APPLY: straight back to this page
	if (Do == 2 || Resume) for (int32 I = 0; I < S.Sidebar.Num(); ++I) if (S.Sidebar[I].Value < 0) SelectSide(M, I);
	if (State != 0 && S.Open) Close(M);
	if (FSwf::FInst* Native = M.Find(PageClip + TEXT("CategoryList_mc"))) Native->bVisible = State != 0;
	if (State != 0) { if (S.Overlay) ClearOverlay(M); S.Dirty = true; return; }
	FString Sig = Upscaler() + FString::FromInt(S.Scroll) + S.Search + SettingsTweakLines();
	for (const FGfxRow& R : GfxTable()) Sig += TEXT("|") + GfxNow(R);
	for (const TCHAR* K : {TEXT("DK_CAMERA_FOV"), TEXT("DK_FSR_PROVIDER"), TEXT("DK_UPSCALE_QUALITY"), TEXT("DK_FRAME_GENERATION"), TEXT("DK_AMDNR"), TEXT("DK_AMDNR_FAST")}) Sig += TEXT("|") + KnobText(K);
	if (S.Signature != Sig) { S.Signature = Sig; S.Dirty = true; }
	if (S.Dirty || !S.Overlay) Draw(M);
}
bool Ue5MenuAsk(const FString&, TArray<TArray<TPair<FString, FSwfPlayer::FArg>>>&) { return false; } // the custom page has no duplicate movie option lists
bool Ue5MenuChange(FSwfPlayer&, int32 Id, double) { return Id >= 999; } // discard old UE5 movie IDs; native options keep their original path

bool Ue5MenuInput(FSwfPlayer& M, APlayerController* Pc, int32 Width, int32 Height)
{
	const FString PreviousFov = KnobText(TEXT("DK_CAMERA_FOV"));
	Ue5MenuTick(M, 0);
	if (!SystemVisible(M) || FCString::Atoi(*M.Value(Page + TEXT("iCurrentState"))) != 0 || S.Sidebar.IsEmpty()) return false;
	const bool Press = Pc->WasInputKeyJustPressed(EKeys::LeftMouseButton), Held = Pc->IsInputKeyDown(EKeys::LeftMouseButton), Release = Pc->WasInputKeyJustReleased(EKeys::LeftMouseButton);
	float MouseX = -1, MouseY = -1; Pc->GetMousePosition(MouseX, MouseY);
	const float Scale = FMath::Min(Width / 1280.f, Height / 720.f); const FVector2f Mouse((MouseX - (Width - 1280 * Scale) / 2) / Scale, (MouseY - (Height - 720 * Scale) / 2) / Scale);
	if ((Mouse.Y < 110 && (Press || Held || Release)) || (!S.SearchFocus && !S.NumberFocus && !S.TweakFocus && (Pc->WasInputKeyJustPressed(EKeys::Tab) || Pc->WasInputKeyJustPressed(EKeys::J)))) { Flush(); return false; } // keep the native Journal tabs and close binding reachable
	if (S.Open && Pc->WasInputKeyJustPressed(EKeys::Escape)) { if (S.NumberFocus || S.SearchFocus || S.TweakFocus) S.NumberFocus = S.SearchFocus = S.TweakFocus = false; else Close(M); S.Dirty = true; return true; }
	if (!S.Open && Pc->WasInputKeyJustPressed(EKeys::Escape)) return false;
	if (Press)
	{
		S.SearchFocus = S.NumberFocus = S.TweakFocus = false;
		for (const FHit& H : S.Hits) if (H.Box.IsInside(Mouse))
		{
			if (H.Action == TEXT("side")) { SelectSide(M, H.Row); break; }
			if (!S.Open) break;
			if (H.Action == TEXT("search")) S.SearchFocus = true;
			else if (H.Action == TEXT("restart")) { if (FApp::IsGame() || FParse::Param(FCommandLine::Get(), TEXT("game"))) { Flush(); GRestartAsked = true; } else S.Message = TEXT("Close the game and start it again to apply"); }
			else if (H.Action == TEXT("add")) ModuleAction(true);
			else if (H.Action == TEXT("remove")) ModuleAction(false);
			else if (H.Action == TEXT("folder")) { IFileManager::Get().MakeDirectory(*SettingsFolder(), true); FPlatformProcess::ExploreFolder(*SettingsFolder()); RefreshPackages(); }
			else if (H.Action == TEXT("package")) { if (S.Packages.Num()) S.Module = (S.Module + 1) % S.Packages.Num(); }
			else if (H.Action == TEXT("preset")) { if (H.Row < 6) GfxSetPreset(H.Row); else { for (const FGfxRow& R : GfxTable()) SettingsOverrides().Add(R.Knob, GfxNow(R)); Change(TEXT("DK_QUALITY"), {}); } }
			else if (H.Action == TEXT("scrollbar")) S.Scroll = FMath::RoundToInt(FMath::Clamp((Mouse.Y - 236) / 270, 0.f, 1.f) * FMath::Max(0, S.Rows.Num() - VisibleRows));
			else if (S.Rows.IsValidIndex(H.Row))
			{
				S.Selected = H.Row; const FRow R = S.Rows[H.Row];
				if (H.Action == TEXT("fold")) { if (S.Folded.Contains(R.Label)) S.Folded.Remove(R.Label); else S.Folded.Add(R.Label); }
				else if (H.Action == TEXT("tweakbox")) S.TweakFocus = true;
				else if (H.Action == TEXT("tweakadd")) AddTweak();
				else if (H.Action == TEXT("tweakremove") && Tweaks().IsValidIndex(R.Tweak)) { Tweaks().RemoveAt(R.Tweak); S.Message = SaveTweaks() ? TEXT("Tweak removed - it applies at the next start") : TEXT("Could not save tweaks.ini"); }
				else if (H.Action == TEXT("tweakvalue")) { S.NumberFocus = S.NumberFresh = true; S.Number = R.Value; }
				else if (!R.Reason.IsEmpty()) S.Message = R.Reason;
				else if (H.Action == TEXT("choice") && R.Choices.IsValidIndex(H.Choice)) { const FChoice C = R.Choices[H.Choice]; if (C.Reason.IsEmpty() && !R.Key.IsEmpty()) Change(R.Key, C.Value); else S.Message = C.Reason; }
				else if (H.Action == TEXT("slider")) S.Drag = H.Row;
				else if (H.Action == TEXT("number")) { S.NumberFocus = S.NumberFresh = true; S.Number = FString::SanitizeFloat(FCString::Atof(*R.Value) * R.DisplayScale); }
			}
			S.Dirty = true; break;
		}
	}
	if (S.Open && S.Drag >= 0 && Held && S.Rows.IsValidIndex(S.Drag)) { const FRow R = S.Rows[S.Drag]; const float T = FMath::Clamp((Mouse.X - 699) / 287, 0.f, 1.f); ValueAt(S.Drag, R.Min + (R.Reverse ? 1 - T : T) * (R.Max - R.Min)); }
	if (Release) { S.Drag = -1; Flush(); }
	if (S.Open && (Pc->WasInputKeyJustPressed(EKeys::MouseScrollUp) || Pc->WasInputKeyJustPressed(EKeys::MouseScrollDown))) { S.Scroll += Pc->WasInputKeyJustPressed(EKeys::MouseScrollUp) ? -3 : 3; S.Scroll = FMath::Clamp(S.Scroll, 0, FMath::Max(0, S.Rows.Num() - VisibleRows)); S.Dirty = true; }
	if (S.SearchFocus || S.NumberFocus || S.TweakFocus)
	{
		FString& Buffer = S.TweakFocus ? S.Tweak : S.SearchFocus ? S.Search : S.Number;
		if (S.TweakFocus)                                                          // the add line takes what an INI line needs: letters (Shift = capital), = . - _ [ ] and space
		{
			const bool Shift = Pc->IsInputKeyDown(EKeys::LeftShift) || Pc->IsInputKeyDown(EKeys::RightShift);
			for (TCHAR C = TEXT('A'); C <= TEXT('Z'); ++C) if (Pc->WasInputKeyJustPressed(FKey(FName(*FString::Chr(C))))) Buffer.AppendChar(Shift ? C : FChar::ToLower(C));
			const TPair<FKey, const TCHAR*> Marks[] = {{EKeys::Equals, TEXT("=")}, {EKeys::Period, TEXT(".")}, {EKeys::Hyphen, Shift ? TEXT("_") : TEXT("-")}, {EKeys::LeftBracket, TEXT("[")}, {EKeys::RightBracket, TEXT("]")}, {EKeys::SpaceBar, TEXT(" ")}};
			for (const TPair<FKey, const TCHAR*>& Mark : Marks) if (Pc->WasInputKeyJustPressed(Mark.Key)) Buffer += Mark.Value;
			if (Pc->WasInputKeyJustPressed(EKeys::Enter)) { AddTweak(); return true; }
		}
		else if (S.NumberFocus && S.Rows.IsValidIndex(S.Selected) && Tweaks().IsValidIndex(S.Rows[S.Selected].Tweak) && Pc->WasInputKeyJustPressed(EKeys::Enter))   // a tweak's new value
		{
			if (!Buffer.IsEmpty()) { Tweaks()[S.Rows[S.Selected].Tweak].Value = Buffer; S.Message = SaveTweaks() ? TEXT("Tweak saved - it applies at the next start") : TEXT("Could not save tweaks.ini"); }
			S.NumberFocus = false; S.Dirty = true; return true;
		}
		if (Pc->WasInputKeyJustPressed(EKeys::BackSpace)) { if (S.NumberFocus && S.NumberFresh) Buffer.Reset(); else if (!Buffer.IsEmpty()) Buffer.LeftChopInline(1); S.NumberFresh = false; }
		if (Pc->WasInputKeyJustPressed(EKeys::Enter)) { if (S.NumberFocus && Buffer.IsNumeric() && S.Rows.IsValidIndex(S.Selected)) ValueAt(S.Selected, FCString::Atof(*Buffer) / S.Rows[S.Selected].DisplayScale); S.SearchFocus = S.NumberFocus = false; Flush(); }
		for (TCHAR C = TEXT('A'); C <= TEXT('Z'); ++C) if (S.SearchFocus && Pc->WasInputKeyJustPressed(FKey(FName(*FString::Chr(C))))) Buffer.AppendChar(FChar::ToLower(C));
		static const FKey Digits[] = {EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine};
		auto Type = [&](TCHAR C) { if (S.NumberFocus && S.NumberFresh) Buffer.Reset(); S.NumberFresh = false; Buffer.AppendChar(C); };
		for (int32 I = 0; I < 10; ++I) if (Pc->WasInputKeyJustPressed(Digits[I])) Type(TCHAR(TEXT('0') + I));
		if (Pc->WasInputKeyJustPressed(EKeys::SpaceBar) && S.SearchFocus) Buffer += TEXT(" "); if (Pc->WasInputKeyJustPressed(EKeys::Period) && S.NumberFocus) Type(TEXT('.')); if (Pc->WasInputKeyJustPressed(EKeys::Hyphen) && S.NumberFocus && (Buffer.IsEmpty() || S.NumberFresh)) Type(TEXT('-'));
		if (Buffer.Len() > 64) Buffer.LeftInline(64); if (S.SearchFocus) S.Scroll = 0; S.Dirty = true;
	}
	else
	{
		const bool Up = Pc->WasInputKeyJustPressed(EKeys::Up) || Pc->WasInputKeyJustPressed(EKeys::W), Down = Pc->WasInputKeyJustPressed(EKeys::Down) || Pc->WasInputKeyJustPressed(EKeys::S);
		if (!S.Open) { if (Up || Down) { S.Side = (S.Side + (Down ? 1 : -1) + S.Sidebar.Num()) % S.Sidebar.Num(); S.Dirty = true; } if (Pc->WasInputKeyJustPressed(EKeys::Enter) || Pc->WasInputKeyJustPressed(EKeys::E)) SelectSide(M, S.Side); }
		else
		{
			if (Up || Down) { S.Selected = FMath::Clamp(S.Selected + (Down ? 1 : -1), 0, S.Rows.Num() - 1); if (S.Selected < S.Scroll) S.Scroll = S.Selected; if (S.Selected >= S.Scroll + VisibleRows) S.Scroll = S.Selected - VisibleRows + 1; S.Dirty = true; }
			const bool Left = Pc->IsInputKeyDown(EKeys::Left), Right = Pc->IsInputKeyDown(EKeys::Right);
			if ((Left || Right) && FPlatformTime::Seconds() - S.LastStep > .1) { Step(Right ? 1 : -1); S.LastStep = FPlatformTime::Seconds(); }
			if (Pc->WasInputKeyJustPressed(EKeys::Enter) && S.Rows.IsValidIndex(S.Selected) && S.Rows[S.Selected].Header) Step(S.Rows[S.Selected].Open ? -1 : 1);
			if (Pc->WasInputKeyJustPressed(EKeys::R) && S.Rows.IsValidIndex(S.Selected) && !S.Rows[S.Selected].Key.IsEmpty()) Change(S.Rows[S.Selected].Key, {});
			if (Pc->WasInputKeyJustPressed(EKeys::T)) { SettingsOverrides().Reset(); S.SaveDirty = S.Dirty = true; GraphicsKnobs(); S.Message = TEXT("Page overrides removed - source settings restored"); }
			if (Pc->IsInputKeyDown(EKeys::LeftControl) && Pc->WasInputKeyJustPressed(EKeys::F)) { S.SearchFocus = true; S.Dirty = true; }
			if (!Left && !Right && S.Drag < 0) Flush();
		}
	}
	if (PreviousFov != KnobText(TEXT("DK_CAMERA_FOV"))) if (ADovahCharacter* Character = Cast<ADovahCharacter>(Pc->GetPawn())) if (Character->Eye) Character->Eye->SetFieldOfView(SettingsFov(Character->Eye));
	Ue5MenuTick(M, 0); return true;
}

int32 CheckUe5Settings()
{
	int32 Errors = 0;
	auto TestTrue = [&](const TCHAR* Why, bool Passed) { if (!Passed) ++Errors; UE_LOG(LogDovahWorld, Display, TEXT("settings check %s: %s"), Passed ? TEXT("PASS") : TEXT("FAIL"), Why); };
	auto TestEqual = [&](const TCHAR* Why, const auto& A, const auto& B) { TestTrue(Why, A == B); };
	const FString InstalledIni = AmdnrFolder() / TEXT("OptiScaler.ini"); FString InstalledBefore; FFileHelper::LoadFileToString(InstalledBefore, *InstalledIni);
	// Exercise real CVars and the real save path in a disposable folder, never the player's overrides.
	const FString TestFolder = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("SettingsChecks") / FGuid::NewGuid().ToString());
	TGuardValue<FString> Scope(SettingsTestFolder, TestFolder);
	SettingsOverrides().Reset(); GraphicsKnobs();
	if (Cvar(TEXT("r.FidelityFX.FI.Enabled"))) TestEqual(TEXT("The project-local startup config keeps frame generation off by default"), Cvar(TEXT("r.FidelityFX.FI.Enabled"))->GetInt(), 0);
	IConsoleVariable* Sharp = Cvar(TEXT("r.Tonemapper.Sharpen")), *Fps = Cvar(TEXT("t.MaxFPS"));
	if (!Sharp || !Fps) { UE_LOG(LogDovahWorld, Error, TEXT("Required engine CVars missing")); return 1; }
	const float InitialSharp = Sharp->GetFloat(), InitialFps = Fps->GetFloat();
	SetKnob(TEXT("DK_SHARPEN"), TEXT("0.73")); GraphicsKnobs();
	TestTrue(TEXT("A saved override reaches the renderer"), FMath::IsNearlyEqual(Sharp->GetFloat(), .73f));
	FString Disk; FFileHelper::LoadFileToString(Disk, *(TestFolder / TEXT("overrides.txt")));
	TestTrue(TEXT("Override is saved inside its isolated folder"), Disk.Contains(TEXT("DK_SHARPEN 0.73")));
	SetKnob(TEXT("DK_SHARPEN"), TEXT("")); GraphicsKnobs();
	TestTrue(TEXT("Removing an override restores the inherited renderer value"), FMath::IsNearlyEqual(Sharp->GetFloat(), InitialSharp));
	const FSettingsPage Previous = S; S = FSettingsPage();
	FRow R; R.Label = TEXT("Frame rate limit"); R.Key = TEXT("DK_FPS_LIMIT"); R.Value = FString::SanitizeFloat(InitialFps); R.Min = 0; R.Max = 240; R.Step = 1; S.Rows.Add(R);
	ValueAt(0, 17); TestTrue(TEXT("Dragging cannot strand the UI below 30 FPS"), FMath::IsNearlyEqual(Fps->GetFloat(), 30.f));
	S.Rows[0].Value = Fps->GetString(); // next UI frame reads the effective value back
	ValueAt(0, 9999); TestTrue(TEXT("Numeric input is clamped to the supported range"), FMath::IsNearlyEqual(Fps->GetFloat(), 240.f));
	S.Rows[0].Value = Fps->GetString();
	ValueAt(0, 0); TestTrue(TEXT("Unlimited FPS is preserved as zero"), FMath::IsNearlyEqual(Fps->GetFloat(), 0.f));
	Change(TEXT("DK_FPS_LIMIT"), TEXT("")); TestTrue(TEXT("FPS reset restores the source value"), FMath::IsNearlyEqual(Fps->GetFloat(), InitialFps));
	Change(TEXT("DK_UPSCALER"), TEXT("tsr")); Change(TEXT("DK_RENDER_SCALE"), TEXT("85")); Change(TEXT("DK_UPSCALE_QUALITY"), TEXT("1"));
	TestTrue(TEXT("Quality owns render scale even with a manual scale override"), FMath::IsNearlyEqual(Cvar(TEXT("r.ScreenPercentage"))->GetFloat(), 66.67f, .02f));
	Change(TEXT("DK_UPSCALER"), TEXT(""));
	if (Upscaler() == TEXT("tsr")) TestTrue(TEXT("An inherited TSR selection also keeps quality in charge"), FMath::IsNearlyEqual(Cvar(TEXT("r.ScreenPercentage"))->GetFloat(), 66.67f, .02f));
	Change(TEXT("DK_UPSCALE_QUALITY"), TEXT("")); Change(TEXT("DK_RENDER_SCALE"), TEXT(""));
	TestTrue(TEXT("The installed FSR plugin registers its real runtime controls"), Writable(FsrEnable) && Writable(TEXT("r.FidelityFX.FSR.QualityMode")));
	if (Writable(FsrEnable))
	{
		Change(TEXT("DK_UPSCALER"), TEXT("fsr")); Change(TEXT("DK_UPSCALE_QUALITY"), TEXT("2"));
		TestEqual(TEXT("FSR is enabled from the page"), Cvar(FsrEnable)->GetInt(), 1);
		TestEqual(TEXT("FSR uses the required TSR anti-aliasing method"), Cvar(TEXT("r.AntiAliasingMethod"))->GetInt(), 4);
		TestEqual(TEXT("FSR temporal upsampling is enabled"), Cvar(TEXT("r.TemporalAA.Upsampling"))->GetInt(), 1);
		TestEqual(TEXT("FSR Balanced reaches the plugin"), Cvar(TEXT("r.FidelityFX.FSR.QualityMode"))->GetInt(), 2);
		BuildRows(); const FRow* Scale = S.Rows.FindByPredicate([](const FRow& Row) { return Row.Key == TEXT("DK_RENDER_SCALE"); });
		TestTrue(TEXT("FSR render percentage reflects its quality mode"), Scale && FMath::IsNearlyEqual(FCString::Atof(*Scale->Value), 58.82f, .02f));
		Change(TEXT("DK_FSR_PROVIDER"), TEXT("3")); TestEqual(TEXT("FSR 3.1 fallback selection reaches the plugin"), Cvar(TEXT("r.FidelityFX.FSR.RequestProvider"))->GetInt(), 3);
		Change(TEXT("DK_FSR_PROVIDER"), TEXT("0")); TestEqual(TEXT("FSR 4.1 automatic provider selection reaches the plugin"), Cvar(TEXT("r.FidelityFX.FSR.RequestProvider"))->GetInt(), 0);
		Change(TEXT("DK_FRAME_GENERATION"), TEXT("fsr")); TestEqual(TEXT("FSR frame generation can be enabled"), Cvar(TEXT("r.FidelityFX.FI.Enabled"))->GetInt(), 1);
		Change(TEXT("DK_FRAME_GENERATION"), TEXT("off")); TestEqual(TEXT("FSR frame generation can be disabled"), Cvar(TEXT("r.FidelityFX.FI.Enabled"))->GetInt(), 0);
		for (const TCHAR* Key : {TEXT("DK_FRAME_GENERATION"), TEXT("DK_FSR_PROVIDER"), TEXT("DK_UPSCALE_QUALITY"), TEXT("DK_UPSCALER")}) Change(Key, TEXT(""));
	}
	if (!Writable(FsrEnable))
	{
		const FString Backend = Upscaler(); Change(TEXT("DK_UPSCALER"), TEXT("fsr"));
		TestEqual(TEXT("An unavailable FSR backend leaves the working renderer enabled"), Upscaler(), Backend);
		Change(TEXT("DK_UPSCALER"), TEXT(""));
	}
	UCameraComponent* Eye = NewObject<UCameraComponent>(); Eye->FieldOfView = 82;
	TestEqual(TEXT("FOV inherits the camera"), SettingsFov(Eye), 82.f);
	Change(TEXT("DK_CAMERA_FOV"), TEXT("110")); TestEqual(TEXT("FOV override reaches the camera reader"), SettingsFov(Eye), 110.f);
	Change(TEXT("DK_CAMERA_FOV"), TEXT("")); TestEqual(TEXT("FOV reset inherits the camera again"), SettingsFov(Eye), 82.f);
	BuildRows();
	TestTrue(TEXT("The menu contains FSR and native graphics without duplicate stepper lists"), S.Rows.ContainsByPredicate([](const FRow& Row) { return Row.Key == TEXT("DK_UPSCALER"); }));
	const FString ModDir = AmdnrFolder(), ModIni = ModDir / TEXT("OptiScaler.ini"); IFileManager::Get().MakeDirectory(*ModDir, true);
	FFileHelper::SaveStringToFile(TEXT("[DlssNr]\nEnabled=false\nAmdLmxxfFastMode=true\n[Other]\nPreserve=unchanged\n"), *ModIni);
	Change(TEXT("DK_AMDNR"), TEXT("1")); Change(TEXT("DK_AMDNR_FAST"), TEXT("0")); Flush();
	FConfigFile NextLaunch; NextLaunch.Read(ModIni); FString Value;
	NextLaunch.GetString(TEXT("DlssNr"), TEXT("Enabled"), Value); TestEqual(TEXT("AMDNR On saves to the isolated working INI"), Value, FString(TEXT("true")));
	NextLaunch.GetString(TEXT("DlssNr"), TEXT("AmdLmxxfFastMode"), Value); TestEqual(TEXT("AMDNR fast mode saves to the isolated working INI"), Value, FString(TEXT("false")));
	NextLaunch.GetString(TEXT("Other"), TEXT("Preserve"), Value); TestEqual(TEXT("Unrelated mod settings survive a page edit"), Value, FString(TEXT("unchanged")));
	BuildRows(); const FRow* NrRow = S.Rows.FindByPredicate([](const FRow& Row) { return Row.Key == TEXT("DK_AMDNR"); });
	TestTrue(TEXT("AMDNR startup changes are explicitly marked restart required"), NrRow && NrRow->Label.Contains(TEXT("restart")));
	TestTrue(TEXT("Headless checks never load AMDNR hooks"), !On(TEXT("dk.AMDNR.Loaded")));
	Change(TEXT("DK_AMDNR"), TEXT("0")); Change(TEXT("DK_AMDNR_FAST"), TEXT("")); Change(TEXT("DK_UPSCALER"), TEXT(""));
	FString InstalledAfter; FFileHelper::LoadFileToString(InstalledAfter, *InstalledIni); TestEqual(TEXT("The real installed mod INI is untouched by these checks"), InstalledAfter, InstalledBefore);
	IFileManager::Get().Delete(*ModIni, false, true); IFileManager::Get().DeleteDirectory(*ModDir, false, false);
	IFileManager::Get().DeleteDirectory(*(TestFolder / TEXT("AMDNR")), false, false);
	const TMap<FString, FString> Legacy = LiveKnobs(); LiveKnobs().Add(TEXT("DK_LUMEN"), TEXT("0"));
	GfxSetPreset(3); GraphicsKnobs();
	TestEqual(TEXT("A user-selected preset wins over old debug-file quality overrides"), Cvar(TEXT("sg.GlobalIlluminationQuality"))->GetInt(), 3);
	SettingsOverrides().Reset(); LiveKnobs() = Legacy; GraphicsKnobs();
	S.SaveDirty = false; S = Previous;
	IFileManager::Get().Delete(*(TestFolder / TEXT("overrides.txt")), false, true);
	IFileManager::Get().DeleteDirectory(*TestFolder, false, false); // only our now-empty GUID directory
	UE_LOG(LogDovahWorld, Display, TEXT("UE5 settings checks: %s (%d errors)"), Errors ? TEXT("FAIL") : TEXT("PASS"), Errors);
	return Errors ? 1 : 0;
}
