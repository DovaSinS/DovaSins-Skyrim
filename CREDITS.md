# Credits: other people's work DovahKin reads or learns from

Most sources below are named in the code comments where they are used; the few that are not say so in the last column. Reference clones sat in a local folder on the dev PC and are not in this repo. Licence texts that must travel with borrowed code are in [NOTICE.md](NOTICE.md).

## Code and data projects

| Source | Licence | What we use | Where the code names it |
|---|---|---|---|
| [NifSkope](https://github.com/niftools/nifskope) (commit `3a85ac55`, 2018-02-22) | BSD-3 (text in NOTICE.md) | Billboard turn and `bhkNiTriStripsShape` scale: code used and edited. | `NifFile`, `DovahWorld` |
| [Community Shaders / Open Shaders](https://github.com/doodlum/skyrim-community-shaders) `package/Shaders` only (commit `dd2677fc`, 2026-08-25) | MIT for `package/Shaders` (text in NOTICE.md); rest is GPL-3 | Shader maths (`Lighting.hlsl`, `Water.hlsl`): point-light falloff, vertex fog, specular highlight, water Fresnel and shallow/deep colours. Their C++ was read as a description only, never copied. | `DovahLooks`, `DovahWorldBuild` |
| [xEdit / TES5Edit](https://github.com/TES5Edit/TES5Edit) (`Core/wbDefinitionsTES5.pas`, `wbDefinitionsCommon.pas`, `wbLOD.pas`; commit `03d51496`, 2026-11-07) and BSArch | MPL-2.0 (see NOTICE.md) | Record field names and layouts written fresh in C++; LOD file layouts (`wbLOD.pas`: tree `.lst` / `.btt`); a few enum name tables taken as is (`gdActorValueEnum`, `wbFormTypeEnum`, LIGH flags, WTHR colours, IMGS DNAM sky/blur names). BSArch checked archive layouts; our own `xedit\export_*.pas` scripts export test data via xEdit. | `GameFiles`, `GameFilesRecords`, `DovahNatives`, `DovahWorldBuild`, `PexFile`, `DumpRefs`, most world files |
| [OpenSky](https://github.com/jjgroenendijk/opensky) (commits `2421bd2b3`, `1d86490f`, 2026-11-08/11) | Apache-2.0 | Game rules and file-format notes (~150 docs) and a few source argument orders (menu bridge types, perk subjects), written fresh in C++ with no code copied. Some rules came from OpenSky's own exe reading ("OpenSky's reading" / "clean-room exe read"). | most files (`Dovah*`, `GameFiles`, `NifFile`, `HavokFile`, `PexFile`, `SwfFile`, `Procedures`) |
| [NifTools nif.xml](https://github.com/niftools/nifxml) | GPL-3.0 | Read as a file-format reference only: NIF block layouts and enum names (facts about the files). No code and no files copied; nothing of nif.xml is in this repo. | `NifFile`, `DovahFx`, `DovahWorld`, `DumpRefs` |
| [hkxpack](https://github.com/dexesttp/hkxpack) (commit `659f1f03`, 2020-11-11) | MIT | Havok class layouts (`hk2010` class XML) and packfile checks. | used for `HavokFile` (not named in the code) |
| [Caprica](https://github.com/Orvid/Caprica) (commit `e4dee086`, 2024-06-14) | MIT | Papyrus opcodes / `.pex` writer reference (opcode list cross-checked against Caprica). | used for `PexFile` (not named in the code) |
| CommonLibSSE-NG | MIT | Names and enum values only (no formulas). | used for a few world files (not named in the code) |
| PyFFI `tri.xml` (via OpenSky's `tri.md`) | BSD-3 | FaceGen TRI file layout read; no code copied. | `DovahActors` (`ReadTri`) |
| FFmpeg `libavformat/xwma.c` | LGPL-2.1-or-later | One constant read (stand-in WMAUDIO2 codec data for xWMA); no code copied. | `DovahFx` (`DecodeXwma`) |
| [OpenMW](https://openmw.org) (read online) | GPL-3 | Rules read online, no code copied: NIF hidden/marker flags, 3x3 matrix row order, root-transform and editor-marker skip rules, and sound values (via OpenSky). | `NifFile`, `DovahFx` |
| PyNifly (BadDogSkyrim) | GPL-3 | Havok quality-type enum values and skeleton box reads as a reference; no code copied. | `NifFile` |
| [Mudcrab](https://github.com/Mudcrab-Team/mudcrab) (`8e9a8759`, 2026-11-06) and forks (eclepso, MacLove13, BimingtonBill, Ggargur, awarebayes, aivv73, 4cecoder, makiavell, realfakenerd, zimokernel) | GPL-3.0-or-later (forks: GPL-3.0 or Apache-2.0) | Read on GitHub for design ideas only (no code copied): the load-order rule (base masters + `Skyrim.ccc` load before `Plugins.txt`) from `esm/load_order.rs` + `plugins_txt.rs`, written fresh. | used for `GameFiles` (`FGameData::Load`; not named in the code) |
| Mod Organizer 2 | GPL-3 | Read for mod-list / profile layout ideas (description only). | (not named in code) |
| DynDOLOD (by sheson) | closed tool | Idea of tree LOD as two crossed planes only; no files or code used. | `DovahWorldBuild` |
| Scaleform / GFx / CLIK | proprietary | Component names only, for menu behaviour learned from OpenSky notes and the game's movies. | `SwfFile` |

## Docs, specs and test tools

| Source | What it gave | Where the code names it |
|---|---|---|
| UESP (uesp.net, CC BY-SA 2.5) | "Mod File Format", "Archive File Format", "VMAD Field", "Form ID" (engine FormIDs under `0x800`), Papyrus pages, leveled lists, conditions; facts and short quotes only. | `GameFiles`, `PexFile`, `Dovah*`, `DumpRefs` |
| Creation Kit wiki (ck.uesp.net, CC BY-SA 2.5) & `.psc` script sources | Papyrus functions, events, AI package rules, reference light offsets, activation rules; `.psc` sources read for function names and signatures only. | `DovahNatives`, `DovahWorld`, `DovahPlayer`, `Dovah*`, `PexFile`, `DumpRefs` |
| The Elder Scrolls wiki (elderscrolls.fandom.com, CC BY-SA), via OpenSky | Fast-travel time table, used only to fit travel speed. | `DovahHud` |
| SKSE64 | Papyrus function names and signatures (API), plus test runtime for DevBench (not shipped). | `DovahNatives` |
| Adobe SWF File Format Spec (v10) & ActionScript 2.0 Reference | SWF layout, AS2 actions, and key constants; spec read, no code. | `SwfFile` |
| ECMA-262 (ECMAScript standard) | AS2 type conversions and comparisons (sections 9.1, 9.8.1, 11.6.1, 11.9.3); spec read, no code. | `SwfFile` |
| Microsoft xWMA / XAudio2 docs | xWMA (RIFF) file layout and voice line length. | `DovahFx`, `DovahQuests` |
| LZ4 Frame Format Description | LZ4 frame layout (spec read; block decoding uses Unreal's built-in decoder). | `GameFiles` |
| Walter et al. 2007 ("Microfacet Models for Refraction") & Brian Karis ("Specular BRDF Reference") | Blinn-Phong power to GGX roughness match `alpha = sqrt(2 / (n + 2))`. | `DovahWorldBuild` (`FillMesh`) |
| Epic Unreal Engine docs, C++ & shaders (`DynamicLightingCommon.ush`, etc., Unreal Engine EULA) | Unreal classes, default values, cvars, and falloff curves cited for reference; no engine code is in this repo. | `DovahWorld*`, `DovahHud`, `DovahLooks`, `DovahActors`, `DovahSky`, `PexFile`, `DovahTests` |
| DevBench 1.32.0 by alandtse (GPL-3.0; test tool only, not in this repo) | SKSE plugin used locally to measure the running game ("measured" / "devbench" lines). | world files, `DumpRefs` |
| Address Library for SKSE Plugins & CrashLogger (not in this repo) | Runtime test dependencies for running DevBench and reading test crashes. | (none) |

## Game files and exe

- **The player's own `SkyrimSE.exe` (read at runtime, never stored or shipped):** `FHkClasses::FromExe` in `HavokFile.cpp` recovers the Havok class table (class names, parents, sizes, member offsets, and enum layouts) at runtime by scanning the player's own executable. A small number of Havok enum numbers (`(exe enum)`), menu function names, a menu model path, ini setting names, and skeleton/behaviour paths are also referenced by name in `HavokFile`, `DovahPlayer`, `DovahActors`, `DumpRefs`, `DovahWorld.h`, `DovahWorldBuild`, and `DovahHud`.
- **The game's data files (archives, plugins, models, textures, menus, scripts):** Read at runtime from the player's own copy; none are in this repo.

## Optional renderer add-ons (not in this repo)

- **AMD FSR Unreal plugin 4.1.2** (made for UE 5.8): https://gpuopen.com/learn/ue-fsr/ , under AMD's own licence (see the plugin's files). The author changed it on the dev PC so it builds on UE 5.9. Those changed files hold Epic engine code, so the plugin is not in this repo: you download and install it yourself (see `Mods/UE5Settings/README.md`).
- **AMDNR / OptiScaler 0.3.5.6**: https://github.com/3zwr1/AMD-NR---OptiScaler/releases/tag/Alpha0.3.5.6 , GPL-3.0, with its lmxxf runtime and model file (no stated licence). Used unchanged on the dev PC; not in this repo and not shared. DovahKin only uses its setting names and the order it loads its files in (read from its release files); none of its code is copied here.
- **Our bridge** (`Mods/UE5Settings/Plugins/RendererBridge`) loads AMDNR only if you installed it and turned it on (`DK_AMDNR 1` in `overrides.txt`), at game start, on your own PC. It writes only the add-on's working settings file. Nothing of AMDNR is in this repo or shipped.
