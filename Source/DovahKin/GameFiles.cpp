#include "GameFiles.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Misc/Compression.h"
#include "Misc/ScopeLock.h"
#include "Compression/lz4.h"

using namespace GameFilesRead;

// LZ4 frame format (lz4 docs "LZ4 Frame Format Description"): Unreal ships only the block functions.
static bool Lz4Frame(const uint8* S, int64 N, uint8* D, int64 Cap)
{
	if (N < 7 || U32(S) != 0x184D2204) return false;
	const uint8 Flg = S[4];
	const bool bIndep = Flg & 0x20, bBlockSum = Flg & 0x10;
	int64 P = 6 + ((Flg & 0x08) ? 8 : 0) + ((Flg & 0x01) ? 4 : 0) + 1;    // magic, FLG, BD, [content size], [dict id], HC
	int64 O = 0;
	while (P + 4 <= N)
	{
		uint32 B = U32(S + P); P += 4;
		if (B == 0) return O == Cap;                    // end mark
		const bool bRaw = B & 0x80000000; B &= 0x7FFFFFFF;
		if (P + B > N) return false;
		if (bRaw)
		{
			if (O + B > Cap) return false;
			FMemory::Memcpy(D + O, S + P, B); O += B;
		}
		else
		{
			const int64 Dict = bIndep ? 0 : FMath::Min<int64>(O, 65536);  // linked blocks may copy from the last 64 KB
			const int R = LZ4_decompress_safe_usingDict((const char*)S + P, (char*)D + O, B, Cap - O, (const char*)D + O - Dict, Dict);
			if (R < 0) return false;
			O += R;
		}
		P += B + (bBlockSum ? 4 : 0);
	}
	return false;
}

bool FBsa::Open(const FString& InPath)
{
	Path = InPath;
	TUniquePtr<IFileHandle> H(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path));
	uint8 Hd[36];
	if (!H || !H->Read(Hd, 36) || FMemory::Memcmp(Hd, "BSA\0", 4) != 0) return false;
	Version = U32(Hd + 4);
	Flags = U32(Hd + 12);
	if (Version != 104 && Version != 105) return false;
	const uint32 Folders = U32(Hd + 16), Count = U32(Hd + 20), FolderNames = U32(Hd + 24), FileNames = U32(Hd + 28);
	const int32 RecSize = Version == 105 ? 24 : 16;
	const bool bDirNames = Flags & 1;
	const int64 Size = int64(Folders) * RecSize + (bDirNames ? FolderNames + Folders : 0) + int64(Count) * 16 + FileNames;
	TArray<uint8> B; B.SetNumUninitialized(Size);
	if (!H->Read(B.GetData(), Size)) return false;

	const uint8* NameBlock = B.GetData() + Size - FileNames;
	int64 P = int64(Folders) * RecSize, N = 0;
	for (uint32 F = 0; F < Folders; ++F)
	{
		const uint32 InFolder = U32(B.GetData() + F * RecSize + 8);
		FString Dir;
		if (bDirNames) { const uint8 L = B[P]; Dir = ZStr(B.GetData() + P + 1, L); P += 1 + L; }
		for (uint32 I = 0; I < InFolder; ++I, P += 16)
		{
			const uint32 RawSize = U32(B.GetData() + P + 8);
			FEntry E;
			E.Size = RawSize & 0x3FFFFFFF;
			E.Offset = U32(B.GetData() + P + 12);
			E.bCompressed = ((Flags & 4) != 0) != ((RawSize & 0x40000000) != 0);
			const FString File = ZStr(NameBlock + N, FileNames - N);
			N += File.Len() + 1;
			const FString Full = (Dir.IsEmpty() ? File : Dir + TEXT("\\") + File).ToLower();
			Names.Add(Full);
			Files.Add(Full, E);
		}
	}
	return true;
}

bool FBsa::OpenFolder(const FString& Data)
{
	Path = Data; bFolder = true;
	FString Root = Data; FPaths::NormalizeDirectoryName(Root); Root += TEXT("/");
	TArray<FString> All; IFileManager::Get().FindFilesRecursive(All, *Data, TEXT("*"), true, false);
	for (FString F : All)
	{
		FPaths::NormalizeFilename(F);
		if (!F.StartsWith(Root)) continue;
		F = F.RightChop(Root.Len());
		if (!F.Contains(TEXT("/"))) continue;                       // files in Data itself (plugins, archives) are not loose files
		F = F.ToLower().Replace(TEXT("/"), TEXT("\\"));
		Names.Add(F); Files.Add(F);
	}
	return true;
}

bool FBsa::Read(const FString& Name, TArray<uint8>& Out) const
{
	if (bFolder) return Files.Contains(Name.ToLower()) && FFileHelper::LoadFileToArray(Out, *FPaths::Combine(Path, Name));
	const FEntry* E = Files.Find(Name.ToLower());
	if (!E) return false;
	TUniquePtr<IFileHandle> H(FPlatformFileManager::Get().GetPlatformFile().OpenRead(*Path));
	TArray<uint8> B; B.SetNumUninitialized(E->Size);
	if (!H || !H->Seek(E->Offset) || !H->Read(B.GetData(), E->Size)) return false;
	int64 P = (Flags & 0x100) ? 1 + B[0] : 0;            // embedded full name (bstring) before the data
	if (!E->bCompressed)
	{
		Out = TArray<uint8>(B.GetData() + P, E->Size - P);
		return true;
	}
	const uint32 Orig = U32(B.GetData() + P); P += 4;
	Out.SetNumUninitialized(Orig);
	if (Version == 105) return Lz4Frame(B.GetData() + P, E->Size - P, Out.GetData(), Orig);
	return FCompression::UncompressMemory(NAME_Zlib, Out.GetData(), Orig, B.GetData() + P, E->Size - P);
}

namespace
{
	struct FPlugin { FString Name; TArray<FString> Masters; bool bLight = false, bLocalized = false; int32 Index = 0; };

	const TSet<FString> ActorSigs = {TEXT("NPC_"), TEXT("LVLN"), TEXT("RACE"), TEXT("ARMO"), TEXT("ARMA"), TEXT("OTFT"), TEXT("LVLI"), TEXT("LVSP"), TEXT("GLOB"), TEXT("MOVT"), TEXT("GMST"), TEXT("WEAP"), TEXT("FSTS"), TEXT("FSTP"), TEXT("IPDS"), TEXT("IPCT"), TEXT("MATT"), TEXT("SPEL"), TEXT("MGEF"), TEXT("PROJ"), TEXT("MISC"), TEXT("ARMO"), TEXT("ALCH"), TEXT("INGR"), TEXT("BOOK"), TEXT("AMMO"), TEXT("KEYM"), TEXT("SLGM"), TEXT("SCRL"), TEXT("AVIF"), TEXT("RELA"), TEXT("WTHR"), TEXT("CLMT"), TEXT("REGN"), TEXT("WATR"), TEXT("SPGD"), TEXT("IMGS"), TEXT("IDLM"), TEXT("IDLE"), TEXT("FLST")};

	// Where an actor record's subrecord holds FormIDs (byte offsets), to make them load-order FormIDs (UESP layouts).
	TArray<int32> IdsAt(const FString& Sig, const FString& S, int32 L)
	{
		TArray<int32> O;
		if (L < 4) return O;
		if (Sig == TEXT("NPC_") && (S == TEXT("RNAM") || S == TEXT("WNAM") || S == TEXT("DOFT") || S == TEXT("TPLT") || S == TEXT("PKID") || S == TEXT("DPLT") || S == TEXT("SNAM") || S == TEXT("CNTO") || S == TEXT("SPOR") || S == TEXT("OCOR") || S == TEXT("GWOR") || S == TEXT("ECOR"))) O.Add(0);
		else if (Sig == TEXT("NPC_") && S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) O.Add(o);
		else if (Sig == TEXT("RACE") && (S == TEXT("WNAM") || S == TEXT("RNAM") || S.EndsWith(TEXT("MV")))) O.Add(0);
		else if (Sig == TEXT("ARMO") && S == TEXT("MODL")) O.Add(0);
		else if (Sig == TEXT("ARMA") && (S == TEXT("RNAM") || S == TEXT("MODL"))) O.Add(0);
		else if (Sig == TEXT("OTFT") && S == TEXT("INAM")) for (int32 o = 0; o + 4 <= L; o += 4) O.Add(o);
		else if ((Sig == TEXT("LVLN") || Sig == TEXT("LVLI")) && S == TEXT("LVLG")) O.Add(0);
		else if (Sig == TEXT("WEAP") && (S == TEXT("WNAM") || S == TEXT("NAM9") || S == TEXT("NAM8") || S == TEXT("TNAM") || S == TEXT("INAM"))) O.Add(0);
		else if ((Sig == TEXT("ARMA") && S == TEXT("SNDD")) || (Sig == TEXT("FSTP") && S == TEXT("DATA")) || (Sig == TEXT("IPCT") && (S == TEXT("SNAM") || S == TEXT("NAM1"))) || (Sig == TEXT("MATT") && S == TEXT("PNAM"))) O.Add(0);
		else if (Sig == TEXT("FSTS") && S == TEXT("DATA")) for (int32 o = 0; o + 4 <= L; o += 4) O.Add(o);
		else if ((Sig == TEXT("NPC_") || Sig == TEXT("RACE")) && S == TEXT("SPLO")) O.Add(0);
		else if (GameFiles::IsItem(Sig) && (S == TEXT("YNAM") || S == TEXT("ZNAM"))) O.Add(0);
		else if (Sig == TEXT("AMMO") && S == TEXT("DATA") && L >= 4) O.Add(0);
		else if (Sig == TEXT("RELA") && S == TEXT("DATA") && L >= 16) { O.Add(0); O.Add(4); O.Add(12); }
		else if (Sig == TEXT("SPEL") && (S == TEXT("EFID") || S == TEXT("ETYP"))) O.Add(0);
		else if ((Sig == TEXT("INGR") || Sig == TEXT("ALCH") || Sig == TEXT("SCRL")) && S == TEXT("EFID")) O.Add(0);
		else if ((Sig == TEXT("WEAP") || Sig == TEXT("ARMO")) && S == TEXT("EITM")) O.Add(0);
		else if (Sig == TEXT("SLGM") && S == TEXT("NAM0")) O.Add(0);
		else if (Sig == TEXT("NPC_") && (S == TEXT("CNAM") || S == TEXT("CRIF") || S == TEXT("INAM"))) O.Add(0);
		else if (Sig == TEXT("NPC_") && (S == TEXT("CSDI") || S == TEXT("CSCR"))) O.Add(0);   // sound type sound (SNDR), audio template (NPC_)
		else if ((GameFiles::IsItem(Sig) || Sig == TEXT("RACE")) && S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) O.Add(o);
		else if (Sig == TEXT("SPEL") && S == TEXT("SPIT") && L >= 36) O.Add(32);
		else if (Sig == TEXT("MGEF") && S == TEXT("DATA") && L >= 104) for (int32 o : {8, 24, 32, 36, 72, 76, 92, 96, 100}) O.Add(o);
		else if (Sig == TEXT("MGEF") && S == TEXT("SNDD")) for (int32 o = 4; o + 4 <= L; o += 8) O.Add(o);
		else if (Sig == TEXT("PROJ") && S == TEXT("DATA") && L >= 92) for (int32 o : {16, 20, 36, 40, 56, 60, 64, 84, 88}) O.Add(o);
		else if (Sig == TEXT("IPDS") && S == TEXT("PNAM") && L >= 8) { O.Add(0); O.Add(4); }
		else if ((Sig == TEXT("LVLN") || Sig == TEXT("LVLI") || Sig == TEXT("LVSP")) && S == TEXT("LVLO") && L >= 8) O.Add(4);
		else if (Sig == TEXT("WTHR") && (S == TEXT("MNAM") || S == TEXT("NNAM") || S == TEXT("TNAM") || S == TEXT("SNAM"))) O.Add(0);
		else if (Sig == TEXT("WTHR") && (S == TEXT("IMSP") || S == TEXT("HNAM"))) for (int32 o = 0; o + 4 <= L; o += 4) O.Add(o);
		else if ((Sig == TEXT("CLMT") && S == TEXT("WLST")) || (Sig == TEXT("REGN") && S == TEXT("RDWT"))) for (int32 o = 0; o + 12 <= L; o += 12) { O.Add(o); O.Add(o + 8); }   // weather, chance, global
		else if (Sig == TEXT("REGN") && (S == TEXT("WNAM") || S == TEXT("RDMO"))) O.Add(0);   // world; music (MUSC)
		else if (Sig == TEXT("REGN") && S == TEXT("RDSA")) for (int32 o = 0; o + 12 <= L; o += 12) O.Add(o);   // sound, flags, chance (xEdit wbRegionSounds)
		else if (Sig == TEXT("WATR") && (S == TEXT("SNAM") || S == TEXT("INAM") || S == TEXT("TNAM"))) O.Add(0);
		else if (Sig == TEXT("IDLM") && S == TEXT("IDLA")) for (int32 o = 0; o + 4 <= L; o += 4) O.Add(o);   // its idles
		else if (Sig == TEXT("FLST") && S == TEXT("LNAM")) O.Add(0);
		return O;
	}

	struct FLoader
	{
		FGameData& G;
		TArray<FPlugin>& Plugins;
		TMap<FString, int32> ByName;         // lower-case name -> Plugins index
		const FPlugin* Cur = nullptr;

		uint32 Global(uint32 Id) const { return G.Global(int32(Cur - Plugins.GetData()), Id); }   // file-relative FormID -> load-order FormID

		void Record(const FString& Sig, uint32 Flags, uint32 Id, const uint8* D, int64 N, uint32 World, uint32 Cell)
		{
			TArray<uint8> Unz;
			if (Flags & 0x00040000)          // compressed: uint32 size + zlib
			{
				if (N < 4) return;
				Unz.SetNumUninitialized(U32(D));
				if (!FCompression::UncompressMemory(NAME_Zlib, Unz.GetData(), Unz.Num(), D + 4, N - 4)) return;
				D = Unz.GetData(); N = Unz.Num();
			}
			const uint32 Form = Global(Id);
			if (G.bCountFields) ForSub(D, N, [&](const FString& S, const uint8*, int32) { G.FieldCount.FindOrAdd(Sig + TEXT(" ") + S)++; });
			if (Sig == TEXT("REFR") || Sig == TEXT("ACHR") || Sig == TEXT("PHZD"))     // ACHR = placed actor, PHZD = placed hazard (NAME = HAZD), same fields
			{
				FRef R;
				R.FileForm = Id; R.Form = Form; R.Cell = Cell; R.Flags = Flags; R.Plugin = int32(Cur - Plugins.GetData());
				ForSub(D, N, [&](const FString& S, const uint8* P, int32 L)
				{
					if (S == TEXT("NAME") && L >= 4) R.Base = Global(U32(P));
					else if (S == TEXT("XSCL") && L >= 4) R.Scale = F32(P);
					else if (S == TEXT("XRDS") && L >= 4) R.Radius = F32(P);
					else if (S == TEXT("XEMI") && L >= 4) R.Emit = Global(U32(P));
					else if (S == TEXT("XPRM") && L >= 32) { for (int i = 0; i < 3; ++i) R.Prim[i] = F32(P + 4 * i); R.PrimType = U32(P + 28); }   // primitive: bounds, type (4 on sound markers = a line along X; DumpRefs -Sounds)
					else if (S == TEXT("DATA") && L >= 24) for (int i = 0; i < 3; ++i) { R.Pos[i] = F32(P + 4 * i); R.Rot[i] = F32(P + 12 + 4 * i); }
					else if (S == TEXT("XESP") && L >= 8) { R.Parent = Global(U32(P)); R.ParentFlags = U32(P + 4); }
					else if (S == TEXT("XTEL") && L >= 16) { R.Door = Global(U32(P)); for (int i = 0; i < 3; ++i) R.DoorPos[i] = F32(P + 4 + 4 * i); if (L >= 28) for (int i = 0; i < 3; ++i) R.DoorRot[i] = F32(P + 16 + 4 * i); }
					else if (S == TEXT("XTEL") && L >= 4) R.Door = Global(U32(P));
					else if (S == TEXT("XLOC") && L >= 8) { R.bLocked = true; R.LockLevel = P[0]; R.LockKey = Global(U32(P + 4)); if (L >= 9) R.LockFlags = P[8]; }
					else if (S == TEXT("XLKR") && L >= 8) R.Links.Add({Global(U32(P)), Global(U32(P + 4))});
					else if (S == TEXT("XLKR") && L >= 4) R.Links.Add({0u, Global(U32(P))});
					else if (S == TEXT("XLRT")) for (int32 o = 0; o + 4 <= L; o += 4) R.RefTypes.Add(Global(U32(P + o)));   // location ref types (LCRT): quest aliases find it by them
					else if (S == TEXT("XOWN") && L >= 4) R.Owner = Global(U32(P));
					else if (S == TEXT("XRNK") && L >= 4) R.OwnerRank = int32(U32(P));
					else if (S == TEXT("VMAD")) R.Vmad = TArray<uint8>(P, L);
					else if (S == TEXT("XHOR") && L >= 4) R.Horse = Global(U32(P));
					// layout follows xEdit's REFR definitions in wbDefinitionsTES5.pas (TES5Edit, MPL-2.0), written fresh, no xEdit file copied; checked against the game's files
					else if (S == TEXT("XLIG") && L >= 16) { for (int i = 0; i < 4; ++i) R.Lig[i] = F32(P + 4 * i); R.bLig = true; }
					else if (S == TEXT("XAPD") && L >= 1) R.bParentActivateOnly = P[0] != 0;
					else if (S == TEXT("XCNT") && L >= 4) R.Count = int32(U32(P));   // item count on a placed item
					else if (S == TEXT("XWCU") && L >= 16) for (int32 o = 0; o + 16 <= L; o += 16) R.Wcu.Add(FVector4f(F32(P + o), F32(P + o + 4), F32(P + o + 8), F32(P + o + 12)));   // unproven layout (OpenSky)
					else if (S == TEXT("XAPR") && L >= 8) R.ActivateParents.Add({Global(U32(P)), F32(P + 4)});
					else if (S == TEXT("XPRD") && L >= 4) R.Patrol.AddDefaulted_GetRef().Idle = F32(P);
					else if (S == TEXT("XPPA") && R.Patrol.Num()) R.Patrol.Last().bScript = true;
					else if (S == TEXT("INAM") && L >= 4 && R.Patrol.Num()) R.Patrol.Last().IdleAnim = Global(U32(P));
					else if (S == TEXT("PDTO") && L >= 8 && R.Patrol.Num()) { R.Patrol.Last().TopicType = U32(P); R.Patrol.Last().Topic = U32(P) == 0 ? Global(U32(P + 4)) : U32(P + 4); }
					else if (S == TEXT("XTNM") && L >= 4) R.TeleportMsg = Global(U32(P));
					else if (S == TEXT("XLRL") && L >= 4) R.LocRef = Global(U32(P));
					else if (S == TEXT("XEZN") && L >= 4) R.Zone = Global(U32(P));
					else if (S == TEXT("XLCM") && L >= 4) R.LevelMod = int32(U32(P));
					else if (S == TEXT("ONAM")) R.bOpenByDefault = true;   // REFR ONAM "Open by Default" (xEdit REFR, empty marker): the door starts open
					else if (S == TEXT("XMRK")) R.bMapMarker = true;   // map marker: FNAM flags, FULL name, TNAM type follow (UESP REFR; unproven)
					else if (R.bMapMarker && S == TEXT("FNAM") && L >= 1) R.MapFlags = P[0];
					else if (R.bMapMarker && S == TEXT("FULL")) R.MapName = TArray<uint8>(P, L);
					else if (R.bMapMarker && S == TEXT("TNAM") && L >= 1) R.MapType = P[0];
				});
				G.Refs.Add(Form, R);
				return;
			}
			if (Sig == TEXT("NAVM"))
			{
				if (Flags & 0x20) { G.Navmesh.Remove(Form); return; }    // deleted by a later plugin
				FNavmesh M; M.Cell = Cell; bool bOk = false;
				ForSub(D, N, [&](const FString& S, const uint8* P, int32 L)
				{
					if (S != TEXT("NVNM")) return;
					int64 o = 0;
					auto Need = [&](int64 B) { return o + B <= L; };
					if (!Need(16)) return;
					M.Version = U32(P); M.World = Global(U32(P + 8)); o = 12;            // version, CRC "PathingCell", parent worldspace
					if (U32(P + 8)) { M.Grid.Y = int16(U16(P + o)); M.Grid.X = int16(U16(P + o + 2)); }
					else M.Cell = Global(U32(P + o));                                    // interior: parent cell
					o += 4;
					auto Count = [&](int32 Size) { if (!Need(4)) return -1; const int32 C = int32(U32(P + o)); o += 4; return C >= 0 && Need(int64(C) * Size) ? C : -1; };
					int32 C = Count(12); if (C < 0) return;
					for (int32 i = 0; i < C; ++i, o += 12) M.Verts.Add(FVector3f(F32(P + o), F32(P + o + 4), F32(P + o + 8)));
					C = Count(16); if (C < 0) return;
					for (int32 i = 0; i < C; ++i, o += 16)
					{
						FNavmesh::FTri& T = M.Tris.AddDefaulted_GetRef();
						for (int k = 0; k < 3; ++k) { T.V[k] = U16(P + o + 2 * k); T.E[k] = int16(U16(P + o + 6 + 2 * k)); }
						T.Flags = U16(P + o + 12); T.Cover = U16(P + o + 14);
					}
					C = Count(10); if (C < 0) return;
					for (int32 i = 0; i < C; ++i, o += 10) M.Links.Add({U32(P + o), Global(U32(P + o + 4)), U16(P + o + 8)});
					C = Count(10); if (C < 0) return;
					for (int32 i = 0; i < C; ++i, o += 10) M.Doors.Add({U16(P + o), U32(P + o + 2), Global(U32(P + o + 6))});
					M.GridBytes = int32(L - o);
					bOk = true;
				});
				if (bOk) G.Navmesh.Add(Form, MoveTemp(M)); else ++G.NavmeshBad;
				return;
			}
			if (Sig == TEXT("PACK")) Pack(Form, D, N);
			if (Sig == TEXT("SOUN") || Sig == TEXT("SNDR") || Sig == TEXT("SNCT") || Sig == TEXT("SOPM")) Sound(Form, Sig, D, N);
			if (Sig == TEXT("WRLD"))                                                 // RNAM large refs, joined over every plugin's copy (each lists only its own; OpenSky world-records.md:
				ForSub(D, N, [&](const FString& S, const uint8* P, int32 L)          // int16 Y, int16 X, uint32 count, then per ref FormID + int16 Y, X; unproven: not checked vs xEdit)
				{
					if (S != TEXT("RNAM")) return;
					for (int32 o = 0; o + 8 <= L; )
					{
						const int32 Count = int32(U32(P + o + 4)); o += 8;
						for (int32 k = 0; k < Count && o + 8 <= L; ++k, o += 8) if (const uint32 Ref = Global(U32(P + o))) G.LargeRefs.Add(Ref);
					}
				});
			TArray<uint8> Raw;
			const bool bActor = ActorSigs.Contains(Sig);
			if (bActor || Sig == TEXT("LAND") || Sig == TEXT("LIGH") || Sig == TEXT("LTEX") || Sig == TEXT("TXST") || Sig == TEXT("CELL") || Sig == TEXT("WRLD") || Sig == TEXT("ADDN") || Sig == TEXT("GRAS") || Sig == TEXT("LGTM") || Sig == TEXT("LCTN"))   // LCTN: its parent (PNAM), for which hold a cell is in
			{
				Raw = TArray<uint8>(D, int32(N));
				ForSub(Raw.GetData(), Raw.Num(), [&](const FString& S, const uint8* P, int32 L)    // FormIDs kept: made load-order FormIDs here
				{
					if (L >= 4 && ((Sig == TEXT("LAND") && (S == TEXT("BTXT") || S == TEXT("ATXT"))) || (Sig == TEXT("LTEX") && (S == TEXT("TNAM") || S == TEXT("GNAM") || S == TEXT("MNAM"))) || (Sig == TEXT("CELL") && (S == TEXT("LTMP") || S == TEXT("XCWT") || S == TEXT("XCIM") || S == TEXT("XLCN"))) || (Sig == TEXT("LCTN") && S == TEXT("PNAM")) || (Sig == TEXT("WRLD") && (S == TEXT("CNAM") || S == TEXT("NAM2") || S == TEXT("WNAM") || S == TEXT("XEZN")))))
					{
						const uint32 V = Global(U32(P));
						FMemory::Memcpy(const_cast<uint8*>(P), &V, 4);
					}
					else if (L >= 4 && Sig == TEXT("CELL") && (S == TEXT("XCAS") || S == TEXT("XCMO") || S == TEXT("XCCM") || S == TEXT("XILL") || S == TEXT("XEZN"))) { const uint32 V = Global(U32(P)); FMemory::Memcpy(const_cast<uint8*>(P), &V, 4); }   // GameFiles::CellExtra
					else if (Sig == TEXT("CELL") && S == TEXT("XCLR")) for (int32 o = 0; o + 4 <= L; o += 4) { const uint32 V = Global(U32(P + o)); FMemory::Memcpy(const_cast<uint8*>(P + o), &V, 4); }   // the cell's regions
					else if (bActor) for (int32 o : IdsAt(Sig, S, L))
					{
						const uint32 V = Global(U32(P + o));
						FMemory::Memcpy(const_cast<uint8*>(P + o), &V, 4);
					}
				});
			}
			else Raw = TArray<uint8>(D, int32(N));   // every other record kept too (quests, dialogue, factions ...): its FormIDs stay file-relative, G.Global(I.Plugin, Id) makes them load-order
			if (Sig == TEXT("LAND")) { G.Land.Add(Cell, MoveTemp(Raw)); return; }
			FRecordInfo I;
			I.Raw = MoveTemp(Raw); I.Plugin = int32(Cur - Plugins.GetData());
			I.Sig = Sig; I.Flags = Flags; I.World = (Sig == TEXT("CELL") || Sig == TEXT("INFO")) ? World : 0;
			const bool bArmor = Sig == TEXT("ARMO");    // ARMO: MODL = armor addon FormIDs, MOD2 = male world model (UESP ARMO)
			const bool bNoModel = Sig == TEXT("ARMA");  // ARMA: MODL = additional races (FormIDs)
			ForSub(D, N, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("EDID")) I.Edid = ZStr(P, L);
				else if (S == TEXT("SNAM") && L >= 4 && (Sig == TEXT("MSTT") || Sig == TEXT("ACTI") || Sig == TEXT("LIGH"))) I.Sound = Global(U32(P));
				else if (!bNoModel && S == (bArmor ? TEXT("MOD2") : TEXT("MODL")) && I.Model.IsEmpty()) I.Model = ZStr(P, L);
			});
			if (Sig == TEXT("DOBJ")) if (const FRecordInfo* Old = G.Records.Find(Form)) MergeDobj(*Old, I);
			G.Records.Add(Form, MoveTemp(I));
		}

		// DOBJ over an earlier copy: merged per tag, the later plugin wins a tag both name (OpenSky music.md, sound-mix.md). The kept
		// old pairs are written as this plugin's file-relative FormIDs (consumers read them with Global(Plugin, Id)); a pair whose
		// plugin is not one of this plugin's masters cannot be written so and is dropped (ponytail: needs a load-order DOBJ store).
		// DNAM = u32 tag + FormID pairs (proven: xEdit DOBJ DNAM). Knob DK_DOBJ_MERGE=0: the winner only, the old way.
		void MergeDobj(const FRecordInfo& Old, FRecordInfo& I) const
		{
			static const bool bOn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_DOBJ_MERGE")) != TEXT("0");
			const int32 Me = int32(Cur - Plugins.GetData());
			if (!bOn || !G.Files.IsValidIndex(Me)) return;
			const FGameData::FFile& F = G.Files[Me];
			auto Local = [&](uint32 Id) -> uint32                                  // load-order FormID -> this plugin's file-relative one (0 = cannot)
			{
				for (int32 m = 0; m <= F.Masters.Num(); ++m)
				{
					const int32 Fi = m < F.Masters.Num() ? F.Masters[m] : Me;
					if (!G.Files.IsValidIndex(Fi)) continue;
					const FGameData::FFile& T = G.Files[Fi];
					if (T.bLight ? (Id >> 12) == (0xFE000u | uint32(T.Index)) : (Id >> 24) == uint32(T.Index)) return (uint32(m) << 24) | (Id & (T.bLight ? 0xFFFu : 0xFFFFFFu));
				}
				return 0;
			};
			TArray<uint8> Pairs; TSet<uint32> Tags;
			ForSub(I.Raw.GetData(), I.Raw.Num(), [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DNAM")) { Pairs.Append(P, L - L % 8); for (int32 o = 0; o + 8 <= L; o += 8) Tags.Add(U32(P + o)); } });
			ForSub(Old.Raw.GetData(), Old.Raw.Num(), [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("DNAM")) for (int32 o = 0; o + 8 <= L; o += 8)
					if (!Tags.Contains(U32(P + o))) if (const uint32 V = Local(G.Global(Old.Plugin, U32(P + o + 4)))) { Pairs.Append(P + o, 4); Pairs.Append(reinterpret_cast<const uint8*>(&V), 4); }
			});
			if (Pairs.Num() > 0xFFFF) return;
			TArray<uint8> Raw;                                                     // the record again, its DNAM replaced (or added at the end)
			bool bPut = false, bBig = false;
			auto PutDnam = [&] { Raw.Append(reinterpret_cast<const uint8*>("DNAM"), 4); const uint16 Sz = uint16(Pairs.Num()); Raw.Append(reinterpret_cast<const uint8*>(&Sz), 2); Raw.Append(Pairs); bPut = true; };
			ForSub(I.Raw.GetData(), I.Raw.Num(), [&](const FString& S, const uint8* P, int32 L)
			{
				if (L > 0xFFFF) bBig = true;                                       // an XXXX-sized field: not rebuilt
				if (S == TEXT("DNAM")) { if (!bPut) PutDnam(); return; }
				Raw.Append(P - 6, L + 6);
			});
			if (bBig) return;
			if (!bPut) PutDnam();
			I.Raw = MoveTemp(Raw);
		}

		FCondition Cond(const uint8* P) const   // CTDA, 32 bytes
		{
			FCondition C;
			C.Op = P[0]; C.Value = F32(P + 4); C.ValueId = (C.Op & 4) ? Global(U32(P + 4)) : 0; C.Func = U16(P + 8);
			C.RawP1 = U32(P + 12); C.RawP2 = U32(P + 16); C.P1 = Global(C.RawP1); C.P2 = Global(C.RawP2);
			C.RunOn = U32(P + 20); C.Ref = Global(U32(P + 24)); C.P3 = int32(U32(P + 28));
			return C;
		}

		// PACK: one subrecord name means different things by place: before PKCU (head), inputs, after XNAM (procedure
		// tree), after the tree's first UNAM (a template's input names), after POBA/POEA/POCA (begin/end/change events, not read).
		void Pack(uint32 Form, const uint8* D, int64 N)
		{
			FPackage K; int32 Part = 0;
			TArray<FCondition>* Conds = &K.Conds;
			ForSub(D, N, [&](const FString& S, const uint8* P, int32 L)
			{
				if (S == TEXT("POBA") || S == TEXT("POEA") || S == TEXT("POCA")) { Part = 4; return; }
				if (Part == 4) return;
				if (S == TEXT("EDID")) K.Edid = ZStr(P, L);
				else if (S == TEXT("CTDA") && L >= 32) Conds->Add(Cond(P));
				else if ((S == TEXT("CIS1") || S == TEXT("CIS2")) && Conds->Num()) (S == TEXT("CIS1") ? Conds->Last().S1 : Conds->Last().S2) = ZStr(P, L);
				else if (Part == 0)
				{
					if (S == TEXT("PKDT") && L >= 12) { K.Flags = U32(P); K.Type = P[4]; K.Interrupt = P[5]; K.Speed = P[6]; K.InterruptFlags = U16(P + 8); }
					else if (S == TEXT("PSDT") && L >= 12) { K.Month = int8(P[0]); K.Dow = int8(P[1]); K.Date = P[2]; K.Hour = int8(P[3]); K.Minute = int8(P[4]); K.Duration = int32(U32(P + 8)); }
					else if (S == TEXT("PKCU") && L >= 12) { K.InputCount = U32(P); K.Template = Global(U32(P + 4)); K.Version = U32(P + 8); Part = 1; }
				}
				else if (Part == 1)
				{
					if (S == TEXT("ANAM")) K.Inputs.AddDefaulted_GetRef().Type = ZStr(P, L);
					else if (S == TEXT("XNAM") && L >= 1) { K.Marker = P[0]; Part = 2; }
					else if (S == TEXT("UNAM") && L >= 1) K.Index.Add(int8(P[0]));
					else if (K.Inputs.Num() && S == TEXT("CNAM")) K.Inputs.Last().Value = TArray<uint8>(P, L);
					else if (K.Inputs.Num() && (S == TEXT("PLDT") || S == TEXT("PTDA")) && L >= 12)
					{
						FPackage::FInput& I = K.Inputs.Last();
						(S == TEXT("PLDT") ? I.bLoc : I.bTarget) = true;
						I.Kind = int32(U32(P)); I.Raw = U32(P + 4); I.Id = Global(I.Raw); I.Num = int32(U32(P + 8));
					}
				}
				else if (Part == 2)
				{
					if (S == TEXT("ANAM")) { K.Tree.AddDefaulted_GetRef().Type = ZStr(P, L); Conds = &K.Tree.Last().Conds; }
					else if (S == TEXT("UNAM") && L >= 1) { Part = 3; K.Names.AddDefaulted_GetRef().Index = int8(P[0]); }
					else if (K.Tree.IsEmpty()) {}
					else if (S == TEXT("CITC") && L >= 4) K.Tree.Last().CondCount = int32(U32(P));
					else if (S == TEXT("PRCB") && L >= 8) { K.Tree.Last().Children = int32(U32(P)); K.Tree.Last().RootFlags = U32(P + 4); K.Tree.Last().bRoot = true; }
					else if (S == TEXT("PNAM")) K.Tree.Last().Proc = ZStr(P, L);
					else if (S == TEXT("FNAM") && L >= 4) { K.Tree.Last().Flags = U32(P); K.Tree.Last().bFlags = true; }
					else if (S == TEXT("PKC2") && L >= 1) K.Tree.Last().Inputs.Add(P[0]);
				}
				else if (Part == 3)
				{
					if (S == TEXT("UNAM") && L >= 1) K.Names.AddDefaulted_GetRef().Index = int8(P[0]);
					else if (S == TEXT("BNAM") && K.Names.Num()) K.Names.Last().Name = ZStr(P, L);
					else if (S == TEXT("PNAM") && L >= 4 && K.Names.Num()) { K.Names.Last().Flags = U32(P); K.Names.Last().bFlags = true; }
				}
			});
			G.Packages.Add(Form, MoveTemp(K));
		}

		// SOUN / SNDR / SNCT / SOPM: the fields DovahKin plays by (UESP layouts, checked against xEdit by DumpRefs -Sounds).
		void Sound(uint32 Form, const FString& Sig, const uint8* D, int64 N)
		{
			FSound K; K.Sig = Sig;
			ForSub(D, N, [&](const FString& S, const uint8* P, int32 L)
			{
				if (Sig == TEXT("SOUN")) { if (S == TEXT("SDSC") && L >= 4) K.Descriptor = Global(U32(P)); }
				else if (Sig == TEXT("SNDR"))
				{
					if (S == TEXT("CNAM") && L >= 4) K.Type = U32(P);
					else if (S == TEXT("GNAM") && L >= 4) K.Category = Global(U32(P));
					else if (S == TEXT("SNAM") && L >= 4) K.Alternate = Global(U32(P));
					else if (S == TEXT("ONAM") && L >= 4) K.Output = Global(U32(P));
					else if (S == TEXT("ANAM")) K.Files.Add(ZStr(P, L));
					else if (S == TEXT("CTDA") && L >= 32) K.Conds.Add(Cond(P));
					else if (S == TEXT("LNAM") && L >= 4) { FMemory::Memcpy(K.Values, P, 4); K.bValues = true; }
					else if (S == TEXT("BNAM") && L >= 6) { K.FreqShift = int8(P[0]); K.FreqVariance = int8(P[1]); K.Priority = P[2]; K.DbVariance = P[3]; K.Attenuation = U16(P + 4); }
				}
				else if (Sig == TEXT("SNCT"))
				{
					if (S == TEXT("FNAM") && L >= 4) K.Flags = U32(P);
					else if (S == TEXT("PNAM") && L >= 4) K.Parent = Global(U32(P));
					else if (S == TEXT("VNAM") && L >= 2) K.Volume = U16(P);
					else if (S == TEXT("UNAM") && L >= 2) { K.MenuVolume = U16(P); K.bMenu = true; }
				}
				else if (S == TEXT("NAM1") && L >= 4) { K.OutFlags = P[0]; K.Reverb = P[3]; K.bNam1 = true; }   // SOPM
				else if (S == TEXT("MNAM") && L >= 4) K.OutType = U32(P);
				else if (S == TEXT("ANAM") && L >= 17) { K.MinDist = F32(P + 4); K.MaxDist = F32(P + 8); FMemory::Memcpy(K.Curve, P + 12, 5); K.bCurve = true; }
			});
			G.Sounds.Add(Form, MoveTemp(K));
		}

		template <typename F> static void ForSub(const uint8* D, int64 N, F&& Fn)
		{
			int64 P = 0; uint32 Big = 0;
			while (P + 6 <= N)
			{
				const FString S = Sig4(D + P);
				int64 L = U16(D + P + 4); P += 6;
				if (Big) { L = Big; Big = 0; }
				if (P + L > N) return;
				if (S == TEXT("XXXX") && L >= 4) Big = U32(D + P);   // size of the next subrecord
				else Fn(S, D + P, int32(L));
				P += L;
			}
		}

		void Walk(const uint8* D, int64 N, uint32 World, uint32 Cell)
		{
			int64 P = 0;
			while (P + 24 <= N)
			{
				const FString Sig = Sig4(D + P);
				const uint32 Size = U32(D + P + 4);
				if (Sig == TEXT("GRUP"))
				{
					if (Size < 24 || P + Size > N) return;
					const int32 Type = int32(U32(D + P + 12));
					const uint32 Label = U32(D + P + 8);
					uint32 W = World, C = Cell;
					if (Type == 1) W = Global(Label);                     // world children
					else if (Type == 7) W = Global(Label);                // topic children: the INFOs of this DIAL
					else if (Type == 6 || Type == 8 || Type == 9) C = Global(Label);   // cell children
					else if (Type == 2) W = 0;                            // interior cell block
					Walk(D + P + 24, Size - 24, W, C);
					P += Size;
				}
				else
				{
					if (P + 24 + Size > N) return;
					Record(Sig, U32(D + P + 8), U32(D + P + 12), D + P + 24, Size, World, Cell);
					P += 24 + Size;
				}
			}
		}
	};
}

void GameFiles::ForSub(const TArray<uint8>& Data, TFunctionRef<void(const FString& Sig, const uint8* P, int32 L)> Fn)
{
	FLoader::ForSub(Data.GetData(), Data.Num(), Fn);
}

bool GameFiles::Light(const FRecordInfo& R, FLight& Out)
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DATA") && L >= 16)
		{
			Out.Time = int32(U32(P)); Out.Radius = U32(P + 4); Out.Color = FColor(P[8], P[9], P[10], P[11]); Out.Flags = U32(P + 12); bData = true;
			float* F[7] = {&Out.Falloff, &Out.Fov, &Out.NearClip, &Out.FlickerPeriod, &Out.FlickerIntensity, &Out.FlickerMove, nullptr};
			for (int32 k = 0; F[k] && 16 + 4 * k + 4 <= L; ++k) *F[k] = F32(P + 16 + 4 * k);
			if (L >= 48) { Out.Value = U32(P + 40); Out.Weight = F32(P + 44); }
		}
		else if (S == TEXT("FNAM") && L >= 4) Out.Fade = F32(P);
	});
	return bData;
}

bool GameFiles::CellLight(const FRecordInfo& R, FCellLight& Out)
{
	const TCHAR* Want = R.Sig == TEXT("LGTM") ? TEXT("DATA") : TEXT("XCLL");
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("LTMP") && L >= 4) Out.Template = U32(P);
		if (S != Want || L < 40) return;                                    // shorter (older) LGTM DATA: the fields that fit, as xEdit reads it (64 / 72 bytes)
		auto C = [P, L](int32 o) { return o + 4 <= L ? FColor(P[o], P[o + 1], P[o + 2], P[o + 3]) : FColor(0, 0, 0, 0); };   // red, green, blue, unused
		auto F = [P, L](int32 o) { return o + 4 <= L ? F32(P + o) : 0.f; };
		Out.Ambient = C(0); Out.Directional = C(4); Out.FogNear = C(8);
		Out.FogNearDist = F(12); Out.FogFarDist = F(16); Out.RotXY = int32(U32(P + 20)); Out.RotZ = int32(U32(P + 24));
		Out.DirFade = F(28); Out.FogClip = F(32); Out.FogPower = F(36);
		for (int32 k = 0; k < 6; ++k) Out.Dalc[k] = C(40 + 4 * k);
		Out.Specular = C(64); Out.DalcScale = F(68); Out.FogFar = C(72); Out.FogMax = F(76); Out.FadeBegin = F(80); Out.FadeEnd = F(84);
		if (L >= 92) Out.Inherit = U32(P + 88);
		Out.Size = L;
	});
	return Out.Size > 0;
}

bool GameFiles::Land(const TArray<uint8>& Data, FLandCell& Out)
{
	FLandCell::FLayer* Last = nullptr;
	ForSub(Data, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("VHGT") && L >= 4 + 33 * 33)    // offset + deltas: column 0 runs north, the rest east; x 8 units (as the earlier Python version; seams checked)
		{
			Out.Height.SetNum(33 * 33);
			float Row = F32(P);
			const int8* D = reinterpret_cast<const int8*>(P + 4);
			for (int y = 0; y < 33; ++y)
			{
				Row += D[y * 33]; float V = Row; Out.Height[y * 33] = V * 8;
				for (int x = 1; x < 33; ++x) { V += D[y * 33 + x]; Out.Height[y * 33 + x] = V * 8; }
			}
		}
		else if (S == TEXT("VCLR") && L >= 33 * 33 * 3) { Out.Color.SetNum(33 * 33); for (int i = 0; i < 33 * 33; ++i) Out.Color[i] = FColor(P[i * 3], P[i * 3 + 1], P[i * 3 + 2]); }
		else if (S == TEXT("VNML") && L >= 33 * 33 * 3) { Out.Normal.SetNum(33 * 33); for (int i = 0; i < 33 * 33; ++i) Out.Normal[i] = FVector3f(int8(P[i * 3]), int8(P[i * 3 + 1]), int8(P[i * 3 + 2])) / 127.f; }   // UESP LAND VNML; OpenSky terrain.md
		else if (S == TEXT("BTXT") && L >= 8 && P[4] < 4) Out.Base[P[4]] = U32(P);
		else if (S == TEXT("ATXT") && L >= 8 && P[4] < 4)
		{
			Last = &Out.Layers.AddDefaulted_GetRef();
			Last->Tex = U32(P); Last->Quad = P[4]; Last->Layer = int16(U16(P + 6));
			Last->Opacity.SetNumZeroed(17 * 17);
		}
		else if (S == TEXT("VTXT") && Last)    // uint16 position (row * 17 + column), uint16 unused, float opacity
			for (int32 o = 0; o + 8 <= L; o += 8) if (U16(P + o) < 289) Last->Opacity[U16(P + o)] = F32(P + o + 4);
	});
	Out.Layers.StableSort([](const FLandCell::FLayer& A, const FLandCell::FLayer& B) { return A.Quad != B.Quad ? A.Quad < B.Quad : A.Layer < B.Layer; });
	return Out.Height.Num() == 33 * 33;
}

bool GameFiles::Cell(const FRecordInfo& C, FIntPoint& Grid, uint32& Flags, float& Water)
{
	bool bGrid = false; Flags = 0; Water = FLT_MAX;
	ForSub(C.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("XCLC") && L >= 8) { Grid = FIntPoint(int32(U32(P)), int32(U32(P + 4))); bGrid = true; }
		else if (S == TEXT("DATA") && L >= 1) Flags = L >= 2 ? U16(P) : P[0];
		else if (S == TEXT("XCLW") && L >= 4) Water = F32(P);
	});
	return bGrid;
}

uint8 GameFiles::LandHide(const FRecordInfo& C)    // XCLC byte 8 Land Flags: 0x1..0x8 hide quad 1..4 (xEdit wbLandFlags; quad order on the ground unproven)
{
	uint8 F = 0;
	ForSub(C.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XCLC") && L >= 9) F = P[8] & 0xF; });
	return F;
}

FString GameFiles::Texture(const FGameData& G, uint32 Ltex, int32 Slot)
{
	const FRecordInfo* L = G.Records.Find(Ltex);
	uint32 Set = 0;
	if (L) ForSub(L->Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == TEXT("TNAM") && N >= 4) Set = U32(P); });
	const FRecordInfo* T = Set ? G.Records.Find(Set) : nullptr;
	FString Out;
	const FString Want = FString::Printf(TEXT("TX%02d"), Slot);
	if (T) ForSub(T->Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == Want) Out = ZStr(P, N); });
	return Out;
}

TArray<uint32> GameFiles::Grasses(const FRecordInfo& Ltex)
{
	TArray<uint32> Out;
	ForSub(Ltex.Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == TEXT("GNAM") && N >= 4) Out.Add(U32(P)); });
	return Out;
}

bool GameFiles::Grass(const FRecordInfo& R, FGrass& Out)    // GRAS DATA, 32 bytes (UESP GRAS; checked against xEdit by DumpRefs -Grass)
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S != TEXT("DATA") || L < 29) return;
		Out.Density = P[0]; Out.MinSlope = P[1]; Out.MaxSlope = P[2]; Out.FromWater = U16(P + 4); Out.WaterType = U32(P + 8);
		Out.PosRange = F32(P + 12); Out.HeightRange = F32(P + 16); Out.ColorRange = F32(P + 20); Out.WavePeriod = F32(P + 24); Out.Flags = P[28];
		bData = true;
	});
	Out.Model = R.Model;
	return bData;
}

bool GameFiles::IsItem(const FString& Sig)
{
	static const TSet<FString> Items = {TEXT("MISC"), TEXT("ARMO"), TEXT("ALCH"), TEXT("INGR"), TEXT("BOOK"), TEXT("AMMO"), TEXT("KEYM"), TEXT("SLGM"), TEXT("SCRL"), TEXT("WEAP")};
	return Items.Contains(Sig);
}

bool GameFiles::Item(const FRecordInfo& R, FItem& Out)                         // DATA layouts per type (UESP): value + weight; ALCH: weight in DATA, value in ENIT
{
	if (!IsItem(R.Sig)) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("YNAM") && L >= 4) Out.Pickup = U32(P);
		else if (S == TEXT("ZNAM") && L >= 4) Out.Putdown = U32(P);
		else if (S == TEXT("ENIT") && R.Sig == TEXT("ALCH") && L >= 4) Out.Value = U32(P);
		else if (S == TEXT("DNAM") && R.Sig == TEXT("ARMO") && L >= 4) Out.Armor = int32(U32(P)) / 100.f;
		else if (S != TEXT("DATA")) return;
		else if (R.Sig == TEXT("ALCH") && L >= 4) Out.Weight = F32(P);
		else if (R.Sig == TEXT("BOOK") && L >= 16) { Out.Value = U32(P + 8); Out.Weight = F32(P + 12); }
		else if (R.Sig == TEXT("AMMO") && L >= 20) { Out.Projectile = U32(P); Out.Damage = F32(P + 8); Out.Value = U32(P + 12); Out.Weight = F32(P + 16); }
		else if (R.Sig == TEXT("WEAP") && L >= 8) { Out.Value = U32(P); Out.Weight = F32(P + 4); }
		else if (L >= 8) { Out.Value = U32(P); Out.Weight = F32(P + 4); }
	});
	return true;
}

static FString GameIni(const FString& Data, const TCHAR* Must)          // My Games\...\Skyrim.ini, else Skyrim_Default.ini next to the game when it lacks Must
{
	FString Ini;
	if (!FFileHelper::LoadFileToString(Ini, *FPaths::Combine(FPlatformProcess::UserDir(), TEXT("My Games/Skyrim Special Edition/Skyrim.ini"))) || !Ini.Contains(Must))
		FFileHelper::LoadFileToString(Ini, *FPaths::Combine(FPaths::GetPath(Data), TEXT("Skyrim_Default.ini")));
	return Ini;
}

void GameFiles::Translations(const FString& Data, const TArray<FBsa>& Arcs, const TMap<FString, int32>& Where, const TArray<FString>& Plugins, TFunctionRef<void(const FString& Key, const FString& Text)> Add, TArray<FString>& Files)
{
	const FString Ini = GameIni(Data, TEXT("sLanguage="));
	FString Lang = TEXT("english");
	if (const int32 At = Ini.Find(TEXT("sLanguage=")); At != INDEX_NONE) { Lang = Ini.Mid(At + 10); int32 End; if (Lang.FindChar(TEXT('\n'), End)) Lang.LeftInline(End); Lang = Lang.TrimStartAndEnd().ToLower(); }
	const FString Dir = TEXT("interface\\translations\\"), Tail = TEXT("_") + Lang + TEXT(".txt");
	TArray<FString> Names = {TEXT("interface\\translate_") + Lang + TEXT(".txt")};   // the game's own list (Skyrim - Interface.bsa), then one per plugin in load order (a later one wins a key); no list: every file of the language
	if (Plugins.Num()) for (const FString& P : Plugins) Names.Add(Dir + FPaths::GetBaseFilename(P).ToLower() + Tail);
	else for (const TPair<FString, int32>& W : Where) if (W.Key.StartsWith(Dir) && W.Key.EndsWith(Tail)) Names.Add(W.Key);
	for (const FString& N : Names)
	{
		const int32* At = Where.Find(N); TArray<uint8> B; FString Txt;
		if (!At || !Arcs[*At].Read(N, B)) continue;
		FFileHelper::BufferToString(Txt, B.GetData(), B.Num());            // UTF-16 with its BOM (Skyrim's), else 8-bit
		TArray<FString> Lines; Txt.ParseIntoArrayLines(Lines);
		for (const FString& L : Lines) { FString K, V; if (L.StartsWith(TEXT("$")) && L.Split(TEXT("\t"), &K, &V)) Add(K, V); }
		Files.Add(N);
	}
}

void GameFiles::OpenArchives(const FString& Data, const TArray<FString>& Plugins, TArray<FBsa>& Out, TMap<FString, int32>& Where, TArray<FString>* Unlisted)
{
	const FString Ini = GameIni(Data, TEXT("sResourceArchiveList="));
	TArray<FString> Order;
	for (const TCHAR* Key : {TEXT("sResourceArchiveList="), TEXT("sResourceArchiveList2=")})
		if (const int32 At = Ini.Find(Key); At != INDEX_NONE)
		{
			FString Line = Ini.Mid(At + FCString::Strlen(Key)); int32 End;
			if (Line.FindChar(TEXT('\n'), End)) Line.LeftInline(End);
			TArray<FString> Parts; Line.ParseIntoArray(Parts, TEXT(","));
			for (const FString& P : Parts) Order.Add(P.TrimStartAndEnd());
		}
	for (const FString& P : Plugins) { const FString B = FPaths::GetBaseFilename(P); Order.Add(B + TEXT(".bsa")); Order.Add(B + TEXT(" - Textures.bsa")); }
	TArray<FString> Found, Use; IFileManager::Get().FindFiles(Found, *FPaths::Combine(Data, TEXT("*.bsa")), true, false);
	for (const FString& F : Found) if (!Order.Contains(F)) { Use.Add(F); if (Unlisted) Unlisted->Add(F); }   // FString == ignores case
	for (const FString& O : Order) if (const FString* F = Found.FindByKey(O); F && !Use.Contains(*F)) Use.Add(*F);
	Out.SetNum(Use.Num() + 1);
	for (int32 a = 0; a < Use.Num(); ++a) if (Out[a].Open(FPaths::Combine(Data, Use[a]))) for (const FString& N : Out[a].Names) Where.Add(N, a);   // Add replaces: the later one wins
	if (Out.Last().OpenFolder(Data)) for (const FString& N : Out.Last().Names) Where.Add(N, Out.Num() - 1);
}

TArray<FString> GameFiles::LoadOrder(const FString& File)
{
	TArray<FString> Lines, On, All; FFileHelper::LoadFileToStringArray(Lines, *File);
	for (FString L : Lines) { L.TrimStartAndEndInline(); if (L.IsEmpty() || L.StartsWith(TEXT("#"))) continue; if (L.StartsWith(TEXT("*"))) On.Add(L.Mid(1)); All.Add(L); }
	return On.Num() ? On : All;
}

bool GameFiles::Relation(const FRecordInfo& R, FRelation& Out)               // RELA DATA 16 bytes (UESP): parent, child, rank u16, unknown u8, flags u8, association type
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 16) { Out.Parent = U32(P); Out.Child = U32(P + 4); Out.Rank = P[8] | (P[9] << 8); Out.Flags = P[11]; Out.Assoc = U32(P + 12); bData = true; } });
	return bData;
}

bool GameFiles::Skill(const FRecordInfo& R, FSkill& Out)
{
	bool bSkill = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("AVSK") && L >= 16) { Out = {F32(P), F32(P + 4), F32(P + 8), F32(P + 12)}; bSkill = true; } });
	return bSkill;
}

bool GameFiles::Spell(const FRecordInfo& R, FSpell& Out)                      // SPEL SPIT 36 bytes, EFID + EFIT (12) per effect (UESP)
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("SPIT") && L >= 32) { Out.Cost = U32(P); Out.Flags = U32(P + 4); Out.Type = U32(P + 8); Out.ChargeTime = F32(P + 12); Out.CastType = U32(P + 16); Out.Delivery = U32(P + 20); Out.CastDuration = F32(P + 24); Out.Range = F32(P + 28); bData = true; }
		else if (S == TEXT("EFID") && L >= 4) Out.Effects.Add({U32(P)});
		else if (S == TEXT("EFIT") && L >= 12 && Out.Effects.Num()) { Out.Effects.Last().Magnitude = F32(P); Out.Effects.Last().Area = U32(P + 4); Out.Effects.Last().Duration = U32(P + 8); }
		else if (S == TEXT("ETYP") && L >= 4) Out.Equip = U32(P);
	});
	return bData;
}

bool GameFiles::MagicEffect(const FRecordInfo& R, FMagicEffect& Out)          // MGEF DATA (UESP offsets), SNDD (type, sound) pairs
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DATA") && L >= 104)
		{
			Out.Flags = U32(P); Out.BaseCost = F32(P + 4); Out.Skill = int32(U32(P + 12)); Out.Archetype = U32(P + 64); Out.ActorValue = int32(U32(P + 68)); Out.Projectile = U32(P + 72); Out.Explosion = U32(P + 76);
			Out.CastType = U32(P + 80); Out.Delivery = U32(P + 84); Out.CastingArt = U32(P + 92); Out.HitArt = U32(P + 96); Out.ImpactSet = U32(P + 100); bData = true;
			Out.SecondWeight = F32(P + 60); Out.SecondAv = int32(U32(P + 88));
			if (L >= 108) Out.SkillUsageMult = F32(P + 104);   // Skill Usage Mult (unproven offset)
		}
		else if (S == TEXT("SNDD")) for (int32 o = 0; o + 8 <= L; o += 8) Out.Sounds.Add({U32(P + o), U32(P + o + 4)});
	});
	return bData;
}

bool GameFiles::Projectile(const FRecordInfo& R, FProjectile& Out)            // PROJ DATA (UESP offsets), MODL
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DATA") && L >= 52)
		{
			Out.Flags = U16(P); Out.Type = U16(P + 2); Out.Gravity = F32(P + 4); Out.Speed = F32(P + 8); Out.Range = F32(P + 12); Out.Light = U32(P + 16); Out.Explosion = U32(P + 36); Out.Sound = U32(P + 40);
			if (L >= 84) { Out.ConeSpread = F32(P + 68); Out.Radius = F32(P + 72); Out.Lifetime = F32(P + 76); Out.Relaunch = F32(P + 80); }
			bData = true;
		}
	});
	Out.Model = R.Model;
	return bData;
}

bool GameFiles::Lip(const uint8* P, int32 N, FLipTrack& Out)   // a .lip block (OpenSky lip.md): 12-byte header version 1, expanded size = body + 16; body zero runs: 00 + uint16 count
{
	if (N < 12 || U32(P) != 1) return false;
	const int64 Want = int64(U32(P + 4)) - 16;
	if (Want < 12 || Want > (64 << 20)) return false;
	TArray<uint8> B; B.Reserve(Want);
	for (int32 i = 12; i < N && B.Num() < Want; ++i)
	{
		if (P[i]) { B.Add(P[i]); continue; }
		if (i + 2 >= N) return false;
		const int32 Z = P[i + 1] | (P[i + 2] << 8);
		if (B.Num() + Z > Want) return false;
		B.AddZeroed(Z); i += 2;
	}
	const int32 Frames = B.Num() == Want ? int32(U32(B.GetData())) : 0, First = int32(U32(B.GetData() + 4));
	if (Frames <= 0 || First < -Frames || First > 18000 || (Want - 12) % (4 * int64(Frames))) return false;
	Out.Frames = Frames; Out.First = First; Out.Slots = int32((Want - 12) / 4 / Frames);
	Out.Grid.SetNumUninitialized((Want - 12) / 4); FMemory::Memcpy(Out.Grid.GetData(), B.GetData() + 12, Want - 12);
	return true;
}

uint32 GameFiles::GroundMaterial(const FRecordInfo& R)
{
	uint32 M = 0;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("MNAM") && L >= 4) M = U32(P); });
	return M;
}

bool GameFiles::Weapon(const FRecordInfo& R, FWeapon& Out)   // WEAP DATA 10 bytes, DNAM 100, CRDT (UESP WEAP; checked against xEdit by DumpRefs -Packages)
{
	bool bData = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DATA") && L >= 10) { Out.Value = U32(P); Out.Weight = F32(P + 4); Out.Damage = U16(P + 8); bData = true; }
		else if (S == TEXT("DNAM") && L >= 100) { Out.AnimType = P[0]; Out.Speed = F32(P + 4); Out.Reach = F32(P + 8); Out.Flags = U16(P + 12); Out.Skill = int32(U32(P + 76)); Out.Stagger = F32(P + 96); }
		else if (S == TEXT("CRDT") && L >= 8) { Out.CritDamage = U16(P); Out.CritMult = F32(P + 4); }
		else if (S == TEXT("WNAM") && L >= 4) Out.FirstObject = U32(P);
		else if (L >= 4 && (S == TEXT("NAM9") || S == TEXT("NAM8") || S == TEXT("TNAM") || S == TEXT("INAM"))) (S == TEXT("NAM9") ? Out.EquipSound : S == TEXT("NAM8") ? Out.UnequipSound : S == TEXT("TNAM") ? Out.MissSound : Out.ImpactSet) = U32(P);
	});
	Out.Model = R.Model;
	return bData;
}

FString FGameData::PluginOf(uint32 Form) const
{
	const bool bLight = (Form >> 24) == 0xFE;
	const int32 I = bLight ? (Form >> 12) & 0xFFF : Form >> 24;
	const TArray<FString>& L = bLight ? LightPlugins : RegularPlugins;
	return L.IsValidIndex(I) ? L[I] : FString();
}

bool GameFiles::ActorRec(const FRecordInfo& R, FActorRec& Out)
{
	bool bData = false, bFemaleNext = false, bBehavior = false;
	if (R.Sig == TEXT("NPC_")) Out.Weight = 50;                            // no NAM7 reads as 50 (OpenSky actor-resolution.md; no source gives the game's default)
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		auto Id =[&](uint32& V) { if (L >= 4) V = U32(P); };
		if (R.Sig == TEXT("NPC_"))
		{
			if (S == TEXT("CSDT") && L >= 4) Out.SoundTypes.AddDefaulted_GetRef().Type = U32(P);   // sound type (xEdit enum: 10 movement loop, 11 conscious loop ...)
			else if (S == TEXT("CSDI") && L >= 4 && Out.SoundTypes.Num()) Out.SoundTypes.Last().Sounds.Add({U32(P), 0});   // its sound (SNDR); CSDC chance follows (UESP NPC_, unproven)
			else if (S == TEXT("CSDC") && L >= 1 && Out.SoundTypes.Num() && Out.SoundTypes.Last().Sounds.Num()) Out.SoundTypes.Last().Sounds.Last().Value = P[0];
			else if (S == TEXT("CSCR")) Id(Out.SoundTpl);                    // inherits sounds from (NPC_): its list replaces this one's
		}
		if (R.Sig == TEXT("NPC_"))
		{
			if (S == TEXT("ACBS") && L >= 24) { Out.Acbs = U32(P); Out.MagickaOff = int16(U16(P + 4)); Out.StaminaOff = int16(U16(P + 6)); Out.Level = U16(P + 8); Out.SpeedMult = U16(P + 14); Out.TFlags = U16(P + 18); Out.HealthOff = int16(U16(P + 20)); }
			else if (S == TEXT("SPLO") && L >= 4) Out.Spells.Add(U32(P));
			else if (S == TEXT("AIDT") && L >= 6) { Out.Aggression = P[0]; Out.Confidence = P[1]; Out.Morality = P[3]; Out.Assistance = P[5]; }
			else if (S == TEXT("CNTO") && L >= 8) Out.Items.Add({U32(P), int32(U32(P + 4))});
			else if (S == TEXT("DNAM") && L >= 42) { Out.Skills = TArray<uint8>(P, 36); Out.Health = U16(P + 36); Out.Magicka = U16(P + 38); Out.Stamina = U16(P + 40); }
			else if (S == TEXT("RNAM")) Id(Out.Race);
			else if (S == TEXT("WNAM")) Id(Out.Skin);
			else if (S == TEXT("DOFT")) Id(Out.Outfit);
			else if (S == TEXT("TPLT")) Id(Out.Tpl);
			else if (S == TEXT("DPLT")) Id(Out.Defaults);
			else if (S == TEXT("CRIF")) Id(Out.CrimeFaction);
			else if (S == TEXT("ECOR")) Id(Out.CombatOv);
			else if (S == TEXT("SPOR")) Id(Out.Spectator);
			else if (S == TEXT("OCOR")) Id(Out.Observe);
			else if (S == TEXT("GWOR")) Id(Out.GuardWarn);
			else if (S == TEXT("KWDA")) for (int32 o = 0; o + 4 <= L; o += 4) Out.Keywords.Add(U32(P + o));
			else if (S == TEXT("NAM6") && L >= 4) Out.Height = F32(P);
			else if (S == TEXT("NAM7") && L >= 4) Out.Weight = F32(P);
			else if (S == TEXT("PKID") && L >= 4) Out.List.Add(U32(P));
			else if (S == TEXT("SNAM") && L >= 5) Out.Factions.Add({U32(P), int8(P[4])});
		}
		else if (R.Sig == TEXT("MOVT")) { if (S == TEXT("SPED")) for (int32 o = 0; o + 4 <= L; o += 4) Out.Speeds.Add(F32(P + o)); else if (S == TEXT("MNAM")) Out.Mnam = ZStr(P, L); }
		else if (R.Sig == TEXT("RACE"))
		{
			if (S == TEXT("WNAM")) Id(Out.Skin);
			else if (S == TEXT("RNAM")) Id(Out.ArmorRace);
			else if (S == TEXT("SPLO") && L >= 4) Out.Spells.Add(U32(P));
			else if (S == TEXT("MNAM") || S == TEXT("FNAM")) bFemaleNext = S == TEXT("FNAM");    // marks whose model the next subrecords are
			else if (S == TEXT("ANAM")) (bFemaleNext ? Out.Female : Out.Male) = ZStr(P, L);   // skeleton
			else if (S == TEXT("NAM3")) bBehavior = true;                                      // next MODLs: behavior projects
			else if (S == TEXT("NAME") || S == TEXT("NAM1")) bBehavior = false;
			else if (S == TEXT("MODL") && bBehavior) (bFemaleNext ? Out.FemaleBehavior : Out.MaleBehavior) = ZStr(P, L);
			else if (S.EndsWith(TEXT("MV")) && L >= 4) Out.Moves.Add(S, U32(P));
			else if (S == TEXT("DATA") && L >= 24 && !bData) { Out.MaleHeight = F32(P + 16); Out.FemaleHeight = F32(P + 20); for (int32 o = 36; o + 4 <= 104 && o + 4 <= L; o += 4) Out.Stats.Add(F32(P + o)); bData = true; }
		}
		else if (S == TEXT("BOD2") || S == TEXT("BODT")) { if (L >= 4) Out.Slots = U32(P); }
		else if (R.Sig == TEXT("ARMO")) { if (S == TEXT("MODL") && L >= 4) Out.List.Add(U32(P)); }
		else if (R.Sig == TEXT("ARMA"))
		{
			if (S == TEXT("RNAM")) Id(Out.Race);
			else if (S == TEXT("MODL") && L >= 4) Out.List.Add(U32(P));
			else if (S == TEXT("MOD2")) Out.Male = ZStr(P, L);
			else if (S == TEXT("MOD3")) Out.Female = ZStr(P, L);
			else if (S == TEXT("SNDD")) Id(Out.Footsteps);
			else if (S == TEXT("MOD4")) Out.FirstMale = ZStr(P, L);
			else if (S == TEXT("MOD5")) Out.FirstFemale = ZStr(P, L);
			else if (S == TEXT("DNAM") && L >= 4) { Out.PrioM = P[0]; Out.PrioF = P[1]; Out.WeightM = P[2]; Out.WeightF = P[3]; }   // priorities: xEdit ARMA DNAM
		}
		else if (R.Sig == TEXT("GLOB")) { if (S == TEXT("FLTV") && L >= 4) Out.Value = F32(P); }
		else if (R.Sig == TEXT("FSTS")) { if (S == TEXT("XCNT")) for (int32 o = 0; o + 4 <= L; o += 4) Out.Counts.Add(int32(U32(P + o))); else if (S == TEXT("DATA")) for (int32 o = 0; o + 4 <= L; o += 4) Out.List.Add(U32(P + o)); }
		else if (R.Sig == TEXT("FSTP")) { if (S == TEXT("DATA")) Id(Out.ImpactSet); else if (S == TEXT("ANAM")) Out.Tag = ZStr(P, L); }
		else if (R.Sig == TEXT("IPDS")) { if (S == TEXT("PNAM") && L >= 8) Out.Impacts.Add({U32(P), U32(P + 4)}); }
		else if (R.Sig == TEXT("IPCT")) { if (S == TEXT("SNAM")) Id(Out.Sound1); else if (S == TEXT("NAM1")) Id(Out.Sound2); }
		else if (R.Sig == TEXT("MATT")) { if (S == TEXT("PNAM")) Id(Out.Parent); }
		else if (R.Sig == TEXT("GMST")) { if (S == TEXT("DATA") && L >= 4 && !R.Edid.IsEmpty()) Out.Value = R.Edid[0] == TCHAR('f') ? F32(P) : R.Edid[0] == TCHAR('u') ? float(U32(P)) : float(int32(U32(P))); }   // by the EDID's first letter: f float, i/b int (s = string id, not a value)
		else if (R.Sig == TEXT("OTFT")) { if (S == TEXT("INAM")) for (int32 o = 0; o + 4 <= L; o += 4) Out.List.Add(U32(P + o)); }
		else if (R.Sig == TEXT("FLST")) { if (S == TEXT("LNAM") && L >= 4) Out.List.Add(U32(P)); }   // form list entries, in order
		else if (R.Sig == TEXT("LVLN") || R.Sig == TEXT("LVLI") || R.Sig == TEXT("LVSP"))
		{
			if (S == TEXT("LVLD") && L >= 1) Out.Chance = P[0];
			else if (S == TEXT("LVLF") && L >= 1) Out.LFlags = P[0];
			else if (S == TEXT("LVLG")) Id(Out.Global);
			else if (S == TEXT("LVLO") && L >= 10) Out.Entries.Add({int32(U16(P)), U32(P + 4), int32(U16(P + 8))});
		}
	});
	return GameFiles::ActorSig(R.Sig);
}

bool GameFiles::ActorSig(const FString& Sig) { return ActorSigs.Contains(Sig); }

bool GameFiles::StartsOn(const FGameData& G, const FRef& R)
{
	// A ref with an enable parent follows it, its own flag ignored (checked in the game: Riverwood woodpile 000DF016, flagged
	// disabled, opposite of disabled marker 000D50FF, is on). bOn flips at each "opposite of parent" link up the chain.
	const FRef* X = &R;
	bool bOn = true;
	for (int32 d = 0; d < 16 && X; ++d)
	{
		if (!X->Parent) return (X->Flags & 0x800) ? !bOn : bOn;
		if (X->ParentFlags & 1) bOn = !bOn;
		X = G.Refs.Find(X->Parent);
	}
	return bOn;                                                            // parent not in the data: counts as on
}

int32 GameFiles::Span(const FPackage& P, int32 i)
{
	int32 N = 1;
	if (P.Tree.IsValidIndex(i) && P.Tree[i].bRoot)
		for (int32 c = 0, k = i + 1; c < P.Tree[i].Children && k < P.Tree.Num(); ++c) { const int32 S = Span(P, k); N += S; k += S; }
	return N;
}

// A pick list rolled the game's way (UESP "Leveled Lists"): chance none, then entries at or under the player's level;
// without flag 1 only the highest such level; flag 4 = every entry. Anything else is itself.
static FActorRec Rec(const FGameData& G, uint32 Id);

static float GmstOr(const FGameData& G, const TCHAR* Name, float Def)   // a GMST by editor id; Def when no plugin sets it
{
	static FCriticalSection Lock; static const FGameData* Seen = nullptr; static TMap<FString, uint32> Ids;   // ponytail: one index, for the last FGameData asked
	uint32 Id = 0;
	{
		FScopeLock S(&Lock);
		if (Seen != &G) { Seen = &G; Ids.Reset(); for (const TPair<uint32, FRecordInfo>& It : G.Records) if (It.Value.Sig == TEXT("GMST")) Ids.Add(It.Value.Edid, It.Key); }
		if (const uint32* F = Ids.Find(Name)) Id = *F;
	}
	return Id ? Rec(G, Id).Value : Def;
}

// The entries a roll may choose from at Level. An LVLN with none low enough gives its lowest ones (OpenSky leveled-lists.md:
// no source says what the game does; dropping the actor would leave the ref empty). Knob DK_LVLN_LOWEST=0: nothing, the old way.
static TArray<FActorRec::FEntry> Candidates(const FRecordInfo& R, const FActorRec& L, int32 Level, bool bAllLevels)
{
	TArray<FActorRec::FEntry> Can = L.Entries.FilterByPredicate([&](const FActorRec::FEntry& E) { return E.Level <= Level; });
	static const bool bLowest = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_LVLN_LOWEST")) != TEXT("0");
	if (Can.IsEmpty() && bLowest && R.Sig == TEXT("LVLN") && L.Entries.Num())
	{
		int32 Low = MAX_int32; for (const FActorRec::FEntry& E : L.Entries) Low = FMath::Min(Low, E.Level);
		return L.Entries.FilterByPredicate([&](const FActorRec::FEntry& E) { return E.Level == Low; });
	}
	if (!bAllLevels && Can.Num())
	{
		int32 Top = 0; for (const FActorRec::FEntry& E : Can) Top = FMath::Max(Top, E.Level);
		Can = Can.FilterByPredicate([&](const FActorRec::FEntry& E) { return E.Level == Top; });
	}
	return Can;
}

// LevelMod: the placed actor's XLCM (0 easy .. 3 very hard, -1 none). Its LVLN hops roll at Level x fLeveledActorMult<difficulty>
// x fLevelScalingMult; easy = any entry at or under that level; very hard = the next entry level up when it lands on hard's
// (OpenSky leveled-lists.md "Leveled actors"; defaults = its Skyrim.esm table). Knob DK_LEVEL_MOD=0: XLCM ignored.
static void Pick(const FGameData& G, uint32 Id, int32 Level, FRandomStream& Rand, TArray<uint32>& Out, int32 Depth = 0, int32 LevelMod = -1)
{
	const FRecordInfo* R = G.Records.Find(Id);
	if (!R || Depth > 16) return;
	if (R->Sig != TEXT("LVLN") && R->Sig != TEXT("LVLI")) { Out.Add(Id); return; }
	FActorRec L;
	GameFiles::ActorRec(*R, L);
	for (const FIntVector& X : G.ScriptEntries.FindRef(Id)) { FActorRec::FEntry E; E.Level = X.X; E.Id = uint32(X.Y); E.Count = X.Z; L.Entries.Add(E); }   // scripts' AddForm
	const float Chance = L.Global ? Rec(G, L.Global).Value : L.Chance;     // LVLG: chance none from a global (GLOB)
	if (Rand.RandRange(0, 99) < Chance) return;
	static const bool bModOn = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_LEVEL_MOD")) != TEXT("0");
	const bool bMod = bModOn && R->Sig == TEXT("LVLN") && LevelMod >= 0 && LevelMod <= 3;
	static const TCHAR* ModNames[4] = {TEXT("fLeveledActorMultEasy"), TEXT("fLeveledActorMultMedium"), TEXT("fLeveledActorMultHard"), TEXT("fLeveledActorMultVeryHard")};
	static const float ModDefs[4] = {0.33f, 0.67f, 1.f, 1.25f};
	const float Scale = bMod ? GmstOr(G, TEXT("fLevelScalingMult"), 1.f) : 1.f;
	const int32 Lv = bMod ? FMath::RoundToInt(Level * GmstOr(G, ModNames[LevelMod], ModDefs[LevelMod]) * Scale) : Level;   // rounding unproven
	TArray<FActorRec::FEntry> Can = Candidates(*R, L, Lv, (L.LFlags & (1 | 4)) || (bMod && LevelMod == 0));   // flag 4: every entry at or under the level (as before)
	if (Can.IsEmpty()) return;
	if (bMod && LevelMod == 3 && !(L.LFlags & (1 | 4)))
	{
		const TArray<FActorRec::FEntry> Hard = Candidates(*R, L, FMath::RoundToInt(Level * GmstOr(G, ModNames[2], ModDefs[2]) * Scale), false);
		if (Hard.Num() && Hard[0].Level == Can[0].Level)
		{
			int32 Next = MAX_int32; for (const FActorRec::FEntry& E : L.Entries) if (E.Level > Can[0].Level) Next = FMath::Min(Next, E.Level);
			if (Next != MAX_int32) Can = L.Entries.FilterByPredicate([&](const FActorRec::FEntry& E) { return E.Level == Next; });
		}
	}
	if (L.LFlags & 4) { for (const FActorRec::FEntry& E : Can) Pick(G, E.Id, Level, Rand, Out, Depth + 1, LevelMod); return; }
	Pick(G, Can[Rand.RandRange(0, Can.Num() - 1)].Id, Level, Rand, Out, Depth + 1, LevelMod);
}

static uint32 PickOne(const FGameData& G, uint32 Id, int32 Level, FRandomStream& Rand, int32 LevelMod = -1)
{
	TArray<uint32> Got;
	Pick(G, Id, Level, Rand, Got, 0, LevelMod);
	return Got.IsEmpty() ? 0 : Got[0];
}

// LVLF 0x08 "Special Loot" (xEdit LVLI flags): the roll asks at this level instead (CK "LeveledItem", via OpenSky leveled-lists.md).
// ponytail: the asked (encounter) level stands in for the player level too; they differ only inside a zone.
static int32 SpecialLootLevel(const FGameData& G, int32 Level, FRandomStream& Rand)
{
	const float Lo = Level * GmstOr(G, TEXT("fSpecialLootMinPCLevelMult"), 0) + GmstOr(G, TEXT("fSpecialLootMinPCLevelBase"), 0)
		+ GmstOr(G, TEXT("fSpecialLootMinZoneLevelBase"), 0) + Level * GmstOr(G, TEXT("fSpecialLootMinZoneLevelMult"), 0);
	const float Hi = Level * GmstOr(G, TEXT("fSpecialLootMaxPCLevelMult"), 0) + GmstOr(G, TEXT("fSpecialLootMaxPCLevelBase"), 0)
		+ GmstOr(G, TEXT("fSpecialLootMaxZoneLevelBase"), 0) + Level * GmstOr(G, TEXT("fSpecialLootMaxZoneLevelMult"), 0);
	const float Draw = Rand.FRand() - 0.5f;
	return FMath::RoundToInt(Lo + (Hi - Lo) * FMath::Pow(FMath::Abs(Draw), GmstOr(G, TEXT("fSpecialLootWeighting"), 1)));   // rounding unproven
}

void GameFiles::Roll(const FGameData& G, uint32 Id, int32 Level, int32 Count, FRandomStream& Rand, TArray<TPair<uint32, int32>>& Out, int32 Depth)
{
	const FRecordInfo* R = G.Records.Find(Id);
	if (!R || Depth > 16 || Count <= 0) return;
	if (R->Sig != TEXT("LVLN") && R->Sig != TEXT("LVLI") && R->Sig != TEXT("LVSP")) { Out.Add({Id, Count}); return; }
	FActorRec L; GameFiles::ActorRec(*R, L);
	for (const FIntVector& X : G.ScriptEntries.FindRef(Id)) { FActorRec::FEntry E; E.Level = X.X; E.Id = uint32(X.Y); E.Count = X.Z; L.Entries.Add(E); }   // scripts' AddForm
	const int32 Rolls = (L.LFlags & 2) ? Count : 1, Per = (L.LFlags & 2) ? 1 : Count;   // flag 2 "each": Count separate rolls of 1
	for (int32 k = 0; k < Rolls; ++k)
	{
		if (Rand.RandRange(0, 99) < (L.Global ? Rec(G, L.Global).Value : L.Chance)) continue;   // chance none (LVLG global replaces LVLD)
		if (L.LFlags & 4) { for (const FActorRec::FEntry& E : L.Entries) Roll(G, E.Id, Level, FMath::Max(1, E.Count) * Per, Rand, Out, Depth + 1); continue; }   // flag 4 use all: every entry, whatever its level
		static const bool bSpecial = FPlatformMisc::GetEnvironmentVariable(TEXT("DK_SPECIAL_LOOT")) != TEXT("0");
		const int32 Lv = bSpecial && (L.LFlags & 8) && R->Sig == TEXT("LVLI") ? SpecialLootLevel(G, Level, Rand) : Level;   // flag 8 special loot (LVLI only, xEdit)
		const TArray<FActorRec::FEntry> Can = Candidates(*R, L, Lv, L.LFlags & 1);
		if (Can.IsEmpty()) continue;
		const FActorRec::FEntry& E = Can[Rand.RandRange(0, Can.Num() - 1)];
		Roll(G, E.Id, Level, FMath::Max(1, E.Count) * Per, Rand, Out, Depth + 1);
	}
}

static FActorRec Rec(const FGameData& G, uint32 Id)
{
	FActorRec R;
	if (const FRecordInfo* I = G.Records.Find(Id)) GameFiles::ActorRec(*I, R);
	return R;
}

bool GameFiles::Looks(const FGameData& G, uint32 Base, int32 Level, FRandomStream& Rand, FActorLooks& Out, uint32 RaceOverride, int32 Female, int32 LevelMod)
{
	Out.Npc = PickOne(G, Base, Level, Rand, LevelMod);   // LevelMod: the ref's XLCM difficulty
	const FRecordInfo* N = G.Records.Find(Out.Npc);
	if (!N || N->Sig != TEXT("NPC_")) return false;
	auto From = [&](uint32 Flag)                      // template chain: the NPC_ that really holds this part (UESP NPC_ template flags)
	{
		uint32 Cur = Out.Npc;
		for (int32 i = 0; i < 16; ++i)
		{
			const FActorRec C = Rec(G, Cur);
			if (!(C.TFlags & Flag) || !C.Tpl) break;
			const uint32 Next = PickOne(G, C.Tpl, Level, Rand, LevelMod);
			if (!Next) break;
			Cur = Next;
		}
		return Cur;
	};
	Out.Traits = From(0x1);
	const FActorRec T = Rec(G, Out.Traits);
	const FActorRec Race = Rec(G, RaceOverride ? RaceOverride : T.Race);
	Out.Race = RaceOverride ? RaceOverride : T.Race;
	Out.Skin = T.Skin && !RaceOverride ? T.Skin : Race.Skin;
	Out.bFemale = Female >= 0 ? Female != 0 : (T.Acbs & 1);
	Out.Height = T.Height * (Out.bFemale ? Race.FemaleHeight : Race.MaleHeight);
	Out.Weight = T.Weight;
	const FString& Sk = Out.bFemale && !Race.Female.IsEmpty() ? Race.Female : Race.Male;
	Out.Skeleton = Sk.IsEmpty() ? Sk : TEXT("meshes\\") + Sk.ToLower().Replace(TEXT("/"), TEXT("\\"));
	const FString& Bh = Out.bFemale && !Race.FemaleBehavior.IsEmpty() ? Race.FemaleBehavior : Race.MaleBehavior;
	Out.Behavior = Bh.IsEmpty() ? Bh : TEXT("meshes\\") + Bh.ToLower().Replace(TEXT("/"), TEXT("\\"));
	const FActorRec Inv = Rec(G, From(0x100));
	uint32 Used = 0;
	for (uint32 Item : Rec(G, Inv.Outfit).List)
		for (uint32 A : [&] { TArray<uint32> Got; Pick(G, Item, Level, Rand, Got); return Got; }())
			if (const FRecordInfo* I = G.Records.Find(A); I && I->Sig == TEXT("ARMO"))
			{
				const uint32 Slots = Rec(G, A).Slots;    // one item per body slot, first wins (unchecked: the game picks inside its exe)
				if (Slots & Used) continue;
				Used |= Slots;
				Out.Worn.Add(A);
			}
	// the NPC_ that holds each other template part (ACBS template flags, proven: xEdit wbActorTemplateUse*), for the systems that read
	// them; rolled last so the looks above draw the same numbers as before
	Out.Stats = From(0x2); Out.Factions = From(0x4); Out.Spells = From(0x8); Out.AiData = From(0x10); Out.Packages = From(0x20); Out.BaseData = From(0x80); Out.Script = From(0x200);
	return true;
}

TArray<FString> GameFiles::ActorModels(const FGameData& G, const FActorLooks& L, bool bFirstPerson)
{
	TArray<FString> Out; TArray<uint8> Prio;      // Prio: each part's ARMA priority for this sex (draw order, lowest first)
	const uint32 ArmorRace = Rec(G, L.Race).ArmorRace;
	auto Path = [](const FString& M) { return M.IsEmpty() ? M : TEXT("meshes\\") + M.ToLower().Replace(TEXT("/"), TEXT("\\")); };
	auto Parts = [&](uint32 Armo, uint32 Covered)    // the armour's addons for this race (else its armor race), minus covered slots
	{
		const FActorRec A = Rec(G, Armo);
		for (uint32 Race : {L.Race, ArmorRace})
		{
			bool bAny = false;
			for (uint32 Id : A.List)
			{
				const FActorRec Ad = Rec(G, Id);
				if (Ad.Race != Race && !Ad.List.Contains(Race)) continue;
				bAny = true;
				if (Ad.Slots & Covered) continue;
				const FString& Mm = bFirstPerson ? Ad.FirstMale : Ad.Male; const FString& Mf = bFirstPerson ? Ad.FirstFemale : Ad.Female;
				FString M = Path(!Mf.IsEmpty() && (L.bFemale || Mm.IsEmpty()) ? Mf : Mm);   // one sex missing: the other's model (OpenSky actor-resolution.md)
				if (M.IsEmpty()) continue;
				if ((L.bFemale ? Ad.WeightF : Ad.WeightM) & 2)    // weight slider: the game keeps a thin _0 and a heavy _1 copy
				{
					const FString Stem = M.LeftChop(6);
					if (M.EndsWith(TEXT("_0.nif")) || M.EndsWith(TEXT("_1.nif"))) M = Stem + TEXT("_0.nif|") + Stem + TEXT("_1.nif");
				}
				if (!Out.Contains(M)) { Out.Add(M); Prio.Add(L.bFemale ? Ad.PrioF : Ad.PrioM); }
			}
			if (bAny || !ArmorRace || ArmorRace == L.Race) break;
		}
	};
	uint32 Worn = 0;
	for (uint32 A : L.Worn) Worn |= Rec(G, A).Slots;
	for (uint32 A : L.Worn) Parts(A, 0);
	if (L.Skin) Parts(L.Skin, Worn);
	{                                                                   // draw order: every part by ARMA priority, stable (ties keep this order)
		TArray<int32> Ix; for (int32 i = 0; i < Out.Num(); ++i) Ix.Add(i);
		Ix.StableSort([&](int32 A, int32 B) { return Prio[A] < Prio[B]; });
		TArray<FString> Sorted; for (int32 i : Ix) Sorted.Add(Out[i]);
		Out = MoveTemp(Sorted);
	}
	if (bFirstPerson) return Out;                                       // first person: no head
	const bool bLight = (L.Traits >> 24) == 0xFE;
	Out.Add(FString::Printf(TEXT("meshes\\actors\\character\\facegendata\\facegeom\\%s\\%08x.nif"), *G.PluginOf(L.Traits).ToLower(), L.Traits & (bLight ? 0xFFF : 0xFFFFFF)));
	return Out;
}

TArray<FActorRec::FSoundType> GameFiles::ActorSounds(const FGameData& G, uint32 Npc)
{
	// CSCR "Inherits Sounds From": the template's list replaces the actor's own (CK wiki Sounds Tab via OpenSky actor-sounds.md);
	// a template can name another one
	for (int32 d = 0; d < 8 && Npc; ++d)
	{
		const FActorRec A = Rec(G, Npc);
		if (!A.SoundTpl || A.SoundTpl == Npc) return A.SoundTypes;
		Npc = A.SoundTpl;
	}
	return {};
}

uint32 FGameData::Global(int32 Plugin, uint32 Id) const
{
	if (Plugin == MadePlugin || (Id >> 24) == 0xFF) return Id;   // a made item (PapNatives::MakeForm), or a made form named inside one: mod index 0xFF, which no file uses
	if (Id == 0 || !Files.IsValidIndex(Plugin)) return 0;
	const FFile* T = &Files[Plugin];
	const uint32 M = Id >> 24;
	if (M < uint32(T->Masters.Num()))
	{
		if (T->Masters[M] < 0) return 0;
		T = &Files[T->Masters[M]];
	}
	return T->bLight ? 0xFE000000u | (uint32(T->Index) << 12) | (Id & 0xFFF) : (uint32(T->Index) << 24) | (Id & 0xFFFFFF);
}

bool FGameData::Load(const FString& DataDir, const TArray<FString>& Order, FString& Error)
{
	TArray<FPlugin> List;
	// The game loads the 5 base masters and the installed Skyrim.ccc files (game folder = Data's parent) without a
	// plugins.txt line (some mod managers' plugins.txt leaves them out), then the list. Master files (ESM flag, .esm, .esl) go
	// before plain plugins, each group in list order; the ESL flag alone keeps a plugin's place.
	// ponytail: a master that needs a plain .esp as its own master is not moved after it (the game's rule there: unchecked).
	TArray<FString> Names;
	auto AddName = [&](const FString& N) { if (!N.IsEmpty() && !Names.ContainsByPredicate([&](const FString& X) { return X.Equals(N, ESearchCase::IgnoreCase); })) Names.Add(N); };
	for (const TCHAR* N : {TEXT("Skyrim.esm"), TEXT("Update.esm"), TEXT("Dawnguard.esm"), TEXT("HearthFires.esm"), TEXT("Dragonborn.esm")})
		if (FPaths::FileExists(FPaths::Combine(DataDir, N))) AddName(N);
	TArray<FString> Ccc; FFileHelper::LoadFileToStringArray(Ccc, *FPaths::Combine(DataDir, TEXT(".."), TEXT("Skyrim.ccc")));
	for (FString C : Ccc) { C.TrimStartAndEndInline(); if (!C.IsEmpty() && FPaths::FileExists(FPaths::Combine(DataDir, C))) AddName(C); }
	for (const FString& N : Order) AddName(N);
	if (Names.IsEmpty()) { Error = TEXT("no plugins: no base masters in ") + DataDir + TEXT(" and an empty load order"); return false; }
	TArray<TArray<uint8>> Bytes; Bytes.SetNum(Names.Num());
	for (int32 i = 0; i < Names.Num(); ++i)
		if (!FFileHelper::LoadFileToArray(Bytes[i], *FPaths::Combine(DataDir, Names[i])) || Bytes[i].Num() < 24 || Sig4(Bytes[i].GetData()) != TEXT("TES4"))
		{
			Error = TEXT("cannot read plugin ") + Names[i];
			return false;
		}
	{
		auto IsMaster = [&](int32 i) { const FString E = FPaths::GetExtension(Names[i]); return (U32(Bytes[i].GetData() + 8) & 0x1) || E.Equals(TEXT("esm"), ESearchCase::IgnoreCase) || E.Equals(TEXT("esl"), ESearchCase::IgnoreCase); };
		TArray<int32> Ix; for (int32 i = 0; i < Names.Num(); ++i) Ix.Add(i);
		Ix.StableSort([&](int32 A, int32 B) { return IsMaster(A) && !IsMaster(B); });
		TArray<FString> N2; TArray<TArray<uint8>> B2;
		for (int32 i : Ix) { N2.Add(Names[i]); B2.Add(MoveTemp(Bytes[i])); }
		Names = MoveTemp(N2); Bytes = MoveTemp(B2);
	}
	int32 Reg = 0, Light = 0;
	for (int32 i = 0; i < Names.Num(); ++i)
	{
		const FString& Name = Names[i];
		const TArray<uint8>& B = Bytes[i];
		FPlugin& Pl = List.AddDefaulted_GetRef();
		Pl.Name = Name;
		const uint32 Flags = U32(B.GetData() + 8);
		Pl.bLight = (Flags & 0x200) || FPaths::GetExtension(Name).Equals(TEXT("esl"), ESearchCase::IgnoreCase);
		Pl.bLocalized = Flags & 0x80;                       // TES4 flag: text fields are ids into Strings\<plugin>_<language>.*strings
		Pl.Index = Pl.bLight ? Light++ : Reg++;
		(Pl.bLight ? LightPlugins : RegularPlugins).Add(Name);
		FLoader::ForSub(B.GetData() + 24, U32(B.GetData() + 4), [&](const FString& S, const uint8* P, int32 L)
		{
			if (S == TEXT("MAST")) Pl.Masters.Add(ZStr(P, L));
		});
		Plugins.Add(Name);
	}
	FLoader L{*this, List};
	for (int32 i = 0; i < List.Num(); ++i) L.ByName.Add(List[i].Name.ToLower(), i);
	for (const FPlugin& Pl : List)
	{
		FFile& F = Files.AddDefaulted_GetRef();
		F.bLight = Pl.bLight; F.bLocalized = Pl.bLocalized; F.Index = Pl.Index;
		for (const FString& M : Pl.Masters) { const int32* I = L.ByName.Find(M.ToLower()); F.Masters.Add(I ? *I : -1); }   // -1: master not in the load order
	}
	for (int32 i = 0; i < List.Num(); ++i)
	{
		L.Cur = &List[i];
		const int64 Head = 24 + U32(Bytes[i].GetData() + 4);
		L.Walk(Bytes[i].GetData() + Head, Bytes[i].Num() - Head, 0, 0);
		Bytes[i].Empty();
	}
	for (const TPair<uint32, FRef>& R : Refs) for (const TPair<uint32, float>& A : R.Value.ActivateParents) ActivateChildren.FindOrAdd(A.Key).Add({R.Key, A.Value});   // winning refs only
	return true;
}

namespace GameXform
{
	struct FQ { double X, Y, Z, W; };
	static FQ Axis(double X, double Y, double Z, double A) { const double S = FMath::Sin(A / 2); return {X * S, Y * S, Z * S, FMath::Cos(A / 2)}; }
	static FQ Mul(const FQ& A, const FQ& B)   // same as unreal.Quat.multiply (Hamilton product)
	{
		return {A.W * B.X + A.X * B.W + A.Y * B.Z - A.Z * B.Y, A.W * B.Y - A.X * B.Z + A.Y * B.W + A.Z * B.X,
		        A.W * B.Z + A.X * B.Y - A.Y * B.X + A.Z * B.W, A.W * B.W - A.X * B.X - A.Y * B.Y - A.Z * B.Z};
	}
	static FQ FromGame(const double R[3])     // game rotation (degrees) -> quaternion: Rx(x) Ry(-y) Rz(z)
	{
		const double D = PI / 180;
		return Mul(Mul(Axis(1, 0, 0, R[0] * D), Axis(0, 1, 0, -R[1] * D)), Axis(0, 0, 1, R[2] * D));
	}
	static void Rotator(const FQ& Q, double Out[3])   // Unreal's own quaternion -> rotator: pitch, yaw, roll in degrees
	{
		const FRotator3d R = FQuat4d(Q.X, Q.Y, Q.Z, Q.W).Rotator();
		Out[0] = R.Pitch; Out[1] = R.Yaw; Out[2] = R.Roll;
	}
	static void Rotate(const FQ& Q, const double V[3], double Out[3])   // V turned by the unit quaternion Q
	{
		const double Tx = 2 * (Q.Y * V[2] - Q.Z * V[1]), Ty = 2 * (Q.Z * V[0] - Q.X * V[2]), Tz = 2 * (Q.X * V[1] - Q.Y * V[0]);
		Out[0] = V[0] + Q.W * Tx + Q.Y * Tz - Q.Z * Ty;
		Out[1] = V[1] + Q.W * Ty + Q.Z * Tx - Q.X * Tz;
		Out[2] = V[2] + Q.W * Tz + Q.X * Ty - Q.Y * Tx;
	}

	void ToUE(const float Pos[3], const double RotDeg[3], double OutLoc[3], double OutRot[3])
	{
		OutLoc[0] = Pos[0] * CM; OutLoc[1] = -Pos[1] * CM; OutLoc[2] = Pos[2] * CM;
		Rotator(FromGame(RotDeg), OutRot);
	}

	bool Check(FString& Error)
	{
		const float P[3] = {100, 200, 300};
		const double Zero[3] = {0, 0, 0};
		double L[3], R[3], V[3];
		ToUE(P, Zero, L, R);
		if (FMath::Abs(L[0] - 142.8) > 1e-3 || FMath::Abs(L[1] + 285.6) > 1e-3 || FMath::Abs(L[2] - 428.4) > 1e-3) { Error = TEXT("position"); return false; }
		const double R1[3] = {0, 0, 90}, Fwd[3] = {0, -1, 0};    // heading 90 (east): Skyrim forward (UE -Y) ends on UE +X
		Rotate(FromGame(R1), Fwd, V);
		if (FMath::Abs(V[0] - 1) > 1e-4 || FMath::Abs(V[1]) > 1e-4) { Error = TEXT("heading"); return false; }
		const double R2[3] = {90, 0, 90}, X[3] = {1, 0, 0};       // Rz first, then Ry, then Rx
		Rotate(FromGame(R2), X, V);
		if (FMath::Abs(V[0]) > 1e-4 || FMath::Abs(V[1]) > 1e-4 || FMath::Abs(V[2] - 1) > 1e-4) { Error = TEXT("order"); return false; }
		return true;
	}
}

static uint64 NavKey(uint32 World, int32 X, int32 Y) { return (uint64(World) << 32) | (uint32(uint16(int16(X))) << 16) | uint16(int16(Y)); }

void FNavGraph::Build(const FGameData& G)
{
	Game = &G; ByCell.Reset();
	for (const TPair<uint32, FNavmesh>& It : G.Navmesh)
		ByCell.FindOrAdd(It.Value.World ? NavKey(It.Value.World, It.Value.Grid.X, It.Value.Grid.Y) : uint64(It.Value.Cell)).Add(It.Key);
}

FVector3f FNavGraph::Centre(uint32 Mesh, int32 Tri) const
{
	const FNavmesh& M = Game->Navmesh[Mesh]; const FNavmesh::FTri& T = M.Tris[Tri];
	return (M.Verts[T.V[0]] + M.Verts[T.V[1]] + M.Verts[T.V[2]]) / 3.f;
}

bool FNavGraph::Locate(uint32 World, const FVector3f& P, uint32& Mesh, int32& Tri, uint32 Cell) const
{
	float Best = FLT_MAX; Mesh = 0; Tri = -1;
	const int32 CX = FMath::FloorToInt(P.X / 4096.f), CY = FMath::FloorToInt(P.Y / 4096.f);
	auto Try = [&](const TArray<uint32>* Ms)
	{
		if (Ms) for (uint32 Id : *Ms)
		{
			const FNavmesh& M = Game->Navmesh[Id];
			for (int32 t = 0; t < M.Tris.Num(); ++t)
			{
				const FVector3f &A = M.Verts[M.Tris[t].V[0]], &B = M.Verts[M.Tris[t].V[1]], &C = M.Verts[M.Tris[t].V[2]];
				auto Side = [](const FVector3f& U, const FVector3f& V, const FVector3f& Q) { return (V.X - U.X) * (Q.Y - U.Y) - (V.Y - U.Y) * (Q.X - U.X); };
				const float S1 = Side(A, B, P), S2 = Side(B, C, P), S3 = Side(C, A, P);
				const bool bIn = (S1 >= 0 && S2 >= 0 && S3 >= 0) || (S1 <= 0 && S2 <= 0 && S3 <= 0);
				const float Off = FVector3f::Dist((A + B + C) / 3.f, P);
				if (!bIn && Off > 256.f) continue;                                            // a point more than 256 units from any triangle is a miss (OpenSky navigation.md; their pick)
				const float D = bIn ? FMath::Abs(P.Z - (A.Z + B.Z + C.Z) / 3.f) : 1e6f + Off;   // inside first (nearest height), else nearest centre
				if (D < Best) { Best = D; Mesh = Id; Tri = t; }
			}
		}
	};
	if (World) { for (int32 dx = -1; dx <= 1; ++dx) for (int32 dy = -1; dy <= 1; ++dy) Try(ByCell.Find(NavKey(World, CX + dx, CY + dy))); }
	else if (Cell) Try(ByCell.Find(uint64(Cell)));
	else for (const TPair<uint64, TArray<uint32>>& It : ByCell) if ((It.Key >> 32) == 0) Try(&It.Value);   // ponytail: interiors search every interior navmesh; by cell when interiors load
	return Tri >= 0;
}

bool FNavGraph::Path(uint32 World, const FVector3f& From, const FVector3f& To, TArray<FVector3f>& Out, int32* Visited, uint32 Cell) const
{
	Out.Reset();
	uint32 M0, M1; int32 T0, T1;
	if (!Locate(World, From, M0, T0, Cell) || !Locate(World, To, M1, T1, Cell)) return false;
	auto Key = [](uint32 M, int32 T) { return (uint64(M) << 16) | uint16(T); };
	const FVector3f Goal = Centre(M1, T1);
	TMap<uint64, float> Cost; TMap<uint64, uint64> From_;
	struct FOpen { float F; uint64 K; bool operator<(const FOpen& O) const { return F < O.F; } };
	TArray<FOpen> Heap; Heap.HeapPush({FVector3f::Dist(Centre(M0, T0), Goal), Key(M0, T0)});
	Cost.Add(Key(M0, T0), 0);
	int32 N = 0; bool bFound = false;
	while (Heap.Num() && N < 200000)
	{
		FOpen O; Heap.HeapPop(O, EAllowShrinking::No); ++N;
		const uint32 M = uint32(O.K >> 16); const int32 T = int32(O.K & 0xFFFF);
		if (M == M1 && T == T1) { bFound = true; break; }
		const FNavmesh& Nm = Game->Navmesh[M]; const FNavmesh::FTri& Tr = Nm.Tris[T];
		const float G0 = Cost[O.K]; const FVector3f C0 = Centre(M, T);
		for (int32 k = 0; k < 3; ++k)
		{
			uint32 NM = M; int32 NT = Tr.E[k];
			if (Tr.Flags & (1 << k))
			{
				if (!Nm.Links.IsValidIndex(Tr.E[k]) || Nm.Links[Tr.E[k]].Type != 0) continue;   // portals only (0 = Portal in xEdit)
				NM = Nm.Links[Tr.E[k]].Mesh; NT = Nm.Links[Tr.E[k]].Tri;
				const FNavmesh* O2 = Game->Navmesh.Find(NM);
				if (!O2 || !O2->Tris.IsValidIndex(NT)) continue;
			}
			else if (NT < 0 || !Nm.Tris.IsValidIndex(NT)) continue;
			const FVector3f C1 = Centre(NM, NT);
			const float G1 = G0 + FVector3f::Dist(C0, C1);
			const uint64 K1 = Key(NM, NT);
			if (const float* Had = Cost.Find(K1); Had && *Had <= G1) continue;
			Cost.Add(K1, G1); From_.Add(K1, O.K);
			Heap.HeapPush({G1 + FVector3f::Dist(C1, Goal), K1});
		}
	}
	if (Visited) *Visited = N;
	if (!bFound) return false;
	// The triangles' chain, then the path pulled tight through the edges they share (the "funnel": the shortest line inside the
	// chain, turning only at edge corners). Centre to centre went far off the road on big triangles (MQ101: the cart horse ~420
	// units west of where real Skyrim drives it, the cart into rocks). ponytail: no keep-off-the-edge margin (agent radius) yet
	// (tried 2026-11-06: the cart's half width, 86, made MQ101's cart flip sooner at its first bend).
	TArray<uint64> Chain; for (uint64 K = Key(M1, T1);; K = From_[K]) { Chain.Insert(K, 0); if (K == Key(M0, T0)) break; }
	TArray<TPair<FVector3f, FVector3f>> Portal; Portal.Add({From, From});      // (left, right) as seen going along the chain
	for (int32 i = 0; i + 1 < Chain.Num(); ++i)
	{
		const uint32 Ma = uint32(Chain[i] >> 16), Mb = uint32(Chain[i + 1] >> 16); const int32 Ta = int32(Chain[i] & 0xFFFF), Tb = int32(Chain[i + 1] & 0xFFFF);
		const FNavmesh& Nm = Game->Navmesh[Ma]; const FNavmesh::FTri& Tr = Nm.Tris[Ta];
		int32 Edge = -1;
		for (int32 k = 0; k < 3 && Edge < 0; ++k)
		{
			if (Tr.Flags & (1 << k)) { if (Nm.Links.IsValidIndex(Tr.E[k]) && Nm.Links[Tr.E[k]].Mesh == Mb && Nm.Links[Tr.E[k]].Tri == Tb) Edge = k; }
			else if (Ma == Mb && Tr.E[k] == Tb) Edge = k;
		}
		if (Edge < 0) { const FVector3f C = Centre(Mb, Tb); Portal.Add({C, C}); continue; }   // edge not found: its centre (as before)
		FVector3f A = Nm.Verts[Tr.V[Edge]], B = Nm.Verts[Tr.V[(Edge + 1) % 3]];
		const FVector3f D = Centre(Mb, Tb) - Centre(Ma, Ta);
		if (D.X * (A.Y - Centre(Ma, Ta).Y) - D.Y * (A.X - Centre(Ma, Ta).X) < 0) Swap(A, B);   // A on the left of the way on
		Portal.Add({A, B});
	}
	Portal.Add({To, To});
	auto Cross = [](const FVector3f& A, const FVector3f& B, const FVector3f& C) { return (B.X - A.X) * (C.Y - A.Y) - (B.Y - A.Y) * (C.X - A.X); };   // > 0: C left of A->B
	FVector3f Apex = From, Left = From, Right = From; int32 Ai = 0, Li = 0, Ri = 0;
	Out.Add(From);
	for (int32 i = 1; i < Portal.Num() && i < 100000; ++i)
	{
		const FVector3f& Pl = Portal[i].Key; const FVector3f& Pr = Portal[i].Value;
		if (Cross(Apex, Right, Pr) >= 0)                                           // right side tightens
		{
			if (Apex.Equals(Right) || Cross(Apex, Left, Pr) < 0) { Right = Pr; Ri = i; }
			else { Out.Add(Left); Apex = Left; Ai = Li; Right = Apex; Ri = Ai; i = Ai; continue; }   // crossed the left side: turn at its corner
		}
		if (Cross(Apex, Left, Pl) <= 0)                                            // left side tightens
		{
			if (Apex.Equals(Left) || Cross(Apex, Right, Pl) > 0) { Left = Pl; Li = i; }
			else { Out.Add(Right); Apex = Right; Ai = Ri; Left = Apex; Li = Ai; i = Ai; continue; }
		}
	}
	if (!Out.Last().Equals(To)) Out.Add(To);
	// Then pulled straight wherever the navmesh allows: the funnel is only as good as the A* chain (centre to centre), which on a
	// road's long thin triangles can be the row next to the straight line; the funnel then bends round that row's corners
	// (MQ101 cart horse: 4-6 point routes, 75-120 units off the road, where real Skyrim drives marker to marker in a straight
	// line: 10 units off it on average, 42 at most; devbench 2026-11-06).
	for (int32 i = 0; i + 2 < Out.Num(); ++i)
	{
		int32 j = Out.Num() - 1;
		while (j > i + 1 && !Straight(World, Out[i], Out[j], Cell)) --j;
		if (j > i + 1) Out.RemoveAt(i + 1, j - i - 1);
	}
	return true;
}

bool FNavGraph::Straight(uint32 World, const FVector3f& From, const FVector3f& To, uint32 Cell) const
{
	uint32 M; int32 T;
	if (!Locate(World, From, M, T, Cell)) return false;
	float At = 0;                                                                   // how far along From -> To we are (0..1), in the triangle (M, T)
	for (int32 n = 0; n < 4096; ++n)
	{
		const FNavmesh& Nm = Game->Navmesh[M]; const FNavmesh::FTri& Tr = Nm.Tris[T];
		{
			auto Side = [](const FVector3f& U, const FVector3f& V, const FVector3f& Q) { return (V.X - U.X) * (Q.Y - U.Y) - (V.Y - U.Y) * (Q.X - U.X); };
			const FVector3f &A = Nm.Verts[Tr.V[0]], &B = Nm.Verts[Tr.V[1]], &C = Nm.Verts[Tr.V[2]];
			const float S1 = Side(A, B, To), S2 = Side(B, C, To), S3 = Side(C, A, To);
			if ((S1 >= 0 && S2 >= 0 && S3 >= 0) || (S1 <= 0 && S2 <= 0 && S3 <= 0)) return true;   // To is in this triangle
		}
		int32 Exit = -1; float Next = 2;
		for (int32 k = 0; k < 3; ++k)                                               // the first edge the line crosses on from here
		{
			const FVector3f& A = Nm.Verts[Tr.V[k]]; const FVector3f& B = Nm.Verts[Tr.V[(k + 1) % 3]];
			const float D = (To.X - From.X) * (B.Y - A.Y) - (To.Y - From.Y) * (B.X - A.X);
			if (FMath::Abs(D) < 1e-6f) continue;                                    // along the edge
			const float t = ((A.X - From.X) * (B.Y - A.Y) - (A.Y - From.Y) * (B.X - A.X)) / D;   // along From -> To
			const float u = ((A.X - From.X) * (To.Y - From.Y) - (A.Y - From.Y) * (To.X - From.X)) / D;   // along A -> B
			if (u < -1e-3f || u > 1.001f || t <= At + 1e-4f) continue;
			if (t < Next) { Next = t; Exit = k; }
		}
		if (Exit < 0 || Next >= 1) return false;                                    // crosses no edge on before To, and To is not here: the line only touched a corner of this triangle
		if (Tr.Flags & (1 << Exit))                                                 // a link to another navmesh (portal) or off the mesh
		{
			if (!Nm.Links.IsValidIndex(Tr.E[Exit]) || Nm.Links[Tr.E[Exit]].Type != 0) return false;
			const uint32 NM = Nm.Links[Tr.E[Exit]].Mesh; const int32 NT = Nm.Links[Tr.E[Exit]].Tri;
			if (!Game->Navmesh.Contains(NM) || !Game->Navmesh[NM].Tris.IsValidIndex(NT)) return false;
			M = NM; T = NT;
		}
		else if (Tr.E[Exit] < 0 || !Nm.Tris.IsValidIndex(Tr.E[Exit])) return false;
		else T = Tr.E[Exit];
		At = Next;
	}
	return false;
}

// LIGH flag names and WTHR colour names below: taken as is from xEdit wbDefinitionsTES5.pas (TES5Edit, MPL-2.0; see NOTICE.md).
const TCHAR* GameFiles::LightFlags[14] = {TEXT("Dynamic"), TEXT("Can be Carried"), TEXT("Negative"), TEXT("Flicker"), TEXT("Random Anim Start"), TEXT("Off By Default"), TEXT("Flicker Slow"), TEXT("Pulse"), TEXT("Pulse Slow"),
	TEXT("Spot Light"), TEXT("Shadow Spotlight"), TEXT("Shadow Hemisphere"), TEXT("Shadow Omnidirectional"), TEXT("Portal-strict")};   // bit 4 name: unchecked (1 LIGH has it)
const TCHAR* GameFiles::WeatherColors[17] = {TEXT("Sky-Upper"), TEXT("Fog Near"), TEXT("Unknown"), TEXT("Ambient"), TEXT("Sunlight"), TEXT("Sun"), TEXT("Stars"), TEXT("Sky-Lower"), TEXT("Horizon"),
	TEXT("Effect Lighting"), TEXT("Cloud LOD Diffuse"), TEXT("Cloud LOD Ambient"), TEXT("Fog Far"), TEXT("Sky Statics"), TEXT("Water Multiplier"), TEXT("Sun Glare"), TEXT("Moon Glare")};

static FColor Col4(const uint8* P) { return FColor(P[0], P[1], P[2], P[3]); }   // red, green, blue, unused

bool GameFiles::Weather(const FRecordInfo& R, FWeather& Out)
{
	if (R.Sig != TEXT("WTHR")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S.Len() == 4 && S.EndsWith(TEXT("0TX")) && S[0] >= '0' && S[0] < '0' + 32) Out.Cloud[S[0] - '0'] = ZStr(P, L);   // layer k = '0' + k
		else if (S == TEXT("NAM1") && L >= 4) Out.CloudOff = U32(P);
		else if (S == TEXT("QNAM") || S == TEXT("RNAM")) FMemory::Memcpy(S[0] == 'Q' ? Out.CloudX : Out.CloudY, P, FMath::Min(L, 32));
		else if (S == TEXT("PNAM")) for (int32 k = 0; k < 32 * 4 && k * 4 + 4 <= L; ++k) Out.CloudColor[k / 4][k % 4] = Col4(P + k * 4);
		else if (S == TEXT("JNAM")) for (int32 k = 0; k < 32 * 4 && k * 4 + 4 <= L; ++k) Out.CloudAlpha[k / 4][k % 4] = F32(P + k * 4);
		else if (S == TEXT("NAM0")) { Out.Colors = FMath::Min(17, L / 16); for (int32 k = 0; k < Out.Colors * 4; ++k) Out.Color[k / 4][k % 4] = Col4(P + k * 4); }
		else if (S == TEXT("FNAM")) for (int32 k = 0; k < 8 && k * 4 + 4 <= L; ++k) Out.Fog[k] = F32(P + k * 4);
		else if (S == TEXT("DATA")) { Out.DataSize = L; FMemory::Memcpy(Out.Data, P, FMath::Min(L, 19)); }
		else if (S == TEXT("LNAM") && L >= 4) Out.Unknown = U32(P);
		else if (S == TEXT("MNAM") && L >= 4) Out.Precip = U32(P);
		else if (S == TEXT("NNAM") && L >= 4) Out.Effect = U32(P);
		else if (S == TEXT("IMSP") || S == TEXT("HNAM")) for (int32 k = 0; k < 4 && k * 4 + 4 <= L; ++k) (S[0] == 'I' ? Out.Imagespace : Out.Volumetric)[k] = U32(P + k * 4);
		else if (S == TEXT("TNAM") && L >= 4) Out.Statics.Add(U32(P));
		else if (S == TEXT("SNAM") && L >= 8) Out.Sounds.Emplace(U32(P), U32(P + 4));
		else if (S == TEXT("MODL")) Out.Aurora = ZStr(P, L);
		else if (S == TEXT("DALC") && L >= 32 && Out.DalcCount < 4) { for (int32 k = 0; k < 7; ++k) Out.Dalc[Out.DalcCount][k] = Col4(P + k * 4); Out.DalcScale[Out.DalcCount++] = F32(P + 28); }
	});
	return true;
}

static void Picks(const uint8* P, int32 L, TArray<FWeatherPick>& Out) { for (int32 o = 0; o + 12 <= L; o += 12) Out.Add({U32(P + o), U32(P + o + 8), int32(U32(P + o + 4))}); }

bool GameFiles::Climate(const FRecordInfo& R, FClimate& Out)
{
	if (R.Sig != TEXT("CLMT")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("WLST")) Picks(P, L, Out.Weathers);
		else if (S == TEXT("FNAM")) Out.Sun = ZStr(P, L);
		else if (S == TEXT("GNAM")) Out.Glare = ZStr(P, L);
		else if (S == TEXT("MODL")) Out.Stars = ZStr(P, L);
		else if (S == TEXT("TNAM") && L >= 6) { FMemory::Memcpy(Out.Timing, P, 6); Out.bTiming = true; }
	});
	return true;
}

bool GameFiles::Imagespace(const FRecordInfo& R, FImagespace& Out)
{
	if (R.Sig != TEXT("IMGS")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("HNAM")) for (int32 k = 0; k < 9 && k * 4 + 4 <= L; ++k) Out.Hdr[k] = F32(P + k * 4);
		else if (S == TEXT("CNAM")) for (int32 k = 0; k < 3 && k * 4 + 4 <= L; ++k) Out.Cine[k] = F32(P + k * 4);
		else if (S == TEXT("TNAM") && L >= 16) { Out.TintAmount = F32(P); Out.Tint = FLinearColor(F32(P + 4), F32(P + 8), F32(P + 12)); }
		else if (S == TEXT("ENAM") && L >= 56)                            // old layout: HDR 7 (no White / Eye Adapt Strength), cinematic 3, tint 4
		{
			const int32 To[7] = {0, 1, 2, 3, 4, 6, 7};
			for (int32 k = 0; k < 7; ++k) Out.Hdr[To[k]] = F32(P + k * 4);
			for (int32 k = 0; k < 3; ++k) Out.Cine[k] = F32(P + 28 + k * 4);
			Out.TintAmount = F32(P + 40); Out.Tint = FLinearColor(F32(P + 44), F32(P + 48), F32(P + 52));
		}
		else if (S == TEXT("DNAM") && L >= 12) { for (int32 k = 0; k < 3; ++k) Out.Dof[k] = F32(P + k * 4); Out.bDof = true; if (L >= 16) { Out.DofSky = U16(P + 14); Out.bDofSky = true; } }
	});
	return true;
}

bool GameFiles::ImagespaceMod(const FRecordInfo& R, FImagespaceMod& Out)
{
	if (R.Sig != TEXT("IMAD")) return false;
	auto Keys = [](const uint8* P, int32 L, TArray<FImadKey>& K, bool bColor)
	{
		const int32 N = bColor ? 20 : 8;
		for (int32 o = 0; o + N <= L; o += N) { FImadKey& Ky = K.AddDefaulted_GetRef(); Ky.Time = F32(P + o); Ky.V.R = F32(P + o + 4); if (bColor) { Ky.V.G = F32(P + o + 8); Ky.V.B = F32(P + o + 12); Ky.V.A = F32(P + o + 16); } }
	};
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		const uint8* Sg = P - 6;                                          // the subrecord's own 4 name bytes: HDR names start with a control byte
		if (Sg[1] == 'I' && Sg[2] == 'A' && Sg[3] == 'D')
		{
			const int32 k = Sg[0] & 0x3F, Add = Sg[0] >> 6;              // 0x00 + k multiply, 0x40 + k add
			if (k < 21 && Sg[0] < 0x80) Keys(P, L, Out.Curve[k][Add], false);
		}
		else if (S == TEXT("DNAM")) Out.Dnam = TArray<uint8>(P, L);
		else if (S == TEXT("BNAM")) Keys(P, L, Out.Blur, false);
		else if (S == TEXT("VNAM")) Keys(P, L, Out.DoubleVision, false);
		else if (S == TEXT("TNAM")) Keys(P, L, Out.Tint, true);
		else if (S == TEXT("NAM3")) Keys(P, L, Out.Fade, true);
		else if (S == TEXT("RNAM")) Keys(P, L, Out.Radial[0], false);
		else if (S == TEXT("SNAM")) Keys(P, L, Out.Radial[1], false);
		else if (S == TEXT("UNAM")) Keys(P, L, Out.Radial[2], false);
		else if (S == TEXT("NAM1")) Keys(P, L, Out.Radial[3], false);
		else if (S == TEXT("NAM2")) Keys(P, L, Out.Radial[4], false);
		else if (S == TEXT("WNAM")) Keys(P, L, Out.Dof[0], false);
		else if (S == TEXT("XNAM")) Keys(P, L, Out.Dof[1], false);
		else if (S == TEXT("YNAM")) Keys(P, L, Out.Dof[2], false);
		else if (S == TEXT("NAM4")) Keys(P, L, Out.MotionBlur, false);
	});
	return true;
}

bool GameFiles::Water(const FRecordInfo& R, FWater& Out)
{
	if (R.Sig != TEXT("WATR")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DNAM")) for (int32 o = 0; o + 4 <= L; o += 4) Out.Dnam.Add(U32(P + o));
		else if (S == TEXT("ANAM") && L >= 1) Out.Opacity = P[0];
		else if (S == TEXT("FNAM") && L >= 1) { Out.Flags = P[0]; Out.bFlags = true; }
		else if (S == TEXT("SNAM") && L >= 4) Out.Sound = U32(P);
		else if (S == TEXT("INAM") && L >= 4) Out.Imagespace = U32(P);
		else if (S == TEXT("TNAM") && L >= 4) Out.Material = U32(P);
		else if ((S == TEXT("NAM0") || S == TEXT("NAM1")) && L >= 12) for (int32 k = 0; k < 3; ++k) (S[3] == '0' ? Out.LinVel : Out.AngVel)[k] = F32(P + k * 4);
		else if (S.StartsWith(TEXT("NAM")) && S[3] >= '2' && S[3] <= '5') Out.Noise[S[3] - '2'] = ZStr(P, L);
	});
	return true;
}

bool GameFiles::Region(const FRecordInfo& R, FRegion& Out)
{
	if (R.Sig != TEXT("REGN")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("WNAM") && L >= 4) Out.World = U32(P);
		else if (S == TEXT("RDAT") && L >= 6) { FRegionData& D = Out.Entries.AddDefaulted_GetRef(); D.Type = U32(P); D.Flags = P[4]; D.Priority = P[5]; if (L >= 8) { D.Unknown[0] = P[6]; D.Unknown[1] = P[7]; } }
		else if (S == TEXT("RDWT") && Out.Entries.Num()) Picks(P, L, Out.Entries.Last().Weathers);
		// layout follows xEdit's REGN RDMO / RDSA definitions in wbDefinitionsTES5.pas (TES5Edit, MPL-2.0), written fresh, no xEdit file copied; checked against the game's files
		else if (S == TEXT("RDMO") && L >= 4 && Out.Entries.Num()) Out.Entries.Last().Music = U32(P);
		else if (S == TEXT("RDSA") && Out.Entries.Num()) for (int32 o = 0; o + 12 <= L; o += 12) Out.Entries.Last().Sounds.Add({U32(P + o), U32(P + o + 4), F32(P + o + 8)});
	});
	return true;
}

// ---- Texture swaps, destruction, furniture, cell extras: layouts follow xEdit's definitions in wbDefinitionsTES5.pas (TES5Edit, MPL-2.0), written fresh, no xEdit file copied; checked against the game's files (DumpRefs -Fields counts, -Extras lines) ----

static void AltList(const FGameData& G, int32 Plugin, const uint8* P, int32 L, TArray<FAltTexture>& Out)   // wbAlternateTexture: count, then (3D name as uint32 length + text, TXST, 3D index)
{
	if (L < 4) return;
	const int32 Count = int32(U32(P)); int32 o = 4;
	for (int32 i = 0; i < Count && o + 4 <= L; ++i)
	{
		const int32 N = int32(U32(P + o)); o += 4;
		if (N < 0 || o + N + 8 > L) return;
		FAltTexture& A = Out.AddDefaulted_GetRef();
		A.Shape = ZStr(P + o, N); o += N;
		A.Txst = G.Global(Plugin, U32(P + o)); A.Index = int32(U32(P + o + 4)); o += 8;
		if (const FRecordInfo* T = G.Records.Find(A.Txst))
			for (int32 t = 0; t < 8; ++t) { FString Tex; const FString Want = FString::Printf(TEXT("TX%02d"), t); GameFiles::ForSub(T->Raw, [&](const FString& S, const uint8* Q, int32 M) { if (S == Want) Tex = ZStr(Q, M); }); A.Tex.Add(Tex); }
	}
}

TArray<FAltTexture> GameFiles::AltTextures(const FGameData& G, const FRecordInfo& R, const TCHAR* Sub)
{
	TArray<FAltTexture> Out;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == Sub) AltList(G, R.Plugin, P, L, Out); });   // MO*S bytes stay file-relative in every record kind
	return Out;
}

bool GameFiles::Destructible(const FGameData& G, const FRecordInfo& R, FDestructible& Out)
{
	bool bDest = false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("DEST") && L >= 6) { Out.Health = int32(U32(P)); Out.Count = P[4]; Out.bVats = P[5] != 0; bDest = true; }
		else if (S == TEXT("DSTD") && L >= 20)
		{
			FDestructible::FStage& St = Out.Stages.AddDefaulted_GetRef();
			St.HealthPct = P[0]; St.Index = P[1]; St.ModelStage = P[2]; St.Flags = P[3]; St.SelfDps = int32(U32(P + 4));
			St.Explosion = G.Global(R.Plugin, U32(P + 8)); St.Debris = G.Global(R.Plugin, U32(P + 12)); St.DebrisCount = int32(U32(P + 16));
		}
		else if (S == TEXT("DMDL") && Out.Stages.Num()) Out.Stages.Last().Model = ZStr(P, L);
		else if (S == TEXT("DMDS") && Out.Stages.Num()) AltList(G, R.Plugin, P, L, Out.Stages.Last().Alt);
	});
	return bDest;
}

bool GameFiles::Furniture(const FRecordInfo& R, FFurniture& Out, const FGameData* G)
{
	if (R.Sig != TEXT("FURN")) return false;
	int32 Mk = -1;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (S == TEXT("WBDT") && L >= 2) { Out.Bench = P[0]; Out.Skill = int8(P[1]); }
		else if (S == TEXT("FNPR") && L >= 4) Out.Markers.Add({U16(P), U16(P + 2)});   // marker type (sit / lean / sleep), entry points (front, behind, right, left, up)
		else if (S == TEXT("MNAM") && L >= 4) Out.Seats = U32(P);
		else if (S == TEXT("FNAM") && L >= 2) Out.FFlags = U16(P);
		else if (S == TEXT("ENAM") && L >= 4) Mk = int32(U32(P));
		else if (S == TEXT("NAM0") && L >= 4 && Mk >= 0) Out.EntryOff.Add(Mk, U16(P + 2));
		else if (S == TEXT("FNMK") && L >= 4 && Mk >= 0) Out.SeatKeyword.Add(Mk, G ? G->Global(R.Plugin, U32(P)) : U32(P));
	});
	return true;
}

bool GameFiles::CellExtra(const FRecordInfo& R, FCellExtra& Out)     // FormIDs made load-order when the plugin was read
{
	if (R.Sig != TEXT("CELL")) return false;
	ForSub(R.Raw, [&](const FString& S, const uint8* P, int32 L)
	{
		if (L < 4) return;
		if (S == TEXT("XCAS")) Out.Acoustic = U32(P); else if (S == TEXT("XCMO")) Out.Music = U32(P); else if (S == TEXT("XCCM")) Out.SkyRegion = U32(P);
		else if (S == TEXT("XILL")) Out.LockList = U32(P); else if (S == TEXT("XEZN")) Out.Zone = U32(P);
	});
	return true;
}

bool GameFiles::SunTimes(const FGameData& G, uint32 World, float Out[4])     // CLMT TNAM bytes 0..3 in 10-minute steps (UESP; unchecked vs xEdit)
{
	uint32 Clmt = 0; bool bOk = false;
	if (const FRecordInfo* W = G.Records.Find(World)) ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == TEXT("CNAM") && N >= 4) Clmt = U32(P); });
	if (const FRecordInfo* C = Clmt ? G.Records.Find(Clmt) : nullptr) ForSub(C->Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == TEXT("TNAM") && N >= 4) { for (int32 k = 0; k < 4; ++k) Out[k] = P[k] / 6.f; bOk = true; } });
	return bOk;
}

// ---- Localized text (.strings files) ----

FString FGameData::Text(int32 Plugin, const uint8* P, int32 L) const
{
	if (Files.IsValidIndex(Plugin) && Files[Plugin].bLocalized && L == 4)
	{
		const FString* S = Strings.Find((uint64(Plugin) << 32) | U32(P));
		return S ? *S : (U32(P) ? FString::Printf(TEXT("<string %08X missing>"), U32(P)) : FString());
	}
	return Cp1252(P, L);
}

static FString GameLanguage(const FString& Data)
{
	const FString Ini = GameIni(Data, TEXT("sLanguage="));
	FString Lang = TEXT("english");
	if (const int32 At = Ini.Find(TEXT("sLanguage=")); At != INDEX_NONE) { Lang = Ini.Mid(At + 10); int32 End; if (Lang.FindChar(TEXT('\n'), End)) Lang.LeftInline(End); Lang = Lang.TrimStartAndEnd().ToLower(); }
	return Lang;
}

int32 GameFiles::LoadStrings(FGameData& G, const FString& Data, const TArray<FBsa>& Arcs, const TMap<FString, int32>& Where)
{
	const FString Lang = GameLanguage(Data); int32 Read = 0;
	for (int32 p = 0; p < G.Plugins.Num(); ++p)
	{
		if (!G.Files.IsValidIndex(p) || !G.Files[p].bLocalized) continue;
		for (const TCHAR* Ext : {TEXT("strings"), TEXT("dlstrings"), TEXT("ilstrings")})
		{
			const FString Name = FString::Printf(TEXT("strings\\%s_%s.%s"), *FPaths::GetBaseFilename(G.Plugins[p]).ToLower(), *Lang, Ext);
			TArray<uint8> B;
			if (!FFileHelper::LoadFileToArray(B, *FPaths::Combine(Data, Name.Replace(TEXT("\\"), TEXT("/"))), FILEREAD_Silent))   // a loose file wins over the archives
			{ const int32* At = Where.Find(Name); if (!At || !Arcs[*At].Read(Name, B)) continue; }
			if (B.Num() < 8) continue;
			const uint32 Count = U32(B.GetData()); const int64 Base = 8 + int64(Count) * 8;   // UESP "String Table File Format": count, data size, (id, offset) x count, data
			if (Base > B.Num()) continue;
			const bool bLen = FCString::Strcmp(Ext, TEXT("strings")) != 0;   // dl / il: uint32 length first
			for (uint32 k = 0; k < Count; ++k)
			{
				const uint32 Id = U32(B.GetData() + 8 + k * 8); int64 O = Base + U32(B.GetData() + 12 + k * 8);
				if (bLen) O += 4;
				if (O >= B.Num()) continue;
				G.Strings.Add((uint64(p) << 32) | Id, Cp1252(B.GetData() + O, int32(B.Num() - O)));
			}
			++Read;
		}
	}
	return Read;
}

