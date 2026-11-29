// DumpRefsCommandlet.cpp: Main. Reads the options, loads the lab, hands over to the check files listed in DumpRefsParts.h.
#include "DumpRefsCommandlet.h"
#include "DumpRefsParts.h"

DEFINE_LOG_CATEGORY(LogDumpRefs);

static int32 DumpRefsMain(const FString& Params);
int32 CheckUe5Settings(); // Settings.cpp: isolated persistence / live renderer checks, no game or editor window
int32 CheckPlayerProfile(const FString& Data); // PlayerChecks.cpp: source asset + Blueprint bridge checks, no gameplay run
int32 UDumpRefsCommandlet::Main(const FString& Params)   // every run ends with one line: seconds + peak private RAM; over DK_MEM_MAX=<GB> = FAIL (exit 1)
{
	const double T0 = FPlatformTime::Seconds();
	const int32 R = DumpRefsMain(Params);
	const double Peak = FPlatformMemory::GetStats().PeakUsedVirtual / 1073741824.0;   // Windows: peak private bytes (PeakPagefileUsage)
	const FString Cap = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_MEM_MAX"));
	const bool bOver = !Cap.IsEmpty() && Peak > FCString::Atof(*Cap);
	UE_LOG(LogDumpRefs, Display, TEXT("run end: %.1f s, peak private RAM %.1f GB%s"), FPlatformTime::Seconds() - T0, Peak, bOver ? TEXT(" FAIL over DK_MEM_MAX") : TEXT(""));
	return bOver ? 1 : R;
}

static int32 DumpRefsMain(const FString& Params)
{
	if (FParse::Param(*Params, TEXT("SettingsCheck"))) return CheckUe5Settings();
	FString Error, Lab, Data, Out;
	if (FParse::Value(*Params, TEXT("PlayerCheck="), Data)) return CheckPlayerProfile(Data);
	if (!GameXform::Check(Error)) { UE_LOG(LogDumpRefs, Error, TEXT("transform check failed: %s"), *Error); return 1; }
	UE_LOG(LogDumpRefs, Display, TEXT("transform check ok"));
#if WITH_EDITOR
	if (FParse::Param(*Params, TEXT("Looks")))
	{
		if (!DovahLooks::Build(FParse::Param(*Params, TEXT("Remake")), Error)) { UE_LOG(LogDumpRefs, Error, TEXT("%s"), *Error); return 1; }
		UE_LOG(LogDumpRefs, Display, TEXT("looks saved to /Game/DovahKin/Looks"));
		return 0;
	}
#endif

	if (FParse::Value(*Params, TEXT("Bsa="), Data) && FParse::Value(*Params, TEXT("Out="), Out))
	{
		int32 Every = 997;
		FParse::Value(*Params, TEXT("Every="), Every);
		FString Only; FParse::Value(*Params, TEXT("Only="), Only);
		return DumpArchives(Data, Out, FMath::Max(1, Every), FParse::Param(*Params, TEXT("All")), Only.ToLower());
	}
	if (FParse::Value(*Params, TEXT("Scripts="), Data) && FParse::Value(*Params, TEXT("Out="), Out)) return DumpScripts(Data, Out);
	if (FString Nm; FParse::Value(*Params, TEXT("NifPic="), Data) && FParse::Value(*Params, TEXT("Names="), Nm, false)) return TestNifPic(Data, Nm);   // -NifPic=<Data> -Names=a.nif,b.nif: models drawn side by side
	if (FParse::Value(*Params, TEXT("Swf="), Data)) { FString Menu, Call; FParse::Value(*Params, TEXT("Menu="), Menu); FParse::Value(*Params, TEXT("Call="), Call, false); FString Keys, Values; FParse::Value(*Params, TEXT("Keys="), Keys, false); FParse::Value(*Params, TEXT("Values="), Values, false); FString L; return TestSwf(Data, FParse::Value(*Params, TEXT("Lab="), L) ? GameFiles::LoadOrder(FPaths::Combine(L, TEXT("plugins.txt"))) : TArray<FString>(), FParse::Param(*Params, TEXT("Show")), Menu.ToLower(), Call, Keys, Values); }   // -Menu=startmenu: that menu's code, picture, game calls
	if (FParse::Value(*Params, TEXT("Compare="), Data)) return TestCompare(Data);
	if (FParse::Value(*Params, TEXT("Repeat="), Data)) { float Move = 200; FParse::Value(*Params, TEXT("Move="), Move); return TestRepeat(Data, Move); }
#if WITH_EDITOR
	if (FString Names; FParse::Value(*Params, TEXT("Graph="), Names, false))   // -Graph=<script,...> [-Fn=a,b]: a made Blueprint's function graphs, node by node (to read against the script's dump)
	{
		FString Fns; FParse::Value(*Params, TEXT("Fn="), Fns, false);
		TArray<FString> Ns, Fs; Names.ParseIntoArray(Ns, TEXT(",")); Fns.ParseIntoArray(Fs, TEXT(","));
		for (const FString& N : Ns)
		{
			const FString Path = N.Contains(TEXT("/")) ? N : TEXT("/Game/DovahKin/Scripts/") + N;   // a name, or a full path (-PapSelfTest's /Game/DovahKin/ScriptTests/dkTest...)
			UBlueprint* BP = LoadObject<UBlueprint>(nullptr, *FString::Printf(TEXT("%s.%s"), *Path, *FPaths::GetBaseFilename(Path)));
			if (!BP) { UE_LOG(LogDumpRefs, Error, TEXT("graph: no Blueprint %s"), *N); continue; }
			UE_LOG(LogDumpRefs, Display, TEXT("graph %s: parent %s, %d functions, %d event graphs"), *N, *GetNameSafe(BP->ParentClass), BP->FunctionGraphs.Num(), BP->UbergraphPages.Num());
			TArray<UEdGraph*> Graphs(BP->FunctionGraphs); Graphs.Append(BP->UbergraphPages);   // the event graphs too (the maker puts Custom Events there)
			for (UEdGraph* G : Graphs)
			{
				if (Fs.Num() && !Fs.ContainsByPredicate([&](const FString& F) { return G->GetName().Equals(F, ESearchCase::IgnoreCase); })) continue;
				TArray<UEdGraphNode*> Nodes = G->Nodes; Nodes.StableSort([](const UEdGraphNode& A, const UEdGraphNode& B) { return A.NodePosX != B.NodePosX ? A.NodePosX < B.NodePosX : A.NodePosY < B.NodePosY; });
				auto Id = [&](const UEdGraphNode* X) { return FString::Printf(TEXT("n%d"), Nodes.IndexOfByKey(X)); };
				UE_LOG(LogDumpRefs, Display, TEXT("  function %s: %d nodes"), *G->GetName(), Nodes.Num());
				for (UEdGraphNode* Nd : Nodes)
				{
					FString Pins;
					for (UEdGraphPin* P : Nd->Pins)
					{
						if (P->Direction == EGPD_Output && P->PinType.PinCategory == TEXT("exec")) for (UEdGraphPin* L : P->LinkedTo) Pins += FString::Printf(TEXT(" %s->%s"), *P->PinName.ToString(), *Id(L->GetOwningNode()));
						if (P->Direction == EGPD_Input && P->PinType.PinCategory != TEXT("exec"))
						{
							if (P->LinkedTo.Num()) Pins += FString::Printf(TEXT(" %s<-%s.%s"), *P->PinName.ToString(), *Id(P->LinkedTo[0]->GetOwningNode()), *P->LinkedTo[0]->PinName.ToString());
							else if (!P->DefaultValue.IsEmpty()) Pins += FString::Printf(TEXT(" %s=%s"), *P->PinName.ToString(), *P->DefaultValue);
						}
					}
					UE_LOG(LogDumpRefs, Display, TEXT("    %s %s:%s"), *Id(Nd), *Nd->GetNodeTitle(ENodeTitleType::ListView).ToString().Replace(TEXT("\n"), TEXT(" ")), *Pins);
				}
			}
		}
		return 0;
	}
	if (FString Make; FParse::Value(*Params, TEXT("Scripts="), Data) && FParse::Value(*Params, TEXT("Make="), Make, false))   // scripts -> Blueprints in /Game/DovahKin/Scripts (DumpRefsScripts.cpp MakeScripts)
	{ FString Order = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_LOAD_ORDER")); FParse::Value(*Params, TEXT("Order="), Order); return MakeScripts(Data, Order, Make); }
#endif
	if (FParse::Value(*Params, TEXT("Hkx="), Data)) return TestHavok(Data);
	if (FParse::Value(*Params, TEXT("Xwm="), Data)) { FString Nm; FParse::Value(*Params, TEXT("Name="), Nm); return TestXwma(Data, Nm.ToLower()); }
	if (FString Name, Ex; FParse::Value(*Params, TEXT("Extract="), Data) && FParse::Value(*Params, TEXT("Name="), Name) && FParse::Value(*Params, TEXT("Out="), Ex))   // one file out of one archive (to read a format)
	{ FBsa A; TArray<uint8> B; const bool bOpen = A.Open(Data); Name = Name.ToLower().Replace(TEXT("/"), TEXT("\\")); if (!A.Names.Contains(Name)) for (const FString& Nm : A.Names) if (Nm.EndsWith(FPaths::GetCleanFilename(Name))) { UE_LOG(LogDumpRefs, Display, TEXT("  in archive: %s"), *Nm); Name = Nm; } const bool bOk = bOpen && A.Read(Name, B) && FFileHelper::SaveArrayToFile(B, *Ex); UE_LOG(LogDumpRefs, Display, TEXT("extract %s: %s, %d bytes"), *Name, bOk ? TEXT("ok") : TEXT("FAILED"), B.Num()); return bOk ? 0 : 1; }   // a full name picks that file, a bare name the last match
	if (!FParse::Value(*Params, TEXT("Lab="), Lab)) { UE_LOG(LogDumpRefs, Error, TEXT("give -Lab=<folder> or -Bsa=<Data> -Out=<folder>")); return 1; }

	const TArray<FString> Order = GameFiles::LoadOrder(FPaths::Combine(Lab, TEXT("plugins.txt")));
	const double T0 = FPlatformTime::Seconds();
	FGameData G;
	G.bCountFields = FParse::Param(*Params, TEXT("Fields"));
	if (!G.Load(FPaths::Combine(Lab, TEXT("data")), Order, Error)) { UE_LOG(LogDumpRefs, Error, TEXT("%s"), *Error); return 1; }
	UE_LOG(LogDumpRefs, Display, TEXT("%d plugins: %d records, %d placed objects in %.1f s (%s)"), G.Plugins.Num(),G.Records.Num(), G.Refs.Num(), FPlatformTime::Seconds() - T0, *FString::Join(G.Plugins, TEXT(", ")));
	if (G.bCountFields)   // -Fields: field census, "FIELD <record> <subrecord> <count>" in <Lab>\v5\fields.txt (the gap list joins it with xEdit's names)
	{
		G.FieldCount.KeySort([](const FString& A, const FString& B) { return A < B; });
		TArray<FString> Rows; for (const TPair<FString, int64>& F : G.FieldCount) Rows.Add(FString::Printf(TEXT("FIELD %s %lld"), *F.Key, F.Value));
		FFileHelper::SaveStringArrayToFile(Rows, *FPaths::Combine(Lab, TEXT("v5"), TEXT("fields.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		UE_LOG(LogDumpRefs, Display, TEXT("fields: %d record/subrecord kinds -> v5\\fields.txt"), Rows.Num());
		return 0;
	}
	{
		TMap<FString, int32> BySig; int64 RawBytes = 0;
		for (const TPair<uint32, FRecordInfo>& R : G.Records) { ++BySig.FindOrAdd(R.Value.Sig); RawBytes += R.Value.Raw.Num(); }
		UE_LOG(LogDumpRefs, Display, TEXT("record data kept: %.0f MB; QUST %d, SCEN %d, DIAL %d, INFO %d, FACT %d, LCTN %d, kinds %d"), RawBytes / 1048576.0,
			BySig.FindRef(TEXT("QUST")), BySig.FindRef(TEXT("SCEN")), BySig.FindRef(TEXT("DIAL")), BySig.FindRef(TEXT("INFO")), BySig.FindRef(TEXT("FACT")), BySig.FindRef(TEXT("LCTN")), BySig.Num());
	}
	if (FString Id; FParse::Value(*Params, TEXT("Uses="), Id))                   // which records hold this FormID (load-order hex) in their data: -Uses=00031730
	{
		const uint32 Want = FParse::HexNumber(*Id); int32 Hits = 0;
		for (const TPair<uint32, FRecordInfo>& R : G.Records)
		{
			const TArray<uint8>& B = R.Value.Raw; FString Where;
			GameFiles::ForSub(B, [&](const FString& S, const uint8* P, int32 L)
			{
				for (int32 o = 0; o + 4 <= L; ++o) { uint32 V; FMemory::Memcpy(&V, P + o, 4); if (V == Want || G.Global(R.Value.Plugin, V) == Want) { Where += FString::Printf(TEXT(" %s+%d"), *S, o); break; } }
			});
			if (!Where.IsEmpty() && Hits++ < 200) UE_LOG(LogDumpRefs, Display, TEXT("uses %08X: %s %08X %s (%s):%s"), Want, *R.Value.Sig, R.Key, *R.Value.Edid, *G.Plugins[FMath::Max(0, R.Value.Plugin)], *Where);
		}
		UE_LOG(LogDumpRefs, Display, TEXT("uses %08X: %d records"), Want, Hits);
		if (const FRef* Me = G.Refs.Find(Want)) UE_LOG(LogDumpRefs, Display, TEXT("ref %08X at %.0f %.0f %.0f rot %.3f prim %u %.0f %.0f %.0f: flags %X, enable parent %08X (flags %u), on at a new game: %d, horse %08X, links:%s"), Want, Me->Pos[0], Me->Pos[1], Me->Pos[2], Me->Rot[2], Me->PrimType, Me->Prim[0], Me->Prim[1], Me->Prim[2], Me->Flags, Me->Parent, Me->ParentFlags, GameFiles::StartsOn(G, *Me), Me->Horse, *FString::JoinBy(Me->Links, TEXT(""), [](const TPair<uint32, uint32>& L) { return FString::Printf(TEXT(" %08X(keyword %08X)"), L.Value, L.Key); }));
		for (const TPair<uint32, FRef>& R : G.Refs) if (R.Value.Parent == Want) UE_LOG(LogDumpRefs, Display, TEXT("ref %08X has enable parent %08X (flags %u)"), R.Key, Want, R.Value.ParentFlags);
		for (const TPair<uint32, FRef>& R : G.Refs)                               // refs whose scripts hold it in a property (trigger boxes setting a quest's stages)
		{
			FRecordScripts S; if (!GameFiles::RefScripts(G, R.Value, S)) continue;
			bool bHit = false; FString Txt;
			for (const FScriptRef& Sc : S.Scripts)
			{
				Txt += TEXT(" ") + Sc.Name + TEXT("(");
				for (const FScriptProp& P : Sc.Props) for (const FScriptProp::FValue& V : P.Values) { bHit |= V.Form == Want; Txt += FString::Printf(TEXT(" %s=%s"), *P.Name, V.Form ? *FString::Printf(TEXT("%08X"), V.Form) : P.Type == 2 ? *V.S : P.Type == 4 ? *FString::SanitizeFloat(V.F) : *FString::FromInt(V.I)); }
				Txt += TEXT(" )");
			}
			if (bHit) UE_LOG(LogDumpRefs, Display, TEXT("ref %08X (base %s, prim type %u size %.0f %.0f %.0f) scripts:%s"), R.Key, *G.Records.FindRef(R.Value.Base).Edid, R.Value.PrimType, R.Value.Prim[0], R.Value.Prim[1], R.Value.Prim[2], *Txt);
		}
		return 0;
	}
	if (FString Names; FParse::Value(*Params, TEXT("Gmst="), Names, false))      // game settings' values from the files: -Gmst=fName,fName
	{
		TArray<FString> Want; Names.ParseIntoArray(Want, TEXT(","));
		for (const FString& N : Want)
		{
			const FRecordInfo* R = nullptr; for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Sig == TEXT("GMST") && It.Value.Edid == N) R = &It.Value;
			FActorRec D; if (R) GameFiles::ActorRec(*R, D);
			UE_LOG(LogDumpRefs, Display, TEXT("gmst %s = %s"), *N, R ? *FString::SanitizeFloat(D.Value) : TEXT("not found"));
		}
		return 0;
	}
	if (FParse::Value(*Params, TEXT("Models="), Data))
	{
		FString Show; FParse::Value(*Params, TEXT("Show="), Show);
		return TestModels(G, Data, FPaths::Combine(Lab, TEXT("v5")), Show.ToLower(), FParse::Param(*Params, TEXT("Lod")), FParse::Param(*Params, TEXT("MatSpots")));
	}

	if (FString Np; FParse::Value(*Params, TEXT("NavPath="), Np, false))          // -NavPath=x,y,z,x,y,z (game units, Tamriel): the triangle under each end and the path between
	{
		TArray<FString> V; Np.ParseIntoArray(V, TEXT(","));
		if (V.Num() != 6) { UE_LOG(LogDumpRefs, Error, TEXT("-NavPath needs 6 numbers")); return 1; }
		const FVector3f A(FCString::Atof(*V[0]), FCString::Atof(*V[1]), FCString::Atof(*V[2])), B(FCString::Atof(*V[3]), FCString::Atof(*V[4]), FCString::Atof(*V[5]));
		FNavGraph Nav; Nav.Build(G);
		for (const FVector3f& P : {A, B}) { uint32 M = 0; int32 T = -1; const bool bOn = Nav.Locate(0x3C, P, M, T); UE_LOG(LogDumpRefs, Display, TEXT("navpath: %s on navmesh %s (mesh %08X tri %d, centre %s)"), *P.ToString(), bOn ? TEXT("yes") : TEXT("NO"), M, T, bOn ? *Nav.Centre(M, T).ToString() : TEXT("-")); }
		TArray<FVector3f> Pts; int32 Vis = 0; const bool bOk = Nav.Path(0x3C, A, B, Pts, &Vis);
		UE_LOG(LogDumpRefs, Display, TEXT("navpath: %s, %d points, %d triangles looked at"), bOk ? TEXT("found") : TEXT("NOT found"), Pts.Num(), Vis);
		return 0;
	}
	if (FString Pn; FParse::Value(*Params, TEXT("Pack="), Pn, false))             // packages by editor ID (a,b): conditions, procedures, inputs (to read a quest's AI)
	{
		TArray<FString> Want; Pn.ParseIntoArray(Want, TEXT(","));
		for (const TPair<uint32, FPackage>& It : G.Packages)
		{
			if (!Want.ContainsByPredicate([&](const FString& W) { return It.Value.Edid.Contains(W); })) continue;
			const FPackage& K = It.Value; FString Cs, Pr, In;
			for (const FCondition& C : K.Conds) Cs += FString::Printf(TEXT(" [func %d op %02x p1 %08X p2 %u run %u value %g]"), C.Func, C.Op, C.P1, C.RawP2, C.RunOn, C.Value);
			for (const FPackage::FBranch& B : K.Tree) Pr += TEXT(" ") + B.Type + TEXT(":") + B.Proc;
			for (const FPackage::FInput& I : K.Inputs) In += FString::Printf(TEXT(" %s%s kind %d id %08X n %d;"), *I.Type, I.bLoc ? TEXT("(loc)") : I.bTarget ? TEXT("(target)") : TEXT(""), I.Kind, I.Id, I.Num);
			UE_LOG(LogDumpRefs, Display, TEXT("pack %08X %s flags %08X speed %u template %08X conds:%s | tree:%s | inputs:%s"), It.Key, *K.Edid, K.Flags, K.Speed, K.Template, *Cs, *Pr, *In);
		}
		return 0;
	}
	if (FParse::Param(*Params, TEXT("StartMap"))) return TestStartMap(G, Lab);   // start menu map: roads, water, buildings
	if (FParse::Param(*Params, TEXT("Grass"))) return TestGrass(G, Lab);
	if (FParse::Param(*Params, TEXT("Lighting"))) return TestLighting(G, Lab);
	if (FParse::Param(*Params, TEXT("Sounds"))) return TestSounds(G, Lab);
	if (FParse::Param(*Params, TEXT("Weather"))) return TestWeather(G, Lab);
	if (FParse::Param(*Params, TEXT("Flow"))) { FParse::Value(*Params, TEXT("Archives="), Data); return TestFlow(G, Data); }   // -Flow -Archives=<Data>
	if (FParse::Param(*Params, TEXT("Navmesh"))) return TestNavmesh(G, Lab);
	if (FParse::Param(*Params, TEXT("Packages"))) return TestPackages(G, Lab);
	if (FParse::Param(*Params, TEXT("Quests"))) return TestQuests(G, Lab);   // quest / scene / topic / line readers vs xEdit (quests.txt)
	if (FString Qn; FParse::Value(*Params, TEXT("QuestRun="), Qn)) { FParse::Value(*Params, TEXT("Archives="), Data); float Secs = 60; FParse::Value(*Params, TEXT("Seconds="), Secs); return TestQuestRun(G, Lab, Data, Qn, Secs, FParse::Param(*Params, TEXT("Both")) ? 2 : FParse::Param(*Params, TEXT("Blueprints")) ? 1 : 0); }   // dry run: aliases, stages, engine calls
	if (FParse::Param(*Params, TEXT("Natives")) && FParse::Value(*Params, TEXT("Scripts="), Data)) return TestNatives(G, Lab, Data, FParse::Param(*Params, TEXT("Write")));   // the native / event / state / condition census -> <lab>/v5/natives.txt
	if (FString Sn; FParse::Value(*Params, TEXT("ScriptRun="), Sn)) { FString Ev, Pr; FParse::Value(*Params, TEXT("Archives="), Data); FParse::Value(*Params, TEXT("Events="), Ev, false); FParse::Value(*Params, TEXT("Props="), Pr, false); float Gap = 2; FParse::Value(*Params, TEXT("Gap="), Gap); return TestScriptRun(G, Lab, Data, Sn, Ev, Pr, Gap, FParse::Param(*Params, TEXT("Both"))); }   // one script, fake events: its states + engine calls
	if (FParse::Param(*Params, TEXT("PapSelfTest"))) { FParse::Value(*Params, TEXT("Archives="), Data); return TestPapSelf(G, Lab, Data); }   // made-up scripts, VM vs Blueprints (cases an earlier audit found)
	if (FParse::Param(*Params, TEXT("Made"))) return TestMade(G);
	if (FParse::Param(*Params, TEXT("Enable"))) return TestEnable(G);
	if (FParse::Param(*Params, TEXT("Extras"))) return TestExtras(G);
	if (FParse::Param(*Params, TEXT("Actors"))) { FParse::Value(*Params, TEXT("Archives="), Data); return TestActors(G, Lab, Data); }
	if (FString Rg; FParse::Value(*Params, TEXT("Ragdoll="), Rg)) { FParse::Value(*Params, TEXT("Archives="), Data); return TestRagdoll(Data, Rg.ToLower()); }   // -Ragdoll=<skeleton.hkx path in the archives> -Archives=<Data>
	if (FString Cls; FParse::Value(*Params, TEXT("HkClass="), Cls, false))         // -HkClass=a,b -Archives=<Data>: the exe's Havok layout of these classes (members with parents', enums): names only
	{
		FParse::Value(*Params, TEXT("Archives="), Data);
		FHkClasses Hk; FString E;
		if (!Hk.FromExe(FPaths::Combine(FPaths::GetPath(Data), TEXT("SkyrimSE.exe")), E)) { UE_LOG(LogDumpRefs, Error, TEXT("exe layouts: %s"), *E); return 1; }
		TArray<FString> Names; Cls.ParseIntoArray(Names, TEXT(","));
		for (const FString& N : Names)
		{
			const FHkClass* K = Hk.Classes.Find(N);
			UE_LOG(LogDumpRefs, Display, TEXT("class %s: %s"), *N, K ? *FString::Printf(TEXT("parent %s, size %d"), *K->Parent, K->Size) : TEXT("NOT IN THE EXE"));
			for (const FHkMember* M : Hk.All(N)) UE_LOG(LogDumpRefs, Display, TEXT("  %s @%u type %s/%s class %s enum %s"), *M->Name, M->Offset, *Hk.TypeNames.FindRef(M->Type), *Hk.TypeNames.FindRef(M->Sub), *M->Class, *M->Enum);
			for (FString P = N; const FHkClass* Q = Hk.Classes.Find(P); P = Q->Parent)
				for (const TPair<FString, TMap<int32, FString>>& En : Q->Enums) { TArray<FString> V; for (const TPair<int32, FString>& I : En.Value) V.Add(FString::Printf(TEXT("%d %s"), I.Key, *I.Value)); UE_LOG(LogDumpRefs, Display, TEXT("  enum %s: %s"), *En.Key, *FString::Join(V, TEXT(", "))); }
		}
		return 0;
	}
	if (FParse::Param(*Params, TEXT("Behaviors"))) { FParse::Value(*Params, TEXT("Archives="), Data); return TestBehaviors(G, Data); }
	if (FParse::Param(*Params, TEXT("World"))) { FParse::Value(*Params, TEXT("Archives="), Data); return TestWorld(G, Lab, Data); }

	TArray<FString> Ext, Int;
	const double R2D = 180.0 / PI;
	for (const TPair<uint32, FRef>& It : G.Refs)
	{
		const FRef& R = It.Value;
		const FRecordInfo* Base = G.Records.Find(R.Base);
		const FRecordInfo* Cell = G.Records.Find(R.Cell);
		if ((R.Flags & 0x20) || !Base || Base->Model.IsEmpty() || !Cell) continue;   // deleted / no model, as export_playable.pas
		FString Ws;
		if (Cell->World) { const FRecordInfo* W = G.Records.Find(Cell->World); Ws = W ? W->Edid : FString(); }
		else Ws = Cell->Edid;
		if (Ws.IsEmpty()) continue;
		const double Deg[3] = {R.Rot[0] * R2D, R.Rot[1] * R2D, R.Rot[2] * R2D};
		double Loc[3], Rot[3];
		GameXform::ToUE(R.Pos, Deg, Loc, Rot);
		const FString Line = FString::Printf(
			TEXT("{\"form\":\"%08X\",\"base\":\"%s\",\"sig\":\"%s\",\"model\":\"%s\",\"ws\":\"%s\",\"pos\":[%.6f,%.6f,%.6f],\"rot\":[%.4f,%.4f,%.4f],\"scale\":%.6f,")
			TEXT("\"disabled\":%d,\"persistent\":%d,\"vwd\":%d,\"door\":\"%s\",\"ue_loc\":[%.3f,%.3f,%.3f],\"ue_rot\":[%.4f,%.4f,%.4f]}"),
			R.FileForm, *Base->Edid, *Base->Sig, *Base->Model.Replace(TEXT("\\"), TEXT("/")), *Ws, R.Pos[0], R.Pos[1], R.Pos[2], Deg[0], Deg[1], Deg[2], R.Scale,
			(R.Flags >> 11) & 1, (R.Flags >> 10) & 1, (R.Flags >> 15) & 1, R.Door ? *FString::Printf(TEXT("%08X"), R.Door) : TEXT(""),
			Loc[0], Loc[1], Loc[2], Rot[0], Rot[1], Rot[2]);
		(Cell->World ? Ext : Int).Add(Line);
	}
	const FString Dir = FPaths::Combine(Lab, TEXT("v5"));
	const auto Utf8 = FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM;
	FFileHelper::SaveStringArrayToFile(Ext, *FPaths::Combine(Dir, TEXT("refs_ext.jsonl")), Utf8);
	FFileHelper::SaveStringArrayToFile(Int, *FPaths::Combine(Dir, TEXT("refs_int.jsonl")), Utf8);
	UE_LOG(LogDumpRefs, Display, TEXT("wrote %d outside + %d inside objects to %s"), Ext.Num(), Int.Num(), *Dir);
	return 0;
}
