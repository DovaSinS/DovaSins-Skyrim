// PlayerChecks.cpp: headless checks against the installed source assets and the native bridge called by generated Blueprints.
#include "DovahWorldParts.h"
#include "Engine/World.h"
#include "DovahNatives.h"

int32 CheckPlayerProfile(const FString& Data)
{
	int32 Fail = 0, Count = 0;
	auto Check = [&](bool Ok, const TCHAR* What) { ++Count; Fail += !Ok; UE_LOG(LogDovahWorld, Display, TEXT("player check %s: %s"), Ok ? TEXT("PASS") : TEXT("FAIL"), What); };
	const UWorld::InitializationValues IV = UWorld::InitializationValues().AllowAudioPlayback(false).CreatePhysicsScene(true).CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false).EnableTraceCollision(true);
	UWorld* U = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &IV);
	ADovahWorld* W = U->SpawnActor<ADovahWorld>();
	ADovahCharacter* Pc = U->SpawnActor<ADovahCharacter>();
	W->InitScripts();
	Check(W->Quests.IsValid() && W->Quests->Quests.IsEmpty(), TEXT("normal runtime prepares script bridge without starting a quest"));
	GameFiles::OpenArchives(Data, {}, W->Archives, W->InArchive);
	auto Read = [&](const FString& Name, FNif& N) { TArray<uint8> B; FString E; const int32* A = W->InArchive.Find(Name); return A && W->Archives[*A].Read(Name, B) && N.Parse(B, E); };
	const FString Skeleton = TEXT("meshes\\actors\\character\\character assets\\skeleton.nif");
	FNif N;
	Check(Read(Skeleton, N) && N.BoundName == TEXT("BBX"), TEXT("installed human skeleton BBX read"));
	if (!Fail)
	{
		// Ignore user debug knobs in this check, restoring their process-local values below. No settings files are written.
		const TCHAR* Names[] = {TEXT("DK_RADIUS"), TEXT("DK_STEP"), TEXT("DK_SLOPE"), TEXT("DK_GRAVITY")};
		TArray<FString> Envs; TMap<FString, FString> SavedLive = LiveKnobs(), SavedOwn = SettingsOverrides();
		for (const TCHAR* Name : Names) { Envs.Add(FPlatformMisc::GetEnvironmentVariable(Name)); FPlatformMisc::SetEnvironmentVar(Name, TEXT("")); KnobEnv().Reset(); LiveKnobs().Remove(Name); SettingsOverrides().Remove(Name); }
		W->PlayerDraw.Skeleton = Skeleton;
		W->PlayerDraw.T.SetScale3D(FVector(1.03)); W->FirstDraw.T.SetScale3D(FVector(1.03));
		const float Radius = (N.BoundHalf.X + N.BoundHalf.Y) / 2 * GameXform::CM * 1.03f, Half = N.BoundHalf.Z * GameXform::CM * 1.03f;
		auto Feet = [&]() { return Pc->GetActorLocation().Z - Pc->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(); };
		const double Ground = Feet(); W->UpdatePlayerBody(Pc);
		Check(FMath::IsNearlyEqual(Pc->GetCapsuleComponent()->GetUnscaledCapsuleRadius(), Radius, 0.001f) && FMath::IsNearlyEqual(Pc->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), Half, 0.001f), TEXT("capsule follows actual BBX and race height"));
		Check(FMath::IsNearlyEqual(Feet(), Ground, 0.001), TEXT("source resize preserves feet"));
		UDovahScript* Target = NewObject<UDovahScript>(); Target->PapForm = PlayerRef;
		UDovahNatives::ObjectReference_SetScale(Target, 2);
		for (int32 i = 0; i < 3; ++i) W->UpdatePlayerBody(Pc);
		const float Scale = float(UDovahNatives::ObjectReference_GetScale(Target));
		Check(FMath::IsNearlyEqual(Scale, 2.f, 0.001f) && W->PlayerScale == 2, TEXT("Blueprint GetScale returns what SetScale set (race height kept apart) without mutating it"));
		Check(W->PlayerDraw.T.GetScale3D().Equals(FVector(2.06), 0.001) && W->FirstDraw.T.GetScale3D().Equals(FVector(2.06), 0.001), TEXT("both persistent draw transforms retain script scale"));
		Check(FMath::IsNearlyEqual(Pc->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), Half * 2, 0.001f) && FMath::IsNearlyEqual(Feet(), Ground, 0.001), TEXT("script scale also refreshes collision without moving feet"));
		W->PlayerDraw.T.SetScale3D(FVector(1.1)); W->UpdatePlayerBody(Pc);
		Check(FMath::IsNearlyEqual(Pc->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), N.BoundHalf.Z * GameXform::CM * 1.1f, 0.001f), TEXT("appearance height changes refresh previously cached bounds"));
		Pc->GetCapsuleComponent()->SetCapsuleSize(30, 80);
		Pc->GetCharacterMovement()->MaxStepHeight = 23; Pc->GetCharacterMovement()->SetWalkableFloorAngle(37); Pc->GetCharacterMovement()->GravityScale = 0.4f;
		W->UpdatePlayerBody(Pc); W->UpdatePlayerBody(Pc);
		Check(Pc->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() == 80 && Pc->GetCharacterMovement()->MaxStepHeight == 23 && FMath::IsNearlyEqual(Pc->GetCharacterMovement()->GetWalkableFloorAngle(), 37.f) && Pc->GetCharacterMovement()->GravityScale == 0.4f, TEXT("Blueprint component edits survive subsequent updates"));
		Pc->bUseSkyrimBody = false; W->PlayerDraw.T.SetScale3D(FVector(1.2)); W->UpdatePlayerBody(Pc);
		Check(Pc->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight() == 80, TEXT("Blueprint can explicitly own capsule dimensions"));
		Pc->bUseSkyrimBody = true; W->UpdatePlayerBody(Pc);
		Check(FMath::IsNearlyEqual(Pc->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), N.BoundHalf.Z * GameXform::CM * 1.2f, 0.001f), TEXT("reenabling source ownership reapplies current data"));
		for (TSharedPtr<ADovahWorld::FPoser>* P : {&W->PlayerBody, &W->FirstBody})
		{
			*P = MakeShared<ADovahWorld::FPoser>(); (*P)->Beh = MakeShared<FHkBehavior>(); (*P)->Beh->VarNames = {TEXT("ModPose")}; (*P)->Run.Vars = {0};
		}
		UDovahNatives::ObjectReference_SetAnimationVariableFloat(Target, TEXT("ModPose"), 0.7);
		Check(W->PlayerBody->Run.Vars[0] == 0.7f && W->FirstBody->Run.Vars[0] == 0.7f, TEXT("Blueprint/native animation setter reaches both views"));
		W->FirstBody->Run.Vars[0] = 0; W->RestorePlayerAnimation(*W->FirstBody);
		Check(W->FirstBody->Run.Vars[0] == 0.7f, TEXT("late/rebuilt first-person graph restores script variable"));
		ADovahCharacter* Replacement = U->SpawnActor<ADovahCharacter>(); W->UpdatePlayerBody(Replacement);
		Check(FMath::IsNearlyEqual(Replacement->GetCapsuleComponent()->GetUnscaledCapsuleHalfHeight(), N.BoundHalf.Z * GameXform::CM * 1.2f, 0.001f), TEXT("replacement pawn receives the current profile despite unchanged source data"));
		Replacement->Destroy();
		LiveKnobs() = MoveTemp(SavedLive); SettingsOverrides() = MoveTemp(SavedOwn);
		for (int32 i = 0; i < UE_ARRAY_COUNT(Names); ++i) { FPlatformMisc::SetEnvironmentVar(Names[i], *Envs[i]); KnobEnv().Reset(); }
	}
	auto CheckSurface = [&](const FString& Model, int32 A, int32 B)
	{
		FNif S;
		Check(Read(Model, S) && S.Hit.Num() >= (B + 1) * 3, TEXT("reported contact collision read from original archive"));
		if (S.Hit.Num() < (B + 1) * 3) return;
		auto Normal = [&](int32 I) { return FVector3f::CrossProduct(S.Hit[I * 3 + 1] - S.Hit[I * 3], S.Hit[I * 3 + 2] - S.Hit[I * 3]).GetSafeNormal(); };
		Check(FVector3f::DotProduct(Normal(A), Normal(B)) > 0.99f, TEXT("adjacent contact triangles face the same way"));
		W->HitTris.Add(Model, S.Hit);
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(W); C->SetStaticMesh(W->HitMesh(Model)); C->SetCollisionProfileName(TEXT("BlockAll")); C->RegisterComponent();
		for (int32 I : {A, B})
		{
			const FVector3f P = (S.Hit[I * 3] + S.Hit[I * 3 + 1] + S.Hit[I * 3 + 2]) / 3;
			const FVector At(P.X * GameXform::CM, -P.Y * GameXform::CM, P.Z * GameXform::CM);
			FHitResult H; FCollisionQueryParams Q; Q.bTraceComplex = true; Q.AddIgnoredActor(Pc);
			const bool Hit = U->SweepSingleByChannel(H, At + FVector(0, 0, 5), At - FVector(0, 0, 5), FQuat::Identity, ECC_Pawn, FCollisionShape::MakeSphere(1), Q);
			UE_LOG(LogDovahWorld, Display, TEXT("%s triangle %d source normal Z %.3f, sweep impact normal Z %.3f"), *Model, I, Normal(I).Z, H.ImpactNormal.Z);
			Check(Hit && H.Component.Get() == C && H.ImpactNormal.Z > 0.99 && Pc->GetCharacterMovement()->IsWalkable(H), TEXT("cooked contact accepts a downward body sweep as walkable"));
		}
		C->DestroyComponent();
	};
	CheckSurface(TEXT("meshes\\architecture\\farmhouse\\walkway\\walkwaystairs8.nif"), 104, 105);
	CheckSurface(TEXT("meshes\\architecture\\farmhouse\\inn01.nif"), 2582, 2583);
	// Closed shapes (boxes = 12 triangles, capsule / cylinder tubes = 32) must face out, or their tops are ceilings to the capsule.
	{
		int32 Box = 0, Tube = 0, Inward = 0, Seen = 0; FString TopModel; int32 TopA = -1, TopB = -1;
		for (const TPair<FString, int32>& F : W->InArchive)
		{
			if (Seen >= 4000 || (Box >= 20 && Tube >= 5)) break;
			if (!F.Key.StartsWith(TEXT("meshes\\clutter\\")) || !F.Key.EndsWith(TEXT(".nif"))) continue;
			FNif S; ++Seen; if (!Read(F.Key, S)) continue;
			const int32 NT = S.Hit.Num() / 3; if (NT != 12 && NT != 32) continue;
			TArray<FVector3f> Pts; for (const FVector3f& P : S.Hit) Pts.AddUnique(P); if (Pts.Num() != (NT == 12 ? 8 : 18)) continue;   // one box (8 corners) or one tube (16 ring + 2 tips) only, not an open 12- or 32-triangle mesh
			FVector3f Mid = FVector3f::ZeroVector; for (const FVector3f& P : S.Hit) Mid += P; Mid /= S.Hit.Num();
			int32 Bad = 0, Up[2] = {-1, -1};
			for (int32 t = 0; t < NT; ++t)
			{
				const FVector3f A = S.Hit[t * 3], B = S.Hit[t * 3 + 1], C = S.Hit[t * 3 + 2], Nt = FVector3f::CrossProduct(B - A, C - A).GetSafeNormal();
				if (FVector3f::DotProduct(Nt, (A + B + C) / 3 - Mid) < 0) ++Bad;
				if (Nt.Z > 0.99f) { if (Up[0] < 0) Up[0] = t; else if (Up[1] < 0) Up[1] = t; }
			}
			(NT == 12 ? Box : Tube)++; Inward += Bad > 0;
			if (Bad) UE_LOG(LogDovahWorld, Display, TEXT("%s: %d of %d collision triangles face in"), *F.Key, Bad, NT);
			if (NT == 12 && TopA < 0 && Up[1] >= 0) { TopModel = F.Key; TopA = Up[0]; TopB = Up[1]; }
		}
		UE_LOG(LogDovahWorld, Display, TEXT("closed shapes: %d boxes, %d tubes from %d clutter models, %d with inward faces"), Box, Tube, Seen, Inward);
		Check(Box > 0 && Inward == 0, TEXT("closed collision shapes (boxes, tubes) face out"));
		Check(TopA >= 0, TEXT("a box-collision model with a flat top found"));
		if (TopA >= 0) CheckSurface(TopModel, TopA, TopB);
	}
	W->Quests.Reset(); U->DestroyWorld(false);
	UE_LOG(LogDovahWorld, Display, TEXT("player checks: %d checks, %d failures"), Count, Fail);
	return Fail ? 1 : 0;
}
