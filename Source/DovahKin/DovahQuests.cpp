// DovahQuests.cpp: quests, scenes and the world side of the script commands (QuestNative) (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"

static FVector CartWheelSupport(const TArray<TArray<FVector3f>>& Hulls, const FVector& Scale)
{
	FBox Box(ForceInit);
	for (const TArray<FVector3f>& Hull : Hulls) for (const FVector3f& P : Hull) Box += FVector(P.X, -P.Y, P.Z) * GameXform::CM * Scale;
	return Box.IsValid ? FVector(Box.GetCenter().X, Box.GetCenter().Y, Box.Min.Z) : FVector::ZeroVector;
}

static FTransform CartHingeTurn(const FVector& Pivot, const FVector& Axis, float Angle)
{
	const FQuat Q(Axis, Angle);
	return FTransform(Q, Pivot - Q.RotateVector(Pivot));   // vertices are model-space: rotate ABOUT the file's joint pivot
}

static FVector CartTrailPosition(const TArray<FVector>& Trail, const FVector& Horse, float Gap, FVector& Forward, int32& Cut)
{
	FVector End = Horse; Cut = 0;
	for (int32 i = Trail.Num() - 1; i >= 0; --i)
	{
		const float Length = float(FVector::Dist2D(End, Trail[i]));
		if (Length >= Gap && Length > UE_SMALL_NUMBER)
		{
			Forward = (End - Trail[i]).GetSafeNormal2D(); Cut = i;
			return FMath::Lerp(End, Trail[i], Gap / Length);
		}
		Gap -= Length; End = Trail[i];
	}
	// Not enough history (first frame / teleport): extend backwards, retaining the requested gap.
	if (Trail.Num() > 1) Forward = (Horse - Trail[0]).GetSafeNormal2D();
	return End - Forward * Gap;
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCartFollowCheck, "DovahKin.CartFollow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FCartFollowCheck::RunTest(const FString& Parameters)
{
	// Distinct model-space wheel hulls share a component origin. Their support points must remain distinct.
	TArray<TArray<FVector3f>> Front = {{FVector3f(-60, 90, 5), FVector3f(-40, 110, 45)}};
	TArray<TArray<FVector3f>> Back = {{FVector3f(40, -110, 5), FVector3f(60, -90, 45)}};
	const FVector A = CartWheelSupport(Front, FVector(2)), B = CartWheelSupport(Back, FVector(2));
	TestTrue(TEXT("Wheel probes retain axle and side offsets"), A.Equals(FVector(-50, -100, 5) * GameXform::CM * 2, 0.001) && B.Equals(FVector(50, 100, 5) * GameXform::CM * 2, 0.001));
	FVector Forward(1, 0, 0); int32 Cut = 0;
	const TArray<FVector> Straight = {FVector(0), FVector(100, 0, 0)};
	const FVector P = CartTrailPosition(Straight, FVector(105, 0, 0), 20, Forward, Cut);
	TestTrue(TEXT("Current partial segment moves the cart before another history sample"), P.Equals(FVector(85, 0, 0), 0.001));
	const TArray<FVector> Bend = {FVector(0), FVector(100, 0, 0), FVector(100, 100, 0)};
	const FVector Corner = CartTrailPosition(Bend, FVector(100, 105, 0), 120, Forward, Cut);
	TestTrue(TEXT("Gap follows the polyline through a bend"), Corner.Equals(FVector(85, 0, 0), 0.001) && Forward.Equals(FVector(1, 0, 0), 0.001));
	const FVector First = CartTrailPosition(Straight, FVector(105, 0, 0), 200, Forward, Cut);
	TestTrue(TEXT("A short initial trail retains the requested gap"), First.Equals(FVector(-95, 0, 0), 0.001));
	const FVector Pivot(100, 200, 50), Axle(160, 200, 50);
	const FTransform Steer = CartHingeTurn(Pivot, FVector::UpVector, UE_PI / 2);
	const FTransform Wheel = CartHingeTurn(Axle, FVector::ForwardVector, UE_PI / 3) * Steer;
	TestTrue(TEXT("Steering keeps its pivot fixed"), Steer.TransformPosition(Pivot).Equals(Pivot, 0.001));
	TestTrue(TEXT("Wheel rolls independently while its axle follows the steering parent"), Wheel.TransformPosition(Axle).Equals(Steer.TransformPosition(Axle), 0.001));
	return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPackageFragmentCheck, "DovahKin.PackageFragments", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FPackageFragmentCheck::RunTest(const FString& Parameters)
{
	FGameData G; FRecordInfo R; R.Sig = TEXT("PACK"); R.Edid = TEXT("TestPackage");
	TArray<uint8> V;
	auto Byte = [&](uint8 N) { V.Add(N); };
	auto Word = [&](uint16 N) { Byte(uint8(N)); Byte(uint8(N >> 8)); };
	auto Str = [&](const ANSICHAR* S) { const int32 N = FCStringAnsi::Strlen(S); Word(uint16(N)); V.Append(reinterpret_cast<const uint8*>(S), N); };
	Word(4); Word(1); Word(1); Str("TestPackageScript"); Byte(0); Word(0);   // VMAD header and script with no properties
	Byte(2); Byte(7); Str("TestPackageScript");   // PACK tail, all three lifecycle flags
	for (const ANSICHAR* Fn : {"Begin", "End", "Change"}) { Byte(1); Str("TestPackageScript"); Str(Fn); }
	R.Raw = {'V', 'M', 'A', 'D', uint8(V.Num()), uint8(V.Num() >> 8)}; R.Raw.Append(V);
	G.Records.Add(1, R); FRecordScripts Sc; GameFiles::RecordScripts(G, R, Sc);
	TestTrue(TEXT("PACK tail is consumed completely"), Sc.bAll && Sc.FragFlags == 7 && Sc.Fragments.Num() == 3);
	if (Sc.Fragments.Num() != 3) return false;
	for (int32 i = 0; i < 3; ++i) TestEqual(TEXT("Lifecycle flag maps to its event"), Sc.Fragments[i].Log, i);
	FPex Script; auto& O = Script.Objects.AddDefaulted_GetRef(); O.Name = TEXT("TestPackageScript");
	auto Id = [](const TCHAR* Name) { FPex::FValue X; X.Type = 1; X.S = Name; return X; };
	for (const TCHAR* Fn : {TEXT("Begin"), TEXT("End"), TEXT("Change")})
	{
		auto& F = O.Functions.AddDefaulted_GetRef(); F.Name = Fn; F.Return = TEXT("None"); F.Params.Add({TEXT("akActor"), TEXT("Actor")});
		FPex::FOp Set; Set.Op = 0x0d; Set.Args = {Id(Fn), Id(TEXT("akActor"))}; F.Code.Add(Set);
	}
	TMap<FString, FPex> Scripts; Scripts.Add(TEXT("testpackagescript"), MoveTemp(Script));
	FQuestRun Q; Q.Init(G, MoveTemp(Scripts), 0);
	for (int32 i = 0; i < 3; ++i) TestEqual(TEXT("Only the requested lifecycle fragment is queued"), Q.PackageEvent(1, 100 + i, i), 1);
	Q.VM.Tick(0.1f);
	const auto& Vars = Q.VM.Bound.FindChecked(FPapObj{1, -1})[0].Vars;
	TestEqual(TEXT("Begin receives akActor"), Vars.FindRef(TEXT("Begin")).O.Form, 100u);
	TestEqual(TEXT("End receives akActor"), Vars.FindRef(TEXT("End")).O.Form, 101u);
	TestEqual(TEXT("Change receives akActor"), Vars.FindRef(TEXT("Change")).O.Form, 102u);
	Q.PackageEvent(1, 103, 0); Q.VM.Tick(0.1f);
	TestEqual(TEXT("Re-entry retains previous fragment state"), Vars.FindRef(TEXT("End")).O.Form, 101u);
	return true;
}
#endif

struct ADovahWorld::FSceneRun
{
	uint32 Form = 0; FGameScene S; int32 Phase = -1; bool bOver = false;
	bool bStop = false;                               // stopped from outside (Stop, ForceStart, an interrupt, a behaviour end flag): end fragment, the quest keeps running
	bool bHolds = false;                              // entered its first phase: holds its actors until it ends (OpenSky scenes.md "Actors in two scenes")
	float Again = -1;                                 // flag 0x08 repeat: seconds left before phase 1 again (-1 = none)
	struct FAct { bool bOn = false, bDone = false; float Left = 0; TArray<TPair<FString, float>> Lines; int32 Line = -1; uint32 Who = 0; struct FSaid { FString Fuz; uint32 Emotion = 0, Value = 0; }; TArray<FSaid> Said; };
	TArray<FAct> Acts;                                // one per S.Actions
};

// The topic's line for this speaker (OpenSky dialogue.md, CK wiki Topic Info). INFOs in file order (Game.Records walk: load order kept, unchecked against
// the type 7 group order). Per speaker first: Say Once (ENAM flag 0x04) never again, Hours Until Reset (ENAM u16, 0..65535 = 0..24 h) not before it
// passed; then ANAM forced speaker (passes when the ref is not found) and the conditions. A passing Random (0x02) INFO starts a stack; the next passing
// INFO that is not Random, or is Random End (0x20), joins it and closes it; one of the stack is picked. Flag bits proven: xEdit INFO ENAM (0x02 Random, 0x04 Say once, 0x20 Random end; reset u16 / 2730.625 = hours).
// Choosing writes the speaker's said day (bCommit; false = only look: the menu's rows). ponytail: SaidDay is not saved yet (no save chunk), a reload forgets it.
static const TArray<uint32>* InfosOf(const FGameData& Game, uint32 Topic)   // a topic's INFOs in Game.Records order (one walk, kept)
{
	static TMap<uint32, TArray<uint32>> By; static const FGameData* For = nullptr;
	if (For != &Game) { For = &Game; By.Reset(); for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("INFO")) By.FindOrAdd(It.Value.World).Add(It.Key); }
	return By.Find(Topic);
}
static uint32 PickInfo(const FGameData& Game, FQuestRun& Q, TMap<uint64, double>& SaidDay, uint32 Topic, uint32 Who, uint32 Quest, double Day, FRandomStream& Rand, FInfo& Out, bool bCommit = true)
{
	const TArray<uint32>* Ids = Topic ? InfosOf(Game, Topic) : nullptr;
	if (!Ids) return 0;
	TArray<TPair<uint32, FInfo>> Stack;
	const FRef* Ref = Game.Refs.Find(Who);
	for (const uint32 Iid : *Ids)
	{
		const FRecordInfo* Rec = Game.Records.Find(Iid);
		FInfo I; if (!Rec || !GameFiles::Info(Game, *Rec, I)) continue;
		const double* Last = SaidDay.Find((uint64(Iid) << 32) | Who);
		if (Last && (I.Flags & 0x04)) continue;                                           // Say Once: this speaker said it
		if (Last && I.bEnam && I.Reset && (Day - *Last) * 24.0 < I.Reset * 24.0 / 65535.0) continue;   // Hours Until Reset: not yet for this speaker
		if (I.Speaker && Ref && Ref->Base && Ref->Base != I.Speaker) continue;            // ANAM: another speaker's line
		if (!Q.Pass(I.Conds, Who, Quest)) continue;                                        // failed lines neither join nor close a stack
		const bool bClose = !(I.Flags & 0x02) || (I.Flags & 0x20);
		Stack.Emplace(Iid, MoveTemp(I));
		if (bClose) break;
	}
	if (Stack.IsEmpty()) return 0;
	const int32 k = bCommit && Stack.Num() > 1 ? Rand.RandRange(0, Stack.Num() - 1) : 0;   // ponytail: a Random stack the topic ends without closing is picked from too; a look shows the first
	if (bCommit) SaidDay.Add((uint64(Stack[k].Key) << 32) | Who, Day);
	Out = MoveTemp(Stack[k].Value);
	return Stack[k].Key;
}

// Talking to an actor (OpenSky dialogue.md "Selection rules", "Branches", "Choosing a response"; dialogue-menu.md "A conversation").
// A topic first needs its quest (DIAL QNAM) running and that quest's dialogue conditions (QUST CTDA before NEXT) passing for the
// speaker; then PickInfo. Branches: DLBR QNAM quest, DNAM flags 0x01 top-level / 0x02 blocking / 0x04 exclusive (CK wiki Dialogue
// Branch; DNAM as the flags field unproven), SNAM starting topic (proven: xEdit "SNAM - Starting Topic"). Player topics = DIAL
// DATA category 0 (xEdit "Category=Topic"), greetings = SNAM HELO. INFO ENAM 0x01 Goodbye, 0x40 Invisible continue, 0x80 Walk Away
// (xEdit flag names; bit numbers unproven: the -Quests check counts set bits only).
struct FTalkBranch { uint32 Quest = 0, Flags = 0, Start = 0; };
static const TMap<uint32, FTalkBranch>& TalkBranches(const FGameData& Game)
{
	static TMap<uint32, FTalkBranch> By; static const FGameData* For = nullptr;
	if (For != &Game)
	{
		For = &Game; By.Reset();
		for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("DLBR"))
		{
			FTalkBranch& B = By.Add(It.Key);
			GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* P, int32 L)
			{
				if (L < 4) return; uint32 V; FMemory::Memcpy(&V, P, 4);
				if (S == TEXT("QNAM")) B.Quest = Game.Global(It.Value.Plugin, V); else if (S == TEXT("DNAM")) B.Flags = V; else if (S == TEXT("SNAM")) B.Start = Game.Global(It.Value.Plugin, V);
			});
		}
	}
	return By;
}
static const TArray<TPair<uint32, FTopic>>& TalkTopicList(const FGameData& Game, bool bHello)   // player topics (category 0) or greetings (HELO), priority high first, ties lower FormID
{
	static TArray<TPair<uint32, FTopic>> Pl, He; static const FGameData* For = nullptr;
	if (For != &Game)
	{
		For = &Game; Pl.Reset(); He.Reset();
		for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("DIAL")) { FTopic T; if (!GameFiles::Topic(Game, It.Value, T)) continue; if (T.Sub == TEXT("HELO")) He.Emplace(It.Key, T); else if (T.Tab == 0) Pl.Emplace(It.Key, MoveTemp(T)); }
		auto By = [](const TPair<uint32, FTopic>& A, const TPair<uint32, FTopic>& B) { return A.Value.Priority != B.Value.Priority ? A.Value.Priority > B.Value.Priority : A.Key < B.Key; };
		Pl.Sort(By); He.Sort(By);
	}
	return bHello ? He : Pl;
}
static uint32 TopicPick(const FGameData& Game, FQuestRun& Q, TMap<uint64, double>& SaidDay, uint32 Topic, const FTopic& T, uint32 Who, double Day, FRandomStream& Rand, bool bCommit, FInfo& Out)
{
	if (T.Quest)
	{
		const FQuestRun::FRun* R = Q.Quests.Find(T.Quest);
		if (!R || !R->bRunning || !Q.Pass(R->Q.DialogueConds, Who, T.Quest)) return 0;
	}
	return PickInfo(Game, Q, SaidDay, Topic, Who, T.Quest, Day, Rand, Out, bCommit);
}

void ADovahWorld::TalkLines(uint32 Id, const FInfo& I, TArray<FTalkLine>& Out)   // the responses said (a DNAM shared INFO's, the chain followed; voice files named after that target)
{
	FInfo Sh; const FInfo* From = &I; uint32 FromId = Id, Next = I.Shared;
	for (int32 n = 0; Next && n < 8; ++n) { const FRecordInfo* Si = Game.Records.Find(Next); FInfo Nx; if (!Si || !GameFiles::Info(Game, *Si, Nx)) break; FromId = Next; Next = Nx.Shared; Sh = MoveTemp(Nx); From = &Sh; }
	for (const FInfo::FResponse& Re : From->Responses)
	{
		const FString* V = VoiceOf.Find(FString::Printf(TEXT("%08x_%d"), FromId & 0xFFFFFF, Re.Id));
		float Sec = V ? VoiceSeconds(*V) : 0;
		if (Sec <= 0) Sec = 1.f + Re.Text.Len() * 0.06f;                                  // ponytail: no voice file found: a stand-in reading time
		Out.Add({Re.Text, V ? *V : FString(), Re.Emotion, Re.EmotionValue, Sec});
	}
}

TArray<FTalkRow> ADovahWorld::TalkRows(const TArray<uint32>* Links, uint32 Who)   // Links: a response's TCLT topics; nullptr = the general list (topics with no branch, or a top-level branch's start)
{
	TArray<FTalkRow> Rows;
	if (!Quests) return Rows;
	const double Day = FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0;
	const TMap<uint32, FTalkBranch>& Bs = TalkBranches(Game);
	TArray<TPair<uint32, FTopic>> Ls;
	if (Links) { for (uint32 L : *Links) { FTopic T; if (const FRecordInfo* R = Game.Records.Find(L); R && GameFiles::Topic(Game, *R, T)) Ls.Emplace(L, MoveTemp(T)); } Ls.Sort([](const TPair<uint32, FTopic>& A, const TPair<uint32, FTopic>& B) { return A.Value.Priority != B.Value.Priority ? A.Value.Priority > B.Value.Priority : A.Key < B.Key; }); }
	const TArray<TPair<uint32, FTopic>>& List = Links ? Ls : TalkTopicList(Game, false);
	for (const TPair<uint32, FTopic>& Tp : List)
	{
		if (!Links && Tp.Value.Branch) { const FTalkBranch* B = Bs.Find(Tp.Value.Branch); if (B && (!(B->Flags & 0x01) || B->Start != Tp.Key)) continue; }   // not a branch entry: only a link reaches it
		FInfo I; const uint32 Id = TopicPick(Game, *Quests, SaidDay, Tp.Key, Tp.Value, Who, Day, ActorRand, false, I);
		if (!Id) continue;
		FTalkRow& R = Rows.AddDefaulted_GetRef(); R.Topic = Tp.Key; R.Info = Id; R.Text = I.Prompt;
		if (R.Text.IsEmpty() && I.Shared) if (const FRecordInfo* Si = Game.Records.Find(I.Shared)) { FInfo Sh; GameFiles::Info(Game, *Si, Sh); R.Text = Sh.Prompt; }   // OpenSky's pick: the shared target's prompt only when the INFO has none
		if (R.Text.IsEmpty()) R.Text = Tp.Value.Name;
		if (R.Text.IsEmpty()) R.Text = Tp.Value.Edid;
		if (R.Text.IsEmpty()) R.Text = FString::Printf(TEXT("%08X"), Tp.Key);
		R.bNew = !SaidDay.Contains((uint64(Id) << 32) | Who);
	}
	return Rows;
}

bool ADovahWorld::TalkSay(uint32 Topic, FTalkSaid& S, TArray<FTalkRow>& Rows)
{
	S = FTalkSaid();
	const uint32 Who = TalkingTo; FTopic T; const FRecordInfo* Tr = Game.Records.Find(Topic);
	if (!Quests || !Who || !Tr || !GameFiles::Topic(Game, *Tr, T)) return false;
	FInfo I; const uint32 Id = TopicPick(Game, *Quests, SaidDay, Topic, T, Who, FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0, ActorRand, true, I);   // said-state first: a result script that selects again sees its line as said
	if (!Id) return false;
	S.Topic = Topic; S.Info = Id; S.bGoodbye = (I.Flags & 0x01) != 0; S.bContinue = (I.Flags & 0x40) != 0;
	TalkLines(Id, I, S.Lines);
	TalkWalkAway = (I.Flags & 0x80) ? I.WalkAway : 0;                                    // Walk Away: its TWAT topic is said if the player backs out
	const FTalkBranch* B = T.Branch ? TalkBranches(Game).Find(T.Branch) : nullptr;
	if (B && (B->Flags & 0x04)) TalkBranch.Add(Who, T.Branch); else TalkBranch.Remove(Who);   // an exclusive branch keeps the speaker; any other line takes it out
	const FPapObj Me{Id, -1};                                                          // the result script (TIF_), bound on first choice: the VMAD list with properties, else the bare fragment file
	static TSet<uint32> Bound; static const FQuestRun* For = nullptr; if (For != Quests.Get()) { For = Quests.Get(); Bound.Reset(); }
	if (!Bound.Contains(Id))
	{
		Bound.Add(Id); Quests->BindScripts(Me, I.Scripts.Scripts);
		if (!I.Scripts.FragmentFile.IsEmpty() && !I.Scripts.Scripts.ContainsByPredicate([&](const FScriptRef& Sc) { return Sc.Name.Equals(I.Scripts.FragmentFile, ESearchCase::IgnoreCase); })) Quests->VM.Bind(Me, I.Scripts.FragmentFile);
	}
	int32 Ran = 0;
	for (int32 Log = 0; Log < 2; ++Log) for (const FFragment& F : I.Scripts.Fragments) if (F.Log == Log) Ran += Quests->VM.Call(Me, F.Function, {FPapVal::Of(FPapObj{Who, -1})}, F.Script);   // begin, then end (akSpeakerRef)
	UE_LOG(LogDovahWorld, Display, TEXT("talk: %08X says INFO %08X of %s (%d lines, %d of %d fragments ran%s)"), Who, Id, *T.Edid, S.Lines.Num(), Ran, I.Scripts.Fragments.Num(), S.bGoodbye ? TEXT(", goodbye") : TEXT(""));
	Rows = TalkRows(I.Follow.Num() ? &I.Follow : nullptr, Who);                         // asked once now (asking again would run the scripts again); no links: a new general list
	return true;
}

bool ADovahWorld::TalkOpen(uint32 Speaker, FTalkSaid& G, TArray<FTalkRow>& Rows)
{
	G = FTalkSaid(); Rows.Reset();
	if (!Quests || !Speaker) return false;
	TalkingTo = Speaker; TalkWalkAway = 0;
	const double Day = FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0;
	const uint32* Ex = TalkBranch.Find(Speaker); uint32 Best = 0; int32 BestPri = -1;
	for (const TPair<uint32, FTalkBranch>& B : TalkBranches(Game))                    // a blocking branch (the speaker's exclusive one first) whose start passes supplies the greeting
	{
		const bool bEx = Ex && *Ex == B.Key;
		if (!(B.Value.Flags & 0x02) && !bEx) continue;
		FTopic T; FInfo I; const FRecordInfo* Tr = Game.Records.Find(B.Value.Start);
		if (!Tr || !GameFiles::Topic(Game, *Tr, T) || !TopicPick(Game, *Quests, SaidDay, B.Value.Start, T, Speaker, Day, ActorRand, false, I)) continue;
		const FQuestRun::FRun* Qr = Quests->Quests.Find(B.Value.Quest);
		const int32 Pri = bEx ? 1000 : Qr ? Qr->Q.Priority : 0;
		if (Pri > BestPri || (Pri == BestPri && B.Key < Best)) { Best = B.Key; BestPri = Pri; }
	}
	if (Ex && *Ex != Best) TalkBranch.Remove(Speaker);                                // its start no longer passes: passed over, not stuck
	if (Best)
	{
		const uint32 St = TalkBranches(Game)[Best].Start;
		if (TalkSay(St, G, Rows))
		{
			FInfo I; if (const FRecordInfo* Ir = Game.Records.Find(G.Info)) GameFiles::Info(Game, *Ir, I);
			const TArray<uint32> One{St};
			if (I.Follow.IsEmpty()) Rows = TalkRows(&One, Speaker);                          // no links: the starting topic is the only topic
			if (G.bGoodbye) Rows.Reset();
			return true;
		}
	}
	for (const TPair<uint32, FTopic>& H : TalkTopicList(Game, true)) if (TalkSay(H.Key, G, Rows)) break;   // a hello (HELO); its links are dropped
	Rows = TalkRows(nullptr, Speaker);
	return true;
}

void ADovahWorld::TalkClose(bool bBackedOut)
{
	if (bBackedOut && TalkWalkAway && TalkingTo) { FPapVal Ret; float W = 0; QuestNative(TEXT("objectreference.say"), FPapObj{TalkingTo, -1}, {FPapVal::Of(FPapObj{TalkWalkAway, -1})}, Ret, W); }   // Walk Away line, as a subtitle after the menu
	if (TalkingTo && Quests) Quests->State.FindOrAdd(FPapObj{TalkingTo, -1}).Add(TEXT("talked_to_pc"), FPapVal::Of(true));   // GetTalkedToPC (condition 50) reads it
	TalkingTo = 0; TalkWalkAway = 0;
}

// Objects and effects running their mesh's own behavior graph (OpenSky object-animation.md "Running the graph", effect-graphs.md). The model
// names its project in BSBehaviorGraphExtraData (GraphOf, filled at model load); the project path is under meshes\. A graph starts on first use
// and steps in TickObjGraphs; its events go to OnAnimationEvent. ponytail: the world does not draw the moving parts from Playing yet (needs a
// node-skinned copy per ref), and graphs of departed cells are not dropped.
static FString MeshPath(const FString& M) { FString P = M.ToLower().Replace(TEXT("/"), TEXT("\\")); return P.StartsWith(TEXT("meshes\\")) ? P : TEXT("meshes\\") + P; }
ADovahWorld::FObjGraph* ADovahWorld::ObjGraphFor(uint32 Ref)
{
	if (FObjGraph* G = ObjGraphs.Find(Ref)) return G;
	const FRef* R = Quests ? Quests->Ref(Ref) : Game.Refs.Find(Ref); const FRecordInfo* B = R ? Game.Records.Find(R->Base) : nullptr;
	const FString* Pj = B && !B->Model.IsEmpty() ? GraphOf.Find(MeshPath(B->Model)) : nullptr;
	TSharedPtr<FHkBehavior> Beh = Pj ? BehaviorFor(MeshPath(*Pj)) : TSharedPtr<FHkBehavior>();
	if (!Beh) return nullptr;                                                          // not remembered: the model may load later
	FObjGraph& G = ObjGraphs.Add(Ref); G.Beh = Beh; G.Model = MeshPath(B->Model); Beh->Start(G.Run, int32(Ref));
	UE_LOG(LogDovahWorld, Display, TEXT("object graph: %08X %s runs %s"), Ref, *G.Model, **Pj);
	return &G;
}
bool ADovahWorld::AddSubGraph(uint32 Actor, const FString& Model)
{
	const FString K = MeshPath(Model); const FString* Pj = GraphOf.Find(K);
	TSharedPtr<FHkBehavior> Beh = Pj ? BehaviorFor(MeshPath(*Pj)) : TSharedPtr<FHkBehavior>();
	if (!Beh) return false;
	FObjGraph& G = SubGraphs.FindOrAdd(Actor).AddDefaulted_GetRef(); G.Beh = Beh; G.Model = K; G.Actor = Actor; Beh->Start(G.Run, int32(Actor) ^ GetTypeHash(K));
	return true;
}
void ADovahWorld::RemoveSubGraph(uint32 Actor, const FString& Model)
{
	TArray<FObjGraph>* Gs = SubGraphs.Find(Actor); if (!Gs) return;
	const FString K = MeshPath(Model); const int32 i = Gs->IndexOfByPredicate([&](const FObjGraph& G) { return G.Model == K; });
	if (i >= 0) Gs->RemoveAt(i);
	if (Gs->IsEmpty()) SubGraphs.Remove(Actor);
}
void ADovahWorld::TickObjGraphs(float Dt)
{
	auto Dur = [this](const FString& C) { const FHavok::FAnim* A = ClipFor(C); return A ? A->Duration : 0.f; };
	for (TPair<uint32, FObjGraph>& G : ObjGraphs)
	{
		G.Value.Beh->Tick(G.Value.Run, Dt, Dur, G.Value.Playing);
		TArray<FString> Ev; G.Value.Beh->TickEvents(G.Value.Run, Ev); Quests->AnimEvents(G.Key, Ev);
	}
	for (TPair<uint32, TArray<FObjGraph>>& S : SubGraphs)
	{
		FPoser* P = S.Key == PlayerRef ? PlayerBody.Get() : PoserOf(S.Key);
		TArray<FString> Ev; if (P && P->Beh) P->Beh->TickEvents(P->Run, Ev);              // the actor's events of its last step reach its effect graphs first (an undeclared one is ignored)
		for (FObjGraph& G : S.Value)
		{
			if (P && P->Beh) G.Beh->CopyVars(G.Run, *P->Beh, P->Run, G.Kept);              // shared names (no case) take the actor's value, unless a script set them
			for (const FString& E : Ev) G.Beh->Event(G.Run, E);
			G.Beh->Tick(G.Run, Dt, Dur, G.Playing);
			TArray<FString> Own; G.Beh->TickEvents(G.Run, Own); Quests->AnimEvents(S.Key, Own);   // its own events go out as the actor's, not back to the effect graphs
		}
	}
}

bool ADovahWorld::ScenePlaying(uint32 Form) const { return Scenes.ContainsByPredicate([&](const TSharedPtr<FSceneRun>& S) { return S->Form == Form && !S->bOver; }); }

void ADovahWorld::InitScripts()
{
	if (!Quests)
	{
		const double T0 = FPlatformTime::Seconds();
		UE_LOG(LogDovahWorld, Display, TEXT("quests: memory before: %.1f GB"), FPlatformMemory::GetStats().UsedVirtual / 1073741824.0);
		TMap<FString, FPex> Scripts;
		for (const TPair<FString, int32>& W : InArchive)
			if (W.Key.EndsWith(TEXT(".pex"))) { TArray<uint8> B; FPex P; FString E; if (Archives[W.Value].Read(W.Key, B) && P.Load(B, E)) Scripts.Add(FPaths::GetBaseFilename(W.Key).ToLower(), MoveTemp(P)); }
		UE_LOG(LogDovahWorld, Display, TEXT("quests: memory after %d scripts read: %.1f GB"), Scripts.Num(), FPlatformMemory::GetStats().UsedVirtual / 1073741824.0);
		Quests = MakeShared<FQuestRun>();
		UE_LOG(LogDovahWorld, Display, TEXT("quests: memory after strings: %.1f GB"), FPlatformMemory::GetStats().UsedVirtual / 1073741824.0);
		const int32 Read = GameFiles::LoadStrings(Game, FPlatformMisc::GetEnvironmentVariable(TEXT("DK_GAME_DATA")), Archives, InArchive);
		UE_LOG(LogDovahWorld, Display, TEXT("quests: memory after Init: %.1f GB"), FPlatformMemory::GetStats().UsedVirtual / 1073741824.0);
		Quests->Init(Game, MoveTemp(Scripts));
		Quests->GameDays = FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0;   // the runner's game clock starts at the world's hour (DK_HOUR)
		UE_LOG(LogDovahWorld, Display, TEXT("quests: memory after Init (really): %.1f GB"), FPlatformMemory::GetStats().UsedVirtual / 1073741824.0);
		Quests->World = [this](const FString& N, const FPapObj& S, const TArray<FPapVal>& A, FPapVal& R, float& W) { return QuestNative(N, S, A, R, W); };
		Quests->AskWorld = [this](const FCondition& C, uint32 Subject, bool& bKnown) -> float
		{
			if (C.Func == 550)                                                   // IsSceneActionComplete(scene, action index): our scene run's action with that index (its DATA Index)
			{
				bKnown = true;
				for (const TSharedPtr<FSceneRun>& S : Scenes) if (S->Form == C.P1)
					for (int32 a = 0; a < S->Acts.Num(); ++a) if (S->S.Actions[a].Index == C.RawP2) return S->Acts[a].bDone ? 1.f : 0.f;
				return 0.f;
			}
			if (C.Func == 555) { bKnown = true; const uint32 Who = C.RunOn == Pk::RunReference ? C.Ref : Subject; return Who == PlayerRef || PoserOf(Who) || Moveable.Contains(Who) ? 1.f : 0.f; }   // HasLoaded3D
			FMind Me; Me.Ref = Subject; if (const FRef* R = Game.Refs.Find(Subject)) Me.Npc = R->Base; if (Subject == PlayerRef) Me.Npc = 7;
			if (FPoser* P = PoserOf(Subject); P && P->Mind) Me = *P->Mind;
			return Ask(C, Me, nullptr, bKnown);
		};
		Quests->OnFill = [this](uint32, const FQuest::FAlias& A, uint32 Ref)
		{
			if (A.Packages.IsEmpty()) return;
			AliasPacks.Add(Ref, A.Packages);
			if (FPoser* P = PoserOf(Ref); P && !P->Mind)                             // drawn already with no AI of its own: it gets one now (unchecked: the exe's own order)
			{
				TSharedPtr<FMind> Mi = MakeShared<FMind>(); Mi->Ref = Ref; const FRef* R = Game.Refs.Find(Ref);
				if (R) { Mi->Npc = R->Base; Mi->Home = FVector3f(R->Pos[0], R->Pos[1], R->Pos[2]); Mi->Pos = Mi->Home; Mi->Name = Game.Records.FindRef(R->Base).Edid; }
				FActorRec Nr; if (const FRecordInfo* Ri = Game.Records.Find(Mi->Npc)) { GameFiles::ActorRec(*Ri, Nr); Mi->Race = Nr.Race; }
				P->Mind = Mi;
			}
		};
		for (const TPair<FString, int32>& W : InArchive)                         // voice files: "<info id>_<response>" -> file (the name ends with them)
			if (W.Key.StartsWith(TEXT("sound\\voice\\")) && W.Key.EndsWith(TEXT(".fuz")))
			{
				TArray<FString> P; FPaths::GetBaseFilename(W.Key).ParseIntoArray(P, TEXT("_"));
				if (P.Num() >= 2) VoiceOf.Add((P[P.Num() - 2] + TEXT("_") + P.Last()).ToLower(), W.Key);   // ponytail: any voice type (the speaker's voice type is not matched yet)
			}
		UE_LOG(LogDovahWorld, Display, TEXT("quests: %d scripts, %d strings files, %d voice lines read in %.1f s"), Quests->VM.Scripts.Num(), Read, VoiceOf.Num(), FPlatformTime::Seconds() - T0);
	}
}

void ADovahWorld::StartQuest(const FString& Edid)
{
	uint32 Q = 0; for (const TPair<uint32, FRecordInfo>& R : Game.Records) if (R.Value.Sig == TEXT("QUST") && R.Value.Edid.Equals(Edid, ESearchCase::IgnoreCase)) Q = R.Key;
	if (!Q) { UE_LOG(LogDovahWorld, Warning, TEXT("quests: no quest %s"), *Edid); return; }
	InitScripts();
	Quests->Start(Q);
	UE_LOG(LogDovahWorld, Display, TEXT("quests: memory after Start: %.1f GB"), FPlatformMemory::GetStats().UsedVirtual / 1073741824.0);
}

float ADovahWorld::VoiceSeconds(const FString& Fuz)
{
	// .fuz: "FUZE", version, lip size, lip data, then the xWMA file. xWMA (RIFF "XWMA"): "fmt " (WAVEFORMATEX) + "dpds" (decoded
	// bytes after each packet): length = last dpds / (rate x channels x 2 bytes) (Microsoft xWMA docs: decoded is 16-bit PCM).
	const int32* A = InArchive.Find(Fuz); TArray<uint8> B;
	if (!A || !Archives[*A].Read(Fuz, B) || B.Num() < 12 || FMemory::Memcmp(B.GetData(), "FUZE", 4)) return 0;
	auto U32At = [&](int64 o) { uint32 V = 0; if (o + 4 <= B.Num()) FMemory::Memcpy(&V, B.GetData() + o, 4); return V; };
	int64 o = 12 + U32At(8);
	if (o + 12 > B.Num() || FMemory::Memcmp(B.GetData() + o, "RIFF", 4)) return 0;
	o += 12; uint32 Rate = 0, Ch = 0, Last = 0;
	while (o + 8 <= B.Num())
	{
		const uint32 Sz = U32At(o + 4);
		if (!FMemory::Memcmp(B.GetData() + o, "fmt ", 4)) { Ch = U32At(o + 8) >> 16; Rate = U32At(o + 12); }
		else if (!FMemory::Memcmp(B.GetData() + o, "dpds", 4) && Sz >= 4) Last = U32At(o + 8 + Sz - 4);
		o += 8 + Sz + (Sz & 1);
	}
	return Rate && Ch ? float(Last) / (Rate * Ch * 2) : 0.f;
}

void ADovahWorld::StartScene(uint32 Form)
{
	const FRecordInfo* R = Game.Records.Find(Form);
	TSharedPtr<FSceneRun> S = MakeShared<FSceneRun>(); S->Form = Form;
	if (!R || !GameFiles::Scene(Game, *R, S->S)) return;
	for (const TSharedPtr<FSceneRun>& O : Scenes) if (O->Form == Form && !O->bOver && !O->bStop) return;   // already playing (a stopped one ends on its next tick: a new run starts)
	S->Acts.SetNum(S->S.Actions.Num());
	const FPapObj Me{Form, -1};
	for (const FScriptRef& Sc : S->S.Scripts.Scripts) Quests->VM.Bind(Me, Sc.Name);
	TArray<FString> Fr; for (const FFragment& F : S->S.Scripts.Fragments) Fr.Add(FString::Printf(TEXT("%s phase %d flag %d"), *F.Function, F.Phase, F.Log));
	UE_LOG(LogDovahWorld, Display, TEXT("scene %s starts: %d phases, %d actions; fragments: %s"), *S->S.Edid, S->S.Phases.Num(), S->S.Actions.Num(), *FString::Join(Fr, TEXT(", ")));
	for (const FFragment& F : S->S.Scripts.Fragments) if (F.Phase < 0 && F.Log == 0) Quests->VM.Call(Me, F.Function, {}, F.Script);   // begin
	Scenes.Add(S);
}

// Scenes (OpenSky scenes.md; CK wiki Category:Scenes, Scenes Tab, ForceStart - Scene). Per tick and scene: the actors' behaviour flags (actor DNAM
// 0x02 death ends, 0x04 combat pauses, 0x08 combat ends; dialogue / observe-combat bits 0x10-0x80 need systems we lack),
// then held actors (a scene holds its actors from its first phase to its end; a second scene waits, unless the holder has flag 0x10 interruptible:
// then it stops; optional actors, LNAM 0x02, never make it wait: their actions are done at once), then as many phases as pass, at most 2 x phases + 4
// steps. A phase is entered when its start conditions pass, else skipped; it is done on its completion conditions when it has some, else when the
// actions ending in it are done (an action with no end phase ends in its start phase). After the last phase: flag 0x08 plays it again after
// fRandomSceneAgainMin..MaxTime while the scene conditions pass, else it ends; flag 0x02 stops its quest when it ended on its own. Bits proven:
// xEdit wbDefinitionsTES5 SCEN FNAM (0x01 begin on quest start, 0x02 stop quest on end, 0x08 repeat while true, 0x10 interruptible), actor LNAM
// 0x02 Optional, actor DNAM (0x02 death end, 0x04 combat pause, 0x08 combat end), action FNAM 0x10000 Looping.
void ADovahWorld::TickScenes(float Dt)
{
	auto Release = [&](uint32 W) { if (ScenePacks.Remove(W)) if (FPoser* P = PoserOf(W); P && P->Mind) Choose(*P->Mind); };
	auto HeldBy = [&](const FSceneRun* Not, uint32 W) -> FSceneRun*                   // the other playing scene that holds this actor
	{
		if (W) for (const TSharedPtr<FSceneRun>& O : Scenes) if (O.Get() != Not && O->bHolds && !O->bOver)
			for (const FGameScene::FActor& B : O->S.Actors) if (Quests->RefOf(FPapObj{O->S.Quest, int32(B.Alias)}) == W) return O.Get();
		return nullptr;
	};
	for (int32 s = 0; s < Scenes.Num(); ++s)
	{
		const TSharedPtr<FSceneRun> Sp = Scenes[s]; FSceneRun& Sr = *Sp;           // a copy: a fragment may start another scene (Scenes grows)
		if (Sr.bOver) continue;
		const FPapObj Me{Sr.Form, -1};
		auto Frag = [&](int32 Phase, bool bStart) { for (const FFragment& F : Sr.S.Scripts.Fragments) if (F.Phase == Phase && ((F.Log & 1) != 0) == bStart) Quests->VM.Call(Me, F.Function, {}, F.Script); };   // phase flag: bit 0 OnStart, else OnCompletion (xEdit names; bit unchecked)
		auto Who = [&](int32 Alias) { return Alias < 0 ? 0u : Quests->RefOf(FPapObj{Sr.S.Quest, Alias}); };
		auto EndOf = [&](int32 a) { return int32(FMath::Max(Sr.S.Actions[a].End, Sr.S.Actions[a].Start)); };
		auto End = [&](bool bOwn)
		{
			Sr.bOver = true; Sr.bHolds = false;
			for (int32 a = 0; a < Sr.Acts.Num(); ++a) if (Sr.Acts[a].bOn && Sr.S.Actions[a].Type == 1) Release(Sr.Acts[a].Who);
			for (const FFragment& F : Sr.S.Scripts.Fragments) if (F.Phase < 0 && F.Log == 1) Quests->VM.Call(Me, F.Function, {}, F.Script);   // end (each way)
			if (bOwn && (Sr.S.Flags & 0x02)) { FPapVal V; float W = 0; Quests->Native(TEXT("quest.stop"), FPapObj{Sr.S.Quest, -1}, {}, V, W); }   // stop quest on end
			UE_LOG(LogDovahWorld, Display, TEXT("scene %s ends%s"), *Sr.S.Edid, bOwn ? TEXT("") : TEXT(" (stopped)"));
		};
		if (Sr.bStop) { End(false); continue; }
		bool bPause = false, bEnd = false;
		if (Sr.bHolds) for (const FGameScene::FActor& A : Sr.S.Actors)               // behaviour flags
		{
			if (!(A.Has & 2)) continue;
			const uint32 W = Who(int32(A.Alias)); FPoser* P = PoserOf(W);
			const bool bDead = W && (DeadRefs.Contains(W) || (P && P->bDead)), bFight = P && P->Mind && P->Mind->bHostile;
			if ((bDead && (A.Behavior & 0x02)) || (bFight && (A.Behavior & 0x08))) bEnd = true;
			if (bFight && (A.Behavior & 0x04)) bPause = true;
		}
		if (bEnd) { End(false); continue; }
		if (bPause) continue;                                                        // no phase moves, no action finishes: timers keep their time left
		if (!Sr.bHolds)                                                              // held actors: wait, or stop an interruptible holder
		{
			bool bWait = false;
			for (const FGameScene::FActor& A : Sr.S.Actors)
				if (!((A.Has & 1) && (A.Flags & 0x02))) if (FSceneRun* O = HeldBy(&Sr, Who(int32(A.Alias))))
				{ if (O->S.Flags & 0x10) { O->bStop = true; O->bHolds = false; } else bWait = true; }
			if (bWait) continue;
			Sr.bHolds = true;
		}
		if (Sr.Again >= 0)                                                           // repeat wait
		{
			if ((Sr.Again -= Dt) > 0) continue;
			Sr.Again = -1; Sr.Phase = -1; for (FSceneRun::FAct& X : Sr.Acts) X = FSceneRun::FAct();
		}
		const int32 Np = Sr.S.Phases.Num();
		for (int32 Step = 0; Step < 2 * Np + 4 && !Sr.bOver && Sr.Again < 0; ++Step)
		{
			if (Sr.Phase >= 0)
			{
				const TArray<FCondition>& Done = Sr.S.Phases[Sr.Phase].Done;
				bool bActs = true;                                                   // actions that end in this phase: all done?
				for (int32 a = 0; a < Sr.Acts.Num(); ++a) if (EndOf(a) == Sr.Phase && Sr.Acts[a].bOn && !Sr.Acts[a].bDone) bActs = false;
				if (!(Done.Num() ? Quests->Pass(Done, PlayerRef, Sr.S.Quest) : bActs)) break;
				FString Cs; for (const FCondition& C : Done) Cs += FString::Printf(TEXT(" [func %d op %02x p1 %08X p2 %u run %u ref %08X value %g]"), C.Func, C.Op, C.P1, C.RawP2, C.RunOn, C.Ref, C.Value);
				UE_LOG(LogDovahWorld, Display, TEXT("scene %s phase %d done (%d start / %d completion conditions:%s)"), *Sr.S.Edid, Sr.Phase, Sr.S.Phases[Sr.Phase].Start.Num(), Done.Num(), *Cs);
				for (int32 a = 0; a < Sr.Acts.Num(); ++a) if (EndOf(a) <= Sr.Phase && Sr.Acts[a].bOn)   // actions that should end by now
				{
					FSceneRun::FAct& X = Sr.Acts[a]; X.bOn = false; X.bDone = true;
					if (Sr.S.Actions[a].Type == 1) Release(X.Who);
					if (Sr.S.Actions[a].Type == 0 && X.Line >= 0 && X.Line < X.Lines.Num()) Subtitle.Reset();
				}
				Frag(Sr.Phase, false);
			}
			while (++Sr.Phase < Np && !Quests->Pass(Sr.S.Phases[Sr.Phase].Start, PlayerRef, Sr.S.Quest))   // start conditions fail: skipped
				UE_LOG(LogDovahWorld, Display, TEXT("scene %s phase %d '%s' skipped (start conditions)"), *Sr.S.Edid, Sr.Phase, *Sr.S.Phases[Sr.Phase].Name);
			if (Sr.Phase >= Np)
			{
				if ((Sr.S.Flags & 0x08) && Quests->Pass(Sr.S.Conds, PlayerRef, Sr.S.Quest))   // repeat while true
				{
					const float* Lo = Gmsts.Find(TEXT("fRandomSceneAgainMinTime")); const float* Hi = Gmsts.Find(TEXT("fRandomSceneAgainMaxTime"));
					const float L = Lo ? *Lo : 10.f, H = Hi ? *Hi : 30.f;               // Skyrim.esm values per OpenSky
					Sr.Again = FMath::Max(ActorRand.FRandRange(L, FMath::Max(L, H)), 0.01f);
					UE_LOG(LogDovahWorld, Display, TEXT("scene %s plays again in %.1f s"), *Sr.S.Edid, Sr.Again);
				}
				else End(true);
				break;
			}
			{ FString Cs; for (const FCondition& C : Sr.S.Phases[Sr.Phase].Done) Cs += FString::Printf(TEXT(" [func %d op %02x p1 %08X p2 %u run %u ref %08X value %g]"), C.Func, C.Op, C.P1, C.RawP2, C.RunOn, C.Ref, C.Value);
			  FString Ac; for (int32 a = 0; a < Sr.S.Actions.Num(); ++a) if (EndOf(a) == Sr.Phase) Ac += FString::Printf(TEXT(" [type %u alias %d phases %u-%d]"), Sr.S.Actions[a].Type, Sr.S.Actions[a].Alias, Sr.S.Actions[a].Start, EndOf(a));
			  UE_LOG(LogDovahWorld, Display, TEXT("scene %s phase %d '%s': ends on conditions:%s; actions ending here:%s"), *Sr.S.Edid, Sr.Phase, *Sr.S.Phases[Sr.Phase].Name, *Cs, *Ac); }
			Frag(Sr.Phase, true);
			for (int32 a = 0; a < Sr.Acts.Num(); ++a)
			{
				const FGameScene::FAction& Ac = Sr.S.Actions[a]; FSceneRun::FAct& X = Sr.Acts[a];
				if (int32(Ac.Start) != Sr.Phase) continue;
				X = FSceneRun::FAct(); X.bOn = true; X.Who = Who(Ac.Alias);
				if (Ac.Type == 2) { X.Left = Ac.Timer; continue; }
				FPoser* Wp = PoserOf(X.Who);
				if (!X.Who || DeadRefs.Contains(X.Who) || (Wp && Wp->bDead) || HeldBy(&Sr, X.Who)) { X.bDone = true; continue; }   // empty alias, dead, or an optional actor another scene holds: done at once
				if (Ac.Type == 1) { ScenePacks.Add(X.Who, Ac.Packages); if (Wp && Wp->Mind) Choose(*Wp->Mind); X.bDone = true; }   // ponytail: a package action counts as done at once (it holds the actor until its end phase); OpenSky: done when the package reaches its Done state
				else if (Ac.Type == 0)
				{
					FInfo I;
					if (const uint32 Id = PickInfo(Game, *Quests, SaidDay, Ac.Topic, X.Who, Sr.S.Quest, FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0, ActorRand, I))   // the topic's line for the speaker (PickInfo)
					{
						TArray<FTalkLine> Ls; TalkLines(Id, I, Ls);                               // the responses (shared DNAM ones), voice + time
						for (const FTalkLine& L : Ls) { X.Lines.Add({L.Text, L.Seconds}); X.Said.Add({L.Fuz, L.Emotion, L.EmotionValue}); }
						UE_LOG(LogDovahWorld, Display, TEXT("scene %s: %08X says INFO %08X (%d lines)"), *Sr.S.Edid, X.Who, Id, X.Lines.Num());
					}
					if (X.Lines.IsEmpty() || (Ac.Flags & 0x10000)) X.bDone = true;        // a looping line (FNAM 0x10000) does not hold its phase
				}
			}
		}
		if (Sr.bOver || Sr.Again >= 0) continue;
		for (int32 a = 0; a < Sr.Acts.Num(); ++a)                                   // running actions
		{
			FSceneRun::FAct& X = Sr.Acts[a]; const FGameScene::FAction& Ac = Sr.S.Actions[a];
			const bool bLoop = Ac.Type == 0 && (Ac.Flags & 0x10000) && X.Lines.Num();
			if (!X.bOn || (X.bDone && !bLoop)) continue;
			if (Ac.Type == 2 && (X.Left -= Dt) <= 0) X.bDone = true;
			if (Ac.Type == 0 && (X.Left -= Dt) <= 0)
			{
				if (++X.Line >= X.Lines.Num())
				{
					X.bDone = true; Subtitle.Reset();
					if (bLoop) { X.Line = -1; X.Left = ActorRand.FRandRange(Ac.Min, FMath::Max(Ac.Min, Ac.Max)); }   // says it again after DMIN..DMAX s, until its end phase (CK Scenes Tab)
					continue;
				}
				Subtitle = X.Lines[X.Line].Key; X.Left = X.Lines[X.Line].Value; SubtitleLeft = X.Left;
				if (X.Said.IsValidIndex(X.Line)) Speak(X.Who, X.Said[X.Line].Fuz, (Ac.Has & 2) && Ac.HeadTrack >= 0 ? Who(Ac.HeadTrack) : 0u, X.Said[X.Line].Emotion, X.Said[X.Line].Value, X.Left);   // lip track, emotion, HTID look (OpenSky head-tracking.md)
				UE_LOG(LogDovahWorld, Display, TEXT("subtitle (%.1f s): %s"), X.Left, *Subtitle);
			}
		}
	}
}

bool ADovahWorld::QuestNative(const FString& N, const FPapObj& Self, const TArray<FPapVal>& Args, FPapVal& Ret, float& Wait)
{
	auto Arg = [&](int32 k) { return Args.IsValidIndex(k) ? Args[k] : FPapVal(); };
	if (N == TEXT("objectreference.activate")) { UseDefault(Self.Form, Quests->RefOf(Arg(0).O)); return true; }   // ObjectReference Script: the world's default processing (after the script side's)
	auto RefPos = [&](uint32 Ref, FVector3f& P, float& Yaw) -> bool
	{
		if (Ref == PlayerRef) { if (ACharacter* Pw = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0))) { const FVector L = Pw->GetActorLocation() / GameXform::CM; P = FVector3f(L.X, -L.Y, L.Z); Yaw = 0; return true; } return false; }
		if (FPoser* Po = PoserOf(Ref); Po && Po->Mind) { P = Po->Mind->Pos; Yaw = Po->Lead ? FMath::DegreesToRadians(-Po->Lead->GetComponentRotation().Yaw) : 0.f; return true; }   // yaw sign: unchecked
		if (const FRef* R = Quests->Ref(Ref)) { P = FVector3f(R->Pos[0], R->Pos[1], R->Pos[2]); Yaw = R->Rot[2]; return true; }   // placed, or made by a script (PlaceAtMe)
		return false;
	};
	auto Mine = [&](uint32 Ref) -> FPoser* { return Ref == PlayerRef ? PlayerBody.Get() : PoserOf(Ref); };
	auto Pawn = [&]() { return Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(this, 0)); };
	auto Unmeasured = [&](const TCHAR* Knob_, float Default, const TCHAR* Why) { Quests->Unmeasured.Add(FString::Printf(TEXT("%s=%g (%s)"), Knob_, Knob(Knob_, Default), Why)); return Knob(Knob_, Default); };   // a value no file has: Saved\knobs.txt, listed at run end
	// ---- The world's own answers. Each: the CK wiki page of the command; unchecked until the devbench pass.
	if (N.StartsWith(TEXT("objectreference.getposition")))                             // ObjectReference Script GetPositionX/Y/Z (game units)
	{ FVector3f P; float Y; if (!RefPos(Self.Form, P, Y)) return false; Ret = FPapVal::Of(N.EndsWith(TEXT("x")) ? P.X : N.EndsWith(TEXT("y")) ? P.Y : P.Z); return true; }
	if (N.StartsWith(TEXT("objectreference.getangle")))                                // ObjectReference Script GetAngleX/Y/Z (degrees); a drawn actor: its body's yaw
	{ FVector3f P; float Y; if (!RefPos(Self.Form, P, Y)) return false; const FRef* R = Quests->Ref(Self.Form); Ret = FPapVal::Of(N.EndsWith(TEXT("z")) ? FMath::RadiansToDegrees(Y) : R ? FMath::RadiansToDegrees(R->Rot[N.EndsWith(TEXT("x")) ? 0 : 1]) : 0.f); return true; }
	if (N == TEXT("objectreference.setposition")) { FVector3f P; float Y; if (!RefPos(Self.Form, P, Y)) return false; return MoveRef(Self.Form, FVector3f(Arg(0).AsFloat(), Arg(1).AsFloat(), Arg(2).AsFloat()), Y); }   // ObjectReference Script
	if (N == TEXT("objectreference.setangle")) { FVector3f P; float Y; if (!RefPos(Self.Form, P, Y)) return false; return MoveRef(Self.Form, P, FMath::DegreesToRadians(Arg(2).AsFloat())); }   // ObjectReference Script (ponytail: z only)
	if (N == TEXT("objectreference.getdistance")) { FVector3f A, B; float Y; if (!RefPos(Self.Form, A, Y) || !RefPos(Quests->RefOf(Arg(0).O), B, Y)) return false; Ret = FPapVal::Of(FVector3f::Dist(A, B)); return true; }   // ObjectReference Script (game units)
	if (N == TEXT("objectreference.getheadingangle"))                                    // ObjectReference Script: from this object's heading to the other, -180..180 (game yaw 0 = +y, clockwise: unchecked)
	{ FVector3f A, B; float Y, Y2; if (!RefPos(Self.Form, A, Y) || !RefPos(Quests->RefOf(Arg(0).O), B, Y2)) return false; Ret = FPapVal::Of(FMath::FindDeltaAngleDegrees(FMath::RadiansToDegrees(Y), FMath::RadiansToDegrees(FMath::Atan2(B.X - A.X, B.Y - A.Y)))); return true; }
	if (N == TEXT("objectreference.movetomyeditorlocation")) { const FRef* R = Game.Refs.Find(Self.Form); if (!R) return false; return MoveRef(Self.Form, FVector3f(R->Pos[0], R->Pos[1], R->Pos[2]), R->Rot[2]); }   // ObjectReference Script: the placed spot
	if (N == TEXT("objectreference.movetonode") || N == TEXT("objectreference.movetointeractionlocation") || N == TEXT("objectreference.splinetranslatetorefnode"))   // ObjectReference Script: to the other object's spot (ponytail: its node / interaction marker not looked up)
	{ FVector3f P; float Y; if (!RefPos(Quests->RefOf(Arg(0).O), P, Y)) return false; const bool bOk = MoveRef(Self.Form, P, Y); if (N.Contains(TEXT("translate"))) Quests->Event(FPapObj{Self.Form, -1}, TEXT("OnTranslationComplete")); return bOk; }
	if (N == TEXT("objectreference.translateto") || N == TEXT("objectreference.splinetranslateto"))   // ObjectReference Script: moved there at once (no motion over time yet: unchecked), then OnTranslationComplete
	{ const bool bOk = MoveRef(Self.Form, FVector3f(Arg(0).AsFloat(), Arg(1).AsFloat(), Arg(2).AsFloat()), FMath::DegreesToRadians(Arg(5).AsFloat())); Quests->Event(FPapObj{Self.Form, -1}, TEXT("OnTranslationComplete")); return bOk; }
	if (N == TEXT("objectreference.stoptranslation")) return true;
	// SetOpen: the door plays Open / Close (OpenSky object-animation.md "Sequence doors"; CK SetOpen). The Helgen gates (MQ101HelgenNorthGate 000A9D96
	// at 0.1 s, East 000AA79F) are opened only by SetOpen(true); before, the script state turned but no sequence played. Activate children do not
	// follow (only activation does, UseDefault). ponytail: a door turned back part way restarts the other sequence from its start.
	if (N == TEXT("objectreference.setopen"))
	{
		const bool bOpen = Arg(0).Truth();
		if (bOpen == OpenRefs.Contains(Self.Form)) return true;
		if (bOpen) OpenRefs.Add(Self.Form); else OpenRefs.Remove(Self.Form);
		const bool bPlays = PlaySeq(Self.Form, bOpen ? TEXT("Open") : TEXT("Close"));
		int32 Hit = 0;                                                                 // an open sequence door blocks nothing (OpenSky: its leaves' collision moves with them). ponytail: its whole
		if (const int32* Pi = PlacedIndex.Find(Self.Form); bPlays && Pi && Placed.IsValidIndex(*Pi))   // collision copy goes while open (frame too); a cell that builds its collision later still has it
			if (UStaticMesh* Hm = HitMeshes.FindRef(PlacedModel[*Pi]))
			{
				const FRef& R = Placed[*Pi]; const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);
				for (const FCell& C : Cells) if (C.bDone && C.Refs.Contains(*Pi))
					for (USceneComponent* Part : C.Parts) if (UInstancedStaticMeshComponent* H = Cast<UInstancedStaticMeshComponent>(Part); H && H->GetStaticMesh() == Hm)
						for (int32 k = 0; k < H->GetInstanceCount(); ++k) { FTransform X; H->GetInstanceTransform(k, X, true); if (FVector::Dist(X.GetLocation(), FVector(L[0], L[1], L[2]) + C.Shift) < 1.f) { X.SetScale3D(FVector(bOpen ? 0.0001f : R.Scale)); H->UpdateInstanceTransform(k, X, true, true); ++Hit; } }
			}
		UE_LOG(LogDovahWorld, Display, TEXT("setopen: %08X -> %s (%s; %d collision copies %s)"), Self.Form, bOpen ? TEXT("Open") : TEXT("Close"), bPlays ? TEXT("plays") : TEXT("its model has no such sequence"), Hit, bOpen ? TEXT("off") : TEXT("back"));
		return true;
	}
	// PlayAnimation and kin (OpenSky object-animation.md "Papyrus"): an actor's behavior graph, or an object's own graph (ObjGraphFor: its mesh's
	// BSBehaviorGraphExtraData project, run by TickObjGraphs). Objects: PlayAnimation raises the event and answers true; an event the graph does not
	// declare, or no graph: true at once. ponytail: AndWait / WaitForAnimationEvent wait 1 s, not for the done event (the VM has no event wait).
	// PlayGamebryoAnimation plays the model's sequence of that name (CK PlayGamebryoAnimation) when it has one.
	auto Graph = [&](uint32 Ref, FHkBehavior*& B, FHkBehavior::FRun*& R) -> bool
	{
		if (FPoser* P = Mine(Ref); P && P->Beh) { B = P->Beh.Get(); R = &P->Run; return true; }
		if (Ref == PlayerRef && FirstBody && FirstBody->Beh) { B = FirstBody->Beh.Get(); R = &FirstBody->Run; return true; }
		if (FObjGraph* G = ObjGraphFor(Ref)) { B = G->Beh.Get(); R = &G->Run; return true; }
		return false;
	};
	if (N.StartsWith(TEXT("objectreference.play")) || N == TEXT("objectreference.waitforanimationevent"))
	{
		bool bPlays = false; FHkBehavior* B = nullptr; FHkBehavior::FRun* R = nullptr;
		if (N == TEXT("objectreference.playgamebryoanimation")) bPlays = PlaySeq(Self.Form, Arg(0).Text());
		else if (N == TEXT("objectreference.playanimation") || N == TEXT("objectreference.playanimationandwait"))   // CK PlayAnimation: the event into the ref's own graph, when it has one (actors: their behavior graph)
		{
			if (Self.Form == PlayerRef) { for (const TSharedPtr<FPoser>& P : {PlayerBody, FirstBody}) if (P && P->Beh) bPlays |= P->Beh->Event(P->Run, Arg(0).Text()) > 0; if (N.EndsWith(TEXT("wait"))) Wait = 1.f; Ret = FPapVal::Of(bPlays); return true; }
			if (FPoser* P = Mine(Self.Form); P && P->Beh) { bPlays = P->Beh->Event(P->Run, Arg(0).Text()) > 0; if (N.EndsWith(TEXT("wait"))) Wait = 1.f; Ret = FPapVal::Of(bPlays); return true; }
			if (Graph(Self.Form, B, R)) { bPlays = B->Event(*R, Arg(0).Text()) > 0; if (N.EndsWith(TEXT("wait"))) Wait = 1.f; }
		}
		if (N == TEXT("objectreference.waitforanimationevent")) Wait = 1.f;
		static TSet<FString> Told; const FString K = N + TEXT(" ") + Arg(0).Text();
		if (!Told.Contains(K)) { Told.Add(K); UE_LOG(LogDovahWorld, Display, TEXT("quests: %s '%s' on %08X: %s"), *N, *Arg(0).Text(), Self.Form, bPlays ? (B ? TEXT("its own graph took it") : TEXT("its sequence plays")) : B ? TEXT("its own graph did not take it: answered at once") : TEXT("no object graph: answered at once")); }
		Ret = FPapVal::Of(true); return true;
	}
	if (N.StartsWith(TEXT("objectreference.setanimationvariable")))                     // ObjectReference Script: into the actor's or object's behavior graph; no graph: kept by the runner
	{ FHkBehavior* B = nullptr; FHkBehavior::FRun* R = nullptr; if (Graph(Self.Form, B, R)) B->SetVar(*R, Arg(0).Text(), Arg(1).AsFloat());
	  if (Self.Form == PlayerRef && FirstBody && FirstBody->Beh && B != FirstBody->Beh.Get()) FirstBody->Beh->SetVar(FirstBody->Run, Arg(0).Text(), Arg(1).AsFloat());
	  Quests->State.FindOrAdd(Self).Add(TEXT("anim:") + Arg(0).Text().ToLower(), Arg(1)); return true; }
	if (N.StartsWith(TEXT("objectreference.getanimationvariable")))
	{ FHkBehavior* B = nullptr; FHkBehavior::FRun* R = nullptr; float V = 0; if (Graph(Self.Form, B, R)) V = B->GetVar(*R, Arg(0).Text(), 0.f); else if (const TMap<FString, FPapVal>* M = Quests->State.Find(Self)) if (const FPapVal* X = M->Find(TEXT("anim:") + Arg(0).Text().ToLower())) V = X->AsFloat();
	  if (Self.Form == PlayerRef && (!B || !B->VarNames.Contains(Arg(0).Text())) && FirstBody && FirstBody->Beh) V = FirstBody->Beh->GetVar(FirstBody->Run, Arg(0).Text(), V);
	  Ret = N.EndsWith(TEXT("bool")) ? FPapVal::Of(V != 0) : N.EndsWith(TEXT("int")) ? FPapVal::Of(int32(V)) : FPapVal::Of(V); return true; }
	if (N == TEXT("objectreference.setscale") || N == TEXT("objectreference.getscale"))   // ObjectReference Script: a drawn body's or moving object's scale, else the placed one (ponytail: a still placed copy is not rescaled)
	{
		FPoser* P = Mine(Self.Form); UStaticMeshComponent* M = Moveable.FindRef(Self.Form); const FRef* R = Quests->Ref(Self.Form);
		if (N == TEXT("objectreference.getscale")) { Ret = FPapVal::Of(Self.Form == PlayerRef ? PlayerScale : P && P->Lead ? float(P->Lead->GetComponentScale().X) : M ? float(M->GetComponentScale().X) : R ? R->Scale : 1.f); return true; }
		const float S = Arg(0).AsFloat(); if (!FMath::IsFinite(S) || S <= 0) return false;
		if (Self.Form == PlayerRef) { const float Ratio = S / PlayerScale; PlayerDraw.T.SetScale3D(PlayerDraw.T.GetScale3D() * Ratio); FirstDraw.T.SetScale3D(FirstDraw.T.GetScale3D() * Ratio); PlayerScale = S; }
		else if (P && P->Lead) { for (USkinnedMeshComponent* K : P->Parts) K->SetWorldScale3D(FVector(S)); } else if (M) M->SetWorldScale3D(FVector(S)); else if (!R) return false;
		Quests->State.FindOrAdd(Self).Add(TEXT("scale"), FPapVal::Of(S)); return true;
	}
	if (N == TEXT("objectreference.getmass"))                                            // ObjectReference Script: the model's Havok bodies' mass (MakePhysics data), else 0
	{ float Mass = 0; const FRef* R = Quests->Ref(Self.Form); if (const FRecordInfo* B = R ? Game.Records.Find(R->Base) : nullptr) if (const TSharedPtr<FNif>* Ph = PhysOf.Find(TEXT("meshes\\") + B->Model.ToLower().Replace(TEXT("/"), TEXT("\\")))) for (const auto& Bd : (*Ph)->Bodies) Mass += Bd.Mass; Ret = FPapVal::Of(Mass); return true; }
	if (N == TEXT("objectreference.getlength") || N == TEXT("objectreference.getwidth") || N == TEXT("objectreference.getheight"))   // ObjectReference Script: the drawn bounds (game units; a placed copy: its model's mesh bounds x scale)
	{
		FVector E = FVector::ZeroVector; FPoser* P = Mine(Self.Form); UStaticMeshComponent* M = Moveable.FindRef(Self.Form); const FRef* R = Quests->Ref(Self.Form);
		if (P && P->Lead) E = P->Lead->Bounds.BoxExtent * 2; else if (M) E = M->Bounds.BoxExtent * 2;
		else if (const FRecordInfo* B = R ? Game.Records.Find(R->Base) : nullptr) if (UStaticMesh* Sm = Meshes.FindRef(TEXT("meshes\\") + B->Model.ToLower().Replace(TEXT("/"), TEXT("\\")))) E = Sm->GetBounds().BoxExtent * 2 * R->Scale;
		E /= GameXform::CM; Ret = FPapVal::Of(float(N.EndsWith(TEXT("length")) ? E.Y : N.EndsWith(TEXT("width")) ? E.X : E.Z)); return true;
	}
	if (N == TEXT("objectreference.gettriggerobjectcount")) { int32 C = 0; for (const TPair<uint32, uint32>& K : InTrigNow) C += K.Key == Self.Form; Ret = FPapVal::Of(C); return true; }   // ObjectReference Script: bodies inside this trigger box now (TickQuests)
	if (N == TEXT("objectreference.isfurnitureinuse") || N == TEXT("objectreference.isfurnituremarkerinuse")) { bool b = false; for (const TSharedPtr<FPoser>& P : Posers) if (P->Mind && P->Mind->Spot == Self.Form && P->Mind->Route.IsEmpty()) b = true; Ret = FPapVal::Of(b); return true; }   // ObjectReference Script: an actor sandboxing at it (ponytail: markers not told apart)
	if (N == TEXT("objectreference.isindialoguewithplayer")) { Ret = FPapVal::Of(TalkingTo && Quests->RefOf(Self) == TalkingTo); return true; }   // the talk menu's speaker (TalkOpen); also condition 249
	if (N == TEXT("actor.getdialoguetarget")) { const uint32 Me = Quests->RefOf(Self); Ret = TalkingTo && Me == TalkingTo ? FPapVal::Of(FPapObj{Quests->Player, -1}) : TalkingTo && Me == Quests->Player ? FPapVal::Of(FPapObj{TalkingTo, -1}) : FPapVal(); return true; }   // Actor Script: who this actor talks to (the player <-> the menu's speaker), else None
	if (N == TEXT("objectreference.say"))                                                // ObjectReference Script: the first response of the speaker's line of that topic (PickInfo) as a subtitle (ponytail: voice, shared DNAM lines, the other responses not played)
	{
		FString Line; FInfo Inf;
		if (PickInfo(Game, *Quests, SaidDay, Arg(0).O.Form, Quests->RefOf(Self), 0, FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0, ActorRand, Inf) && Inf.Responses.Num()) Line = Inf.Responses[0].Text;
		if (Line.IsEmpty()) return false;
		Subtitle = Line; SubtitleLeft = 1.f + Line.Len() * 0.06f; UE_LOG(LogDovahWorld, Display, TEXT("quests: %08X says (topic %s): %s"), Self.Form, *Game.Records.FindRef(Arg(0).O.Form).Edid, *Line); return true;
	}
	auto SpotOf = [&](uint32 Ref) { if (Ref == PlayerRef) if (const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0)) return Pw->GetActorLocation(); if (FPoser* S = PoserOf(Ref); S && S->Lead) return S->Lead->GetComponentLocation(); const FRef* R = Game.Refs.Find(Ref); return R ? FVector(R->Pos[0], -R->Pos[1], R->Pos[2]) * GameXform::CM : FVector::ZeroVector; };   // ponytail: an interior ref's shift not added
	if (N == TEXT("objectreference.pushactoraway")) { if (FPoser* T = PoserOf(Quests->RefOf(Arg(0).O))) Knockdown(*T, SpotOf(Self.Form), Arg(1).AsFloat()); return true; }   // ObjectReference Script PushActorAway: knocks the actor down away from this ref (OpenSky ragdoll.md "Knockdown"; force read as Havok m/s: unchecked)
	if (N == TEXT("objectreference.knockareaeffect")) { const FVector From = SpotOf(Self.Form); for (const TSharedPtr<FPoser>& P : Posers) if (P->Ref && P->Ref != Self.Form && P->Lead && FVector::Dist(P->Lead->GetComponentLocation(), From) <= Arg(1).AsFloat() * GameXform::CM) Knockdown(*P, From, Arg(0).AsFloat()); return true; }   // KnockAreaEffect(magnitude, radius): every living actor in the radius
	if (N == TEXT("actor.getflyingstate") || N == TEXT("actor.isflying")) { const FPoser* P = PoserOf(Quests->RefOf(Self)); const int32 Ph = P ? P->Fly.Phase : 0; Ret = N == TEXT("actor.isflying") ? FPapVal::Of(Ph > 0) : FPapVal::Of(Ph); return true; }   // GetFlyingState 0-5 (CK wiki), IsFlying = 1..5 (FlyTick)
	if (N == TEXT("objectreference.applyhavokimpulse"))   // ObjectReference Script: a push on a moving object's bodies
	{
		const TArray<UPrimitiveComponent*>* Bs = CartBodies.Find(Self.Form); if (!Bs) { static bool bTold = false; if (!bTold) { bTold = true; UE_LOG(LogDovahWorld, Display, TEXT("quests: %s: no physics body to push here (actors, still objects)"), *N); } return true; }
		for (UPrimitiveComponent* B : *Bs) if (B) B->AddImpulse(FVector(Arg(0).AsFloat(), -Arg(1).AsFloat(), Arg(2).AsFloat()).GetSafeNormal() * Arg(3).AsFloat() * GameXform::CM, NAME_None, true);   // magnitude: game units/s (unchecked)
		return true;
	}
	if (N == TEXT("objectreference.getcurrentscene")) { uint32 Sc = 0; for (const TSharedPtr<FSceneRun>& S : Scenes) if (!S->bOver && S->bHolds) for (const FGameScene::FActor& A : S->S.Actors) if (Quests->RefOf(FPapObj{S->S.Quest, int32(A.Alias)}) == Self.Form) Sc = S->Form; Ret = FPapVal::Of(FPapObj{Sc, -1}); return true; }   // ObjectReference Script: the playing scene that holds this actor (one still waiting for it does not count: OpenSky scenes.md)
	if (N == TEXT("objectreference.hasnode")) { Ret = FPapVal::Of(false); static bool bTold = false; if (!bTold) { bTold = true; UE_LOG(LogDovahWorld, Display, TEXT("quests: objectreference.hasnode: false (model nodes not searched yet)")); } return true; }
	if (N == TEXT("objectreference.delete")) ShowRef(Self.Form, false);   // a plain ref's drawn + collision copies hidden too (the next line returns)
	if (N == TEXT("objectreference.delete")) { if (FPoser* P = PoserOf(Self.Form)) { for (USkinnedMeshComponent* C : P->Parts) if (C) C->SetVisibility(false); if (P->Lead) P->Lead->SetVisibility(false, true); } RefOn.Add(Self.Form, false); return true; }   // ObjectReference Script: hidden for good
	if (N == TEXT("actor.kill"))                                                          // Actor Script Kill: the body falls (Die); the player: its own death path later (unchecked)
	{ FPoser* P = PoserOf(Self.Form); if (!P) return Self.Form == PlayerRef; P->Health = 0; Die(*P); return true; }
	if (N == TEXT("actor.startcombat"))                                                   // Actor Script StartCombat: at the player: the actor fights or runs by its confidence (Provoke); other targets: kept by the runner only (no NPC-NPC fights yet)
	{ FPoser* P = PoserOf(Self.Form); if (!P || !P->Mind) return false; if (Quests->RefOf(Arg(0).O) == PlayerRef) { if (!P->Mind->bHostile && !P->Mind->bFlee) Provoke(*P, TEXT("StartCombat by script"), false); } return true; }
	if (N == TEXT("actor.stopcombat")) { if (FPoser* P = PoserOf(Self.Form); P && P->Mind) { P->Mind->bHostile = false; P->Mind->bFlee = false; } return true; }   // Actor Script StopCombat
	if (N == TEXT("actor.setalpha")) { FPoser* P = Mine(Self.Form); if (!P) return false; const bool bShow = Arg(0).AsFloat() > 0.01f; for (USkinnedMeshComponent* C : P->Parts) if (C) C->SetVisibility(bShow); if (P->Lead) P->Lead->SetVisibility(bShow, true); return true; }   // Actor Script SetAlpha (ponytail: on / off, no fade yet)
	if (N == TEXT("actor.issneaking") || N == TEXT("actor.isrunning") || N == TEXT("actor.issprinting") || N == TEXT("actor.isweapondrawn"))   // Actor Script: the player's keys; an NPC: its mind (sneaking / sprinting never, running = moving at run speed, drawn = fighting)
	{
		if (Self.Form == PlayerRef) { ADovahCharacter* Pc = Pawn(); Ret = FPapVal::Of(Pc && (N.EndsWith(TEXT("sneaking")) ? Pc->bSneak : N.EndsWith(TEXT("sprinting")) ? Pc->bSprint : N.EndsWith(TEXT("running")) ? (Pc->bAlwaysRun != Pc->bRunHeld) && bPlayerMoving : Pc->bDrawn)); return true; }
		FPoser* P = PoserOf(Self.Form); Ret = FPapVal::Of(P && P->Mind && (N.EndsWith(TEXT("running")) ? P->Mind->bMoving && P->Mind->Speed >= 200 : N.EndsWith(TEXT("drawn")) ? P->Mind->bHostile : false)); return true;
	}
	if (N == TEXT("actor.drawweapon")) { FPoser* P = Mine(Self.Form); if (Self.Form == PlayerRef) { if (ADovahCharacter* Pc = Pawn()) Pc->bDrawn = true; return true; } if (!P || !P->Beh) return false; P->Beh->Event(P->Run, TEXT("WeapEquip")); return true; }   // Actor Script DrawWeapon: the graph's WeapEquip (as Provoke)
	if (N == TEXT("actor.isbeingridden")) { Ret = FPapVal::Of(RiderOf.Contains(Self.Form)); return true; }   // Actor Script
	if (N == TEXT("actor.isonmount")) { Ret = FPapVal::Of(MountOf.Contains(Self.Form)); return true; }   // Actor Script
	if (N == TEXT("actor.dismount")) { if (const uint32* H = MountOf.Find(Self.Form)) { RiderOf.Remove(*H); MountOf.Remove(Self.Form); Ret = FPapVal::Of(true); } else Ret = FPapVal::Of(false); return true; }   // Actor Script
	if (N == TEXT("actor.getsitstate")) { const FPoser* P = PoserOf(Self.Form); const bool bSit = Rides.Contains(Self.Form) || (P && P->Mind && P->Mind->Spot && P->Mind->Route.IsEmpty() && Game.Records.FindRef(Game.Refs.FindRef(P->Mind->Spot).Base).Sig == TEXT("FURN")); Ret = FPapVal::Of(bSit ? 3 : 0); return true; }   // Actor Script: 0 not sitting, 3 sitting (CK: 1 wants to sit, 2 sitting down, 4 wants to stand: no in-between here)
	if (N == TEXT("actor.haslos") || N == TEXT("actor.isdetectedby"))                     // Actor Script: an NPC and the player: the mind's line of sight (combat tick); others: true (unchecked)
	{ const uint32 Other = Quests->RefOf(Arg(0).O); const FPoser* P = PoserOf(N.EndsWith(TEXT("haslos")) ? Self.Form : Other); const bool bPlayerSide = (N.EndsWith(TEXT("haslos")) ? Other : Self.Form) == PlayerRef; Ret = FPapVal::Of(P && P->Mind && bPlayerSide ? P->Mind->bSees : true); return true; }
	if (N == TEXT("actor.movetopackagelocation")) { FPoser* P = PoserOf(Self.Form); if (!P || !P->Mind || !P->Mind->Goal.bOk) return false; return MoveRef(Self.Form, P->Mind->Goal.At, 0); }   // Actor Script: its package's goal spot
	if (N == TEXT("actor.getcurrentpackage")) { const FPoser* P = PoserOf(Self.Form); Ret = FPapVal::Of(FPapObj{P && P->Mind ? P->Mind->Pack : 0u, -1}); return true; }   // Actor Script
	if (N == TEXT("actor.pathtoreference")) { FPoser* P = PoserOf(Self.Form); FVector3f To; float Y; if (!P || !P->Mind || !RefPos(Quests->RefOf(Arg(0).O), To, Y)) { Ret = FPapVal::Of(false); return true; } P->Mind->Goal.At = To; P->Mind->Goal.Radius = 64; P->Mind->Goal.bOk = true; P->Mind->Goal.Ref = Quests->RefOf(Arg(0).O); P->Mind->Goal.What = TEXT("PathToReference"); P->Mind->Route.Reset(); Plan(*P->Mind); Ret = FPapVal::Of(true); return true; }   // Actor Script: walks there (ponytail: walk/run percent ignored; unchecked)
	if (N == TEXT("actor.playidlewithtarget"))                                          // Actor Script: as PlayIdle (the target is not faced yet); a paired idle (event pa_...) starts a pair (OpenSky paired-animations.md "Starting a pair")
	{
		if (!QuestNative(TEXT("actor.playidle"), Self, Args, Ret, Wait) || !Ret.Truth()) return true;   // the lead's graph did not take it: no pair
		FString Ev; if (const FRecordInfo* I = Game.Records.Find(Arg(0).O.Form)) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("ENAM") && L > 1) Ev = UTF8_TO_TCHAR((const char*)D); });
		const uint32 Lead = Quests->RefOf(Self), Mate = Args.Num() > 1 ? Quests->RefOf(Arg(1).O) : 0u;   // ponytail: no target given = no partner (the CK falls back to the combat target)
		FPoser* Pp = Mate == PlayerRef ? PlayerBody.Get() : PoserOf(Mate);
		if (!Ev.StartsWith(TEXT("pa_"), ESearchCase::IgnoreCase) || !Pp || !Pp->Beh) return true;
		const FString Pe = FHkBehavior::PairedPartnerEvent(Ev);
		const int32 Took = Pp->Beh->Event(Pp->Run, Pe);                                      // the partner's half; not taken: the lead plays alone
		if (Took) Pairs.Add({Lead, Mate, Ev, 30.f});
		UE_LOG(LogDovahWorld, Display, TEXT("quests: paired idle %s: lead %08X, partner %08X took '%s': %d transitions"), *Ev, Lead, Mate, *Pe, Took);
		return true;
	}
	if (N == TEXT("actor.playsubgraphanimation")) { if (TArray<FObjGraph>* Gs = SubGraphs.Find(Quests->RefOf(Self))) for (FObjGraph& G : *Gs) if (G.Beh) G.Beh->Event(G.Run, Arg(0).Text()); return true; }   // Actor Script: to every sub-graph (effect art, armour addon) of the actor (CK SetSubGraphFloatVariable; OpenSky effect-graphs.md)
	if (N == TEXT("actor.setsubgraphfloatvariable"))                                    // Actor Script: on each sub-graph that declares it; from then on it keeps the script's value, not the actor's
	{
		if (TArray<FObjGraph>* Gs = SubGraphs.Find(Quests->RefOf(Self))) for (FObjGraph& G : *Gs) if (G.Beh)
		{ const int32 Vi = G.Beh->VarNames.IndexOfByPredicate([&](const FString& X) { return X.Equals(Arg(0).Text(), ESearchCase::IgnoreCase); }); if (Vi >= 0) { G.Beh->SetVar(G.Run, G.Beh->VarNames[Vi], Arg(1).AsFloat()); G.Kept.Add(Vi); } }
		return true;
	}
	if (N == TEXT("actor.getlightlevel")) { Ret = FPapVal::Of(Unmeasured(TEXT("DK_LIGHT_LEVEL"), 100, TEXT("Actor.GetLightLevel: light on the actor, the exe's scale"))); return true; }   // Actor Script: knob until measured
	if (N == TEXT("actor.getbribeamount")) { Ret = FPapVal::Of(int32(Unmeasured(TEXT("DK_BRIBE_GOLD"), 100, TEXT("Actor.GetBribeAmount: gold to bribe, the exe's formula")))); return true; }   // Actor Script: knob until measured
	if (N == TEXT("game.calculatefavorcost")) { Ret = FPapVal::Of(int32(Arg(0).AsInt() * Unmeasured(TEXT("DK_FAVOR_COST_MULT"), 1, TEXT("Game.CalculateFavorCost: favor points per gold, the exe's formula")))); return true; }   // Game Script: knob until measured
	if (N == TEXT("game.forcefirstperson") || N == TEXT("game.forcethirdperson")) { ADovahCharacter* Pc = Pawn(); if (!Pc) return false; Pc->bThird = N.EndsWith(TEXT("thirdperson")); Pc->Arm->TargetArmLength = Pc->bThird ? ThirdPersonArm() : 0.f; return true; }   // Game Script
	if (N == TEXT("game.shakecamera")) { ShakeCamera(Quests->RefOf(Arg(0).O), Args.Num() > 1 ? Arg(1).AsFloat() : 0.5f, Arg(2).AsFloat()); return true; }   // Game Script ShakeCamera(akSource, afStrength = 0.5, afDuration = 0) (CK wiki)
	if (N == TEXT("game.fasttravel")) { FVector3f P; float Y; if (!RefPos(Quests->RefOf(Arg(0).O), P, Y)) return false; Cover(true); return MoveRef(PlayerRef, P, Y); }   // Game Script: the player at that object's spot (ponytail: no travel time passed)
	if (N.StartsWith(TEXT("game.getsunposition"))) { const FVector D = SunLight.IsValid() ? -SunLight->GetActorForwardVector() : FVector(0, 0, 1); Ret = FPapVal::Of(float(N.EndsWith(TEXT("x")) ? D.X : N.EndsWith(TEXT("y")) ? -D.Y : D.Z)); return true; }   // Game Script: the sun's direction (unit vector, game axes; the exe's units unchecked)
	if (N == TEXT("game.incrementskill") || N == TEXT("game.incrementskillby") || N == TEXT("game.advanceskill"))   // Game Script: the player's skill levels (UseSkill: skill use XP); IncrementSkill: whole levels
	{
		int32 i = -1; for (int32 k = 0; k < 18; ++k) if (Arg(0).Text().Equals(PapNatives::SkillName(k), ESearchCase::IgnoreCase)) i = k;
		if (i < 0) { UE_LOG(LogDovahWorld, Display, TEXT("quests: %s: no skill named %s"), *N, *Arg(0).Text()); return true; }
		if (N.EndsWith(TEXT("advanceskill"))) UseSkill(i + 6, Arg(1).AsFloat()); else SkillLv[i] += N.EndsWith(TEXT("by")) ? Arg(1).AsInt() : 1;
		return true;
	}
	if (N == TEXT("game.requestautosave") || N == TEXT("game.requestsave")) { if (ADovahCharacter* Pc = Pawn()) QuickSave(Pc); return true; }   // Game Script: our quicksave
	if (N == TEXT("game.showlimitedracemenu")) bRaceLimited = true;   // TickRaceMenu hides the name / sex rows, clears it at close
	if (N == TEXT("game.showlimitedracemenu")) { bRaceMenu = true; return true; }   // Game Script (ponytail: race / sex not locked)
	if (N == TEXT("debug.sendanimationevent")) { FHkBehavior* B = nullptr; FHkBehavior::FRun* R = nullptr; const uint32 Ref = Quests->RefOf(Arg(0).O); if (!Graph(Ref, B, R)) return false; B->Event(*R, Arg(1).Text()); if (Ref == PlayerRef && FirstBody && FirstBody->Beh && B != FirstBody->Beh.Get()) FirstBody->Beh->Event(FirstBody->Run, Arg(1).Text()); return true; }   // both player views; other actors / objects keep their own graph
	if (N == TEXT("sound.play") || N == TEXT("sound.playandwait"))                       // Sound Script: SOUN SDSC -> its descriptor, played at the source (MakeSound); returns an instance id
	{
		uint32 Sndr = 0; if (const FRecordInfo* S = Game.Records.Find(Self.Form)) { if (S->Sig == TEXT("SNDR")) Sndr = Self.Form; else GameFiles::ForSub(S->Raw, [&](const FString& Sg, const uint8* P, int32 L) { if (Sg == TEXT("SDSC") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); Sndr = Game.Global(S->Plugin, V); } }); }
		FVector3f P; float Y; FVector At = FVector::ZeroVector; if (RefPos(Quests->RefOf(Arg(0).O), P, Y)) At = FVector(P.X, -P.Y, P.Z) * GameXform::CM; else if (ACharacter* Pw = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0))) At = Pw->GetActorLocation();
		bool bLoop = false; UAudioComponent* Ac = Sndr ? MakeSound(Sndr, At, bLoop) : nullptr;
		if (Ac) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(At); Ac->RegisterComponent(); Ac->Play(); SoundInstances.Add(++SoundSeq, Ac); }
		Ret = N.EndsWith(TEXT("wait")) ? FPapVal::Of(Ac != nullptr) : FPapVal::Of(Ac ? SoundSeq : -1); return true;
	}
	if (N == TEXT("sound.stopinstance")) { if (UAudioComponent* Ac = SoundInstances.FindRef(Arg(0).AsInt()).Get()) Ac->Stop(); SoundInstances.Remove(Arg(0).AsInt()); return true; }   // Sound Script
	if (N == TEXT("sound.setinstancevolume")) { if (UAudioComponent* Ac = SoundInstances.FindRef(Arg(0).AsInt()).Get()) Ac->SetVolumeMultiplier(Arg(1).AsFloat()); return true; }   // Sound Script
	if (N == TEXT("weather.setactive")) { if (const FRecordInfo* R = Game.Records.Find(Self.Form)) { CmpWeather = R->Edid; WeatherGrid = FIntPoint(MAX_int32, 0); } return true; }   // Weather Script: as ForceActive (ponytail: override / accelerate flags alike)
	if (N == TEXT("weather.releaseoverride")) { CmpWeather.Empty(); WeatherGrid = FIntPoint(MAX_int32, 0); return true; }   // Weather Script
	if (N == TEXT("weather.getcurrentweather")) { Ret = FPapVal::Of(FPapObj{WeatherId, -1}); return true; }   // Weather Script
	if (N == TEXT("weather.getoutgoingweather")) { Ret = FPapVal(); return true; }   // Weather Script: no transition in flight here
	if (N == TEXT("weather.getcurrentweathertransition")) { Ret = FPapVal::Of(1.f); return true; }   // Weather Script: 1 = done
	if (N == TEXT("weather.getskymode")) { Ret = FPapVal::Of(0); return true; }   // Weather Script: 0 (unchecked)
	if (N == TEXT("weather.getclassification")) { FWeather W; const FRecordInfo* R = Game.Records.Find(Self.Form); if (!R || !GameFiles::Weather(*R, W)) return false; const uint8 F = W.Data[11] & 15; Ret = FPapVal::Of(F & 1 ? 0 : F & 2 ? 1 : F & 4 ? 2 : F & 8 ? 3 : -1); return true; }   // Weather Script: WTHR DATA byte 11 flags 1 pleasant 2 cloudy 4 rainy 8 snow -> 0..3 (UESP; unchecked)
	if (N == TEXT("weather.findweather")) { uint32 Out = 0; for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("WTHR")) { FWeather W; if (GameFiles::Weather(It.Value, W) && (W.Data[11] & (1 << FMath::Clamp(Arg(0).AsInt(), 0, 3)))) { Out = It.Key; break; } } Ret = FPapVal::Of(FPapObj{Out, -1}); return true; }   // Weather Script: the first of that class (ponytail: the region's own list not used)
	if (N == TEXT("scene.stop")) { for (const TSharedPtr<FSceneRun>& S : Scenes) if (S->Form == Self.Form && !S->bOver) S->bStop = true; return true; }   // Scene Script: ends on the next scene tick (end fragment, packages back)
	if (N == TEXT("scene.isactioncomplete")) { bool b = false; for (const TSharedPtr<FSceneRun>& S : Scenes) if (S->Form == Self.Form) for (int32 a = 0; a < S->Acts.Num(); ++a) if (S->S.Actions[a].Index == uint32(Arg(0).AsInt())) b = S->Acts[a].bDone; Ret = FPapVal::Of(b); return true; }   // Scene Script
	if (N == TEXT("cell.isattached")) { bool b = false; for (const FCell& C : Cells) if (C.bDone && (C.Rec == Self.Form || C.LandCell == Self.Form || C.Interior == Self.Form)) b = true; Ret = FPapVal::Of(b); return true; }   // Cell Script: built here
	if (N == TEXT("location.isloaded")) { bool b = false; for (const FCell& C : Cells) if (C.bDone) { uint32 L = 0; if (const FRecordInfo* Cr = Game.Records.Find(C.Interior ? C.Interior : C.Rec)) GameFiles::ForSub(Cr->Raw, [&](const FString& S, const uint8* P, int32 Ln) { if (S == TEXT("XLCN") && Ln >= 4) FMemory::Memcpy(&L, P, 4); }); if (L == Self.Form) b = true; } Ret = FPapVal::Of(b); return true; }   // Location Script: a built cell of it (CELL XLCN, load order already)
	if (N == TEXT("weapon.fire"))                                                         // Weapon Script Fire: an arrow from the source along its facing, the ammo's projectile (Shoot)
	{
		FVector3f P; float Y; if (!RefPos(Quests->RefOf(Arg(0).O), P, Y)) return false;
		FItem Am; FProjectile Pj; FString Model; float Dmg = 0; FWeapon Wp; if (const FRecordInfo* Wr = Game.Records.Find(Self.Form)) { GameFiles::Weapon(*Wr, Wp); Dmg = Wp.Damage; }
		if (const FRecordInfo* Ar = Game.Records.Find(Arg(1).O.Form)) { GameFiles::Item(*Ar, Am); Dmg += Am.Damage; if (const FRecordInfo* Pr = Game.Records.Find(Am.Projectile)) { GameFiles::Projectile(*Pr, Pj); Model = TEXT("meshes\\") + Pr->Model.ToLower().Replace(TEXT("/"), TEXT("\\")); } }
		if (Pj.Speed <= 0) return false;
		const FVector From = FVector(P.X, -P.Y, P.Z + 100) * GameXform::CM, Dir = FRotator(0, -FMath::RadiansToDegrees(Y) + 90, 0).Vector();   // the facing from the game yaw: unchecked
		Shoot(From, Dir, Pj, Model, Dmg, Quests->RefOf(Arg(0).O) != PlayerRef); return true;
	}
	if (N == TEXT("utility.getcurrentgametime")) { Ret = FPapVal::Of(float(FMath::FloorToDouble(Quests->GameDays) + Hour / 24.0)); return true; }   // Utility Script: days passed (GLOB GameDaysPassed) + the world's clock
	if (N == TEXT("objectreference.moveto"))
	{
		FVector3f P; float Yaw = 0;
		if (!RefPos(Quests->RefOf(Arg(0).O), P, Yaw)) return false;
		P += FVector3f(Arg(1).AsFloat(), Arg(2).AsFloat(), Arg(3).AsFloat());
		if (Quests->RefOf(Self) == PlayerRef) Cover(true);                     // the player moved: the loading cover (DovahHud TickCover)
		return MoveRef(Self.Form, P, Yaw);
	}
	if (N == TEXT("objectreference.is3dloaded")) { Ret = FPapVal::Of(Self.Form == PlayerRef || PoserOf(Self.Form) != nullptr || Moveable.Contains(Self.Form)); return true; }
	if (N == TEXT("objectreference.getlinkedref")) { uint32 Out = 0; const uint32 Kw = Arg(0).O.Form; if (const FRef* R = Game.Refs.Find(Self.Form)) for (const TPair<uint32, uint32>& L : R->Links) if (L.Key == Kw) { Out = L.Value; break; } Ret = FPapVal::Of(FPapObj{Out, -1}); return true; }   // XLKR with this keyword (None = no keyword)
	if (N == TEXT("objectreference.isdisabled")) { const FRef* R = Game.Refs.Find(Self.Form); const bool* On = RefOn.Find(Self.Form); Ret = FPapVal::Of(On ? !*On : R && !GameFiles::StartsOn(Game, *R)); return true; }
	if (N == TEXT("objectreference.enable") || N == TEXT("objectreference.disable") || N == TEXT("objectreference.enablenowait") || N == TEXT("objectreference.disablenowait"))   // the NoWait ones: the same at once (no fade here)
	{
		// The ref and its enable children (XESP; bit 0 = opposite): MQ101 enables CartHorse1 000B9DF2 only, and horse 2, both carts,
		// Tullius' and Hadvar's horses have it as parent (DumpRefs -Uses=000B9DF2; real game at stage 70: horse 2 on, drawn).
		TFunction<bool(uint32, bool, int32)> Switch = [&](uint32 Form, bool bOn, int32 Depth) -> bool
		{
			bool bDone = false;
			if (FPoser* P = PoserOf(Form)) { for (USkinnedMeshComponent* C : P->Parts) if (C) C->SetVisibility(bOn); if (P->Lead) P->Lead->SetVisibility(bOn, true); bDone = true; }
			else if (const FRef* R = Game.Refs.Find(Form); bOn && R && !ActorRef.ContainsByPredicate([&](const FRef& A) { return A.Form == R->Form; }))
				if (const FRecordInfo* B = Game.Records.Find(R->Base); B && (B->Sig == TEXT("NPC_") || B->Sig == TEXT("LVLN")))
				{
					const FIntPoint Key(FMath::FloorToInt(R->Pos[0] / CellUnits), FMath::FloorToInt(R->Pos[1] / CellUnits));
					for (FCell& C : Cells) if (C.Key == Key && !C.Interior)
					{
						C.Actors.Add(ActorRef.Num()); ActorRef.Add(*R); bDone = true;
						if (!C.bDone && Queue.Contains(int32(&C - Cells.GetData()))) RollActor(C, ActorRef.Num() - 1);   // the cell is loading (its draw list made already): add this one too, or it is never drawn (2026-11-13: MQ101 cart horse 1)
						if (C.bDone) UE_LOG(LogDovahWorld, Warning, TEXT("quests: enabled %08X, its cell is built already (not supported yet: drawn at its next load)"), R->Form);
						break;
					}
				}
			if (Game.Refs.Contains(Form)) { RefOn.Add(Form, bOn); bDone = true; }   // its state kept for IsDisabled and trigger boxes (ponytail: a plain ref's model is not hidden or shown yet)
			if (Game.Refs.Contains(Form)) ShowRef(Form, bOn);   // its drawn + collision copies hidden / shown (DovahWorldBuild ShowRef; DK_REF_SWITCH=0 off)
			if (Depth < 16) for (const TPair<uint32, FRef>& K : Game.Refs) if (K.Value.Parent == Form) bDone |= Switch(K.Key, bOn != ((K.Value.ParentFlags & 1) != 0), Depth + 1);
			return bDone;
		};
		return Switch(Self.Form, N.Contains(TEXT(".enable")), 0);
	}
	if (N == TEXT("objectreference.tethertohorse"))                                   // the cart is drawn on its own (TickQuests, once its model is read) and follows the horse
	{
		const uint32 Horse = Quests->RefOf(Arg(0).O);
		if (!Game.Refs.Contains(Self.Form) || !Horse) return false;
		if (const int32 One = Knob(TEXT("DK_ONE_CART"), 0); One && (uint32)One != Self.Form) return true;   // knob DK_ONE_CART=<cart FormID, decimal>: only that cart is drawn + hitched (test)
		Tether.Add(Self.Form, Horse);
		return true;
	}
	if (N == TEXT("actor.setvehicle"))
	{
		const uint32 Veh = Quests->RefOf(Arg(0).O);
		// The rider's root goes on the cart's origin, turned with it; the seat idle clip (IdleCartPrisonerASway ...) moves the body
		// to its seat (measured: pelvis 1-3 m from the root, by seat letter; MQ101 moves three prisoners to a marker by the OTHER
		// cart, then SetVehicle(Cart1), so the engine must snap them). ponytail: the exe's own seat code is not read.
		if (!Veh) { Rides.Remove(Self.Form); PendingRides.Remove(Self.Form); ScriptIdles.Remove(Self.Form); if (FPoser* P = PoserOf(Self.Form)) { P->VehicleIdle.Reset(); if (P->Mind) { P->Mind->Repick = 0; P->Mind->bSent = false; } } return true; }   // SetVehicle(None): normal AI owns the actor again
		if (Moveable.Contains(Veh)) Rides.Add(Self.Form, {Veh, FTransform::Identity}); else PendingRides.Add(Self.Form, Veh);   // the cart not drawn yet: sits when it is
		return true;
	}
	if (N == TEXT("actor.playidle"))                                                    // the IDLE's graph event (ENAM) into the actor's behavior graph; true when the graph took it
	{
		FString Ev; if (const FRecordInfo* I = Game.Records.Find(Arg(0).O.Form)) GameFiles::ForSub(I->Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("ENAM") && L > 1) Ev = UTF8_TO_TCHAR((const char*)D); });
		FPoser* P = Self.Form == PlayerRef ? PlayerBody.Get() : PoserOf(Self.Form);
		const int32 Took = P && P->Beh && !Ev.IsEmpty() ? P->Beh->Event(P->Run, Ev) : 0;
		if (Took > 0) { ScriptIdles.Add(Self.Form, Ev); P->VehicleIdle = Ev; }   // keep the file's seat clip, not invented seat coordinates
		UE_LOG(LogDovahWorld, Display, TEXT("quests: PlayIdle %08X %s: event '%s' (%s), %d transitions%s"), Self.Form, *Game.Records.FindRef(Arg(0).O.Form).Edid, *Ev,
			P && P->Beh ? (P->Beh->EventNames.Contains(Ev) ? TEXT("in its graph") : TEXT("not in its graph")) : TEXT("no graph"), Took, Took || !P || !P->Beh ? TEXT("") : *(TEXT("; graph now: ") + P->Beh->Trace(P->Run, Ev)));
		Ret = FPapVal::Of(Took > 0); return P != nullptr;
	}
	if (N == TEXT("actor.evaluatepackage")) { if (FPoser* P = PoserOf(Self.Form); P && P->Mind) Choose(*P->Mind); return true; }
	if (N == TEXT("actor.getactorbase") || N == TEXT("actor.getleveledactorbase") || N == TEXT("objectreference.getbaseobject")) { const FRef* R = Game.Refs.Find(Self.Form); Ret = FPapVal::Of(FPapObj{Self.Form == PlayerRef ? 7u : R ? R->Base : 0u, -1}); return true; }
	if (N == TEXT("game.showracemenu")) { bRaceMenu = true; return true; }               // the character menu (ADovahHud::TickRaceMenu)
	if (N == TEXT("scene.start") || N == TEXT("scene.forcestart"))                     // Scene Script; ForceStart stops every playing scene that shares an actor with this one (CK ForceStart - Scene)
	{
		if (N.EndsWith(TEXT("forcestart")))
		{
			FGameScene New; if (const FRecordInfo* R = Game.Records.Find(Self.Form)) GameFiles::Scene(Game, *R, New);
			TSet<uint32> Crew; for (const FGameScene::FActor& A : New.Actors) if (const uint32 W = Quests->RefOf(FPapObj{New.Quest, int32(A.Alias)})) Crew.Add(W);
			for (const TSharedPtr<FSceneRun>& S : Scenes) if (!S->bOver && S->Form != Self.Form) for (const FGameScene::FActor& A : S->S.Actors) if (Crew.Contains(Quests->RefOf(FPapObj{S->S.Quest, int32(A.Alias)}))) { S->bStop = true; S->bHolds = false; break; }
		}
		StartScene(Self.Form); return true;
	}
	if (N == TEXT("scene.isplaying")) { Ret = FPapVal::Of(ScenePlaying(Self.Form)); return true; }
	if (N == TEXT("scene.getowningquest")) { FGameScene S; if (const FRecordInfo* R = Game.Records.Find(Self.Form)) GameFiles::Scene(Game, *R, S); Ret = FPapVal::Of(FPapObj{S.Quest, -1}); return true; }
	if (N == TEXT("weather.forceactive")) { if (const FRecordInfo* R = Game.Records.Find(Self.Form)) { CmpWeather = R->Edid; WeatherGrid = FIntPoint(MAX_int32, 0); } return true; }   // picked again next tick (PickWeather)
	if (N == TEXT("objectreference.sendstealalarm") || N == TEXT("actor.sendtrespassalarm"))   // ObjectReference / Actor Script: akThief / akCriminal; only the player's crimes are counted (PlayerCrime)
	{
		if (Quests->RefOf(Arg(0).O) != PlayerRef) return false;
		PlayerCrime(N.StartsWith(TEXT("actor")) ? CrimeTrespass : CrimeSteal, N.StartsWith(TEXT("actor")) ? Quests->RefOf(Self) : 0, PlayerCell(), 0); return true;
	}
	if (N == TEXT("actor.sendassaultalarm") || N == TEXT("faction.sendassaultalarm")) { PlayerCrime(CrimeAssault, N.StartsWith(TEXT("actor")) ? Quests->RefOf(Self) : 0, PlayerCell(), 0); return true; }   // Actor / Faction Script: the player assaulted this actor (faction: no one victim)
	if (N == TEXT("faction.sendplayertojail")) { SendPlayerToJail(Self.Form, Arg(0).T == FPapVal::None || Arg(0).Truth(), Arg(1).T == FPapVal::None || Arg(1).Truth()); return true; }   // Faction Script (DovahTown.cpp jail)
	if (N == TEXT("game.servetime")) { Ret = FPapVal::Of(ServeTime()); return true; }   // Game Script (DovahTown.cpp jail)
	return false;
}

// Self-ending tests: DK_TEST_UNTIL=<stage of the DK_QUEST quest> = PASS once reached; FAIL on DK_TEST_MAX=<game s> passed, peak private
// RAM over DK_MEM_MAX=<GB>, CART FLIPPED, a Fatal, or (quests running) no stage change and no cart move for 60 game s. Game seconds,
// so with Edit.bat test (fixed 1/60 s frames) two runs count the same clock however fast the PC draws.
void ADovahWorld::TickQuests(float Dt)
{
	if (!Quests) return;
	for (TPair<uint32, FQuestRun::FRun>& Q : Quests->Quests)                         // OnCellLoad to aliases whose ref's cell is built
		if (Q.Value.bRunning)
			for (const TPair<int32, uint32>& A : Q.Value.Refs)
			{
				if (CellTold.Contains(A.Value)) continue;
				const FRef* R = Game.Refs.Find(A.Value); if (!R) continue;
				const FIntPoint Key(FMath::FloorToInt(R->Pos[0] / CellUnits), FMath::FloorToInt(R->Pos[1] / CellUnits));
				if (const FRecordInfo* Ce = Game.Records.Find(R->Cell); !Ce || (Ce->Sig == TEXT("CELL") && !Ce->World)) continue;   // interiors: not yet
				for (const FCell& C : Cells) if (C.Key == Key && !C.Interior && C.bDone) { CellTold.Add(A.Value); Quests->VM.Event(FPapObj{Q.Key, A.Key}, TEXT("OnCellLoad"), {}); break; }
			}
	Quests->Tick(Dt);
	TickScenes(Dt);
	TickObjGraphs(Dt);
	for (int32 i = Pairs.Num() - 1; i >= 0; --i)                                       // paired animations: each half's events with 2_ / NPC off act at that actor (KillActor kills it); PairEnd / pairedStop or 30 s (OpenSky's limit) end it
	{
		FPairRun& Pr = Pairs[i]; bool bEnd = (Pr.Left -= Dt) <= 0;
		for (const uint32 Who : {Pr.Lead, Pr.Partner})
		{
			FPoser* P = Who == PlayerRef ? PlayerBody.Get() : PoserOf(Who);
			if (!P || !P->Beh) { bEnd = true; continue; }
			TArray<FString> Ev; P->Beh->TickEvents(P->Run, Ev);
			for (const FString& E : Ev)
			{
				if (FHkBehavior::PairedEnds(E)) bEnd = true;
				if (FHkBehavior::PairedStrip(E).Equals(TEXT("KillActor"), ESearchCase::IgnoreCase) && P != PlayerBody.Get() && !P->bDead) { UE_LOG(LogDovahWorld, Display, TEXT("paired %s: %08X dies (KillActor)"), *Pr.Event, Who); Die(*P); }
			}
		}
		if (bEnd) Pairs.RemoveAt(i);
	}
	// Registrations (OpenSky papyrus-registrations.md; CK RegisterForLOS - Form, OnGainLOS - Form, OnTrackedStatsEvent - Form), checked every tick.
	// LOS: State "los" = target, "los_viewer", "los_kind" (0 both, 1 single gain, 2 single lost; set by the DovahNatives register natives),
	// "los_seen" = the last answer. The player as viewer: the target inside the camera's view and a trace to it meeting no static collision
	// (hits within 50 cm of the target are its own); an NPC viewer and the player: its mind's line of sight (as HasLOS); any other pair keeps its
	// state, sends nothing. A full registration reports the state it starts in; a single one ends after its event. ponytail: the event reaches
	// every script on the registering object, not only the registering one.
	{
		const APlayerCameraManager* Cam = GetWorld()->GetFirstPlayerController() ? GetWorld()->GetFirstPlayerController()->PlayerCameraManager.Get() : nullptr;
		auto WhereIs = [&](uint32 Ref, FVector& At) -> bool
		{
			if (Ref == PlayerRef) { if (const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0)) { At = Pw->GetActorLocation(); return true; } return false; }
			if (const FPoser* P = PoserOf(Ref); P && P->Lead) { At = P->Lead->GetComponentLocation() + FVector(0, 0, 100); return true; }   // ponytail: 1 m up its body, not its head
			if (const UStaticMeshComponent* M = Moveable.FindRef(Ref)) { At = M->Bounds.Origin; return true; }
			if (const FRef* R = Quests->Ref(Ref)) { const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R->Pos, Deg, L, Ro); At = FVector(L[0], L[1], L[2]); return true; }
			return false;
		};
		struct FFire { FPapObj O; bool bGain; FPapVal Viewer, Target; }; TArray<FFire> Fire;
		for (TPair<FPapObj, TMap<FString, FPapVal>>& It : Quests->State)
		{
			const FPapVal* Tg = It.Value.Find(TEXT("los")); if (!Tg || Tg->T == FPapVal::None) continue;
			const FPapVal* Vw = It.Value.Find(TEXT("los_viewer")); if (!Vw) continue;
			const FPapVal VwV = *Vw, TgV = *Tg;                                      // copies: the adds below can move the map's values
			const uint32 Viewer = Quests->RefOf(VwV.O), Target = Quests->RefOf(TgV.O);
			int32 Sees = -1;                                                         // -1 = cannot tell
			if (Viewer == PlayerRef && Cam) { FVector At; if (WhereIs(Target, At))
			{
				const FVector Eye = Cam->GetCameraLocation(), To = At - Eye;
				const bool bIn = FVector::DotProduct(To.GetSafeNormal(), Cam->GetCameraRotation().Vector()) >= FMath::Cos(FMath::DegreesToRadians(Cam->GetFOVAngle() * 0.5f));   // ponytail: one cone of the horizontal view angle
				FHitResult Hit; const bool bBlocked = bIn && GetWorld()->LineTraceSingleByObjectType(Hit, Eye, At, FCollisionObjectQueryParams(ECC_WorldStatic)) && FVector::Dist(Hit.ImpactPoint, At) > 50.f;
				Sees = bIn && !bBlocked ? 1 : 0;
			} }
			else if (Target == PlayerRef) if (const FPoser* P = PoserOf(Viewer); P && P->Mind) Sees = P->Mind->bSees ? 1 : 0;
			if (Sees < 0) continue;
			if (const FPapVal* Was = It.Value.Find(TEXT("los_seen")); Was && Was->T != FPapVal::None && Was->Truth() == (Sees == 1)) continue;
			It.Value.Add(TEXT("los_seen"), FPapVal::Of(Sees == 1));
			const int32 K = It.Value.FindRef(TEXT("los_kind")).AsInt();
			if (K == 1 && Sees != 1) continue; if (K == 2 && Sees != 0) continue;
			Fire.Add({It.Key, Sees == 1, VwV, TgV});
			if (K) It.Value.Add(TEXT("los"), FPapVal());                             // single: the registration ends
		}
		for (const FFire& F : Fire) Quests->Event(F.O, F.bGain ? TEXT("OnGainLOS") : TEXT("OnLostLOS"), {F.Viewer, F.Target});   // sent after the walk (an event may register again)
		// Tracked stats: every stat (Game.IncrementStat, FQuestRun::Stats) changed since the last tick, in name order, to each object whose State
		// "stat_events" is true: OnTrackedStatsEvent(name, new value). ponytail: our stat names are lower case; every stat sends (the game skips some).
		static TMap<FString, int32> LastStats; static const FQuestRun* LastRun = nullptr;
		if (LastRun != Quests.Get()) { LastRun = Quests.Get(); LastStats = Quests->Stats; }
		TArray<FString> Changed; for (const TPair<FString, int32>& S : Quests->Stats) if (const int32* L = LastStats.Find(S.Key); !L || *L != S.Value) Changed.Add(S.Key);
		if (Changed.Num())
		{
			Changed.Sort(); LastStats = Quests->Stats;
			TArray<FPapObj> To; for (const TPair<FPapObj, TMap<FString, FPapVal>>& It : Quests->State) if (It.Value.FindRef(TEXT("stat_events")).Truth()) To.Add(It.Key);
			for (const FString& S : Changed) for (const FPapObj& O : To) Quests->Event(O, TEXT("OnTrackedStatsEvent"), {FPapVal::Of(S), FPapVal::Of(Quests->Stats.FindRef(S))});
		}
	}
	for (const TPair<uint32, uint32>& T : Tether)                                    // tethered carts: drawn on their own (the placed copy hidden) once the model is read
		if (!Moveable.Contains(T.Key)) if (const FRef* R = Game.Refs.Find(T.Key)) if (const FRecordInfo* B = Game.Records.Find(R->Base); B && !B->Model.IsEmpty())
		{
			const FString Model = TEXT("meshes\\") + B->Model.ToLower().Replace(TEXT("/"), TEXT("\\"));
			UStaticMesh* M = Meshes.FindRef(Model); if (!M) { if (!Meshes.Contains(Model)) StartModel(Model); continue; }
			const double Deg[3] = {FMath::RadiansToDegrees(R->Rot[0]), FMath::RadiansToDegrees(R->Rot[1]), FMath::RadiansToDegrees(R->Rot[2])}; double L[3], Ro[3]; GameXform::ToUE(R->Pos, Deg, L, Ro);
			const FTransform Xf(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]), FVector(R->Scale));
			UStaticMeshComponent* C = nullptr;
			if (PhysOf.Contains(Model))                                                // the model's own Havok bodies + joints (MakePhysics); the heaviest is the one riders sit on
			{
				TArray<UPrimitiveComponent*> Bs = MakePhysics(Model, Xf); int32 Heavy = INDEX_NONE;
				for (int32 b = 0; b < Bs.Num(); ++b) if (Bs[b] && (Heavy == INDEX_NONE || PhysOf[Model]->Bodies[b].Mass > PhysOf[Model]->Bodies[Heavy].Mass)) Heavy = b;
				if (Heavy != INDEX_NONE) { C = Cast<UStaticMeshComponent>(Bs[Heavy]); CartBodies.Add(T.Key, Bs); }
				if (Heavy != INDEX_NONE && Knob(TEXT("DK_CART_RIG"), 1) != 0)          // the game's tow rig (OpenSky cart-tow-rig.md, unproven): every body 130 (file: carriage 12000, wheels 150, bar 100), wheels friction 100
				{
					UPhysicalMaterial* Wm = nullptr;
					for (int32 b = 0; b < Bs.Num(); ++b) if (Bs[b])
					{
						Bs[b]->SetMassOverrideInKg(NAME_None, 130.f, true);
						if (PhysOf[Model]->Bodies[b].Node.StartsWith(TEXT("Wheel"))) { if (!Wm) { Wm = NewObject<UPhysicalMaterial>(this); Wm->Friction = 100; KeepAlive.Add(Wm); } Bs[b]->SetPhysMaterialOverride(Wm); }
					}
				}
			}
			if (!C)                                                                    // no moving bodies in its model: drawn still where it stands (not supported: a cart with no Havok bodies)
			{
				C = NewObject<UStaticMeshComponent>(this); C->SetStaticMesh(M); C->SetMobility(EComponentMobility::Movable); C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				C->SetupAttachment(GetRootComponent()); C->SetAbsolute(true, true, true); C->RegisterComponent(); C->SetWorldTransform(Xf); KeepAlive.Add(C);
				UE_LOG(LogDovahWorld, Warning, TEXT("quests: cart %08X: its model has no moving Havok bodies, it stays put"), T.Key);
			}
			if (const int32 Pi = Placed.IndexOfByPredicate([&](const FRef& X) { return X.Form == T.Key; }); Pi != INDEX_NONE) HideTaken(Pi);
			Moveable.Add(T.Key, C);
			UE_LOG(LogDovahWorld, Display, TEXT("quests: cart %08X drawn on its own (%s, %d physics bodies), tethered to %08X"), T.Key, *Model, CartBodies.FindRef(T.Key).Num(), T.Value);
		}
	for (auto It = PendingRides.CreateIterator(); It; ++It)                            // riders waiting for their cart to be drawn
		if (Moveable.Contains(It.Value())) { Rides.Add(It.Key(), {It.Value(), FTransform::Identity}); It.RemoveCurrent(); }
	// TetherToHorse, the game's tow rig (OpenSky cart-tow-rig.md: a clean-room read of SkyrimSE.exe + prisonercarriage01.nif; its numbers unproven here):
	// the pair is put 200 units apart on one line (the game moves a standing horse 200 ahead of the cart's origin on the cart's +Y, facing its way; here
	// the cart goes 200 behind the horse, which walks its package), every body of the cart weighs 130 (set when drawn, above), and the hitch is a small
	// helper on the horse's HorseSpine2 bone joined to the shaft tip on FrontBar (210 ahead of and 49 above FrontBar's turntable hinge): no give
	// sideways or forward-back, 52 units of slide up-down, every turn free. FrontBar = the body on a limited hinge to the carriage. The harness bones
	// are picture only in the game (they hang from the shafts): nothing hangs on them now (they swung the cart). Knob DK_CART_RIG=0: the old hitch
	// (front body locked to the harness bones' middle, tilt only, file masses, the spot measured 2026-11-06 in real Skyrim at stage 15:
	// 118.4 behind the horse's root and 10.8 left; the author: "loads too close to the horse").
	// Floating cart (author's choice, 2026-11-09: "make the cart float at wheel height, wheels no collision"; replaces the tow rig while knob
	// DK_CART_FLOAT=1, the default; =0: the rig below): no physics on the cart's bodies; the cart's origin rides the horse's own path
	// DK_CART_GAP (200) units behind it, facing along that path; its height and tilt from the ground under its wheels (WorldStatic
	// traces): the front / back and left / right wheel heights give the pitch / roll, each wheel's lowest point set on the ground.
	// Wheels: no collision; the other bodies keep theirs (kinematic). ponytail: no turning-radius rule (the cart cuts corners
	// like its horse's path), no springs; the game's real rig: OpenSky cart-tow-rig.md (still CART: the flip at the Helgen wall).
	if (Knob(TEXT("DK_CART_FLOAT"), 1) != 0)
	{
		for (const TPair<uint32, uint32>& T : Tether)
		{
			const TArray<UPrimitiveComponent*>* Bs = CartBodies.Find(T.Key); UPrimitiveComponent* Main = Moveable.FindRef(T.Key); FPoser* H = PoserOf(T.Value);
			if (!Bs || !Main || !H || !H->Lead) continue;
			Hitches.FindOrAdd(T.Key);                                                     // no tow rig hitch for a floating cart
			FCartFloat& F = FloatingCarts.FindOrAdd(T.Key);
			const FVector Hp = H->Lead->GetComponentLocation();
			if (!F.bSet)
			{
				F.bSet = true;
				const FRef* Cr = Game.Refs.Find(T.Key); const FRecordInfo* Cb = Cr ? Game.Records.Find(Cr->Base) : nullptr;
				const TSharedPtr<FNif> Ph = Cb ? PhysOf.FindRef(TEXT("meshes\\") + Cb->Model.ToLower().Replace(TEXT("/"), TEXT("\\"))) : nullptr;
				const FTransform M0(Main->GetComponentQuat(), Main->GetComponentLocation());
				for (int32 b = 0; b < Bs->Num(); ++b)
				{
					UPrimitiveComponent* B = (*Bs)[b]; F.Rel.Add(B ? FTransform(B->GetComponentQuat(), B->GetComponentLocation()).GetRelativeTransform(M0) : FTransform::Identity);
					if (!B) continue;
					B->SetSimulatePhysics(false);
					const bool bWheel = Ph && Ph->Bodies.IsValidIndex(b) && Ph->Bodies[b].Node.StartsWith(TEXT("Wheel"));
					if (bWheel)
					{
						B->SetCollisionEnabled(ECollisionEnabled::NoCollision);
						F.WheelBody.Add(b); F.WheelLow.Add(F.Rel.Last().TransformPosition(CartWheelSupport(Ph->Bodies[b].Hulls, B->GetComponentScale())));   // hull vertices already include each wheel's model-space offset; component origins are shared
					}
				}
				// Build the joint tree from the carriage outwards. No fixed body indices, axle positions or steering limit.
				F.Parts.SetNum(Bs->Num()); const int32 Root = Bs->IndexOfByKey(Main);
				if (Ph && Root != INDEX_NONE)
				{
					F.Parts[Root].Parent = Root; F.Order.Add(Root);
					for (int32 o = 0; o < F.Order.Num(); ++o) for (const FNif::FJoint& J : Ph->Joints)
					{
						const int32 Parent = F.Order[o], Child = J.A == Parent ? J.B : J.B == Parent ? J.A : -1;
						if (!F.Parts.IsValidIndex(Child) || F.Parts[Child].Parent >= 0 || !(*Bs)[Child]) continue;
						auto& Part = F.Parts[Child]; Part.Parent = Parent; F.Order.Add(Child);
						Part.Pivot = FVector(J.Pivot.X, -J.Pivot.Y, J.Pivot.Z) * GameXform::CM * Main->GetComponentScale();
						Part.Axis = FVector(J.Axis.X, -J.Axis.Y, J.Axis.Z).GetSafeNormal();
						if (J.Kind == TEXT("bhkLimitedHingeConstraint")) { Part.Min = J.Min; Part.Max = J.Max; if (FMath::Abs(Part.Axis.Z) > 0.5f) HitchBar.Add(T.Key, (*Bs)[Child]); }
						if (J.Kind == TEXT("bhkHingeConstraint") && Ph->Bodies[Child].Node.StartsWith(TEXT("Wheel")))
							for (const auto& Hull : Ph->Bodies[Child].Hulls) for (const FVector3f& P : Hull)
							{
								const FVector D = FVector(P.X, -P.Y, P.Z) * GameXform::CM * Main->GetComponentScale() - Part.Pivot;
								Part.Radius = FMath::Max(Part.Radius, float((D - Part.Axis * FVector::DotProduct(D, Part.Axis)).Size()));
							}
						UE_LOG(LogDovahWorld, Display, TEXT("cart joint %08X body %d %s parent %d: pivot %s axis %s radius %.2f cm limits %.3f..%.3f rad"), T.Key, Child, *Ph->Bodies[Child].Node, Parent, *Part.Pivot.ToCompactString(), *Part.Axis.ToCompactString(), Part.Radius, Part.Min, Part.Max);
					}
				}
				const FVector Back = M0.GetLocation(); F.Trail = {Back, Hp};                    // the path starts at the cart and runs to the horse
				FBox SupportBox(ForceInit); for (const FVector& W : F.WheelLow) SupportBox += W;
				ensureMsgf(F.WheelLow.Num() < 3 || (SupportBox.GetSize().X > 1 && SupportBox.GetSize().Y > 1), TEXT("Cart wheel probes must span both axles and both sides"));
				UE_LOG(LogDovahWorld, Display, TEXT("quests: cart %08X floats behind horse %08X (%d bodies, %d wheels without collision; support span %s cm; DK_CART_FLOAT=0: the tow rig)"), T.Key, T.Value, Bs->Num(), F.WheelLow.Num(), *SupportBox.GetSize().ToCompactString());
			}
			const float Gap = Knob(TEXT("DK_CART_GAP"), 200) * GameXform::CM;
			FVector Fw = (-H->Lead->GetRightVector()).GetSafeNormal2D();
			const bool bTeleport = FVector::Dist2D(F.Trail.Last(), Hp) > FMath::Max(Gap * 8, 1000.f);
			if (bTeleport) { F.Trail = {Hp - Fw * Gap, Hp}; F.bGround = false; }
			int32 Cut = 0; const FVector At = CartTrailPosition(F.Trail, Hp, Gap, Fw, Cut);   // include the unsampled last few cm on EVERY frame
			if (FVector::Dist2D(F.Trail.Last(), Hp) > 10.f) F.Trail.Add(Hp);                  // history spacing only, never a step in the output
			if (Cut > 64) F.Trail.RemoveAt(0, Cut - 32);                                        // keep the path short
			if (Fw.IsNearlyZero()) continue;
			const FQuat Yaw = FRotationMatrix::MakeFromYZ(-Fw, FVector::UpVector).ToQuat();       // model -Y = game +Y = the shafts' way
			TArray<FTransform> Art; Art.Init(FTransform::Identity, Bs->Num());
			for (int32 b : F.Order)
			{
				auto& Part = F.Parts[b]; if (Part.Parent == b) continue;
				FTransform Turn = FTransform::Identity;
				if (Part.Max > Part.Min && FMath::Abs(Part.Axis.Z) > 0.5f)
				{
					const FVector ToHorse = Yaw.UnrotateVector(Hp - At).GetSafeNormal2D(), Forward(0, -1, 0);
					Part.Steer = FMath::Clamp(float(FMath::Atan2(FVector::DotProduct(Part.Axis, FVector::CrossProduct(Forward, ToHorse)), FVector::DotProduct(Forward, ToHorse))), Part.Min, Part.Max);
					Turn = CartHingeTurn(Part.Pivot, Part.Axis, Part.Steer);
				}
				Art[b] = Turn * Art[Part.Parent];
			}
			// ground under each wheel, then the tilt from front / back and left / right
			FCollisionQueryParams Q(TEXT("CartFloat"), false);
			for (const auto& Other : CartBodies) Q.AddIgnoredComponents(Other.Value);
			if (APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0)) Q.AddIgnoredActor(Pw);
			for (const auto& P : Posers) { if (P->Body) Q.AddIgnoredComponent(P->Body); for (auto* Part : P->Parts) if (Part) Q.AddIgnoredComponent(Part); }
			bool bAllHit = !F.WheelLow.IsEmpty();
			TArray<FVector> Hit, WheelAt; for (int32 w = 0; w < F.WheelLow.Num(); ++w)
			{
				const FVector Wl = Art[F.WheelBody[w]].TransformPosition(F.WheelLow[w]);
				WheelAt.Add(Wl);
				const FVector P = At + Yaw.RotateVector(FVector(Wl.X, Wl.Y, 0)); FHitResult R;
				const bool bHit = GetWorld()->LineTraceSingleByChannel(R, P + FVector(0, 0, 300), P - FVector(0, 0, 600), ECC_WorldStatic, Q);   // the channel the ground answers (as DovahWorld's ground traces; an object-type query found nothing: the cart stayed level)
				bAllHit &= bHit && R.ImpactNormal.Z > 0.5f;
				Hit.Add(bHit ? R.ImpactPoint : FVector(P.X, P.Y, Hp.Z));
			}
			FQuat Rot = F.bGround ? F.Support : Yaw;
			if (bAllHit && Hit.Num() >= 3)
			{
				FVector Fr(0), Bk(0), Lf(0), Rt(0), Mid(0); int32 nF = 0, nB = 0, nL = 0, nR = 0;
				for (const FVector& Wl : F.WheelLow) Mid += Wl; Mid /= F.WheelLow.Num();           // front / back, left / right: against the wheels' middle
				for (int32 k = 0; k < Hit.Num(); ++k) { const FVector& Wl = F.WheelLow[k]; if (Wl.Y < Mid.Y) { Fr += Hit[k]; ++nF; } else { Bk += Hit[k]; ++nB; } if (Wl.X < Mid.X) { Lf += Hit[k]; ++nL; } else { Rt += Hit[k]; ++nR; } }
				if (nF && nB && nL && nR)
				{
					const FVector Along = (Fr / nF - Bk / nB).GetSafeNormal(), Side = (Rt / nR - Lf / nL).GetSafeNormal();
					FVector Up = FVector::CrossProduct(Side, Along).GetSafeNormal(); if (Up.Z < 0) Up = -Up;
					if (Up.Z > 0.5f) Rot = FRotationMatrix::MakeFromYZ(-Along, Up).ToQuat(); else bAllHit = false;   // reject walls / bad support
				}
				else bAllHit = false;
			}
			float Z = F.bGround ? F.GroundZ : At.Z;
			if (bAllHit) { Z = 0; for (int32 k = 0; k < Hit.Num(); ++k) Z += Hit[k].Z - Rot.RotateVector(WheelAt[k]).Z; Z /= Hit.Num(); }
			const float Alpha = F.bGround ? 1.f - FMath::Exp(-FMath::Max(0.f, Dt) * FMath::Max(0.f, Knob(TEXT("DK_CART_SMOOTH"), 10))) : 1.f;   // our response rate (1/s), frame-rate independent; XY remains at the exact trail gap
			const FVector O(At.X, At.Y, FMath::Lerp(float(Main->GetComponentLocation().Z), Z, Alpha));
			if (bAllHit) { F.GroundZ = Z; F.Support = Rot; F.bGround = true; }
			Rot = FQuat::Slerp(Main->GetComponentQuat(), Rot, Alpha).GetNormalized();
			const FTransform New(Rot, O);
			for (int32 b : F.Order)
			{
				auto& Part = F.Parts[b]; if (Part.Parent == b || Part.Radius <= 0) continue;
				const FTransform Parent = Art[Part.Parent] * New;
				const FVector Axle = Parent.TransformPosition(Part.Pivot), Forward = Parent.TransformVectorNoScale(FVector(0, -1, 0));
				if (Part.bSampled && !bTeleport) Part.Roll = FMath::Fmod(Part.Roll + float(FVector::DotProduct(Axle - Part.Last, Forward) * FVector::DotProduct(FVector::CrossProduct(Part.Axis, FVector::UpVector), FVector(0, -1, 0))) / Part.Radius, UE_TWO_PI);
				Part.Last = Axle; Part.bSampled = true;
				Art[b] = CartHingeTurn(Part.Pivot, Part.Axis, Part.Roll) * Art[Part.Parent];
			}
			for (int32 b = 0; b < Bs->Num(); ++b) if (UPrimitiveComponent* B = (*Bs)[b]) { const FTransform X = F.Rel[b] * Art[b] * New; B->SetWorldLocationAndRotation(X.GetLocation(), X.GetRotation(), false, nullptr, bTeleport ? ETeleportType::TeleportPhysics : ETeleportType::None); }   // a plain move keeps the renderer's motion data (TeleportPhysics resets it: TSR smear)
		}
	}
	for (const TPair<uint32, uint32>& T : Tether)
		if (const TArray<UPrimitiveComponent*>* Bs = CartBodies.Find(T.Key); Bs && !Hitches.Contains(T.Key)) if (FPoser* H = PoserOf(T.Value); H && H->Lead)
		{
			const bool bRig = Knob(TEXT("DK_CART_RIG"), 1) != 0;
			TArray<FName> Hb;
			if (bRig) { if (H->Lead->GetBoneIndex(FName(TEXT("HorseSpine2"))) != INDEX_NONE) Hb.Add(FName(TEXT("HorseSpine2"))); }
			else for (int32 i = 0; i < H->Lead->GetNumBones(); ++i) if (H->Lead->GetBoneName(i).ToString().StartsWith(TEXT("Harness"))) Hb.Add(H->Lead->GetBoneName(i));
			TArray<UPrimitiveComponent*>& Hs = Hitches.Add(T.Key);
			if (Hb.IsEmpty()) { UE_LOG(LogDovahWorld, Warning, TEXT("quests: horse %08X has no %s bone(s): cart %08X not hitched"), T.Value, bRig ? TEXT("HorseSpine2") : TEXT("harness"), T.Key); continue; }
			const FRef* Cr = Game.Refs.Find(T.Key); const FRecordInfo* Cb = Cr ? Game.Records.Find(Cr->Base) : nullptr;
			const TSharedPtr<FNif> Ph = Cb ? PhysOf.FindRef(TEXT("meshes\\") + Cb->Model.ToLower().Replace(TEXT("/"), TEXT("\\"))) : nullptr;
			UPrimitiveComponent* Main = Moveable.FindRef(T.Key);
			const int32 Heavy = Bs->IndexOfByKey(Main);
			int32 Bar = INDEX_NONE; FVector3f Turn = FVector3f::ZeroVector;            // FrontBar and its turntable hinge (model space, game units)
			if (Ph) for (const FNif::FJoint& J : Ph->Joints) if (J.Kind == TEXT("bhkLimitedHingeConstraint") && (J.A == Heavy || J.B == Heavy)) { Bar = J.A == Heavy ? J.B : J.A; Turn = J.Pivot; break; }
			FTransform Hx = H->Lead->GetComponentTransform();
			FTransform New = Main ? FTransform(Main->GetComponentQuat(), Main->GetComponentLocation()) : FTransform::Identity;
			if (Main && bRig && Knob(TEXT("DK_CART_STAYS"), 1) != 0)                  // the game's order (OpenSky cart-tow-rig.md): the cart stays where it was placed, the horse goes DK_CART_GAP (200) units ahead of it; knob DK_CART_STAYS=0: the cart moves behind the horse instead
			{
				const FVector Ahead = New.TransformPositionNoScale(FVector(0, -Knob(TEXT("DK_CART_GAP"), 200), 0) * GameXform::CM);   // ahead = UE -y in model space (game y forward)
				H->Lead->SetWorldLocationAndRotation(FVector(Ahead.X, Ahead.Y, Hx.GetLocation().Z), FRotator(0, New.Rotator().Yaw, 0), false, nullptr, ETeleportType::TeleportPhysics);
				Hx = H->Lead->GetComponentTransform();
			}
			else if (Main)                                                             // the cart behind its horse, facing its way, on the horse's ground height
			{
				const FVector At = Hx.TransformPositionNoScale(bRig ? FVector(0, Knob(TEXT("DK_CART_GAP"), 200), 0) * GameXform::CM : FVector(-10.8, 118.4, 0) * GameXform::CM);   // game (left x, back y) -> UE local (x, -y); knob DK_CART_GAP: the game's 200 units
				const FTransform Old = New; New = FTransform(FRotator(0, Hx.Rotator().Yaw, 0), FVector(At.X, At.Y, Hx.GetLocation().Z));
				for (UPrimitiveComponent* B : *Bs) if (B) { const FTransform BRel = FTransform(B->GetComponentQuat(), B->GetComponentLocation()).GetRelativeTransform(Old);
					B->SetWorldLocationAndRotation((BRel * New).GetLocation(), (BRel * New).GetRotation(), false, nullptr, ETeleportType::TeleportPhysics); }
			}
			FVector Mid(0); for (const FName& N : Hb) Mid += H->Lead->GetBoneLocation(N); Mid /= Hb.Num();
			UPrimitiveComponent* Near = bRig && Bs->IsValidIndex(Bar) ? (*Bs)[Bar] : nullptr;
			if (!Near) for (UPrimitiveComponent* B : *Bs) if (B && (!Near || FVector::Dist(B->Bounds.Origin, Mid) < FVector::Dist(Near->Bounds.Origin, Mid))) Near = B;
			const FVector Tip = bRig && Bar != INDEX_NONE ? New.TransformPosition(FVector(Turn.X, -(Turn.Y + 210.f), Turn.Z + 49.f) * GameXform::CM) : Mid;   // the shaft tip (game y forward = UE -y in model space)
			{
				UBoxComponent* A = NewObject<UBoxComponent>(this); A->SetBoxExtent(FVector(4)); A->SetMobility(EComponentMobility::Movable);   // the helper, moved with the horse (kinematic)
				A->SetCollisionEnabled(ECollisionEnabled::PhysicsOnly); A->SetCollisionResponseToAllChannels(ECR_Ignore);
				A->SetupAttachment(GetRootComponent()); A->SetAbsolute(true, true, true); A->SetWorldLocationAndRotation(Mid, H->Lead->GetComponentQuat()); A->RegisterComponent();
				for (const FName& N : Hb) A->ComponentTags.Add(N);
				HitchAt.Add(A, Hx.InverseTransformPositionNoScale(Mid));                // its spot on the horse's body, kept (knob DK_HITCH_BONES=1: follows the live bone, as the game)
				UPhysicsConstraintComponent* K = NewObject<UPhysicsConstraintComponent>(this); K->SetupAttachment(GetRootComponent()); K->SetAbsolute(true, true, true);
				if (bRig)
				{
					K->SetWorldLocationAndRotation(Tip, Hx.GetRotation());              // its X / Y = the horse's forward / side, Z = up
					K->SetLinearXLimit(LCM_Locked, 0); K->SetLinearYLimit(LCM_Locked, 0); K->SetLinearZLimit(LCM_Limited, Knob(TEXT("DK_HITCH_SLIDE"), 100) * GameXform::CM);   // up-down slide each way; the game's is 26 (52 in all; OpenSky cart-tow-rig.md); knob DK_HITCH_SLIDE, 100 = ours (author's choice, 2026-11-08: shafts not free, wheels pushed into the ground)
					K->SetAngularSwing1Limit(ACM_Free, 0); K->SetAngularSwing2Limit(ACM_Free, 0); K->SetAngularTwistLimit(ACM_Free, 0);
				}
				else
				{
					const FVector Lat = Hb.Num() >= 2 ? (H->Lead->GetBoneLocation(Hb[1]) - H->Lead->GetBoneLocation(Hb[0])).GetSafeNormal() : H->Lead->GetRightVector();   // the line through the harness bones
					K->SetWorldLocationAndRotation(Mid, FRotationMatrix::MakeFromX(Lat).ToQuat());   // its X (twist) = that line: the shafts tilt about it only
					K->SetLinearXLimit(LCM_Locked, 0); K->SetLinearYLimit(LCM_Locked, 0); K->SetLinearZLimit(LCM_Locked, 0);
					K->SetAngularSwing1Limit(ACM_Locked, 0); K->SetAngularSwing2Limit(ACM_Locked, 0); K->SetAngularTwistLimit(ACM_Free, 0);
				}
				K->ConstraintInstance.ProfileInstance.bEnableProjection = true;
				K->RegisterComponent(); K->SetConstrainedComponents(A, NAME_None, Near, NAME_None); HitchBar.Add(T.Key, Near);
				KeepAlive.Add(A); KeepAlive.Add(K); Hs.Add(A);
			}
			UE_LOG(LogDovahWorld, Display, TEXT("quests: cart %08X hitched to horse %08X (%s): tip %.0f cm from the helper"), T.Key, T.Value, bRig ? TEXT("game rig: HorseSpine2 to the shaft tip") : TEXT("old: harness bones"), FVector::Dist(Tip, Mid));
		}
	for (const TPair<uint32, TArray<UPrimitiveComponent*>>& Cb : CartBodies)            // the rig's wheels and anti-tip (OpenSky cart-tow-rig.md; unproven): wheels (nodes named Wheel*) pushed down with
		if (Knob(TEXT("DK_CART_RIG"), 1) != 0 && Knob(TEXT("DK_CART_FLOAT"), 1) == 0) if (UPrimitiveComponent* Main = Moveable.FindRef(Cb.Key))   // 3.5 x gravity; carriage rolled past 45 degrees or upside down: turned back upright about its forward axis
		{
			const FRef* Cr = Game.Refs.Find(Cb.Key); const FRecordInfo* B = Cr ? Game.Records.Find(Cr->Base) : nullptr;
			const TSharedPtr<FNif> Ph = B ? PhysOf.FindRef(TEXT("meshes\\") + B->Model.ToLower().Replace(TEXT("/"), TEXT("\\"))) : nullptr;
			if (Ph) for (int32 b = 0; b < Cb.Value.Num() && b < Ph->Bodies.Num(); ++b)
				if (Cb.Value[b] && Ph->Bodies[b].Node.StartsWith(TEXT("Wheel"))) Cb.Value[b]->AddForce(FVector(0, 0, GetWorld()->GetGravityZ() * 2.5f), NAME_None, true);   // gravity already pulls 1 x: 2.5 more
			const FVector Up = Main->GetUpVector();
			if (Up.Z < FMath::Cos(FMath::DegreesToRadians(45.f)))                    // ponytail: the push strength is our own (knob DK_CART_UPRIGHT, rad/s2); the exe's is not known
			{
				const FVector Fw = Main->GetRightVector() * -1.f;                       // game +y (the shafts) = UE -y of the model
				const float Side = FVector::DotProduct(FVector::CrossProduct(Up, FVector::UpVector), Fw);
				Main->AddTorqueInRadians(Fw * (Side >= 0 ? 1.f : -1.f) * Knob(TEXT("DK_CART_UPRIGHT"), 6), NAME_None, true);
			}
		}
	for (const TPair<uint32, uint32>& T : Tether)                                    // the hitch points follow the horse
		if (const TArray<UPrimitiveComponent*>* Hs = Hitches.Find(T.Key)) if (FPoser* H = PoserOf(T.Value); H && H->Lead)
			for (UPrimitiveComponent* A : *Hs) if (A && A->ComponentTags.Num())   // the hitch point: middle of the harness bones, turned with the horse
			{ FVector Md(0); for (const FName& N : A->ComponentTags) Md += H->Lead->GetBoneLocation(N); Md /= A->ComponentTags.Num();
			  if (const FVector* Keep = HitchAt.Find(A); Keep && Knob(TEXT("DK_HITCH_BONES"), 0) == 0) Md = H->Lead->GetComponentTransform().TransformPositionNoScale(*Keep);   // knob DK_HITCH_BONES=1: follow the moving bones (old)
			  A->SetWorldLocationAndRotation(Md, H->Lead->GetComponentQuat()); }
	for (const TPair<uint32, uint32>& T : Tether)                                    // the harness straps hang from the shafts (OpenSky cart-tow-rig.md: HarnessLeftBone / HarnessRightBone, not in the horse's skeleton, under the cart's FrontHorseCarriage01 at (+-50, 163, 13); picture only)
		if (const UPrimitiveComponent* Bar = HitchBar.FindRef(T.Key)) if (FPoser* H = PoserOf(T.Value); H && H->Loose.Num())
		{
			const FRef* Cr = Game.Refs.Find(T.Key); const FRecordInfo* Cb = Cr ? Game.Records.Find(Cr->Base) : nullptr;
			const TSharedPtr<FNif> Ph = Cb ? PhysOf.FindRef(TEXT("meshes\\") + Cb->Model.ToLower().Replace(TEXT("/"), TEXT("\\"))) : nullptr;
			const FNifXf* Fh = Ph ? Ph->NodeAt.Find(TEXT("FrontHorseCarriage01")) : nullptr;
			if (Fh) for (UPoseableMeshComponent* L : H->Loose) if (L) for (int32 s = -1; s <= 1; s += 2)
			{
				const FName Bn(s < 0 ? TEXT("HarnessRightBone") : TEXT("HarnessLeftBone"));   // Right = game -x side of the cart (author's picture, 2026-11-08: the other way the straps reached over the horse's back)
				const FVector3f G = Fh->Point(FVector3f(50.f * s, 163.f, 13.f));      // model space, game units (the bar body started on the model's frame: MakePhysics)
				if (L->GetBoneIndex(Bn) != INDEX_NONE) L->SetBoneLocationByName(Bn, Bar->GetComponentTransform().TransformPosition(FVector(G.X, -G.Y, G.Z) * GameXform::CM), EBoneSpaces::WorldSpace);
			}
		}
	{ static double YawAt = 0; if (Knob(TEXT("DK_CART_LOG"), 0) && FPlatformTime::Seconds() > YawAt) { YawAt = FPlatformTime::Seconds() + 0.25;   // knob DK_CART_LOG=1: horse / front bar / frame yaw 4x a second (cart test)
		for (const TPair<uint32, uint32>& T : Tether) if (const UPrimitiveComponent* Fr = Moveable.FindRef(T.Key)) if (const UPrimitiveComponent* Bar = HitchBar.FindRef(T.Key)) if (FPoser* H = PoserOf(T.Value); H && H->Lead)
		{ const float Hy = H->Lead->GetComponentRotation().Yaw, By = Bar->GetComponentRotation().Yaw; const FRotator Fy = Fr->GetComponentRotation();
		  UE_LOG(LogDovahWorld, Display, TEXT("cart log %08X: horse yaw %.1f, bar-horse %.1f, frame-bar %.1f, frame P %.1f R %.1f, speed %.0f, at %s"), T.Key, Hy, FMath::FindDeltaAngleDegrees(Hy, By), FMath::FindDeltaAngleDegrees(By, Fy.Yaw), Fy.Pitch, Fy.Roll, Fr->GetPhysicsLinearVelocity().Size(), *Fr->GetComponentLocation().ToCompactString()); } } }
	{ static double IntroAt = 0; if (Knob(TEXT("DK_INTRO_LOG"), 0) && GetWorld()->GetTimeSeconds() > IntroAt)   // knob DK_INTRO_LOG=1: Saved\intro_ours.jsonl, the same lines as a recording from the real game (not in this repo): t, who, pos (game units), rot (radians; pitch / roll signs unproven, compare sizes)
	{ if (IntroAt == 0) IFileManager::Get().Delete(*(FPaths::ProjectSavedDir() / TEXT("intro_ours.jsonl")));   // a fresh file each run
	  IntroAt = GetWorld()->GetTimeSeconds() + 0.5; FString Out;
	  auto Line = [&](const TCHAR* Who, const FVector& L, const FVector& Fw, const FVector& Up)   // Fw / Up in UE world; game = (x, -y, z)
	  { const FVector F(Fw.X, -Fw.Y, Fw.Z), U(Up.X, -Up.Y, Up.Z), S = FVector::CrossProduct(F, U);
	    Out += FString::Printf(TEXT("{\"t\": %.3f, \"who\": \"%s\", \"pos\": [%.2f, %.2f, %.2f], \"rot\": [%.4f, %.4f, %.4f], \"cell\": null}\n"), GetWorld()->GetTimeSeconds(), Who,
	      L.X / GameXform::CM, -L.Y / GameXform::CM, L.Z / GameXform::CM, FMath::Asin(FMath::Clamp(F.Z, -1., 1.)), FMath::Asin(FMath::Clamp(S.Z, -1., 1.)), FMath::Fmod(FMath::Atan2(F.X, F.Y) + UE_TWO_PI, UE_TWO_PI)); };
	  static const TPair<uint32, const TCHAR*> Who[] = {{0x000B9DF3, TEXT("cart1")}, {0x000BB970, TEXT("cart2")}, {0x000B9DF2, TEXT("horse1")}, {0x000BB971, TEXT("horse2")}};   // MQ101Cart1Ref / Cart2Ref / Cart1HorseREF / Cart2HorseREF (xEdit's quest export)
	  for (const TPair<uint32, const TCHAR*>& W : Who)
	  { if (const UPrimitiveComponent* C = Moveable.FindRef(W.Key)) Line(W.Value, C->GetComponentLocation(), -C->GetRightVector(), C->GetUpVector());   // model forward = game +y = UE local -y
	    else if (FPoser* H = PoserOf(W.Key); H && H->Lead) Line(W.Value, H->Lead->GetComponentLocation(), -H->Lead->GetRightVector(), H->Lead->GetUpVector()); }   // same frame as the cart (the horse is set to the cart's yaw above)
	  if (const APawn* Pw = UGameplayStatics::GetPlayerPawn(this, 0)) Line(TEXT("player"), Pw->GetActorLocation(), Pw->GetActorForwardVector(), Pw->GetActorUpVector());
	  FFileHelper::SaveStringToFile(Out, *(FPaths::ProjectSavedDir() / TEXT("intro_ours.jsonl")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append); } }
	for (const TPair<uint32, TArray<UPrimitiveComponent*>>& Cb : CartBodies)            // test stop (author's choice): a cart tipped past 60 degrees -> log, picture, game paused there
		if (const UPrimitiveComponent* Main = Moveable.FindRef(Cb.Key); Main && !bCartFlipped)
		{
			const FRotator Rt = Main->GetComponentRotation();
			if (FMath::Abs(Rt.Roll) > 60 || FMath::Abs(Rt.Pitch) > 60)
			{
				bCartFlipped = true;
				UE_LOG(LogDovahWorld, Warning, TEXT("quests: CART FLIPPED %08X at %s turn %s: %s (Saved\\Screenshots\\cart_flipped.png)"), Cb.Key, *Main->GetComponentLocation().ToCompactString(), *Rt.ToCompactString(), bTestKnobs ? TEXT("test ends") : TEXT("game paused"));
				FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("Screenshots") / TEXT("cart_flipped.png"), true, false);
				if (bTestKnobs) EndTest(false, TEXT("cart_flipped")); else UGameplayStatics::SetGamePaused(this, true);   // DK_TEST_* set: verdict + quit; else paused there to look
			}
		}
	// Placed on a horse (XHOR): once both bodies are drawn the rider gets the graph event HorseEnterInstant (the name in the
	// character graph; which event the exe sends: unchecked) and sits with its root on the horse's root, like the cart seats
	// (checked by the "rider on horse" log below: pelvis over the saddle?). The horse then runs the rider's package (Choose).
	for (const TSharedPtr<FPoser>& Pp : Posers)
		if (Pp->Mind && !MountOf.Contains(Pp->Ref)) if (const FRef* R = Game.Refs.Find(Pp->Ref); R && R->Horse)
			if (FPoser* H = PoserOf(R->Horse); H && H->Lead && H->Mind)
			{
				MountOf.Add(Pp->Ref, R->Horse); RiderOf.Add(R->Horse, Pp->Ref);
				const int32 Took = Pp->Beh ? Pp->Beh->Event(Pp->Run, TEXT("HorseEnterInstant")) : 0;
				UE_LOG(LogDovahWorld, Display, TEXT("AI %s rides horse %08X (XHOR): HorseEnterInstant took %d transitions"), *Pp->Mind->Name, R->Horse, Took);
				H->Mind->Pack = 0; Choose(*H->Mind);
			}
	for (const TPair<uint32, uint32>& Mt : MountOf)
		if (FPoser* Rr = PoserOf(Mt.Key); Rr && Rr->Lead) if (FPoser* H = PoserOf(Mt.Value); H && H->Lead)
		{
			const bool bSaddle = H->Lead->GetBoneIndex(TEXT("SaddleBone")) != INDEX_NONE;   // root on the saddle bone: with it on the horse's root the riding pose put the pelvis 180 cm under the saddle (measured)
			const FVector At = bSaddle ? H->Lead->GetBoneLocation(TEXT("SaddleBone")) : H->Lead->GetComponentLocation(); const FQuat Q = H->Lead->GetComponentQuat();
			for (USkinnedMeshComponent* K : Rr->Parts) if (K) K->SetWorldLocationAndRotation(At, Q);
			if (Rr->Body) Rr->Body->SetWorldLocation(At + FVector(0, 0, 88.f));
			if (Rr->Mind) { const FVector L = At / GameXform::CM; Rr->Mind->Pos = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(Rr->Mind->Cell); }
		}
	for (const TPair<uint32, FRide>& R : Rides)                                      // riders follow their cart
		if (UStaticMeshComponent* V = Moveable.FindRef(R.Value.Vehicle))
		{
			const FTransform At(V->GetComponentQuat(), V->GetComponentLocation());   // the cart's origin, its scale left out
			FPoser* Rider = R.Key == PlayerRef ? PlayerBody.Get() : PoserOf(R.Key);
			if (Rider && Rider->Beh) if (const FString* Idle = ScriptIdles.Find(R.Key); Idle && Rider->VehicleIdle != *Idle)
				if (Rider->Beh->Event(Rider->Run, *Idle) > 0) { Rider->VehicleIdle = *Idle; UE_LOG(LogDovahWorld, Display, TEXT("quests: restored vehicle idle %s on %08X after body rebuild"), **Idle, R.Key); }
			if (R.Key == PlayerRef) { if (ACharacter* Pw = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0)); Pw && Pw->GetCharacterMovement()->MovementMode != MOVE_Flying) { Pw->SetActorLocation(At.GetLocation() + FVector(0, 0, Pw->GetCapsuleComponent()->GetScaledCapsuleHalfHeight())); Pw->GetCharacterMovement()->Velocity = FVector::ZeroVector; } }   // rides with the cart (PlayerMove turns the body with it), looking round with the mouse; K = fly free (author's choice: both)
			else if (FPoser* P = PoserOf(R.Key); P && P->Lead) { for (USkinnedMeshComponent* K : P->Parts) if (K) K->SetWorldLocationAndRotation(At.GetLocation(), At.GetRotation()); if (P->Mind) { const FVector L = At.GetLocation() / GameXform::CM; P->Mind->Pos = FVector3f(L.X, -L.Y, L.Z); } }
		}
	// Trigger boxes (XPRM box + scripts, e.g. defaultSetStageTRIGSpecificActor: MQ101 stage 20 when Hadvar's horse rides in):
	// their own scripts get OnTriggerEnter / OnTriggerLeave with the actor. Open-world ones, the player and drawn actors, tested
	// 10 times a second at their root. ponytail: the box turned by its z angle only; what the exe counts as "in": unchecked.
	static TArray<uint32> Trigs; static bool bTrigs = false; static TSet<uint32> TrigBound; static double TrigAt = 0;
	if (!bTrigs)
	{
		bTrigs = true;
		for (const TPair<uint32, FRef>& R : Game.Refs)
			if (R.Value.PrimType == 1 && R.Value.Vmad.Num() && !(R.Value.Flags & 0x20)) if (const FRecordInfo* Ce = Game.Records.Find(R.Value.Cell); Ce && Ce->World == Tamriel) Trigs.Add(R.Key);
		UE_LOG(LogDovahWorld, Display, TEXT("quests: %d trigger boxes with scripts in the open world"), Trigs.Num());
		if (const FRef* T = Game.Refs.Find(0x84058)) { const FRecordInfo* Ce = Game.Records.Find(T->Cell);   // check: MQ101's stage 20 trigger
			UE_LOG(LogDovahWorld, Display, TEXT("quests: trigger 00084058 listed %d: prim %u %.0f %.0f %.0f, vmad %d, cell %08X world %08X, pos %.0f %.0f %.0f rot %.3f"), Trigs.Contains(0x84058), T->PrimType, T->Prim[0], T->Prim[1], T->Prim[2], T->Vmad.Num(), T->Cell, Ce ? Ce->World : 0, T->Pos[0], T->Pos[1], T->Pos[2], T->Rot[2]); }
	}
	if (FPlatformTime::Seconds() > TrigAt)
	{
		TrigAt = FPlatformTime::Seconds() + 0.1;
		struct FBody { uint32 Ref; FVector3f P; float H, Ex, Ey; };                 // game units: root, height, half sizes along world x / y (its drawn bounds)
		TArray<FBody> Who;
		auto Game3 = [](const FVector& U) { const FVector L = U / GameXform::CM; return FVector3f(L.X, -L.Y, L.Z); };
		if (ACharacter* Pw = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(this, 0))) { const UCapsuleComponent* Cp = Pw->GetCapsuleComponent(); const float R = Cp->GetScaledCapsuleRadius() / GameXform::CM;
			Who.Add({PlayerRef, Game3(Pw->GetActorLocation() - FVector(0, 0, Cp->GetScaledCapsuleHalfHeight())), float(2 * Cp->GetScaledCapsuleHalfHeight() / GameXform::CM), R, R}); }
		for (const TSharedPtr<FPoser>& Pp : Posers) if (Pp->Ref && Pp->Lead && !Pp->bDead && (!Pp->Mind || !Pp->Mind->Cell))
		{
			const FBoxSphereBounds& B = Pp->Lead->Bounds; const FVector At = Pp->Lead->GetComponentLocation();   // the body, not its root: a horse stopped 4.6 units outside the stage 20 box (MQ101), its body well inside
			Who.Add({Pp->Ref, Game3(At), float(FMath::Max(0.0, B.GetBox().Max.Z - At.Z) / GameXform::CM), float(B.BoxExtent.X / GameXform::CM), float(B.BoxExtent.Y / GameXform::CM)});
		}
		const FVector3f Me = Who.Num() ? Who[0].P : FVector3f::ZeroVector;
		for (uint32 Tg : Trigs)
		{
			const FRef& T = Game.Refs[Tg];
			if (const bool* On = RefOn.Find(Tg); On && !*On) continue;   // disabled by its script (disableWhenDone)
			if (FVector2f::Distance(FVector2f(T.Pos[0], T.Pos[1]), FVector2f(Me)) > 8000) continue;
			const float C = FMath::Cos(T.Rot[2]), S = FMath::Sin(T.Rot[2]);
			for (const FBody& W : Who)
			{
				const float Dx = W.P.X - T.Pos[0], Dy = W.P.Y - T.Pos[1], Dz = W.P.Z - T.Pos[2];
				const float Ax = FMath::Abs(C) * W.Ex + FMath::Abs(S) * W.Ey, Ay = FMath::Abs(S) * W.Ex + FMath::Abs(C) * W.Ey;   // the body's half sizes in the box's own axes
				const bool bIn = FMath::Abs(Dx * C - Dy * S) <= T.Prim[0] + Ax && FMath::Abs(Dx * S + Dy * C) <= T.Prim[1] + Ay && Dz <= T.Prim[2] && Dz + W.H >= -T.Prim[2];
				const TPair<uint32, uint32> K(Tg, W.Ref);
				if (bIn == InTrigNow.Contains(K)) continue;
				if (bIn) InTrigNow.Add(K); else InTrigNow.Remove(K);
				if (!TrigBound.Contains(Tg)) { TrigBound.Add(Tg); FRecordScripts Sc; if (GameFiles::RefScripts(Game, T, Sc)) Quests->BindScripts(FPapObj{Tg, -1}, Sc.Scripts); }
				Quests->VM.Event(FPapObj{Tg, -1}, bIn ? TEXT("OnTriggerEnter") : TEXT("OnTriggerLeave"), {FPapVal::Of(FPapObj{W.Ref, -1})});
				UE_LOG(LogDovahWorld, Display, TEXT("quests: %08X %s trigger %08X (%s)"), W.Ref, bIn ? TEXT("enters") : TEXT("leaves"), Tg, *Game.Records.FindRef(T.Base).Edid);
			}
		}
	}
	static double QuestShot = 0; static int32 Shots = 0;                             // knob DK_QUEST_SHOTS=<s>: a picture every s seconds while a quest runs (Saved\Screenshots\quest_NNN.png)
	if (const float Every = Knob(TEXT("DK_QUEST_SHOTS"), 0); Every > 0 && FPlatformTime::Seconds() > QuestShot)
	{ if (QuestShot > 0) FScreenshotRequest::RequestScreenshot(FPaths::ProjectSavedDir() / TEXT("Screenshots") / FString::Printf(TEXT("quest_%03d.png"), Shots++), true, false); QuestShot = FPlatformTime::Seconds() + Every; }
	static double QuestNote = 0;
	if (FPlatformTime::Seconds() > QuestNote)
	{
		QuestNote = FPlatformTime::Seconds() + 5;
		for (; QuestTraced < Quests->Trace.Num(); ++QuestTraced) UE_LOG(LogDovahWorld, Display, TEXT("quest: %s"), *Quests->Trace[QuestTraced]);
		TArray<FString> Miss; for (const TPair<FString, int32>& M : Quests->VM.Missing) Miss.Add(FString::Printf(TEXT("%s x%d"), *M.Key, M.Value));
		if (Quests->Trace.Num() >= Quests->TraceMax) { Quests->Trace.Reset(); QuestTraced = 0; }   // keep tracing (the log has the old ones)
		for (const TPair<uint32, uint32>& T : Tether)
		{
			FPoser* H = PoserOf(T.Value); const UStaticMeshComponent* C = Moveable.FindRef(T.Key);
			FString Playing_; if (H) for (const FHkBehavior::FClip& Pc : H->Playing) {
				const int32* Ix = H->Beh ? H->Beh->ClipIndex.Find(Pc.Path) : nullptr; const FHkAnimData::FMotion* Mm = H->Beh && H->Mo ? H->Mo->MotionFor(H->Beh->NodeName(Pc.Node), Ix ? *Ix : -1) : nullptr;
				Playing_ += FString::Printf(TEXT(" %s w %.2f t %.2f (id %d, motion %s)"), *FPaths::GetBaseFilename(Pc.Path), Pc.Weight, Pc.Time, Ix ? *Ix : -1, Mm ? *FString::Printf(TEXT("%.0f units in %.2f s"), Mm->MoveAt(Mm->Dur).Size(), Mm->Dur) : TEXT("none"));
			}
			UE_LOG(LogDovahWorld, Display, TEXT("quests: cart %08X (%s) horse %08X: %s, package %s %s, at %s; route %d/%d, moving %d, root motion data %d, clips:%s"), T.Key, C ? *(C->GetComponentLocation().ToCompactString() + TEXT(" turn ") + C->GetComponentRotation().ToCompactString()) : TEXT("not drawn"), T.Value,
				H ? TEXT("drawn") : TEXT("not drawn"), H && H->Mind ? *Game.Packages.FindRef(H->Mind->Pack).Edid : TEXT("-"), H && H->Mind ? *H->Mind->Proc : TEXT("no mind"), H && H->Lead ? *H->Lead->GetComponentLocation().ToCompactString() : TEXT("-"),
				H && H->Mind ? H->Mind->Next : -1, H && H->Mind ? H->Mind->Route.Num() : -1, H && H->Mind ? H->Mind->bMoving : -1, H && H->Mo ? 1 : 0, *Playing_);
			if (const FCartFloat* F = FloatingCarts.Find(T.Key))
			{
				FString Parts; for (int32 b : F->Order) { const auto& P = F->Parts[b]; if (P.Radius > 0) Parts += FString::Printf(TEXT(" wheel%d %.1fdeg"), b, FMath::RadiansToDegrees(P.Roll)); else if (P.Max > P.Min) Parts += FString::Printf(TEXT(" steer%d %.1fdeg"), b, FMath::RadiansToDegrees(P.Steer)); }
				UE_LOG(LogDovahWorld, Display, TEXT("cart articulation %08X:%s"), T.Key, *Parts);
			}
			static TMap<uint32, FVector> LastAt;                                  // check: the horse's nose points the way it walks? (dot > 0 = forwards)
			if (H && H->Lead && H->Lead->GetBoneIndex(TEXT("HorseFrontLip")) != INDEX_NONE)
			{
				const FVector Now = H->Lead->GetComponentLocation(), Nose = (H->Lead->GetBoneLocation(TEXT("HorseFrontLip")) - Now).GetSafeNormal2D();
				if (const FVector* Was = LastAt.Find(T.Value); Was && FVector::Dist2D(*Was, Now) > 10) UE_LOG(LogDovahWorld, Display, TEXT("quests: horse %08X nose . walk = %.2f"), T.Value, FVector::DotProduct(Nose, (Now - *Was).GetSafeNormal2D()));
				LastAt.Add(T.Value, Now);
			}
		}
		for (const TPair<uint32, FRide>& R : Rides)                                  // check: the seated body's pelvis vs its root (the idle clip's seat offset), in the cart's frame
			if (FPoser* P = R.Key == PlayerRef ? PlayerBody.Get() : PoserOf(R.Key); P && P->Lead && P->Lead->GetBoneIndex(TEXT("NPC Pelvis [Pelv]")) != INDEX_NONE)
				if (const UStaticMeshComponent* V = Moveable.FindRef(R.Value.Vehicle))
				{
					const FVector Pv = P->Lead->GetBoneLocation(TEXT("NPC Pelvis [Pelv]")), Ro = P->Lead->GetComponentLocation();
					UE_LOG(LogDovahWorld, Display, TEXT("quests: rider %08X on %08X: pelvis - root %s cm; root in the cart's frame %s cm; pelvis in the cart's frame %s cm"), R.Key, R.Value.Vehicle,
						*(Pv - Ro).ToCompactString(), *V->GetComponentTransform().InverseTransformPosition(Ro).ToCompactString(), *V->GetComponentTransform().InverseTransformPosition(Pv).ToCompactString());				}
		for (const TPair<uint32, uint32>& Mt : MountOf)                              // check: the rider's pelvis vs the horse's saddle bone
			if (FPoser* Rr = PoserOf(Mt.Key); Rr && Rr->Lead) if (FPoser* H = PoserOf(Mt.Value); H && H->Lead && H->Lead->GetBoneIndex(TEXT("SaddleBone")) != INDEX_NONE)
			{
				FString Cl; for (const FHkBehavior::FClip& Pc : H->Playing) Cl += FString::Printf(TEXT(" %s %.2f t %.2f [%s]"), *FPaths::GetBaseFilename(Pc.Path), Pc.Weight, Pc.Time, H->Beh ? *H->Beh->ClipBinds(H->Run, Pc.Path) : TEXT(""));
				{ static TSet<uint32> Tr; if (H->Beh && H->Mind && H->Mind->bMoving && !Tr.Contains(Mt.Value)) { Tr.Add(Mt.Value); UE_LOG(LogDovahWorld, Display, TEXT("quests: horse %08X graph: %s"), Mt.Value, *H->Beh->Trace(H->Run, TEXT("moveStart")).Left(3000)); } }
				UE_LOG(LogDovahWorld, Display, TEXT("quests: rider %08X on horse %08X: pelvis - saddle %s cm, horse package %s, moving %d, at %s, route %d/%d, speed %.0f, turn %.0f, bAnimationDriven horse %.0f rider %.0f, clips:%s"), Mt.Key, Mt.Value,
					*(Rr->Lead->GetBoneLocation(TEXT("NPC Pelvis [Pelv]")) - H->Lead->GetBoneLocation(TEXT("SaddleBone"))).ToCompactString(), H->Mind ? *Game.Packages.FindRef(H->Mind->Pack).Edid : TEXT("-"), H->Mind ? H->Mind->bMoving : -1,
					*H->Lead->GetComponentLocation().ToCompactString(), H->Mind ? H->Mind->Next : -1, H->Mind ? H->Mind->Route.Num() : -1, H->Mind ? H->Mind->Speed : 0.f, H->Mind ? H->Mind->TurnRate : 0.f, H->Beh ? H->Beh->GetVar(H->Run, TEXT("bAnimationDriven"), -1) : -2.f, Rr->Beh ? Rr->Beh->GetVar(Rr->Run, TEXT("bAnimationDriven"), -1) : -2.f, *Cl);
			}
		UE_LOG(LogDovahWorld, Display, TEXT("quests: %d threads, %lld instructions; not run: %s"), Quests->VM.Threads(), Quests->VM.Ran, *FString::Join(Miss, TEXT(", ")));
	}
}
