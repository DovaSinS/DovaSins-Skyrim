// GameFilesRecords.cpp: quest, scene, topic, line (INFO), perk, faction, idle, story-manager and script (VMAD) record readers (part of GameFiles; see GameFiles.h).
#include "GameFiles.h"

using namespace GameFilesRead;

// ---- Quests, scenes, topics, lines (UESP "Mod File Format" QUST / SCEN / DIAL / INFO, "VMAD Field"; checked by DumpRefs -Quests) ----

namespace
{
	struct FRd                                             // VMAD cursor (little-endian, wstring = uint16 length + bytes)
	{
		const FGameData& G; int32 Plugin; const uint8* P; int32 N; int32 O = 0; bool bBad = false;
		bool Has(int32 K) { if (O + K > N) bBad = true; return !bBad; }
		uint8 U8() { return Has(1) ? P[O++] : 0; }
		uint16 W16() { if (!Has(2)) return 0; const uint16 V = U16(P + O); O += 2; return V; }
		uint32 W32() { if (!Has(4)) return 0; const uint32 V = U32(P + O); O += 4; return V; }
		float F() { if (!Has(4)) return 0; const float V = F32(P + O); O += 4; return V; }
		FString Str() { const uint16 L = W16(); if (!Has(L)) return FString(); const FString S = Cp1252(P + O, L); O += L; return S; }
		void Obj(int16 Format, uint32& Form, int32& Alias)
		{
			if (Format == 1) { Form = W32(); Alias = int16(W16()); W16(); }
			else { W16(); Alias = int16(W16()); Form = W32(); }
			Form = G.Global(Plugin, Form);
		}
		void Scripts(int16 Version, int16 Format, TArray<FScriptRef>& Out)
		{
			const uint16 Count = W16();
			for (uint16 s = 0; s < Count && !bBad; ++s)
			{
				FScriptRef& R = Out.AddDefaulted_GetRef(); R.Name = Str(); if (Version >= 4) R.Status = U8();
				const uint16 Props = W16();
				for (uint16 k = 0; k < Props && !bBad; ++k)
				{
					FScriptProp& Pr = R.Props.AddDefaulted_GetRef(); Pr.Name = Str(); Pr.Type = U8(); if (Version >= 4) Pr.Status = U8();
					auto One = [&](uint8 T) { FScriptProp::FValue V;
						switch (T) { case 1: Obj(Format, V.Form, V.Alias); break; case 2: V.S = Str(); break; case 3: V.I = int32(W32()); break; case 4: V.F = F(); break; case 5: V.I = U8(); break; default: bBad = true; }
						Pr.Values.Add(V); };
					if (Pr.Type >= 11 && Pr.Type <= 15) { const uint32 C = W32(); for (uint32 i = 0; i < C && !bBad; ++i) One(Pr.Type - 10); }
					else One(Pr.Type);
				}
			}
		}
	};

	void ReadVmad(const FGameData& G, int32 Plugin, const FString& Sig, const uint8* P, int32 L, FRecordScripts& Out)
	{
		FRd R{G, Plugin, P, L};
		Out.Version = int16(R.W16()); Out.ObjFormat = int16(R.W16());
		R.Scripts(Out.Version, Out.ObjFormat, Out.Scripts);
		if (!R.bBad && R.O < L)
		{
			if (Sig == TEXT("QUST"))
			{
				Out.bFragments = true; R.U8(); const uint16 Count = R.W16(); Out.FragmentFile = R.Str();
				for (uint16 k = 0; k < Count && !R.bBad; ++k)
				{
					FFragment& F = Out.Fragments.AddDefaulted_GetRef(); F.Stage = R.W16(); R.W16(); F.Log = int32(R.W32()); F.Unknown = R.U8(); F.Script = R.Str(); F.Function = R.Str();
				}
				const uint16 Aliases = R.W16();
				for (uint16 a = 0; a < Aliases && !R.bBad; ++a)
				{
					FRecordScripts::FAliasScripts& A = Out.Aliases.AddDefaulted_GetRef(); R.Obj(Out.ObjFormat, A.Quest, A.Alias);
					A.Version = int16(R.W16()); A.ObjFormat = int16(R.W16()); R.Scripts(A.Version, A.ObjFormat, A.Scripts);
				}
			}
			else if (Sig == TEXT("SCEN") || Sig == TEXT("INFO") || Sig == TEXT("PACK"))
			{
				Out.bFragments = true; R.U8(); Out.FragFlags = R.U8(); Out.FragmentFile = R.Str();
				for (int32 b = 0; b < (Sig == TEXT("PACK") ? 3 : 2); ++b) if (Out.FragFlags & (1 << b)) { FFragment& F = Out.Fragments.AddDefaulted_GetRef(); F.Unknown = R.U8(); F.Script = R.Str(); F.Function = R.Str(); F.Log = b; }   // Log: 0 begin, 1 end, 2 package change
				if (Sig == TEXT("SCEN"))
				{
					const uint16 Count = R.W16();
					for (uint16 k = 0; k < Count && !R.bBad; ++k) { FFragment& F = Out.Fragments.AddDefaulted_GetRef(); F.Log = R.U8(); F.Phase = R.U8(); R.W16(); R.U8(); F.Unknown = R.U8(); F.Script = R.Str(); F.Function = R.Str(); }   // xEdit: phase flag (Log), phase index, unknowns
				}
			}
		}
		Out.bRead = !R.bBad; Out.bAll = !R.bBad && R.O == L;
	}

	FCondition ReadCond(const FGameData& G, int32 Pl, const uint8* P)   // CTDA, 32 bytes (as FLoader::Cond)
	{
		FCondition C;
		C.Op = P[0]; C.Value = F32(P + 4); C.ValueId = (C.Op & 4) ? G.Global(Pl, U32(P + 4)) : 0; C.Func = U16(P + 8);
		C.RawP1 = U32(P + 12); C.RawP2 = U32(P + 16); C.P1 = G.Global(Pl, C.RawP1); C.P2 = G.Global(Pl, C.RawP2);
		C.RunOn = U32(P + 20); C.Ref = G.Global(Pl, U32(P + 24)); C.P3 = int32(U32(P + 28));
		return C;
	}
	void CondSub(const FGameData& G, int32 Pl, const FString& S, const uint8* P, int32 L, TArray<FCondition>* C)
	{
		if (!C) return;
		if (S == TEXT("CTDA") && L >= 32) C->Add(ReadCond(G, Pl, P));
		else if ((S == TEXT("CIS1") || S == TEXT("CIS2")) && C->Num()) (S == TEXT("CIS1") ? C->Last().S1 : C->Last().S2) = ZStr(P, L);
	}
}

TArray<FCondition> GameFiles::Conditions(const FGameData& G, const FRecordInfo& R) { TArray<FCondition> C; ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { CondSub(G, R.Plugin, S, P, L, &C); }); return C; }
FCondition GameFiles::Condition(const FGameData& G, int32 Plugin, const uint8* P) { return ReadCond(G, Plugin, P); }

bool GameFiles::Faction(const FGameData& G, const FRecordInfo& R, FFaction& Out)   // FACT raw is file-relative
{
	if (R.Sig != TEXT("FACT")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DATA") && L >= 4) Out.Flags = U32(P);
		else if (S == TEXT("XNAM") && L >= 12) Out.Relations.Add({G.Global(R.Plugin, U32(P)), uint8(U32(P + 8))});
		else if (S == TEXT("JAIL") && L >= 4) Out.Jail = G.Global(R.Plugin, U32(P));
		else if (S == TEXT("STOL") && L >= 4) Out.Stolen = G.Global(R.Plugin, U32(P));
		else if (S == TEXT("CRVA") && L >= 12)
		{
			Out.bCrva = true; Out.bArrest = P[0] != 0; Out.bAttackOnSight = P[1] != 0;
			Out.Murder = U16(P + 2); Out.Assault = U16(P + 4); Out.Trespass = U16(P + 6); Out.Pickpocket = U16(P + 8);
			if (L >= 16) Out.StealMult = F32(P + 12);
			if (L >= 18) Out.Escape = U16(P + 16);
			if (L >= 20) Out.Werewolf = U16(P + 18);
		}
	});
	return true;
}

bool GameFiles::Quest(const FGameData& G, const FRecordInfo& R, FQuest& Q)
{
	if (R.Sig != TEXT("QUST")) return false;
	const int32 Pl = R.Plugin; auto Id = [&](const uint8* P) { return G.Global(Pl, U32(P)); };
	int32 Mode = 0; TArray<FCondition>* C = &Q.DialogueConds; int32 Al = -1;   // Mode: 0 head, 1 stages, 2 objectives, 3 aliases; Al: alias being read
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) { CondSub(G, Pl, S, P, L, C); return; }
		if (S == TEXT("INDX") && L >= 4) { FQuest::FStage& St = Q.Stages.AddDefaulted_GetRef(); St.Index = int16(U16(P)); St.Flags = P[2]; St.Unknown = int8(P[3]); Mode = 1; C = nullptr; return; }
		if (S == TEXT("QOBJ") && L >= 2) { FQuest::FObjective& O = Q.Objectives.AddDefaulted_GetRef(); O.Index = int16(U16(P)); Mode = 2; C = nullptr; return; }
		if ((S == TEXT("ALST") || S == TEXT("ALLS")) && L >= 4) { Al = Q.Aliases.Num(); FQuest::FAlias& A = Q.Aliases.AddDefaulted_GetRef(); A.bLocation = S == TEXT("ALLS"); A.Id = U32(P); Mode = 3; C = &A.Conds; return; }
		if (S == TEXT("ANAM") && L >= 4 && Mode != 3) { Q.NextAlias = int32(U32(P)); Mode = 3; C = nullptr; return; }
		if (Mode == 0)
		{
			if (S == TEXT("EDID")) Q.Edid = ZStr(P, L);
			else if (S == TEXT("VMAD")) ReadVmad(G, Pl, R.Sig, P, L, Q.Scripts);
			else if (S == TEXT("FULL")) Q.Name = G.Text(Pl, P, L);
			else if (S == TEXT("DNAM") && L >= 12) { Q.Flags = P[0]; Q.Flags2 = P[1]; Q.Priority = P[2]; Q.Unknown = P[3]; Q.Unknown2 = int32(U32(P + 4)); Q.Type = U32(P + 8); }
			else if (S == TEXT("ENAM") && L >= 4) Q.Event = FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(P), 4);
			else if (S == TEXT("QTGL") && L >= 4) Q.TextGlobals.Add(Id(P));
			else if (S == TEXT("FLTR")) Q.Filter = ZStr(P, L);
			else if (S == TEXT("NEXT")) C = &Q.EventConds;
		}
		else if (Mode == 1 && Q.Stages.Num())
		{
			FQuest::FStage& St = Q.Stages.Last();
			if (S == TEXT("QSDT") && L >= 1) { St.Logs.AddDefaulted_GetRef().Flags = P[0]; C = &St.Logs.Last().Conds; }
			else if (St.Logs.Num() && S == TEXT("CNAM")) St.Logs.Last().Text = G.Text(Pl, P, L);
			else if (St.Logs.Num() && S == TEXT("NAM0") && L >= 4) St.Logs.Last().Next = Id(P);
		}
		else if (Mode == 2 && Q.Objectives.Num())
		{
			FQuest::FObjective& O = Q.Objectives.Last();
			if (S == TEXT("FNAM") && L >= 4) O.Flags = int32(U32(P));
			else if (S == TEXT("NNAM")) O.Text = G.Text(Pl, P, L);
			else if (S == TEXT("QSTA") && L >= 8) { FQuest::FTarget& T = O.Targets.AddDefaulted_GetRef(); T.Alias = int32(U32(P)); T.Flags = int32(U32(P + 4)); C = &T.Conds; }
		}
		else if (Mode == 3 && Al >= 0)
		{
			FQuest::FAlias& A = Q.Aliases[Al];
			static const TSet<FString> Fills = {TEXT("ALFR"), TEXT("ALUA"), TEXT("ALCO"), TEXT("ALEQ"), TEXT("ALFL"), TEXT("KNAM"), TEXT("ALRT")};   // FormID fills
			static const TSet<FString> Raws = {TEXT("ALFA"), TEXT("ALNA"), TEXT("ALFE"), TEXT("ALCA"), TEXT("ALEA"), TEXT("ALFD"), TEXT("ALNT"), TEXT("ALCL")};
			if (S == TEXT("ALID")) A.Name = ZStr(P, L);
			else if (S == TEXT("FNAM") && L >= 4) A.Flags = U32(P);
			else if (S == TEXT("ALFI") && L >= 4) A.Forced = int32(U32(P));
			else if (Fills.Contains(S) && L >= 4) A.Fill.Add(S, Id(P));
			else if (Raws.Contains(S) && L >= 4) A.Fill.Add(S, U32(P));
			else if (S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) A.Keywords.Add(Id(P + o));
			else if (S == TEXT("CNTO") && L >= 8) A.Items.Add({Id(P), U32(P + 4)});
			else if (S == TEXT("SPOR") && L >= 4) A.Spectator = Id(P);
			else if (S == TEXT("OCOR") && L >= 4) A.Observe = Id(P);
			else if (S == TEXT("GWOR") && L >= 4) A.Guard = Id(P);
			else if (S == TEXT("ECOR") && L >= 4) A.Combat = Id(P);
			else if (S == TEXT("ALDN") && L >= 4) A.DisplayName = Id(P);
			else if (S == TEXT("VTCK") && L >= 4) A.VoiceTypes = Id(P);
			else if (S == TEXT("ALSP") && L >= 4) A.Spells.Add(Id(P));
			else if (S == TEXT("ALFC") && L >= 4) A.Factions.Add(Id(P));
			else if (S == TEXT("ALPC") && L >= 4) A.Packages.Add(Id(P));
			else if (S == TEXT("ALED")) { Al = -1; C = nullptr; }
		}
	});
	return true;
}

bool GameFiles::Idle(const FGameData& G, const FRecordInfo& R, FIdle& Out)   // IDLE raw is file-relative (IdsAt lists no IDLE field)
{
	if (R.Sig != TEXT("IDLE")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) CondSub(G, R.Plugin, S, P, L, &Out.Conds);
		else if (S == TEXT("EDID")) Out.Edid = ZStr(P, L);
		else if (S == TEXT("DNAM")) Out.Behavior = ZStr(P, L);
		else if (S == TEXT("ENAM")) Out.Event = ZStr(P, L);
		else if (S == TEXT("ANAM") && L >= 8) { Out.Parent = U32(P) ? G.Global(R.Plugin, U32(P)) : 0; Out.Prev = U32(P + 4) ? G.Global(R.Plugin, U32(P + 4)) : 0; }
		else if (S == TEXT("DATA") && L >= 6) { Out.LoopMin = P[0]; Out.LoopMax = P[1]; Out.Flags = P[2]; Out.Group = P[3]; Out.Replay = U16(P + 4); }
	});
	return true;
}

bool GameFiles::IdleMarker(const FRecordInfo& R, FIdleMarker& Out)
{
	if (R.Sig != TEXT("IDLM")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("IDLF") && L >= 1) Out.Flags = P[0];
		else if (S == TEXT("IDLT") && L >= 4) Out.Timer = F32(P);
		else if (S == TEXT("IDLA")) for (int32 o = 0; o + 4 <= L; o += 4) Out.Idles.Add(U32(P + o));   // load order already (IdsAt)
	});
	return true;
}

bool GameFiles::Perk(const FGameData& G, const FRecordInfo& R, FPerk& Out)   // PERK: header CTDA / DATA / NNAM, then PRKE ... PRKF sections (xEdit wbDefinitionsTES5.pas; UESP)
{
	if (R.Sig != TEXT("PERK")) return false;
	const int32 Pl = R.Plugin; FPerk::FEffect* E = nullptr; TArray<FCondition>* C = &Out.Conds;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) { CondSub(G, Pl, S, P, L, C); return; }
		if (S == TEXT("PRKE") && L >= 3) { E = &Out.Effects.AddDefaulted_GetRef(); E->Type = P[0]; E->Rank = P[1]; E->Priority = P[2]; C = nullptr; return; }
		if (!E) { if (S == TEXT("NNAM") && L >= 4) Out.Next = G.Global(Pl, U32(P)); return; }   // the header's DATA is the 5-byte header: not needed
		if (S == TEXT("DATA")) { if (E->Type == 2 && L >= 2) { E->Entry = P[0]; E->Func = P[1]; } else if (L >= 4) { E->Form = G.Global(Pl, U32(P)); if (L >= 6) E->Stage = U16(P + 4); } }
		else if (S == TEXT("PRKC") && L >= 1) { E->Tabs.Emplace(int8(P[0]), TArray<FCondition>()); C = &E->Tabs.Last().Value; }
		else if (S == TEXT("EPFT") && L >= 1) E->DataType = P[0];
		else if (S == TEXT("EPF3") && L >= 4) { E->ScriptFlags = U16(P); E->Fragment = U16(P + 2); }
		else if (S == TEXT("EPFD")) { if ((E->DataType == 1 || E->DataType == 2) && L >= 4) { E->F1 = F32(P); if (L >= 8) E->F2 = F32(P + 4); } else if (E->DataType >= 3 && E->DataType <= 5 && L >= 4) E->Spell = G.Global(Pl, U32(P)); else if (E->DataType == 6 && L >= 1) E->Text = FString(int32(strnlen(reinterpret_cast<const char*>(P), L)), reinterpret_cast<const ANSICHAR*>(P)); }   // 6 = string (xEdit)
		else if (S == TEXT("PRKF")) { E = nullptr; C = nullptr; }
	});
	return true;
}

bool GameFiles::Scene(const FGameData& G, const FRecordInfo& R, FGameScene& Sc)
{
	if (R.Sig != TEXT("SCEN")) return false;
	const int32 Pl = R.Plugin; auto Id = [&](const uint8* P) { return G.Global(Pl, U32(P)); };
	bool bPhase = false, bAction = false; int32 Snams = 0, Nexts = 0; TArray<FCondition>* C = nullptr;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) { CondSub(G, Pl, S, P, L, bPhase ? C : &Sc.Conds); return; }
		if (S == TEXT("HNAM")) { bPhase = !bPhase; if (bPhase) { Sc.Phases.AddDefaulted(); C = &Sc.Phases.Last().Start; Nexts = 0; } else C = nullptr; return; }
		if (bPhase)
		{
			FGameScene::FPhase& Ph = Sc.Phases.Last();
			if (S == TEXT("NAM0")) Ph.Name = ZStr(P, L);
			else if (S == TEXT("NEXT")) C = ++Nexts == 1 ? &Ph.Done : nullptr;
			else if (S == TEXT("WNAM") && L >= 4) Ph.Width = U32(P);
			return;
		}
		if (S == TEXT("ANAM")) { if (L >= 2) { Sc.Actions.AddDefaulted_GetRef().Type = U16(P); bAction = true; Snams = 0; } else bAction = false; return; }
		if (bAction)
		{
			FGameScene::FAction& Ac = Sc.Actions.Last();
			if (S == TEXT("NAM0")) Ac.Name = ZStr(P, L);
			else if (S == TEXT("ALID") && L >= 4) Ac.Alias = int32(U32(P));
			else if (S == TEXT("INAM") && L >= 4) Ac.Index = U32(P);
			else if (S == TEXT("FNAM") && L >= 4) { Ac.Flags = U32(P); Ac.Has |= 128; }
			else if (S == TEXT("SNAM") && L >= 4) { if (Snams++ == 0) Ac.Start = U32(P); else { Ac.Timer = F32(P); Ac.Has |= 64; } }
			else if (S == TEXT("ENAM") && L >= 4) Ac.End = U32(P);
			else if (S == TEXT("DATA") && L >= 4) { Ac.Topic = Id(P); Ac.Has |= 1; }
			else if (S == TEXT("HTID") && L >= 4) { Ac.HeadTrack = int32(U32(P)); Ac.Has |= 2; }
			else if (S == TEXT("DMAX") && L >= 4) { Ac.Max = F32(P); Ac.Has |= 4; }
			else if (S == TEXT("DMIN") && L >= 4) { Ac.Min = F32(P); Ac.Has |= 8; }
			else if (S == TEXT("DEMO") && L >= 4) { Ac.Emotion = U32(P); Ac.Has |= 16; }
			else if (S == TEXT("DEVA") && L >= 4) { Ac.EmotionValue = U32(P); Ac.Has |= 32; }
			else if (S == TEXT("PNAM")) for (int32 o = 0; o + 4 <= L; o += 4) Ac.Packages.Add(Id(P + o));
			return;
		}
		if (S == TEXT("EDID")) Sc.Edid = ZStr(P, L);
		else if (S == TEXT("VMAD")) ReadVmad(G, Pl, R.Sig, P, L, Sc.Scripts);
		else if (S == TEXT("FNAM") && L >= 4) Sc.Flags = U32(P);
		else if (S == TEXT("ALID") && L >= 4) Sc.Actors.AddDefaulted_GetRef().Alias = U32(P);
		else if (S == TEXT("LNAM") && L >= 4 && Sc.Actors.Num()) { Sc.Actors.Last().Flags = U32(P); Sc.Actors.Last().Has |= 1; }
		else if (S == TEXT("DNAM") && L >= 4 && Sc.Actors.Num()) { Sc.Actors.Last().Behavior = U32(P); Sc.Actors.Last().Has |= 2; }
		else if (S == TEXT("PNAM") && L >= 4) Sc.Quest = Id(P);
		else if (S == TEXT("INAM") && L >= 4) Sc.MaxAction = U32(P);
		else if (S == TEXT("VNAM") && L >= 16) { for (int32 k = 0; k < 4; ++k) Sc.Behavior[k] = U32(P + 4 * k); Sc.bBehavior = true; }
	});
	return true;
}

bool GameFiles::Topic(const FGameData& G, const FRecordInfo& R, FTopic& T)
{
	if (R.Sig != TEXT("DIAL")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("EDID")) T.Edid = ZStr(P, L);
		else if (S == TEXT("FULL")) T.Name = G.Text(R.Plugin, P, L);
		else if (S == TEXT("PNAM") && L >= 4) T.Priority = F32(P);
		else if (S == TEXT("BNAM") && L >= 4) T.Branch = G.Global(R.Plugin, U32(P));
		else if (S == TEXT("QNAM") && L >= 4) T.Quest = G.Global(R.Plugin, U32(P));
		else if (S == TEXT("DATA") && L >= 4) { T.Unknown = P[0]; T.Tab = P[1]; T.Subtype = P[2]; }
		else if (S == TEXT("SNAM") && L >= 4) T.Sub = FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(P), 4);
		else if (S == TEXT("TIFC") && L >= 4) T.Count = U32(P);
	});
	return true;
}

bool GameFiles::Info(const FGameData& G, const FRecordInfo& R, FInfo& I)
{
	if (R.Sig != TEXT("INFO")) return false;
	const int32 Pl = R.Plugin; auto Id = [&](const uint8* P) { return G.Global(Pl, U32(P)); };
	I.Topic = R.World; int32 Re = -1;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) { CondSub(G, Pl, S, P, L, &I.Conds); Re = -1; return; }
		if (S == TEXT("TRDT") && L >= 24)
		{
			Re = I.Responses.Num(); FInfo::FResponse& X = I.Responses.AddDefaulted_GetRef();
			X.Emotion = U32(P); X.EmotionValue = U32(P + 4); X.Unknown = int32(U32(P + 8)); X.Id = P[12]; X.Sound = Id(P + 16); X.UseAnim = P[20];
			return;
		}
		if (Re >= 0)
		{
			FInfo::FResponse& X = I.Responses[Re];
			if (S == TEXT("NAM1")) { X.Text = G.Text(Pl, P, L); return; }
			if (S == TEXT("NAM2")) { X.Notes = Cp1252(P, L); return; }
			if (S == TEXT("NAM3")) { X.Edits = Cp1252(P, L); return; }
			if (S == TEXT("SNAM") && L >= 4) { X.Speaker = Id(P); return; }
			if (S == TEXT("LNAM") && L >= 4) { X.Listener = Id(P); return; }
		}
		if (S == TEXT("EDID")) I.Edid = ZStr(P, L);
		else if (S == TEXT("VMAD")) ReadVmad(G, Pl, R.Sig, P, L, I.Scripts);
		else if (S == TEXT("ENAM") && L >= 4) { I.Flags = U16(P); I.Reset = U16(P + 2); I.bEnam = true; }
		else if (S == TEXT("DATA") && L >= 4) I.Flags = U16(P + 2);
		else if (S == TEXT("PNAM") && L >= 4) I.Previous = Id(P);
		else if (S == TEXT("CNAM") && L >= 1) { I.Favor = P[0]; I.bFavor = true; }
		else if (S == TEXT("TCLT") && L >= 4) I.Follow.Add(Id(P));
		else if (S == TEXT("DNAM") && L >= 4) I.Shared = Id(P);
		else if (S == TEXT("RNAM")) I.Prompt = G.Text(Pl, P, L);
		else if (S == TEXT("ANAM") && L >= 4) I.Speaker = Id(P);
		else if (S == TEXT("TWAT") && L >= 4) I.WalkAway = Id(P);
		else if (S == TEXT("ONAM") && L >= 4) I.Output = Id(P);
	});
	return true;
}

bool GameFiles::SmNode(const FGameData& G, const FRecordInfo& R, FSmNode& N)   // story-manager node (OpenSky formats/story-manager.md)
{
	if (R.Sig != TEXT("SMBN") && R.Sig != TEXT("SMQN") && R.Sig != TEXT("SMEN")) return false;
	const int32 Pl = R.Plugin; auto Id = [&](const uint8* P) { return G.Global(Pl, U32(P)); };
	N.Sig = R.Sig; N.Edid = R.Edid;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("CTDA") || S == TEXT("CIS1") || S == TEXT("CIS2")) { CondSub(G, Pl, S, P, L, &N.Conds); return; }
		if (S == TEXT("PNAM") && L >= 4) N.Parent = Id(P);
		else if (S == TEXT("SNAM") && L >= 4) N.Prev = Id(P);
		else if (S == TEXT("DNAM") && L >= 4) N.Flags = U32(P);
		else if (S == TEXT("XNAM") && L >= 4) N.MaxRun = U32(P);
		else if (S == TEXT("MNAM") && L >= 4) N.NumRun = U32(P);
		else if (S == TEXT("ENAM") && L >= 4) N.Event = FString::ConstructFromPtrSize(reinterpret_cast<const ANSICHAR*>(P), 4);
		else if (S == TEXT("NNAM") && L >= 4) N.Quests.AddDefaulted_GetRef().Quest = Id(P);
		else if (S == TEXT("FNAM") && L >= 4 && N.Quests.Num()) N.Quests.Last().FullDay = U32(P);
		else if (S == TEXT("RNAM") && L >= 4 && N.Quests.Num()) N.Quests.Last().ResetHours = F32(P);   // unproven: xEdit shows RNAM "Hours until reset" with scale 1/24, so the raw unit may not be hours
	});
	return true;
}

bool GameFiles::RecordScripts(const FGameData& G, const FRecordInfo& R, FRecordScripts& Out)
{
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("VMAD")) ReadVmad(G, R.Plugin, R.Sig, P, L, Out); });
	return Out.Scripts.Num() > 0;
}

bool GameFiles::RefScripts(const FGameData& G, const FRef& R, FRecordScripts& Out)
{
	if (R.Vmad.IsEmpty()) return false;
	ReadVmad(G, R.Plugin, TEXT("REFR"), R.Vmad.GetData(), R.Vmad.Num(), Out);
	return Out.Scripts.Num() > 0;
}
