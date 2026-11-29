// Readers for Bethesda game files: archives (.bsa) and plugins (.esm/.esp/.esl), plus the game -> Unreal transform.
// Formats: UESP "Skyrim Mod:Archive File Format" and "Skyrim Mod:Mod File Format"; checked against BSArch and xEdit.
#pragma once
#include "CoreMinimal.h"

// One .bsa archive (Skyrim LE v104 = zlib, SE v105 = LZ4 frames).
struct FBsa
{
	bool Open(const FString& InPath);
	bool Read(const FString& Name, TArray<uint8>& Out) const;    // Name: lower case, backslashes, e.g. meshes\clutter\x.nif
	TArray<FString> Names;
	uint32 Version = 0;
	bool OpenFolder(const FString& Data);                      // loose files under Data\<folder>\ (a mod's own files), each read from disk
	bool bFolder = false;
	FString Path;                                              // the archive file (or the Data folder)

private:
	struct FEntry { uint32 Offset = 0, Size = 0; bool bCompressed = false; };
	TMap<FString, FEntry> Files;
	uint32 Flags = 0;
};

// One placed object (REFR) as the game sees it: the last plugin in the load order that has it wins.
struct FRef
{
	uint32 FileForm = 0;          // FormID as written in the winning plugin (what xEdit shows)
	uint32 Form = 0, Base = 0, Cell = 0, Parent = 0, Door = 0;   // load-order FormIDs
	uint32 Flags = 0, ParentFlags = 0;
	float Pos[3] = {}, Rot[3] = {};   // game units, radians (as in the file)
	float Scale = 1.f;
	float Radius = 0; uint32 Emit = 0;   // placed light: XRDS radius (0 = the base's), XEMI emittance (LIGH or REGN, load order); checked by DumpRefs -Weather
	float DoorPos[3] = {}, DoorRot[3] = {};   // XTEL: where the door sends you and which way you face (game units, radians)
	float Prim[3] = {}; uint32 PrimType = 0;   // XPRM primitive: half sizes (game units; xEdit shows them x 2), type (0 = none)
	TArray<TPair<uint32, uint32>> Links;      // XLKR linked refs: (keyword, ref), keyword 0 = none (checked: DumpRefs -Packages)
	TArray<uint32> RefTypes;                  // XLRT location ref types (LCRT, load order): quest aliases "Location Alias Reference" find it by them
	uint32 Owner = 0; int32 OwnerRank = 0;    // XOWN owner (NPC_ or FACT, load order), XRNK faction rank (xEdit wbOwnership)
	int32 Count = 0;                          // XCNT item count on a placed item (0 = not set)
	bool bOpenByDefault = false;              // ONAM "Open by Default" (a door that starts open; xEdit REFR)
	TArray<uint8> Vmad; int32 Plugin = -1;    // its scripts (VMAD bytes, read by GameFiles::RefScripts) and the plugin that placed it
	uint32 Horse = 0;                         // XHOR: the horse this actor sits on when placed (MQ101: Hadvar, Tullius)
	bool bLocked = false; uint8 LockLevel = 0, LockFlags = 0; uint32 LockKey = 0;   // XLOC (UESP: level, 3 unused, key, flags; checked: DumpRefs -Packages)
	// Layouts below follow xEdit's REFR definitions in wbDefinitionsTES5.pas (TES5Edit, MPL-2.0), written fresh, no xEdit file copied; checked against the game's files (DumpRefs).
	float Lig[4] = {}; bool bLig = false;     // XLIG Light Data: FOV 90+/-, Fade 1.35+/-, End Distance Cap, Shadow Depth Bias (the placed light's own)
	bool bParentActivateOnly = false;         // XAPD
	TArray<TPair<uint32, float>> ActivateParents;   // XAPR: (ref, delay s): this ref is activated when one of these is
	struct FPatrol { float Idle = 0; bool bScript = false; uint32 IdleAnim = 0, TopicType = 0, Topic = 0; };   // XPRD idle time, XPPA script marker, INAM idle, PDTO (type 0 topic DIAL / 1 subtype, data)
	TArray<FPatrol> Patrol;
	uint32 TeleportMsg = 0, LocRef = 0, Zone = 0; int32 LevelMod = -1;   // XTNM (MESG), XLRL (LCRT / LCTN), XEZN (ECZN), XLCM (0 easy .. 3 very hard; -1 none)
	bool bMapMarker = false; uint8 MapFlags = 0, MapType = 0; TArray<uint8> MapName;   // XMRK map marker: FNAM flags (UESP: 1 visible, 2 can travel to; unproven), TNAM type (u8), FULL bytes (FGameData::Text; strings load late)
	TArray<FVector4f> Wcu;                    // XWCU water currents: 16-byte vectors as stored (OpenSky water-physics.md: 3 or 4 per current, kind = 3rd vector's W as int32); XWCN = count (not kept)
};

// A record's alternate textures (MODS / MO2S..MO5S / DMDS, xEdit wbAlternateTexture): the part named Shape (3D Name, 3D Index)
// gets the texture set's textures instead of its own. Tex: TXST TX00..TX07 as "textures\...".
struct FAltTexture { FString Shape; int32 Index = -1; uint32 Txst = 0; TArray<FString> Tex; };

// DEST / DSTD / DMDL / DSTF (xEdit wbDEST): health, stages with their damage model.
struct FDestructible
{
	int32 Health = 0; uint8 Count = 0; bool bVats = false;
	struct FStage { uint8 HealthPct = 0, Index = 0, ModelStage = 0, Flags = 0; int32 SelfDps = 0, DebrisCount = 0; uint32 Explosion = 0, Debris = 0; FString Model; TArray<FAltTexture> Alt; };
	TArray<FStage> Stages;
};

// FURN: WBDT workbench, FNPR markers, MNAM seats on (bits 0-23; absent = all), FNAM flags (0x02 Ignored By Sandbox), per marker
// (ENAM index) NAM0 entry sides off (second uint16) and FNMK keyword (UESP FURN; OpenSky furniture.md). FNMK load order when G is given.
// Layout proven: xEdit wbDefinitionsTES5.pas FURN (FNAM u16, MNAM u32 Sit 0-23, ENAM u32, NAM0 2 unknown + u16 disabled points, FNMK KYWD).
struct FFurniture { uint8 Bench = 0; int8 Skill = -1; TArray<TPair<uint16, uint16>> Markers; uint32 Seats = ~0u; uint16 FFlags = 0; TMap<int32, uint16> EntryOff; TMap<int32, uint32> SeatKeyword; };
// FACT (xEdit wbDefinitionsTES5 FACT): DATA flags (0x40 Track Crime, 0x80 / 0x100 / 0x200 / 0x400 / 0x2000 / 0x10000 ignore murder /
// assault / stealing / trespass / pickpocket / werewolf, 0x800 Do Not Report Crimes Against Members, 0x1000 Use Defaults), CRVA
// crime values (u8 arrest, u8 attack on sight, u16 murder, assault, trespass, pickpocket, unknown, float steal mult, u16 escape,
// werewolf; optional from the multiplier on), XNAM relations (faction or race, load order; reaction 0 neutral 1 enemy 2 ally 3 friend).
struct FFaction { uint32 Flags = 0; bool bCrva = false, bArrest = false, bAttackOnSight = false; uint16 Murder = 0, Assault = 0, Trespass = 0, Pickpocket = 0, Escape = 0, Werewolf = 0; float StealMult = 1.f; TArray<TPair<uint32, uint8>> Relations; uint32 Jail = 0, Stolen = 0; };

// CELL: acoustic space (XCAS ASPC), music (XCMO MUSC), sky / weather region (XCCM REGN), lock list (XILL), encounter zone (XEZN): load order.
struct FCellExtra { uint32 Acoustic = 0, Music = 0, SkyRegion = 0, LockList = 0, Zone = 0; };

// One condition (CTDA, 32 bytes, UESP layout; checked against xEdit by DumpRefs -Packages, names in the log it prints).
struct FCondition
{
	uint8 Op = 0;                    // top 3 bits: compare (UESP: 0 ==, 1 !=, 2 >, 3 >=, 4 <, 5 <=); low bits: 1 OR with the next, 4 Value is a GLOB
	float Value = 0; uint32 ValueId = 0;
	uint16 Func = 0;
	uint32 P1 = 0, P2 = 0, RawP1 = 0, RawP2 = 0;   // P1/P2: as load-order FormIDs (same as Raw for small numbers)
	uint32 RunOn = 0, Ref = 0;       // RunOn: who it asks (names: DumpRefs -Packages); Ref: the ref when RunOn says Reference
	int32 P3 = -1;
	FString S1, S2;                  // CIS1 / CIS2 text parameters
};

// A CTDA list, the one rule for AI, quests and dialogue (CK wiki "Conditions"; OpenSky conditions.md): OR joins a condition
// with the next, so OR binds tighter than AND; an empty list is true; equal is exact. Ask: the function's value (bKnown false =
// not run: counts false). Glob: a global's live value (false = no such global: the condition fails, it does not test 0).
inline bool PassConditions(const TArray<FCondition>& Cs, TFunctionRef<float(const FCondition&, bool&)> Ask, TFunctionRef<bool(uint32, float&)> Glob)
{
	bool bAll = true, bGroup = false, bInGroup = false;
	for (const FCondition& C : Cs)
	{
		bool bKnown = false; const float V = Ask(C, bKnown);
		float W = C.Value; const bool bHave = bKnown && (!(C.Op & 4) || Glob(C.ValueId, W));
		bool b = false;
		if (bHave) switch (C.Op >> 5) { case 0: b = V == W; break; case 1: b = V != W; break; case 2: b = V > W; break; case 3: b = V >= W; break; case 4: b = V < W; break; case 5: b = V <= W; break; default: break; }
		bGroup |= b; bInGroup = true;
		if (!(C.Op & 1)) { bAll &= bGroup; bGroup = false; bInGroup = false; }
	}
	if (bInGroup) bAll &= bGroup;
	return bAll;
}

// IDLE (xEdit wbDefinitionsTES5, via OpenSky formats/idle.md): conditions, behavior file, event, ANAM parent + previous sibling (load order, null 0), DATA.
struct FIdle { FString Edid, Behavior, Event; uint32 Parent = 0, Prev = 0; TArray<FCondition> Conds; uint8 LoopMin = 0, LoopMax = 0, Flags = 0, Group = 0; uint16 Replay = 0; };
// IDLM: IDLF flags (0x01 in sequence, 0x04 do once, 0x10 ignored by sandbox), IDLT timer (s), IDLA idles (load order). Proven: xEdit wbIdleAnimation.
struct FIdleMarker { uint8 Flags = 0; float Timer = 0; TArray<uint32> Idles; };

// One AI package (PACK, UESP layout; the values below checked against xEdit by DumpRefs -Packages).
struct FPackage
{
	FString Edid;
	uint32 Flags = 0; uint8 Type = 0, Interrupt = 0, Speed = 0; uint16 InterruptFlags = 0;          // PKDT
	int8 Month = -1, Dow = -1, Hour = -1, Minute = -1; uint8 Date = 0; int32 Duration = 0;          // PSDT (Duration minutes)
	TArray<FCondition> Conds;
	uint32 InputCount = 0, Template = 0, Version = 0;                                              // PKCU (Template: load-order FormID)
	struct FInput { FString Type; TArray<uint8> Value; bool bLoc = false, bTarget = false; int32 Kind = -1; uint32 Raw = 0, Id = 0; int32 Num = 0; };
	TArray<FInput> Inputs;           // ANAM type + CNAM value, or PLDT (Kind = location type, Id, Num = radius) / PTDA (Kind = target type, Id, Num = count)
	TArray<int8> Index;              // UNAM: each input's index in the template's list
	uint8 Marker = 0;                // XNAM
	struct FBranch { FString Type, Proc; TArray<FCondition> Conds; int32 CondCount = 0, Children = -1; uint32 RootFlags = 0, Flags = 0; bool bRoot = false, bFlags = false; TArray<uint8> Inputs; };
	TArray<FBranch> Tree;            // procedure tree, depth-first; a branch with Children >= 0 (PRCB) holds the next Children branches
	struct FName { int8 Index = 0; FString Name; uint32 Flags = 0; bool bFlags = false; };
	TArray<FName> Names;             // a template's inputs: index, name, flags
};

// One sound record (UESP layouts; every value checked against xEdit by DumpRefs -Sounds). A placed SOUN plays its SNDR:
// one of its wav files (ANAM, under sound\), at the SNCT category's volume, falling off by the SOPM output model.
struct FSound
{
	FString Sig;
	uint32 Descriptor = 0;                                       // SOUN SDSC: its SNDR
	uint32 Type = 0, Category = 0, Alternate = 0, Output = 0;    // SNDR CNAM (descriptor type), GNAM (SNCT), SNAM, ONAM (SOPM)
	TArray<FString> Files;                                       // SNDR ANAM, as written (a file, or a folder ending in \)
	TArray<FCondition> Conds;                                    // SNDR CTDA
	uint8 Values[4] = {}; bool bValues = false;                  // SNDR LNAM: [1] = looping (names: DumpRefs -Sounds "names" lines)
	int8 FreqShift = 0, FreqVariance = 0; uint8 Priority = 0, DbVariance = 0; uint16 Attenuation = 0;   // SNDR BNAM (attenuation: dB x 100)
	uint32 Flags = 0, Parent = 0; uint16 Volume = 0, MenuVolume = 0; bool bMenu = false;                // SNCT FNAM, PNAM, VNAM, UNAM (volumes / 65535)
	uint8 OutFlags = 0, Reverb = 0; bool bNam1 = false; uint32 OutType = 0; float MinDist = 0, MaxDist = 0; uint8 Curve[5] = {}; bool bCurve = false;   // SOPM NAM1, MNAM, ANAM
};

struct FRecordInfo
{
	FString Sig, Edid, Model; uint32 Flags = 0;
	uint32 World = 0;          // CELL: its world (0 = interior); INFO: its topic (DIAL, load order)
	uint32 Sound = 0;          // MSTT / ACTI / LIGH SNAM: its looping sound (SNDR, load order; checked by DumpRefs -Sounds)
	TArray<uint8> Raw;         // whole record data (subrecords), every record: read with GameFiles::ForSub. FormIDs made load-order only for LIGH, LTEX, TXST, CELL, WRLD, ADDN, GRAS, LGTM, LCTN + actor records (with FLST) (GameFiles::ActorSig); others file-relative: FGameData::Global(Plugin, Id)
	int32 Plugin = -1;         // load-order index of the plugin this (winning) record came from
};

// One navmesh (NAVM NVNM, layout read off xEdit's view of the player's game files): the walkable triangles of one cell.
struct FNavmesh
{
	uint32 Cell = 0, World = 0, Version = 0;      // load-order FormIDs; World 0 = interior (Cell from the record, not the grid)
	FIntPoint Grid = FIntPoint(0, 0);
	TArray<FVector3f> Verts;                      // game units
	struct FTri { uint16 V[3] = {}; int16 E[3] = {}; uint16 Flags = 0, Cover = 0; };   // E: neighbour triangle per edge (v0-v1, v1-v2, v2-v0), -1 none; an edge-link index when its Flags bit is set
	struct FLink { uint32 Type = 0, Mesh = 0; uint16 Tri = 0; };   // to a triangle of another navmesh (or a ledge in this one)
	struct FDoor { uint16 Tri = 0; uint32 Type = 0, Ref = 0; };    // triangle in front of a door ref
	TArray<FTri> Tris; TArray<FLink> Links; TArray<FDoor> Doors;
	int32 GridBytes = 0;                          // NavMeshGrid (the game's lookup grid), not read
};

struct FGameData
{
	// DataDir holds the plugins; Order is the load order (plugins.txt names, no '*').
	bool Load(const FString& DataDir, const TArray<FString>& Order, FString& Error);
	TMap<uint32, FRecordInfo> Records;    // every record (winning), except REFR/ACHR (Refs), NAVM (Navmesh), LAND (Land)
	TMap<uint32, FRef> Refs;              // winning REFRs, deleted ones included (flag 0x20)
	TMap<uint32, TArray<uint8>> Land;     // CELL FormID -> its LAND record data (heights, colours, texture layers)
	TMap<uint32, FNavmesh> Navmesh;       // NAVM FormID -> its triangles (winning)
	TMap<uint32, FPackage> Packages;      // PACK FormID -> the package (winning)
	TMap<uint32, FSound> Sounds;          // SOUN / SNDR / SNCT / SOPM FormID -> its sound values (winning)
	TMap<uint32, TArray<TPair<uint32, float>>> ActivateChildren;   // activate parent ref -> refs it activates (their XAPR), with the delay (s)
	TSet<uint32> LargeRefs;               // WRLD RNAM large references (REFR FormIDs, load order), joined over every plugin's copy of every world
	int32 NavmeshBad = 0;                // NVNM that did not read to its end
	bool bCountFields = false;            // set before Load: fill FieldCount (DumpRefs -Fields)
	TMap<FString, int64> FieldCount;      // "RECD SUBR" -> subrecords of that kind in every record of every plugin (overrides too)
	TArray<FString> Plugins;
	TArray<FString> RegularPlugins, LightPlugins;   // by load-order index (FormID top byte; light: FE + 12 bits)
	FString PluginOf(uint32 Form) const;            // the plugin a load-order FormID comes from
	struct FFile { bool bLight = false, bLocalized = false; int32 Index = 0; TArray<int32> Masters; };   // per plugin (load order): its masters as load-order indices; bLocalized: text is string ids
	TArray<FFile> Files;
	static constexpr int32 MadePlugin = -2;    // FRecordInfo::Plugin of a made item (brewed potion, made enchantment: PapNatives::MakeForm): its FormIDs are load order already
	uint32 Global(int32 Plugin, uint32 Id) const;   // a FormID as written in Plugin's file -> load-order FormID (0: master missing)
	mutable TMap<uint32, TArray<FIntVector>> ScriptEntries;   // leveled list AddForm by scripts: (level, FormID, count) per LVLI / LVLN / LVSP
	TMap<uint64, FString> Strings;                  // (plugin << 32 | id) -> text, from GameFiles::LoadStrings
	FString Text(int32 Plugin, const uint8* P, int32 L) const;   // a text field (FULL, NAM1 ...): its string id in a localized plugin, else the text itself
};

// Papyrus scripts on a record (VMAD, UESP "VMAD Field"): scripts with their property values; quest / scene / info fragments.
struct FScriptProp
{
	FString Name; uint8 Type = 0, Status = 1;        // Type: 1 object, 2 string, 3 int, 4 float, 5 bool, 11-15 arrays of those
	struct FValue { uint32 Form = 0; int32 Alias = -1; FString S; int32 I = 0; float F = 0; };   // object: Form (load order) + Alias (-1 none)
	TArray<FValue> Values;                           // one value, or the array's items
};
struct FScriptRef { FString Name; uint8 Status = 0; TArray<FScriptProp> Props; };
struct FFragment { int32 Stage = -1, Log = 0, Phase = -1; uint8 Unknown = 0; FString Script, Function; };   // quest: Stage + Log entry; scene: Phase (-1 begin/end); info: begin/end
struct FRecordScripts
{
	int16 Version = 0, ObjFormat = 0; TArray<FScriptRef> Scripts;
	FString FragmentFile;                            // QF_ / SF_ / TIF_ script holding the fragments
	uint8 FragFlags = 0;                             // scene / info: 1 begin, 2 end
	TArray<FFragment> Fragments;                     // quest stages, scene begin / end / phases, info begin / end
	struct FAliasScripts { uint32 Quest = 0; int32 Alias = -1; int16 Version = 0, ObjFormat = 0; TArray<FScriptRef> Scripts; };
	TArray<FAliasScripts> Aliases;                   // quest only: scripts on its aliases
	bool bRead = false, bAll = false, bFragments = false;   // bAll: read to the end of VMAD; bFragments: it has a fragment part
};

// QUST (UESP layout). Stages hold log entries; objectives hold targets; aliases (ALST ref / ALLS location) end at ALED.
struct FQuest
{
	FString Edid, Name, Filter, Event;
	uint8 Flags = 0, Flags2 = 0, Priority = 0, Unknown = 0; int32 Unknown2 = 0; uint32 Type = 0;   // DNAM
	TArray<uint32> TextGlobals;                      // QTGL
	TArray<FCondition> DialogueConds, EventConds;    // CTDA before / after NEXT
	struct FLog { uint8 Flags = 0; TArray<FCondition> Conds; FString Text; uint32 Next = 0; };
	struct FStage { int16 Index = 0; uint8 Flags = 0; int8 Unknown = 0; TArray<FLog> Logs; };
	TArray<FStage> Stages;
	struct FTarget { int32 Alias = 0, Flags = 0; TArray<FCondition> Conds; };
	struct FObjective { int16 Index = 0; int32 Flags = 0; FString Text; TArray<FTarget> Targets; };
	TArray<FObjective> Objectives;
	int32 NextAlias = 0;                             // ANAM
	struct FAlias
	{
		bool bLocation = false; uint32 Id = 0; FString Name; uint32 Flags = 0; int32 Forced = -1;
		TMap<FString, uint32> Fill;                  // how it fills, by subrecord: ALFR forced ref, ALUA unique actor, ALCO + ALCA + ALCL create, ALEQ + ALEA external, ALFE + ALFD from event, ALFL location,
		                                             // ALFA + ALRT / KNAM location alias ref, ALNA + ALNT near alias (FormIDs load order; others raw)
		TArray<FCondition> Conds; TArray<uint32> Keywords; TArray<TPair<uint32, uint32>> Items;
		uint32 Spectator = 0, Observe = 0, Guard = 0, Combat = 0, DisplayName = 0, VoiceTypes = 0;   // SPOR OCOR GWOR ECOR ALDN VTCK
		TArray<uint32> Spells, Factions, Packages;   // ALSP ALFC ALPC
	};
	TArray<FAlias> Aliases;
	FRecordScripts Scripts;
};

// SMBN / SMQN / SMEN story-manager node (OpenSky formats/story-manager.md, from xEdit). All three share one layout.
struct FSmNode
{
	FString Sig, Edid, Event;                          // Event: SMEN ENAM, 4 chars (KILL, SCPT ...)
	uint32 Parent = 0, Prev = 0, Flags = 0, MaxRun = 0, NumRun = 0;   // PNAM, SNAM (previous sibling), DNAM, XNAM (max concurrent), MNAM (quests to run)
	TArray<FCondition> Conds;
	struct FQ { uint32 Quest = 0; float ResetHours = 0; uint32 FullDay = 0; };   // NNAM, then its RNAM / FNAM
	TArray<FQ> Quests;
};

// SCEN: phases (HNAM .. HNAM), actors (ALID LNAM DNAM), actions (ANAM type .. ANAM end).
struct FGameScene
{
	FString Edid; uint32 Flags = 0, Quest = 0, MaxAction = 0; uint32 Behavior[4] = {}; bool bBehavior = false;
	struct FPhase { FString Name; TArray<FCondition> Start, Done; uint32 Width = 0; };
	TArray<FPhase> Phases;
	struct FActor { uint32 Alias = 0, Flags = 0, Behavior = 0; uint8 Has = 0; };   // Has: 1 LNAM, 2 DNAM in the record
	TArray<FActor> Actors;
	struct FAction
	{
		uint16 Type = 0; FString Name; int32 Alias = -1; uint32 Index = 0, Flags = 0, Start = 0, End = 0;   // Type 0 dialogue, 1 package, 2 timer
		uint32 Topic = 0; int32 HeadTrack = -1; float Max = 0, Min = 0; uint32 Emotion = 0, EmotionValue = 0;   // dialogue
		TArray<uint32> Packages; float Timer = 0;   // package; timer
		uint32 Has = 0;                              // which were in the record: 1 DATA, 2 HTID, 4 DMAX, 8 DMIN, 16 DEMO, 32 DEVA, 64 timer SNAM, 128 FNAM
	};
	TArray<FAction> Actions;
	TArray<FCondition> Conds;
	FRecordScripts Scripts;
};

// DIAL: one topic. Its INFOs: the INFO records whose FRecordInfo::World is this DIAL.
struct FTopic { FString Edid, Name; float Priority = 0; uint32 Branch = 0, Quest = 0; uint8 Unknown = 0, Tab = 0, Subtype = 0; FString Sub; uint32 Count = 0; };

// INFO: one line set (responses) with its conditions.
struct FInfo
{
	FString Edid; uint32 Topic = 0;
	uint16 Flags = 0, Reset = 0; bool bEnam = false; // ENAM (or DATA on old records)
	uint32 Previous = 0, Shared = 0, Speaker = 0, WalkAway = 0, Output = 0; uint8 Favor = 0; bool bFavor = false;
	TArray<uint32> Follow;                           // TCLT
	struct FResponse { uint32 Emotion = 0, EmotionValue = 0; int32 Unknown = 0; uint8 Id = 0; uint32 Sound = 0; uint8 UseAnim = 0; FString Text, Notes, Edits; uint32 Speaker = 0, Listener = 0; };
	TArray<FResponse> Responses;
	TArray<FCondition> Conds;
	FString Prompt;                                  // RNAM
	FRecordScripts Scripts;
};

// Paths on the navmeshes: triangles joined the way the data says (DumpRefs -Navmesh: an edge's neighbour shares its two
// points 7,357,442 times, 222 not; link edges = flag bit k, linked back 233,940 of 233,973). A* over triangle centres;
// portals cross navmeshes. Unchecked / not done: ledge links (jumps) not used, no path smoothing (centre to centre).
struct FNavGraph
{
	void Build(const FGameData& G);
	bool Locate(uint32 World, const FVector3f& P, uint32& Mesh, int32& Tri, uint32 Cell = 0) const;     // the triangle under P (exterior: P's cell and its 8 neighbours; interior: Cell's, or every interior when 0)
	bool Path(uint32 World, const FVector3f& From, const FVector3f& To, TArray<FVector3f>& Out, int32* Visited = nullptr, uint32 Cell = 0) const;
	bool Straight(uint32 World, const FVector3f& From, const FVector3f& To, uint32 Cell = 0) const;   // the straight line From -> To stays on the navmesh (triangle to triangle through the edges it crosses)
	FVector3f Centre(uint32 Mesh, int32 Tri) const;
	const FGameData* Game = nullptr;
	TMap<uint64, TArray<uint32>> ByCell;         // (world << 32 | cell x, y as 16 bits each) -> navmeshes; interiors: world 0, key = cell FormID
};

// LIGH DATA + FNAM in xEdit's order (checked by DumpRefs -Weather). Flags bits (learned there from xEdit's names): see GameFiles::LightFlag.
struct FLight { int32 Time = 0; uint32 Radius = 0, Flags = 0; FColor Color = FColor::White; float Falloff = 1, Fov = 90, NearClip = 0, FlickerPeriod = 0, FlickerIntensity = 0, FlickerMove = 0; uint32 Value = 0; float Weight = 0, Fade = 1.f; };

// An interior's lighting: CELL XCLL (92 bytes) or LGTM DATA (same layout, last 4 bytes unknown), field order as xEdit
// shows it (checked by DumpRefs -Lighting). Template = CELL LTMP (load order); Inherit bits = which fields the template gives.
struct FCellLight
{
	FColor Ambient, Directional, FogNear, FogFar, Specular, Dalc[6];   // Dalc: directional ambient X+ X- Y+ Y- Z+ Z-
	float FogNearDist = 0, FogFarDist = 0, DirFade = 0, FogClip = 0, FogPower = 0, DalcScale = 0, FogMax = 0, FadeBegin = 0, FadeEnd = 0;
	int32 RotXY = 0, RotZ = 0;
	uint32 Inherit = 0, Template = 0;
	int32 Size = 0;                          // bytes read (0 = no XCLL / DATA)
};

// WTHR, field by field as xEdit lists it (DumpRefs -Weather). Times of day k: 0 sunrise, 1 day, 2 sunset, 3 night.
struct FWeather
{
	FString Cloud[32];                       // 00TX .. L0TX: cloud texture per layer (sky\...)
	uint32 CloudOff = 0;                     // NAM1: bit k = layer k disabled
	uint8 CloudX[32] = {}, CloudY[32] = {};  // QNAM / RNAM speed bytes: xEdit shows (b - 127) / 1270
	FColor CloudColor[32][4]; float CloudAlpha[32][4] = {};   // PNAM, JNAM
	FColor Color[17][4]; int32 Colors = 0;   // NAM0, kinds in GameFiles::WeatherColors order; Colors = kinds in the record
	float Fog[8] = {};                       // FNAM: day near, day far, night near, night far, day power, night power, day max, night max
	uint8 Data[19] = {};                     // DATA: 0 wind speed, 1-2 unknown, 3 trans delta, 4 sun glare, 5 sun damage, 6-7 precipitation fade in / out,
	int32 DataSize = 0;                      //   8-9 thunder fade in / out, 10 thunder frequency, 11 flags, 12-14 lightning RGB, 15-16 effect begin / end, 17 wind direction, 18 range
	uint32 Unknown = 0, Precip = 0, Effect = 0;   // LNAM, MNAM (SPGD), NNAM (visual effect)
	uint32 Imagespace[4] = {}, Volumetric[4] = {};   // IMSP (IMGS), HNAM (VOLI)
	TArray<uint32> Statics;                  // TNAM sky statics (STAT)
	TArray<TPair<uint32, uint32>> Sounds;    // SNAM: sound, type
	FString Aurora;                          // MODL: aurora model (meshes...)
	FColor Dalc[4][7]; float DalcScale[4] = {}; int32 DalcCount = 0;   // DALC per time: X+ X- Y+ Y- Z+ Z-, specular; scale
};

// IMGS (imagespace): HNAM HDR (eye adapt speed, bloom blur radius, bloom threshold, bloom scale, receive bloom threshold, white,
// sunlight scale, sky scale, eye adapt strength), CNAM cinematic (saturation, brightness, contrast), TNAM tint (amount + colour 0..1).
// ENAM = the old layout (only DefaultImageSpaceExterior / Interior): the same HDR minus White and Eye Adapt Strength, cinematic, then
// 4 floats xEdit 4.1.6 names Tint (amount, R G B); read into the same fields. DNAM depth of field: strength, distance, range, 2 unused
// bytes, then Sky / Blur Radius (u16, xEdit names each value; optional). Layout: xEdit wbDefinitionsTES5.pas (TES5Edit, MPL-2.0).
struct FImagespace { float Hdr[9] = {}; float Cine[3] = {1, 1, 1}; float TintAmount = 0; FLinearColor Tint = FLinearColor::White; float Dof[3] = {}; uint16 DofSky = 0; bool bDof = false, bDofSky = false; };

// IMAD (imagespace modifier, e.g. a spell's or a hit's screen effect): DNAM header, then time curves of (time 0..1 x Duration, value) keys.
// Layout: UESP Skyrim_Mod:Mod_File_Format/IMAD and xEdit wbDefinitionsTES5.pas IMAD (TES5Edit, MPL-2.0); checked by DumpRefs -Weather.
// HDR / cinematic curves come in pairs: multiply (subrecord name byte k + "IAD") and add (byte 0x40 + k + "IAD"), k 0..16 HDR
// (eye adapt speed, bloom blur radius, bloom threshold, bloom scale, target lum min, target lum max, sunlight scale, sky scale, 9 unused),
// k 17..20 cinematic (saturation, brightness, contrast, unused).
struct FImadKey { float Time = 0; FLinearColor V = FLinearColor::Transparent; };   // a value curve uses V.R; a colour curve (TNAM, NAM3) R G B A 0..1
struct FImagespaceMod
{
	enum EDnam { Animatable = 0, Duration = 4, Counts = 8, RadialFlags = 200, RadialCenterX = 204, RadialCenterY = 208, DofUseTarget = 224, DofFlags = 225, DofUnused = 226 };   // DNAM byte offsets
	TArray<uint8> Dnam;                        // 244 bytes: offset 8 on = key counts (u32) per curve in xEdit's order, plus the fields above
	float F(int32 Off) const { float V = 0; if (Off + 4 <= Dnam.Num()) FMemory::Memcpy(&V, &Dnam[Off], 4); return V; }
	uint32 U(int32 Off) const { uint32 V = 0; if (Off + 4 <= Dnam.Num()) FMemory::Memcpy(&V, &Dnam[Off], 4); return V; }
	TArray<FImadKey> Curve[21][2];             // HDR + cinematic: [k][0] multiply, [k][1] add
	TArray<FImadKey> Blur, DoubleVision, Tint, Fade, Radial[5], Dof[3], MotionBlur;   // BNAM, VNAM, TNAM, NAM3; RNAM SNAM UNAM NAM1 NAM2 (strength, ramp up, start, ramp down, down start); WNAM XNAM YNAM (strength, distance, range); NAM4
};

// WATR: a water kind. DNAM = 58 values of 4 bytes in xEdit's order (DumpRefs -Weather checks every one); the ones used have names.
struct FWater
{
	enum EDnam { FogAboveNear = 8, FogAboveFar = 9, Shallow = 10, Deep = 11, Reflection = 12, WindDir1 = 25, WindSpeed1 = 28, FogAboveAmount = 33,
		FogUnderAmount = 35, FogUnderNear = 36, FogUnderFar = 37, UVScale1 = 43, Amplitude1 = 46, ReflectMagnitude = 49, SparkleMagnitude = 50, SparklePower = 56, FlowmapScale = 57, Reflectivity = 5, Fresnel = 6, SunSpecPower = 4, SunSpecMagnitude = 51 };
	TArray<uint32> Dnam;                     // raw words: floats, or a colour R G B unused
	float F(int32 i) const { float V = 0; if (Dnam.IsValidIndex(i)) FMemory::Memcpy(&V, &Dnam[i], 4); return V; }
	FColor C(int32 i) const { const uint32 W = Dnam.IsValidIndex(i) ? Dnam[i] : 0; return FColor(W & 0xFF, (W >> 8) & 0xFF, (W >> 16) & 0xFF, W >> 24); }
	uint8 Opacity = 0, Flags = 0; bool bFlags = false;   // ANAM, FNAM (xEdit: bit 0 Causes Damage, Enable Flowmap, Blend Normals: learned by the check)
	uint32 Sound = 0, Imagespace = 0, Material = 0;      // SNAM, INAM, TNAM
	float LinVel[3] = {}, AngVel[3] = {};                // NAM0, NAM1
	FString Noise[4];                                    // NAM2..NAM4 noise layer textures, NAM5 flow normals (paths as stored, "Data\Textures\..")
};

// CLMT: the weathers it picks from, sun / glare textures, star model, timing (TNAM bytes as xEdit shows them).
struct FWeatherPick { uint32 Weather = 0, Global = 0; int32 Chance = 0; };
struct FClimate
{
	TArray<FWeatherPick> Weathers;           // WLST
	FString Sun, Glare, Stars;               // FNAM, GNAM, MODL
	uint8 Timing[6] = {}; bool bTiming = false;   // sunrise begin / end, sunset begin / end (10-minute steps), volatility, moons / phase length
};

// REGN: its data entries in order (RDAT starts one); weather entries carry their RDWT list.
struct FRegionSound { uint32 Sound = 0, Flags = 0; float Chance = 0; };   // RDSA (xEdit wbRegionSounds): SNDR / SOUN, flags (pleasant, cloudy, rainy, snowy), chance
struct FRegionData { uint32 Type = 0; uint8 Flags = 0, Priority = 0, Unknown[2] = {}; TArray<FWeatherPick> Weathers; uint32 Music = 0; TArray<FRegionSound> Sounds; };   // RDAT type (xEdit: 2 Objects, 3 Weather, 4 Map, 5 Land, 6 Grass, 7 Sound); RDMO music (MUSC)
struct FRegion { uint32 World = 0; TArray<FRegionData> Entries; };

// One exterior cell's ground (LAND): 33 x 33 points 128 units apart from the cell's south-west corner, rows from the south.
struct FLandCell
{
	TArray<float> Height;                  // 33*33, game units
	TArray<FColor> Color;                  // 33*33 vertex colours, empty = none (plain white)
	TArray<FVector3f> Normal;              // 33*33 VNML normals (game axes: x east, y north, z up; signed bytes / 127), empty = none
	uint32 Base[4] = {};                   // per quadrant (0 SW, 1 SE, 2 NW, 3 NE): base LTEX, 0 = the game's default
	struct FLayer { uint32 Tex = 0; int32 Quad = 0, Layer = 0; TArray<float> Opacity; };   // Opacity: 17*17 of the quadrant
	TArray<FLayer> Layers;                 // extra layers, in layer order per quadrant
};

// Magic (UESP layouts; checked against xEdit by DumpRefs -Packages): a spell (SPEL SPIT + its effects EFID/EFIT), a magic
// effect (MGEF DATA + SNDD sounds), a projectile (PROJ DATA + model).
struct FSpell
{
	uint32 Cost = 0, Flags = 0, Type = 0, CastType = 0, Delivery = 0; float ChargeTime = 0, CastDuration = 0, Range = 0;   // SPIT
	struct FEffect { uint32 Mgef = 0; float Magnitude = 0; uint32 Area = 0, Duration = 0; };
	TArray<FEffect> Effects;                                         // EFID + EFIT
	uint32 Equip = 0;                                                // ETYP
};
struct FMagicEffect
{
	uint32 Flags = 0; float BaseCost = 0; int32 Skill = -1, ActorValue = -1; uint32 Archetype = 0, Projectile = 0, Explosion = 0, CastType = 0, Delivery = 0, CastingArt = 0, HitArt = 0, ImpactSet = 0;   // DATA
	float SecondWeight = 0; int32 SecondAv = -1;                     // DATA +60 Second AV Weight, +88 Second Actor Value (proven: xEdit wbDefinitionsTES5.pas MGEF DATA field sizes)
	float SkillUsageMult = 1;                                       // DATA +104 Skill Usage Mult (unproven offset)
	TArray<TPair<uint32, uint32>> Sounds;                            // SNDD: (sound type, SNDR)
};
struct FPerk                                                         // PERK (xEdit wbDefinitionsTES5.pas PERK; UESP Mod File Format/PERK)
{
	uint32 Next = 0;                                                 // NNAM: the next rank's PERK (load order)
	TArray<FCondition> Conds;                                        // CTDA before the first PRKE: to take the perk
	struct FEffect
	{
		uint8 Type = 0, Rank = 0, Priority = 0;                      // PRKE: 0 quest stage, 1 ability, 2 entry point
		uint32 Form = 0; uint16 Stage = 0;                           // DATA: the QUST + stage, or the ability SPEL
		uint8 Entry = 0, Func = 0;                                   // DATA (entry point): entry point id, function id (xEdit enums)
		TArray<TPair<int8, TArray<FCondition>>> Tabs;                // PRKC tab index -> its CTDA list
		uint8 DataType = 0; float F1 = 0, F2 = 0; uint32 Spell = 0;  // EPFT + EPFD: one / two floats (functions 5, 12-14: an actor value index as a float, then a factor), or a SPEL / LVLI
		uint16 ScriptFlags = 0, Fragment = 0;                        // EPF3: 1 run immediately, 2 replace default; fragment index
		FString Text;                                                // EPFD string (data type 6): Set Boolean Graph Variable's name
	};
	TArray<FEffect> Effects;
};
struct FProjectile
{
	uint16 Flags = 0, Type = 0; float Gravity = 0, Speed = 0, Range = 0; uint32 Light = 0, Sound = 0, Explosion = 0; float ConeSpread = 0, Radius = 0, Lifetime = 0, Relaunch = 0;   // DATA (Relaunch: flames, seconds between sprays)
	FString Model;
};
struct FLipTrack { int32 First = 0, Frames = 0, Slots = 0; TArray<float> Grid; };   // a FaceFX .lip track (OpenSky lip.md): row r = audio frame First + r (30 a second), Slots floats a row

// An item you can carry (MISC ARMO ALCH INGR BOOK AMMO KEYM SLGM SCRL WEAP): weight, value, pickup / putdown sounds (UESP layouts; checked by DumpRefs -Packages).
struct FSkill { float UseMult = 0, OffsetMult = 0, ImproveMult = 0, ImproveOffset = 0; };   // AVIF AVSK (4 floats)
struct FRelation { uint32 Parent = 0, Child = 0, Assoc = 0; int32 Rank = -1; uint8 Flags = 0; };   // RELA DATA: two NPC_, rank (0 Lover .. 8 Archnemesis: names in DumpRefs), flags, association (ASTP)
struct FItem { uint32 Value = 0; float Weight = 0; uint32 Pickup = 0, Putdown = 0; uint32 Projectile = 0; float Damage = 0; float Armor = 0; };   // Projectile, Damage: AMMO only; Armor: ARMO DNAM (rating x 100)

// One weapon (WEAP DATA + DNAM, UESP layout; checked against xEdit by DumpRefs -Packages).
struct FWeapon
{
	FString Model;                                // meshes\... (MODL)
	uint32 Value = 0; float Weight = 0; uint16 Damage = 0;           // DATA
	uint8 AnimType = 0; float Speed = 0, Reach = 0, Stagger = 0;     // DNAM (AnimType names: DumpRefs log)
	uint16 Flags = 0; int32 Skill = -1;                               // DNAM flags (not checked: see DumpRefs), skill actor value
	uint16 CritDamage = 0; float CritMult = 0;                       // CRDT
	uint32 FirstObject = 0;                                          // WNAM: the first-person model object (STAT, load-order FormID)
	uint32 EquipSound = 0, UnequipSound = 0, MissSound = 0, ImpactSet = 0;   // NAM9, NAM8 (SNDR), TNAM attack fail sound, INAM impact data set (IPDS)
};

// One grass kind (GRAS DATA): the game spreads it on ground painted with an LTEX that lists it (LTEX GNAM).
struct FGrass
{
	FString Model;
	uint8 Density = 0, MinSlope = 0, MaxSlope = 0, Flags = 0;   // Flags: 1 vertex lighting, 2 uniform scaling, 4 fit to slope
	uint16 FromWater = 0;                                        // units from water
	uint32 WaterType = 0;                                        // how FromWater is used (0..7, names as xEdit shows them)
	float PosRange = 0, HeightRange = 0, ColorRange = 0, WavePeriod = 0;
};

// The fields DovahKin reads from the records an actor reaches (UESP layouts; checked against xEdit by DumpRefs -Actors).
struct FActorRec
{
	uint32 Race = 0, Skin = 0, Outfit = 0, Tpl = 0, ArmorRace = 0, Global = 0, Defaults = 0;   // FormIDs (load order); Defaults: NPC_ DPLT, the default package list (FLST)
	uint32 CombatOv = 0, Spectator = 0, Observe = 0, GuardWarn = 0;   // NPC_ ECOR, SPOR, OCOR, GWOR: override package lists (FLST, load order; CK wiki AI Packages Tab; proven: xEdit NPC_)
	TArray<uint32> Keywords;                   // NPC_ KWDA (load order)
	uint32 Acbs = 0, TFlags = 0, Slots = 0;    // NPC_ ACBS flags (1 female) + template flags (1 traits, 0x100 inventory); ARMO/ARMA biped slots
	float Height = 1, Weight = 0, MaleHeight = 1, FemaleHeight = 1;   // NPC_ NAM6/NAM7; RACE DATA
	float Value = 0;                           // GLOB FLTV; GMST DATA (f float, i/u/b int)
	uint8 WeightM = 0, WeightF = 0;            // ARMA DNAM weight slider bytes (male, female)
	uint8 PrioM = 0, PrioF = 0;                // ARMA DNAM priorities (male, female): draw order, lowest first (xEdit ARMA)
	struct FSoundType { uint32 Type = 0; TArray<TPair<uint32, uint8>> Sounds; };   // NPC_ CSDT type (xEdit enum: 10 movement loop, 11 conscious loop; unproven), CSDI sound (SNDR) + CSDC chance
	TArray<FSoundType> SoundTypes; uint32 SoundTpl = 0;   // NPC_ sound types; CSCR inherits sounds from (NPC_)
	FString Male, Female;                      // ARMA MOD2 / MOD3 models; RACE: male / female skeleton (ANAM after MNAM / FNAM)
	FString FirstMale, FirstFemale;            // ARMA MOD4 / MOD5: the first-person models
	uint32 Footsteps = 0;                      // ARMA SNDD: its footstep set (FSTS)
	TArray<int32> Counts;                      // FSTS XCNT: how many of List are walk, run, sprint, sneak, swim (List = FSTP, in that order)
	FString Tag; uint32 ImpactSet = 0;         // FSTP ANAM (the clip event it answers, e.g. FootLeft), DATA (IPDS)
	TArray<TPair<uint32, uint32>> Impacts;     // IPDS PNAM: (material MATT, impact IPCT)
	uint32 Sound1 = 0, Sound2 = 0, Parent = 0; // IPCT SNAM / NAM1 (SNDR); MATT PNAM (parent material)
	FString MaleBehavior, FemaleBehavior;      // RACE: behavior project (MODL after NAM3, then MNAM / FNAM), e.g. Actors\Character\DefaultMale.hkx
	TArray<uint32> List;                       // ARMO: armor addons; ARMA: additional races; OTFT: items; NPC_: packages (PKID, in order)
	TMap<FString, uint32> Moves;               // RACE: default movement types (WKMV, RNMV, ... -> MOVT)
	TArray<TPair<uint32, int8>> Factions;      // NPC_ SNAM: faction, rank (UESP layout; not checked against xEdit)
	TArray<float> Speeds;                      // MOVT SPED, in file order (names: DumpRefs -Packages)
	int16 HealthOff = 0, MagickaOff = 0, StaminaOff = 0; uint16 Level = 0, SpeedMult = 100;   // NPC_ ACBS (UESP; checked: DumpRefs -Packages); Level = player level x 1000 when Acbs & 0x80 (PC Level Mult)
	TArray<uint8> Skills;                      // NPC_ DNAM: 18 skill values then 18 skill offsets (One-Handed first)
	uint16 Health = 0, Magicka = 0, Stamina = 0;   // NPC_ DNAM
	uint8 Aggression = 0, Confidence = 0, Assistance = 0, Morality = 0;   // NPC_ AIDT bytes 0, 1, 5, 3 (xEdit AIDT; names: DumpRefs -Packages)
	uint32 CrimeFaction = 0;                   // NPC_ CRIF (load order)
	TArray<TPair<uint32, int32>> Items;        // NPC_ CNTO: item (load-order FormID), count
	TArray<uint32> Spells;                     // NPC_ / RACE SPLO: spells, powers, abilities (load-order FormIDs)
	TArray<float> Stats;                       // RACE DATA floats from Starting Health on (UESP): 0 health, 1 magicka, 2 stamina, 3 carry, 4 mass, 5 accel, 6 decel, 10 injured %, 12-14 health / magicka / stamina regen, 15 unarmed damage, 16 unarmed reach (7-9, 11: ints; names: DumpRefs -Packages)
	FString Mnam;                              // MOVT MNAM name (the behavior graph has iState_<it>, e.g. iState_NPCSneaking)
	uint8 Chance = 0, LFlags = 0;              // LVLN/LVLI: chance none, flags (1 all levels, 2 each in count, 4 use all)
	struct FEntry { int32 Level = 0; uint32 Id = 0; int32 Count = 0; };
	TArray<FEntry> Entries;
};

// What one placed actor looks like after templates and pick lists.
struct FActorLooks
{
	uint32 Stats = 0, Factions = 0, Spells = 0, AiData = 0, Packages = 0, BaseData = 0, Script = 0;   // the NPC_ holding each template part (ACBS template flags 0x2 0x4 0x8 0x10 0x20 0x80 0x200)
	uint32 Npc = 0, Traits = 0, Race = 0, Skin = 0;   // Traits:the NPC_ whose looks (and FaceGen head) it uses
	bool bFemale = false;
	float Height = 1, Weight = 0;                     // race height x NPC height; weight 0..100
	TArray<uint32> Worn;                              // ARMO from the outfit
	FString Skeleton;                                 // the race's skeleton for this sex (meshes\...)
	FString Behavior;                                 // the race's behavior project for this sex (meshes\...hkx)
};

namespace GameFiles
{
	bool ActorRec(const FRecordInfo& R, FActorRec& Out);
	bool ActorSig(const FString& Sig);   // NPC_ LVLN RACE ARMO ARMA OTFT LVLI GLOB MOVT GMST WEAP FSTS FSTP IPDS IPCT MATT SPEL MGEF PROJ IDLM IDLE + items: Raw kept, FormIDs in load order
	// ACHR base (NPC_ or LVLN) -> looks; pick lists rolled the game's way for a player of level Level (UESP "Leveled Lists").
	bool Looks(const FGameData& G, uint32 Base, int32 Level, FRandomStream& Rand, FActorLooks& Out, uint32 RaceOverride = 0, int32 Female = -1, int32 LevelMod = -1);   // overrides: the character menu's race / sex choice; LevelMod: the ref's XLCM (0 easy .. 3 very hard)
	// Looks -> the models to draw (meshes\...): skin parts not covered by worn armour, worn armour, the FaceGen head.
	// Weight-slider parts come back as "<path _0.nif>|<path _1.nif>"; the caller blends them by Out.Weight.
	TArray<FString> ActorModels(const FGameData& G, const FActorLooks& L, bool bFirstPerson = false);   // bFirstPerson: the ARMA first-person models, no head
	bool StartsOn(const FGameData& G, const FRef& R);   // enabled at a new game: its enable parent's state (XESP, bit 0 = opposite), else its own flag 0x800; checked: DumpRefs -Enable + game
	bool RecordScripts(const FGameData& G, const FRecordInfo& R, FRecordScripts& Out);   // any record's own scripts (VMAD): magic effects, activators' bases ...
	bool RefScripts(const FGameData& G, const FRef& R, FRecordScripts& Out);   // a placed ref's scripts and their properties (VMAD; triggers set quest stages this way)
	int32 Span(const FPackage& P, int32 Branch);    // branches in the subtree starting at Branch (itself + its PRCB children's subtrees)
	TArray<uint32> Grasses(const FRecordInfo& Ltex);   // LTEX -> its GRAS FormIDs (load order)
	bool Grass(const FRecordInfo& Gras, FGrass& Out);
	bool Weapon(const FRecordInfo& Weap, FWeapon& Out);
	bool Item(const FRecordInfo& R, FItem& Out);   // false: not an item type
	bool Relation(const FRecordInfo& Rela, FRelation& Out);   // false: no DATA
	bool Weather(const FRecordInfo& Wthr, FWeather& Out);
	bool Climate(const FRecordInfo& Clmt, FClimate& Out);
	bool Imagespace(const FRecordInfo& Imgs, FImagespace& Out);
	bool ImagespaceMod(const FRecordInfo& Imad, FImagespaceMod& Out);
	bool Water(const FRecordInfo& Watr, FWater& Out);
	bool Region(const FRecordInfo& Regn, FRegion& Out);
	FCondition Condition(const FGameData& G, int32 Plugin, const uint8* P);   // one CTDA (32 bytes) of a record read here (LSCR ...), FormIDs to load order
	extern const TCHAR* WeatherColors[17];   // NAM0 colour kinds in record order: name table taken from xEdit wbDefinitionsTES5.pas (MPL-2.0)
	extern const TCHAR* LightFlags[14];      // LIGH DATA flag bits: name table taken from xEdit wbDefinitionsTES5.pas (MPL-2.0) (checked by DumpRefs -Weather: every name on its bit in every LIGH)
	enum ELightFlag : uint32 { LightNegative = 1u << 2, LightFlicker = 1u << 3, LightOff = 1u << 5, LightFlickerSlow = 1u << 6, LightPulse = 1u << 7, LightPulseSlow = 1u << 8, LightSpot = 1u << 9, LightShadowSpot = 1u << 10, LightShadowHemi = 1u << 11, LightShadowOmni = 1u << 12 };
	bool SunTimes(const FGameData& G, uint32 World, float Out[4]);   // the world's climate (WRLD CNAM -> CLMT TNAM): sunrise begin / end, sunset begin / end, hours; false: none
	// The game's archives, a later one winning (engine rule, unchecked against the exe): Skyrim.ini sResourceArchiveList, then
	// sResourceArchiveList2 (My Games\Skyrim Special Edition\Skyrim.ini, else Skyrim_Default.ini next to the game), then each plugin's
	// own "<name>.bsa" and "<name> - Textures.bsa" in load order, then loose files under Data\ over all of them. Archives in Data
	// that none of these name come first (lowest), listed in Unlisted. Where: file -> index in Out (the winner).
	void OpenArchives(const FString& Data, const TArray<FString>& Plugins, TArray<FBsa>& Out, TMap<FString, int32>& Where, TArray<FString>* Unlisted = nullptr);
	// plugins.txt -> the plugins that are on, in order: "*name" = on, a line without "*" = off (Skyrim SE's rule); a file with no "*" at
	// all (the old Skyrim LE way) = every line on. "#" lines are notes.
	TArray<FString> LoadOrder(const FString& File);
	// Menu words: Interface\translate_<sLanguage>.txt (the game's own), then Interface\Translations\<plugin>_<sLanguage>.txt per plugin in load order ("$KEY<tab>text" lines; a mod adds its own
	// file, a later one wins a key). Which files the exe reads and in what order: unchecked. Files: the ones read.
	void Translations(const FString& Data, const TArray<FBsa>& Arcs, const TMap<FString, int32>& Where, const TArray<FString>& Plugins, TFunctionRef<void(const FString& Key, const FString& Text)> Add, TArray<FString>& Files);
	bool Skill(const FRecordInfo& Avif, FSkill& Out);   // false: no AVSK (not a skill). Skill k (NPC_ DNAM order) = AVIF 0x44C + k
	bool IsItem(const FString& Sig);
	bool Spell(const FRecordInfo& Spel, FSpell& Out);
	bool MagicEffect(const FRecordInfo& Mgef, FMagicEffect& Out);
	bool Perk(const FGameData& G, const FRecordInfo& R, FPerk& Out);   // PERK: CTDA, NNAM, PRKE ... PRKF sections
	bool Projectile(const FRecordInfo& Proj, FProjectile& Out);
	bool Lip(const uint8* P, int32 N, FLipTrack& Out);   // a .lip block (a .fuz's, after its 12-byte header): OpenSky lip.md
	uint32 GroundMaterial(const FRecordInfo& Ltex);   // LTEX MNAM: its material (MATT), 0 = none
	bool Light(const FRecordInfo& Ligh, FLight& Out);
	TArray<FAltTexture> AltTextures(const FGameData& G, const FRecordInfo& R, const TCHAR* Sub);   // MODS / MO2S / MO3S / MO4S / MO5S (count, then 3D name, TXST, 3D index each)
	bool Destructible(const FGameData& G, const FRecordInfo& R, FDestructible& Out);             // false: no DEST
	bool Furniture(const FRecordInfo& Furn, FFurniture& Out, const FGameData* G = nullptr);
	bool Idle(const FGameData& G, const FRecordInfo& Idle, FIdle& Out);
	bool IdleMarker(const FRecordInfo& Idlm, FIdleMarker& Out);
	bool CellExtra(const FRecordInfo& Cell, FCellExtra& Out);
	TArray<FCondition> Conditions(const FGameData& G, const FRecordInfo& R);   // a record's CTDA list (+ CIS1 / CIS2), FormIDs made load order (records whose Raw is file-relative: COBJ, FACT ...)
	void Roll(const FGameData& G, uint32 Id, int32 Level, int32 Count, FRandomStream& Rand, TArray<TPair<uint32, int32>>& Out, int32 Depth);   // a leveled list rolled for Count: (form, count) pairs (UESP Leveled Lists; OpenSky leveled-lists.md)
	bool CellLight(const FRecordInfo& CellOrLgtm, FCellLight& Out);   // the record's own values (template not applied)
	bool Land(const TArray<uint8>& Data, FLandCell& Out);
	// Exterior cell grid + flags (0x2 = has water) + water height (FLT_MAX = the world's default).
	bool Cell(const FRecordInfo& Cell, FIntPoint& Grid, uint32& Flags, float& Water);
	uint8 LandHide(const FRecordInfo& Cell);   // CELL XCLC land flags: bits 0-3 hide quad 1-4 of the ground (xEdit wbLandFlags)
	TArray<FActorRec::FSoundType> ActorSounds(const FGameData& G, uint32 Npc);   // NPC_ sound types after the CSCR audio template chain
	FString Texture(const FGameData& G, uint32 Ltex, int32 Slot);   // LTEX -> its TXST texture (0 colour, 1 normal), "" when none
	// Quests, scenes, topics, lines (UESP layouts; checked against xEdit by DumpRefs -Quests). FormIDs come out load order.
	bool Quest(const FGameData& G, const FRecordInfo& Qust, FQuest& Out);
	bool Scene(const FGameData& G, const FRecordInfo& Scen, FGameScene& Out);
	bool Topic(const FGameData& G, const FRecordInfo& Dial, FTopic& Out);
	bool Faction(const FGameData& G, const FRecordInfo& Fact, FFaction& Out);
	bool Info(const FGameData& G, const FRecordInfo& Info, FInfo& Out);
	bool SmNode(const FGameData& G, const FRecordInfo& R, struct FSmNode& Out);   // SMBN / SMQN / SMEN
	// Strings\<plugin>_<sLanguage>.strings / .dlstrings / .ilstrings of every localized plugin (loose file, else the archives) -> G.Strings. Returns files read.
	int32 LoadStrings(FGameData& G, const FString& Data, const TArray<FBsa>& Arcs, const TMap<FString, int32>& Where);
	// Calls Fn(signature, bytes, size) for each subrecord of a record's data (XXXX big sizes handled).
	void ForSub(const TArray<uint8>& Data, TFunctionRef<void(const FString& Sig, const uint8* P, int32 L)> Fn);
}

namespace GameXform
{
	constexpr double CM = 1.428;   // 1 Skyrim unit in cm (proven by the author's earlier placement checks)
	// Skyrim pos (units) + rot (degrees, as xEdit shows) -> UE location (cm) + rotator (pitch, yaw, roll degrees).
	void ToUE(const float Pos[3], const double RotDeg[3], double OutLoc[3], double OutRot[3]);
	bool Check(FString& Error);    // the same checks as the earlier Python version's (Bethesda part)
}

// Little-endian readers GameFiles.cpp and GameFilesRecords.cpp share (inline: one copy, safe in a unity build).
namespace GameFilesRead
{
	inline uint32 U32(const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; }
	inline uint16 U16(const uint8* P) { uint16 V; FMemory::Memcpy(&V, P, 2); return V; }
	inline float F32(const uint8* P) { float V; FMemory::Memcpy(&V, P, 4); return V; }
	inline FString Sig4(const uint8* P) { return FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(P), 4); }
	inline FString ZStr(const uint8* P, int32 N) { int32 L = 0; while (L < N && P[L]) ++L; return FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(P), L); }
	inline FString Cp1252(const uint8* P, int32 N)          // the game's 8-bit text (English: Windows-1252)
	{
		static const uint16 Hi[32] = {0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
			0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
		int32 L = 0; while (L < N && P[L]) ++L;                               // the line ends at its 0 byte: reserve just that (not the whole rest of the file per line: that came to ~128 GB for the strings files)
		FString S; S.Reserve(L);
		for (int32 i = 0; i < L; ++i) S.AppendChar(TCHAR(P[i] >= 0x80 && P[i] < 0xA0 ? Hi[P[i] - 0x80] : P[i]));
		return S;
	}
}
