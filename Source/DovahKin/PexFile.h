// Skyrim compiled Papyrus scripts (.pex): read and write back. Written from scratch with the UESP page "Skyrim Mod:Compiled
// Script File Format" as the manual (big-endian; text fields are uint16 indexes into the string table). Everything in the
// file is kept, so Save gives the same bytes: DumpRefs -Scripts checks that for every script in the archives.
#pragma once
#include "CoreMinimal.h"
class UDovahScript;   // a script made as a Blueprint (DovahWorld.h)
const TMap<FString, FString>& PapSigTypes();   // record signature -> its forms' script type (Quest, Outfit, Actor ...)

struct FPex
{
	struct FValue                                    // Variable Data: 0 none, 1 identifier, 2 string, 3 int, 4 float, 5 bool
	{
		uint8 Type = 0; FString S; int32 I = 0; float F = 0; bool B = false;   // a bool's byte is also kept in I
		FString Text() const;                        // for dumps: none, @ident, "string", 12, f:<hex bits>, true/false
	};
	struct FOp { uint8 Op = 0; TArray<FValue> Args, Extra; };   // Extra: the counted arguments of opcodes 0x17-0x19 (calls)
	struct FFunction
	{
		FString Name, State, Return, Doc; uint32 UserFlags = 0; uint8 Flags = 0;
		TArray<TPair<FString, FString>> Params, Locals;          // (name, type)
		TArray<FOp> Code;
		bool Global() const { return Flags & 1; }
		bool Native() const { return Flags & 2; }
	};
	struct FVariable { FString Name, Type; uint32 UserFlags = 0; FValue Init; };
	struct FProperty
	{
		FString Name, Type, Doc, AutoVar; uint32 UserFlags = 0; uint8 Flags = 0;   // Flags: 1 read, 2 write, 4 auto (AutoVar holds it)
		int32 Get = -1, Set = -1;                    // index in the object's Functions (".get" / ".set"), -1 none
	};
	struct FObject
	{
		FString Name, Parent, Doc, AutoState; uint32 UserFlags = 0;
		TArray<FVariable> Vars; TArray<FProperty> Props; TArray<FFunction> Functions;   // Functions: property get/set first, then each state's
		TArray<TPair<FString, int32>> States;        // (state, how many Functions it has), in file order
	};
	struct FDebugFunction { FString Object, State, Function; uint8 Type = 0; TArray<uint16> Lines; };   // Lines: source line per instruction

	uint8 Major = 0, Minor = 0; uint16 GameId = 0; uint64 CompileTime = 0;
	FString Source, User, Machine;
	TArray<FString> Strings;                         // the string table, in file order
	uint8 HasDebug = 0; uint64 DebugTime = 0; TArray<FDebugFunction> Debug;
	TArray<TPair<FString, uint8>> UserFlagNames;     // (name, bit)
	TArray<FObject> Objects;

	static const TCHAR* const Codes[36];             // each opcode's arguments as the page writes them (S, I, A, ...; * = counted list)
	static int32 Args(uint8 Op);                     // fixed arguments of an opcode
	static bool Counted(uint8 Op) { return Op >= 0x17 && Op <= 0x19; }

	bool Load(const TArray<uint8>& Bytes, FString& Error);
	bool Save(TArray<uint8>& Bytes, FString& Error) const;   // the file again, from what Load kept
	FString Dump() const;                            // one line per item, to read a script
#if WITH_EDITOR
	// The Wanted scripts (lower-case names) and every script they use -> Blueprints in Folder (e.g. /Game/DovahKin/Scripts),
	// compiled and saved. All: every script, by lower-case name. Returns how many did not compile clean (Report says why).
	static int32 MakeBlueprints(const TMap<FString, FPex>& All, const TArray<FString>& Wanted, const FString& Folder, TArray<FString>& Report, TArray<FString>* Dropped = nullptr, bool bOnlyDrop = false);   // Dropped: old Blueprints deleted because they use a remade one and not made in this call (null = all made now). bOnlyDrop: only that clean-up, for a list made in chunks after it
	// Two ways to edit a script (author's choice, 2026-11-07): the Creation Kit (the .pex changes) or the Unreal editor (the Blueprint
	// changes). <Folder>/hashes.txt keeps, per made Blueprint, the .pex it came from (+ the maker's version) and its graph as
	// made. Status: 0 use it; 1 the .pex changed, the Blueprint not: make it again; 2 hand-edited in Unreal: keep it (warn);
	// 3 both changed: keep it, ask the user; 4 no Blueprint yet. A plain resave is no edit (the graph is hashed, not the file).
	enum EBlueprintState { BpUse, BpRemake, BpHandEdited, BpBothChanged, BpNone, BpFailed };   // BpFailed: made from this .pex before, it did not compile (no Blueprint, the VM runs it): not tried again
	static EBlueprintState BlueprintState(const TMap<FString, FPex>& All, const FString& Script, const FString& Folder, FString* Why = nullptr, bool bNoLoad = false);   // bNoLoad: by the .pex hash only, the Blueprint is not loaded (no edited-in-Unreal answer)
	static FString SourceHash(const FPex& P);         // the .pex bytes + the maker's version
	static FString GraphHash(const class UBlueprint* BP);   // its graphs: nodes, pin links and pin values (not positions)
	static TArray<FString> Orphans(const TMap<FString, FPex>& All, const FString& Folder);   // made Blueprints whose .pex is gone (a mod removed it): kept, not used
#endif
};

// Runs the game's own compiled Papyrus (.pex) code: opcodes as the UESP table, functions found along each script's parent
// chain (state first, then the empty state), natives (engine commands) handed to the host as "<script>.<function>" in lower
// case. Each call runs as a thread that a latent native (Utility.Wait) can put to sleep. Nothing is guessed: a native the
// host does not have returns None and is counted in Missing.
struct FPapObj
{
	uint32 Form = 0; int32 Alias = -1;               // a form (load order), or a quest's alias (Form = the quest)
	bool operator==(const FPapObj& O) const { return Form == O.Form && Alias == O.Alias; }
	bool IsNone() const { return !Form; }
	friend uint32 GetTypeHash(const FPapObj& O) { return HashCombine(::GetTypeHash(O.Form), ::GetTypeHash(O.Alias)); }
};
struct FPapVal
{
	enum EType : uint8 { None, Obj, Str, Int, Float, Bool, Arr } T = None;
	int32 I = 0; float F = 0; FString S; FPapObj O; TSharedPtr<TArray<FPapVal>> A;
	static FPapVal Of(int32 V) { FPapVal X; X.T = Int; X.I = V; return X; }
	static FPapVal Of(float V) { FPapVal X; X.T = Float; X.F = V; return X; }
	static FPapVal Of(bool V) { FPapVal X; X.T = Bool; X.I = V; return X; }
	static FPapVal Of(const FString& V) { FPapVal X; X.T = Str; X.S = V; return X; }
	static FPapVal Of(const FPapObj& V) { FPapVal X; X.T = V.IsNone() ? None : Obj; X.O = V; return X; }
	bool Truth() const;                              // Papyrus cast to bool
	int32 AsInt() const; float AsFloat() const; FString Text() const;
};
struct FPapAwait { UDovahScript* S = nullptr; FName Fn; int32 Call = 0; FString Func, RetTo; };   // a Blueprint script event a VM thread called and waits for (FBlueprintHost::Run / Busy; the host roots S); Call: the run's id (FBlueprintHost::Running)

class FPapVM
{
public:
	TMap<FString, FPex> Scripts;                     // lower-case name -> script
	struct FInstance { FString Script; TMap<FString, FPapVal> Vars; FString State; UDovahScript* BP = nullptr; };   // BP: its Blueprint object (FBlueprintHost) when the script has one: calls go there
	TMap<FPapObj, TArray<FInstance>> Bound;          // scripts attached to each object (record VMAD), with their variables
	// host: a native. Name "<script>.<function>" lower case; Self None for globals. Wait > 0 puts the thread to sleep (s). false = not supported.
	TFunction<bool(const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait)> Native;
	TFunction<FString(const FPapObj& O)> TypeOf;     // host: the engine type of an object with no script of its own ("actor", "referencealias", ...)
	class FBlueprintHost* Host = nullptr;            // set: scripts that have a Blueprint run as it (play); unset: the VM runs them all (the answer key)
	TMap<FString, int32> Missing;                    // natives / functions not found, by name: how many calls
	TArray<FString> Log;                             // problems (cut at 200)
	int64 Ran = 0;                                   // instructions run
	int32 RunDepth = 0, NextDepth = 0;               // activation depth of the call running now / for events queued next (OpenSky papyrus-activation.md; objectreference.activate sets them)

	FInstance* Bind(const FPapObj& O, const FString& Script);   // attach a script (its variables at their start values); props: set Vars by property's auto variable via SetProp
	bool SetProp(FInstance& I, const FString& Prop, const FPapVal& V);   // a property's auto variable (VMAD values)
	bool Call(const FPapObj& Self, const FString& Func, const TArray<FPapVal>& Args, const FString& OnlyScript = FString());   // start a thread; false = no such function
	int32 Event(const FPapObj& Self, const FString& Func, const TArray<FPapVal>& Args);   // every attached script that has it; returns threads started
	void Tick(float Dt, int64 Budget = 200000);
	int32 Threads() const { return Live.Num(); }
	bool Extends(const FString& Script, const FString& Type) const;   // Script is Type or extends it
	bool IsBase(const FString& Script) const;        // an engine type (declares natives)
	FPapVal CastTo(const FPapVal& X, const FString& Type);   // Papyrus "as" on an object: None when it is not that type
	TFunction<void(const FPapObj& O)> BindForm;     // host: attach a form's own scripts (a placed ref's, a quest's) when a cast first asks for one
	TSet<FPapObj> BindTried;

private:
	struct FFrame
	{
		const FPex::FObject* Obj = nullptr; const FPex::FFunction* Fn = nullptr; int32 Ip = 0;
		FPapObj Self; int32 Inst = -1;               // index into Bound[Self]
		TMap<FString, FPapVal> Locals; TMap<FString, FString> Types;
		FString RetTo;                               // the caller's variable for the return value
	};
	struct FThread { TArray<FFrame> Stack; float Sleep = 0; int32 Depth = 0; bool bHeld = false; FPapAwait Await; };   // Depth: activation depth; bHeld: cut by the budget, holds its instance; Await: a Blueprint event it called still runs
	TArray<TSharedPtr<FThread>> Live;               // shared: a native may start a thread while one runs
	const FPex::FObject* ObjOf(const FString& Script) const;
	const FPex::FFunction* Find(const FString& Script, const FString& State, const FString& Func, const FPex::FObject** Where) const;
	bool Push(FThread& Th, const FPapObj& Self, int32 Inst, const FPex::FObject* Obj, const FPex::FFunction* Fn, const TArray<FPapVal>& Args, const FString& RetTo);
	FPapVal Get(FFrame& F, const FPex::FValue& V);
	void Set(FFrame& F, const FString& Name, const FPapVal& V);
	FString TypeOfVar(const FFrame& F, const FString& Name) const;
	bool Invoke(FThread& Th, const FPapObj& Self, const FString& Func, const TArray<FPapVal>& Args, const FString& RetTo, const FString& Static, bool bParent, const FString& Want = FString());   // Want: the static type of the object (picks which attached script)
	mutable TMap<FString, bool> BaseCache;
	void Note(const FString& S) { if (Log.Num() < 200) Log.Add(S); }
};

// Quests run live from the game's own records and .pex (author's choice, 2026-11-03: mods keep working; Blueprints later). Aliases
// filled from the quest's own data, stages run their log entry's fragment, OnInit / OnUpdate sent. Engine commands it does
// not own go to World (DovahWorld); what nobody has is counted in VM.Missing, never faked.
#include "GameFiles.h"
struct FQuestRun
{
	const FGameData* G = nullptr;
	FPapVM VM;
	struct FRun { FQuest Q; bool bRunning = false, bDone = false, bActive = false; int32 Stage = 0; TSet<int32> Stages; TMap<int32, uint32> Refs; TMap<int32, uint8> Objectives; };   // Refs: alias id -> its ref (load order); Objectives: index -> 1 shown, 2 completed, 4 failed
	TMap<uint32, FRun> Quests;
	TMap<uint32, float> Globals;                     // GLOB values (start: FLTV), set by scripts
	TMap<FPapObj, double> Updates;                   // RegisterForSingleUpdate: when OnUpdate is due (Clock)
	TMap<FPapObj, float> Every;                      // RegisterForUpdate: its repeat interval (s)
	TMap<uint32, TMap<uint32, int32>> Items;         // script-side inventories: ref -> (item -> count), started from the base's CNTO on first use (ponytail: not yet merged with the player's world pickups, ADovahWorld::Inventory)
	struct FItemCopy { float Health = 1.f; int32 Soul = 0; uint32 Ench = 0; float Charge = -1.f, MaxCharge = 0.f; };   // one copy that differs from its record (OpenSky item-copies.md): temper (1 plain .. 1.6 Legendary), trapped soul (0 none), made enchantment, charge (-1 full), made max charge
	TMap<uint32, TMap<uint32, TArray<FItemCopy>>> Copies;   // owner ref -> item -> the copies that differ, best first; held copies past the list are plain (DovahNatives.cpp)
	TMap<uint32, TArray<uint32>> AddedForms;         // FormList.AddForm: forms scripts added (after the record's own, CK wiki AddForm)
	TMap<FPapObj, TArray<uint32>> InvFilters;        // AddInventoryEventFilter (for OnItemAdded / OnItemRemoved, not sent yet)
	TMap<FString, int32> Stats;                      // Game.IncrementStat / QueryStat
	// Script-side state (2026-11-07): what scripts set and ask back, kept by object; start values come from the records on
	// first read (DovahNatives.cpp). No world needed; the world reads these when it draws (lock, open, alpha ...). unchecked until tested.
	TMap<FPapObj, TMap<FString, FPapVal>> State;     // object -> name -> value (ghost, alpha, blocked, locked, open, owner, combat target ...)
	TMap<uint32, TMap<uint32, int32>> Factions;      // actor ref -> faction -> rank (-1 = removed); from the base's SNAM on first use
	TMap<uint32, TMap<uint32, int8>> Has;            // ref -> form (spell, perk, shout, word of power, map marker) -> 1 added / -1 removed
	struct FAvMods { float Base = 0, Perm = 0, Temp = 0, Damage = 0; };   // one actor value's session changes (OpenSky actor-value-store.md): base offset (SetAV), permanent (ModAV / ForceAV), temporary (active effects), damage (<= 0)
	TMap<uint32, TMap<int32, FAvMods>> AvMods;       // ref -> actor value index (xEdit's table, DovahNatives.cpp AvNames) -> slots; a missing one reads its record baseline
	TMap<uint64, int32> Rel;                         // relationship rank between two NPC_ bases (key a << 32 | b): RELA DATA, then SetRelationshipRank
	TMap<uint64, int32> FacRel;                      // faction -> faction reaction (SetEnemy / SetAlly / SetReaction) over FACT XNAM
	struct FEffect { uint32 Caster = 0, Target = 0, Spell = 0, Mgef = 0; float Left = 0; float Mag = 0, Dur = 0, Age = 0, Held = 0, Held2 = 0; int32 Paid = 0; bool bConst = false; int32 Fx = -1; bool bOff = false; uint32 Perk = 0; };   // Fx: the source's effect index (its CTDA list); bOff: suspended (conditions fail); Perk: the perk whose ability gave it (0 none). Left: seconds left (0 = no end); Mag / Dur after perks; Age: seconds run; Held(2): its share of the temporary slot; Paid: seconds paid; bConst: constant effect
	TMap<FPapObj, FEffect> Effects; int32 EffectSeq = 0;   // active effects: object {MGEF, number}; OnEffectStart / OnEffectFinish
	TMap<FPapObj, TArray<TPair<uint32, FString>>> AnimRegs;   // RegisterForAnimationEvent: (sender ref, event) -> OnAnimationEvent (the world's clip notes)
	TMap<FPapObj, double> GameUpdates; TMap<FPapObj, float> GameEvery;   // RegisterFor(Single)UpdateGameTime: due day, repeat (hours)
	TMap<FPapObj, double> Singles, GameSingles;          // RegisterForSingleUpdate / ...GameTime: their own slots, apart from the repeating ones (OpenSky papyrus-timers.md: four slots per instance)
	double GameDays = 0;                             // the game clock in days (GLOB GameDaysPassed + GameHour / 24), moved by Tick at GLOB TimeScale
	double LastGameDays = -1;                        // Tick: the clock last step; a backward jump (load, script SetValue) resets the timers' baseline (OpenSky papyrus-timers.md)
	TMap<uint32, FRef> Made;                         // PlaceAtMe / PlaceActorAtMe: refs made by scripts (FormIDs FF000000 up, as the game's)
	TArray<uint32> Imods, Music;                     // ImageSpaceModifier.Apply (last wins), MusicType.Add
	struct FHudMsg { int32 Kind = 0; uint32 Mesg = 0; FString Text, Event; TArray<float> Args; float Dur = 0, Gap = 0; int32 Times = 0; };   // Kind 0 notification, 1 message box, -1 Message.Show (MESG DNAM decides), 2 help message (event, duration, interval, max times), 3 reset help; Mesg: its MESG
	TArray<FHudMsg> HudMsgs;                         // posted by the Debug / Message natives, drained by ADovahHud::TickMessages (DovahHud.cpp)
	uint32 Controls = 0x1FF;                         // Game.Enable/DisablePlayerControls: 1 movement 2 fighting 4 cam switch 8 looking 16 sneaking 32 menu 64 activate 128 journal 256 POV
	TSet<FString> Unmeasured;                        // knobs read unmeasured this run (listed at the end: DovahWorld run end)
	const FRef* Ref(uint32 Form) const;              // a placed or made ref
	int32 Event(const FPapObj& O, const TCHAR* Ev, const TArray<FPapVal>& Args = {});   // the object's scripts attached first (a placed ref's own, on first event), then VM.Event
	int32 AnimEvent(uint32 Ref, const FString& Name);   // OnAnimationEvent to scripts registered for this sender + name; "Func.<name>" -> <name> (PexFile.cpp)
	int32 AnimEvents(uint32 Ref, TArrayView<const FString> Names);   // one tick's notes + graph events, each name once (PexFile.cpp)
	int32 SleepEvent(bool bStart, float From, float To, bool bInterrupted = false);   // OnSleepStart(from, to: game days) / OnSleepStop(interrupted) to RegisterForSleep objects (PexFile.cpp)
	TMap<uint32, int32>& ItemsOf(uint32 Ref);        // a ref's inventory (filled from its base on first use)
	double Clock = 0;                                // real seconds since the first quest started
	TArray<FString> Trace;                           // engine commands called, in order (log / dry run)
	int32 TraceMax = 4000;
	uint32 Player = 0x14;
	// World: engine commands of the world (move, enable, vehicles, scenes, idles ...). AskWorld: a condition function this file does not own.
	TFunction<bool(const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait)> World;
	TFunction<float(const FCondition& C, uint32 Subject, bool& bKnown)> AskWorld;
	TFunction<void(uint32 Quest, const FQuest::FAlias& A, uint32 Ref)> OnFill;   // an alias got its ref (the world adds the alias packages)

	~FQuestRun();                                     // no longer the runner Blueprint calls go to
	void Init(const FGameData& Game, TMap<FString, FPex>&& Scripts, int32 Blueprints = -1);   // Blueprints: 1 scripts run as their made Blueprints, 0 the VM runs all, -1 knob DK_SCRIPTS=bp|vm (default bp, author's choice, 2026-11-07)
	TSharedPtr<class FBlueprintHost> BPHost;         // set when scripts run as Blueprints
	bool Start(uint32 Quest);                        // fill aliases, attach scripts, OnInit, its start-up stage
	struct FStory { FString Code; uint32 R1 = 0, R2 = 0, L1 = 0, L2 = 0, K1 = 0, F1 = 0, O1 = 0, Q1 = 0; float V1 = 0, V2 = 0; };   // a story event: its 4-char code + data members (OpenSky story-manager.md)
	bool StoryEvent(const FStory& E);                // walk the event's SMEN tree, start quests; true = a quest started
	const FStory* Story = nullptr;                   // the event being walked (run on 7, GetEventData, alias From Event)
	TMap<uint32, TPair<double, int32>> SmStarts;     // quest -> (game day of its last story start, times started)
	TMap<uint32, FSmNode> SmNodes; TMap<uint32, TArray<uint32>> SmKids; TMap<FString, TArray<uint32>> SmEvents;   // the tree (built on the first event; SmKids key MAX_uint32 = built mark)
	void BindScripts(const FPapObj& O, const TArray<FScriptRef>& Ss);   // attach scripts with their property values (quest, alias, a placed ref's own)
	int32 PackageEvent(uint32 Package, uint32 Actor, int32 Which);   // PACK fragments + actor events: 0 begin, 1 successful end, 2 change
	bool SetStage(uint32 Quest, int32 Stage);
	void Tick(float Dt);
	void TickStep(float Dt); double StepAcc = 0;   // one fixed 1/30 s step (Tick runs whole steps); the frame-time accumulator
	bool Pass(const TArray<FCondition>& Cs, uint32 Subject, uint32 Quest);   // UESP: OR joins a condition with the next, ANDs bind looser
	FString TypeOf(const FPapObj& O) const;
	mutable TMap<uint32, TSet<int32>> LocAliases;     // quests not started: their location aliases (TypeOf)
	uint32 RefOf(const FPapObj& O) const;            // an alias's ref, else the form itself
	TMap<uint32, uint32> ActorOf;                    // NPC_ -> its placed ACHR (unique actors)
	TMap<uint32, TArray<uint32>> RefsOfType;         // LCRT -> placed refs that carry it (XLRT)
	TMap<uint32, TArray<TPair<uint32, uint32>>> LocSpecial; TMap<uint32, TArray<uint32>> LocKids;   // LCTN LCSR / ACSR (LCRT, ref) per location; LCTN PNAM children per parent
	float Ask(const FCondition& C, uint32 Subject, uint32 Quest, bool& bKnown);   // one condition function's value (quest ones here, others AskWorld)
	bool Native(const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait);   // traced, then PapNatives::Run
};

// The engine commands (Papyrus natives) scripts call: ONE library (DovahNatives.cpp) for the runner and for the Blueprints made
// from scripts. Found by the Papyrus name "<script>.<function>", lower case. Blueprints reach it through UDovahNatives
// (DovahNatives.h, made by DumpRefs -Natives -Write: one BlueprintCallable <Script>_<Function> per native the scripts declare).
class UDovahScript;
namespace PapNatives
{
	using FFn = bool (*)(FQuestRun& R, const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait);
	bool Run(FQuestRun& R, const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait);   // false = not built (the VM counts it in Missing)
	const TCHAR* Status(const FString& Name);       // "built", "world" (its back end is DovahWorld's QuestNative), "stub"
	TArray<FString> Listed();                       // every name in the library (built + world)
	bool IsLatent(const FString& Name);             // a native that makes its caller wait (Utility.Wait ...): Blueprints call it with PapWait, its callers are events
	float AskCondition(FQuestRun& R, const FCondition& C, uint32 Subject, uint32 Quest, bool& bKnown);   // a condition function answered by its Papyrus twin (run on the subject); bKnown false = not run
	const TCHAR* SkillName(int32 Index);           // Papyrus actor value name of skill 0-17 (NPC_ DNAM order: OneHanded first)
	void TickEffects(FQuestRun& R, float Dt);       // active effects: per-second pay, then timed ones end (held share back, OnEffectFinish)
	int32 PerkRank(FQuestRun& R, uint32 Ref, uint32 Head);   // deepest owned rank of a perk's NNAM chain (1 = head), 0 = none
	float PerkValue(FQuestRun& R, uint32 Owner, int32 Entry, float Value, TArrayView<const uint32> Subjects);   // a number through the owner's perks at that entry point (xEdit ids); Subjects[t] = who PRKC tab t asks (0 = skip the tab)
	uint32 PerkSpell(FQuestRun& R, uint32 Owner, int32 Entry, TArrayView<const uint32> Subjects);   // first passing Select Spell there, 0 = none
	float StrikePerks(FQuestRun& R, uint32 Attacker, uint32 Weapon, uint32 Target, float Dmg, float Sneak, int32 Kind, float& Crit);   // a weapon hit through both sides' perks (Kind 0 swing, 1 power, 2 bash, 3 arrow; Sneak factor or 0); returns damage before armour, Crit to add after it; casts combat-hit / bash spells
	float TargetArmorPerks(FQuestRun& R, uint32 Attacker, uint32 Weapon, uint32 Target, float Rating);   // Mod Target Damage Resistance (37) on the struck actor's armour rating
	float BlockFortify(FQuestRun& R, uint32 Blocker);   // 1 + (Block Modifier + Block Power Modifier) / 100
	float SpellResist(FQuestRun& R, uint32 Mgef, uint32 Spell, uint32 Target);   // share of a hostile effect's magnitude that lands (Resist Magic x its own resist; player cap 85%)
	void CastSpellFx(FQuestRun& R, uint32 Spell, uint32 Caster, uint32 Target, uint32 SkipMask);   // CastSpell, skipping the entries whose bit is set (bit k = k-th EFID): the world's player spells start only what the world does not move
	// Crime, trade and crafting rules (DovahNatives.cpp): the menus call these.
	struct FBrew { struct FFx { uint32 Mgef = 0; float Mag = 0, Dur = 0; int32 Cost = 0; bool bHostile = false; }; TArray<FFx> Effects; bool bPoison = false; int32 Value = 0, Count = 1; float SkillUse = 0; };   // Brew's result, costliest effect first (OpenSky alchemy.md)
	uint32 MakeForm(FGameData& G, const FString& Sig, const TArray<uint8>& Raw, int32 Plugin = FGameData::MadePlugin);   // a made item as a record of our own (0xFF ids; same bytes = same id), DovahNatives.cpp
	uint32 MakePotion(FGameData& G, const FBrew& B, const FString& Name, const FString& Model);   // a brew -> its made ALCH (OpenSky alchemy.md)
	int32 StolenCount(FQuestRun& R, uint32 Owner, uint32 Item);                 // stolen copies among the owner's
	void MarkStolen(FQuestRun& R, uint32 Owner, uint32 Item, int32 N);          // N held copies become stolen (a take from an owned container)
	int32 MoveItems(FQuestRun& R, uint32 From, uint32 To, uint32 Item, int32 N, bool bClean, bool bStolenFirst);   // To 0 = used up; honest first unless bStolenFirst; bClean: arrive honest
	void CarryCopies(FQuestRun& R, uint32 From, uint32 To, uint32 Item, int32 N, int32 Has);   // N of Has copies leave From (call before its count drops): the plainest first; To 0 = gone
	bool UseCharge(FQuestRun& R, uint32 Owner, uint32 Weapon, float Cost);       // a hit spends the worn copy's charge; false = empty
	FString Temper(FQuestRun& R, uint32 Recipe);                                // a sharpening wheel / armor table recipe: "" or the sLackRequired* setting name
	int32 ItemValue(FQuestRun& R, uint32 Item);                                 // record value + enchantment
	int32 BarterPrice(FQuestRun& R, uint32 Merchant, uint32 Item, bool bBuy);
	uint32 VendorBox(FQuestRun& R, uint32 Merchant);   // whose inventory a merchant sells from (its VendorOf chest, restocked if due; else itself); 0 = not a vendor
	FString Barter(FQuestRun& R, uint32 Merchant, uint32 Item, int32 N, bool bBuy, int32* Paid, bool bForLess = false);   // "" = done, else the refusal name; bForLess: the player confirmed selling for all the merchant's gold
	void EatLearn(FQuestRun& R, uint32 Ingr);              // the player ate it: learn its first effect (or N by perk entry 72)
	TSet<FString> PerkGraphFlags(FQuestRun& R, uint32 Owner);   // perk entry 54: graph bool names set true this frame
	FString Train(FQuestRun& R, uint32 Trainer);                                // "" = done, else the notice setting name
	bool Brew(FQuestRun& R, TArrayView<const uint32> Ingredients, FBrew& Out);  // false = no shared effect
	float EnchantPower(FQuestRun& R, uint32 Base, uint32 Item, int32 Soul);
	float ChargePerUse(FQuestRun& R, uint32 Wielder, float BaseCost);
	FString Disenchant(FQuestRun& R, uint32 Item);
	FString EnchantItem(FQuestRun& R, FGameData& G, uint32 Item, TArrayView<const uint32> Bases, uint32 Gem, uint32& Out);   // the enchanter: a made ENCH + the enchanted item as records of our own; "" = made (DovahNatives.cpp)
	uint32 FillSoulGem(FQuestRun& R, uint32 Owner, int32 Soul);                 // the gem filled (or the filled record it became), 0 = none fits
	FString Craft(FQuestRun& R, uint32 Recipe);
	int32 EncounterLevel(FQuestRun& R, uint32 Ref);
	extern FQuestRun* Current;                      // the runner Blueprint calls go to (FQuestRun::Init sets it)

	// Blueprint side (the UDovahNatives bodies): typed values in, the same entry as the runner, typed value out.
	FPapVal Call(const TCHAR* Name, UDovahScript* Self, TArray<FPapVal>&& Args, float* Wait = nullptr);   // Wait: the seconds a latent native asks for (PapWait)
	FPapVal V(UDovahScript* O);
	inline FPapVal V(int32 X) { return FPapVal::Of(X); }
	inline FPapVal V(double X) { return FPapVal::Of(float(X)); }
	inline FPapVal V(bool X) { return FPapVal::Of(X); }
	inline FPapVal V(const FString& X) { return FPapVal::Of(X); }
	template<class T> FPapVal V(const TArray<T>& A) { FPapVal R; R.T = FPapVal::Arr; R.A = MakeShared<TArray<FPapVal>>(); for (const T& X : A) R.A->Add(V(X)); return R; }
	UDovahScript* Obj(const FPapVal& V);            // a form's handle object (PapForm / PapAlias)
	inline FString Str(const FPapVal& V) { return V.T == FPapVal::None ? FString() : V.Text(); }
	inline void From(const FPapVal& V, int32& O) { O = V.AsInt(); }
	inline void From(const FPapVal& V, double& O) { O = V.AsFloat(); }
	inline void From(const FPapVal& V, bool& O) { O = V.Truth(); }
	inline void From(const FPapVal& V, FString& O) { O = Str(V); }
	inline void From(const FPapVal& V, UDovahScript*& O) { O = Obj(V); }
	template<class T> TArray<T> Arr(const FPapVal& V) { TArray<T> O; if (V.A.IsValid()) for (const FPapVal& X : *V.A) From(X, O.AddDefaulted_GetRef()); return O; }
}
