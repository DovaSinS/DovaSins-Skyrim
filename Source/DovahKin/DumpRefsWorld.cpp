// DumpRefsWorld.cpp: world, lighting, flow, weather, sounds and grass readers against xEdit's exports in the lab. Shared bits: DumpRefsParts.h.
#include "DumpRefsParts.h"

int32 TestWorld(const FGameData& G, const FString& Lab, const FString& Data)
{
	TMap<FString, const FRecordInfo*> ByEdid;
	for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("LIGH")) ByEdid.Add(R.Value.Edid, &R.Value);
	TArray<FString> Rows;
	FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("xedit"), TEXT("lights.jsonl")));
	TSet<FString> Seen; int32 Same = 0, Diff = 0, NoBase = 0;
	for (const FString& Row : Rows)
	{
		auto Field = [&](const TCHAR* K) { const FString Key = FString::Printf(TEXT("\"%s\":"), K); int32 A = Row.Find(Key); if (A < 0) return FString(); A += Key.Len();
			if (Row[A] == '"') { const int32 B = Row.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, A + 1); return Row.Mid(A + 1, B - A - 1); }
			if (Row[A] == '[') { const int32 B = Row.Find(TEXT("]"), ESearchCase::CaseSensitive, ESearchDir::FromStart, A); return Row.Mid(A + 1, B - A - 1); }
			int32 B = A; while (B < Row.Len() && Row[B] != ',' && Row[B] != '}') ++B; return Row.Mid(A, B - A); };
		const FString Base = Field(TEXT("base"));
		if (Base.IsEmpty() || Seen.Contains(Base)) continue;
		Seen.Add(Base);
		const FRecordInfo* const* R = ByEdid.Find(Base);
		FLight L;
		if (!R || !GameFiles::Light(**R, L)) { ++NoBase; continue; }
		const FString Mine = FString::Printf(TEXT("%u|%u,%u,%u|%u|%.3f"), L.Radius, L.Color.R, L.Color.G, L.Color.B, L.Flags, L.Fade);
		const FString Theirs = FString::Printf(TEXT("%s|%s|%s|%.3f"), *Field(TEXT("radius")), *Field(TEXT("rgb")), *Field(TEXT("flags")), FCString::Atof(*Field(TEXT("fade"))));
		if (Mine == Theirs) ++Same; else { if (++Diff <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  light %s: mine %s, xEdit %s"), *Base, *Mine, *Theirs); }
	}
	UE_LOG(LogDumpRefs, Display, TEXT("lights: %d light kinds match xEdit, %d differ, %d not found"), Same, Diff, NoBase);

	uint32 Tamriel = 0;
	for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) Tamriel = R.Key;
	TMap<FIntPoint, FLandCell> Land;
	int32 Water = 0, WaterOwn = 0, Cells = 0, Layers = 0, MaxLayers = 0, NoTex = 0;
	TSet<uint32> Ltex;
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
	{
		if (R.Value.Sig != TEXT("CELL") || R.Value.World != Tamriel) continue;
		FIntPoint Grid; uint32 Flags; float H;
		if (!GameFiles::Cell(R.Value, Grid, Flags, H)) continue;
		++Cells; Water += (Flags & 2) != 0; WaterOwn += (Flags & 2) && H != FLT_MAX;
		if (Grid.X >= 4 && Grid.X <= 6 && Grid.Y >= -12 && Grid.Y <= -10)     // Riverwood
		{
			FLandCell RL; const TArray<uint8>* RD = G.Land.Find(R.Key);
			float Lo = 0, Hi = 0; if (RD && GameFiles::Land(*RD, RL)) { Lo = FMath::Min(RL.Height); Hi = FMath::Max(RL.Height); }
			UE_LOG(LogDumpRefs, Display, TEXT("  cell %d %d %s: flags %X, water %s, ground %.0f..%.0f"), Grid.X, Grid.Y, *R.Value.Edid, Flags, H == FLT_MAX ? TEXT("world default") : *FString::SanitizeFloat(H), Lo, Hi);
			if (RD && RL.Height.Num())
			{
				TMap<FString, float> Use;                                  // texture -> summed opacity (base = 289 per quadrant)
				for (int q = 0; q < 4; ++q) Use.FindOrAdd(RL.Base[q] ? GameFiles::Texture(G, RL.Base[q], 0) : TEXT("(default)")) += 289;
				for (const FLandCell::FLayer& Y : RL.Layers) { float W = 0; for (float o : Y.Opacity) W += o; Use.FindOrAdd(GameFiles::Texture(G, Y.Tex, 0)) += W; }
				Use.ValueSort([](float A, float B) { return A > B; });
				FString T; for (const TPair<FString, float>& U : Use) T += FString::Printf(TEXT("%s %.0f, "), *FPaths::GetBaseFilename(U.Key), U.Value);
				UE_LOG(LogDumpRefs, Display, TEXT("    textures: %s"), *T);
			}
		}
		const TArray<uint8>* D = G.Land.Find(R.Key);
		FLandCell L;
		if (!D || !GameFiles::Land(*D, L)) continue;
		Layers += L.Layers.Num();
		int32 PerQ[4] = {}; for (const FLandCell::FLayer& Y : L.Layers) { MaxLayers = FMath::Max(MaxLayers, ++PerQ[Y.Quad]); Ltex.Add(Y.Tex); }
		for (uint32 B : L.Base) Ltex.Add(B);
		Land.Add(Grid, MoveTemp(L));
	}
	for (uint32 T : Ltex) if (T && GameFiles::Texture(G, T, 0).IsEmpty()) ++NoTex;
	int32 SeamOk = 0, SeamBad = 0;
	for (const TPair<FIntPoint, FLandCell>& C : Land)
		if (const FLandCell* E = Land.Find(C.Key + FIntPoint(1, 0)))    // east neighbour: my column 32 = its column 0
			for (int y = 0; y < 33; ++y) (FMath::Abs(C.Value.Height[y * 33 + 32] - E->Height[y * 33]) < 0.5f ? SeamOk : SeamBad)++;
	FString Wd;
	if (const FRecordInfo* W = G.Records.Find(Tamriel))
		GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DNAM") && L >= 8) { float A, B; FMemory::Memcpy(&A, P, 4); FMemory::Memcpy(&B, P + 4, 4); Wd = FString::Printf(TEXT("land %.0f, water %.0f"), A, B); } });
	UE_LOG(LogDumpRefs, Display, TEXT("Tamriel: %d cells, %d with land (%d extra layers, max %d in one quadrant, %d ground textures, %d without a texture), %d with water (%d own height), default %s"),
		Cells, Land.Num(), Layers, MaxLayers, Ltex.Num(), NoTex, Water, WaterOwn, *Wd);
	int32 NOk = 0, NBad = 0;
	for (const TPair<FIntPoint, FLandCell>& C : Land)
		if (const FLandCell* N = Land.Find(C.Key + FIntPoint(0, 1)))    // north neighbour: my row 32 = its row 0
			for (int x = 0; x < 33; ++x) (FMath::Abs(C.Value.Height[32 * 33 + x] - N->Height[x]) < 0.5f ? NOk : NBad)++;
	UE_LOG(LogDumpRefs, Display, TEXT("land seams east-west: %d points match, %d differ; south-north: %d match, %d differ"), SeamOk, SeamBad, NOk, NBad);

	int32 RoadN = 0;                                                     // roads in Riverwood: their height against the ground under them
	for (const TPair<uint32, FRef>& F : G.Refs)
	{
		const FRecordInfo* B = G.Records.Find(F.Value.Base);
		if (!B || !B->Model.ToLower().Contains(TEXT("roads\\")) || F.Value.Pos[0] < 4 * 4096 || F.Value.Pos[0] >= 7 * 4096 || F.Value.Pos[1] < -12 * 4096 || F.Value.Pos[1] >= -9 * 4096) continue;
		const FIntPoint K(FMath::FloorToInt(F.Value.Pos[0] / 4096), FMath::FloorToInt(F.Value.Pos[1] / 4096));
		const FLandCell* L = Land.Find(K);
		if (!L || RoadN++ >= 8) continue;
		const int32 X = FMath::Clamp(FMath::RoundToInt((F.Value.Pos[0] - K.X * 4096) / 128), 0, 32), Y = FMath::Clamp(FMath::RoundToInt((F.Value.Pos[1] - K.Y * 4096) / 128), 0, 32);
		UE_LOG(LogDumpRefs, Display, TEXT("  road %s at %.0f %.0f: road z %.0f, ground z %.0f"), *B->Model, F.Value.Pos[0], F.Value.Pos[1], F.Value.Pos[2], L->Height[Y * 33 + X]);
	}
	for (const TPair<uint32, FRecordInfo>& R : G.Records)                // Riverwood: where the inn's inside door sends you
		if (R.Value.Sig == TEXT("CELL") && R.Value.Edid == TEXT("RiverwoodSleepingGiantInn"))
			for (const TPair<uint32, FRef>& F : G.Refs)
				if (F.Value.Cell == R.Key && F.Value.Door)
					if (const FRef* Out = G.Refs.Find(F.Value.Door))
						UE_LOG(LogDumpRefs, Display, TEXT("Riverwood inn door outside at %.0f %.0f %.0f (cell %s)"), Out->Pos[0], Out->Pos[1], Out->Pos[2],
							G.Records.Contains(Out->Cell) ? *G.Records[Out->Cell].Edid : TEXT("?"));
	if (!Data.IsEmpty())                                                 // which way the game splits each ground square: road points must sit on top
	{
		TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, G.Plugins, Arcs, Where);
		TMap<FString, TArray<FVector3f>> Pts;
		// ground height at game x, y for split k: 0 = SW-NE always, 1 = NW-SE always, 2 = checkerboard, 3 = checkerboard the other way
		auto Z = [&](float X, float Y, int32 k, bool& bOk)
		{
			const FIntPoint K(FMath::FloorToInt(X / 4096), FMath::FloorToInt(Y / 4096));
			const FLandCell* L = Land.Find(K); bOk = L != nullptr; if (!L) return 0.f;
			const float Gx = (X - K.X * 4096) / 128, Gy = (Y - K.Y * 4096) / 128;
			const int32 i = FMath::Min(int32(Gx), 31), j = FMath::Min(int32(Gy), 31);
			const float u = Gx - i, v = Gy - j;
			const float h00 = L->Height[j * 33 + i], h10 = L->Height[j * 33 + i + 1], h01 = L->Height[(j + 1) * 33 + i], h11 = L->Height[(j + 1) * 33 + i + 1];
			bool bSwNe = k == 0 || (k == 2 && (i + j) % 2 == 0) || (k == 3 && (i + j) % 2 == 1);
			if (bSwNe) return u >= v ? h00 + u * (h10 - h00) + v * (h11 - h10) : h00 + v * (h01 - h00) + u * (h11 - h01);
			return u + v <= 1 ? h00 + u * (h10 - h00) + v * (h01 - h00) : h11 + (1 - u) * (h01 - h11) + (1 - v) * (h10 - h11);
		};
		int64 Under[4] = {}, Total = 0; int32 Refs = 0;
		for (const TPair<uint32, FRef>& F : G.Refs)
		{
			const FRecordInfo* B = G.Records.Find(F.Value.Base);
			const FRecordInfo* C = G.Records.Find(F.Value.Cell);
			if (!B || !C || C->World != Tamriel || (F.Value.Flags & 0x20) || !B->Model.ToLower().Contains(TEXT("roads\\"))) continue;
			const FString M = (TEXT("meshes\\") + B->Model).ToLower().Replace(TEXT("/"), TEXT("\\"));
			if (!Pts.Contains(M))
			{
				TArray<uint8> Bytes; FNif N; FString E;
				TArray<FVector3f>& P = Pts.Add(M);
				if (const int32* A = Where.Find(M)) if (Arcs[*A].Read(M, Bytes) && N.Parse(Bytes, E)) for (const FNifShape& S : N.Shapes) if (S.Textures.Num() && S.Textures[0].ToLower().Contains(TEXT("roads\\road"))) P.Append(S.Pos);   // the cobble part only
			}
			const double Deg[3] = {F.Value.Rot[0] * 180.0 / PI, F.Value.Rot[1] * 180.0 / PI, F.Value.Rot[2] * 180.0 / PI};
			double Lc[3], Ro[3];
			GameXform::ToUE(F.Value.Pos, Deg, Lc, Ro);
			const FTransform T(FRotator(Ro[0], Ro[1], Ro[2]), FVector(Lc[0], Lc[1], Lc[2]), FVector(F.Value.Scale));
			++Refs;
			for (const FVector3f& P : Pts[M])
			{
				const FVector W = T.TransformPosition(FVector(P.X * GameXform::CM, -P.Y * GameXform::CM, P.Z * GameXform::CM));   // same as the game loader
				const float X = W.X / GameXform::CM, Y = -W.Y / GameXform::CM, H = W.Z / GameXform::CM;
				bool bOk; Z(X, Y, 0, bOk); if (!bOk) continue;
				++Total;
				for (int32 k = 0; k < 4; ++k) Under[k] += H < Z(X, Y, k, bOk) - 1.f;
			}
		}
		UE_LOG(LogDumpRefs, Display, TEXT("ground split: %d roads, %lld road points; under the ground by 1+ units: SW-NE %lld, NW-SE %lld, checker A %lld, checker B %lld"),
			Refs, Total, Under[0], Under[1], Under[2], Under[3]);
	}
	return SeamBad ? 1 : 0;
}

// "key":"value" pairs of one export row (every value is quoted in these exports). Backslashes in keys come back single;
// bValues: in values too (file paths), else values stay as written.
static TMap<FString, FString> Pairs(const FString& Row, bool bValues = false)
{
	TMap<FString, FString> X;
	for (int32 i = 0; (i = Row.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, i)) >= 0;)
	{
		const int32 Ke = Row.Find(TEXT("\":\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, i + 1); if (Ke < 0) break;
		int32 Ve = Ke + 3; while (Ve < Row.Len() && Row[Ve] != '"') Ve += Row[Ve] == '\\' ? 2 : 1;   // \x = one escaped character (a path may end in \\)
		const FString V = Row.Mid(Ke + 3, Ve - Ke - 3);
		X.Add(Row.Mid(i + 1, Ke - i - 1).Replace(TEXT("\\\\"), TEXT("\\")), bValues ? V.Replace(TEXT("\\\\"), TEXT("\\")).Replace(TEXT("\\\""), TEXT("\"")) : V);
		i = Ve + 1;
	}
	return X;
}

// Interior lighting check: every interior CELL's XCLL + LTMP and every LGTM's DATA against xEdit's export
// (<lab>\lighting.jsonl, xedit\export_lighting.pas), field by field in xEdit's own names and formatting.
// The inherit flags are learned: for each xEdit flag name, the XCLL bit that is set exactly when xEdit lists it.
int32 TestLighting(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("lighting.jsonl")))) { UE_LOG(LogDumpRefs, Error, TEXT("no lighting.jsonl")); return 1; }
	TMap<FString, uint32> Cells, Lgtm;
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
	{
		if (R.Value.Sig == TEXT("CELL") && !R.Value.World && !R.Value.Edid.IsEmpty()) Cells.Add(R.Value.Edid, R.Key);
		else if (R.Value.Sig == TEXT("LGTM")) Lgtm.Add(R.Value.Edid, R.Key);
	}
	auto Mine = [](const FCellLight& L, bool bCell)                            // my values under xEdit's names
	{
		TMap<FString, FString> M;
		auto Col = [&M](const FString& N, const FColor& C) { M.Add(N + TEXT("\\Red"), FString::FromInt(C.R)); M.Add(N + TEXT("\\Green"), FString::FromInt(C.G)); M.Add(N + TEXT("\\Blue"), FString::FromInt(C.B)); M.Add(N + TEXT("\\Unused"), FString::Printf(TEXT("%02X"), C.A)); };
		auto F = [&M](const FString& N, float V) { M.Add(N, FString::Printf(TEXT("%.6f"), V)); };
		Col(TEXT("Ambient Color"), L.Ambient); Col(TEXT("Directional Color"), L.Directional); Col(TEXT("Fog Color Near"), L.FogNear);
		F(TEXT("Fog Near"), L.FogNearDist); F(TEXT("Fog Far"), L.FogFarDist);
		M.Add(TEXT("Directional Rotation XY"), FString::FromInt(L.RotXY)); M.Add(TEXT("Directional Rotation Z"), FString::FromInt(L.RotZ));
		F(TEXT("Directional Fade"), L.DirFade); F(bCell ? TEXT("Fog Clip Distance") : TEXT("Fog Clip Dist"), L.FogClip); F(TEXT("Fog Power"), L.FogPower);
		const TCHAR* Ax[6] = {TEXT("X+"), TEXT("X-"), TEXT("Y+"), TEXT("Y-"), TEXT("Z+"), TEXT("Z-")};
		for (int32 k = 0; k < 6; ++k) Col(FString(TEXT("Ambient Colors\\Directional\\")) + Ax[k], L.Dalc[k]);
		Col(TEXT("Ambient Colors\\Specular"), L.Specular); F(TEXT("Ambient Colors\\Scale"), L.DalcScale);
		Col(TEXT("Fog Color Far"), L.FogFar); F(TEXT("Fog Max"), L.FogMax);
		F(bCell ? TEXT("Light Fade Begin") : TEXT("Light Fade Distances\\Start"), L.FadeBegin); F(bCell ? TEXT("Light Fade End") : TEXT("Light Fade Distances\\End"), L.FadeEnd);
		return M;
	};
	int32 Same = 0, Diff = 0, Missing = 0, Rec = 0, TplSame = 0, TplDiff = 0, Short = 0;
	TMap<FString, TArray<int32>> FlagHits;                                     // xEdit flag name -> per bit: rows where (bit set) == (name listed)
	TArray<TPair<uint32, TSet<FString>>> Listed;                              // per cell row: my inherit bits, xEdit's flag names
	TArray<int32> Sizes;
	int32 CellRows = 0;
	for (const FString& Row : Rows)
	{
		TMap<FString, FString> X = Pairs(Row);
		const bool bCell = X.FindRef(TEXT("kind")) == TEXT("cell");
		if (!bCell && X.FindRef(TEXT("kind")) != TEXT("ltmp")) continue;
		const uint32* Id = (bCell ? Cells : Lgtm).Find(X.FindRef(TEXT("id")));
		FCellLight L;
		if (!Id || !GameFiles::CellLight(G.Records[*Id], L))
		{
			FString Subs; if (Id) GameFiles::ForSub(G.Records[*Id].Raw, [&](const FString& S, const uint8*, int32 N) { Subs += FString::Printf(TEXT(" %s %d"), *S, N); });
			if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s %s (%s; subrecords:%s; xEdit Fog Near %s)"), *X.FindRef(TEXT("kind")), *X.FindRef(TEXT("id")), Id ? TEXT("record found") : TEXT("no record"), *Subs, *X.FindRef(TEXT("Fog Near")));
			continue;
		}
		++Rec; Sizes.AddUnique(L.Size);
		for (const TPair<FString, FString>& M : Mine(L, bCell))
		{
			const FString* T = X.Find(M.Key);
			if (!T && L.Size < 92) { ++Short; continue; }                        // a group past the end of a short DATA: xEdit lists it empty, without its parts
			if (!T) { if (++Diff <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  %s %s: xEdit has no %s"), *X[TEXT("kind")], *X[TEXT("id")], *M.Key); continue; }
			if (T->IsEmpty() && L.Size < 92) { ++Short; continue; }          // past the end of a short DATA: empty in xEdit, 0 here
			if (*T == M.Value) ++Same; else if (++Diff <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  %s %s %s: mine %s, xEdit %s"), *X[TEXT("kind")], *X[TEXT("id")], *M.Key, *M.Value, **T);
		}
		if (!bCell) continue;
		++CellRows;
		const FRecordInfo* Tp = L.Template ? G.Records.Find(L.Template) : nullptr;
		(Tp ? Tp->Edid : FString()) == X.FindRef(TEXT("ltmp")) ? ++TplSame : ++TplDiff;
		TSet<FString>& Names = Listed.Emplace_GetRef(L.Inherit, TSet<FString>()).Value;
		for (const TPair<FString, FString>& K : X) if (K.Key.StartsWith(TEXT("Inherits\\"))) { Names.Add(K.Key.Mid(9)); FlagHits.FindOrAdd(K.Key.Mid(9)).SetNumZeroed(32); }
	}
	UE_LOG(LogDumpRefs, Display, TEXT("lighting: %d records (XCLL / DATA sizes %s), %d values match xEdit, %d differ, %d past a short DATA, %d not found; templates (LTMP) %d match, %d differ"),
		Rec, *FString::JoinBy(Sizes, TEXT(" "), [](int32 S) { return FString::FromInt(S); }), Same, Diff, Short, Missing, TplSame, TplDiff);
	for (const TPair<uint32, TSet<FString>>& C : Listed)                       // per cell: each bit against each listed name
		for (TPair<FString, TArray<int32>>& F : FlagHits)
			for (int32 b = 0; b < 32; ++b) F.Value[b] += ((C.Key >> b) & 1) == C.Value.Contains(F.Key);
	uint32 Known = 0;
	for (const TPair<FString, TArray<int32>>& F : FlagHits)                     // a flag name is learned when one bit agrees on every cell row
	{
		int32 Bit = -1; for (int32 b = 0; b < 32; ++b) if (F.Value[b] == CellRows) Bit = b;
		if (Bit >= 0) Known |= 1u << Bit;
		UE_LOG(LogDumpRefs, Display, TEXT("  inherit flag \"%s\" = bit %d (agrees on %d of %d cells)"), *F.Key, Bit, Bit >= 0 ? F.Value[Bit] : FMath::Max(F.Value), CellRows);
	}
	int32 Unknown = 0;
	for (const TPair<FString, uint32>& C : Cells) { FCellLight L; if (GameFiles::CellLight(G.Records[C.Value], L) && (L.Inherit & ~Known)) ++Unknown; }
	int32 Interiors = 0, WithXcll = 0; for (const TPair<FString, uint32>& C : Cells) { ++Interiors; FCellLight L; WithXcll += GameFiles::CellLight(G.Records[C.Value], L); }
	UE_LOG(LogDumpRefs, Display, TEXT("lighting: %d interior cells with an editor ID, %d have XCLL (xEdit rows: %d); %d cells set inherit bits not named above"), Interiors, WithXcll, CellRows, Unknown);
	return Diff || Missing || TplDiff ? 1 : 0;
}

// Flow map check: the game's per-cell flow maps (textures\water\skyrim.esm\flow.<x>.<y>.dds, 32-bit, red / green vary) against our own data.
// Vector: each cell's mean (2 red - 1, 2 green - 1) must point toward neighbour cells whose water is lower (water runs down): the 8 sign / axis
// choices are scored, the right one agrees on (nearly) all. Picture: the rows of a map run north->south or south->north: the map's still
// texels (|v| < 0.1) should sit on dry land (ground above the water height, LAND), scored for both.
int32 TestFlow(const FGameData& G, const FString& Data)
{
	TArray<FBsa> Arcs; TMap<FString, int32> Where; GameFiles::OpenArchives(Data, G.Plugins, Arcs, Where);
	uint32 World = 0; float WorldWater = FLT_MAX;
	for (const TPair<uint32, FRecordInfo>& R : G.Records) if (R.Value.Sig == TEXT("WRLD") && R.Value.Edid == TEXT("Tamriel")) World = R.Key;
	if (const FRecordInfo* W = G.Records.Find(World)) GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DNAM") && L >= 8) FMemory::Memcpy(&WorldWater, P + 4, 4); });
	TMap<FIntPoint, float> WaterOf; TMap<FIntPoint, uint32> CellOf;
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
	{
		FIntPoint Grid; uint32 Flags; float Wh;
		if (R.Value.Sig != TEXT("CELL") || R.Value.World != World || !GameFiles::Cell(R.Value, Grid, Flags, Wh)) continue;
		CellOf.Add(Grid, R.Key);
		if (Flags & 2) WaterOf.Add(Grid, Wh == FLT_MAX ? WorldWater : Wh);
	}
	struct FMap { FIntPoint Grid; FVector2f Mean; TArray<FVector2f> V; };
	TArray<FMap> Maps; int32 Fmt = -1, Size = 0;
	for (const TPair<FString, int32>& W : Where)
	{
		if (!W.Key.StartsWith(TEXT("textures\\water\\skyrim.esm\\flow."))) continue;
		TArray<FString> P; W.Key.LeftChop(4).ParseIntoArray(P, TEXT("."));          // textures\water\skyrim, esm\flow, x, y
		if (P.Num() < 4) continue;
		TArray<uint8> B; if (!Arcs[W.Value].Read(W.Key, B)) continue;
		TUniquePtr<UE::DDS::FDDSFile> D(UE::DDS::FDDSFile::CreateFromDDSInMemory(B.GetData(), B.Num()));
		if (!D || D->Mips.IsEmpty() || D->Mips[0].DataSize < int64(D->Width) * D->Height * 4) continue;
		Fmt = int32(D->DXGIFormat); Size = D->Width;
		FMap& M = Maps.AddDefaulted_GetRef(); M.Grid = FIntPoint(FCString::Atoi(*P[2]), FCString::Atoi(*P[3])); M.Mean = FVector2f::ZeroVector;
		const uint8* Px = D->Mips[0].Data;
		for (uint32 i = 0; i < D->Width * D->Height; ++i) { const FVector2f V(Px[i * 4 + 2] / 255.f * 2 - 1, Px[i * 4 + 1] / 255.f * 2 - 1); M.V.Add(V); M.Mean += V / float(D->Width * D->Height); }   // bytes B G R A
	}
	UE_LOG(LogDumpRefs, Display, TEXT("flow: %d maps (%d x %d, dxgi %d), %d Tamriel cells with water"), Maps.Num(), Size, Size, Fmt, WaterOf.Num());
	const TCHAR* Names[8] = {TEXT("x=+R y=+G"), TEXT("x=+R y=-G"), TEXT("x=-R y=+G"), TEXT("x=-R y=-G"), TEXT("x=+G y=+R"), TEXT("x=+G y=-R"), TEXT("x=-G y=+R"), TEXT("x=-G y=-R")};
	auto Hyp = [](int32 h, const FVector2f& V) { FVector2f A = h < 4 ? V : FVector2f(V.Y, V.X); if (h & 2) A.X = -A.X; if (h & 1) A.Y = -A.Y; return A; };
	int32 Agree[8] = {}, Pairs = 0;
	for (const FMap& M : Maps)
	{
		const float* Here = WaterOf.Find(M.Grid); if (!Here || M.Mean.Size() < 0.05f) continue;
		for (int32 dx = -1; dx <= 1; ++dx) for (int32 dy = -1; dy <= 1; ++dy)
		{
			const float* There = (dx || dy) ? WaterOf.Find(M.Grid + FIntPoint(dx, dy)) : nullptr;
			if (!There || FMath::Abs(*Here - *There) < 1 || !Maps.ContainsByPredicate([&](const FMap& O) { return O.Grid == M.Grid + FIntPoint(dx, dy); })) continue;   // river to river, different water heights
			const FVector2f Down = FVector2f(dx, dy).GetSafeNormal() * (*There < *Here ? 1.f : -1.f);
			++Pairs; for (int32 h = 0; h < 8; ++h) Agree[h] += FVector2f::DotProduct(Hyp(h, M.Mean), Down) > 0;
		}
	}
	for (int32 h = 0; h < 8; ++h) UE_LOG(LogDumpRefs, Display, TEXT("  vector %s: points down to the lower water in %d of %d neighbour pairs"), Names[h], Agree[h], Pairs);
	int64 StillDry[2] = {}, Still[2] = {}, Moving[2] = {}, MovingDry[2] = {};
	for (const FMap& M : Maps)
	{
		const uint32* C = CellOf.Find(M.Grid); const float* Wh = WaterOf.Find(M.Grid); FLandCell L;
		const TArray<uint8>* Raw = C ? G.Land.Find(*C) : nullptr;
		if (!Wh || !Raw || !GameFiles::Land(*Raw, L) || L.Height.Num() != 33 * 33) continue;
		for (int32 j = 0; j < Size; ++j) for (int32 i = 0; i < Size; ++i)
			for (int32 o = 0; o < 2; ++o)                                       // o 0: row 0 = north; 1: row 0 = south
			{
				const float u = (i + 0.5f) / Size, v = (j + 0.5f) / Size, n = o == 0 ? 1 - v : v;
				const float H = L.Height[FMath::Clamp(FMath::RoundToInt(n * 32), 0, 32) * 33 + FMath::Clamp(FMath::RoundToInt(u * 32), 0, 32)];
				const bool bDry = H > *Wh; const bool bStill = M.V[j * Size + i].Size() < 0.1f;
				(bStill ? Still : Moving)[o]++; (bStill ? StillDry : MovingDry)[o] += bDry;
			}
	}
	for (int32 o = 0; o < 2; ++o) UE_LOG(LogDumpRefs, Display, TEXT("  rows from the %s: still texels on dry land %.1f%%, moving texels on dry land %.1f%%"), o == 0 ? TEXT("north") : TEXT("south"),
		100.0 * StillDry[o] / FMath::Max<int64>(1, Still[o]), 100.0 * MovingDry[o] / FMath::Max<int64>(1, Moving[o]));
	return 0;
}

// Weather check: every WTHR, CLMT, REGN (its data headers + weather lists) and each WRLD's climate / water against xEdit's
// export (<lab>\weather.jsonl, xedit\export_lighting.pas), field by field in xEdit's own names. xEdit fields
// with no value of mine are listed by name (digits taken out) as "not read". Flag names are learned like the lighting check.
int32 TestWeather(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("weather.jsonl")))) { UE_LOG(LogDumpRefs, Error, TEXT("no weather.jsonl")); return 1; }
	{                                                                           // emittance (XEMI) on refs that are not lights: base -> what it points at (External_Emittance parts take their colour from it)
		TMap<FString, int32> By;
		for (const TPair<uint32, FRef>& R : G.Refs)
			if (R.Value.Emit)
			{
				const FRecordInfo* B = G.Records.Find(R.Value.Base); const FRecordInfo* E = G.Records.Find(R.Value.Emit);
				if (!B || B->Sig == TEXT("LIGH")) continue;
				By.FindOrAdd(FString::Printf(TEXT("%s %s -> %s %s"), *B->Sig, *B->Edid, E ? *E->Sig : TEXT("?"), E ? *E->Edid : TEXT("?")))++;
			}
		By.ValueSort([](int32 A, int32 B) { return A > B; });
		int32 n = 0; for (const TPair<FString, int32>& K : By) if (n++ < 40) UE_LOG(LogDumpRefs, Display, TEXT("XEMI on non-light: %5d  %s"), K.Value, *K.Key);
		UE_LOG(LogDumpRefs, Display, TEXT("XEMI on non-light: %d kinds"), By.Num());
	}
	auto Norm = [](const FString& V)                                           // "SkyrimClear [WTHR:0000081A]" / "NULL - Null Reference [00000000]" -> the FormID
	{
		const int32 B = V.Find(TEXT("["));                                    // also "[000138D8] <Error: Could not be resolved>"
		const int32 E = B < 0 ? -1 : V.Find(TEXT("]"), ESearchCase::CaseSensitive, ESearchDir::FromStart, B);
		return E - B >= 9 ? V.Mid(E - 8, 8) : V;
	};
	auto Hex = [](uint32 V) { return FString::Printf(TEXT("%08X"), V); };
	auto F6 = [](float V) { return FString::Printf(TEXT("%.6f"), V); };
	auto Bytes = [](const uint8* P, int32 N) { FString S; for (int32 k = 0; k < N; ++k) S += FString::Printf(TEXT("%s%02X"), k ? TEXT(" ") : TEXT(""), P[k]); return S; };
	auto Dup = [](const TCHAR* N, int32 k) { return k ? FString::Printf(TEXT("%s#%d"), N, k) : FString(N); };
	const TCHAR* Times[4] = {TEXT("Sunrise"), TEXT("Day"), TEXT("Sunset"), TEXT("Night")};
	TMap<FString, uint32> ByEdid; for (const TPair<uint32, FRecordInfo>& R : G.Records) if (!R.Value.Edid.IsEmpty()) ByEdid.Add(R.Value.Sig + R.Value.Edid, R.Key);
	int32 Same = 0, Diff = 0, Missing = 0; TMap<FString, int32> Recs, NotRead; TMap<uint32, TSet<FString>> RegionTypes;
	TArray<uint8> WaterFlagRows; TArray<TPair<uint8, FString>> WaterFlags;                     // water flags: each name must be one bit that every row agrees on
	TArray<TPair<uint8, TSet<FString>>> FlagRows; TSet<FString> FlagNames; TMap<FString, int32> DiffBy; TMap<uint32, TSet<FString>> SoundTypes;
	TMap<FString, TArray<TPair<uint32, TSet<FString>>>> BitRows;                  // IMAD flags fields: (value, names xEdit lists) per record
	for (const FString& Row : Rows)
	{
		TMap<FString, FString> X = Pairs(Row, true);
		const FString Sig = X.FindRef(TEXT("sig")), Id = X.FindRef(TEXT("id"));
		if (Sig.IsEmpty()) continue;                                         // the rest of a row xEdit broke with a new line (IMGS depth of field "No Sky", new line, " Radius 3")
		TMap<FString, FString> M;                                              // mine, in xEdit's names
		if (Sig == TEXT("WRLD"))
		{
			const uint32* W = ByEdid.Find(TEXT("WRLD") + Id);
			uint32 Cl = 0, Wa = 0; if (W) GameFiles::ForSub(G.Records[*W].Raw, [&](const FString& S, const uint8* P, int32 L) { if (L >= 4 && S == TEXT("CNAM")) FMemory::Memcpy(&Cl, P, 4); if (L >= 4 && S == TEXT("NAM2")) FMemory::Memcpy(&Wa, P, 4); });
			auto Ed = [&](uint32 F) { const FRecordInfo* R = F ? G.Records.Find(F) : nullptr; return R ? R->Edid : FString(); };
			if (!W) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  no record: WRLD %s"), *Id); continue; }
			M.Add(TEXT("climate"), Ed(Cl)); M.Add(TEXT("water"), Ed(Wa));
		}
		else if (Sig == TEXT("REFR"))                                            // a placed light: its own radius and emittance
		{
			const FRef* R = G.Refs.Find(FParse::HexNumber(*X.FindRef(TEXT("form"))));
			if (!R) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  no ref: %s"), *X.FindRef(TEXT("form"))); continue; }
			M.Add(TEXT("base"), G.Records.FindRef(R->Base).Edid); M.Add(TEXT("XRDS"), R->Radius ? F6(R->Radius) : FString()); M.Add(TEXT("XEMI"), R->Emit ? Hex(R->Emit) : FString());
		}
		else
		{
			const FRecordInfo* R = G.Records.Find(FParse::HexNumber(*X.FindRef(TEXT("form"))));
			if (!R || R->Sig != Sig) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  no record: %s %s %s"), *Sig, *Id, *X.FindRef(TEXT("form"))); continue; }
			TSet<FString> Has; GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8*, int32) { Has.Add(S); });
			if (Sig == TEXT("WTHR"))
			{
				FWeather W; GameFiles::Weather(*R, W);
				for (int32 k = 0; k < 32; ++k) if (!W.Cloud[k].IsEmpty()) M.Add(FString::Printf(TEXT("%c0TX - Cloud Texture Layer #%d"), TCHAR('0' + k), k), W.Cloud[k]);
				for (int32 k = 0; k < 32; ++k) if ((W.CloudOff >> k) & 1) M.Add(FString::Printf(TEXT("NAM1 - Disabled Cloud Layers\\%d"), k), TEXT("1"));
				auto Col = [&M](const FString& N, const FColor& C, const TCHAR* Last = TEXT("Unused")) { M.Add(N + TEXT("\\Red"), FString::FromInt(C.R)); M.Add(N + TEXT("\\Green"), FString::FromInt(C.G)); M.Add(N + TEXT("\\Blue"), FString::FromInt(C.B)); if (Last) M.Add(N + TEXT("\\") + Last, FString::Printf(TEXT("%02X"), C.A)); };
				for (int32 k = 0; k < 32; ++k)
				{
					if (Has.Contains(TEXT("QNAM"))) M.Add(FString::Printf(TEXT("Cloud Speed\\QNAM - X Speed\\Layer #%d"), k), FString::Printf(TEXT("%.4f"), (W.CloudX[k] - 127) / 1270.f));
					if (Has.Contains(TEXT("RNAM"))) M.Add(FString::Printf(TEXT("Cloud Speed\\RNAM - Y Speed\\Layer #%d"), k), FString::Printf(TEXT("%.4f"), (W.CloudY[k] - 127) / 1270.f));
					for (int32 t = 0; t < 4; ++t)
					{
						if (Has.Contains(TEXT("PNAM"))) Col(FString::Printf(TEXT("PNAM - Cloud Colors\\Layer #%d\\%s"), k, Times[t]), W.CloudColor[k][t]);
						if (Has.Contains(TEXT("JNAM"))) M.Add(FString::Printf(TEXT("JNAM - Cloud Alphas\\Layer #%d\\%s"), k, Times[t]), F6(W.CloudAlpha[k][t]));
					}
				}
				for (int32 c = W.Colors; c < 17 && Has.Contains(TEXT("NAM0")); ++c) M.Add(FString(TEXT("NAM0 - Weather Colors\\")) + GameFiles::WeatherColors[c], FString());   // past the end of a short NAM0: listed empty
				for (int32 c = 0; c < W.Colors; ++c) for (int32 t = 0; t < 4; ++t) Col(FString::Printf(TEXT("NAM0 - Weather Colors\\%s\\%s"), GameFiles::WeatherColors[c], Times[t]), W.Color[c][t]);
				const TCHAR* FogN[8] = {TEXT("Day - Near"), TEXT("Day - Far"), TEXT("Night - Near"), TEXT("Night - Far"), TEXT("Day - Power"), TEXT("Night - Power"), TEXT("Day - Max"), TEXT("Night - Max")};
				if (Has.Contains(TEXT("FNAM"))) for (int32 k = 0; k < 8; ++k) M.Add(FString(TEXT("FNAM - Fog Distance\\")) + FogN[k], F6(W.Fog[k]));
				if (W.DataSize >= 19)
				{
					const uint8* D = W.Data; const FString P = TEXT("DATA - Data\\");
					const TCHAR* N[] = {TEXT("Wind Speed"), nullptr, nullptr, TEXT("Trans Delta"), TEXT("Sun Glare"), TEXT("Sun Damage"), TEXT("Precipitation - Begin Fade In"), TEXT("Precipitation - End Fade Out"),
						TEXT("Thunder/Lightning - Begin Fade In"), TEXT("Thunder/Lightning - End Fade Out"), TEXT("Thunder/Lightning - Frequency"), nullptr, nullptr, nullptr, nullptr, TEXT("Visual Effect - Begin"), TEXT("Visual Effect - End"), TEXT("Wind Direction"), TEXT("Wind Direction Range")};
					for (int32 k = 0; k < 19; ++k) if (N[k]) M.Add(P + N[k], FString::FromInt(D[k]));
					M.Add(P + TEXT("Unknown"), Bytes(D + 1, 2));
					Col(P + TEXT("Lightning Color"), FColor(D[12], D[13], D[14]), nullptr);
					TSet<FString> Listed; for (const TPair<FString, FString>& K : X) if (K.Key.StartsWith(P + TEXT("Flags\\"))) { Listed.Add(K.Key); FlagNames.Add(K.Key); }
					FlagRows.Emplace(D[11], Listed);                                 // judged at the end
					if (!D[11]) M.Add(P + TEXT("Flags"), FString::ChrN(64, '0'));
					for (const FString& K : Listed) M.Add(K, X[K]);                     // counted by the flag rule instead
				}
				if (Has.Contains(TEXT("LNAM"))) M.Add(TEXT("LNAM - Unknown"), Bytes(reinterpret_cast<const uint8*>(&W.Unknown), 4));
				if (Has.Contains(TEXT("MNAM"))) M.Add(TEXT("MNAM - Precipitation Type"), Hex(W.Precip));
				if (Has.Contains(TEXT("NNAM"))) M.Add(TEXT("NNAM - Visual Effect"), Hex(W.Effect));
				for (int32 t = 0; t < 4; ++t)
				{
					if (Has.Contains(TEXT("IMSP"))) M.Add(FString(TEXT("IMSP - Image Spaces\\")) + Times[t], Hex(W.Imagespace[t]));
					if (Has.Contains(TEXT("HNAM"))) M.Add(FString(TEXT("HNAM - Volumetric Lighting\\")) + Times[t], Hex(W.Volumetric[t]));
				}
				W.Statics.Sort();                                                  // xEdit lists them by FormID
				for (int32 k = 0; k < W.Statics.Num(); ++k) M.Add(TEXT("Sky Statics\\") + Dup(TEXT("TNAM - Static"), k), Hex(W.Statics[k]));
				for (int32 k = 0; k < W.Sounds.Num(); ++k)
				{
					const FString P = TEXT("Sounds\\") + Dup(TEXT("SNAM - Sound"), k) + TEXT("\\");
					M.Add(P + TEXT("Sound"), Hex(W.Sounds[k].Key));
					if (const FString* T = X.Find(P + TEXT("Type"))) { SoundTypes.FindOrAdd(W.Sounds[k].Value).Add(*T); M.Add(P + TEXT("Type"), *T); }   // name learned
				}
				if (Has.Contains(TEXT("MODL"))) M.Add(TEXT("Aurora\\Model\\MODL - Model FileName"), W.Aurora);
				GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("NAM2") || S == TEXT("NAM3")) M.Add(S + TEXT(" - Unused"), Bytes(P, L)); });
				const TCHAR* Ax[6] = {TEXT("X+"), TEXT("X-"), TEXT("Y+"), TEXT("Y-"), TEXT("Z+"), TEXT("Z-")};
				for (int32 t = 0; t < W.DalcCount; ++t)
				{
					const FString P = FString::Printf(TEXT("Directional Ambient Lighting Colors\\DALC - %s\\"), Times[t]);
					for (int32 k = 0; k < 6; ++k) Col(P + TEXT("Directional\\") + Ax[k], W.Dalc[t][k]);
					Col(P + TEXT("Specular"), W.Dalc[t][6]); M.Add(P + TEXT("Scale"), F6(W.DalcScale[t]));
				}
			}
			else if (Sig == TEXT("CLMT"))
			{
				FClimate C; GameFiles::Climate(*R, C);
				for (int32 k = 0; k < C.Weathers.Num(); ++k)
				{
					const FString P = TEXT("WLST - Weather Types\\") + Dup(TEXT("Weather Type"), k) + TEXT("\\");
					M.Add(P + TEXT("Weather"), Hex(C.Weathers[k].Weather)); M.Add(P + TEXT("Chance"), FString::FromInt(C.Weathers[k].Chance)); M.Add(P + TEXT("Global"), Hex(C.Weathers[k].Global));
				}
				if (Has.Contains(TEXT("FNAM"))) M.Add(TEXT("FNAM - Sun Texture"), C.Sun);
				if (Has.Contains(TEXT("GNAM"))) M.Add(TEXT("GNAM - Sun Glare Texture"), C.Glare);
				if (Has.Contains(TEXT("MODL"))) M.Add(TEXT("Model\\MODL - Model FileName"), C.Stars);
				const TCHAR* TN[6] = {TEXT("Sunrise\\Begin"), TEXT("Sunrise\\End"), TEXT("Sunset\\Begin"), TEXT("Sunset\\End"), TEXT("Volatility"), TEXT("Moons / Phase Length")};
				if (C.bTiming) for (int32 k = 0; k < 6; ++k) M.Add(FString(TEXT("TNAM - Timing\\")) + TN[k], FString::FromInt(C.Timing[k]));
			}
			else if (Sig == TEXT("REGN"))
			{
				FRegion Rg; GameFiles::Region(*R, Rg);
				if (Has.Contains(TEXT("WNAM"))) M.Add(TEXT("WNAM - Worldspace"), Hex(Rg.World));
				Rg.Entries.StableSort([](const FRegionData& A, const FRegionData& B) { return A.Type < B.Type; });   // xEdit lists the entries by type, each list by weather FormID
				for (int32 e = 0; e < Rg.Entries.Num(); ++e)
				{
					FRegionData& D = Rg.Entries[e]; const FString P = TEXT("Region Data Entries\\") + Dup(TEXT("Region Data Entry"), e) + TEXT("\\RDAT - Data Header\\");
					if (const FString* T = X.Find(P + TEXT("Type"))) { RegionTypes.FindOrAdd(D.Type).Add(*T); M.Add(P + TEXT("Type"), *T); }   // name learned: one number, one name
					if (!D.Flags) M.Add(P + TEXT("Flags"), FString::ChrN(64, '0'));
					for (int32 b = 0; b < 8; ++b) if ((D.Flags >> b) & 1) M.Add(P + (b ? FString::Printf(TEXT("Flags\\bit %d"), b) : FString(TEXT("Flags\\Override"))), TEXT("1"));
					M.Add(P + TEXT("Priority"), FString::FromInt(D.Priority)); M.Add(P + TEXT("Unknown"), Bytes(D.Unknown, 2));
					D.Weathers.StableSort([](const FWeatherPick& A, const FWeatherPick& B) { return A.Weather < B.Weather; });
					for (int32 k = 0; k < D.Weathers.Num(); ++k)
					{
						const FString Q = TEXT("Region Data Entries\\") + Dup(TEXT("Region Data Entry"), e) + TEXT("\\RDWT - Weather Types\\") + Dup(TEXT("Weather Type"), k) + TEXT("\\");
						M.Add(Q + TEXT("Weather"), Hex(D.Weathers[k].Weather)); M.Add(Q + TEXT("Chance"), FString::FromInt(D.Weathers[k].Chance)); M.Add(Q + TEXT("Global"), Hex(D.Weathers[k].Global));
					}
				}
			}
			else if (Sig == TEXT("IMGS"))
			{
				FImagespace I; GameFiles::Imagespace(*R, I);
				const TCHAR* HN[9] = {TEXT("Eye Adapt Speed"), TEXT("Bloom Blur Radius"), TEXT("Bloom Threshold"), TEXT("Bloom Scale"), TEXT("Receive Bloom Threshold"), TEXT("White"), TEXT("Sunlight Scale"), TEXT("Sky Scale"), TEXT("Eye Adapt Strength")};
				const TCHAR* CN[3] = {TEXT("Saturation"), TEXT("Brightness"), TEXT("Contrast")};
				if (Has.Contains(TEXT("HNAM"))) for (int32 k = 0; k < 9; ++k) M.Add(FString(TEXT("HNAM - HDR\\")) + HN[k], F6(I.Hdr[k]));
				if (Has.Contains(TEXT("CNAM"))) for (int32 k = 0; k < 3; ++k) M.Add(FString(TEXT("CNAM - Cinematic\\")) + CN[k], F6(I.Cine[k]));
				if (Has.Contains(TEXT("TNAM"))) { M.Add(TEXT("TNAM - Tint\\Amount"), F6(I.TintAmount)); const FColor T(FMath::RoundToInt(I.Tint.R * 255), FMath::RoundToInt(I.Tint.G * 255), FMath::RoundToInt(I.Tint.B * 255)); M.Add(TEXT("TNAM - Tint\\Color\\Red"), FString::FromInt(T.R)); M.Add(TEXT("TNAM - Tint\\Color\\Green"), FString::FromInt(T.G)); M.Add(TEXT("TNAM - Tint\\Color\\Blue"), FString::FromInt(T.B)); }   // colour floats 0..1, xEdit shows x 255
				if (Has.Contains(TEXT("ENAM")))                                  // old layout: xEdit (this build) names 10 floats, the last 4 (Tint in xEdit 4.1.6) one byte list
				{
					const FString P = TEXT("ENAM - ENAM\\unknown\\"); const int32 To[7] = {0, 1, 2, 3, 4, 6, 7};
					for (int32 k = 0; k < 7; ++k) M.Add(P + HN[To[k]], F6(I.Hdr[To[k]]));
					for (int32 k = 0; k < 3; ++k) M.Add(P + CN[k], F6(I.Cine[k]));
					const float Ti[4] = {I.TintAmount, I.Tint.R, I.Tint.G, I.Tint.B}; M.Add(P + TEXT("Unknown"), Bytes(reinterpret_cast<const uint8*>(Ti), 16));
				}
				if (I.bDof)
				{
					const TCHAR* DN[3] = {TEXT("Strength"), TEXT("Distance"), TEXT("Range")}; const FString P = TEXT("DNAM - Depth of Field\\");
					for (int32 k = 0; k < 3; ++k) M.Add(P + DN[k], F6(I.Dof[k]));
					GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* Q, int32 L) { if (S == TEXT("DNAM")) M.Add(P + TEXT("Unknown"), L >= 14 ? Bytes(Q + 12, 2) : FString()); });
					static const TMap<uint16, FString> Sky = {{16384, TEXT("Radius 0")}, {16672, TEXT("Radius 1")}, {16784, TEXT("Radius 2")}, {16848, TEXT("Radius 3")}, {16904, TEXT("Radius 4")}, {16936, TEXT("Radius 5")},
						{16968, TEXT("Radius 6")}, {17000, TEXT("Radius 7")}, {16576, TEXT("No Sky, Radius 0")}, {16736, TEXT("No Sky, Radius 1")}, {16816, TEXT("No Sky, Radius 2")}, {16880, TEXT("No Sky, Radius 3")},
						{16920, TEXT("No Sky, Radius 4")}, {16952, TEXT("No Sky, Radius 5")}, {16984, TEXT("No Sky, Radius 6")}, {17016, TEXT("No Sky, Radius 7")}};   // xEdit's enum (wbDefinitionsTES5.pas IMGS DNAM)
					M.Add(P + TEXT("Sky / Blur Radius"), !I.bDofSky ? FString() : Sky.Contains(I.DofSky) ? Sky[I.DofSky] : FString::FromInt(I.DofSky));
				}
			}
			else if (Sig == TEXT("IMAD"))
			{
				FImagespaceMod I; GameFiles::ImagespaceMod(*R, I);
				const TCHAR* HN[8] = {TEXT("Eye Adapt Speed"), TEXT("Bloom Blur Radius"), TEXT("Bloom Threshold"), TEXT("Bloom Scale"), TEXT("Target Lum Min"), TEXT("Target Lum Max"), TEXT("Sunlight Scale"), TEXT("Sky Scale")};
				const TCHAR* CN[3] = {TEXT("Saturation"), TEXT("Brightness"), TEXT("Contrast")};
				const FString D = TEXT("DNAM - Data Count\\");
				auto Learn = [&](const FString& F, uint32 V)                       // a flags field: each name xEdit lists must be one bit (judged at the end)
				{
					TSet<FString> Listed; for (const TPair<FString, FString>& K : X) if (K.Key.StartsWith(F + TEXT("\\"))) { Listed.Add(K.Key.Mid(F.Len() + 1)); M.Add(K.Key, K.Value); }
					if (!V) M.Add(F, FString::ChrN(64, '0'));
					BitRows.FindOrAdd(F).Emplace(V, Listed);
				};
				if (I.Dnam.Num() >= 244)
				{
					M.Add(D + TEXT("Animatable"), I.U(0) == 1 ? TEXT("True") : I.U(0) ? *FString::FromInt(I.U(0)) : TEXT("False"));
					M.Add(D + TEXT("Duration"), F6(I.F(FImagespaceMod::Duration)));
					for (int32 k = 0; k < 21; ++k)
					{
						const int32 Off = FImagespaceMod::Counts + k * 8;
						const FString Mn = k < 8 ? D + TEXT("HDR\\") + HN[k] + TEXT(" Mult") : k >= 17 && k < 20 ? D + TEXT("Cinematic\\") + CN[k - 17] + TEXT(" Mult") : D + FString::Printf(TEXT("Unknown%02X Mult"), k);
						const FString An = k < 8 ? D + TEXT("HDR\\") + HN[k] + TEXT(" Add") : k >= 17 && k < 20 ? D + TEXT("Cinematic\\") + CN[k - 17] + TEXT(" Add") : D + FString::Printf(TEXT("Unknown%02X Add"), 0x40 + k);
						M.Add(Mn, FString::FromInt(I.U(Off))); M.Add(An, FString::FromInt(I.U(Off + 4)));
					}
					const TPair<int32, const TCHAR*> Cn[] = {{176, TEXT("Tint Color")}, {180, TEXT("Blur Radius")}, {184, TEXT("Double Vision Strength")}, {188, TEXT("Radial Blur Strength")}, {192, TEXT("Radial Blur Ramp Up")}, {196, TEXT("Radial Blur Start")},
						{212, TEXT("DoF Strength")}, {216, TEXT("DoF Distance")}, {220, TEXT("DoF Range")}, {228, TEXT("Radial Blur Ramp Down")}, {232, TEXT("Radial Blur Down Start")}, {236, TEXT("Fade Color")}, {240, TEXT("Motion Blur Strength")}};
					for (const TPair<int32, const TCHAR*>& C : Cn) M.Add(D + C.Value, FString::FromInt(I.U(C.Key)));
					M.Add(D + TEXT("Radial Blur Center X"), F6(I.F(FImagespaceMod::RadialCenterX))); M.Add(D + TEXT("Radial Blur Center Y"), F6(I.F(FImagespaceMod::RadialCenterY)));
					M.Add(D + TEXT("DoF Use Target"), I.Dnam[FImagespaceMod::DofUseTarget] == 1 ? TEXT("True") : I.Dnam[FImagespaceMod::DofUseTarget] ? *FString::FromInt(I.Dnam[FImagespaceMod::DofUseTarget]) : TEXT("False"));
					M.Add(D + TEXT("Unused"), FString::FromInt(I.Dnam[FImagespaceMod::DofUnused] | (I.Dnam[FImagespaceMod::DofUnused + 1] << 8)));
					Learn(D + TEXT("Radial Blur Flags"), I.U(FImagespaceMod::RadialFlags)); Learn(D + TEXT("DoF Flags"), I.Dnam[FImagespaceMod::DofFlags]);
				}
				auto Curve = [&](const FString& P, const TArray<FImadKey>& K, bool bColor)
				{
					for (int32 i = 0; i < K.Num(); ++i)
					{
						const FString Q = P + FString::Printf(TEXT("\\Data #%d\\"), i);
						M.Add(Q + TEXT("Time"), F6(K[i].Time));
						if (!bColor) { M.Add(Q + TEXT("Value"), F6(K[i].V.R)); continue; }
						const float* C = &K[i].V.R; const TCHAR* Part[4] = {TEXT("Red"), TEXT("Green"), TEXT("Blue"), TEXT("Alpha")};
						for (int32 c = 0; c < 4; ++c) M.Add(Q + TEXT("Value\\") + Part[c], FString::FromInt(FMath::RoundToInt(C[c] * 255)));   // colour floats 0..1, xEdit shows x 255
					}
				};
				for (int32 k = 0; k < 21; ++k)                                     // xEdit shows the name byte as 'a' + k (multiply) / '@' + k (add)
				{
					const FString Mu = FString::Printf(TEXT("%cIAD - "), TCHAR('a' + k)), Ad = FString::Printf(TEXT("%cIAD - "), TCHAR('@' + k));
					const FString P = k < 8 ? FString(TEXT("HDR\\")) + HN[k] + TEXT("\\") : k >= 17 && k < 20 ? FString(TEXT("Cinematic\\")) + CN[k - 17] + TEXT("\\") : k == 20 ? FString(TEXT("Cinematic\\Unused\\")) : FString();
					const bool bUsed = k < 8 || (k >= 17 && k < 20);
					Curve(P + Mu + (bUsed ? TEXT("Mult") : TEXT("Unused")), I.Curve[k][0], false); Curve(P + Ad + (bUsed ? TEXT("Add") : TEXT("Unused")), I.Curve[k][1], false);
				}
				Curve(TEXT("BNAM - Blur Radius"), I.Blur, false); Curve(TEXT("VNAM - Double Vision Strength"), I.DoubleVision, false);
				Curve(TEXT("TNAM - Tint Color"), I.Tint, true); Curve(TEXT("NAM3 - Fade Color"), I.Fade, true);
				const TCHAR* RN[5] = {TEXT("RNAM - Strength"), TEXT("SNAM - Ramp Up"), TEXT("UNAM - Start"), TEXT("NAM1 - Ramp Down"), TEXT("NAM2 - Down Start")};
				for (int32 k = 0; k < 5; ++k) Curve(FString(TEXT("Radial Blur\\")) + RN[k], I.Radial[k], false);
				const TCHAR* DN[3] = {TEXT("WNAM - Strength"), TEXT("XNAM - Distance"), TEXT("YNAM - Range")};
				for (int32 k = 0; k < 3; ++k) Curve(FString(TEXT("Depht of Field\\")) + DN[k], I.Dof[k], false);   // "Depht": xEdit's own spelling
				Curve(TEXT("NAM4 - Motion Blur Strength"), I.MotionBlur, false);
			}
			else if (Sig == TEXT("WATR"))
			{
				FWater Wa; GameFiles::Water(*R, Wa);
				int32 k = -1; FString Last;                                      // DNAM: xEdit's fields in its order, one 4-byte value each (a colour's 4 parts share one)
				for (const TPair<FString, FString>& K : X)
				{
					if (!K.Key.StartsWith(TEXT("DNAM - Visual Data\\"))) continue;
					const FString Rest = K.Key.Mid(19); int32 Sl; const bool bCol = Rest.FindChar('\\', Sl);
					const FString Field = bCol ? Rest.Left(Sl) : Rest;
					if (Field != Last || !bCol) { ++k; Last = Field; }
					const uint32 Wd = Wa.Dnam.IsValidIndex(k) ? Wa.Dnam[k] : 0; float Fv; FMemory::Memcpy(&Fv, &Wd, 4);
					if (!Wa.Dnam.IsValidIndex(k)) { M.Add(K.Key, FString()); continue; }   // past the end of a short DNAM (57 values, no Flowmap Scale): xEdit lists it empty
					if (bCol) { const FColor Cl = Wa.C(k); const FString Part = Rest.Mid(Sl + 1); M.Add(K.Key, Part == TEXT("Red") ? FString::FromInt(Cl.R) : Part == TEXT("Green") ? FString::FromInt(Cl.G) : Part == TEXT("Blue") ? FString::FromInt(Cl.B) : FString::Printf(TEXT("%02X"), Cl.A)); }
					else M.Add(K.Key, K.Value.Contains(TEXT(".")) ? F6(Fv) : Bytes(reinterpret_cast<const uint8*>(&Wd), 4));
				}
				if (k + 1 < Wa.Dnam.Num()) { ++Diff; UE_LOG(LogDumpRefs, Display, TEXT("  WATR %s: DNAM %d values, xEdit lists %d"), *Id, Wa.Dnam.Num(), k + 1); }
				M.Add(TEXT("ANAM - Opacity"), FString::FromInt(Wa.Opacity));
				if (Wa.bFlags && !Wa.Flags) M.Add(TEXT("FNAM - Flags"), FString::ChrN(64, '0'));
				for (const TPair<FString, FString>& K : X) if (K.Key.StartsWith(TEXT("FNAM - Flags\\"))) { M.Add(K.Key, K.Value); WaterFlags.Emplace(Wa.Flags, K.Key.Mid(13)); }   // judged at the end
				WaterFlagRows.Add(Wa.Flags);
				if (Has.Contains(TEXT("SNAM"))) M.Add(TEXT("SNAM - Open Sound"), Hex(Wa.Sound));
				if (Has.Contains(TEXT("INAM"))) M.Add(TEXT("INAM - Image Space"), Hex(Wa.Imagespace));
				if (Has.Contains(TEXT("TNAM"))) M.Add(TEXT("TNAM - Material"), Hex(Wa.Material));
				const TCHAR* Ax[3] = {TEXT("X"), TEXT("Y"), TEXT("Z")};
				for (int32 a = 0; a < 3; ++a) { M.Add(FString(TEXT("NAM0 - Linear Velocity\\")) + Ax[a], F6(Wa.LinVel[a])); M.Add(FString(TEXT("NAM1 - Angular Velocity\\")) + Ax[a], F6(Wa.AngVel[a])); }
				const TCHAR* NN[4] = {TEXT("NAM2 - Noise Layer One - Noise Texture"), TEXT("NAM3 - Noise Layer Two - Noise Texture"), TEXT("NAM4 - Noise Layer Three - Noise Texture"), TEXT("NAM5 - Flow Normals - Noise Texture")};
				for (int32 n = 0; n < 4; ++n) if (Has.Contains(FString::Printf(TEXT("NAM%d"), n + 2))) M.Add(NN[n], Wa.Noise[n]);
				GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("GNAM")) M.Add(TEXT("GNAM - Unused"), Bytes(P, L)); if (S == TEXT("DATA")) M.Add(TEXT("DATA - Unused"), FString::FromInt(L >= 2 ? *(const uint16*)P : P[0])); });
			}
			else if (Sig == TEXT("LIGH"))
			{
				FLight Li; GameFiles::Light(*R, Li);
				const FString P = TEXT("DATA - DATA\\");
				M.Add(P + TEXT("Time"), FString::FromInt(Li.Time)); M.Add(P + TEXT("Radius"), FString::FromInt(Li.Radius));
				M.Add(P + TEXT("Color\\Red"), FString::FromInt(Li.Color.R)); M.Add(P + TEXT("Color\\Green"), FString::FromInt(Li.Color.G)); M.Add(P + TEXT("Color\\Blue"), FString::FromInt(Li.Color.B)); M.Add(P + TEXT("Color\\Unused"), FString::Printf(TEXT("%02X"), Li.Color.A));
				if (!Li.Flags) M.Add(P + TEXT("Flags"), FString::ChrN(64, '0'));
				for (int32 b = 0; b < 32; ++b) if ((Li.Flags >> b) & 1) M.Add(P + TEXT("Flags\\") + (b < UE_ARRAY_COUNT(GameFiles::LightFlags) ? GameFiles::LightFlags[b] : *FString::Printf(TEXT("bit %d"), b)), TEXT("1"));
				M.Add(P + TEXT("Falloff Exponent"), F6(Li.Falloff)); M.Add(P + TEXT("FOV"), F6(Li.Fov)); M.Add(P + TEXT("Near Clip"), F6(Li.NearClip));
				M.Add(P + TEXT("Flicker Effect\\Period"), F6(Li.FlickerPeriod / 100));   /* xEdit shows the stored number / 100 */ M.Add(P + TEXT("Flicker Effect\\Intensity Amplitude"), F6(Li.FlickerIntensity)); M.Add(P + TEXT("Flicker Effect\\Movement Amplitude"), F6(Li.FlickerMove));
				M.Add(P + TEXT("Value"), FString::FromInt(Li.Value)); M.Add(P + TEXT("Weight"), F6(Li.Weight)); M.Add(TEXT("FNAM - Fade value"), F6(Li.Fade));
			}
			else if (Sig == TEXT("CELL"))
			{
				uint32 Im = 0; GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XCIM") && L >= 4) FMemory::Memcpy(&Im, P, 4); });
				M.Add(TEXT("XCIM"), Hex(Im));
			}
			else continue;                                                       // SPGD: kept for the rain / snow check
		}
		Recs.FindOrAdd(Sig)++;
		for (const TPair<FString, FString>& K : M)
		{
			const FString* T = X.Find(K.Key);
			if (T && (Norm(*T) == K.Value || (K.Value.Contains(TEXT(".")) && FMath::Abs(FCString::Atod(**T) - FCString::Atod(*K.Value)) <= 2e-6 * FMath::Max(1.0, FMath::Abs(FCString::Atod(*K.Value)))))) { ++Same; continue; }   // floats: xEdit rounds the last digit its own way
			++Diff; if (++DiffBy.FindOrAdd(Sig) <= 8) UE_LOG(LogDumpRefs, Display, TEXT("  %s %s %s: mine \"%s\", xEdit \"%s\""), *Sig, *Id, *K.Key, *K.Value, T ? **T : TEXT("(none)"));
		}
		for (const TPair<FString, FString>& K : X)                                // xEdit fields I have no value for
		{
			if (M.Contains(K.Key) || K.Key == TEXT("sig") || K.Key == TEXT("id") || K.Key == TEXT("form") || K.Key == TEXT("parent") || K.Key.StartsWith(TEXT("Record Header\\")) || K.Key.StartsWith(TEXT("EDID"))) continue;
			if (Sig == TEXT("REGN") && !K.Key.Contains(TEXT("RDAT")) && !K.Key.Contains(TEXT("RDWT")) && !K.Key.StartsWith(TEXT("WNAM"))) continue;   // region areas, objects, sounds, map names: not this check
			if (K.Key.Contains(TEXT("MODT - Model Information")) || K.Key.StartsWith(TEXT("FULL - Name"))) continue;   // model texture hashes, names: not needed to draw
			FString Pat; for (TCHAR Ch : K.Key) if (!FChar::IsDigit(Ch)) Pat += Ch;
			if (!NotRead.Contains(Sig + TEXT(" ") + Pat)) UE_LOG(LogDumpRefs, Display, TEXT("  first not read: %s %s %s = \"%s\""), *Sig, *Id, *K.Key, *K.Value);
			NotRead.FindOrAdd(Sig + TEXT(" ") + Pat)++;
		}
	}
	UE_LOG(LogDumpRefs, Display, TEXT("weather: %s; %d values match xEdit, %d differ, %d records not found"),
		*FString::JoinBy(Recs, TEXT(", "), [](const TPair<FString, int32>& R) { return FString::Printf(TEXT("%d %s"), R.Value, *R.Key); }), Same, Diff, Missing);
	for (const FString& F : FlagNames)
	{
		int32 Hit[8] = {}; for (const TPair<uint8, TSet<FString>>& Rw : FlagRows) for (int32 b = 0; b < 8; ++b) Hit[b] += ((Rw.Key >> b) & 1) == Rw.Value.Contains(F);
		int32 Bit = -1, Best = 0; for (int32 b = 0; b < 8; ++b) { Best = FMath::Max(Best, Hit[b]); if (Hit[b] == FlagRows.Num()) Bit = b; }
		UE_LOG(LogDumpRefs, Display, TEXT("  flag \"%s\" = DATA byte 11 bit %d (agrees on %d of %d weathers)"), *F.Mid(18), Bit, Bit >= 0 ? Hit[Bit] : Best, FlagRows.Num());
		if (Bit < 0) ++Diff;
	}
	for (const TPair<FString, TArray<TPair<uint32, TSet<FString>>>>& F : BitRows)
	{
		TSet<FString> Names; for (const TPair<uint32, TSet<FString>>& Rw : F.Value) Names.Append(Rw.Value);
		for (const FString& N : Names)
		{
			int32 Bit = -1;
			for (int32 b = 0; b < 32 && Bit < 0; ++b) { bool bAll = true; for (const TPair<uint32, TSet<FString>>& Rw : F.Value) bAll &= bool((Rw.Key >> b) & 1) == Rw.Value.Contains(N); if (bAll) Bit = b; }
			UE_LOG(LogDumpRefs, Display, TEXT("  flag \"%s\" = %s bit %d"), *N, *F.Key.Mid(18), Bit); if (Bit < 0) ++Diff;
		}
	}
	for (const TPair<uint32, TSet<FString>>& T : RegionTypes) { UE_LOG(LogDumpRefs, Display, TEXT("  region data type %u = %s"), T.Key, *FString::Join(T.Value, TEXT(" / "))); if (T.Value.Num() > 1) ++Diff; }
	for (const TPair<uint32, TSet<FString>>& T : SoundTypes) { UE_LOG(LogDumpRefs, Display, TEXT("  weather sound type %u = %s"), T.Key, *FString::Join(T.Value, TEXT(" / "))); if (T.Value.Num() > 1) ++Diff; }
	TSet<FString> WNames; for (const TPair<uint8, FString>& F : WaterFlags) WNames.Add(F.Value);
	for (const FString& N : WNames) { int32 Bit = -1; for (int32 b = 0; b < 8; ++b) { int32 Ok = 0; for (uint8 Fl : WaterFlagRows) Ok += ((Fl >> b) & 1) == WaterFlags.ContainsByPredicate([&](const TPair<uint8, FString>& F) { return F.Value == N && F.Key == Fl; }); if (Ok == WaterFlagRows.Num()) Bit = b; } UE_LOG(LogDumpRefs, Display, TEXT("  water flag \"%s\" = FNAM bit %d"), *N, Bit); if (Bit < 0) ++Diff; }
	for (const TPair<FString, int32>& N : NotRead) UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s (%d)"), *N.Key, N.Value);
	return Diff || Missing ? 1 : 0;
}

// Sound check: every SOUN, SNDR, SNCT and SOPM against xEdit's export (<lab>\sounds.jsonl, xedit\export_sounds.pas),
// field by field in xEdit's own names. Names behind numbers (looping, descriptor type, output type, condition functions,
// Run On) and flag bits are learned from the data: a number must always get the same name and a name the same number.
int32 TestSounds(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	if (!FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("sounds.jsonl")))) { UE_LOG(LogDumpRefs, Error, TEXT("no sounds.jsonl")); return 1; }
	int32 Same = 0, Diff = 0, Missing = 0, Rec = 0;
	TMap<FString, TMap<uint32, TSet<FString>>> Names;                          // field -> number -> xEdit names seen
	TMap<FString, TArray<TPair<uint32, TSet<FString>>>> FlagData;             // flag field -> per row: my bits, xEdit's flag names
	auto Check = [&](const FString& Id, const FString& K, const FString& Mine, const FString* Theirs)
	{
		const FString T = Theirs ? *Theirs : FString();
		if (T == Mine) { ++Same; return; }
		if (++Diff <= 20) UE_LOG(LogDumpRefs, Display, TEXT("  %s %s: mine \"%s\", xEdit \"%s\""), *Id, *K, *Mine, Theirs ? *T : TEXT("(none)"));
	};
	auto Eq = [&](const FString& Id, const FString& K, const FString& Mine, const FString& T) { Check(Id, K, Mine, &T); };
	auto Ref = [](const FString* V) { if (!V) return FString(); int32 C = V->Find(TEXT(":"), ESearchCase::CaseSensitive, ESearchDir::FromEnd); return C < 0 ? *V : V->Mid(C + 1, 8); };   // "... [SNDR:0003C709]" -> 0003C709
	auto Hex = [](uint32 V) { return V ? FString::Printf(TEXT("%08X"), V) : FString(); };
	auto F = [](float V) { return FString::Printf(TEXT("%.6f"), V); };
	auto Learn = [&](const FString& Field, uint32 V, const FString* Name) { if (Name) Names.FindOrAdd(Field).FindOrAdd(V).Add(*Name); };
	auto Flags = [&](const FString& Field, uint32 V, const TMap<FString, FString>& X)   // kept per row, judged at the end
	{
		const FString Pre = Field + TEXT("\\");
		TSet<FString> Listed; for (const TPair<FString, FString>& K : X) if (K.Key.StartsWith(Pre)) Listed.Add(K.Key.Mid(Pre.Len()));
		FlagData.FindOrAdd(Field).Emplace(V, MoveTemp(Listed));
	};
	for (const FString& Row : Rows)
	{
		const TMap<FString, FString> X = Pairs(Row, true);
		const FString Kind = X.FindRef(TEXT("kind")), Id = X.FindRef(TEXT("id")) + TEXT(" ") + X.FindRef(TEXT("edid"));
		if (Kind == TEXT("FSTS") || Kind == TEXT("FSTP") || Kind == TEXT("IPDS") || Kind == TEXT("IPCT") || Kind == TEXT("MATT") || Kind == TEXT("LTEX") || Kind == TEXT("ARMA"))   // the footstep chain
		{
			const FRecordInfo* R = G.Records.Find(FParse::HexNumber(*X.FindRef(TEXT("id"))));
			if (!R) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s %s"), *Kind, *Id); continue; }
			++Rec; FActorRec A; GameFiles::ActorRec(*R, A);
			if (Kind == TEXT("FSTS"))
			{
				const TCHAR* Cn[5] = {TEXT("Walk Forward Sets"), TEXT("Run Forward Sets"), TEXT("Walk Forward Alternate Sets"), TEXT("Run Forward Alternate Sets"), TEXT("Walk Forward Alternate 2 Sets")};
				for (int32 k = 0; k < 5; ++k) Eq(Id, Cn[k], A.Counts.IsValidIndex(k) ? FString::FromInt(A.Counts[k]) : FString(), X.FindRef(FString(TEXT("XCNT - Count\\")) + Cn[k]));
				for (int32 k = 0; ; ++k) { const FString* T = X.Find(FString::Printf(TEXT("DATA - Footstep Sets\\Footstep #%d"), k)); if (!T && !A.List.IsValidIndex(k)) break; Eq(Id, TEXT("Footstep"), A.List.IsValidIndex(k) ? Hex(A.List[k]) : FString(), Ref(T)); }
			}
			else if (Kind == TEXT("FSTP")) { Eq(Id, TEXT("DATA"), Hex(A.ImpactSet), Ref(X.Find(TEXT("DATA - Impact Data Set")))); Eq(Id, TEXT("ANAM"), A.Tag, X.FindRef(TEXT("ANAM - Tag"))); }
			else if (Kind == TEXT("IPDS") && (A.Impacts.Sort([](const TPair<uint32, uint32>& P, const TPair<uint32, uint32>& Q) { return P.Key < Q.Key; }), true))   // xEdit lists them by material
				for (int32 k = 0; ; ++k)
				{
					const FString* Mt = X.Find(FString::Printf(TEXT("Data\\PNAM - PNAM#%d\\Material"), k)), *Ip = X.Find(FString::Printf(TEXT("Data\\PNAM - PNAM#%d\\Impact"), k));
					if (!Mt && !A.Impacts.IsValidIndex(k)) break;
					Eq(Id, TEXT("Material"), A.Impacts.IsValidIndex(k) ? Hex(A.Impacts[k].Key) : FString(), Ref(Mt)); Eq(Id, TEXT("Impact"), A.Impacts.IsValidIndex(k) ? Hex(A.Impacts[k].Value) : FString(), Ref(Ip));
				}
			else if (Kind == TEXT("IPCT")) { Eq(Id, TEXT("SNAM"), Hex(A.Sound1), Ref(X.Find(TEXT("SNAM - Sound 1")))); Eq(Id, TEXT("NAM1"), Hex(A.Sound2), Ref(X.Find(TEXT("NAM1 - Sound 2")))); }
			else if (Kind == TEXT("MATT")) Eq(Id, TEXT("PNAM"), Hex(A.Parent), Ref(X.Find(TEXT("PNAM - Material Parent"))));
			else if (Kind == TEXT("LTEX")) Eq(Id, TEXT("MNAM"), Hex(GameFiles::GroundMaterial(*R)), Ref(X.Find(TEXT("MNAM - Material Type"))));
			else Eq(Id, TEXT("SNDD"), Hex(A.Footsteps), Ref(X.Find(TEXT("value"))));
			continue;
		}
		if (Kind == TEXT("REFR"))                                              // a placed sound marker: where, and its primitive
		{
			const FRef* R = G.Refs.Find(FParse::HexNumber(*X.FindRef(TEXT("id"))));
			if (!R) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  not read: REFR %s"), *Id); continue; }
			++Rec;
			Eq(Id, TEXT("NAME"), Hex(R->Base), Ref(X.Find(TEXT("NAME - Base"))));
			const TCHAR* Ax[3] = {TEXT("X"), TEXT("Y"), TEXT("Z")};
			for (int32 k = 0; k < 3; ++k)                                      // xEdit cuts the 6th decimal off (doesn't round): the same float when its text reads back to mine
			{
				const FString* T = X.Find(FString(TEXT("DATA - Position/Rotation\\Position\\")) + Ax[k]);
				Check(Id, TEXT("Position"), T && float(FCString::Atod(**T)) == R->Pos[k] ? *T : F(R->Pos[k]), T);
			}
			const bool bPrim = X.Contains(TEXT("XPRM - Primitive\\Type"));
			Eq(Id, TEXT("XPRM"), R->PrimType || R->Prim[0] ? TEXT("yes") : TEXT(""), bPrim ? TEXT("yes") : TEXT(""));
			if (!bPrim) continue;
			for (int32 k = 0; k < 3; ++k)                                      // the file holds half sizes, xEdit shows the whole, cut to 4 decimals: same when within that last digit
			{
				const FString* T = X.Find(FString(TEXT("XPRM - Primitive\\Bounds\\")) + Ax[k]);
				Check(Id, TEXT("XPRM bounds"), T && FMath::Abs(2.0 * R->Prim[k] - FCString::Atod(**T)) < 1.5e-4 ? *T : FString::Printf(TEXT("%.4f"), 2 * R->Prim[k]), T);
			}
			Learn(TEXT("XPRM - Primitive\\Type"), R->PrimType, X.Find(TEXT("XPRM - Primitive\\Type")));
			continue;
		}
		if (Kind == TEXT("SNAM"))                                              // another record's SNAM: only the looping sounds DovahKin plays
		{
			const FString Sig = X.FindRef(TEXT("sig"));
			if (Sig != TEXT("MSTT") && Sig != TEXT("ACTI") && Sig != TEXT("LIGH")) continue;
			const FRecordInfo* R = G.Records.Find(FParse::HexNumber(*X.FindRef(TEXT("id"))));
			if (!R) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s %s"), *Sig, *Id); continue; }
			++Rec; Learn(TEXT("SNAM of ") + Sig, 0, X.Find(TEXT("name")));
			Eq(Id, TEXT("SNAM"), Hex(R->Sound), Ref(X.Find(TEXT("value"))));
			continue;
		}
		const FSound* S = G.Sounds.Find(FParse::HexNumber(*X.FindRef(TEXT("id"))));
		if (!S || S->Sig != Kind) { if (++Missing <= 10) UE_LOG(LogDumpRefs, Display, TEXT("  not read: %s %s"), *Kind, *Id); continue; }
		++Rec;
		if (Kind == TEXT("SOUN")) Eq(Id, TEXT("SDSC"), Hex(S->Descriptor), Ref(X.Find(TEXT("SDSC - Sound Descriptor"))));
		else if (Kind == TEXT("SNDR"))
		{
			const FString Gn = Ref(X.Find(TEXT("GNAM - Category"))), Sn = Ref(X.Find(TEXT("SNAM - Alternate Sound For"))), On = Ref(X.Find(TEXT("ONAM - Output Model")));
			Eq(Id, TEXT("GNAM"), Hex(S->Category), Gn); Eq(Id, TEXT("SNAM"), Hex(S->Alternate), Sn); Eq(Id, TEXT("ONAM"), Hex(S->Output), On);
			Learn(TEXT("CNAM - Descriptor Type"), S->Type, X.Find(TEXT("CNAM - Descriptor Type")));
			int32 n = 0; for (; X.Contains(FString::Printf(TEXT("Sounds\\Sound Files#%d\\ANAM - File Name"), n)); ++n) {}
			Eq(Id, TEXT("ANAM count"), FString::FromInt(S->Files.Num()), FString::FromInt(n));
			for (int32 i = 0; i < FMath::Min(n, S->Files.Num()); ++i) Check(Id, TEXT("ANAM"), S->Files[i], X.Find(FString::Printf(TEXT("Sounds\\Sound Files#%d\\ANAM - File Name"), i)));
			if (S->bValues) Learn(TEXT("LNAM - Values\\Looping"), S->Values[1], X.Find(TEXT("LNAM - Values\\Looping")));
			Eq(Id, TEXT("LNAM"), S->bValues ? TEXT("yes") : TEXT(""), X.Contains(TEXT("LNAM - Values\\Looping")) ? TEXT("yes") : TEXT(""));
			const TCHAR* B = TEXT("BNAM - Values\\");
			Check(Id, TEXT("FreqShift"), FString::FromInt(S->FreqShift), X.Find(FString(B) + TEXT("% Frequency Shift")));
			Check(Id, TEXT("FreqVariance"), FString::FromInt(S->FreqVariance), X.Find(FString(B) + TEXT("% Frequency Variance")));
			Check(Id, TEXT("Priority"), FString::FromInt(S->Priority), X.Find(FString(B) + TEXT("Priority")));
			Check(Id, TEXT("DbVariance"), FString::FromInt(S->DbVariance), X.Find(FString(B) + TEXT("db Variance")));
			Check(Id, TEXT("Attenuation"), FString::Printf(TEXT("%.6f"), S->Attenuation / 100.0), X.Find(FString(B) + TEXT("Static Attenuation (db)")));
			int32 c = 0; for (; X.Contains(FString::Printf(TEXT("Conditions\\Condition#%d\\CTDA - CTDA\\Function"), c)); ++c) {}
			Eq(Id, TEXT("CTDA count"), FString::FromInt(S->Conds.Num()), FString::FromInt(c));
			for (int32 i = 0; i < FMath::Min(c, S->Conds.Num()); ++i)
			{
				const FCondition& C = S->Conds[i];
				const FString P = FString::Printf(TEXT("Conditions\\Condition#%d\\CTDA - CTDA\\"), i);
				Learn(TEXT("Function"), C.Func, X.Find(P + TEXT("Function"))); Learn(TEXT("Run On"), C.RunOn, X.Find(P + TEXT("Run On")));
				Learn(TEXT("Type"), C.Op, X.Find(P + TEXT("Type")));
				if (!(C.Op & 4)) Check(Id, TEXT("CTDA value"), F(C.Value), X.Find(P + TEXT("Comparison Value")));
				Check(Id, TEXT("CTDA P3"), FString::FromInt(C.P3), X.Find(P + TEXT("Parameter #3")));
			}
		}
		else if (Kind == TEXT("SNCT"))
		{
			const FString Pn = Ref(X.Find(TEXT("PNAM - Parent")));
			Eq(Id, TEXT("PNAM"), Hex(S->Parent), Pn);
			Check(Id, TEXT("VNAM"), F(S->Volume / 65535.f), X.Find(TEXT("VNAM - Static Volume Multiplier")));
			Eq(Id, TEXT("UNAM"), S->bMenu ? F(S->MenuVolume / 65535.f) : FString(), X.FindRef(TEXT("UNAM - Default Menu Value")));
			Flags(TEXT("FNAM - Flags"), S->Flags, X);
		}
		else if (Kind == TEXT("SOPM"))
		{
			if (S->bNam1 || X.Contains(TEXT("NAM1 - Data\\Reverb Send %"))) Check(Id, TEXT("Reverb"), FString::FromInt(S->Reverb), X.Find(TEXT("NAM1 - Data\\Reverb Send %")));   // 4 older SOPMs have no NAM1
			Learn(TEXT("MNAM - Type"), S->OutType, X.Find(TEXT("MNAM - Type")));
			if (S->bCurve || X.Contains(TEXT("ANAM - Attenuation Values\\Min Distance")))
			{
				Check(Id, TEXT("Min Distance"), F(S->MinDist), X.Find(TEXT("ANAM - Attenuation Values\\Min Distance")));
				Check(Id, TEXT("Max Distance"), F(S->MaxDist), X.Find(TEXT("ANAM - Attenuation Values\\Max Distance")));
				for (int32 k = 0; k < 5; ++k) Check(Id, TEXT("Curve"), FString::FromInt(S->Curve[k]), X.Find(FString::Printf(TEXT("ANAM - Attenuation Values\\Curve\\Value #%d#%d"), k, k)));
			}
			if (S->bNam1) Flags(TEXT("NAM1 - Data\\Flags"), S->OutFlags, X);
		}
	}
	int32 Clash = 0;
	for (const TPair<FString, TMap<uint32, TSet<FString>>>& N : Names)        // one name per number and one number per name
	{
		TMap<FString, int32> Back;
		for (const TPair<uint32, TSet<FString>>& V : N.Value)
		{
			for (const FString& Nm : V.Value) ++Back.FindOrAdd(Nm);
			if (V.Value.Num() > 1) ++Clash;
			if (N.Key != TEXT("Type") || V.Value.Num() > 1) UE_LOG(LogDumpRefs, Display, TEXT("  names: %s %u = %s"), *N.Key, V.Key, *FString::Join(V.Value.Array(), TEXT(" | ")));
		}
		for (const TPair<FString, int32>& B : Back) if (B.Value > 1) { ++Clash; UE_LOG(LogDumpRefs, Display, TEXT("  names: %s \"%s\" has %d numbers"), *N.Key, *B.Key, B.Value); }
	}
	for (const TPair<FString, TArray<TPair<uint32, TSet<FString>>>>& Fl : FlagData)   // a flag name is learned when one bit agrees on every row
	{
		TSet<FString> All; uint32 Used = 0; for (const TPair<uint32, TSet<FString>>& R : Fl.Value) { All.Append(R.Value); Used |= R.Key; }
		uint32 Known = 0;
		for (const FString& Nm : All)
		{
			int32 Bit = -1, Best = 0;
			for (int32 b = 0; b < 32; ++b) { int32 n = 0; for (const TPair<uint32, TSet<FString>>& R : Fl.Value) n += ((R.Key >> b) & 1) == R.Value.Contains(Nm); Best = FMath::Max(Best, n); if (n == Fl.Value.Num()) Bit = b; }
			Clash += Bit < 0; if (Bit >= 0) Known |= 1u << Bit;
			UE_LOG(LogDumpRefs, Display, TEXT("  flags: %s \"%s\" = bit %d (agrees on %d of %d rows)"), *Fl.Key, *Nm, Bit, Best, Fl.Value.Num());
		}
		if (Used & ~Known) { ++Clash; UE_LOG(LogDumpRefs, Display, TEXT("  flags: %s bits 0x%X set but never named by xEdit"), *Fl.Key, Used & ~Known); }
	}
	TMap<FString, int32> Here;                                                  // Riverwood (Tamriel cells 4..6, -12..-10): its placed sound markers
	for (const TPair<uint32, FRef>& Pl : G.Refs)
	{
		const FSound* M = G.Sounds.Find(Pl.Value.Base); const FRecordInfo* C = G.Records.Find(Pl.Value.Cell);
		if (!M || M->Sig != TEXT("SOUN") || !C || !C->World || (Pl.Value.Flags & 0x20) || Pl.Value.Pos[0] < 4 * 4096 || Pl.Value.Pos[0] >= 7 * 4096 || Pl.Value.Pos[1] < -12 * 4096 || Pl.Value.Pos[1] >= -9 * 4096) continue;
		const FSound* D = G.Sounds.Find(M->Descriptor); const FSound* O = D ? G.Sounds.Find(D->Output) : nullptr;
		const FRecordInfo* Dn = G.Records.Find(M->Descriptor); const FRecordInfo* On = D ? G.Records.Find(D->Output) : nullptr;
		++Here.FindOrAdd(FString::Printf(TEXT("%s -> %s: loop %d, %d files, %d conditions, %s %.0f..%.0f, cat %s"), *G.Records[Pl.Value.Base].Edid, Dn ? *Dn->Edid : TEXT("?"), D ? D->Values[1] : -1,
			D ? D->Files.Num() : 0, D ? D->Conds.Num() : 0, On ? *On->Edid : TEXT("?"), O ? O->MinDist : 0, O ? O->MaxDist : 0, D && G.Records.Contains(D->Category) ? *G.Records[D->Category].Edid : TEXT("?")));
	}
	Here.ValueSort(TGreater<int32>());
	for (const TPair<FString, int32>& H : Here) UE_LOG(LogDumpRefs, Display, TEXT("  Riverwood: %d x %s"), H.Value, *H.Key);
	int32 Kinds[4] = {}; for (const TPair<uint32, FSound>& S : G.Sounds) ++Kinds[S.Value.Sig == TEXT("SOUN") ? 0 : S.Value.Sig == TEXT("SNDR") ? 1 : S.Value.Sig == TEXT("SNCT") ? 2 : 3];
	UE_LOG(LogDumpRefs, Display, TEXT("sounds: read %d SOUN, %d SNDR, %d SNCT, %d SOPM; xEdit rows %d: %d records, %d values match, %d differ, %d not found, %d name/flag clashes"),
		Kinds[0], Kinds[1], Kinds[2], Kinds[3], Rows.Num(), Rec, Same, Diff, Missing, Clash);
	return Diff || Missing || Clash ? 1 : 0;
}

// Grass check: every LTEX's grass list + GRAS settings and every Tamriel LAND layer's LTEX against xEdit's export
// (<lab>\grass.jsonl, xedit\export_grass.pas), then the grasses of the Riverwood cells.
int32 TestGrass(const FGameData& G, const FString& Lab)
{
	TArray<FString> Rows;
	FFileHelper::LoadFileToStringArray(Rows, *FPaths::Combine(Lab, TEXT("grass.jsonl")));
	auto Field = [](const FString& Row, const TCHAR* K) { const FString Key = FString::Printf(TEXT("\"%s\":\""), K); const int32 A = Row.Find(Key); if (A < 0) return FString();
		return Row.Mid(A + Key.Len(), Row.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, A + Key.Len()) - A - Key.Len()); };
	auto Mine = [](const FGrass& R) { return FString::Printf(TEXT("%u %u %u %u %.6f %.6f %.6f %.6f %d%d%d %s"), R.Density, R.MinSlope, R.MaxSlope, R.FromWater, R.PosRange, R.HeightRange,
		R.ColorRange, R.WavePeriod, R.Flags & 1, (R.Flags >> 1) & 1, (R.Flags >> 2) & 1, *R.Model.Replace(TEXT("\\"), TEXT("/"))); };
	TMap<uint32, FString> WaterNames;
	int32 Lists = 0, ListBad = 0, Kinds = 0, KindBad = 0, WaterBad = 0, LandOk = 0, LandBad = 0, LandMissing = 0;
	TMap<FString, uint32> CellOf;   // "world x y" -> CELL
	for (const TPair<uint32, FRecordInfo>& R : G.Records)
		if (R.Value.Sig == TEXT("CELL") && R.Value.World)
		{
			FIntPoint Grid; uint32 Fl; float H;
			const FRecordInfo* W = G.Records.Find(R.Value.World);
			if (W && GameFiles::Cell(R.Value, Grid, Fl, H) && G.Land.Contains(R.Key)) CellOf.Add(FString::Printf(TEXT("%s %d %d"), *W->Edid, Grid.X, Grid.Y), R.Key);
		}
	for (const FString& Row : Rows)
	{
		if (Row.StartsWith(TEXT("{\"ltex\"")))
		{
			++Lists;
			const uint32 Id = FParse::HexNumber(*Field(Row, TEXT("ltex")));
			const FRecordInfo* L = G.Records.Find(Id);
			const TArray<uint32> Mine_ = L ? GameFiles::Grasses(*L) : TArray<uint32>();
			TArray<FString> Parts; Row.ParseIntoArray(Parts, TEXT("{\"id\":"));
			TArray<uint32> Theirs;
			for (int32 i = 1; i < Parts.Num(); ++i)
			{
				const FString P = TEXT("\"id\":") + Parts[i];
				const uint32 Gid = FParse::HexNumber(*Field(P, TEXT("id")));
				Theirs.Add(Gid); ++Kinds;
				FGrass R; const FRecordInfo* Gr = G.Records.Find(Gid);
				if (!Gr || !GameFiles::Grass(*Gr, R)) { if (++KindBad <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  grass %08X not read"), Gid); continue; }
				const FString Their = FString::Printf(TEXT("%s %s %s %s %s %s %s %s %s %s"), *Field(P, TEXT("Density")), *Field(P, TEXT("Min Slope")), *Field(P, TEXT("Max Slope")),
					*Field(P, TEXT("Units From Water")), *Field(P, TEXT("Position Range")), *Field(P, TEXT("Height Range")), *Field(P, TEXT("Color Range")), *Field(P, TEXT("Wave Period")),
					*Field(P, TEXT("Flags")), *Field(P, TEXT("model")));
				if (Mine(R) != Their && ++KindBad <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  grass %s: mine %s, xEdit %s"), *Gr->Edid, *Mine(R), *Their);
				const FString Wt = Field(P, TEXT("Units From Water Type"));
				if (const FString* Was = WaterNames.Find(R.WaterType)) { if (*Was != Wt) ++WaterBad; } else WaterNames.Add(R.WaterType, Wt);
			}
			Theirs.Sort(); TArray<uint32> Sorted = Mine_; Sorted.Sort();    // xEdit lists them sorted by FormID
			if (Theirs != Sorted && ++ListBad <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  LTEX %s: mine %s, xEdit %s"), *Field(Row, TEXT("edid")),
				*FString::JoinBy(Mine_, TEXT(" "), [](uint32 V) { return FString::Printf(TEXT("%08X"), V); }), *FString::JoinBy(Theirs, TEXT(" "), [](uint32 V) { return FString::Printf(TEXT("%08X"), V); }));
		}
		else if (Row.StartsWith(TEXT("{\"ws\"")))
		{
			const int32 A = Row.Find(TEXT("\"x\":")), B = Row.Find(TEXT("\"y\":"));
			const uint32* C = CellOf.Find(FString::Printf(TEXT("%s %d %d"), *Field(Row, TEXT("ws")), FCString::Atoi(*Row.Mid(A + 4)), FCString::Atoi(*Row.Mid(B + 4))));
			FLandCell L;
			if (!C || !GameFiles::Land(G.Land[*C], L)) { ++LandMissing; continue; }
			TArray<FString> Lay; Row.Mid(Row.Find(TEXT("\"l\":[")) + 5).ParseIntoArray(Lay, TEXT("["));
			for (const FString& E : Lay)   // q,layer,"ltex"]
			{
				TArray<FString> V; E.ParseIntoArray(V, TEXT(","));
				if (V.Num() < 3) continue;
				const int32 Q = FCString::Atoi(*V[0]), Ly = FCString::Atoi(*V[1]);
				const uint32 T = FParse::HexNumber(*V[2].Mid(1, 8));          // "XXXXXXXX"]
				const bool bOk = (Q >= 0 && Q < 4 && L.Base[Q] == T) || L.Layers.ContainsByPredicate([&](const FLandCell::FLayer& Y) { return Y.Quad == Q && Y.Layer == Ly && Y.Tex == T; });
				(bOk ? LandOk : LandBad)++;
				if (!bOk && LandBad <= 5) UE_LOG(LogDumpRefs, Display, TEXT("  land %s: xEdit q%d layer %d %08X; mine base %08X, layers %s"), *Row.Left(40), Q, Ly, T, Q >= 0 && Q < 4 ? L.Base[Q] : 0,
					*FString::JoinBy(L.Layers, TEXT(" "), [](const FLandCell::FLayer& Y) { return FString::Printf(TEXT("q%d/%d/%08X"), Y.Quad, Y.Layer, Y.Tex); }));
			}
		}
	}
	FString Wn; for (const TPair<uint32, FString>& W : WaterNames) Wn += FString::Printf(TEXT("%u = %s, "), W.Key, *W.Value);
	UE_LOG(LogDumpRefs, Display, TEXT("grass: %d LTEX lists (%d differ), %d grass entries (%d differ), water types %s(%d clash); land layers: %d match, %d differ, %d cells not found"),
		Lists, ListBad, Kinds, KindBad, *Wn, WaterBad, LandOk, LandBad, LandMissing);

	for (int32 y = -12; y <= -10; ++y)
		for (int32 x = 4; x <= 6; ++x)                                    // Riverwood
		{
			const uint32* C = CellOf.Find(FString::Printf(TEXT("Tamriel %d %d"), x, y));
			FLandCell L;
			if (!C || !GameFiles::Land(G.Land[*C], L)) continue;
			TMap<uint32, float> Use;                                     // LTEX -> summed paint (base = 289 a quadrant)
			for (int32 q = 0; q < 4; ++q) Use.FindOrAdd(L.Base[q]) += 289;
			for (const FLandCell::FLayer& Y : L.Layers) { float W = 0; for (float o : Y.Opacity) W += o; Use.FindOrAdd(Y.Tex) += W; }
			UE_LOG(LogDumpRefs, Display, TEXT("  cell %d %d:"), x, y);
			for (const TPair<uint32, float>& U : Use)
			{
				const FRecordInfo* Lt = G.Records.Find(U.Key);
				FString Gs;
				for (uint32 Gid : Lt ? GameFiles::Grasses(*Lt) : TArray<uint32>())
				{
					FGrass R; const FRecordInfo* Gr = G.Records.Find(Gid);
					if (Gr && GameFiles::Grass(*Gr, R)) Gs += FString::Printf(TEXT(" [%s density %u slope %u-%u water %u/%u pos %.0f height %.2f flags %u]"), *Gr->Edid, R.Density, R.MinSlope, R.MaxSlope, R.FromWater, R.WaterType, R.PosRange, R.HeightRange, R.Flags);
				}
				UE_LOG(LogDumpRefs, Display, TEXT("    %s paint %.0f:%s"), Lt ? *Lt->Edid : TEXT("(default)"), U.Value, Gs.IsEmpty() ? TEXT(" no grass") : *Gs);
			}
		}
	return ListBad || KindBad || WaterBad || LandBad ? 1 : 0;
}

