// DovahWorldBuild.cpp: the game world while playing, building part: models, textures, meshes, ground, collision, cells, far view, grass
// (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"

void ADovahWorld::StartModel(const FString& Model)
{
	if (Meshes.Contains(Model)) return;
	{
		FScopeLock L(&Lock);
		if (Pending.Contains(Model) || Parsed.Contains(Model)) return;
		Pending.Add(Model);
	}
	if (Waiting.Num() || ModelBrake()) { Waiting.Add(Model); return; }   // in line behind the held ones (Tick starts them as the brake lifts)
	LaunchModel(Model);
}

// The RAM brake (author's choice, 2026-11-13: 32 GB): workers read models + their texture files far faster than Tick turns them into meshes
// (8 ms a frame), so at start-up the finished ones piled up to 99% of the PC's RAM. Held: this process over DK_RAM_GB (32) of RAM,
// or more than 64 finished models waiting, or 2 x MaxWorkers reading. Nothing in flight at all: one may start anyway (no stall).
bool ADovahWorld::ModelBrake()
{
	int32 Busy, Backlog; { FScopeLock L(&Lock); Busy = Workers; Backlog = Parsed.Num(); }
	if (Busy == 0 && Backlog == 0) return false;
	if (Busy >= MaxWorkers * 2 || Backlog >= 64) return true;
	return FPlatformMemory::GetStats().UsedPhysical >= uint64(Knob(TEXT("DK_RAM_GB"), 32.f) * 1073741824.0);
}

void ADovahWorld::LaunchModel(const FString& Model)
{
	{ FScopeLock L(&Lock); ++Workers; }
	Async(EAsyncExecution::ThreadPool, [this, Model]
	{
		TSharedPtr<FModel> M = MakeShared<FModel>();
		M->Model = Model;
		TArray<uint8> Bytes;
		TArray<FString> Blend;                                                 // "<thin _0>|<heavy _1>|<weight 0..100>": actor part on the weight slider
		Model.ParseIntoArray(Blend, TEXT("|"));
		FString File = Blend.Num() == 3 ? Blend[0] : Model;
		uint32 SwapBase = 0;                                                   // "<model>@<base FormID>": that base record's MODS texture swaps
		if (int32 At; File.FindChar(TEXT('@'), At)) { SwapBase = FParse::HexNumber(*File.Mid(At + 1)); File.LeftInline(At); }
		const int32* A = InArchive.Find(File);
		if (!A || !Archives[*A].Read(File, Bytes)) M->Error = TEXT("not in any archive");
		else if (M->Nif.Parse(Bytes, M->Error))
		{
			const FRecordInfo* Eb = SwapBase ? Game.Records.Find(SwapBase) : nullptr;
			if (Eb && Eb->Sig == TEXT("TXST"))                                    // "<head>@<TXST>": Actor.SetEyeTexture (ActorDraw): the eye parts take that set (ponytail: eye part = shape name with "eyes", the HDPT editor ID; unchecked)
				for (FNifShape& S : M->Nif.Shapes)
				{
					static const bool bPartTx = Knob(TEXT("DK_HEAD_TNAM"), 1) != 0;   // a head part's own model (not a FaceGen head) takes its HDPT TNAM set on every shape; DK_HEAD_TNAM=0 = eyes only, the old line below
					if (bPartTx && !File.Contains(TEXT("\\facegeom\\"))) {} else
					if (!S.Name.Contains(TEXT("eyes"))) continue;
					for (int32 t = 0; t < 8; ++t)
					{
						FString Tex; const FString Want = FString::Printf(TEXT("TX%02d"), t);
						GameFiles::ForSub(Eb->Raw, [&](const FString& Sb, const uint8* Q, int32 Lq) { if (Sb == Want) Tex = GameFilesRead::ZStr(Q, Lq); });
						if (!Tex.IsEmpty()) { if (S.Textures.Num() <= t) S.Textures.SetNum(t + 1); S.Textures[t] = Tex; }
					}
				}
			else if (Eb)                                                          // the part named by "3D Name" takes the TXST's 8 textures (same slot order as the model's texture set)
				for (const FAltTexture& Sw : GameFiles::AltTextures(Game, *Eb, TEXT("MODS")))
					for (FNifShape& S : M->Nif.Shapes) if (S.Name == Sw.Shape && Sw.Tex.Num()) S.Textures = Sw.Tex;
			if (Blend.Num() == 3)                                              // the game's weight: points between the thin and the heavy copy
			{
				FNif Heavy; FString E;
				const int32* B = InArchive.Find(Blend[1]);
				const float W = FCString::Atof(*Blend[2]) / 100.f;
				if (B && Archives[*B].Read(Blend[1], Bytes) && Heavy.Parse(Bytes, E) && Heavy.Shapes.Num() == M->Nif.Shapes.Num())
					for (int32 s = 0; s < Heavy.Shapes.Num(); ++s)
					{
						FNifShape& T = M->Nif.Shapes[s]; const FNifShape& H = Heavy.Shapes[s];
						if (H.Pos.Num() != T.Pos.Num()) { UE_LOG(LogDovahWorld, Warning, TEXT("%s: thin/heavy part %d point counts differ, thin drawn"), *Model, s); continue; }
						for (int32 p = 0; p < T.Pos.Num(); ++p) T.Pos[p] = FMath::Lerp(T.Pos[p], H.Pos[p], W);
						for (int32 p = 0; p < T.Normal.Num() && p < H.Normal.Num(); ++p) T.Normal[p] = FMath::Lerp(T.Normal[p], H.Normal[p], W).GetSafeNormal();
					}
				else UE_LOG(LogDovahWorld, Warning, TEXT("%s: heavy copy not read or parts differ, thin drawn"), *Model);
			}
			TArray<const FNifShape*> All;
			for (const FNifShape& S : M->Nif.Shapes) All.Add(&S);
			for (const FNifParticles& P : M->Nif.Particles) All.Add(&P.Look);
			for (const FNifShape* S : All)
				for (int32 t = 0; t < FMath::Min(S->LightType == 2 ? 3 : 2, S->Textures.Num()); ++t)    // slot 0 colour, slot 1 normal (lighting shader) / palette (effect shader), slot 2 glow map (glow-type lit parts)
				{
					const FString P = TexPath(S->Textures[t]);
					if (P.IsEmpty() || M->Tex.Contains(P)) continue;
					{ bool bHad = false; FScopeLock T(&Lock); TexAsked.Add(P, &bHad); if (bHad) continue; }   // read once for all models: was a copy per model (start-up RAM)
					const int32* TA = InArchive.Find(P);
					if (TA && Archives[*TA].Read(P, M->Tex.Add(P))) continue;
					M->Tex.Remove(P);
					static FCriticalSection Once; static TSet<FString> Told;           // check (author's choice): missing textures, once each
					bool bNew; { FScopeLock T(&Once); Told.Add(P, &bNew); bNew = !bNew; }
					if (bNew) UE_LOG(LogDovahWorld, Warning, TEXT("missing texture: %s (%s, used by %s)"), *P, TA ? TEXT("in an archive but not read") : TEXT("in no archive"), *Model);
				}
		}
		FScopeLock L(&Lock);
		Parsed.Add(Model, M);
		Pending.Remove(Model);
		--Workers;
	});
}

EPixelFormat PixelFormat(UE::DDS::EDXGIFormat F)
{
	using UE::DDS::EDXGIFormat;
	switch (F)
	{
	case EDXGIFormat::BC1_UNORM: case EDXGIFormat::BC1_UNORM_SRGB: return PF_DXT1;
	case EDXGIFormat::BC2_UNORM: case EDXGIFormat::BC2_UNORM_SRGB: return PF_DXT3;
	case EDXGIFormat::BC3_UNORM: case EDXGIFormat::BC3_UNORM_SRGB: return PF_DXT5;
	case EDXGIFormat::BC4_UNORM: return PF_BC4;
	case EDXGIFormat::BC5_UNORM: return PF_BC5;
	case EDXGIFormat::BC7_UNORM: case EDXGIFormat::BC7_UNORM_SRGB: return PF_BC7;
	case EDXGIFormat::B8G8R8A8_UNORM: case EDXGIFormat::B8G8R8A8_UNORM_SRGB: return PF_B8G8R8A8;
	case EDXGIFormat::B8G8R8X8_UNORM: case EDXGIFormat::B8G8R8X8_UNORM_SRGB: return PF_B8G8R8A8;   // far-view ground; the X byte is unused (looks ignore its alpha)
	case EDXGIFormat::R8G8B8A8_UNORM: case EDXGIFormat::R8G8B8A8_UNORM_SRGB: return PF_R8G8B8A8;
	default: return PF_Unknown;
	}
}

UTexture2D* ADovahWorld::Texture(const FString& Path, const TArray<uint8>* Bytes, bool bNormal)
{
	if (TObjectPtr<UTexture2D>* T = Textures.Find(Path)) return *T;
	TArray<uint8> Own;              // no bytes: another model's worker read this file (TexAsked) and its model is not built yet: read it here
	if (!Bytes) if (const int32* A = InArchive.Find(Path); A && Archives[*A].Read(Path, Own)) Bytes = &Own;
	Textures.Add(Path, nullptr);    // failed reads stay null, so they aren't tried again
	if (!Bytes) { UE_LOG(LogDovahWorld, Warning, TEXT("texture not in any archive: %s"), *Path); return nullptr; }
	TUniquePtr<UE::DDS::FDDSFile> D(UE::DDS::FDDSFile::CreateFromDDSInMemory(Bytes->GetData(), Bytes->Num()));
	const EPixelFormat PF = D ? PixelFormat(D->DXGIFormat) : PF_Unknown;
	if (!D || PF == PF_Unknown || !D->IsValidTexture2D())    // cube maps etc. not used yet
	{
		UE_LOG(LogDovahWorld, Warning, TEXT("texture not used: %s (dxgi %d, 2D %d)"), *Path, D ? int32(D->DXGIFormat) : -1, D ? int32(D->IsValidTexture2D()) : -1);
		return nullptr;
	}
	UTexture2D* T = NewObject<UTexture2D>(this, NAME_None, RF_Transient);
	FTexturePlatformData* PD = new FTexturePlatformData();
	PD->SizeX = D->Width; PD->SizeY = D->Height; PD->PixelFormat = PF; PD->SetNumSlices(1);
	for (const UE::DDS::FDDSMip& Src : D->Mips)
	{
		FTexture2DMipMap* Mip = new FTexture2DMipMap(Src.Width, Src.Height, 1);
		Mip->BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Mip->BulkData.Realloc(Src.DataSize), Src.Data, Src.DataSize);
		Mip->BulkData.Unlock();
		PD->Mips.Add(Mip);
	}
	T->SetPlatformData(PD);
	T->SRGB = !bNormal;
	T->CompressionSettings = bNormal ? TC_Normalmap : TC_Default;
	T->NeverStream = true;
	T->UpdateResource();
	Textures.Add(Path, T);
	return T;
}

UTexture2D* ADovahWorld::TextureNow(const FString& Path, bool bNormal)
{
	if (TObjectPtr<UTexture2D>* T = Textures.Find(Path)) return *T;
	TArray<uint8> B;
	const int32* A = InArchive.Find(Path);
	return Texture(Path, A && Archives[*A].Read(Path, B) ? &B : nullptr, bNormal);
}

void BuildMesh(UStaticMesh* SM, FMeshDescription& MD, bool bHit)    // bHit: keep the triangles on the CPU and collide with them as they are
{
	UStaticMesh::FBuildMeshDescriptionsParams P;
	P.bFastBuild = true; P.bBuildSimpleCollision = false; P.bAllowCpuAccess = bHit; P.bMarkPackageDirty = false;
	SM->BuildFromMeshDescriptions({&MD}, P);
	if (bHit && SM->GetBodySetup())
	{
		SM->GetBodySetup()->CollisionTraceFlag = CTF_UseComplexAsSimple;
		SM->GetBodySetup()->bDoubleSidedGeometry = true;
	}
}

// One cell's ground, as the game stores it (FLandCell): 4 quadrants, each 17 x 17 points with its own texture layers.
void ADovahWorld::MakeGround(FCell& C)
{
	FLandCell L;
	const TArray<uint8>* D = C.LandCell ? Game.Land.Find(C.LandCell) : nullptr;
	if (!D || !GameFiles::Land(*D, L))                                         // no LAND: a flat plane at the world's default land height (WRLD DNAM float 0; OpenSky terrain fallback patch); DK_FLAT_LAND=0 off
	{
		static float Def = FLT_MAX; static bool bRead = false;
		if (!bRead) { bRead = true; if (const FRecordInfo* W = Game.Records.Find(Tamriel)) GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 Len) { if (S == TEXT("DNAM") && Len >= 8) FMemory::Memcpy(&Def, P, 4); }); }
		L = FLandCell();
		if (Def != FLT_MAX && !C.Interior && Knob(TEXT("DK_FLAT_LAND"), 1) != 0) L.Height.Init(Def, 33 * 33);
	}
	if (L.Height.Num() != 33 * 33) { static int32 No = 0; if (No++ < 3) UE_LOG(LogDovahWorld, Display, TEXT("no ground in cell %d %d (land cell %08X)"), C.Key.X, C.Key.Y, C.LandCell); return; }
	// CELL XCLC land flags: a set bit hides that quarter of the ground (xEdit wbLandFlags; bit q = our quad q, LAND's BTXT quad order:
	// unproven). Knob DK_LAND_HIDE=0: all four drawn.
	const FRecordInfo* Lc = C.LandCell ? Game.Records.Find(C.LandCell) : nullptr;
	const uint8 Hide = Lc && Knob(TEXT("DK_LAND_HIDE"), 1) != 0 ? GameFiles::LandHide(*Lc) : 0;
	if (Hide == 0xF) return;
	FMeshDescription MD;
	FStaticMeshAttributes Attr(MD);
	Attr.Register();
	Attr.GetVertexInstanceUVs().SetNumChannels(4);
	auto VPos = Attr.GetVertexPositions(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors();
	auto VTan = Attr.GetVertexInstanceTangents(); auto VSign = Attr.GetVertexInstanceBinormalSigns();
	auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
	UStaticMesh* SM = NewObject<UStaticMesh>(this, MakeUniqueObjectName(this, UStaticMesh::StaticClass(), *FString::Printf(TEXT("Ground_%d_%d"), C.Key.X, C.Key.Y)), RF_Transient);
	const float CM = GameXform::CM;
	auto H = [&](int32 X, int32 Y) { return L.Height[FMath::Clamp(Y, 0, 32) * 33 + FMath::Clamp(X, 0, 32)]; };
	for (int32 q = 0; q < 4; ++q)
	{
		TArray<FString> Tex, Nrm;                                                // L0 = base, then the extra layers in order; Nrm = their normal maps ("" = flat)
		auto AddTex = [&](uint32 Ltex)
		{
			const FString T = Ltex ? GameFiles::Texture(Game, Ltex, 0) : FString(), N = Ltex ? GameFiles::Texture(Game, Ltex, 1) : FString();
			Tex.Add(T.IsEmpty() ? FString(GroundDefault) : TexPath(T));
			Nrm.Add(N.IsEmpty() || !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_NO_NORMAL")).IsEmpty() ? FString() : TexPath(N));
		};
		AddTex(L.Base[q]);
		TArray<const FLandCell::FLayer*> Lay;
		for (const FLandCell::FLayer& Y : L.Layers) if (Y.Quad == q && Lay.Num() < 7) { Lay.Add(&Y); AddTex(Y.Tex); }
		const FString Key = FString::Join(Tex, TEXT("|")) + TEXT("|") + FString::Join(Nrm, TEXT("|"));
		UMaterialInstanceDynamic* MI = Looks.FindRef(Key);
		if (!MI)
			if (UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, DovahLooks::GroundPath))
			{
				MI = UMaterialInstanceDynamic::Create(Parent, this);
				for (int32 k = 0; k < 8; ++k)                                     // unused slots repeat the base (weight 0)
				{
					const int32 s = k < Tex.Num() ? k : 0;
					if (UTexture2D* T = TextureNow(Tex[s])) MI->SetTextureParameterValue(*FString::Printf(TEXT("L%d"), k), T);
					if (UTexture2D* T = Nrm[s].IsEmpty() ? nullptr : TextureNow(Nrm[s], true)) MI->SetTextureParameterValue(*FString::Printf(TEXT("N%d"), k), T);
				}
				Looks.Add(Key, MI);
			}
		const FName Name(*FString::Printf(TEXT("Q%d"), q));
		const FPolygonGroupID G = MD.CreatePolygonGroup();
		Slot[G] = Name;
		SM->GetStaticMaterials().Add(FStaticMaterial(MI, Name, Name));
		TArray<FVertexInstanceID> Inst;
		for (int32 j = 0; j < 17; ++j)
			for (int32 i = 0; i < 17; ++i)
			{
				const int32 X = (q % 2) * 16 + i, Y = (q / 2) * 16 + j;
				const FVertexID V = MD.CreateVertex();
				VPos[V] = FVector3f((C.Key.X * CellUnits + X * 128.f) * CM, -(C.Key.Y * CellUnits + Y * 128.f) * CM, H(X, Y) * CM);   // game -> UE: y mirrored
				const FVertexInstanceID I = MD.CreateVertexInstance(V);
				// the file's own normal (LAND VNML, signed bytes / 127: OpenSky terrain.md, UESP LAND; missing or zero = up); no VNML: from the heights
				// (at the cell's edge those clamp to the edge row, so neighbours' normals can differ there)
				const FVector3f N = L.Normal.Num() == 33 * 33 ? (L.Normal[Y * 33 + X].IsNearlyZero() ? FVector3f::UpVector : L.Normal[Y * 33 + X].GetSafeNormal())
					: FVector3f(H(X - 1, Y) - H(X + 1, Y), H(X, Y - 1) - H(X, Y + 1), 2 * 128.f).GetSafeNormal();
				VNrm[I] = FVector3f(N.X, -N.Y, N.Z);
				VTan[I] = (FVector3f::ForwardVector - VNrm[I] * VNrm[I].X).GetSafeNormal();   // UV0 u runs along UE +X, v along UE +Y (built here in UE space, so no mirror flip)
				VSign[I] = -BinormalSign;
				float W[7] = {};
				for (int32 k = 0; k < Lay.Num(); ++k) W[k] = Lay[k]->Opacity[j * 17 + i];
				const FColor Tint = L.Color.Num() ? L.Color[Y * 33 + X] : FColor::White;
				VCol[I] = FVector4f(W[0], W[1], W[2], W[3]);
				VUV.Set(I, 0, FVector2f(X, -Y) * (GroundRepeats / 32.f));
				VUV.Set(I, 1, FVector2f(W[4], W[5]));
				VUV.Set(I, 2, FVector2f(W[6], Tint.R / 255.f));
				VUV.Set(I, 3, FVector2f(Tint.G / 255.f, Tint.B / 255.f));
				Inst.Add(I);
			}
		for (int32 j = 0; j < 16 && !(Hide & (1 << q)); ++j)
			for (int32 i = 0; i < 16; ++i)
			{
				const FVertexInstanceID A = Inst[j * 17 + i], B = Inst[j * 17 + i + 1], Cc = Inst[(j + 1) * 17 + i + 1], Dd = Inst[(j + 1) * 17 + i];
				MD.CreateTriangle(G, {A, B, Cc});                                  // faces up (checked: the other order was drawn only two-sided)
				MD.CreateTriangle(G, {A, Cc, Dd});
			}
	}
	BuildMesh(SM, MD, true);
	UStaticMeshComponent* Gc = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), SM->GetFName()));
	Gc->SetMobility(EComponentMobility::Movable);
	Gc->SetStaticMesh(SM);
	Gc->SetCollisionEnabled(ECollisionEnabled::NoCollision);                   // switched on near the player (AddCollision)
	Gc->SetVisibility(FPlatformMisc::GetEnvironmentVariable(TEXT("DK_NO_GROUND")).IsEmpty());   // test knob: hide the ground (still solid)
	Gc->SetupAttachment(GetRootComponent());
	Gc->SetAbsolute(true, true, true);
	Gc->RegisterComponent();
	C.Ground = Gc; C.Parts.Add(Gc);
	static int32 Logged = 0;
	if (Logged++ < 3)
		UE_LOG(LogDovahWorld, Display, TEXT("ground %d %d: %d triangles (drawn: %d points, %d sections), box %s, looks %s / %s"), C.Key.X, C.Key.Y, MD.Triangles().Num(),
			SM->GetRenderData() && SM->GetRenderData()->LODResources.Num() ? SM->GetRenderData()->LODResources[0].GetNumVertices() : -1,
			SM->GetRenderData() && SM->GetRenderData()->LODResources.Num() ? SM->GetRenderData()->LODResources[0].Sections.Num() : -1, *SM->GetBoundingBox().ToString(),
			*GetNameSafe(Gc->GetMaterial(0)), *GetNameSafe(Gc->GetMaterial(0) ? Gc->GetMaterial(0)->GetMaterial() : nullptr));
	float Low = FLT_MAX; for (float Z : L.Height) Low = FMath::Min(Low, Z);
	if (C.Water != FLT_MAX && C.Water <= Low) C.Water = FLT_MAX;                // water all under the ground: nothing to see
}

UStaticMesh* ADovahWorld::HitMesh(const FString& Model)    // the model's Havok triangles as a collision-only mesh
{
	if (TObjectPtr<UStaticMesh>* M = HitMeshes.Find(Model)) return *M;
	UStaticMesh* SM = nullptr;
	if (const TArray<FVector3f>* T = HitTris.Find(Model))
	{
		FMeshDescription MD;
		FStaticMeshAttributes Attr(MD);
		Attr.Register();
		auto VPos = Attr.GetVertexPositions();
		const FPolygonGroupID G = MD.CreatePolygonGroup();
		Attr.GetPolygonGroupMaterialSlotNames()[G] = TEXT("Hit");
		const float CM = GameXform::CM;
		for (int32 t = 0; t + 2 < T->Num(); t += 3)
		{
			FVertexInstanceID I[3];
			for (int k = 0; k < 3; ++k)
			{
				const FVector3f& P = (*T)[t + k];
				const FVertexID V = MD.CreateVertex();
				VPos[V] = FVector3f(P.X * CM, -P.Y * CM, P.Z * CM);
				I[k] = MD.CreateVertexInstance(V);
			}
			// Y reflection already reverses handedness; UE's static-mesh collision cooker flips it back.
			// A second swap here makes authored top faces unwalkable to CharacterMovement capsule sweeps.
			MD.CreateTriangle(G, {I[0], I[1], I[2]});
		}
		SM = NewObject<UStaticMesh>(this, MakeUniqueObjectName(this, UStaticMesh::StaticClass(), *(TEXT("Hit_") + FPaths::GetBaseFilename(Model))), RF_Transient);
		SM->GetStaticMaterials().Add(FStaticMaterial(nullptr, TEXT("Hit"), TEXT("Hit")));
		BuildMesh(SM, MD, true);
	}
	HitMeshes.Add(Model, SM);
	return SM;
}

void ADovahWorld::AddCollision(FCell& C)
{
	C.bHit = true;
	++HitCells;
	if (C.Ground)
	{
		C.Ground->GetStaticMesh()->GetBodySetup()->CreatePhysicsMeshes();
		C.Ground->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		C.Ground->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		C.Ground->RecreatePhysicsState();
	}
	for (TPair<FString, TArray<FTransform>>& It : C.Where)
		if (UStaticMesh* SM = HitMesh(It.Key))
		{
			SM->GetBodySetup()->CreatePhysicsMeshes();
			UInstancedStaticMeshComponent* H = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), SM->GetFName()));
			H->SetMobility(EComponentMobility::Movable);
			H->SetStaticMesh(SM);
			H->SetVisibility(false);                                            // collision only: the drawn model is its own component
			H->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
			H->SetupAttachment(GetRootComponent());
			H->SetAbsolute(true, true, true);
			H->RegisterComponent();
			H->AddInstances(It.Value, false, true);
			C.Parts.Add(H);
		}
	for (int32 i : C.Refs) if (const bool* On = Placed.IsValidIndex(i) ? RefOn.Find(Placed[i].Form) : nullptr; On && !*On) ShowRef(Placed[i].Form, false);   // a script turned it off: no collision copy either
	for (int32 i : C.Refs) if (Placed.IsValidIndex(i) && OpenRefs.Contains(Placed[i].Form) && RefSeqs.Contains(Placed[i].Form))   // an open sequence door blocks nothing (OpenSky object-animation.md; DovahQuests setopen does the same for built cells)
		if (UStaticMesh* Hm = HitMeshes.FindRef(PlacedModel[i]))
		{
			const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(Placed[i].Pos, Deg, L, Ro);
			for (USceneComponent* Part : C.Parts) if (UInstancedStaticMeshComponent* H = Cast<UInstancedStaticMeshComponent>(Part); H && H->GetStaticMesh() == Hm)
				for (int32 k = 0; k < H->GetInstanceCount(); ++k) { FTransform X; H->GetInstanceTransform(k, X, true); if (FVector::Dist(X.GetLocation(), FVector(L[0], L[1], L[2]) + C.Shift) < 1.f) { X.SetScale3D(FVector(0.0001f)); H->UpdateInstanceTransform(k, X, true, true); } }
		}
}

// The ref's own model sequence by name (NiControllerSequence: Open / Close ...), held at its end; false = its model has none. The world
// member of DovahQuests' PlaySeq lambda, so doorways and menus can play a load door's or a container lid's Open too.
bool ADovahWorld::PlaySeq(uint32 Ref, const FString& Seq)
{
	const int32* Pi = PlacedIndex.Find(Ref);
	const TSharedPtr<FNif> Nf = Pi && PlacedModel.IsValidIndex(*Pi) ? AnimsOf.FindRef(PlacedModel[*Pi]) : nullptr;
	if (!Nf || !Nf->HasSeq(Seq)) return false;
	RefSeqs.Add(Ref, {Seq, float(FPlatformTime::Seconds() - StartTime)});
	// Its text keys (NiTextKeyExtraData, OpenSky object-animation.md): "Sound: <edid>" plays that SNDR at the ref as the sequence passes
	// it; the other keys (not start / end) reach the ref's OnAnimationEvent. Key time from the sequence start / frequency (unchecked).
	// Knob DK_SEQ_KEYS=0: off.
	if (Knob(TEXT("DK_SEQ_KEYS"), 1) != 0)
		for (const FNif::FSequence& Q : Nf->Sequences) if (Q.Name.Equals(Seq, ESearchCase::IgnoreCase))
			for (const FNif::FTextKey& K : Q.Keys)
			{
				const FString Txt = K.Text.TrimStartAndEnd();
				if (Txt.IsEmpty() || Txt.Equals(TEXT("start"), ESearchCase::IgnoreCase) || Txt.Equals(TEXT("end"), ESearchCase::IgnoreCase)) continue;
				const float T = FMath::Max(0.01f, (K.Time - Q.Start) / FMath::Max(Q.Freq, 1e-3f));
				FTimerHandle H; GetWorldTimerManager().SetTimer(H, FTimerDelegate::CreateWeakLambda(this, [this, Ref, Seq, Txt]()
				{
					const TPair<FString, float>* Now = RefSeqs.Find(Ref); if (!Now || !Now->Key.Equals(Seq, ESearchCase::IgnoreCase)) return;   // stopped or another sequence since
					if (Txt.StartsWith(TEXT("sound:"), ESearchCase::IgnoreCase))
					{
						const uint32* Sd = SoundByName.Find(Txt.Mid(6).TrimStartAndEnd().ToLower()); const FRef* R = Game.Refs.Find(Ref);
						if (!Sd || !R) return;
						bool bLoop = false; const double D0[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R->Pos, D0, L, Ro);
						if (UAudioComponent* Ac = MakeSound(*Sd, FVector(L[0], L[1], L[2]), bLoop)) { Ac->bAutoDestroy = true; Ac->Play(); }
					}
					else if (Quests) { const FString One[1] = {Txt}; Quests->AnimEvents(Ref, One); }
				}), T, false);
			}
	return true;
}

// A script's Disable / Enable on a plain placed ref (OpenSky runtime-state.md): its drawn copy and its collision copy in a built cell
// shrink to nothing / come back, found as the open-door code above does (same mesh, same spot). Cells built later call it for refs a
// script turned off (RefOn). DK_REF_SWITCH=0: off (models stay as at a new game). ponytail: moving parts, particles and addons of the
// ref are not switched; a ref off at a new game is never in Placed (DovahWorld.cpp start-up skips it), so Enable cannot show it yet.
static TMap<int32, TWeakObjectPtr<UStaticMeshComponent>> BigShown;        // large / Is Full LOD refs drawn outside the built cells (UpdateFar), by Placed index
float GLargeRefGrid = 11;                                                   // uLargeRefLODGridSize (Skyrim.ini / SkyrimPrefs.ini; 11 = the game's default, UESP / OpenSky distant-lod.md)

void ADovahWorld::ShowRef(uint32 Form, bool bOn)
{
	static const bool bUse = Knob(TEXT("DK_REF_SWITCH"), 1) != 0;
	const int32* Pi = bUse ? PlacedIndex.Find(Form) : nullptr;
	if (!Pi) return;
	if (const TWeakObjectPtr<UStaticMeshComponent>* B = BigShown.Find(*Pi); B && B->IsValid()) (*B)->SetVisibility(bOn);   // its far copy follows the switch too
	const FRef& R = Placed[*Pi];
	UStaticMesh* Dm = Meshes.FindRef(PlacedModel[*Pi]); UStaticMesh* Hm = HitMeshes.FindRef(PlacedModel[*Pi]);
	for (FCell& C : Cells)
	{
		if (!C.bDone || !C.Refs.Contains(*Pi)) continue;
		const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);
		const FVector At = FVector(L[0], L[1], L[2]) + C.Shift;
		for (USceneComponent* Part : C.Parts)
			if (UInstancedStaticMeshComponent* H = Cast<UInstancedStaticMeshComponent>(Part); H && H->GetStaticMesh() && (H->GetStaticMesh() == Dm || H->GetStaticMesh() == Hm))
				for (int32 k = 0; k < H->GetInstanceCount(); ++k)
				{
					FTransform X; H->GetInstanceTransform(k, X, true);
					if (FVector::Dist(X.GetLocation(), At) >= 1.f) continue;
					X.SetScale3D(FVector(bOn ? R.Scale : 0.0001f)); H->UpdateInstanceTransform(k, X, true, true);
				}
		return;
	}
}

void ADovahWorld::Unload(FCell& C)
{
	for (USceneComponent* P : C.Parts) if (P) P->DestroyComponent();
	C.Parts.Empty(); C.Where.Empty(); C.Ground = nullptr;
	Fx.RemoveAll([&C](const TSharedPtr<FFx>& F) { return F->Cell == C.Key; });
	Movers.RemoveAll([&C](const TSharedPtr<FMover>& M) { return M->Cell == C.Key; });
	HitCells -= C.bHit;
	GrassCount -= C.GrassN; C.GrassN = 0;
	ActorCount -= C.ActorN; C.ActorN = 0; C.ActorDraws.Empty();
	Posers.RemoveAll([&C](const TSharedPtr<FPoser>& P) { return P->Cell == C.Key; });
	if (!C.Interior) Arrows.RemoveAll([&C](const FArrow& A) { const bool bIn = A.bStuck && FMath::FloorToInt(A.Pos.X / (CellUnits * GameXform::CM)) == C.Key.X && FMath::FloorToInt(-A.Pos.Y / (CellUnits * GameXform::CM)) == C.Key.Y; if (bIn && A.Draw) A.Draw->DestroyComponent(); return bIn; });   // stuck arrows go with their open-world cell (ponytail: interiors keep theirs until the cap of 15)
	if (Quests && C.bDone)                                                            // OnUnload, then OnCellDetach (ObjectReference Script)
	{
		auto Tell = [&](const FRef& R) { if (R.Vmad.Num() && !(R.Flags & 0x20)) { Quests->Event(FPapObj{R.Form, -1}, TEXT("OnUnload")); Quests->Event(FPapObj{R.Form, -1}, TEXT("OnCellDetach")); } };
		for (int32 i : C.Refs) Tell(Placed[i]);
		for (int32 i : C.Actors) if (ActorRef.IsValidIndex(i)) Tell(ActorRef[i]);
	}
	if (C.bQueued && (C.Interior || C.Rec)) CellLeft.Add(C.Interior ? C.Interior : C.Rec, DaysGone * 24 + Hour);   // when the player left it (ResetCell)
	C.bQueued = C.bDone = C.bHit = false;
}

// Cell reset (OpenSky cell-reset.md; CK wiki "Cell Reset"): a cell left at least GMST iHoursToRespawnCell game hours ago
// (iHoursToRespawnCellCleared when its location, CELL XLCN, is cleared by Location.SetCleared) goes back to its plugin state as it
// loads again: picked-up items come back, killed actors live again. Kept: a ref with the header flag 0x40000000 No Respawn, an
// actor whose NPC_ lacks ACBS flag 0x08 Respawn (CK wiki), and the whole cell when its encounter zone (CELL XEZN, else the world's
// WRLD XEZN) has ECZN DATA flag 0x01 Never Resets (byte 10; proven: xEdit ECZN DATA, NPC_ ACBS bit 3 Respawn, ref flag 30 No Respawn). Cell.Reset (state "reset") resets
// on the next load whatever the clock says (CK wiki "Reset - Cell"). Doors, locks, OnInit / OnReset: below. Not reset yet: containers,
// actor values, moved refs. ponytail: an interior's actors are listed on its door's open-world cell
// (FCell::Actors), so they reset with that cell's time away, not the interior's.
void ADovahWorld::ResetCell(FCell& C)
{
	const uint32 Id = C.Interior ? C.Interior : C.Rec;
	if (!Id) return;
	bool bScript = false;                                                       // Cell.Reset: the script state "reset" on the cell (DovahNatives cell.reset)
	if (TMap<FString, FPapVal>* St = Quests ? Quests->State.Find(FPapObj{Id, -1}) : nullptr) if (const FPapVal* V = St->Find(TEXT("reset"))) { bScript = V->Truth(); St->Remove(TEXT("reset")); }
	const double* Left = CellLeft.Find(Id);
	if (!Left && !bScript) return;
	const double Away = Left ? DaysGone * 24 + Hour - *Left : 0;
	CellLeft.Remove(Id);
	static float Need[2] = {-1, -1};                                            // GMST iHoursToRespawnCell, iHoursToRespawnCellCleared (missing: never)
	if (Need[0] < 0)
	{
		Need[0] = Need[1] = FLT_MAX;
		for (const TPair<uint32, FRecordInfo>& It : Game.Records)
			if (It.Value.Sig == TEXT("GMST") && (It.Value.Edid == TEXT("iHoursToRespawnCell") || It.Value.Edid == TEXT("iHoursToRespawnCellCleared")))
			{ FActorRec G; GameFiles::ActorRec(It.Value, G); Need[It.Value.Edid.EndsWith(TEXT("Cleared"))] = G.Value; }
	}
	const FRecordInfo* Cr = Game.Records.Find(Id);
	uint32 Loc = 0; FCellExtra Ex;
	if (Cr) GameFiles::ForSub(Cr->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XLCN") && L >= 4) FMemory::Memcpy(&Loc, P, 4); });
	if (Cr) GameFiles::CellExtra(*Cr, Ex);
	if (!Ex.Zone && !C.Interior) if (const FRecordInfo* W = Game.Records.Find(Tamriel)) GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XEZN") && L >= 4) FMemory::Memcpy(&Ex.Zone, P, 4); });
	uint8 ZoneFlags = 0;
	if (const FRecordInfo* Z = Ex.Zone ? Game.Records.Find(Ex.Zone) : nullptr) GameFiles::ForSub(Z->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L > 10) ZoneFlags = P[10]; });
	bool bCleared = false;
	if (Quests && Loc) if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{Loc, -1})) if (const FPapVal* V = St->Find(TEXT("cleared"))) bCleared = V->Truth();
	const bool bReset = bScript || (!(ZoneFlags & 1) && Away >= Need[bCleared]);
	if (!bReset) return;
	int32 Back = 0, Alive = 0; TArray<uint32> Revived;
	for (int32 i : C.Refs) if (!(Placed[i].Flags & 0x40000000) && Taken.Remove(i)) ++Back;
	for (int32 i : C.Refs) Harvested.Remove(Placed[i].Form);                    // picked plants grow back (OpenSky interaction.md "Grow back")
	for (int32 a : C.Actors)
	{
		if (!ActorRef.IsValidIndex(a) || (ActorRef[a].Flags & 0x40000000) || !DeadRefs.Contains(ActorRef[a].Form)) continue;
		FActorRec N; const FRecordInfo* B = Game.Records.Find(ActorRef[a].Base);
		if (B && B->Sig == TEXT("NPC_") && GameFiles::ActorRec(*B, N) && (N.Acbs & 0x08)) { DeadRefs.Remove(ActorRef[a].Form); ++Alive; Revived.Add(ActorRef[a].Form); }   // ponytail: a pick list (LVLN) base: kept dead
	}
	// doors shut (or back open: ONAM) and lock again; scripted refs get OnInit, then OnReset (OpenSky cell-reset.md; CK wiki OnReset). ponytail:
	// their script variables are not made fresh. Knob DK_RESET_DOORS=0 / DK_RESET_EVENTS=0: off.
	static const bool bDoors = Knob(TEXT("DK_RESET_DOORS"), 1) != 0, bEvents = Knob(TEXT("DK_RESET_EVENTS"), 1) != 0;
	// Inventories (OpenSky cell-reset.md): a container whose CONT DATA flags (byte 0) have 0x02 Respawns (unproven: CK wiki "Container")
	// and an actor that lives again get their base's items back (the script inventory is dropped, ItemsOf seeds it again from CNTO on
	// first use); a plain chest keeps what the player put in; an inventory holding a quest item (QuestItem, DovahNatives) is kept whole.
	// Knob DK_RESET_ITEMS=0: off.
	auto Refill = [&](uint32 Ref)
	{
		TMap<uint32, int32>* It = Quests && Knob(TEXT("DK_RESET_ITEMS"), 1) != 0 ? Quests->Items.Find(Ref) : nullptr; if (!It) return;
		for (const TPair<uint32, int32>& X : *It) if (X.Value > 0 && QuestItem(*Quests, X.Key)) return;
		Quests->Items.Remove(Ref);
	};
	for (uint32 A : Revived) Refill(A);
	// Actor values (OpenSky cell-reset.md): an actor that lives again starts from its record (every session change dropped); the living
	// ones of the cell heal (damage dropped, script / effect changes kept). The player is never touched. DK_RESET_AV=0: off.
	if (Quests && Knob(TEXT("DK_RESET_AV"), 1) != 0)
		for (int32 a : C.Actors)
		{
			if (!ActorRef.IsValidIndex(a) || ActorRef[a].Form == PlayerRef || DeadRefs.Contains(ActorRef[a].Form)) continue;
			if (Revived.Contains(ActorRef[a].Form)) { Quests->AvMods.Remove(ActorRef[a].Form); continue; }
			if (TMap<int32, FQuestRun::FAvMods>* Avs = Quests->AvMods.Find(ActorRef[a].Form)) for (TPair<int32, FQuestRun::FAvMods>& It : *Avs) It.Value.Damage = 0;
		}
	for (int32 i : C.Refs)
	{
		const FRef& R = Placed[i];
		if (R.Flags & 0x40000000) continue;
		if (const FRecordInfo* Bc = Game.Records.Find(R.Base); Bc && Bc->Sig == TEXT("CONT"))
		{
			uint8 Cf = 0; GameFiles::ForSub(Bc->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("DATA") && L >= 1) Cf = P[0]; });
			if (Cf & 0x02) Refill(R.Form);
		}
		if (bDoors)
		{
			Unlocked.Remove(R.Form); RefSeqs.Remove(R.Form);
			if (TMap<FString, FPapVal>* St = Quests ? Quests->State.Find(FPapObj{R.Form, -1}) : nullptr) St->Remove(TEXT("open"));
			if (!R.bOpenByDefault) OpenRefs.Remove(R.Form);
			else
			{
				OpenRefs.Add(R.Form);
				const TSharedPtr<FNif> N = PlacedModel.IsValidIndex(i) ? AnimsOf.FindRef(PlacedModel[i]) : nullptr;
				if (N && N->HasSeq(TEXT("Open"))) RefSeqs.Add(R.Form, {TEXT("Open"), -1e6f});
			}
		}
		if (bEvents && Quests && R.Vmad.Num() && !(R.Flags & 0x20)) { Quests->Event(FPapObj{R.Form, -1}, TEXT("OnInit")); Quests->Event(FPapObj{R.Form, -1}, TEXT("OnReset")); }
	}
	UE_LOG(LogDovahWorld, Display, TEXT("cell reset %s: %s after %.0f game h (needs %.0f%s): %d items back, %d actors alive again"), Cr ? *Cr->Edid : TEXT("?"),
		bScript ? TEXT("Cell.Reset") : TEXT("time"), Away, Need[bCleared], bCleared ? TEXT(", cleared") : TEXT(""), Back, Alive);
}

bool ADovahWorld::Built(uint32 Id) const
{
	const FInterior* In = Id ? Interiors.Find(Id) : nullptr;
	return In && In->Cell != INDEX_NONE && Cells[In->Cell].bDone;
}

FVector3f ADovahWorld::ShiftOf(uint32 Id) const
{
	const FInterior* In = Id ? Interiors.Find(Id) : nullptr;
	return In ? In->Shift : FVector3f::ZeroVector;
}

// Interiors wanted now: the player's and every loaded actor's (actors exist only in loaded open-world cells: nearby).
// Built through the same queue as open-world cells; dropped as soon as nobody is in it.
void ADovahWorld::WantInteriors()
{
	TSet<uint32> Want;
	if (PlayerIn) Want.Add(PlayerIn);
	Want.Append(NearDoors);                                                       // behind doorways near the player
	if (JailWant) Want.Add(JailWant);                                             // a jail cell the player is being moved into (DovahTown.cpp JailTick)
	for (const TSharedPtr<FPoser>& P : Posers) if (P->Mind && P->Mind->Cell) Want.Add(P->Mind->Cell);
	for (TPair<uint32, FInterior>& It : Interiors)
	{
		FInterior& In = It.Value;
		const bool bWant = Want.Contains(It.Key);
		if (bWant && (In.Cell == INDEX_NONE || !Cells[In.Cell].bQueued))
		{
			if (In.Cell == INDEX_NONE)
			{
				In.Cell = Cells.Num();
				FCell& C = Cells.AddDefaulted_GetRef();
				C.Key = FIntPoint(MIN_int32 / 2 + In.Cell, MIN_int32 / 2);              // never near the player's grid: only this code loads / drops it
				C.Interior = It.Key; C.Refs = In.Refs; C.Lights = In.Lights; C.Sounds = In.Sounds;
				C.Shift = FVector(In.Shift.X, -In.Shift.Y, In.Shift.Z) * GameXform::CM;
				// Interior water plane (OpenSky sky-water.md "Interior water"): only for a height set on purpose: "has water" (DATA 0x2), a real
				// XCLW, not exactly 0 (71 Skyrim.esm rooms store the editor's 0 and use placed water at other heights: RiftenRaggedFlagon would
				// flood), and between the room's lowest and highest points. Stored shifted (game units) so WaterFlow reads it as is. Knob
				// DK_ROOM_WATER=0 turns it off.
				FIntPoint G; uint32 Fl = 0; float Wz = FLT_MAX; const FRecordInfo* Ci = Game.Records.Find(It.Key);
				if (Ci && Knob(TEXT("DK_ROOM_WATER"), 1) != 0) GameFiles::Cell(*Ci, G, Fl, Wz);
				bool bPlacedThere = false;                                                // a placed water ACTI (WNAM, unproven sub name) within 1 unit of that height: it is the water, no plane (OpenSky sky-water.md)
				if ((Fl & 0x2) && Wz != FLT_MAX)
					for (int32 r : In.Refs)
						if (FMath::Abs(Placed[r].Pos[2] - Wz) <= 1)
							if (const FRecordInfo* B = Game.Records.Find(Placed[r].Base); B && B->Sig == TEXT("ACTI"))
								GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("WNAM") && L >= 4) bPlacedThere = true; });
				if ((Fl & 0x2) && Wz != FLT_MAX && Wz != 0 && !bPlacedThere && In.Box.IsValid && Wz > In.Box.Min.Z && Wz < In.Box.Max.Z)
				{
					C.Water = Wz + In.Shift.Z;
					GameFiles::ForSub(Ci->Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("XCWT") && L >= 4) { uint32 V; FMemory::Memcpy(&V, P, 4); C.WaterType = V ? Game.Global(Ci->Plugin, V) : 0; } });
				}
			}
			ResetCell(Cells[In.Cell]);                                                // left long enough ago: back to its plugin state
			Cells[In.Cell].bQueued = true; Queue.Add(In.Cell);
			for (int32 r : In.Refs) StartModel(PlacedModel[r]);
			UE_LOG(LogDovahWorld, Display, TEXT("interior %s wanted (%s): %d objects, %d lights to load"), *Game.Records.FindRef(It.Key).Edid, It.Key == PlayerIn ? TEXT("player") : NearDoors.Contains(It.Key) ? TEXT("player near its door") : TEXT("actor inside"), In.Refs.Num(), In.Lights.Num());
		}
		else if (!bWant && In.Cell != INDEX_NONE && Cells[In.Cell].bQueued)
		{
			Queue.Remove(In.Cell); Unload(Cells[In.Cell]);
			UE_LOG(LogDovahWorld, Display, TEXT("interior %s dropped (nobody inside)"), *Game.Records.FindRef(It.Key).Edid);
		}
	}
}

// Lighting box: the main view takes the look of the space the player is in (LightFor), each doorway view the look of
// the space it shows (UpdateViews). The sun, sky light and height fog stay the open world's and are never changed.
// Look C (author's choice, 2026-11-11: light sources "more dull and larger cover", light that spreads nicer; our own look for Lumen, not the game's): dimmer, reaching
// further, its colour less strong, more bounce light. Knobs DK_LAMP_DIM (0.6), DK_LAMP_WIDE (1.5), DK_LAMP_SAT (0.75), DK_LAMP_BOUNCE (1.5); all 1 = the game's own light.
void LampLook(UPointLightComponent* P, float Fade, const FLinearColor& Col, float RadiusCm)
{
	P->SetIntensity(FMath::Max(Fade, 0.1f) * LightScale * Knob(TEXT("DK_LAMP_DIM"), 0.6f));
	P->SetLightColor(Col.Desaturate(1 - Knob(TEXT("DK_LAMP_SAT"), 0.75f)));
	P->SetAttenuationRadius(RadiusCm * Knob(TEXT("DK_LAMP_WIDE"), 1.5f));
	P->SetIndirectLightingIntensity(Knob(TEXT("DK_LAMP_BOUNCE"), 1.5f));
}
FLinearColor Lin(const FColor& C) { return FLinearColor(FColor(C.R, C.G, C.B)); }   // game colours read as sRGB (unchecked; as linear the fog was ~5x too strong next to the lit walls: seen)

// An interior's ambient as a cube: each texel = the 6 directional ambient colours (XCLL DALC: game X+ X- Y+ Y- Z+ Z-)
// weighted by its direction squared, x DALC scale. Unchecked (matched by eye to the game): this blend, and which side
// each colour lights: a normal facing +X takes X- (DK_DALC_FLIP=0: X+); the game's inn has dark ceilings (Z+ 21, Z- 68): seen.
void InSpace(USceneComponent* C, bool bInside)
{
	static const bool bOff = !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_NO_CHANNELS")).IsEmpty();   // test knob: leave every part on channel 0
	if (bOff) return;
	if (UPrimitiveComponent* P = Cast<UPrimitiveComponent>(C)) P->SetLightingChannels(!bInside, bInside, false);
	else if (ULightComponent* L = Cast<ULightComponent>(C)) L->SetLightingChannels(!bInside, bInside, false);
}

// Grass sway (OpenSky grass.md): every GRAS model -> its wave period (DATA 24, seconds; 0 -> 2, our pick), read once from GrassOf; the grass looks made
// from them get the weather wind from DovahSky.cpp TickSky through GrassWind (UE cm offset at full weight).
static TMap<FString, float> GrassWaveOf; static TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> GrassLooks; static FLinearColor GrassWindNow(0, 0, 0, 0);
static const TMap<FString, float>& GrassModelWave(const TMap<uint32, TArray<FGrass>>& Of)
{
	if (GrassWaveOf.IsEmpty()) for (const TPair<uint32, TArray<FGrass>>& It : Of) for (const FGrass& G : It.Value) GrassWaveOf.Add(G.Model, G.WavePeriod > 0 ? G.WavePeriod : 2.f);
	return GrassWaveOf;
}
void GrassWind(const FLinearColor& W)
{
	if (W.Equals(GrassWindNow, 0.05f)) return;
	GrassWindNow = W;
	for (int32 i = GrassLooks.Num() - 1; i >= 0; --i) if (UMaterialInstanceDynamic* MI = GrassLooks[i].Get()) MI->SetVectorParameterValue(TEXT("Wind"), W); else GrassLooks.RemoveAtSwap(i);
}

// Tree LOD (OpenSky formats/lod.md + engine/distant-lod.md; layouts from xEdit wbLOD.pas): trees\<ws>.lst = int32 count, then 32-byte types (int32 index,
// float width, height, atlas UV min x, min y, max x, max y, uint32 kept); trees\<ws>.4.<x>.<y>.btt = int32 group count, each int32 type + int32 count, then
// 32-byte refs (3 floats position, float turn about +Z (radians), float scale, uint32 FormID, 2 x uint32 kept). One mesh per type: two crossed planes,
// both faces (DynDOLOD Tree LOD), drawn with the far look (hole over the loaded cells) cut by the atlas alpha (AlphaCut; M_Far needs a remake).
// Per level-4 block inside an exact circle of fTreeLoadDistance (SkyrimPrefs.ini; 75000 = OpenSky's default). DK_TREE_LOD=0: off.
// Unchecked (ours): the planes' foot is the ref position, the atlas top is UV min y, the planes face +X / +Y before the turn.
float GTreeDist = 75000;
struct FTreeType { float W = 0, H = 0; FVector2f Lo, Hi; };
static TMap<int32, FTreeType> TreeTypes; static bool bTreeListRead = false; static FIntPoint LodOrigin(-96, -96);
static TMap<FString, TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>>> TreeShown;

void ADovahWorld::UpdateTrees(const FVector2D& Spot, const FString& Ws, const FString& FarDir)
{
	using namespace GameFilesRead;
	const float CM = GameXform::CM;
	auto Bytes = [&](const FString& Path, TArray<uint8>& B) { const int32* A = InArchive.Find(Path); return A && Archives[*A].Read(Path, B); };
	if (!bTreeListRead)
	{
		bTreeListRead = true;
		TArray<uint8> B;
		if (Bytes(TEXT("lodsettings\\") + Ws + TEXT(".lod"), B) && B.Num() == 16) { int16 X, Y; FMemory::Memcpy(&X, B.GetData(), 2); FMemory::Memcpy(&Y, B.GetData() + 2, 2); LodOrigin = FIntPoint(X, Y); }
		B.Reset();
		if (Bytes(FarDir + TEXT("trees\\") + Ws + TEXT(".lst"), B) && B.Num() >= 4)
		{
			const int32 N = int32(U32(B.GetData()));
			for (int32 i = 0; i < N && 4 + (i + 1) * 32 <= B.Num(); ++i)
			{
				const uint8* P = B.GetData() + 4 + i * 32; FTreeType T;
				T.W = F32(P + 4); T.H = F32(P + 8); T.Lo = FVector2f(F32(P + 12), F32(P + 16)); T.Hi = FVector2f(F32(P + 20), F32(P + 24));
				if (FMath::IsFinite(T.W) && FMath::IsFinite(T.H) && T.W > 0 && T.H > 0) TreeTypes.Add(int32(U32(P)), T);
			}
		}
		UE_LOG(LogDovahWorld, Display, TEXT("tree LOD: %d types (%s.lst), block origin %d %d"), TreeTypes.Num(), *Ws, LodOrigin.X, LodOrigin.Y);
	}
	TSet<FString> Want;
	const bool bOn = Knob(TEXT("DK_TREE_LOD"), 1) != 0 && TreeTypes.Num();
	const int32 R = FMath::CeilToInt(GTreeDist / CellUnits) + 4;
	const int32 Cx = FMath::FloorToInt(Spot.X / CellUnits), Cy = FMath::FloorToInt(Spot.Y / CellUnits);
	auto Floor4 = [](int32 C, int32 O) { return O + FMath::FloorToInt(float(C - O) / 4) * 4; };
	if (bOn)
		for (int32 X = Floor4(Cx - R, LodOrigin.X); X <= Cx + R; X += 4)
			for (int32 Y = Floor4(Cy - R, LodOrigin.Y); Y <= Cy + R; Y += 4)
			{
				const FVector2D Lo(X * CellUnits, Y * CellUnits), Hi((X + 4) * CellUnits, (Y + 4) * CellUnits);
				if (FVector2D::Distance(Spot, FVector2D(FMath::Clamp(Spot.X, Lo.X, Hi.X), FMath::Clamp(Spot.Y, Lo.Y, Hi.Y))) > GTreeDist) continue;
				const FString Btt = FarDir + TEXT("trees\\") + Ws + FString::Printf(TEXT(".4.%d.%d.btt"), X, Y);
				if (InArchive.Contains(Btt)) Want.Add(Btt);
			}
	for (auto It = TreeShown.CreateIterator(); It; ++It)
		if (!Want.Contains(It.Key())) { for (TWeakObjectPtr<UInstancedStaticMeshComponent>& C : It.Value()) if (C.IsValid()) C->DestroyComponent(); It.RemoveCurrent(); }
	if (Want.IsEmpty()) return;
	UMaterialInstanceDynamic* MI = Looks.FindRef(TEXT("treelod"));
	if (!MI)
	{
		FLookChoice Far; Far.Look = ELook::Far;
		if (UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, *Far.Path()))
		{
			MI = UMaterialInstanceDynamic::Create(Parent, this);
			if (UTexture2D* T = TextureNow(TEXT("textures\\terrain\\") + Ws + TEXT("\\trees\\") + Ws + TEXT("treelod.dds"), false)) MI->SetTextureParameterValue(TEXT("BaseColor"), T);
			MI->SetScalarParameterValue(TEXT("AlphaCut"), 1); MI->SetScalarParameterValue(TEXT("Threshold"), 0.5f);   // threshold: our pick (no NIF alpha property here)
			MI->SetVectorParameterValue(TEXT("HideMin"), HideMin); MI->SetVectorParameterValue(TEXT("HideMax"), HideMax);
			Looks.Add(TEXT("treelod"), MI); FarLooks.Add(MI);
		}
	}
	if (!MI) return;
	auto TypeMesh = [&](int32 Type, const FTreeType& T) -> UStaticMesh*
	{
		const FString Key = FString::Printf(TEXT("treelod:%d"), Type);
		if (const TObjectPtr<UStaticMesh>* Have = Meshes.Find(Key)) return *Have;
		FMeshDescription MD; FStaticMeshAttributes Attr(MD); Attr.Register();
		auto VPos = Attr.GetVertexPositions(); auto VUV = Attr.GetVertexInstanceUVs(); auto VNrm = Attr.GetVertexInstanceNormals(); auto VCol = Attr.GetVertexInstanceColors();
		const FPolygonGroupID G = MD.CreatePolygonGroup(); Attr.GetPolygonGroupMaterialSlotNames()[G] = TEXT("S0");
		const float Hw = T.W * 0.5f * CM, Ht = T.H * CM;
		for (int32 Plane = 0; Plane < 2; ++Plane)
			for (int32 Face = 0; Face < 2; ++Face)
			{
				const FVector3f Across = Plane ? FVector3f(0, 1, 0) : FVector3f(1, 0, 0), Nrm = (Plane ? FVector3f(1, 0, 0) : FVector3f(0, -1, 0)) * (Face ? -1.f : 1.f);
				FVertexInstanceID Vi[4];
				for (int32 k = 0; k < 4; ++k)
				{
					const float Sx = (k == 1 || k == 2) ? 1.f : -1.f; const bool bTop = k >= 2;
					const FVertexID Id = MD.CreateVertex(); VPos[Id] = Across * (Sx * Hw) + FVector3f(0, 0, bTop ? Ht : 0);
					Vi[k] = MD.CreateVertexInstance(Id);
					VUV.Set(Vi[k], 0, FVector2f(Sx < 0 ? T.Lo.X : T.Hi.X, bTop ? T.Lo.Y : T.Hi.Y));
					VNrm[Vi[k]] = Nrm; VCol[Vi[k]] = FVector4f(1, 1, 1, 1);
				}
				if (Face == 0) { MD.CreateTriangle(G, {Vi[0], Vi[1], Vi[2]}); MD.CreateTriangle(G, {Vi[0], Vi[2], Vi[3]}); }
				else { MD.CreateTriangle(G, {Vi[0], Vi[2], Vi[1]}); MD.CreateTriangle(G, {Vi[0], Vi[3], Vi[2]}); }
			}
		UStaticMesh* SM = NewObject<UStaticMesh>(this, MakeUniqueObjectName(this, UStaticMesh::StaticClass(), FName(*Key.Replace(TEXT(":"), TEXT("_")))), RF_Transient);
		SM->GetStaticMaterials().Add(FStaticMaterial(MI, TEXT("S0"), TEXT("S0")));
		BuildMesh(SM, MD, false);
		Meshes.Add(Key, SM);
		return SM;
	};
	int32 Made = 0, Trees = 0;
	for (const FString& Btt : Want)
	{
		if (TreeShown.Contains(Btt)) continue;
		TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>>& Shown = TreeShown.Add(Btt);
		TArray<uint8> B;
		if (!Bytes(Btt, B) || B.Num() < 4) continue;
		int32 At = 4; const int32 Groups = int32(U32(B.GetData()));
		for (int32 g = 0; g < Groups && At + 8 <= B.Num(); ++g)
		{
			const int32 Type = int32(U32(B.GetData() + At)), N = int32(U32(B.GetData() + At + 4)); At += 8;
			if (N < 0 || At + int64(N) * 32 > B.Num()) break;                             // a broken count: the rest of the file is skipped
			const FTreeType* T = TreeTypes.Find(Type);
			UStaticMesh* SM = T ? TypeMesh(Type, *T) : nullptr;
			TArray<FTransform> Xs;
			for (int32 i = 0; SM && i < N; ++i)
			{
				const uint8* P = B.GetData() + At + i * 32;
				const float Pos[3] = {F32(P), F32(P + 4), F32(P + 8)}; const float Sc = F32(P + 16);
				const double Deg[3] = {0, 0, FMath::RadiansToDegrees(F32(P + 12))};
				if (!FMath::IsFinite(Pos[0]) || !FMath::IsFinite(Pos[1]) || !FMath::IsFinite(Pos[2]) || !FMath::IsFinite(Sc) || Sc <= 0) continue;
				double L[3], Ro[3]; GameXform::ToUE(Pos, Deg, L, Ro);
				Xs.Emplace(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]), FVector(Sc));
			}
			At += N * 32;
			if (Xs.IsEmpty()) continue;
			UInstancedStaticMeshComponent* Ic = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), SM->GetFName()));
			Ic->SetMobility(EComponentMobility::Movable); Ic->SetStaticMesh(SM); Ic->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Ic->SetCastShadow(false);                                                     // distant LOD casts no near shadows (OpenSky distant-lod.md)
			Ic->SetupAttachment(GetRootComponent()); Ic->SetAbsolute(true, true, true); Ic->RegisterComponent();
			Ic->AddInstances(Xs, false, true);
			Shown.Add(Ic); Trees += Xs.Num(); ++Made;
		}
	}
	if (Made) UE_LOG(LogDovahWorld, Display, TEXT("tree LOD: %d blocks in reach, %d new parts, %d trees"), Want.Num(), Made, Trees);
}

// Far view the game's way: its own LOD files (meshes\terrain\tamriel\, blocks of 4/8/16/32 cells), finer blocks nearer
// the player by the SkyrimPrefs.ini distances, nothing past fBlockMaximumDistance, a hole over the loaded cells.
// No-hole swap (OpenSky distant-lod.md): blocks that leave the wanted set stay drawn, and the hole over the loaded cells keeps its old box,
// until every new block is made and every cell in reach is built (or 8 s pass); then both swap in one frame (DovahWorld.cpp Tick).
// Blocks no longer wanted while still being read are dropped (FarPending). DK_FAR_NO_HOLE=0: the old way (swap at once).
static bool FarNoHole() { static const bool b = Knob(TEXT("DK_FAR_NO_HOLE"), 1) != 0; return b; }
TArray<TWeakObjectPtr<UStaticMeshComponent>> GFarOld; FLinearColor GFarNext[2]; bool GFarWait = false; double GFarSince = 0;

void ADovahWorld::UpdateFar(const FVector2D& Spot, const FIntPoint& MyCell)
{
	const float CM = GameXform::CM;
	const FRecordInfo* WsRec = Game.Records.Find(Tamriel);                     // the far blocks are named by the worldspace's editor ID (meshes\terrain\<edid>\<edid>.L.X.Y)
	const FString Ws = WsRec && !WsRec->Edid.IsEmpty() ? WsRec->Edid.ToLower() : FString(TEXT("tamriel")), FarDir = TEXT("meshes\\terrain\\") + Ws + TEXT("\\");
	const FLinearColor NewMin((MyCell.X - Reach) * CellUnits * CM, -(MyCell.Y + Reach + 1) * CellUnits * CM, 0), NewMax((MyCell.X + Reach + 1) * CellUnits * CM, -(MyCell.Y - Reach) * CellUnits * CM, 0);
	if (FarNoHole()) { GFarNext[0] = NewMin; GFarNext[1] = NewMax; GFarWait = true; GFarSince = FPlatformTime::Seconds(); }   // no-hole swap: applied by Tick (DovahWorld.cpp) when the new cells and blocks are in
	else
	{
		HideMin = NewMin; HideMax = NewMax;
		for (UMaterialInstanceDynamic* MI : FarLooks) { MI->SetVectorParameterValue(TEXT("HideMin"), HideMin); MI->SetVectorParameterValue(TEXT("HideMax"), HideMax); }
	}
	if (FarRoots.IsEmpty())
		for (const TPair<FString, int32>& A : InArchive)
		{
			TArray<FString> P;
			if (A.Key.StartsWith(FarDir + Ws + TEXT(".32.")) && A.Key.ParseIntoArray(P, TEXT(".")) == 5) FarRoots.Add(FIntPoint(FCString::Atoi(*P[2]), FCString::Atoi(*P[3])));
		}
	TMap<FString, FVector> Want;
	TFunction<void(int32, int32, int32)> Pick = [&](int32 L, int32 X, int32 Y)
	{
		const FVector2D Lo(X * CellUnits, Y * CellUnits), Hi((X + L) * CellUnits, (Y + L) * CellUnits);
		const double D = FVector2D::Distance(Spot, FVector2D(FMath::Clamp(Spot.X, Lo.X, Hi.X), FMath::Clamp(Spot.Y, Lo.Y, Hi.Y)));
		if (D > FarMax) return;
		if (L > (D < FarLevel0 ? 4 : D < FarLevel1 ? 8 : 16)) { const int32 H = L / 2; Pick(H, X, Y); Pick(H, X + H, Y); Pick(H, X, Y + H); Pick(H, X + H, Y + H); return; }
		const FString B = Ws + FString::Printf(TEXT(".%d.%d.%d"), L, X, Y);
		const FString Land = FarDir + B + TEXT(".btr"), Obj = FarDir + TEXT("objects\\") + B + TEXT(".bto");
		if (InArchive.Contains(Land)) Want.Add(Land, FVector(Lo.X * CM, -Lo.Y * CM, 0));   // ground blocks are stored from their corner
		if (InArchive.Contains(Obj)) Want.Add(Obj, FVector::ZeroVector);                  // object blocks are in world position
	};
	for (const FIntPoint& R : FarRoots) Pick(32, R.X, R.Y);
	for (auto It = FarShown.CreateIterator(); It; ++It) if (!Want.Contains(It.Key())) { if (It.Value()) { if (FarNoHole()) GFarOld.Add(It.Value()); else It.Value()->DestroyComponent(); } It.RemoveCurrent(); }   // no-hole: old blocks stay until the swap
	for (auto It = FarPending.CreateIterator(); It; ++It) if (!Want.Contains(It.Key())) It.RemoveCurrent();
	for (const TPair<FString, FVector>& W : Want) if (!FarShown.Contains(W.Key) && !FarPending.Contains(W.Key)) { FarPending.Add(W.Key, W.Value); StartModel(W.Key); }
	UE_LOG(LogDovahWorld, Display, TEXT("far view: %d blocks wanted, %d shown"), Want.Num(), FarShown.Num());
	// Large references (WRLD RNAM joined over every plugin: GameFiles LargeRefs) keep their full model out to uLargeRefLODGridSize cells
	// (11 = 5 rings); Is Full LOD refs (record flag 0x10000, unproven: xEdit name) at every distance. Drawn here only while their own cell
	// is not built (PlaceCell drops the copy when it is), in their enable state (RefOn, ShowRef). OpenSky distant-lod.md (rules).
	// DK_LARGE_REFS=0 / DK_FULL_LOD=0: off. ponytail: main model only (no addons, effects, moving parts); the .bto -LargeRef segments
	// are not hidden (the LOD copy sits under the full model); a model still loading shows at the next cell change.
	{
		static TArray<int32> Big; static bool bBigRead = false;
		static const bool bLarge = Knob(TEXT("DK_LARGE_REFS"), 1) != 0, bFullLod = Knob(TEXT("DK_FULL_LOD"), 1) != 0;
		if (!bBigRead)
		{
			bBigRead = true; int32 NLarge = 0;
			for (int32 i = 0; i < Placed.Num(); ++i)
			{
				const FRecordInfo* Cr = Game.Records.Find(Placed[i].Cell);
				if (!Cr || Cr->World != Tamriel) continue;                              // open-world refs only
				const bool bL = bLarge && Game.LargeRefs.Contains(Placed[i].Form);
				if (bL || (bFullLod && (Placed[i].Flags & 0x10000))) { Big.Add(i); NLarge += bL; StartModel(PlacedModel[i]); }
			}
			UE_LOG(LogDovahWorld, Display, TEXT("far refs: %d large (RNAM), %d Is Full LOD, ring %d cells"), NLarge, Big.Num() - NLarge, int32(GLargeRefGrid) / 2);
		}
		TSet<FIntPoint> BuiltKeys; for (const FCell& C : Cells) if (C.bDone && !C.Interior) BuiltKeys.Add(C.Key);
		const int32 Ring = FMath::Max(int32(GLargeRefGrid) / 2, Reach);
		int32 Shown = 0;
		for (int32 i : Big)
		{
			const FRef& R = Placed[i];
			const FIntPoint Key(FMath::FloorToInt(R.Pos[0] / CellUnits), FMath::FloorToInt(R.Pos[1] / CellUnits));
			const bool bNear = FMath::Max(FMath::Abs(Key.X - MyCell.X), FMath::Abs(Key.Y - MyCell.Y)) <= Ring;
			const bool* On = RefOn.Find(R.Form);
			const bool bWant = ((bFullLod && (R.Flags & 0x10000)) || bNear) && !BuiltKeys.Contains(Key) && !Taken.Contains(i);
			TWeakObjectPtr<UStaticMeshComponent>* Have = BigShown.Find(i);
			if (!bWant) { if (Have) { if (Have->IsValid()) (*Have)->DestroyComponent(); BigShown.Remove(i); } continue; }
			if (Have && Have->IsValid()) { ++Shown; continue; }
			UStaticMesh* SM = Meshes.FindRef(PlacedModel[i]);
			if (!SM) { StartModel(PlacedModel[i]); continue; }
			const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])};
			double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);                   // same transform as PlaceCell
			UStaticMeshComponent* Bc = NewObject<UStaticMeshComponent>(this, MakeUniqueObjectName(this, UStaticMeshComponent::StaticClass(), SM->GetFName()));
			Bc->SetMobility(EComponentMobility::Movable); Bc->SetStaticMesh(SM); Bc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Bc->SetupAttachment(GetRootComponent()); Bc->SetAbsolute(true, true, true);
			Bc->SetWorldTransform(FTransform(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]), FVector(R.Scale)));
			Bc->RegisterComponent();
			if (On && !*On) Bc->SetVisibility(false);
			BigShown.Add(i, Bc); ++Shown;
		}
		if (Big.Num()) UE_LOG(LogDovahWorld, Display, TEXT("far refs: %d drawn outside the built cells"), Shown);
	}
	UpdateTrees(Spot, Ws, FarDir);
}

UStaticMesh* ADovahWorld::MakeMesh(const FModel& M, int32 Anim, bool bNoSkinned, int32 Scb, TFunction<bool(const FNifShape&)> Only)
{
	FMeshDescription MD;
	FStaticMeshAttributes(MD).Register();
	TArray<UMaterialInterface*> Mats; TArray<FName> SlotNames;
	FillMesh(M, MD, Mats, SlotNames, [&](const FNifShape& S) { return S.Anim == Anim && !(bNoSkinned && S.Bones.Num()) && (!Only || Only(S)) && (Scb < 0 || (S.Up.Contains(TEXT("Scb")) || S.Name == TEXT("Scb")) == (Scb == 1)); }, nullptr);
	if (Mats.IsEmpty()) return nullptr;
	const FName Clean(*(FPaths::GetBaseFilename(M.Model) + (Anim >= 0 ? FString::Printf(TEXT("_moving%d"), Anim) : FString())));    // named after the model, so the editor shows what it is
	UStaticMesh* SM = NewObject<UStaticMesh>(this, MakeUniqueObjectName(this, UStaticMesh::StaticClass(), Clean), RF_Transient);
	for (int32 i = 0; i < Mats.Num(); ++i) SM->GetStaticMaterials().Add(FStaticMaterial(Mats[i], SlotNames[i], SlotNames[i]));
	BuildMesh(SM, MD, false);
	return SM;
}

void ADovahWorld::FillMesh(const FModel& M, FMeshDescription& MD, TArray<UMaterialInterface*>& Mats, TArray<FName>& SlotNames, TFunctionRef<bool(const FNifShape&)> Use,
	TFunction<void(const FNifShape&, const TArray<FVertexID>&)> OnPoints)
{
	FStaticMeshAttributes Attr(MD);
	auto VPos = Attr.GetVertexPositions();
	auto VNrm = Attr.GetVertexInstanceNormals(); auto VTan = Attr.GetVertexInstanceTangents(); auto VSign = Attr.GetVertexInstanceBinormalSigns();
	auto VUV = Attr.GetVertexInstanceUVs(); auto VCol = Attr.GetVertexInstanceColors();
	auto Slot = Attr.GetPolygonGroupMaterialSlotNames();
	const float CM = GameXform::CM;
	for (const FNifShape& S : M.Nif.Shapes)
	{
		if (!Use(S)) continue;                                                         // still parts, or the parts of one moving node
		if (S.Index.IsEmpty() || S.Pos.IsEmpty() || S.Shader.IsEmpty()) continue;   // no shader = helper part (bones, emitters, flow planes): not drawn
		FLookChoice C = DovahLooks::Decide(S);
		const bool bFar = M.Model.StartsWith(TEXT("meshes\\terrain\\"));               // far-view (LOD) file
		if (bFar) C.Look = ELook::Far;
		const float* GrassWave = C.Look == ELook::Cutout && Knob(TEXT("DK_GRASS_SWAY"), 1) != 0 ? GrassModelWave(GrassOf).Find(M.Model) : nullptr;   // a GRAS model's cut-out part: sways (DovahLooks Cutout)
		const FString Tex0 = S.Textures.Num() > 0 ? TexPath(S.Textures[0]) : FString();
		const FString Tex1 = S.Shader == TEXT("BSLightingShaderProperty") && S.Textures.Num() > 1 ? TexPath(S.Textures[1]) : FString();
		const bool bShine = S.Flags1 & 1;                                              // SLSF1 Specular
		// The game's highlight is pow(N.H, glossiness) (Community Shaders package/Shaders/Lighting.hlsl, MIT: used and edited, may differ from the source;
		// checked against the game's files). Unreal is GGX: the usual Blinn-Phong power -> GGX match alpha = sqrt(2 / (n + 2)) (Walter et al. 2007,
		// Karis "Specular BRDF Reference"), Unreal roughness = sqrt(alpha). Unchecked: the highlight width is not measured in the game.
		const float GlossRough = bShine ? FMath::Sqrt(FMath::Sqrt(2.f / (FMath::Max(S.Gloss, 0.f) + 2.f))) : 0.55f;
		const bool bEffect = S.Shader == TEXT("BSEffectShaderProperty");
		const FString Pal = bEffect && (S.Flags1 & 0x30) && S.Textures.Num() > 1 ? TexPath(S.Textures[1]) : FString();   // SLSF1 Greyscale_To_PaletteColor (0x10) / _Alpha (0x20)
		const FLinearColor UVMove(S.UVScale.X, S.UVScale.Y, S.UVOffset.X, S.UVOffset.Y), UVSpeed(S.UVSpeed.X, S.UVSpeed.Y, 0, 0);
		const FLinearColor Tint = bEffect ? FLinearColor(S.BaseColor.R * S.BaseScale, S.BaseColor.G * S.BaseScale, S.BaseColor.B * S.BaseScale, S.BaseColor.A) : FLinearColor::White;
		const FLinearColor Fall = bEffect && (S.Flags1 & (1u << 6)) ? FLinearColor(S.Falloff[0], S.Falloff[1], S.Falloff[2], S.Falloff[3]) : FLinearColor(1, 1, 1, 1);   // SLSF1 Use_Falloff
		const float Soft = bEffect && (S.Flags1 & (1u << 30)) ? S.SoftDepth * CM : 0.01f;   // SLSF1 Soft_Effect
		const FLinearColor Emit = S.LightType >= 0 ? Lin(S.Emit.ToFColor(false)) * S.EmitMult : FLinearColor::Black;   // glow: every lit part has SLSF1 Own_Emit (DumpRefs -Models); colour read as sRGB (unchecked)
		const FString Glow = S.LightType == 2 && S.Textures.IsValidIndex(2) ? TexPath(S.Textures[2]) : FString();      // glow-type parts: glow map in slot 2
		const FString Key = FString::Printf(TEXT("%s|%s|%s|%.3f|%d|%s|%s|%s|%s|%s|%s|%.2f|%s|%s"), *C.Path(), *Tex0, *Tex1, C.Threshold, bShine, *Pal,
			*UVMove.ToString(), *UVSpeed.ToString(), *Tint.ToString(), *Fall.ToString(), *FString::Printf(TEXT("%d"), S.Flags1 & 0x30), Soft, *Emit.ToString(), *Glow)
			+ (S.Tracks.Num() ? FString::Printf(TEXT("|anim %s %d"), *M.Model, int32(&S - M.Nif.Shapes.GetData())) : FString())   // animated values: its own look (one per model part)
			+ FString::Printf(TEXT("|g%.3f"), GlossRough) + (GrassWave ? FString::Printf(TEXT("|grass%.2f"), *GrassWave) : FString());
		const bool bNewLook = !Looks.Contains(Key);
		UMaterialInstanceDynamic* MI = Looks.FindRef(Key);
		if (!MI)
			if (UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, *C.Path()))
			{
				MI = UMaterialInstanceDynamic::Create(Parent, this);
				if (UTexture2D* T = Tex0.IsEmpty() ? nullptr : Texture(Tex0, M.Tex.Find(Tex0), false)) MI->SetTextureParameterValue(TEXT("BaseColor"), T);
				if (UTexture2D* T = Tex1.IsEmpty() || !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_NO_NORMAL")).IsEmpty() ? nullptr : Texture(Tex1, M.Tex.Find(Tex1), true)) { MI->SetTextureParameterValue(TEXT("Normal"), T); MI->SetScalarParameterValue(TEXT("HasNormal"), 1); }
				MI->SetScalarParameterValue(TEXT("Threshold"), C.Threshold);
				MI->SetScalarParameterValue(TEXT("Shine"), bShine); MI->SetScalarParameterValue(TEXT("GlossRough"), GlossRough);
				MI->SetVectorParameterValue(TEXT("UVMove"), UVMove); MI->SetVectorParameterValue(TEXT("UVSpeed"), UVSpeed);
				MI->SetVectorParameterValue(TEXT("Tint"), Tint); MI->SetVectorParameterValue(TEXT("Falloff"), Fall); MI->SetScalarParameterValue(TEXT("SoftDepth"), Soft);
				MI->SetVectorParameterValue(TEXT("Emit"), Emit * EmitScale);
				if (GrassWave) { MI->SetScalarParameterValue(TEXT("Grass"), 1); MI->SetScalarParameterValue(TEXT("WavePeriod"), *GrassWave); MI->SetVectorParameterValue(TEXT("Wind"), GrassWindNow); GrassLooks.Add(MI); }
				if (C.Look == ELook::Shimmer) MI->SetScalarParameterValue(TEXT("Shimmer"), Knob(TEXT("DK_SHIMMER"), 0.5f));   // heat haze strength (unchecked)
				if (UTexture2D* T = Glow.IsEmpty() ? nullptr : Texture(Glow, M.Tex.Find(Glow), false)) MI->SetTextureParameterValue(TEXT("GlowMap"), T);
				if (UTexture2D* T = Pal.IsEmpty() ? nullptr : Texture(Pal, M.Tex.Find(Pal), false))
				{
					MI->SetTextureParameterValue(TEXT("Palette"), T);
					MI->SetVectorParameterValue(TEXT("PaletteOn"), FLinearColor(S.Flags1 & 0x10 ? 1 : 0, S.Flags1 & 0x20 ? 1 : 0, 0, 0));
					MI->SetScalarParameterValue(TEXT("BaseScale"), FMath::Max(S.BaseScale, 1e-3f));
				}
				Looks.Add(Key, MI);
				if (bNewLook && S.Tracks.Num())
				{
					FShaderAnim& A = ShaderAnims.AddDefaulted_GetRef();
					A.MI = MI; A.Tracks = S.Tracks; A.Emit = S.Emit; A.EmitMult = S.EmitMult; A.Tint = S.BaseColor; A.BaseScale = S.BaseScale; A.Fall = Fall; A.UVMove = UVMove; A.Threshold = C.Threshold; A.bEffect = bEffect;
					static TSet<FString> Told;                                     // one line per new kind at load
					for (const FNifTrack& Tr : S.Tracks) if (!Told.Contains(Tr.Var)) { Told.Add(Tr.Var); UE_LOG(LogDovahWorld, Display, TEXT("shader anim: first '%s' track (%d keys, %.2f..%.2f s) in %s"), *Tr.Var, Tr.Keys.Num(), Tr.Start, Tr.Stop, *M.Model); }
				}
				if ((S.Flags1 & (1u << 29)) && !Glow.IsEmpty()) { GlowLooks.Add(MI); GlowEmit.Add(Emit * EmitScale); }   // SLSF1 External_Emittance: house windows (42 parts)
				if (bFar) { FarLooks.Add(MI); MI->SetVectorParameterValue(TEXT("HideMin"), HideMin); MI->SetVectorParameterValue(TEXT("HideMax"), HideMax); }
			}
		const FName Name(*FString::Printf(TEXT("S%d"), Mats.Num()));
		const FPolygonGroupID G = MD.CreatePolygonGroup();
		Slot[G] = Name; SlotNames.Add(Name); Mats.Add(MI);

		const bool bColors = (S.Flags2 & (1u << 5)) && S.Color.Num() == S.Pos.Num();    // SLSF2 Vertex_Colors
		const bool bVAlpha = (S.Flags1 & (1u << 3)) && !(S.Flags2 & (1u << 29));          // SLSF1 Vertex_Alpha; with SLSF2 Tree_Anim the alpha is sway, not see-through
		const bool bNormals = S.Normal.Num() == S.Pos.Num(), bUV = S.UV.Num() == S.Pos.Num();
		TArray<FVector3f> Tan; Tan.SetNumZeroed(S.Pos.Num());                             // tangents from UVs (per-triangle sum)
		if (bUV)
			for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
			{
				const uint32 A = S.Index[t], B = S.Index[t + 1], Cc = S.Index[t + 2];
				const FVector3f E1 = S.Pos[B] - S.Pos[A], E2 = S.Pos[Cc] - S.Pos[A];
				const FVector2f D1 = S.UV[B] - S.UV[A], D2 = S.UV[Cc] - S.UV[A];
				const float R = D1.X * D2.Y - D2.X * D1.Y;
				if (FMath::Abs(R) < 1e-12f) continue;
				const FVector3f T3 = (E1 * D2.Y - E2 * D1.Y) / R;
				Tan[A] += T3; Tan[B] += T3; Tan[Cc] += T3;
			}
		TArray<FVertexInstanceID> Inst; TArray<FVertexID> Verts;
		for (int32 v = 0; v < S.Pos.Num(); ++v)
		{
			FVector3f P = S.Pos[v];
			const FVector3f N = bNormals && S.Normal[v].IsNormalized() ? S.Normal[v] : FVector3f::UpVector;   // zero-length normals (skinned parts: counted in the skin log) shade as NaN
			if (C.Look == ELook::Decal) P += N * DecalLift;
			const FVertexID V = MD.CreateVertex(); Verts.Add(V);
			VPos[V] = FVector3f(P.X * CM, -P.Y * CM, P.Z * CM);                           // game -> UE: y mirrored (as GameXform)
			const FVertexInstanceID I = MD.CreateVertexInstance(V);
			const FVector3f Nu(N.X, -N.Y, N.Z);
			FVector3f T = Tan[v] - N * FVector3f::DotProduct(N, Tan[v]);
			T = T.IsNearlyZero() ? FVector3f::ForwardVector : T.GetSafeNormal();
			VNrm[I] = Nu; VTan[I] = FVector3f(T.X, -T.Y, T.Z); VSign[I] = BinormalSign;          // mirror flips handedness
			VUV.Set(I, 0, bUV ? S.UV[v] : FVector2f::ZeroVector);
			FColor Cl = bColors ? S.Color[v] : FColor::White;
			if (!bVAlpha) Cl.A = 255;
			VCol[I] = FVector4f(FLinearColor(Cl));
			Inst.Add(I);
		}
		for (int32 t = 0; t + 2 < S.Index.Num(); t += 3)
		{
			const uint32 A = S.Index[t], B = S.Index[t + 1], Cc = S.Index[t + 2];
			if (A >= uint32(Inst.Num()) || B >= uint32(Inst.Num()) || Cc >= uint32(Inst.Num()) || A == B || B == Cc || A == Cc) continue;
			MD.CreateTriangle(G, {Inst[A], Inst[B], Inst[Cc]});                           // game order, like the ground (flipped = walls seen from inside, author's choice, 2026-10-30)
		}
		if (OnPoints) OnPoints(S, Verts);
	}
}

void ADovahWorld::PlaceCell(FCell& C)
{
	if (!C.Interior) MakeGround(C);
	const float CM = GameXform::CM;
	if (C.Water != FLT_MAX)                                                     // the cell's water: one flat sheet at its height, its own water kind (M_GameWater)
		if (UMaterialInterface* Parent = LoadObject<UMaterialInterface>(nullptr, DovahLooks::GameWaterPath))
		{
			FWater Wa; const FRecordInfo* Wr = Game.Records.Find(C.WaterType);
			if (Wr) GameFiles::Water(*Wr, Wa);
			const FString Flow = FString::Printf(TEXT("textures\\water\\skyrim.esm\\flow.%d.%d.dds"), C.Key.X, C.Key.Y);   // ponytail: Skyrim.esm's flow maps only (a mod world's would sit under its own plugin name)
			const bool bFlow = (Wa.Flags & 8) && !C.Interior && InArchive.Contains(Flow);      // FNAM bit 3 Enable Flowmap (DumpRefs -Weather)
			const FString Key = FString::Printf(TEXT("water|%08X|%s"), C.WaterType, bFlow ? *Flow : TEXT(""));
			UMaterialInstanceDynamic* MI = Looks.FindRef(Key);
			if (!MI)
			{
				MI = UMaterialInstanceDynamic::Create(Parent, this);
				MI->SetVectorParameterValue(TEXT("Shallow"), Lin(Wa.C(FWater::Shallow))); MI->SetVectorParameterValue(TEXT("Deep"), Lin(Wa.C(FWater::Deep))); MI->SetVectorParameterValue(TEXT("Reflect"), Lin(Wa.C(FWater::Reflection)));
				MI->SetVectorParameterValue(TEXT("Fog"), FLinearColor(Wa.F(FWater::FogAboveNear) * CM, Wa.F(FWater::FogAboveFar) * CM, Wa.F(FWater::FogAboveAmount), Wa.Opacity / 100.f));   // unchecked: ANAM as percent
				MI->SetVectorParameterValue(TEXT("Refl"), FLinearColor(Wa.F(FWater::Reflectivity), Wa.F(FWater::Fresnel), Knob(TEXT("DK_WATER_SKY"), 0), 0));   // test knob DK_WATER_SKY: the old painted-sky glow (1 = on); default: Lumen's real reflection only
				MI->SetVectorParameterValue(TEXT("Sparkle"), FLinearColor(Wa.F(FWater::SparkleMagnitude), Wa.F(FWater::SparklePower), Wa.F(FWater::SunSpecMagnitude), Wa.F(FWater::SunSpecPower)));
				for (int32 k = 0; k < 3; ++k)                                      // unchecked: UV scale in game units per tile, wind direction clockwise from north, speed in tiles per second
				{
					const float D = FMath::DegreesToRadians(Wa.F(FWater::WindDir1 + k)), S = Wa.F(FWater::WindSpeed1 + k);
					MI->SetVectorParameterValue(*FString::Printf(TEXT("L%d"), k + 1), FLinearColor(Wa.F(FWater::UVScale1 + k) * CM, S * FMath::Sin(D), -S * FMath::Cos(D), Wa.F(FWater::Amplitude1 + k)));
				}
				if (UTexture2D* T = Wa.Noise[0].IsEmpty() ? nullptr : TextureNow(TexPath(Wa.Noise[0]), true)) MI->SetTextureParameterValue(TEXT("Noise"), T);
				if (bFlow)
				{
					const float S = CellUnits * CM, Sc = Wa.F(FWater::FlowmapScale);
					MI->SetVectorParameterValue(TEXT("Flow"), FLinearColor(C.Key.X * S, -(C.Key.Y + 1) * S, S, Sc > 0 ? Sc : 1.f));   // the map's north-west corner in UE (rows run north -> south)
					if (UTexture2D* T = TextureNow(Flow, true)) MI->SetTextureParameterValue(TEXT("FlowMap"), T);
					if (UTexture2D* T = Wa.Noise[3].IsEmpty() ? nullptr : TextureNow(TexPath(Wa.Noise[3]), true)) MI->SetTextureParameterValue(TEXT("FlowNormals"), T);
				}
				Looks.Add(Key, MI);
			}
			UStaticMeshComponent* Wc = NewObject<UStaticMeshComponent>(this, *FString::Printf(TEXT("Water_%d_%d"), C.Key.X, C.Key.Y));
			Wc->SetMobility(EComponentMobility::Movable);
			Wc->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane")));    // 100 cm square, centred
			Wc->SetMaterial(0, MI);
			Wc->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Wc->SetupAttachment(GetRootComponent());
			Wc->SetAbsolute(true, true, true);
			Wc->SetWorldLocationAndRotation(FVector((C.Key.X + 0.5) * CellUnits * CM, -(C.Key.Y + 0.5) * CellUnits * CM, C.Water * CM), FRotator::ZeroRotator);
			Wc->SetWorldScale3D(FVector(CellUnits * CM / 100.0, CellUnits * CM / 100.0, 1));
			if (const FInterior* Ii = C.Interior ? Interiors.Find(C.Interior) : nullptr)   // an interior's plane: its box + 64 units each side (OpenSky sky-water.md)
			{
				const FVector3f Mid = Ii->Box.GetCenter(), Size = Ii->Box.GetSize() + FVector3f(128);
				Wc->SetWorldLocation(FVector(Mid.X, -Mid.Y, 0) * CM + FVector(C.Shift.X, C.Shift.Y, C.Water * CM));
				Wc->SetWorldScale3D(FVector(Size.X * CM / 100.0, Size.Y * CM / 100.0, 1));
			}
			Wc->RegisterComponent();
			C.Parts.Add(Wc);
		}
	for (int32 i : C.Lights)
	{
		const FRef& R = Lit[i];
		FLight Li, Em;
		if (!GameFiles::Light(Game.Records[R.Base], Li)) continue;
		const FRecordInfo* E = R.Emit ? Game.Records.Find(R.Emit) : nullptr;     // XEMI: colour from another LIGH, or from a region (the weather's sunlight: TickLights; unchecked)
		if (E && E->Sig == TEXT("LIGH") && GameFiles::Light(*E, Em)) Li.Color = Em.Color;
		if (R.bLig) { Li.Fade += R.Lig[1]; Li.Fov += R.Lig[0]; }                // XLIG: the placed light's own fade / FOV offsets on its base (CK "Fade Offset", "FOV Offset"; unchecked: added, not measured)
		UPointLightComponent* P = NewObject<UPointLightComponent>(this);
		P->SetMobility(EComponentMobility::Movable);
		// from Community Shaders package/Shaders/Lighting.hlsl (MIT), used and edited: may differ from the source; checked against the game's files:
		// the game's point light = colour x fade x (1 - (d / radius)^2), 0 past the radius; its LIGH falloff exponent is not in that sum.
		// Unreal's non-inverse-square light is (1 - saturate((d / radius)^2))^exponent (DynamicLightingCommon.ush RadialAttenuation): exponent 1 = the same curve.
		P->bUseInverseSquaredFalloff = false;
		P->SetLightFalloffExponent(1.f);
		LampLook(P, Li.Fade, Lin(Li.Color), (R.Radius > 0 ? R.Radius : Li.Radius) * CM);    // XRDS: the placed light's own radius
		P->SetCastShadows((Li.Flags & (GameFiles::LightShadowOmni | GameFiles::LightShadowHemi | GameFiles::LightShadowSpot)) != 0);   // ponytail: spot / hemisphere shadow lights drawn as round lights (cone direction unchecked)
		if ((Li.Flags & (GameFiles::LightFlicker | GameFiles::LightFlickerSlow | GameFiles::LightPulse | GameFiles::LightPulseSlow)) || (E && E->Sig == TEXT("REGN")))
			LiveLights.Add({P, FVector(R.Pos[0] * CM, -R.Pos[1] * CM, R.Pos[2] * CM) + C.Shift, P->Intensity, Li, E && E->Sig == TEXT("REGN"), FMath::FRand() * 100});
		P->SetupAttachment(GetRootComponent());
		P->SetAbsolute(true, true, true);
		P->SetWorldLocation(FVector(R.Pos[0] * CM, -R.Pos[1] * CM, R.Pos[2] * CM) + C.Shift);
		P->RegisterComponent();
		C.Parts.Add(P);
	}
	for (int32 i : C.Sounds)
	{
		const FRef& R = Game.Refs[Heard[i].Key];
		bool bLoop = false;
		const FVector At = FVector(R.Pos[0] * CM, -R.Pos[1] * CM, R.Pos[2] * CM) + C.Shift;
		UAudioComponent* A = MakeSound(Heard[i].Value, At, bLoop);
		if (!A) continue;
		A->AudioComponentUserID = FName(*FString::FromInt(C.Interior));       // the space it sounds in (TickSounds)
		C.Parts.Add(A);
		FPlaying& P = Sounding.Add_GetRef({A, Heard[i].Value, bLoop});
		P.A = P.B = At;
		if (R.PrimType == 4)                                                     // a line along the ref's X (XPRM type 4: bounds Y, Z 0..16 on all 406 sound refs that have one)
		{
			const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])};
			double L[3], Ro[3]; GameXform::ToUE(R.Pos, Deg, L, Ro);
			const FVector Half = FRotator(Ro[0], Ro[1], Ro[2]).RotateVector(FVector(R.Prim[0] * R.Scale * CM * Knob(TEXT("DK_SOUND_LINE"), 1.f), 0, 0));   // XPRM holds half sizes (DumpRefs -Sounds); unchecked: the line is centred on the ref (knob DK_SOUND_LINE scales it)
			P.A = At - Half; P.B = At + Half;
		}
	}
	TMap<UStaticMesh*, TArray<FTransform>> ByMesh;
	UStaticMesh* Quad = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));    // particles: 100 cm square, faces +Z
	TMap<FString, TSharedPtr<FMover>> Moving;                                  // moving-part mesh -> its mover in this cell
	// Holder / HolderAnim / Pre: an addon hung on a moving node of the model it hangs on (world = Pre * that node now * T)
	bool bFurniture = false;                                                    // furniture (FURN) plays its sequences only when used: those parts stay still, those effects off
	uint32 PutRef = 0;                                                          // the placed ref being put (its moving parts follow ADovahWorld::RefSeqs)
	TFunction<void(const FString&, const FTransform&, int32, int32, TSharedPtr<FNif>, int32, const FTransform&)> Put =
		[&](const FString& Model, const FTransform& T, int32 i, int32 Depth, TSharedPtr<FNif> Holder, int32 HolderAnim, const FTransform& Pre)
	{
		if (UStaticMesh* SM = Meshes.FindRef(Model)) ByMesh.FindOrAdd(SM).Add(Pre * T);
		const TSharedPtr<FNif> Own = AnimsOf.FindRef(Model);
		for (int32 a = 0; Own && a < Own->Anims.Num(); ++a)                     // its moving parts
		{
			const FString Key = FString::Printf(TEXT("%s#%d"), *Model, a);
			UStaticMesh* SM = Meshes.FindRef(Key);
			if (!SM) continue;
			static const bool bObjAnim = Knob(TEXT("DK_OBJECT_ANIM"), 1) != 0;   // living-environment switch (OpenSky living-environment.md): 0 = every placed moving part still at its start pose (doors and the Helgen gate too)
			if (!bObjAnim || (bFurniture && Depth == 0 && Own->Anims[a].bSeq)) { ByMesh.FindOrAdd(SM).Add(UeXf(Own->AnimAt(a, 0)) * Pre * T); continue; }   // still, at its start pose
			TSharedPtr<FMover>& Mv = Moving.FindOrAdd(Key);
			if (!Mv)
			{
				Mv = MakeShared<FMover>(); Mv->Anims = Own; Mv->Anim = a; Mv->Cell = C.Key;
				Mv->Draw = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), SM->GetFName()));
				Mv->Draw->SetMobility(EComponentMobility::Movable);
				Mv->Draw->SetStaticMesh(SM);
				Mv->Draw->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				Mv->Draw->SetupAttachment(GetRootComponent());
				Mv->Draw->SetAbsolute(true, true, true);
				Mv->Draw->RegisterComponent();
				C.Parts.Add(Mv->Draw);
				Movers.Add(Mv);
			}
			Mv->Where.Add(Pre * T); Mv->Refs.Add(PutRef);
			Mv->Draw->AddInstance(UeXf(Own->AnimAt(a, 0)) * Pre * T, true);
		}
		static const bool bWorldFx = Knob(TEXT("DK_WORLD_FX"), 1) != 0;          // living-environment switch: 0 = no placed models' particles
		const TSharedPtr<TArray<FNifParticles>>* Sys = bWorldFx ? FxOf.Find(Model) : nullptr;
		for (int32 p = 0; Sys && Quad && p < (*Sys)->Num(); ++p)               // its particle systems: one instanced quad component each
		{
			UMaterialInstanceDynamic* MI = Looks.FindRef(FString::Printf(TEXT("fx|%s|%d"), *Model, p));
			if (!MI || (bFurniture && Depth == 0 && (**Sys)[p].bSeq)) continue;
			TSharedPtr<FFx> F = MakeShared<FFx>();
			F->Defs = *Sys; F->Def = p; F->Own = Own; F->Holder = Holder; F->HolderAnim = HolderAnim; F->Pre = Pre; F->Post = T; F->Cell = C.Key; F->Rng.Initialize(i * 31 + p);
			UInstancedStaticMeshComponent* D = NewObject<UInstancedStaticMeshComponent>(this, MakeUniqueObjectName(this, UInstancedStaticMeshComponent::StaticClass(), *(TEXT("Fx_") + FPaths::GetBaseFilename(Model))));
			D->SetMobility(EComponentMobility::Movable);
			D->SetStaticMesh(Quad);
			D->SetMaterial(0, MI);
			D->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			D->SetCastShadow(false);
			D->NumCustomDataFloats = 8;
			D->SetupAttachment(GetRootComponent());
			D->SetAbsolute(true, true, true);
			D->RegisterComponent();
			F->Draw = D;
			C.Parts.Add(D);
			Fx.Add(F);
		}
		const TArray<FNifAddon>* Ad = Depth < 2 ? AddonsOf.Find(Model) : nullptr;
		for (int32 a = 0; Ad && a < Ad->Num(); ++a)                            // addon nodes: the ADDN model hung at the node
			if (const FString* Am = AddonModel.Find((*Ad)[a].Index))
			{
				const FNifAddon& A = (*Ad)[a];
				FNifXf Spot; Spot.T = A.At; Spot.X = A.AxisX; Spot.Y = A.AxisY; Spot.Z = A.AxisZ;
				if (A.Anim >= 0 && Own) Put(*Am, Pre * T, i * 7 + a + 1, Depth + 1, Own, A.Anim, UeXf(Spot));   // on a moving node: follows it
				else Put(*Am, T, i * 7 + a + 1, Depth + 1, nullptr, -1, UeXf(Spot) * Pre);
			}
	};
	for (int32 i : C.Refs)
	{
		const FString& Model = PlacedModel[i];
		if (!Meshes.FindRef(Model) && !FxOf.Contains(Model) && !AddonsOf.Contains(Model)) continue;
		const FRef& R = Placed[i];
		const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])};
		double L[3], Ro[3];
		GameXform::ToUE(R.Pos, Deg, L, Ro);
		const FTransform T(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]) + C.Shift, FVector(R.Scale));
		if (Meshes.FindRef(Model) && HitTris.Contains(Model)) C.Where.FindOrAdd(Model).Add(T);
		const FRecordInfo* Base = Game.Records.Find(R.Base);
		if (Taken.Contains(i)) continue;                                           // picked up (this game or a loaded save)
		bFurniture = Base && Base->Sig == TEXT("FURN");
		PutRef = R.Form;
		Put(Model, T, i, 0, nullptr, -1, FTransform::Identity);
	}
	bFurniture = false;
	PutRef = 0;
	C.ActorN = C.Actors.Num(); ActorCount += C.ActorN;
	for (const FCell::FActorDraw& A : C.ActorDraws)                            // actors: body, armour, head; the skeleton brings the collision
	{
		for (const FString& M : A.Models)
		{
			// no still copy of an actor's skeleton collision where it was placed: it stayed when the actor moved and threw MQ101's cart
			// (riders placed in it; "physics hit ... Hit_skeleton"); actors block with their moving capsule (MakeBody)
			Put(M, A.T, 0, 0, nullptr, -1, FTransform::Identity);                 // parts with no bones
		}
		TSharedPtr<FPoser> P = MakeBody(A, C.Key, C.Parts);
		if (!P) continue;
		if (A.Ref && Knob(TEXT("DK_ADDON_GRAPHS"), 1) != 0)                       // a worn part whose model names its own behaviour graph (armour addon: tails, effects) starts it as
			for (const FString& M : A.Models)                                      // the actor's sub-graph (AddSubGraph, DovahQuests.cpp; once per actor: a rebuilt cell replaces it). DK_ADDON_GRAPHS=0: off
			{
				FString File = M; int32 Cut = INDEX_NONE;
				if (File.FindChar(TEXT('|'), Cut) || File.FindChar(TEXT('@'), Cut)) File.LeftInline(Cut);
				if (File == A.Skeleton || !GraphOf.Contains(File)) continue;
				RemoveSubGraph(A.Ref, File); AddSubGraph(A.Ref, File);
			}
		if (DeadRefs.Contains(A.Ref)) { Posers.Add(P); Die(*P); continue; }        // killed before (this game or a loaded save): its ragdoll, no AI
		if (const FRef* R = Game.Refs.Find(A.Ref))                                 // AI packages: the NPC_'s own list, else its templates' (template flag 0x20: below)
		{
			TSharedPtr<FMind> Mi = MakeShared<FMind>();
			Mi->Ref = A.Ref; Mi->Npc = A.Npc; Mi->Race = A.Race;
			uint32 Defaults = 0;
			for (uint32 N = A.Npc, d = 0; d < 8 && (Mi->List.IsEmpty() || !Defaults) && N; ++d)
			{
				FActorRec Nr; if (const FRecordInfo* Ri = Game.Records.Find(N)) { GameFiles::ActorRec(*Ri, Nr); if (Ri->Sig == TEXT("NPC_")) { if (Mi->List.IsEmpty()) Mi->List = Nr.List; if (!Defaults) Defaults = Nr.Defaults; } if (Mi->Name.IsEmpty()) Mi->Name = Ri->Edid; }
				N = Nr.Tpl;
			}
			// ACBS template flag 0x20 Use AI Packages (proven: xEdit wbActorTemplateUse*; GameFiles::Looks' Packages): the packages are
			// the template's, walked while each NPC_ sets 0x20 and has a template; a pick-list (LVLN) on the way keeps the walk above.
			// Knob DK_TPL_PACKAGES=0: the old "first NPC_ with a list" walk only.
			if (Knob(TEXT("DK_TPL_PACKAGES"), 1) != 0)
				for (uint32 N = A.Npc, d = 0; d < 8 && N; ++d)
				{
					const FRecordInfo* Ri = Game.Records.Find(N); FActorRec Nr;
					if (!Ri || Ri->Sig != TEXT("NPC_") || !GameFiles::ActorRec(*Ri, Nr)) break;
					if (!(Nr.TFlags & 0x20) || !Nr.Tpl) { Mi->List = Nr.List; break; }
					N = Nr.Tpl;
				}
			FActorRec Dl; if (const FRecordInfo* Ri = Game.Records.Find(Defaults)) GameFiles::ActorRec(*Ri, Dl);   // CK wiki: when no package in the list passes, the Default Package List (DPLT, a FLST) is tried top-down
			Mi->List.Append(Dl.List);   // ponytail: the global DOBJ "Default Pack List" below it is not read (Riverwood's NPCs all have a DPLT)
			Mi->HomeCell = DoorsOut.Contains(R->Cell) ? R->Cell : 0;
			Mi->Home = FVector3f(R->Pos[0], R->Pos[1], R->Pos[2]);
			Mi->Cell = Mi->HomeCell; Mi->Pos = Mi->Home; Mi->BodyIn = 0;   // drawn at its door outside until Think hides it or moves it in
			if (Mi->List.Num() || AliasPacks.Contains(A.Ref)) P->Mind = Mi;              // no packages of its own, but a quest alias gives it some (MQ101's cart horses)
		}
		Posers.Add(P);
	}
	for (TPair<UStaticMesh*, TArray<FTransform>>& It : ByMesh)
	{
		UHierarchicalInstancedStaticMeshComponent* H = NewObject<UHierarchicalInstancedStaticMeshComponent>(this,
			MakeUniqueObjectName(this, UHierarchicalInstancedStaticMeshComponent::StaticClass(), It.Key->GetFName()));
		H->SetMobility(EComponentMobility::Movable);
		H->SetStaticMesh(It.Key);
		H->SetCollisionEnabled(ECollisionEnabled::NoCollision);    // collision: the model's own Havok shapes (AddCollision)
		H->SetupAttachment(GetRootComponent());
		H->SetAbsolute(true, true, true);
		H->RegisterComponent();
		H->AddInstances(It.Value, false, true); H->BuildTreeIfOutdated(false, true);   // tree now, not in the background: a draw task read the half-swapped tree (seen: a crash)
		C.Parts.Add(H);
	}
	PlaceGrass(C);
	// REFR ONAM "Open by Default": the door starts open, its Open sequence held at the end (start far in the past), once per run per
	// door so a door the player closed stays closed (ponytail: OpenRefs is not saved, so neither is this). Knob DK_DOOR_START_OPEN=0.
	static TSet<uint32> StartOpen;
	if (Knob(TEXT("DK_DOOR_START_OPEN"), 1) != 0)
		for (int32 i : C.Refs) if (Placed.IsValidIndex(i) && Placed[i].bOpenByDefault && !StartOpen.Contains(Placed[i].Form))
		{
			StartOpen.Add(Placed[i].Form); OpenRefs.Add(Placed[i].Form);
			const TSharedPtr<FNif> N = PlacedModel.IsValidIndex(i) ? AnimsOf.FindRef(PlacedModel[i]) : nullptr;
			if (N && N->HasSeq(TEXT("Open"))) RefSeqs.Add(Placed[i].Form, {TEXT("Open"), -1e6f});
		}
	C.bDone = true;
	for (uint32 Hz : CellHazards.FindRef(C.Interior ? C.Interior : C.Rec))       // placed hazards (PHZD) of this cell, unless a script turned one off; ponytail: persistent-cell PHZD not found here
		if (const FRef* Hr = Game.Refs.Find(Hz); Hr && RefOn.FindRef(Hz, true))
		{ const double Deg[3] = {0, 0, 0}; double L[3], Ro[3]; GameXform::ToUE(Hr->Pos, Deg, L, Ro); SpawnHazard(Hr->Base, FVector(L[0], L[1], L[2]) + C.Shift, true); }
	if (!C.Interior) for (int32 i : C.Refs) if (TWeakObjectPtr<UStaticMeshComponent> B; BigShown.RemoveAndCopyValue(i, B) && B.IsValid()) B->DestroyComponent();   // its own copy is in now: the far one goes (UpdateFar)
	for (int32 i : C.Refs) if (const bool* On = RefOn.Find(Placed[i].Form); On && !*On) ShowRef(Placed[i].Form, false);   // turned off by a script before this build
	if (Quests)                                                                        // OnCellAttach, then OnLoad, to every scripted ref of the cell (ObjectReference Script; cells built before the quests start: unchecked, not sent)
	{
		auto Tell = [&](const FRef& R) { if (R.Vmad.Num() && !(R.Flags & 0x20)) { Quests->Event(FPapObj{R.Form, -1}, TEXT("OnCellAttach")); Quests->Event(FPapObj{R.Form, -1}, TEXT("OnLoad")); } };
		for (int32 i : C.Refs) Tell(Placed[i]);
		for (int32 i : C.Actors) if (ActorRef.IsValidIndex(i)) Tell(ActorRef[i]);
	}
	if (C.Interior)
	{
		for (USceneComponent* Part : C.Parts) InSpace(Part, true);
		int32 Drawn = 0; for (const TPair<UStaticMesh*, TArray<FTransform>>& It : ByMesh) Drawn += It.Value.Num();
		const FInterior& In = Interiors[C.Interior];
		UE_LOG(LogDovahWorld, Display, TEXT("interior %s built: %d objects (%d model copies drawn, %d moving parts), %d lights; offset %.0f %.0f %.0f game units, box %s (%.0f s)"),
			*Game.Records.FindRef(C.Interior).Edid, C.Refs.Num(), Drawn, Moving.Num(), C.Lights.Num(), In.Shift.X, In.Shift.Y, In.Shift.Z, *In.Box.ToString(), FPlatformTime::Seconds() - StartTime);
	}
}

// Actors the game's way: base NPC_ or pick list (rolled again each time the cell loads, for a level-1 player), its
// templates, race skin + outfit armour (GameFiles::Looks / ActorModels, checked against xEdit by DumpRefs -Actors), the
// FaceGen head, the race skeleton (its Havok shapes are the collision). Size = race height x NPC height x ref scale.
// Parts with bones become skeletal meshes on the race's Havok skeleton (MakeSkin), standing in their stored pose.
void ADovahWorld::RollActors(FCell& C)
{
	C.ActorDraws.Reset();
	for (int32 a : C.Actors) RollActor(C, a);
}

void ADovahWorld::RollActor(FCell& C, int32 a)   // one actor's looks into the cell's draw list (its models start loading); PlaceCell draws it
{
	const FRef& R = ActorRef[a];
	FActorLooks L;
	if (!GameFiles::Looks(Game, R.Base, 1, ActorRand, L, 0, -1, R.LevelMod)) return;   // XLCM difficulty (DK_LEVEL_MOD=0 off)
	const double Deg[3] = {FMath::RadiansToDegrees(R.Rot[0]), FMath::RadiansToDegrees(R.Rot[1]), FMath::RadiansToDegrees(R.Rot[2])};
	double Lo[3], Ro[3];
	const TArray<uint32>* Ds = DoorsOut.Find(R.Cell);
	GameXform::ToUE(Ds ? Game.Refs[(*Ds)[0]].DoorPos : R.Pos, Deg, Lo, Ro);         // inside an interior: the body waits (hidden) at its door's open-world side
	FCell::FActorDraw& D = C.ActorDraws.AddDefaulted_GetRef();
	D.Ref = R.Form; D.Footsteps = FootstepsOf(L);
	D.T = FTransform(FRotator(Ro[0], Ro[1], Ro[2]), FVector(Lo[0], Lo[1], Lo[2]), FVector(R.Scale * L.Height));
	ActorDraw(L, D);
}

void ADovahWorld::ActorDraw(const FActorLooks& L, FCell::FActorDraw& D, bool bFirstPerson)
{
	D.Npc = L.Npc; D.Race = L.Race; D.Skeleton = L.Skeleton; D.Behavior = L.Behavior;
	D.Armor = 0; for (uint32 Armo : L.Worn) if (const FRecordInfo* R = Game.Records.Find(Armo)) { FItem I; GameFiles::Item(*R, I); const uint32 Sub[2] = {D.Ref, Armo}; D.Armor += Quests && D.Ref ? PapNatives::PerkValue(*Quests, D.Ref, 85, I.Armor, Sub) : I.Armor; }   // Mod Armor Rating (85) per worn piece (read when the body is made)
	if (bFirstPerson) { D.Skeleton = TEXT("meshes\\actors\\character\\_1stperson\\skeleton.nif"); D.Behavior = TEXT("meshes\\actors\\character\\_1stperson\\firstperson.hkx"); }   // the exe's own paths (strings in SkyrimSE.exe; not in the plugins)
	if (bFirstPerson) if (const TSharedPtr<FHkBehavior> B = BehaviorFor(D.Behavior); B && !B->Skeleton.IsEmpty()) HkxOf.Add(D.Skeleton, B->Skeleton.ToLower());
	TArray<FString> Ms = GameFiles::ActorModels(Game, L, bFirstPerson);
	if (!bFirstPerson && Ms.Num() && Ms.Last().Contains(TEXT("\\facegeom\\")) && !InArchive.Contains(Ms.Last())) { Ms.Pop(); Ms.Append(HeadParts(L)); }   // no baked FaceGen head (the player, a mod's NPC): its head parts (OpenSky head-part-assembly.md)
	if (const TMap<FString, FPapVal>* St = Quests && D.Ref && Knob(TEXT("DK_EYE_TEXTURE"), 1) != 0 ? Quests->State.Find(FPapObj{D.Ref, -1}) : nullptr)   // Actor.SetEyeTexture: the head model gets that TXST on its eye parts (StartModel "@")
		if (const FPapVal* Eye = St->Find(TEXT("eye_texture")); Eye && Eye->O.Form)
			for (FString& M : Ms) if (M.Contains(TEXT("\\facegeom\\")) && !M.Contains(TEXT("|")) && !M.Contains(TEXT("@"))) M += FString::Printf(TEXT("@%08X"), Eye->O.Form);
	const bool bBones = SkelFor(D.Skeleton).IsValid();
	Ms.Add(D.Skeleton);
	for (FString M : Ms)
	{
		TArray<FString> Two; M.ParseIntoArray(Two, TEXT("|"));
		if (Two.IsEmpty()) continue;
		FString File = Two[0]; int32 At = INDEX_NONE;
		if (File.FindChar(TEXT('@'), At)) File.LeftInline(At);                   // "@" = a texture swap (StartModel)
		if (!InArchive.Contains(File)) continue;                                 // e.g. no FaceGen head file
		if (Two.Num() == 2) M = FString::Printf(TEXT("%s|%s|%.0f"), *Two[0], *Two[1], L.Weight);
		if (bBones && M != D.Skeleton) SkinOf.FindOrAdd(M, D.Skeleton);         // ponytail: a model is built on the first skeleton it is seen with
		D.Models.Add(M);
		StartModel(M);
	}
}

// Grass the game's way: the ground paint offers grass (LTEX -> GRAS, read live, checked against xEdit by DumpRefs -Grass).
// Spreading rules are from the earlier Python version (not checked against the game yet): a try every GrassStep units; the
// texture painted there is picked by its blend weight (base 1, then each layer: others x (1 - a), it + a); its grass kinds
// in random order each take the spot by Density %, moved up to Position Range, kept to Min-Max Slope and the water rule;
// Height Range = size spread; land colour + Color Range darkening, Fit to Slope and sway are in; cut at GrassFade.
void ADovahWorld::PlaceGrass(FCell& C)
{
	FLandCell L;
	const TArray<uint8>* D = C.LandCell ? Game.Land.Find(C.LandCell) : nullptr;
	if (C.Grass.IsEmpty() || !D || Knob(TEXT("DK_GRASS"), 1) == 0 ||!GameFiles::Land(*D, L) || !FPlatformMisc::GetEnvironmentVariable(TEXT("DK_COMPARE")).IsEmpty()) return;   // compare pictures: grass off (the real game's tg)
	static int32 NoGrass = -1;                                                 // WRLD DATA flag 0x80 "No Grass" (unproven: OpenSky Worldspace flags, not checked vs xEdit)
	if (NoGrass < 0) { NoGrass = 0; if (const FRecordInfo* W = Game.Records.Find(Tamriel)) GameFiles::ForSub(W->Raw, [&](const FString& S, const uint8* P, int32 Len) { if (S == TEXT("DATA") && Len >= 1) NoGrass = (P[0] & 0x80) ? 1 : 0; }); }
	if (NoGrass == 1) return;
	static const bool bSlopeFit = Knob(TEXT("DK_GRASS_SLOPE"), 1) != 0;       // DK_GRASS_SLOPE=0: all blades stand straight up (the old way)
	FRandomStream Rng(C.Key.X * 7919 + C.Key.Y);                               // same cell = same grass
	const float CM = GameXform::CM;
	TMap<UStaticMesh*, TArray<FTransform>> ByMesh;
	static const bool bLandTint = Knob(TEXT("DK_GRASS_TINT"), 1) != 0;         // DK_GRASS_TINT=0: grass keeps its texture colour (the old way); needs the M_Cutout* looks remade
	TMap<UStaticMesh*, TArray<FLinearColor>> TintOf;
	const int32 N = FMath::FloorToInt(CellUnits / GrassStep);
	auto H = [&](int32 X, int32 Y) { return L.Height[Y * 33 + X]; };
	for (int32 iy = 0; iy < N; ++iy)
		for (int32 ix = 0; ix < N; ++ix)
		{
			const float Lx = (ix + 0.5f) * GrassStep, Ly = (iy + 0.5f) * GrassStep;
			const int32 Q = (Lx >= 2048) + 2 * (Ly >= 2048);
			const int32 Col = FMath::RoundToInt((Lx - (Q % 2) * 2048) / 128), Row = FMath::RoundToInt((Ly - (Q / 2) * 2048) / 128);
			TArray<TPair<uint32, float>, TInlineAllocator<9>> W;
			W.Emplace(L.Base[Q], 1.f);
			for (const FLandCell::FLayer& Y : L.Layers)                          // in layer order (Land sorts them)
			{
				const float A = Y.Quad == Q ? Y.Opacity[Row * 17 + Col] : 0.f;
				if (A <= 0) continue;
				for (TPair<uint32, float>& Wv : W) Wv.Value *= 1 - A;
				W.Emplace(Y.Tex, A);
			}
			float Sum = 0; for (const TPair<uint32, float>& Wv : W) Sum += Wv.Value;
			float T = Rng.FRand() * Sum; uint32 Pick = 0;
			for (const TPair<uint32, float>& Wv : W) { T -= Wv.Value; if (T <= 0) { Pick = Wv.Key; break; } }
			const TArray<FGrass>* Kinds = GrassOf.Find(Pick);
			if (!Kinds) continue;
			TArray<int32, TInlineAllocator<8>> Order;
			for (int32 k = 0; k < Kinds->Num(); ++k) Order.Insert(k, Rng.RandRange(0, k));
			for (int32 k : Order)
			{
				const FGrass& Gr = (*Kinds)[k];
				if (Rng.FRand() * 100 >= Gr.Density) continue;
				const float X = FMath::Clamp(Lx + Rng.FRandRange(-Gr.PosRange, Gr.PosRange), 0.f, 4095.f), Y = FMath::Clamp(Ly + Rng.FRandRange(-Gr.PosRange, Gr.PosRange), 0.f, 4095.f);
				const int32 I = FMath::Min(31, int32(X / 128)), J = FMath::Min(31, int32(Y / 128));
				const float Tx = X / 128 - I, Ty = Y / 128 - J;
				const float H00 = H(I, J), H10 = H(I + 1, J), H01 = H(I, J + 1), H11 = H(I + 1, J + 1);
				const float Z = FMath::Lerp(FMath::Lerp(H00, H10, Tx), FMath::Lerp(H01, H11, Tx), Ty);
				const float Sx = FMath::Lerp(H10 - H00, H11 - H01, Ty) / 128, Sy = FMath::Lerp(H01 - H00, H11 - H10, Tx) / 128;
				const float Slope = FMath::RadiansToDegrees(FMath::Atan(FMath::Sqrt(Sx * Sx + Sy * Sy)));
				if (Slope < Gr.MinSlope || Slope > Gr.MaxSlope) continue;
				const float Above = C.Water == FLT_MAX ? 1e9f : Z - C.Water;   // only water types 0 and 2 exist in the game's data (DumpRefs -Grass)
				if ((Gr.WaterType == 0 && Above < Gr.FromWater) || (Gr.WaterType == 2 && -Above < Gr.FromWater)) continue;
				UStaticMesh* SM = Meshes.FindRef(Gr.Model);
				if (!SM) break;
				const float S = FMath::Max(0.2f, 1 + Rng.FRandRange(-Gr.HeightRange, Gr.HeightRange) / 2);
				const float Sxy = (Gr.Flags & 2) ? S : 1.f;                     // Uniform Scaling
				FQuat Turn = FRotator(0, Rng.FRandRange(0, 360), 0).Quaternion();
				if ((Gr.Flags & 4) && bSlopeFit) Turn = FQuat::FindBetweenNormals(FVector::UpVector, FVector(-Sx, Sy, 1).GetSafeNormal()) * Turn;   // Fit to Slope: up follows the land normal (game y -> UE -y), then the turn about it (OpenSky grass.md)
				ByMesh.FindOrAdd(SM).Emplace(Turn, FVector((C.Key.X * CellUnits + X) * CM, -(C.Key.Y * CellUnits + Y) * CM, Z * CM), FVector(Sxy, Sxy, S));
				if (bLandTint)                                                       // land vertex colour (nearest VCLR point) x random darkening by Color Range (OpenSky grass.md: darken only; ColorRange as a 0..1 share: unproven)
				{
					const FLinearColor Land = L.Color.Num() ? Lin(L.Color[FMath::RoundToInt(Y / 128) * 33 + FMath::RoundToInt(X / 128)]) : FLinearColor::White;
					const float Dark = 1 - Rng.FRand() * FMath::Clamp(Gr.ColorRange, 0.f, 1.f);
					TintOf.FindOrAdd(SM).Add(Land * Dark);
				}
				break;
			}
		}
	int32 Here = 0;
	for (TPair<UStaticMesh*, TArray<FTransform>>& It : ByMesh)
	{
		UHierarchicalInstancedStaticMeshComponent* G = NewObject<UHierarchicalInstancedStaticMeshComponent>(this,
			MakeUniqueObjectName(this, UHierarchicalInstancedStaticMeshComponent::StaticClass(), It.Key->GetFName()));
		G->SetMobility(EComponentMobility::Movable);
		G->SetStaticMesh(It.Key);
		G->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		G->SetCastShadow(false);
		G->SetCullDistances(0.7f * GrassFade * CM, GrassFade * CM);               // fade from 70% of the distance (OpenSky grass.md); seen only where the material reads PerInstanceFadeAmount
		const TArray<FLinearColor>* Tints = TintOf.Find(It.Key);
		if (Tints) G->NumCustomDataFloats = 3;                                    // custom 0-2 = tint (DovahLooks Cutout)
		G->SetupAttachment(GetRootComponent());
		G->SetAbsolute(true, true, true);
		G->RegisterComponent();
		G->AddInstances(It.Value, false, true);
		if (Tints) for (int32 t = 0; t < Tints->Num(); ++t) { const FLinearColor& Tc = (*Tints)[t]; G->SetCustomData(t, {Tc.R, Tc.G, Tc.B}, false); }
		G->BuildTreeIfOutdated(false, true);                                      // same as the cell objects above
		C.Parts.Add(G);
		Here += It.Value.Num();
	}
	C.GrassN = Here; GrassCount += Here;
	FString List; for (const TPair<UStaticMesh*, TArray<FTransform>>& It : ByMesh) List += FString::Printf(TEXT("%s %d, "), *It.Key->GetName(), It.Value.Num());
	if (Here) UE_LOG(LogDovahWorld, Display, TEXT("grass %d %d: %d instances (%s)"), C.Key.X, C.Key.Y, Here, *List);
}
