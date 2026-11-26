// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Reader for Skyrim SE Havok files (.hkx: hk_2010.2.0-r1, 64-bit packfile): skeletons and spline-compressed animations.
// Our own reader, ported from the author's earlier Python reader (written from the file bytes; no Havok SDK code or headers used).
#pragma once
#include "CoreMinimal.h"

struct FHkBone { FVector3f T = FVector3f::ZeroVector; FQuat4f Q = FQuat4f::Identity; float S = 1; };   // parent space

// The Havok class tables built into the game's exe (read-only): each class's parent, size and members (name, type, byte
// offset). Found by the one function the exe calls to build every class (passed: this, name, parent, size, interfaces,
// nInterfaces, enums, nEnums, members, nMembers, ...). Member record 40 bytes: name, class, enum, type u8, subtype u8,
// carray i16, flags u16, offset u16, attributes. Enum record 40 bytes: name, items, nItems; item = int value + name.
struct FHkMember { FString Name, Class, Enum; uint8 Type = 0, Sub = 0; int16 CArray = 0; uint16 Flags = 0, Offset = 0; };
struct FHkClass { FString Parent; int32 Size = 0; TArray<FHkMember> Members; TMap<FString, TMap<int32, FString>> Enums; };
struct FHkClasses
{
	bool FromExe(const FString& Exe, FString& Error);
	TMap<FString, FHkClass> Classes;
	TMap<int32, FString> TypeNames;              // hkClassMember::Type value -> name (from the exe too)
	int32 Calls = 0, Decoded = 0;                // check: builder calls found / read
	TArray<const FHkMember*> All(const FString& Class) const;   // parents' members first
	const FHkMember* Member(const FString& Class, const FString& Name) const;   // own or a parent's (null = none)
};

// A thing inside a Havok file: an object, or one item of a struct array. At = data-relative offset (MAX = none).
struct FHkRef { FString Class; uint32 At = MAX_uint32; bool Ok() const { return At != MAX_uint32; } };

struct FHavok
{
	bool Load(const TArray<uint8>& Bytes, FString& Error);
	TArray<FString> Classes;                     // class name of every object in the file (in file order)

	// hkaSkeleton: bone names, parents (-1 = root), rest pose
	bool Skeleton(TArray<FString>& Names, TArray<int16>& Parents, TArray<FHkBone>& Rest, FString& Error) const;

	// hkaSplineCompressedAnimation: Frames[f][track]; Tracks = bones animated (the skeleton's first Tracks bones)
	// Bones: skeleton bone of each track (hkaAnimationBinding transformTrackToBoneIndices; empty = track i is bone i), read when C is given
	struct FAnim { float Duration = 0, Fps = 30; int32 Tracks = 0; TArray<TArray<FHkBone>> Frames; TArray<int32> Bones; bool bAdditive = false;
		TArray<FVector4f> Motion; float MotionDur = 0; FString MotionType; TArray<TPair<float, FString>> Notes; TArray<FString> TrackNames; };   // TrackNames: annotation track names (the bone each track drives; paired: "2_<bone>" = partner's)   // Notes: annotation tracks (time s, text), read when C is given   // bAdditive: binding blendHint ADDITIVE; Motion: hkaDefaultAnimatedReferenceFrame referenceFrameSamples (root motion samples over MotionDur s)
	bool Animation(FAnim& Out, FString& Error, const FHkClasses* C = nullptr) const;

	// Check the exe's layouts against this file: every pointer the file fixes up must sit on a pointer-kind member
	// (pointer, array, string) of its object's class; objects must not overlap. Counts go into Ok / Bad (by "class.reason").
	void CheckLayout(const FHkClasses& C, int32& Ok, int32& Bad, TMap<FString, int32>& BadBy) const;

	// Values by the exe's member names (C must be the exe's classes). Missing members read as empty / 0.
	TArray<FHkRef> ObjectsOf(const FString& Class) const;
	FString Str(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;             // string pointer
	FHkRef Ref(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;              // object pointer
	double Num(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;              // bool, ints, enums, flags, real
	TArray<FString> Strs(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;    // array of string pointers
	TArray<FHkRef> Refs(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;    // array of object pointers
	TArray<FHkRef> Items(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;   // array of structs
	TArray<double> Nums(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;    // array of numbers
	FHkRef Sub(const FHkClasses& C, const FHkRef& O, const TCHAR* Name) const;              // a struct held inside the object (not a pointer)
	TArray<float> Floats(const FHkClasses& C, const FHkRef& O, const TCHAR* Name, int32 N) const;   // N floats at the member (hkVector4 4, hkQuaternion 4, hkTransform 16)
	FHkRef RefN(const FHkClasses& C, const FHkRef& O, const TCHAR* Name, int32 i) const;    // item i of a fixed array of pointers (e.g. entities[2])

	// The ragdoll (hkaRagdollInstance, as in a race's skeleton.hkx): bodies (capsules) on its own skeleton, joints between them.
	// Units and frames as stored (the check in DumpRefs -Ragdoll compares them with the animation skeleton).
	struct FBody { FString Name; int32 Bone = -1; FVector3f A, B; float Radius = 0, Mass = 0; FVector3f T; FQuat4f Q; };   // capsule ends in the body's frame; T, Q: body in the model
	struct FJoint { FString Kind; int32 Child = -1, Parent = -1; float Tw[16] = {}, Tp[16] = {}; float Cone = 0, TwistMin = 0, TwistMax = 0, PlaneMin = 0, PlaneMax = 0, HingeMin = 0, HingeMax = 0; };   // Tw / Tp: joint frame in child / parent body (hkTransform: 3 axis columns + position, 4 floats each)
	struct FRagdoll { TArray<FString> Names; TArray<int16> Parents; TArray<FHkBone> Rest; TArray<FBody> Bodies; TArray<FJoint> Joints; };
	bool Ragdoll(const FHkClasses& C, FRagdoll& Out, FString& Error) const;

private:
	TMap<uint32, FString> ClassAt;               // object offset -> class
	FString StrAt(uint32 Field) const;
	FHkRef RefAt(uint32 Field) const;
	double NumAt(uint32 Field, const FString& Type) const;
	TMap<uint32, uint32> Global;                 // global fixups: pointer field -> target object (data-relative)
	TArray<uint8> B;
	int64 Data = 0;                              // __data__ section start
	TMap<uint32, uint32> Fix;                    // local fixups: pointer field -> target (data-relative)
	TArray<TPair<FString, uint32>> Objects;      // class name, object offset (data-relative)
	int64 Find(const TCHAR* Class) const;        // object offset, -1 = none
};

// meshes\animationdatasinglefile.txt (Bethesda text, in Skyrim - Animations.bsa; layout read off the file): per behavior
// project, each clip generator's animation id (index in the character's animation list) and each animation's root motion.
struct FHkAnimData
{
	struct FMotion                               // Move: x y z at time w (game units); before the first key: from 0 at time 0 (unchecked)
	{
		float Dur = 0; TArray<FVector4f> Move; TArray<float> TurnAt; TArray<FQuat4f> Turn;
		FVector3f MoveAt(float T) const;
		float YawAt(float T) const;              // turn about z, radians
	};
	struct FProject                              // ClipId: clip generator name -> its ids (one name can be in several behavior files)
	{
		TArray<FString> Files; TMap<FString, TArray<int32>> ClipId; TMap<int32, FMotion> Motion;
		// A playing clip's motion: by its clip generator's name (the file's key; the horse's SprintForward is 74 there, 36 in
		// its character's animation list), Index (the animation list) first when the name has it (people: always the same).
		const FMotion* MotionFor(const FString& Generator, int32 Index) const
		{
			const TArray<int32>* Ids = ClipId.Find(Generator.ToLower());
			if (!Ids) return Motion.Find(Index);
			if (Ids->Contains(Index)) if (const FMotion* M = Motion.Find(Index)) return M;
			for (int32 I : *Ids) if (const FMotion* M = Motion.Find(I)) return M;
			return nullptr;
		}
	};
	TMap<FString, FProject> Projects;            // lower-case project name without .txt (e.g. defaultmale)
	bool Load(const TArray<uint8>& Text, FString& Error);
};

// One behavior modifier as read: every number / vector / event member by the exe's own member names (embedded structs as
// "struct.member"), its variable bindings, and the parts some kinds hold (expressions, event ranges, bones, legs, sub-modifiers).
struct FHkMod
{
	FString Class;
	TMap<FString, float> F; TMap<FString, FVector4f> V; TMap<FString, int32> Ev;   // Ev: hkbEventProperty members -> project event id
	TMap<FString, int32> Bind;                   // member -> variable
	TArray<FHkMod> Sub;                          // BSModifyOnceModifier: [0] on activate, [1] on deactivate; hkbEventDrivenModifier: [0] the wrapped one
	struct FExpr { int32 Var = -1, Event = -1, Mode = 0; FString Rhs; };   // hkbExpressionData: "variable = expression" or "event if (condition)", eventMode (exe enum)
	TArray<FExpr> Exprs;
	struct FRange { float Upper = 0; int32 Event = -1, Mode = 0; }; TArray<FRange> Ranges;   // hkbEventRangeData
	TArray<int32> Bones; TArray<float> BoneW;    // hkbBoneIndexArray / hkbBoneWeightArray members
	TArray<TMap<FString, float>> Items;          // the class's struct array (foot IK legs, look-at bones): numbers + vectors as name.x .y .z
	float In(const TArray<float>& Vars, const TCHAR* Name, float Default = 0) const { const int32* B = Bind.Find(Name); if (B && Vars.IsValidIndex(*B)) return Vars[*B]; const float* X = F.Find(Name); return X ? *X : Default; }
};

// A race's behavior project run the game's way (layouts from the exe): project -> character (skeleton, clip list) -> behavior
// files, joined through hkbBehaviorReferenceGenerator. Read once into a node table; each actor keeps its own FRun.
// Events and variables are matched across files by name. Runs: state machines (start state, event transitions, blend
// over the transition's duration), blenders, manual selectors, clips (with their triggers: events at clip times); pass-through for the Bethesda wrappers.
// Modifiers on modifier generators run (RunMod: expressions, timers, event rules, value smoothers, is-active flags; pose
// modifiers handed to the world in FRun::Poses); transition conditions run as expression text (string conditions counted in Notes).
struct FHkBehavior
{
	bool Load(const FString& Project, TFunctionRef<bool(const FString&, TArray<uint8>&)> Read, const FHkClasses& C, FString& Error);
	FString Skeleton;                            // character rig (archive path)
	TMap<FString, int32> Notes;                  // what was read but is not run, and how often
	TArray<FString> EventNames, VarNames;        // matched across files by name
	TMap<FString, int32> ClipIndex;              // clip path (as Tick lists it) -> index in the character's animation list = its FHkAnimData id (checked: DumpRefs -Behaviors)
	TFunction<const TArray<TPair<float, FString>>*(const FString&)> NotesOf;   // clip path -> its annotations (set by the world; unset = annotations not raised in the graph)
	struct FDrive                                // the engine's state written into the graph each step (Drive); Speed already / actor scale, game units
	{
		float Speed = 0, Direction = 0, TurnDelta = 0, Pitch = 0, Weight = 50, WalkSpeed = 0, RunSpeed = 0; FVector3f Camera = FVector3f::ZeroVector;
		int32 RightType = 0, LeftType = 0;       // iRightHandType encoding (0 unarmed .. 12 crossbow)
		bool bSprint = false, bSneak = false, bSwim = false, bGround = true, bUp = false, bDrawn = false, bBlock = false, bCastL = false, bCastR = false, bVoice = false, bBeast = false, bSprintOK = true, bHeadTrack = true, bPlayer = false;
		bool bEdges = true;   // false: variables only (the caller sends its own edge events)
		bool bFirstPerson = false;             // the first-person graph instance (IsFirstPerson)
		bool bRiding = false;                  // bIsRiding: the player sits on a mount
	};

	struct FSm { int32 Cur = -1, Prev = -1, TFlags = 0, TPri = 0; float Fade = 1, Dur = 0; };   // TFlags / TPri: the running transition's flags and priority (interrupt rule)
	struct FRun
	{
		TArray<float> Vars;
		TMap<int32, FSm> Sm;                     // state machine node -> its state
		TMap<int32, float> Time;                 // clip node -> local time
		TSet<int32> Active;                      // clip nodes playing last tick
		TMap<int32, float> TimerAt;               // timed modifier generators: s since they turned on (dropped when not visited)
		FRandomStream Rng;
		TMap<int32, int32> NestedTo;                // a machine that starts at this state id, not its start state (transition flag 8192, toNestedStateId)
		TSet<int32> Restart; bool bRestart = false;   // bRestart (test knob DK_RESTART): machines inside a state just entered start again at their start state (Havok activates the new state's generator)
		TArray<int32> Fired; int32 TickEnd = 0;  // events raised last tick (clip triggers, state notify events) + by sends since; TickEnd: where last tick's list ended
		TMap<uint64, float> ModS;                // modifier state (timers, counters, last values), by modifier key and slot
		TArray<int32> Seen;                      // every event of the last tick (modifiers that count / wait for events read it)
		float Turn = 0;                          // hkbRotateCharacterModifier: degrees per second to turn the character this tick (sum)
		struct FPoseMod { const struct FHkMod* M = nullptr; float Weight = 1; };
		TArray<FPoseMod> Poses;                  // pose modifiers active this tick (twist, foot IK, look-at, limb IK): the world applies them after the blend
		TMap<FString, int32> Waits;              // active modifiers whose input the world does not give yet (ragdoll while alive, look-at target): class -> count this tick
		TArray<TPair<FString, float>> Notes;     // clip annotations crossed this tick (text, clip weight), synced followers left out: SoundPlay., CameraShake, Func. ... for the engine
		float SyncPhase = -1;                    // inside Visit: the phase a synced blender's followers take (-1 = none)
		bool bKeep = false; TMap<int32, int32> PhaseCopy; TSet<uint64> IvOpen;   // bKeep: inside Visit, a weight-0 child that still runs; PhaseCopy: new state node -> old clip node (sync bit, once); IvOpen: open transition intervals
		int32 TagNode = -1, TagPri = -1;         // last tick's winning BSiStateTaggingGenerator (highest iPriority)
		bool bRefReset = true;                   // a behavior reference that leaves the path starts its machines again on the next reach
		FDrive Driven; bool bDriven = false;     // Drive: last step's state (edges); bDriven = false again after a door / teleport
		struct FHold { float Held = 0, E = -1, D = 0; int32 Curve = 0; bool bSeen = true; }; TMap<int32, FHold> Holds;   // blender node -> parameter held by its BSCyclicBlendTransitionGenerator (E < 0 held, else s into a D s cross-blend; Curve 0 smooth 1 linear)
	};
	struct FClip { FString Path; float Time = 0, Weight = 0; TArray<float> Mask; int32 Node = -1; FString Prefix; float ToMark = 0; bool bReorient = false; float RootW = -1; };   // RootW: root travel weight (-1 = Weight; 0 = phase-forced this tick)   // Prefix / ToMark / bReorient: under a BSSynchronizedClipGenerator: track prefix it reads, get-to-mark s, reorient   // Node: the clip node (one file can play from several)   // Mask: weight per skeleton bone (empty = whole body; past its end = 1)
	void Start(FRun& R, int32 Seed) const;
	int32 Event(FRun& R, const FString& Name) const;                      // transitions taken
	void Drive(FRun& R, const FDrive& D) const;                             // the engine's variables, then its edge events (moveStart ...), in a fixed order
	void TickEvents(const FRun& R, TArray<FString>& Out) const;            // this tick's clip notes, then its graph events by name (for FQuestRun::AnimEvents)
	void CopyVars(FRun& R, const FHkBehavior& From, const FRun& Fr, const TSet<int32>& Kept) const;   // a sub-graph takes the actor's shared variables (no case), Kept stay
	static FString PairedPartnerEvent(const FString& Lead);               // "pa_" toggled
	static FString PairedStrip(const FString& Ev);                        // "2_" / "NPC" taken off a paired half's event
	static bool PairedEnds(const FString& Ev);                            // PairEnd / pairedStop (no case, prefix off)
	FDrive Current(const FRun& R) const;   // the graph's present values as an FDrive: a caller changes only what it knows, then Drive
	static bool PairedBones(const FHavok::FAnim& A, const FString& Prefix, TFunctionRef<int32(const FString&)> BoneOf, TArray<int32>& Out);   // a paired half's track -> bone map (false: not paired, use A.Bones)
	static void PairedMark(const FVector3f& From, float FromYaw, const FVector3f& Mark, float MarkYaw, float T, float ToMark, bool bReorient, FVector3f& Pos, float& Yaw);   // partner's get-to-mark spot + heading (radians) T s in
	void SetVar(FRun& R, const FString& Name, float V) const;
	float GetVar(const FRun& R, const FString& Name, float Default) const { const int32 I = VarIx(Name); return R.Vars.IsValidIndex(I) ? R.Vars[I] : Default; }
	int32 VarIx(const FString& Name) const;      // VarNames.IndexOfByKey through a map (built again when VarNames grows): SetVar / GetVar / Eval run per actor per frame
	mutable TMap<FString, int32> VarIndex; mutable int32 VarIndexFor = -1;
	FString ClipBinds(const FRun& R, const FString& Path) const;           // check: variables bound to the clip nodes playing Path, with their values
	FString Trace(const FRun& R, const FString& Name) const;                // check: state machines on the playing path, and every transition on this event
	FString NodeName(int32 Node) const { return Nodes.IsValidIndex(Node) ? Nodes[Node].Name : FString(); }
	FString StateTag(const FRun& R) const;                            // the deepest BSiStateTaggingGenerator on the playing path (HorseDefault_iStateGen): the engine picks the movement type named like it
	// Advance by Dt and list the clips playing with their weights. Duration(path) = clip length in s (0 = not there).
	void Tick(FRun& R, float Dt, TFunctionRef<float(const FString&)> Duration, TArray<FClip>& Out) const;

private:
	struct FTrans { int32 Event = -1, To = -1, Flags = 0, Nested = 0, Priority = 0, FromNested = 0; int32 IvOn[2] = {-1, -1}, IvOff[2] = {-1, -1}; float Dur = 0; bool bCond = false, bSync = false; FString Cond; };   // FromNested: fromNestedStateId; IvOn / IvOff: trigger [0] / initiate [1] interval enter / exit events; bSync: effect sync bit   // Nested: toNestedStateId   // Cond: condition class: its text   // Priority: m_priority (highest wins)
	struct FState { int32 Id = 0, Node = -1; bool bOn = true; float Prob = 1; TArray<FTrans> Trans; TArray<int32> Enter, Exit; };   // Enter / Exit: notify events raised when it starts / ends
	struct FNode
	{
		FString Class, Name;
		int32 Kind = 0;                          // 0 none, 1 clip, 2 state machine, 3 blender, 4 selector, 5 pass-through, 6 reference (rest) pose, 7 offset animation (default + offset clip)
		TArray<int32> Kids; TArray<float> Weights; TArray<int32> WeightVar;   // blender children / selector choices
		TArray<TArray<float>> BoneW;             // blender children: weight per bone (hkbBoneWeightArray; empty = whole body)
		TMap<FString, int32> Bind;               // member -> variable
		FString Clip; float Speed = 1, Start = 0, CropS = 0, CropE = 0; int32 Mode = 1;
		struct FTrig { float At = 0; int32 Event = -1; bool bEnd = false, bAcyclic = false; }; TArray<FTrig> Trigs;   // clip triggers: event at clip time At (bEnd: from the clip's end; bAcyclic: first cycle only)
		TArray<FHkMod> Mods;                     // a modifier generator's modifiers (hkbModifierList read through)
		float Enforced = 0, Frac = 0, Lo = 0, Hi = 0; int32 SyncKid = -1, Tag = -1, TagPri = -1;   // clip: enforcedDuration, userControlledTimeFraction; blender: cyclic min / max, sync master child; offset gen: range (Lo, Hi); tag: iStateToSetAs, iPriority
		int32 FreezeEv = -1, CrossEv = -1, Curve = 0; float CrossDur = 0;   // BSCyclicBlendTransitionGenerator: freeze / cross-blend events, curve (0 smooth 1 linear), cross-blend s
		float RefT = 0; TArray<float> RootWt; int32 RetEv = -1, RndEv = -1, HiEv = -1, LoEv = -1; bool bWrap = false;   // blender: referencePoseWeightThreshold, children's worldFromModelWeight; machine: return / random / next higher / lower events, wrapAroundStateId
		int32 StartState = 0, StartMode = 0, Flags = 0, Selected = 0, SyncVar = -1; float Param = 0;   // SyncVar: START_STATE_MODE_SYNC (1, exe enum): starts at, and writes its state id to, this variable (syncVariableIndex)
		TArray<FState> States; TArray<FTrans> Wild;
	};
	TArray<FNode> Nodes;
	// Global wildcard transitions (flag 1024, Havok enum FLAG_IS_GLOBAL_WILDCARD) of a nested machine, as each machine above it
	// sees them: Chain = (machine, state index) from that machine down to the one that owns T. MQ101's cart idles use them.
	struct FGlobal { int32 Event = -1; TArray<TPair<int32, int32>> Chain; FTrans T; };
	TMap<int32, TArray<FGlobal>> Globals;
	int32 Root = -1;
	TArray<float> VarInit;
	float Var(const FRun& R, const FNode& N, const TCHAR* Member, float Default) const;
	int32 StateIndex(const FNode& N, int32 Id) const;
	void Enter(FRun& R, int32 Node) const;
	void Inside(int32 Node, TSet<int32>& Machines, int32 Depth = 0) const;   // the state machines under a node
	void Visit(FRun& R, int32 Node, float W, const TArray<float>& Mask, float Dt, TFunctionRef<float(const FString&)> Duration, TArray<FClip>& Out, TSet<int32>& Now) const;
	int32 Send(FRun& R, int32 Node, int32 Ev) const;
	bool Check(const FRun& R, const FString& Expr, bool& bOk) const;          // hkbExpressionCondition text on the graph's variables
	float Eval(const TArray<float>& Vars, const FString& Expr, bool& bOk) const;   // hkb expression maths: numbers, variables, ! - * / + - compares && ||, clamp fabs abs max min cond
	void RunMod(FRun& R, uint64 Key, const FHkMod& M, int32 Phase, float Dt) const;   // Phase 0 turned on, 1 each tick, 2 turned off
	void Deactivated(FRun& R, int32 Node) const;
};
