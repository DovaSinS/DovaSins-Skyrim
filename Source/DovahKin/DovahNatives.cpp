// The engine commands (Papyrus natives) the game's scripts call: one table, used by the script runner (FQuestRun / FPapVM) and by
// the Blueprints made from scripts (UDovahNatives, DovahNatives.h, whose bodies call PapNatives::Call). What each one does: the
// Creation Kit wiki page of that function (ck.uesp.net). A native not in the table is a stub: logged once, returns None, counted
// in VM.Missing. Entries marked World hand the call to DovahWorld's QuestNative (the world back end) unchanged.
#include "DovahNatives.h"
#include "DovahWorld.h"
#include "DovahScriptHost.h"
#include "Misc/ScopeExit.h"
void MusicCleared(uint32 Location);   // DovahFx.cpp (declared in DovahWorldParts.h, not included here)

DEFINE_LOG_CATEGORY_STATIC(LogPapNatives, Log, All);

namespace PapNatives
{
FQuestRun* Current = nullptr;

static FPapVal Arg(const TArray<FPapVal>& A, int32 k) { return A.IsValidIndex(k) ? A[k] : FPapVal(); }
static float Interval(const TArray<FPapVal>& A) { const float F = Arg(A, 0).AsFloat(); return FMath::IsFinite(F) && F > 0 ? F : 0.f; }   // a timer interval: non-finite or negative = 0 (OpenSky papyrus-timers.md)
#define NATIVE [](FQuestRun& R, const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait) -> bool

static bool World(FQuestRun& R, const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait)
{
	FPapObj Real = Self; if (Self.Alias >= 0 && Name.StartsWith(TEXT("objectreference."))) Real = FPapObj{R.RefOf(Self), -1};   // ponytail: alias functions are the pex's own (TryToMoveTo calls GetReference first)
	return R.World && R.World(Name, Real, Args, Ret, Wait);
}

// ---- Script-side state helpers (2026-11-07): what a script sets is kept in FQuestRun::State by object and name; what it asks
// for the first time comes from the record (NPC_, FACT, RELA, XLOC ...). Rules per command: the CK wiki page named in its comment
// (ck.uesp.net). unchecked = not yet tested against real Skyrim (devbench).
static FPapVal St(FQuestRun& R, const FPapObj& O, const TCHAR* K) { if (const TMap<FString, FPapVal>* M = R.State.Find(O)) if (const FPapVal* V = M->Find(K)) return *V; return FPapVal(); }
static void SetSt(FQuestRun& R, const FPapObj& O, const TCHAR* K, const FPapVal& V) { R.State.FindOrAdd(O).Add(K, V); }
static bool Flag(FQuestRun& R, const FPapObj& O, const TCHAR* K, bool Def = false) { const FPapVal V = St(R, O, K); return V.T == FPapVal::None ? Def : V.Truth(); }
static FPapObj Obj(uint32 Form) { return FPapObj{Form, -1}; }
static FPapObj RefObj(FQuestRun& R, const FPapObj& O) { return Obj(R.RefOf(O)); }   // an alias as its ref
static const FRecordInfo* Rec(FQuestRun& R, uint32 F) { return R.G ? R.G->Records.Find(F) : nullptr; }
static FString Sig(FQuestRun& R, uint32 F) { const FRecordInfo* I = Rec(R, F); return I ? I->Sig : FString(); }
static FString Game_Edid(FQuestRun& R, uint32 F) { const FRecordInfo* I = Rec(R, F); return I && !I->Edid.IsEmpty() ? I->Edid : FString::Printf(TEXT("%08X"), F); }
static uint32 BaseOf(FQuestRun& R, uint32 Ref) { if (Ref == R.Player) return 7u; const FRef* X = R.Ref(Ref); return X ? X->Base : 0u; }
static FActorRec Npc(FQuestRun& R, uint32 Ref) { FActorRec A; if (const FRecordInfo* B = Rec(R, BaseOf(R, Ref))) GameFiles::ActorRec(*B, A); return A; }   // the actor's base NPC_ (ponytail: templates not followed)
static bool LoadOrderIds(const FString& S) { return GameFiles::ActorSig(S) || S == TEXT("LIGH") || S == TEXT("LTEX") || S == TEXT("TXST") || S == TEXT("CELL") || S == TEXT("WRLD") || S == TEXT("ADDN") || S == TEXT("GRAS") || S == TEXT("LGTM") || S == TEXT("LCTN"); }   // FRecordInfo::Raw: whose FormIDs are load order already
static TArray<uint32> Ids(FQuestRun& R, uint32 Form, const TCHAR* Sub, int32 Stride = 4, int32 At = 0)   // the FormID At bytes into each Stride of that subrecord (KWDA lists, SPLO / PRKR one each), load order
{
	TArray<uint32> L; const FRecordInfo* I = Rec(R, Form); if (!I) return L;
	const bool bLo = LoadOrderIds(I->Sig);
	GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 Len) { if (S != Sub) return; for (int32 o = At; o + 4 <= Len; o += Stride) { uint32 V; FMemory::Memcpy(&V, P + o, 4); L.Add(bLo ? V : R.G->Global(I->Plugin, V)); } });
	return L;
}
static uint32 Id1(FQuestRun& R, uint32 Form, const TCHAR* Sub) { const TArray<uint32> L = Ids(R, Form, Sub); return L.Num() ? L[0] : 0u; }
static FString Str1(FQuestRun& R, uint32 Form, const TCHAR* Sub) { FString O; if (const FRecordInfo* I = Rec(R, Form)) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub && O.IsEmpty() && L > 0) O = UTF8_TO_TCHAR((const char*)P); }); return O; }
static TArray<uint8> SubBytes(FQuestRun& R, uint32 Form, const TCHAR* Sub) { TArray<uint8> O; if (const FRecordInfo* I = Rec(R, Form)) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub && O.IsEmpty() && L > 0) O.Append(P, L); }); return O; }   // the first such subrecord's bytes
template<class T> static T Rd(const TArray<uint8>& B, int32 Off, T Def = T()) { if (Off >= 0 && B.Num() >= Off + int32(sizeof(T))) FMemory::Memcpy(&Def, B.GetData() + Off, sizeof(T)); return Def; }   // a field Off bytes in; too short: Def
static bool HasKeyword(FQuestRun& R, uint32 Form, uint32 Kw) { if (!Kw) return false; if (const FRef* X = R.Ref(Form)) Form = X->Base; if (Form == R.Player) Form = 7u; return Ids(R, Form, TEXT("KWDA")).Contains(Kw); }   // Form Script HasKeyword: the base's KWDA (a ref: its base's)
static const TCHAR* SkillNames[18] = {TEXT("onehanded"), TEXT("twohanded"), TEXT("marksman"), TEXT("block"), TEXT("smithing"), TEXT("heavyarmor"), TEXT("lightarmor"), TEXT("pickpocket"), TEXT("lockpicking"), TEXT("sneak"), TEXT("alchemy"), TEXT("speechcraft"), TEXT("alteration"), TEXT("conjuration"), TEXT("destruction"), TEXT("illusion"), TEXT("restoration"), TEXT("enchanting")};   // NPC_ DNAM order (UESP); Papyrus actor value names (CK wiki "Actor Value List")
static TMap<uint32, int32>& Facs(FQuestRun& R, uint32 Ref) { if (TMap<uint32, int32>* M = R.Factions.Find(Ref)) return *M; TMap<uint32, int32>& M = R.Factions.Add(Ref); for (const TPair<uint32, int8>& F : Npc(R, Ref).Factions) M.Add(F.Key, F.Value); return M; }   // NPC_ SNAM
static uint32 TplPart(FQuestRun& R, uint32 Ref, uint32 FActorLooks::* Part);   // below BaseAV
static bool HasForm(FQuestRun& R, uint32 Ref, uint32 F)   // a spell / perk / shout / word the actor has: scripts' adds and removes over the Use Spell List template's SPLO and PRKR (+ the traits race's SPLO)
{
	if (const TMap<uint32, int8>* M = R.Has.Find(Ref)) if (const int8* V = M->Find(F)) return *V > 0;
	const uint32 Sp = TplPart(R, Ref, &FActorLooks::Spells);
	FActorRec N; if (const FRecordInfo* Sb = Rec(R, Sp)) GameFiles::ActorRec(*Sb, N); if (N.Spells.Contains(F)) return true;
	FActorRec T; if (const FRecordInfo* Tb = Rec(R, TplPart(R, Ref, &FActorLooks::Traits))) GameFiles::ActorRec(*Tb, T);
	FActorRec Race; if (const FRecordInfo* Rr = Rec(R, T.Race)) GameFiles::ActorRec(*Rr, Race); if (Race.Spells.Contains(F)) return true;
	return Ids(R, Sp, TEXT("PRKR"), 8).Contains(F);
}
static int32 RelRank(FQuestRun& R, uint32 A, uint32 B)   // Papyrus rank 4 Lover .. 0 Acquaintance .. -4 Archnemesis = 4 - RELA rank; both ways; none: 0
{
	if (R.Rel.IsEmpty() && R.G) { R.Rel.Add(0, 0); for (const TPair<uint32, FRecordInfo>& It : R.G->Records) if (It.Value.Sig == TEXT("RELA")) { FRelation X; if (GameFiles::Relation(It.Value, X) && X.Rank >= 0) { R.Rel.FindOrAdd(uint64(X.Parent) << 32 | X.Child) = 4 - X.Rank; R.Rel.FindOrAdd(uint64(X.Child) << 32 | X.Parent) = 4 - X.Rank; } } }
	return R.Rel.FindRef(uint64(A) << 32 | B);
}
static bool Assoc(FQuestRun& R, uint32 A, uint32 B, int32 How, uint32 Type)   // How 0: a RELA of that ASTP (0 any) either way; 1: one whose ASTP DATA has flag 1 Family Association (proven: xEdit wbDefinitionsTES5.pas ASTP); 2: that, with A the RELA parent
{
	const uint32 Ba = BaseOf(R, A), Bb = BaseOf(R, B); if (!R.G || !Ba || !Bb) return false;
	for (const TPair<uint32, FRecordInfo>& It : R.G->Records) if (It.Value.Sig == TEXT("RELA"))   // ponytail: one pass over every record per call (a handful of call sites)
	{
		FRelation X; if (!GameFiles::Relation(It.Value, X) || !((X.Parent == Ba && X.Child == Bb) || (How != 2 && X.Parent == Bb && X.Child == Ba))) continue;
		if (How == 0 ? (!Type || X.Assoc == Type) : (X.Assoc && (Rd<uint32>(SubBytes(R, X.Assoc, TEXT("DATA")), 0) & 1))) return true;
	}
	return false;
}
static int32 FacReaction(FQuestRun& R, uint32 A, uint32 B)   // FACT XNAM: faction, modifier, combat reaction 0 neutral 1 enemy 2 ally 3 friend (UESP); scripts' SetEnemy / SetAlly over it
{
	if (const int32* V = R.FacRel.Find(uint64(A) << 32 | B)) return *V;
	int32 Out = 0; if (const FRecordInfo* I = Rec(R, A)) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XNAM") && L >= 12) { uint32 F, C; FMemory::Memcpy(&F, P, 4); FMemory::Memcpy(&C, P + 8, 4); if (R.G->Global(I->Plugin, F) == B) Out = int32(C); } });
	return Out;
}
static uint32 LocationOf(FQuestRun& R, uint32 Ref)   // the ref's cell's location (CELL XLCN), else its world's (WRLD XLCN); made refs: their cell's
{
	const FRef* X = R.Ref(Ref); if (!X) return 0;
	if (const uint32 L = Id1(R, X->Cell, TEXT("XLCN"))) return L;
	const FRecordInfo* C = Rec(R, X->Cell); return C ? Id1(R, C->World, TEXT("XLCN")) : 0u;
}
static bool LocationIsChild(FQuestRun& R, uint32 Parent, uint32 Loc) { for (int32 d = 0; Loc && d < 32; ++d) { Loc = Id1(R, Loc, TEXT("PNAM")); if (Loc == Parent) return true; } return false; }   // LCTN PNAM chain
static FString TextOf(FQuestRun& R, uint32 F, const TCHAR* Sub) { FString O; if (const FRecordInfo* I = Rec(R, F)) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub && O.IsEmpty() && L > 0) O = R.G->Text(I->Plugin, P, L); }); return O; }   // a text field, string tables read (localized plugins)
static uint32 Gmst(FQuestRun& R, const FString& Name);
// A script change to the player's items / spells shows a HUD notice: "Name (12) added" (count only past 1), the word from the GMST; an NPC: nothing
// (OpenSky inventory-state.md; the line layout is OpenSky's). Knob DK_ITEM_NOTICE=0: none.
static void ItemNotice(FQuestRun& R, uint32 Who, uint32 Form, int32 N, const TCHAR* Setting, const TCHAR* Def, bool bSilent)
{
	static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_ITEM_NOTICE")) != TEXT("0");
	if (!bOn || bSilent || !Form || Who != R.Player) return;
	const FString Nm = TextOf(R, Form, TEXT("FULL")); if (Nm.IsEmpty()) return;   // nameless forms (tokens, hidden spells) say nothing
	FString W = TextOf(R, Gmst(R, Setting), TEXT("DATA")); if (W.IsEmpty()) W = Def;
	FQuestRun::FHudMsg M; M.Text = N > 1 ? FString::Printf(TEXT("%s (%d) %s"), *Nm, N, *W) : Nm + TEXT(" ") + W; R.HudMsgs.Add(M);
}
static uint32 Gmst(FQuestRun& R, const FString& Name) { static TMap<FString, uint32> By; if (By.IsEmpty() && R.G) for (const TPair<uint32, FRecordInfo>& It : R.G->Records) if (It.Value.Sig == TEXT("GMST")) By.Add(It.Value.Edid.ToLower(), It.Key); return By.FindRef(Name.ToLower()); }
static uint32 Place(FQuestRun& R, uint32 At, uint32 Base, bool bDisabled)   // PlaceAtMe: a made ref at that ref's spot (FormIDs FF000000 up, as the game's); the world draws it on its next look (unchecked)
{
	const FRef* X = R.Ref(At); if (!X || !Base) return 0;
	FRef M = *X; M.Form = 0xFF000000u + uint32(R.Made.Num()); M.FileForm = M.Form; M.Base = Base; M.Vmad.Reset(); M.Links.Reset(); M.RefTypes.Reset(); M.Parent = 0; M.Horse = 0; M.Flags = bDisabled ? 0x800 : 0;
	R.Made.Add(M.Form, M); if (bDisabled) SetSt(R, Obj(M.Form), TEXT("disabled"), FPapVal::Of(true));
	return M.Form;
}
static uint32 ActiveEffectsOn(FQuestRun& R, uint32 Target, TFunctionRef<bool(const FPapObj&, const FQuestRun::FEffect&)> Fn) { uint32 N = 0; for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects) if (E.Value.Target == Target && Fn(E.Key, E.Value)) ++N; return N; }
static bool Hostile(FQuestRun& R, uint32 Spell) { FSpell S; const FRecordInfo* I = Rec(R, Spell); if (!I || !GameFiles::Spell(*I, S)) return false; for (const FSpell::FEffect& E : S.Effects) { FMagicEffect M; if (const FRecordInfo* Mi = Rec(R, E.Mgef)) if (GameFiles::MagicEffect(*Mi, M) && (M.Flags & 1)) return true; } return false; }   // MGEF DATA flag 1 Hostile (UESP)
static void Wear(FQuestRun& R, const FPapObj& Self, uint32 Item, bool bOn)   // the equipped marks alone (a baseline outfit is worn this way: no events)
{
	SetSt(R, Self, *FString::Printf(TEXT("eq:%08X"), Item), FPapVal::Of(bOn));
	const FString S = Sig(R, Item);
	if (S == TEXT("WEAP")) SetSt(R, Self, TEXT("eq_weapon_r"), FPapVal::Of(bOn ? Obj(Item) : FPapObj()));
	else if (S == TEXT("ARMO")) { FActorRec A; if (const FRecordInfo* I = Rec(R, Item)) GameFiles::ActorRec(*I, A); if (A.Slots & (1u << 9)) SetSt(R, Self, TEXT("eq_shield"), FPapVal::Of(bOn ? Obj(Item) : FPapObj())); }   // biped slot 39 = bit 9 (UESP)
}
static void Equip(FQuestRun& R, const FPapObj& Self, uint32 Item, bool bOn)   // Actor Script EquipItem / UnequipItem: kept by item; a weapon fills the right hand, a shield the shield slot; OnObjectEquipped to the actor, OnEquipped to the item's scripts (unchecked: slots, two hands)
{
	if (!Item) return;
	auto Slots = [&](uint32 F) { FActorRec A; if (const FRecordInfo* I = Rec(R, F); I && I->Sig == TEXT("ARMO")) GameFiles::ActorRec(*I, A); return A.Slots; };
	if (bOn)   // a new item takes off everything that overlaps it: body slots, or the right hand for a weapon (OpenSky inventory-state.md "Equipping")
	{
		const uint32 Mine = Slots(Item); const bool bWeap = Sig(R, Item) == TEXT("WEAP"); TArray<uint32> Off;
		if (const TMap<FString, FPapVal>* M = R.State.Find(Self)) for (const TPair<FString, FPapVal>& P : *M) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth())
			if (const uint32 O = FParse::HexNumber(*P.Key.Mid(3)); O != Item && ((Mine & Slots(O)) || (bWeap && Sig(R, O) == TEXT("WEAP")))) Off.Add(O);
		for (uint32 O : Off) Equip(R, Self, O, false);
	}
	Wear(R, Self, Item, bOn);
	R.Event(Self, bOn ? TEXT("OnObjectEquipped") : TEXT("OnObjectUnequipped"), {FPapVal::Of(Obj(Item)), FPapVal()});
	R.Event(Obj(Item), bOn ? TEXT("OnEquipped") : TEXT("OnUnequipped"), {FPapVal::Of(Self)});
}
static void Combat(FQuestRun& R, const FPapObj& Self, uint32 Target, int32 State)   // combat state 0 none 1 combat 2 searching (Actor Script GetCombatState); OnCombatStateChanged on change
{
	const int32 Was = St(R, Self, TEXT("combat")).AsInt();
	SetSt(R, Self, TEXT("combat"), FPapVal::Of(State)); SetSt(R, Self, TEXT("combat_target"), FPapVal::Of(State ? Obj(Target) : FPapObj()));
	if (Was != State) R.Event(Self, TEXT("OnCombatStateChanged"), {FPapVal::Of(Obj(Target)), FPapVal::Of(State)});
}
static void SoulTrapOnDeath(FQuestRun& R, uint32 Victim);   // below (soul trap)
static float AvMax(FQuestRun& R, uint32 Ref, int32 i);   // below (actor value store)
static void Kill(FQuestRun& R, const FPapObj& Self, uint32 Killer, bool bSilent)   // Actor Script Kill: health emptied, then OnDying, OnDeath; KillSilent fires them too, only the story KILL event is skipped (none is sent yet) (OpenSky papyrus-actor-natives.md); the world lays the body down (actor.kill)
{
	if (Flag(R, Self, TEXT("dead"))) return;
	SetSt(R, Self, TEXT("dead"), FPapVal::Of(true)); SetSt(R, Self, TEXT("killer"), FPapVal::Of(Obj(Killer)));
	if (const uint32 Me = R.RefOf(Self)) R.AvMods.FindOrAdd(Me).FindOrAdd(24).Damage = -AvMax(R, Me, 24);   // so GetActorValue("Health") and IsDead never disagree
	SoulTrapOnDeath(R, R.RefOf(Self));
	Combat(R, Self, 0, 0);
	(void)bSilent; R.Event(Self, TEXT("OnDying"), {FPapVal::Of(Obj(Killer))}); R.Event(Self, TEXT("OnDeath"), {FPapVal::Of(Obj(Killer))});
}
static void Told(const FString& What) { static TSet<FString> T; if (!T.Contains(What)) { T.Add(What); UE_LOG(LogPapNatives, Display, TEXT("natives: %s"), *What); } }   // once per message
static void WorldOr(FQuestRun& R, const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait, const TCHAR* Why) { if (!World(R, Name, Self, Args, Ret, Wait)) Told(Name + TEXT(": no-op (") + Why + TEXT(")")); }   // the world's job when it has one (DovahQuests QuestNative), else logged once

// ---- Actor values: one table, one store (OpenSky actor-value-names.md, actor-value-store.md, actor-values.md) ----
// Index <-> name: name table taken from xEdit wbDefinitionsTES5.pas gdActorValueEnum (MPL-2.0), as is (its "Unknown NN"
// kept, so no index moves). A condition's index and a script's name both land here.
static const TCHAR* AvNames[164] = {
	TEXT("Aggression"), TEXT("Confidence"), TEXT("Energy"), TEXT("Morality"), TEXT("Mood"), TEXT("Assistance"), TEXT("One-Handed"), TEXT("Two-Handed"), TEXT("Archery"), TEXT("Block"),
	TEXT("Smithing"), TEXT("Heavy Armor"), TEXT("Light Armor"), TEXT("Pickpocket"), TEXT("Lockpicking"), TEXT("Sneak"), TEXT("Alchemy"), TEXT("Speech"), TEXT("Alteration"), TEXT("Conjuration"),
	TEXT("Destruction"), TEXT("Illusion"), TEXT("Restoration"), TEXT("Enchanting"), TEXT("Health"), TEXT("Magicka"), TEXT("Stamina"), TEXT("Heal Rate"), TEXT("Magicka Rate"), TEXT("Stamina Rate"),
	TEXT("Speed Mult"), TEXT("Inventory Weight"), TEXT("Carry Weight"), TEXT("Critical Chance"), TEXT("Melee Damage"), TEXT("Unarmed Damage"), TEXT("Mass"), TEXT("Voice Points"), TEXT("Voice Rate"), TEXT("Damage Resist"),
	TEXT("Poison Resist"), TEXT("Resist Fire"), TEXT("Resist Shock"), TEXT("Resist Frost"), TEXT("Resist Magic"), TEXT("Resist Disease"), TEXT("Unknown 46"), TEXT("Unknown 47"), TEXT("Unknown 48"), TEXT("Unknown 49"),
	TEXT("Unknown 50"), TEXT("Unknown 51"), TEXT("Unknown 52"), TEXT("Paralysis"), TEXT("Invisibility"), TEXT("Night Eye"), TEXT("Detect Life Range"), TEXT("Water Breathing"), TEXT("Water Walking"), TEXT("Unknown 59"),
	TEXT("Fame"), TEXT("Infamy"), TEXT("Jumping Bonus"), TEXT("Ward Power"), TEXT("Right Item Charge"), TEXT("Armor Perks"), TEXT("Shield Perks"), TEXT("Ward Deflection"), TEXT("Variable01"), TEXT("Variable02"),
	TEXT("Variable03"), TEXT("Variable04"), TEXT("Variable05"), TEXT("Variable06"), TEXT("Variable07"), TEXT("Variable08"), TEXT("Variable09"), TEXT("Variable10"), TEXT("Bow Speed Bonus"), TEXT("Favor Active"),
	TEXT("Favors Per Day"), TEXT("Favors Per Day Timer"), TEXT("Left Item Charge"), TEXT("Absorb Chance"), TEXT("Blindness"), TEXT("Weapon Speed Mult"), TEXT("Shout Recovery Mult"), TEXT("Bow Stagger Bonus"), TEXT("Telekinesis"), TEXT("Favor Points Bonus"),
	TEXT("Last Bribed Intimidated"), TEXT("Last Flattered"), TEXT("Movement Noise Mult"), TEXT("Bypass Vendor Stolen Check"), TEXT("Bypass Vendor Keyword Check"), TEXT("Waiting For Player"), TEXT("One-Handed Modifier"), TEXT("Two-Handed Modifier"), TEXT("Marksman Modifier"), TEXT("Block Modifier"),
	TEXT("Smithing Modifier"), TEXT("Heavy Armor Modifier"), TEXT("Light Armor Modifier"), TEXT("Pickpocket Modifier"), TEXT("Lockpicking Modifier"), TEXT("Sneaking Modifier"), TEXT("Alchemy Modifier"), TEXT("Speechcraft Modifier"), TEXT("Alteration Modifier"), TEXT("Conjuration Modifier"),
	TEXT("Destruction Modifier"), TEXT("Illusion Modifier"), TEXT("Restoration Modifier"), TEXT("Enchanting Modifier"), TEXT("One-Handed Skill Advance"), TEXT("Two-Handed Skill Advance"), TEXT("Marksman Skill Advance"), TEXT("Block Skill Advance"), TEXT("Smithing Skill Advance"), TEXT("Heavy Armor Skill Advance"),
	TEXT("Light Armor Skill Advance"), TEXT("Pickpocket Skill Advance"), TEXT("Lockpicking Skill Advance"), TEXT("Sneaking Skill Advance"), TEXT("Alchemy Skill Advance"), TEXT("Speechcraft Skill Advance"), TEXT("Alteration Skill Advance"), TEXT("Conjuration Skill Advance"), TEXT("Destruction Skill Advance"), TEXT("Illusion Skill Advance"),
	TEXT("Restoration Skill Advance"), TEXT("Enchanting Skill Advance"), TEXT("Left Weapon Speed Multiply"), TEXT("Dragon Souls"), TEXT("Combat Health Regen Multiply"), TEXT("One-Handed Power Modifier"), TEXT("Two-Handed Power Modifier"), TEXT("Marksman Power Modifier"), TEXT("Block Power Modifier"), TEXT("Smithing Power Modifier"),
	TEXT("Heavy Armor Power Modifier"), TEXT("Light Armor Power Modifier"), TEXT("Pickpocket Power Modifier"), TEXT("Lockpicking Power Modifier"), TEXT("Sneaking Power Modifier"), TEXT("Alchemy Power Modifier"), TEXT("Speechcraft Power Modifier"), TEXT("Alteration Power Modifier"), TEXT("Conjuration Power Modifier"), TEXT("Destruction Power Modifier"),
	TEXT("Illusion Power Modifier"), TEXT("Restoration Power Modifier"), TEXT("Enchanting Power Modifier"), TEXT("Dragon Rend"), TEXT("Attack Damage Mult"), TEXT("Heal Rate Mult"), TEXT("Magicka Rate Mult"), TEXT("Stamina Rate Mult"), TEXT("Werewolf Perks"), TEXT("Vampire Perks"),
	TEXT("Grab Actor Offset"), TEXT("Grabbed"), TEXT("Unknown 162"), TEXT("Reflect Damage")};
static FString AvKey(const FString& S) { FString O; for (TCHAR c : S) if (FChar::IsAlnum(c)) O.AppendChar(FChar::ToLower(c)); return O; }   // names match on letters and digits, lower case: "One-Handed" = "OneHanded"
static int32 AvIndex(const FString& Name)   // -1: no vanilla actor value has that name
{
	static TMap<FString, int32> By;
	if (By.IsEmpty())
	{
		for (int32 i = 0; i < 164; ++i) By.Add(AvKey(AvNames[i]), i);
		By.Add(TEXT("marksman"), 8); By.Add(TEXT("speechcraft"), 17); By.Add(TEXT("magicresist"), 44);   // Papyrus words for xEdit's Archery / Speech / Resist Magic: seen in Skyrim.esm's scripts (a dump of the game's scripts)
		By.Add(TEXT("fireresist"), 41); By.Add(TEXT("electricresist"), 42); By.Add(TEXT("frostresist"), 43); By.Add(TEXT("diseaseresist"), 45); By.Add(TEXT("critchance"), 33);   // indices proven (xEdit: 41 Resist Fire, 42 Resist Shock, 43 Resist Frost, 45 Resist Disease, 33 Critical Chance); the Papyrus words: CK wiki "Actor Value List", unproven (not in the scripts dump)
	}
	const FString K = AvKey(Name);
	if (const int32* i = By.Find(K)) return *i;
	if (K.EndsWith(TEXT("mod"))) if (const int32* i = By.Find(K + TEXT("ifier"))) return *i;   // Papyrus "SpeechcraftMod", "SmithingMod" (scripts dump) = xEdit's "... Modifier"
	return -1;
}
static float GmstF(FQuestRun& R, const TCHAR* Name, float Def);   // below (trade rules)
// The NPC_ that holds one template part of a placed actor (GameFiles::Looks: ACBS template flags, leveled bases rolled with the
// ref's own seed, as ItemsOf). Part: &FActorLooks::Stats, ::Spells ... ; none = the ref's base. ponytail: cached per ref + base for the session.
static uint32 TplPart(FQuestRun& R, uint32 Ref, uint32 FActorLooks::* Part)
{
	const uint32 Base = BaseOf(R, Ref); if (!R.G || !Base) return Base;
	static TMap<uint64, FActorLooks> Got; const uint64 K = (uint64(Ref) << 32) | Base;
	if (!Got.Contains(K)) { FActorLooks L; FRandomStream Rand(int32(Ref * 2654435761u)); GameFiles::Looks(*R.G, Base, PapNatives::EncounterLevel(R, Ref), Rand, L); Got.Add(K, L); }
	const uint32 V = Got[K].*Part; return V ? V : Base;
}
static float BaseAV(FQuestRun& R, uint32 Ref, int32 i)   // the records' baseline, derived again on every read, never stored: NPC_ DNAM / ACBS / AIDT, RACE DATA (UESP layouts); a value no record gives: 0
{
	FActorRec N; if (const FRecordInfo* Sb = Rec(R, TplPart(R, Ref, &FActorLooks::Stats))) GameFiles::ActorRec(*Sb, N);   // the stats template's DNAM / ACBS, and its RNAM race (OpenSky actor-resolution.md)
	FActorRec Race; if (const FRecordInfo* Rr = Rec(R, N.Race)) GameFiles::ActorRec(*Rr, Race);
	auto Stat = [&](int32 k) { return Race.Stats.IsValidIndex(k) ? Race.Stats[k] : 0.f; };
	static const int32 AttackMult = AvIndex(TEXT("Attack Damage Mult"));
	if (i == AttackMult) return 1.f;   // "all physical damage from weapons, fists, and bashing", default 1 (UESP Actor Value Indices via OpenSky melee-damage.md); no record sets it
	static const int32 BowSpeed = AvIndex(TEXT("Bow Speed Bonus"));
	if (i == BowSpeed) return GmstF(R, TEXT("fDefaultBowSpeedBonus"), 1.f);   // base = the game setting, default 1 (OpenSky actor-values.md)
	if (i >= 6 && i < 24) return N.Skills.IsValidIndex(i - 6) ? float(N.Skills[i - 6]) : 15.f;   // skills: NPC_ DNAM holds them in the table's order (ponytail: skill offsets / auto-calc not applied; 15 floor unchecked)
	switch (i)
	{
	case 0: return N.Aggression; case 1: return N.Confidence; case 5: return N.Assistance;
	case 2: case 3: case 4: return Rd<uint8>(SubBytes(R, BaseOf(R, Ref), TEXT("AIDT")), i);   // Energy, Morality, Mood: NPC_ AIDT bytes 2-4 (xEdit wbDefinitionsTES5.pas AIDT; speech checks read Morality)
	case 24: return N.Health > 0 ? float(N.Health) : FMath::Max(0.f, Stat(0) + N.HealthOff);   // primaries never below 0 (OpenSky actor-values.md)
	case 25: return N.Magicka > 0 ? float(N.Magicka) : FMath::Max(0.f, Stat(1) + N.MagickaOff);
	case 26: return N.Stamina > 0 ? float(N.Stamina) : FMath::Max(0.f, Stat(2) + N.StaminaOff);
	case 27: return Stat(12); case 28: return Stat(13); case 29: return Stat(14);
	case 30: return float(N.SpeedMult); case 32: return Stat(3); case 35: return Stat(15); case 36: return Stat(4);
	case 86: return 1.f;                                // Shout Recovery Mult: 1 (UESP Skyrim:Fortify_Shouts, via OpenSky actor-value-names.md)
	case 134: return Ref == R.Player ? 0.7f : 0.f;      // Combat Health Regen Multiply: the player's 0.7, no record sets it (UESP Skyrim:Health, via OpenSky actor-value-store.md)
	default: return 0.f;
	}
}
// The store, per actor and index: a base offset (SetActorValue), a permanent modifier (ModActorValue / ForceActorValue), a temporary one
// (active effects) and damage (DamageActorValue, never positive). No current value is kept: base = records + offset, max = base +
// permanent + temporary, current = max + damage. So a moved maximum moves the current value with it (CK wiki ModActorValue: 100 health,
// ModAV -10 = 90/90, DamageAV 10 = 90/100) and a level-up or a load order change moves every value under the session's distances.
static const FQuestRun::FAvMods* ModsOf(FQuestRun& R, uint32 Ref, int32 i) { const TMap<int32, FQuestRun::FAvMods>* M = R.AvMods.Find(Ref); return M ? M->Find(i) : nullptr; }
static float AvBase(FQuestRun& R, uint32 Ref, int32 i) { const FQuestRun::FAvMods* M = ModsOf(R, Ref, i); return BaseAV(R, Ref, i) + (M ? M->Base : 0.f); }
static float AvMax(FQuestRun& R, uint32 Ref, int32 i) { const FQuestRun::FAvMods* M = ModsOf(R, Ref, i); return AvBase(R, Ref, i) + (M ? M->Perm + M->Temp : 0.f); }
static float AvCur(FQuestRun& R, uint32 Ref, int32 i) { const FQuestRun::FAvMods* M = ModsOf(R, Ref, i); return AvMax(R, Ref, i) + (M ? M->Damage : 0.f); }
static void AvWrite(FQuestRun& R, uint32 Ref, int32 i, TFunctionRef<void(FQuestRun::FAvMods&)> Fn, uint32 Killer = 0)   // every write: damage kept in -max..0, an all-zero slot removed (sparse); health reaching 0 is a death on the same call
{
	if (i < 0 || i >= 164 || !Ref) return;
	const float Was = AvCur(R, Ref, i), Records = BaseAV(R, Ref, i);
	TMap<int32, FQuestRun::FAvMods>& M = R.AvMods.FindOrAdd(Ref); FQuestRun::FAvMods& S = M.FindOrAdd(i);
	Fn(S);
	S.Damage = FMath::Clamp(S.Damage, -FMath::Max(0.f, Records + S.Base + S.Perm + S.Temp), 0.f);
	const float Now = Records + S.Base + S.Perm + S.Temp + S.Damage;
	if (S.Base == 0 && S.Perm == 0 && S.Temp == 0 && S.Damage == 0) M.Remove(i);
	if (i == 24 && Was > 0 && Now <= 0) Kill(R, Obj(Ref), Killer, false);   // (OpenSky actor-value-store.md)
}
static void AvDamage(FQuestRun& R, uint32 Ref, int32 i, float V, uint32 Killer = 0) { if (V > 0) AvWrite(R, Ref, i, [&](FQuestRun::FAvMods& S) { S.Damage -= V; }, Killer); }   // stops at 0; a negative amount is ignored
static void AvRestore(FQuestRun& R, uint32 Ref, int32 i, float V) { if (V > 0) AvWrite(R, Ref, i, [&](FQuestRun::FAvMods& S) { S.Damage = FMath::Min(0.f, S.Damage + V); }); }   // back toward 0, never above the maximum
static int32 AvArg(const TArray<FPapVal>& Args) { const int32 i = AvIndex(Arg(Args, 0).Text()); if (i < 0) Told(TEXT("actor value name not in the table (reads 0, writes nothing): ") + Arg(Args, 0).Text()); return i; }

// ---- Perks: owning, ranks, entry points (OpenSky perks.md, perk-entry-points.md; UESP Mod File Format/PERK; xEdit wbDefinitionsTES5.pas PERK) ----
static void SeedPerkAbilities(FQuestRun& R, uint32 Ref, const TArray<uint32>& Owned);   // below (after CastSpell)
static TArray<uint32> OwnedPerks(FQuestRun& R, uint32 Ref)   // the PRKR of the Use Spell List template (0x8) + scripts' AddPerk, minus RemovePerk
{
	TArray<uint32> L; for (uint32 P : Ids(R, TplPart(R, Ref, &FActorLooks::Spells), TEXT("PRKR"), 8)) if (HasForm(R, Ref, P)) L.AddUnique(P);
	if (const TMap<uint32, int8>* M = R.Has.Find(Ref)) for (const TPair<uint32, int8>& H : *M) if (H.Value > 0 && Sig(R, H.Key) == TEXT("PERK")) L.AddUnique(H.Key);
	SeedPerkAbilities(R, Ref, L);
	return L;
}
int32 PerkRank(FQuestRun& R, uint32 Ref, uint32 Head)   // ranks are an NNAM chain of PERK records: the deepest owned one's place (1 = the head alone), 0 = none; a looping chain stops
{
	int32 Rank = 0; TSet<uint32> Seen;
	for (int32 k = 1; Head && !Seen.Contains(Head); ++k) { Seen.Add(Head); if (HasForm(R, Ref, Head)) Rank = k; Head = Id1(R, Head, TEXT("NNAM")); }
	return Rank;
}
// The owner's entry-point sections at that entry point whose condition tabs pass, highest PRKE priority first (ties: perk FormID, then
// section order: OpenSky's pick, UESP only "assumed"). Subjects[t] = who PRKC tab t asks (the entry point's own subject list, UESP "Perk
// Effect Types"; usually 0 = the perk owner); a tab whose subject is 0 is skipped (logged), not failed. Fn false = stop.
// Subject lists per entry point (UESP "Perk Effect Types", the column OpenSky copies in PerkConditionSubject.swift): tab 0 is always the
// perk owner. Weapon hits: 0-2, 17, 18, 28, 35, 37, 51 (owner, weapon, target); 36, 67 (owner, attacker, attacker's weapon); 26, 34, 52
// (owner, target); 33 (owner, attacker). Spells: 29-31, 53 (owner, spell, target); 38, 41, 42, 55, 68, 70-72, 75, 88, 89 (owner, spell);
// 83 (owner, weapon, spell). Items: 32, 49, 76, 85, 87 (owner, item); 56, 61, 78, 84 (owner, target, item); 77, 79 (owner, enchantment, item).
// Trade / speech / sneak: 8, 43, 46, 47, 48, 57, 60, 74, 81 (owner, target). Locks: 59, 86, 90 (owner, locked ref). Others: owner alone.
static uint32 GEpSpell = 0;      // the spell a spell entry point binds, for EPMagic_SpellHasKeyword / EPMagic_SpellHasSkill (AskCondition 693 / 696)
static uint32 GBrewMgef = 0;     // the effect Brew weighs, for EPAlchemyEffectHasKeyword (501)
static int32 GBrewPoison = -1;   // Brew: 1 making a poison, 0 a potion, -1 not brewing (EPAlchemyGetMakingPoison 500)
struct FStrikeCtx { uint32 Attacker = 0; int32 Kind = -1; };   // the blow StrikePerks weighs: IsPowerAttacking (673), IsAttackType (697)
static FStrikeCtx GStrike;
static int32 SpellTab(int32 Entry)   // which tab of the entry point is the spell (list above), -1 none
{
	switch (Entry) { case 29: case 30: case 31: case 38: case 41: case 42: case 53: case 55: case 68: case 70: case 71: case 72: case 75: case 88: case 89: return 1; case 83: return 2; default: return -1; }
}
static void PerkEffects(FQuestRun& R, uint32 Owner, int32 Entry, TArrayView<const uint32> Subjects, TFunctionRef<bool(const FPerk::FEffect&)> Fn)
{
	const int32 St_ = SpellTab(Entry); TGuardValue<uint32> SpellCtx(GEpSpell, St_ >= 0 && Subjects.IsValidIndex(St_) ? Subjects[St_] : GEpSpell);   // nested calls see their own spell
	struct FHit { uint8 Priority; uint32 Perk; int32 At; FPerk::FEffect E; };
	TArray<FHit> Hits;
	for (uint32 Pk : OwnedPerks(R, Owner)) { FPerk P; const FRecordInfo* I = Rec(R, Pk); if (I && GameFiles::Perk(*R.G, *I, P)) for (int32 k = 0; k < P.Effects.Num(); ++k) if (P.Effects[k].Type == 2 && P.Effects[k].Entry == Entry) Hits.Add({P.Effects[k].Priority, Pk, k, P.Effects[k]}); }
	Hits.Sort([](const FHit& A, const FHit& B) { return A.Priority != B.Priority ? A.Priority > B.Priority : A.Perk != B.Perk ? A.Perk < B.Perk : A.At < B.At; });
	for (const FHit& H : Hits)
	{
		bool bPass = true;
		for (const TPair<int8, TArray<FCondition>>& T : H.E.Tabs)
		{
			const uint32 Sub = Subjects.IsValidIndex(T.Key) ? Subjects[T.Key] : 0u;
			if (!Sub) { Told(FString::Printf(TEXT("perk entry point %d: condition tab %d has no subject from its caller (skipped)"), Entry, T.Key)); continue; }
			if (!R.Pass(T.Value, Sub, 0)) { bPass = false; break; }
		}
		if (bPass && !Fn(H.E)) return;
	}
}
float PerkValue(FQuestRun& R, uint32 Owner, int32 Entry, float Value, TArrayView<const uint32> Subjects)   // a number through the owner's perks at that entry point; anything a function cannot do leaves it unchanged
{
	PerkEffects(R, Owner, Entry, Subjects, [&](const FPerk::FEffect& E)
	{
		auto Av = [&]() { return AvCur(R, Owner, FMath::RoundToInt(E.F1)); };   // functions 5, 12-14: EPFD = an actor value index written as a float, then the factor (xEdit EPFDActorValueToStr)
		float V = Value;
		switch (E.Func)   // UESP "Function Types" (OpenSky perks.md); 4 Add Range: no source gives its random rule, left out
		{
		case 1: V = E.F1; break; case 2: V += E.F1; break; case 3: V *= E.F1; break; case 5: V += Av() * E.F2; break;
		case 6: V = FMath::Abs(V); break; case 7: V = -FMath::Abs(V); break;
		case 12: V = Av() * E.F2; break; case 13: V *= Av() * E.F2; break; case 14: V *= 1.f + Av() * E.F2; break;
		default: Told(FString::Printf(TEXT("perk entry point %d: function %d is not a number function (value unchanged)"), Entry, E.Func)); break;
		}
		if (FMath::IsFinite(V)) Value = V;
		return true;
	});
	return Value;
}
TSet<FString> PerkGraphFlags(FQuestRun& R, uint32 Owner)   // Set Boolean Graph Variable (entry 54, proven: xEdit wbPerkEntryPointEnum): each passing perk's EPFD string (data type 6) names a graph bool set true this frame (OpenSky perk-entry-points.md)
{
	TSet<FString> Out; const uint32 Sub[1] = {Owner};
	PerkEffects(R, Owner, 54, Sub, [&](const FPerk::FEffect& E) { if (!E.Text.IsEmpty()) Out.Add(E.Text); return true; });
	return Out;
}
uint32 PerkSpell(FQuestRun& R, uint32 Owner, int32 Entry, TArrayView<const uint32> Subjects)   // the first passing Select Spell (function 10, EPFD a SPEL) there, highest priority first; 0 = none
{
	uint32 S = 0; PerkEffects(R, Owner, Entry, Subjects, [&](const FPerk::FEffect& E) { if (E.Func == 10 && E.Spell) { S = E.Spell; return false; } return true; }); return S;
}

// ---- Active magic effects (OpenSky magic.md, magic-archetypes.md, papyrus-magic-effects.md; CK wiki "Magic Effect") ----
// MGEF DATA flag bits and archetype numbers: xEdit wbDefinitionsTES5.pas (MGEF DATA). Archetypes with a rule here: 0 Value Modifier, 2 Dispel,
// 4 Absorb, 5 Dual Value Modifier, 11 Invisibility, 21 Paralysis, 34 Peak Value Modifier; the rest are carried (stored, scripts run).
enum : uint32 { MgefRecover = 1u << 1, MgefDetrimental = 1u << 2, MgefNoRecast = 1u << 17 };
static bool Mgef(FQuestRun& R, uint32 F, FMagicEffect& M) { const FRecordInfo* I = Rec(R, F); return I && GameFiles::MagicEffect(*I, M); }
static int32 Mode(const FMagicEffect& M, const FQuestRun::FEffect& E)   // 0 moves nothing, 1 instant, 2 held while it runs, 3 paid each second
{
	const uint32 A = M.Archetype;
	if (M.ActorValue < 0) return 0;
	if (A == 11 || A == 21) return (M.Flags & MgefRecover) ? 2 : 0;   // Invisibility / Paralysis hold their value at 1; Paralysis "only works if the 'Recover' flag is set" (CK wiki)
	if (A != 0 && A != 4 && A != 5 && A != 32 && A != 34) return 0;
	if (!E.bConst && E.Dur <= 0) return 1;                            // zero duration: applies once (restore / damage potions)
	return (A == 4 || !(M.Flags & MgefRecover)) ? 3 : 2;               // Recover: modify once, back at the end; else every second, never reset (CK wiki); a timed Absorb always pays (OpenSky magic-archetypes.md)
}
static void Pay(FQuestRun& R, const FQuestRun::FEffect& E, const FMagicEffect& M)   // one instant hit or one second: Detrimental damages, else restores (CK wiki)
{
	const bool bBad = (M.Flags & MgefDetrimental) != 0;
	if (M.Archetype == 4)   // Absorb: the caster gets what was taken, not the magnitude; not Detrimental drains the caster for the target (CK wiki)
	{
		const uint32 From = bBad ? E.Target : E.Caster, To = bBad ? E.Caster : E.Target;
		const float Took = FMath::Min(E.Mag, FMath::Max(0.f, AvCur(R, From, M.ActorValue))); AvDamage(R, From, M.ActorValue, Took, To); AvRestore(R, To, M.ActorValue, Took);
		return;
	}
	auto One = [&](int32 Av, float V) { if (bBad) AvDamage(R, E.Target, Av, V, E.Caster); else AvRestore(R, E.Target, Av, V); };
	One(M.ActorValue, E.Mag);
	if (M.Archetype == 5) One(M.SecondAv, E.Mag * M.SecondWeight);   // Dual Value Modifier: the second by <MAG> x AV weight (CK wiki)
}
static void Hold(FQuestRun& R, FQuestRun::FEffect& E, const FMagicEffect& M, bool bOn)   // Recover: the effect's share of the temporary slot, each giving back what it put in; on the way out a living actor keeps 1 (UESP Skyrim:Fortify_Health; magicka / stamina too: OpenSky magic.md)
{
	auto One = [&](int32 Av, float& Held, float V)
	{
		if (Av < 0) return;
		if (bOn) { Held = V; AvWrite(R, E.Target, Av, [&](FQuestRun::FAvMods& S) { S.Temp += V; }); return; }
		const float H = Held, Was = AvCur(R, E.Target, Av); Held = 0;
		AvWrite(R, E.Target, Av, [&](FQuestRun::FAvMods& S) { S.Temp -= H; if (Av >= 24 && Av <= 26 && Was > 0 && Was - H < 1.f) S.Damage += 1.f - (Was - H); });
	};
	const float V = (M.Archetype == 11 || M.Archetype == 21) ? 1.f : M.Archetype == 32 && bOn ? 0.f : (M.Flags & MgefDetrimental) ? -E.Mag : E.Mag;   // a held flag is always +1 (OpenSky magic-archetypes.md); Accumulate Magnitude starts at 0 (TickEffects grows it)
	One(M.ActorValue, E.Held, V);
	if (M.Archetype == 5) One(M.SecondAv, E.Held2, V * M.SecondWeight);
}
static void Give(FQuestRun& R, uint32 To, uint32 It, int32 N);   // below
// World archetypes the store can do itself (OpenSky magic-archetypes.md "World"): 17 Bound Weapon (the WEAP given + equipped, taken back
// at the end), 18 Summon Creature (the NPC_ placed at the caster, commanded, removed at the end; 1 + perk entry 68 per caster, the oldest
// goes), 40 Spawn Hazard (the HAZD placed at the target). Numbers: xEdit MGEF Archetype enum. Follow / fight / fade: the world's.
// DK_MAGIC_WORLD=0: stored only, as before.
static bool MagicWorldOn() { static const bool b = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_MAGIC_WORLD")) != TEXT("0"); return b; }
static uint32 AssocOf(FQuestRun& R, uint32 Mg) { const TArray<uint32> L = Ids(R, Mg, TEXT("DATA"), 1 << 20, 8); return L.Num() ? L[0] : 0u; }   // MGEF DATA +8 the associated item
static void EndEffect(FQuestRun& R, const FPapObj& O)   // dispel or expiry: its held share given back, then OnEffectFinish (ActiveMagicEffect Script)
{
	const FQuestRun::FEffect* E = R.Effects.Find(O); if (!E) return;
	FQuestRun::FEffect X = *E; R.Effects.Remove(O);
	FMagicEffect M; const bool bM = Mgef(R, X.Mgef, M);
	if (!X.bOff && bM && Mode(M, X) == 2) Hold(R, X, M, false);   // a suspended one holds nothing
	const FPapVal Sm = St(R, O, TEXT("summon"));
	if (Sm.T == FPapVal::Obj && Sm.O.Form) { SetSt(R, Sm.O, TEXT("deleted"), FPapVal::Of(true)); FPapVal V; float W = 0; World(R, TEXT("objectreference.disable"), Sm.O, {FPapVal::Of(false)}, V, W); }   // the summon goes (fade time: the world's)
	if (bM && M.Archetype == 17 && MagicWorldOn() && !X.bOff) if (const uint32 Wp = AssocOf(R, X.Mgef)) { Equip(R, Obj(X.Target), Wp, false); MoveItems(R, X.Target, 0, Wp, 1, false, false); }   // the bound weapon goes
	R.Event(O, TEXT("OnEffectFinish"), {FPapVal::Of(Obj(X.Target)), FPapVal::Of(Obj(X.Caster))});
}
static void EndWhere(FQuestRun& R, TFunctionRef<bool(const FQuestRun::FEffect&)> Fn) { TArray<FPapObj> Ks; for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects) if (Fn(E.Value)) Ks.Add(E.Key); for (const FPapObj& K : Ks) EndEffect(R, K); }
static int32 LevelOf(FQuestRun& R, uint32 Ref);                        // below (trade rules)
static int32 PcMultLevel(FQuestRun& R, uint32 Ref, int32 L) { const TArray<uint8> A = SubBytes(R, BaseOf(R, Ref), TEXT("ACBS")); const int32 Lo = Rd<uint16>(A, 10), Hi = Rd<uint16>(A, 12); if (Lo > 0) L = FMath::Max(L, Lo); if (Hi > 0) L = FMath::Min(L, Hi); return FMath::Max(1, L); }   // PC Level Mult: clamped to ACBS Calc min / max level (bytes 10 / 12, xEdit wbDefinitionsTES5.pas; 0 = no bound; OpenSky actor-values.md)
static uint32 ByEdid(FQuestRun& R, const TCHAR* E);                    // below
static TArray<FSpell::FEffect> EffectsOf(FQuestRun& R, uint32 Form);   // below
static TArray<TArray<FCondition>> EffectConds(FQuestRun& R, uint32 Form)   // each EFID's own CTDA list (the CTDA after it, before the next EFID), FormIDs in load order
{
	TArray<TArray<FCondition>> Out; const FRecordInfo* I = Rec(R, Form); if (!I || !R.G) return Out;
	FRecordInfo One; One.Sig = I->Sig; One.Plugin = I->Plugin;   // one effect's CTDA subrecords, written again so GameFiles::Conditions reads them
	auto Flush = [&]() { if (Out.Num() && One.Raw.Num()) Out.Last() = GameFiles::Conditions(*R.G, One); One.Raw.Reset(); };
	GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("EFID")) { Flush(); Out.AddDefaulted(); return; }
		if (!Out.Num() || L > 0xFFFF || (S != TEXT("CTDA") && S != TEXT("CIS1") && S != TEXT("CIS2"))) return;
		for (int32 k = 0; k < 4; ++k) One.Raw.Add(uint8(S[k]));
		One.Raw.Add(uint8(L & 0xFF)); One.Raw.Add(uint8(L >> 8)); One.Raw.Append(P, L);
	});
	Flush(); return Out;
}
static bool EffectCondsOn() { static const bool b = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_EFFECT_CONDS")) != TEXT("0"); return b; }   // knob DK_EFFECT_CONDS=0: MGEF and effect conditions not checked (an unknown function fails them)
static bool EffectPasses(FQuestRun& R, const FQuestRun::FEffect& E)   // the effect entry's own list, on the receiving actor (OpenSky magic.md "Conditions"); empty = true
{
	if (!EffectCondsOn()) return true;
	const TArray<TArray<FCondition>> C = EffectConds(R, E.Spell);
	return !C.IsValidIndex(E.Fx) || C[E.Fx].IsEmpty() || R.Pass(C[E.Fx], E.Target, 0);
}
float SpellResist(FQuestRun& R, uint32 Mg, uint32 Spell, uint32 Target)   // the share of an effect's magnitude that lands (OpenSky spell-delivery.md, actor-values.md "Resistances"; UESP Skyrim:Resist_Magic)
{
	FMagicEffect M; if (!Mgef(R, Mg, M) || !(M.Flags & 1)) return 1.f;                                // only Hostile effects are resisted (MGEF flag 1)
	if (Rd<uint32>(SubBytes(R, Spell, TEXT("SPIT")), 4) & (1u << 20)) return 1.f;                    // SPEL SPIT flag 20 Ignore Resistance (xEdit wbDefinitionsTES5.pas SPEL)
	static const int32 Magic = AvIndex(TEXT("Resist Magic")), Disease = AvIndex(TEXT("Resist Disease"));
	const int32 Own = Rd<int32>(SubBytes(R, Mg, TEXT("DATA")), 16, -1);                              // MGEF DATA +16 Resist Value (xEdit field sizes: flags, cost, assoc, skill, resist)
	auto Cut = [&](int32 Av)   // percentage points; the player is capped at 85% (not Resist Disease); a weakness stays negative, so it adds damage
	{
		if (Av < 0 || Av >= 164) return 1.f;
		float P = AvCur(R, Target, Av) / 100.f; if (Target == R.Player && Av != Disease) P = FMath::Min(P, 0.85f);
		return 1.f - FMath::Min(P, 1.f);
	};
	return Cut(Magic) * (Own == Magic ? 1.f : Cut(Own));   // Resist Magic first, then the effect's own, multiplied
}
static void CastSpell(FQuestRun& R, uint32 Spell, uint32 Caster, uint32 Target, uint32 FromPerk = 0, uint32 SkipMask = 0)   // Spell Script Cast: each SPEL effect (EFID / EFIT) starts on the target: OnMagicEffectApply, the MGEF's scripts on a new active effect, OnEffectStart (unchecked: hit art)
{
	FSpell S; const FRecordInfo* I = Rec(R, Spell); if (!I || !GameFiles::Spell(*I, S)) return;
	if (!Target) Target = Caster;
	const TArray<FSpell::FEffect> Fxs = EffectsOf(R, Spell);   // MGEF ids in load order (a mod's spell names its own plugin's ids)
	const TArray<TArray<FCondition>> Conds = EffectCondsOn() ? EffectConds(R, Spell) : TArray<TArray<FCondition>>();
	const bool bConst = S.CastType == 0;   // SPIT cast type 0 Constant Effect (xEdit wbCastEnum): abilities, diseases; never ends by itself
	bool bHostile = false; for (const FSpell::FEffect& Fx : Fxs) { FMagicEffect M; if (Mgef(R, Fx.Mgef, M) && (M.Flags & 1)) bHostile = true; }
	if (bHostile && Caster && Caster != Target && !(S.Flags & (1u << 21)))   // Absorb Chance: a hostile spell from another actor, unless SPIT flag 21 Disallow Absorb/Reflect (xEdit); before resistance (UESP Skyrim:Magic_Overview via OpenSky spell-delivery.md)
	{
		static const int32 Ab = AvIndex(TEXT("Absorb Chance"));
		if (FMath::FRand() * 100.f < AvCur(R, Target, Ab)) { AvRestore(R, Target, 25, float(S.Cost)); Told(TEXT("magic: a spell was absorbed (Absorb Chance): magicka = its base cost")); return; }
	}
	for (int32 k = 0; k < Fxs.Num(); ++k)
	{
		if (k < 32 && (SkipMask & (1u << k))) continue;   // CastSpellFx: entries the world moves itself
		const FSpell::FEffect& Fx = Fxs[k];
		FMagicEffect M; Mgef(R, Fx.Mgef, M); const uint32 Ar = M.Archetype;
		if ((M.Flags & MgefNoRecast) && ActiveEffectsOn(R, Target, [&](const FPapObj&, const FQuestRun::FEffect& E) { return E.Mgef == Fx.Mgef; })) continue;   // No Recast: refused while it runs (CK wiki)
		if (const FRecordInfo* Mi = EffectCondsOn() ? Rec(R, Fx.Mgef) : nullptr) { const TArray<FCondition> Mc = GameFiles::Conditions(*R.G, *Mi); if (Mc.Num() && !R.Pass(Mc, Target, 0)) continue; }   // the MGEF's own list first: failing, the effect never lands (CK wiki Magic Effect)
		const bool bFxOk = !Conds.IsValidIndex(k) || Conds[k].IsEmpty() || R.Pass(Conds[k], Target, 0);
		if (!bFxOk && !bConst) continue;   // a timed entry whose list fails at first is skipped; a constant one is stored suspended (OpenSky magic.md)
		const uint32 Out[3] = {Caster, Spell, Target}, In[2] = {Target, Spell};   // condition tab subjects: 29 / 30 owner, spell, target; 41 owner, spell (UESP "Perk Effect Types" via OpenSky)
		const float Mag = PerkValue(R, Target, 41, PerkValue(R, Caster, 29, Fx.Magnitude, Out), In) * SpellResist(R, Fx.Mgef, Spell, Target);   // Mod Spell Magnitude (caster), Mod Incoming Spell Magnitude (target), then resistance
		const float Dur = bConst ? 0.f : PerkValue(R, Caster, 30, float(Fx.Duration), Out);            // Mod Spell Duration
		if ((Ar >= 6 && Ar <= 10) || Ar == 22 || Ar == 24 || Ar == 38 || Ar == 42)   // Calm, Demoralize, Frenzy, Disarm, Command Summoned, Reanimate, Turn Undead, Rally, Banish: "up to level <MAG>" (CK wiki; OpenSky magic-archetypes.md)
		{
			if (Target != R.Player && LevelOf(R, Target) > Mag) { Told(FString::Printf(TEXT("magic: archetype %u refused: target above level <MAG>"), Ar)); continue; }
			if (Ar == 24) { const uint32 Kw = ByEdid(R, TEXT("ActorTypeUndead")); if (!HasKeyword(R, Target, Kw) && !HasKeyword(R, Npc(R, Target).Race, Kw)) continue; }   // Turn Undead "hard-coded to require ... ActorTypeUndead" (NPC_ or race)
		}
		auto Assoc = [&](uint32 F) { const TArray<uint32> L = Ids(R, F, TEXT("DATA"), 1 << 20, 8); return L.Num() ? L[0] : 0u; };   // MGEF DATA +8: the associated item, here the keyword (xEdit MGEF DATA)
		if (const uint32 Kw = Ar == 34 ? Assoc(Fx.Mgef) : 0u)   // Peak Value Modifier: one per keyword, the stronger stays, a weaker newcomer is refused (CK wiki, with its own "?"; OpenSky magic.md)
		{
			bool bWeaker = false; TArray<FPapObj> Ks;
			for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects) { FMagicEffect Mo; if (E.Value.Target == Target && Mgef(R, E.Value.Mgef, Mo) && Mo.Archetype == 34 && Assoc(E.Value.Mgef) == Kw) { if (FMath::Abs(E.Value.Mag) >= FMath::Abs(Mag)) bWeaker = true; else Ks.Add(E.Key); } }
			if (bWeaker) continue;
			for (const FPapObj& K : Ks) EndEffect(R, K);
		}
		// Effect-list archetypes (CK wiki; OpenSky magic-archetypes.md "Effect list"); numbers: xEdit MGEF Archetype enum
		if (Ar == 2) EndWhere(R, [&](const FQuestRun::FEffect& E) { return E.Target == Target && !E.bConst; });   // Dispel: "Removes magic effects with a duration from the target" (ponytail: magnitude not used)
		if (Ar == 3) EndWhere(R, [&](const FQuestRun::FEffect& E) { return E.Target == Target && Sig(R, E.Spell) == TEXT("SPEL") && Rd<uint32>(SubBytes(R, E.Spell, TEXT("SPIT")), 8) == 1; });   // Cure Disease: sources of SPIT type 1 Disease (xEdit)
		if (Ar == 29) EndWhere(R, [&](const FQuestRun::FEffect& E) { return E.Target == Target && Sig(R, E.Spell) == TEXT("ALCH") && (Rd<uint32>(SubBytes(R, E.Spell, TEXT("ENIT")), 4) & 0x20000u); });   // Cure Poison: an ALCH with ENIT flag 0x20000 Poison (xEdit)
		if (Ar == 27) EndWhere(R, [&](const FQuestRun::FEffect& E) { FMagicEffect Mo; return E.Target == Target && Mgef(R, E.Mgef, Mo) && Mo.Archetype == 21; });   // Cure Paralysis: Paralysis effects
		if (MagicWorldOn() && Ar == 18)   // commanded actors per caster: 1 + perk entry 68 (unproven number); past it the oldest summon's effect ends
		{
			const uint32 Cs[1] = {Caster}; const int32 Limit = FMath::Max(1, FMath::RoundToInt(PerkValue(R, Caster, 68, 1.f, Cs)));
			TArray<FPapObj> Mine; for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects) if (E.Value.Caster == Caster && St(R, E.Key, TEXT("summon")).T == FPapVal::Obj) Mine.Add(E.Key);
			Mine.Sort([](const FPapObj& a, const FPapObj& b) { return a.Alias < b.Alias; });   // EffectSeq: oldest first
			for (int32 i = 0; i < Mine.Num() + 1 - Limit; ++i) EndEffect(R, Mine[i]);
		}
		const FPapObj O{Fx.Mgef, ++R.EffectSeq};
		FQuestRun::FEffect& A = R.Effects.Add(O); A.Caster = Caster; A.Target = Target; A.Spell = Spell; A.Mgef = Fx.Mgef; A.Mag = Mag; A.Dur = Dur; A.Left = Dur; A.bConst = bConst; A.Fx = k; A.bOff = !bFxOk; A.Perk = FromPerk;
		const int32 Md = Mode(M, A);
		if (A.bOff) {}
		else if (Md == 2) Hold(R, A, M, true);
		else if (Md == 1) Pay(R, FQuestRun::FEffect(A), M);   // a zero-duration effect still gets OnEffectStart, then OnEffectFinish on the next step (OpenSky papyrus-magic-effects.md)
		else if (Md == 0 && Ar != 1 && Ar != 2 && Ar != 3 && Ar != 27 && Ar != 29 && Ar != 15 && Ar != 16 && Ar != 28 && Ar != 30 && Ar != 43 && Ar != 44 && !(MagicWorldOn() && (Ar == 17 || Ar == 18 || Ar == 40 || Ar == 33)))   // carriers (Script, Lock, Open, Cure Addiction, Concussion, Spawn Scripted Ref, Disguise) and the list rules above move nothing
			Told(FString::Printf(TEXT("magic: archetype %u has no rule yet (the effect is stored, its scripts run)"), Ar));
		if (MagicWorldOn() && !A.bOff) if (const uint32 It = (Ar == 17 || Ar == 18 || Ar == 40) ? AssocOf(R, Fx.Mgef) : 0u)
		{
			if (Ar == 17) { Give(R, Target, It, 1); Equip(R, Obj(Target), It, true); }   // Bound Weapon: added and equipped
			else if (Ar == 40) Place(R, Target, It, false);                               // Spawn Hazard: as PlaceAtMe (magnitude scaling: not done)
			else if (const uint32 Sm = Place(R, Caster, It, false))                        // Summon Creature: at the caster (aim point: the world's), commanded by it
			{
				SetSt(R, O, TEXT("summon"), FPapVal::Of(Obj(Sm))); SetSt(R, Obj(Sm), TEXT("commanded_by"), FPapVal::Of(Obj(Caster)));
				if (Caster == R.Player) SetSt(R, Obj(Sm), TEXT("setplayerteammate"), FPapVal::Of(true));   // the flag SetPlayerTeammate writes: follows and fights for the player where the world reads it
			}
		}
		if (MagicWorldOn() && !A.bOff && Ar == 33)   // Stagger (33: unproven number): the target's graph gets staggerMagnitude = <MAG> and staggerStart (graph names unproven; OpenSky magic-archetypes.md "World")
		{ FPapVal V; float W = 0; World(R, TEXT("objectreference.setanimationvariablefloat"), Obj(Target), {FPapVal::Of(FString(TEXT("staggerMagnitude"))), FPapVal::Of(Mag)}, V, W); World(R, TEXT("debug.sendanimationevent"), Obj(0), {FPapVal::Of(Obj(Target)), FPapVal::Of(FString(TEXT("staggerStart")))}, V, W); }
		R.Event(Obj(Target), TEXT("OnMagicEffectApply"), {FPapVal::Of(Obj(Caster)), FPapVal::Of(Obj(Fx.Mgef))});
		FRecordScripts Sc; if (const FRecordInfo* Mi = Rec(R, Fx.Mgef)) if (GameFiles::RecordScripts(*R.G, *Mi, Sc)) R.BindScripts(O, Sc.Scripts);
		R.Event(O, TEXT("OnEffectStart"), {FPapVal::Of(Obj(Target)), FPapVal::Of(Obj(Caster))});
	}
}
static void SurvivalAnswer(FQuestRun& R);   // below (Survival Mode prompt)
void TickEffects(FQuestRun& R, float Dt)   // the runner's step: per-second pay (a 10 s effect of magnitude 2 pays 20, the first 2 one second in), then timed effects end (OpenSky magic.md)
{
	SurvivalAnswer(R);   // before the scripts run this step (OpenSky survival-mode.md)
	if (!(Dt > 0)) return;
	TArray<FPapObj> Keys, Due; R.Effects.GetKeys(Keys);
	for (const FPapObj& K : Keys)
	{
		FQuestRun::FEffect* E = R.Effects.Find(K); if (!E) continue;
		const float Was = E->Age; E->Age += Dt; E->Left = E->bConst ? 0.f : FMath::Max(0.f, E->Dur - E->Age);
		FMagicEffect M; const bool bM = Mgef(R, E->Mgef, M); const int32 Md = bM ? Mode(M, *E) : 0;
		if (bM && E->Fx >= 0 && FMath::FloorToInt(E->Age) > FMath::FloorToInt(Was))   // the entry's list again once a second: failing suspends (its held share back, its clock pays nothing), passing resumes (OpenSky magic.md)
		{
			const bool bOk = EffectPasses(R, *E); E = R.Effects.Find(K); if (!E) continue;
			if (bOk == E->bOff) { E->bOff = !bOk; if (Md == 2) Hold(R, *E, M, bOk); E = R.Effects.Find(K); if (!E) continue; }
		}
		if (bM && Md == 2 && M.Archetype == 32 && !E->bOff && E->Held != E->Mag * FMath::Min(1.f, E->Age))   // Accumulate Magnitude: grows from 0 to <MAG> in a straight line over 1 s (UESP Skyrim:Ward "about one second": OpenSky's estimate)
		{
			float To = E->Mag * FMath::Min(1.f, E->Age);
			static const bool bCap = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_WARD_CAP")) != TEXT("0");   // ward cap = strongest ward x (fMagicWardPowerMaxBase + Mult x Restoration) over every accumulate effect on the target's value (OpenSky magic-archetypes.md: its reading of the names). DK_WARD_CAP=0 off
			if (bCap)
			{
				float Top = E->Mag, Others = 0; FMagicEffect M2;
				for (const TPair<FPapObj, FQuestRun::FEffect>& O : R.Effects) if (!(O.Key == K) && O.Value.Target == E->Target && !O.Value.bOff && Mgef(R, O.Value.Mgef, M2) && M2.Archetype == 32 && M2.ActorValue == M.ActorValue) { Top = FMath::Max(Top, O.Value.Mag); Others += O.Value.Held; }
				const float Cap = Top * (GmstF(R, TEXT("fMagicWardPowerMaxBase"), 1.3f) + GmstF(R, TEXT("fMagicWardPowerMaxMult"), 0.f) * AvCur(R, E->Target, AvIndex(TEXT("Restoration"))));
				To = FMath::Clamp(Cap - Others, 0.f, To);
			}
			const float D = To - E->Held; E->Held = To;
			AvWrite(R, E->Target, M.ActorValue, [&](FQuestRun::FAvMods& S) { S.Temp += D; }); E = R.Effects.Find(K); if (!E) continue;
		}
		if (bM && Md == 3)
		{
			const int32 N = E->bConst ? FMath::FloorToInt(E->Age + 0.001f) : FMath::Min(FMath::FloorToInt(E->Age + 0.001f), FMath::FloorToInt(E->Dur + 0.001f));   // a second counts within a millisecond (OpenSky magic.md)
			if (E->bOff) E->Paid = FMath::Max(E->Paid, N);   // suspended: those seconds pass unpaid
			while (E && E->Paid < N) { ++E->Paid; Pay(R, FQuestRun::FEffect(*E), M); E = R.Effects.Find(K); }
		}
		if (E && !E->bConst && E->Age >= E->Dur - 0.001f) Due.Add(K);
	}
	for (const FPapObj& K : Due) EndEffect(R, K);
}
static bool AbilitiesOn() { static const bool b = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_ABILITIES")) != TEXT("0"); return b; }   // knob DK_ABILITIES=0: perk abilities, base perks' abilities and AddSpell abilities are not cast
static void PerkAbilities(FQuestRun& R, uint32 Ref, uint32 Perk, bool bOn)   // ability sections (PRKE type 1) give their SPEL while the perk is owned; marked with the perk, so losing it ends exactly those (OpenSky perks.md)
{
	FPerk P; const FRecordInfo* I = Rec(R, Perk); if (!I || !GameFiles::Perk(*R.G, *I, P)) return;
	const bool bHas = ActiveEffectsOn(R, Ref, [&](const FPapObj&, const FQuestRun::FEffect& X) { return X.Perk == Perk; }) > 0;
	if (!bOn) { EndWhere(R, [&](const FQuestRun::FEffect& X) { return X.Target == Ref && X.Perk == Perk; }); return; }
	if (bHas || !AbilitiesOn()) return;   // already given (seeded and added both ask)
	for (const FPerk::FEffect& E : P.Effects) if (E.Type == 1 && E.Form) CastSpell(R, E.Form, Ref, Ref, Perk);
}
static void SeedPerkAbilities(FQuestRun& R, uint32 Ref, const TArray<uint32>& Owned)   // the first ask about an actor's perks gives their abilities (OpenSky perks.md: seeded on first ask, not at cell build)
{
	if (!Ref || !AbilitiesOn() || Flag(R, Obj(Ref), TEXT("perk_abilities"))) return;
	SetSt(R, Obj(Ref), TEXT("perk_abilities"), FPapVal::Of(true));   // first: the casts below ask about perks again
	for (uint32 P : Owned) PerkAbilities(R, Ref, P, true);
}

// ---- Weapon hits through perks (OpenSky perk-entry-points.md "Weapon hits", melee-damage.md order; entry ids: xEdit wbEntryPointsEnum) ----
// applied = ((base ...) * sneak * perks * AttackDamageMult) * (1 - armour) + critical. The world gives the damage after weapon, skill and
// power bonus, the sneak factor (0 or 1 = not a sneak attack) and Kind (0 swing, 1 power attack, 2 bash, 3 arrow); it gets back the damage
// before its armour cut, and Crit, to add after that cut (the critical damage is not cut by armour or raised by tempering).
float StrikePerks(FQuestRun& R, uint32 Attacker, uint32 Weapon, uint32 Target, float Dmg, float Sneak, int32 Kind, float& Crit)
{
	Crit = 0;
	if (const FRef* X = R.Ref(Weapon)) Weapon = X->Base;   // a weapon is bound as its base form (OpenSky perks.md)
	TGuardValue<FStrikeCtx> Ctx(GStrike, FStrikeCtx{Attacker, Kind});
	const uint32 Hit[3] = {Attacker, Weapon, Target}, Two[2] = {Attacker, Target}, Def[3] = {Target, Attacker, Weapon};
	Dmg = PerkValue(R, Attacker, 0, Dmg, Hit);   // Calculate Weapon Damage (ponytail: on the damage after skill / power, the note puts it on the base: same for Multiply, off for Add)
	if (Sneak > 1.f) Dmg *= PerkValue(R, Attacker, 18, Sneak, Hit);   // Mod Sneak Attack Mult (Backstab, Deadly Aim)
	if (Kind == 1) Dmg = PerkValue(R, Attacker, 28, Dmg, Hit);        // Mod Power Attack Damage
	if (Kind == 2) Dmg = PerkValue(R, Attacker, 26, Dmg, Two);        // Mod Bashing Damage
	else Dmg = PerkValue(R, Attacker, 35, Dmg, Hit);                  // Mod Attack Damage: every swing and arrow
	Dmg = PerkValue(R, Target, 36, Dmg, Def);                         // Mod Incoming Damage: the struck actor's
	static const int32 AttackMult = AvIndex(TEXT("Attack Damage Mult")), CritAv = AvIndex(TEXT("Critical Chance"));
	Dmg *= AvCur(R, Attacker, AttackMult);                             // AttackDamageMult: "all physical damage from weapons, fists, and bashing" (UESP via OpenSky melee-damage.md)
	FWeapon Wp; const FRecordInfo* Wi = Kind != 2 && Weapon ? Rec(R, Weapon) : nullptr;
	if (Wi && GameFiles::Weapon(*Wi, Wp) && Wp.Skill >= 6 && Wp.Skill <= 8)   // the weapon's skill (6 One-Handed, 7 Two-Handed, 8 Archery: AvNames order)
	{
		static const int32 Mod[3] = {AvIndex(TEXT("One-Handed Modifier")), AvIndex(TEXT("Two-Handed Modifier")), AvIndex(TEXT("Marksman Modifier"))};
		static const int32 Pow[3] = {AvIndex(TEXT("One-Handed Power Modifier")), AvIndex(TEXT("Two-Handed Power Modifier")), AvIndex(TEXT("Marksman Power Modifier"))};
		const int32 k = Wp.Skill - 6; Dmg *= 1.f + (AvCur(R, Attacker, Mod[k]) + AvCur(R, Attacker, Pow[k])) / 100.f;   // worn enchantment + potion points, added first, as 1 + points / 100 (OpenSky item-enchantments.md)
	}
	if (Kind != 2 && Weapon)   // a bash is never a critical; an unarmed hit has no CRDT and is not a combat hit (CK wiki "Perk Entry Point")
	{
		const TArray<uint8> C = SubBytes(R, Weapon, TEXT("CRDT"));   // WEAP CRDT: damage u16 +0, % mult float +4 (xEdit wbDefinitionsTES5.pas WEAP)
		const float Chance = PerkValue(R, Attacker, 1, AvCur(R, Attacker, CritAv) * Rd<float>(C, 4, 1.f), Hit);   // Calculate My Critical Hit Chance, in percent, from the Critical Chance actor value x "% Mult"
		if (Chance > 0 && FMath::FRand() * 100.f < Chance) Crit = FMath::Max(0.f, PerkValue(R, Attacker, 2, float(Rd<uint16>(C, 0)), Hit));   // Calculate My Critical Hit Damage (the CRDT spell is not cast: OpenSky's rule)
		if (const uint32 Sp = PerkSpell(R, Attacker, 51, Hit)) CastSpell(R, Sp, Attacker, Target);   // Apply Combat Hit Spell: the first passing one lands (one per hit)
	}
	if (Kind == 2) if (const uint32 Sp = PerkSpell(R, Attacker, 52, Two)) CastSpell(R, Sp, Attacker, Target);   // Apply Bashing Spell
	return FMath::Max(0.f, Dmg);
}
float TargetArmorPerks(FQuestRun& R, uint32 Attacker, uint32 Weapon, uint32 Target, float Rating)   // Mod Target Damage Resistance (37): the struck actor's armour rating through the attacker's perks
{
	if (const FRef* X = R.Ref(Weapon)) Weapon = X->Base;
	const uint32 Hit[3] = {Attacker, Weapon, Target}; return PerkValue(R, Attacker, 37, Rating, Hit);
}
float BlockFortify(FQuestRun& R, uint32 Blocker)   // Block Modifier (worn) + Block Power Modifier (potion) points as 1 + points / 100, for the world's block cut (OpenSky item-enchantments.md)
{
	static const int32 Mod = AvIndex(TEXT("Block Modifier")), Pow = AvIndex(TEXT("Block Power Modifier"));
	return 1.f + (AvCur(R, Blocker, Mod) + AvCur(R, Blocker, Pow)) / 100.f;
}
static TArray<uint32> Find(FQuestRun& R, const FVector3f& At, float Radius, TFunctionRef<bool(const FRef&, const FRecordInfo*)> Fn)   // Game Script Find*: placed and made refs inside the radius (game units), not deleted (unchecked: moved actors, disabled ones)
{
	TArray<uint32> L; auto Try = [&](const FRef& X) { if (X.Flags & 0x20) return; if (FVector3f::Dist(FVector3f(X.Pos[0], X.Pos[1], X.Pos[2]), At) > Radius) return; if (Fn(X, Rec(R, X.Base))) L.Add(X.Form); };
	if (R.G) for (const TPair<uint32, FRef>& It : R.G->Refs) Try(It.Value);
	for (const TPair<uint32, FRef>& It : R.Made) Try(It.Value);
	return L;
}
static uint32 Nearest(FQuestRun& R, const TArray<uint32>& L, const FVector3f& At) { uint32 Best = 0; float D = FLT_MAX; for (uint32 F : L) if (const FRef* X = R.Ref(F)) { const float d = FVector3f::Dist(FVector3f(X->Pos[0], X->Pos[1], X->Pos[2]), At); if (d < D) { D = d; Best = F; } } return Best; }
static FVector3f ArgAt(FQuestRun& R, const TArray<FPapVal>& Args, int32 k) { return FVector3f(Arg(Args, k).AsFloat(), Arg(Args, k + 1).AsFloat(), Arg(Args, k + 2).AsFloat()); }

// ==== Crime, trade and crafting rules (2026-11-08). Rules: the OpenSky note named on each part (OpenSky's
// docs/engine notes); record layouts: xEdit wbDefinitionsTES5.pas, read from its source (not yet checked against the files by DumpRefs).
// Not tested in real Skyrim yet. The menus (not built) call the PapNatives functions here (declared in PexFile.h).
static const uint32 GoldId = 0xFu;   // Gold001 (Skyrim.esm 0000000F, as actor.getgoldamount)
static float GmstF(FQuestRun& R, const TCHAR* Name, float Def) { FActorRec D; const FRecordInfo* I = Rec(R, Gmst(R, Name)); return I && GameFiles::ActorRec(*I, D) && FMath::IsFinite(D.Value) ? D.Value : Def; }   // a game setting; not in the load order: Def (the CK wiki settings list's default)
static int32 PlayerLevel(FQuestRun& R) { return FMath::Max(1, St(R, Obj(R.Player), TEXT("level")).AsInt()); }
static int32 LevelOf(FQuestRun& R, uint32 Ref) { FPapVal V; float W = 0; Run(R, TEXT("actor.getlevel"), Obj(Ref), TArray<FPapVal>(), V, W); return FMath::Max(1, V.AsInt()); }
static uint32 ByEdid(FQuestRun& R, const TCHAR* E) { static TMap<FString, uint32> Got; if (const uint32* F = Got.Find(FString(E))) return *F; uint32 Id = 0; if (R.G) for (const TPair<uint32, FRecordInfo>& It : R.G->Records) if (It.Value.Edid == E) { Id = It.Key; break; } Got.Add(FString(E), Id); return Id; }   // a record by editor ID (keywords the rules name)
static TArray<FSpell::FEffect> EffectsOf(FQuestRun& R, uint32 Form)   // EFID + EFIT of a SPEL / ENCH / INGR / ALCH / SCRL, MGEF ids in load order
{
	FSpell S; const FRecordInfo* I = Rec(R, Form); if (!I) return S.Effects;
	GameFiles::Spell(*I, S);
	if (!LoadOrderIds(I->Sig)) for (FSpell::FEffect& Fx : S.Effects) Fx.Mgef = R.G->Global(I->Plugin, Fx.Mgef);
	return S.Effects;
}
static bool MagicHasKeyword(FQuestRun& R, uint32 Form, uint32 Kw)   // a SPEL / ENCH / SCRL / ALCH / INGR: its own KWDA, else any effect's MGEF keywords (OpenSky perks.md, EPMagic_SpellHasKeyword's rule)
{
	const FString S = Sig(R, Form);
	if (!Kw || (S != TEXT("SPEL") && S != TEXT("ENCH") && S != TEXT("SCRL") && S != TEXT("ALCH") && S != TEXT("INGR"))) return false;
	if (HasKeyword(R, Form, Kw)) return true;
	for (const FSpell::FEffect& Fx : EffectsOf(R, Form)) if (HasKeyword(R, Fx.Mgef, Kw)) return true;
	return false;
}

// -- Bounty ledger (OpenSky bounty-ledger.md): per crime faction a non-violent and a violent half, never below 0, kept in State on the
// faction. The total is what GetCrimeGold and a guard's fine mean; SetCrimeGold sets the non-violent half; paying clears both.
// ponytail: the seven crime counts per faction are not kept (no crime system reports crimes yet); CRVA crime values unused for the same reason.
static int32 Bounty(FQuestRun& R, uint32 Fac, int32 Half) { const int32 N = St(R, Obj(Fac), TEXT("crime_gold")).AsInt(), V = St(R, Obj(Fac), TEXT("crime_gold_violent")).AsInt(); return Half < 0 ? N + V : Half ? V : N; }   // Half: -1 total, 0 non-violent, 1 violent
static void SetBounty(FQuestRun& R, uint32 Fac, bool bViolent, int32 G) { SetSt(R, Obj(Fac), bViolent ? TEXT("crime_gold_violent") : TEXT("crime_gold"), FPapVal::Of(FMath::Max(0, G))); }
static uint32 CrimeFaction(FQuestRun& R, uint32 Ref) { const FPapVal V = St(R, Obj(Ref), TEXT("crime_faction")); return V.T != FPapVal::None ? V.O.Form : Id1(R, BaseOf(R, Ref), TEXT("CRIF")); }   // SetCrimeFaction, else NPC_ CRIF

// -- Stolen goods (OpenSky bounty-ledger.md "Stolen goods"): the mark follows the copies, kept per owner and item beside the count
// (State "stolen_<item>" on the owner). A move gives honest copies first and carries the stolen part along.
static FString StolenKey(uint32 It) { return FString::Printf(TEXT("stolen_%08X"), It); }
int32 StolenCount(FQuestRun& R, uint32 Owner, uint32 It) { return FMath::Clamp(St(R, Obj(Owner), *StolenKey(It)).AsInt(), 0, R.ItemsOf(Owner).FindRef(It)); }
static void SetStolen(FQuestRun& R, uint32 Owner, uint32 It, int32 N) { if (N > 0) SetSt(R, Obj(Owner), *StolenKey(It), FPapVal::Of(N)); else if (TMap<FString, FPapVal>* M = R.State.Find(Obj(Owner))) M->Remove(StolenKey(It)); }
void MarkStolen(FQuestRun& R, uint32 Owner, uint32 It, int32 N) { SetStolen(R, Owner, It, StolenCount(R, Owner, It) + N); }   // N copies the owner already holds become stolen (a take from an owned container)
// -- Item copies (OpenSky item-copies.md): per owner and item, the copies that differ from the record (FQuestRun::Copies:
// temper, trapped soul, charge, made enchantment), best first: higher temper, then a made enchantment, then a bigger soul (charge
// does not count, ties keep their order). Every held copy past the list is plain; a reader takes only as many as the owner holds.
// A placed item ref holds itself (one copy of its base). Temper: health 1.0 plain .. 1.6 Legendary (CK wiki SetItemHealthPercent).
using FCopy = FQuestRun::FItemCopy;
static int32 TemperLevel(const FCopy& C) { return FMath::Max(0, FMath::RoundToInt((C.Health - 1.f) * 10.f)); }
static bool Plain(const FCopy& C) { return C.Health <= 1.f && !C.Soul && !C.Ench && C.Charge < 0; }
static int32 Held(FQuestRun& R, uint32 Owner, uint32 It) { return R.ItemsOf(Owner).FindRef(It) + (R.Ref(Owner) && BaseOf(R, Owner) == It ? 1 : 0); }
static TArray<FCopy>* CopiesOf(FQuestRun& R, uint32 Owner, uint32 It)   // nullptr: every copy plain
{
	TMap<uint32, TArray<FCopy>>* M = R.Copies.Find(Owner); TArray<FCopy>* L = M ? M->Find(It) : nullptr;
	if (!L) return nullptr;
	const int32 H = Held(R, Owner, It); if (L->Num() > H) L->SetNum(H);   // fewer held than listed (a count changed elsewhere): the best stay
	if (L->IsEmpty()) { M->Remove(It); return nullptr; }
	return L;
}
static FCopy BestCopy(FQuestRun& R, uint32 Owner, uint32 It) { const TArray<FCopy>* L = CopiesOf(R, Owner, It); return L ? (*L)[0] : FCopy(); }   // the one an equip wears
static void AddCopies(FQuestRun& R, uint32 Owner, uint32 It, TArrayView<const FCopy> Add)
{
	if (!Owner || !It) return;
	TArray<FCopy>& L = R.Copies.FindOrAdd(Owner).FindOrAdd(It);
	for (const FCopy& C : Add) if (!Plain(C)) L.Add(C);
	L.StableSort([](const FCopy& A, const FCopy& B) { return A.Health != B.Health ? A.Health > B.Health : (A.Ench != 0) != (B.Ench != 0) ? A.Ench != 0 : A.Soul > B.Soul; });
	if (L.IsEmpty()) R.Copies[Owner].Remove(It);
}
static FCopy& OwnCopy(FQuestRun& R, uint32 Owner, uint32 It) { TArray<FCopy>* L = CopiesOf(R, Owner, It); if (L) return (*L)[0]; TArray<FCopy>& N = R.Copies.FindOrAdd(Owner).FindOrAdd(It); N.Insert(FCopy(), 0); return N[0]; }   // the best copy, to change (a plain one joins the list first)
void CarryCopies(FQuestRun& R, uint32 From, uint32 To, uint32 It, int32 N, int32 Has)   // N of Has copies leave From (before its count drops): the plainest first, so the owner keeps the best; To 0 = gone
{
	TArray<FCopy>* L = CopiesOf(R, From, It);
	const int32 Go = L ? FMath::Clamp(N - (Has - L->Num()), 0, L->Num()) : 0;
	if (Go <= 0) return;
	const TArray<FCopy> Moved(L->GetData() + L->Num() - Go, Go); L->SetNum(L->Num() - Go);
	if (L->IsEmpty()) R.Copies[From].Remove(It);
	AddCopies(R, To, It, Moved);
}
bool UseCharge(FQuestRun& R, uint32 Owner, uint32 Weapon, float Cost)   // a hit with an enchanted weapon spends the worn (best) copy's charge; false = empty (no enchantment fires)
{
	const float Full = float(Rd<uint16>(SubBytes(R, Weapon, TEXT("EAMT")), 0));   // WEAP EAMT u16 (xEdit wbEnchantment)
	const FCopy B = BestCopy(R, Owner, Weapon); const float Have = B.Charge >= 0 ? B.Charge : B.MaxCharge > 0 ? B.MaxCharge : Full;
	if (Have <= 0 || Cost <= 0) return Have > 0;
	OwnCopy(R, Owner, Weapon).Charge = FMath::Max(0.f, Have - Cost);
	return true;
}
int32 MoveItems(FQuestRun& R, uint32 From, uint32 To, uint32 It, int32 N, bool bClean, bool bStolenFirst)   // To 0 = used up; bClean: they arrive honest; bStolenFirst: crafting parts (OpenSky crafting.md); returns how many moved
{
	if (!It || !From || N <= 0) return 0;
	const int32 Has = R.ItemsOf(From).FindRef(It), S = StolenCount(R, From, It); N = FMath::Min(N, Has);
	if (N <= 0) return 0;
	const int32 Go = bStolenFirst ? FMath::Min(N, S) : FMath::Max(0, N - (Has - S));   // stolen copies among the moved ones
	CarryCopies(R, From, To, It, N, Has);   // every move carries its copies (OpenSky item-copies.md)
	{ TMap<uint32, int32>& Mine = R.ItemsOf(From); if ((Mine[It] -= N) <= 0) { Mine.Remove(It); if (Flag(R, Obj(From), *FString::Printf(TEXT("eq:%08X"), It))) Equip(R, Obj(From), It, false); } }   // the last copy out of a worn item unequips it (OpenSky inventory-state.md)
	SetStolen(R, From, It, S - Go);
	if (To) { R.ItemsOf(To).FindOrAdd(It) += N; if (Go && !bClean) MarkStolen(R, To, It, Go); }
	return N;
}

// -- Item value (OpenSky barter.md; UESP WEAP / ARMO): the record's value plus its enchantment's. Effect cost (OpenSky magic-records.md):
// base cost x (magnitude x duration / 10)^1.1, magnitude under 1 = 1, duration 0 = 10, truncated per effect. A tempered copy sells at x (1 + level / 6) (UESP, OpenSky crafting.md): BarterPrice.
static int32 EffectCost(FQuestRun& R, uint32 Mg, float Mag, float Dur) { FMagicEffect M; if (!Mgef(R, Mg, M)) return 0; return FMath::TruncToInt(M.BaseCost * FMath::Pow(FMath::Max(1.f, Mag) * (Dur > 0 ? Dur : 10.f) / 10.f, 1.1f)); }
static int32 EnchCost(FQuestRun& R, uint32 Ench)   // ENCH ENIT +0 cost under flag 1 No Auto-Calc (+4), else its effects' sum (xEdit ENCH)
{
	const TArray<uint8> B = SubBytes(R, Ench, TEXT("ENIT"));
	if (Rd<uint32>(B, 4) & 1) return Rd<int32>(B, 0);
	int32 C = 0; for (const FSpell::FEffect& Fx : EffectsOf(R, Ench)) C += EffectCost(R, Fx.Mgef, Fx.Magnitude, float(Fx.Duration));
	return C;
}
int32 ItemValue(FQuestRun& R, uint32 Item)
{
	FItem It; if (const FRecordInfo* I = Rec(R, Item)) GameFiles::Item(*I, It);
	const int32 V = int32(It.Value); const uint32 E = Id1(R, Item, TEXT("EITM"));
	if (!E) return V;
	const float Cost = float(EnchCost(R, E));
	if (Sig(R, Item) == TEXT("WEAP")) return V + FMath::FloorToInt(GmstF(R, TEXT("fEnchantmentPointsMult"), 0.12f) * Rd<uint16>(SubBytes(R, Item, TEXT("EAMT")), 0) + GmstF(R, TEXT("fEnchantmentEffectPointsMult"), 8.f) * Cost);   // EAMT u16 charge (xEdit wbEnchantment)
	return V + FMath::FloorToInt(Cost + 0.5f);
}

// -- Vendors (OpenSky vendor-factions.md; FACT: xEdit): the first membership whose FACT DATA has flag 0x4000 Vendor. VENC merchant chest
// (none: the vendor's own inventory), VEND buy / sell list (keyword FLST), VENV start hour u16, end hour u16, radius u16, 2 unknown,
// only buys stolen u8 (+8), not sell / buy u8 (+9). PLVD place (s32 type, u32 target: unproven layout, xEdit wbPLVD), VENV radius, CITC / CTDA.
struct FVendor { uint32 Fac = 0, Chest = 0, List = 0; int32 Start = 0, End = 0; bool bFence = false, bInvert = false; FString Why; };
static bool VendorOpen(FQuestRun& R, const FVendor& V);
static FString VendorPlace(FQuestRun& R, uint32 Actor, uint32 Fac, int32 Radius)   // "" = the place rule holds (OpenSky vendor-factions.md "Place and conditions"); a world we cannot ask never refuses
{
	const TArray<uint8> P = SubBytes(R, Fac, TEXT("PLVD")); if (P.Num() < 8) return FString();
	const int32 Type = Rd<int32>(P, 0); const uint32 Target = R.G ? R.G->Global(Rec(R, Fac)->Plugin, Rd<uint32>(P, 4)) : 0u;   // types unproven: 0 near ref, 1 in cell, 6 near linked ref (keyword), 12 anywhere
	auto Near = [&](uint32 To) { if (Radius <= 0 || !To) return true; FPapVal D; float W = 0; return !World(R, TEXT("objectreference.getdistance"), Obj(Actor), {FPapVal::Of(Obj(To))}, D, W) || D.AsFloat() <= Radius; };
	if (Type == 1) { const FRef* X = R.Ref(Actor); return !X || !Target || X->Cell == Target ? FString() : TEXT("vendorNotInPlace"); }
	if (Type == 0) return Near(Target) ? FString() : TEXT("vendorNotInPlace");
	if (Type == 6) { FPapVal L; float W = 0; if (World(R, TEXT("objectreference.getlinkedref"), Obj(Actor), {FPapVal::Of(Obj(Target))}, L, W) && !Near(R.RefOf(L.O))) return TEXT("vendorNotInPlace"); }
	return FString();   // ponytail: 2 package start, 3 editor location, aliases and the rest never refuse
}
static bool VendorOf(FQuestRun& R, uint32 Actor, FVendor& V)   // the first vendor faction whose hours, place and conditions hold; none: the first one, its refusal in V.Why
{
	static const bool bAll = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_VENDOR_RULES")) != TEXT("0");   // 0 = the first vendor faction, no place / condition check (old way)
	bool bAny = false; FVendor First;
	for (const TPair<uint32, int32>& F : Facs(R, Actor))
		if (F.Value >= 0 && (Rd<uint32>(SubBytes(R, F.Key, TEXT("DATA")), 0) & 0x4000))
		{
			const TArray<uint8> B = SubBytes(R, F.Key, TEXT("VENV"));
			FVendor X; X.Fac = F.Key; X.Chest = Id1(R, F.Key, TEXT("VENC")); X.List = Id1(R, F.Key, TEXT("VEND"));
			X.Start = Rd<uint16>(B, 0); X.End = Rd<uint16>(B, 2); X.bFence = Rd<uint8>(B, 8) != 0; X.bInvert = Rd<uint8>(B, 9) != 0;
			if (!bAll) { V = X; return true; }
			if (!VendorOpen(R, X)) X.Why = TEXT("vendorClosed");
			else if (const FRecordInfo* I = Rec(R, F.Key); I && !R.Pass(GameFiles::Conditions(*R.G, *I), Actor, 0)) X.Why = TEXT("vendorConditions");   // FACT CITC / CTDA, the vendor as subject
			else X.Why = VendorPlace(R, Actor, F.Key, Rd<uint16>(B, 4));
			if (X.Why.IsEmpty()) { V = X; return true; }
			if (!bAny) { First = X; bAny = true; }
		}
	if (bAny) V = First;
	return bAny;
}
static bool VendorOpen(FQuestRun& R, const FVendor& V)   // the start hour in, the end hour out; equal = never (CK wiki "Creating a Merchant": 0-0 offers nothing); a start after the end wraps midnight
{
	const double H = FMath::Fmod(R.GameDays, 1.0) * 24.0;
	if (V.Start == V.End) return false;
	return V.Start < V.End ? H >= V.Start && H < V.End : H >= V.Start || H < V.End;
}
static void FlatList(FQuestRun& R, uint32 L, TSet<uint32>& Out, int32 D) { if (D > 8) return; TArray<uint32> E = Ids(R, L, TEXT("LNAM")); if (const TArray<uint32>* A = R.AddedForms.Find(L)) E.Append(*A); for (uint32 F : E) if (Sig(R, F) == TEXT("FLST")) FlatList(R, F, Out, D + 1); else Out.Add(F); }   // a FLST with its nested lists and scripts' AddForm
static bool VendorTrades(FQuestRun& R, const FVendor& V, uint32 Item)   // an item with one of the list's keywords (Not Sell/Buy: one with none of them); no list: no keyword limit
{
	if (Item == GoldId) return false;
	if (!V.List) return true;
	TSet<uint32> K; FlatList(R, V.List, K, 0);
	bool bHit = false; for (uint32 Kw : Ids(R, Item, TEXT("KWDA"))) bHit |= K.Contains(Kw);
	return bHit != V.bInvert;
}
static uint32 VendorStock(FQuestRun& R, uint32 Merchant, const FVendor& V)   // whose inventory it sells from; a chest stocked iDaysToRespawnVendor (2) game days ago starts again from its CNTO ("Restocking")
{
	if (!V.Chest) return Merchant;
	const FPapVal Was = St(R, Obj(V.Chest), TEXT("stocked"));
	if (Was.T == FPapVal::None || R.GameDays - Was.AsFloat() >= GmstF(R, TEXT("iDaysToRespawnVendor"), 2.f))
	{
		if (Was.T != FPapVal::None) R.Items.Remove(V.Chest);
		SetSt(R, Obj(V.Chest), TEXT("stocked"), FPapVal::Of(float(R.GameDays)));
	}
	return V.Chest;
}
static float TemperValue(FQuestRun& R, uint32 Owner, uint32 It) { const TArray<FCopy>* L = CopiesOf(R, Owner, It); return L && L->Num() >= Held(R, Owner, It) ? 1.f + TemperLevel(L->Last()) / 6.f : 1.f; }   // the copy that leaves first
int32 BarterPrice(FQuestRun& R, uint32 Merchant, uint32 Item, bool bBuy)   // UESP Skyrim:Speech "Prices" (OpenSky barter.md); a setting missing or not above 0: the vanilla default
{
	auto Pos = [&](const TCHAR* N, float Def) { const float V = GmstF(R, N, Def); return V > 0 ? V : Def; };
	const float Hi = Pos(TEXT("fBarterMax"), 3.3f), Lo = Pos(TEXT("fBarterMin"), 2.f), Value = float(ItemValue(R, Item)) * (bBuy ? 1.f : TemperValue(R, R.Player, Item));   // the copy the player would hand over (the plainest); vendors hold plain stock (ponytail)
	const float F = Hi - (Hi - Lo) * FMath::Clamp(AvCur(R, R.Player, 17), 0.f, 100.f) / 100.f;   // Speech; above 100 no effect
	const uint32 Sub[2] = {R.Player, Merchant};   // condition tabs of 8 / 60: perk owner, target = the merchant (UESP "Perk Effect Types" via OpenSky); the item is not a subject
	return bBuy ? FMath::RoundToInt(FMath::Max(Value * PerkValue(R, R.Player, 8, 1.f, Sub) * F, Value * Pos(TEXT("fMinBuyMult"), 1.05f)))   // Mod Buy Prices (8)
	            : FMath::RoundToInt(FMath::Min(Value * PerkValue(R, R.Player, 60, 1.f, Sub) / F, Value * Pos(TEXT("fBarterSellMax"), 0.95f)));   // Mod Sell Prices (60)
}
bool QuestItem(FQuestRun& R, uint32 Item);
uint32 VendorBox(FQuestRun& R, uint32 Merchant) { FVendor V; return VendorOf(R, Merchant, V) ? VendorStock(R, Merchant, V) : 0; }   // the barter menu: whose goods (DovahHud TickTrade)
FString Barter(FQuestRun& R, uint32 Merchant, uint32 Item, int32 N, bool bBuy, int32* Paid, bool bForLess)   // one exchange, every check before anything moves; "" = done, else the refusal (OpenSky barter.md names; notVendor is ours)
{
	FVendor V;
	if (N <= 0) return TEXT("nonPositiveCount");
	if (!VendorOf(R, Merchant, V)) return TEXT("notVendor");
	if (!V.Why.IsEmpty()) return V.Why;   // hours, place or conditions of the first vendor faction (none held)
	if (!VendorOpen(R, V)) return TEXT("vendorClosed");
	if (!bBuy && QuestItem(R, Item)) return TEXT("questItem");   // a Quest Object alias item is never sold (OpenSky inventory-menu.md)
	if (!VendorTrades(R, V, Item)) return TEXT("vendorDoesNotTrade");
	const uint32 Box = VendorStock(R, Merchant, V), From = bBuy ? Box : R.Player, To = bBuy ? R.Player : Box;
	if (R.ItemsOf(From).FindRef(Item) < N) return bBuy ? TEXT("notStocked") : TEXT("notCarried");
	if (!bBuy && !V.bFence && R.ItemsOf(R.Player).FindRef(Item) - StolenCount(R, R.Player, Item) < N) return TEXT("vendorRefusesStolen");
	const int64 Price = int64(BarterPrice(R, Merchant, Item, bBuy)) * N;
	if (Price > MAX_int32) return TEXT("priceOutOfRange");
	const int32 Has = R.ItemsOf(To).FindRef(GoldId);
	if (Has < Price && (bBuy || !bForLess)) return bBuy ? TEXT("playerCannotAfford") : TEXT("merchantCannotAfford");   // the HUD asks (sNotEnoughVendorGold); confirmed: bForLess sells for all its gold
	const int32 Gold = int32(FMath::Min<int64>(Price, Has));
	MoveItems(R, From, To, Item, N, true, false);   // a vendor's goods reach the buyer honest; a fence takes stolen goods in as honest
	if (Gold > 0) MoveItems(R, To, From, GoldId, Gold, true, false);
	if (Paid) *Paid = Gold;
	{ FPapVal X; float W = 0; World(R, TEXT("game.advanceskill"), Obj(0), {FPapVal::Of(FString(SkillName(11))), FPapVal::Of(float(ItemValue(R, Item)))}, X, W); }   // Speech XP: one copy's base value per trade (OpenSky skill-advancement.md; UESP Leveling)
	return FString();
}

// -- Training (OpenSky training.md; UESP Skyrim:Trainers): NPC_ CNAM class, CLAS DATA +4 teaches (skill 0-17, s8), +5 maximum training
// level (xEdit CLAS). One session; "" = done, else the HUD notice's setting name.
FString Train(FQuestRun& R, uint32 Trainer)
{
	const TArray<uint8> D = SubBytes(R, Id1(R, BaseOf(R, Trainer), TEXT("CNAM")), TEXT("DATA"));
	const int32 Skill = Rd<int8>(D, 4, -1), Top = Rd<uint8>(D, 5);
	if (Skill < 0 || Skill > 17 || Top <= 0) return TEXT("notTrainer");
	const int32 Av = 6 + Skill, Lvl = FMath::FloorToInt(AvBase(R, R.Player, Av));
	const FPapObj P = Obj(R.Player);
	if (St(R, P, TEXT("train_level")).AsInt() != PlayerLevel(R)) { SetSt(R, P, TEXT("train_level"), FPapVal::Of(PlayerLevel(R))); SetSt(R, P, TEXT("train_sessions"), FPapVal::Of(0)); }   // five per character level; a level-up resets (no setting holds the 5)
	if (St(R, P, TEXT("train_sessions")).AsInt() >= 5) return TEXT("sCanNotTrainAnymore");
	if (Lvl >= Top) return TEXT("sCanNotTrainHigher");
	const float Tier = Lvl > 75 ? GmstF(R, TEXT("iTrainingMasterCost"), 5.f) : Lvl > 50 ? GmstF(R, TEXT("iTrainingExpertCost"), 3.f) : 1.f;
	const int32 Cost = FMath::RoundToInt(GmstF(R, TEXT("fTrainingMultCost"), 10.f) * Tier * Lvl + 50.f);   // the 50 is in no setting (UESP's formulas)
	if (R.ItemsOf(R.Player).FindRef(GoldId) < Cost) return TEXT("sInsufficientGoldToTrain");
	MoveItems(R, R.Player, Trainer, GoldId, Cost, true, false);
	AvWrite(R, R.Player, Av, [](FQuestRun::FAvMods& S) { S.Base += 1.f; });   // ponytail: one skill level straight, not one level's worth of experience (the XP store is the world's)
	{ FPapVal V; float W = 0; World(R, TEXT("game.incrementskill"), Obj(0), {FPapVal::Of(FString(SkillName(Skill)))}, V, W); }   // the world's skill store (ADovahWorld SkillLv) moves too, so the skills menu and UseSkill see the session
	SetSt(R, P, TEXT("train_sessions"), FPapVal::Of(St(R, P, TEXT("train_sessions")).AsInt() + 1));
	++R.Stats.FindOrAdd(TEXT("training sessions"));   // the "Training Sessions" misc stat (OpenSky training.md), read by Game.QueryStat
	return FString();
}

// -- Speech checks (OpenSky speech-checks.md; UESP Skyrim:Speech): the bribe price and the intimidation check. Condition tabs: player, NPC (unproven order).
static int32 BribeAmount(FQuestRun& R, uint32 Who)
{
	const float Moral = AvCur(R, Who, 3) * GmstF(R, TEXT("fBribeMoralityMult"), 1.f) + 1.f;   // Morality (actor value 3)
	const float Base = FMath::Max(0.f, LevelOf(R, Who) * GmstF(R, TEXT("fBribeNPCLevelMult"), 0.1f) + PlayerLevel(R) - (AvCur(R, R.Player, 17) - AvCur(R, Who, 17) - 100.f) * GmstF(R, TEXT("fBribeSpeechcraftMult"), 0.1f));
	const uint32 Sub[2] = {R.Player, Who};
	return FMath::RoundToInt(FMath::RoundToFloat(FMath::Pow(Base, GmstF(R, TEXT("fBribeCostCurve"), 1.4f)) * GmstF(R, TEXT("fBribeScale"), 0.5f) * Moral) * PerkValue(R, R.Player, 46, 1.f, Sub));   // Mod Bribe Amount (46)
}
static bool IntimidateWins(FQuestRun& R, uint32 Who)
{
	static const TCHAR* Conf[5] = {TEXT("Cowardly"), TEXT("Cautious"), TEXT("Average"), TEXT("Brave"), TEXT("Foolhardy")};
	static const float Def[5] = {0.f, 0.5f, 1.f, 1.5f, 100.f};
	const uint32 Sub[2] = {R.Player, Who};
	const float Mine = PlayerLevel(R) * FMath::Pow(1.f + FMath::Max(-1.f, (AvCur(R, R.Player, 17) - AvCur(R, Who, 17)) / 100.f), GmstF(R, TEXT("fIntimidateSpeechcraftCurve"), 1.5f)) * PerkValue(R, R.Player, 43, 1.f, Sub);   // Mod Player Intimidation (43)
	const int32 c = FMath::Clamp(FMath::RoundToInt(AvCur(R, Who, 1)), 0, 4);   // Confidence (actor value 1): 0 Cowardly .. 4 Foolhardy
	return Mine > LevelOf(R, Who) * GmstF(R, *(FString(TEXT("fIntimidateConfidenceMult")) + Conf[c]), Def[c]);
}

// -- Soul trap (OpenSky soul-trap.md; UESP Skyrim:Souls, Soul Trap (effect)). Soul sizes as SLGM SOUL / SLCP: 1 Petty .. 5 Grand
// (unproven: xEdit's wbSoulGemEnum not found in the source read); 6 = black here. A filled gem that has no NAM0 (filled record) is kept as
// a copy of that gem with its soul (item copies, above). Only the player's gems are filled.
static int32 SoulOf(FQuestRun& R, uint32 Victim)
{
	const uint32 Kw = ByEdid(R, TEXT("ActorTypeNPC"));   // CK wiki GetIsCreature: this keyword tells an NPC; on the base or its race
	if (Kw && (HasKeyword(R, Victim, Kw) || Ids(R, Npc(R, Victim).Race, TEXT("KWDA")).Contains(Kw))) return 6;
	const int32 L = LevelOf(R, Victim);
	return L >= GmstF(R, TEXT("iGrandSoulActorLevel"), 38.f) ? 5 : L >= GmstF(R, TEXT("iGreaterSoulActorLevel"), 28.f) ? 4 : L >= GmstF(R, TEXT("iCommonSoulActorLevel"), 16.f) ? 3 : L >= GmstF(R, TEXT("iLesserSoulActorLevel"), 4.f) ? 2 : 1;
}
static int32 FilledCopies(FQuestRun& R, uint32 Owner, uint32 Gem) { int32 N = 0; if (const TArray<FCopy>* L = CopiesOf(R, Owner, Gem)) for (const FCopy& C : *L) N += C.Soul > 0; return N; }
uint32 FillSoulGem(FQuestRun& R, uint32 Owner, int32 Soul)   // the smallest empty carried gem that holds it (a tie: white before black, OpenSky's rule); 0 = none fits (sSoulGemTooSmall)
{
	uint32 Best = 0; int32 BestCap = MAX_int32; bool bBestBlack = true;
	for (const TPair<uint32, int32>& It : R.ItemsOf(Owner))
	{
		const FRecordInfo* I = Rec(R, It.Key);
		if (!I || I->Sig != TEXT("SLGM") || Rd<uint8>(SubBytes(R, It.Key, TEXT("SOUL")), 0) != 0 || It.Value - FilledCopies(R, Owner, It.Key) <= 0) continue;
		const bool bBlack = (I->Flags & 0x20000) != 0;   // record flag 17 Can Hold NPC Soul (xEdit SLGM): holds any soul
		const int32 Cap = bBlack ? 5 : Rd<uint8>(SubBytes(R, It.Key, TEXT("SLCP")), 0);
		if (Soul == 6 ? !bBlack : Cap < Soul) continue;
		if (Cap < BestCap || (Cap == BestCap && bBestBlack && !bBlack)) { Best = It.Key; BestCap = Cap; bBestBlack = bBlack; }
	}
	if (!Best) return 0;
	const uint32 Full = Id1(R, Best, TEXT("NAM0"));   // SLGM NAM0: the filled record it becomes when filled to capacity (UESP SLGM)
	if (Full && (Soul == 6 || Soul >= BestCap)) { MoveItems(R, Owner, 0, Best, 1, true, false); R.ItemsOf(Owner).FindOrAdd(Full) += 1; return Full; }
	FCopy C; C.Soul = Soul; AddCopies(R, Owner, Best, MakeArrayView(&C, 1));
	return Best;
}
static void SoulTrapOnDeath(FQuestRun& R, uint32 Victim)   // a dying actor under a Soul Trap effect (MGEF archetype 23, xEdit) cast by the player fills one of the player's gems (CK wiki "Magic Effect")
{
	for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects)
	{
		FMagicEffect M;
		if (E.Value.Target != Victim || E.Value.Caster != R.Player || !Mgef(R, E.Value.Mgef, M) || M.Archetype != 23) continue;
		Told(FillSoulGem(R, R.Player, SoulOf(R, Victim)) ? TEXT("soul trap: sSoulCaptured") : TEXT("soul trap: sSoulGemTooSmall"));   // ponytail: the HUD notice is logged only
		return;
	}
}

// -- Alchemy (OpenSky alchemy.md; UESP Skyrim:Alchemy): the effects at least two chosen ingredients list, each at its version costliest at
// power 1; power = fAlchemyIngredientInitMult x (1 + (fAlchemySkillFactor - 1) x skill / 100) through Mod Alchemy Effectiveness (66).
// ponytail: the EPAlchemy conditions' brew-in-progress subject is not built (tabs past 0 skipped, logged); the made potion record is the caller's.
static void LearnEffect(FQuestRun& R, uint32 Ingr, int32 k) { if (k >= 0 && k < 4) SetSt(R, Obj(Ingr), *FString::Printf(TEXT("known:%d"), k), FPapVal::Of(true)); }   // as ingredient.learneffect
bool Brew(FQuestRun& R, TArrayView<const uint32> Ingredients, FBrew& Out)
{
	Out = FBrew();
	struct FBest { float Mag = 0, Dur = 0; int32 Cost = -1, Seen = 0; };
	TMap<uint32, FBest> By;
	for (uint32 In : Ingredients)
	{
		TSet<uint32> Once;
		for (const FSpell::FEffect& Fx : EffectsOf(R, In))
		{
			if (Once.Contains(Fx.Mgef)) continue;
			Once.Add(Fx.Mgef); FBest& Bt = By.FindOrAdd(Fx.Mgef); ++Bt.Seen;
			const int32 C = EffectCost(R, Fx.Mgef, Fx.Magnitude, float(Fx.Duration));
			if (C > Bt.Cost) { Bt.Mag = Fx.Magnitude; Bt.Dur = float(Fx.Duration); Bt.Cost = C; }
		}
	}
	const float Power = GmstF(R, TEXT("fAlchemyIngredientInitMult"), 4.f) * (1.f + (GmstF(R, TEXT("fAlchemySkillFactor"), 1.5f) - 1.f) * AvCur(R, R.Player, 16) / 100.f);   // Alchemy (actor value 16)
	const uint32 Sub[1] = {R.Player};
	float Bare = 0;   // the same costs at the skill alone: the skill use (UESP Skyrim:Leveling)
	{ int32 Top = -1; for (const TPair<uint32, FBest>& It : By) { FMagicEffect M; if (It.Value.Seen >= 2 && Mgef(R, It.Key, M) && It.Value.Cost > Top) { Top = It.Value.Cost; GBrewPoison = (M.Flags & 1) ? 1 : 0; } } }   // EPAlchemyGetMakingPoison: the costliest effect decides (ponytail: by the ingredients' costs, before perks)
	for (const TPair<uint32, FBest>& It : By)
	{
		FMagicEffect M; if (It.Value.Seen < 2 || !Mgef(R, It.Key, M)) continue;
		auto At = [&](float P, float& Mag, float& Dur) { Mag = (M.Flags & (1u << 21)) ? FMath::RoundToFloat(It.Value.Mag * P) : It.Value.Mag; Dur = (M.Flags & (1u << 22)) ? FMath::RoundToFloat(It.Value.Dur * P) : It.Value.Dur; };   // MGEF flags 21 Power Affects Magnitude, 22 Duration (xEdit)
		FBrew::FFx F; F.Mgef = It.Key; F.bHostile = (M.Flags & 1) != 0;
		GBrewMgef = It.Key; At(PerkValue(R, R.Player, 66, Power, Sub), F.Mag, F.Dur); GBrewMgef = 0; F.Cost = EffectCost(R, It.Key, F.Mag, F.Dur);   // the effect bound for EPAlchemyEffectHasKeyword
		float Mb, Db; At(Power, Mb, Db); Bare += EffectCost(R, It.Key, Mb, Db);
		Out.Effects.Add(F);
	}
	GBrewPoison = -1;
	if (Out.Effects.IsEmpty()) { Out.SkillUse = GmstF(R, TEXT("fWortFailSkillUseMagnitude"), 5.f); return false; }   // the ingredients are still used up (the caller); sPotionCreationFailed
	Out.Effects.Sort([](const FBrew::FFx& X, const FBrew::FFx& Y) { return X.Cost > Y.Cost; });
	Out.bPoison = Out.Effects[0].bHostile;   // the costliest effect decides
	if (PerkValue(R, R.Player, 73, 0.f, Sub) > 0) { const bool bP = Out.bPoison; Out.Effects.RemoveAll([bP](const FBrew::FFx& X) { return X.bHostile != bP; }); }   // Purify Alchemy Ingredients (73)
	for (const FBrew::FFx& X : Out.Effects) Out.Value += X.Cost;
	Out.Count = FMath::Max(1, FMath::RoundToInt(PerkValue(R, R.Player, 89, 1.f, Sub)));   // Mod Potions Created (89)
	Out.SkillUse = Bare + 1.f;
	for (uint32 In : Ingredients) { const TArray<FSpell::FEffect> L = EffectsOf(R, In); for (int32 k = 0; k < L.Num() && k < 4; ++k) if (By.FindRef(L[k].Mgef).Seen >= 2) LearnEffect(R, In, k); }   // brewing teaches every shared effect
	return true;
}
void EatLearn(FQuestRun& R, uint32 Ingr)   // the player eats an ingredient: its first effect, or the first N by Mod Initial Ingredient Effects Learned (72) (OpenSky alchemy.md; UESP Experimenter)
{
	const uint32 Sub[2] = {R.Player, Ingr};
	const int32 N = FMath::Clamp(FMath::RoundToInt(PerkValue(R, R.Player, 72, 1.f, Sub)), 1, 4);
	for (int32 k = 0; k < N; ++k) LearnEffect(R, Ingr, k);
}

// -- Made items (OpenSky alchemy.md "The made item", enchanting.md, ess.md "Created Objects"): no plugin holds a brewed potion or a
// made enchantment, so each becomes a record of our own in Game.Records (Plugin = FGameData::MadePlugin: its FormIDs are load order
// already), FormIDs in mod index 0xFF from 0xFF800000 up (potions / poisons) and 0xFF600000 up (enchantments). The same record bytes
// = the same item, so two brews with the same effects stack. Everything that reads records (names, weight, value, use, saves) then
// works unchanged. Knob DK_MADE_ITEMS=0: brewing gives the old stand-in (the first ALCH with the same first effect).
static void PutSub(TArray<uint8>& Raw, const char* Sig, const void* D, int32 N) { const uint16 L = uint16(N); Raw.Append((const uint8*)Sig, 4); Raw.Append((const uint8*)&L, 2); Raw.Append((const uint8*)D, N); }
uint32 MakeForm(FGameData& G, const FString& Sig, const TArray<uint8>& Raw, int32 Plugin)
{
	const uint32 First = Sig == TEXT("ENCH") ? 0xFF600000u : Sig == TEXT("ALCH") ? 0xFF800000u : 0xFF400000u;   // ours: enchanted weapons / apparel from 0xFF400000 (OpenSky keeps them as item copies)
	uint32 Next = First;
	for (const TPair<uint32, FRecordInfo>& It : G.Records)
		if ((It.Key >> 24) == 0xFF && It.Value.Sig == Sig && It.Value.Plugin == Plugin)
		{
			if (It.Value.Raw == Raw) return It.Key;                                                  // the same item again: it stacks
			if (It.Key >= Next && It.Key < First + 0x200000u) Next = It.Key + 1;
		}
	FRecordInfo& R = G.Records.Add(Next);
	R.Sig = Sig; R.Raw = Raw; R.Plugin = Plugin;
	return Next;
}
uint32 MakePotion(FGameData& G, const FBrew& B, const FString& Name, const FString& Model)
{
	TArray<uint8> Raw, Full;
	for (const TCHAR C : Name) Full.Add(C < 256 ? uint8(C) : uint8('?')); Full.Add(0);   // 8-bit text, as GameFiles::Cp1252 reads it (ponytail: 0x80-0x9F letters not mapped back)
	PutSub(Raw, "FULL", Full.GetData(), Full.Num());
	if (!Model.IsEmpty()) { FTCHARToUTF8 M(*Model); TArray<uint8> Md((const uint8*)M.Get(), M.Length()); Md.Add(0); PutSub(Raw, "MODL", Md.GetData(), Md.Num()); }   // ours: the matching vanilla potion's bottle (OpenSky: no world model)
	const float Weight = 0.5f; PutSub(Raw, "DATA", &Weight, 4);                                   // every made item weighs 0.5
	struct { int32 Value; uint32 Flags, Addiction; float Chance; uint32 Sound; } Enit = {B.Value, B.bPoison ? 0x20000u : 0u, 0, 0.f, 0};   // ENIT (UESP ALCH): value, flags (0x20000 Poison: unproven, the same bit IsPoison reads), addiction, chance, use sound
	PutSub(Raw, "ENIT", &Enit, 20);
	for (const FBrew::FFx& F : B.Effects)
	{
		PutSub(Raw, "EFID", &F.Mgef, 4);
		struct { float Mag; uint32 Area, Dur; } Efit = {F.Mag, 0, uint32(FMath::Max(0.f, F.Dur))};   // EFIT: magnitude, area, duration (GameFiles::Spell's layout)
		PutSub(Raw, "EFIT", &Efit, 12);
	}
	const uint32 Id = MakeForm(G, TEXT("ALCH"), Raw);
	if (FRecordInfo* R = G.Records.Find(Id); R && !Model.IsEmpty()) R->Model = Model;
	return Id;
}

// -- Enchanting (OpenSky enchanting.md; UESP Skyrim:Enchanting Effects). A made enchantment and a weapon's charge live on the copy
// (item copies: FItemCopy Ench / Charge, UseCharge); making one (the menu) and recharging are not built; skill experience is the caller's.
float EnchantPower(FQuestRun& R, uint32 Base, uint32 Item, int32 Soul)   // the magnitude factor; apparel x the soul (1 Petty .. 5 Grand, 6 black = grand); a weapon's soul sets its charge instead
{
	static const float SoulMult[7] = {0.f, 1.f / 12, 1.f / 6, 1.f / 3, 2.f / 3, 1.f, 1.f};
	const float S = AvCur(R, R.Player, 23) / 100.f;   // Enchanting as it is now (the unpatched game: Fortify Enchanting counts)
	const uint32 Sub[3] = {R.Player, Base, Item};   // tabs of 77: perk owner, enchantment, item (UESP "Perk Effect Types" via OpenSky)
	return (Sig(R, Item) == TEXT("WEAP") ? 1.f : SoulMult[FMath::Clamp(Soul, 0, 6)]) * (1.f + S * (S - 0.14f) / 3.4f) * PerkValue(R, R.Player, 77, 1.f, Sub);   // Mod Enchantment Power (77)
}
float ChargePerUse(FQuestRun& R, uint32 Wielder, float BaseCost) { return 3.f * FMath::Pow(BaseCost, 1.1f) * (1.f - FMath::Sqrt(FMath::Clamp(AvCur(R, Wielder, 23), 0.f, 199.f) / 200.f)); }   // a made enchantment, the wielder's Enchanting at the moment of use
static uint32 BaseEnchantment(FQuestRun& R, uint32 E) { for (int32 d = 0; d < 16; ++d) { const TArray<uint32> B = Ids(R, E, TEXT("ENIT"), 36, 28); if (B.IsEmpty() || !B[0] || B[0] == E) break; E = B[0]; } return E; }   // ENIT +28 Base Enchantment, followed to its last link (xEdit ENCH)
FString Disenchant(FQuestRun& R, uint32 Item)   // "" = learnt and the item destroyed; known bases kept as State "ench_known_<base>" on the player
{
	const uint32 E = Id1(R, Item, TEXT("EITM"));
	if (!E || R.ItemsOf(R.Player).FindRef(Item) <= 0) return TEXT("notEnchanted");
	if (HasKeyword(R, Item, ByEdid(R, TEXT("MagicDisallowEnchanting"))) || HasKeyword(R, Item, ByEdid(R, TEXT("WeapTypeStaff")))) return TEXT("cannotDisenchant");
	const FString K = FString::Printf(TEXT("ench_known_%08X"), BaseEnchantment(R, E));
	if (Flag(R, Obj(R.Player), *K)) return TEXT("alreadyKnown");   // only one item per effect
	SetSt(R, Obj(R.Player), *K, FPapVal::Of(true));
	MoveItems(R, R.Player, 0, Item, 1, true, false);
	return FString();
}
// Making an enchantment (OpenSky enchanting.md "Which base fits which item", "Strength", "Weapon charge", "Where a made enchantment
// lives"): Item = a carried weapon / apparel with no enchantment; Bases = known bases (ench_known_*), at most perk entry 80 (default 1);
// Gem = a carried soul gem with a soul (a filled record's SOUL, else a filled copy). Each base's effects at its power (EnchantPower;
// Power Affects Magnitude / Duration flags 21 / 22, rounded down); a weapon's soul sets its charge (250 / 500 / 1000 / 2000 / 3000,
// black = grand) and too small a soul lowers the power until one use costs it all. Made: an ENCH of our own (0xFF600000 up, load-order
// FormIDs; the base's effect conditions are not copied) and the item as a record of our own (0xFF400000 up: its record bytes with
// EITM -> that ENCH, EAMT = the charge), so hits, charge, value and saves read it unchanged. "" = made (Out = the new item), else the
// refusal. Unproven: ENIT offsets (cost 0, flags 4, cast type 8 (0 constant, 1 fire and forget), amount 12, target 16 (1 touch =
// contact), type 20, base 28, worn restrictions 32: xEdit's layout via OpenSky enchantments.md). ponytail: no magnitude slider, no
// rename, the item's temper copy is not carried over.
FString EnchantItem(FQuestRun& R, FGameData& G, uint32 Item, TArrayView<const uint32> Bases, uint32 Gem, uint32& Out)
{
	Out = 0;
	const FRecordInfo* It = Rec(R, Item);
	if (!It || R.ItemsOf(R.Player).FindRef(Item) <= 0 || (It->Sig != TEXT("WEAP") && It->Sig != TEXT("ARMO"))) return TEXT("notEnchantable");
	if (Id1(R, Item, TEXT("EITM")) || HasKeyword(R, Item, ByEdid(R, TEXT("MagicDisallowEnchanting"))) || HasKeyword(R, Item, ByEdid(R, TEXT("WeapTypeStaff")))) return TEXT("alreadyEnchanted");
	const bool bWeapon = It->Sig == TEXT("WEAP");
	const uint32 Sub[1] = {R.Player};
	if (Bases.IsEmpty() || Bases.Num() > FMath::Max(1, FMath::RoundToInt(PerkValue(R, R.Player, 80, 1.f, Sub)))) return TEXT("tooManyEnchantments");   // Mod # Applied Enchantments Allowed (80)
	for (const uint32 B : Bases)
	{
		const TArray<uint8> E = SubBytes(R, B, TEXT("ENIT"));
		if (Sig(R, B) != TEXT("ENCH") || E.Num() < 36 || !Flag(R, Obj(R.Player), *FString::Printf(TEXT("ench_known_%08X"), B))) return TEXT("notKnown");
		if (bWeapon ? !(Rd<uint32>(E, 8) == 1 && Rd<uint32>(E, 16) == 1) : Rd<uint32>(E, 8) != 0) return TEXT("wrongItemType");   // weapon: fire and forget + contact; apparel: constant
		if (const TArray<uint32> W = Ids(R, B, TEXT("ENIT"), 36, 32); W.Num() && W[0])   // worn restrictions: that FLST must name one of the item's keywords
		{
			bool bFit = false; for (const uint32 K : Ids(R, W[0], TEXT("LNAM"))) bFit |= HasKeyword(R, Item, K);
			if (!bFit) return TEXT("wrongItemType");
		}
	}
	if (Sig(R, Gem) != TEXT("SLGM") || R.ItemsOf(R.Player).FindRef(Gem) <= 0) return TEXT("noSoul");
	int32 Soul = Rd<uint8>(SubBytes(R, Gem, TEXT("SOUL")), 0), CopyAt = -1;   // a filled record, else its best filled copy
	if (!Soul) if (TArray<FCopy>* L = CopiesOf(R, R.Player, Gem)) for (int32 i = 0; i < L->Num(); ++i) if ((*L)[i].Soul > Soul) { Soul = (*L)[i].Soul; CopyAt = i; }
	if (Soul <= 0) return TEXT("noSoul");
	if (Soul >= 6) Soul = 5;   // a black soul (an NPC's) counts as grand
	struct FFx { uint32 Mgef; float Mag; uint32 Area, Dur; };
	TArray<FFx> Fx; float Cost = 0;
	auto Build = [&](float Share)   // every base's effects at its power x Share (Share < 1: a soul too small for one use)
	{
		Fx.Reset(); Cost = 0;
		for (const uint32 B : Bases)
		{
			const float P = EnchantPower(R, B, Item, Soul) * Share;
			for (const FSpell::FEffect& E : EffectsOf(R, B))
			{
				FMagicEffect M; const bool bM = Mgef(R, E.Mgef, M);
				FFx F{E.Mgef, E.Magnitude, E.Area, E.Duration};
				if (bM && (M.Flags & (1u << 21))) F.Mag = FMath::FloorToFloat(E.Magnitude * P);
				if (bM && (M.Flags & (1u << 22))) F.Dur = uint32(FMath::FloorToFloat(float(E.Duration) * P));
				Fx.Add(F); Cost += EffectCost(R, F.Mgef, F.Mag, float(F.Dur));
			}
		}
	};
	Build(1.f);
	static const int32 Charges[6] = {0, 250, 500, 1000, 2000, 3000};   // petty .. grand (OpenSky soul-trap.md)
	const float Charge = bWeapon ? float(Charges[FMath::Clamp(Soul, 1, 5)]) : 0.f;
	auto PerUseOf = [&] { return bWeapon ? 3.f * FMath::Pow(FMath::Max(Cost, 0.f), 1.1f) : 0.f; };   // charges per use at Enchanting 0 (ponytail: a hit spends this; the wielder's skill term is not applied)
	float PerUse = PerUseOf();
	if (bWeapon && PerUse > Charge) { Build(FMath::Pow(Charge / PerUse, 1.f / 1.1f)); PerUse = PerUseOf(); }
	// the ENCH of our own
	const TArray<uint8> E0 = SubBytes(R, Bases[0], TEXT("ENIT"));
	TArray<uint8> Raw;
	if (const TArray<uint8> F = SubBytes(R, Bases[0], TEXT("FULL")); F.Num())
	{
		TArray<uint8> Full; for (const TCHAR C : R.G->Text(Rec(R, Bases[0])->Plugin, F.GetData(), F.Num())) Full.Add(C < 256 ? uint8(C) : uint8(63)); Full.Add(0);
		PutSub(Raw, "FULL", Full.GetData(), Full.Num());
	}
	struct { int32 Cost; uint32 Flags, Cast; int32 Amount; uint32 Target, Type; float ChargeTime; uint32 Base, Worn; } Enit = {FMath::RoundToInt(bWeapon ? PerUse : Cost), 1, Rd<uint32>(E0, 8), int32(Charge), Rd<uint32>(E0, 16), Rd<uint32>(E0, 20), 0.f, Bases[0], 0};   // flags 1 = no auto calc (unproven); base = the first base (load order: a made form)
	PutSub(Raw, "ENIT", &Enit, 36);
	for (const FFx& F : Fx) { PutSub(Raw, "EFID", &F.Mgef, 4); struct { float Mag; uint32 Area, Dur; } Efit = {F.Mag, F.Area, F.Dur}; PutSub(Raw, "EFIT", &Efit, 12); }
	const uint32 Ench = MakeForm(G, TEXT("ENCH"), Raw);
	// the item of our own: its record bytes, EITM -> the made ENCH (0xFF: passes FGameData::Global), a weapon's EAMT = the charge
	TArray<uint8> ItRaw; bool bEitm = false, bEamt = false; const uint16 Amt = uint16(Charge);
	GameFiles::ForSub(It->Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		const char A[5] = {char(S[0]), char(S[1]), char(S[2]), char(S[3]), 0};
		if (S == TEXT("EITM")) { PutSub(ItRaw, A, &Ench, 4); bEitm = true; }
		else if (S == TEXT("EAMT") && bWeapon) { PutSub(ItRaw, A, &Amt, 2); bEamt = true; }
		else PutSub(ItRaw, A, P, L);
	});
	if (!bEitm) PutSub(ItRaw, "EITM", &Ench, 4);
	if (bWeapon && !bEamt) PutSub(ItRaw, "EAMT", &Amt, 2);
	const FString ISig = It->Sig, Model = It->Model, Edid = It->Edid; const uint32 Flags = It->Flags; const int32 Plugin = It->Plugin;
	Out = MakeForm(G, ISig, ItRaw, Plugin);   // It may be stale now: the record map grew
	if (FRecordInfo* M = G.Records.Find(Out)) { M->Model = Model; M->Edid = Edid; M->Flags = Flags; }
	// used up: one item (the plainest copy) and the soul (a filled record, or that filled copy: its gem stays, empty)
	MoveItems(R, R.Player, 0, Item, 1, true, false);
	if (CopyAt >= 0) { if (TArray<FCopy>* L = CopiesOf(R, R.Player, Gem); L && L->IsValidIndex(CopyAt)) { L->RemoveAt(CopyAt); if (L->IsEmpty()) R.Copies[R.Player].Remove(Gem); } }
	else MoveItems(R, R.Player, 0, Gem, 1, true, false);
	R.ItemsOf(R.Player).FindOrAdd(Out) += 1;
	return FString();
}

// -- Crafting (OpenSky crafting.md; CK wiki Constructible Object): COBJ CTDA match conditions (player subject), CNTO parts (item, count),
// CNAM made item, NAM1 count (u16, none = 1). Station (BNAM) is the menu's check. Tempering: Temper (below).
FString Craft(FQuestRun& R, uint32 Recipe)
{
	const FRecordInfo* I = Rec(R, Recipe);
	const uint32 Made = Id1(R, Recipe, TEXT("CNAM"));
	if (!I || !Made) return TEXT("unresolved");
	if (!R.Pass(GameFiles::Conditions(*R.G, *I), R.Player, 0)) return TEXT("conditions");
	TMap<uint32, int32> Need;
	GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("CNTO") && L >= 8) { uint32 It; int32 N; FMemory::Memcpy(&It, P, 4); FMemory::Memcpy(&N, P + 4, 4); Need.FindOrAdd(R.G->Global(I->Plugin, It)) += N; } });
	for (const TPair<uint32, int32>& N : Need) if (R.ItemsOf(R.Player).FindRef(N.Key) < N.Value) return TEXT("components");
	for (const TPair<uint32, int32>& N : Need) MoveItems(R, R.Player, 0, N.Key, N.Value, true, true);   // stolen parts first, so the mark leaves with them
	R.ItemsOf(R.Player).FindOrAdd(Made) += FMath::Max<int32>(1, Rd<uint16>(SubBytes(R, Recipe, TEXT("NAM1")), 0, 1));
	return FString();
}
// Tempering (OpenSky crafting.md "Tempering"; UESP Skyrim:Smithing): a sharpening wheel / armor table recipe whose CNAM is the item to
// improve. Raises the lowest held copy below the best level the skill reaches to that level; parts used up, count kept. The menu
// picks Craft or Temper by the station's bench type. Returns "" or the refusal's string setting.
static uint32 GTempering = 0;   // the item being tempered, for EPTemperingItemIsEnchanted (AskCondition 659)
FString Temper(FQuestRun& R, uint32 Recipe)
{
	const FRecordInfo* I = Rec(R, Recipe);
	const uint32 It = Id1(R, Recipe, TEXT("CNAM"));
	const int32 Has = It ? R.ItemsOf(R.Player).FindRef(It) : 0;
	if (!I || Has <= 0) return TEXT("unresolved");
	GTempering = It; const bool bPass = R.Pass(GameFiles::Conditions(*R.G, *I), R.Player, 0); GTempering = 0;
	if (!bPass) return Id1(R, It, TEXT("EITM")) ? TEXT("sLackRequiredPerkToImproveMagical") : TEXT("sLackRequiredPerksToImprove");   // which condition failed: OpenSky's reading
	TMap<uint32, int32> Need;
	GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("CNTO") && L >= 8) { uint32 C; int32 N; FMemory::Memcpy(&C, P, 4); FMemory::Memcpy(&N, P + 4, 4); Need.FindOrAdd(R.G->Global(I->Plugin, C)) += N; } });
	for (const TPair<uint32, int32>& N : Need) if (R.ItemsOf(R.Player).FindRef(N.Key) < N.Value) return TEXT("sLackRequiredToImprove");
	const uint32 Sub[2] = {R.Player, It};   // tabs of 76: perk owner, item (UESP "Perk Effect Types" via OpenSky)
	const float Skill = (AvCur(R, R.Player, AvIndex(TEXT("Smithing"))) - 13.29f) * PerkValue(R, R.Player, 76, 1.f, Sub) + 13.29f;   // Mod Tempering Health (76, xEdit wbPerkEntryPointEnum)
	const int32 Best = FMath::FloorToInt((Skill + 38.f) * 3.f / 103.f);
	TArray<FCopy>* L = CopiesOf(R, R.Player, It);
	const int32 Low = L && L->Num() >= Has ? TemperLevel(L->Last()) : 0;   // a plain copy is the lowest while one is held
	if (Low >= Best) return TEXT("sLackRequiredSkillToImprove");
	for (const TPair<uint32, int32>& N : Need) MoveItems(R, R.Player, 0, N.Key, N.Value, true, true);
	L = CopiesOf(R, R.Player, It); FCopy C; if (L && L->Num() >= Has) { C = L->Last(); L->Pop(); if (L->IsEmpty()) R.Copies[R.Player].Remove(It); }   // the lowest copy leaves the list ...
	C.Health = 1.f + Best / 10.f; AddCopies(R, R.Player, It, MakeArrayView(&C, 1));   // ... and comes back at its new level, sorted
	return FString();
}

// -- Encounter level (OpenSky leveled-lists.md; CK wiki Encounter Zone): the player level, raised to the zone's minimum unless it has
// Match PC Below Minimum Level, capped at its maximum when above 0; zone: the ref's XEZN, else its cell's, else its world's.
// ECZN DATA: owner, location, rank s8 (+8), min level s8 (+9), flags u8 (+10: 1 never resets, 2 match PC below minimum), max level s8 (+11) (xEdit ECZN).
int32 EncounterLevel(FQuestRun& R, uint32 Ref)
{
	uint32 Zone = 0;
	if (const FRef* X = R.Ref(Ref))
	{
		Zone = X->Zone; const FRecordInfo* C = Rec(R, X->Cell); FCellExtra Ex;
		if (!Zone && C && GameFiles::CellExtra(*C, Ex)) Zone = Ex.Zone;
		if (!Zone && C && C->World) Zone = Id1(R, C->World, TEXT("XEZN"));
	}
	const TArray<uint8> D = SubBytes(R, Zone, TEXT("DATA"));
	int32 L = PlayerLevel(R);
	if (D.Num() >= 12) { const int32 Lo = Rd<int8>(D, 9), Hi = Rd<int8>(D, 11); if (L < Lo && !(D[10] & 2)) L = Lo; if (Hi > 0) L = FMath::Min(L, Hi); }
	return FMath::Max(1, L + int32(GmstF(R, TEXT("iCalcLevelAdjustUp"), 0.f)) - int32(GmstF(R, TEXT("iCalcLevelAdjustDown"), 0.f)));
}
// -- Inventories (OpenSky inventory-state.md "Script item natives"; CK wiki ObjectReference / Actor Script).
static void Give(FQuestRun& R, uint32 To, uint32 It, int32 N)   // AddItem: a leveled list rolls at the receiver's encounter level (OpenSky leveled-lists.md)
{
	if (!It || !To || N <= 0) return;
	if (Sig(R, It) != TEXT("LVLI")) { R.ItemsOf(To).FindOrAdd(It) += N; return; }
	FRandomStream Rand(static_cast<int32>(FPlatformTime::Cycles())); TArray<TPair<uint32, int32>> Got;
	GameFiles::Roll(*R.G, It, EncounterLevel(R, To), N, Rand, Got, 0);
	for (const TPair<uint32, int32>& G : Got) R.ItemsOf(To).FindOrAdd(G.Key) += G.Value;
}
static TArray<uint32> Pieces(FQuestRun& R, uint32 Otft, uint32 Ref)   // an OTFT's items, a leveled entry rolled for that actor (seeded by it, so the same each time)
{
	FActorRec O; if (const FRecordInfo* I = Rec(R, Otft)) GameFiles::ActorRec(*I, O);
	TArray<uint32> Out;
	for (uint32 P : O.List) if (Sig(R, P) != TEXT("LVLI")) Out.Add(P); else { FRandomStream Rand(int32(Ref * 2654435761u ^ P)); TArray<TPair<uint32, int32>> Got; GameFiles::Roll(*R.G, P, EncounterLevel(R, Ref), 1, Rand, Got, 0); for (const TPair<uint32, int32>& G : Got) Out.Add(G.Key); }
	return Out;
}
bool QuestItem(FQuestRun& R, uint32 Item)   // held by a running quest's reference alias with the Quest Object flag (ALST FNAM bit 2, proven: xEdit wbDefinitionsTES5.pas); by base (ponytail: every copy of it)
{
	for (const TPair<uint32, FQuestRun::FRun>& Q : R.Quests) if (Q.Value.bRunning) for (const FQuest::FAlias& A : Q.Value.Q.Aliases)
		if (!A.bLocation && (A.Flags & 4)) if (const uint32 F = Q.Value.Refs.FindRef(int32(A.Id)); F && (F == Item || BaseOf(R, F) == Item)) return true;
	return false;
}
// -- Global variables (OpenSky global-variables.md): GLOB FNAM 's' short / 'l' long hold no fraction: rounded half away from zero
// (OpenSky's choice; no spec states the game's), a non-finite value 0; 'f' float passes (proven: xEdit wbDefinitionsTES5.pas GLOB).
// The clock owns time: GameHour / GameDaysPassed read it, a write moves it (the world's Hour through its QuestNative, when it has one).
static float GlobalTyped(FQuestRun& R, uint32 Gl, float V) { const uint8 T = Rd<uint8>(SubBytes(R, Gl, TEXT("FNAM")), 0, uint8('f')); return T != 's' && T != 'l' ? V : FMath::IsFinite(V) ? FMath::RoundHalfFromZero(V) : 0.f; }
static double ClockDays(FQuestRun& R) { FPapVal V; float W = 0; return World(R, TEXT("utility.getcurrentgametime"), Obj(0u), TArray<FPapVal>(), V, W) ? double(V.AsFloat()) : R.GameDays; }
// GameDay / GameMonth / GameYear come from the clock too: the records' own date (GLOB FLTV) at the records' GameDaysPassed, plus the
// whole days since, over the Tamriel calendar (no leap years; UESP Lore:Calendar via OpenSky game-clock.md). Month 0-based as the
// GLOB holds it (unproven: OpenSky counts from 1, the console way). DK_CALENDAR=0: the three read their stored value, as before.
static const int32 GMonthDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
static int32 CalendarOf(FQuestRun& R, uint32 Gl)   // 0 none, 1 day, 2 month, 3 year
{
	static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_CALENDAR")) != TEXT("0");
	return !bOn || !Gl ? 0 : Gl == ByEdid(R, TEXT("GameDay")) ? 1 : Gl == ByEdid(R, TEXT("GameMonth")) ? 2 : Gl == ByEdid(R, TEXT("GameYear")) ? 3 : 0;
}
static int64 CalDays(int32 D, int32 M, int32 Y) { int64 N = int64(Y) * 365; for (int32 m = 0; m < FMath::Clamp(M, 0, 11); ++m) N += GMonthDays[m]; return N + FMath::Clamp(D, 1, GMonthDays[FMath::Clamp(M, 0, 11)]) - 1; }
static int64 CalStart(FQuestRun& R)   // the calendar day number of days passed 0
{
	auto F = [&](const TCHAR* E) { return Rd<float>(SubBytes(R, ByEdid(R, E), TEXT("FLTV")), 0, 0.f); };
	return CalDays(int32(F(TEXT("GameDay"))), int32(F(TEXT("GameMonth"))), int32(F(TEXT("GameYear")))) - FMath::FloorToInt64(F(TEXT("GameDaysPassed")));
}
static void CalDate(int64 N, int32 Out[3]) { Out[2] = int32(N / 365); N -= int64(Out[2]) * 365; Out[1] = 0; while (Out[1] < 11 && N >= GMonthDays[Out[1]]) N -= GMonthDays[Out[1]++]; Out[0] = int32(N) + 1; }   // day 1.., month 0..11, year
static float GlobalGet(FQuestRun& R, uint32 Gl)
{
	if (Gl && Gl == ByEdid(R, TEXT("GameHour"))) return float(FMath::Frac(ClockDays(R)) * 24.0);
	if (Gl && Gl == ByEdid(R, TEXT("GameDaysPassed"))) return float(ClockDays(R));
	if (const int32 C = CalendarOf(R, Gl)) { int32 D[3]; CalDate(CalStart(R) + FMath::FloorToInt64(ClockDays(R)), D); return float(D[C - 1]); }
	return R.Globals.FindRef(Gl);
}
static float GlobalSet(FQuestRun& R, const FPapObj& Self, float V)
{
	V = GlobalTyped(R, Self.Form, V);
	const bool bHour = Self.Form == ByEdid(R, TEXT("GameHour")), bDays = Self.Form == ByEdid(R, TEXT("GameDaysPassed"));
	if (Self.Form && (bHour || bDays)) { R.GameDays = bHour ? FMath::FloorToDouble(ClockDays(R)) + V / 24.0 : double(V); FPapVal Ret; float W = 0; World(R, TEXT("globalvariable.setvalue"), Self, {FPapVal::Of(V)}, Ret, W); }
	if (const int32 C = CalendarOf(R, Self.Form))   // day / month / year moves the clock and keeps the hour; the day clamps into its month (OpenSky game-clock.md)
	{
		const double Now = ClockDays(R); const int64 S = CalStart(R); int32 D[3]; CalDate(S + FMath::FloorToInt64(Now), D); D[C - 1] = int32(V);
		const double Days = double(CalDays(D[0], D[1], D[2]) - S) + FMath::Frac(Now);
		R.GameDays = Days; FPapVal Ret; float W = 0; World(R, TEXT("globalvariable.setvalue"), Obj(ByEdid(R, TEXT("GameDaysPassed"))), {FPapVal::Of(float(Days))}, Ret, W);
	}
	R.Globals.Add(Self.Form, V);
	return V;
}
// -- Survival Mode prompt (OpenSky survival-mode.md): the plugin ccQDRSSE001-SurvivalMode.esl asks once, from its own quest script.
// DK_SURVIVAL=on / off (default off) answers ahead of time, before the scripts run each step, writing what a press of Yes / No writes
// (the toggle, then prompted = 1); the plugin starts or stops the mode at its next update. ask: the plugin asks. No plugin: no globals.
static void SurvivalAnswer(FQuestRun& R)
{
	static const FString K = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SURVIVAL")).ToLower();
	if (K == TEXT("ask")) return;
	const uint32 Asked = ByEdid(R, TEXT("Survival_PlayerHasBeenPrompted")), Toggle = ByEdid(R, TEXT("Survival_ModeToggle"));
	if (!Asked || !Toggle || R.Globals.FindRef(Asked) != 0) return;
	R.Globals.Add(Toggle, K == TEXT("on") ? 1.f : 0.f); R.Globals.Add(Asked, 1.f);
	Told(FString(TEXT("survival mode: answered ")) + (K == TEXT("on") ? TEXT("on") : TEXT("off")) + TEXT(" (DK_SURVIVAL)"));
}


struct FEntry { const TCHAR* Names; FFn Fn; };   // Names: comma-separated Papyrus names, lower case
static const FEntry Entries[] = {
	// Quests, aliases, globals: the runner's own data (FQuestRun).
	{TEXT("quest.setstage,quest.setcurrentstageid"), NATIVE { Ret = FPapVal::Of(R.SetStage(Self.Form, Arg(Args, 0).AsInt())); return true; }},   // SE: Quest.SetStage calls SetCurrentStageID
	{TEXT("quest.getstage,quest.getcurrentstageid"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(Q ? Q->Stage : 0); return true; }},
	{TEXT("quest.getstagedone,quest.isstagedone"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(Q && Q->Stages.Contains(Arg(Args, 0).AsInt())); return true; }},
	{TEXT("quest.isrunning"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(Q && Q->bRunning); return true; }},
	{TEXT("quest.iscompleted"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(Q && Q->bDone); return true; }},
	{TEXT("quest.start"), NATIVE { Ret = FPapVal::Of(R.Start(Self.Form)); return true; }},
	{TEXT("quest.stop"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->bRunning = false; return true; }},
	{TEXT("referencealias.getreference,referencealias.getactorreference"), NATIVE { Ret = FPapVal::Of(FPapObj{R.RefOf(Self), -1}); return true; }},
	{TEXT("referencealias.forcerefto"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->Refs.Add(Self.Alias, R.RefOf(Arg(Args, 0).O)); return true; }},
	{TEXT("referencealias.clear"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->Refs.Remove(Self.Alias); return true; }},
	{TEXT("alias.getowningquest"), NATIVE { Ret = FPapVal::Of(FPapObj{Self.Form, -1}); return true; }},
	{TEXT("globalvariable.getvalue"), NATIVE { Ret = FPapVal::Of(GlobalGet(R, Self.Form)); return true; }},   // GlobalVariable Script (OpenSky global-variables.md: the clock owns the time globals)
	{TEXT("globalvariable.setvalue"), NATIVE { GlobalSet(R, Self, Arg(Args, 0).AsFloat()); return true; }},   // rounded for a short / long global
	{TEXT("globalvariable.mod"), NATIVE { Ret = FPapVal::Of(GlobalSet(R, Self, GlobalGet(R, Self.Form) + Arg(Args, 0).AsFloat())); return true; }},   // the new value back (GlobalVariable.psc Mod)
	{TEXT("game.getplayer"), NATIVE { Ret = FPapVal::Of(FPapObj{R.Player, -1}); return true; }},
	{TEXT("utility.wait,utility.waitmenumode"), NATIVE { Wait = FMath::Max(0.001f, Arg(Args, 0).AsFloat()); return true; }},
	{TEXT("utility.randomint"), NATIVE { Ret = FPapVal::Of(FMath::RandRange(Arg(Args, 0).AsInt(), Args.Num() > 1 ? Arg(Args, 1).AsInt() : 100)); return true; }},
	{TEXT("utility.randomfloat"), NATIVE { Ret = FPapVal::Of(FMath::FRandRange(Arg(Args, 0).AsFloat(), Args.Num() > 1 ? Arg(Args, 1).AsFloat() : 1.f)); return true; }},
	{TEXT("debug.trace,debug.traceconditional"), NATIVE { return true; }},
	{TEXT("form.registerforsingleupdate,alias.registerforsingleupdate,activemagiceffect.registerforsingleupdate"), NATIVE { R.Singles.Add(Self, R.Clock + Interval(Args)); return true; }},   // its own slot: never replaces a RegisterForUpdate (OpenSky papyrus-timers.md: four slots per instance)
	{TEXT("form.unregisterforupdate,alias.unregisterforupdate,activemagiceffect.unregisterforupdate"), NATIVE { R.Updates.Remove(Self); R.Every.Remove(Self); R.Singles.Remove(Self); R.Updates.CompactStable(); R.Singles.CompactStable(); return true; }},   // both real-time slots
	{TEXT("form.getformid"), NATIVE { Ret = FPapVal::Of(int32(R.RefOf(Self))); return true; }},

	// No world needed (2026-11-07, from the natives.txt census; each as its CK wiki page).
	{TEXT("form.registerforupdate,alias.registerforupdate,activemagiceffect.registerforupdate"), NATIVE { const float S = Interval(Args); R.Updates.Add(Self, R.Clock + S); R.Every.Add(Self, S); return true; }},   // OnUpdate every afInterval s
	{TEXT("topicinfo.getowningquest"), NATIVE                      // INFO -> its topic (DIAL) -> the topic's quest (DIAL QNAM, UESP)
	{
		uint32 Q = 0;
		if (const FRecordInfo* I = R.G->Records.Find(Self.Form)) if (const FRecordInfo* D = R.G->Records.Find(I->World))
			GameFiles::ForSub(D->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("QNAM") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); Q = R.G->Global(D->Plugin, V); } });
		Ret = FPapVal::Of(FPapObj{Q, -1}); return true;
	}},
	{TEXT("quest.getalias"), NATIVE { Ret = FPapVal::Of(FPapObj{Self.Form, Arg(Args, 0).AsInt()}); return true; }},
	{TEXT("quest.isstopped"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(!Q || !Q->bRunning); return true; }},
	{TEXT("quest.isactive"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(Q && Q->bActive); return true; }},
	{TEXT("quest.setactive"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->bActive = Args.Num() ? Arg(Args, 0).Truth() : true; return true; }},
	{TEXT("quest.completequest"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->bDone = true; return true; }},
	// Objectives (flags: 1 shown, 2 completed, 4 failed). The quest's own text (QOBJ NNAM) goes to the log: subtitles only (author's choice), the HUD later.
	{TEXT("quest.setobjectivedisplayed,quest.setobjectivecompleted,quest.setobjectivefailed"), NATIVE
	{
		FQuestRun::FRun* Q = R.Quests.Find(Self.Form); if (!Q) return true;
		const int32 Ix = Arg(Args, 0).AsInt(); const bool bOn = Args.Num() < 2 || Arg(Args, 1).Truth();
		const uint8 Bit = Name.EndsWith(TEXT("displayed")) ? 1 : Name.EndsWith(TEXT("completed")) ? 2 : 4;
		uint8& F = Q->Objectives.FindOrAdd(Ix); F = bOn ? (F | Bit) : (F & ~Bit);
		const FQuest::FObjective* O = Q->Q.Objectives.FindByPredicate([&](const FQuest::FObjective& X) { return X.Index == Ix; });
		UE_LOG(LogPapNatives, Display, TEXT("quest %s objective %d %s %s: %s"), *Q->Q.Edid, Ix, *Name.Mid(18), bOn ? TEXT("on") : TEXT("off"), O ? *O->Text : TEXT("(no such objective)"));
		return true;
	}},
	{TEXT("quest.isobjectivedisplayed,quest.isobjectivecompleted,quest.isobjectivefailed"), NATIVE
	{
		const FQuestRun::FRun* Q = R.Quests.Find(Self.Form);
		const uint8 Bit = Name.EndsWith(TEXT("displayed")) ? 1 : Name.EndsWith(TEXT("completed")) ? 2 : 4;
		Ret = FPapVal::Of(Q && (Q->Objectives.FindRef(Arg(Args, 0).AsInt()) & Bit) != 0); return true;
	}},
	{TEXT("quest.completeallobjectives,quest.failallobjectives"), NATIVE   // the objectives the quest has shown (one never shown has no journal row); Fail also fails completed ones (CK wiki FailAllObjectives; OpenSky papyrus-quests.md)
	{
		if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) for (TPair<int32, uint8>& O : Q->Objectives) if (O.Value & 1) O.Value |= Name.Contains(TEXT("complete")) ? 2 : 4;
		return true;
	}},
	{TEXT("locationalias.getlocation"), NATIVE { Ret = FPapVal::Of(FPapObj{R.RefOf(Self), -1}); return true; }},
	{TEXT("locationalias.forcelocationto"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->Refs.Add(Self.Alias, Arg(Args, 0).O.Form); return true; }},
	{TEXT("locationalias.clear"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) Q->Refs.Remove(Self.Alias); return true; }},
	{TEXT("referencealias.addinventoryeventfilter,objectreference.addinventoryeventfilter,activemagiceffect.addinventoryeventfilter"), NATIVE { R.InvFilters.FindOrAdd(Self).AddUnique(Arg(Args, 0).O.Form); return true; }},
	{TEXT("referencealias.removeinventoryeventfilter,objectreference.removeinventoryeventfilter,activemagiceffect.removeinventoryeventfilter"), NATIVE { if (TArray<uint32>* F = R.InvFilters.Find(Self)) F->Remove(Arg(Args, 0).O.Form); return true; }},
	{TEXT("referencealias.removeallinventoryeventfilters,objectreference.removeallinventoryeventfilters,activemagiceffect.removeallinventoryeventfilters"), NATIVE { R.InvFilters.Remove(Self); return true; }},
	// Form lists: the record's LNAM entries, then the forms scripts added (CK wiki AddForm: forms made during play come first; we make none).
	{TEXT("formlist.getsize,formlist.getat,formlist.hasform,formlist.find"), NATIVE
	{
		TArray<uint32> L;
		if (const FRecordInfo* F = R.G->Records.Find(Self.Form)) GameFiles::ForSub(F->Raw, [&](const FString& S, const uint8* P, int32 Len) { if (S == TEXT("LNAM") && Len >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); L.Add(V); } });   // FLST: load-order FormIDs already (GameFiles::ActorSig)
		L.Append(R.AddedForms.FindRef(Self.Form));
		const int32 At = L.IndexOfByKey(Arg(Args, 0).O.Form);
		if (Name.EndsWith(TEXT("getsize"))) Ret = FPapVal::Of(L.Num());
		else if (Name.EndsWith(TEXT("getat"))) { const int32 i = Arg(Args, 0).AsInt(); Ret = FPapVal::Of(FPapObj{L.IsValidIndex(i) ? L[i] : 0u, -1}); }
		else if (Name.EndsWith(TEXT("hasform"))) Ret = FPapVal::Of(At >= 0);
		else Ret = FPapVal::Of(At);
		return true;
	}},
	{TEXT("formlist.addform"), NATIVE { if (Arg(Args, 0).O.Form) R.AddedForms.FindOrAdd(Self.Form).AddUnique(Arg(Args, 0).O.Form); return true; }},
	{TEXT("formlist.removeaddedform"), NATIVE { if (TArray<uint32>* A = R.AddedForms.Find(Self.Form)) A->Remove(Arg(Args, 0).O.Form); return true; }},
	{TEXT("formlist.revert"), NATIVE { R.AddedForms.Remove(Self.Form); return true; }},
	// Inventories (script side; picking up / equipping in the world comes later, author's choice, 2026-11-06: take-all + auto-equip, no menu).
	{TEXT("objectreference.getitemcount"), NATIVE { Ret = FPapVal::Of(R.ItemsOf(R.RefOf(Self)).FindRef(Arg(Args, 0).O.Form)); return true; }},
	{TEXT("objectreference.additem"), NATIVE                        // a leveled list rolls; a placed item ref goes in with its copy facts and leaves the world (CK wiki AddItem)
	{
		uint32 It = Arg(Args, 0).O.Form; const uint32 To = R.RefOf(Self); const int32 N = FMath::Max(1, Args.Num() > 1 ? Arg(Args, 1).AsInt() : 1);
		if (It && R.Ref(It)) { const uint32 B = BaseOf(R, It); CarryCopies(R, It, To, B, 1, 1); FPapVal V; float W = 0; World(R, TEXT("objectreference.disable"), Obj(It), {FPapVal::Of(false)}, V, W); It = B; }
		Give(R, To, It, N);
		ItemNotice(R, To, It, N, TEXT("sAddItemtoInventory"), TEXT("added"), Arg(Args, 2).Truth());   // AddItem(akItem, aiCount, abSilent)
		return true;
	}},
	{TEXT("objectreference.removeitem"), NATIVE                     // to akOtherContainer when given
	{
		const int32 N = FMath::Max(1, Args.Num() > 1 ? Arg(Args, 1).AsInt() : 1);
		MoveItems(R, R.RefOf(Self), R.RefOf(Arg(Args, 3).O), Arg(Args, 0).O.Form, N, false, false);   // honest copies first, the stolen mark carried (OpenSky bounty-ledger.md)
		ItemNotice(R, R.RefOf(Self), Arg(Args, 0).O.Form, N, TEXT("sRemoveItemfromInventory"), TEXT("removed"), Arg(Args, 2).Truth());   // RemoveItem(akItem, aiCount, abSilent, akOtherContainer)
		return true;
	}},
	{TEXT("objectreference.removeallitems"), NATIVE                 // (akTransferTo, abKeepOwnership, abRemoveQuestItems): quest items stay unless asked (OpenSky inventory-state.md; ponytail: ownership not kept apart)
	{
		const uint32 From = R.RefOf(Self), To = R.RefOf(Arg(Args, 0).O); TArray<uint32> Ks; R.ItemsOf(From).GetKeys(Ks);
		for (uint32 It : Ks) if (Arg(Args, 2).Truth() || !QuestItem(R, It)) MoveItems(R, From, To, It, MAX_int32, false, false);
		return true;
	}},
	{TEXT("game.getform"), NATIVE { const uint32 F = uint32(Arg(Args, 0).AsInt()); Ret = FPapVal::Of(FPapObj{R.G->Records.Contains(F) || R.G->Refs.Contains(F) ? F : 0u, -1}); return true; }},
	{TEXT("game.getformfromfile"), NATIVE                           // aiFormID as written in that plugin's file (its own index bits ignored)
	{
		const int32 P = R.G->Plugins.IndexOfByPredicate([&](const FString& X) { return X.Equals(Arg(Args, 1).Text(), ESearchCase::IgnoreCase); });
		uint32 F = 0;
		if (P >= 0) { const uint32 Id = R.G->Global(P, uint32(Arg(Args, 0).AsInt()) & 0x00FFFFFF); if (R.G->Records.Contains(Id) || R.G->Refs.Contains(Id)) F = Id; }
		Ret = FPapVal::Of(FPapObj{F, -1}); return true;
	}},
	{TEXT("game.incrementstat"), NATIVE { R.Stats.FindOrAdd(Arg(Args, 0).Text().ToLower()) += Args.Num() > 1 ? Arg(Args, 1).AsInt() : 1; return true; }},
	{TEXT("game.querystat"), NATIVE { Ret = FPapVal::Of(R.Stats.FindRef(Arg(Args, 0).Text().ToLower())); return true; }},
	{TEXT("debug.notification,debug.messagebox"), NATIVE { FQuestRun::FHudMsg M; M.Kind = Name.EndsWith(TEXT("box")) ? 1 : 0; M.Text = Arg(Args, 0).Text(); R.HudMsgs.Add(M); UE_LOG(LogPapNatives, Display, TEXT("%s: %s"), M.Kind ? TEXT("message box") : TEXT("notification"), *M.Text); return true; }},   // to the HUD (DovahHud.cpp TickMessages)
	{TEXT("utility.getcurrentrealtime"), NATIVE { Ret = FPapVal::Of(float(FPlatformTime::Seconds() - GStartTime)); return true; }},   // seconds since the program started
	// Math (CK wiki: angles in degrees; Floor / Ceiling return Int).
	{TEXT("math.abs"), NATIVE { Ret = FPapVal::Of(FMath::Abs(Arg(Args, 0).AsFloat())); return true; }},
	{TEXT("math.sqrt"), NATIVE { Ret = FPapVal::Of(FMath::Sqrt(Arg(Args, 0).AsFloat())); return true; }},
	{TEXT("math.pow"), NATIVE { Ret = FPapVal::Of(FMath::Pow(Arg(Args, 0).AsFloat(), Arg(Args, 1).AsFloat())); return true; }},
	{TEXT("math.floor"), NATIVE { Ret = FPapVal::Of(FMath::FloorToInt(Arg(Args, 0).AsFloat())); return true; }},
	{TEXT("math.ceiling"), NATIVE { Ret = FPapVal::Of(FMath::CeilToInt(Arg(Args, 0).AsFloat())); return true; }},
	{TEXT("math.sin"), NATIVE { Ret = FPapVal::Of(FMath::Sin(FMath::DegreesToRadians(Arg(Args, 0).AsFloat()))); return true; }},
	{TEXT("math.cos"), NATIVE { Ret = FPapVal::Of(FMath::Cos(FMath::DegreesToRadians(Arg(Args, 0).AsFloat()))); return true; }},
	{TEXT("math.tan"), NATIVE { Ret = FPapVal::Of(FMath::Tan(FMath::DegreesToRadians(Arg(Args, 0).AsFloat()))); return true; }},
	{TEXT("math.asin"), NATIVE { Ret = FPapVal::Of(FMath::RadiansToDegrees(FMath::Asin(Arg(Args, 0).AsFloat()))); return true; }},
	{TEXT("math.acos"), NATIVE { Ret = FPapVal::Of(FMath::RadiansToDegrees(FMath::Acos(Arg(Args, 0).AsFloat()))); return true; }},
	{TEXT("math.atan"), NATIVE { Ret = FPapVal::Of(FMath::RadiansToDegrees(FMath::Atan(Arg(Args, 0).AsFloat()))); return true; }},
	{TEXT("math.degreestoradians"), NATIVE { Ret = FPapVal::Of(FMath::DegreesToRadians(Arg(Args, 0).AsFloat())); return true; }},
	{TEXT("math.radianstodegrees"), NATIVE { Ret = FPapVal::Of(FMath::RadiansToDegrees(Arg(Args, 0).AsFloat())); return true; }},
	// ---- Every declared native. Rules from the CK wiki page named per line;
	// "state" = kept in FQuestRun (no world yet); every line is unchecked until the devbench pass (DumpRefs -Natives lists them in <lab>\v5\natives.txt).
	// Actor Script: factions, spells, perks, actor values, combat, death, flags.
	{TEXT("actor.addtofaction"), NATIVE { Facs(R, R.RefOf(Self)).FindOrAdd(Arg(Args, 0).O.Form, 0); return true; }},   // Actor Script: rank 0 unless already in; unchecked
	{TEXT("actor.removefromfaction"), NATIVE { Facs(R, R.RefOf(Self)).Add(Arg(Args, 0).O.Form, -1); return true; }},   // Actor Script; unchecked
	{TEXT("actor.removefromallfactions"), NATIVE { for (TPair<uint32, int32>& F : Facs(R, R.RefOf(Self))) F.Value = -1; return true; }},   // Actor Script; unchecked
	{TEXT("actor.isinfaction"), NATIVE { Ret = FPapVal::Of(Facs(R, R.RefOf(Self)).FindRef(Arg(Args, 0).O.Form) >= 0 && Facs(R, R.RefOf(Self)).Contains(Arg(Args, 0).O.Form)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setfactionrank"), NATIVE { Facs(R, R.RefOf(Self)).Add(Arg(Args, 0).O.Form, Arg(Args, 1).AsInt()); return true; }},   // Actor Script: adds if needed; unchecked
	{TEXT("actor.modfactionrank"), NATIVE { if (int32* V = Facs(R, R.RefOf(Self)).Find(Arg(Args, 0).O.Form); V && *V >= 0) *V = FMath::Clamp(*V + Arg(Args, 1).AsInt(), -128, 127); return true; }},   // Actor Script: a member's rank, held in -128..127; a non-member stays out (OpenSky papyrus-actor-natives.md); unchecked
	{TEXT("actor.getfactionrank"), NATIVE { const TMap<uint32, int32>& F = Facs(R, R.RefOf(Self)); const int32* V = F.Find(Arg(Args, 0).O.Form); Ret = FPapVal::Of(V && *V >= 0 ? *V : -2); return true; }},   // Actor Script (CK: -2 not in the faction); unchecked
	{TEXT("actor.getcrimefaction"), NATIVE { Ret = FPapVal::Of(Obj(CrimeFaction(R, R.RefOf(Self)))); return true; }},   // Actor Script: SetCrimeFaction's, else NPC_ CRIF (UESP); unchecked
	{TEXT("actor.setcrimefaction"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("crime_faction"), FPapVal::Of(Obj(Arg(Args, 0).O.Form))); return true; }},   // Actor Script: kept on the ref (an alias' too); unchecked
	{TEXT("actor.getfactionreaction"), NATIVE   // Actor Script: faction-based reaction to the other actor: over both actors' factions, enemy wins, then ally, then friend (order unchecked)
	{
		int32 Out = 0; for (const TPair<uint32, int32>& A : Facs(R, R.RefOf(Self))) if (A.Value >= 0) for (const TPair<uint32, int32>& B : Facs(R, R.RefOf(Arg(Args, 0).O))) if (B.Value >= 0) { const int32 X = FacReaction(R, A.Key, B.Key); if (X == 1) { Out = 1; break; } if (X == 2 || (X == 3 && Out != 2)) Out = X; }
		Ret = FPapVal::Of(Out); return true;
	}},
	{TEXT("actor.addspell,actor.addshout,actor.addperk"), NATIVE { const uint32 F = Arg(Args, 0).O.Form, A = R.RefOf(Self); const bool bNew = F && !HasForm(R, A, F); if (F) R.Has.FindOrAdd(A).Add(F, 1); if (bNew && Sig(R, F) == TEXT("PERK")) PerkAbilities(R, A, F, true); if (bNew && AbilitiesOn() && Sig(R, F) == TEXT("SPEL") && Rd<uint32>(SubBytes(R, F, TEXT("SPIT")), 8) == 4) CastSpell(R, F, A, A); if (bNew && Name == TEXT("actor.addspell")) ItemNotice(R, A, F, 1, TEXT("sAddItemtoSpellList"), TEXT("added to the spell list"), Args.Num() > 1 && !Arg(Args, 1).Truth()); Ret = FPapVal::Of(bNew); return true; }},   // AddSpell(akSpell, abVerbose = true)   // Actor Script: true when it was new; a perk's abilities start, an added Ability (SPIT type 4, xEdit) applies (RemoveSpell ends it); unchecked
	{TEXT("actor.removespell,actor.removeshout,actor.removeperk"), NATIVE { const uint32 F = Arg(Args, 0).O.Form, A = R.RefOf(Self); const bool bHad = F && HasForm(R, A, F); if (F) R.Has.FindOrAdd(A).Add(F, -1); EndWhere(R, [&](const FQuestRun::FEffect& E) { return E.Target == A && E.Spell == F; }); if (bHad && Sig(R, F) == TEXT("PERK")) PerkAbilities(R, A, F, false); Ret = FPapVal::Of(bHad); return true; }},   // Actor Script: true when it had it; unchecked
	{TEXT("actor.hasspell,actor.hasperk"), NATIVE { Ret = FPapVal::Of(HasForm(R, R.RefOf(Self), Arg(Args, 0).O.Form)); return true; }},   // Actor Script: spell or shout; unchecked
	{TEXT("actor.getactorvalue,actor.getav"), NATIVE { const int32 i = AvArg(Args); Ret = FPapVal::Of(i < 0 ? 0.f : AvCur(R, R.RefOf(Self), i)); return true; }},   // Actor Script: the current value (CK wiki GetActorValue); unchecked
	{TEXT("actor.getbaseactorvalue,actor.getbaseav"), NATIVE { const int32 i = AvArg(Args); Ret = FPapVal::Of(i < 0 ? 0.f : AvBase(R, R.RefOf(Self), i)); return true; }},   // Actor Script: without modifiers; unchecked
	{TEXT("actor.getactorvaluemax,actor.getavmax"), NATIVE { const int32 i = AvArg(Args); Ret = FPapVal::Of(i < 0 ? 0.f : AvMax(R, R.RefOf(Self), i)); return true; }},   // Actor Script (SE): base + permanent + temporary; unchecked
	{TEXT("actor.getactorvaluepercentage,actor.getavpercentage"), NATIVE { const int32 i = AvArg(Args); const uint32 A = R.RefOf(Self); const float M = i < 0 ? 0.f : AvMax(R, A, i); Ret = FPapVal::Of(M > 0 ? FMath::Clamp(AvCur(R, A, i) / M, 0.f, 1.f) : 0.f); return true; }},   // Actor Script: current over max, 0..1; unchecked
	{TEXT("actor.setactorvalue,actor.setav"), NATIVE { const int32 i = AvArg(Args); const uint32 A = R.RefOf(Self); const float V = Arg(Args, 1).AsFloat(), Rec0 = BaseAV(R, A, i); AvWrite(R, A, i, [&](FQuestRun::FAvMods& S) { S.Base = V - Rec0; }); return true; }},   // Actor Script: "Sets the base value ... Any modifiers are left intact" (CK wiki); kept as a distance from the records
	{TEXT("actor.forceactorvalue,actor.forceav"), NATIVE { const int32 i = AvArg(Args); const uint32 A = R.RefOf(Self); const float D = Arg(Args, 1).AsFloat() - (i < 0 ? 0.f : AvCur(R, A, i)); AvWrite(R, A, i, [&](FQuestRun::FAvMods& S) { S.Perm += D; }); return true; }},   // Actor Script: the permanent modifier takes the gap (CK wiki: base 125 forced to 0 = -125; base then 150 = 25)
	{TEXT("actor.modactorvalue,actor.modav"), NATIVE { const int32 i = AvArg(Args); const float V = Arg(Args, 1).AsFloat(); AvWrite(R, R.RefOf(Self), i, [&](FQuestRun::FAvMods& S) { S.Perm += V; }); return true; }},   // Actor Script: moves the maximum, a negative amount too (CK wiki)
	{TEXT("actor.damageactorvalue,actor.damageav"), NATIVE { AvDamage(R, R.RefOf(Self), AvArg(Args), FMath::Abs(Arg(Args, 1).AsFloat())); return true; }},   // Actor Script: the current value only, stops at 0; a negative amount counts as positive (CK wiki, OpenSky papyrus-actor-natives.md)
	{TEXT("actor.restoreactorvalue,actor.restoreav"), NATIVE { AvRestore(R, R.RefOf(Self), AvArg(Args), FMath::Abs(Arg(Args, 1).AsFloat())); return true; }},   // Actor Script: up to the max; negative = positive (CK wiki)
	{TEXT("actor.resethealthandlimbs"), NATIVE { AvWrite(R, R.RefOf(Self), 24, [](FQuestRun::FAvMods& S) { S.Damage = 0; }); return true; }},   // Actor Script: health damage cleared; unchecked
	{TEXT("actor.getlevel"), NATIVE { const FActorRec N = Npc(R, R.RefOf(Self)); const int32 Pl = FMath::Max(1, St(R, Obj(R.Player), TEXT("level")).AsInt()); Ret = FPapVal::Of(R.RefOf(Self) == R.Player ? Pl : (N.Acbs & 0x80) ? PcMultLevel(R, R.RefOf(Self), Pl * int32(N.Level) / 1000) : int32(N.Level)); return true; }},   // Actor Script: NPC_ ACBS level, PC Level Mult x the player's (ponytail: min / max level not read); unchecked
	{TEXT("actor.getrace"), NATIVE { const FPapVal V = St(R, Self, TEXT("race")); Ret = V.T == FPapVal::None ? FPapVal::Of(Obj(Npc(R, R.RefOf(Self)).Race)) : V; return true; }},   // Actor Script; unchecked
	{TEXT("actor.setrace"), NATIVE { SetSt(R, Self, TEXT("race"), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Actor Script (looks later); unchecked
	{TEXT("actor.isdead"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("dead"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.kill"), NATIVE { Kill(R, Self, R.RefOf(Arg(Args, 0).O), false); FPapVal V; float W = 0; World(R, Name, Self, Args, V, W); return true; }},   // Actor Script: OnDying + OnDeath; the world lays the body down; unchecked
	{TEXT("actor.killsilent"), NATIVE { Kill(R, Self, R.RefOf(Arg(Args, 0).O), true); FPapVal V; float W = 0; World(R, TEXT("actor.kill"), Self, Args, V, W); return true; }},   // Actor Script: no kill event; unchecked
	{TEXT("actor.killessential"), NATIVE { Kill(R, Self, R.RefOf(Arg(Args, 0).O), false); FPapVal V; float W = 0; World(R, TEXT("actor.kill"), Self, Args, V, W); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getkiller"), NATIVE { Ret = Flag(R, Self, TEXT("dead")) ? St(R, Self, TEXT("killer")) : FPapVal(); return true; }},   // Actor Script: None unless dead; unchecked
	{TEXT("actor.resurrect"), NATIVE { SetSt(R, Self, TEXT("dead"), FPapVal::Of(false)); if (TMap<int32, FQuestRun::FAvMods>* M = R.AvMods.Find(R.RefOf(Self))) { TArray<int32> Ks; M->GetKeys(Ks); for (int32 i : Ks) AvWrite(R, R.RefOf(Self), i, [](FQuestRun::FAvMods& S) { S.Damage = 0; }); }   /* every actor value refilled (OpenSky papyrus-actor-natives.md) */ Told(TEXT("actor.resurrect: the body is not redrawn yet")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.startdeferredkill,actor.enddeferredkill"), NATIVE { SetSt(R, Self, TEXT("deferred_kill"), FPapVal::Of(Name.Contains(TEXT("start")))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setcriticalstage"), NATIVE { SetSt(R, Self, TEXT("critical_stage"), Arg(Args, 0)); if (Arg(Args, 0).AsInt() >= 4) Kill(R, Self, 0, false); return true; }},   // Actor Script: 4 = DisintegrateEnd (CK: 0 None 1 GooStart 2 GooEnd 3 DisintegrateStart 4 DisintegrateEnd); unchecked
	{TEXT("actor.isbleedingout,actor.isinkillmove,actor.isunconscious,actor.isalarmed,actor.isarrested,actor.isarrestingtarget,actor.istrespassing,actor.iscommandedactor,actor.isguard,actor.ischild,actor.isplayerslastriddenhorse,actor.isindangerouswater"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, *Name.Mid(6))); return true; }},   // Actor Script: state flags set by the matching Set* (none yet: false); unchecked
	{TEXT("actor.setunconscious"), NATIVE { SetSt(R, Self, TEXT("isunconscious"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isincombat"), NATIVE { Ret = FPapVal::Of(St(R, Self, TEXT("combat")).AsInt() != 0); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getcombatstate"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("dead")) ? 0 : St(R, Self, TEXT("combat")).AsInt()); return true; }},   // Actor Script: 0 none 1 combat 2 searching, a dead actor 0; unchecked
	{TEXT("actor.getcombattarget"), NATIVE { Ret = St(R, Self, TEXT("combat_target")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.startcombat"), NATIVE { Combat(R, Self, R.RefOf(Arg(Args, 0).O), 1); FPapVal V; float W = 0; World(R, Name, Self, Args, V, W); return true; }},   // Actor Script: state + the world's fight when the target is the player (Provoke); unchecked
	{TEXT("actor.stopcombat,actor.stopcombatalarm"), NATIVE { Combat(R, Self, 0, 0); FPapVal V; float W = 0; World(R, TEXT("actor.stopcombat"), Self, Args, V, W); return true; }},   // Actor Script; unchecked
	{TEXT("actor.ishostiletoactor"), NATIVE { const uint32 O = R.RefOf(Arg(Args, 0).O); Ret = FPapVal::Of(St(R, Self, TEXT("combat_target")).O.Form == O || Flag(R, RefObj(R, Self), TEXT("attack_on_sight"))); return true; }},   // Actor Script (ponytail: faction reactions not weighed); unchecked
	{TEXT("actor.setattackactoronsight"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("attack_on_sight"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Actor Script: on the actor, also when called on an alias (HostileOnSight reads it); unchecked
	{TEXT("actor.sendassaultalarm,actor.sendtrespassalarm,actor.clearextraarrows"), NATIVE { WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("alarms and stuck arrows are the world's")); return true; }},   // Actor Script (OpenSky papyrus-session-natives.md); unchecked
	{TEXT("actor.setplayerresistingarrest"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("resisting_arrest"), FPapVal::Of(true)); WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("kept as a flag, no arrest yet")); return true; }},   // Actor Script: a flag no native reads back (OpenSky papyrus-script-state.md); unchecked
	{TEXT("actor.attachashpile"), NATIVE   // Actor Script: the pile (none given: DefaultAshPile1) placed at the actor, each linked to the other; using the pile uses the actor (OpenSky papyrus-session-natives.md); unchecked
	{
		const uint32 Me = R.RefOf(Self), Pile = Place(R, Me, Arg(Args, 0).O.Form ? Arg(Args, 0).O.Form : ByEdid(R, TEXT("DefaultAshPile1")), false);
		if (Pile) { SetSt(R, Obj(Pile), TEXT("ash_pile_of"), FPapVal::Of(Obj(Me))); SetSt(R, Obj(Me), TEXT("ash_pile"), FPapVal::Of(Obj(Pile))); }
		return true;
	}},
	{TEXT("actor.unlockowneddoorsincell"), NATIVE   // Actor Script (CK wiki): the doors the actor's base owns (REFR XOWN) in its cell, interiors only (ponytail: the placed cell, not where it walked; one pass over every ref); unchecked
	{
		const uint32 Me = R.RefOf(Self), Base = BaseOf(R, Me); const FRef* X = R.Ref(Me); const FRecordInfo* C = X ? Rec(R, X->Cell) : nullptr;
		if (!C || C->World || !Base) return true;   // as cell.isinterior
		for (const TPair<uint32, FRef>& It : R.G->Refs) if (It.Value.Cell == X->Cell && It.Value.Owner == Base && !(It.Value.Flags & 0x20) && Sig(R, It.Value.Base) == TEXT("DOOR")) SetSt(R, Obj(It.Key), TEXT("locked"), FPapVal::Of(false));
		return true;
	}},
	{TEXT("actor.startcannibal,actor.startvampirefeed"), NATIVE   // Actor Script: the feed idle with the target (idle EDIDs from OpenSky papyrus-session-natives.md, unproven); a cannibal's target is marked eaten (ponytail: the vampire scripts' feed event not sent)
	{
		const bool bCan = Name.EndsWith(TEXT("cannibal")); if (bCan) SetSt(R, RefObj(R, Arg(Args, 0).O), TEXT("eaten"), FPapVal::Of(true));
		FPapVal V; float W = 0; if (!World(R, TEXT("actor.playidlewithtarget"), Self, {FPapVal::Of(Obj(ByEdid(R, bCan ? TEXT("IdleCannibalFeed") : TEXT("IdleVampireFeed")))), Arg(Args, 0)}, V, W)) Told(Name + TEXT(": the feed idle did not play"));
		return true;
	}},
	{TEXT("actor.setalert"), NATIVE { SetSt(R, Self, TEXT("isalerted"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isalerted"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("isalerted"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setghost"), NATIVE { SetSt(R, Self, TEXT("ghost"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Actor Script: a ghost takes no damage (the world: HitActor asks); unchecked
	{TEXT("actor.isghost"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("ghost"), (Npc(R, R.RefOf(Self)).Acbs & 0x20000000) != 0)); return true; }},   // Actor Script: NPC_ ACBS 0x20000000 Is Ghost (UESP); unchecked
	{TEXT("actor.setalpha"), NATIVE { SetSt(R, Self, TEXT("alpha"), FPapVal::Of(Arg(Args, 0).AsFloat())); FPapVal V; float W = 0; World(R, Name, Self, Args, V, W); return true; }},   // Actor Script: the world fades the body; unchecked
	{TEXT("actor.setrestrained,actor.setplayerteammate,actor.setdoingfavor,actor.setallowflying,actor.setheadtracking,actor.setnobleedoutrecovery,actor.setnotshowonstealthmeter,actor.setbribed,actor.setintimidated,actor.setdontmove,actor.allowpcdialogue,actor.allowbleedoutdialogue,actor.enableai,actor.setplayercontrols"), NATIVE { SetSt(R, RefObj(R, Self), *Name.Mid(6), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Actor Script: one flag each, on the actor (an alias: its ref; FavorTick reads it), read back by the Is*/Get* below; unchecked
	{TEXT("actor.isplayerteammate"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setplayerteammate"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isdoingfavor"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setdoingfavor"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isallowedtofly,actor.canflyhere"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setallowflying"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setallowflyingex"), NATIVE { SetSt(R, Self, TEXT("setallowflying"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getflyingstate"), NATIVE { Ret = FPapVal::Of(0); float W = 0; World(R, Name, Self, Args, Ret, W); return true; }},   // Actor Script: 0-5 from the world's FlyTick (CK wiki), 0 without it; unchecked
	{TEXT("actor.isflying"), NATIVE { Ret = FPapVal::Of(false); float W = 0; World(R, Name, Self, Args, Ret, W); return true; }},   // Actor Script: flying state 1..5 (DovahQuests QuestNative); unchecked
	{TEXT("actor.getnobleedoutrecovery"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setnobleedoutrecovery"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isbribed"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setbribed"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isintimidated"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setintimidated"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getplayercontrols"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("setplayercontrols"))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.isaienabled"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("enableai"), true)); return true; }},   // Actor Script: EnableAI(false) read back (default on); unchecked
	{TEXT("actor.getbribeamount"), NATIVE { Ret = FPapVal::Of(BribeAmount(R, R.RefOf(Self))); return true; }},   // Actor Script: the price GetBribeSuccess tests, perks in (OpenSky speech-checks.md); unchecked
	{TEXT("actor.willintimidatesucceed"), NATIVE { Ret = FPapVal::Of(IntimidateWins(R, R.RefOf(Self))); return true; }},   // Actor Script: as GetIntimidateSuccess (OpenSky speech-checks.md); unchecked
	{TEXT("actor.setforcedlandingmarker,actor.setlookat"), NATIVE { SetSt(R, Self, *Name.Mid(6), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getforcedlandingmarker"), NATIVE { Ret = St(R, Self, TEXT("setforcedlandingmarker")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.clearlookat"), NATIVE { SetSt(R, Self, TEXT("setlookat"), FPapVal()); return true; }},   // Actor Script; unchecked
	{TEXT("actor.clearforcedmovement,actor.clearkeepoffsetfromactor,actor.clearexpressionoverride,actor.cleararrested"), NATIVE { SetSt(R, Self, *Name.Mid(11), FPapVal()); return true; }},   // Actor Script; unchecked
	{TEXT("actor.keepoffsetfromactor"), NATIVE { SetSt(R, Self, TEXT("keepoffsetfromactor"), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Actor Script (ponytail: the offset itself not kept); unchecked
	{TEXT("actor.forcemovementdirection,actor.forcemovementdirectionramp,actor.forcemovementrotationspeed,actor.forcemovementrotationspeedramp,actor.forcemovementspeed,actor.forcemovementspeedramp,actor.forcetargetangle,actor.forcetargetdirection,actor.forcetargetspeed"), NATIVE { SetSt(R, Self, TEXT("forcedmovement"), FPapVal::Of(true)); return true; }},   // Actor Script: flagged only (no scripted steering); unchecked
	{TEXT("actor.setexpressionoverride"), NATIVE { SetSt(R, Self, TEXT("expressionoverride"), Arg(Args, 0)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.seteyetexture"), NATIVE { SetSt(R, Self, TEXT("eye_texture"), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setvoicerecoverytime"), NATIVE { SetSt(R, Self, TEXT("voice_recovery"), FPapVal::Of(Arg(Args, 0).AsFloat())); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getvoicerecoverytime"), NATIVE { Ret = FPapVal::Of(St(R, Self, TEXT("voice_recovery")).AsFloat()); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setoutfit,actorbase.setoutfit"), NATIVE   // (outfit, abSleepOutfit): the old outfit's pieces leave, one of each new piece is given and worn (OpenSky inventory-state.md); the last set outfit is remembered
	{
		const uint32 New = Arg(Args, 0).O.Form;
		if (Arg(Args, 1).Truth()) { SetSt(R, Self, TEXT("sleep_outfit"), FPapVal::Of(Obj(New))); return true; }   // sleep outfits: kept only
		const uint32 Me = R.RefOf(Self); const FPapVal Was = St(R, Self, TEXT("outfit")); const uint32 Old = Was.T != FPapVal::None ? Was.O.Form : Npc(R, Me).Outfit;
		if (Name.StartsWith(TEXT("actor.")) && New != Old)   // ActorBase: the base remembers it (ponytail: its placed actors not changed)
		{
			for (uint32 P : Pieces(R, Old, Me)) MoveItems(R, Me, 0, P, 1, true, false);
			for (uint32 P : Pieces(R, New, Me)) { Give(R, Me, P, 1); Equip(R, Obj(Me), P, true); }
		}
		SetSt(R, Self, TEXT("outfit"), FPapVal::Of(Obj(New))); Told(TEXT("setoutfit: the worn marks change, the body is not redrawn yet"));
		return true;
	}},   // Actor / ActorBase Script; unchecked
	{TEXT("actor.setrelationshiprank"), NATIVE { const uint32 A = BaseOf(R, R.RefOf(Self)), B = BaseOf(R, R.RefOf(Arg(Args, 0).O)); RelRank(R, A, B); R.Rel.Add(uint64(A) << 32 | B, Arg(Args, 1).AsInt()); R.Rel.Add(uint64(B) << 32 | A, Arg(Args, 1).AsInt()); return true; }},   // Actor Script: both ways, by base NPC_; unchecked
	{TEXT("actor.getrelationshiprank"), NATIVE { Ret = FPapVal::Of(RelRank(R, BaseOf(R, R.RefOf(Self)), BaseOf(R, R.RefOf(Arg(Args, 0).O)))); return true; }},   // Actor Script: RELA, 4 Lover .. -4 Archnemesis; unchecked
	{TEXT("actor.gethighestrelationshiprank,actor.getlowestrelationshiprank"), NATIVE { const uint32 A = BaseOf(R, R.RefOf(Self)); RelRank(R, A, 0); int32 Out = 0; bool bAny = false; for (const TPair<uint64, int32>& P : R.Rel) if (uint32(P.Key >> 32) == A && A) { if (!bAny || (Name.Contains(TEXT("highest")) ? P.Value > Out : P.Value < Out)) Out = P.Value; bAny = true; } Ret = FPapVal::Of(Out); return true; }},   // Actor Script; unchecked
	{TEXT("actor.hasassociation"), NATIVE { Ret = FPapVal::Of(Assoc(R, R.RefOf(Self), R.RefOf(Arg(Args, 1).O), 0, Arg(Args, 0).O.Form)); return true; }},   // Actor Script (association, other): a RELA of that ASTP between the two, either way (None: any); unchecked
	{TEXT("actor.hasfamilyrelationship,actor.hasparentrelationship"), NATIVE { Ret = FPapVal::Of(Assoc(R, R.RefOf(Self), R.RefOf(Arg(Args, 0).O), Name.Contains(TEXT("parent")) ? 2 : 1, 0)); return true; }},   // Actor Script: a RELA whose ASTP is a family one; parent: this actor is the RELA's parent (a guess); unchecked
	{TEXT("actor.equipitem"), NATIVE { const uint32 It = Arg(Args, 0).O.Form, Me = R.RefOf(Self); if (It && R.ItemsOf(Me).FindRef(It) <= 0) Give(R, Me, It, 1); Equip(R, Self, It, true); ItemNotice(R, Me, It, 1, TEXT("sEquipItemOnPlayer"), TEXT("equipped"), Arg(Args, 2).Truth()); return true; }},   // EquipItem(akItem, abPreventRemoval, abSilent)   // Actor Script: one copy given first when none is held (CK wiki EquipItem; MQ101 stage 10 relies on it); unchecked
	{TEXT("actor.unequipitem"), NATIVE { Equip(R, Self, Arg(Args, 0).O.Form, false); ItemNotice(R, R.RefOf(Self), Arg(Args, 0).O.Form, 1, TEXT("sUnequipItemOnPlayer"), TEXT("unequipped"), Arg(Args, 2).Truth()); return true; }},   // UnequipItem(akItem, abPreventEquip, abSilent)   // Actor Script; unchecked
	{TEXT("actor.unequipall,actor.unequipitemslot"), NATIVE   // UnequipItemSlot(aiSlot 30-61): every worn armour covering that biped slot (ARMO BOD2 / BODT bit, as getequippedarmorinslot); outside: nothing
	{
		const bool bSlot = Name.EndsWith(TEXT("slot")); const int32 S = Arg(Args, 0).AsInt() - 30;
		if (bSlot && (S < 0 || S > 31)) return true;
		TArray<uint32> Off; if (const TMap<FString, FPapVal>* M = R.State.Find(Self)) for (const TPair<FString, FPapVal>& P : *M) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth())
			if (const uint32 It = FParse::HexNumber(*P.Key.Mid(3)); !bSlot || (Sig(R, It) == TEXT("ARMO") && (((Rd<uint32>(SubBytes(R, It, TEXT("BOD2")), 0) | Rd<uint32>(SubBytes(R, It, TEXT("BODT")), 0)) >> S) & 1u))) Off.Add(It);
		for (uint32 It : Off) Equip(R, Self, It, false);
		return true;
	}},   // Actor Script; unchecked
	{TEXT("actor.isequipped"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, *FString::Printf(TEXT("eq:%08X"), Arg(Args, 0).O.Form))); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getequippedweapon"), NATIVE { Ret = Arg(Args, 0).Truth() ? St(R, Self, TEXT("eq_weapon_l")) : St(R, Self, TEXT("eq_weapon_r")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getequippedshield"), NATIVE { Ret = St(R, Self, TEXT("eq_shield")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getequippedarmorinslot"), NATIVE { const int32 S = Arg(Args, 0).AsInt() - 30; Ret = FPapVal(); if (S < 0 || S > 31) return true; if (const TMap<FString, FPapVal>* M = R.State.Find(Self)) for (const TPair<FString, FPapVal>& P : *M) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth()) { const uint32 It = FParse::HexNumber(*P.Key.Mid(3)); if (Sig(R, It) == TEXT("ARMO") && (((Rd<uint32>(SubBytes(R, It, TEXT("BOD2")), 0) | Rd<uint32>(SubBytes(R, It, TEXT("BODT")), 0)) >> S) & 1u)) { Ret = FPapVal::Of(Obj(It)); break; } } return true; }},   // Actor Script (SE): slot 30-61 = biped bit 0-31 of ARMO BOD2 / BODT +0 (proven: xEdit wbDefinitionsTES5.pas); script equips only (ponytail: the record's outfit not seen); unchecked
	{TEXT("actor.getequippeditemtype"), NATIVE   // Actor Script: 0 fist 1 sword 2 dagger 3 axe 4 mace 5 greatsword 6 battleaxe 7 bow 8 staff 9 spell 10 scroll 11 shield 12 torch 13 crossbow (CK); from the WEAP's DNAM anim type (UESP); unchecked
	{
		const FPapVal W = St(R, Self, Arg(Args, 0).AsInt() == 0 ? TEXT("eq_weapon_l") : TEXT("eq_weapon_r")); int32 T = 0;
		if (W.T == FPapVal::Obj) { FWeapon Wp; if (const FRecordInfo* I = Rec(R, W.O.Form)) if (GameFiles::Weapon(*I, Wp)) T = Wp.AnimType == 9 ? 13 : int32(Wp.AnimType); }
		else if (St(R, Self, Arg(Args, 0).AsInt() == 0 ? TEXT("eq_spell_0") : TEXT("eq_spell_1")).T == FPapVal::Obj) T = 9;
		else if (Arg(Args, 0).AsInt() == 0 && St(R, Self, TEXT("eq_shield")).T == FPapVal::Obj) T = 11;
		Ret = FPapVal::Of(T); return true;
	}},
	{TEXT("actor.equipspell"), NATIVE { SetSt(R, Self, *FString::Printf(TEXT("eq_spell_%d"), Arg(Args, 1).AsInt()), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Actor Script: source 0 left 1 right 2 other (CK); unchecked
	{TEXT("actor.unequipspell"), NATIVE { SetSt(R, Self, *FString::Printf(TEXT("eq_spell_%d"), Arg(Args, 1).AsInt()), FPapVal()); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getequippedspell"), NATIVE { Ret = St(R, Self, *FString::Printf(TEXT("eq_spell_%d"), Arg(Args, 0).AsInt())); return true; }},   // Actor Script; unchecked
	{TEXT("actor.equipshout"), NATIVE { SetSt(R, Self, TEXT("eq_shout"), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.unequipshout"), NATIVE { SetSt(R, Self, TEXT("eq_shout"), FPapVal()); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getequippedshout"), NATIVE { Ret = St(R, Self, TEXT("eq_shout")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.wornhaskeyword"), NATIVE { bool bAny = false; if (const TMap<FString, FPapVal>* M = R.State.Find(Self)) for (const TPair<FString, FPapVal>& P : *M) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth() && HasKeyword(R, FParse::HexNumber(*P.Key.Mid(3)), Arg(Args, 0).O.Form)) bAny = true; if (!bAny) for (uint32 W : Ids(R, Npc(R, R.RefOf(Self)).Outfit, TEXT("INAM"))) if (HasKeyword(R, W, Arg(Args, 0).O.Form)) bAny = true; Ret = FPapVal::Of(bAny); return true; }},   // Actor Script: equipped by script, else the outfit's items (OTFT INAM); unchecked
	{TEXT("actor.dispelspell"), NATIVE { bool bAny = false; TArray<FPapObj> Ks; for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects) if (E.Value.Target == R.RefOf(Self) && E.Value.Spell == Arg(Args, 0).O.Form) Ks.Add(E.Key); for (const FPapObj& K : Ks) { EndEffect(R, K); bAny = true; } Ret = FPapVal::Of(bAny); return true; }},   // Actor Script; unchecked
	{TEXT("actor.dispelallspells"), NATIVE { TArray<FPapObj> Ks; for (const TPair<FPapObj, FQuestRun::FEffect>& E : R.Effects) if (E.Value.Target == R.RefOf(Self)) Ks.Add(E.Key); for (const FPapObj& K : Ks) EndEffect(R, K); return true; }},   // Actor Script; unchecked
	{TEXT("actor.hasmagiceffect"), NATIVE { Ret = FPapVal::Of(ActiveEffectsOn(R, R.RefOf(Self), [&](const FPapObj&, const FQuestRun::FEffect& E) { return E.Mgef == Arg(Args, 0).O.Form; }) > 0); return true; }},   // Actor Script; unchecked
	{TEXT("actor.hasmagiceffectwithkeyword,objectreference.haseffectkeyword"), NATIVE { Ret = FPapVal::Of(ActiveEffectsOn(R, R.RefOf(Self), [&](const FPapObj&, const FQuestRun::FEffect& E) { return HasKeyword(R, E.Mgef, Arg(Args, 0).O.Form); }) > 0); return true; }},   // Actor / ObjectReference Script; unchecked
	{TEXT("actor.docombatspellapply"), NATIVE { CastSpell(R, Arg(Args, 0).O.Form, R.RefOf(Self), R.RefOf(Arg(Args, 1).O)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.getgoldamount"), NATIVE { Ret = FPapVal::Of(R.ItemsOf(R.RefOf(Self)).FindRef(0xFu)); return true; }},   // Actor Script: Gold001 0000000F; unchecked
	{TEXT("actor.isoverencumbered"), NATIVE { float W = 0; for (const TPair<uint32, int32>& I : R.ItemsOf(R.RefOf(Self))) { FItem It; if (const FRecordInfo* Ri = Rec(R, I.Key)) if (GameFiles::Item(*Ri, It)) W += It.Weight * I.Value; } Ret = FPapVal::Of(W > AvCur(R, R.RefOf(Self), 32)); return true; }},   // Actor Script (SE): items' weight over CarryWeight; unchecked
	{TEXT("actor.getwarmthrating,armor.getwarmthrating,light.getwarmthrating"), NATIVE { Ret = FPapVal::Of(0.f); return true; }},   // Actor / Armor / Light Script (SE Survival): 0, no warmth system; unchecked
	{TEXT("actor.getlightlevel"), NATIVE { if (!World(R, Name, Self, Args, Ret, Wait)) { Ret = FPapVal::Of(100.f); Told(TEXT("actor.getlightlevel: 100 stand-in (no light read in the world)")); } return true; }},   // Actor Script: the light detection reads x 100 (OpenSky papyrus-actor-natives.md): the world's; unchecked
	{TEXT("actor.getdialoguetarget"), NATIVE { if (!World(R, Name, Self, Args, Ret, Wait)) Ret = FPapVal(); return true; }},   // Actor Script: the player for the actor the player talks to, else None (OpenSky papyrus-world-reads.md): the world's talk menu; unchecked
	{TEXT("actor.isessential"), NATIVE { const uint32 Me = R.RefOf(Self); const FPapVal V = St(R, Obj(BaseOf(R, Me)), TEXT("essential")); bool b = V.T == FPapVal::None ? (Npc(R, Me).Acbs & 0x2) != 0 : V.Truth(); for (const TPair<uint32, FQuestRun::FRun>& Q : R.Quests) if (Q.Value.bRunning) for (const FQuest::FAlias& A : Q.Value.Q.Aliases) if (!A.bLocation && (A.Flags & 0x40) && Q.Value.Refs.FindRef(int32(A.Id)) == Me) b = true; Ret = FPapVal::Of(b && Me != R.Player); return true; }},   // Actor Script: NPC_ ACBS 0x2 Essential (UESP), or the base's SetEssential, plus an Essential alias holding it (ALST FNAM bit 6, proven: xEdit; OpenSky papyrus-script-state.md); false for the player; unchecked
	{TEXT("actor.getsleepstate"), NATIVE { Ret = FPapVal::Of(0); return true; }},   // Actor Script: 0 not sleeping (no beds yet); unchecked
	{TEXT("actor.sendlycanthropystatechanged,actor.sendvampirismstatechanged"), NATIVE { R.Event(Self, Name.Contains(TEXT("lycan")) ? TEXT("OnLycanthropyStateChanged") : TEXT("OnVampirismStateChanged"), {Arg(Args, 0)}); return true; }},   // Actor Script (SE); unchecked
	{TEXT("actor.trapsoul"), NATIVE { Ret = FPapVal::Of(R.RefOf(Self) == R.Player && FillSoulGem(R, R.Player, SoulOf(R, R.RefOf(Arg(Args, 0).O))) != 0); return true; }},   // Actor Script: true only when a gem was filled; only the player's gems (OpenSky soul-trap.md); unchecked
	{TEXT("actor.showbartermenu"), NATIVE { FVendor V; const uint32 Me = R.RefOf(Self); if (VendorOf(R, Me, V)) VendorStock(R, Me, V); SetSt(R, Obj(R.Player), TEXT("barter_with"), FPapVal::Of(Obj(Me))); Told(Name + TEXT(": the merchant kept as the player's barter_with, restocked if due (no barter menu yet)")); return true; }},   // Actor Script; unchecked
	{TEXT("actor.showgiftmenu,actor.openinventory"), NATIVE { Told(Name + TEXT(": no menu yet")); Ret = FPapVal::Of(0); return true; }},   // Actor Script; unchecked
	{TEXT("actor.startsneaking"), NATIVE { SetSt(R, Self, TEXT("sneaking"), FPapVal::Of(true)); return true; }},   // Actor Script; unchecked
	{TEXT("actor.setsubgraphfloatvariable,actor.playsubgraphanimation"), NATIVE { FPapVal V; float W = 0; if (!World(R, Name, Self, Args, V, W)) Told(Name + TEXT(": the actor has no graph here")); return true; }},   // Actor Script: into the actor's behavior graph (world); unchecked
	// ActorBase Script.
	{TEXT("actorbase.getclass"), NATIVE { Ret = FPapVal::Of(Obj(Id1(R, Self.Form, TEXT("CNAM")))); return true; }},   // ActorBase Script: NPC_ CNAM (UESP); unchecked
	{TEXT("actorbase.getrace"), NATIVE { FActorRec A; if (const FRecordInfo* I = Rec(R, Self.Form)) GameFiles::ActorRec(*I, A); Ret = FPapVal::Of(Obj(A.Race)); return true; }},   // ActorBase Script; unchecked
	{TEXT("actorbase.getsex"), NATIVE { FActorRec A; if (const FRecordInfo* I = Rec(R, Self.Form)) GameFiles::ActorRec(*I, A); Ret = FPapVal::Of(int32(A.Acbs & 1)); return true; }},   // ActorBase Script: 0 male 1 female (ACBS flag 1); unchecked
	{TEXT("actorbase.getgiftfilter"), NATIVE { Ret = FPapVal::Of(Obj(Id1(R, Self.Form, TEXT("GNAM")))); return true; }},   // ActorBase Script: NPC_ GNAM (UESP); unchecked
	{TEXT("actorbase.getdeadcount"), NATIVE { int32 N = 0; for (const TPair<FPapObj, TMap<FString, FPapVal>>& S : R.State) if (S.Key.Alias < 0 && BaseOf(R, S.Key.Form) == Self.Form) if (const FPapVal* D = S.Value.Find(TEXT("dead"))) N += D->Truth(); Ret = FPapVal::Of(N); return true; }},   // ActorBase Script: refs killed by script (ponytail: the world's kills not counted); unchecked
	{TEXT("actorbase.isunique"), NATIVE { FActorRec A; if (const FRecordInfo* I = Rec(R, Self.Form)) GameFiles::ActorRec(*I, A); Ret = FPapVal::Of((A.Acbs & 0x20) != 0); return true; }},   // ActorBase Script: ACBS 0x20 Unique; unchecked
	{TEXT("actorbase.isessential,actorbase.isprotected,actorbase.isinvulnerable"), NATIVE { FActorRec A; if (const FRecordInfo* I = Rec(R, Self.Form)) GameFiles::ActorRec(*I, A); const uint32 Bit = Name.EndsWith(TEXT("essential")) ? 0x2u : Name.EndsWith(TEXT("protected")) ? 0x800u : 0x80000000u; const FPapVal V = St(R, Self, *Name.Mid(12)); Ret = FPapVal::Of(V.T == FPapVal::None ? (A.Acbs & Bit) != 0 : V.Truth()); return true; }},   // ActorBase Script: ACBS 0x2 Essential, 0x800 Protected, 0x80000000 Invulnerable (UESP); unchecked
	{TEXT("actorbase.setessential,actorbase.setprotected,actorbase.setinvulnerable"), NATIVE { SetSt(R, Self, *Name.Mid(12), FPapVal::Of(Arg(Args, 0).Truth())); if (Arg(Args, 0).Truth()) SetSt(R, Self, Name.EndsWith(TEXT("essential")) ? TEXT("protected") : TEXT("essential"), FPapVal::Of(false)); return true; }},   // ActorBase Script: not both essential and protected; unchecked
	// ObjectReference Script: activation, locks, doors, map markers, owners, destruction, made refs, inventories' events.
	{TEXT("objectreference.activate"), NATIVE   // ObjectReference Script: the activator activates this object: OnActivate to its scripts; default processing: a door opens / closes, a trigger box sends OnTrigger (unchecked: pick-up, containers, activate parents)
	{
		const FPapObj Me = RefObj(R, Self); const FPapObj By = RefObj(R, Arg(Args, 0).O);
		const int32 D = R.VM.RunDepth + 1;
		static const bool bCap = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_ACT_CAP")) != TEXT("0");
		if (D > 8 && bCap) { Ret = FPapVal::Of(false); return true; }   // recursion cap (OpenSky papyrus-activation.md: past depth 8 nothing is queued; false = refused); knob DK_ACT_CAP=0: off
		const int32 WasNext = R.VM.NextDepth, WasRun = R.VM.RunDepth; R.VM.NextDepth = D; R.VM.RunDepth = D;   // its OnActivate runs at D; activate children the world activates now go one deeper
		ON_SCOPE_EXIT { R.VM.NextDepth = WasNext; R.VM.RunDepth = WasRun; };
		if (Flag(R, Me, TEXT("blocked")) && !Arg(Args, 1).Truth()) { R.Event(Me, TEXT("OnActivate"), {FPapVal::Of(By)}); Ret = FPapVal::Of(true); return true; }   // BlockActivation: the event still comes, nothing else happens
		R.Event(Me, TEXT("OnActivate"), {FPapVal::Of(By)});
		if (const FPapVal Owner = St(R, Me, TEXT("ash_pile_of")); Owner.T == FPapVal::Obj && Owner.O.Form != Me.Form) { FPapVal V; float W = 0; Run(R, Name, Owner.O, Args, V, W); }   // an ash pile (actor.attachashpile): using it uses the actor too (OpenSky papyrus-session-natives.md)
		if (!Arg(Args, 1).Truth()) { const FString S = Sig(R, BaseOf(R, Me.Form)); if (S == TEXT("DOOR")) { const bool bOpen = !Flag(R, Me, TEXT("open")); SetSt(R, Me, TEXT("open"), FPapVal::Of(bOpen)); R.Event(Me, bOpen ? TEXT("OnOpen") : TEXT("OnClose"), {FPapVal::Of(By)}); } }
		{ FPapVal V; float W = 0; World(R, Name, Me, Args, V, W); }   // the world: the door / chest plays Open / Close, activate children follow (ADovahWorld::UseDefault)
		Ret = FPapVal::Of(true); return true;
	}},
	{TEXT("objectreference.blockactivation"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("blocked"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.isactivationblocked"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("blocked"))); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.placeatme"), NATIVE { uint32 Last = 0; for (int32 i = 0; i < FMath::Max(1, Arg(Args, 1).AsInt()); ++i) Last = Place(R, R.RefOf(Self), Arg(Args, 0).O.Form, Arg(Args, 3).Truth()); Ret = FPapVal::Of(Obj(Last)); return true; }},   // ObjectReference Script: x copies, the last one returned; unchecked
	{TEXT("objectreference.placeactoratme"), NATIVE { Ret = FPapVal::Of(Obj(Place(R, R.RefOf(Self), Arg(Args, 0).O.Form, false))); return true; }},   // ObjectReference Script (ponytail: level mod and zone ignored); unchecked
	{TEXT("objectreference.dropobject"), NATIVE   // ObjectReference Script: out of the inventory, a made ref at its feet carrying the dropped copies' facts (OpenSky item-copies.md "Moves"); unchecked
	{
		const uint32 It = Arg(Args, 0).O.Form, Me = R.RefOf(Self); const int32 Has = R.ItemsOf(Me).FindRef(It), N = FMath::Min(Has, FMath::Max(1, Arg(Args, 1).AsInt()));
		if (N <= 0) { Ret = FPapVal(); return true; }
		const uint32 Made = Place(R, Me, It, false); CarryCopies(R, Me, Made, It, N, Has); MoveItems(R, Me, 0, It, N, true, false);
		R.Event(RefObj(R, Self), TEXT("OnItemRemoved"), {FPapVal::Of(Obj(It)), FPapVal::Of(N), FPapVal(), FPapVal()}); Ret = FPapVal::Of(Obj(Made));
		return true;
	}},
	{TEXT("objectreference.delete,objectreference.deletewhenable"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("deleted"), FPapVal::Of(true)); FPapVal V; float W = 0; World(R, TEXT("objectreference.disable"), Self, {FPapVal::Of(false)}, V, W); return true; }},   // ObjectReference Script: flagged, hidden by the world; unchecked
	{TEXT("objectreference.isdeleted"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("deleted"))); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.lock"), NATIVE { const FPapObj Me = RefObj(R, Self); const bool bWas = Flag(R, Me, TEXT("locked"), R.Ref(Me.Form) && R.Ref(Me.Form)->bLocked); SetSt(R, Me, TEXT("locked"), FPapVal::Of(Arg(Args, 0).Truth())); if (bWas != Arg(Args, 0).Truth()) R.Event(Me, TEXT("OnLockStateChanged"), {}); return true; }},   // ObjectReference Script: over the placed XLOC; OnLockStateChanged; unchecked
	{TEXT("objectreference.islocked"), NATIVE { const FPapObj Me = RefObj(R, Self); Ret = FPapVal::Of(Flag(R, Me, TEXT("locked"), R.Ref(Me.Form) && R.Ref(Me.Form)->bLocked)); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.setlocklevel"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("lock_level"), Arg(Args, 0)); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.getlocklevel"), NATIVE { const FPapObj Me = RefObj(R, Self); const FPapVal V = St(R, Me, TEXT("lock_level")); Ret = FPapVal::Of(V.T == FPapVal::None ? int32(R.Ref(Me.Form) ? R.Ref(Me.Form)->LockLevel : 0) : V.AsInt()); return true; }},   // ObjectReference Script: XLOC level (255 = needs its key, UESP); unchecked
	{TEXT("objectreference.getkey"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); Ret = FPapVal::Of(Obj(X ? X->LockKey : 0u)); return true; }},   // ObjectReference Script: XLOC key; unchecked
	{TEXT("objectreference.islockbroken"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("lock_broken"))); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.setopen"), NATIVE { const FPapObj Me = RefObj(R, Self); const bool bOpen = Arg(Args, 0).Truth(); if (Flag(R, Me, TEXT("open")) != bOpen) { SetSt(R, Me, TEXT("open"), FPapVal::Of(bOpen)); R.Event(Me, bOpen ? TEXT("OnOpen") : TEXT("OnClose"), {FPapVal()}); } if (bOpen) SetSt(R, Me, TEXT("locked"), FPapVal::Of(false)); FPapVal V; float W = 0; World(R, Name, Me, Args, V, W); return true; }},   // ObjectReference Script (CK SetOpen: open unlocks); the world plays Open / Close (DovahQuests QuestNative)
	{TEXT("objectreference.getopenstate"), NATIVE { static const bool bZero = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_OPEN_ZERO")) != TEXT("0"); const FString Bs = Sig(R, BaseOf(R, R.RefOf(Self))); Ret = FPapVal::Of(bZero && Bs != TEXT("DOOR") && Bs != TEXT("CONT") && Bs != TEXT("ACTI") && Bs != TEXT("FURN") ? 0 : Flag(R, RefObj(R, Self), TEXT("open")) ? 1 : 3);   // 0: a ref that cannot open (OpenSky object-animation.md; ponytail: an ACTI / FURN without an open animation still counts)
		 return true; }},   // ObjectReference Script: 1 open 2 opening 3 closed 4 closing (CK), no in-between here; unchecked
	{TEXT("objectreference.addtomap"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("map_marker"), FPapVal::Of(true)); SetSt(R, RefObj(R, Self), TEXT("fast_travel"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.ismapmarkervisible"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("map_marker"))); return true; }},   // ObjectReference Script (ponytail: markers the game shows from the start not read); unchecked
	{TEXT("objectreference.enablefasttravel"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("fast_travel"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.canfasttraveltomarker"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("fast_travel")) && Flag(R, RefObj(R, Self), TEXT("map_marker"))); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.setactorowner,objectreference.setfactionowner,cell.setactorowner,cell.setfactionowner"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("owner"), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // ObjectReference / Cell Script: one owner slot (actor base or faction); unchecked
	{TEXT("objectreference.getactorowner,objectreference.getfactionowner,cell.getactorowner,cell.getfactionowner"), NATIVE { FPapVal V = St(R, RefObj(R, Self), TEXT("owner")); if (V.T == FPapVal::None) V = FPapVal::Of(Obj(Id1(R, R.RefOf(Self), TEXT("XOWN")))); const FString S = Sig(R, V.O.Form); Ret = (Name.Contains(TEXT("faction")) ? S == TEXT("FACT") : S == TEXT("NPC_")) ? V : FPapVal(); return true; }},   // ObjectReference / Cell Script: XOWN of a cell record; a placed ref's XOWN is not kept (None); unchecked
	{TEXT("objectreference.damageobject"), NATIVE   // ObjectReference Script: the base's DEST health goes down by the damage; the stage = the last one whose Health % it is at or under (xEdit DSTD; flags 1 cap damage, 2 disable, 4 destroy); unchecked
	{
		const FPapObj Me = RefObj(R, Self); FDestructible D; const FRecordInfo* B = Rec(R, BaseOf(R, Me.Form));
		const int32 Was = St(R, Me, TEXT("destruction")).AsInt();
		if (Flag(R, Me, TEXT("destroyed"))) return true;   // destroyed: further damage does nothing (OpenSky papyrus-destruction.md)
		if (!B || !R.G || !GameFiles::Destructible(*R.G, *B, D) || D.Health <= 0 || D.Stages.IsEmpty())   // no DEST: one stage per call, as before
		{ SetSt(R, Me, TEXT("destruction"), FPapVal::Of(Was + 1)); R.Event(Me, TEXT("OnDestructionStageChanged"), {FPapVal::Of(Was), FPapVal::Of(Was + 1)}); return true; }
		const FPapVal Hv = St(R, Me, TEXT("dest_health"));
		float H = Hv.T == FPapVal::None ? float(D.Health) : Hv.AsFloat();
		if (Was > 0 && D.Stages.IsValidIndex(Was - 1) && (D.Stages[Was - 1].Flags & 1)) return true;   // Cap Damage: this stage takes no more
		H = FMath::Max(0.f, H - Arg(Args, 0).AsFloat());
		TArray<int32> Order; for (int32 s = 0; s < D.Stages.Num(); ++s) Order.Add(s);
		Order.StableSort([&](int32 a, int32 b) { return D.Stages[a].HealthPct > D.Stages[b].HealthPct; });
		int32 Now = Was;
		for (int32 s : Order)   // highest health % first, stop at the first one not reached; a Cap Damage stage holds health at its % (OpenSky papyrus-destruction.md)
		{
			if (100.f * H / D.Health > D.Stages[s].HealthPct) break;
			Now = s + 1;
			if (D.Stages[s].Flags & 1) { H = FMath::Max(H, D.Health * D.Stages[s].HealthPct / 100.f); break; }
		}
		SetSt(R, Me, TEXT("dest_health"), FPapVal::Of(H));
		if (Now == Was) return true;
		SetSt(R, Me, TEXT("destruction"), FPapVal::Of(Now));
		if (D.Stages[Now - 1].Flags & 4) SetSt(R, Me, TEXT("destroyed"), FPapVal::Of(true));
		R.Event(Me, TEXT("OnDestructionStageChanged"), {FPapVal::Of(Was), FPapVal::Of(Now)});
		if (D.Stages[Now - 1].Flags & 2) { FPapVal V; float W = 0; World(R, TEXT("objectreference.disable"), Me, {FPapVal::Of(false)}, V, W); }   // Disable: hidden by the world
		return true;
	}},
	{TEXT("objectreference.getcurrentdestructionstage"), NATIVE { Ret = FPapVal::Of(St(R, RefObj(R, Self), TEXT("destruction")).AsInt()); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.cleardestruction,objectreference.setdestroyed"), NATIVE   // ObjectReference Script: SetDestroyed(true) jumps to the last stage; false and ClearDestruction make it whole (OpenSky papyrus-destruction.md); unchecked
	{
		const FPapObj Me = RefObj(R, Self); const bool bOn = Name.EndsWith(TEXT("setdestroyed")) && (Arg(Args, 0).T == FPapVal::None || Arg(Args, 0).Truth());   // abDestroyed defaults to true (CK wiki)
		FDestructible D; const FRecordInfo* B = Rec(R, BaseOf(R, Me.Form)); const bool bDest = B && R.G && GameFiles::Destructible(*R.G, *B, D) && D.Stages.Num();
		SetSt(R, Me, TEXT("destroyed"), FPapVal::Of(bOn)); SetSt(R, Me, TEXT("dest_health"), bOn && bDest ? FPapVal::Of(0.f) : FPapVal());
		if (!bOn || bDest) SetSt(R, Me, TEXT("destruction"), FPapVal::Of(bOn ? D.Stages.Num() : 0));
		return true;
	}},
	{TEXT("objectreference.setmotiontype"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("motion_type"), Arg(Args, 0)); Told(TEXT("objectreference.setmotiontype: kept, physics not switched yet")); return true; }},   // ObjectReference Script: 1 dynamic .. 7 character (page); unchecked
	{TEXT("objectreference.setnofavorallowed,objectreference.ignorefriendlyhits,objectreference.setcontainerallowstolenitems"), NATIVE { SetSt(R, RefObj(R, Self), *Name.Mid(16), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.isignoringfriendlyhits"), NATIVE { Ret = FPapVal::Of(Flag(R, RefObj(R, Self), TEXT("ignorefriendlyhits"))); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.setactorcause"), NATIVE { SetSt(R, RefObj(R, Self), TEXT("actor_cause"), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.getnthlinkedref"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); const int32 n = Arg(Args, 0).AsInt(); Ret = FPapVal::Of(Obj(X && X->Links.IsValidIndex(n) ? X->Links[n].Value : 0u)); return true; }},   // ObjectReference Script: XLKR in file order (0 = the first); unchecked
	{TEXT("objectreference.getcurrentlocation,objectreference.geteditorlocation"), NATIVE { Ret = FPapVal::Of(Obj(LocationOf(R, R.RefOf(Self)))); return true; }},   // ObjectReference Script: the placed cell's XLCN, else its world's (moved actors: their placed cell, unchecked)
	{TEXT("objectreference.getparentcell"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); Ret = FPapVal::Of(Obj(X ? X->Cell : 0u)); return true; }},   // ObjectReference Script (unchecked: actors that walked into another cell)
	{TEXT("objectreference.getworldspace"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); const FRecordInfo* C = X ? Rec(R, X->Cell) : nullptr; Ret = FPapVal::Of(Obj(C ? C->World : 0u)); return true; }},   // ObjectReference Script: None inside; unchecked
	{TEXT("objectreference.isininterior"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); const FRecordInfo* C = X ? Rec(R, X->Cell) : nullptr; Ret = FPapVal::Of(C && !C->World); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.isinlocation"), NATIVE { const uint32 L = LocationOf(R, R.RefOf(Self)), W = Arg(Args, 0).O.Form; Ret = FPapVal::Of(L && W && (L == W || LocationIsChild(R, W, L))); return true; }},   // ObjectReference Script: that location or a child of it; unchecked
	{TEXT("objectreference.hasreftype"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); Ret = FPapVal::Of(X && X->RefTypes.Contains(Arg(Args, 0).O.Form)); return true; }},   // ObjectReference Script: XLRT; unchecked
	{TEXT("objectreference.getvoicetype"), NATIVE { Ret = FPapVal::Of(Obj(Id1(R, BaseOf(R, R.RefOf(Self)), TEXT("VTCK")))); return true; }},   // ObjectReference Script: NPC_ VTCK (UESP); unchecked
	{TEXT("objectreference.calculateencounterlevel"), NATIVE { Ret = FPapVal::Of(EncounterLevel(R, R.RefOf(Self))); return true; }},   // ObjectReference Script: the encounter zone's rule (OpenSky leveled-lists.md; ponytail: aiDifficulty not applied); unchecked
	{TEXT("objectreference.reset"), NATIVE { R.State.Remove(RefObj(R, Self)); R.Items.Remove(R.RefOf(Self)); R.Copies.Remove(R.RefOf(Self)); R.Event(RefObj(R, Self), TEXT("OnReset"), {}); return true; }},   // ObjectReference Script: its script state, inventory and copy facts back to the record; OnReset; unchecked
	{TEXT("objectreference.getallitemscount"), NATIVE { int32 N = 0; for (const TPair<uint32, int32>& I : R.ItemsOf(R.RefOf(Self))) N += I.Value; Ret = FPapVal::Of(N); return true; }},   // ObjectReference Script (SE); unchecked
	{TEXT("objectreference.iscontainerempty"), NATIVE { Ret = FPapVal::Of(R.ItemsOf(R.RefOf(Self)).IsEmpty()); return true; }},   // ObjectReference Script (SE); unchecked
	// One copy's facts (OpenSky item-copies.md): on a placed item ref, its own copy; SKSE's setters and charge / enchantment reads too.
	{TEXT("objectreference.getitemhealthpercent"), NATIVE { const uint32 Me = R.RefOf(Self); Ret = FPapVal::Of(BestCopy(R, Me, BaseOf(R, Me)).Health); return true; }},   // ObjectReference Script: 1.0 = untempered; unchecked
	{TEXT("objectreference.setitemhealthpercent"), NATIVE { const uint32 Me = R.RefOf(Self); if (Arg(Args, 0).AsFloat() >= 1.f) OwnCopy(R, Me, BaseOf(R, Me)).Health = Arg(Args, 0).AsFloat(); return true; }},   // ObjectReference Script (SKSE): below 1.0 does nothing (CK wiki); unchecked
	{TEXT("objectreference.getitemcharge,objectreference.getitemmaxcharge"), NATIVE { const uint32 Me = R.RefOf(Self), B = BaseOf(R, Me); const FCopy C = BestCopy(R, Me, B); const float Max = C.MaxCharge > 0 ? C.MaxCharge : float(Rd<uint16>(SubBytes(R, B, TEXT("EAMT")), 0)); Ret = FPapVal::Of(Name.EndsWith(TEXT("maxcharge")) || C.Charge < 0 ? Max : C.Charge); return true; }},   // ObjectReference Script (SKSE): a plain copy is full (WEAP EAMT); unchecked
	{TEXT("objectreference.setitemcharge,objectreference.setitemmaxcharge"), NATIVE { const uint32 Me = R.RefOf(Self); FCopy& C = OwnCopy(R, Me, BaseOf(R, Me)); (Name.EndsWith(TEXT("maxcharge")) ? C.MaxCharge : C.Charge) = FMath::Max(0.f, Arg(Args, 0).AsFloat()); return true; }},   // ObjectReference Script (SKSE); unchecked
	{TEXT("objectreference.getenchantment"), NATIVE { const uint32 Me = R.RefOf(Self); Ret = FPapVal::Of(Obj(BestCopy(R, Me, BaseOf(R, Me)).Ench)); return true; }},   // ObjectReference Script (SKSE): the player-made enchantment only (CK wiki); unchecked
	{TEXT("objectreference.setenchantment"), NATIVE { const uint32 Me = R.RefOf(Self); FCopy& C = OwnCopy(R, Me, BaseOf(R, Me)); C.Ench = Arg(Args, 0).O.Form; C.MaxCharge = Arg(Args, 1).AsFloat(); return true; }},   // ObjectReference Script (SKSE): (source, maxCharge); unchecked
	{TEXT("objectreference.isactivatechild"), NATIVE { const FRef* X = R.Ref(R.RefOf(Self)); bool b = false; if (X) for (const TPair<uint32, uint32>& L : X->Links) if (L.Value == R.RefOf(Arg(Args, 0).O)) b = true; Ret = FPapVal::Of(b); return true; }},   // ObjectReference Script (ponytail: any linked ref counts as an activate child); unchecked
	{TEXT("objectreference.isindialoguewithplayer"), NATIVE { if (!World(R, Name, Self, Args, Ret, Wait)) Ret = FPapVal::Of(false); return true; }},   // ObjectReference Script: the world's talk menu; none: false; unchecked
	{TEXT("objectreference.isnearplayer"), NATIVE { Ret = FPapVal::Of(true); return true; }},   // ObjectReference Script (ponytail: always safe to switch); unchecked
	{TEXT("objectreference.isenabled"), NATIVE { FPapVal V; float W = 0; const bool bOk = World(R, TEXT("objectreference.isdisabled"), Self, Args, V, W); Ret = FPapVal::Of(bOk ? !V.Truth() : true); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.createdetectionevent,objectreference.sendstealalarm,objectreference.interruptcast,objectreference.processtraphit,objectreference.playimpacteffect,objectreference.playterraineffect,objectreference.forceaddragdolltoworld,objectreference.forceremoveragdollfromworld"), NATIVE { Ret = FPapVal::Of(false); WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("detection, alarms, casting, traps, impacts, ragdolls are the world's")); return true; }},   // ObjectReference Script (OpenSky papyrus-session-natives.md); unchecked
	{TEXT("objectreference.removeallstolenitems"), NATIVE { const uint32 Me = R.RefOf(Self), To = R.RefOf(Arg(Args, 0).O); TArray<uint32> Its; R.ItemsOf(Me).GetKeys(Its); for (uint32 It : Its) if (const int32 N = StolenCount(R, Me, It)) MoveItems(R, Me, To, It, N, false, true); return true; }},   // ObjectReference Script: the stolen copies go to akTransferTo (None: gone), still stolen; unchecked
	{TEXT("objectreference.addkeyifneeded"), NATIVE { const FRef* X = R.Ref(R.RefOf(Arg(Args, 0).O)); const uint32 Me = R.RefOf(Self); if (X && X->LockKey && !R.ItemsOf(Me).FindRef(X->LockKey)) { FPapVal V; float W = 0; Run(R, TEXT("objectreference.additem"), Obj(Me), {FPapVal::Of(Obj(X->LockKey)), FPapVal::Of(1), FPapVal::Of(true)}, V, W); } return true; }},   // ObjectReference Script (CK wiki): that lock's XLOC key into this inventory when it holds none; unchecked
	{TEXT("objectreference.adddependentanimatedobjectreference,objectreference.removedependentanimatedobjectreference"), NATIVE { Ret = FPapVal::Of(true); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.countlinkedrefchain"), NATIVE { int32 N = 0; uint32 At = R.RefOf(Self); for (int32 d = 0; At && d < FMath::Max(1, Arg(Args, 1).AsInt()); ++d) { const FRef* X = R.Ref(At); uint32 Next = 0; if (X) for (const TPair<uint32, uint32>& L : X->Links) if (L.Key == Arg(Args, 0).O.Form) { Next = L.Value; break; } if (!Next) break; ++N; At = Next; } Ret = FPapVal::Of(N); return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.enablelinkchain,objectreference.disablelinkchain"), NATIVE { uint32 At = R.RefOf(Self); for (int32 d = 0; At && d < 64; ++d) { const FRef* X = R.Ref(At); uint32 Next = 0; if (X) for (const TPair<uint32, uint32>& L : X->Links) if (L.Key == Arg(Args, 0).O.Form) { Next = L.Value; break; } if (!Next) break; FPapVal V; float W = 0; World(R, Name.Contains(TEXT("disable")) ? TEXT("objectreference.disable") : TEXT("objectreference.enable"), Obj(Next), {}, V, W); At = Next; } return true; }},   // ObjectReference Script; unchecked
	{TEXT("objectreference.movetoifunloaded"), NATIVE { FPapVal V; float W = 0; bool bLoaded = false; if (World(R, TEXT("objectreference.is3dloaded"), Self, {}, V, W)) bLoaded = V.Truth(); if (!bLoaded) World(R, TEXT("objectreference.moveto"), Self, Args, V, W); Ret = FPapVal::Of(!bLoaded); return true; }},   // ObjectReference Script; unchecked
	// Form Script: keywords, gold value, registrations (animation events, game-time updates, LOS, sleep, stats).
	{TEXT("form.haskeyword"), NATIVE { Ret = FPapVal::Of(HasKeyword(R, R.RefOf(Self), Arg(Args, 0).O.Form)); return true; }},   // Form Script: KWDA (UESP); unchecked
	{TEXT("form.getgoldvalue"), NATIVE { FItem It; uint32 F = R.RefOf(Self); if (const FRef* X = R.Ref(F)) F = X->Base; const FRecordInfo* I = Rec(R, F); Ret = FPapVal::Of(I && GameFiles::Item(*I, It) ? int32(It.Value) : -1); return true; }},   // Form Script: DATA value; a form that is not an item: -1 (OpenSky inventory-state.md); unchecked
	{TEXT("form.playerknows"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("known"))); return true; }},   // Form Script: the Known flag (set by Game.UnlockWord / learned effects); unchecked
	{TEXT("form.registerforanimationevent,alias.registerforanimationevent,activemagiceffect.registerforanimationevent"), NATIVE { R.AnimRegs.FindOrAdd(Self).AddUnique({R.RefOf(Arg(Args, 0).O), Arg(Args, 1).Text()}); Ret = FPapVal::Of(true); return true; }},   // Form / Alias / ActiveMagicEffect Script: OnAnimationEvent when the sender's graph fires it (the world's clip notes); unchecked
	{TEXT("form.unregisterforanimationevent,alias.unregisterforanimationevent,activemagiceffect.unregisterforanimationevent"), NATIVE { if (TArray<TPair<uint32, FString>>* L = R.AnimRegs.Find(Self)) L->Remove({R.RefOf(Arg(Args, 0).O), Arg(Args, 1).Text()}); return true; }},   // Form Script; unchecked
	{TEXT("form.registerforsingleupdategametime,alias.registerforsingleupdategametime,activemagiceffect.registerforsingleupdategametime"), NATIVE { static const bool bSlot = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GAME_SINGLE_SLOT")) == TEXT("1"); if (bSlot) R.GameSingles.Add(Self, R.GameDays + Interval(Args) / 24.0); else { R.GameUpdates.Add(Self, R.GameDays + Interval(Args) / 24.0); R.GameEvery.Remove(Self); } return true; }},   // the own game-time single slot is OpenSky's reading (the CK wiki says it for real time only), so DK_GAME_SINGLE_SLOT=1 opts in; default = the old way (replaces a repeating one)   // Form Script: OnUpdateGameTime once, in game hours, its own slot (OpenSky papyrus-timers.md); unchecked
	{TEXT("form.registerforupdategametime,alias.registerforupdategametime,activemagiceffect.registerforupdategametime"), NATIVE { R.GameUpdates.Add(Self, R.GameDays + Interval(Args) / 24.0); R.GameEvery.Add(Self, Interval(Args)); return true; }},   // Form Script: every afInterval game hours; unchecked
	{TEXT("form.unregisterforupdategametime,alias.unregisterforupdategametime,activemagiceffect.unregisterforupdategametime"), NATIVE { R.GameUpdates.Remove(Self); R.GameEvery.Remove(Self); R.GameSingles.Remove(Self); R.GameUpdates.CompactStable(); R.GameSingles.CompactStable(); return true; }},   // Form Script: both game-time slots; unchecked
	{TEXT("form.registerforlos,form.registerforsinglelosgain,form.registerforsingleloslost,alias.registerforlos,alias.registerforsinglelosgain,alias.registerforsingleloslost,activemagiceffect.registerforlos,activemagiceffect.registerforsinglelosgain,activemagiceffect.registerforsingleloslost"), NATIVE { SetSt(R, Self, TEXT("los"), FPapVal::Of(Arg(Args, 1).O)); SetSt(R, Self, TEXT("los_viewer"), FPapVal::Of(Arg(Args, 0).O)); SetSt(R, Self, TEXT("los_kind"), FPapVal::Of(Name.EndsWith(TEXT("gain")) ? 1 : Name.EndsWith(TEXT("lost")) ? 2 : 0)); SetSt(R, Self, TEXT("los_seen"), FPapVal()); return true; }},   // Form / Alias / ActiveMagicEffect Script: checked each tick (DovahQuests TickQuests)
	{TEXT("form.unregisterforlos,alias.unregisterforlos,activemagiceffect.unregisterforlos"), NATIVE { SetSt(R, Self, TEXT("los"), FPapVal()); return true; }},   // Form Script; unchecked
	{TEXT("form.registerforsleep,form.unregisterforsleep,alias.registerforsleep,alias.unregisterforsleep,activemagiceffect.registerforsleep,activemagiceffect.unregisterforsleep"), NATIVE { SetSt(R, Self, TEXT("sleep_events"), FPapVal::Of(!Name.Contains(TEXT("unregister")))); return true; }},   // Form Script: OnSleepStart / Stop not sent yet (no sleeping); unchecked
	{TEXT("form.registerfortrackedstatsevent,form.unregisterfortrackedstatsevent,alias.registerfortrackedstatsevent,alias.unregisterfortrackedstatsevent,activemagiceffect.registerfortrackedstatsevent,activemagiceffect.unregisterfortrackedstatsevent"), NATIVE { SetSt(R, Self, TEXT("stat_events"), FPapVal::Of(!Name.Contains(TEXT("unregister")))); return true; }},   // Form Script: OnTrackedStatsEvent not sent yet; unchecked
	{TEXT("form.startobjectprofiling,form.stopobjectprofiling,alias.startobjectprofiling,alias.stopobjectprofiling,activemagiceffect.startobjectprofiling,activemagiceffect.stopobjectprofiling"), NATIVE { return true; }},   // Form Script: profiling is the game's; nothing here
	// ActiveMagicEffect Script: the effect objects CastSpell makes.
	{TEXT("activemagiceffect.dispel"), NATIVE { EndEffect(R, Self); return true; }},   // ActiveMagicEffect Script; unchecked
	{TEXT("activemagiceffect.getbaseobject"), NATIVE { const FQuestRun::FEffect* E = R.Effects.Find(Self); Ret = FPapVal::Of(Obj(E ? E->Mgef : Self.Form)); return true; }},   // ActiveMagicEffect Script; unchecked
	{TEXT("activemagiceffect.gettargetactor"), NATIVE { const FQuestRun::FEffect* E = R.Effects.Find(Self); Ret = FPapVal::Of(Obj(E ? E->Target : 0u)); return true; }},   // ActiveMagicEffect Script; unchecked
	{TEXT("activemagiceffect.getcasteractor"), NATIVE { const FQuestRun::FEffect* E = R.Effects.Find(Self); Ret = FPapVal::Of(Obj(E ? E->Caster : 0u)); return true; }},   // ActiveMagicEffect Script; unchecked
	// Game Script: the player, controls, skills, words, finders, settings.
	{TEXT("game.enableplayercontrols,game.disableplayercontrols"), NATIVE { const bool bOn = Name.Contains(TEXT("enable")); for (int32 i = 0; i < 8; ++i) if (Args.Num() <= i || Arg(Args, i).Truth()) { if (bOn) R.Controls |= 1u << i; else R.Controls &= ~(1u << i); } if (Args.Num() > 8 && Arg(Args, 8).AsInt()) { if (bOn) R.Controls |= 256u; else R.Controls &= ~256u; } Told(TEXT("player controls changed by script: kept in FQuestRun::Controls (the player's keys do not read it yet)")); return true; }},   // Game Script: movement, fighting, cam switch, looking, sneaking, menu, activate, journal, POV; unchecked
	{TEXT("game.ismovementcontrolsenabled,game.isfightingcontrolsenabled,game.iscamswitchcontrolsenabled,game.islookingcontrolsenabled,game.issneakingcontrolsenabled,game.ismenucontrolsenabled,game.isactivatecontrolsenabled,game.isjournalcontrolsenabled"), NATIVE { static const TCHAR* Bits[8] = {TEXT("movement"), TEXT("fighting"), TEXT("camswitch"), TEXT("looking"), TEXT("sneaking"), TEXT("menu"), TEXT("activate"), TEXT("journal")}; int32 b = 0; for (int32 i = 0; i < 8; ++i) if (Name.Contains(Bits[i])) b = i; Ret = FPapVal::Of((R.Controls & (1u << b)) != 0); return true; }},   // Game Script; unchecked
	{TEXT("game.isfasttravelcontrolsenabled"), NATIVE { Ret = FPapVal::Of((R.Controls & 1u) != 0); return true; }},   // Game Script (ponytail: with the movement bit); unchecked
	{TEXT("game.enablefasttravel"), NATIVE { SetSt(R, Obj(R.Player), TEXT("fast_travel"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Game Script; unchecked
	{TEXT("game.isfasttravelenabled"), NATIVE { Ret = FPapVal::Of(Flag(R, Obj(R.Player), TEXT("fast_travel"), true)); return true; }},   // Game Script; unchecked
	{TEXT("game.addperkpoints"), NATIVE { if (Arg(Args, 0).AsInt() <= 0) return true; SetSt(R, Obj(R.Player), TEXT("perk_points"), FPapVal::Of(FMath::Clamp(St(R, Obj(R.Player), TEXT("perk_points")).AsInt() + Arg(Args, 0).AsInt(), 0, 255))); return true; }},   // Game Script: clamped at 255; unchecked
	{TEXT("game.getperkpoints"), NATIVE { Ret = FPapVal::Of(St(R, Obj(R.Player), TEXT("perk_points")).AsInt()); return true; }},   // Game Script (SKSE); unchecked
	{TEXT("game.setperkpoints"), NATIVE { const int32 N = Arg(Args, 0).AsInt(); SetSt(R, Obj(R.Player), TEXT("perk_points"), FPapVal::Of(N < 0 ? 255 : FMath::Min(N, 255))); return true; }},   // Game Script (SKSE): a negative count wraps to 255 (OpenSky character-leveling.md); unchecked
	{TEXT("game.modperkpoints"), NATIVE { SetSt(R, Obj(R.Player), TEXT("perk_points"), FPapVal::Of(FMath::Clamp(St(R, Obj(R.Player), TEXT("perk_points")).AsInt() + Arg(Args, 0).AsInt(), 0, 255))); return true; }},   // Game Script (SKSE): clamped 0..255; unchecked
	{TEXT("game.teachword"), NATIVE { R.Has.FindOrAdd(R.Player).Add(Arg(Args, 0).O.Form, 1); SetSt(R, Arg(Args, 0).O, TEXT("known"), FPapVal::Of(true)); return true; }},   // Game Script: the player knows the word; unchecked
	{TEXT("game.unlockword"), NATIVE { R.Has.FindOrAdd(R.Player).Add(Arg(Args, 0).O.Form, 1); SetSt(R, Arg(Args, 0).O, TEXT("unlocked"), FPapVal::Of(true)); SetSt(R, Arg(Args, 0).O, TEXT("known"), FPapVal::Of(true)); return true; }},   // Game Script: unlocking also teaches (CK wiki UnlockWord); unchecked
	{TEXT("game.iswordunlocked"), NATIVE { Ret = FPapVal::Of(Flag(R, Arg(Args, 0).O, TEXT("unlocked"))); return true; }},   // Game Script; unchecked
	{TEXT("game.getgamesettingfloat,game.getgamesettingint"), NATIVE { FActorRec D; if (const FRecordInfo* I = Rec(R, Gmst(R, Arg(Args, 0).Text()))) GameFiles::ActorRec(*I, D); else Told(TEXT("GetGameSetting: no GMST ") + Arg(Args, 0).Text()); Ret = Name.EndsWith(TEXT("int")) ? FPapVal::Of(int32(D.Value)) : FPapVal::Of(D.Value); return true; }},   // Game Script: GMST DATA by editor ID (a plugin's wins); unchecked
	{TEXT("game.getgamesettingstring"), NATIVE { Ret = FPapVal::Of(Str1(R, Gmst(R, Arg(Args, 0).Text()), TEXT("DATA"))); return true; }},   // Game Script: s* settings' DATA text; unchecked
	{TEXT("game.findclosestreferenceoftype,game.findrandomreferenceoftype"), NATIVE { const uint32 B = Arg(Args, 0).O.Form; const FVector3f At = ArgAt(R, Args, 1); const TArray<uint32> L = Find(R, At, Arg(Args, 4).AsFloat(), [&](const FRef& X, const FRecordInfo*) { return X.Base == B; }); Ret = FPapVal::Of(Obj(L.Num() ? (Name.Contains(TEXT("random")) ? L[FMath::RandRange(0, L.Num() - 1)] : Nearest(R, L, At)) : 0u)); return true; }},   // Game Script: placed refs of that base inside the radius (game units); unchecked
	{TEXT("game.findclosestreferenceofanytypeinlist,game.findrandomreferenceofanytypeinlist"), NATIVE { TArray<uint32> Bases = Ids(R, Arg(Args, 0).O.Form, TEXT("LNAM")); Bases.Append(R.AddedForms.FindRef(Arg(Args, 0).O.Form)); const FVector3f At = ArgAt(R, Args, 1); const TArray<uint32> L = Find(R, At, Arg(Args, 4).AsFloat(), [&](const FRef& X, const FRecordInfo*) { return Bases.Contains(X.Base); }); Ret = FPapVal::Of(Obj(L.Num() ? (Name.Contains(TEXT("random")) ? L[FMath::RandRange(0, L.Num() - 1)] : Nearest(R, L, At)) : 0u)); return true; }},   // Game Script; unchecked
	{TEXT("game.findclosestactor,game.findrandomactor"), NATIVE { const FVector3f At = ArgAt(R, Args, 0); const TArray<uint32> L = Find(R, At, Arg(Args, 3).AsFloat(), [&](const FRef& X, const FRecordInfo* B) { return B && (B->Sig == TEXT("NPC_") || B->Sig == TEXT("LVLN")) && !Flag(R, Obj(X.Form), TEXT("dead")); }); Ret = FPapVal::Of(Obj(L.Num() ? (Name.Contains(TEXT("random")) ? L[FMath::RandRange(0, L.Num() - 1)] : Nearest(R, L, At)) : 0u)); return true; }},   // Game Script (ponytail: the player is not among them); unchecked
	{TEXT("game.findclosestactorfromref,game.findrandomactorfromref,game.findclosestreferenceoftypefromref,game.findrandomreferenceoftypefromref,game.findclosestreferenceofanytypeinlistfromref,game.findrandomreferenceofanytypeinlistfromref"), NATIVE   // Game Script: the same round a reference
	{
		const int32 k = Name.Contains(TEXT("actor")) ? 0 : 1; const FRef* C = R.Ref(R.RefOf(Arg(Args, k).O)); if (!C) { Ret = FPapVal(); return true; }
		TArray<FPapVal> A2; if (k) A2.Add(Arg(Args, 0)); A2.Append({FPapVal::Of(C->Pos[0]), FPapVal::Of(C->Pos[1]), FPapVal::Of(C->Pos[2]), Arg(Args, k + 1)});
		return Run(R, Name.Replace(TEXT("fromref"), TEXT("")), Self, A2, Ret, Wait);
	}},
	{TEXT("game.getrealhourspassed"), NATIVE { Ret = FPapVal::Of(float((FPlatformTime::Seconds() - GStartTime) / 3600.0)); return true; }},   // Game Script; unchecked
	{TEXT("game.getplayergrabbedref"), NATIVE { Ret = FPapVal(); return true; }},   // Game Script: nothing grabbed (no grab key yet); unchecked
	{TEXT("game.getplayerslastriddenhorse"), NATIVE { Ret = St(R, Obj(R.Player), TEXT("last_horse")); return true; }},   // Game Script; unchecked
	{TEXT("game.setinchargen"), NATIVE { SetSt(R, Obj(R.Player), TEXT("setinchargen"), FPapVal::Of(Arg(Args, 0).Truth())); SetSt(R, Obj(R.Player), TEXT("setinchargen_wait"), FPapVal::Of(Arg(Args, 1).Truth())); return true; }},   // Game Script SetInChargen(abDisableSaving, abDisableWaiting, abShowControlsDisabledMessage) (CK wiki); the wait menu reads setinchargen_wait
	{TEXT("game.setplayeraidriven,game.setbeastform,game.setplayerreportcrime,game.setallowflyingmountlandingrequests,game.showfirstpersongeometry,game.sethudcartmode"), NATIVE { SetSt(R, Obj(R.Player), *Name.Mid(5), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Game Script: flags on the player (the HUD / camera read them later); unchecked
	{TEXT("game.setcameratarget,game.setsungazeimagespacemodifier"), NATIVE { SetSt(R, Obj(R.Player), *Name.Mid(5), FPapVal::Of(Arg(Args, 0).O)); return true; }},   // Game Script; unchecked
	{TEXT("game.setsittingrotation"), NATIVE { SetSt(R, Obj(R.Player), TEXT("sitting_rotation"), Arg(Args, 0)); return true; }},   // Game Script; unchecked
	{TEXT("game.isplayersungazing,game.usinggamepad"), NATIVE { Ret = FPapVal::Of(false); return true; }},   // Game Script; unchecked
	{TEXT("game.calculatefavorcost"), NATIVE { Ret = FPapVal::Of(Arg(Args, 0).AsInt()); Told(TEXT("game.calculatefavorcost: the price as given (the exe's favor formula not read)")); return true; }},   // Game Script; unchecked
	{TEXT("game.addachievement,game.shakecamera,game.shakecontroller,game.triggerscreenblood,game.fadeoutgame,game.playbink,game.starttitlesequence,game.showtitlesequencemenu,game.hidetitlesequencemenu,game.quittomainmenu,game.precachechargen,game.precachechargenclear,game.requestmodel,game.clearprison,game.cleartempeffects,game.servetime,game.sendwerewolftransformation"), NATIVE { WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("shakes, fades, videos, title menus, prison are the world's; achievements: none here")); return true; }},   // Game Script (OpenSky papyrus-session-natives.md); unchecked
	{TEXT("game.showtrainingmenu"), NATIVE { SetSt(R, Obj(R.Player), TEXT("train_with"), FPapVal::Of(RefObj(R, Arg(Args, 0).O))); WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("the trainer kept as the player's train_with; no training menu yet (PapNatives::Train runs one session)")); return true; }},   // Game Script (CK wiki), as actor.showbartermenu; unchecked
	{TEXT("game.addhavokballandsocketconstraint,game.removehavokconstraints"), NATIVE { Ret = FPapVal::Of(false); WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("scripted Havok joints are the world's")); return true; }},   // Game Script: false when nothing joins (OpenSky papyrus-session-natives.md); unchecked
	// Utility Script.
	{TEXT("utility.waitgametime"), NATIVE { const float Ts = R.Globals.FindRef(0x3Au) > 0 ? R.Globals.FindRef(0x3Au) : 20.f; Wait = FMath::Max(0.001f, Arg(Args, 0).AsFloat() * 3600.f / Ts); return true; }},   // Utility Script: game hours at GLOB TimeScale (latent); unchecked
	{TEXT("utility.isinmenumode"), NATIVE { Ret = FPapVal::Of(false); return true; }},   // Utility Script: menus never pause the scripts here; unchecked
	{TEXT("utility.gametimetostring"), NATIVE { const double D = Arg(Args, 0).AsFloat(); const int32 Day = int32(D); const double H = (D - Day) * 24; Ret = FPapVal::Of(FString::Printf(TEXT("day %d %02d:%02d"), Day, int32(H), int32(FMath::Fmod(H, 1.0) * 60))); return true; }},   // Utility Script (ponytail: the game's calendar text not copied); unchecked
	{TEXT("utility.setinifloat,utility.setiniint,utility.setinibool,utility.setinistring"), NATIVE { Told(Name + TEXT(": ") + Arg(Args, 0).Text() + TEXT(" ignored (the game's ini is not ours)")); return true; }},   // Utility Script; unchecked
	{TEXT("utility.captureframerate,utility.getbudgetname"), NATIVE { Ret = FPapVal::Of(FString()); return true; }},   // Utility Script: beta-only captures: empty; unchecked
	{TEXT("utility.startframeratecapture,utility.endframeratecapture"), NATIVE { return true; }},   // Utility Script
	{TEXT("utility.getaverageframerate,utility.getminframerate,utility.getmaxframerate"), NATIVE { Ret = FPapVal::Of(0.f); return true; }},   // Utility Script
	{TEXT("utility.getbudgetcount,utility.getcurrentbudget,utility.getcurrentmemory"), NATIVE { Ret = FPapVal::Of(0); return true; }},   // Utility Script
	{TEXT("utility.overbudget"), NATIVE { Ret = FPapVal::Of(false); return true; }},   // Utility Script
	// Debug Script.
	{TEXT("debug.tracestack,debug.traceandbox"), NATIVE { UE_LOG(LogPapNatives, Display, TEXT("script: %s"), *Arg(Args, 0).Text()); return true; }},   // Debug Script; unchecked
	{TEXT("debug.traceuser"), NATIVE { UE_LOG(LogPapNatives, Display, TEXT("script log %s: %s"), *Arg(Args, 0).Text(), *Arg(Args, 1).Text()); Ret = FPapVal::Of(true); return true; }},   // Debug Script; unchecked
	{TEXT("debug.openuserlog"), NATIVE { Ret = FPapVal::Of(true); return true; }},   // Debug Script: user logs go to our log; unchecked
	{TEXT("debug.closeuserlog,debug.dumpaliasdata,debug.setfootik,debug.setgodmode,debug.toggleai,debug.togglecollisions,debug.togglemenus,debug.startscriptprofiling,debug.stopscriptprofiling,debug.startstackprofiling,debug.stopstackprofiling,debug.debugchannelnotify,debug.showrefposition,debug.dbsendplayerposition,debug.centeroncell,debug.takescreenshot,debug.quitgame"), NATIVE { if (Name == TEXT("debug.setgodmode")) SetSt(R, Obj(R.Player), TEXT("god_mode"), FPapVal::Of(Arg(Args, 0).Truth())); WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("debug console commands are the world's")); return true; }},   // Debug Script; unchecked
	{TEXT("debug.centeroncellandwait,debug.playermovetoandwait"), NATIVE { Told(Name + TEXT(": no-op")); Ret = FPapVal::Of(0.f); return true; }},   // Debug Script; unchecked
	{TEXT("debug.getconfigname"), NATIVE { Ret = FPapVal::Of(FString(TEXT("Release"))); return true; }},   // Debug Script; unchecked
	{TEXT("debug.getplatformname"), NATIVE { Ret = FPapVal::Of(FString(TEXT("PC"))); return true; }},   // Debug Script; unchecked
	{TEXT("debug.getversionnumber"), NATIVE { Ret = FPapVal::Of(FString(TEXT("1.6.1170"))); Told(TEXT("debug.getversionnumber: 1.6.1170 (the game version this build assumes: not read from the game)")); return true; }},   // Debug Script; unchecked
	// Faction Script: crime gold, reactions.
	{TEXT("faction.setcrimegold"), NATIVE { SetBounty(R, Self.Form, false, Arg(Args, 0).AsInt()); return true; }},   // Faction Script: the non-violent half, never below 0 (OpenSky bounty-ledger.md); unchecked
	{TEXT("faction.setcrimegoldviolent"), NATIVE { SetBounty(R, Self.Form, true, Arg(Args, 0).AsInt()); return true; }},   // Faction Script; unchecked
	{TEXT("faction.modcrimegold"), NATIVE { const bool bV = Arg(Args, 1).Truth(); SetBounty(R, Self.Form, bV, Bounty(R, Self.Form, bV ? 1 : 0) + Arg(Args, 0).AsInt()); const TCHAR* I = bV ? TEXT("infamy_violent") : TEXT("infamy"); if (Arg(Args, 0).AsInt() > 0) SetSt(R, Self, I, FPapVal::Of(St(R, Self, I).AsInt() + Arg(Args, 0).AsInt())); return true; }},   // Faction Script: infamy = crime gold ever added (page); unchecked
	{TEXT("faction.getcrimegold"), NATIVE { Ret = FPapVal::Of(Bounty(R, Self.Form, -1)); return true; }},   // Faction Script: the total; unchecked
	{TEXT("faction.getcrimegoldnonviolent"), NATIVE { Ret = FPapVal::Of(Bounty(R, Self.Form, 0)); return true; }},   // Faction Script; unchecked
	{TEXT("faction.getcrimegoldviolent"), NATIVE { Ret = FPapVal::Of(Bounty(R, Self.Form, 1)); return true; }},   // Faction Script; unchecked
	{TEXT("faction.getinfamy"), NATIVE { Ret = FPapVal::Of(St(R, Self, TEXT("infamy")).AsInt() + St(R, Self, TEXT("infamy_violent")).AsInt()); return true; }},   // Faction Script; unchecked
	{TEXT("faction.getinfamynonviolent"), NATIVE { Ret = FPapVal::Of(St(R, Self, TEXT("infamy")).AsInt()); return true; }},   // Faction Script; unchecked
	{TEXT("faction.getinfamyviolent"), NATIVE { Ret = FPapVal::Of(St(R, Self, TEXT("infamy_violent")).AsInt()); return true; }},   // Faction Script; unchecked
	{TEXT("faction.canpaycrimegold"), NATIVE { Ret = FPapVal::Of(R.ItemsOf(R.Player).FindRef(GoldId) >= Bounty(R, Self.Form, -1)); return true; }},   // Faction Script; unchecked
	{TEXT("faction.playerpaycrimegold"), NATIVE                     // Faction Script (abRemoveStolenItems, abGoToJail): the fine taken, both halves cleared; stolen goods to the faction's FACT STOL container (xEdit FACT); unchecked
	{
		MoveItems(R, R.Player, 0, GoldId, Bounty(R, Self.Form, -1), true, false); SetBounty(R, Self.Form, false, 0); SetBounty(R, Self.Form, true, 0);
		if (Arg(Args, 0).T == FPapVal::None || Arg(Args, 0).Truth()) { const uint32 Box = Id1(R, Self.Form, TEXT("STOL")); TArray<uint32> Ks; R.ItemsOf(R.Player).GetKeys(Ks); for (uint32 It : Ks) MoveItems(R, R.Player, Box, It, StolenCount(R, R.Player, It), false, true); }
		if (Arg(Args, 1).T == FPapVal::None || Arg(Args, 1).Truth())   // abGoToJail: out to the faction's JAIL marker (the world's JailTick moves the player)
		{
			FFaction F; const FRecordInfo* Fr = Rec(R, Self.Form);
			if (Fr && GameFiles::Faction(*R.G, *Fr, F) && F.Jail) { TMap<FString, FPapVal>& Ps = R.State.FindOrAdd(FPapObj{R.Player, -1}); Ps.Add(TEXT("jail_go"), FPapVal::Of(int32(F.Jail))); Ps.Add(TEXT("jail_go_dest"), FPapVal::Of(false)); Ps.Add(TEXT("jail_go_for"), FPapVal::Of(0.f)); }
			else Told(TEXT("faction.playerpaycrimegold: no JAIL marker"));
		}
		return true;
	}},
	{TEXT("faction.sendplayertojail,faction.sendassaultalarm"), NATIVE { WorldOr(R, Name, Self, Args, Ret, Wait, TEXT("jail and alarms are the world's")); return true; }},   // Faction Script; unchecked
	{TEXT("faction.getstolenitemvaluecrime,faction.getstolenitemvaluenocrime"), NATIVE { int32 S = 0; TArray<uint32> Ks; R.ItemsOf(R.Player).GetKeys(Ks); for (uint32 It : Ks) S += StolenCount(R, R.Player, It) * ItemValue(R, It); Ret = FPapVal::Of(S); return true; }},   // Faction Script: stolen copies x value on the player (ponytail: the stolen-from owner and crime / no-crime split are not kept: both give the total); unchecked
	{TEXT("faction.isplayerexpelled"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("expelled"))); return true; }},   // Faction Script; unchecked
	{TEXT("faction.setplayerexpelled"), NATIVE { SetSt(R, Self, TEXT("expelled"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Faction Script; unchecked
	{TEXT("faction.setplayerenemy"), NATIVE { SetSt(R, Self, TEXT("player_enemy"), FPapVal::Of(Arg(Args, 0).Truth())); if (const uint32 P = ByEdid(R, TEXT("PlayerFaction"))) { const int32 Re = Args.Num() && !Arg(Args, 0).Truth() ? 0 : 1; R.FacRel.Add(uint64(Self.Form) << 32 | P, Re); R.FacRel.Add(uint64(P) << 32 | Self.Form, Re); } return true; }},   // Faction Script: with PlayerFaction both ways, enemy (default true) or neutral (OpenSky papyrus-script-state.md); unchecked
	{TEXT("faction.getreaction"), NATIVE { Ret = FPapVal::Of(FacReaction(R, Self.Form, Arg(Args, 0).O.Form)); return true; }},   // Faction Script: 0 neutral 1 enemy 2 ally 3 friend (FACT XNAM combat reaction, UESP); unchecked
	{TEXT("faction.setreaction"), NATIVE { if (Arg(Args, 1).AsInt() >= 0 && Arg(Args, 1).AsInt() <= 3) R.FacRel.Add(uint64(Self.Form) << 32 | Arg(Args, 0).O.Form, Arg(Args, 1).AsInt()); return true; }},   // Faction Script: one direction, 0 neutral 1 enemy 2 ally 3 friend; any other value changes nothing (OpenSky papyrus-world-reads.md); unchecked
	{TEXT("faction.modreaction"), NATIVE { R.FacRel.Add(uint64(Self.Form) << 32 | Arg(Args, 0).O.Form, FacReaction(R, Self.Form, Arg(Args, 0).O.Form) + Arg(Args, 1).AsInt()); return true; }},   // Faction Script; unchecked
	{TEXT("faction.setenemy"), NATIVE { const uint32 O = Arg(Args, 0).O.Form; R.FacRel.Add(uint64(Self.Form) << 32 | O, Arg(Args, 1).Truth() ? 0 : 1); R.FacRel.Add(uint64(O) << 32 | Self.Form, Arg(Args, 2).Truth() ? 0 : 1); return true; }},   // Faction Script: enemies, or neutral where asked; unchecked
	{TEXT("faction.setally"), NATIVE { const uint32 O = Arg(Args, 0).O.Form; R.FacRel.Add(uint64(Self.Form) << 32 | O, Arg(Args, 1).Truth() ? 3 : 2); R.FacRel.Add(uint64(O) << 32 | Self.Form, Arg(Args, 2).Truth() ? 3 : 2); return true; }},   // Faction Script: allies, or friends where asked; unchecked
	{TEXT("faction.isfactionincrimegroup"), NATIVE { Ret = FPapVal::Of(Ids(R, Self.Form, TEXT("CRGR")).Contains(Arg(Args, 0).O.Form) || Id1(R, Self.Form, TEXT("CRGR")) == Arg(Args, 0).O.Form); Told(TEXT("faction.isfactionincrimegroup: FACT CRGR read as one faction (unchecked layout)")); return true; }},   // Faction Script; unchecked
	// Location Script.
	{TEXT("location.setkeyworddata"), NATIVE { SetSt(R, Self, *FString::Printf(TEXT("kw:%08X"), Arg(Args, 0).O.Form), FPapVal::Of(Arg(Args, 1).AsFloat())); return true; }},   // Location Script; unchecked
	{TEXT("location.getkeyworddata"), NATIVE { Ret = FPapVal::Of(St(R, Self, *FString::Printf(TEXT("kw:%08X"), Arg(Args, 0).O.Form)).AsFloat()); return true; }},   // Location Script: 0 until set; unchecked
	{TEXT("location.ischild"), NATIVE { Ret = FPapVal::Of(LocationIsChild(R, Self.Form, Arg(Args, 0).O.Form)); return true; }},   // Location Script: LCTN PNAM chain; unchecked
	{TEXT("location.hascommonparent"), NATIVE { bool b = false; for (uint32 A = Id1(R, Self.Form, TEXT("PNAM")), d = 0; A && d < 32 && !b; A = Id1(R, A, TEXT("PNAM")), ++d) if (!Arg(Args, 1).O.Form || HasKeyword(R, A, Arg(Args, 1).O.Form)) b = LocationIsChild(R, A, Arg(Args, 0).O.Form); Ret = FPapVal::Of(b); return true; }},   // Location Script: a location is not its own parent, the shared one is above both (OpenSky papyrus-world-reads.md); unchecked
	{TEXT("location.iscleared"), NATIVE { Ret = FPapVal::Of(Flag(R, Self, TEXT("cleared"))); return true; }},   // Location Script; unchecked
	{TEXT("location.setcleared"), NATIVE { SetSt(R, Self, TEXT("cleared"), FPapVal::Of(Arg(Args, 0).Truth())); if (Arg(Args, 0).Truth()) MusicCleared(Self.Form); return true; }},   // Location Script; unchecked
	{TEXT("location.hasreftype"), NATIVE { bool b = false; for (uint32 X : R.RefsOfType.FindRef(Arg(Args, 0).O.Form)) if (LocationOf(R, X) == Self.Form || LocationIsChild(R, Self.Form, LocationOf(R, X))) { b = true; break; } Ret = FPapVal::Of(b); return true; }},   // Location Script: XLRT refs in it; unchecked
	{TEXT("location.getreftypealivecount,location.getreftypedeadcount"), NATIVE { int32 N = 0; const bool bDead = Name.Contains(TEXT("dead")); for (uint32 X : R.RefsOfType.FindRef(Arg(Args, 0).O.Form)) if (LocationOf(R, X) == Self.Form || LocationIsChild(R, Self.Form, LocationOf(R, X))) N += Flag(R, Obj(X), TEXT("dead")) == bDead; Ret = FPapVal::Of(N); return true; }},   // Location Script (ponytail: disabled refs counted, the world's kills not seen); unchecked
	{TEXT("location.issamelocation"), NATIVE { Ret = FPapVal::Of(Self.Form == Arg(Args, 0).O.Form); return true; }},   // Location Script; unchecked
	// Cell Script.
	{TEXT("cell.isinterior"), NATIVE { const FRecordInfo* C = Rec(R, Self.Form); Ret = FPapVal::Of(C && !C->World); return true; }},   // Cell Script; unchecked
	{TEXT("cell.reset"), NATIVE { SetSt(R, Self, TEXT("reset"), FPapVal::Of(1)); return true; }},   // Cell Script: resets on its next load (ADovahWorld::ResetCell; CK wiki "Reset - Cell"); unchecked
	{TEXT("cell.setpublic"), NATIVE { SetSt(R, Self, TEXT("public"), FPapVal::Of(Arg(Args, 0).Truth())); return true; }},   // Cell Script; unchecked
	{TEXT("cell.setfogcolor,cell.setfogplanes,cell.setfogpower"), NATIVE { SetSt(R, Self, *Name.Mid(5), FPapVal::Of(Arg(Args, 0).AsFloat())); Told(Name + TEXT(": kept, the room's fog is not changed yet")); return true; }},   // Cell Script; unchecked
	// Spell, Scroll, Potion, Ingredient, Enchantment, MagicEffect Script.
	{TEXT("spell.cast,scroll.cast"), NATIVE { CastSpell(R, Self.Form, R.RefOf(Arg(Args, 0).O), R.RefOf(Arg(Args, 1).O)); return true; }},   // Spell / Scroll Script: from the source at the target (None = the source); unchecked
	{TEXT("spell.remotecast"), NATIVE { CastSpell(R, Self.Form, R.RefOf(Arg(Args, 1).O) ? R.RefOf(Arg(Args, 1).O) : R.RefOf(Arg(Args, 0).O), R.RefOf(Arg(Args, 2).O)); return true; }},   // Spell Script: the blame actor counts as the caster; unchecked
	{TEXT("spell.ishostile,scroll.ishostile,enchantment.ishostile"), NATIVE { Ret = FPapVal::Of(Hostile(R, Self.Form)); return true; }},   // Spell Script and kin: any effect's MGEF flagged Hostile; unchecked
	{TEXT("potion.ishostile,ingredient.ishostile"), NATIVE   // the costliest effect decides, as a brew would (OpenSky alchemy.md); ties keep the first
	{
		int32 Best = -1; uint32 Mg = 0; for (const FSpell::FEffect& Fx : EffectsOf(R, Self.Form)) { const int32 C = EffectCost(R, Fx.Mgef, Fx.Magnitude, float(Fx.Duration)); if (C > Best) { Best = C; Mg = Fx.Mgef; } }
		FMagicEffect M; Ret = FPapVal::Of(Mg && Mgef(R, Mg, M) && (M.Flags & 1)); return true;
	}},
	{TEXT("spell.preload,spell.unload"), NATIVE { return true; }},   // Spell Script: art loading is the world's own
	{TEXT("ingredient.learneffect"), NATIVE { SetSt(R, Self, *FString::Printf(TEXT("known:%d"), Arg(Args, 0).AsInt()), FPapVal::Of(true)); return true; }},   // Ingredient Script; unchecked
	{TEXT("ingredient.learnnexteffect"), NATIVE { int32 i = 0; for (; i < 4; ++i) if (!Flag(R, Self, *FString::Printf(TEXT("known:%d"), i))) break; if (i < 4) SetSt(R, Self, *FString::Printf(TEXT("known:%d"), i), FPapVal::Of(true)); Ret = FPapVal::Of(i < 4 ? i : -1); return true; }},   // Ingredient Script: the next of its 4; unchecked
	{TEXT("ingredient.learnalleffects"), NATIVE { for (int32 i = 0; i < 4; ++i) SetSt(R, Self, *FString::Printf(TEXT("known:%d"), i), FPapVal::Of(true)); return true; }},   // Ingredient Script; unchecked
	{TEXT("magiceffect.getassociatedskill"), NATIVE { FMagicEffect M; if (const FRecordInfo* I = Rec(R, Self.Form)) GameFiles::MagicEffect(*I, M); Ret = FPapVal::Of(FString(M.Skill >= 6 && M.Skill < 24 ? SkillNames[M.Skill - 6] : TEXT(""))); return true; }},   // MagicEffect Script: MGEF DATA skill actor value 6-23 (UESP); unchecked
	// Message Script (the text to the log; the HUD's message boxes later).
	{TEXT("message.show"), NATIVE { FQuestRun::FHudMsg M; M.Kind = -1; M.Mesg = Self.Form; for (int32 i = 0; i < 9; ++i) M.Args.Add(Arg(Args, i).AsFloat()); R.HudMsgs.Add(M); Ret = FPapVal::Of(0); return true; }},   // Message Script: the HUD shows it (MESG DNAM: box or notification); ponytail: returns button 0 at once (the script does not wait for the box)
	{TEXT("message.showashelpmessage"), NATIVE { FQuestRun::FHudMsg M; M.Kind = 2; M.Mesg = Self.Form; M.Event = Arg(Args, 0).Text(); M.Dur = Arg(Args, 1).AsFloat(); M.Gap = Arg(Args, 2).AsFloat(); M.Times = Arg(Args, 3).AsInt(); R.HudMsgs.Add(M); return true; }},   // Message Script (event, duration, interval, maxTimes)
	{TEXT("message.resethelpmessage"), NATIVE { FQuestRun::FHudMsg M; M.Kind = 3; M.Event = Arg(Args, 0).Text(); R.HudMsgs.Add(M); return true; }},   // Message Script
	// SoundCategory, MusicType, ImageSpaceModifier, EffectShader, VisualEffect, ShaderParticleGeometry Script: kept for the world to draw later.
	{TEXT("soundcategory.mute,soundcategory.unmute,soundcategory.pause,soundcategory.unpause"), NATIVE { SetSt(R, Self, Name.Contains(TEXT("mute")) ? TEXT("muted") : TEXT("paused"), FPapVal::Of(!Name.Contains(TEXT("un"))) ); return true; }},   // SoundCategory Script; unchecked
	{TEXT("soundcategory.setvolume,soundcategory.setfrequency"), NATIVE { SetSt(R, Self, *Name.Mid(14), FPapVal::Of(Arg(Args, 0).AsFloat())); return true; }},   // SoundCategory Script; unchecked
	{TEXT("musictype.add"), NATIVE { R.Music.AddUnique(Self.Form); return true; }},   // MusicType Script; unchecked
	{TEXT("musictype.remove"), NATIVE { R.Music.Remove(Self.Form); return true; }},   // MusicType Script; unchecked
	{TEXT("imagespacemodifier.apply,imagespacemodifier.applycrossfade"), NATIVE { R.Imods.Remove(Self.Form); R.Imods.Add(Self.Form); return true; }},   // ImageSpaceModifier Script: the last applied is on top; unchecked
	{TEXT("imagespacemodifier.remove"), NATIVE { R.Imods.Remove(Self.Form); return true; }},   // ImageSpaceModifier Script; unchecked
	{TEXT("imagespacemodifier.removecrossfade"), NATIVE { R.Imods.Reset(); return true; }},   // ImageSpaceModifier Script (global: the cross-faded one off); unchecked
	{TEXT("imagespacemodifier.popto"), NATIVE { R.Imods.Remove(Self.Form); R.Imods.Remove(Arg(Args, 0).O.Form); R.Imods.Add(Arg(Args, 0).O.Form); return true; }},   // ImageSpaceModifier Script; unchecked
	{TEXT("effectshader.play,visualeffect.play"), NATIVE { SetSt(R, RefObj(R, Arg(Args, 0).O), *FString::Printf(TEXT("fx:%08X"), Self.Form), FPapVal::Of(Arg(Args, 1).AsFloat() < 0 ? -1.f : FMath::Max(Arg(Args, 1).AsFloat(), 0.001f))); return true; }},   // EffectShader / VisualEffect Script: on that object for the seconds given (-1 = until Stop); unchecked
	{TEXT("effectshader.stop,visualeffect.stop"), NATIVE { SetSt(R, RefObj(R, Arg(Args, 0).O), *FString::Printf(TEXT("fx:%08X"), Self.Form), FPapVal()); return true; }},   // EffectShader / VisualEffect Script; unchecked
	{TEXT("shaderparticlegeometry.apply,shaderparticlegeometry.remove"), NATIVE { SetSt(R, Obj(R.Player), TEXT("particle_geometry"), FPapVal::Of(Name.EndsWith(TEXT("apply")) ? Self : FPapObj())); return true; }},   // ShaderParticleGeometry Script (rain / snow sheets): one at a time; unchecked
	// Package, Keyword, Topic, Quest, LeveledItem / LeveledActor / LeveledSpell Script.
	{TEXT("package.getowningquest"), NATIVE { Ret = FPapVal::Of(Obj(Id1(R, Self.Form, TEXT("QNAM")))); return true; }},   // Package Script: PACK QNAM (UESP); unchecked
	{TEXT("package.gettemplate"), NATIVE { const FPackage* P = R.G ? R.G->Packages.Find(Self.Form) : nullptr; Ret = FPapVal::Of(Obj(P ? P->Template : 0u)); return true; }},   // Package Script: PKCU template; unchecked
	{TEXT("keyword.sendstoryevent,keyword.sendstoryeventandwait"), NATIVE { FQuestRun::FStory E; E.Code = TEXT("SCPT"); E.K1 = Self.Form; E.L1 = Arg(Args, 0).O.Form; E.R1 = R.RefOf(Arg(Args, 1).O); E.R2 = R.RefOf(Arg(Args, 2).O); E.V1 = float(Arg(Args, 3).AsInt()); E.V2 = float(Arg(Args, 4).AsInt()); Ret = FPapVal::Of(R.StoryEvent(E)); return true; }},   // Keyword Script: SCPT story event (OpenSky story-manager.md: the walk is synchronous, so AndWait returns at once)
	{TEXT("topic.add"), NATIVE { SetSt(R, Self, TEXT("added"), FPapVal::Of(true)); return true; }},   // Topic Script; unchecked
	{TEXT("quest.updatecurrentinstanceglobal"), NATIVE { const FQuestRun::FRun* Q = R.Quests.Find(Self.Form); Ret = FPapVal::Of(Q && Q->Q.TextGlobals.Contains(Arg(Args, 0).O.Form)); return true; }},   // Quest Script: true when the global is in the quest's Text Display Globals (QTGL), so its journal text shows the live value; one instance per quest here (unproven: the return rule is not on the CK wiki page); unchecked
	{TEXT("quest.isstarting,quest.isstopping"), NATIVE { Ret = FPapVal::Of(false); return true; }},   // Quest Script: starts and stops happen at once here; unchecked
	{TEXT("quest.reset"), NATIVE { if (FQuestRun::FRun* Q = R.Quests.Find(Self.Form)) { Q->Stage = 0; Q->Stages.Reset(); Q->Objectives.Reset(); } R.Event(Self, TEXT("OnReset"), {}); return true; }},   // Quest Script; unchecked
	{TEXT("leveleditem.addform,leveledactor.addform,leveledspell.addform"), NATIVE { const uint32 F = Arg(Args, 0).O.Form; if (!F) return true; R.AddedForms.FindOrAdd(Self.Form).AddUnique(F); R.G->ScriptEntries.FindOrAdd(Self.Form).Add(FIntVector(Arg(Args, 1).AsInt(), int32(F), Name.StartsWith(TEXT("leveledspell")) ? 1 : FMath::Max(1, Arg(Args, 2).AsInt()))); return true; }},   // (form, level, count; LeveledSpell: form, level): GameFiles::Roll reads ScriptEntries after the record's own   // LeveledItem / LeveledActor / LeveledSpell Script; unchecked
	{TEXT("leveleditem.revert,leveledactor.revert,leveledspell.revert"), NATIVE { R.AddedForms.Remove(Self.Form); R.G->ScriptEntries.Remove(Self.Form); return true; }},   // Leveled* Script; unchecked
	// The world's (DovahWorld.cpp QuestNative): where the thing drawn is.
	{TEXT("objectreference.moveto,objectreference.is3dloaded,objectreference.getlinkedref,objectreference.isdisabled,objectreference.enable,objectreference.disable,objectreference.enablenowait,objectreference.disablenowait,")
	 TEXT("objectreference.tethertohorse,objectreference.getbaseobject,actor.setvehicle,actor.playidle,actor.evaluatepackage,actor.getactorbase,actor.getleveledactorbase,")
	 TEXT("game.showracemenu,game.showlimitedracemenu,scene.start,scene.forcestart,scene.isplaying,scene.getowningquest,scene.stop,scene.isactioncomplete,weather.forceactive,")
	 TEXT("objectreference.getpositionx,objectreference.getpositiony,objectreference.getpositionz,objectreference.getanglex,objectreference.getangley,objectreference.getanglez,objectreference.setposition,objectreference.setangle,")
	 TEXT("objectreference.getdistance,objectreference.getheadingangle,objectreference.movetomyeditorlocation,objectreference.movetonode,objectreference.movetointeractionlocation,objectreference.translateto,objectreference.splinetranslateto,")
	 TEXT("objectreference.setopen,objectreference.splinetranslatetorefnode,objectreference.stoptranslation,objectreference.playanimation,objectreference.playanimationandwait,objectreference.playgamebryoanimation,objectreference.playsyncedanimationss,")
	 TEXT("objectreference.playsyncedanimationandwaitss,objectreference.waitforanimationevent,objectreference.setanimationvariablefloat,objectreference.setanimationvariablebool,objectreference.setanimationvariableint,")
	 TEXT("objectreference.getanimationvariablefloat,objectreference.getanimationvariablebool,objectreference.getanimationvariableint,objectreference.setscale,objectreference.getscale,objectreference.getmass,objectreference.getlength,")
	 TEXT("objectreference.getwidth,objectreference.getheight,objectreference.gettriggerobjectcount,objectreference.isfurnitureinuse,objectreference.isfurnituremarkerinuse,objectreference.say,objectreference.applyhavokimpulse,")
	 TEXT("objectreference.knockareaeffect,objectreference.pushactoraway,objectreference.getcurrentscene,objectreference.delete,objectreference.hasnode,")
	 TEXT("actor.issneaking,actor.isrunning,actor.issprinting,actor.isweapondrawn,actor.drawweapon,actor.isbeingridden,actor.isonmount,actor.dismount,actor.getsitstate,actor.haslos,actor.isdetectedby,actor.movetopackagelocation,")
	 TEXT("actor.getcurrentpackage,actor.pathtoreference,actor.playidlewithtarget,")
	 TEXT("game.forcefirstperson,game.forcethirdperson,game.fasttravel,game.getsunpositionx,game.getsunpositiony,game.getsunpositionz,game.incrementskill,game.incrementskillby,game.advanceskill,game.requestautosave,game.requestsave,")
	 TEXT("debug.sendanimationevent,sound.play,sound.playandwait,sound.stopinstance,sound.setinstancevolume,weather.setactive,weather.releaseoverride,weather.getcurrentweather,weather.findweather,weather.getclassification,")
	 TEXT("weather.getoutgoingweather,weather.getcurrentweathertransition,weather.getskymode,cell.isattached,location.isloaded,weapon.fire,utility.getcurrentgametime"), &World},
};

static const TMap<FString, TPair<FFn, bool>>& Table()   // name -> (function, is a World entry)
{
	static const TMap<FString, TPair<FFn, bool>> T = []
	{
		TMap<FString, TPair<FFn, bool>> M;
		for (const FEntry& E : Entries) { TArray<FString> Ns; FString(E.Names).ParseIntoArray(Ns, TEXT(",")); for (const FString& N : Ns) M.Add(N, {E.Fn, E.Fn == &World}); }
		return M;
	}();
	return T;
}

bool IsLatent(const FString& Name) { return Name.Equals(TEXT("utility.wait"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("utility.waitmenumode"), ESearchCase::IgnoreCase) || Name.Equals(TEXT("utility.waitgametime"), ESearchCase::IgnoreCase); }   // the ones Run gives a Wait for (keep in step)

TArray<FString> Listed() { TArray<FString> K; Table().GetKeys(K); K.Sort(); return K; }

const TCHAR* SkillName(int32 Index) { return Index >= 0 && Index < 18 ? SkillNames[Index] : TEXT(""); }

const TCHAR* Status(const FString& Name)
{
	const TPair<FFn, bool>* E = Table().Find(Name.ToLower());
	return !E ? TEXT("stub") : E->Value ? TEXT("world") : TEXT("built");
}

bool Run(FQuestRun& R, const FString& Name, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait)
{
	if (const TPair<FFn, bool>* E = Table().Find(Name)) return E->Key(R, Name, Self, Args, Ret, Wait);
	if (World(R, Name, Self, Args, Ret, Wait)) return true;      // one the world has that the table does not list yet (the world handles them in DovahWorld.cpp)
	static TSet<FString> Told;
	if (!Told.Contains(Name)) { Told.Add(Name); UE_LOG(LogPapNatives, Display, TEXT("natives: %s not built (stub)"), *Name); }
	return false;
}

// Condition functions answered by the Papyrus native that asks the same question, so both give one answer (OpenSky
// papyrus-condition-twins.md). Numbers + names: the DumpRefs check against xEdit's names (<lab>\v5\condition_functions.txt); a lookup only: a
// question that needs state we do not keep stays not run. Self = the run-on ref, a form parameter = P1.
float AskCondition(FQuestRun& R, const FCondition& C, uint32 Subject, uint32 Quest, bool& bKnown)
{
	bKnown = true;
	const FPapObj Me = Obj(Subject), Base = Obj(BaseOf(R, Subject));
	auto Twin = [&](const TCHAR* Native, const FPapObj& Self, const TArray<FPapVal>& A) { FPapVal Ret; float Wait = 0; if (!Run(R, Native, Self, A, Ret, Wait)) bKnown = false; return Ret; };
	const TArray<FPapVal> P1 = {FPapVal::Of(Obj(C.P1))};
	auto B = [](bool b) { return b ? 1.f : 0.f; };
	const int32 Av = int32(C.RawP1);   // an actor value parameter: the table's index (OpenSky actor-value-names.md); outside the table: not run
	auto Pct = [&](int32 i) { const float M = AvMax(R, Subject, i); return M > 0 ? FMath::Clamp(AvCur(R, Subject, i) / M, 0.f, 1.f) : 0.f; };
	switch (C.Func)
	{
	case 14: if (Av >= 0 && Av < 164) return AvCur(R, Subject, Av); break;                         // GetActorValue: the current value (the getactorvalue native's store)
	case 277: if (Av >= 0 && Av < 164) return AvBase(R, Subject, Av); break;                       // GetBaseActorValue: no modifiers, so a potion cannot meet a perk's need (OpenSky condition-functions.md)
	case 640: if (Av >= 0 && Av < 164) return Pct(Av); break;                                      // GetActorValuePercent: current / max, 0 to 1
	case 430: return Pct(24);                                                                      // GetHealthPercentage: health / its max, 0 to 1
	case 46: return B(Twin(TEXT("actor.isdead"), Me, {}).Truth());                                 // GetDead
	case 47: return Twin(TEXT("objectreference.getitemcount"), Me, P1).AsFloat();                  // GetItemCount
	case 48: { static uint32 Gold = 0; if (!Gold && R.G) for (const TPair<uint32, FRecordInfo>& It : R.G->Records) if (It.Value.Edid == TEXT("Gold001")) { Gold = It.Key; break; }   // GetGold: how many Gold001 (OpenSky condition-functions.md)
		return Twin(TEXT("objectreference.getitemcount"), Me, {FPapVal::Of(Obj(Gold))}).AsFloat(); }
	case 69: return B(Twin(TEXT("actor.getrace"), Me, {}).O.Form == C.P1);                         // GetIsRace
	case 70: return B(Twin(TEXT("actorbase.getsex"), Base, {}).AsInt() == int32(C.RawP1));         // GetIsSex (0 male, 1 female)
	case 130: return B(Twin(TEXT("actor.getrace"), Obj(R.Player), {}).O.Form == C.P1);             // GetPCIsRace
	case 131: return B(Twin(TEXT("actorbase.getsex"), Obj(7u), {}).AsInt() == int32(C.RawP1));     // GetPCIsSex
	case 80: return Twin(TEXT("actor.getlevel"), Me, {}).AsFloat();                                // GetLevel
	case 136: return B(Subject == C.P1);                                                           // GetIsReference
	case 67: return B(Twin(TEXT("objectreference.getparentcell"), Me, {}).O.Form == C.P1);         // GetInCell
	case 310: return B(Twin(TEXT("objectreference.getworldspace"), Me, {}).O.Form == C.P1);        // GetInWorldspace
	case 32: { const uint32 A = Twin(TEXT("objectreference.getparentcell"), Me, {}).O.Form; return B(A && A == Twin(TEXT("objectreference.getparentcell"), Obj(C.P1), {}).O.Form); }   // GetInSameCell
	case 77: return float(FMath::RandRange(0, 99));                                                // GetRandomPercent: 0-99
	case 289: return B(Twin(TEXT("actor.isincombat"), Me, {}).Truth());                            // IsInCombat
	case 323: return Twin(TEXT("actor.getcombatstate"), Me, {}).AsFloat();                         // GetCombatState
	case 263: return B(Twin(TEXT("actor.isweapondrawn"), Me, {}).Truth());                         // IsWeaponOut
	case 286: return B(Twin(TEXT("actor.issneaking"), Me, {}).Truth());                            // IsSneaking
	case 353: return B(Subject == R.Player || Sig(R, BaseOf(R, Subject)) == TEXT("NPC_"));         // IsActor
	case 354: return B(Twin(TEXT("actor.isessential"), Me, {}).Truth());                           // IsEssential
	case 641: return B(Twin(TEXT("actorbase.isunique"), Base, {}).Truth());                        // IsUnique
	case 476: return B(Twin(TEXT("actorbase.isprotected"), Base, {}).Truth());                     // IsProtected
	case 237: return B(Twin(TEXT("actor.isghost"), Me, {}).Truth());                               // GetIsGhost
	case 365: return B(Twin(TEXT("actor.ischild"), Me, {}).Truth());                               // IsChild
	case 560: return B(HasKeyword(R, Subject, C.P1) || MagicHasKeyword(R, Subject, C.P1));        // HasKeyword; a spell / enchantment / scroll tab reads its effects' keywords (OpenSky perks.md)
	case 562: return B(HasKeyword(R, LocationOf(R, Subject), C.P1));                               // LocationHasKeyword: the run-on's current location
	case 359: return B(Twin(TEXT("objectreference.isinlocation"), Me, P1).Truth());                // GetInCurrentLoc
	case 403: return Twin(TEXT("actor.getrelationshiprank"), Me, P1).AsFloat();                    // GetRelationshipRank
	case 449: return Twin(TEXT("actor.getfactionreaction"), Me, P1).AsFloat();                     // GetFactionRelation
	case 426: return B(Twin(TEXT("objectreference.getvoicetype"), Me, {}).O.Form == C.P1);         // GetIsVoiceType
	case 264: return B(Twin(TEXT("actor.hasspell"), Me, P1).Truth());                              // HasSpell
	case 448: return B(Twin(TEXT("actor.hasperk"), Me, P1).Truth());                               // HasPerk
	case 214: return B(Twin(TEXT("actor.hasmagiceffect"), Me, P1).Truth());                        // HasMagicEffect
	case 453: return B(Twin(TEXT("actor.isplayerteammate"), Me, {}).Truth());                      // GetPlayerTeammate
	case 700: return B(Twin(TEXT("actor.iscommandedactor"), Me, {}).Truth());                      // IsCommandedActor
	case 580: return B(Twin(TEXT("actor.isbleedingout"), Me, {}).Truth());                         // IsBleedingOut
	case 594: return B(Twin(TEXT("actor.isflying"), Me, {}).Truth());                              // GetIsFlying
	case 566: return B(Quest && Subject && Subject == R.RefOf(FPapObj{Quest, int32(C.RawP1)}));     // GetIsAliasRef: the condition's quest's alias (its id)
	case 459: case 375: case 376: { const uint32 F = C.P1 ? C.P1 : CrimeFaction(R, Subject); return F ? float(Bounty(R, F, C.Func == 459 ? -1 : C.Func == 375 ? 1 : 0)) : 0.f; }   // GetCrimeGold / Violent / Nonviolent (the faction's twins): a null faction = the run-on's crime faction (OpenSky: the hold it stands in; no holds here)
	case 497: { const uint32 F = CrimeFaction(R, Subject); return B(F && R.ItemsOf(R.Player).FindRef(GoldId) >= Bounty(R, F, -1)); }   // CanPayCrimeGold: the run-on guard's crime faction (unchecked)
	case 402: return B(Flag(R, Me, TEXT("setbribed")));                                           // IsBribedbyPlayer: after SetBribed
	case 654: return B(R.ItemsOf(R.Player).FindRef(GoldId) >= BribeAmount(R, Subject));           // GetBribeSuccess: the player carries the price (OpenSky speech-checks.md)
	case 655: return B(IntimidateWins(R, Subject));                                                // GetIntimidateSuccess
	// The pairs of OpenSky papyrus-condition-twins.md (159 GetSitting and 550 IsSceneActionComplete stay the world's: AskWorld answers them),
	// then other functions whose native asks the same thing. Numbers + names checked by the DumpRefs check against xEdit's names.
	case 327: return B(Twin(TEXT("actor.isonmount"), Me, {}).Truth());                             // IsRidingMount
	case 633: return Twin(TEXT("actor.getflyingstate"), Me, {}).AsFloat();                         // GetFlyingState
	case 49: return Twin(TEXT("actor.getsleepstate"), Me, {}).AsFloat();                           // GetSleeping: 0 not .. 3 is .. 4 wants to stop (CK wiki)
	case 145: return B(Twin(TEXT("actor.istrespassing"), Me, {}).Truth());                         // IsTrespassing
	case 682: return B(Twin(TEXT("actor.wornhaskeyword"), Me, P1).Truth());                        // WornHasKeyword
	case 259: return B(Twin(TEXT("actor.hasfamilyrelationship"), Me, P1).Truth());                 // HasFamilyRelationship
	case 261: return B(Twin(TEXT("actor.hasparentrelationship"), Me, P1).Truth());                 // HasParentRelationship
	case 258: return B(Twin(TEXT("actor.hasassociation"), Me, {FPapVal::Of(Obj(C.P2)), FPapVal::Of(Obj(C.P1))}).Truth());   // HasAssociationType(actor, type): the native takes them the other way round
	case 699: return B(Twin(TEXT("objectreference.haseffectkeyword"), Me, P1).Truth());            // HasMagicEffectKeyword
	case 249: return B(Twin(TEXT("objectreference.isindialoguewithplayer"), Me, {}).Truth());      // IsInDialogueWithPlayer
	case 561: return B(Twin(TEXT("objectreference.hasreftype"), Me, P1).Truth());                  // HasRefType
	case 84: return Twin(TEXT("actorbase.getdeadcount"), Obj(C.P1), {}).AsFloat();                 // GetDeadCount(actor base)
	case 592: return Twin(TEXT("location.getreftypealivecount"), Obj(C.P1), {FPapVal::Of(Obj(C.P2))}).AsFloat();   // GetRefTypeAliveCount(location, ref type)
	case 625: return B(Twin(TEXT("location.isloaded"), Obj(C.P1), {}).Truth());                    // IsLocationLoaded(location)
	case 5: return B(Twin(TEXT("objectreference.islocked"), Me, {}).Truth());                      // GetLocked
	case 157: return Twin(TEXT("objectreference.getopenstate"), Me, {}).AsFloat();                 // GetOpenState: 1 open .. 3 closed (CK wiki)
	case 182: return B(Twin(TEXT("actor.isequipped"), Me, P1).Truth());                            // GetEquipped
	case 579: return B(C.P1 && Twin(TEXT("actor.getequippedshout"), Me, {}).O.Form == C.P1);       // GetEquippedShout
	case 132: return B(Twin(TEXT("actor.isinfaction"), Obj(R.Player), P1).Truth());                // GetPCInFaction
	case 61: return B(Twin(TEXT("actor.isalarmed"), Me, {}).Truth());                              // GetAlarmed
	case 125: return B(Twin(TEXT("actor.isguard"), Me, {}).Truth());                               // IsGuard
	case 491: return B(Twin(TEXT("objectreference.ismapmarkervisible"), Me, {}).Truth());          // GetMapMarkerVisible
	case 250: return B(Twin(TEXT("location.iscleared"), Obj(C.P1), {}).Truth());                   // GetLocationCleared(location)
	case 565: return B(C.P1 && Twin(TEXT("objectreference.geteditorlocation"), Me, {}).O.Form == C.P1);   // GetIsEditorLocation(location)
	case 606: return Twin(TEXT("location.getkeyworddata"), Obj(C.P1), {FPapVal::Of(Obj(C.P2))}).AsFloat();   // GetKeywordDataForLocation(location, keyword)
	case 651: return Twin(TEXT("location.getkeyworddata"), Obj(LocationOf(R, Subject)), P1).AsFloat();   // GetKeywordDataForCurrentLocation(keyword)
	case 149: { const FPapVal W = Twin(TEXT("weather.getcurrentweather"), Obj(0u), {}); return B(C.P1 && W.O.Form == C.P1); }   // GetIsCurrentWeather (the world's)
	case 161: { const FPapVal P = Twin(TEXT("actor.getcurrentpackage"), Me, {}); return B(C.P1 && P.O.Form == C.P1); }       // GetIsCurrentPackage (the world's)
	case 652: { const uint32 F = CrimeFaction(R, Subject); return B(F && F == CrimeFaction(R, C.P1)); }   // GetInSharedCrimeFaction (ponytail: one crime faction each, crime groups not read)
	case 465: { int32 N = 0; for (const TPair<uint32, int32>& It : R.ItemsOf(Subject)) if (HasKeyword(R, It.Key, C.P1)) N += It.Value; return float(N); }   // GetKeywordItemCount: items carrying that keyword
	case 707: return B(HasKeyword(R, R.RefOf(St(R, Me, TEXT("combat_target")).O), C.P1));        // GetCombatTargetHasKeyword
	case 255: { FVendor V; return B(VendorOf(R, Subject, V) && V.Why.IsEmpty() && VendorOpen(R, V)); }   // GetOffersServicesNow: a vendor faction whose hours, place and conditions hold (OpenSky vendor-factions.md)
	case 659: if (GTempering) return B(Id1(R, GTempering, TEXT("EITM")) != 0); break;             // EPTemperingItemIsEnchanted: the item a Temper call checks has a record enchantment (number: xEdit wbDefinitionsTES5.pas; not in condition_functions.txt)
	// What perk entry points ask (OpenSky perks.md "Condition tabs", perk-entry-points.md). Numbers: xEdit wbDefinitionsTES5.pas
	// condition list (read from its source; not in condition_functions.txt: unproven until a DumpRefs -Quests run prints xEdit's name).
	case 660: if (GTempering) return B(HasKeyword(R, GTempering, C.P1)); break;                   // EPTemperingItemHasKeyword
	case 693: if (GEpSpell) return B(MagicHasKeyword(R, GEpSpell, C.P1)); break;                  // EPMagic_SpellHasKeyword: the spell the entry point binds
	case 696: if (GEpSpell) { for (const FSpell::FEffect& Fx : EffectsOf(R, GEpSpell)) { FMagicEffect M; if (Mgef(R, Fx.Mgef, M) && M.Skill == int32(C.RawP1)) return 1.f; } return 0.f; } break;   // EPMagic_SpellHasSkill: an effect of that magic skill (MGEF DATA Magic Skill)
	case 500: if (GBrewPoison >= 0) return float(GBrewPoison); break;                              // EPAlchemyGetMakingPoison
	case 501: if (GBrewMgef) return B(HasKeyword(R, GBrewMgef, C.P1)); break;                      // EPAlchemyEffectHasKeyword: the effect Brew weighs
	case 72: if (!R.Ref(Subject) && Subject != R.Player) return B(Subject == C.P1); break;        // GetIsID on a base form (a weapon / spell / item tab); a placed ref: the world's
	case 372: { const uint32 F = R.Ref(Subject) || Subject == R.Player ? BaseOf(R, Subject) : Subject; const TArray<uint32> L = Ids(R, C.P1, TEXT("LNAM")); return B(L.Contains(F) || L.Contains(Subject)); }   // IsInList: the FLST holds it (a ref: its base)
	case 715: { const uint32 Kw = ByEdid(R, TEXT("ActorTypeUndead")); return B(Kw && (HasKeyword(R, Subject, Kw) || HasKeyword(R, Npc(R, Subject).Race, Kw))); }   // IsUndead: the keyword on the NPC_ or its race (OpenSky magic-archetypes.md, Turn Undead)
	case 673: if (GStrike.Kind >= 0 && Subject == GStrike.Attacker) return B(GStrike.Kind == 1); break;   // IsPowerAttacking, during a blow StrikePerks weighs; otherwise the world's
	case 697: if (GStrike.Kind >= 0 && Subject == GStrike.Attacker) { const FRecordInfo* K = Rec(R, C.P1); return B(GStrike.Kind == 1 && K && K->Edid.StartsWith(TEXT("PowerAttackType"))); } break;   // IsAttackType: the keyword's editor ID stands in for the race's attack data (OpenSky's rule; ponytail: any power direction matches, power bash not told apart)
	// The condition-functions audit's missing ones a native or our state already answers (OpenSky condition-functions.md,
	// papyrus-condition-twins.md). Numbers: in condition_functions.txt = proven; the rest read from xEdit wbDefinitionsTES5.pas, marked "unproven"
	// until a DumpRefs -Quests run prints xEdit's name for them. An alias parameter: the condition's quest's alias (its id), as 566.
	case 6: { const TCHAR* Ax = C.RawP1 == 88 ? TEXT("x") : C.RawP1 == 89 ? TEXT("y") : C.RawP1 == 90 ? TEXT("z") : nullptr; if (Ax) return Twin(*(FString(TEXT("objectreference.getposition")) + Ax), Me, {}).AsFloat(); break; }   // GetPos(axis) (unproven: number, axis 88 X 89 Y 90 Z = xEdit wbAxisEnum)
	case 36: return B(Twin(TEXT("utility.isinmenumode"), Obj(0u), {}).Truth());                   // MenuMode (unproven number; ponytail: any menu, the menu-type parameter not told apart)
	case 50: return B(Flag(R, Me, TEXT("talked_to_pc")));                                         // GetTalkedToPC: nothing sets it yet (dialogue would)
	case 60: return Twin(TEXT("actor.getfactionrank"), Me, P1).AsFloat() - Twin(TEXT("actor.getfactionrank"), Obj(C.P2), P1).AsFloat();   // GetFactionRankDifference(faction, actor) (unproven number)
	case 65: return Twin(TEXT("objectreference.getlocklevel"), Me, {}).AsFloat();                 // GetLockLevel (unproven number)
	case 79: case 629: case 630:                                                                   // GetQuestVariable / GetVMQuestVariable (quest, name) / GetVMScriptVariable (ref, name): a bound script's variable
	{
		FString N = C.S2.IsEmpty() ? C.S1 : C.S2; int32 Cut; if (N.FindLastChar(TEXT('.'), Cut)) N = N.Mid(Cut + 1);   // "Script.Var" or "::Var_var" (unproven text form: check one CTDA)
		if (const TArray<FPapVM::FInstance>* L = R.VM.Bound.Find(Obj(C.Func == 630 ? R.RefOf(Obj(C.P1)) : C.P1)))
			for (const FPapVM::FInstance& I : *L) for (const FString& K : {N, TEXT("::") + N + TEXT("_var"), TEXT("::") + N}) if (const FPapVal* V = I.Vars.Find(K)) return V->AsFloat();
		break;
	}
	case 91: return B(Twin(TEXT("actor.isalerted"), Me, {}).Truth());                              // GetIsAlerted (unproven number)
	case 99: return Twin(TEXT("objectreference.getheadingangle"), Me, P1).AsFloat();              // GetHeadingAngle(ref) (unproven number; the world's native)
	case 101: return B(Twin(TEXT("actor.isweapondrawn"), Me, {}).Truth());                         // IsWeaponMagicOut: drawn (ponytail: hands with a spell count the same)
	case 103: return B(Twin(TEXT("actor.isweapondrawn"), Me, {}).Truth() && St(R, Me, TEXT("eq_shield")).T == FPapVal::Obj);   // IsShieldOut (unproven number)
	case 108: case 109: case 398:                                                                  // GetWeaponAnimType / IsWeaponSkillType(av) (unproven) / IsWeaponInList(flst) (unproven): the right-hand weapon
	{
		const FPapVal W = St(R, Me, TEXT("eq_weapon_r")); FWeapon Wp; const FRecordInfo* I = W.T == FPapVal::Obj ? Rec(R, W.O.Form) : nullptr;
		if (C.Func == 398) return B(I && Ids(R, C.P1, TEXT("LNAM")).Contains(W.O.Form));
		if (!I || !GameFiles::Weapon(*I, Wp)) return 0.f;
		return C.Func == 108 ? float(Wp.AnimType) : B(Wp.Skill == int32(C.RawP1));
	}
	case 127: case 226: case 227: return 0.f;                                                      // HasBeenEaten / GetVampireFeed / GetCannibal (unproven numbers): no feeding system sets them, so 0 (a "not run" would fail the whole list)
	case 203: return B(Flag(R, RefObj(R, Me), TEXT("destroyed")));                                 // GetDestroyed (unproven number): DamageObject's state
	case 470: return Twin(TEXT("objectreference.getcurrentdestructionstage"), Me, {}).AsFloat();   // GetDestructionStage (unproven number)
	case 180: case 181: case 567:                                                                  // HasSameEditorLocAsRef(ref, kw) / ..RefAlias(alias, kw) / GetIsEditorLocAlias(alias)
	{
		const uint32 Mine = Twin(TEXT("objectreference.geteditorlocation"), Me, {}).O.Form;
		const uint32 Other = C.Func == 180 ? Twin(TEXT("objectreference.geteditorlocation"), Obj(C.P1), {}).O.Form
			: C.Func == 181 ? (Quest ? Twin(TEXT("objectreference.geteditorlocation"), Obj(R.RefOf(FPapObj{Quest, int32(C.RawP1)})), {}).O.Form : 0u)
			: (Quest ? R.RefOf(FPapObj{Quest, int32(C.RawP1)}) : 0u);
		return B(Mine && Mine == Other);   // ponytail: the keyword parameter (a parent location with that keyword) not followed
	}
	case 223: return B(ActiveEffectsOn(R, Subject, [&](const FPapObj&, const FQuestRun::FEffect& E) { return E.Spell == C.P1; }) > 0);   // IsSpellTarget(spell): an effect of it on me
	case 244: return B(Flag(R, RefObj(R, Me), TEXT("setrestrained")));                             // GetRestrained: after SetRestrained
	case 266: { const FPapVal W = Twin(TEXT("weather.getcurrentweather"), Obj(0u), {}); return W.T == FPapVal::Obj ? B(Twin(TEXT("weather.getclassification"), W.O, {}).AsInt() == 0) : 0.f; }   // IsPleasant: classification 0 pleasant (CK wiki Weather.GetClassification; unchecked)
	case 247: case 274: case 282: case 305: case 631: case 637: case 642: case 703: return 0.f;   // GetIsUsedItemType, IsSmallBump, IsHorseStolen, GetPlayerAction, IsEntering/ExitingInteractionQuick, IsExitingInstant, GetLastBumpDirection: 0 (OpenSky condition-functions-world.md reads 0); numbers unproven except 274
	case 339: return B(Subject && Twin(TEXT("game.getplayerslastriddenhorse"), Obj(0u), {}).O.Form == Subject);   // IsPlayersLastRiddenMount (unproven number)
	case 360: case 444:                                                                            // GetInCurrentLocAlias(alias) / GetInCurrentLocFormList(flst)
	{
		const TArray<uint32> L = C.Func == 360 ? TArray<uint32>{Quest ? R.RefOf(FPapObj{Quest, int32(C.RawP1)}) : 0u} : Ids(R, C.P1, TEXT("LNAM"));
		for (uint32 Lc : L) if (Lc && Twin(TEXT("objectreference.isinlocation"), Me, {FPapVal::Of(Obj(Lc))}).Truth()) return 1.f;
		return 0.f;
	}
	case 408: return B(Subject && R.RefOf(Twin(TEXT("actor.getkiller"), Obj(C.P1), {}).O) == Subject);   // IsKiller(actor): I killed it
	case 447: case 675: if (!C.S1.IsEmpty()) return Twin(C.Func == 447 ? TEXT("objectreference.getanimationvariablefloat") : TEXT("objectreference.getanimationvariableint"), Me, {FPapVal::Of(C.S1)}).AsFloat(); break;   // GetGraphVariableFloat / Int(name) (unproven numbers): the world's graph read
	case 494: { if (Av < 0 || Av >= 164) break; const FQuestRun::FAvMods* M = ModsOf(R, Subject, Av); return AvBase(R, Subject, Av) + (M ? M->Perm : 0.f); }   // GetPermanentActorValue (unproven number): base + permanent, no temporary, no damage
	case 499: return float(R.Stats.FindRef(TEXT("days jailed")));                                 // GetDaysInJail: the Days Jailed stat (no jail yet: 0)
	case 656: case 657: return 0.f;                                                                // GetArrestedState / GetArrestingActor: no arrests are built, so never arrested
	case 513: return B(Subject && R.RefOf(Twin(TEXT("actor.getcombattarget"), Obj(C.P1), {}).O) == Subject);   // IsCombatTarget(actor): its combat target is me
	case 719: return B(Twin(TEXT("actor.ishostiletoactor"), Me, P1).Truth());                      // IsHostileToActor(actor) (unproven number)
	case 563: return B(Twin(TEXT("location.hasreftype"), Obj(LocationOf(R, Subject)), P1).Truth());   // LocationHasRefType(ref type): my current location
	case 568: return B(Twin(TEXT("actor.issprinting"), Me, {}).Truth());                           // IsSprinting (unproven number)
	case 570: return B(St(R, Me, *FString::Printf(TEXT("eq_spell_%d"), int32(C.RawP1))).T == FPapVal::Obj);   // HasEquippedSpell(source) (unproven number; source 0 left 1 right 2 other = EquipSpell's)
	case 596: { const FPapVal S = St(R, Me, *FString::Printf(TEXT("eq_spell_%d"), int32(C.RawP1))); return B(S.T == FPapVal::Obj && MagicHasKeyword(R, S.O.Form, C.P2)); }   // SpellHasKeyword(source, keyword)
	case 597: return Twin(TEXT("actor.getequippeditemtype"), Me, {FPapVal::Of(int32(C.RawP1))}).AsFloat();   // GetEquippedItemType(source)
	case 601: case 604: case 605: case 608: case 610:                                              // location-alias family: the condition's quest's alias (P1 alias id)
	{
		const uint32 L = Quest ? R.RefOf(FPapObj{Quest, int32(C.RawP1)}) : 0u; if (!L) return 0.f;
		if (C.Func == 601) return Twin(TEXT("location.getreftypealivecount"), Obj(L), {FPapVal::Of(Obj(C.P2))}).AsFloat();   // GetLocAliasRefTypeAliveCount
		if (C.Func == 604) return B(LocationOf(R, Subject) == LocationOf(R, L));                      // IsInSameCurrentLocAsRefAlias: a ref alias (ponytail: keyword not followed)
		if (C.Func == 605) return B(L == C.P2);                                                       // LocAliasIsLocation
		if (C.Func == 608) return Twin(TEXT("location.getkeyworddata"), Obj(L), {FPapVal::Of(Obj(C.P2))}).AsFloat();   // GetKeywordDataForAlias (unproven number)
		return B(HasKeyword(R, L, C.P2));                                                             // LocAliasHasKeyword
	}
	case 603: return B(LocationOf(R, Subject) && LocationOf(R, Subject) == LocationOf(R, R.RefOf(Obj(C.P1))));   // IsInSameCurrentLocAsRef(ref, kw) (unproven number; ponytail: keyword not followed)
	case 635: return B(Twin(TEXT("actor.isdoingfavor"), Me, {}).Truth());                          // IsInFavorState
	case 639: { float D; FMemory::Memcpy(&D, &C.RawP2, 4); const FPapVal V = Twin(TEXT("objectreference.getdistance"), Me, P1); return bKnown ? B(V.AsFloat() <= D) : 0.f; }   // GetWithinDistance(ref, float) (unproven number, float parameter as its bits)
	case 650: return B(Subject && R.RefOf(Twin(TEXT("objectreference.getlinkedref"), Obj(C.P1), {FPapVal::Of(Obj(C.P2))}).O) == Subject);   // IsLinkedTo(ref, keyword): its linked ref is me
	case 694: return B(Twin(TEXT("actor.getnobleedoutrecovery"), Me, {}).Truth());                 // GetNoBleedoutRecovery (unproven number)
	case 698: return B(Flag(R, RefObj(R, Me), TEXT("setallowflying"), true));                      // IsAllowedToFly: after SetAllowFlying (default allowed: unchecked)
	case 714: return B(Twin(TEXT("actor.isbeingridden"), Me, {}).Truth());                         // IsBeingRidden (unproven number)
	case 730: return B(Twin(TEXT("actor.isonmount"), Me, {}).Truth() && Twin(TEXT("actor.isflying"), Me, {}).Truth());   // IsOnFlyingMount (proven: condition_functions.txt): on a mount and flying (ponytail: the rider's flying state stands for the mount's; no flying mounts yet)
	case 718: return B(Sig(R, BaseOf(R, Subject)) == TEXT("DOOR") && !Twin(TEXT("objectreference.islocked"), Me, {}).Truth());   // IsUnlockedDoor (unproven number)
	case 722: { int32 N = 0; if (const TMap<FString, FPapVal>* M = R.State.Find(Me)) for (const TPair<FString, FPapVal>& P : *M) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth() && HasKeyword(R, FParse::HexNumber(*P.Key.Mid(3)), C.P1)) ++N; return float(N); }   // WornApparelHasKeywordCount(kw) (unproven number): worn marks, as WornHasKeyword
	case 726: return B(Twin(TEXT("objectreference.isdeleted"), Me, {}).Truth());                   // DoesNotExist (unproven number): deleted by a script
	case 734: return B(Twin(TEXT("actor.isoverencumbered"), Me, {}).Truth());                      // IsOverEncumbered (unproven number)
	case 39: { const uint32 N = ActiveEffectsOn(R, Subject, [&](const FPapObj&, const FQuestRun::FEffect& E) { FSpell Sp; const FRecordInfo* I = Rec(R, E.Spell); return I && GameFiles::Spell(*I, Sp) && Sp.Type == 1; }); return B(N > 0); }   // GetDisease: an active spell of SPIT type 1 Disease (unproven: xEdit wbDefinitionsTES5.pas SPIT Type enum)
	case 41: { float V = 0; if (const TMap<FString, FPapVal>* M = R.State.Find(Me)) for (const TPair<FString, FPapVal>& P : *M) if (P.Key.StartsWith(TEXT("eq:")) && P.Value.Truth()) { const uint32 F = FParse::HexNumber(*P.Key.Mid(3)); FItem It; const FRecordInfo* I = Rec(R, F); if (I && I->Sig == TEXT("ARMO") && GameFiles::Item(*I, It)) V += It.Value; } return V; }   // GetClothingValue: gold value of the worn ARMO (CK wiki; worn marks as WornHasKeyword)
	case 278: { const FRef* X = R.Ref(Subject); return B(X && C.P1 && X->Owner == C.P1); }       // IsOwner(owner): the ref's XOWN (ponytail: cell ownership not followed)
	case 432:                                                                                      // GetIsObjectType(form type) (unproven number): the run-on's base form's record type
	{
		static const TMap<uint32, FString> Types = {{0, TEXT("ACTI")}, {1, TEXT("ARMO")}, {2, TEXT("BOOK")}, {3, TEXT("CONT")}, {4, TEXT("DOOR")}, {5, TEXT("INGR")}, {6, TEXT("LIGH")}, {7, TEXT("MISC")},
			{8, TEXT("STAT")}, {9, TEXT("GRAS")}, {10, TEXT("TREE")}, {12, TEXT("WEAP")}, {13, TEXT("NPC_")}, {14, TEXT("LVLN")}, {15, TEXT("SPEL")}, {16, TEXT("ENCH")}, {17, TEXT("ALCH")}, {18, TEXT("LVLI")},
			{19, TEXT("KEYM")}, {20, TEXT("AMMO")}, {21, TEXT("FLOR")}, {22, TEXT("FURN")}, {23, TEXT("SOUN")}, {33, TEXT("TACT")}, {38, TEXT("FLST")}, {39, TEXT("PERK")}, {42, TEXT("MSTT")}, {46, TEXT("QUST")},
			{47, TEXT("PACK")}, {53, TEXT("FACT")}, {54, TEXT("NOTE")}, {58, TEXT("GLOB")}, {62, TEXT("MESG")}, {63, TEXT("COBJ")}, {67, TEXT("MGEF")}, {70, TEXT("KYWD")}, {71, TEXT("LCTN")}, {79, TEXT("SHOU")}};   // name table taken from xEdit wbDefinitionsTES5.pas wbFormTypeEnum (MPL-2.0; unproven)
		const FString* T = Types.Find(C.RawP1); if (!T) break;
		const uint32 F = R.Ref(Subject) || Subject == R.Player ? BaseOf(R, Subject) : Subject; return B(Sig(R, F) == *T);
	}
	case 571: case 572: { const FPapVal S = St(R, Me, *FString::Printf(TEXT("eq_spell_%d"), int32(C.RawP1))); FSpell Sp; const FRecordInfo* I = S.T == FPapVal::Obj ? Rec(R, S.O.Form) : nullptr; if (!I || !GameFiles::Spell(*I, Sp)) return 0.f; return float(C.Func == 571 ? Sp.CastType : Sp.Delivery); }   // GetCurrentCastingType / DeliveryType(source) (unproven numbers): the equipped spell's SPIT
	case 616: { RelRank(R, 0, 0); const uint32 Me0 = BaseOf(R, Subject); int32 Lo = 0; bool bAny = false; for (const TPair<uint64, int32>& It : R.Rel) if (It.Key && uint32(It.Key >> 32) == Me0) { Lo = bAny ? FMath::Min(Lo, It.Value) : It.Value; bAny = true; } return float(Lo); }   // GetLowestRelationshipRank: over its RELA (Papyrus scale, none = 0)
	case 720: return Twin(TEXT("objectreference.getheight"), Obj(R.RefOf(Obj(C.P1))), {}).AsFloat();   // GetTargetHeight(ref) (unproven number): the world's bounds height
	case 721: { const uint32 F = R.Ref(Subject) ? BaseOf(R, Subject) : Subject; const TArray<uint8> E = SubBytes(R, F, TEXT("ENIT")); if (Sig(R, F) != TEXT("ALCH") || E.Num() < 8) return 0.f; return B(Rd<uint32>(E, 4) & 0x20000); }   // IsPoison: ALCH ENIT flag Poison 0x20000 at byte 4 (unproven: xEdit wbDefinitionsTES5.pas ALCH ENIT)
	// The last condition functions nobody answered (OpenSky condition-functions.md, condition-functions-world.md). Numbers + names:
	// 144, 314, 123, 503, 624 in condition_functions.txt (proven); the rest from xEdit wbDefinitionsTES5.pas (unproven until DumpRefs -Quests prints them).
	case 170: { const int64 D = FMath::FloorToInt64(ClockDays(R)) - FMath::FloorToInt64(Rd<float>(SubBytes(R, ByEdid(R, TEXT("GameDaysPassed")), TEXT("FLTV")), 0, 0.f)); return float((D % 7 + 7) % 7); }   // GetDayOfWeek: 0 Sundas .. 6 Loredas, days since the new game's start (a Sundas, UESP Skyrim:Calendar)
	case 117: { const uint32 Cell = Twin(TEXT("objectreference.getparentcell"), Obj(R.Player), {}).O.Form; if (!Cell) break; return B(C.P1 && Ids(R, Cell, TEXT("XCLR")).Contains(C.P1)); }   // IsPlayerInRegion(region): the player's cell's XCLR regions
	case 487:                                                                                      // IsCarryable: the base is an item record; a LIGH needs its DATA carry flag (not read: the world's)
	{
		const FString S = Sig(R, R.Ref(Subject) ? BaseOf(R, Subject) : Subject); if (S == TEXT("LIGH")) break;
		static const TSet<FString> Items = {TEXT("WEAP"), TEXT("ARMO"), TEXT("BOOK"), TEXT("INGR"), TEXT("MISC"), TEXT("ALCH"), TEXT("KEYM"), TEXT("AMMO"), TEXT("SLGM"), TEXT("SCRL"), TEXT("APPA")};
		return B(Items.Contains(S));
	}
	case 503: { const uint32 Pack = Twin(TEXT("actor.getcurrentpackage"), Me, {}).O.Form; return B(Pack && (Rd<uint16>(SubBytes(R, Pack, TEXT("PKDT")), 8) & 0x200)); }   // GetAllowWorldInteractions: PKDT interrupt flags (uint16 at byte 8) bit 9 "World Interactions" (unproven offset: xEdit wbPKDTInterruptFlags); no package 0
	case 584:                                                                                      // GetRelativeAngle(ref, axis): Z the heading angle, X the pitch up to it (degrees, a thousandth); Y: not run
	{
		if (C.RawP2 == 90) return Twin(TEXT("objectreference.getheadingangle"), Me, P1).AsFloat();
		if (C.RawP2 != 88) break;
		auto Pos = [&](const FPapObj& O, const TCHAR* A) { return Twin(*(FString(TEXT("objectreference.getposition")) + A), O, {}).AsFloat(); };
		const FPapObj To = Obj(C.P1); const float Dx = Pos(To, TEXT("x")) - Pos(Me, TEXT("x")), Dy = Pos(To, TEXT("y")) - Pos(Me, TEXT("y")), Dz = Pos(To, TEXT("z")) - Pos(Me, TEXT("z"));
		return FMath::RoundToFloat(FMath::RadiansToDegrees(FMath::Atan2(Dz, FMath::Sqrt(Dx * Dx + Dy * Dy))) * 1000.f) / 1000.f;
	}
	case 602: { static const int32 Wp = AvIndex(TEXT("Ward Power")); return B(int32(C.RawP1) == (Wp >= 0 && AvCur(R, Subject, Wp) > 0 ? 1 : 0)); }   // IsWardState(state): 0 none, 1 absorbing (Ward Power up; ponytail: 2 broken is not tracked)
	case 713: if (GEpSpell) { const TArray<uint32> L = Ids(R, GEpSpell, TEXT("SPIT"), 1 << 20, 32); return B(C.P1 && L.Num() && L[0] == C.P1); } break;   // SpellHasCastingPerk(perk): the entry point's spell's SPIT half-cost perk (byte 32, unproven)
	case 731: return B(Twin(TEXT("actor.canflyhere"), Me, {}).Truth());                            // CanFlyHere
	case 332: return B(Twin(TEXT("actor.isindangerouswater"), Me, {}).Truth());                    // IsInDangerousWater: the native's flag (no water reads it yet: 0)
	case 144: return float(St(R, Me, TEXT("trespass_warns")).AsInt());                            // GetTrespassWarningLevel: warnings this guard gave (DovahTown writes the key); none 0
	case 123: return B(Flag(R, Me, TEXT("greeting_player")));                                     // IsGreetingPlayer: saying a greeting to the player now (DovahActors writes the key)
	case 681: if (Sig(R, Subject) == TEXT("AVIF")) return B(int32(Subject) - 0x44C + 6 == Av); break;   // EPMagic_IsAdvanceSkill(av): the Mod Skill Use tab's skill (AVIF 0x44C + k = actor value 6 + k, unproven; DovahPlayer passes it)
	case 692: if (Sig(R, Subject) == TEXT("AVIF")) return B(C.RawP1 == 0); break;                 // EPModSkillUsage_IsAdvanceAction(action): ponytail: every use is reported as 0 normal (power attack / bash / lockpick not passed)
	case 691: case 624: case 664: case 706: case 407: case 358: case 314: case 646: case 647: case 678: case 680: case 724: return 0.f;
	// EPModSkillUsage_AdvanceObjectHasKeyword (no object passed), GetInContainer (an item in a container is a count), GetReplacedItemType, HasBoundWeaponEquipped
	// (no bound weapons), GetVATSValue (no VATS), IsPlayerMovingIntoNewSpace (no loading screen while conditions run), IsActorAVictim (no victims kept),
	// GetIsCrashLandRequest, GetIsHastyLandRequest (no crash / hasty landings), ShouldAttackKill (kill moves chosen in code, not by idle conditions),
	// GetActivatorHeight (who the activator is: not known), EffectWasDualCast (no apply-time dual flag): the safe default 0 (OpenSky reads 0 for most)
	case 313: case 391: case 701: case 702: case 325: case 611: case 620: break;                 // GetPairedAnimation, IsPC1stPerson, IsStaggered, IsRecoiling, GetWithinPackageLocation, IsNullPackageData, GetPathingTargetAngleOffset: the world's (DovahActors)
	default: break;
	}
	bKnown = false;
	return 0.f;
}

}

TMap<uint32, int32>& FQuestRun::ItemsOf(uint32 Ref)              // first use: the records' baseline (OpenSky inventory-state.md), then a full override every change edits
{
	if (TMap<uint32, int32>* M = Items.Find(Ref)) return *M;
	TMap<uint32, int32>& M = Items.Add(Ref);
	const FRef* Rf = G ? G->Refs.Find(Ref) : nullptr;
	uint32 BaseId = Ref == Player ? 7u : Rf ? Rf->Base : 0u;
	const FRecordInfo* B = G ? G->Records.Find(BaseId) : nullptr;
	TArray<uint32> Worn;
	if (B && (B->Sig == TEXT("NPC_") || B->Sig == TEXT("LVLN")))   // an actor: its default outfit worn, one of each piece (GameFiles::Looks follows the template chain); its CNTO from the Use Inventory template (TPLT flag 0x100)
	{
		FActorLooks L; FRandomStream Rand(int32(Ref * 2654435761u));
		if (GameFiles::Looks(*G, BaseId, PapNatives::EncounterLevel(*this, Ref), Rand, L)) { Worn = L.Worn; BaseId = L.Npc; }   // ponytail: a leveled outfit may roll unlike the drawn body (its own seed)
		for (int32 d = 0; d < 8; ++d)   // depth limit 8 (OpenSky); a leveled template (LVLN) stops the walk
		{
			FActorRec A; const FRecordInfo* I = G->Records.Find(BaseId); if (!I || I->Sig != TEXT("NPC_")) break;
			GameFiles::ActorRec(*I, A); const FRecordInfo* T = A.Tpl ? G->Records.Find(A.Tpl) : nullptr;
			if (!(A.TFlags & 0x100) || !T || T->Sig != TEXT("NPC_")) break;
			BaseId = A.Tpl;
		}
		B = G->Records.Find(BaseId);
	}
	if (B)
		GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L)
		{
			if (S != TEXT("CNTO") || L < 8) return;
			uint32 It; int32 N; FMemory::Memcpy(&It, P, 4); FMemory::Memcpy(&N, P + 4, 4);
			if (!GameFiles::ActorSig(B->Sig)) It = G->Global(B->Plugin, It);
			const FRecordInfo* Li = It ? G->Records.Find(It) : nullptr;
			if (Li && Li->Sig == TEXT("LVLI"))                       // a leveled list rolls once, at the owner's encounter level (OpenSky leveled-lists.md), seeded by the ref so it stays the same
			{
				FRandomStream Rand(int32(Ref * 2654435761u ^ It)); TArray<TPair<uint32, int32>> Got;
				GameFiles::Roll(*G, It, PapNatives::EncounterLevel(*this, Ref), N, Rand, Got, 0);
				for (const TPair<uint32, int32>& Gi : Got) M.FindOrAdd(Gi.Key) += Gi.Value;
			}
			else if (It) M.FindOrAdd(It) += N;
		});
	for (uint32 W : Worn) { Items[Ref].FindOrAdd(W) += 1; PapNatives::Wear(*this, FPapObj{Ref, -1}, W, true); }   // worn, not only carried: a default outfit is what the actor has on
	return Items[Ref];
}
bool QuestItem(FQuestRun& R, uint32 Item) { return PapNatives::QuestItem(R, Item); }   // for DovahWorldParts.h (DovahWorldBuild ResetCell)

namespace PapNatives
{
void CastSpellFx(FQuestRun& R, uint32 Spell, uint32 Caster, uint32 Target, uint32 SkipMask) { CastSpell(R, Spell, Caster, Target, 0, SkipMask); }

FPapVal V(UDovahScript* O) { return O ? FPapVal::Of(FPapObj{uint32(O->PapForm), O->PapAlias}) : FPapVal(); }

UDovahScript* Obj(const FPapVal& V)
{
	if (V.T != FPapVal::Obj) return nullptr;
	if (FBlueprintHost::Current) return FBlueprintHost::Current->ObjOf(V.O);   // play: the form's script object (or its engine-type handle)
	static TMap<FPapObj, UDovahScript*> Handles;                // ponytail: a plain UDovahScript per form (rooted, never freed); the script's own Blueprint object once Blueprints run in the world
	UDovahScript*& H = Handles.FindOrAdd(V.O);
	if (!H) { H = NewObject<UDovahScript>(GetTransientPackage()); H->AddToRoot(); H->PapForm = int32(V.O.Form); H->PapAlias = V.O.Alias; }
	return H;
}

FPapVal Call(const TCHAR* Name, UDovahScript* Self, TArray<FPapVal>&& Args, float* WaitOut)
{
	FPapVal Ret; float Wait = 0;                                  // a latent native's wait goes back to PapWait (WaitOut); other callers do not wait
	const FString N = FString(Name);
	if (Current) { if (!Current->Native(N, V(Self).O, Args, Ret, Wait)) ++Current->VM.Missing.FindOrAdd(N); }
	else { static TSet<FString> Told; if (!Told.Contains(N)) { Told.Add(N); UE_LOG(LogPapNatives, Display, TEXT("natives: %s called with no runner"), Name); } }
	if (WaitOut) *WaitOut = Wait;
	return Ret;
}
}
