#include "PexFile.h"
#include "DovahScriptHost.h"

const TCHAR* const FPex::Codes[36] = {                 // UESP opcode table, 0x00 nop .. 0x23 array_rfindelement
	TEXT(""), TEXT("SII"), TEXT("SFF"), TEXT("SII"), TEXT("SFF"), TEXT("SII"), TEXT("SFF"), TEXT("SII"), TEXT("SFF"), TEXT("SII"),   // nop, iadd .. imod
	TEXT("SA"), TEXT("SI"), TEXT("SF"), TEXT("SA"), TEXT("SA"),                                    // not, ineg, fneg, assign, cast
	TEXT("SAA"), TEXT("SAA"), TEXT("SAA"), TEXT("SAA"), TEXT("SAA"),                               // cmp_eq, cmp_lt, cmp_le, cmp_gt, cmp_ge
	TEXT("L"), TEXT("AL"), TEXT("AL"),                                                             // jmp, jmpt, jmpf
	TEXT("NSS*"), TEXT("NS*"), TEXT("NNS*"), TEXT("A"),                                            // callmethod, callparent, callstatic, return
	TEXT("SQQ"), TEXT("NSS"), TEXT("NSA"),                                                         // strcat, propget, propset
	TEXT("Su"), TEXT("SS"), TEXT("SSI"), TEXT("SIA"), TEXT("SSII"), TEXT("SSII")};                 // array_create .. array_rfindelement

int32 FPex::Args(uint8 Op)
{
	int32 N = 0;
	for (const TCHAR* c = Codes[Op]; *c; ++c) N += *c != '*';
	return N;
}

namespace
{
	// Text bytes are Windows-1252: 0x80..0x9F are these characters (the five bytes it leaves unused stay themselves);
	// every other byte is the character of the same number.
	const uint16 Cp1252[32] = {0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
		0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};
	TCHAR FromByte(uint8 c) { return c >= 0x80 && c < 0xA0 ? TCHAR(Cp1252[c - 0x80]) : TCHAR(c); }
	int32 ToByte(TCHAR c)                            // -1: not a Windows-1252 character
	{
		if (c < 0x80 || (c >= 0xA0 && c < 0x100)) return c;
		for (int32 k = 0; k < 32; ++k) if (Cp1252[k] == c) return 0x80 + k;
		return -1;
	}

	struct FReader
	{
		const TArray<uint8>& B; int64 At = 0; bool bBad = false;
		uint64 Big(int32 Size)
		{
			if (At + Size > B.Num()) { bBad = true; At = B.Num(); return 0; }
			uint64 V = 0; while (Size--) V = V << 8 | B[At++];
			return V;
		}
		uint8 U8() { return uint8(Big(1)); } uint16 U16() { return uint16(Big(2)); } uint32 U32() { return uint32(Big(4)); }
		FString Text()                               // uint16 length, then the bytes
		{
			const int32 L = U16();
			if (At + L > B.Num()) { bBad = true; At = B.Num(); return FString(); }
			FString S; S.Reserve(L);
			for (int32 k = 0; k < L; ++k) S.AppendChar(FromByte(B[At++]));
			return S;
		}
	};

	struct FWriter
	{
		TArray<uint8>& B;
		void Big(uint64 V, int32 Size) { while (Size--) B.Add(uint8(V >> 8 * Size)); }
		bool Text(const FString& S)
		{
			Big(S.Len(), 2);
			for (TCHAR c : S) { const int32 b = ToByte(c); if (b < 0) return false; B.Add(uint8(b)); }
			return true;
		}
	};

	struct FExactKeys : TDefaultMapKeyFuncs<FString, int32, false>   // the string table tells "Foo" from "foo"
	{
		static bool Matches(const FString& A, const FString& B) { return A.Equals(B, ESearchCase::CaseSensitive); }
		static uint32 GetKeyHash(const FString& K) { return FCrc::StrCrc32(*K); }
	};
}

FString FPex::FValue::Text() const
{
	if (Type == 1) return TEXT("@") + S;
	if (Type == 3) return FString::FromInt(I);
	if (Type == 4) { uint32 Bits; FMemory::Memcpy(&Bits, &F, 4); return FString::Printf(TEXT("f:%08x"), Bits); }
	if (Type == 5) return B ? TEXT("true") : TEXT("false");
	if (Type != 2) return TEXT("none");
	FString O = TEXT("\"");
	for (TCHAR c : S) O += c >= 32 && c < 127 && c != '"' && c != '\\' ? FString::Chr(c) : FString::Printf(TEXT("\\u%04x"), uint32(c));
	return O + TEXT("\"");
}

bool FPex::Load(const TArray<uint8>& Bytes, FString& Error)
{
	FReader R{Bytes};
	if (R.U32() != 0xFA57C0DE) { Error = TEXT("not a .pex"); return false; }
	Major = R.U8(); Minor = R.U8(); GameId = R.U16(); CompileTime = R.Big(8);
	Source = R.Text(); User = R.Text(); Machine = R.Text();
	Strings.SetNum(R.U16());
	for (FString& S : Strings) S = R.Text();
	auto Str = [&]() { const uint16 i = R.U16(); if (i < Strings.Num()) return Strings[i]; R.bBad = true; return FString(); };
	HasDebug = R.U8();
	if (HasDebug)
	{
		DebugTime = R.Big(8);
		Debug.SetNum(R.U16());
		for (FDebugFunction& D : Debug)
		{
			D.Object = Str(); D.State = Str(); D.Function = Str(); D.Type = R.U8();
			D.Lines.SetNum(R.U16());
			for (uint16& L : D.Lines) L = R.U16();
		}
	}
	UserFlagNames.SetNum(R.U16());
	for (TPair<FString, uint8>& U : UserFlagNames) { U.Key = Str(); U.Value = R.U8(); }

	auto Value = [&]() {
		FValue V; V.Type = R.U8();
		switch (V.Type)
		{
		case 0: break;
		case 1: case 2: V.S = Str(); break;
		case 3: V.I = int32(R.U32()); break;
		case 4: { const uint32 b = R.U32(); FMemory::Memcpy(&V.F, &b, 4); break; }
		case 5: V.I = R.U8(); V.B = V.I != 0; break;
		default: R.bBad = true;
		}
		return V; };
	auto Body = [&](FFunction& F) {                  // a Function: everything after its name
		F.Return = Str(); F.Doc = Str(); F.UserFlags = R.U32(); F.Flags = R.U8();
		for (TArray<TPair<FString, FString>>* L : {&F.Params, &F.Locals})
		{
			L->SetNum(R.U16());
			for (TPair<FString, FString>& P : *L) { P.Key = Str(); P.Value = Str(); }
		}
		F.Code.SetNum(R.U16());
		for (FOp& O : F.Code)
		{
			O.Op = R.U8();
			if (O.Op >= 36) { R.bBad = true; return; }
			O.Args.SetNum(Args(O.Op));
			for (FValue& A : O.Args) A = Value();
			if (!Counted(O.Op)) continue;
			const FValue N = Value();
			if (N.Type != 3 || N.I < 0 || N.I > Bytes.Num()) { R.bBad = true; return; }
			O.Extra.SetNum(N.I);
			for (FValue& A : O.Extra) A = Value();
		} };

	Objects.SetNum(R.U16());
	for (FObject& O : Objects)
	{
		O.Name = Str();
		const int64 Start = R.At; const uint32 Size = R.U32();   // the size counts its own 4 bytes
		O.Parent = Str(); O.Doc = Str(); O.UserFlags = R.U32(); O.AutoState = Str();
		O.Vars.SetNum(R.U16());
		for (FVariable& V : O.Vars) { V.Name = Str(); V.Type = Str(); V.UserFlags = R.U32(); V.Init = Value(); }
		O.Props.SetNum(R.U16());
		for (FProperty& P : O.Props)
		{
			P.Name = Str(); P.Type = Str(); P.Doc = Str(); P.UserFlags = R.U32(); P.Flags = R.U8();
			if (P.Flags & 4) P.AutoVar = Str();
			if ((P.Flags & 5) == 1) { P.Get = O.Functions.Num(); FFunction& F = O.Functions.AddDefaulted_GetRef(); F.Name = P.Name + TEXT(".get"); Body(F); }
			if ((P.Flags & 6) == 2) { P.Set = O.Functions.Num(); FFunction& F = O.Functions.AddDefaulted_GetRef(); F.Name = P.Name + TEXT(".set"); Body(F); }
		}
		O.States.SetNum(R.U16());
		for (TPair<FString, int32>& St : O.States)
		{
			St.Key = Str(); St.Value = R.U16();
			for (int32 k = 0; k < St.Value && !R.bBad; ++k) { FFunction& F = O.Functions.AddDefaulted_GetRef(); F.Name = Str(); F.State = St.Key; Body(F); }
		}
		if (!R.bBad && R.At - Start != Size) { Error = FString::Printf(TEXT("object %s: size %u, read %lld"), *O.Name, Size, R.At - Start); return false; }
	}
	if (R.bBad) { Error = FString::Printf(TEXT("cut off or bad value at byte %lld of %d"), R.At, Bytes.Num()); return false; }
	if (R.At != Bytes.Num()) { Error = FString::Printf(TEXT("%lld bytes left"), Bytes.Num() - R.At); return false; }
	return true;
}

bool FPex::Save(TArray<uint8>& Bytes, FString& Error) const
{
	TMap<FString, int32, FDefaultSetAllocator, FExactKeys> Index;
	for (int32 i = Strings.Num() - 1; i >= 0; --i) Index.Add(Strings[i], i);   // a string that is in the table twice: the first
	Bytes.Reset();
	FWriter W{Bytes};
	auto Text = [&](const FString& S) { if (!W.Text(S)) Error = TEXT("not Windows-1252: ") + S; };
	auto Str = [&](const FString& S) { const int32* i = Index.Find(S); if (!i) Error = TEXT("not in the string table: ") + S; W.Big(i ? *i : 0, 2); };
	W.Big(0xFA57C0DE, 4); W.Big(Major, 1); W.Big(Minor, 1); W.Big(GameId, 2); W.Big(CompileTime, 8);
	Text(Source); Text(User); Text(Machine);
	W.Big(Strings.Num(), 2);
	for (const FString& S : Strings) Text(S);
	W.Big(HasDebug, 1);
	if (HasDebug)
	{
		W.Big(DebugTime, 8); W.Big(Debug.Num(), 2);
		for (const FDebugFunction& D : Debug)
		{
			Str(D.Object); Str(D.State); Str(D.Function); W.Big(D.Type, 1); W.Big(D.Lines.Num(), 2);
			for (uint16 L : D.Lines) W.Big(L, 2);
		}
	}
	W.Big(UserFlagNames.Num(), 2);
	for (const TPair<FString, uint8>& U : UserFlagNames) { Str(U.Key); W.Big(U.Value, 1); }

	auto Value = [&](const FValue& V) {
		W.Big(V.Type, 1);
		if (V.Type == 1 || V.Type == 2) Str(V.S);
		else if (V.Type == 3) W.Big(uint32(V.I), 4);
		else if (V.Type == 4) { uint32 b; FMemory::Memcpy(&b, &V.F, 4); W.Big(b, 4); }
		else if (V.Type == 5) W.Big(uint8(V.I), 1); };
	auto Body = [&](const FFunction& F) {
		Str(F.Return); Str(F.Doc); W.Big(F.UserFlags, 4); W.Big(F.Flags, 1);
		for (const TArray<TPair<FString, FString>>* L : {&F.Params, &F.Locals})
		{
			W.Big(L->Num(), 2);
			for (const TPair<FString, FString>& P : *L) { Str(P.Key); Str(P.Value); }
		}
		W.Big(F.Code.Num(), 2);
		for (const FOp& O : F.Code)
		{
			W.Big(O.Op, 1);
			for (const FValue& A : O.Args) Value(A);
			if (!Counted(O.Op)) continue;
			FValue N; N.Type = 3; N.I = O.Extra.Num(); Value(N);
			for (const FValue& A : O.Extra) Value(A);
		} };

	W.Big(Objects.Num(), 2);
	for (const FObject& O : Objects)
	{
		Str(O.Name);
		const int32 Start = Bytes.Num(); W.Big(0, 4);  // size, filled in below
		Str(O.Parent); Str(O.Doc); W.Big(O.UserFlags, 4); Str(O.AutoState);
		W.Big(O.Vars.Num(), 2);
		for (const FVariable& V : O.Vars) { Str(V.Name); Str(V.Type); W.Big(V.UserFlags, 4); Value(V.Init); }
		W.Big(O.Props.Num(), 2);
		int32 Next = 0;                              // the first state function: after the property ones
		for (const FProperty& P : O.Props)
		{
			Str(P.Name); Str(P.Type); Str(P.Doc); W.Big(P.UserFlags, 4); W.Big(P.Flags, 1);
			if (P.Flags & 4) Str(P.AutoVar);
			for (int32 f : {P.Get, P.Set}) if (f >= 0) { Body(O.Functions[f]); ++Next; }
		}
		W.Big(O.States.Num(), 2);
		for (const TPair<FString, int32>& St : O.States)
		{
			Str(St.Key); W.Big(St.Value, 2);
			for (int32 k = 0; k < St.Value; ++k, ++Next)
			{
				if (Next >= O.Functions.Num()) { Error = TEXT("states list more functions than there are"); return false; }
				Str(O.Functions[Next].Name); Body(O.Functions[Next]);
			}
		}
		const uint32 Size = Bytes.Num() - Start;
		for (int32 k = 0; k < 4; ++k) Bytes[Start + k] = uint8(Size >> 8 * (3 - k));
	}
	return Error.IsEmpty();
}

FString FPex::Dump() const
{
	auto Pairs = [](const TArray<TPair<FString, FString>>& L) { return FString::JoinBy(L, TEXT(","), [](const TPair<FString, FString>& P) { return P.Key + TEXT(":") + P.Value; }); };
	FString O;
	for (const FObject& Ob : Objects)
	{
		O += FString::Printf(TEXT("object %s parent %s auto %s\n"), *Ob.Name, *Ob.Parent, *Ob.AutoState);
		for (const FVariable& V : Ob.Vars) O += FString::Printf(TEXT("var %s %s %s\n"), *V.Name, *V.Type, *V.Init.Text());
		for (const FProperty& P : Ob.Props)
			O += FString::Printf(TEXT("prop %s %s%s%s%s\n"), *P.Type, *P.Name, P.Flags & 4 ? *(TEXT(" auto ") + P.AutoVar) : TEXT(""), P.Get >= 0 ? TEXT(" get") : TEXT(""), P.Set >= 0 ? TEXT(" set") : TEXT(""));
		for (const FFunction& F : Ob.Functions)
		{
			O += FString::Printf(TEXT("func %s state %s ret %s%s%s params %s locals %s\n"), *F.Name, *F.State, *F.Return, F.Global() ? TEXT(" global") : TEXT(""), F.Native() ? TEXT(" native") : TEXT(""), *Pairs(F.Params), *Pairs(F.Locals));
			for (const FOp& Op : F.Code)
			{
				O += FString::Printf(TEXT("  %02x"), Op.Op);
				for (const FValue& V : Op.Args) O += TEXT(" ") + V.Text();
				if (Counted(Op.Op)) { O += TEXT(" ["); for (const FValue& V : Op.Extra) O += TEXT(" ") + V.Text(); O += TEXT(" ]"); }
				O += TEXT("\n");
			}
		}
	}
	return O;
}

// ---- Scripts -> Blueprints (editor only) ------------------------------------------------------------------------------
// Each script becomes <Folder>/<Name>; its parent script's Blueprint is its parent class (UDovahScript at the top).
//  - Variables -> member variables; an auto property's variable is named as the property (set per object). Other
//    properties -> <Prop>_get / <Prop>_set functions.
//  - Each function -> a function graph: a chain of nodes per instruction (the rules of the author's earlier Python VM). Parameters come in on
//    the entry pins and are copied into locals of their own names (Papyrus may assign to them). Every return stores its
//    value in the local __Ret and goes to the one result node. Jumps -> Branch nodes. A function a parent script also
//    has is an override (made the engine's way: from the parent's class; the parent's pin names are kept).
//  - Native functions call the native library node <Script>_<Function> (UDovahNatives, DovahNatives.h), the same code the
//    script runner uses. The compiler-made GotoState /
//    GetState (the same in 14,618 of 14,619 scripts) are UDovahScript's own, not copied.
//  - A function of a state other than the empty one is named <Function>_S_<State>.
// ponytail: a call picks its state's version (the state switch, below); a native that waits (Utility.Wait) goes through PapWait;
// fragment scripts are made one Blueprint each here (pattern sharing is the next step).
#if WITH_EDITOR
#include "DovahWorld.h"
#include "DovahNatives.h"
#include "Misc/PackageName.h"
#include "Misc/SecureHash.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/CompilerResultsLog.h"
#include "EdGraphSchema_K2.h"
#include "K2Node_FunctionEntry.h"
#include "K2Node_FunctionResult.h"
#include "K2Node_CallFunction.h"
#include "K2Node_CustomEvent.h"
#include "K2Node_CallArrayFunction.h"
#include "K2Node_CallParentFunction.h"
#include "K2Node_VariableGet.h"
#include "K2Node_VariableSet.h"
#include "K2Node_IfThenElse.h"
#include "K2Node_DynamicCast.h"
#include "K2Node_Self.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/KismetStringLibrary.h"
#include "Kismet/KismetArrayLibrary.h"
#include "Engine/Blueprint.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogPex, Log, All);

namespace PexBP
{
	using FFunction = FPex::FFunction; using FObject = FPex::FObject; using FValue = FPex::FValue; using FOp = FPex::FOp;

	bool Is(const FString& A, const TCHAR* B) { return A.Equals(B, ESearchCase::IgnoreCase); }
	FName Clean(const FString& N) { return FName(*N.Replace(TEXT("::"), TEXT("__")).Replace(TEXT("."), TEXT("_")).Replace(TEXT(":"), TEXT("_"))); }
	FName FuncName(const FFunction& F) { return F.State.IsEmpty() ? Clean(F.Name) : FName(*(Clean(F.Name).ToString() + TEXT("_S_") + Clean(F.State).ToString())); }
	bool Shared(const FFunction& F) { return !F.Native() && F.State.IsEmpty() && (Is(F.Name, TEXT("GotoState")) || Is(F.Name, TEXT("GetState"))); }
	bool IsData(const UEdGraphPin* P) { return P->PinType.PinCategory != UEdGraphSchema_K2::PC_Exec && P->PinName != UEdGraphSchema_K2::PN_Self; }
	const FName Ret(TEXT("__Ret"));

	struct FScripts                                      // the scripts and their Blueprints
	{
		const TMap<FString, FPex>& All;
		TMap<FString, UBlueprint*> BPs;                  // lower-case name -> Blueprint
		FString Folder;                                  // where made ones are: a script not made in this run is used from there

		const FObject* Obj(const FString& Name) const { const FPex* P = All.Find(Name.ToLower()); return P && P->Objects.Num() ? &P->Objects[0] : nullptr; }
		UClass* Class(const FString& Script) const
		{
			if (UBlueprint* const* B = BPs.Find(Script.ToLower())) return (*B)->GeneratedClass.Get();
			const FObject* O = Obj(Script); if (!O || Folder.IsEmpty()) return nullptr;
			UBlueprint* L = LoadObject<UBlueprint>(nullptr, *(Folder / O->Name + TEXT(".") + O->Name), nullptr, LOAD_NoWarn | LOAD_Quiet);   // made in an earlier run
			return L ? L->GeneratedClass.Get() : nullptr;
		}
		FEdGraphPinType Pin(FString T) const
		{
			FEdGraphPinType P;
			if (T.EndsWith(TEXT("[]"))) { P.ContainerType = EPinContainerType::Array; T.LeftChopInline(2); }
			if (Is(T, TEXT("int"))) P.PinCategory = UEdGraphSchema_K2::PC_Int;
			else if (Is(T, TEXT("float"))) { P.PinCategory = UEdGraphSchema_K2::PC_Real; P.PinSubCategory = UEdGraphSchema_K2::PC_Double; }
			else if (Is(T, TEXT("bool"))) P.PinCategory = UEdGraphSchema_K2::PC_Boolean;
			else if (Is(T, TEXT("string"))) P.PinCategory = UEdGraphSchema_K2::PC_String;
			else { P.PinCategory = UEdGraphSchema_K2::PC_Object; UClass* C = Class(T); P.PinSubCategoryObject = C ? C : UDovahScript::StaticClass(); }
			return P;
		}
		template<class R> const R* Walk(const FString& Script, TFunctionRef<const R*(const FObject&)> Each) const   // the script, then its parents
		{
			FString S = Script;
			for (int32 d = 0; d < 64 && !S.IsEmpty(); ++d) { const FObject* O = Obj(S); if (!O) break; if (const R* X = Each(*O)) return X; S = O->Parent; }
			return nullptr;
		}
		const FFunction* Func(const FString& Script, const FString& Name, FString& Owner) const   // the empty state's, as the earlier Python VM's find
		{
			return Walk<FFunction>(Script, [&](const FObject& O) -> const FFunction* { for (const FFunction& F : O.Functions) if (F.State.IsEmpty() && F.Name.Equals(Name, ESearchCase::IgnoreCase)) { Owner = O.Name; return &F; } return nullptr; });
		}
		const FPex::FProperty* Prop(const FString& Script, const FString& Name) const
		{
			return Walk<FPex::FProperty>(Script, [&](const FObject& O) -> const FPex::FProperty* { for (const FPex::FProperty& P : O.Props) if (P.Name.Equals(Name, ESearchCase::IgnoreCase)) return &P; return nullptr; });
		}
		const FPex::FVariable* Member(const FString& Script, const FString& Var, FName* BPName = nullptr) const
		{
			return Walk<FPex::FVariable>(Script, [&](const FObject& O) -> const FPex::FVariable* {
				for (const FPex::FVariable& V : O.Vars) if (V.Name.Equals(Var, ESearchCase::IgnoreCase)) { if (BPName) *BPName = VarName(O, V.Name); return &V; }
				return nullptr; });
		}
		static FName VarName(const FObject& O, const FString& Var)
		{
			for (const FPex::FProperty& P : O.Props) if ((P.Flags & 4) && P.AutoVar.Equals(Var, ESearchCase::IgnoreCase)) return Clean(P.Name);
			return Clean(Var);
		}
		// Events (author's choice, 2026-11-07): a function that can wait (calls a waiting native, or a function that can) is a custom
		// event, so are the engine's events (the base scripts' empty On* functions, onBeginState / onEndState). By name over
		// every script, so a name is an event in every script that has it (a custom event may only override a custom event,
		// UE 5.8 K2Node_CustomEvent.cpp:360-380). ponytail: a mod adding a waiting override of a function its parent made as a
		// function needs the parent made again.
		TSet<FString> Events;
		void FindEvents()
		{
			TSet<FString> Wait;
			for (const TPair<FString, FPex>& P : All) for (const FObject& O : P.Value.Objects)
			{
				bool bBase = false; for (const FFunction& F : O.Functions) bBase |= F.Native();
				if (bBase) for (const FFunction& F : O.Functions) if (!F.Native() && F.Code.IsEmpty() && F.Name.StartsWith(TEXT("on"), ESearchCase::IgnoreCase)) Events.Add(F.Name.ToLower());
			}
			Events.Add(TEXT("onbeginstate")); Events.Add(TEXT("onendstate"));
			for (bool bMore = true; bMore; )
			{
				bMore = false;
				for (const TPair<FString, FPex>& P : All) for (const FObject& O : P.Value.Objects) for (const FFunction& F : O.Functions)
				{
					const FString N = F.Name.ToLower();
					if (F.Native() || Shared(F) || Wait.Contains(N)) continue;
					for (const FOp& Op : F.Code)
					{
						if (Op.Op == 0x14 && Op.Args.Num() && Op.Args[0].I <= 0) { Wait.Add(N); bMore = true; break; }   // a loop: it gives way (PapYield), so it waits like a latent call
						if (Op.Op < 0x17 || Op.Op > 0x19 || Op.Args.Num() < 2) continue;
						const FString Fn = (Op.Op == 0x19 ? Op.Args[1].S : Op.Args[0].S).ToLower();
						if ((Op.Op == 0x19 && PapNatives::IsLatent(Op.Args[0].S.ToLower() + TEXT(".") + Fn)) || Wait.Contains(Fn)) { Wait.Add(N); bMore = true; break; }
					}
				}
			}
			Events.Append(Wait);
		}
		bool IsEvent(const FFunction& F) const { return !F.Native() && !Shared(F) && Events.Contains(F.Name.ToLower()); }
		FName Name(const FString& Owner, const FFunction& F) const   // its graph / event name: an event named like a native up its chain (default2StateActivator.SetOpen) gets _Ev (a custom event may not share a parent function's name)
		{
			const FName N = FuncName(F);
			if (!IsEvent(F)) return N;
			const FObject* O = Obj(Owner);
			const bool bClash = O && Walk<FFunction>(O->Parent, [&](const FObject& P) -> const FFunction* { for (const FFunction& X : P.Functions) if (X.Native() && X.Name.Equals(F.Name, ESearchCase::IgnoreCase)) return &X; return nullptr; });
			return bClash ? FName(*(N.ToString() + TEXT("_Ev"))) : N;
		}
		const FFunction* FuncIn(const FString& Script, const FString& Name, const FString& State, FString& Owner) const   // a version of Name in that state, along the chain
		{
			return Walk<FFunction>(Script, [&](const FObject& O) -> const FFunction* { for (const FFunction& F : O.Functions) if (F.Name.Equals(Name, ESearchCase::IgnoreCase) && F.State.Equals(State, ESearchCase::IgnoreCase)) { Owner = O.Name; return &F; } return nullptr; });
		}
		TArray<FString> StatesOf(const FString& Script, const FString& Name) const   // the states that have a version of Name, this script first (CK wiki order)
		{
			TArray<FString> Out;
			Walk<FFunction>(Script, [&](const FObject& O) -> const FFunction* { for (const FFunction& F : O.Functions) if (!F.State.IsEmpty() && F.Name.Equals(Name, ESearchCase::IgnoreCase) && !Out.ContainsByPredicate([&](const FString& X) { return X.Equals(F.State, ESearchCase::IgnoreCase); })) Out.Add(F.State); return nullptr; });
			return Out;
		}
		FString TopOwner(const FString& Script, const FString& Name) const          // the first script up the chain that has Name (any state): it holds the event's result member
		{
			FString Top; Walk<FFunction>(Script, [&](const FObject& O) -> const FFunction* { for (const FFunction& F : O.Functions) if (F.Name.Equals(Name, ESearchCase::IgnoreCase)) { Top = O.Name; break; } return nullptr; });
			return Top;
		}
		static FName Mem(const FObject& O, const FFunction& F, const FString& Var) { return FName(*(Clean(O.Name).ToString() + TEXT("_") + FuncName(F).ToString() + TEXT("__") + Clean(Var).ToString())); }   // an event's local / parameter, as a member
		static FName RetMem(const FString& Fn) { return FName(*(Clean(Fn).ToString() + TEXT("__Ret"))); }   // an event's result, read by its caller
	};

	template<class T> T* Node(UEdGraph* G, int32 X, int32 Y, TFunctionRef<void(T*)> Setup)
	{
		T* N = NewObject<T>(G); N->CreateNewGuid(); N->NodePosX = X; N->NodePosY = Y;
		Setup(N); G->AddNode(N, false, false); N->PostPlacedNewNode(); N->AllocateDefaultPins();
		return N;
	}

	// One function's graph.
	struct FGraph
	{
		const FScripts& S; UBlueprint* BP; UEdGraph* G; const FObject& Ob; const FFunction& F; TArray<FString>& Errs;
		TMap<FString, FString> Locals;                   // lower name -> Papyrus type (parameters + locals)
		bool bEvent = false;                             // an event graph: locals, parameters and the result are members (FScripts::Mem / RetMem)
		int32 X = 0, Y = 0;
		const UEdGraphSchema_K2* K2 = GetDefault<UEdGraphSchema_K2>();

		void Link(UEdGraphPin* A, UEdGraphPin* B)
		{
			if (A && B && !K2->TryCreateConnection(A, B)) Errs.Add(FString::Printf(TEXT("cannot link %s.%s -> %s.%s"), *A->GetOwningNode()->GetNodeTitle(ENodeTitleType::ListView).ToString(), *A->PinName.ToString(), *B->GetOwningNode()->GetNodeTitle(ENodeTitleType::ListView).ToString(), *B->PinName.ToString()));
		}
		FString TypeOf(const FValue& V) const
		{
			switch (V.Type)
			{
			case 1:
				if (Is(V.S, TEXT("self"))) return Ob.Name;
				if (Is(V.S, TEXT("::state"))) return TEXT("String");
				if (const FString* L = Locals.Find(V.S.ToLower())) return *L;
				if (const FPex::FVariable* M = S.Member(Ob.Name, V.S)) return M->Type;
				return TEXT("None");
			case 2: return TEXT("String"); case 3: return TEXT("Int"); case 4: return TEXT("Float"); case 5: return TEXT("Bool");
			default: return TEXT("None");
			}
		}
		void Ref(FMemberReference& R, const FString& Var)   // a local, ::State, or a member on the chain
		{
			if (Is(Var, TEXT("::state"))) { R.SetSelfMember(GET_MEMBER_NAME_CHECKED(UDovahScript, PapState)); return; }   // self's (an external member needs a target pin)
			const FName L = Var == Ret.ToString() ? Ret : Clean(Var);
			if (L == Ret || Locals.Contains(Var.ToLower()))
			{
				if (bEvent) { R.SetSelfMember(L == Ret ? FScripts::RetMem(F.Name) : FScripts::Mem(Ob, F, Var)); return; }
				R.SetLocalMember(L, G->GetName(), FBlueprintEditorUtils::FindLocalVariableGuidByName(BP, G, L)); return;
			}
			FName M; if (S.Member(Ob.Name, Var, &M)) { R.SetSelfMember(M); return; }
			Errs.Add(TEXT("unknown variable ") + Var); R.SetSelfMember(Clean(Var));
		}
		UEdGraphPin* Read(const FValue& V)                // a variable or self -> a pin (null: a literal, or ::NoneVar)
		{
			if (V.Type != 1 || Is(V.S, TEXT("::nonevar"))) return nullptr;
			if (Is(V.S, TEXT("self"))) return Node<UK2Node_Self>(G, X - 200, Y += 70, [](UK2Node_Self*) {})->FindPin(UEdGraphSchema_K2::PN_Self);
			return Node<UK2Node_VariableGet>(G, X - 220, Y += 70, [&](UK2Node_VariableGet* N) { Ref(N->VariableReference, V.S); })->GetValuePin();
		}
		void Feed(const FValue& V, UEdGraphPin* P)        // an operand into input P (a literal: P's default; None: unlinked)
		{
			if (!P) return;
			if (V.Type == 1) Link(Read(V), P);
			else if (V.Type == 2) P->DefaultValue = V.S;
			else if (V.Type == 3) P->DefaultValue = FString::FromInt(V.I);
			else if (V.Type == 4) P->DefaultValue = FString::Printf(TEXT("%.9g"), V.F);
			else if (V.Type == 5) P->DefaultValue = V.B ? TEXT("true") : TEXT("false");
		}
		UK2Node_CallFunction* Call(UClass* C, FName Fn, int32 Kind = 0)   // Kind: 0 plain, 1 array function, 2 parent call
		{
			UFunction* U = C ? C->FindFunctionByName(Fn) : nullptr;
			if (!U) { Errs.Add(FString::Printf(TEXT("no function %s.%s"), C ? *C->GetName() : TEXT("?"), *Fn.ToString())); return nullptr; }
			auto Set = [U](UK2Node_CallFunction* N) { N->SetFromFunction(U); };
			if (Kind == 2) return Node<UK2Node_CallParentFunction>(G, X, Y += 120, Set);
			if (Kind == 1) return Node<UK2Node_CallArrayFunction>(G, X, Y += 120, Set);
			return Node<UK2Node_CallFunction>(G, X, Y += 120, Set);
		}
		UEdGraphPin* Pure(UClass* C, const TCHAR* Fn, std::initializer_list<FValue> Ins)   // a pure call on operands -> its result
		{
			UK2Node_CallFunction* N = Call(C, Fn); if (!N) return nullptr;
			int32 k = 0; for (UEdGraphPin* P : N->Pins) if (P->Direction == EGPD_Input && IsData(P) && k < int32(Ins.size())) Feed(Ins.begin()[k++], P);
			return N->FindPin(UEdGraphSchema_K2::PN_ReturnValue, EGPD_Output);
		}
		UEdGraphNode* Store(const FValue& Dest, UEdGraphPin* Src, const FValue* Literal = nullptr)   // -> the Set node (null for ::NoneVar)
		{
			if (Dest.Type != 1 || Is(Dest.S, TEXT("::nonevar"))) return nullptr;
			UK2Node_VariableSet* N = Node<UK2Node_VariableSet>(G, X, 0, [&](UK2Node_VariableSet* N) { Ref(N->VariableReference, Dest.S); });
			UEdGraphPin* P = nullptr; for (UEdGraphPin* Q : N->Pins) if (Q->Direction == EGPD_Input && IsData(Q)) P = Q;
			if (Src) Link(Src, P); else if (Literal) Feed(*Literal, P);
			return N;
		}
		UEdGraphNode* Assign(const FValue& Dest, const FValue& Src) { UEdGraphPin* P = Read(Src); return P ? Store(Dest, P) : Store(Dest, nullptr, &Src); }
		FValue Var(const FString& Name) const { FValue V; V.Type = 1; V.S = Name; return V; }
	};

	// One instruction -> its nodes. First: where exec comes in (null: none made). Exits: (exec out, the instruction it
	// goes to). Pass: where an instruction with no node goes (-2: the result node).
	void Instruction(const FScripts& S, FGraph& Gr, int32 i, UEdGraphNode*& First, TArray<TPair<UEdGraphPin*, int32>>& Exits, int32& Pass)
	{
		const FOp& Op = Gr.F.Code[i]; const TArray<FValue>& A = Op.Args;
		UEdGraphPin* Next = nullptr;
		auto Seq = [&](UEdGraphNode* Nd) { if (!Nd) return; if (!First) First = Nd; else Gr.Link(Next, Nd->FindPin(UEdGraphSchema_K2::PN_Execute)); Next = Nd->FindPin(UEdGraphSchema_K2::PN_Then); };
		UClass* M = UKismetMathLibrary::StaticClass(); UClass* Pap = UDovahScript::StaticClass();
		auto T = [&](int32 k) { return Gr.TypeOf(A[k]).ToLower(); };
		auto Num = [](uint8 Type) { FValue V; V.Type = Type; return V; };   // 0 / 0.0
		auto Truth = [&](const FValue& V, const FString& Ty) {   // a value as a bool: not 0, not "", not None
			if (Ty == TEXT("int") || Ty == TEXT("float")) return Gr.Pure(M, Ty == TEXT("int") ? TEXT("NotEqual_IntInt") : TEXT("NotEqual_DoubleDouble"), {V, Num(Ty == TEXT("int") ? 3 : 4)});
			return Gr.Pure(Pap, Ty == TEXT("string") ? TEXT("PapStrBool") : TEXT("PapObjBool"), {V}); };
		switch (Op.Op)
		{
		case 0: break;
		case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9:
		{
			static const TCHAR* Fn[] = {nullptr, TEXT("Add_IntInt"), TEXT("Add_DoubleDouble"), TEXT("Subtract_IntInt"), TEXT("Subtract_DoubleDouble"), TEXT("Multiply_IntInt"), TEXT("Multiply_DoubleDouble"), TEXT("PapIDiv"), TEXT("PapFDiv"), TEXT("PapIMod")};
			Seq(Gr.Store(A[0], Gr.Pure(Op.Op >= 7 ? Pap : M, Fn[Op.Op], {A[1], A[2]}))); break;
		}
		case 10:                                                 // not: a value that is not a bool, its truth first (as the branches do)
			if (A[1].Type == 1 && T(1) != TEXT("bool")) { UK2Node_CallFunction* Nt = Gr.Call(M, TEXT("Not_PreBool")); if (Nt) { Gr.Link(Truth(A[1], T(1)), Nt->FindPin(TEXT("A"))); Seq(Gr.Store(A[0], Nt->GetReturnValuePin())); } }
			else Seq(Gr.Store(A[0], Gr.Pure(M, TEXT("Not_PreBool"), {A[1]})));
			break;
		case 11: Seq(Gr.Store(A[0], Gr.Pure(M, TEXT("Subtract_IntInt"), {Num(3), A[1]}))); break;
		case 12: Seq(Gr.Store(A[0], Gr.Pure(M, TEXT("Subtract_DoubleDouble"), {Num(4), A[1]}))); break;
		case 13: Seq(Gr.Assign(A[0], A[1])); break;
		case 14:                                                 // cast to the destination's type
		{
			const FString D = T(0), Sr = T(1);
			if (D == Sr) { Seq(Gr.Assign(A[0], A[1])); break; }
			if (D == TEXT("bool")) { Seq(Gr.Store(A[0], Truth(A[1], Sr))); break; }
			const TCHAR* Fn = nullptr; UClass* C = Pap;
			if (D == TEXT("int")) Fn = Sr == TEXT("float") ? TEXT("PapFloatInt") : Sr == TEXT("string") ? TEXT("PapStrInt") : Sr == TEXT("bool") ? (C = M, TEXT("Conv_BoolToInt")) : nullptr;
			else if (D == TEXT("float")) Fn = Sr == TEXT("int") ? (C = M, TEXT("Conv_IntToDouble")) : Sr == TEXT("string") ? TEXT("PapStrFloat") : Sr == TEXT("bool") ? (C = M, TEXT("Conv_BoolToDouble")) : nullptr;
			else if (D == TEXT("string")) Fn = Sr == TEXT("int") ? TEXT("PapIntStr") : Sr == TEXT("float") ? TEXT("PapFloatStr") : Sr == TEXT("bool") ? TEXT("PapBoolStr") : TEXT("PapObjStr");
			if (Fn) { Seq(Gr.Store(A[0], Gr.Pure(C, Fn, {A[1]}))); break; }
			UClass* To = D.EndsWith(TEXT("[]")) ? nullptr : S.Class(D);
			UClass* From = S.Class(Sr);
			if (To && From && !From->IsChildOf(To) && A[1].Type == 1)   // a down cast: None when the object is not one
			{
				UK2Node_CallFunction* Cn = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapCast));   // the form's script object of that class (Papyrus "as"; DynamicCast would miss a sibling script on the same form)
				if (Cn) { UEdGraphPin* Cp = Cn->FindPin(TEXT("Class")); Cp->DefaultObject = To; Cn->PinDefaultValueChanged(Cp); Gr.Feed(A[1], Cn->FindPin(TEXT("Obj"))); Seq(Gr.Store(A[0], Cn->GetReturnValuePin())); }   // pure: no exec of its own
				break;
			}
			Seq(Gr.Assign(A[0], A[1])); break;
		}
		case 15: case 16: case 17: case 18: case 19:
		{
			FString Ty = T(1); if (Ty == TEXT("none")) Ty = T(2);
			static const TCHAR* Ops[] = {TEXT("EqualEqual"), TEXT("Less"), TEXT("LessEqual"), TEXT("Greater"), TEXT("GreaterEqual")};
			const int32 k = Op.Op - 15;
			if (Ty == TEXT("int") || Ty == TEXT("float") || (Ty == TEXT("bool") && k == 0))
				Seq(Gr.Store(A[0], Gr.Pure(M, *FString::Printf(TEXT("%s_%s"), Ops[k], Ty == TEXT("int") ? TEXT("IntInt") : Ty == TEXT("float") ? TEXT("DoubleDouble") : TEXT("BoolBool")), {A[1], A[2]})));
			else if (Ty == TEXT("string") && k == 0) Seq(Gr.Store(A[0], Gr.Pure(Pap, TEXT("PapStrEq"), {A[1], A[2]})));
			else if (Ty == TEXT("string"))                       // order of text: compare, then against 0
			{
				UEdGraphPin* Cmp = Gr.Pure(Pap, TEXT("PapStrCmp"), {A[1], A[2]});
				UK2Node_CallFunction* Nd = Gr.Call(M, *FString::Printf(TEXT("%s_IntInt"), Ops[k]));
				if (Nd) { Gr.Link(Cmp, Nd->FindPin(TEXT("A"))); Nd->FindPin(TEXT("B"))->DefaultValue = TEXT("0"); Seq(Gr.Store(A[0], Nd->FindPin(UEdGraphSchema_K2::PN_ReturnValue))); }
			}
			else if (k == 0) Seq(Gr.Store(A[0], Gr.Pure(Pap, TEXT("PapObjEq"), {A[1], A[2]})));
			else Gr.Errs.Add(FString::Printf(TEXT("op %d on %s"), Op.Op, *Ty));
			break;
		}
		case 20:                                                 // a plain jump makes no node; back to a loop's start: PapYield first (the VM's budget)
			if (A[0].I <= 0 && Gr.bEvent) if (UK2Node_CallFunction* Y = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapYield)))
			{ Y->FindPin(TEXT("Frame"))->DefaultValue = FScripts::Mem(Gr.Ob, Gr.F, TEXT("x")).ToString().LeftChop(1); Y->FindPin(TEXT("Cost"))->DefaultValue = FString::FromInt(1 - A[0].I); Seq(Y); Exits.Emplace(Next, i + A[0].I); return; }
			Pass = i + A[0].I; return;
		case 21: case 22:
		{
			UK2Node_IfThenElse* Br = Node<UK2Node_IfThenElse>(Gr.G, Gr.X, 0, [](UK2Node_IfThenElse*) {});
			const FString Ty = T(0);                             // Papyrus tests any value: not bool -> its truth first
			if (A[0].Type != 1 || Ty == TEXT("bool")) Gr.Feed(A[0], Br->GetConditionPin()); else Gr.Link(Truth(A[0], Ty), Br->GetConditionPin());
			First = Br;
			Exits.Emplace(Op.Op == 21 ? Br->GetThenPin() : Br->GetElsePin(), i + A[1].I);
			Next = Op.Op == 21 ? Br->GetElsePin() : Br->GetThenPin();
			break;
		}
		case 23: case 24: case 25:                               // calls: method, parent, global
		{
			const bool bParent = Op.Op == 24, bGlobal = Op.Op == 25;
			const FString Fn = bGlobal ? A[1].S : A[0].S;
			const FString On = bGlobal ? A[0].S : bParent ? Gr.Ob.Parent : T(1);
			FString Owner; const FFunction* Callee = S.Func(On, Fn, Owner);
			UClass* C = Callee ? S.Class(Owner) : nullptr;
			if (!C) { Gr.Errs.Add(FString::Printf(TEXT("call %s.%s: not found"), *On, *Fn)); break; }
			if (Callee->Native() && PapNatives::IsLatent((Owner + TEXT(".") + Callee->Name).ToLower()))   // a native that waits: PapWait (the library call + the wait it asks for)
			{
				if (!Gr.bEvent) { Gr.Errs.Add(TEXT("a wait in a function (not an event): ") + Fn); break; }
				UK2Node_CallFunction* W = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapWait));
				if (W) { W->FindPin(TEXT("Frame"))->DefaultValue = FScripts::Mem(Gr.Ob, Gr.F, TEXT("x")).ToString().LeftChop(1); W->FindPin(TEXT("Name"))->DefaultValue = (Owner + TEXT(".") + Callee->Name).ToLower(); if (Op.Extra.Num()) Gr.Feed(Op.Extra[0], W->FindPin(TEXT("Seconds"))); Seq(W); }
				break;
			}
			auto Target = [&](UEdGraphPin* To)                    // the object called on, into pin To
			{
				if (bGlobal)
				{
					UK2Node_CallFunction* Gl = Gr.Call(Pap, TEXT("PapGlobal"));
					if (Gl) { UEdGraphPin* Cp = Gl->FindPin(TEXT("Class")); Cp->DefaultObject = C; Gl->PinDefaultValueChanged(Cp); Gr.Link(Gl->FindPin(UEdGraphSchema_K2::PN_ReturnValue), To); }
				}
				else if (bParent) Gr.Link(Gr.Read(Gr.Var(TEXT("self"))), To);
				else Gr.Feed(A[1], To);
			};
			const bool bEv = S.IsEvent(*Callee) && Gr.bEvent;     // a script event: its run count before, the call, then wait for it
			UK2Node_CallFunction* Before = bEv ? Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapBefore)) : nullptr;
			if (Before) { Target(Before->FindPin(TEXT("Callee"))); Before->FindPin(TEXT("Fn"))->DefaultValue = S.Name(Owner, *Callee).ToString(); Seq(Before); }
			UK2Node_CallFunction* Nd = Gr.Call(C, S.Name(Owner, *Callee), bParent ? 2 : 0);   // GotoState / GetState: found on UDovahScript
			if (!Nd) break;
			if (!bParent) Target(Nd->FindPin(UEdGraphSchema_K2::PN_Self));
			int32 a = 0;
			for (UEdGraphPin* P : Nd->Pins) if (P->Direction == EGPD_Input && IsData(P) && a < Op.Extra.Num()) Gr.Feed(Op.Extra[a++], P);
			Seq(Nd);
			if (Before)
			{
				UK2Node_CallFunction* Aw = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapAwait));
				if (Aw) { Aw->FindPin(TEXT("Frame"))->DefaultValue = FScripts::Mem(Gr.Ob, Gr.F, TEXT("x")).ToString().LeftChop(1); Target(Aw->FindPin(TEXT("Callee"))); Aw->FindPin(TEXT("Fn"))->DefaultValue = S.Name(Owner, *Callee).ToString(); Gr.Link(Before->GetReturnValuePin(), Aw->FindPin(TEXT("Before"))); Seq(Aw); }
				if (!Is(Callee->Return, TEXT("None")))         // its result: the callee's result member
				{
					const FName Rm = FScripts::RetMem(Callee->Name); UClass* Holder = S.Class(S.TopOwner(Owner, Callee->Name));
					if (!Holder) { Gr.Errs.Add(TEXT("result member of ") + Callee->Name); break; }
					UK2Node_VariableGet* Gt = Node<UK2Node_VariableGet>(Gr.G, Gr.X - 220, Gr.Y += 70, [&](UK2Node_VariableGet* N) { N->VariableReference.SetExternalMember(Rm, Holder); });
					Target(Gt->FindPin(UEdGraphSchema_K2::PN_Self)); Seq(Gr.Store(A[bParent ? 1 : 2], Gt->GetValuePin()));
				}
			}
			else if (UEdGraphPin* R = Nd->FindPin(UEdGraphSchema_K2::PN_ReturnValue, EGPD_Output)) Seq(Gr.Store(A[bParent ? 1 : 2], R));
			break;
		}
		case 26:                                                 // return: the value into __Ret, then the result node
			if (!Is(Gr.F.Return, TEXT("None"))) Seq(Gr.Assign(Gr.Var(Ret.ToString()), A[0]));
			if (First) Exits.Emplace(Next, -1); else Pass = -2;    // -1 / -2: to the result node
			return;
		case 27: Seq(Gr.Store(A[0], Gr.Pure(UKismetStringLibrary::StaticClass(), TEXT("Concat_StrStr"), {A[1], A[2]}))); break;
		case 28: case 29:                                        // property get / set
		{
			const FString On = T(1); const FPex::FProperty* P = S.Prop(On, A[0].S);
			if (!P) { Gr.Errs.Add(FString::Printf(TEXT("property %s.%s: not found"), *On, *A[0].S)); break; }
			if (!(P->Flags & 4))                                 // get / set functions
			{
				FString Owner; const FFunction* Acc = S.Func(On, P->Name + (Op.Op == 28 ? TEXT(".get") : TEXT(".set")), Owner);
				UK2Node_CallFunction* Nd = Acc ? Gr.Call(S.Class(Owner), Clean(Acc->Name)) : nullptr;
				if (!Nd) { Gr.Errs.Add(TEXT("property function ") + P->Name); break; }
				Gr.Feed(A[1], Nd->FindPin(UEdGraphSchema_K2::PN_Self));
				if (Op.Op == 29) for (UEdGraphPin* Q : Nd->Pins) if (Q->Direction == EGPD_Input && IsData(Q)) Gr.Feed(A[2], Q);
				Seq(Nd);
				if (Op.Op == 28) Seq(Gr.Store(A[2], Nd->FindPin(UEdGraphSchema_K2::PN_ReturnValue, EGPD_Output)));
				break;
			}
			const FName Vn = Clean(P->Name);
			UClass* Holder = S.Class(On);
			while (Holder && !FindFProperty<FProperty>(Holder, Vn)) Holder = Holder->GetSuperClass();
			if (!Holder) { Gr.Errs.Add(TEXT("property variable ") + P->Name); break; }
			if (Op.Op == 28)
			{
				UK2Node_VariableGet* Gt = Node<UK2Node_VariableGet>(Gr.G, Gr.X - 220, Gr.Y += 70, [&](UK2Node_VariableGet* N) { N->VariableReference.SetExternalMember(Vn, Holder); });
				Gr.Feed(A[1], Gt->FindPin(UEdGraphSchema_K2::PN_Self)); Seq(Gr.Store(A[2], Gt->GetValuePin()));
			}
			else
			{
				UK2Node_VariableSet* St = Node<UK2Node_VariableSet>(Gr.G, Gr.X, 0, [&](UK2Node_VariableSet* N) { N->VariableReference.SetExternalMember(Vn, Holder); });
				Gr.Feed(A[1], St->FindPin(UEdGraphSchema_K2::PN_Self));
				for (UEdGraphPin* Q : St->Pins) if (Q->Direction == EGPD_Input && IsData(Q)) Gr.Feed(A[2], Q);
				Seq(St);
			}
			break;
		}
		case 30: case 31: case 32: case 33:                      // arrays: the engine's array functions
		{
			UClass* Ar = UKismetArrayLibrary::StaticClass();
			auto Arr = [&](UK2Node_CallFunction* N, const FValue& V) { if (N) Gr.Feed(V, N->FindPin(TEXT("TargetArray"), EGPD_Input)); return N; };
			if (Op.Op == 30) { Seq(Arr(Gr.Call(Ar, TEXT("Array_Clear"), 1), A[0])); UK2Node_CallFunction* Rs = Arr(Gr.Call(Ar, TEXT("Array_Resize"), 1), A[0]); if (Rs) Gr.Feed(A[1], Rs->FindPin(TEXT("Size"))); Seq(Rs); }
			else if (Op.Op == 31) { UK2Node_CallFunction* L = Arr(Gr.Call(Ar, TEXT("Array_Length"), 1), A[1]); if (L) Seq(Gr.Store(A[0], L->FindPin(UEdGraphSchema_K2::PN_ReturnValue))); }
			else if (Op.Op == 32) { UK2Node_CallFunction* Gt = Arr(Gr.Call(Ar, TEXT("Array_Get"), 1), A[1]); if (Gt) { Gr.Feed(A[2], Gt->FindPin(TEXT("Index"))); /* Array_Get is pure: no exec of its own (Seq on it ended the event, -PapSelfTest array-bp) */ Seq(Gr.Store(A[0], Gt->FindPin(TEXT("Item"), EGPD_Output))); } }
			else { UK2Node_CallFunction* St = Arr(Gr.Call(Ar, TEXT("Array_Set"), 1), A[0]); if (St) { Gr.Feed(A[1], St->FindPin(TEXT("Index"))); Gr.Feed(A[2], St->FindPin(TEXT("Item"))); } Seq(St); }
			break;
		}
		case 34: case 35:                                        // find / rfind from a start index
		{
			UK2Node_CallFunction* Fd = Gr.Call(Pap, TEXT("PapFind"), 1);
			if (Fd) { Gr.Feed(A[0], Fd->FindPin(TEXT("Arr"))); Gr.Feed(A[2], Fd->FindPin(TEXT("Value"))); Gr.Feed(A[3], Fd->FindPin(TEXT("Start"))); Fd->FindPin(TEXT("bBack"))->DefaultValue = Op.Op == 35 ? TEXT("true") : TEXT("false"); Seq(Gr.Store(A[1], Fd->FindPin(UEdGraphSchema_K2::PN_ReturnValue))); }
			break;
		}
		default: Gr.Errs.Add(FString::Printf(TEXT("opcode %d"), Op.Op));
		}
		if (!First) Pass = i + 1;
		else if (Next) Exits.Emplace(Next, i + 1);
	}
}

// ---- hashes.txt: which Blueprint came from which .pex, and its graph as made (FPex::BlueprintState) ----
static const TCHAR* MakerVersion = TEXT("maker 2026-11-13b loop yields, array get");   // change it when the maker makes different graphs: every untouched Blueprint is made again
static FString HashesFile(const FString& Folder) { return FPackageName::LongPackageNameToFilename(Folder / TEXT("hashes"), TEXT(".txt")); }
static TMap<FString, TPair<FString, FString>>& LoadHashes(const FString& Folder)   // lower name -> (source hash, graph hash | "new" | "failed"); read once per run (14,600 checks each read the file again: minutes)
{
	static TMap<FString, TPair<FString, FString>> M; static FString For;
	if (For == Folder) return M;
	For = Folder; M.Reset(); TArray<FString> L; FFileHelper::LoadFileToStringArray(L, *HashesFile(Folder));
	for (const FString& X : L) { TArray<FString> P; X.ParseIntoArray(P, TEXT(" ")); if (P.Num() == 3) M.Add(P[0], {P[1], P[2]}); }
	return M;
}
static void SaveHashes(const FString& Folder, const TMap<FString, TPair<FString, FString>>& M)
{
	TArray<FString> L; for (const auto& E : M) L.Add(E.Key + TEXT(" ") + E.Value.Key + TEXT(" ") + E.Value.Value); L.Sort();
	FFileHelper::SaveStringArrayToFile(L, *HashesFile(Folder));
}
static TSet<FString> MadeNow;   // made in this run: its graph is not noted yet (BlueprintState notes it on a later run's first load)
static FString Sha1(const FString& Text) { FTCHARToUTF8 U(*Text); uint8 H[20]; FSHA1::HashBuffer(U.Get(), U.Length(), H); return BytesToHex(H, 20); }

FString FPex::SourceHash(const FPex& P)
{
	TArray<uint8> B; FString E; P.Save(B, E);
	uint8 H[20]; FSHA1 S; S.Update(B.GetData(), B.Num()); FTCHARToUTF8 V(MakerVersion); S.Update((const uint8*)V.Get(), V.Length()); S.Final(); S.GetHash(H);
	return BytesToHex(H, 20);
}

FString FPex::GraphHash(const UBlueprint* BP)
{
	FString T;
	TArray<UEdGraph*> Gs = BP->FunctionGraphs; Gs.Append(BP->UbergraphPages);
	for (const UEdGraph* G : Gs)
	{
		T += TEXT("#") + G->GetName() + TEXT("\n");
		for (const UEdGraphNode* N : G->Nodes)
		{
			T += N->GetClass()->GetName() + TEXT(" ") + N->GetNodeTitle(ENodeTitleType::ListView).ToString();
			for (const UEdGraphPin* P : N->Pins)
			{
				if (!P->LinkedTo.Num() && !P->DefaultObject && P->DefaultValue == P->AutogeneratedDefaultValue) continue;   // an untouched pin: a helper that gained a parameter (PapEnter's Frame, 13 Nov) is no hand edit
				T += TEXT(" |") + P->PinName.ToString() + TEXT("=") + P->DefaultValue + (P->DefaultObject ? P->DefaultObject->GetPathName() : FString());
				for (const UEdGraphPin* L : P->LinkedTo) T += FString::Printf(TEXT(">%d.%s"), G->Nodes.IndexOfByKey(L->GetOwningNode()), *L->PinName.ToString());
			}
			T += TEXT("\n");
		}
	}
	return Sha1(T);
}

TArray<FString> FPex::Orphans(const TMap<FString, FPex>& All, const FString& Folder)
{
	TArray<FString> O; for (const auto& E : LoadHashes(Folder)) if (!All.Contains(E.Key)) O.Add(E.Key);
	return O;
}

FPex::EBlueprintState FPex::BlueprintState(const TMap<FString, FPex>& All, const FString& Script, const FString& Folder, FString* Why, bool bNoLoad)
{
	const FString Key = Script.ToLower();
	const FPex* P = All.Find(Key);
	if (!P || !P->Objects.Num()) return BpNone;
	const FString& Name = P->Objects[0].Name;
	TMap<FString, TPair<FString, FString>>& M = LoadHashes(Folder);
	const FString Src = SourceHash(*P);
	if (const TPair<FString, FString>* F = M.Find(Key); F && F->Value == TEXT("failed")) return F->Key == Src ? BpFailed : BpNone;   // tried from this .pex with this maker: no Blueprint, the VM runs it
	if (bNoLoad)                                                 // the check before play: 14,600 loads took 4 minutes
	{
		if (!FPackageName::DoesPackageExist(Folder / Name)) return BpNone;
		if (const TPair<FString, FString>* F = M.Find(Key)) return F->Key == Src ? BpUse : BpRemake;
	}
	const UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *(Folder / Name + TEXT(".") + Name), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!BP) return BpNone;
	const FString Gr = GraphHash(BP);
	const TPair<FString, FString>* E = M.Find(Key);
	if (!E) { M.Add(Key, {Src, Gr}); SaveHashes(Folder, M); return BpUse; }   // made before hashes were kept: taken as made from this .pex
	if (E->Value == TEXT("new") && MadeNow.Contains(Key)) return E->Key != Src ? BpRemake : BpUse;   // still in memory as made, not as loaded: noting its graph now marked it "edited" next run (13 Nov)
	if (E->Value == TEXT("new")) { const bool bSrc0 = E->Key != Src; M[Key].Value = Gr; SaveHashes(Folder, M); if (Why && bSrc0) *Why = TEXT("its .pex changed: made again"); return bSrc0 ? BpRemake : BpUse; }   // its first load: its graph as made
	const bool bSrc = E->Key != Src, bGraph = E->Value != Gr;
	if (Why) *Why = bSrc && bGraph ? TEXT("its .pex and its Blueprint both changed since it was made: kept, which one wins is the user's call") : bGraph ? TEXT("edited in Unreal: kept, not made again (the .pex is the same)") : bSrc ? TEXT("its .pex changed: made again") : FString();
	return bSrc && bGraph ? BpBothChanged : bGraph ? BpHandEdited : bSrc ? BpRemake : BpUse;
}

int32 FPex::MakeBlueprints(const TMap<FString, FPex>& All, const TArray<FString>& Wanted, const FString& Folder, TArray<FString>& Report, TArray<FString>* Dropped, bool bOnlyDrop)
{
	using namespace PexBP;
	const double TStart = FPlatformTime::Seconds();
	FScripts S{All, {}, Folder}; S.FindEvents();
	UE_LOG(LogPex, Display, TEXT("scripts -> Blueprints: events found in %.1f s (%d scripts read)"), FPlatformTime::Seconds() - TStart, All.Num());
	// Which scripts (made on demand): the wanted ones + every script their parents, variables, signatures and global calls name
	// that has no Blueprint in Folder yet. One made before is used as it is (Reuse), unless its parent chain is made again now.
	TArray<FString> Order; TSet<FString> Seen, Reuse, Kept;              // Kept: edited in Unreal, never made again
	auto Uses = [](const FObject& O, TFunctionRef<void(const FString&)> Fn)   // every script name this one's Blueprint is built on
	{
		Fn(O.Parent);
		for (const FPex::FVariable& V : O.Vars) Fn(V.Type);
		for (const FPex::FProperty& P : O.Props) Fn(P.Type);
		for (const FFunction& F : O.Functions)
		{
			Fn(F.Return); for (const auto& P : F.Params) Fn(P.Value); for (const auto& L : F.Locals) Fn(L.Value);
			for (const FOp& Op : F.Code) if (Op.Op == 25 && Op.Args.Num()) Fn(Op.Args[0].S);
		}
	};
	TFunction<void(const FString&, bool)> Need = [&](const FString& N0, bool bAsked)
	{
		FString N = N0.ToLower(); N.RemoveFromEnd(TEXT("[]"));
		if (MadeNow.Contains(N)) { Reuse.Add(N); return; }             // made (or tried: no second Blueprint of that name) earlier in this run, as something another one uses
		if (N.IsEmpty() || Seen.Contains(N) || (!bAsked && Reuse.Contains(N))) return;
		const FObject* O = S.Obj(N); if (!O) return;
		if (FPackageName::DoesPackageExist(Folder / O->Name))
		{
			FString Why; const EBlueprintState St = BlueprintState(All, N, Folder, &Why);
			if (St == BpHandEdited || St == BpBothChanged) { Report.Add(O->Name + TEXT(": ") + Why); Reuse.Add(N); Kept.Add(N); return; }   // never overwrite an edit made in Unreal (author's choice, 2026-11-07)
			if (!bAsked && St == BpUse) { Reuse.Add(N); return; }
			if (St == BpRemake) Report.Add(O->Name + TEXT(": ") + Why);
		}
		Reuse.Remove(N); Seen.Add(N); Order.Add(N);
		Uses(*O, [&](const FString& T) { Need(T, false); });
	};
	for (const FString& W : Wanted) Need(W, true);
	// A Blueprint made again gets a new class. Every made one that names it (parent, variable, signature, call) would stay on
	// the old class in memory, and what is built on that cannot compile or save (the remake crash, 13 Nov). So those are
	// dropped too (Dead), to a fixed point: the ones this run needs are made now, the rest are handed back (Dropped) for a
	// later run. A kept one (edited in Unreal) is never dropped: it is reported.
	TMap<FString, TArray<FString>> Users;
	for (const auto& E : All) if (const FObject* O = S.Obj(E.Key)) if (FPackageName::DoesPackageExist(Folder / O->Name))
		Uses(*O, [&](const FString& T0) { FString T = T0.ToLower(); T.RemoveFromEnd(TEXT("[]")); if (!T.IsEmpty() && T != E.Key) Users.FindOrAdd(T).AddUnique(E.Key); });
	TArray<FString> Dead; TSet<FString> DeadSet;
	for (int32 d = 0, o = 0; ; )
	{
		for (; o < Order.Num(); ++o) if (!DeadSet.Contains(Order[o]) && FPackageName::DoesPackageExist(Folder / S.Obj(Order[o])->Name)) { DeadSet.Add(Order[o]); Dead.Add(Order[o]); }
		if (d >= Dead.Num()) break;
		const FString A = Dead[d++];
		if (const TArray<FString>* U = Users.Find(A)) for (const FString& X : *U)
		{
			if (DeadSet.Contains(X)) continue;
			const EBlueprintState St = Kept.Contains(X) ? BpHandEdited : BlueprintState(All, X, Folder);
			if (St == BpHandEdited || St == BpBothChanged) { Kept.Add(X); Report.AddUnique(S.Obj(X)->Name + TEXT(": edited in Unreal and kept, but it uses ") + S.Obj(A)->Name + TEXT(", which is made again: open it in Unreal and compile it")); continue; }
			if (Reuse.Contains(X) || !Dropped) { MadeNow.Remove(X); Need(X, true); }   // this run names it: made now
			else { DeadSet.Add(X); Dead.Add(X); }
		}
	}
	TMap<FString, int32> Depth;                              // parents before children
	for (const FString& N : Order) { int32 d = 0; for (const FObject* O = S.Obj(N); O && d < 64; O = S.Obj(O->Parent)) ++d; Depth.Add(N, d); }
	Order.StableSort([&](const FString& A, const FString& B) { return Depth[A] < Depth[B]; });
	UE_LOG(LogPex, Display, TEXT("scripts -> Blueprints: %d to make (%d asked for + what they use that is not made yet), %d made before used as they are (%.1f s so far)"), Order.Num(), Wanted.Num(), Reuse.Num(), FPlatformTime::Seconds() - TStart);

	TArray<FString> Errors;
	auto Graph = [](UBlueprint* BP, FName Fn) -> UEdGraph* { for (UEdGraph* G : BP->FunctionGraphs) if (G->GetFName() == Fn) return G; return nullptr; };
	// 0. The dropped ones go: out of memory (moved to the transient package, UBlueprint::Rename takes its classes along,
	// then collected) and off the disk with their hashes.txt line, so from here on this is a fresh make. One that then
	// does not compile has no Blueprint and runs on the VM, as after a first make.
	if (Dead.Num())
	{
		TMap<FString, TPair<FString, FString>>& H = LoadHashes(Folder); int32 InMem = 0, NotDeleted = 0;
		for (const FString& N : Dead)
		{
			const FString Pk = Folder / S.Obj(N)->Name;
			if (UBlueprint* Old = FindObject<UBlueprint>(nullptr, *(Pk + TEXT(".") + S.Obj(N)->Name)))
			{
				ResetLoaders(Old->GetOutermost());                   // lets go of the file
				Old->Rename(*MakeUniqueObjectName(GetTransientPackage(), UBlueprint::StaticClass(), FName(*(TEXT("OLD_") + Old->GetName()))).ToString(), GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
				for (UObject* X : {(UObject*)Old, (UObject*)Old->GeneratedClass.Get(), (UObject*)Old->SkeletonGeneratedClass.Get()}) if (X) X->ClearFlags(RF_Public | RF_Standalone);
				++InMem;
			}
			if (!IFileManager::Get().Delete(*FPackageName::LongPackageNameToFilename(Pk, FPackageName::GetAssetPackageExtension()), false, true)) { ++NotDeleted; Errors.Add(S.Obj(N)->Name + TEXT(": its old Blueprint file could not be deleted")); }
			H.Remove(N);
			if (Dropped && (bOnlyDrop || !Seen.Contains(N))) Dropped->Add(N);
		}
		SaveHashes(Folder, H);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		int32 Left = 0; for (TObjectIterator<UBlueprint> It; It; ++It) if (It->GetOutermost() == GetTransientPackage() && It->GetName().StartsWith(TEXT("OLD_"))) ++Left;
		UE_LOG(LogPex, Display, TEXT("scripts -> Blueprints: %d old ones dropped (%d were in memory, %d still there after the clean-up, %d files not deleted), %d of them made now (%.1f s so far)"), Dead.Num(), InMem, Left, NotDeleted, Dead.Num() - (Dropped ? Dropped->Num() : 0), FPlatformTime::Seconds() - TStart);
	}
	if (bOnlyDrop) { Report.Append(Errors); return 0; }
	TArray<UPackage*> Pkgs;
	for (const FString& N : Order) { UPackage* Pkg = CreatePackage(*(Folder / S.Obj(N)->Name)); Pkg->FullyLoad(); Pkgs.Add(Pkg); }
	// 1. An empty Blueprint per script, parent first, so every script's class exists before any type names it.
	for (int32 i = 0; i < Order.Num(); ++i)
	{
		const FObject& O = *S.Obj(Order[i]);
		UClass* Parent = O.Parent.IsEmpty() ? UDovahScript::StaticClass() : S.Class(O.Parent);
		if (!Parent) { Errors.Add(O.Name + TEXT(": parent ") + O.Parent + TEXT(" missing")); Parent = UDovahScript::StaticClass(); }
		S.BPs.Add(Order[i], FKismetEditorUtilities::CreateBlueprint(Parent, Pkgs[i], FName(*O.Name), BPTYPE_Normal));
	}
	// The functions each script gets: its own, plus the empty-state version of a name it has only in states, so the
	// state switch has a place (it then falls back to the parent's). Synth is not touched again: the pointers stay good.
	TMap<FString, TArray<FFunction>> Synth;
	for (const FString& N : Order)
	{
		const FObject& O = *S.Obj(N); TArray<FFunction>& Sy = Synth.FindOrAdd(N);
		for (const FFunction& F : O.Functions)
			if (!F.State.IsEmpty() && !Sy.ContainsByPredicate([&](const FFunction& X) { return X.Name.Equals(F.Name, ESearchCase::IgnoreCase); })
				&& !O.Functions.ContainsByPredicate([&](const FFunction& X) { return X.State.IsEmpty() && X.Name.Equals(F.Name, ESearchCase::IgnoreCase); }))
			{ FFunction E = F; E.State.Reset(); E.Code.Reset(); E.Locals.Reset(); Sy.Add(E); }
	}
	auto Funcs = [&](const FString& N) { TArray<TPair<const FFunction*, bool>> L; for (const FFunction& F : S.Obj(N)->Functions) if (!Shared(F)) L.Emplace(&F, false); for (const FFunction& F : Synth[N]) L.Emplace(&F, true); return L; };
	auto EventNode = [](UBlueprint* BP, FName Fn) -> UK2Node_CustomEvent* { TArray<UK2Node_CustomEvent*> Es; if (UEdGraph* EG = FBlueprintEditorUtils::FindEventGraph(BP)) EG->GetNodesOfClass(Es); for (UK2Node_CustomEvent* E : Es) if (E->CustomFunctionName == Fn) return E; return nullptr; };
	UClass* const Pap = UDovahScript::StaticClass();
	// 2. Its variables, function signatures and locals, then compiled, so its children and callers see them.
	for (const FString& N : Order)
	{
		const FObject& O = *S.Obj(N); UBlueprint* BP = S.BPs[N];
		for (const FPex::FVariable& V : O.Vars)
		{
			const FName Vn = FScripts::VarName(O, V.Name);
			const FString Def = V.Init.Type == 3 ? FString::FromInt(V.Init.I) : V.Init.Type == 4 ? FString::Printf(TEXT("%.9g"), V.Init.F) : V.Init.Type == 5 ? FString(V.Init.B ? TEXT("true") : TEXT("false")) : V.Init.Type == 2 ? V.Init.S : FString();
			FBlueprintEditorUtils::AddMemberVariable(BP, Vn, S.Pin(V.Type), Def);
			if (Vn != Clean(V.Name)) FBlueprintEditorUtils::SetBlueprintOnlyEditableFlag(BP, Vn, false);   // a property: set per object
		}
		int32 EvY = 0;
		for (const TPair<const FFunction*, bool>& It : Funcs(N))
		{
			const FFunction& F = *It.Key;
			const FName Fn = S.Name(O.Name, F);
			if (S.IsEvent(F))                                    // a custom event; its locals, parameters and result are members
			{
				const FString Top = S.TopOwner(O.Name, F.Name); FString TopOwnerName;
				const FFunction* TopF = S.FuncIn(Top, F.Name, F.State, TopOwnerName); if (!TopF) TopF = &F;   // an override keeps the first one's pin names
				UK2Node_CustomEvent* Ev = Node<UK2Node_CustomEvent>(FBlueprintEditorUtils::FindEventGraph(BP), 0, EvY += 2000, [&](UK2Node_CustomEvent* E) { E->CustomFunctionName = Fn; });
				for (int32 k = 0; k < F.Params.Num(); ++k) Ev->CreateUserDefinedPin(FName(*(TEXT("In_") + Clean(TopF->Params.IsValidIndex(k) ? TopF->Params[k].Key : F.Params[k].Key).ToString())), S.Pin(F.Params[k].Value), EGPD_Output, false);
				for (const auto& P : F.Params) FBlueprintEditorUtils::AddMemberVariable(BP, FScripts::Mem(O, F, P.Key), S.Pin(P.Value));
				for (const auto& L : F.Locals) FBlueprintEditorUtils::AddMemberVariable(BP, FScripts::Mem(O, F, L.Key), S.Pin(L.Value));
				if (!Is(F.Return, TEXT("None")) && Top.Equals(O.Name, ESearchCase::IgnoreCase)) FBlueprintEditorUtils::AddMemberVariable(BP, FScripts::RetMem(F.Name), S.Pin(F.Return));   // once per name (a second add is refused)
				continue;
			}
			UEdGraph* G = FBlueprintEditorUtils::CreateNewGraph(BP, Fn, UEdGraph::StaticClass(), UEdGraphSchema_K2::StaticClass());
			FString Owner; const FFunction* InParent = F.State.IsEmpty() ? S.Func(O.Parent, F.Name, Owner) : S.FuncIn(O.Parent, F.Name, F.State, Owner);   // a state version a parent has too: an override as well
			if (UClass* OwnerClass = InParent ? S.Class(Owner) : nullptr; OwnerClass && OwnerClass->FindFunctionByName(Fn))
				FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, G, false, OwnerClass);   // an override, as the editor makes one
			else
			{
				if (InParent) Errors.Add(FString::Printf(TEXT("%s.%s: parent %s has it, its Blueprint not"), *O.Name, *F.Name, *Owner));
				FBlueprintEditorUtils::AddFunctionGraph<UClass>(BP, G, true, nullptr);
				TArray<UK2Node_FunctionEntry*> E; G->GetNodesOfClass(E);
				for (const auto& P : F.Params) E[0]->CreateUserDefinedPin(FName(*(TEXT("In_") + Clean(P.Key).ToString())), S.Pin(P.Value), EGPD_Output, false);
				if (!Is(F.Return, TEXT("None"))) Node<UK2Node_FunctionResult>(G, 400, 0, [](UK2Node_FunctionResult*) {})->CreateUserDefinedPin(UEdGraphSchema_K2::PN_ReturnValue, S.Pin(F.Return), EGPD_Input, false);
			}
			for (const auto& P : F.Params) FBlueprintEditorUtils::AddLocalVariable(BP, G, Clean(P.Key), S.Pin(P.Value));
			for (const auto& L : F.Locals) FBlueprintEditorUtils::AddLocalVariable(BP, G, Clean(L.Key), S.Pin(L.Value));
			if (!Is(F.Return, TEXT("None"))) FBlueprintEditorUtils::AddLocalVariable(BP, G, Ret, S.Pin(F.Return));
		}
		FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipGarbageCollection);
	}
	// 3. Bodies.
	for (const FString& N : Order)
	{
		const FObject& O = *S.Obj(N); UBlueprint* BP = S.BPs[N];
		int32 EvY = 0;
		for (const TPair<const FFunction*, bool>& It : Funcs(N))
		{
			const FFunction& F = *It.Key; const bool bSynth = It.Value, bEvent = S.IsEvent(F);
			const FName Fn = S.Name(O.Name, F);
			UEdGraph* G = bEvent ? FBlueprintEditorUtils::FindEventGraph(BP) : Graph(BP, Fn);
			UK2Node_CustomEvent* Ev = bEvent ? EventNode(BP, Fn) : nullptr;
			TArray<UK2Node_FunctionEntry*> E; if (G && !bEvent) G->GetNodesOfClass(E);
			UEdGraphNode* Start = bEvent ? (UEdGraphNode*)Ev : E.Num() ? (UEdGraphNode*)E[0] : nullptr;
			if (!G || !Start) { Errors.Add(O.Name + TEXT(".") + F.Name + TEXT(": no graph")); continue; }
			const int32 NodesBefore = G->Nodes.Num();
			if (bEvent) EvY += 2000;
			TArray<FString> Errs;
			FGraph Gr{S, BP, G, O, F, Errs}; Gr.bEvent = bEvent;
			for (const auto& P : F.Params) Gr.Locals.Add(P.Key.ToLower(), P.Value);
			for (const auto& L : F.Locals) Gr.Locals.Add(L.Key.ToLower(), L.Value);
			UEdGraphPin* ResultIn = nullptr;                   // where every way out goes: the result node, or (event) PapLeave
			if (bEvent)
			{
				UK2Node_CallFunction* Lv = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapLeave));
				if (Lv) { Lv->FindPin(TEXT("Fn"))->DefaultValue = Fn.ToString(); ResultIn = Lv->GetExecPin(); }
			}
			else
			{
				TArray<UK2Node_FunctionResult*> Res; G->GetNodesOfClass(Res);   // the one result node, fed from __Ret
				UK2Node_FunctionResult* Result = Res.Num() ? Res[0] : Node<UK2Node_FunctionResult>(G, 0, 0, [](UK2Node_FunctionResult*) {});
				for (UEdGraphPin* P : Result->Pins) if (P->Direction == EGPD_Input && IsData(P)) Gr.Link(Gr.Read(Gr.Var(Ret.ToString())), P);
				ResultIn = Result->FindPin(UEdGraphSchema_K2::PN_Execute);
			}
			UEdGraphPin* Then = Start->FindPin(UEdGraphSchema_K2::PN_Then);
			auto Chain = [&](UEdGraphNode* Nd) { if (!Nd) return; Gr.Link(Then, Nd->FindPin(UEdGraphSchema_K2::PN_Execute)); Then = Nd->FindPin(UEdGraphSchema_K2::PN_Then); };
			Gr.X = 300;
			if (bEvent) if (UK2Node_CallFunction* En = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapEnter))) { En->FindPin(TEXT("Fn"))->DefaultValue = Fn.ToString(); En->FindPin(TEXT("Frame"))->DefaultValue = FScripts::Mem(O, F, TEXT("x")).ToString().LeftChop(1); Chain(En); }
			int32 a = 0;                                     // parameter pins, in order, into their locals (an override has the parent's pin names)
			for (UEdGraphPin* Src : Start->Pins)
				if (Src->Direction == EGPD_Output && IsData(Src) && Src->PinType.PinCategory != UEdGraphSchema_K2::PC_Delegate && a < F.Params.Num())   /* a custom event's first output is its delegate */ { Chain(Gr.Store(Gr.Var(F.Params[a++].Key), Src)); Gr.X += 250; }
			// The state switch (CK wiki "How Functions Are Picked": the current state's version in this script, then in its
			// parents, then the empty state's). Each state: if ::State is it, that version (virtual: a child's own wins), then out.
			if (F.State.IsEmpty() && !F.Native())
				for (const FString& St : S.StatesOf(O.Name, F.Name))
				{
					FString StOwner; const FFunction* SF = S.FuncIn(O.Name, F.Name, St, StOwner); UClass* SC = SF ? S.Class(StOwner) : nullptr;
					if (!SC) { Errs.Add(TEXT("state version ") + St + TEXT(": no class")); continue; }
					Gr.X += 420;
					UK2Node_IfThenElse* Br = Node<UK2Node_IfThenElse>(G, Gr.X, 0, [](UK2Node_IfThenElse*) {});
					FPex::FValue Nm; Nm.Type = 2; Nm.S = St;
					Gr.Link(Gr.Pure(Pap, TEXT("PapStrEq"), {Gr.Var(TEXT("::State")), Nm}), Br->GetConditionPin());
					Gr.Link(Then, Br->GetExecPin());
					Then = Br->GetThenPin();
					const FName SFn = S.Name(StOwner, *SF);
					UK2Node_CallFunction* Bf = bEvent ? Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapBefore)) : nullptr;
					if (Bf) { Gr.Link(Gr.Read(Gr.Var(TEXT("self"))), Bf->FindPin(TEXT("Callee"))); Bf->FindPin(TEXT("Fn"))->DefaultValue = SFn.ToString(); Chain(Bf); }
					if (UK2Node_CallFunction* Cl = Gr.Call(SC, SFn))
					{
						int32 k = 0; for (UEdGraphPin* P : Cl->Pins) if (P->Direction == EGPD_Input && IsData(P) && k < F.Params.Num()) Gr.Feed(Gr.Var(F.Params[k++].Key), P);
						Chain(Cl);
						if (UEdGraphPin* Rv = Cl->FindPin(UEdGraphSchema_K2::PN_ReturnValue, EGPD_Output)) Chain(Gr.Store(Gr.Var(Ret.ToString()), Rv));
					}
					if (Bf) if (UK2Node_CallFunction* Aw = Gr.Call(Pap, GET_FUNCTION_NAME_CHECKED(UDovahScript, PapAwait))) { Gr.Link(Gr.Read(Gr.Var(TEXT("self"))), Aw->FindPin(TEXT("Callee"))); Aw->FindPin(TEXT("Fn"))->DefaultValue = SFn.ToString(); Gr.Link(Bf->GetReturnValuePin(), Aw->FindPin(TEXT("Before"))); Chain(Aw); }   // its result: the shared result member
					Gr.Link(Then, ResultIn);
					Then = Br->GetElsePin();
				}
			if (bSynth)                                      // no empty-state version of its own: the parent's
			{
				FString Po; const FFunction* PF = S.Func(O.Parent, F.Name, Po);
				if (UK2Node_CallFunction* Cl = PF ? Gr.Call(S.Class(Po), S.Name(Po, *PF), 2) : nullptr)   // ponytail: an event's parent version is not waited for
				{
					int32 k = 0; for (UEdGraphPin* P : Cl->Pins) if (P->Direction == EGPD_Input && IsData(P) && k < F.Params.Num()) Gr.Feed(Gr.Var(F.Params[k++].Key), P);
					Chain(Cl);
					if (UEdGraphPin* Rv = Cl->FindPin(UEdGraphSchema_K2::PN_ReturnValue, EGPD_Output)) Chain(Gr.Store(Gr.Var(Ret.ToString()), Rv));
				}
				else Errs.Add(TEXT("no parent version"));
				Gr.Link(Then, ResultIn);
			}
			else if (F.Native())                                  // the native library node <Script>_<Function> (DovahNatives.h): the same one the script runner calls
			{
				if (UK2Node_CallFunction* C = Gr.Call(UDovahNatives::StaticClass(), FName(*(O.Name + TEXT("_") + F.Name))))
				{
					if (!F.Global()) Gr.Link(Gr.Read(Gr.Var(TEXT("self"))), C->FindPin(TEXT("Target")));
					int32 k = 0;                             // the declaration's parameters, in order
					for (UEdGraphPin* P : C->Pins) if (P->Direction == EGPD_Input && IsData(P) && P->PinName != TEXT("Target") && k < F.Params.Num()) Gr.Feed(Gr.Var(F.Params[k++].Key), P);
					Chain(C);
					if (UEdGraphPin* Rv = C->GetReturnValuePin())
					{
						UClass* To = Rv->PinType.PinCategory == UEdGraphSchema_K2::PC_Object && !Rv->PinType.IsContainer() ? S.Class(F.Return) : nullptr;
						if (To && To != UDovahScript::StaticClass())   // a UDovahScript* back: cast to the declared script (None when it is not one)
						{
							if (UK2Node_CallFunction* Cn = Gr.Call(UDovahScript::StaticClass(), GET_FUNCTION_NAME_CHECKED(UDovahScript, PapCast)))
							{ UEdGraphPin* Cp = Cn->FindPin(TEXT("Class")); Cp->DefaultObject = To; Cn->PinDefaultValueChanged(Cp); Gr.Link(Rv, Cn->FindPin(TEXT("Obj"))); Rv = Cn->GetReturnValuePin(); }
						}
						if (Rv->PinType.IsContainer() && Rv->PinType.PinCategory == UEdGraphSchema_K2::PC_Object && S.Class(F.Return.LeftChop(2)))
							Errs.Add(TEXT("an object array back from the library: not stored (ponytail: per-element cast)"));
						else Chain(Gr.Store(Gr.Var(Ret.ToString()), Rv));
					}
				}
				Gr.Link(Then, ResultIn);
			}
			else
			{
				const int32 Num = F.Code.Num();
				TArray<UEdGraphPin*> Entry; Entry.Init(nullptr, Num);
				TArray<int32> Pass; Pass.Init(-1, Num);
				TArray<TPair<UEdGraphPin*, int32>> Exits;
				for (int32 i = 0; i < Num; ++i)
				{
					Gr.X += 420; Gr.Y = 0;
					UEdGraphNode* First = nullptr;
					Instruction(S, Gr, i, First, Exits, Pass[i]);
					Entry[i] = First ? First->FindPin(UEdGraphSchema_K2::PN_Execute) : nullptr;
				}
				auto Target = [&](int32 i) -> UEdGraphPin*      // the exec in where instruction i starts (past ones with no node)
				{
					for (int32 n = 0; n <= Num && i >= 0 && i < Num && !Entry[i]; ++n) i = Pass[i];
					return i >= 0 && i < Num && Entry[i] ? Entry[i] : ResultIn;   // off the end, or a return
				};
				Gr.Link(Then, Target(0));
				for (const auto& J : Exits) Gr.Link(J.Key, Target(J.Value));
			}
			for (const FString& Er : Errs) Errors.Add(FString::Printf(TEXT("%s.%s: %s"), *O.Name, *F.Name, *Er));
			if (bEvent) for (int32 i = NodesBefore; i < G->Nodes.Num(); ++i) G->Nodes[i]->NodePosY += EvY;   // each event in its own band of the event graph, by its event node
		}
	}
	// Step 3 put the bodies in without Unreal being told, so its list of who uses whom is from step 2 (signatures only).
	// A compile makes the bytecode of its users again from that list: a user missing from it kept bytecode that points at
	// freed functions, and the next compile to walk it crashed (access violation in UpdateBytecodeReferences, 13 Nov).
	for (const FString& N : Order)
	{
		UBlueprint* BP = S.BPs[N]; BP->bCachedDependenciesUpToDate = false; FBlueprintEditorUtils::EnsureCachedDependenciesUpToDate(BP);
		for (const TWeakObjectPtr<UBlueprint>& D : BP->CachedDependencies) if (UBlueprint* X = D.Get(); X && X != BP) X->CachedDependents.Add(BP);
	}
	// 4. Compile all, parents first, and save (and note what each was made from: hashes.txt).
	TMap<FString, TPair<FString, FString>>& Hashes = LoadHashes(Folder);
	int32 Ok = 0;
	for (const FString& N : Order)
	{
		UBlueprint* BP = S.BPs[N];
		FCompilerResultsLog Log; Log.bSilentMode = true;
		FKismetEditorUtilities::CompileBlueprint(BP, EBlueprintCompileOptions::SkipGarbageCollection, &Log);
		if (Log.NumErrors) { int32 k = 0; for (const TSharedRef<FTokenizedMessage>& Msg : Log.Messages) if (Msg->GetSeverity() == EMessageSeverity::Error && k++ < 5) Errors.Add(BP->GetName() + TEXT(" compile: ") + Msg->ToText().ToString()); MadeNow.Add(N); Hashes.Add(N, {SourceHash(All[N]), TEXT("failed")}); continue; }   // a failed compile is not saved or hashed, the last good asset on disk stays
		++Ok;
		if (BP->GeneratedClass) FBlueprintEditorUtils::PropagateParentBlueprintDefaults(BP->GeneratedClass);   // the parents' start values (a compile keeps the CDO's old ones: DartTrap kept TrapLevel 0, TrapBase has 1)
		UPackage* P = BP->GetOutermost(); FSavePackageArgs SA; SA.TopLevelFlags = RF_Public | RF_Standalone;
		if (!UPackage::SavePackage(P, BP, *FPackageName::LongPackageNameToFilename(P->GetName(), FPackageName::GetAssetPackageExtension()), SA)) { Errors.Add(BP->GetName() + TEXT(": not saved")); MadeNow.Add(N); }
		else { Hashes.Add(N, {SourceHash(All[N]), TEXT("new")}); MadeNow.Add(N); }   // what it was made from; its graph is noted on its first load (a load tidies some nodes: hashing now would make that look like an edit)
	}
	SaveHashes(Folder, Hashes);
	Report.Append(Errors);
	UE_LOG(LogPex, Display, TEXT("scripts -> Blueprints: %d made, %d compile clean, %d problems"), Order.Num(), Ok, Errors.Num());
	return Order.Num() - Ok;
}
#endif

// ---- FPapVM: runs .pex code (UESP "Compiled Script File Format" opcode table) ----

bool FPapVal::Truth() const
{
	switch (T) { case Obj: return O.Form != 0; case Str: return !S.IsEmpty(); case Int: case Bool: return I != 0; case Float: return F != 0; case Arr: return A.IsValid(); default: return false; }
}
int32 FPapVal::AsInt() const { return T == Float ? int32(F) : T == Str ? FCString::Atoi(*S) : (T == Int || T == Bool) ? I : 0; }
float FPapVal::AsFloat() const { return T == Float ? F : T == Str ? FCString::Atof(*S) : (T == Int || T == Bool) ? float(I) : 0.f; }
FString FPapVal::Text() const
{
	switch (T)
	{
	case Str: return S; case Int: return FString::FromInt(I); case Float: return FString::Printf(TEXT("%f"), F); case Bool: return I ? TEXT("True") : TEXT("False");   // unchecked: the game's float text
	case Obj: return O.Alias >= 0 ? FString::Printf(TEXT("[alias %d on %08X]"), O.Alias, O.Form) : FString::Printf(TEXT("[form %08X]"), O.Form);   // unchecked: the game's object text
	case Arr: return TEXT("[array]"); default: return TEXT("None");
	}
}

static FPapVal FromPex(const FPex::FValue& V)
{
	switch (V.Type) { case 2: return FPapVal::Of(V.S); case 3: return FPapVal::Of(V.I); case 4: return FPapVal::Of(V.F); case 5: return FPapVal::Of(V.B); default: return FPapVal(); }
}
static FPapVal Default(const FString& Type)
{
	const FString T = Type.ToLower();
	if (T.EndsWith(TEXT("[]"))) return FPapVal();
	if (T == TEXT("int")) return FPapVal::Of(0); if (T == TEXT("float")) return FPapVal::Of(0.f); if (T == TEXT("bool")) return FPapVal::Of(false); if (T == TEXT("string")) return FPapVal::Of(FString());
	return FPapVal();
}

const FPex::FObject* FPapVM::ObjOf(const FString& Script) const
{
	const FPex* P = Scripts.Find(Script.ToLower());
	return P && P->Objects.Num() ? &P->Objects[0] : nullptr;
}

const FPex::FFunction* FPapVM::Find(const FString& Script, const FString& State, const FString& Func, const FPex::FObject** Where) const
{
	// CK wiki "States (Papyrus)", How Functions Are Picked: the current state in the script, then in the scripts it extends;
	// then the empty state in the script, then in the scripts it extends. State names are not case-sensitive.
	for (int32 Pass = State.IsEmpty() ? 1 : 0; Pass < 2; ++Pass)
	{
		const FString& Want = Pass ? FString() : State;
		int32 d = 0;
		for (const FPex::FObject* O = ObjOf(Script); O && d++ < 64; O = O->Parent.IsEmpty() ? nullptr : ObjOf(O->Parent))
			for (const FPex::FFunction& F : O->Functions)
				if (F.Name.Equals(Func, ESearchCase::IgnoreCase) && F.State.Equals(Want, ESearchCase::IgnoreCase)) { *Where = O; return &F; }
	}
	return nullptr;
}

FPapVM::FInstance* FPapVM::Bind(const FPapObj& O, const FString& Script)
{
	const FPex::FObject* Top = ObjOf(Script);
	if (!Top) { Note(TEXT("no script ") + Script); return nullptr; }
	TArray<FInstance>& L = Bound.FindOrAdd(O);
	for (FInstance& I : L) if (I.Script.Equals(Script, ESearchCase::IgnoreCase)) return &I;
	FInstance& I = L.AddDefaulted_GetRef(); I.Script = Script; I.State = Top->AutoState;
	for (const FPex::FObject* X = Top; I.State.IsEmpty() && X && !X->Parent.IsEmpty(); ) if ((X = ObjOf(X->Parent)) != nullptr) I.State = X->AutoState;   // no auto state of its own: the parent's (INFERRED: DartTrap only acts in TrapBase's auto state Idle, and dart traps fire in the game; no OnBeginState for it, CK wiki OnBeginState)
	for (const FPex::FObject* X = Top; X; X = X->Parent.IsEmpty() ? nullptr : ObjOf(X->Parent))
		for (const FPex::FVariable& V : X->Vars) if (!I.Vars.Contains(V.Name)) { FPapVal D = V.Init.Type ? FromPex(V.Init) : Default(V.Type); I.Vars.Add(V.Name, D); }
	if (Host) I.BP = Host->Bind(O, Script, I.State);
	return &I;
}

bool FPapVM::SetProp(FInstance& I, const FString& Prop, const FPapVal& V)
{
	if (Host && I.BP) Host->SetProp(I.BP, Prop, V);
	for (const FPex::FObject* X = ObjOf(I.Script); X; X = X->Parent.IsEmpty() ? nullptr : ObjOf(X->Parent))
		for (const FPex::FProperty& P : X->Props)
			if (P.Name.Equals(Prop, ESearchCase::IgnoreCase) && !P.AutoVar.IsEmpty()) { I.Vars.Add(P.AutoVar, V); return true; }
	return false;
}

bool FPapVM::Push(FThread& Th, const FPapObj& Self, int32 Inst, const FPex::FObject* Obj, const FPex::FFunction* Fn, const TArray<FPapVal>& Args, const FString& RetTo)
{
	if (Th.Stack.Num() >= 256) { Note(TEXT("call depth 256: call dropped (returns None)")); return false; }   // call depth cap (OpenSky papyrus-vm.md)
	FFrame F; F.Obj = Obj; F.Fn = Fn; F.Self = Self; F.Inst = Inst; F.RetTo = RetTo;
	for (int32 k = 0; k < Fn->Params.Num(); ++k) { F.Locals.Add(Fn->Params[k].Key, Args.IsValidIndex(k) ? Args[k] : Default(Fn->Params[k].Value)); F.Types.Add(Fn->Params[k].Key, Fn->Params[k].Value); }
	for (const TPair<FString, FString>& L : Fn->Locals) { F.Locals.Add(L.Key, Default(L.Value)); F.Types.Add(L.Key, L.Value); }
	Th.Stack.Add(MoveTemp(F));
	return true;
}

bool FPapVM::Call(const FPapObj& Self, const FString& Func, const TArray<FPapVal>& Args, const FString& OnlyScript)
{
	TArray<FInstance>* L = Bound.Find(Self);
	if (!L) return false;
	for (int32 k = 0; k < L->Num(); ++k)
	{
		if (!OnlyScript.IsEmpty() && !(*L)[k].Script.Equals(OnlyScript, ESearchCase::IgnoreCase)) continue;
		if ((*L)[k].BP) { if (Host->Queue((*L)[k].BP, Func, Args)) return true; continue; }
		const FPex::FObject* W = nullptr; const FPex::FFunction* Fn = Find((*L)[k].Script, (*L)[k].State, Func, &W);
		if (!Fn || Fn->Native()) continue;
		TSharedPtr<FThread> Th = MakeShared<FThread>(); Th->Depth = NextDepth; Push(*Th, Self, k, W, Fn, Args, FString()); Live.Add(Th);
		return true;
	}
	return false;
}

int32 FPapVM::Event(const FPapObj& Self, const FString& Func, const TArray<FPapVal>& Args)
{
	int32 N = 0; TArray<FInstance>* L = Bound.Find(Self);
	if (L) for (int32 k = 0; k < L->Num(); ++k)
	{
		if ((*L)[k].BP) { N += Host->Queue((*L)[k].BP, Func, Args) ? 1 : 0; continue; }
		const FPex::FObject* W = nullptr; const FPex::FFunction* Fn = Find((*L)[k].Script, (*L)[k].State, Func, &W);
		if (!Fn || Fn->Native()) continue;
		TSharedPtr<FThread> Th = MakeShared<FThread>(); Th->Depth = NextDepth; Push(*Th, Self, k, W, Fn, Args, FString()); Live.Add(Th); ++N;   // NextDepth: the activation depth it runs at (an activate native sets it)
	}
	return N;
}

FPapVal FPapVM::Get(FFrame& F, const FPex::FValue& V)
{
	if (V.Type != 1) return FromPex(V);
	if (V.S.Equals(TEXT("self"), ESearchCase::IgnoreCase)) return FPapVal::Of(F.Self);
	if (FPapVal* L = F.Locals.Find(V.S)) return *L;
	if (TArray<FInstance>* B = Bound.Find(F.Self); B && B->IsValidIndex(F.Inst))
	{
		FInstance& I = (*B)[F.Inst];
		if (V.S.Equals(TEXT("::State"), ESearchCase::IgnoreCase)) return FPapVal::Of(I.State);
		if (FPapVal* X = I.Vars.Find(V.S)) return *X;
	}
	return FPapVal();
}

void FPapVM::Set(FFrame& F, const FString& Name, const FPapVal& V0)
{
	if (Name.IsEmpty() || Name.Equals(TEXT("::NoneVar"), ESearchCase::IgnoreCase)) return;
	const FPapVal V = V0.T == FPapVal::None ? Default(TypeOfVar(F, Name)) : V0;   // a typed variable never holds None: a call on None / a stub gives its type's default (0, 0.0, false, "")
	if (FPapVal* L = F.Locals.Find(Name)) { *L = V; return; }
	if (TArray<FInstance>* B = Bound.Find(F.Self); B && B->IsValidIndex(F.Inst))
	{
		FInstance& I = (*B)[F.Inst];
		if (Name.Equals(TEXT("::State"), ESearchCase::IgnoreCase)) { I.State = V.Text(); return; }
		I.Vars.Add(Name, V);
	}
}

FString FPapVM::TypeOfVar(const FFrame& F, const FString& Name) const
{
	if (const FString* T = F.Types.Find(Name)) return *T;
	if (const TArray<FInstance>* B = Bound.Find(F.Self); B && B->IsValidIndex(F.Inst))
		for (const FPex::FObject* X = ObjOf((*B)[F.Inst].Script); X; X = X->Parent.IsEmpty() ? nullptr : ObjOf(X->Parent))
			for (const FPex::FVariable& V : X->Vars) if (V.Name.Equals(Name, ESearchCase::IgnoreCase)) return V.Type;
	return FString();
}

bool FPapVM::IsBase(const FString& Script) const          // an engine type: a script that declares natives (ObjectReference, Actor, Quest ...)
{
	if (const bool* B = BaseCache.Find(Script)) return *B;
	bool b = false; if (const FPex::FObject* O = ObjOf(Script)) for (const FPex::FFunction& F : O->Functions) b |= F.Native();
	if (!b) for (const TPair<FString, FString>& T : PapSigTypes()) b |= T.Value.Equals(Script, ESearchCase::IgnoreCase);   // or a record type's script (Idle, Outfit ... declare no natives)
	return BaseCache.Add(Script, b);
}

FPapVal FPapVM::CastTo(const FPapVal& X, const FString& Type)
{
	if (X.T != FPapVal::Obj || Type.IsEmpty() || Type.EndsWith(TEXT("[]"))) return X;
	auto Has = [&]() { if (const TArray<FInstance>* L = Bound.Find(X.O)) for (const FInstance& I : *L) if (Extends(I.Script, Type)) return true; return false; };
	if (Has()) return X;                                         // a script attached to it
	if (!IsBase(Type))                                           // a script: attached in the game from the start (a placed ref's, a quest's), here on first ask
	{
		if (BindForm && !BindTried.Contains(X.O)) { BindTried.Add(X.O); BindForm(X.O); if (Has()) return X; }
		return FPapVal();                                        // a script it does not have
	}
	const FString E = TypeOf ? TypeOf(X.O) : FString();
	if (E.IsEmpty() || E.Equals(TEXT("Form"), ESearchCase::IgnoreCase) || Extends(E, Type)) return X;   // ponytail: an engine type we do not name yet (TypeOf "Form") keeps the object
	return FPapVal();
}

bool FPapVM::Extends(const FString& Script, const FString& Type) const
{
	int32 d = 0;
	for (const FPex::FObject* O = ObjOf(Script); O && d++ < 64; O = O->Parent.IsEmpty() ? nullptr : ObjOf(O->Parent)) if (O->Name.Equals(Type, ESearchCase::IgnoreCase)) return true;
	return false;
}

bool FPapVM::Invoke(FThread& Th, const FPapObj& Self, const FString& Func, const TArray<FPapVal>& Args, const FString& RetTo, const FString& Static, bool bParent, const FString& Want)
{
	FFrame& Cur = Th.Stack.Last();
	auto ToNative = [&](const FString& Script) -> bool
	{
		const FString Name = (Script + TEXT(".") + Func).ToLower();
		FPapVal Ret; float Wait = 0;
		if (!Native || !Native(Name, Self, Args, Ret, Wait)) { ++Missing.FindOrAdd(Name); }
		Set(Th.Stack.Last(), RetTo, Ret);
		if (Wait > 0) Th.Sleep = Wait;
		return true;
	};
	const FPex::FObject* W = nullptr; const FPex::FFunction* Fn = nullptr;
	if (!Static.IsEmpty())
	{
		Fn = Find(Static, FString(), Func, &W);
		if (Fn && !Fn->Native()) return Push(Th, FPapObj(), -1, W, Fn, Args, RetTo);
		return ToNative(W ? W->Name : Static);
	}
	if (bParent)
	{
		Fn = Cur.Obj && !Cur.Obj->Parent.IsEmpty() ? Find(Cur.Obj->Parent, FString(), Func, &W) : nullptr;
		if (Fn && !Fn->Native()) return Push(Th, Cur.Self, Cur.Inst, W, Fn, Args, RetTo);
		if (Fn) return ToNative(W->Name);
	}
	else if (TArray<FInstance>* L = Bound.Find(Self))
		for (int32 Pass = Want.IsEmpty() ? 1 : 0; Pass < 2; ++Pass)   // first the attached script the call is typed as (each script has its own state, CK wiki), then any
			for (int32 k = 0; k < L->Num(); ++k)
			{
				if (!Pass && !Extends((*L)[k].Script, Want)) continue;
				if ((*L)[k].BP) { FPapVal R; if (Host->Run((*L)[k].BP, Func, Args, &R, &Th.Await)) { if (Th.Await.S) Th.Await.RetTo = RetTo; else Set(Th.Stack.Last(), RetTo, R); return true; } continue; }   // a script that runs as its Blueprint
				if ((Fn = Find((*L)[k].Script, (*L)[k].State, Func, &W)) != nullptr) { if (Fn->Native()) return ToNative(W->Name); return Push(Th, Self, k, W, Fn, Args, RetTo); }
			}
	if (!bParent && !Self.IsNone() && !Bound.Contains(Self) && BindForm && !BindTried.Contains(Self) && !Want.IsEmpty() && !IsBase(Want))   // a call typed as a script on a form whose own scripts are not attached yet (a quest not started): attach them first, as a cast would (MQ102 -> DialogueWhiterun's DisallowComplexInteractions, 2026-11-07)
	{ BindTried.Add(Self); BindForm(Self); if (Bound.Contains(Self)) return Invoke(Th, Self, Func, Args, RetTo, Static, bParent, Want); }
	if (Self.IsNone() && !bParent) { Note(FString::Printf(TEXT("%s on None (in %s.%s)"), *Func, Cur.Obj ? *Cur.Obj->Name : TEXT("?"), Cur.Fn ? *Cur.Fn->Name : TEXT("?"))); Set(Cur, RetTo, FPapVal()); return true; }
	const FString Type = TypeOf ? TypeOf(Self) : FString();          // an object with no script of its own: its engine type's script
	if (!Type.IsEmpty() && (Fn = Find(Type, FString(), Func, &W)) != nullptr) { if (Fn->Native()) return ToNative(W->Name); return Push(Th, Self, -1, W, Fn, Args, RetTo); }
	if (Func.Equals(TEXT("onBeginState"), ESearchCase::IgnoreCase) || Func.Equals(TEXT("onEndState"), ESearchCase::IgnoreCase)) { Set(Cur, RetTo, FPapVal()); return true; }   // the state events a script leaves out
	return ToNative(Type.IsEmpty() ? TEXT("?") : Type);
}

void FPapVM::Tick(float Dt, int64 Budget)
{
	if (Host) Host->Tick(Dt, Budget);                                 // the Blueprints' waits
	TSharedPtr<FThread> Cut;                                  // the call that ran out of this tick's budget: it goes to the back, so a busy loop at the front cannot starve the rest (OpenSky papyrus-vm.md)
	// A cut call holds its script instance: that instance's other calls wait until it ends or reaches a latent wait; other instances
	// run past it (OpenSky papyrus-world.md "Event queue"; CK wiki "Threading Notes (Papyrus)": a thread unlocks its object only in a latent call). DK_PAP_LOCK=0 off.
	static const bool bLock = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PAP_LOCK")) != TEXT("0");
	auto Key = [](const FThread& T) { return T.Stack.Num() && T.Stack[0].Inst >= 0 ? TPair<FPapObj, int32>(T.Stack[0].Self, T.Stack[0].Inst) : TPair<FPapObj, int32>(FPapObj(), -1); };
	TSet<TPair<FPapObj, int32>> Held;
	if (bLock) for (const TSharedPtr<FThread>& T : Live) if (T->bHeld && Key(*T).Value >= 0) Held.Add(Key(*T));
	static const bool bSteps = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PAP_STEP")) != TEXT("0");   // fixed-step rules (FQuestRun::Tick); DK_PAP_STEP=0 off
	int32 Started = 0;
	for (int32 t = 0; t < Live.Num(); ++t)
	{
		TSharedPtr<FThread> Th = Live[t];
		if (Th->Await.S) { FPapVal R; if (Host && Host->Busy(Th->Await, &R)) continue; if (Th->Stack.Num()) Set(Th->Stack.Last(), Th->Await.RetTo, R); Th->Await = FPapAwait(); }   // a Blueprint event it called still waits: so does it
		if (Th->Sleep > 0) { Th->Sleep -= Dt; if (Th->Sleep > (bSteps ? 1e-4f : 0.f)) continue; Th->Sleep = 0; }   // whole steps: 30 x 1/30 s wakes Wait(1.0) on step 30, not 31 (float drift; OpenSky papyrus-vm.md "Scheduler")
		if (!Th->bHeld && Held.Num() && Held.Contains(Key(*Th))) continue;   // its instance is held by a cut call: waits, keeps its place
		RunDepth = Th->Depth;                                    // natives it calls see its activation depth (OpenSky papyrus-activation.md)
		if (Budget <= 0) continue;                               // not reached this tick: it keeps its place
		if (bSteps && Th->Stack.Num() == 1 && Th->Stack[0].Ip == 0 && !Th->bHeld && ++Started > 32) continue;   // an event not started yet: at most 32 start per tick, the rest wait in order (OpenSky papyrus-world.md "Event queue")
		while (Th->Stack.Num() && Th->Sleep <= 0 && !Th->Await.S && (Budget-- > 0 || (Cut = Th, false)))
		{
			FFrame& F = Th->Stack.Last();
			if (F.Ip >= F.Fn->Code.Num()) { const FString R = F.RetTo; Th->Stack.Pop(); if (Th->Stack.Num()) Set(Th->Stack.Last(), R, FPapVal()); continue; }
			const FPex::FOp& Op = F.Fn->Code[F.Ip++]; ++Ran;
			const TArray<FPex::FValue>& A = Op.Args;
			auto G = [&](int32 k) { return A.IsValidIndex(k) ? Get(F, A[k]) : FPapVal(); };
			auto Dst = [&](int32 k) { return A.IsValidIndex(k) && A[k].Type == 1 ? A[k].S : FString(); };
			auto Num = [&](int32 k, bool bInt, auto&& Fn) { const FPapVal X = G(1), Y = G(2); Set(F, Dst(0), bInt ? FPapVal::Of(int32(Fn(double(X.AsInt()), double(Y.AsInt())))) : FPapVal::Of(float(Fn(double(X.AsFloat()), double(Y.AsFloat()))))); };
			auto Cmp = [&](int32 Want)                // -1 lt, 0 eq ... compares args 1 and 2 (Papyrus rules: numbers as numbers, text case-insensitive)
			{
				const FPapVal X = G(1), Y = G(2); int32 C = 0;
				if (X.T == FPapVal::Str || Y.T == FPapVal::Str) C = X.Text().Compare(Y.Text(), ESearchCase::IgnoreCase);
				else if (X.T == FPapVal::Obj || Y.T == FPapVal::Obj || X.T == FPapVal::None || Y.T == FPapVal::None) C = (X.O == Y.O && (X.T == Y.T || (X.T != FPapVal::Obj && Y.T != FPapVal::Obj))) ? 0 : 1;
				else if (X.T == FPapVal::Float || Y.T == FPapVal::Float) C = X.AsFloat() < Y.AsFloat() ? -1 : X.AsFloat() > Y.AsFloat() ? 1 : 0;
				else C = X.AsInt() < Y.AsInt() ? -1 : X.AsInt() > Y.AsInt() ? 1 : 0;
				return C;
			};
			switch (Op.Op)
			{
			case 0x00: break;
			case 0x01: Num(0, true, [](double a, double b) { return a + b; }); break;
			case 0x02: Num(0, false, [](double a, double b) { return a + b; }); break;
			case 0x03: Num(0, true, [](double a, double b) { return a - b; }); break;
			case 0x04: Num(0, false, [](double a, double b) { return a - b; }); break;
			case 0x05: Num(0, true, [](double a, double b) { return a * b; }); break;
			case 0x06: Num(0, false, [](double a, double b) { return a * b; }); break;
			case 0x07: { const int32 b = G(2).AsInt(); Set(F, Dst(0), FPapVal::Of(b ? G(1).AsInt() / b : 0)); break; }
			case 0x08: { const float b = G(2).AsFloat(); Set(F, Dst(0), FPapVal::Of(b ? G(1).AsFloat() / b : 0.f)); break; }
			case 0x09: { const int32 b = G(2).AsInt(); Set(F, Dst(0), FPapVal::Of(b ? G(1).AsInt() % b : 0)); break; }
			case 0x0A: Set(F, Dst(0), FPapVal::Of(!G(1).Truth())); break;
			case 0x0B: Set(F, Dst(0), FPapVal::Of(-G(1).AsInt())); break;
			case 0x0C: Set(F, Dst(0), FPapVal::Of(-G(1).AsFloat())); break;
			case 0x0D: Set(F, Dst(0), G(1)); break;
			case 0x0E:
			{
				const FString T = TypeOfVar(F, Dst(0)).ToLower(); const FPapVal X = G(1);
				if (T == TEXT("int")) Set(F, Dst(0), FPapVal::Of(X.AsInt()));
				else if (T == TEXT("float")) Set(F, Dst(0), FPapVal::Of(X.AsFloat()));
				else if (T == TEXT("bool")) Set(F, Dst(0), FPapVal::Of(X.Truth()));
				else if (T == TEXT("string")) Set(F, Dst(0), FPapVal::Of(X.Text()));
				else Set(F, Dst(0), CastTo(X, T));      // Papyrus "as": None when the object is not that script (author's choice, 2026-11-07)
				break;
			}
			case 0x0F: Set(F, Dst(0), FPapVal::Of(Cmp(0) == 0)); break;
			case 0x10: Set(F, Dst(0), FPapVal::Of(Cmp(0) < 0)); break;
			case 0x11: Set(F, Dst(0), FPapVal::Of(Cmp(0) <= 0)); break;
			case 0x12: Set(F, Dst(0), FPapVal::Of(Cmp(0) > 0)); break;
			case 0x13: Set(F, Dst(0), FPapVal::Of(Cmp(0) >= 0)); break;
			case 0x14: F.Ip += A[0].I - 1; break;   // relative to this instruction
			case 0x15: if (G(0).Truth()) F.Ip += A[1].I - 1; break;
			case 0x16: if (!G(0).Truth()) F.Ip += A[1].I - 1; break;
			case 0x17: case 0x18: case 0x19:
			{
				TArray<FPapVal> Args; for (const FPex::FValue& X : Op.Extra) Args.Add(Get(F, X));
				if (Op.Op == 0x17)
				{
					const FPapVal S = G(1); FString Ty;                // the object's static type: self = this instance's script
					if (A[1].Type == 1 && A[1].S.Equals(TEXT("self"), ESearchCase::IgnoreCase)) { const TArray<FInstance>* B = Bound.Find(F.Self); Ty = B && B->IsValidIndex(F.Inst) ? (*B)[F.Inst].Script : F.Obj->Name; }
					else if (A[1].Type == 1) Ty = TypeOfVar(F, A[1].S);
					Invoke(*Th, S.O, A[0].S, Args, Dst(2), FString(), false, Ty);
				}
				else if (Op.Op == 0x18) Invoke(*Th, F.Self, A[0].S, Args, Dst(1), FString(), true);
				else Invoke(*Th, FPapObj(), A[1].S, Args, Dst(2), A[0].S, false);
				break;
			}
			case 0x1A: { const FPapVal R = G(0); const FString To = F.RetTo; Th->Stack.Pop(); if (Th->Stack.Num()) Set(Th->Stack.Last(), To, R); break; }
			case 0x1B: Set(F, Dst(0), FPapVal::Of(G(1).Text() + G(2).Text())); break;
			case 0x1C: case 0x1D:                    // propget name, object, dest / propset name, object, value
			{
				const FPapObj O = G(1).O; const FString Prop = A[0].S; bool bDone = false;
				if (TArray<FInstance>* L = Bound.Find(O))
					for (int32 k = 0; k < L->Num() && !bDone; ++k)
						for (const FPex::FObject* X = ObjOf((*L)[k].Script); X && !bDone; X = X->Parent.IsEmpty() ? nullptr : ObjOf(X->Parent))
							for (const FPex::FProperty& P : X->Props)
								if (P.Name.Equals(Prop, ESearchCase::IgnoreCase))
								{
									bDone = true;
									if (!P.AutoVar.IsEmpty()) { if (Op.Op == 0x1C) Set(F, Dst(2), (*L)[k].Vars.FindRef(P.AutoVar)); else (*L)[k].Vars.Add(P.AutoVar, G(2)); }
									else if (const int32 Fi = Op.Op == 0x1C ? P.Get : P.Set; X->Functions.IsValidIndex(Fi))
									{ TArray<FPapVal> Args; if (Op.Op == 0x1D) Args.Add(G(2)); Push(*Th, O, k, X, &X->Functions[Fi], Args, Op.Op == 0x1C ? Dst(2) : FString()); }
									break;
								}
				if (!bDone) { ++Missing.FindOrAdd(TEXT("property ") + Prop.ToLower()); if (Op.Op == 0x1C) Set(F, Dst(2), FPapVal()); }
				break;
			}
			case 0x1E: { FPapVal V; V.T = FPapVal::Arr; V.A = MakeShared<TArray<FPapVal>>(); const FString T = TypeOfVar(F, Dst(0)); V.A->Init(Default(T.LeftChop(2)), FMath::Clamp(G(1).AsInt(), 0, 100000)); Set(F, Dst(0), V); break; }   // length cap 100,000 (OpenSky papyrus-vm.md; ponytail: clamped, the exe may refuse instead: unchecked)
			case 0x1F: { const FPapVal V = G(1); Set(F, Dst(0), FPapVal::Of(V.A.IsValid() ? V.A->Num() : 0)); break; }
			case 0x20: { const FPapVal V = G(1); const int32 i = G(2).AsInt(); Set(F, Dst(0), V.A.IsValid() && V.A->IsValidIndex(i) ? (*V.A)[i] : FPapVal()); break; }
			case 0x21: { const FPapVal V = G(0); const int32 i = G(1).AsInt(); if (V.A.IsValid() && V.A->IsValidIndex(i)) (*V.A)[i] = G(2); break; }
			case 0x22: case 0x23:                    // array, dest, value, start
			{
				const FPapVal V = G(0), Want = G(2); int32 At = -1, S = G(3).AsInt();
				if (V.A.IsValid())
				{
					const TArray<FPapVal>& Ar = *V.A;
					auto Eq = [&](const FPapVal& X) { return X.T == FPapVal::Str ? X.S.Equals(Want.Text(), ESearchCase::IgnoreCase) : X.T == FPapVal::Obj || Want.T == FPapVal::Obj ? X.O == Want.O : X.T == FPapVal::Float ? X.F == Want.AsFloat() : X.AsInt() == Want.AsInt(); };
					if (Op.Op == 0x22) { for (int32 i = FMath::Max(0, S); i < Ar.Num(); ++i) if (Eq(Ar[i])) { At = i; break; } }
					else { for (int32 i = S < 0 ? Ar.Num() - 1 : FMath::Min(S, Ar.Num() - 1); i >= 0; --i) if (Eq(Ar[i])) { At = i; break; } }
				}
				Set(F, Dst(1), FPapVal::Of(At));
				break;
			}
			default: Note(FString::Printf(TEXT("opcode %02x in %s.%s"), Op.Op, *F.Obj->Name, *F.Fn->Name)); Th->Stack.Reset(); break;
			}
		}
		Th->bHeld = bLock && Cut == Th;                          // cut: holds its instance; ended or waiting (latent): lets it go
	}
	RunDepth = 0;                                             // outside a thread: depth 0 (a resumed latent call has lost its depth, OpenSky papyrus-activation.md)
	if (Cut && Live.Remove(Cut)) Live.Add(Cut);
	Live.RemoveAll([](const TSharedPtr<FThread>& T) { return T->Stack.IsEmpty(); });
	if (Host) Host->Flush();                               // calls the VM-run scripts made to Blueprints this tick: run now
}

// ---- FQuestRun: quests from their records + the game's scripts ----

FQuestRun::~FQuestRun() { if (PapNatives::Current == this) PapNatives::Current = nullptr; }

void FQuestRun::Init(const FGameData& Game, TMap<FString, FPex>&& Scripts, int32 Blueprints)
{
	G = &Game; VM.Scripts = MoveTemp(Scripts);
	if (Blueprints < 0) Blueprints = !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SCRIPTS")).Equals(TEXT("vm"), ESearchCase::IgnoreCase);   // Blueprints by default (author's choice, 2026-11-07); DK_SCRIPTS=vm: the VM runs all
	if (Blueprints) BPHost = MakeShared<FBlueprintHost>(VM);
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)
		if (R.Value.Sig == TEXT("GLOB")) { FActorRec D; GameFiles::ActorRec(R.Value, D); Globals.Add(R.Key, D.Value); }
	GameDays = Globals.FindRef(0x39u) + Globals.FindRef(0x38u) / 24.0;             // GLOB GameDaysPassed + GameHour (the world moves its own clock; DovahWorld sets this at Play)
	for (const TPair<uint32, FRef>& R : Game.Refs)
	{
		if (R.Value.Flags & 0x20) continue;                                       // deleted
		if (const FRecordInfo* B = Game.Records.Find(R.Value.Base); B && B->Sig == TEXT("NPC_")) ActorOf.FindOrAdd(R.Value.Base, R.Key);
		for (uint32 T : R.Value.RefTypes) RefsOfType.FindOrAdd(T).Add(R.Key);
	}
	// LCTN lists (layouts proven: xEdit wbDefinitionsTES5.pas): LCUN / ACUN unique NPCs (NPC_, ACHR, LCTN) win over "the first placed ACHR of the base";
	// LCSR / ACSR special refs (LCRT, ref, cell, grid y/x s16) per location, and PNAM children, for Location Alias Reference fills (OpenSky quest-state.md)
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)
	{
		if (R.Value.Sig != TEXT("LCTN")) continue;
		const int32 Pl = R.Value.Plugin;
		GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			auto U = [&](int32 o) { uint32 V; FMemory::Memcpy(&V, P + o, 4); return V ? Game.Global(Pl, V) : 0u; };
			if (S == TEXT("LCUN") || S == TEXT("ACUN")) { for (int32 o = 0; o + 12 <= L; o += 12) if (const uint32 N = U(o), A = U(o + 4); N && A && Game.Refs.Contains(A)) ActorOf.Add(N, A); }
			else if (S == TEXT("LCSR") || S == TEXT("ACSR")) { for (int32 o = 0; o + 16 <= L; o += 16) if (const uint32 T = U(o), F = U(o + 4); T && F) LocSpecial.FindOrAdd(R.Key).Add({T, F}); }
			else if (S == TEXT("PNAM") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); if (V) LocKids.FindOrAdd(V).Add(R.Key); }   // PNAM: already load order (GameFiles.cpp)
		});
	}
	VM.TypeOf = [this](const FPapObj& O) { return TypeOf(O); };
	VM.BindForm = [this](const FPapObj& O)                   // a form's own scripts, with their property values: a placed ref's, or a quest's (and its aliases') not started yet
	{
		if (O.Alias >= 0) return;
		static const bool bRefInit = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_REF_ONINIT")) != TEXT("0");   // DK_REF_ONINIT=0: placed refs get no OnInit (the old way)
		if (const FRef* R = G->Refs.Find(O.Form))                                    // BindForm runs once per object (BindTried), so OnInit fires once ever, queued ahead of the event that asked (OpenSky papyrus-world.md: OnInit, then OnCellAttach, then OnLoad; CK OnInit)
		{
			static const bool bBase = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_BASE_SCRIPTS")) != TEXT("0");   // DK_BASE_SCRIPTS=0: only the ref's own VMAD (the old way)
			FRecordScripts Bs, Sc; const FRecordInfo* B = bBase ? G->Records.Find(R->Base) : nullptr;
			const bool bB = B && GameFiles::RecordScripts(*G, *B, Bs), bR = GameFiles::RefScripts(*G, *R, Sc);
			if (bB) BindScripts(O, Bs.Scripts);   // the base form's scripts run on the ref; then the ref's own: same script = one instance, the ref's property values win per property (OpenSky papyrus-world.md)
			if (bR) BindScripts(O, Sc.Scripts);
			if ((bB || bR) && bRefInit) VM.Event(O, TEXT("OnInit"), {});
			return;
		}
		if (const FRecordInfo* R = G->Records.Find(O.Form); R && R->Sig == TEXT("QUST") && !Quests.Contains(O.Form))
		{ FQuest Q; GameFiles::Quest(*G, *R, Q); BindScripts(O, Q.Scripts.Scripts); for (const FRecordScripts::FAliasScripts& A : Q.Scripts.Aliases) BindScripts(FPapObj{O.Form, A.Alias}, A.Scripts); }
	};
	VM.Native = [this](const FString& N, const FPapObj& S, const TArray<FPapVal>& A, FPapVal& R, float& W) { return Native(N, S, A, R, W); };
	PapNatives::Current = this;                                                      // Blueprint calls go to this runner (ponytail: one runner at a time)
}

uint32 FQuestRun::RefOf(const FPapObj& O) const
{
	if (O.Alias < 0) return O.Form;
	const FRun* Q = Quests.Find(O.Form);
	return Q ? Q->Refs.FindRef(O.Alias) : 0;
}

const FRef* FQuestRun::Ref(uint32 Form) const { if (const FRef* M = Made.Find(Form)) return M; return G ? G->Refs.Find(Form) : nullptr; }

// OnAnimationEvent (CK OnAnimationEvent - Form) to every script registered for this sender and name (no case): a graph event or a
// clip note. A note "Func.<name>" reaches the scripts as <name> (OpenSky animation-events.md "Function events"). Returns scripts reached.
int32 FQuestRun::AnimEvent(uint32 Ref, const FString& Name)
{
	if (AnimRegs.IsEmpty() || !Ref) return 0;
	const FString E = Name.StartsWith(TEXT("Func."), ESearchCase::IgnoreCase) ? Name.Mid(5) : Name;
	TArray<FPapObj> To;
	for (const TPair<FPapObj, TArray<TPair<uint32, FString>>>& Rg : AnimRegs) for (const TPair<uint32, FString>& X : Rg.Value) if (X.Key == Ref && X.Value.Equals(E, ESearchCase::IgnoreCase)) To.AddUnique(Rg.Key);
	for (const FPapObj& O : To) Event(O, TEXT("OnAnimationEvent"), {FPapVal::Of(FPapObj{Ref, -1}), FPapVal::Of(E)});
	return To.Num();
}

// One tick of an actor's animation events: its clip notes (FRun::Notes) and its graph events (FRun::Fired names) together. A note the
// graph declares is raised as a graph event too, so it is in both lists: each name goes out once a tick (no case; "Func." taken off first).
int32 FQuestRun::AnimEvents(uint32 Ref, TArrayView<const FString> Names)
{
	if (AnimRegs.IsEmpty() || !Ref) return 0;
	TSet<FString> Sent; int32 N = 0;
	for (const FString& Nm : Names)
	{
		const FString E = (Nm.StartsWith(TEXT("Func."), ESearchCase::IgnoreCase) ? Nm.Mid(5) : Nm).ToLower();
		if (E.IsEmpty() || Sent.Contains(E)) continue;
		Sent.Add(E); N += AnimEvent(Ref, Nm);
	}
	return N;
}

int32 FQuestRun::Event(const FPapObj& O, const TCHAR* Ev, const TArray<FPapVal>& Args)
{
	if (O.IsNone()) return 0;
	if (!VM.Bound.Contains(O) && VM.BindForm && !VM.BindTried.Contains(O)) { VM.BindTried.Add(O); VM.BindForm(O); }   // a placed ref's own scripts (VMAD) on its first event
	return VM.Event(O, Ev, Args);
}

// RegisterForSleep (OpenSky papyrus-registrations.md "Sleep"; CK OnSleepStart - Form): the objects whose scripts asked ("sleep_events", DovahNatives)
// hear OnSleepStart(start, desired end) in game days passed when the player sleeps in a bed, OnSleepStop(interrupted) on waking. Waiting sends neither.
int32 FQuestRun::SleepEvent(bool bStart, float From, float To, bool bInterrupted)
{
	TArray<FPapObj> Who;
	for (const TPair<FPapObj, TMap<FString, FPapVal>>& S : State) if (const FPapVal* V = S.Value.Find(TEXT("sleep_events")); V && V->Truth()) Who.Add(S.Key);
	for (const FPapObj& O : Who)
		if (bStart) Event(O, TEXT("OnSleepStart"), {FPapVal::Of(From), FPapVal::Of(To)});
		else Event(O, TEXT("OnSleepStop"), {FPapVal::Of(bInterrupted)});
	return Who.Num();
}

// Record signature -> the script type of its forms (the engine types a script can be cast to). Script names as the game's
// own .pex files; signatures UESP.
const TMap<FString, FString>& PapSigTypes()
{
	static const TMap<FString, FString> Of = {{TEXT("QUST"), TEXT("Quest")}, {TEXT("GLOB"), TEXT("GlobalVariable")}, {TEXT("SCEN"), TEXT("Scene")}, {TEXT("MESG"), TEXT("Message")},
		{TEXT("FACT"), TEXT("Faction")}, {TEXT("NPC_"), TEXT("ActorBase")}, {TEXT("ARMO"), TEXT("Armor")}, {TEXT("IDLE"), TEXT("Idle")}, {TEXT("SOUN"), TEXT("Sound")}, {TEXT("SNDR"), TEXT("Sound")},
		{TEXT("WTHR"), TEXT("Weather")}, {TEXT("MUSC"), TEXT("MusicType")}, {TEXT("KYWD"), TEXT("Keyword")}, {TEXT("LCTN"), TEXT("Location")}, {TEXT("PACK"), TEXT("Package")}, {TEXT("DIAL"), TEXT("Topic")},
		{TEXT("SPEL"), TEXT("Spell")}, {TEXT("MISC"), TEXT("MiscObject")}, {TEXT("WEAP"), TEXT("Weapon")}, {TEXT("ACTI"), TEXT("Activator")}, {TEXT("FURN"), TEXT("Furniture")}, {TEXT("STAT"), TEXT("Static")},
		{TEXT("RACE"), TEXT("Race")}, {TEXT("IMAD"), TEXT("ImageSpaceModifier")}, {TEXT("FLST"), TEXT("FormList")}, {TEXT("CELL"), TEXT("Cell")}, {TEXT("WRLD"), TEXT("WorldSpace")},
		{TEXT("OTFT"), TEXT("Outfit")}, {TEXT("AMMO"), TEXT("Ammo")}, {TEXT("BOOK"), TEXT("Book")}, {TEXT("ALCH"), TEXT("Potion")}, {TEXT("INGR"), TEXT("Ingredient")}, {TEXT("KEYM"), TEXT("Key")},
		{TEXT("SLGM"), TEXT("SoulGem")}, {TEXT("SCRL"), TEXT("Scroll")}, {TEXT("SHOU"), TEXT("Shout")}, {TEXT("WOOP"), TEXT("WordOfPower")}, {TEXT("PERK"), TEXT("Perk")}, {TEXT("MGEF"), TEXT("MagicEffect")},
		{TEXT("ENCH"), TEXT("Enchantment")}, {TEXT("LVLI"), TEXT("LeveledItem")}, {TEXT("LVLN"), TEXT("LeveledActor")}, {TEXT("LVSP"), TEXT("LeveledSpell")}, {TEXT("LIGH"), TEXT("Light")}, {TEXT("DOOR"), TEXT("Door")},
		{TEXT("CONT"), TEXT("Container")}, {TEXT("FLOR"), TEXT("Flora")}, {TEXT("TACT"), TEXT("TalkingActivator")}, {TEXT("PROJ"), TEXT("Projectile")}, {TEXT("HAZD"), TEXT("Hazard")}, {TEXT("EXPL"), TEXT("Explosion")},
		{TEXT("EFSH"), TEXT("EffectShader")}, {TEXT("RFCT"), TEXT("VisualEffect")}, {TEXT("CLAS"), TEXT("Class")}, {TEXT("ECZN"), TEXT("EncounterZone")}, {TEXT("VTYP"), TEXT("VoiceType")}, {TEXT("ASTP"), TEXT("AssociationType")},
		{TEXT("INFO"), TEXT("TopicInfo")}, {TEXT("COBJ"), TEXT("ConstructibleObject")}, {TEXT("TXST"), TEXT("TextureSet")}, {TEXT("LCRT"), TEXT("LocationRefType")}, {TEXT("SNCT"), TEXT("SoundCategory")},
		{TEXT("IPDS"), TEXT("ImpactDataSet")}, {TEXT("SPGD"), TEXT("ShaderParticleGeometry")}};
	return Of;
}

FString FQuestRun::TypeOf(const FPapObj& O) const
{
	if (O.Alias >= 0)
	{
		if (const FRun* Q = Quests.Find(O.Form)) { for (const FQuest::FAlias& A : Q->Q.Aliases) if (int32(A.Id) == O.Alias) return A.bLocation ? TEXT("LocationAlias") : TEXT("ReferenceAlias"); }
		else if (const FRecordInfo* R = G ? G->Records.Find(O.Form) : nullptr; R && R->Sig == TEXT("QUST"))   // a quest not started: its record says which aliases are locations
		{
			if (!LocAliases.Contains(O.Form)) { FQuest Qr; GameFiles::Quest(*G, *R, Qr); TSet<int32>& L = LocAliases.Add(O.Form); for (const FQuest::FAlias& A : Qr.Aliases) if (A.bLocation) L.Add(int32(A.Id)); }
			return LocAliases[O.Form].Contains(O.Alias) ? TEXT("LocationAlias") : TEXT("ReferenceAlias");
		}
		return TEXT("ReferenceAlias");
	}
	if (O.Form == Player) return TEXT("Actor");
	if (Effects.Contains(O)) return TEXT("ActiveMagicEffect");
	if (const FRef* R = Ref(O.Form))
	{
		const FRecordInfo* B = G->Records.Find(R->Base);
		return B && (B->Sig == TEXT("NPC_") || B->Sig == TEXT("LVLN")) ? TEXT("Actor") : TEXT("ObjectReference");
	}
	const FRecordInfo* R = G->Records.Find(O.Form);
	if (!R) return FString();
	const FString* T = PapSigTypes().Find(R->Sig);
	return T ? *T : TEXT("Form");
}

// A story event's data member by its code: two ASCII bytes, low first ('R1' = 0x3152; OpenSky StoryEventData, xEdit wbEventMemberEnum). Values (V1, V2) are not forms: 0.
static uint32 StoryRef(const FQuestRun::FStory& E, uint32 M)
{
	switch (M & 0xFFFF)
	{
	case 0x3152: return E.R1; case 0x3252: return E.R2; case 0x314C: return E.L1; case 0x324C: return E.L2;
	case 0x314B: return E.K1; case 0x3146: return E.F1; case 0x314F: return E.O1; case 0x3151: return E.Q1;
	default: return 0;
	}
}

// A global's value now, for conditions: the time globals GameHour (0x38) / GameDaysPassed (0x39) from the clock through the
// GlobalVariable.GetValue native (scripts and conditions agree), others the session value; false = no such global (OpenSky
// global-variables.md "The lookup seam": the clock answers the time globals; no answer fails). DK_CLOCK_GLOBALS=0: the stored value.
static bool GlobalNow(FQuestRun& R, uint32 Gl, float& V)
{
	static const bool bClock = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_CLOCK_GLOBALS")) != TEXT("0");
	const float* F = R.Globals.Find(Gl);
	if (!F) return false;
	V = *F;
	if (bClock && (Gl == 0x38u || Gl == 0x39u)) { FPapVal Ret; float W = 0; if (PapNatives::Run(R, TEXT("globalvariable.getvalue"), FPapObj{Gl, -1}, {}, Ret, W)) V = Ret.AsFloat(); }
	return true;
}

float FQuestRun::Ask(const FCondition& In, uint32 Subject, uint32 Quest, bool& bKnown)
{
	bKnown = false;
	if (In.Op & 16) return 0.f;                                                     // swap subject and target (OpenSky conditions.md): we keep no target yet: not run
	FCondition C = In;                                                              // run on (OpenSky conditions.md): 2 reference, 5 quest alias (P3) -> asked as the subject; 3 combat target: the world's
	if (C.RunOn == 2) { Subject = C.Ref; C.RunOn = 0; }
	else if (C.RunOn == 5) { Subject = Quest ? RefOf(FPapObj{Quest, C.P3}) : 0u; C.RunOn = 0; if (!Subject) return 0.f; }
	else if (C.RunOn == 7) { Subject = Story ? StoryRef(*Story, uint32(C.P3)) : 0u; C.RunOn = 0; if (!Subject) return 0.f; }   // 7 event data: the member P3 names (OpenSky story-manager.md); outside a walk: not run
	else if (C.RunOn != 0 && C.RunOn != 3) return 0.f;
	bKnown = true;
	const FRun* Q = Quests.Find(C.P1);
	switch (C.Func)
	{
	case 576:                                                                       // GetEventData: P1 low 16 bits = how (0 is ID, 2 value, 3 has keyword), high 16 = member (proven: xEdit ConditionEventToStr: low 16 = gdEventFunctionEnum 0 GetIsID 1 IsInList 2 GetValue 3 HasKeyword 4 GetItemValue, high 16 = member)
	{
		if (!Story) { bKnown = false; return 0.f; }
		const uint32 How = C.RawP1 & 0xFFFF, M = C.RawP1 >> 16, X = StoryRef(*Story, M);
		if (How == 0) { const FRef* R = X ? Ref(X) : nullptr; return X && (X == C.P2 || (R && R->Base == C.P2)) ? 1.f : 0.f; }   // a ref member also matches its base form
		if (How == 2) return M == 0x3156 ? Story->V1 : M == 0x3256 ? Story->V2 : 0.f;
		if (How == 3) return M == 0x314B && Story->K1 == C.P2 ? 1.f : 0.f;
		bKnown = false; return 0.f;
	}
	case 74: { float V = 0; if (!GlobalNow(*this, C.P1, V)) bKnown = false; return V; }   // GetGlobalValue (function numbers: DumpRefs -Quests learned xEdit's names); an unknown global fails, not 0 (OpenSky global-variables.md)
	case 56: return Q && Q->bRunning ? 1.f : 0.f;                                  // GetQuestRunning
	case 58: return Q ? float(Q->Stage) : 0.f;                                     // GetStage
	case 59: return Q && Q->Stages.Contains(int32(C.P2)) ? 1.f : 0.f;              // GetStageDone
	case 543: return Q && Q->bDone ? 1.f : 0.f;                                    // GetQuestCompleted
	default: break;
	}
	if (C.RunOn == 0) if (const float V = PapNatives::AskCondition(*this, C, Subject, Quest, bKnown); bKnown) return V;
	bKnown = false;
	return AskWorld ? AskWorld(C, Subject, bKnown) : 0.f;
}

bool FQuestRun::Pass(const TArray<FCondition>& Cs, uint32 Subject, uint32 Quest)
{
	return PassConditions(Cs, [&](const FCondition& C, bool& bKnown)
		{ const float V = Ask(C, Subject, Quest, bKnown); if (!bKnown) ++VM.Missing.FindOrAdd(FString::Printf(TEXT("condition function %d"), C.Func)); return V; },
		[&](uint32 G, float& V) { return GlobalNow(*this, G, V); });
}

bool FQuestRun::Start(uint32 Quest)
{
	const FRecordInfo* R = G->Records.Find(Quest);
	if (!R || R->Sig != TEXT("QUST")) return false;
	FRun& Q = Quests.FindOrAdd(Quest);
	if (Q.bRunning) return true;
	Q = FRun(); GameFiles::Quest(*G, *R, Q.Q); Q.bRunning = true;
	static const bool bCreate = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_ALIAS_CREATE")) != TEXT("0");
	static const bool bForce = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_ALIAS_FORCE")) != TEXT("0");
	static const bool bOptional = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_ALIAS_OPTIONAL")) != TEXT("0");
	static const bool bLocRef = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_LOC_ALIAS")) != TEXT("0");
	TArray<TPair<const FQuest::FAlias*, uint32>> Filled; FString Stop;          // OnFill waits until every required alias filled
	for (const FQuest::FAlias& A : Q.Q.Aliases)                                   // fill in order (later aliases may point at earlier ones)
	{
		const uint32* Fd = Story ? A.Fill.Find(TEXT("ALFD")) : nullptr;               // ALFE + ALFD: fill from the story event's data member (OpenSky story-manager.md; ALFD = member code, proven: xEdit ALFD u32 gdEventMemberEnum)
		if (A.bLocation) { if (const uint32* L = A.Fill.Find(TEXT("ALFL"))) Q.Refs.Add(A.Id, *L); else if (Fd) if (const uint32 L2 = StoryRef(*Story, *Fd)) Q.Refs.Add(A.Id, L2); continue; }
		uint32 Ref = 0; FString How;
		if (const uint32* V = A.Fill.Find(TEXT("ALFR"))) { Ref = *V; How = TEXT("forced"); }
		else if (Fd) { Ref = StoryRef(*Story, *Fd); How = TEXT("from event ") + Story->Code; }
		else if (const uint32* N = A.Fill.Find(TEXT("ALUA"))) { Ref = ActorOf.FindRef(*N); How = TEXT("unique actor"); }
		else if (const uint32* Co = A.Fill.Find(TEXT("ALCO")); Co && bCreate)   // Create Reference to Object: ALCO base, placed at the ALCA alias (s16 alias, u16 0 At / 0x8000 In: proven layout xEdit wbDefinitionsTES5.pas; OpenSky quest-state.md). DK_ALIAS_CREATE=0: not run
		{
			const uint32* Ca = A.Fill.Find(TEXT("ALCA")); const int32 AtAlias = Ca ? int32(int16(*Ca & 0xFFFF)) : -1; const uint32 At = AtAlias >= 0 ? Q.Refs.FindRef(AtAlias) : 0u;
			if (Ca && (*Ca >> 16) & 0x8000) How = TEXT("not run: create in a container");   // ponytail: In (inside the alias's inventory) not built
			else if (At) { FPapVal Rv; float W = 0; if (PapNatives::Run(*this, TEXT("objectreference.placeatme"), FPapObj{At, -1}, {FPapVal::Of(FPapObj{*Co, -1})}, Rv, W)) Ref = Rv.O.Form; How = FString::Printf(TEXT("created at alias %d"), AtAlias); }   // ponytail: ALCL level ignored
			else How = FString::Printf(TEXT("not run: create at alias %d (empty)"), AtAlias);
		}
		else if (const uint32* T = A.Fill.Find(TEXT("ALRT")))                     // CK: a ref fills one alias of a quest, unless "Allow Reuse in Quest" (bit 3, UESP; unchecked: MQ101's aliases have it off)
		{
			auto Free = [&](uint32 X) { return (A.Flags & 8) || !Q.Refs.FindKey(X); };
			const uint32* Fa = A.Fill.Find(TEXT("ALFA")); const uint32 Loc = Fa && bLocRef ? Q.Refs.FindRef(int32(*Fa)) : 0u;   // ALFA s32: the location alias (xEdit)
			if (Loc)                                                                   // Location Alias Reference: the location's own special refs of that type, then its child locations (PNAM), nearest first (OpenSky quest-state.md). DK_LOC_ALIAS=0: any ref of the type (the old way)
			{
				TArray<uint32> Ring = {Loc}; TSet<uint32> Seen = {Loc};
				for (int32 i = 0; i < Ring.Num() && !Ref; ++i)
				{
					if (const TArray<TPair<uint32, uint32>>* Sp = LocSpecial.Find(Ring[i])) for (const TPair<uint32, uint32>& E : *Sp) if (E.Key == *T && Free(E.Value)) { Ref = E.Value; break; }
					if (const TArray<uint32>* K = LocKids.Find(Ring[i])) for (uint32 C : *K) if (!Seen.Contains(C)) { Seen.Add(C); Ring.Add(C); }
				}
				How = FString::Printf(TEXT("location ref type in %08X (%d places looked)"), Loc, Ring.Num());
			}
			else
			{
				const TArray<uint32>* L = RefsOfType.Find(*T);
				if (L) for (uint32 X : *L) if (Free(X)) { Ref = X; break; }
				How = FString::Printf(TEXT("location ref type (%d with it)"), L ? L->Num() : 0);
			}
		}
		else { How = A.Fill.Num() ? TEXT("not run:") : TEXT("empty at start"); for (const TPair<FString, uint32>& P : A.Fill) How += TEXT(" ") + P.Key; }
		if (Ref) { Q.Refs.Add(A.Id, Ref); Filled.Add({&A, Ref}); }
		if (Ref && A.Forced >= 0 && bForce) { Q.Refs.Add(A.Forced, Ref); for (const FQuest::FAlias& T : Q.Q.Aliases) if (int32(T.Id) == A.Forced) Filled.Add({&T, Ref}); }   // ALFI Force Into Alias When Filled: the ref also fills that alias, the last source in fill order wins (OpenSky quest-state.md). DK_ALIAS_FORCE=0: off
		if (Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f alias %d %s: %08X (%s)"), Clock, A.Id, *A.Name, Ref, *How));
		if (!Ref && !How.StartsWith(TEXT("empty"))) ++VM.Missing.FindOrAdd(TEXT("alias fill ") + How.Left(20));
		if (!Ref && bOptional && !(A.Flags & 0x2) && !How.StartsWith(TEXT("empty")) && !How.StartsWith(TEXT("not run"))) { Stop = FString::Printf(TEXT("%d %s"), A.Id, *A.Name); break; }   // a required alias (ALST FNAM 0x2 Optional off: proven, xEdit) that cannot fill stops the start; fills we do not run yet ("not run") do not count
	}
	if (!Stop.IsEmpty())                                                          // the start fails and writes nothing: no alias packages, no scripts, no OnInit (OpenSky quest-state.md; ponytail: a ref a create fill already placed stays). DK_ALIAS_OPTIONAL=0: off
	{
		if (Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f quest %s not started: required alias %s did not fill"), Clock, *Q.Q.Edid, *Stop));
		Quests.Remove(Quest); return false;
	}
	if (OnFill) for (const TPair<const FQuest::FAlias*, uint32>& F : Filled) OnFill(Quest, *F.Key, F.Value);
	const FPapObj Me{Quest, -1};
	BindScripts(Me, Q.Q.Scripts.Scripts);
	for (const FRecordScripts::FAliasScripts& A : Q.Q.Scripts.Aliases) BindScripts(FPapObj{Quest, A.Alias}, A.Scripts);
	VM.Event(Me, TEXT("OnInit"), {});
	for (const FRecordScripts::FAliasScripts& A : Q.Q.Scripts.Aliases) VM.Event(FPapObj{Quest, A.Alias}, TEXT("OnInit"), {});
	if (Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f quest %s started: %d aliases filled of %d, %d scripts attached"), Clock, *Q.Q.Edid, Q.Refs.Num(), Q.Q.Aliases.Num(), VM.Bound.FindRef(Me).Num()));
	for (const FQuest::FStage& S : Q.Q.Stages) if (S.Flags & 0x02) { SetStage(Quest, S.Index); break; }   // Start Up Stage
	for (const TPair<uint32, FRecordInfo>& It : G->Records)                         // scenes that begin with their quest
		if (It.Value.Sig == TEXT("SCEN")) { FGameScene Sc; if (GameFiles::Scene(*G, It.Value, Sc) && Sc.Quest == Quest && (Sc.Flags & 1)) { FPapVal Rv; float W = 0; if (!World || !World(TEXT("scene.start"), FPapObj{It.Key, -1}, {}, Rv, W)) ++VM.Missing.FindOrAdd(TEXT("scene.start")); } }
	return true;
}

// Story manager (OpenSky story-manager.md + formats/story-manager.md; CK wiki "Story Manager", "SM Quest Node"). The tree is built on the first event: a node
// goes under its PNAM parent, siblings in SNAM (previous sibling) chain order, a split chain keeps file order. The event's SMEN nodes are walked in tree order:
// a node whose conditions fail is skipped with its subtree; an event / branch node tries its children until one takes the event; a quest node starts a quest
// that is not running, whose reset time passed and whose own story conditions (QUST after NEXT) pass, then the walk stops, unless the node shares the event
// (0x20000). 0x40000: up to MNAM quests; 0x10000: the least started first; 0x01: start at a random child and go round; XNAM: at most that many running.
// Conditions: subject the player (OpenSky pick), run on 7 reads the event data. Returns true when a quest started.
bool FQuestRun::StoryEvent(const FStory& In)
{
	FStory E = In;                                                                  // an event with no L1: the current location of its R1, else the player's (OpenSky story-manager.md "Event data")
	if (!E.L1) { FPapVal L; float W = 0; if (PapNatives::Run(*this, TEXT("objectreference.getcurrentlocation"), FPapObj{E.R1 ? E.R1 : Player, -1}, {}, L, W)) E.L1 = L.O.Form; }
	if (!SmKids.Contains(MAX_uint32))                                               // MAX_uint32: "tree built" mark
	{
		SmKids.Add(MAX_uint32);
		TMap<uint32, TArray<uint32>> Under;
		for (const TPair<uint32, FRecordInfo>& It : G->Records)
			if (It.Value.Sig == TEXT("SMBN") || It.Value.Sig == TEXT("SMQN") || It.Value.Sig == TEXT("SMEN"))
			{ FSmNode N; if (GameFiles::SmNode(*G, It.Value, N)) { Under.FindOrAdd(N.Parent).Add(It.Key); SmNodes.Add(It.Key, MoveTemp(N)); } }
		for (const TPair<uint32, TArray<uint32>>& U : Under)
		{
			TArray<uint32>& Out = SmKids.Add(U.Key);
			TMap<uint32, uint32> Next; for (uint32 K : U.Value) Next.Add(SmNodes[K].Prev, K);
			for (uint32 K = Next.FindRef(0); K && Out.Num() < U.Value.Num() && !Out.Contains(K); K = Next.FindRef(K)) Out.Add(K);
			for (uint32 K : U.Value) if (!Out.Contains(K)) Out.Add(K);
		}
		TSet<uint32> Seen;
		TFunction<void(uint32)> Walk = [&](uint32 Id)                                   // event nodes in tree order (they sit under a branch node named Root)
		{
			if (Seen.Contains(Id)) return; Seen.Add(Id);
			if (const FSmNode* N = SmNodes.Find(Id); N && N->Sig == TEXT("SMEN")) { SmEvents.FindOrAdd(N->Event).Add(Id); return; }
			if (const TArray<uint32>* K = SmKids.Find(Id)) for (uint32 C : *K) Walk(C);
		};
		for (const TPair<uint32, TArray<uint32>>& U : Under) if (!SmNodes.Contains(U.Key)) for (uint32 C : SmKids[U.Key]) Walk(C);   // roots: no parent, or a parent not found
		UE_LOG(LogTemp, Display, TEXT("story manager: %d nodes, %d event codes"), SmNodes.Num(), SmEvents.Num());
	}
	const TArray<uint32>* Evs = SmEvents.Find(E.Code);
	if (Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f story event %s (%d event nodes)"), Clock, *E.Code, Evs ? Evs->Num() : 0));
	if (!Evs) return false;
	const FStory* Was = Story; Story = &E; bool bStarted = false;
	auto Round = [](uint32 Flags, int32 Num, TFunctionRef<bool(int32)> Fn)       // 0x01 random: start at a random place and go round (ponytail: FMath::Rand, not a seeded stream)
	{
		const int32 S = (Flags & 1) && Num > 1 ? FMath::RandRange(0, Num - 1) : 0;
		for (int32 i = 0; i < Num; ++i) if (Fn((S + i) % Num)) return true;
		return false;
	};
	TFunction<bool(uint32, int32)> Try = [&](uint32 Id, int32 Depth) -> bool        // true = the event is taken
	{
		const FSmNode* N = SmNodes.Find(Id);
		if (!N || Depth > 32 || !Pass(N->Conds, Player, 0)) return false;
		if (N->Sig != TEXT("SMQN"))
		{
			const TArray<uint32>* K = SmKids.Find(Id);
			return K && Round(N->Flags, K->Num(), [&](int32 i) { return Try((*K)[i], Depth + 1); });
		}
		int32 Running = 0; for (const FSmNode::FQ& Q : N->Quests) if (const FRun* R = Quests.Find(Q.Quest); R && R->bRunning) ++Running;
		TArray<int32> Idx; for (int32 i = 0; i < N->Quests.Num(); ++i) Idx.Add(i);
		if (N->Flags & 0x10000) Idx.StableSort([&](int32 a, int32 b) { const TPair<double, int32>* A = SmStarts.Find(N->Quests[a].Quest); const TPair<double, int32>* B = SmStarts.Find(N->Quests[b].Quest); return (A ? A->Value : 0) < (B ? B->Value : 0); });
		const int32 Want = (N->Flags & 0x40000) ? FMath::Max(1, int32(N->NumRun)) : 1;
		int32 Did = 0;
		Round(N->Flags, Idx.Num(), [&](int32 i)
		{
			if (N->MaxRun && Running >= int32(N->MaxRun)) return true;
			const FSmNode::FQ& Qe = N->Quests[Idx[i]];
			if (const FRun* R = Quests.Find(Qe.Quest); R && R->bRunning) return false;
			if (const TPair<double, int32>* S = SmStarts.Find(Qe.Quest); S && Qe.ResetHours > 0 && (GameDays - S->Key) * 24.0 < Qe.ResetHours) return false;   // hours until reset (ponytail: FNAM "full day" not used)
			FQuest Qr; const FRecordInfo* Ri = G->Records.Find(Qe.Quest);
			if (!Ri || !GameFiles::Quest(*G, *Ri, Qr) || !Pass(Qr.EventConds, Player, Qe.Quest) || !Start(Qe.Quest)) return false;
			TPair<double, int32>& S = SmStarts.FindOrAdd(Qe.Quest); S.Key = GameDays; ++S.Value; ++Running;
			if (Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f story event %s starts %s"), Clock, *E.Code, *Qr.Edid));
			const FPapObj Me{Qe.Quest, -1};                                         // the started quest's scripts hear their OnStory event, arguments in the CK wiki page's order (OpenSky story-manager.md "Papyrus events"); other codes send none
			auto O = [](uint32 F) { return FPapVal::Of(FPapObj{F, -1}); };
			const FPapVal V1 = FPapVal::Of(int32(E.V1)), V2 = FPapVal::Of(int32(E.V2));
			if (E.Code == TEXT("SCPT")) Event(Me, TEXT("OnStoryScript"), {O(E.K1), O(E.L1), O(E.R1), O(E.R2), V1, V2});
			else if (E.Code == TEXT("KILL")) Event(Me, TEXT("OnStoryKillActor"), {O(E.R2), O(E.R1), O(E.L1), V1, V2});
			else if (E.Code == TEXT("CLOC")) Event(Me, TEXT("OnStoryChangeLocation"), {O(E.R1), O(E.L1), O(E.L2)});
			else if (E.Code == TEXT("AIPL")) Event(Me, TEXT("OnStoryAddToPlayer"), {O(E.R2), O(E.R1), O(E.L1), O(E.F1), V1});
			else if (E.Code == TEXT("ASSU")) Event(Me, TEXT("OnStoryAssaultActor"), {O(E.R2), O(E.R1), O(E.L1), V1});
			else if (E.Code == TEXT("ADCR")) Event(Me, TEXT("OnStoryCrimeGold"), {O(E.R2), O(E.R1), O(E.F1), V1, V2});
			else if (E.Code == TEXT("SKIL")) Event(Me, TEXT("OnStoryIncreaseSkill"), {FPapVal::Of(FString(PapNatives::SkillName(int32(E.V1) - 6)))});   // V1 = the skill's actor value 6-23 (as magiceffect.getassociatedskill; UESP), sent as its Papyrus name
			return ++Did >= Want;
		});
		if (Did) bStarted = true;
		return Did > 0 && !(N->Flags & 0x20000);
	};
	for (uint32 Id : *Evs) if (Try(Id, 0)) break;
	Story = Was;
	return bStarted;
}

int32 FQuestRun::PackageEvent(uint32 Package, uint32 Actor, int32 Which)
{
	if (!Package || !Actor || Which < 0 || Which > 2) return 0;
	const TCHAR* Names[] = {TEXT("OnPackageStart"), TEXT("OnPackageEnd"), TEXT("OnPackageChange")};
	Event(FPapObj{Actor, -1}, Names[Which], {FPapVal::Of(FPapObj{Package, -1})});
	const FRecordInfo* R = G->Records.Find(Package); FRecordScripts Sc;
	if (!R || R->Sig != TEXT("PACK")) return 0;
	GameFiles::RecordScripts(*G, *R, Sc);
	if (!Sc.bAll) return 0;
	const FPapObj Me{Package, -1};
	if (!VM.Bound.Contains(Me)) BindScripts(Me, Sc.Scripts);   // property defaults once; preserve script state across package runs
	int32 Ran = 0;
	for (const FFragment& F : Sc.Fragments) if (F.Log == Which)
	{
		VM.Bind(Me, F.Script);
		Ran += VM.Call(Me, F.Function, {FPapVal::Of(FPapObj{Actor, -1})}, F.Script);
	}
	if (Ran && Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f package %s %s actor %08X: %d fragments queued"), Clock, *R->Edid, Names[Which], Actor, Ran));
	return Ran;
}

void FQuestRun::BindScripts(const FPapObj& O, const TArray<FScriptRef>& Ss)
{
	for (const FScriptRef& S : Ss)
		if (FPapVM::FInstance* I = VM.Bind(O, S.Name))
			for (const FScriptProp& P : S.Props)
			{
				auto One = [&](const FScriptProp::FValue& X, uint8 T) { switch (T) { case 1: return FPapVal::Of(FPapObj{X.Form, X.Alias}); case 2: return FPapVal::Of(X.S); case 3: return FPapVal::Of(X.I); case 4: return FPapVal::Of(X.F); case 5: return FPapVal::Of(X.I != 0); } return FPapVal(); };
				FPapVal V;
				if (P.Type > 10) { V.T = FPapVal::Arr; V.A = MakeShared<TArray<FPapVal>>(); for (const FScriptProp::FValue& X : P.Values) V.A->Add(One(X, P.Type - 10)); }
				else if (P.Values.Num()) V = One(P.Values[0], P.Type);
				VM.SetProp(*I, P.Name, V);
			}
}

// SetStage (OpenSky quest-state.md; CK wiki SetStage, Quest Stages Tab): a stopped quest runs again first; a stage already reached changes nothing
// (unless DNAM "Allow repeated stages"); GetStage = the highest reached, IsStageDone = the set. The fragments of every passing log entry run, in
// entry order ("run for all entries where the conditions pass"); a passing entry with QSDT 0x01 completes the quest, 0x02 fails every shown
// objective (proven: xEdit QSDT Complete Quest / Fail Quest). ponytail: the quest's own failed flag and the journal's log entry are not kept (no field).
bool FQuestRun::SetStage(uint32 Quest, int32 Stage)
{
	FRun* Q = Quests.Find(Quest);
	if (Q && !Q->bRunning) Q->bRunning = true;                                       // stopped after a run: running again, its stages and aliases kept (OpenSky: start moves the running flag only)
	else if (!Q && !Start(Quest)) return false;                                     // never run: a full start (aliases, OnInit, start-up stage)
	Q = Quests.Find(Quest);
	if (!Q || !Q->bRunning) return false;                                         // a start-up stage shut it down again
	if (Q->Stages.Contains(Stage) && !(Q->Q.Flags & 0x08)) return false;            // done already (DNAM "Allow repeated stages" off)
	const FQuest::FStage* St = Q->Q.Stages.FindByPredicate([&](const FQuest::FStage& S) { return S.Index == Stage; });
	Q->Stages.Add(Stage); Q->Stage = FMath::Max(Q->Stage, Stage);                    // GetStage = the highest stage set: MQ101 sets 14 after 15 while its cart horse package needs GetStage >= 15 (data, DumpRefs -Pack)
	TArray<int32> Logs;
	if (St) for (int32 k = 0; k < St->Logs.Num(); ++k) if (Pass(St->Logs[k].Conds, Player, Quest)) Logs.Add(k);
	if (!St || St->Logs.IsEmpty()) Logs.Add(0);                                     // a stage with no log entry: its one fragment slot (0)
	FString Frag;
	for (int32 Log : Logs)
		for (const FFragment& F : Q->Q.Scripts.Fragments)
			if (F.Stage == Stage && F.Log == Log) { Frag += (Frag.IsEmpty() ? TEXT("") : TEXT(", ")) + F.Function; VM.Call(FPapObj{Quest, -1}, F.Function, {}, F.Script); break; }
	if (Trace.Num() < TraceMax) Trace.Add(FString::Printf(TEXT("%.2f %s stage %d (log entries %s) %s"), Clock, *Q->Q.Edid, Stage, *FString::JoinBy(Logs, TEXT(","), [](int32 X) { return FString::FromInt(X); }), *Frag));
	Q = Quests.Find(Quest);                                                          // a fragment may have started quests (the map can move)
	if (!Q) return true;
	if (St) for (int32 Log : Logs) if (St->Logs.IsValidIndex(Log))
	{
		if (St->Logs[Log].Flags & 0x01) Q->bDone = true;                             // QSDT Complete Quest
		if (St->Logs[Log].Flags & 0x02) for (TPair<int32, uint8>& O : Q->Objectives) if (O.Value & 1) O.Value |= 4;   // QSDT Fail Quest: every shown objective fails
	}
	if (St && (St->Flags & 0x04)) Q->bRunning = false;                               // Shut Down Stage
	return true;
}

void FQuestRun::Tick(float Dt0)
{
	// Fixed steps of 1/30 s (OpenSky papyrus-world.md "Frame hook and fixed step"): the frame time goes in an accumulator, whole steps only, at most 4
	// per frame and the accumulator clamped to 4 steps (a stall does not turn into catch-up); a frame of 0 runs nothing. DK_PAP_STEP=0: one step of the frame time (the old way)
	static const bool bFixed = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_PAP_STEP")) != TEXT("0");
	constexpr float Step = 1.f / 30.f;
	if (!bFixed) { TickStep(Dt0); return; }
	if (Dt0 <= 0) return;
	StepAcc = FMath::Min(StepAcc + double(Dt0), 8.0 * Step);
	for (int32 n = 0; n < 4 && StepAcc >= Step; ++n) { StepAcc -= Step; TickStep(Step); }
	StepAcc = FMath::Min(StepAcc, 4.0 * Step);
}

void FQuestRun::TickStep(float Dt)
{
	Clock += Dt;
	// Four slots per instance (OpenSky papyrus-timers.md): real / game time x repeating / single. A due slot fires once per tick however
	// many intervals passed; a repeating one restarts from now. Holes closed first, so the map walks (and fires) in registration order.
	auto Fire = [this](TMap<FPapObj, double>& Slot, const TMap<FPapObj, float>* Rep, double Now, double PerUnit, const TCHAR* Ev)
	{
		TArray<FPapObj> Due; for (const TPair<FPapObj, double>& U : Slot) if (U.Value <= Now) Due.Add(U.Key);
		for (const FPapObj& O : Due) Slot.Remove(O);
		Slot.CompactStable();
		for (const FPapObj& O : Due) { if (const float* E = Rep ? Rep->Find(O) : nullptr) Slot.Add(O, Now + *E / PerUnit); VM.Event(O, Ev, {}); }
	};
	Fire(Updates, &Every, Clock, 1.0, TEXT("OnUpdate"));
	Fire(Singles, nullptr, Clock, 1.0, TEXT("OnUpdate"));
	// Game time: GLOB TimeScale game seconds per real second (Utility Script: GetCurrentGameTime = days passed); OnUpdateGameTime when due.
	const float TimeScale = Globals.FindRef(0x3Au) > 0 ? Globals.FindRef(0x3Au) : 20.f;
	if (LastGameDays >= 0 && GameDays < LastGameDays) { for (TPair<FPapObj, double>& U : GameUpdates) U.Value -= LastGameDays - GameDays; for (TPair<FPapObj, double>& U : GameSingles) U.Value -= LastGameDays - GameDays; }   // the clock went back (load, SetValue): timers keep their distance
	GameDays += FMath::Min(double(Dt) * TimeScale / 86400.0, 1.0);   // one step adds at most 24 game hours (OpenSky papyrus-timers.md)
	Fire(GameUpdates, &GameEvery, GameDays, 24.0, TEXT("OnUpdateGameTime"));
	Fire(GameSingles, nullptr, GameDays, 24.0, TEXT("OnUpdateGameTime"));
	LastGameDays = GameDays;
	PapNatives::TickEffects(*this, Dt);   // timed active effects: per-second pay, expiry gives the held share back, OnEffectFinish (DovahNatives.cpp)
	VM.Tick(Dt);
}

bool FQuestRun::Native(const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait)
{
	if (Trace.Num() < TraceMax)
	{
		FString A; for (const FPapVal& X : Args) A += (A.IsEmpty() ? TEXT("") : TEXT(", ")) + X.Text();
		Trace.Add(FString::Printf(TEXT("%.2f %s(%s) on %s"), Clock, *Name, *A, *FPapVal::Of(Self).Text()));
	}
	return PapNatives::Run(*this, Name, Self, Args, Ret, Wait);   // the native library (DovahNatives.cpp), the same one Blueprints call
}
