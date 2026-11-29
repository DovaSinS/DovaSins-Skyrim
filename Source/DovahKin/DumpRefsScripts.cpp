// DumpRefsScripts.cpp: quests vs xEdit, the natives census, script and quest runs (VM vs Blueprints). Shared bits: DumpRefsParts.h.
#include "DumpRefsParts.h"

// -Quests: GameFiles' quest / scene / topic / line readers against xEdit's view of every QUST, SCEN, DIAL, INFO (<lab>\quests.txt, export_quests.pas).
// Per record and value path (xEdit names, " #n" dropped) the values in order must match. Text from strings files: xEdit has none in the lab, so
// both sides give the string id. Flags: the number of set bits per field; names (enums) learned: one name per number, one number per name.
int32 TestQuests(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("quests.txt")))) { UE_LOG(LogDumpRefs, Error, TEXT("no quests.txt (run export_quests.pas)")); return 1; }
	enum class EK { Text, Int, Float, Id, Enum, Flags, Param, Bool, Lstr, AliasN, Bytes };
	struct FMine { EK K; int64 Raw = 0; double F = 0; uint32 Id = 0; FString Text, Key; };
	const TArray<FString> FlagPaths = {TEXT("/DNAM - General/Flags"), TEXT("/Stages/Stage/INDX - Stage Index/Flags"), TEXT("/Stages/Stage/Log Entries/Log Entry/QSDT - Stage Flags"),
		TEXT("/Objectives/Objective/FNAM - Flags"), TEXT("/Objectives/Objective/Targets/Target/QSTA - Target/Flags"), TEXT("/Aliases/Alias/FNAM - Alias Flags"),
		TEXT("/FNAM - Flags"), TEXT("/Actions/Action/FNAM - Flags"), TEXT("/Actors/Actor/DNAM - Behaviour Flags"), TEXT("/Actors/Actor/LNAM - Flags"),
		TEXT("/VMAD - Virtual Machine Adapter/Script Fragments/Flags"), TEXT("/VMAD - Virtual Machine Adapter/Script Fragments/Phase Fragments/Phase Fragment/Phase Flag"),
		TEXT("/DATA - Data/Topic Flags"), TEXT("/ENAM - Response flags/Flags"), TEXT("/Responses/Response/TRDT - Response Data/Flags")};
	auto FlagOf = [&](const FString& P) -> const FString* { for (const FString& F : FlagPaths) if (P == F || P.StartsWith(F + TEXT("/"))) return &F; return nullptr; };
	auto Skip = [](const FString& P, const FString& V)
	{
		static const TCHAR* Parts[] = {TEXT("/Record Header/"), TEXT("Unused"), TEXT("/Unknown/"), TEXT("INOA - "), TEXT("INOM - "), TEXT("Extra bind data version"), TEXT("Marker"),
			TEXT("ALED - Alias End"), TEXT("COCT - Count"), TEXT("KSIZ - Keyword Count"), TEXT("/DATA - Unknown"), TEXT("/TPIC - Topic")};
		for (const TCHAR* S : Parts) if (P.Contains(S)) return true;
		if (P.EndsWith(TEXT("/Unknown")) && P.Contains(TEXT("Fragment"))) return true;
		if (V.IsEmpty() && (P.EndsWith(TEXT("/Properties")) || P.EndsWith(TEXT("/Scripts")) || P.EndsWith(TEXT("/Fragments")) || P.EndsWith(TEXT("/Script Fragments")) || P.EndsWith(TEXT("/Phase Fragments"))
			|| P.EndsWith(TEXT("/Aliases")) || P.EndsWith(TEXT("/Property/Value")))) return true;
		return P == TEXT("/Topic");
	};
	auto IdIn = [](const FString& V) -> int64 { int32 b = V.Find(TEXT("[")); while (b >= 0 && !V.Mid(b).Contains(TEXT(":"))) b = -1; if (b < 0) return V.StartsWith(TEXT("NULL")) ? 0 : -1;
		const int32 e = V.Find(TEXT("]"), ESearchCase::CaseSensitive, ESearchDir::FromStart, b); FString In = V.Mid(b + 1, e - b - 1); int32 c; if (In.FindChar(':', c)) In = In.Mid(c + 1); return int64(FParse::HexNumber(*In)); };
	auto IsInt = [](const FString& V) { if (V.IsEmpty()) return false; for (int32 i = 0; i < V.Len(); ++i) if (!FChar::IsDigit(V[i]) && !(i == 0 && V[i] == '-')) return false; return true; };
	auto Bytes4 = [](uint32 X) { return FString::Printf(TEXT("%02X %02X %02X %02X"), X & 0xFF, (X >> 8) & 0xFF, (X >> 16) & 0xFF, X >> 24); };
	auto HexAfter = [](const FString& V, const TCHAR* Tag) -> int64 { const int32 At = V.Find(Tag); return At < 0 ? -1 : int64(FParse::HexNumber(*V.Mid(At + FCString::Strlen(Tag), 8))); };
	TMap<FString, TMap<int64, FString>> Enums; TMap<FString, TMap<FString, int64>> Back;
	int32 Ok = 0, Differ = 0, Recs = 0, NotRead = 0, VmadBad = 0; TMap<FString, int32> Uncompared, BadBy; FString Who;
	auto Bad = [&](const FString& Path, const FString& What) { ++Differ; if (++BadBy.FindOrAdd(Path) <= 3) UE_LOG(LogDumpRefs, Display, TEXT("  %s %s: %s"), *Who, *Path, *What); };
	auto Same = [&](const FMine& M, const FString& X) -> bool
	{
		switch (M.K)
		{
		case EK::Text: return X == M.Text;
		case EK::Int: return IsInt(X) && FCString::Atoi64(*X) == M.Raw;
		case EK::Float: return FMath::IsNearlyEqual(FCString::Atod(*X), M.F, FMath::Max(1e-5, FMath::Abs(M.F) * 1e-5));
		case EK::Id: return IdIn(X) == int64(M.Id);
		case EK::Bool: return X == TEXT("True") ? M.Raw != 0 : X == TEXT("False") ? M.Raw == 0 : IsInt(X) && FCString::Atoi64(*X) == M.Raw;
		case EK::Lstr: { const int64 A = HexAfter(X, TEXT("lstring ID ")), B = HexAfter(M.Text, TEXT("string ")); return A >= 0 || B >= 0 ? A == B : X == M.Text; }
		case EK::AliasN: return X == TEXT("None") ? M.Raw == -1 : FCString::Atoi64(*X) == M.Raw;
		case EK::Bytes: return X == Bytes4(uint32(M.Raw));
		case EK::Flags: return FCString::Atoi64(*X) == FMath::CountBits64(uint64(M.Raw));   // X: count of set flags (made below)
		case EK::Param:
			if (X.Contains(TEXT("[")) || X.StartsWith(TEXT("NULL"))) return IdIn(X) == int64(M.Id);
			if (X.Len() == 11 && X[2] == ' ' && X[5] == ' ' && X[8] == ' ') return X == Bytes4(uint32(M.Raw));
			if (IsInt(X)) return FCString::Atoi64(*X) == int64(int32(uint32(M.Raw)));
			if (X.Len() > 4 && FChar::IsDigit(X[0]) && FChar::IsDigit(X[1]) && FChar::IsDigit(X[2]) && X[3] == ' ') return FCString::Atoi64(*X) == int64(int32(uint32(M.Raw)));   // "004 Location": an alias
			if (!M.Text.IsEmpty()) return X == M.Text;
			[[fallthrough]];
		case EK::Enum:
		{
			TMap<int64, FString>& E = Enums.FindOrAdd(M.Key); TMap<FString, int64>& B = Back.FindOrAdd(M.Key);
			if (const FString* Was = E.Find(M.Raw)) return *Was == X;
			if (const int64* N = B.Find(X)) return *N == M.Raw;               // one name for two numbers
			E.Add(M.Raw, X); B.Add(X, M.Raw); return true;
		}
		}
		return false;
	};

	TMap<FString, TArray<FMine>> Mine;
	auto Add = [&](const FString& P, FMine M) { Mine.FindOrAdd(P).Add(MoveTemp(M)); };
	auto Txt = [](const FString& S) { FMine M; M.K = EK::Text; M.Text = S; return M; };
	auto Lst = [](const FString& S) { FMine M; M.K = EK::Lstr; M.Text = S; return M; };
	auto Int = [](int64 V) { FMine M; M.K = EK::Int; M.Raw = V; return M; };
	auto Aln = [](int64 V) { FMine M; M.K = EK::AliasN; M.Raw = V; return M; };
	auto Byt = [](uint32 V) { FMine M; M.K = EK::Bytes; M.Raw = V; return M; };
	auto Boo = [](int64 V) { FMine M; M.K = EK::Bool; M.Raw = V; return M; };
	auto Enu = [](const FString& Key, int64 V) { FMine M; M.K = EK::Enum; M.Key = Key; M.Raw = V; return M; };
	auto Fla = [](int64 V) { FMine M; M.K = EK::Flags; M.Raw = V; return M; };
	auto IdM = [](uint32 V) { FMine M; M.K = EK::Id; M.Id = V; return M; };
	auto Flo = [](double V) { FMine M; M.K = EK::Float; M.F = V; return M; };
	auto Par = [](const FString& Key, uint32 Raw, uint32 Gid, const FString& S) { FMine M; M.K = EK::Param; M.Key = Key; M.Raw = Raw; M.Id = Gid; M.Text = S; return M; };
	auto Conds = [&](const FString& Pre, const TArray<FCondition>& Cs)
	{
		for (const FCondition& C : Cs)
		{
			const FString F = FString::Printf(TEXT("func %d"), C.Func), Ct = Pre + TEXT("CTDA - CTDA/");
			Add(Ct + TEXT("Type"), Enu(TEXT("CTDA Type"), C.Op));
			Add(Ct + TEXT("Comparison Value"), (C.Op & 4) ? IdM(C.ValueId) : Flo(C.Value));
			Add(Ct + TEXT("Function"), Enu(TEXT("Function"), C.Func));
			Add(Ct + TEXT("Parameter"), Par(F + TEXT(" p1"), C.RawP1, C.P1, C.S1));
			Add(Ct + TEXT("Parameter"), Par(F + TEXT(" p2"), C.RawP2, C.P2, C.S2));
			Add(Ct + TEXT("Run On"), Enu(TEXT("Run On"), C.RunOn));
			Add(Ct + TEXT("Reference"), Par(TEXT("Reference"), C.Ref, C.Ref, FString()));
			Add(Ct + TEXT("Parameter"), Int(C.P3));
			if (!C.S1.IsEmpty()) Add(Pre + TEXT("CIS1 - Parameter"), Txt(C.S1));
			if (!C.S2.IsEmpty()) Add(Pre + TEXT("CIS2 - Parameter"), Txt(C.S2));
		}
	};
	auto Obj = [&](const FString& Pre, int16 Format, uint32 Form, int32 Alias)
	{
		const FString O = Pre + (Format == 1 ? TEXT("/Object Union/Object v1/") : TEXT("/Object Union/Object v2/"));
		Add(O + TEXT("FormID"), IdM(Form)); Add(O + TEXT("Alias"), Aln(Alias));
	};
	auto Scripts = [&](const FString& Pre, int16 Format, const TArray<FScriptRef>& Ss)
	{
		auto Up = [](const FString& A, const FString& B) { return A.ToUpper().Compare(B.ToUpper(), ESearchCase::CaseSensitive) < 0; };   // xEdit sorts by the upper-case name ('_' after letters)
		TArray<FScriptRef> Sorted = Ss; Sorted.StableSort([&](const FScriptRef& A, const FScriptRef& B) { return Up(A.Name, B.Name); });
		for (FScriptRef& S : Sorted) S.Props.StableSort([&](const FScriptProp& A, const FScriptProp& B) { return Up(A.Name, B.Name); });
		for (const FScriptRef& S : Sorted)
		{
			Add(Pre + TEXT("/Script/ScriptName"), Txt(S.Name)); Add(Pre + TEXT("/Script/Flags"), Enu(TEXT("Script Flags"), S.Status));
			const FString Pp = Pre + TEXT("/Script/Properties/Property/");
			for (const FScriptProp& P : S.Props)
			{
				Add(Pp + TEXT("propertyName"), Txt(P.Name)); Add(Pp + TEXT("Type"), Enu(TEXT("Property Type"), P.Type)); Add(Pp + TEXT("Flags"), Enu(TEXT("Property Flags"), P.Status));
				const uint8 T = P.Type > 10 ? P.Type - 10 : P.Type;
				static const TCHAR* Arr[] = {TEXT(""), TEXT("Object"), TEXT("String"), TEXT("Int32"), TEXT("Float"), TEXT("Bool")};
				const FString V = Pp + TEXT("Value") + (P.Type > 10 ? FString::Printf(TEXT("/Array of %s"), T <= 5 ? Arr[T] : TEXT("?")) : FString());
				for (const FScriptProp::FValue& X : P.Values)
				{
					const FString E = P.Type > 10 ? V + TEXT("/Element") : V;
					switch (T)
					{
					case 1: Obj(V, Format, X.Form, X.Alias); break;
					case 2: Add(E, Txt(X.S)); break;
					case 3: Add(E, Int(X.I)); break;
					case 4: Add(E, Flo(X.F)); break;
					case 5: Add(E, Boo(X.I)); break;
					}
				}
			}
		}
	};
	auto Vmad = [&](const FRecordScripts& S, const FString& Sig)
	{
		if (!S.bRead && !S.Version) return;
		if (!S.bAll) ++VmadBad;
		const FString V = TEXT("/VMAD - Virtual Machine Adapter");
		Add(V + TEXT("/Version"), Int(S.Version)); Add(V + TEXT("/Object Format"), Int(S.ObjFormat));
		Scripts(V + TEXT("/Scripts"), S.ObjFormat, S.Scripts);
		const FString F = V + TEXT("/Script Fragments");
		if (!S.bFragments) return;
		if (Sig == TEXT("QUST"))
		{
			if (S.bFragments) { Add(F + TEXT("/FragmentCount"), Int(S.Fragments.Num())); Add(F + TEXT("/FileName"), Txt(S.FragmentFile)); }
			TArray<FFragment> Fs = S.Fragments; Fs.StableSort([](const FFragment& A, const FFragment& B) { return A.Stage != B.Stage ? A.Stage < B.Stage : A.Log < B.Log; });
			for (const FFragment& X : Fs)
			{
				Add(F + TEXT("/Fragments/Fragment/Quest Stage"), Int(X.Stage)); Add(F + TEXT("/Fragments/Fragment/Quest Stage Index"), Int(X.Log));
				Add(F + TEXT("/Fragments/Fragment/ScriptName"), Txt(X.Script)); Add(F + TEXT("/Fragments/Fragment/FragmentName"), Txt(X.Function));
			}
			TArray<FRecordScripts::FAliasScripts> As = S.Aliases; As.StableSort([](const FRecordScripts::FAliasScripts& A, const FRecordScripts::FAliasScripts& B) { return A.Alias < B.Alias; });
			for (const FRecordScripts::FAliasScripts& A : As)
			{
				const FString Al = V + TEXT("/Aliases/Alias");
				Obj(Al, S.ObjFormat, A.Quest, A.Alias); Add(Al + TEXT("/Version"), Int(A.Version)); Add(Al + TEXT("/Object Format"), Int(A.ObjFormat));
				Scripts(Al + TEXT("/Alias Scripts"), A.ObjFormat, A.Scripts);
			}
			return;
		}
		Add(F + TEXT("/Flags"), Fla(S.FragFlags)); Add(F + TEXT("/FileName"), Txt(S.FragmentFile));
		for (const FFragment& X : S.Fragments)
			if (X.Phase < 0) { Add(F + TEXT("/Fragments/Fragment/ScriptName"), Txt(X.Script)); Add(F + TEXT("/Fragments/Fragment/FragmentName"), Txt(X.Function)); }
			else
			{
				const FString Ph = F + TEXT("/Phase Fragments/Phase Fragment/");
				Add(Ph + TEXT("Phase Flag"), Fla(X.Log)); Add(Ph + TEXT("Phase Index"), Int(X.Phase)); Add(Ph + TEXT("ScriptName"), Txt(X.Script)); Add(Ph + TEXT("FragmentName"), Txt(X.Function));
			}
	};

	// xEdit blocks: head line, then "  /path=value" lines
	TMap<uint32, const FRecordInfo*> Dummy;
	int32 i = 0;
	while (i < Rows.Num())
	{
		const FString Head = Rows[i++];
		TArray<TPair<FString, FString>> X;
		while (i < Rows.Num() && Rows[i].StartsWith(TEXT("  /"))) { FString P, V; Rows[i++].Mid(2).Split(TEXT("="), &P, &V); X.Add({P, V}); }
		if (Head.Len() < 13) continue;
		const FString Sig = Head.Left(4); const uint32 Id = uint32(FParse::HexNumber(*Head.Mid(5, 8)));
		Who = Sig + TEXT(" ") + Head.Mid(5); ++Recs;
		const FRecordInfo* R = G.Records.Find(Id);
		if (!R || R->Sig != Sig) { ++NotRead; Bad(TEXT("-"), TEXT("not read")); continue; }
		Mine.Reset();
		if (Sig == TEXT("QUST"))
		{
			FQuest Q; GameFiles::Quest(G, *R, Q);
			Add(TEXT("/EDID - Editor ID"), Txt(Q.Edid)); Vmad(Q.Scripts, Sig);
			if (!Q.Name.IsEmpty()) Add(TEXT("/FULL - Name"), Lst(Q.Name));
			Add(TEXT("/DNAM - General/Flags"), Fla(Q.Flags | (Q.Flags2 << 8))); Add(TEXT("/DNAM - General/Priority"), Int(Q.Priority)); Add(TEXT("/DNAM - General/Form Version"), Int(Q.Unknown));
			Add(TEXT("/DNAM - General/Unknown"), Byt(uint32(Q.Unknown2))); Add(TEXT("/DNAM - General/Type"), Enu(TEXT("Quest Type"), Q.Type));
			if (!Q.Event.IsEmpty()) { uint32 E = 0; for (int32 k = 0; k < 4; ++k) E |= uint32(Q.Event[k] & 0xFF) << (8 * k); Add(TEXT("/ENAM - Event"), Enu(TEXT("Event"), E)); }
			for (uint32 T : Q.TextGlobals) Add(TEXT("/Text Display Globals/QTGL - Global"), IdM(T));
			if (!Q.Filter.IsEmpty()) Add(TEXT("/FLTR - Object Window Filter"), Txt(Q.Filter));
			Conds(TEXT("/Quest Dialogue Conditions/Conditions/Condition/"), Q.DialogueConds); Conds(TEXT("/Conditions/Condition/"), Q.EventConds);
			for (const FQuest::FStage& S : Q.Stages)
			{
				Add(TEXT("/Stages/Stage/INDX - Stage Index/Stage Index"), Int(S.Index)); Add(TEXT("/Stages/Stage/INDX - Stage Index/Flags"), Fla(S.Flags)); Add(TEXT("/Stages/Stage/INDX - Stage Index/Unknown"), Int(uint8(S.Unknown)));
				for (const FQuest::FLog& L : S.Logs)
				{
					const FString Le = TEXT("/Stages/Stage/Log Entries/Log Entry/");
					Add(Le + TEXT("QSDT - Stage Flags"), Fla(L.Flags)); Conds(Le + TEXT("Conditions/Condition/"), L.Conds);
					if (!L.Text.IsEmpty()) Add(Le + TEXT("CNAM - Log Entry"), Lst(L.Text));
					if (L.Next) Add(Le + TEXT("NAM0 - Next Quest"), IdM(L.Next));
				}
			}
			for (const FQuest::FObjective& O : Q.Objectives)
			{
				const FString Ob = TEXT("/Objectives/Objective/");
				Add(Ob + TEXT("QOBJ - Objective Index"), Int(O.Index)); Add(Ob + TEXT("FNAM - Flags"), Fla(O.Flags)); Add(Ob + TEXT("NNAM - Display Text"), Lst(O.Text));
				for (const FQuest::FTarget& T : O.Targets) { Add(Ob + TEXT("Targets/Target/QSTA - Target/Alias"), Aln(T.Alias)); Add(Ob + TEXT("Targets/Target/QSTA - Target/Flags"), Fla(T.Flags)); Conds(Ob + TEXT("Targets/Target/Conditions/Condition/"), T.Conds); }
			}
			Add(TEXT("/ANAM - Next Alias ID"), Int(Q.NextAlias));
			for (const FQuest::FAlias& A : Q.Aliases)
			{
				const FString Al = TEXT("/Aliases/Alias/");
				Add(Al + (A.bLocation ? TEXT("ALLS - Location Alias ID") : TEXT("ALST - Reference Alias ID")), Int(A.Id)); Add(Al + TEXT("ALID - Alias Name"), Txt(A.Name));
				Add(Al + TEXT("FNAM - Alias Flags"), Fla(A.Flags)); if (A.Forced >= 0) Add(Al + TEXT("ALFI - Force Into Alias When Filled"), Aln(A.Forced));
				auto F = [&](const TCHAR* S) { return A.Fill.Find(S); };
				if (const uint32* V = F(TEXT("ALFR"))) Add(Al + TEXT("ALFR - Forced Reference"), IdM(*V));
				if (const uint32* V = F(TEXT("ALUA"))) Add(Al + TEXT("ALUA - Unique Actor"), IdM(*V));
				if (const uint32* V = F(TEXT("ALFL"))) Add(Al + TEXT("ALFL - Specific Location"), IdM(*V));
				if (const uint32* V = F(TEXT("ALCO"))) Add(Al + TEXT("Create Reference to Object/ALCO - Object"), IdM(*V));
				if (const uint32* V = F(TEXT("ALCA"))) { Add(Al + TEXT("Create Reference to Object/ALCA - Alias/Alias"), Aln(int16(*V & 0xFFFF))); Add(Al + TEXT("Create Reference to Object/ALCA - Alias/Create"), Enu(TEXT("ALCA"), *V >> 16)); }
				if (const uint32* V = F(TEXT("ALCL"))) Add(Al + TEXT("Create Reference to Object/ALCL - Level"), Enu(TEXT("ALCL"), *V));
				if (const uint32* V = F(TEXT("ALEQ"))) Add(Al + TEXT("External Alias Reference/ALEQ - Quest"), IdM(*V));
				if (const uint32* V = F(TEXT("ALEA"))) Add(Al + TEXT("External Alias Reference/ALEA - Alias"), Aln(int32(*V)));
				if (const uint32* V = F(TEXT("ALFE"))) Add(Al + TEXT("Find Matching Reference From Event/ALFE - From Event"), Enu(TEXT("ALFE"), *V));
				if (const uint32* V = F(TEXT("ALFD"))) Add(Al + TEXT("Find Matching Reference From Event/ALFD - Event Data"), Enu(TEXT("ALFD"), *V));
				if (const uint32* V = F(TEXT("ALFA"))) Add(Al + TEXT("Location Alias Reference/ALFA - Alias"), Aln(int32(*V)));
				if (const uint32* V = F(TEXT("ALRT"))) Add(Al + TEXT("Location Alias Reference/ALRT - Ref Type"), IdM(*V));
				if (const uint32* V = F(TEXT("KNAM"))) Add(Al + TEXT("Location Alias Reference/KNAM - Keyword"), IdM(*V));
				if (const uint32* V = F(TEXT("ALNA"))) Add(Al + TEXT("Find Matching Reference Near Alias/ALNA - Alias"), Aln(int32(*V)));
				if (const uint32* V = F(TEXT("ALNT"))) Add(Al + TEXT("Find Matching Reference Near Alias/ALNT - Type"), Enu(TEXT("ALNT"), *V));
				Conds(Al + TEXT("Conditions/Condition/"), A.Conds);
				TArray<uint32> Kw = A.Keywords; Kw.Sort(); TArray<TPair<uint32, uint32>> Its = A.Items; Its.StableSort([](const TPair<uint32, uint32>& X, const TPair<uint32, uint32>& Y) { return X.Key < Y.Key; });
				for (uint32 K : Kw) Add(Al + TEXT("KWDA - Keywords/Keyword"), IdM(K));
				for (const TPair<uint32, uint32>& It : Its) { Add(Al + TEXT("Items/Item/CNTO - Item/Item"), IdM(It.Key)); Add(Al + TEXT("Items/Item/CNTO - Item/Count"), Int(It.Value)); }
				if (A.Spectator) Add(Al + TEXT("SPOR - Spectator override package list"), IdM(A.Spectator));
				if (A.Observe) Add(Al + TEXT("OCOR - Observe dead body override package list"), IdM(A.Observe));
				if (A.Guard) Add(Al + TEXT("GWOR - Guard warn override package list"), IdM(A.Guard));
				if (A.Combat) Add(Al + TEXT("ECOR - Combat override package list"), IdM(A.Combat));
				if (A.DisplayName) Add(Al + TEXT("ALDN - Display Name"), IdM(A.DisplayName));
				for (uint32 S : A.Spells) Add(Al + TEXT("Alias Spells/ALSP - Spell"), IdM(S));
				for (uint32 S : A.Factions) Add(Al + TEXT("Alias Factions/ALFC - Faction"), IdM(S));
				for (uint32 S : A.Packages) Add(Al + TEXT("Alias Package Data/ALPC - Package"), IdM(S));
				if (!A.bLocation) Add(Al + TEXT("VTCK - Voice Types"), IdM(A.VoiceTypes));
			}
		}
		else if (Sig == TEXT("SCEN"))
		{
			FGameScene S; GameFiles::Scene(G, *R, S);
			Add(TEXT("/EDID - Editor ID"), Txt(S.Edid)); Vmad(S.Scripts, Sig); Add(TEXT("/FNAM - Flags"), Fla(S.Flags));
			for (const FGameScene::FPhase& P : S.Phases)
			{
				Add(TEXT("/Phases/Phase/NAM0 - Name"), Txt(P.Name)); Conds(TEXT("/Phases/Phase/Start Conditions/Conditions/Condition/"), P.Start);
				Conds(TEXT("/Phases/Phase/Completion Conditions/Conditions/Condition/"), P.Done); Add(TEXT("/Phases/Phase/WNAM - Editor Width"), Int(P.Width));
			}
			for (const FGameScene::FActor& A : S.Actors) { Add(TEXT("/Actors/Actor/ALID - Actor ID"), Int(A.Alias)); if (A.Has & 1) Add(TEXT("/Actors/Actor/LNAM - Flags"), Fla(A.Flags)); if (A.Has & 2) Add(TEXT("/Actors/Actor/DNAM - Behaviour Flags"), Fla(A.Behavior)); }
			for (const FGameScene::FAction& A : S.Actions)
			{
				const FString Ac = TEXT("/Actions/Action/");
				Add(Ac + TEXT("ANAM - Type"), Enu(TEXT("Action Type"), A.Type)); Add(Ac + TEXT("NAM0 - Name"), Txt(A.Name)); Add(Ac + TEXT("ALID - Actor ID"), Int(A.Alias)); Add(Ac + TEXT("INAM - Index"), Int(A.Index));
				if (A.Has & 128) Add(Ac + TEXT("FNAM - Flags"), Fla(A.Flags));
				Add(Ac + TEXT("SNAM - Start Phase"), Int(A.Start)); Add(Ac + TEXT("ENAM - End Phase"), Int(A.End));
				if (A.Has & 1) Add(Ac + TEXT("Dialogue/DATA - Topic"), IdM(A.Topic));
				if (A.Has & 2) Add(Ac + TEXT("Dialogue/HTID - Headtrack Actor ID"), Int(A.HeadTrack));
				if (A.Has & 4) Add(Ac + TEXT("Dialogue/DMAX - Looping - Max"), Flo(A.Max));
				if (A.Has & 8) Add(Ac + TEXT("Dialogue/DMIN - Looping - Min"), Flo(A.Min));
				if (A.Has & 16) Add(Ac + TEXT("Dialogue/DEMO - Emotion Type"), Enu(TEXT("Emotion"), A.Emotion));
				if (A.Has & 32) Add(Ac + TEXT("Dialogue/DEVA - Emotion Value"), Int(A.EmotionValue));
				for (uint32 P : A.Packages) Add(Ac + TEXT("Package/Packages/PNAM - Package"), IdM(P));
				if (A.Has & 64) Add(Ac + TEXT("Timer/SNAM - Duration (Seconds)"), Flo(A.Timer));
			}
			Add(TEXT("/PNAM - Quest"), IdM(S.Quest)); Add(TEXT("/INAM - Last Action Index"), Int(S.MaxAction));
			if (S.bBehavior) { const TCHAR* Vn[4] = {TEXT("Death"), TEXT("Combat"), TEXT("Dialogue"), TEXT("Observe Combat")};   // ponytail: order unchecked (all four share one name list)
				for (int32 k = 0; k < 4; ++k) Add(FString(TEXT("/VNAM - Actor Behavior Settings/")) + Vn[k], Enu(TEXT("Behavior"), S.Behavior[k])); }
			Conds(TEXT("/Conditions/Condition/"), S.Conds);
		}
		else if (Sig == TEXT("DIAL"))
		{
			FTopic T; GameFiles::Topic(G, *R, T);
			if (!T.Edid.IsEmpty()) Add(TEXT("/EDID - Editor ID"), Txt(T.Edid));
			if (!T.Name.IsEmpty()) Add(TEXT("/FULL - Name"), Lst(T.Name));
			Add(TEXT("/PNAM - Priority"), Flo(T.Priority)); if (T.Branch) Add(TEXT("/BNAM - Branch"), IdM(T.Branch)); Add(TEXT("/QNAM - Quest"), IdM(T.Quest));
			Add(TEXT("/DATA - Data/Topic Flags"), Fla(T.Unknown)); Add(TEXT("/DATA - Data/Category"), Enu(TEXT("Category"), T.Tab)); Add(TEXT("/DATA - Data/Subtype"), Enu(TEXT("Subtype"), T.Subtype));
			uint32 Sn = 0; for (int32 k = 0; k < T.Sub.Len() && k < 4; ++k) Sn |= uint32(T.Sub[k] & 0xFF) << (8 * k);
			Add(TEXT("/SNAM - Subtype Name"), Enu(TEXT("Subtype Name"), Sn)); Add(TEXT("/TIFC - Info Count"), Int(T.Count));
		}
		else if (Sig == TEXT("INFO"))
		{
			FInfo I; GameFiles::Info(G, *R, I);
			if (const int32 At = Head.Find(TEXT("topic=")); At >= 0 && uint32(FParse::HexNumber(*Head.Mid(At + 6, 8))) != I.Topic) Bad(TEXT("/Topic"), FString::Printf(TEXT("mine %08X"), I.Topic)); else ++Ok;
			if (!I.Edid.IsEmpty()) Add(TEXT("/EDID - Editor ID"), Txt(I.Edid));
			Vmad(I.Scripts, Sig);
			if (I.bEnam) { Add(TEXT("/ENAM - Response flags/Flags"), Fla(I.Flags)); Add(TEXT("/ENAM - Response flags/Reset Hours"), Enu(TEXT("Reset"), I.Reset)); }
			if (I.Previous) Add(TEXT("/PNAM - Previous INFO"), IdM(I.Previous));
			if (I.bFavor) Add(TEXT("/CNAM - Favor Level"), Enu(TEXT("Favor"), I.Favor));
			for (uint32 F : I.Follow) Add(TEXT("/Link To/TCLT - Response"), IdM(F));
			if (I.Shared) Add(TEXT("/DNAM - Response Data"), IdM(I.Shared));
			for (const FInfo::FResponse& Re : I.Responses)
			{
				const FString Rp = TEXT("/Responses/Response/");
				Add(Rp + TEXT("TRDT - Response Data/Emotion Type"), Enu(TEXT("Emotion"), Re.Emotion)); Add(Rp + TEXT("TRDT - Response Data/Emotion Value"), Int(Re.EmotionValue));
				Add(Rp + TEXT("TRDT - Response Data/Response number"), Int(Re.Id)); Add(Rp + TEXT("TRDT - Response Data/Sound"), IdM(Re.Sound)); Add(Rp + TEXT("TRDT - Response Data/Flags"), Fla(Re.UseAnim));
				Add(Rp + TEXT("NAM1 - Response Text"), Lst(Re.Text)); Add(Rp + TEXT("NAM2 - Script Notes"), Txt(Re.Notes)); Add(Rp + TEXT("NAM3 - Edits"), Txt(Re.Edits));
				if (Re.Speaker) Add(Rp + TEXT("SNAM - Idle Animations: Speaker"), IdM(Re.Speaker));
				if (Re.Listener) Add(Rp + TEXT("LNAM - Idle Animations: Listener"), IdM(Re.Listener));
			}
			Conds(TEXT("/Conditions/Condition/"), I.Conds);
			if (!I.Prompt.IsEmpty()) Add(TEXT("/RNAM - Prompt"), Lst(I.Prompt));
			if (I.Speaker) Add(TEXT("/ANAM - Speaker"), IdM(I.Speaker));
			if (I.WalkAway) Add(TEXT("/TWAT - Walk Away Topic"), IdM(I.WalkAway));
			if (I.Output) Add(TEXT("/ONAM - Audio Output Override"), IdM(I.Output));
		}
		// xEdit's values per path, in order (flag fields: one count of set flags per run of lines)
		TMap<FString, TArray<FString>> Theirs; const FString* Run = nullptr; int32 RunAt = -1; TSet<FString> RunNames; bool bRunZero = false;
		for (int32 k = 0; k < X.Num(); ++k)
		{
			FString P = X[k].Key; const FString& V = X[k].Value;
			for (int32 h; (h = P.Find(TEXT(" #"))) >= 0;) { int32 e = h + 2; while (e < P.Len() && FChar::IsDigit(P[e])) ++e; P = P.Left(h) + P.Mid(e); }
			if (const FString* F = FlagOf(P))
			{
				TArray<FString>& L = Theirs.FindOrAdd(*F);
				const bool bZero = P == *F;
				if (Run != F || RunAt != k - 1 || bZero || bRunZero || RunNames.Contains(P)) { L.Add(TEXT("0")); Run = F; RunNames.Reset(); }
				RunAt = k; bRunZero = bZero; RunNames.Add(P);
				if (V == TEXT("1")) L.Last() = FString::FromInt(FCString::Atoi(*L.Last()) + 1);
				continue;
			}
			Run = nullptr;
			if (Skip(P, V)) continue;
			Theirs.FindOrAdd(P).Add(V);
		}
		for (const TPair<FString, TArray<FString>>& T : Theirs)
		{
			const TArray<FMine>* M = Mine.Find(T.Key);
			if (!M)
			{
				bool bEmpty = true; for (const FString& V : T.Value) bEmpty &= V.IsEmpty() || V.StartsWith(TEXT("NULL - Null Reference"));
				if (bEmpty) { Ok += T.Value.Num(); continue; }                      // a FormID / text field holding none: mine leaves it out
				Uncompared.FindOrAdd(Sig + TEXT(" ") + T.Key) += T.Value.Num(); continue;
			}
			if (M->Num() != T.Value.Num()) { Bad(T.Key, FString::Printf(TEXT("%d values, mine %d"), T.Value.Num(), M->Num())); continue; }
			for (int32 k = 0; k < M->Num(); ++k) if (Same((*M)[k], T.Value[k])) ++Ok; else Bad(T.Key, FString::Printf(TEXT("xEdit '%s', mine %lld / %08X / '%s'"), *T.Value[k], (*M)[k].Raw, (*M)[k].Id, *(*M)[k].Text));
		}
		for (const TPair<FString, TArray<FMine>>& M : Mine) if (!Theirs.Contains(M.Key)) Bad(M.Key, FString::Printf(TEXT("xEdit has none, mine %d"), M.Value.Num()));
	}
	{ TArray<FString> Fns; TArray<int64> Keys; Enums.FindOrAdd(TEXT("Function")).GetKeys(Keys); Keys.Sort();   // condition function numbers -> xEdit names (the runner's list)
	  for (int64 K : Keys) Fns.Add(FString::Printf(TEXT("%lld=%s"), K, *Enums[TEXT("Function")][K]));
	  FFileHelper::SaveStringToFile(FString::Join(Fns, LINE_TERMINATOR), *FPaths::Combine(Lab, TEXT("v5"), TEXT("condition_functions.txt"))); }
	for (const TPair<FString, int32>& U : Uncompared) UE_LOG(LogDumpRefs, Display, TEXT("  not compared: %s (%d)"), *U.Key, U.Value);
	for (const TPair<FString, int32>& B : BadBy) UE_LOG(LogDumpRefs, Display, TEXT("  differ: %s (%d)"), *B.Key, B.Value);
	UE_LOG(LogDumpRefs, Display, TEXT("quests: %d records (%d not read), %d values match xEdit, %d differ; VMAD not read to its end: %d; names learned: %d lists"), Recs, NotRead, Ok, Differ, VmadBad, Enums.Num());
	return Differ ? 1 : 0;
}

static int32 ReadScripts(const FGameData& G, const FString& Data, TMap<FString, FPex>& Scripts)   // every .pex in the plugins' archives (load order: a later one wins), by lower-case name; returns how many did not read
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, G.Plugins, Arcs, Where);
	int32 Bad = 0;
	for (const TPair<FString, int32>& W : Where)
		if (W.Key.EndsWith(TEXT(".pex"))) { TArray<uint8> B; FPex P; FString E; if (Arcs[W.Value].Read(W.Key, B) && P.Load(B, E)) Scripts.Add(FPaths::GetBaseFilename(W.Key).ToLower(), MoveTemp(P)); else ++Bad; }
	return Bad;
}

// -Lab=<lab> -Scripts=<Data> -Natives [-Write]: the to-do order of the script engine -> <Lab>\v5\natives.txt.
//  - every native function the scripts declare (Skyrim SE: 686, all in the game's base scripts) with its call sites and the
//    scripts that call it (the callee found from the call's static type, along the parent chain), and its library status
//    (PapNatives::Status: built / world / stub);
//  - every event the base scripts declare (an empty On* function) with how many scripts handle it;
//  - states: GotoState call sites, scripts with states, the scripts that use them most;
//  - every condition function (CTDA) in the records, by record type, and whether the runner answers it (FQuestRun::Ask).
// -Write also makes Source\DovahKin\DovahNatives.h: one BlueprintCallable per native, all calling the library.
int32 TestNatives(const FGameData& G, const FString& Lab, const FString& Data, bool bWrite)
{
	TMap<FString, FPex> Scripts; const int32 Bad = ReadScripts(G, Data, Scripts);
	auto Obj = [&](const FString& N) -> const FPex::FObject* { const FPex* P = Scripts.Find(N.ToLower()); return P && P->Objects.Num() ? &P->Objects[0] : nullptr; };
	auto Is = [](const FString& A, const FString& B) { return A.Equals(B, ESearchCase::IgnoreCase); };
	struct FNat { const FPex::FObject* O; const FPex::FFunction* F; int32 Sites = 0; TSet<FString> By; };
	TMap<FString, FNat> Nats;                                        // "script.function" lower case
	TSet<FString> Base;                                              // scripts that declare natives
	for (const TPair<FString, FPex>& S : Scripts) for (const FPex::FObject& O : S.Value.Objects) for (const FPex::FFunction& F : O.Functions)
		if (F.Native()) { Nats.Add((O.Name + TEXT(".") + F.Name).ToLower(), FNat{&O, &F}); Base.Add(S.Key); }
	// The function a call reaches: on the type's chain, the empty state's first.
	auto Callee = [&](const FString& Type, const FString& Fn, const FPex::FObject** Where) -> const FPex::FFunction*
	{
		int32 d = 0;
		for (const FPex::FObject* O = Obj(Type); O && d++ < 64; O = O->Parent.IsEmpty() ? nullptr : Obj(O->Parent))
		{
			const FPex::FFunction* Any = nullptr;
			for (const FPex::FFunction& F : O->Functions) if (Is(F.Name, Fn)) { if (F.State.IsEmpty()) { *Where = O; return &F; } Any = Any ? Any : &F; }
			if (Any) { *Where = O; return Any; }
		}
		return nullptr;
	};
	auto TypeOf = [&](const FPex::FObject& O, const FPex::FFunction& F, const FPex::FValue& V) -> FString
	{
		if (V.Type != 1) return FString();
		if (Is(V.S, TEXT("self"))) return O.Name;
		for (const auto& P : F.Params) if (Is(P.Key, V.S)) return P.Value;
		for (const auto& L : F.Locals) if (Is(L.Key, V.S)) return L.Value;
		int32 d = 0;
		for (const FPex::FObject* X = &O; X && d++ < 64; X = X->Parent.IsEmpty() ? nullptr : Obj(X->Parent)) for (const FPex::FVariable& M : X->Vars) if (Is(M.Name, V.S)) return M.Type;
		return FString();
	};
	int32 Calls = 0, ToNative = 0, Unresolved = 0, GotoSites = 0; TMap<FString, int32> UnresolvedBy;
	TMap<FString, TPair<int32, TSet<FString>>> Events;               // event (lower) -> (definitions, scripts)
	TMap<FString, FString> EventName;                                // lower -> as declared
	for (const FString& B : Base) if (const FPex::FObject* O = Obj(B)) for (const FPex::FFunction& F : O->Functions)
		if (!F.Native() && F.Name.StartsWith(TEXT("on"), ESearchCase::IgnoreCase) && F.Code.IsEmpty()) { Events.FindOrAdd(F.Name.ToLower()); EventName.Add(F.Name.ToLower(), F.Name); }
	struct FStateUse { FString Script; int32 States = 0, Funcs = 0; FString Auto; };
	TArray<FStateUse> StateUse;
	for (const TPair<FString, FPex>& S : Scripts) for (const FPex::FObject& O : S.Value.Objects)
	{
		FStateUse U{O.Name, 0, 0, O.AutoState};
		for (const TPair<FString, int32>& St : O.States) if (!St.Key.IsEmpty()) { ++U.States; U.Funcs += St.Value; }
		if (U.States) StateUse.Add(U);
		for (const FPex::FFunction& F : O.Functions)
		{
			if (!Base.Contains(S.Key)) if (TPair<int32, TSet<FString>>* E = Events.Find(F.Name.ToLower())) { ++E->Key; E->Value.Add(S.Key); }
			for (const FPex::FOp& Op : F.Code)
			{
				if (Op.Op < 0x17 || Op.Op > 0x19 || Op.Args.Num() < 2) continue;
				++Calls;
				const FString Fn = Op.Op == 0x19 ? Op.Args[1].S : Op.Args[0].S;
				if (Op.Op == 0x17 && Is(Fn, TEXT("gotostate"))) ++GotoSites;
				const FString On = Op.Op == 0x19 ? Op.Args[0].S : Op.Op == 0x18 ? O.Parent : TypeOf(O, F, Op.Args[1]);
				const FPex::FObject* W = nullptr; const FPex::FFunction* C = Callee(On, Fn, &W);
				if (!C) { ++Unresolved; ++UnresolvedBy.FindOrAdd((On + TEXT(".") + Fn).ToLower()); continue; }
				if (!C->Native()) continue;
				if (FNat* N = Nats.Find((W->Name + TEXT(".") + C->Name).ToLower())) { ++N->Sites; N->By.Add(S.Key); ++ToNative; }
			}
		}
	}
	// Condition functions in the records (CTDA: the function number is the uint16 at byte 8, UESP).
	TMap<FString, FString> CondName;
	{ TArray<FString> L; FFileHelper::LoadFileToStringArray(L, *FPaths::Combine(Lab, TEXT("v5"), TEXT("condition_functions.txt"))); for (const FString& X : L) { FString K, Vv; if (X.Split(TEXT("="), &K, &Vv)) CondName.Add(K, Vv); } }
	static const TCHAR* Kinds[] = {TEXT("QUST"), TEXT("PACK"), TEXT("SCEN"), TEXT("INFO")};
	TMap<int32, TArray<int32>> Conds;                                // function -> counts: QUST PACK SCEN INFO other
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
	{
		int32 k = 4; for (int32 i = 0; i < 4; ++i) if (R.Value.Sig == Kinds[i]) k = i;
		GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			if (S != TEXT("CTDA") || L < 10) return;
			uint16 Fn; FMemory::Memcpy(&Fn, P + 8, 2);
			TArray<int32>& C = Conds.FindOrAdd(Fn); if (C.IsEmpty()) C.Init(0, 5); ++C[k];
		});
	}
	// natives.txt
	TArray<FString> Out;
	int32 Built = 0, World = 0;
	for (const TPair<FString, FNat>& N : Nats) { const FString St = PapNatives::Status(N.Key); Built += St == TEXT("built"); World += St == TEXT("world"); }
	Out.Add(FString::Printf(TEXT("# natives.txt (DumpRefs -Natives): %d scripts (%d unread), %d natives in %d scripts; library: %d built, %d world, %d stub"), Scripts.Num(), Bad, Nats.Num(), Base.Num(), Built, World, Nats.Num() - Built - World));
	Out.Add(FString::Printf(TEXT("# calls: %d call sites, %d reach a native, %d not found (callee not in any script: %d names)"), Calls, ToNative, Unresolved, UnresolvedBy.Num()));
	Out.Add(TEXT("# built = done in the library; world = library entry whose back end is DovahWorld (QuestNative); stub = not built"));
	Out.Add(TEXT("## natives, most call sites first: sites scripts status Script.Function(params) -> return"));
	TArray<FString> Keys; Nats.GetKeys(Keys);
	Keys.Sort([&](const FString& A, const FString& B) { const FNat& X = Nats[A]; const FNat& Y = Nats[B]; return X.Sites != Y.Sites ? X.Sites > Y.Sites : A < B; });
	for (const FString& K : Keys)
	{
		const FNat& N = Nats[K];
		const FString Ps = FString::JoinBy(N.F->Params, TEXT(", "), [](const TPair<FString, FString>& P) { return P.Value + TEXT(" ") + P.Key; });
		Out.Add(FString::Printf(TEXT("%6d %5d %-5s %s.%s(%s) -> %s%s"), N.Sites, N.By.Num(), PapNatives::Status(K), *N.O->Name, *N.F->Name, *Ps, *N.F->Return, N.F->Global() ? TEXT(" global") : TEXT("")));
	}
	Out.Add(TEXT("## library entries that are not a declared native (the script's own code runs instead; kept from the old lists)"));
	for (const FString& T : PapNatives::Listed())
		if (!Nats.Contains(T)) Out.Add(TEXT("  ") + T);
	Out.Add(TEXT("## events the base scripts declare, most handlers first: definitions scripts Event"));
	TArray<FString> Ev; Events.GetKeys(Ev);
	Ev.Sort([&](const FString& A, const FString& B) { return Events[A].Value.Num() != Events[B].Value.Num() ? Events[A].Value.Num() > Events[B].Value.Num() : A < B; });
	for (const FString& E : Ev) Out.Add(FString::Printf(TEXT("%6d %5d %s"), Events[E].Key, Events[E].Value.Num(), *EventName[E]));
	StateUse.Sort([](const FStateUse& A, const FStateUse& B) { return A.Funcs != B.Funcs ? A.Funcs > B.Funcs : A.States > B.States; });
	Out.Add(FString::Printf(TEXT("## states: %d GotoState call sites; %d scripts have states; most used: state functions, states, auto state, script"), GotoSites, StateUse.Num()));
	for (int32 i = 0; i < StateUse.Num() && i < 40; ++i) Out.Add(FString::Printf(TEXT("%6d %5d %-16s %s"), StateUse[i].Funcs, StateUse[i].States, StateUse[i].Auto.IsEmpty() ? TEXT("-") : *StateUse[i].Auto, *StateUse[i].Script));
	Out.Add(TEXT("## condition functions in the records, most used first: total QUST PACK SCEN INFO other runner number=name"));
	TArray<int32> Fs; Conds.GetKeys(Fs);
	auto Sum = [&](int32 F) { int32 s = 0; for (int32 c : Conds[F]) s += c; return s; };
	Fs.Sort([&](int32 A, int32 B) { return Sum(A) > Sum(B); });
	FQuestRun Probe;                                                 // no world: answers only what the runner owns
	for (int32 F : Fs)
	{
		FCondition C; C.Func = uint16(F); bool bKnown = false; Probe.Ask(C, 0, 0, bKnown);
		const TArray<int32>& N = Conds[F];
		Out.Add(FString::Printf(TEXT("%7d %6d %6d %6d %6d %6d %-6s %d=%s"), Sum(F), N[0], N[1], N[2], N[3], N[4], bKnown ? TEXT("yes") : TEXT("-"), F, *CondName.FindRef(FString::FromInt(F))));
	}
	Out.Add(TEXT("## most called functions not found in any script (callee type unknown or script missing)"));
	UnresolvedBy.ValueSort([](int32 A, int32 B) { return A > B; });
	int32 n = 0; for (const TPair<FString, int32>& U : UnresolvedBy) { if (n++ >= 30) break; Out.Add(FString::Printf(TEXT("%6d %s"), U.Value, *U.Key)); }
	const FString File = FPaths::Combine(Lab, TEXT("v5"), TEXT("natives.txt"));
	FFileHelper::SaveStringArrayToFile(Out, *File);
	UE_LOG(LogDumpRefs, Display, TEXT("natives: %d declared, %d built, %d world, %d stub; %d events; %d scripts with states; %d condition functions -> %s"), Nats.Num(), Built, World, Nats.Num() - Built - World, Events.Num(), StateUse.Num(), Conds.Num(), *File);
	if (!bWrite) return 0;
	// DovahNatives.h: one BlueprintCallable per native, typed from its declaration, each calling PapNatives::Call.
	auto Cpp = [&](FString T, bool bParam) -> FString
	{
		const bool bArr = T.RemoveFromEnd(TEXT("[]"));
		FString E = Is(T, TEXT("int")) ? TEXT("int32") : Is(T, TEXT("float")) ? TEXT("double") : Is(T, TEXT("bool")) ? TEXT("bool") : Is(T, TEXT("string")) ? TEXT("FString") : Is(T, TEXT("none")) ? TEXT("void") : TEXT("UDovahScript*");
		if (bArr) E = TEXT("TArray<") + E + TEXT(">");
		return bParam && (bArr || E == TEXT("FString")) ? TEXT("const ") + E + TEXT("&") : E;
	};
	static const TSet<FString> Reserved = {TEXT("self"), TEXT("class"), TEXT("default"), TEXT("new"), TEXT("delete"), TEXT("this"), TEXT("int"), TEXT("float"), TEXT("bool"), TEXT("string"), TEXT("return"), TEXT("struct"), TEXT("auto"), TEXT("true"), TEXT("false"), TEXT("char"), TEXT("short"), TEXT("long"), TEXT("double"), TEXT("void"), TEXT("object"), TEXT("name"), TEXT("target")};
	TArray<FString> H;
	H.Add(TEXT("// GENERATED by DumpRefs -Lab=<lab> -Scripts=<Data> -Natives -Write, from the native functions the game's scripts declare."));
	H.Add(TEXT("// One BlueprintCallable per native, named <Script>_<Function>, typed from the declaration (Int int32, Float double, object"));
	H.Add(TEXT("// UDovahScript*); each body hands its arguments to PapNatives::Call, the same library the script runner uses (DovahNatives.cpp)."));
	H.Add(TEXT("// Do not edit: run it again."));
	H.Add(TEXT("#pragma once")); H.Add(TEXT("#include \"CoreMinimal.h\"")); H.Add(TEXT("#include \"Kismet/BlueprintFunctionLibrary.h\"")); H.Add(TEXT("#include \"PexFile.h\"")); H.Add(TEXT("#include \"DovahNatives.generated.h\""));
	H.Add(TEXT("")); H.Add(TEXT("class UDovahScript;")); H.Add(TEXT("")); H.Add(TEXT("UCLASS()")); H.Add(TEXT("class UDovahNatives : public UBlueprintFunctionLibrary")); H.Add(TEXT("{")); H.Add(TEXT("\tGENERATED_BODY()")); H.Add(TEXT("public:"));
	TArray<FString> Sorted = Keys; Sorted.Sort();
	for (const FString& K : Sorted)
	{
		const FNat& N = Nats[K];
		TArray<FString> Ps, As;
		if (!N.F->Global()) Ps.Add(TEXT("UDovahScript* Target"));   // UHT: "Self" is reserved; Target is the engine's own name for the object pin
		for (const auto& P : N.F->Params) { FString Pn = P.Key; if (Reserved.Contains(Pn.ToLower())) Pn = TEXT("In_") + Pn; Ps.Add(Cpp(P.Value, true) + TEXT(" ") + Pn); As.Add(TEXT("PapNatives::V(") + Pn + TEXT(")")); }
		const FString R = Cpp(N.F->Return, false);
		const FString Call = FString::Printf(TEXT("PapNatives::Call(TEXT(\"%s\"), %s, {%s})"), *K, N.F->Global() ? TEXT("nullptr") : TEXT("Target"), *FString::Join(As, TEXT(", ")));
		const FString Body = R == TEXT("void") ? Call + TEXT(";") : R == TEXT("int32") ? TEXT("return ") + Call + TEXT(".AsInt();") : R == TEXT("double") ? TEXT("return ") + Call + TEXT(".AsFloat();")
			: R == TEXT("bool") ? TEXT("return ") + Call + TEXT(".Truth();") : R == TEXT("FString") ? TEXT("return PapNatives::Str(") + Call + TEXT(");") : R.StartsWith(TEXT("TArray<")) ? FString::Printf(TEXT("return PapNatives::Arr<%s>(%s);"), *R.Mid(7).LeftChop(1), *Call) : TEXT("return PapNatives::Obj(") + Call + TEXT(");");
		H.Add(FString::Printf(TEXT("\tUFUNCTION(BlueprintCallable, Category = \"Papyrus|%s\") static %s %s_%s(%s) { %s }"), *N.O->Name, *R, *N.O->Name, *N.F->Name, *FString::Join(Ps, TEXT(", ")), *Body));
	}
	H.Add(TEXT("};"));
	const FString Hf = FPaths::Combine(FPaths::GameSourceDir(), TEXT("DovahKin"), TEXT("DovahNatives.h"));
	FFileHelper::SaveStringArrayToFile(H, *Hf, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	UE_LOG(LogDumpRefs, Display, TEXT("natives: %d Blueprint functions -> %s"), Sorted.Num(), *Hf);
	return 0;
}

// -ScriptRun=<script> -Archives=<Data> -Events=OnActivate,OnActivate [-Props=stage=20,myQuest=MQ101]: one script on a fake object
// (FormID FE000001, no record) in the dry runner; each event in turn (object arguments = the player, numbers 0), 2 s apart. A
// prop value is a number or a record's EditorID (a QUST one is started first). Prints the state and the engine calls after
// each event -> <lab>\v5\scriptrun_<script>.txt. To check the runner's states against what the CK wiki says a script does.
static TArray<FString> ScriptRunOnce(const FGameData& G, const FString& Data, const FString& Script, const FString& Events, const FString& Props, bool bBlueprints, float Gap)
{
	TMap<FString, FPex> Scripts; ReadScripts(G, Data, Scripts);
	if (!Scripts.Contains(Script.ToLower())) { UE_LOG(LogDumpRefs, Error, TEXT("no script %s"), *Script); return {}; }
	FQuestRun R; R.Init(G, MoveTemp(Scripts), bBlueprints ? 1 : 0);
	const FPapObj Me{0xFE000001, -1};
	auto StateOf = [&]() { const FPapVM::FInstance& In = R.VM.Bound[Me][0]; return In.BP ? In.BP->PapState : In.State; };
	FPapVM::FInstance* I = R.VM.Bind(Me, Script);
	TArray<FString> Ps; Props.ParseIntoArray(Ps, TEXT(","));
	for (const FString& P : Ps)
	{
		FString K, V; if (!P.Split(TEXT("="), &K, &V)) continue;
		FPapVal X = V.IsNumeric() ? (V.Contains(TEXT(".")) ? FPapVal::Of(FCString::Atof(*V)) : FPapVal::Of(FCString::Atoi(*V))) : FPapVal();
		if (!V.IsNumeric()) for (const TPair<uint32, FRecordInfo>& Rc : G.Records) if (Rc.Value.Edid.Equals(V, ESearchCase::IgnoreCase)) { X = FPapVal::Of(FPapObj{Rc.Key, -1}); if (Rc.Value.Sig == TEXT("QUST")) R.Start(Rc.Key); break; }
		if (!R.VM.SetProp(R.VM.Bound[Me][0], K, X)) UE_LOG(LogDumpRefs, Warning, TEXT("script run: no property %s"), *K);
	}
	I = &R.VM.Bound[Me][0];
	TArray<FString> Out; Out.Add(FString::Printf(TEXT("script run %s: start state '%s'"), *Script, *StateOf()));
	int32 Seen = R.Trace.Num();
	auto Run = [&](const FString& What, float Secs)
	{
		for (float t = 0; t < Secs - 0.01f; t += 0.1f) R.Tick(0.1f);
		Out.Add(FString::Printf(TEXT("after %s: state '%s'"), *What, *StateOf()));   // threads left: not compared (the VM counts threads, Blueprints latent actions)
		for (; Seen < R.Trace.Num(); ++Seen) Out.Add(TEXT("    ") + R.Trace[Seen]);
	};
	R.VM.Event(Me, TEXT("OnInit"), {}); Run(TEXT("OnInit"), 2);
	TArray<FString> Es; Events.ParseIntoArray(Es, TEXT(","));
	int32 K = -1;
	for (const FString& E : Es)
	{
		++K;
		// the handler's parameters, from the script (any state): objects = the player
		const FPex::FObject* W = nullptr; TArray<FPapVal> Args;
		for (const FPex::FObject* O = &R.VM.Scripts[Script.ToLower()].Objects[0]; O && !W; O = R.VM.Scripts.Contains(O->Parent.ToLower()) ? &R.VM.Scripts[O->Parent.ToLower()].Objects[0] : nullptr)
			for (const FPex::FFunction& F : O->Functions) if (F.Name.Equals(E, ESearchCase::IgnoreCase))
			{
				W = O;
				for (const auto& P : F.Params) { const FString T = P.Value.ToLower(); Args.Add(T == TEXT("int") ? FPapVal::Of(K) : T == TEXT("float") ? FPapVal::Of(float(K)) : T == TEXT("bool") ? FPapVal::Of(false) : T == TEXT("string") ? FPapVal::Of(K ? FString::Printf(TEXT("ev%d"), K) : FString()) : FPapVal::Of(FPapObj{K ? 0xFE000100u + K : 0x14u, -1})); }   // the k-th event: its own values (k 0 = the old ones), so overlapping runs show whose values they use
				break;
			}
		const int32 N = R.VM.Event(Me, E, Args);
		Run(FString::Printf(TEXT("%s (%d handlers)"), *E, N), Gap);
	}
	Run(TEXT("the end"), 2);
	Out.Add(TEXT("---- not run (calls)"));
	R.VM.Missing.KeySort([](const FString& A, const FString& B) { return A < B; });
	for (const TPair<FString, int32>& M : R.VM.Missing) Out.Add(FString::Printf(TEXT("%6d %s"), M.Value, *M.Key));
	Out.Add(TEXT("---- problems")); Out.Append(R.VM.Log);
	if (R.BPHost) { Out.Add(TEXT("---- Blueprints")); for (const FString& X : R.BPHost->Report) if (!X.StartsWith(TEXT("made ")) && !X.StartsWith(TEXT("scripts"))) Out.Add(X); }
	return Out;
}

// -ScriptRun=<script> ... [-Gap=2] [-Both]: see above. -Gap: seconds between the events. -Both: the VM, then the Blueprints,
// compared line by line up to the problems (0 lines differ = PASS).
int32 TestScriptRun(const FGameData& G, const FString& Lab, const FString& Data, const FString& Script, const FString& Events, const FString& Props, float Gap, bool bBoth)
{
	const FString Base = FPaths::Combine(Lab, TEXT("v5"), TEXT("scriptrun_") + Script.ToLower());
	const TArray<FString> Vm = ScriptRunOnce(G, Data, Script, Events, Props, false, Gap);
	FFileHelper::SaveStringArrayToFile(Vm, *(Base + TEXT(".txt")));
	for (const FString& L : Vm) UE_LOG(LogDumpRefs, Display, TEXT("%s"), *L);
	if (!bBoth) return Vm.Num() ? 0 : 1;
	const TArray<FString> Bp = ScriptRunOnce(G, Data, Script, Events, Props, true, Gap);
	FFileHelper::SaveStringArrayToFile(Bp, *(Base + TEXT("_bp.txt")));
	const int32 Cut = Vm.IndexOfByKey(FString(TEXT("---- problems"))), CutB = Bp.IndexOfByKey(FString(TEXT("---- problems")));
	int32 Differ = 0;
	for (int32 i = 0; i < FMath::Max(Cut, CutB); ++i)
	{
		const FString A = i < Cut ? Vm[i] : FString(TEXT("(none)")), B = i < CutB ? Bp[i] : FString(TEXT("(none)"));
		if (A != B && Differ++ < 20) UE_LOG(LogDumpRefs, Display, TEXT("  line %d\n    VM: %s\n    BP: %s"), i + 1, *A, *B);
	}
	UE_LOG(LogDumpRefs, Display, TEXT("script run %s both ways: %s, %d lines differ"), *Script, Differ ? TEXT("FAIL") : TEXT("PASS"), Differ);
	return Differ ? 1 : 0;
}

// -QuestRun=<QUST edid> -Archives=<Data> [-Seconds=60] [-Blueprints | -Both]: a dry run of the quest with no world: its aliases,
// stages and the engine commands its scripts call, in order (<lab>\v5\questrun_<edid>.txt; _bp with -Blueprints), and which
// commands nobody has yet. -Blueprints: the scripts run as their made Blueprints (made on demand). -Both: the VM (the answer
// key), then the Blueprints, and the two traces compared line by line: 0 lines differ = PASS.
static TArray<FString> QuestRunOnce(const FGameData& G, const FString& Data, uint32 Quest, const FString& Edid, float Seconds, bool bBlueprints)
{
	TMap<FString, FPex> Scripts; const int32 Bad = ReadScripts(G, Data, Scripts);
	FQuestRun R; R.Init(G, MoveTemp(Scripts), bBlueprints ? 1 : 0);
	R.Start(Quest);
	for (float T = 0; T < Seconds; T += 0.1f) R.Tick(0.1f);
	TArray<FString> Out = R.Trace;
	Out.Add(TEXT("---- not run (calls)"));
	R.VM.Missing.KeySort([](const FString& A, const FString& B) { return A < B; });
	R.VM.Missing.ValueStableSort([](int32 A, int32 B) { return A > B; });
	for (const TPair<FString, int32>& M : R.VM.Missing) Out.Add(FString::Printf(TEXT("%6d %s"), M.Value, *M.Key));
	Out.Add(TEXT("---- problems")); Out.Append(R.VM.Log);
	if (R.BPHost) { Out.Add(TEXT("---- Blueprints")); Out.Append(R.BPHost->Report); }
	UE_LOG(LogDumpRefs, Display, TEXT("quest run %s (%s): %d scripts (%d unread), %.0f s, %lld VM instructions, %d engine calls traced, %d kinds not run, %d threads left, stage %d"), *Edid, bBlueprints ? TEXT("Blueprints") : TEXT("VM"), R.VM.Scripts.Num(), Bad, Seconds, R.VM.Ran, R.Trace.Num(), R.VM.Missing.Num(), R.VM.Threads(), R.Quests[Quest].Stage);
	return Out;
}

int32 TestQuestRun(const FGameData& G, const FString& Lab, const FString& Data, const FString& Edid, float Seconds, int32 Mode)   // Mode: 0 VM, 1 Blueprints, 2 both + compare
{
	uint32 Quest = 0; for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("QUST") && R.Value.Edid.Equals(Edid, ESearchCase::IgnoreCase)) Quest = R.Key;
	UE_LOG(LogDumpRefs, Display, TEXT("quest run: quest %s = %08X"), *Edid, Quest);
	if (!Quest) return 1;
	const FString Base = FPaths::Combine(Lab, TEXT("v5"), TEXT("questrun_") + Edid.ToLower());
	TArray<FString> Vm, Bp;
	if (Mode != 1) { Vm = QuestRunOnce(G, Data, Quest, Edid, Seconds, false); FFileHelper::SaveStringArrayToFile(Vm, *(Base + TEXT(".txt"))); }
	if (Mode != 0) { Bp = QuestRunOnce(G, Data, Quest, Edid, Seconds, true); FFileHelper::SaveStringArrayToFile(Bp, *(Base + TEXT("_bp.txt"))); }
	if (Mode != 2) return 0;
	const int32 Cut = Vm.IndexOfByKey(FString(TEXT("---- problems"))), CutB = Bp.IndexOfByKey(FString(TEXT("---- problems")));   // compare the trace + not-run list
	int32 Differ = 0;
	for (int32 i = 0; i < FMath::Max(Cut, CutB); ++i)
	{
		const FString A = Vm.IsValidIndex(i) && i < Cut ? Vm[i] : FString(TEXT("(none)")), B = Bp.IsValidIndex(i) && i < CutB ? Bp[i] : FString(TEXT("(none)"));
		if (A != B && Differ++ < 20) UE_LOG(LogDumpRefs, Display, TEXT("  line %d\n    VM: %s\n    BP: %s"), i + 1, *A, *B);
	}
	UE_LOG(LogDumpRefs, Display, TEXT("quest run %s both ways: %s, %d lines differ (VM %d lines, Blueprints %d)"), *Edid, Differ ? TEXT("FAIL") : TEXT("PASS"), Differ, Cut, CutB);
	return Differ ? 1 : 0;
}


// -Made: a made potion (PapNatives::MakePotion) read back by our own readers: name, weight, value, effects, poison flag, and the
// same brew giving the same item (it stacks). Uses the first MGEF whose editor ID is AlchRestoreHealth (else any MGEF).
int32 TestMade(FGameData& G)
{
	uint32 Mg = 0; for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Sig == TEXT("MGEF") && (!Mg || It.Value.Edid == TEXT("AlchRestoreHealth"))) { Mg = It.Key; if (It.Value.Edid == TEXT("AlchRestoreHealth")) break; }
	PapNatives::FBrew B; B.Effects.Add({Mg, 25.f, 0.f, 17, false}); B.Effects.Add({Mg, 5.f, 30.f, 4, false}); B.Value = 21;
	const uint32 A = PapNatives::MakePotion(G, B, TEXT("Potion of Test"), TEXT("clutter/potions/potionhealthminor01.nif"));
	const uint32 A2 = PapNatives::MakePotion(G, B, TEXT("Potion of Test"), TEXT("clutter/potions/potionhealthminor01.nif"));
	B.bPoison = true; const uint32 P = PapNatives::MakePotion(G, B, TEXT("Poison of Test"), FString());
	const FRecordInfo* R = G.Records.Find(A); const FRecordInfo* Rp = G.Records.Find(P);
	FString Name; FItem It; FSpell S; uint32 Flags = 0;
	if (R) { GameFiles::ForSub(R->Raw, [&](const FString& Sb, const uint8* D, int32 L) { if (Sb == TEXT("FULL")) Name = G.Text(R->Plugin, D, L); }); GameFiles::Item(*R, It); GameFiles::Spell(*R, S); }
	if (Rp) GameFiles::ForSub(Rp->Raw, [&](const FString& Sb, const uint8* D, int32 L) { if (Sb == TEXT("ENIT") && L >= 8) FMemory::Memcpy(&Flags, D + 4, 4); });
	int32 Bad = 0; auto Check = [&](bool bOk, const TCHAR* What) { Bad += !bOk; UE_LOG(LogDumpRefs, Display, TEXT("  made: %s %s"), bOk ? TEXT("ok  ") : TEXT("BAD "), What); };
	UE_LOG(LogDumpRefs, Display, TEXT("made: MGEF %08X, potion %08X, again %08X, poison %08X"), Mg, A, A2, P);
	Check(R && A == 0xFF800000u, TEXT("first made potion id = FF800000"));
	Check(A2 == A, TEXT("same brew = same item (stacks)"));
	Check(P == A + 1, TEXT("a different brew = the next id"));
	Check(Name == TEXT("Potion of Test"), *(TEXT("name: ") + Name));
	Check(FMath::IsNearlyEqual(It.Weight, 0.5f) && It.Value == 21, *FString::Printf(TEXT("weight %.2f value %u"), It.Weight, It.Value));
	Check(S.Effects.Num() == 2 && G.Global(R ? R->Plugin : 0, S.Effects[0].Mgef) == Mg && FMath::IsNearlyEqual(S.Effects[0].Magnitude, 25.f) && S.Effects[1].Duration == 30, TEXT("effects: 2, MGEF, magnitude 25, duration 30"));
	Check((Flags & 0x20000) != 0, TEXT("poison flag"));
	Check(R && R->Model.Contains(TEXT("potionhealthminor01")), TEXT("model kept"));
	// enchanting (PapNatives::EnchantItem): an iron sword + the fire damage base (EnchWeaponFireDamage01's ENIT +28 base) + a filled grand gem
	auto ByEd = [&](const TCHAR* E) { for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Edid == E) return It.Key; return 0u; };
	const uint32 Sword = ByEd(TEXT("IronSword")), Lvl = ByEd(TEXT("EnchWeaponFireDamage01")), Gem = ByEd(TEXT("SoulGemGrandFilled")), Boots = ByEd(TEXT("ArmorIronBoots"));
	uint32 Base = Lvl; if (const FRecordInfo* Lr = G.Records.Find(Lvl)) GameFiles::ForSub(Lr->Raw, [&](const FString& Sb, const uint8* D, int32 L) { if (Sb == TEXT("ENIT") && L >= 32) { uint32 V; FMemory::Memcpy(&V, D + 28, 4); if (V) Base = G.Global(Lr->Plugin, V); } });
	FQuestRun Q; Q.Init(G, TMap<FString, FPex>(), 0);
	Q.ItemsOf(Q.Player).Add(Sword, 1); Q.ItemsOf(Q.Player).Add(Gem, 2); Q.ItemsOf(Q.Player).Add(Boots, 1);
	Q.State.FindOrAdd(FPapObj{Q.Player, -1}).Add(FString::Printf(TEXT("ench_known_%08X"), Base), FPapVal::Of(true));
	uint32 Ew = 0, Eb = 0; const uint32 One[1] = {Base};
	const FString Wy = PapNatives::EnchantItem(Q, G, Sword, One, Gem, Ew);
	const FString Wb = PapNatives::EnchantItem(Q, G, Boots, One, Gem, Eb);   // a weapon base on boots: refused
	UE_LOG(LogDumpRefs, Display, TEXT("made: sword %08X, fire base %08X (from %08X), grand gem %08X -> '%s' %08X; boots '%s'"), Sword, Base, Lvl, Gem, *Wy, Ew, *Wb);
	const FRecordInfo* Wr = G.Records.Find(Ew); uint32 Eitm = 0; uint16 Eamt = 0; FItem Wi, Si;
	if (Wr) { GameFiles::ForSub(Wr->Raw, [&](const FString& Sb, const uint8* D, int32 L) { if (Sb == TEXT("EITM") && L >= 4) FMemory::Memcpy(&Eitm, D, 4); if (Sb == TEXT("EAMT") && L >= 2) FMemory::Memcpy(&Eamt, D, 2); }); GameFiles::Item(*Wr, Wi); }
	if (const FRecordInfo* Sr = G.Records.Find(Sword)) GameFiles::Item(*Sr, Si);
	const uint32 EnchId = Wr ? G.Global(Wr->Plugin, Eitm) : 0; FSpell Es, Bs;
	if (const FRecordInfo* Er = G.Records.Find(EnchId)) GameFiles::Spell(*Er, Es);
	if (const FRecordInfo* Br = G.Records.Find(Base)) GameFiles::Spell(*Br, Bs);
	Check(Wy.IsEmpty() && Wr && Wr->Sig == TEXT("WEAP") && (Ew >> 20) == 0xFF4, TEXT("enchanted sword made (FF4xxxxx)"));
	Check(EnchId == 0xFF600000u && G.Records.Contains(EnchId), *FString::Printf(TEXT("its EITM = the made enchantment %08X"), EnchId));
	Check(Eamt == 3000, *FString::Printf(TEXT("grand soul charge %u"), Eamt));
	Check(Es.Effects.Num() == Bs.Effects.Num() && Es.Effects.Num() && Es.Effects[0].Mgef == G.Global(G.Records[Base].Plugin, Bs.Effects[0].Mgef), *FString::Printf(TEXT("effects: %d (base %d), magnitude %.0f (base %.0f)"), Es.Effects.Num(), Bs.Effects.Num(), Es.Effects.Num() ? Es.Effects[0].Magnitude : 0.f, Bs.Effects.Num() ? Bs.Effects[0].Magnitude : 0.f));
	Check(FMath::IsNearlyEqual(Wi.Weight, Si.Weight) && Wi.Value == Si.Value && Wr && Wr->Model == G.Records[Sword].Model, TEXT("same weight, value, model as the sword"));
	Check(Q.ItemsOf(Q.Player).FindRef(Sword) == 0 && Q.ItemsOf(Q.Player).FindRef(Ew) == 1 && Q.ItemsOf(Q.Player).FindRef(Gem) == 1, TEXT("sword and one gem used up, the enchanted sword given"));
	Check(!Wb.IsEmpty(), *(TEXT("weapon effect on boots refused: ") + Wb));
	Check(PapNatives::Disenchant(Q, Ew) == TEXT("alreadyKnown"), TEXT("disenchanting it: already known"));
	UE_LOG(LogDumpRefs, Display, TEXT("made: %d bad"), Bad);
	return Bad ? 1 : 0;
}

// -PapSelfTest -Archives=<Data>: tiny made-up scripts (built here in memory, never saved as .pex) run the VM way and the Blueprint
// way, to test the script cases an earlier Blueprint audit found. Their Blueprints go to a throw-away
// folder (/Game/DovahKin/ScriptTests, emptied first). Per case: the engine calls in order, with the clock, and the slowest tick.
//   wait-return: a VM-only script calls a Blueprint function that waits 0.5 s, then returns its argument + 1.
//   busy-loop: one script counts to 300000 with no wait; a second script on the same form has a one-line OnInit.
int32 TestPapSelf(const FGameData& G, const FString& Lab, const FString& Data)
{
	using FV = FPex::FValue; using FOp = FPex::FOp;
	auto Id = [](const TCHAR* S) { FV V; V.Type = 1; V.S = S; return V; };
	auto Str = [](const TCHAR* S) { FV V; V.Type = 2; V.S = S; return V; };
	auto Int = [](int32 I) { FV V; V.Type = 3; V.I = I; return V; };
	auto Flt = [](float F) { FV V; V.Type = 4; V.F = F; return V; };
	auto Op = [](uint8 C, TArray<FV> A, TArray<FV> X = {}) { FOp O; O.Op = C; O.Args = MoveTemp(A); O.Extra = MoveTemp(X); return O; };   // opcode numbers: FPex::Codes (UESP table)
	auto Trace = [&](FV What) { return Op(0x19, {Id(TEXT("Debug")), Id(TEXT("Trace")), Id(TEXT("::NoneVar"))}, {What, Int(0)}); };
	auto Script = [](const TCHAR* Name, FPex::FFunction F) { FPex P; FPex::FObject O; O.Name = Name; O.Parent = TEXT("Form"); O.Functions.Add(MoveTemp(F)); O.States.Add({FString(), 1}); P.Objects.Add(MoveTemp(O)); return P; };
	auto Fn = [](const TCHAR* Name, const TCHAR* Ret, TArray<TPair<FString, FString>> Params, TArray<TPair<FString, FString>> Locals, TArray<FOp> Code) { FPex::FFunction F; F.Name = Name; F.Return = Ret; F.Params = MoveTemp(Params); F.Locals = MoveTemp(Locals); F.Locals.Insert({TEXT("::NoneVar"), TEXT("None")}, 0); F.Code = MoveTemp(Code); return F; };

	TMap<FString, FPex> Base; ReadScripts(G, Data, Base);
	if (!Base.Contains(TEXT("form"))) { UE_LOG(LogDumpRefs, Error, TEXT("pap self test: no Form.pex in %s"), *Data); return 1; }
	Base.Add(TEXT("dktestcallee"), Script(TEXT("dkTestCallee"), Fn(TEXT("Slow"), TEXT("Int"), {{TEXT("x"), TEXT("Int")}}, {{TEXT("::temp0"), TEXT("Int")}}, {
		Op(0x19, {Id(TEXT("Utility")), Id(TEXT("Wait")), Id(TEXT("::NoneVar"))}, {Flt(0.5f)}),
		Op(0x01, {Id(TEXT("::temp0")), Id(TEXT("x")), Int(1)}), Trace(Str(TEXT("callee done"))), Op(0x1A, {Id(TEXT("::temp0"))})})));
	Base.Add(TEXT("dktestcaller"), Script(TEXT("dkTestCaller"), Fn(TEXT("OnInit"), TEXT("None"), {}, {{TEXT("other"), TEXT("dkTestCallee")}, {TEXT("v"), TEXT("Int")}, {TEXT("s"), TEXT("String")}}, {
		Op(0x0E, {Id(TEXT("other")), Id(TEXT("self"))}), Op(0x17, {Id(TEXT("Slow")), Id(TEXT("other")), Id(TEXT("v"))}, {Int(41)}),
		Op(0x0E, {Id(TEXT("s")), Id(TEXT("v"))}), Op(0x1B, {Id(TEXT("s")), Str(TEXT("caller got ")), Id(TEXT("s"))}), Trace(Id(TEXT("s"))), Op(0x1A, {FV()})})));
	Base.Add(TEXT("dktestloop"), Script(TEXT("dkTestLoop"), Fn(TEXT("OnInit"), TEXT("None"), {}, {{TEXT("i"), TEXT("Int")}, {TEXT("c"), TEXT("Bool")}}, {
		Op(0x0D, {Id(TEXT("i")), Int(0)}), Trace(Str(TEXT("loop start"))), Op(0x10, {Id(TEXT("c")), Id(TEXT("i")), Int(300000)}), Op(0x16, {Id(TEXT("c")), Int(3)}),
		Op(0x01, {Id(TEXT("i")), Id(TEXT("i")), Int(1)}), Op(0x14, {Int(-3)}), Trace(Str(TEXT("loop end"))), Op(0x1A, {FV()})})));
	Base.Add(TEXT("dktesttick"), Script(TEXT("dkTestTick"), Fn(TEXT("OnInit"), TEXT("None"), {}, {}, {Trace(Str(TEXT("other event ran"))), Op(0x1A, {FV()})})));
	// batch 2: arrays shared by reference, event locals fresh each run, two overlapping waits of one function
	auto Got = [&](const TCHAR* Label, FV Src) { return TArray<FOp>{Op(0x0E, {Id(TEXT("s")), Src}), Op(0x1B, {Id(TEXT("s")), Str(Label), Id(TEXT("s"))}), Trace(Id(TEXT("s"))), Op(0x1A, {FV()})}; };
	Base.Add(TEXT("dktestarrcallee"), Script(TEXT("dkTestArrCallee"), Fn(TEXT("Poke"), TEXT("None"), {{TEXT("a"), TEXT("Int[]")}}, {}, {Op(0x21, {Id(TEXT("a")), Int(0), Int(7)}), Op(0x1A, {FV()})})));
	{
		TArray<FOp> C = {Op(0x0E, {Id(TEXT("other")), Id(TEXT("self"))}), Op(0x1E, {Id(TEXT("a")), Int(2)}), Op(0x0D, {Id(TEXT("b")), Id(TEXT("a"))}),
			Op(0x17, {Id(TEXT("Poke")), Id(TEXT("other")), Id(TEXT("::NoneVar"))}, {Id(TEXT("a"))}), Op(0x20, {Id(TEXT("v")), Id(TEXT("b")), Int(0)})};
		C.Append(Got(TEXT("alias sees "), Id(TEXT("v"))));
		Base.Add(TEXT("dktestarrcaller"), Script(TEXT("dkTestArrCaller"), Fn(TEXT("OnInit"), TEXT("None"), {}, {{TEXT("other"), TEXT("dkTestArrCallee")}, {TEXT("a"), TEXT("Int[]")}, {TEXT("b"), TEXT("Int[]")}, {TEXT("v"), TEXT("Int")}, {TEXT("s"), TEXT("String")}}, MoveTemp(C))));
	}
	{
		TArray<FOp> C = {Op(0x0F, {Id(TEXT("c")), Id(TEXT("cnt")), Int(0)}), Op(0x16, {Id(TEXT("c")), Int(2)}), Op(0x0D, {Id(TEXT("v")), Int(5)}), Op(0x01, {Id(TEXT("cnt")), Id(TEXT("cnt")), Int(1)})};
		C.Append(Got(TEXT("local v = "), Id(TEXT("v"))));
		FPex P = Script(TEXT("dkTestLocal"), Fn(TEXT("OnInit"), TEXT("None"), {}, {{TEXT("v"), TEXT("Int")}, {TEXT("c"), TEXT("Bool")}, {TEXT("s"), TEXT("String")}}, MoveTemp(C)));
		FPex::FVariable Cnt; Cnt.Name = TEXT("cnt"); Cnt.Type = TEXT("Int"); P.Objects[0].Vars.Add(Cnt);
		Base.Add(TEXT("dktestlocal"), MoveTemp(P));
	}
	Base.Add(TEXT("dktestpaircallee"), Script(TEXT("dkTestPairCallee"), Fn(TEXT("Slow2"), TEXT("Int"), {{TEXT("x"), TEXT("Int")}, {TEXT("w"), TEXT("Float")}}, {}, {
		Op(0x19, {Id(TEXT("Utility")), Id(TEXT("Wait")), Id(TEXT("::NoneVar"))}, {Id(TEXT("w"))}), Op(0x1A, {Id(TEXT("x"))})})));
	auto Pair = [&](const TCHAR* Name, const TCHAR* Label, int32 X, float W)
	{
		TArray<FOp> C = {Op(0x0E, {Id(TEXT("other")), Id(TEXT("self"))}), Op(0x17, {Id(TEXT("Slow2")), Id(TEXT("other")), Id(TEXT("v"))}, {Int(X), Flt(W)})};
		C.Append(Got(Label, Id(TEXT("v"))));
		Base.Add(FString(Name).ToLower(), Script(Name, Fn(TEXT("OnInit"), TEXT("None"), {}, {{TEXT("other"), TEXT("dkTestPairCallee")}, {TEXT("v"), TEXT("Int")}, {TEXT("s"), TEXT("String")}}, MoveTemp(C))));
	};
	Pair(TEXT("dkTestPairA"), TEXT("A got "), 1, 0.3f); Pair(TEXT("dkTestPairB"), TEXT("B got "), 2, 1.0f);

	const FString Folder = TEXT("/Game/DovahKin/ScriptTests");
	IFileManager::Get().DeleteDirectory(*FPaths::Combine(FPaths::ProjectContentDir(), TEXT("DovahKin/ScriptTests")), false, true);
	struct FCase { const TCHAR* Name; TArray<const TCHAR*> Scripts; TArray<const TCHAR*> VmOnly; int32 Fires = 1; };   // Fires: OnInit sent this many times, 1 s apart
	const TArray<FCase> Cases = {{TEXT("wait-return"), {TEXT("dkTestCallee"), TEXT("dkTestCaller")}, {TEXT("dktestcaller")}}, {TEXT("busy-loop"), {TEXT("dkTestLoop"), TEXT("dkTestTick")}, {}},
		{TEXT("array-vm-to-bp"), {TEXT("dkTestArrCallee"), TEXT("dkTestArrCaller")}, {TEXT("dktestarrcaller")}}, {TEXT("array-bp"), {TEXT("dkTestArrCallee"), TEXT("dkTestArrCaller")}, {}},
		{TEXT("event-locals"), {TEXT("dkTestLocal")}, {}, 2},
		{TEXT("overlap-bp"), {TEXT("dkTestPairCallee"), TEXT("dkTestPairA"), TEXT("dkTestPairB")}, {}}, {TEXT("overlap-vm-to-bp"), {TEXT("dkTestPairCallee"), TEXT("dkTestPairA"), TEXT("dkTestPairB")}, {TEXT("dktestpaira"), TEXT("dktestpairb")}}};
	TArray<FString> Out; int32 Differ = 0;
	for (const FCase& C : Cases)
	{
		TArray<FString> Lines[2];
		for (int32 Bp = 0; Bp < 2; ++Bp)
		{
			FQuestRun R; R.Init(G, TMap<FString, FPex>(Base), 0);
			if (Bp) { R.BPHost = MakeShared<FBlueprintHost>(R.VM); R.BPHost->Folder = Folder; for (const TCHAR* V : C.VmOnly) R.BPHost->VmOnly.Add(V); }
			const FPapObj Me{0xFE000001, -1};
			for (const TCHAR* S : C.Scripts) R.VM.Bind(Me, S);
			for (const FPapVM::FInstance& I : R.VM.Bound[Me]) Lines[Bp].Add(FString::Printf(TEXT("%s runs as %s"), *I.Script, I.BP ? TEXT("Blueprint") : TEXT("VM")));
			const int32 Seen = R.Trace.Num();
			R.VM.Event(Me, TEXT("OnInit"), {});
			double Worst = 0;
			for (int32 k = 0; k < 20; ++k) { if (k % 10 == 0 && k && k / 10 < C.Fires) R.VM.Event(Me, TEXT("OnInit"), {}); const double T0 = FPlatformTime::Seconds(); R.Tick(0.1f); Worst = FMath::Max(Worst, FPlatformTime::Seconds() - T0); }
			for (int32 i = Seen; i < R.Trace.Num(); ++i) Lines[Bp].Add(R.Trace[i].Replace(TEXT(" on [form FE000001]"), TEXT("")));
			Lines[Bp].Add(FString::Printf(TEXT("slowest tick %.1f ms"), Worst * 1000));
			if (R.BPHost) for (const FString& X : R.BPHost->Report) if (!X.StartsWith(TEXT("made "))) Lines[Bp].Add(TEXT("bp: ") + X);
			for (const FString& X : R.VM.Log) Lines[Bp].Add(TEXT("vm: ") + X);
		}
		Out.Add(FString::Printf(TEXT("==== %s"), C.Name));
		for (int32 Bp = 0; Bp < 2; ++Bp) { Out.Add(Bp ? TEXT("-- Blueprint") : TEXT("-- VM")); for (const FString& L : Lines[Bp]) Out.Add(TEXT("  ") + L); }
		auto Text = [](const FString& L) { FString A, B; return L.Split(TEXT(" "), &A, &B) && A.IsNumeric() ? B : L; };   // the order and words count; the clock may differ by a step (the VM cuts a loop mid-round, a Blueprint at its end)
		int32 D = 0; for (int32 i = 0; i < FMath::Max(Lines[0].Num(), Lines[1].Num()); ++i) D += !Lines[0].IsValidIndex(i) || !Lines[1].IsValidIndex(i) || (Text(Lines[0][i]) != Text(Lines[1][i]) && !Lines[0][i].StartsWith(TEXT("slowest")) && !Lines[0][i].Contains(TEXT(" runs as ")));
		Out.Add(FString::Printf(TEXT("%s: %s (%d lines differ)"), C.Name, D ? TEXT("FAIL") : TEXT("PASS"), D)); Differ += D != 0;
	}
	FFileHelper::SaveStringArrayToFile(Out, *FPaths::Combine(Lab, TEXT("v5"), TEXT("papselftest.txt")));
	for (const FString& L : Out) UE_LOG(LogDumpRefs, Display, TEXT("%s"), *L);
	return Differ ? 1 : 0;
}

#if WITH_EDITOR
// -Scripts=<Data> -Make=<a,b | all | stale> [-Order=<plugins.txt>, default DK_LOAD_ORDER]: scripts -> Blueprints in /Game/DovahKin/Scripts,
// read the way the game reads them (its load order: a later plugin's archive wins). stale = every script whose Blueprint is missing
// or older than its .pex (hashes.txt); up-to-date and hand-edited ones are left. Edit.bat runs "stale" before play / test, as the game
// window cannot make Blueprints (a script with none runs on the VM). Not clean = that script stays on the VM; not a failure.
int32 MakeScripts(const FString& Data, const FString& OrderFile, const FString& Make)
{
	const double T0 = FPlatformTime::Seconds();
	FGameData G; FString Error;
	if (!G.Load(Data, GameFiles::LoadOrder(OrderFile), Error)) { UE_LOG(LogDumpRefs, Error, TEXT("make: cannot read the game (%s, %s): %s"), *Data, *OrderFile, *Error); return 1; }
	TMap<FString, FPex> All; ReadScripts(G, Data, All);
	const FString Folder = TEXT("/Game/DovahKin/Scripts");
	TArray<FString> Wanted;
	if (Make == TEXT("all")) All.GetKeys(Wanted);
	else if (Make == TEXT("load"))   // check, makes nothing: load every made Blueprint from disk as the game does, clean memory each 250 (the 13 Nov play crash was in GC)
	{
		int32 n = 0, Got = 0;
		for (const TPair<FString, FPex>& P : All)
		{
			if (!P.Value.Objects.Num()) continue;
			const FString& Name = P.Value.Objects[0].Name;
			if (LoadObject<UBlueprint>(nullptr, *(Folder / Name + TEXT(".") + Name), nullptr, LOAD_NoWarn | LOAD_Quiet)) ++Got;
			if (++n % 250 == 0) { UE_LOG(LogDumpRefs, Display, TEXT("make load: %d tried, %d loaded, GC now (last %s)"), n, Got, *Name); CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS); }
		}
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		UE_LOG(LogDumpRefs, Display, TEXT("make load: %d tried, %d loaded, no crash, %.0f s"), n, Got, FPlatformTime::Seconds() - T0);
		return 0;
	}
	else if (Make == TEXT("stale")) { for (const TPair<FString, FPex>& P : All) { const FPex::EBlueprintState St = FPex::BlueprintState(All, P.Key, Folder, nullptr, true); if (St == FPex::BpRemake || St == FPex::BpNone) Wanted.Add(P.Key); } }
	else Make.ToLower().ParseIntoArray(Wanted, TEXT(","));
	UE_LOG(LogDumpRefs, Display, TEXT("make: %d scripts in %d plugins' archives, %d to make (%s)"), All.Num(), G.Plugins.Num(), Wanted.Num(), *Make);
	if (!Wanted.Num()) return 0;
	TArray<FString> Report; int32 Bad = 0;
	{   // First, once for the whole list: every old Blueprint that is asked for, or uses one that is, goes (FPex::MakeBlueprints
		// says why). The chunks after it are then a fresh make: nothing in memory sits on an old class.
		TArray<FString> Dropped; FPex::MakeBlueprints(All, Wanted, Folder, Report, &Dropped, true);
		TSet<FString> Have(Wanted); for (const FString& D : Dropped) if (!Have.Contains(D)) { Have.Add(D); Wanted.Add(D); }
		UE_LOG(LogDumpRefs, Display, TEXT("make: %d old Blueprints dropped, %d to make with the ones that used them, %.0f s"), Dropped.Num(), Wanted.Num(), FPlatformTime::Seconds() - T0);
	}
	auto Depth = [&](const FString& N) { int32 d = 0; for (const FPex* P = All.Find(N); P && P->Objects.Num() && d < 64; P = All.Find(P->Objects[0].Parent.ToLower())) ++d; return d; };
	Wanted.StableSort([&](const FString& A, const FString& B) { return Depth(A) < Depth(B); });   // parents first: later chunks reuse them
	const int32 Chunk = FMath::Max(1, FCString::Atoi(*FPlatformMisc::GetEnvironmentVariable(TEXT("DK_MAKE_CHUNK"))) ? FCString::Atoi(*FPlatformMisc::GetEnvironmentVariable(TEXT("DK_MAKE_CHUNK"))) : 250);   // knob DK_MAKE_CHUNK: saved chunk by chunk, a progress line each (14,600 scripts at once showed nothing for 12+ minutes)
	for (int32 i = 0; i < Wanted.Num(); i += Chunk)
	{
		TArray<FString> Part(Wanted.GetData() + i, FMath::Min(Chunk, Wanted.Num() - i)), R, Dropped;
		Bad += FPex::MakeBlueprints(All, Part, Folder, R, &Dropped);
		for (const FString& D : Dropped) Wanted.AddUnique(D);          // old ones dropped because they use a remade one: made in a later chunk
		for (int32 k = 0; k < R.Num() && Report.Num() < 200; ++k) Report.Add(R[k]);
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		const double Took = FPlatformTime::Seconds() - T0; const int32 Done = FMath::Min(i + Chunk, Wanted.Num());
		UE_LOG(LogDumpRefs, Display, TEXT("make: %d of %d done, %d not clean, %.0f s, about %.0f min left"), Done, Wanted.Num(), Bad, Took, Took / Done * (Wanted.Num() - Done) / 60);
	}
	for (const FString& X : Report) UE_LOG(LogDumpRefs, Display, TEXT("  %s"), *X);
	UE_LOG(LogDumpRefs, Display, TEXT("make: %d asked, %d did not compile clean (they run on the VM), %.0f s"), Wanted.Num(), Bad, FPlatformTime::Seconds() - T0);
	return 0;
}
#endif
