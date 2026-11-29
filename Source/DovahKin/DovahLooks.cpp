#include "DovahLooks.h"
#include "NifFile.h"
#if WITH_EDITOR
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionAdd.h"
#include "Materials/MaterialExpressionSubtract.h"
#include "Materials/MaterialExpressionDivide.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionAppendVector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionCameraVectorWS.h"
#include "Materials/MaterialExpressionVertexNormalWS.h"
#include "Materials/MaterialExpressionDepthFade.h"
#include "Materials/MaterialExpressionPerInstanceCustomData.h"
#include "Materials/MaterialExpressionScreenPosition.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionSceneDepth.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionEyeAdaptationInverse.h"
#include "Engine/Texture2D.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/SavePackage.h"
#endif

static const TCHAR* Names[] = {TEXT("Solid"), TEXT("Cutout"), TEXT("SeeThrough"), TEXT("Glow"), TEXT("Water"), TEXT("Decal"), TEXT("Far"), TEXT("PSeeThrough"), TEXT("PGlow"), TEXT("Shimmer")};

FString FLookChoice::Path() const
{
	const FString N = FString(TEXT("M_")) + Names[int(Look)] + (bTwoSided ? TEXT("_2S") : TEXT(""));
	return FString::Printf(TEXT("/Game/DovahKin/Looks/%s.%s"), *N, *N);
}

FLookChoice DovahLooks::Decide(const FNifShape& S)    // the earlier Python version's material rule, on the raw NIF fields
{
	FLookChoice C;
	const bool bBlend = S.bAlpha && (S.AlphaFlags & 0x1), bTest = S.bAlpha && (S.AlphaFlags & 0x200);
	const uint32 Src = (S.AlphaFlags >> 1) & 0xF, Dst = (S.AlphaFlags >> 5) & 0xF;   // AlphaFunction: 6 SRC_ALPHA, 0 ONE
	const bool bEffect = S.Shader == TEXT("BSEffectShaderProperty");
	if (S.Shader == TEXT("BSWaterShaderProperty")) C.Look = ELook::Water;
	else if (bTest) C.Look = ELook::Cutout;
	else if (bEffect && bBlend && Src == 6 && Dst == 0) C.Look = ELook::Glow;
	else if (bEffect || bBlend) C.Look = ELook::SeeThrough;
	if ((S.Flags1 & (1u << 26)) && (C.Look == ELook::Solid || C.Look == ELook::Cutout)) C.Look = ELook::Decal;   // SLSF1 Decal
	if (!bEffect && (S.Flags1 & (1u << 15))) C.Look = ELook::Shimmer;    // SLSF1 Refraction: heat haze over fires (33 parts, normal-map textures like VaporTileNormal_n)
	C.bTwoSided = S.Flags2 & (1u << 4);                                                                      // SLSF2 Double_Sided
	C.Threshold = bTest ? S.AlphaThreshold / 255.f : 0.f;
	return C;
}

FLookChoice DovahLooks::ForParticles(const FNifShape& Look)
{
	FLookChoice C = Decide(Look);
	C.Look = C.Look == ELook::Glow ? ELook::PGlow : ELook::PSeeThrough;    // cut-out / solid particles drawn see-through too
	return C;
}

#if WITH_EDITOR
namespace
{
	template <typename T> T* Add(UMaterial* M, int32 X, int32 Y)
	{
		T* E = NewObject<T>(M);
		E->Material = M;
		E->MaterialExpressionEditorX = X; E->MaterialExpressionEditorY = Y;
		M->GetExpressionCollection().AddExpression(E);
		return E;
	}
	UMaterialExpression* Mul(UMaterial* M, UMaterialExpression* A, int32 OA, UMaterialExpression* B, int32 OB, int32 Y)
	{
		auto* E = Add<UMaterialExpressionMultiply>(M, -200, Y);
		E->A.Connect(OA, A); E->B.Connect(OB, B);
		return E;
	}
	UMaterialExpressionScalarParameter* Scalar(UMaterial* M, const TCHAR* Name, float V, int32 Y)
	{
		auto* E = Add<UMaterialExpressionScalarParameter>(M, -600, Y);
		E->ParameterName = Name; E->DefaultValue = V;
		return E;
	}

	UMaterial* Make(ELook Look, bool bTwoSided)
	{
		FLookChoice C; C.Look = Look; C.bTwoSided = bTwoSided;
		const bool bP = Look == ELook::PSeeThrough || Look == ELook::PGlow;    // particle: per-instance colour + atlas piece, else the see-through / glow graph
		if (bP) Look = Look == ELook::PGlow ? ELook::Glow : ELook::SeeThrough;
		const FString Obj = C.Path(), Pkg = FPackageName::ObjectPathToPackageName(Obj), Name = FPackageName::GetShortName(Pkg);
		UPackage* P = CreatePackage(*Pkg);
		UMaterial* M = NewObject<UMaterial>(P, *Name, RF_Public | RF_Standalone);
		UMaterialEditorOnlyData* Ed = M->GetEditorOnlyData();
		M->TwoSided = bTwoSided;
		M->bUsedWithInstancedStaticMeshes = true;
		M->bUsedWithSkeletalMesh = true;                                    // actor bodies

		// UVs = UV x scale + offset + time x scroll speed (the part's shader UV settings and its U/V offset controllers)
		auto Vec = [&](const TCHAR* N, FLinearColor D, int32 Y) { auto* E = Add<UMaterialExpressionVectorParameter>(M, -1500, Y); E->ParameterName = N; E->DefaultValue = D; return E; };
		auto Two = [&](UMaterialExpression* In, int32 A, int32 B, int32 Y) { auto* E = Add<UMaterialExpressionAppendVector>(M, -1300, Y); E->A.Connect(A, In); E->B.Connect(B, In); return E; };   // two channels of a vector parameter (outputs 1 R, 2 G, 3 B, 4 A)
		auto* UVMove = Vec(TEXT("UVMove"), FLinearColor(1, 1, 0, 0), -400);    // scale U, scale V, offset U, offset V
		auto* UVSpeed = Vec(TEXT("UVSpeed"), FLinearColor(0, 0, 0, 0), -300);
		UMaterialExpression* UV0 = Add<UMaterialExpressionTextureCoordinate>(M, -1500, -500);
		auto Inst = [&](uint32 I, float Default, int32 Y) { auto* E = Add<UMaterialExpressionPerInstanceCustomData>(M, -1900, Y); E->DataIndex = I; E->ConstDefaultValue = Default; return E; };
		if (bP)                                                                 // atlas piece: UV x (custom 4, 5) + (custom 6, 7)
		{
			auto Pair = [&](uint32 I, float D, int32 Y) { auto* E = Add<UMaterialExpressionAppendVector>(M, -1700, Y); E->A.Connect(0, Inst(I, D, Y)); E->B.Connect(0, Inst(I + 1, D, Y + 20)); return E; };
			auto* Piece = Add<UMaterialExpressionAdd>(M, -1500, -600);
			Piece->A.Connect(0, Mul(M, UV0, 0, Pair(4, 1, -650), 0, -650)); Piece->B.Connect(0, Pair(6, 0, -600));
			UV0 = Piece;
		}
		auto* UVa = Add<UMaterialExpressionAdd>(M, -1100, -400);
		UVa->A.Connect(0, Mul(M, UV0, 0, Two(UVMove, 1, 2, -450), 0, -450)); UVa->B.Connect(0, Two(UVMove, 3, 4, -400));
		auto* UVb = Add<UMaterialExpressionAdd>(M, -1000, -350);
		UVb->A.Connect(0, UVa); UVb->B.Connect(0, Mul(M, Add<UMaterialExpressionTime>(M, -1500, -250), 0, Two(UVSpeed, 1, 2, -300), 0, -300));

		// colour = BaseColor texture x vertex colour x Tint (the mesh sets white vertices when the NIF has no colours)
		auto* Tex = Add<UMaterialExpressionTextureSampleParameter2D>(M, -900, 0);
		Tex->ParameterName = TEXT("BaseColor");
		Tex->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		Tex->SamplerType = SAMPLERTYPE_Color;
		Tex->Coordinates.Connect(0, UVb);
		UMaterialExpression* VC = Add<UMaterialExpressionVertexColor>(M, -900, 300), *VCA = VC; int32 VCAOut = 4;
		if (bP)                                                                 // particle colour: custom 0-2, alpha: custom 3 (in place of the vertex colour)
		{
			auto* Rgb3 = Add<UMaterialExpressionPerInstanceCustomData3Vector>(M, -1100, 300); Rgb3->DataIndex = 0; Rgb3->ConstDefaultValue = FLinearColor::White;
			VC = Rgb3; VCA = Inst(3, 1, 340); VCAOut = 0;
		}
		auto* Tint = Add<UMaterialExpressionVectorParameter>(M, -600, 400);
		Tint->ParameterName = TEXT("Tint"); Tint->DefaultValue = FLinearColor::White;   // effect parts: base colour x base colour scale; A = base alpha
		UMaterialExpression* Rgb = Mul(M, Mul(M, Tex, 0, VC, 0, 0), 0, Tint, 0, 100);
		UMaterialExpression* Alpha = Mul(M, Mul(M, Tex, 4, VCA, VCAOut, 200), 0, Tint, 4, 200);   // texture A x vertex A x base alpha
		if (Look == ELook::SeeThrough || Look == ELook::Glow)
		{
			// effect palette (SLSF1 Greyscale_To_PaletteColor / _Alpha): the palette (greyscale texture) is looked up, and its answer
			// replaces the tinted colour / alpha. Colour: across = texture grey, down = base red x vertex red. Alpha: across = texture
			// alpha, down = base alpha x vertex alpha (so fades still fade). Seen on the start menu mist (intmenufogparticles.nif):
			// base colour is red (1, .18, .18) but the real menu smoke is grey like its palette; its texture's alpha is soft, its grey is not.
			auto Pal = [&](UMaterialExpression* U, int32 UOut, UMaterialExpression* V, int32 Y)
			{
				auto* S = Add<UMaterialExpressionTextureSampleParameter2D>(M, -700, Y);
				S->ParameterName = TEXT("Palette");
				S->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
				S->SamplerType = SAMPLERTYPE_Color; S->SamplerSource = SSM_Clamp_WorldGroupSettings;   // clamped: row 1 must not wrap to row 0
				auto* UV = Add<UMaterialExpressionAppendVector>(M, -800, Y);
				UV->A.Connect(UOut, Tex); UV->B.Connect(0, V);
				S->Coordinates.Connect(0, UV);
				return S;
			};
			// ponytail: base colour scale (forge fire x2) kept as brightness on the palette colour, the row uses the unscaled red; unchecked in the game.
			auto* VR = Add<UMaterialExpressionComponentMask>(M, -1000, -150); VR->R = 1; VR->Input.Connect(0, VC);
			auto* Scale = Scalar(M, TEXT("BaseScale"), 1, -200);
			auto* Red = Add<UMaterialExpressionDivide>(M, -900, -150); Red->A.Connect(0, Mul(M, Tint, 1, VR, 0, -150)); Red->B.Connect(0, Scale);
			auto* PalC = Mul(M, Pal(Tex, 2, Red, -150), 0, Scale, 0, -150);
			auto* PalA = Pal(Tex, 4, Mul(M, Tint, 4, VCA, VCAOut, -50), -50);
			auto* PalOn = Vec(TEXT("PaletteOn"), FLinearColor(0, 0, 0, 0), -100);   // R: colour from palette, G: alpha from palette
			auto* LC = Add<UMaterialExpressionLinearInterpolate>(M, -600, -50);
			LC->A.Connect(0, Rgb); LC->B.Connect(0, PalC); LC->Alpha.Connect(1, PalOn);
			auto* LA = Add<UMaterialExpressionLinearInterpolate>(M, -600, 0);
			LA->A.Connect(0, Alpha); LA->B.Connect(4, PalA); LA->Alpha.Connect(2, PalOn);
			Rgb = LC; Alpha = LA;
			// edge fade (SLSF1 Use_Falloff): opacity from start to stop as the view-to-surface cosine goes from start to stop angle
			auto* Fall = Add<UMaterialExpressionCustom>(M, -400, 250);
			Fall->OutputType = CMOT_Float1;
			Fall->Code = TEXT("float c = abs(dot(normalize(V), normalize(N))); float t = abs(A.x - A.y) < 1e-4 ? 1 : saturate((c - A.y) / (A.x - A.y)); return lerp(O.y, O.x, t);");
			Fall->Inputs.SetNum(4);
			Fall->Inputs[0].InputName = TEXT("V"); Fall->Inputs[0].Input.Connect(0, Add<UMaterialExpressionCameraVectorWS>(M, -700, 250));
			Fall->Inputs[1].InputName = TEXT("N"); Fall->Inputs[1].Input.Connect(0, Add<UMaterialExpressionVertexNormalWS>(M, -700, 300));
			auto* FV = Vec(TEXT("Falloff"), FLinearColor(1, 1, 1, 1), 350);       // start angle, stop angle (cos), start opacity, stop opacity
			Fall->Inputs[2].InputName = TEXT("A"); Fall->Inputs[2].Input.Connect(0, Two(FV, 1, 2, 350));
			Fall->Inputs[3].InputName = TEXT("O"); Fall->Inputs[3].Input.Connect(0, Two(FV, 3, 4, 400));
			Alpha = Mul(M, Alpha, 0, Fall, 0, 250);
			// soft edge (SLSF1 Soft_Effect): fade where it meets what is behind it, over SoftDepth cm
			auto* Soft = Add<UMaterialExpressionDepthFade>(M, -300, 300);
			Soft->InOpacity.Connect(0, Alpha); Soft->FadeDistance.Connect(0, Scalar(M, TEXT("SoftDepth"), 0.01f, 350));
			Alpha = Soft;
		}

		// normal: the NIF's normal map (slot 2) when it has one, else straight up
		auto* Nrm = Add<UMaterialExpressionTextureSampleParameter2D>(M, -900, 600);
		Nrm->ParameterName = TEXT("Normal");
		Nrm->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"));
		Nrm->SamplerType = SAMPLERTYPE_Normal;
		Nrm->Coordinates.Connect(0, UVb);
		auto* Up = Add<UMaterialExpressionConstant3Vector>(M, -600, 700);
		Up->Constant = FLinearColor(0, 0, 1);
		auto* NL = Add<UMaterialExpressionLinearInterpolate>(M, -200, 600);
		NL->A.Connect(0, Up); NL->B.Connect(0, Nrm); NL->Alpha.Connect(0, Scalar(M, TEXT("HasNormal"), 0, 800));

		// surface: matte like the game, shinier where the part's Specular flag is on (Shine = SLSF1 bit 0, set per part).
		// Without this every surface used Unreal's half-shiny default and mirrored the blue sky (the icy look).
		// Shiny parts: GlossRough from the part's glossiness (set per part in FillMesh). Matte parts: 0.9 (by eye: the game has no highlight there).
		if (Look != ELook::Glow && Look != ELook::Water)
		{
			auto* Rough = Add<UMaterialExpressionLinearInterpolate>(M, -200, 1300);
			Rough->ConstA = 0.9f;
			Rough->B.Connect(0, Scalar(M, TEXT("GlossRough"), 0.55f, 1250));
			Rough->Alpha.Connect(0, Scalar(M, TEXT("Shine"), 0, 1300));
			auto* Spec = Add<UMaterialExpressionConstant>(M, -200, 1400);
			Spec->R = 0.3f;
			Ed->Roughness.Connect(0, Rough); Ed->Specular.Connect(0, Spec);
		}

		// glow of a lit part (BSLightingShaderProperty): Emit (emissive colour x multiple) x GlowMap (texture slot 2 of glow-type parts, else white),
		// as light on the surface: x its own colour. Seen: Riverwood windows (FarmWindowInterior01, emit white x 3) are warm in the game, white without it.
		if (Look == ELook::Solid || Look == ELook::Cutout || Look == ELook::Decal)
		{
			auto* Gm = Add<UMaterialExpressionTextureSampleParameter2D>(M, -900, 1800);
			Gm->ParameterName = TEXT("GlowMap");
			Gm->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture"));
			Gm->SamplerType = SAMPLERTYPE_Color;
			Gm->Coordinates.Connect(0, UVb);
			Ed->EmissiveColor.Connect(0, Mul(M, Mul(M, Gm, 0, Vec(TEXT("Emit"), FLinearColor::Black, 1900), 0, 1850), 0, Rgb, 0, 1950));
		}

		switch (Look)
		{
		case ELook::Solid:
			Ed->BaseColor.Connect(0, Rgb); Ed->Normal.Connect(0, NL);
			break;
		case ELook::Cutout:
		case ELook::Decal:    // decal = same graph as cut-out (as in the earlier Python version); lifting it off the surface below is the mesh's job
		{
			M->BlendMode = BLEND_Masked;
			M->OpacityMaskClipValue = 0.5f;
			// grass (Grass = 1, set per part by FillMesh): vertex alpha is the blade's wind weight (0 at the root), not opacity, so the cut
			// reads the texture alpha only; the blade top sways along the weather wind: offset = Wind.xy (UE cm) x weight x (0.5 + 0.5 sin(2 pi t / WavePeriod
			// + a phase by place)). OpenSky grass.md (rule); the sway shape and size are our own (knob DK_GRASS_SWAY in Wind, DovahSky.cpp). Needs the M_Cutout* assets remade.
			auto* GrassOn = Scalar(M, TEXT("Grass"), 0, 2000);
			auto* GA = Add<UMaterialExpressionLinearInterpolate>(M, -500, 250);
			GA->A.Connect(0, Alpha); GA->B.Connect(0, Mul(M, Tex, 4, Tint, 4, 2050)); GA->Alpha.Connect(0, GrassOn);
			Alpha = GA;
			auto* Sway = Add<UMaterialExpressionCustom>(M, -400, 2100);
			Sway->OutputType = CMOT_Float3;
			Sway->Code = TEXT("float s = 0.5 + 0.5 * sin(T * 6.2832 / max(Pd, 0.1) + dot(P.xy, float2(0.0021, 0.0013))); return float3(W.x, W.y, 0) * (G * Va * s);");
			Sway->Inputs.SetNum(6);
			Sway->Inputs[0].InputName = TEXT("T"); Sway->Inputs[0].Input.Connect(0, Add<UMaterialExpressionTime>(M, -700, 2100));
			Sway->Inputs[1].InputName = TEXT("Pd"); Sway->Inputs[1].Input.Connect(0, Scalar(M, TEXT("WavePeriod"), 2, 2150));
			Sway->Inputs[2].InputName = TEXT("P"); Sway->Inputs[2].Input.Connect(0, Add<UMaterialExpressionWorldPosition>(M, -700, 2200));
			Sway->Inputs[3].InputName = TEXT("W"); Sway->Inputs[3].Input.Connect(0, Vec(TEXT("Wind"), FLinearColor(0, 0, 0, 0), 2250));
			Sway->Inputs[4].InputName = TEXT("G"); Sway->Inputs[4].Input.Connect(0, GrassOn);
			Sway->Inputs[5].InputName = TEXT("Va"); Sway->Inputs[5].Input.Connect(VCAOut, VCA);
			Ed->WorldPositionOffset.Connect(0, Sway);
			auto* Sub = Add<UMaterialExpressionSubtract>(M, -400, 250);              // alpha - Threshold + 0.5 vs clip 0.5
			Sub->A.Connect(0, Alpha); Sub->B.Connect(0, Scalar(M, TEXT("Threshold"), 0.5f, 900));
			auto* Half = Add<UMaterialExpressionAdd>(M, -200, 250);
			Half->A.Connect(0, Sub); Half->ConstB = 0.5f;
			if (!bP)                                                                 // grass instances: land vertex colour x random darkening in custom 0-2 (PlaceGrass); white everywhere else
			{
				auto* LandTint = Add<UMaterialExpressionPerInstanceCustomData3Vector>(M, -500, 150); LandTint->DataIndex = 0; LandTint->ConstDefaultValue = FLinearColor::White;
				Rgb = Mul(M, Rgb, 0, LandTint, 0, 150);
			}
			Ed->BaseColor.Connect(0, Rgb); Ed->Normal.Connect(0, NL); Ed->OpacityMask.Connect(0, Half);
			break;
		}
		case ELook::Far:     // solid, with a hole over the loaded cells (the game hides far view where the real cells are)
		{
			M->BlendMode = BLEND_Masked;
			M->OpacityMaskClipValue = 0.5f;
			auto* Cut = Add<UMaterialExpressionCustom>(M, -400, 1500);
			Cut->OutputType = CMOT_Float1;
			Cut->Code = TEXT("return (P.x > Lo.x && P.x < Hi.x && P.y > Lo.y && P.y < Hi.y) ? 0 : 1;");
			Cut->Inputs.SetNum(3);
			Cut->Inputs[0].InputName = TEXT("P"); Cut->Inputs[0].Input.Connect(0, Add<UMaterialExpressionWorldPosition>(M, -900, 1500));
			Cut->Inputs[1].InputName = TEXT("Lo"); Cut->Inputs[1].Input.Connect(0, Vec(TEXT("HideMin"), FLinearColor(0, 0, 0, 0), 1600));
			Cut->Inputs[2].InputName = TEXT("Hi"); Cut->Inputs[2].Input.Connect(0, Vec(TEXT("HideMax"), FLinearColor(0, 0, 0, 0), 1700));
			// AlphaCut = 1 (tree LOD billboards, DovahWorldBuild.cpp UpdateTrees): also cut where texture alpha x vertex alpha < Threshold
			auto* Ac = Add<UMaterialExpressionCustom>(M, -300, 1800);
			Ac->OutputType = CMOT_Float1;
			Ac->Code = TEXT("return C * (On > 0.5 ? (A >= Th ? 1 : 0) : 1);");
			Ac->Inputs.SetNum(4);
			Ac->Inputs[0].InputName = TEXT("C"); Ac->Inputs[0].Input.Connect(0, Cut);
			Ac->Inputs[1].InputName = TEXT("On"); Ac->Inputs[1].Input.Connect(0, Scalar(M, TEXT("AlphaCut"), 0, 1850));
			Ac->Inputs[2].InputName = TEXT("A"); Ac->Inputs[2].Input.Connect(0, Alpha);
			Ac->Inputs[3].InputName = TEXT("Th"); Ac->Inputs[3].Input.Connect(0, Scalar(M, TEXT("Threshold"), 0.5f, 1900));
			Ed->BaseColor.Connect(0, Rgb); Ed->Normal.Connect(0, NL); Ed->OpacityMask.Connect(0, Ac);
			break;
		}
		case ELook::SeeThrough:
			M->BlendMode = BLEND_Translucent;
			M->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;      // lit by the way it faces: Unreal's default (volume) lit the mountain cloud sheets (sky\CloudDistant*, effect
			                                                                 // lighting on, influence 255) full white with the sun behind them at 8h; the game's stay grey (seen 2026-11-04)
			Ed->BaseColor.Connect(0, Rgb); Ed->Normal.Connect(0, NL); Ed->Opacity.Connect(0, Alpha);
			break;
		case ELook::Glow:
			M->BlendMode = BLEND_Additive;
			M->SetShadingModel(MSM_Unlit);
			Ed->EmissiveColor.Connect(0, Mul(M, Mul(M, Rgb, 0, Alpha, 0, 1000), 0, Scalar(M, TEXT("Glow"), 1, 1100), 0, 1100));
			break;
		case ELook::Water:
			M->BlendMode = BLEND_Translucent;
			Ed->BaseColor.Connect(0, Rgb); Ed->Normal.Connect(0, NL); Ed->Opacity.Connect(0, Scalar(M, TEXT("Opacity"), 0.7f, 1200));
			break;
		case ELook::Shimmer:  // heat haze: no colour, bends what is behind by the normal map, faded by vertex alpha (strength unchecked: DK_SHIMMER)
		{
			M->BlendMode = BLEND_Translucent;
			M->SetShadingModel(MSM_Unlit);
			M->RefractionMethod = RM_PixelNormalOffset;                             // 1 = none, 2 = the normal's full offset
			auto* Bend = Add<UMaterialExpressionLinearInterpolate>(M, -200, 1200);
			Bend->ConstA = 1.f;
			auto* Top = Add<UMaterialExpressionAdd>(M, -400, 1200);
			Top->ConstA = 1.f; Top->B.Connect(0, Scalar(M, TEXT("Shimmer"), 0.5f, 1200));
			Bend->B.Connect(0, Top); Bend->Alpha.Connect(VCAOut, VCA);
			Ed->EmissiveColor.Connect(0, Add<UMaterialExpressionConstant>(M, -200, 1100));
			Ed->Opacity.Connect(0, Add<UMaterialExpressionConstant>(M, -200, 1150));
			Ed->Normal.Connect(0, NL); Ed->Refraction.Connect(0, Bend);
			break;
		}
		default: break;
		}
		M->PreEditChange(nullptr);
		M->PostEditChange();
		return M;
	}

	// An interior's fog (XCLL) over depth D, in one code node both fog looks share.
	// From Community Shaders package/Shaders/Lighting.hlsl vertex fog (MIT), used and edited: may differ from the source; checked against the game's files:
	// a = min(max, saturate((d - near) / (far - near)) ^ power), fog colour = lerp(near colour, far colour, a), scene -> fog colour by a.
	// Differs: the game's d is the distance to the eye, ours the scene depth (flat to the screen: a little less fog at the screen's sides).
	UMaterialExpression* Fogged(UMaterial* M, UMaterialExpression* Scene, int32 SceneOut, UMaterialExpression* Depth, int32 DepthOut)
	{
		auto* C = Add<UMaterialExpressionCustom>(M, -300, 0);
		C->OutputType = CMOT_Float3;
		C->Code = TEXT("float a = min(pow(saturate((D.r - F.x) / max(F.y - F.x, 1)), max(F.z, 0.01)), F.w); return lerp(S.rgb, lerp(N, R, a), a);");
		C->Inputs.SetNum(5);
		const TCHAR* InNames[5] = {TEXT("S"), TEXT("D"), TEXT("N"), TEXT("R"), TEXT("F")};
		for (int32 i = 0; i < 5; ++i) C->Inputs[i].InputName = InNames[i];
		C->Inputs[0].Input.Connect(SceneOut, Scene); C->Inputs[1].Input.Connect(DepthOut, Depth);
		auto Param = [&](const TCHAR* Name, int32 Y) { auto* P = Add<UMaterialExpressionVectorParameter>(M, -600, Y); P->ParameterName = Name; P->DefaultValue = FLinearColor(0, 0, 0, 0); return P; };
		C->Inputs[2].Input.Connect(0, Param(TEXT("FogNear"), 300)); C->Inputs[3].Input.Connect(0, Param(TEXT("FogFar"), 400)); C->Inputs[4].Input.Connect(5, Param(TEXT("Fog"), 500));   // output 5: RGBA
		return C;
	}

	UMaterial* MakePortal()
	{
		const FString Obj = DovahLooks::PortalPath, Pkg = FPackageName::ObjectPathToPackageName(Obj), Name = FPackageName::GetShortName(Pkg);
		UMaterial* M = NewObject<UMaterial>(CreatePackage(*Pkg), *Name, RF_Public | RF_Standalone);
		M->SetShadingModel(MSM_Unlit);
		M->BlendMode = BLEND_Translucent; M->bEnableResponsiveAA = true;          // the frame smoothing (TSR) smeared the picture as if it were a flat poster (author's choice: "vaseline"); opacity 1
		auto* One = Add<UMaterialExpressionConstant>(M, -300, 300); One->R = 1.f;
		M->GetEditorOnlyData()->Opacity.Connect(0, One);
		auto* Sp = Add<UMaterialExpressionScreenPosition>(M, -900, 0);            // output 0: viewport UV
		auto* T = Add<UMaterialExpressionTextureSampleParameter2D>(M, -600, 0);
		T->ParameterName = TEXT("View");
		T->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		T->SamplerType = SAMPLERTYPE_Color;                            // the stand-in texture is a colour texture (LinearColor failed to compile: seen)
		T->Coordinates.Connect(0, Sp);
		M->GetEditorOnlyData()->EmissiveColor.Connect(0, Fogged(M, T, 0, T, 4));   // outputs: 0 RGB, 4 A (= scene depth)
		M->PreEditChange(nullptr);
		M->PostEditChange();
		return M;
	}

	// A Custom code node with named inputs (each: expression, output index).
	UMaterialExpressionCustom* Code(UMaterial* M, ECustomMaterialOutputType Out, const TCHAR* Text, std::initializer_list<TTuple<const TCHAR*, UMaterialExpression*, int32>> In, int32 Y)
	{
		auto* C = Add<UMaterialExpressionCustom>(M, -300, Y);
		C->OutputType = Out; C->Code = Text; C->Inputs.Reset();
		for (const TTuple<const TCHAR*, UMaterialExpression*, int32>& I : In) { FCustomInput& Ci = C->Inputs.AddDefaulted_GetRef(); Ci.InputName = I.Get<0>(); Ci.Input.Connect(I.Get<2>(), I.Get<1>()); }
		return C;
	}
	UMaterialExpressionVectorParameter* Vec(UMaterial* M, const TCHAR* Name, const FLinearColor& V, int32 Y)
	{
		auto* P = Add<UMaterialExpressionVectorParameter>(M, -600, Y); P->ParameterName = Name; P->DefaultValue = V; return P;
	}
	UMaterial* NewLook(const TCHAR* ObjPath)
	{
		const FString Obj = ObjPath, Pkg = FPackageName::ObjectPathToPackageName(Obj), Name = FPackageName::GetShortName(Pkg);
		UMaterial* M = NewObject<UMaterial>(CreatePackage(*Pkg), *Name, RF_Public | RF_Standalone);
		M->SetShadingModel(MSM_Unlit); M->TwoSided = true;
		return M;
	}

	// Unreal's own inverse of its film tone curve, CALLED from the engine's shader file (FilmToneMapInverse; no engine code is copied here), per colour: what a sky part
	// gives out comes out of the tone step as the game's stored colour (the game shows its sky colours as they are, then its grade:
	// street 14h, Sky-Lower green 135 mixed -> ~127, x brightness, contrast -> the game's 198).
	#define DK_UNTONE TEXT("return FilmToneMapInverse(min(saturate(c), 0.999));")
	#define DK_UNTONE_FILE TEXT("/Engine/Private/TonemapCommon.ush")   // the custom node includes this engine file

	// The sky dome (meshes\sky\atmosphere.nif): its points carry the game's colour shares in UV1 (horizon, lower) and UV2 x (upper)
	// (the file's vertex colour R G B, 0..1); colour = shares x the weather's Horizon / Sky-Lower / Sky-Upper (NAM0) x Glow.
	UMaterial* MakeSky()
	{
		UMaterial* M = NewLook(DovahLooks::SkyPath);
		auto* U1 = Add<UMaterialExpressionTextureCoordinate>(M, -900, 0); U1->CoordinateIndex = 1;
		auto* U2 = Add<UMaterialExpressionTextureCoordinate>(M, -900, 100); U2->CoordinateIndex = 2;
		auto* C = Code(M, CMOT_Float3, TEXT("float3 c = (A.x * H.rgb + A.y * L.rgb + B.x * U.rgb) * G; ") DK_UNTONE,
			{{TEXT("A"), U1, 0}, {TEXT("B"), U2, 0}, {TEXT("H"), Vec(M, TEXT("Horizon"), FLinearColor::Black, 200), 0}, {TEXT("L"), Vec(M, TEXT("Lower"), FLinearColor::Black, 300), 0},
			 {TEXT("U"), Vec(M, TEXT("Upper"), FLinearColor::Black, 400), 0}, {TEXT("G"), Scalar(M, TEXT("Glow"), 1, 500), 0}}, 0);
		C->IncludeFilePaths.Add(DK_UNTONE_FILE);
		auto* Ea = Add<UMaterialExpressionEyeAdaptationInverse>(M, -200, 0); Ea->LightValueInput.Connect(0, C);   // not dimmed by Unreal's eye adaptation: the game's sky is its colour
		M->GetEditorOnlyData()->EmissiveColor.Connect(0, Ea);                     // (2026-11-04 street 14h, same pixel: game 127 193 255, adapted ours 0 2 22)
		M->PreEditChange(nullptr); M->PostEditChange();
		return M;
	}

	// A textured sky part (cloud layer, stars, sun, moons): BaseColor x Tint x Glow; see-through = texture alpha x the point's alpha
	// (UV1 x, the file's vertex alpha) x Tint alpha; the texture slides by UVSpeed (per second).
	UMaterial* MakeSkyTex()
	{
		UMaterial* M = NewLook(DovahLooks::SkyTexPath);
		M->BlendMode = BLEND_Translucent;
		auto* U0 = Add<UMaterialExpressionTextureCoordinate>(M, -900, 0);
		auto* U1 = Add<UMaterialExpressionTextureCoordinate>(M, -900, 100); U1->CoordinateIndex = 1;
		auto* Tm = Add<UMaterialExpressionTime>(M, -900, 200);
		auto* Uv = Code(M, CMOT_Float2, TEXT("return U + T * S.xy;"), {{TEXT("U"), U0, 0}, {TEXT("T"), Tm, 0}, {TEXT("S"), Vec(M, TEXT("UVSpeed"), FLinearColor::Black, 300), 0}}, 0);
		auto* T = Add<UMaterialExpressionTextureSampleParameter2D>(M, -600, 400);
		T->ParameterName = TEXT("BaseColor"); T->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture")); T->SamplerType = SAMPLERTYPE_Color;
		T->Coordinates.Connect(0, Uv);
		auto* Tint = Vec(M, TEXT("Tint"), FLinearColor::White, 500);
		auto* G = Scalar(M, TEXT("Glow"), 1, 600);
		auto* Ea = Add<UMaterialExpressionEyeAdaptationInverse>(M, -200, 700);    // as the dome (MakeSky)
		auto* Un = Code(M, CMOT_Float3, TEXT("float3 c = X.rgb * C.rgb * G; ") DK_UNTONE, {{TEXT("X"), T, 5}, {TEXT("C"), Tint, 0}, {TEXT("G"), G, 0}}, 700); Un->IncludeFilePaths.Add(DK_UNTONE_FILE);
		Ea->LightValueInput.Connect(0, Un);   // output 5: RGBA
		M->GetEditorOnlyData()->EmissiveColor.Connect(0, Ea);
		M->GetEditorOnlyData()->Opacity.Connect(0, Code(M, CMOT_Float1, TEXT("return saturate(X.a * V.x * C.a);"), {{TEXT("X"), T, 5}, {TEXT("V"), U1, 0}, {TEXT("C"), Tint, 5}}, 800));
		M->PreEditChange(nullptr); M->PostEditChange();
		return M;
	}

	// The weather's imagespace grade on the final screen colours (like the fog look): l = brightness (Rec.709), colour = lerp(l, colour, Sat),
	// then lerp(colour, Tint x l, Amount), x Brightness, then Contrast round Mid. Measured in the game (console scp / stp, 2026-11-02, +-4 of 255):
	// this order, these formulas; Mid there = the picture's average brightness (58 of 255): here a fixed Mid (DK_CONTRAST_MID; the game's moves with the scene).
	UMaterial* MakeGrade()
	{
		UMaterial* M = NewLook(DovahLooks::GradePath);
		M->MaterialDomain = MD_PostProcess; M->BlendableLocation = BL_SceneColorAfterTonemapping;
		auto* Sc = Add<UMaterialExpressionSceneTexture>(M, -900, 0); Sc->SceneTextureId = PPI_PostProcessInput0;
		M->GetEditorOnlyData()->EmissiveColor.Connect(0, Code(M, CMOT_Float3,
			TEXT("float l = dot(S.rgb, float3(0.2126, 0.7152, 0.0722)); float3 c = lerp(l.xxx, S.rgb, G.x); c = lerp(c, T.rgb * l, G.y) * G.z; return max(0, T.a + G.w * (c - T.a));"),   // contrast pivot in Tint alpha; below 0 clamped
			{{TEXT("S"), Sc, 0}, {TEXT("G"), Vec(M, TEXT("Grade"), FLinearColor(1, 0, 1, 1), 200), 5}, {TEXT("T"), Vec(M, TEXT("Tint"), FLinearColor(1, 1, 1, 0.23f), 300), 5}}, 0));   // output 5 = RGBA (0 = RGB only: .w/.a failed to compile -> UE drew its default material, a paper frame)
		M->PreEditChange(nullptr); M->PostEditChange();
		return M;
	}

	// The game's water (WATR) on a cell's water sheet. Same forms as Community Shaders package/Shaders/Water.hlsl (MIT; read, used and edited: may
	// differ from the source; checked against the game's files): fresnel = F0 + (1 - F0)(1 - N.V)^5, sun specular = (R.L)^power x magnitude,
	// colour shallow -> deep by depth. Unchecked (not in that shader, or Unreal's own): the noise layer maths, the flow phases, the sky glow, Lumen reflections.
	// Normal: 3 noise layers (Noise texture, R G as a normal's x y) at world xy / Lk.x, sliding by time x Lk.yz, x amplitude Lk.w;
	// flowing water (Flow.w > 0): the cell's flow map (rows north -> south, R G = flow east, south: DumpRefs -Flow) slides FlowNormals
	// along the flow in two half-phases; the sum x Wave (matched by eye: DK_WATER_WAVE). Colour: Shallow -> Deep by the depth behind the surface over Fog near..far (cm);
	// see-through: Fog.w at the surface -> 1 at far; reflection: Unreal's own (Lumen, front layer) of the real world, Specular = Refl.x (reflectivity);
	// old glow: the weather's sky (SkyLow horizon -> SkyHigh upper by the reflected ray's height, x Glow) x Fresnel (Refl.y head-on -> 1 grazing) x Refl.x x SkyRefl (0 = off);
	// sun: SunCol x (reflected ray . SunDir) ^ power x magnitude, twice: sun specular (Sparkle.zw) and sun sparkle (Sparkle.xy), on the waves at full strength (not x Wave).
	UMaterial* MakeGameWater()
	{
		UMaterial* M = NewLook(DovahLooks::GameWaterPath);
		M->SetShadingModel(MSM_DefaultLit); M->TwoSided = false; M->BlendMode = BLEND_Translucent;
		M->TranslucencyLightingMode = TLM_SurfacePerPixelLighting;
		auto Obj = [&](const TCHAR* N, const TCHAR* Def, int32 Y) { auto* T = Add<UMaterialExpressionTextureObjectParameter>(M, -900, Y); T->ParameterName = N; T->Texture = LoadObject<UTexture>(nullptr, Def); T->SamplerType = SAMPLERTYPE_LinearColor; return T; };
		auto* Wp = Add<UMaterialExpressionWorldPosition>(M, -900, 0);
		auto* Tm = Add<UMaterialExpressionTime>(M, -900, 100);
		auto* Nm = Code(M, CMOT_Float3, TEXT(
			"float2 p = W.xy; float2 n = 0;\n"
			"n += (Texture2DSample(Nz, NzSampler, p / max(A.x, 1) + T * A.yz).rg * 2 - 1) * A.w;\n"
			"n += (Texture2DSample(Nz, NzSampler, p / max(B.x, 1) + T * B.yz).rg * 2 - 1) * B.w;\n"
			"n += (Texture2DSample(Nz, NzSampler, p / max(C.x, 1) + T * C.yz).rg * 2 - 1) * C.w;\n"
			"if (F.w > 0) {\n"
			" float2 cu = float2((p.x - F.x) / F.z, (p.y - F.y) / F.z);\n"
			" float2 fv = Texture2DSample(Fm, FmSampler, cu).rg * 2 - 1;\n"
			" float a = frac(T * 0.25), b = frac(T * 0.25 + 0.5), wa = 1 - abs(2 * a - 1);\n"
			" float2 na = Texture2DSample(Fn, FnSampler, p / max(A.x, 1) - fv * a * F.w).rg * 2 - 1;\n"
			" float2 nb = Texture2DSample(Fn, FnSampler, p / max(A.x, 1) - fv * b * F.w).rg * 2 - 1;\n"
			" n += (na * wa + nb * (1 - wa)) * length(fv); }\n"
			"return normalize(float3(n * Wv, 1));"),
			{{TEXT("W"), Wp, 0}, {TEXT("T"), Tm, 0}, {TEXT("A"), Vec(M, TEXT("L1"), FLinearColor(100000, 0, 0, 0), 200), 5}, {TEXT("B"), Vec(M, TEXT("L2"), FLinearColor(100000, 0, 0, 0), 300), 5},
			 {TEXT("C"), Vec(M, TEXT("L3"), FLinearColor(100000, 0, 0, 0), 400), 5}, {TEXT("F"), Vec(M, TEXT("Flow"), FLinearColor(0, 0, 1, 0), 500), 5}, {TEXT("Wv"), Scalar(M, TEXT("Wave"), 0.15f, 550), 0},
			 {TEXT("Nz"), Obj(TEXT("Noise"), TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"), 600), 0}, {TEXT("Fn"), Obj(TEXT("FlowNormals"), TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"), 700), 0},
			 {TEXT("Fm"), Obj(TEXT("FlowMap"), TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"), 800), 0}}, 0);
		M->GetEditorOnlyData()->Normal.Connect(0, Nm);
		auto* Sd = Add<UMaterialExpressionSceneDepth>(M, -900, 900);
		auto* Pd = Add<UMaterialExpressionPixelDepth>(M, -900, 1000);
		auto* Fog = Vec(M, TEXT("Fog"), FLinearColor(0, 1000, 0, 0.5f), 1100);
		auto* Depth = Code(M, CMOT_Float1, TEXT("return saturate((S - P - F.x) / max(F.y - F.x, 1));"), {{TEXT("S"), Sd, 0}, {TEXT("P"), Pd, 0}, {TEXT("F"), Fog, 5}}, 1200);
		M->GetEditorOnlyData()->BaseColor.Connect(0, Code(M, CMOT_Float3, TEXT("return lerp(A.rgb, B.rgb, t);"), {{TEXT("A"), Vec(M, TEXT("Shallow"), FLinearColor(0.02f, 0.02f, 0.01f), 1300), 0}, {TEXT("B"), Vec(M, TEXT("Deep"), FLinearColor(0, 0.005f, 0.006f), 1400), 0}, {TEXT("t"), Depth, 0}}, 1500));
		M->GetEditorOnlyData()->Opacity.Connect(0, Code(M, CMOT_Float1, TEXT("return lerp(F.w, 1, t);"), {{TEXT("F"), Fog, 5}, {TEXT("t"), Depth, 0}}, 1600));
		auto* Cv = Add<UMaterialExpressionCameraVectorWS>(M, -900, 1700);
		M->GetEditorOnlyData()->EmissiveColor.Connect(0, Code(M, CMOT_Float3, TEXT(
			"float3 r = reflect(-V, normalize(n)); float f = Rf.y + (1 - Rf.y) * pow(1 - saturate(dot(normalize(n), V)), 5);\n"
			"float3 sky = lerp(Lo.rgb, Hi.rgb, saturate(r.z)) * G * Wm.rgb;\n"
			"float3 ns = normalize(float3(n.xy / max(n.z * Wv, 0.001), 1)); float s = saturate(dot(reflect(-V, ns), normalize(Sd.xyz)));\n"   // the waves before x Wave
			"return sky * f * Rf.x * Rf.z + Sc.rgb * (pow(s, max(Sp.y, 1)) * Sp.x + pow(s, max(Sp.w, 1)) * Sp.z);"),
			{{TEXT("V"), Cv, 0}, {TEXT("n"), Nm, 0}, {TEXT("Rf"), Vec(M, TEXT("Refl"), FLinearColor(0.8f, 0.1f, 0, 0), 1900), 0}, {TEXT("Wm"), Vec(M, TEXT("WaterMult"), FLinearColor::White, 1950), 0},
			 {TEXT("Lo"), Vec(M, TEXT("SkyLow"), FLinearColor(0.3f, 0.35f, 0.4f), 1800), 0}, {TEXT("Hi"), Vec(M, TEXT("SkyHigh"), FLinearColor(0.1f, 0.2f, 0.4f), 1850), 0},
			 {TEXT("G"), Scalar(M, TEXT("Glow"), 1, 1870), 0}, {TEXT("Sd"), Vec(M, TEXT("SunDir"), FLinearColor(0, 0, 1, 0), 1880), 0}, {TEXT("Sc"), Vec(M, TEXT("SunCol"), FLinearColor::Black, 1890), 0},
			 {TEXT("Sp"), Vec(M, TEXT("Sparkle"), FLinearColor(0, 1, 0, 1), 1895), 5}, {TEXT("Wv"), Scalar(M, TEXT("Wave"), 0.15f, 550), 0}}, 2000));   // output 5 = RGBA
		M->GetEditorOnlyData()->Specular.Connect(0, Code(M, CMOT_Float1, TEXT("return saturate(R.x);"), {{TEXT("R"), Vec(M, TEXT("Refl"), FLinearColor(0.8f, 0.1f, 0, 0), 2040), 0}}, 2050));
		auto* Rough = Add<UMaterialExpressionConstant>(M, -300, 2100); Rough->R = 0.05f;
		M->GetEditorOnlyData()->Roughness.Connect(0, Rough);
		M->PreEditChange(nullptr); M->PostEditChange();
		return M;
	}

	UMaterial* MakeRoomFog()
	{
		const FString Obj = DovahLooks::RoomFogPath, Pkg = FPackageName::ObjectPathToPackageName(Obj), Name = FPackageName::GetShortName(Pkg);
		UMaterial* M = NewObject<UMaterial>(CreatePackage(*Pkg), *Name, RF_Public | RF_Standalone);
		M->MaterialDomain = MD_PostProcess;
		M->BlendableLocation = BL_SceneColorAfterTonemapping;          // on the final screen colours, with the game's colours as they are (before tonemapping
		                                                               // the fog swamped the lit walls at any exposure: seen)
		auto* Sc = Add<UMaterialExpressionSceneTexture>(M, -900, 0); Sc->SceneTextureId = PPI_PostProcessInput0;
		auto* Dp = Add<UMaterialExpressionSceneTexture>(M, -900, 200); Dp->SceneTextureId = PPI_SceneDepth;
		auto* St = Add<UMaterialExpressionSceneTexture>(M, -900, 400); St->SceneTextureId = PPI_CustomStencil;   // the sky (stencil 1): not fogged
		M->GetEditorOnlyData()->EmissiveColor.Connect(0, Code(M, CMOT_Float3, TEXT("return K.r > 0.5 ? S.rgb : F;"), {{TEXT("K"), St, 0}, {TEXT("S"), Sc, 0}, {TEXT("F"), Fogged(M, Sc, 0, Dp, 0), 0}}, 600));
		M->PreEditChange(nullptr);
		M->PostEditChange();
		return M;
	}

	UMaterial* MakeGround()
	{
		const FString Obj = DovahLooks::GroundPath, Pkg = FPackageName::ObjectPathToPackageName(Obj), Name = FPackageName::GetShortName(Pkg);
		UMaterial* M = NewObject<UMaterial>(CreatePackage(*Pkg), *Name, RF_Public | RF_Standalone);
		UMaterialEditorOnlyData* Ed = M->GetEditorOnlyData();
		auto Mask = [&](UMaterialExpression* In, bool R, bool G, int32 Y)
		{
			auto* E = Add<UMaterialExpressionComponentMask>(M, -600, Y);
			E->Input.Connect(0, In); E->R = R; E->G = G;
			return E;
		};
		auto Uv = [&](int32 I, int32 Y) { auto* E = Add<UMaterialExpressionTextureCoordinate>(M, -900, Y); E->CoordinateIndex = I; return E; };
		auto* VC = Add<UMaterialExpressionVertexColor>(M, -900, 2000);
		UMaterialExpression* U1 = Uv(1, 2100), *U2 = Uv(2, 2200), *U3 = Uv(3, 2300);
		struct FW { UMaterialExpression* E; int32 Out; };
		const FW W[7] = {{VC, 1}, {VC, 2}, {VC, 3}, {VC, 4}, {Mask(U1, true, false, 2100), 0}, {Mask(U1, false, true, 2150), 0}, {Mask(U2, true, false, 2200), 0}};
		UMaterialExpression* C = nullptr, *NC = nullptr;                      // colour Lk and normal Nk (TXST TX01), same weights
		for (int32 k = 0; k < 8; ++k)
		{
			auto* T = Add<UMaterialExpressionTextureSampleParameter2D>(M, -900, k * 250);
			T->ParameterName = *FString::Printf(TEXT("L%d"), k);
			T->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
			T->SamplerType = SAMPLERTYPE_Color;
			T->SamplerSource = SSM_Wrap_WorldGroupSettings;                      // shared samplers: 16 own ones is over the limit
			auto* N = Add<UMaterialExpressionTextureSampleParameter2D>(M, -900, 3000 + k * 250);
			N->ParameterName = *FString::Printf(TEXT("N%d"), k);
			N->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineMaterials/DefaultNormal.DefaultNormal"));   // no normal map = flat
			N->SamplerType = SAMPLERTYPE_Normal;
			N->SamplerSource = SSM_Wrap_WorldGroupSettings;
			if (!C) { C = T; NC = N; continue; }
			auto* L = Add<UMaterialExpressionLinearInterpolate>(M, -300, k * 250);
			L->A.Connect(0, C); L->B.Connect(0, T); L->Alpha.Connect(W[k - 1].Out, W[k - 1].E);
			C = L;
			auto* LN = Add<UMaterialExpressionLinearInterpolate>(M, -300, 3000 + k * 250);
			LN->A.Connect(0, NC); LN->B.Connect(0, N); LN->Alpha.Connect(W[k - 1].Out, W[k - 1].E);
			NC = LN;
		}
		Ed->Normal.Connect(0, NC);
		auto* TR = Mask(U2, false, true, 2250);                                // tint = (UV2 y, UV3 x, UV3 y)
		auto* Gb = Mask(U3, true, true, 2300);
		auto* Tint = Add<UMaterialExpressionAppendVector>(M, -400, 2250);
		Tint->A.Connect(0, TR); Tint->B.Connect(0, Gb);
		Ed->BaseColor.Connect(0, Mul(M, C, 0, Tint, 0, 2400));
		auto* Rough = Add<UMaterialExpressionConstant>(M, -200, 2500); Rough->R = 1.f;      // ground: matte
		auto* Spec = Add<UMaterialExpressionConstant>(M, -200, 2600); Spec->R = 0.2f;
		Ed->Roughness.Connect(0, Rough); Ed->Specular.Connect(0, Spec);
		M->PreEditChange(nullptr);
		M->PostEditChange();
		return M;
	}
}

static bool Save(UMaterial* M, FString& Error)
{
	UPackage* P = M->GetOutermost();
	FSavePackageArgs A; A.TopLevelFlags = RF_Public | RF_Standalone;
	const FString File = FPackageName::LongPackageNameToFilename(P->GetName(), FPackageName::GetAssetPackageExtension());
	if (!UPackage::SavePackage(P, M, *File, A)) { Error = TEXT("cannot save ") + File; return false; }
	return true;
}

bool DovahLooks::Build(bool bRemake, FString& Error)    // makes the looks that have no file yet, or all of them (bRemake)
{
	auto Missing = [bRemake](const FString& Obj)
	{
		if (!FPaths::FileExists(FPackageName::LongPackageNameToFilename(FPackageName::ObjectPathToPackageName(Obj), FPackageName::GetAssetPackageExtension()))) return true;
		if (!bRemake) return false;
		if (UMaterial* Old = LoadObject<UMaterial>(nullptr, *Obj))           // load it fully, then move it aside so the new one takes its name
			Old->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
		return true;
	};
	if (Missing(GroundPath) && !Save(MakeGround(), Error)) return false;
	if (Missing(PortalPath) && !Save(MakePortal(), Error)) return false;
	if (Missing(RoomFogPath) && !Save(MakeRoomFog(), Error)) return false;
	if (Missing(SkyPath) && !Save(MakeSky(), Error)) return false;
	if (Missing(SkyTexPath) && !Save(MakeSkyTex(), Error)) return false;
	if (Missing(GradePath) && !Save(MakeGrade(), Error)) return false;
	if (Missing(GameWaterPath) && !Save(MakeGameWater(), Error)) return false;
	for (int32 L = 0; L < int32(ELook::Count); ++L)
		for (int32 Two = 0; Two < 2; ++Two)
		{
			FLookChoice C; C.Look = ELook(L); C.bTwoSided = Two == 1;
			if (Missing(C.Path()) && !Save(Make(C.Look, C.bTwoSided), Error)) return false;
		}
	return true;
}
#endif
