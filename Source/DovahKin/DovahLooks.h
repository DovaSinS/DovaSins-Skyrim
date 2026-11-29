// The parent looks every Skyrim surface uses, and the rule that picks one per model part (ported from the author's earlier Python version).
// Looks live in /Game/DovahKin/Looks as M_<Kind> (one-sided) and M_<Kind>_2S (two-sided). Made once in the editor:
//   UnrealEditor-Cmd.exe DovahKin.uproject -run=DumpRefs -Looks
// Parameters: BaseColor, Normal (textures), Tint (colour), HasNormal, Threshold (cut-out), Glow (strength), Shine (0/1).
#pragma once
#include "CoreMinimal.h"

struct FNifShape;

enum class ELook : uint8 { Solid, Cutout, SeeThrough, Glow, Water, Decal, Far, PSeeThrough, PGlow, Shimmer, Count };   // Far: far-view (LOD) parts, hidden over the loaded cells (HideMin/HideMax, UE cm)
// PSeeThrough / PGlow: particles (camera-facing quads, instanced): per-instance custom data 0-3 = colour RGBA, 4-7 = atlas piece (UV scale u v, offset u v)

struct FLookChoice
{
	ELook Look = ELook::Solid;
	bool bTwoSided = false;
	float Threshold = 0.5f;     // cut-out: alpha below this is a hole
	FString Path() const;       // object path of the parent look
};

namespace DovahLooks
{
	// The ground: up to 8 texture layers L0..L7 blended like the game (colour = lerp(colour, layer k, weight k), then x tint).
	// Weights of L1..L7: vertex colour RGBA, UV1 xy, UV2 x; tint: UV2 y, UV3 xy; UV0 repeats the textures.
	inline const TCHAR* GroundPath = TEXT("/Game/DovahKin/Looks/M_Ground.M_Ground");
	// A doorway's view of the other side: unlit, texture View (a scene capture the size of the screen) read at the screen spot.
	// View's alpha is the captured scene depth (cm); FogNear, FogFar (colours), Fog (near cm, far cm, power, max: 0 = none):
	// an interior's fog over that depth (Fogged below).
	inline const TCHAR* PortalPath = TEXT("/Game/DovahKin/Looks/M_Portal.M_Portal");
	// The main view's interior fog: a post-process look with the same parameters (FogNear, FogFar, Fog) over the scene depth.
	inline const TCHAR* RoomFogPath = TEXT("/Game/DovahKin/Looks/M_RoomFog.M_RoomFog");   // the sky (custom stencil 1) is left unfogged
	// The sky dome: colour shares in UV1 / UV2 x the weather's Horizon, Lower, Upper colours x Glow (unlit).
	inline const TCHAR* SkyPath = TEXT("/Game/DovahKin/Looks/M_Sky.M_Sky");
	// Textured sky parts (clouds, stars, sun, moons): BaseColor x Tint x Glow, see-through = alpha x UV1 x x Tint alpha, slides by UVSpeed.
	inline const TCHAR* SkyTexPath = TEXT("/Game/DovahKin/Looks/M_SkyTex.M_SkyTex");
	// The weather's imagespace grade (post-process, final colours): Grade (saturation, tint amount), Tint (colour).
	inline const TCHAR* GradePath = TEXT("/Game/DovahKin/Looks/M_Grade.M_Grade");
	// The game's water (WATR) on a cell's water sheet: noise layers L1..L3, flow map, shallow / deep / reflection colours (MakeGameWater).
	inline const TCHAR* GameWaterPath = TEXT("/Game/DovahKin/Looks/M_GameWater.M_GameWater");
	FLookChoice Decide(const FNifShape& S);
	FLookChoice ForParticles(const FNifShape& Look);   // the particle look for a particle system's shader + alpha
#if WITH_EDITOR
	bool Build(bool bRemake, FString& Error);  // makes and saves the looks + the ground (bRemake: also the ones that exist)
#endif
}
