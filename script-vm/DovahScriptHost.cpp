// SPDX-FileCopyrightText: 2026 the DovahKin authors
// SPDX-License-Identifier: GPL-3.0-or-later
// Scripts in play as their made Blueprints: see DovahScriptHost.h. The rules each step follows are the VM's (PexFile.cpp),
// so a quest run both ways gives the same trace (DumpRefs -QuestRun=<quest> -Both).
#include "DovahScriptHost.h"
#include "DovahWorld.h"
#include "Engine/Blueprint.h"
#include "UObject/UnrealType.h"
#include "LatentActions.h"

DEFINE_LOG_CATEGORY_STATIC(LogScriptHost, Log, All);

FBlueprintHost* FBlueprintHost::Current = nullptr;

#if WITH_EDITOR
#include "K2Node_EditablePinBase.h"
#include "UObject/UObjectIterator.h"
static FDelegateHandle GcCheck;   // GC read an empty UserDefinedPins slot on a script Blueprint node; this names it before each GC
static void CheckPinsBeforeGc()
{
	int32 Nodes = 0, Bad = 0;
	for (TObjectIterator<UK2Node_EditablePinBase> It; It; ++It)
	{
		++Nodes;
		for (int32 i = 0; i < It->UserDefinedPins.Num(); ++i)
			if (!It->UserDefinedPins[i].IsValid()) { ++Bad; UE_LOG(LogScriptHost, Warning, TEXT("gc check: EMPTY pin slot %d of %d on %s (flags %x)"), i, It->UserDefinedPins.Num(), *It->GetPathName(), (uint32)It->GetFlags()); }
	}
	UE_LOG(LogScriptHost, Display, TEXT("gc check: before GC, %d Blueprint event/function nodes, %d empty pin slots"), Nodes, Bad);
	GLog->Flush();
}
#endif

FBlueprintHost::FBlueprintHost(FPapVM& InVM) : VM(&InVM)
{
	Current = this; VM->Host = this;
#if WITH_EDITOR
	if (!GcCheck.IsValid()) GcCheck = FCoreUObjectDelegates::GetPreGarbageCollectDelegate().AddStatic(&CheckPinsBeforeGc);
	for (const FString& O : FPex::Orphans(VM->Scripts, Folder))     // a mod removed the script: its Blueprint is kept, not used (warned once)
	{ Report.Add(O + TEXT(": orphaned (its .pex is gone), kept, not used")); UE_LOG(LogScriptHost, Warning, TEXT("script %s: orphaned Blueprint (its .pex is gone), kept, not used"), *O); }
#endif
}

FBlueprintHost::~FBlueprintHost()
{
	for (TPair<FPapObj, TArray<UDovahScript*>>& O : Objects) for (UDovahScript* S : O.Value) if (S) S->RemoveFromRoot();
	for (TPair<TPair<FPapObj, UClass*>, UDovahScript*>& H : Handles) if (H.Value) H.Value->RemoveFromRoot();
	if (VM && VM->Host == this) VM->Host = nullptr;
	if (Current == this) Current = nullptr;
}

UClass* FBlueprintHost::Class(const FString& Script)
{
	const FString Key = Script.ToLower();
	if (UClass* const* C = Classes.Find(Key)) return *C;
	const FPex* P = VM->Scripts.Find(Key);
	if (!P || !P->Objects.Num() || VmOnly.Contains(Key)) return Classes.Add(Key, nullptr);
	const FString& Name = P->Objects[0].Name;
	auto Load = [&]() { UBlueprint* B = LoadObject<UBlueprint>(nullptr, *(Folder / Name + TEXT(".") + Name), nullptr, LOAD_NoWarn | LOAD_Quiet); return B ? B->GeneratedClass.Get() : nullptr; };
	UClass* C = Load();
#if WITH_EDITOR
	UE_LOG(LogScriptHost, Display, TEXT("script %s: Blueprint %s"), *Name, C ? TEXT("loaded") : TEXT("not found"));   // which one was loaded last
	if (C)                                                       // made before: from this .pex? edited in Unreal? (hashes.txt)
	{
		FString Why; const FPex::EBlueprintState St = FPex::BlueprintState(VM->Scripts, Key, Folder, &Why);
		if (St == FPex::BpRemake) C = nullptr;                    // the .pex changed, the Blueprint did not: made again below
		else if (St != FPex::BpUse) { Report.Add(Name + TEXT(": ") + Why); UE_LOG(LogScriptHost, Warning, TEXT("script %s: %s"), *Name, *Why); }
	}
	if (!C && (GIsEditor || IsRunningCommandlet()))           // made on demand: this script + what it uses that has no Blueprint yet (or whose .pex changed). The game window (-game) has no Blueprint compiler: the VM runs that script instead
	{
		TArray<FString> R; const int32 Bad = FPex::MakeBlueprints(VM->Scripts, {Key}, Folder, R);
		Report.Add(FString::Printf(TEXT("made %s on demand: %d not clean"), *Name, Bad)); Report.Append(R);
		C = Load();
	}
#endif
	if (!C) UE_LOG(LogScriptHost, Display, TEXT("script %s: no Blueprint (cannot be made here: the game window has no Blueprint compiler), the VM runs it"), *Name);
	return Classes.Add(Key, C);
}

UDovahScript* FBlueprintHost::Bind(const FPapObj& O, const FString& Script, const FString& State)
{
	UClass* C = Class(Script);
	if (!C) return nullptr;
	TArray<UDovahScript*>& L = Objects.FindOrAdd(O);
	for (UDovahScript* S : L) if (S->GetClass() == C) return S;
	UDovahScript* S = NewObject<UDovahScript>(GetTransientPackage(), C);
	S->AddToRoot(); S->PapForm = int32(O.Form); S->PapAlias = O.Alias; S->PapState = State;
	L.Add(S);
	return S;
}

bool FBlueprintHost::SetProp(UDovahScript* S, const FString& Prop, const FPapVal& V)
{
	FProperty* P = FindFProperty<FProperty>(S->GetClass(), FName(*Prop));   // an auto property is a member named as the property (FPex::MakeBlueprints)
	if (!P) { Report.Add(FString::Printf(TEXT("%s: no property %s"), *S->GetClass()->GetName(), *Prop)); return false; }
	Write(P, P->ContainerPtrToValuePtr<void>(S), V);
	return true;
}

void FBlueprintHost::Write(FProperty* P, void* Addr, const FPapVal& V)
{
	if (FIntProperty* I = CastField<FIntProperty>(P)) I->SetPropertyValue(Addr, V.AsInt());
	else if (FDoubleProperty* D = CastField<FDoubleProperty>(P)) D->SetPropertyValue(Addr, V.AsFloat());
	else if (FFloatProperty* Fl = CastField<FFloatProperty>(P)) Fl->SetPropertyValue(Addr, V.AsFloat());
	else if (FBoolProperty* B = CastField<FBoolProperty>(P)) B->SetPropertyValue(Addr, V.Truth());
	else if (FStrProperty* S = CastField<FStrProperty>(P)) S->SetPropertyValue(Addr, PapNatives::Str(V));
	else if (FObjectProperty* O = CastField<FObjectProperty>(P))
	{
		UDovahScript* X = V.T == FPapVal::Obj ? Cast(V.O, O->PropertyClass) : nullptr;
		if (V.T == FPapVal::Obj && !X && Report.Num() < 200) Report.Add(FString::Printf(TEXT("%s %s: %s is not a %s (None)"), *P->GetOwnerVariant().GetName(), *P->GetName(), *V.Text(), *GetNameSafe(O->PropertyClass)));
		O->SetObjectPropertyValue(Addr, X);
	}
	else if (FArrayProperty* A = CastField<FArrayProperty>(P))
	{
		FScriptArrayHelper H(A, Addr); const int32 N = V.A.IsValid() ? V.A->Num() : 0;
		H.Resize(N); for (int32 i = 0; i < N; ++i) Write(A->Inner, H.GetRawPtr(i), (*V.A)[i]);
	}
}

FPapVal FBlueprintHost::Read(FProperty* P, const void* Addr)
{
	if (FIntProperty* I = CastField<FIntProperty>(P)) return FPapVal::Of(I->GetPropertyValue(Addr));
	if (FDoubleProperty* D = CastField<FDoubleProperty>(P)) return FPapVal::Of(float(D->GetPropertyValue(Addr)));
	if (FFloatProperty* Fl = CastField<FFloatProperty>(P)) return FPapVal::Of(Fl->GetPropertyValue(Addr));
	if (FBoolProperty* B = CastField<FBoolProperty>(P)) return FPapVal::Of(B->GetPropertyValue(Addr));
	if (FStrProperty* S = CastField<FStrProperty>(P)) return FPapVal::Of(S->GetPropertyValue(Addr));
	if (FObjectProperty* O = CastField<FObjectProperty>(P)) return PapNatives::V(::Cast<UDovahScript>(O->GetObjectPropertyValue(Addr)));
	if (FArrayProperty* A = CastField<FArrayProperty>(P))
	{
		FScriptArrayHelper H(A, Addr); FPapVal R; R.T = FPapVal::Arr; R.A = MakeShared<TArray<FPapVal>>();
		for (int32 i = 0; i < H.Num(); ++i) R.A->Add(Read(A->Inner, H.GetRawPtr(i)));
		return R;
	}
	return FPapVal();
}

bool FBlueprintHost::Run(UDovahScript* S, const FString& Func, const TArray<FPapVal>& Args, FPapVal* Ret, FPapAwait* Wait)
{
	UFunction* Fn = S ? S->FindFunction(FName(*Func)) : nullptr;   // its class, then the parents' (FName: any case)
	if (!Fn) return false;
	TArray<uint8> Buf; Buf.SetNumZeroed(Fn->ParmsSize + 16); Fn->InitializeStruct(Buf.GetData());
	FProperty* Out = nullptr; int32 k = 0;
	for (TFieldIterator<FProperty> It(Fn); It && (It->PropertyFlags & CPF_Parm); ++It)
	{
		if (It->HasAnyPropertyFlags(CPF_ReturnParm) || (It->HasAnyPropertyFlags(CPF_OutParm) && !It->HasAnyPropertyFlags(CPF_ReferenceParm))) { if (!Out) Out = *It; continue; }   // a made function's one result (ReturnValue); an array argument is by reference (CPF_ReferenceParm), not a result (it came in empty test)
		Write(*It, It->ContainerPtrToValuePtr<void>(Buf.GetData()), Args.IsValidIndex(k) ? Args[k] : FPapVal()); ++k;
	}
	const int32 Id = NextCall = ++NextId, OnCpu = Calls.Num(); Offered.Add(Id);   // a script event's PapEnter takes this id; a plain function never does

	S->ProcessEvent(Fn, Buf.GetData());
	if (Calls.Num() > OnCpu) Calls.SetNum(OnCpu);                  // a run that stopped without PapLeave / a wait (a script error): off the CPU all the same
	const bool bEvent = !Offered.Remove(Id);                       // taken: it ran as a script event (can wait)
	NextCall = 0;
	if (Ret) *Ret = Out ? Read(Out, Out->ContainerPtrToValuePtr<void>(Buf.GetData())) : FPapVal();
	Fn->DestroyStruct(Buf.GetData());
	if (bEvent && Wait)                                            // an event's result is a member; still waiting = the VM caller waits for this run (Busy)
	{
		if (Running.Contains(Id)) { WantResult.Add(Id, Func); *Wait = {S, Fn->GetFName(), Id, Func}; }
		else if (Ret) *Ret = ReadRet(S, Func);
	}
	return true;
}

FPapVal FBlueprintHost::ReadRet(UDovahScript* S, const FString& Func)
{
	FProperty* P = S ? FindFProperty<FProperty>(S->GetClass(), FName(*(Func + TEXT("__Ret")))) : nullptr;   // FScripts::RetMem
	return P ? Read(P, P->ContainerPtrToValuePtr<void>(S)) : FPapVal();
}

bool FBlueprintHost::Busy(const FPapAwait& W, FPapVal* Ret)
{
	if (Running.Contains(W.Call)) return true;
	FPapVal R; Results.RemoveAndCopyValue(W.Call, R); if (Ret) *Ret = R;   // kept the moment that run ended (PapLeave)
	return false;
}

bool FBlueprintHost::Queue(UDovahScript* S, const FString& Func, const TArray<FPapVal>& Args)
{
	if (!S || !S->FindFunction(FName(*Func))) return false;
	Pending.Add({S, Func, Args, VM ? VM->NextDepth : 0});   // its activation depth (OpenSky papyrus-activation.md: an activate native sets NextDepth)
	return true;
}

void FBlueprintHost::Tick(float Dt, int64 InBudget)
{
	Budget = InBudget;
	Latent.BeginFrame(); Latent.ProcessLatentActions(nullptr, Dt);   // the waits first (the VM's older threads wake first), then the new calls, then loops cut last tick
	Drain();
	Flush();
	Ready.Append(Later); Later.Reset(); Drain();
}

void FBlueprintHost::Drain()
{
	if (bDraining) return;                                           // a run's native flushed: the outer loop takes the new ones
	TGuardValue<bool> G(bDraining, true);
	int32 i = 0;
	for (; i < Ready.Num() && i < 100000; ++i)                       // in wait order; each with its own notebook back first (UE runs all links after all updates)
	{
		const FReady W = Ready[i]; if (W.Frame) W.Frame->Load();
		const int32 OnCpu = Calls.Num(); if (W.Call) Calls.Push(W.Call);   // the run's id back on the CPU until its next wait / PapLeave
		if (UObject* T = W.Info.CallbackTarget) if (UFunction* F = T->FindFunction(W.Info.ExecutionFunction)) { int32 Link = W.Info.Linkage; T->ProcessEvent(F, &Link); }
		if (Calls.Num() > OnCpu) Calls.SetNum(OnCpu);
	}
	Ready.RemoveAt(0, i);                                            // wake-ups past the cap wait for the next step
}

void FBlueprintHost::Flush()
{
	int32 i = 0;
	for (; i < Pending.Num() && i < 100000 && Budget > 0; ++i) { const FCall C = Pending[i]; if (!C.S.IsValid()) continue; VM->RunDepth = C.Depth; Run(C.S.Get(), C.Func, C.Args); Drain(); }   // ones queued while these run, this tick too (as the VM's new threads); natives see the call's depth. Budget spent by a loop: the rest start next tick (as the VM)
	VM->RunDepth = 0;
	Pending.RemoveAt(0, i);                                        // calls past the cap wait for the next step (were thrown away)
	Drain();
}

UDovahScript* FBlueprintHost::Cast(const FPapObj& O, UClass* Want)
{
	if (O.IsNone() || !Want) return nullptr;
	if (Want == UDovahScript::StaticClass()) return ObjOf(O);
	const FString Type = Want->GetName().LeftChop(2);              // a made class is <Script>_C
	if (VM->CastTo(FPapVal::Of(O), Type).T != FPapVal::Obj) return nullptr;   // the VM's rule (a script it does not have = None; it may attach the form's own scripts first)
	if (const TArray<UDovahScript*>* L = Objects.Find(O)) for (UDovahScript* S : *L) if (S->IsA(Want)) return S;
	UDovahScript*& H = Handles.FindOrAdd({O, Want});
	if (!H) { H = NewObject<UDovahScript>(GetTransientPackage(), Want); H->AddToRoot(); H->PapForm = int32(O.Form); H->PapAlias = O.Alias; }
	return H;
}

UDovahScript* FBlueprintHost::ObjOf(const FPapObj& O)
{
	if (O.IsNone()) return nullptr;
	if (const TArray<UDovahScript*>* L = Objects.Find(O); L && L->Num()) return (*L)[0];
	UClass* C = VM->TypeOf ? Class(VM->TypeOf(O)) : nullptr;
	return Cast(O, C ? C : UDovahScript::StaticClass());
}

// ---- the Blueprint side's helpers (UDovahScript, DovahWorld.h) ----

bool UDovahScript::PapObjEq(UObject* A, UObject* B)
{
	const UDovahScript* X = ::Cast<UDovahScript>(A); const UDovahScript* Y = ::Cast<UDovahScript>(B);
	return X && Y ? X->PapForm == Y->PapForm && X->PapAlias == Y->PapAlias : A == B;
}

UDovahScript* UDovahScript::PapCast(UObject* Obj, TSubclassOf<UDovahScript> Class)
{
	UDovahScript* S = ::Cast<UDovahScript>(Obj);
	if (!S) return nullptr;
	if (FBlueprintHost::Current) return FBlueprintHost::Current->Cast(FPapObj{uint32(S->PapForm), S->PapAlias}, Class);
	return S->IsA(Class) ? S : nullptr;
}

static const TArray<FProperty*>& FrameMembers(UClass* C, FName Prefix)   // an event's members (locals + parameters) per (class, prefix): found once (a loop saves every time round)
{
	static TMap<TPair<UClass*, FName>, TArray<FProperty*>> Found;
	if (const TArray<FProperty*>* L = Found.Find({C, Prefix})) return *L;
	TArray<FProperty*>& L = Found.Add({C, Prefix});
	const FString P = Prefix.ToString();
	for (TFieldIterator<FProperty> It(C); It; ++It) if (It->GetName().StartsWith(P)) L.Add(*It);   // its own class or a parent's: the prefix names the script that holds them
	return L;
}

void UDovahScript::PapEnter(FName Fn, FName Frame)
{
	++PapRunning.FindOrAdd(Fn);
	if (FBlueprintHost* H = FBlueprintHost::Current) { const int32 Id = H->NextCall ? H->NextCall : ++H->NextId; H->NextCall = 0; H->Offered.Remove(Id); H->Calls.Push(Id); H->Running.Add(Id); }   // this run's id
	if (!Frame.IsNone()) for (FProperty* P : FrameMembers(GetClass(), Frame)) P->ClearValue(P->ContainerPtrToValuePtr<void>(this));   // a new run: its locals at their defaults (0, "", None), as a Papyrus stack frame; the parameters are stored right after
}

TSharedPtr<FBlueprintHost::FFrame> FBlueprintHost::FFrame::Save(UObject* O, FName Prefix)
{
	static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_BP_FRAMES")) != TEXT("0");
	if (!bOn || !O || Prefix.IsNone()) return nullptr;
	const TArray<FProperty*>* L = &FrameMembers(O->GetClass(), Prefix);
	TSharedPtr<FFrame> Fr = MakeShared<FFrame>(); Fr->Obj = O;
	for (FProperty* It : *L)
		{
			void* M = FMemory::Malloc(It->GetSize(), It->GetMinAlignment()); It->InitializeValue(M);
			It->CopyCompleteValue(M, It->ContainerPtrToValuePtr<void>(O)); Fr->Saved.Add({It, M});
		}
	return Fr->Saved.Num() ? Fr : nullptr;
}
void FBlueprintHost::FFrame::Load() const { if (UObject* O = Obj.Get()) for (const TPair<FProperty*, void*>& S : Saved) S.Key->CopyCompleteValue(S.Key->ContainerPtrToValuePtr<void>(O), S.Value); }
FBlueprintHost::FFrame::~FFrame() { for (const TPair<FProperty*, void*>& S : Saved) { S.Key->DestroyValue(S.Value); FMemory::Free(S.Value); } }

struct FPapDelay : FPendingLatentAction                          // a native's wait: on the host's clock; at its end the run joins the host's Ready list
{
	float Left; FLatentActionInfo Info; TSharedPtr<FBlueprintHost::FFrame> Frame; int32 Call;
	FPapDelay(float S, const FLatentActionInfo& I, TSharedPtr<FBlueprintHost::FFrame> F, int32 C) : Left(S), Info(I), Frame(MoveTemp(F)), Call(C) {}
	virtual void UpdateOperation(FLatentResponse& R) override
	{
		Left -= R.ElapsedTime();
		static const bool bSteps = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PAP_STEP")) != TEXT("0");
		if (Left > (bSteps ? 1e-4f : 0.f)) return;                    // whole steps, as the VM (FPapVM::Tick): 15 x 1/30 s ends Wait(0.5), float drift aside
		if (FBlueprintHost* H = FBlueprintHost::Current) H->Ready.Add({Frame, Info, Call}); else R.TriggerLink(Info.ExecutionFunction, Info.Linkage, Info.CallbackTarget);
		R.DoneIf(true);
	}
};

void UDovahScript::PapWait(UObject* Ctx, const FString& Name, double Seconds, FName Frame, FLatentActionInfo LatentInfo)
{
	float W = 0;
	PapNatives::Call(*Name, nullptr, {FPapVal::Of(float(Seconds))}, &W);   // the library's own entry (traced like the VM's call)
	static int32 Run = 0;                                         // a new id per wait: two runs of one event can wait at once
	if (FBlueprintHost* H = FBlueprintHost::Current) H->Latent.AddNewAction(LatentInfo.CallbackTarget, LatentInfo.UUID ^ ((++Run & 0x7FFFFF) << 8), new FPapDelay(W, LatentInfo, FBlueprintHost::FFrame::Save(LatentInfo.CallbackTarget, Frame), H->Pop()));   // off the CPU while it waits
	else UE_LOG(LogScriptHost, Warning, TEXT("%s: no script host, the Blueprint stops here"), *Name);
}

static void Resume(const FLatentActionInfo& I)                    // go on after a latent node now (the work it waits for is done already)
{
	if (UObject* T = I.CallbackTarget) if (UFunction* F = T->FindFunction(I.ExecutionFunction)) { int32 Link = I.Linkage; T->ProcessEvent(F, &Link); }
}

void UDovahScript::PapAwait(UObject* Ctx, UDovahScript* Callee, FName Fn, int32 Before, FName Frame, FLatentActionInfo LatentInfo)
{
	FBlueprintHost* H = FBlueprintHost::Current;
	if (!H) { UE_LOG(LogScriptHost, Warning, TEXT("%s: no script host, the Blueprint stops here"), *Fn.ToString()); return; }
	H->NextCall = 0;                                               // the call made no run (None target): its id is not taken later
	if (!Callee || !H->Running.Contains(Before)) { Resume(LatentInfo); return; }   // Before = the call's id (PapBefore). It did not wait: on at once, as the VM's call returns
	H->Awaits.Add({Callee, Fn, Before, LatentInfo, FBlueprintHost::FFrame::Save(LatentInfo.CallbackTarget, Frame), H->Pop()});   // on the moment that run ends (FBlueprintHost::Left), not a frame later
}

int32 UDovahScript::PapBefore(UDovahScript* Callee, FName Fn)
{
	FBlueprintHost* H = FBlueprintHost::Current;
	return H ? (H->NextCall = ++H->NextId) : 0;
}

void UDovahScript::PapLeave(FName Fn)
{
	if (int32* N = PapRunning.Find(Fn)) --*N;
	FBlueprintHost* H = FBlueprintHost::Current;
	if (!H) return;
	const int32 Id = H->Pop(); H->Running.Remove(Id);
	if (FString F; H->WantResult.RemoveAndCopyValue(Id, F)) H->Results.Add(Id, H->ReadRet(this, F));   // a VM caller's result, before another run of this event writes the member
	H->Left(this, Fn, Id);
}

void FBlueprintHost::Left(UDovahScript* Callee, FName Fn, int32 Call)
{
	for (int32 i = 0; i < Awaits.Num(); ++i)
		if (Awaits[i].Call == Call)                                // the caller of THIS run, whatever order the runs end in
		{
			const FAwait A = Awaits[i]; Awaits.RemoveAt(i); if (A.Frame) A.Frame->Load();
			const int32 OnCpu = Calls.Num(); if (A.Caller) Calls.Push(A.Caller);
			Resume(A.Info);                                        // at once: it reads the result member before anything else runs
			if (Calls.Num() > OnCpu) Calls.SetNum(OnCpu);
			return;
		}
}

void UDovahScript::PapYield(UObject* Ctx, int32 Cost, FName Frame, FLatentActionInfo LatentInfo)
{
	FBlueprintHost* H = FBlueprintHost::Current;
	if (!H) { Resume(LatentInfo); return; }
	H->Budget -= Cost;                                             // budget left: on this tick (Drain takes it next); spent: next tick, after the new calls
	(H->Budget > 0 ? H->Ready : H->Later).Add({FBlueprintHost::FFrame::Save(LatentInfo.CallbackTarget, Frame), LatentInfo, H->Pop()});
}
