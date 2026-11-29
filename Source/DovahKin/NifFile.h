// Reader for Bethesda .nif models (Skyrim LE bsver 83 + SE bsver 100). Layout from NifTools nif.xml (read as a manual,
// not in this repo). nif.xml is NOT our work: it is the NifTools team's format guide
// (https://github.com/niftools/nifxml); this reader's code is our own. Keeps what drawing needs: shapes with points, normals, UVs, colours, triangles,
// their textures and see-through settings, all moved into the model's own space through the node tree.
#pragma once
#include "CoreMinimal.h"

// A transform in the model's game space: T + X*x + Y*y + Z*z (X, Y, Z = the turned and scaled unit axes).
struct FNifXf
{
	FVector3f T = FVector3f::ZeroVector, X = {1, 0, 0}, Y = {0, 1, 0}, Z = {0, 0, 1};
	FVector3f Dir(const FVector3f& V) const { return X * V.X + Y * V.Y + Z * V.Z; }
	FVector3f Point(const FVector3f& V) const { return T + Dir(V); }
	FNifXf Then(const FNifXf& B) const { FNifXf R; R.T = Point(B.T); R.X = Dir(B.X); R.Y = Dir(B.Y); R.Z = Dir(B.Z); return R; }   // this, then B inside it
};

// A node that moves by itself (NiTransformController, or a looping sequence's NiTransformInterpolator): its parts are
// stored relative to it. Model space at time t: Anim(Parent, t) * Pre * Own(t).
struct FNifAnim
{
	int32 Parent = -1;                      // anim it hangs under (-1 = the model)
	FNifXf Pre;                             // from the parent anim's frame to this node's parent
	FVector3f RestT = FVector3f::ZeroVector; FQuat4f RestQ = FQuat4f::Identity; float RestS = 1;   // pose when a channel has no keys
	TArray<float> QT; TArray<FQuat4f> QV;   // rotation keys (time, quaternion)
	TArray<FVector2f> Eul[3];               // or X / Y / Z rotation keys (time, radians)
	TArray<FVector4f> TK;                   // translation keys (time, x, y, z)
	TArray<FVector2f> SK;                   // scale keys (time, scale)
	float Start = 0, Stop = 0, Freq = 1, Phase = 0; uint32 Cycle = 0;   // timing; Cycle: 0 loop, 1 back and forth, 2 once
	FString Node;
	bool bSeq = false;                     // timing from the model's looping sequence (furniture plays it only when used)
	int32 Billboard = -1;                  // NiBillboardNode: its Billboard Mode (nif.xml BillboardMode); the node turns to face the camera each frame (-1 = not one)
};

// Loop time of a Gamebryo controller (NiTimeController frequency, phase, start, stop, cycle 0 loop / 1 back and forth / 2 once).
float NifLoopTime(float Seconds, float Freq, float Phase, float Start, float Stop, uint32 Cycle);

// An animated shader value (BSLightingShaderPropertyFloat/ColorController, BSEffectShaderPropertyFloat/ColorController,
// BSNiAlphaPropertyTestRefController; nif.xml): keys (time, value xyz) played on the controller's (or looping sequence's) clock.
struct FNifTrack
{
	FString Var;                           // what it drives: EmitMult, EmitColor, Alpha, Gloss, SpecStrength, SpecColor, EnvScale, Refraction, UOffset/VOffset/UScale/VScale,
	                                       // FalloffStart/StopAngle, FalloffStart/StopOpacity, AlphaRef (0..255)
	TArray<FVector4f> Keys;                // (time, x, y, z): float tracks use x
	float Start = 0, Stop = 0, Freq = 1, Phase = 0; uint32 Cycle = 0;
	FVector3f At(float Seconds) const;     // value at that time since the start (linear between keys; ponytail: quadratic / TBC key shapes read as linear)
};

struct FNifShape
{
	int32 Anim = -1;                       // moving node it hangs under (-1 = still); points are then relative to that node
	FString Name, Shader, Type;            // Shader: block type of the shader property ("" = none); Type: the shape's block type
	TArray<FVector3f> Pos, Normal;         // model space (node transforms applied)
	TArray<FVector2f> UV;
	TArray<FColor> Color;                  // empty = no vertex colours
	TArray<uint32> Index;                  // 3 per triangle
	TArray<FString> Textures;              // lighting shader: texture set slots; effect shader: source, greyscale
	uint32 Flags1 = 0, Flags2 = 0;         // SkyrimShaderPropertyFlags1/2
	uint16 AlphaFlags = 0; uint8 AlphaThreshold = 0; bool bAlpha = false;
	bool bSkinned = false;
	TArray<FString> Up;                    // the node names above it, root first (e.g. a weapon's scabbard parts sit under "Scb")
	TArray<FString> Bones;                 // skinned: bone node names
	TArray<FNifXf> BoneAt;                 // skinned: each bone node's model-space spot in the bind pose (Pos is in that pose)
	TArray<uint16> SkinBone; TArray<float> SkinWeight;   // skinned: 4 per point (strongest bones), weights add to 1
	int32 Outside = 0;                     // points outside the part's own stored bounding sphere (should be 0)
	FVector2f UVOffset = {0, 0}, UVScale = {1, 1}, UVSpeed = {0, 0};   // shader UV settings; UVSpeed: scroll per second from its U/V offset controllers
	int32 LightType = -1;                  // lighting shader: its Shader Type (nif.xml BSLightingShaderType: 2 = glow, glow map in texture slot 2)
	FLinearColor Emit = FLinearColor::Black; float EmitMult = 1;   // lighting shader: emissive colour (0..1) and multiple
	// lighting shader, after emissive (nif.xml, SSE): alpha, glossiness (specular power, 0..999), specular colour x strength (0 = none),
	// lighting effect 1 / 2 (soft / rim / back light strengths), and its type's extras: EnvScale (type 1 env map, 11 multilayer),
	// ParallaxPasses / ParallaxScale (type 7), Tint (5 skin / 6 hair tint colour). Texture slots: 3 height, 4 env cube, 5 env mask, 7 back light.
	float MatAlpha = 1, Gloss = 80, SpecStrength = 1, Effect1 = 0.3f, Effect2 = 2, EnvScale = 1, ParallaxPasses = 4, ParallaxScale = 1;
	FLinearColor SpecColor = FLinearColor::White, TypeTint = FLinearColor::White;
	int32 SkyType = -1;                    // sky shader: its sky object type number (nif.xml SkyObjectType)
	float Falloff[4] = {1, 1, 1, 1};       // effect shader: start angle (cos), stop angle (cos), start opacity, stop opacity
	FLinearColor BaseColor = FLinearColor::White; float BaseScale = 1, SoftDepth = 100;   // effect shader base colour x scale (RGB), soft edge depth (game units)
	uint8 LightInfluence = 0;                                                  // effect shader lighting influence (0..255; how much scene light reaches it: unchecked meaning)
	TArray<FNifTrack> Tracks;              // its animated shader / alpha values (that play by themselves: own controller or the looping sequence)
};

// One NiParticleSystem with what its modifiers say (nif.xml NiPSys* blocks). Positions/axes in model space, game units, seconds.
struct FNifParticles
{
	FNifShape Look;                        // shader + alpha settings (no points)
	int32 Anim = -1;                       // moving node the emitter hangs under (-1 = still); At / axes / mesh points relative to it
	FVector3f At = FVector3f::ZeroVector;  // emitter centre (the system's node, model space)
	FVector3f AxisX = {1, 0, 0}, AxisY = {0, 1, 0}, AxisZ = {0, 0, 1};   // emitter turn: particles leave along Z (declination from Z, planar round it)
	FVector3f Box = FVector3f::ZeroVector; // box: width, height, depth; sphere: radius in X; cylinder: radius X, height Z
	FString Emitter;                       // block type of the emitter
	float Speed = 0, SpeedVar = 0, Decl = 0, DeclVar = 0, Planar = 0, PlanarVar = 0;
	FLinearColor Color = FLinearColor::White;
	float Radius = 1, RadiusVar = 0, Life = 1, LifeVar = 0;
	float BirthRate = 0;                   // particles per second (emitter controller)
	int32 Max = 0;                         // most particles alive at once
	FVector3f Gravity = FVector3f::ZeroVector;   // planar gravity: axis x strength (game units / s^2)
	float Drag = 0;                        // drag percentage (0..1 per second)
	float Turbulence = 0;                  // gravity turbulence (random push, game units / s^2)
	float Decay = 0; FVector3f GravityAt = FVector3f::ZeroVector;   // gravity: how it weakens with distance, and where its object is
	float Spin = 0, SpinVar = 0, Angle = 0, AngleVar = 0; bool bRandomSpinSign = false;   // radians / s, radians
	float SubTex[7] = {0, 0, 0, 0, 0, 0, 0}; bool bSubTex = false;   // BSPSysSubTexModifier: start frame, fudge, end frame, loop start, fudge, frame count, fudge
	bool bWorld = true;                    // born into world space
	TArray<FVector3f> EmitPos, EmitNormal; TArray<uint32> EmitTri;   // mesh emitter: its meshes' points, normals, triangles (model space)
	uint32 VelType = 0, EmitFrom = 0; FVector3f EmitAxis = {1, 0, 0};   // nif.xml VelocityType (0 normals, 1 random, 2 axis), EmitFrom (0 points, 1 face centres, 2 edge centres, 3 faces, 4 edges)
	bool bSeq = false;                     // rate / on-off from the model's looping sequence (furniture: only when used)
	TArray<FVector2f> OnKeys;              // emitter on/off over the looping sequence: (time, 1 on / 0 off); empty = always on
	float LoopStart = 0, LoopStop = 0;     // that sequence's time span (s)
	float Fade[6] = {0, 1, 0, 0, 1, 1};    // fade in %, fade out %, colour 1 end %, colour 1 start %, colour 2 end %, colour 2 start %
	FLinearColor Colors[3] = {FLinearColor::White, FLinearColor::White, FLinearColor::White};
	bool bColors = false;                  // has a simple colour modifier
	TArray<float> Scales;                  // size over life (evenly spread)
	TArray<FVector4f> Frames;              // atlas pieces (subtexture offsets)
	// NiPSysSpawnModifier (nif.xml): new particles made from one that dies (NiPSysAgeDeathModifier Spawn on Death) or hits a collider
	struct FSpawn { bool bOn = false; uint16 Gens = 0, MinN = 1, MaxN = 1; float Chance = 1, SpeedVar = 0, DirVar = 0, Life = 0, LifeVar = 0; };
	FSpawn DeathSpawn;
	// NiPSysBombModifier: a push from a point (model space); Decay type 0 none, 1 linear, 2 exponential; Symmetry 0 sphere, 1 cylinder, 2 plane
	struct FBomb { FVector3f At, Axis; float Decay = 0, DeltaV = 0; uint32 DecayType = 0, Symmetry = 0; };
	TArray<FBomb> Bombs;
	// NiPSysPlanarCollider / NiPSysSphericalCollider (under NiPSysColliderManager): model space; plane = At + AxisX * x + AxisY * y, |x| <= Half.X, |y| <= Half.Y
	struct FCollider { bool bPlane = true, bDie = false; float Bounce = 1, Radius = 0; FVector3f At, AxisX, AxisY; FVector2f Half; FSpawn Spawn; };
	TArray<FCollider> Colliders;
	float SphereGravity = 0;               // spherical NiPSysGravityModifier (Force Type 1): pull toward GravityAt (game units / s^2, Decay as read)
	float InheritChance = 0, InheritMult = 0, InheritVar = 0;   // BSPSysInheritVelocityModifier: chance (0..100), x the emitter's own speed, variation
	bool bStrip = false; uint16 StripPoints = 0; float StripCap[2] = {0, 0}, StripDelta = 0;   // BSStripParticleSystem + BSStripPSysData + BSPSysStripUpdateModifier (ribbon trail)
	float Lod[4] = {0, 0, 1, 1};           // BSPSysLODModifier: begin distance, end distance, end emit scale, end size (kept: units unchecked)
};

// A BSValueNode: the game puts the model of the ADDN (addon node) record with this number here. Model space, game units;
// axes carry the node's turn and scale.
struct FNifAddon { uint32 Index = 0; int32 Anim = -1; FVector3f At, AxisX, AxisY, AxisZ; };   // Anim: moving node it hangs under

struct FNif
{
	TArray<FNifAddon> Addons;
	TArray<FNifParticles> Particles;
	bool Parse(const TArray<uint8>& Bytes, FString& Error);
	TArray<FNifAnim> Anims;
	struct FMarker { FVector3f At = FVector3f::ZeroVector; float Heading = 0; uint16 Type = 0, Entry = 0; };   // BSFurnitureMarkerNode position (nif.xml FurniturePosition, SSE): model space, radians round Z; Type 1 sit, 2 sleep, 4 lean; Entry bits front, behind, right, left, up
	TArray<FMarker> Markers;
	FString BehaviorGraph; bool bGraphOnSkeleton = false;   // BSBehaviorGraphExtraData: the model's own behavior .hkx (doors, traps, levers), Controls Base Skeleton
	struct FTextKey { float Time = 0; FString Text; };
	struct FSequence { FString Name; uint32 Cycle = 0; float Freq = 1, Start = 0, Stop = 0; TArray<FTextKey> Keys; };   // every NiControllerSequence with its NiTextKeyExtraData (start / end / sound notes)
	TArray<FSequence> Sequences;
	TArray<FTextKey> NodeKeys;             // NiTextKeyExtraData hung on a node, not a sequence
	FNifXf AnimAt(int32 A, float Seconds) const;   // model-space frame of moving node A at that time since the start
	struct FSeqTrack { FString Seq; int32 Anim = -1; FNifAnim Keys; };   // a played sequence's keys for one moving node (its timing: the sequence's; cycle 2 = once, then held)
	TArray<FSeqTrack> SeqTracks;
	FNifXf AnimAt(int32 A, float Seconds, const FString& Seq) const;   // as above while sequence Seq plays (nodes it does not move: their own keys); "" = AnimAt(A, Seconds)
	bool HasSeq(const FString& Seq) const { for (const FSeqTrack& T : SeqTracks) if (T.Seq.Equals(Seq, ESearchCase::IgnoreCase)) return true; return false; }
	float SeqLength(const FString& Seq) const;     // seconds from start to stop at its frequency (0 = none)
	int32 RestSame = 0, RestTurned = 0;    // check: animation rest pose vs the node's stored turn (same = quaternion maths right)
	TArray<FNifShape> Shapes;
	FString Prn;                           // root NiStringExtraData "Prn": the body node it hangs on (e.g. WeaponSword)
	FString BoundName; FVector3f BoundCentre = FVector3f::ZeroVector, BoundHalf = FVector3f::ZeroVector;   // first BSBound (nif.xml): skeletons' root "BBX", centre + half sizes, game units
	TMap<FString, FNifXf> NodeAt;          // every node's model-space spot by name (skeletons)
	TArray<FString> BlockTypes;            // type name per block
	bool bDescribe = false;                // set before Parse: fill Tree (DumpRefs -Show)
	TArray<FString> Tree;                  // one line per block: index, type, name, flags, controller; sequences with their controlled blocks
	uint32 BsVersion = 0;
	int32 Hidden = 0;                      // parts skipped because their Hidden flag is set
	int32 SkinCopy = 0, SkinMapped = 0;    // skin partitions read from Triangles Copy (shared points) / through the vertex map
	int32 SkinBones = 0, SkinPlain = 0, SkinNoBone = 0, SkinUnweighted = 0;   // skinned parts placed by bone weights / by their node (no weights) / bones not found / points with no weight
	TArray<FVector3f> Hit;                 // the game's own Havok collision as triangles (3 points each), model space, game units
	TMap<FString, int32> FxNotes;          // particle parts not read or read wrong (type or reason) -> count
	TMap<FString, int32> HitNotes;         // Havok parts not turned into triangles (type or reason) -> count
	TMap<FString, int32> NotRead;          // gap list: block kinds no reader opened, and node kinds walked as a plain NiNode ("(own fields)") -> blocks (DumpRefs -Models=)
	TMap<int32, int32> HitLayers;          // Havok layer (nif.xml SkyrimLayer) -> bodies; walk-through layers are left out
	struct FBody { float Mass = 0, LinDamp = 0, AngDamp = 0, Gravity = 1, Friction = 0, Restitution = 0; uint8 Motion = 0, Quality = 0, Layer = 0, FilterFlags = 0; uint16 Group = 0; int32 Block = -1; FString Node; float MaxLin = 0, MaxAng = 0, Depth = 0;   // Quality: hkQualityType (PyNifly nifconstants.py: 4 MOVING, 5 CRITICAL, 6 BULLET, 3 DEBRIS, 1 FIXED); MaxLin / MaxAng / Depth: max velocities and penetration depth, Havok SI units (OpenSky nif-rigid-body.md)
		   // bhkRigidBody info (nif.xml Skyrim layout; motion 1 dynamic .. 7 fixed, keyframed 6); Node: the NiNode it moves
		TArray<TArray<FVector3f>> Hulls; FVector3f At = FVector3f::ZeroVector; };   // its convex parts (points, model space, game units); At: its frame's origin (model space)
	TArray<FBody> Bodies;                  // one per rigid body read (carts, cabbages: mass > 0, motion dynamic)
	struct FJoint { FString Kind; int32 A = -1, B = -1; FVector3f Pivot, Axis, Twist; float Min = 0, Max = 0, Cone = 0, Friction = 0, Miss = 0, Break = 0; bool bRemoveBroken = false; };   // Break: bhkBreakableConstraint threshold (0 = never breaks; units unchecked), Kind = the wrapped kind; bhk*Constraint: bodies (index in Bodies), pivot + hinge / twist axis in model space; Miss: pivot A vs B apart (check)
	TArray<FJoint> Joints;
	static constexpr float HavokScale = 69.99124f;   // Havok units -> game units (checked: DumpRefs -Models= compares collision and model sizes)
};
