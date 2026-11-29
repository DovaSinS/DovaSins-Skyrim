// Load the external AMDNR runtime before RHI creation, only in this project's standalone game.
#include "Modules/ModuleManager.h"
#include "HAL/IConsoleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

DEFINE_LOG_CATEGORY_STATIC(LogRendererBridge, Log, All);
static TAutoConsoleVariable<int32> Loaded(TEXT("dk.AMDNR.Loaded"), 0, TEXT("AMDNR library loaded in this game process; not proof of GPU inference."), ECVF_ReadOnly);
static TAutoConsoleVariable<int32> AtStart(TEXT("dk.AMDNR.EnabledAtStart"), 0, TEXT("Neural rendering requested at process startup."), ECVF_ReadOnly);
static TAutoConsoleVariable<int32> FastAtStart(TEXT("dk.AMDNR.FastAtStart"), 0, TEXT("AMDNR fast mode applied at startup."), ECVF_ReadOnly);

class FRendererBridgeModule : public IModuleInterface
{
    void* Runtime = nullptr;
    virtual void StartupModule() override
    {
        // Commandlets and editor/Blueprint editing must not inject graphics hooks.
        if (IsRunningCommandlet() || (!FApp::IsGame() && !FParse::Param(FCommandLine::Get(), TEXT("game")))) return;
        const FString Folder = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Mods/UE5Settings"));
        TArray<FString> Lines; FFileHelper::LoadFileToStringArray(Lines, *(Folder / TEXT("overrides.txt")));
        TMap<FString, FString> Own;
        for (FString L : Lines) { L.TrimStartAndEndInline(); FString K, V; if (!L.StartsWith(TEXT("#")) && L.Split(TEXT(" "), &K, &V)) Own.Add(K, V.TrimStartAndEnd()); }
        if (Own.FindRef(TEXT("DK_AMDNR")) != TEXT("1")) return;
        const FString Dir = Folder / TEXT("AMDNR/0.3.5.6"), Dll = Dir / TEXT("OptiScaler.dll"), Ini = Dir / TEXT("OptiScaler.ini");
        if (!FPaths::FileExists(Dll) || !FPaths::FileExists(Dir / TEXT("LmxxfNrRuntime.dll")) || !FPaths::FileExists(Dir / TEXT("LmxxfNrRuntime.pak")))
        {
            UE_LOG(LogRendererBridge, Error, TEXT("AMDNR requested, but the matched runtime/model set is missing from %s"), *Dir); return;
        }
        FConfigFile Config;
        Config.Read(Ini);
        if (Config.IsEmpty()) { UE_LOG(LogRendererBridge, Error, TEXT("Could not read the project-local AMDNR config: %s"), *Ini); return; }
        const bool Fast = Own.FindRef(TEXT("DK_AMDNR_FAST")) != TEXT("0");
        const FString Fsr = Folder / TEXT("Plugins/FSR/Binaries/Win64");
        if (!FPaths::FileExists(Fsr / TEXT("amd_fidelityfx_loader_dx12.dll")) || !FPaths::FileExists(Fsr / TEXT("amd_fidelityfx_upscaler_dx12.dll")))
        {
            UE_LOG(LogRendererBridge, Error, TEXT("AMDNR requested, but its project-local FSR input libraries are missing")); return;
        }
        Config.SetString(TEXT("DlssNr"), TEXT("Enabled"), TEXT("true"));
        Config.SetString(TEXT("DlssNr"), TEXT("NrBackend"), TEXT("lmxxf"));
        Config.SetString(TEXT("DlssNr"), TEXT("AmdLmxxfFastMode"), Fast ? TEXT("true") : TEXT("false"));
        Config.SetString(TEXT("Libraries"), TEXT("OptiDllPath"), *(Dir / TEXT("OptiScaler")));
        Config.SetString(TEXT("Libraries"), TEXT("FfxDx12Path"), *(Fsr / TEXT("amd_fidelityfx_loader_dx12.dll")));
        Config.SetString(TEXT("Libraries"), TEXT("FfxDx12SRPath"), *(Fsr / TEXT("amd_fidelityfx_upscaler_dx12.dll")));
        Config.SetString(TEXT("Libraries"), TEXT("FfxDx12FGPath"), *(Fsr / TEXT("amd_fidelityfx_framegeneration_dx12.dll")));
        Config.SetString(TEXT("Log"), TEXT("LogFileName"), *(Dir / TEXT("OptiScaler.log")));
        // Write only the working mod copy; never the downloaded package, shared engine, or Skyrim preferences.
        const FString Temp = Ini + TEXT(".tmp");
        if (!Config.Write(Temp) || !IFileManager::Get().Move(*Ini, *Temp, true, true)) { UE_LOG(LogRendererBridge, Error, TEXT("AMDNR startup config could not be saved")); return; }
        FPlatformProcess::PushDllDirectory(*Dir);
        Runtime = FPlatformProcess::GetDllHandle(*Dll);
        FPlatformProcess::PopDllDirectory(*Dir);
        if (!Runtime) { UE_LOG(LogRendererBridge, Error, TEXT("AMDNR library failed to load: %s"), *Dll); return; }
        Loaded->Set(1, ECVF_SetByCode); AtStart->Set(1, ECVF_SetByCode); FastAtStart->Set(Fast ? 1 : 0, ECVF_SetByCode);
        UE_LOG(LogRendererBridge, Display, TEXT("AMDNR 0.3.5.6 loaded from project folder; lmxxf fast mode %s. GPU inference awaits the first rendered game frame."), Fast ? TEXT("on") : TEXT("off"));
        // Keep the external library loaded until process exit: unloading live D3D hooks is unsafe.
    }
};
IMPLEMENT_MODULE(FRendererBridgeModule, RendererBridge)
