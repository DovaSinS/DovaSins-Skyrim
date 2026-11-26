// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Scripts in play as their made Blueprints (Blueprints are the real script path; the VM is the answer key).
// The host keeps one Blueprint object per (form, script), sends it events and calls, sets its properties from the record's
// VMAD values, and runs the Blueprints' waits (latent actions) on its own clock. FPapVM hands Bind / Call / Event / SetProp
// here for every script that has a Blueprint (FPapVM::Host), so the game's quest code (DovahWorld) needs no change.
#pragma once
#include "CoreMinimal.h"
#include "Engine/LatentActionManager.h"
#include "PexFile.h"

class UDovahScript;

class FBlueprintHost
{
public:
	static FBlueprintHost* Current;                  // the host Blueprint natives / casts ask (one at a time)
	FString Folder = TEXT("/Game/DovahKin/Scripts");
	FPapVM* VM = nullptr;                            // its scripts (to make a missing Blueprint) and engine types
	FLatentActionManager Latent;                     // the Blueprints' waits, ticked by Tick
	TMap<FPapObj, TArray<UDovahScript*>> Objects;    // the scripts on each form, as Blueprint objects (rooted)
	TMap<TPair<FPapObj, UClass*>, UDovahScript*> Handles;   // a form seen as an engine type it has no script object of (ObjectReference, Actor ...)
	TArray<FString> Report;                          // Blueprints made on demand / problems
	TSet<FString> VmOnly;                            // lower-case scripts the VM runs even where a Blueprint could be made (-PapSelfTest: a VM caller of a Blueprint)

	FBlueprintHost(FPapVM& InVM);
	~FBlueprintHost();
	UClass* Class(const FString& Script);            // its Blueprint class (made now if missing, editor only); null = none
	UDovahScript* Bind(const FPapObj& O, const FString& Script, const FString& State);   // State: its start state (the VM's rule: own auto state, else the parent's)
	bool SetProp(UDovahScript* S, const FString& Prop, const FPapVal& V);
	bool Run(UDovahScript* S, const FString& Func, const TArray<FPapVal>& Args, FPapVal* Ret = nullptr, FPapAwait* Wait = nullptr);   // false: it has no such function. Wait set: an event that is still waiting (its caller waits for it: Busy)
	bool Busy(const FPapAwait& W, FPapVal* Ret);       // true while that event still runs; once done, Ret = its result
	bool Queue(UDovahScript* S, const FString& Func, const TArray<FPapVal>& Args);   // run it on the next Tick (the VM starts a thread the same way: events and calls from outside run then, in order)
	void Tick(float Dt, int64 InBudget = 200000);   // InBudget: the VM's per-tick instruction budget (FPapVM::Tick passes its own)
	void Flush();                                    // the queued calls now (also at the end of the VM's tick: a VM-run script's call to a Blueprint runs that tick, as a VM thread would)
	UDovahScript* Cast(const FPapObj& O, UClass* Want);   // Papyrus "as": its script object of that class, an engine-type handle, or null
	UDovahScript* ObjOf(const FPapObj& O);           // any object for the form (its first script, else a handle of its engine type)
	void Write(FProperty* P, void* Addr, const FPapVal& V);
	FPapVal Read(FProperty* P, const void* Addr);
private:
	TMap<FString, UClass*> Classes;
	struct FCall { TWeakObjectPtr<UDovahScript> S; FString Func; TArray<FPapVal> Args; int32 Depth = 0; };   // Depth: activation depth (VM NextDepth when queued)
	TArray<FCall> Pending;
public:
	// A waiting run's own notebook (Papyrus: every call has its own stack; CK wiki "Threading Notes" via OpenSky papyrus-vm.md): an
	// event's locals / parameters are members of its object, so two runs of one event would share them. At a wait the run's members
	// (names starting with the event's prefix) are copied out; just before that run goes on they are copied back. Knob DK_BP_FRAMES=0: off.
	// shortcut: wires that cross a wait (the ubergraph's own temporaries) are not kept; the generator stores every value in a member.
	struct FFrame
	{
		TWeakObjectPtr<UObject> Obj; TArray<TPair<FProperty*, void*>> Saved;
		static TSharedPtr<FFrame> Save(UObject* O, FName Prefix);   // null when off or nothing to keep
		void Load() const;
		~FFrame();
	};
	struct FReady { TSharedPtr<FFrame> Frame; FLatentActionInfo Info; int32 Call = 0; };   // Call: the waiting run's id, back on Calls while it goes on
	TArray<FReady> Ready;                            // waits that ended this tick: each run's notebook back, then it goes on (one at a time)
	TArray<FReady> Later;                            // loops that used up this tick's budget (PapYield): on next tick, after the new calls (the VM puts a cut thread last)
	int64 Budget = 200000; bool bDraining = false;                              // Papyrus instructions left this tick, the VM's own budget (FPapVM::Tick): a loop pays its body each time round
	void Drain();                                    // the Ready runs now, in order (a loop that gives way joins Ready again while budget is left)
	struct FAwait { TWeakObjectPtr<UDovahScript> Callee; FName Fn; int32 Call = 0; FLatentActionInfo Info; TSharedPtr<FFrame> Frame; int32 Caller = 0; };   // Call: the callee run it waits for; Caller: its own run id
	TArray<FAwait> Awaits;                           // callers waiting for a script event (PapAwait): they go on the moment it ends (PapLeave)
	void Left(UDovahScript* Callee, FName Fn, int32 Call);
	// Call identity: every script event run has an id. Calls = the runs on the CPU now (innermost last): PapEnter pushes,
	// a wait or PapLeave pops, the host pushes a run's id back when it goes on. A caller waits for its own call id, and a VM caller's result
	// is kept per id at the moment that run ends (two runs of one event share one result member).
	int32 NextId = 0, NextCall = 0;                  // NextCall: the id PapBefore / Run handed out, taken by the next PapEnter
	TArray<int32> Calls; TSet<int32> Running, Offered;   // Offered: ids Run handed out, not yet taken by a PapEnter
	TMap<int32, FString> WantResult; TMap<int32, FPapVal> Results;   // VM callers waiting (FPapAwait): the function name of the result member, then the result
	int32 Pop() { return Calls.Num() ? Calls.Pop() : 0; }
	FPapVal ReadRet(UDovahScript* S, const FString& Func);   // an event's result member (FScripts::RetMem)
};
