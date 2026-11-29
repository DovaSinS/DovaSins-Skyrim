// PlayerProfile.cpp: data-derived player dimensions; the existing character remains the only movement controller.
#include "DovahWorldParts.h"

void ADovahWorld::UpdatePlayerBody(ADovahCharacter* Pc)
{
	if (BodyPawn.Get() != Pc) { BodyPawn = Pc; BodySize = FVector2D::ZeroVector; }
	UCharacterMovementComponent* Cm = Pc->GetCharacterMovement();
	// No measured Skyrim step/slope data exists here. Keep authored component values unless an explicit debug override exists.
	Cm->MaxStepHeight = Knob(TEXT("DK_STEP"), Cm->MaxStepHeight);
	if (const float Sl = Knob(TEXT("DK_SLOPE"), Cm->GetWalkableFloorAngle()); !FMath::IsNearlyEqual(Sl, Cm->GetWalkableFloorAngle())) Cm->SetWalkableFloorAngle(Sl);
	if (const float Gw = GetWorld()->GetGravityZ(); Gw < 0 && !KnobText(TEXT("DK_GRAVITY")).IsEmpty()) Cm->GravityScale = Knob(TEXT("DK_GRAVITY"), 1400) * GameXform::CM / -Gw;
	if (!Pc->bUseSkyrimBody) { BodySize = FVector2D::ZeroVector; return; }
	if (PlayerDraw.Skeleton.IsEmpty()) return; // wait for source data; do not replace a Blueprint capsule with guessed dimensions
	if (BodySkeleton != PlayerDraw.Skeleton)
	{
		BodySkeleton = PlayerDraw.Skeleton; BodySize = FVector2D::ZeroVector; BodyR = -1; // read once per skeleton, even when it fails (no reread every frame)
		TArray<uint8> B; FNif N; FString E; FVector3f H(25.f); // source fallback when the skeleton has no BBX
		const int32* A = InArchive.Find(PlayerDraw.Skeleton);
		if (!A || !Archives[*A].Read(PlayerDraw.Skeleton, B) || !N.Parse(B, E)) { UE_LOG(LogDovahWorld, Warning, TEXT("player body source: %s not read; capsule left as it is"), *BodySkeleton); return; }
		if (N.BoundName == TEXT("BBX")) H = N.BoundHalf;
		BodyR = (H.X + H.Y) / 2 * GameXform::CM; BodyHalf = H.Z * GameXform::CM;
		UE_LOG(LogDovahWorld, Display, TEXT("player body source: %s BBX half %.1f %.1f %.1f game units"), *BodySkeleton, H.X, H.Y, H.Z);
	}
	if (BodyR < 0) return; // this skeleton could not be read
	const FVector S = PlayerDraw.T.GetScale3D().GetAbs(); // pawn scale already scales the capsule; do not apply it twice
	const float R = FMath::Max(0.1f, Knob(TEXT("DK_RADIUS"), BodyR * float(S.X)));
	const float H = FMath::Max(BodyHalf * float(S.Z), R);
	const FVector2D Size(R, H);
	if (Size.Equals(BodySize, 0.001)) return; // Blueprint runtime edits survive until the source or explicit override changes
	BodySize = Size;
	UCapsuleComponent* Cap = Pc->GetCapsuleComponent();
	const float Dz = (H - Cap->GetUnscaledCapsuleHalfHeight()) * Cap->GetShapeScale();
	Cap->SetCapsuleSize(R, H); Pc->AddActorWorldOffset(FVector(0, 0, Dz)); // preserve the feet
}

void ADovahWorld::RestorePlayerAnimation(FPoser& P)
{
	if (!Quests || !P.Beh) return;
	if (const TMap<FString, FPapVal>* St = Quests->State.Find(FPapObj{PlayerRef, -1}))
		for (const FString& Name : P.Beh->VarNames)
			if (const FPapVal* V = St->Find(TEXT("anim:") + Name.ToLower())) P.Beh->SetVar(P.Run, Name, V->AsFloat());
}
