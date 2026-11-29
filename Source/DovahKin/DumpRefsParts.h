// DumpRefsParts.h: shared by the DumpRefs check files (one commandlet, split by what it checks; read the file of the check you work on):
//   DumpRefsCommandlet.cpp  Main: reads the options, loads the lab, hands over (also -Uses, -Gmst, -Pack, -NavPath, -Graph, -Make, -Extract, -HkClass)
//   DumpRefsFiles.cpp       the game's files read whole: archives (-Bsa= -Out=), models (-Models), menus (-Swf, -Keys=ue5: the UE5 SETTINGS row), Havok (-Hkx), xWMA (-Xwm), pictures (-Compare, -Repeat, -NifPic), start map
//   DumpRefsWorld.cpp       -World -Lighting -Flow -Weather -Sounds -Grass against xEdit's exports
//   DumpRefsActors.cpp      -Actors -Ragdoll -Behaviors -Navmesh -Extras -Enable -Packages
//   DumpRefsScripts.cpp     -Quests, -Natives census, -ScriptRun / -QuestRun (VM vs Blueprints), -PapSelfTest (made-up scripts, both ways), -Made
//   Files that -Bsa= -Out= or -Extract unpack are the player's game content: keep them out of git.
#pragma once
#include "GameFiles.h"
#include "NifFile.h"
#include "PexFile.h"
#include "DovahScriptHost.h"
#include "DovahWorld.h"   // UDovahScript (a script run as its Blueprint: its state)
#include "SwfFile.h"
#include "ImageUtils.h"
#include "DDSFile.h"
#include "HavokFile.h"
#include "DovahLooks.h"
#include "Async/ParallelFor.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#if WITH_EDITOR
#include "Engine/Blueprint.h"   // -Graph: read a made Blueprint
#include "EdGraph/EdGraph.h"
#endif

DECLARE_LOG_CATEGORY_EXTERN(LogDumpRefs, Display, All);

int32 DumpArchives(const FString& Data, const FString& Out, int32 Every, bool bAll, const FString& Only = FString());
int32 DumpScripts(const FString& Data, const FString& Out);
int32 TestModels(const FGameData& G, const FString& Data, const FString& OutDir, const FString& Show, bool bLod, bool bSpots = false);
int32 TestStartMap(const FGameData& G, const FString& Lab);
int32 TestNifPic(const FString& Data, const FString& Names);
void Ue5MenuTick(FSwfPlayer& M, int32 Do); bool Ue5MenuAsk(const FString& Name, TArray<TArray<TPair<FString, FSwfPlayer::FArg>>>& Rows);   // the pause menu's UE5 SETTINGS row (DovahHud.cpp; -Keys=ue5)
int32 TestSwf(const FString& Data, const TArray<FString>& Plugins, bool bShow, const FString& Menu, const FString& Call, const FString& Keys, const FString& Values);
int32 TestHavok(const FString& Data);
int32 TestRepeat(const FString& Dir, float Move);
int32 TestCompare(const FString& Dir);
int32 TestXwma(const FString& Data, const FString& Name);   // -Xwm=<Data>: xWMA music / voice decode check (DumpRefsFiles.cpp)
int32 TestMade(FGameData& G);   // -Made: made potions read back (DumpRefsScripts.cpp)
bool DecodeXwma(const TArray<uint8>& B, int32& Rate, int32& Channels, TArray<uint8>& Pcm, FString& Why);   // DovahFx.cpp
int32 TestWorld(const FGameData& G, const FString& Lab, const FString& Data);
int32 TestLighting(const FGameData& G, const FString& Lab);
int32 TestFlow(const FGameData& G, const FString& Data);
int32 TestWeather(const FGameData& G, const FString& Lab);
int32 TestSounds(const FGameData& G, const FString& Lab);
int32 TestGrass(const FGameData& G, const FString& Lab);
int32 TestActors(const FGameData& G, const FString& Lab, const FString& Data);
int32 TestRagdoll(const FString& Data, const FString& Path);
int32 TestBehaviors(const FGameData& G, const FString& Data);
int32 TestNavmesh(const FGameData& G, const FString& Lab);
int32 TestExtras(const FGameData& G);
int32 TestEnable(const FGameData& G);
int32 TestPackages(const FGameData& G, const FString& Lab);
int32 TestQuests(const FGameData& G, const FString& Lab);
int32 TestNatives(const FGameData& G, const FString& Lab, const FString& Data, bool bWrite);
int32 TestScriptRun(const FGameData& G, const FString& Lab, const FString& Data, const FString& Script, const FString& Events, const FString& Props, float Gap, bool bBoth);
int32 TestQuestRun(const FGameData& G, const FString& Lab, const FString& Data, const FString& Edid, float Seconds, int32 Mode);
int32 TestPapSelf(const FGameData& G, const FString& Lab, const FString& Data);
#if WITH_EDITOR
int32 MakeScripts(const FString& Data, const FString& OrderFile, const FString& Make);   // -Scripts=<Data> -Make=<a,b | all | stale> [-Order=<plugins.txt>]
#endif
