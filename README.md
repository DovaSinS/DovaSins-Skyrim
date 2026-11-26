<!-- SPDX-FileCopyrightText: 2026 the DovahKin authors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# DovaSins-Skyrim

Readers that run Skyrim SE scripts and animations inside Unreal Engine 5, from the player's own game files.
Part of the DovahKin project (Skyrim SE played in Unreal 5).

| Folder | What |
|---|---|
| `havok/` | `.hkx` reader (skeletons, animations, ragdolls) and behaviour graph runner. Builds with Unreal Core alone. |
| `script-vm/` | Papyrus `.pex` reader, script VM, quest runner, scripts-to-Blueprints maker, and the table of script commands. |

- **No game content is included.** You need your own copy of the game; everything is read from it at run time.
- **Script part not standalone yet:** it needs the rest of DovahKin (its game-file reader). See `CLAUDE.md` for what each file needs.
- Not made by or connected to Bethesda, ZeniMax, Microsoft, Havok or Epic Games. Their names are trademarks of their owners.

How the code is laid out, how to add commands, the code rules and the full credits list: [`CLAUDE.md`](CLAUDE.md).

Licence: GPL-3.0-or-later ([`LICENSE`](LICENSE)).
