# Project-local renderer integration

FSR and AMDNR are NOT in this repo: they are other people's downloads that you install yourself (this folder's `.gitignore` keeps them out). The settings page and the bootstrap plugin (`Plugins/RendererBridge`) are ours.

FSR 4.1.2 (UE 5.8), if you install it, goes in `Plugins/FSR`. The page's FSR enable, quality, automatic/latest provider or 3.1 fallback, and frame-generation controls use the plugin's real console variables. TSR and temporal upsampling are enabled when FSR is selected. Frame generation starts off; the page can enable it. No optional engine patch is needed.

AMDNR **0.3.5.6** and its matched **lmxxf DLL/model pak**, if you install them, go in `AMDNR/0.3.5.6`. This complete release supports recent AMD cards; use it unchanged, with its matched lmxxf pair. `OptiScaler.original.ini` is the untouched release INI; `OptiScaler.ini` is this project's working copy.

On the page, expand **Neural Rendering**, choose **AMDNR On**, and select fast mode if wanted. These choices are explicitly **next-launch / restart-required** settings. The bootstrap plugin loads AMDNR before RHI creation on the next standalone game launch and routes its FFX libraries to the project-local FSR plugin. AMDNR automatically selects FSR as its renderer input. Its own frame-generation wrapper is disabled so the native FSR plugin owns frame generation. The external mod has no supported public live-configuration ABI; the page does not pretend that writing its INI toggles an already-running hook.

The bootstrap never injects AMDNR during editor/Blueprint work or commandlets. `dk.AMDNR.Loaded`, `dk.AMDNR.EnabledAtStart`, and `dk.AMDNR.FastAtStart` describe the current standalone process. A loaded DLL does not prove successful GPU inference; check `AMDNR/0.3.5.6/OptiScaler.log` and the runtime's diagnostics after a game run.

Preferences remain in `overrides.txt` and `preferences.txt` in this folder. To disable AMDNR after a failed launch, change/add `DK_AMDNR 0` in `overrides.txt` before launching again. Do not put a proxy DLL next to the shared UnrealEditor.exe. Native DLSS remains an RTX feature; AMDNR is a separate neural-rendering mod.

Sources: [AMD FSR](https://gpuopen.com/learn/ue-fsr/), [AMDNR release](https://github.com/3zwr1/AMD-NR---OptiScaler/releases/tag/Alpha0.3.5.6). The GitHub-published SHA256 of the AMDNR archive is `e7ffc09696f1a4e06d26dc0c228d15a9c74a0e56e3d24be6a130a0f5e49968d8`.

Check: `UnrealEditor-Cmd.exe DovahKin.uproject -run=DumpRefs -SettingsCheck -nullrhi -unattended`. The check uses a disposable configuration folder, leaves the real mod INI untouched, and never loads AMDNR's graphics hooks. GPU output and speed need a real game run.

Loading AMDNR is opt-in and at your own risk. Never share a built game bundled with AMDNR / OptiScaler: it is GPL-3 with no Unreal permission, so the two may only be combined on your own PC.
