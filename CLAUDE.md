<!-- SPDX-FileCopyrightText: 2026 the DovahKin authors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# DovaSins-Skyrim: Skyrim script and animation readers (Unreal 5 C++)

Readers that run Skyrim SE scripts and animations inside Unreal Engine 5, from the player's own game files.
No game content is in this repo: every script, record, model and animation is read from the player's install at run time.
Not made by or connected to Bethesda, ZeniMax, Microsoft, Havok or Epic Games. Their names are trademarks of their owners.

## Parts

| Folder | What | Builds alone? |
|---|---|---|
| `havok/` | `HavokFile`: Skyrim SE `.hkx` reader (skeletons, spline animations, ragdolls, root motion) and a behaviour graph runner (state machines, blenders, clips, modifiers, paired animations). | Yes: Unreal Core only. `FHkClasses::FromExe` reads Havok class tables from the player's own `SkyrimSE.exe` at run time; without it only `Load`, `Skeleton` and `Animation` work. |
| `script-vm/` | `PexFile`: `.pex` reader and writer, the Papyrus VM, the quest runner and the scripts-to-Blueprints maker (editor only). `DovahNatives`: the one table of script commands, plus the game rules they use and the condition functions. `DovahScriptHost`: runs scripts as Blueprints. | No. Needs the esm reader `GameFiles.h`, the `UDovahScript` class (`DovahWorld.h`), and editor modules UnrealEd + BlueprintGraph. `DovahNatives.h` is generated (see below). |

All code is Unreal C++ (FString, TArray, TMap, UE_LOG), not plain C++.
Tools named in some comments (`DumpRefs`, the condition function list) are part of DovahKin and not in this repo.

## Where things are

- `PexFile.h`: `FPex` (the file), `FPapObj` / `FPapVal` (values), `FPapVM` (the runner), then `FQuestRun` (quests) and the `PapNatives` function list.
- `PexFile.cpp`: read / write / dump at the top; scripts to Blueprints (`#if WITH_EDITOR`); the VM; the quest runner at the end.
- `DovahScriptHost`: `FBlueprintHost` runs made Blueprints; the `UDovahScript::Pap*` helpers the made graphs call.
- `DovahNatives.cpp`: small helpers; actor values; perks; magic effects; weapon hits; crime, trade and crafting rules; levels, items, globals, calendar; **the table `Entries[]`**; lookup + `Run`; `AskCondition` (condition functions); Blueprint glue at the end.
- `HavokFile.h`: `FHkClasses` (class layouts), `FHavok` (one file), `FHkAnimData`, `FHkBehavior` (+ `FRun` per actor, `FDrive` inputs).
- `HavokFile.cpp`: spline decode; load, skeleton, ragdoll, animation; class tables + layout check; read-by-name helpers; `FHkBehavior::Load` (`ReadMod`, `Build`); `Visit` + `Tick`; `RunMod`; expression maths; `Send` (events, transitions); `Drive`; paired clips; `FHkAnimData`.

## Main entry points

- Read a script: `FPex P; P.Load(Bytes, Error)`; `P.Save` gives the same bytes back; `P.Dump()` prints it.
- Run scripts: fill `FPapVM::Scripts`, set `VM.Native` and `VM.TypeOf`, then `Bind`, `SetProp`, `Call` / `Event`, and `Tick(Dt)` every frame.
- Run quests: `FQuestRun::Init`, `Start(quest)`, `SetStage`, `StoryEvent`, `Tick(Dt)`. Set `World` (the game side) and `AskWorld`.
- Call a native from C++: `PapNatives::Run(R, "script.function", Self, Args, Ret, Wait)`.
- Havok: `FHkClasses::FromExe(exe)` once; `FHavok::Load`, `Skeleton`, `Animation`, `Ragdoll`; `FHkBehavior::Load(project, ReadFn, Classes)`, then per actor `Start`, each frame `Drive` + `Tick`, and `Event(Run, "name")`.

## How to add things

**A native (script command)**
- One row in `Entries[]`: `{TEXT("script.function,other.name"), NATIVE { ... return true; }}`. Names lower case; several names may share one body.
- In a body: `R` = the runner, `Self` = the object, `Arg(Args, k)` = argument k, write the answer to `Ret`, return `true`.
- Return `false` = "not built"; it is counted in `VM.Missing`. Never fake an answer.
- A command the drawn world must do goes to `World(R, ...)`. A native that makes the script wait sets `Wait` and is added to `IsLatent`.
- `DovahNatives.h` is generated (one Blueprint wrapper per native the game's own `.pex` files declare). Never edit it by hand. Adding a table row needs no header change.
- A condition function: one `case <number>:` in `AskCondition`. Numbers come from xEdit; mark new ones "unproven" until checked.

**A Havok class**
- No layout code: members are read by name (`B.Num / Str / Ref / Refs / Items / Nums / Sub / Floats`).
- New generator: a branch in `Build`. New modifier: its name in `Runs` and a branch in `RunMod` (phase 0 on, 1 each tick, 2 off).
- Anything read but not run is counted in `Notes`, never skipped silently.

## Rules of the code

- **Game exe: names and strings only.** How the engine behaves comes from docs or from measuring the real game, never from taking the exe's code apart.
- **Ship no game content.** Check reports and game data stay out of git. The one generated file kept is `DovahNatives.h` (function and parameter names only).
- **Mods work automatically:** general readers for a whole file kind, never code for one object.
- Every game number carries its source at the end of the line (UESP, CK wiki, xEdit, OpenSky note). The words used:
  - **proven**: the number's name matched xEdit's.
  - **unproven**: typed from a source, not checked yet.
  - **unchecked**: not yet measured in the real game.
  - **shortcut:** a known simplification and what it costs.
- Missing things are counted and logged once, never guessed. No exceptions: failure = `bool` plus an error text, or a counter.
- No private notes in comments: no dates, no "user said", no job or ticket numbers, no local paths. History lives in git. (The one date kept is inside the `MakerVersion` string in `PexFile.cpp`: the code uses it.)
- Unreal naming (`F` structs, `U` objects, `E` enums, `b` bools). Dense style on purpose (short names, long lines): match it, do not reformat.
- A file stays under about 3,000 lines; split by job, not into many small files.
- Loops over chains always have a cap.

## Test switches (env vars)

Read once at start. Most are `=0` to go back to an older rule, for A/B tests:
`DK_ABILITIES` `DK_ACT_CAP` `DK_ALIAS_CREATE` `DK_ALIAS_FORCE` `DK_ALIAS_OPTIONAL` `DK_BASE_SCRIPTS` `DK_BLEND_RULES` `DK_BP_FRAMES` `DK_CALENDAR` `DK_CLOCK_GLOBALS` `DK_CYCLIC_HOLD` `DK_EFFECT_CONDS` `DK_GAME_SINGLE_SLOT` `DK_ITEM_NOTICE` `DK_LOC_ALIAS` `DK_MAGIC_WORLD` `DK_OPEN_ZERO` `DK_PAP_LOCK` `DK_PAP_STEP` `DK_REF_ONINIT` `DK_SCRIPTS` (`bp` / `vm`) `DK_SM_INTERVALS` `DK_SM_RULES` `DK_SURVIVAL` `DK_VENDOR_RULES` `DK_WARD_CAP`.
`DK_MADE_ITEMS` and `DK_RESTART` are named in comments but read by files not in this repo.

## Credits

Facts and notes used; no code copied unless said.

- **OpenSky** (github.com/jjgroenendijk/opensky, Apache-2.0): its design notes were the rule book for the Papyrus VM limits and scheduler, actor values, perks, magic effects, inventory, barter, vendors, training, speech checks, crafting, story manager, quest state and the behaviour-graph runtime. The C++ here was written fresh.
- **xEdit / TES5Edit** (github.com/TES5Edit/TES5Edit, MPL-2.0): record layouts, flag bits, enum numbers, condition function and perk entry point numbers, and the actor value name table (taken over as is).
- **UESP** (uesp.net, CC BY-SA 2.5): the `.pex` format and opcode table, record format pages, and game-rule pages (Speech, Alchemy, Enchanting, Smithing, Souls, Calendar).
- **Creation Kit wiki** (ck.uesp.net): what each Papyrus function and event does; a few short quotes.
- **Caprica** (github.com/Orvid/Caprica, MIT): the opcode list was checked against it.
- **hkxpack** (MIT): Havok hk2010 class layouts, as a check.
- **Mudcrab** (github.com/Mudcrab-Team/mudcrab, GPL-3.0): its Havok and `.pex` readers were read side by side as a check; nothing copied.
- **SKSE**: names of the script functions it adds (no SKSE code).
- **Unreal Engine 5** (Epic Games, Unreal Engine EULA): engine API only; no engine source included.

## Licence

GPL-3.0-or-later (full text in `LICENSE`). Every file starts with two REUSE lines (`SPDX-FileCopyrightText`, `SPDX-License-Identifier`); a new file gets the same two lines.
Code taken from another project keeps that project's own SPDX lines and goes in the credits above.
