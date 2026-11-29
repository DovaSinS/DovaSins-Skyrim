// DovahActors.cpp: actor bodies, skeletons, skins, ragdolls, and their AI (packages, minds, Think) (part of ADovahWorld; see DovahWorldParts.h).
#include "DovahWorldParts.h"
#include "TwoBoneIK.h"
#include "TimerManager.h"   // a dead summon's fade (Die)

// The race's ragdoll as a UE physics asset: each Havok body (capsule) on the animation bone of the same name (ragdoll bone
// "Ragdoll_<bone>"), placed by the two rest poses (body in the model -> in its bone); each joint: Havok frames in the child /
// parent bodies -> in their bones. Ragdoll joints: cone -> both swings, twist min..max -> twist (ponytail: UE limits are
// symmetric: the larger side; the planes limit is left out). Limited hinges: twist only, swings locked. Mass as stored.
UPhysicsAsset* ADovahWorld::RagdollAsset(FSkel& Sk, const FString& SkeletonNif)
{
	if (Sk.bPhysTried) return Sk.Phys;
	Sk.bPhysTried = true;
	TArray<uint8> Bytes; FHavok H; FString E; FHavok::FRagdoll R;
	const int32* A = InArchive.Find(Sk.Hkx);
	if (!A || !Archives[*A].Read(Sk.Hkx, Bytes) || !H.Load(Bytes, E) || !H.Ragdoll(Hk, R, E)) { UE_LOG(LogDovahWorld, Warning, TEXT("ragdoll %s: not read (%s)"), *Sk.Hkx, *E); return nullptr; }
	UPhysicsAsset* Pa = NewObject<UPhysicsAsset>(this); KeepAlive.Add(Pa);
	TArray<int32> BoneOf, SetupOf; TArray<FTransform> InBone;                     // per Havok body: animation bone, its body setup (-1 none), body frame in that bone (UE)
	for (const FHavok::FBody& Bd : R.Bodies)
	{
		const FName Bn(*(R.Names.IsValidIndex(Bd.Bone) ? R.Names[Bd.Bone] : FString()).Replace(TEXT("Ragdoll_"), TEXT("")));
		const int32 Ai = Sk.Names.IndexOfByKey(Bn);
		BoneOf.Add(Ai); SetupOf.Add(Ai < 0 ? -1 : Pa->SkeletalBodySetups.Num());
		FHkBone Hb; Hb.T = Bd.T; Hb.Q = Bd.Q;
		const FTransform Local = Ai >= 0 ? UeLocal(Hb).GetRelativeTransform(Sk.Model[Ai]) : FTransform::Identity;
		InBone.Add(Local);
		if (Ai < 0) { UE_LOG(LogDovahWorld, Warning, TEXT("ragdoll %s: body %s has no bone %s"), *Sk.Hkx, *Bd.Name, *Bn.ToString()); continue; }
		const FVector Pa1 = Local.TransformPosition(FVector(Bd.A.X, -Bd.A.Y, Bd.A.Z) * GameXform::CM), Pb = Local.TransformPosition(FVector(Bd.B.X, -Bd.B.Y, Bd.B.Z) * GameXform::CM);
		FKSphylElem El(Bd.Radius * GameXform::CM, FMath::Max(0.1, (Pb - Pa1).Size()));
		El.Center = (Pa1 + Pb) / 2; El.Rotation = (Pb - Pa1).SizeSquared() > 1e-6 ? FRotationMatrix::MakeFromZ(Pb - Pa1).Rotator() : FRotator::ZeroRotator;
		USkeletalBodySetup* Bs = NewObject<USkeletalBodySetup>(Pa);
		Bs->BoneName = Bn; Bs->AggGeom.SphylElems.Add(El); Bs->PhysicsType = PhysType_Default;
		if (Bd.Mass > 0) Bs->DefaultInstance.SetMassOverride(Bd.Mass);
		Pa->SkeletalBodySetups.Add(Bs);
	}
	auto Frame = [](const float* M) { FHkBone F; F.T = FVector3f(M[12], M[13], M[14]); F.Q = FQuat4f(FMatrix44f(FVector3f(M[0], M[1], M[2]), FVector3f(M[4], M[5], M[6]), FVector3f(M[8], M[9], M[10]), FVector3f(0, 0, 0))).GetNormalized(); return UeLocal(F); };
	int32 Joints = 0; float GapMax = 0, TurnMax = 0;
	for (const FHavok::FJoint& J : R.Joints)
	{
		if (!BoneOf.IsValidIndex(J.Child) || !BoneOf.IsValidIndex(J.Parent) || BoneOf[J.Child] < 0 || BoneOf[J.Parent] < 0) continue;
		UPhysicsConstraintTemplate* Ct = NewObject<UPhysicsConstraintTemplate>(Pa);
		FConstraintInstance& Ci = Ct->DefaultInstance;
		Ci.ConstraintBone1 = Sk.Names[BoneOf[J.Child]]; Ci.ConstraintBone2 = Sk.Names[BoneOf[J.Parent]]; Ci.JointName = Ci.ConstraintBone1;
		const FTransform F1 = Frame(J.Tw) * InBone[J.Child], F2 = Frame(J.Tp) * InBone[J.Parent];   // joint frame: in its body, then the body in its bone
		Ci.SetRefFrame(EConstraintFrame::Frame1, F1); Ci.SetRefFrame(EConstraintFrame::Frame2, F2);
		const FTransform M1 = F1 * Sk.Model[BoneOf[J.Child]], M2 = F2 * Sk.Model[BoneOf[J.Parent]];   // check: at rest both frames are one spot (and turn)
		GapMax = FMath::Max(GapMax, float(FVector::Dist(M1.GetLocation(), M2.GetLocation()) / GameXform::CM)); TurnMax = FMath::Max(TurnMax, float(FMath::RadiansToDegrees(M1.GetRotation().AngularDistance(M2.GetRotation()))));
		Ci.SetLinearXMotion(LCM_Locked); Ci.SetLinearYMotion(LCM_Locked); Ci.SetLinearZMotion(LCM_Locked);
		const bool bHinge = J.Kind == TEXT("hkpLimitedHingeConstraintData");
		const float Tw = FMath::RadiansToDegrees(bHinge ? FMath::Max(FMath::Abs(J.HingeMin), FMath::Abs(J.HingeMax)) : FMath::Max(FMath::Abs(J.TwistMin), FMath::Abs(J.TwistMax)));
		const float Cone = FMath::RadiansToDegrees(J.Cone);
		Ci.SetAngularTwistLimit(ACM_Limited, FMath::Max(1.f, Tw));
		Ci.SetAngularSwing1Limit(bHinge ? ACM_Locked : ACM_Limited, FMath::Max(1.f, Cone)); Ci.SetAngularSwing2Limit(bHinge ? ACM_Locked : ACM_Limited, FMath::Max(1.f, Cone));
		Ci.SetDisableCollision(true);
		Pa->ConstraintSetup.Add(Ct); ++Joints;
	}
	Pa->UpdateBodySetupIndexMap(); Pa->UpdateBoundsBodiesArray();
	// Self-collision (OpenSky ragdoll-solver.md "Which pairs collide"): two bodies more than two joints apart collide; nearer
	// pairs overlap at rest by design (thighs at the pelvis, upper arm and spine) and never touch. Graph distance, not an anatomy
	// table, so dragons and mod creatures work too. Knob DK_RAG_SELF=0: no pair touches (the old rule). ponytail: the biped part
	// numbers of the NIF's HavokFilter (layer 8, same part = no contact) are not read: our bodies come from the HKX ragdoll.
	const int32 Nb = R.Bodies.Num(); TArray<TArray<int32>> Near; Near.SetNum(Nb);
	for (const FHavok::FJoint& J : R.Joints) if (J.Child >= 0 && J.Parent >= 0 && J.Child < Nb && J.Parent < Nb) { Near[J.Child].Add(J.Parent); Near[J.Parent].Add(J.Child); }
	const bool bSelf = Knob(TEXT("DK_RAG_SELF"), 1) != 0; int32 NPairs = 0;
	for (int32 a = 0; a < Nb; ++a) for (int32 b = a + 1; b < Nb; ++b)
	{
		if (SetupOf[a] < 0 || SetupOf[b] < 0) continue;
		bool bNear = !bSelf || Near[a].Contains(b) || BoneOf[a] == BoneOf[b];
		for (const int32 m : Near[a]) bNear |= Near[m].Contains(b);
		if (bNear) Pa->DisableCollision(SetupOf[a], SetupOf[b]); else ++NPairs;
	}
	Sk.Phys = Pa;
	UE_LOG(LogDovahWorld, Display, TEXT("ragdoll %s: %d bodies, %d joints (of %d / %d in the file), %d body pairs collide; at rest the two joint frames are at most %.2f game units / %.1f degrees apart"), *Sk.Hkx, Pa->SkeletalBodySetups.Num(), Joints, R.Bodies.Num(), R.Joints.Num(), NPairs, GapMax, TurnMax);
	return Pa;
}

void ADovahWorld::Die(FPoser& P)
{
	if (P.bDead || !P.Lead || !P.Sk) return;
	// Bleedout (OpenSky ragdoll.md "Bleedout"; CK wiki OnEnterBleedout): an essential actor at zero health kneels instead (graph
	// bleedOutStart), leaves combat, its scripts get OnEnterBleedout, IsBleedingOut answers; BleedTick (PoseMods) stands it up.
	// A script's Kill / KillEssential (state "dead" set first) still kills. ponytail: zero health only (the class Bleedout Default
	// ratio is not read); protected = dies (every blow here is the player's); no teammate HUD line. Knob DK_BLEEDOUT=0: off.
	if (Quests && P.Ref && !P.bPlayer && Knob(TEXT("DK_BLEEDOUT"), 1) != 0 && !Quests->State.FindOrAdd(FPapObj{P.Ref, -1}).FindRef(TEXT("dead")).Truth())
	{
		if (Quests->State.FindOrAdd(FPapObj{P.Ref, -1}).FindRef(TEXT("isbleedingout")).Truth()) { P.Health = 0; return; }   // hit again while kneeling: stays down
		FPapVal Es; float Ew = 0; Quests->Native(TEXT("actor.isessential"), FPapObj{P.Ref, -1}, {}, Es, Ew);
		if (Es.Truth())
		{
			TMap<FString, FPapVal>& Bs = Quests->State.FindOrAdd(FPapObj{P.Ref, -1});
			Bs.Add(TEXT("isbleedingout"), FPapVal::Of(true)); Bs.Add(TEXT("bleedout_at"), FPapVal::Of(float(GetWorld()->GetTimeSeconds())));
			P.Health = 0;
			if (P.Mind) { P.Mind->bHostile = false; P.Mind->bFlee = false; P.Mind->Route.Reset(); }
			if (P.Beh) P.Beh->Event(P.Run, TEXT("bleedOutStart"));                     // the name: OpenSky's behaviour census
			Quests->Event(FPapObj{P.Ref, -1}, TEXT("OnEnterBleedout"), {});
			if (Bs.FindRef(TEXT("setplayerteammate")).Truth() && Knob(TEXT("DK_BLEEDOUT_NOTE"), 1) != 0)   // a teammate going down: sEssentialCharacterDown on the HUD, "%s" = its name (OpenSky ragdoll.md; the fallback text is ours). Knob DK_BLEEDOUT_NOTE=0
				Notice(GsText(TEXT("sEssentialCharacterDown"), TEXT("%s is out of the fight")).Replace(TEXT("%s"), P.Mind ? *P.Mind->Name : TEXT("")));
			UE_LOG(LogDovahWorld, Display, TEXT("bleedout: %08X is essential, kneels instead of dying"), P.Ref);
			return;
		}
	}
	if (Quests && P.Ref && !P.bPlayer && Knob(TEXT("DK_DEFERRED_KILL"), 1) != 0)    // StartDeferredKill (CK wiki): it does not die at 0 health until EndDeferredKill (Think then kills it); knob DK_DEFERRED_KILL=0: dies at once, as before
	{
		TMap<FString, FPapVal>& Ds = Quests->State.FindOrAdd(FPapObj{P.Ref, -1});
		if (Ds.FindRef(TEXT("deferred_kill")).Truth()) { Ds.Add(TEXT("deferred_dead"), FPapVal::Of(true)); P.Health = 0; return; }
		Ds.Remove(TEXT("deferred_dead"));
	}
	if (P.Ref) PlayerCrime(CrimeMurder, P.Ref, CellRecOf(P.Cell), 0);              // murder: only an actor the player struck first (PlayerCrime)
	if (Quests && P.Ref && Knob(TEXT("DK_STORY_PLAY"), 1) != 0) { const TMap<FString, FPapVal>* Vs = Quests->State.Find(FPapObj{P.Ref, -1}); const bool bM = Vs && Vs->FindRef(TEXT("murdered")).Truth(), bHit = Vs && Vs->FindRef(TEXT("assaulted")).Truth(); FQuestRun::FStory E; E.Code = TEXT("KILL"); E.R1 = bHit ? PlayerRef : 0; E.R2 = P.Ref; E.V1 = bM ? 1.f : 0.f; Quests->StoryEvent(E); }   // KILL story event (OpenSky story-manager.md; killer = the player when it struck first, else 0; V1 2 not set)
	for (int32 r = CrimeReports.Num() - 1; r >= 0; --r)                              // a witness died before it reached a guard: the last one gone takes the bounty off again (OpenSky crime.md "The reporting chain")
		if (CrimeReports[r].Witnesses.Remove(P.Ref) && !CrimeReports[r].Witnesses.Num() && Quests)
		{
			const FCrimeReport C = CrimeReports[r]; CrimeReports.RemoveAt(r);
			TMap<FString, FPapVal>& Fs = Quests->State.FindOrAdd(FPapObj{C.Fac, -1}); const TCHAR* K = C.bViolent ? TEXT("crime_gold_violent") : TEXT("crime_gold");
			Fs.Add(K, FPapVal::Of(FMath::Max(0, Fs.FindRef(K).AsInt() - C.Gold)));
			UE_LOG(LogDovahWorld, Display, TEXT("crime: last witness killed, %d gold bounty removed from %s"), C.Gold, *Game.Records.FindRef(C.Fac).Edid);
			Notice(GsText(TEXT("sWitnessKilled"), TEXT("No witnesses left: bounty cleared")));
		}
	const bool bWasDown = P.Rag != nullptr;                                          // died while knocked down: the same ragdoll, it stays a corpse
	USkeletalMeshComponent* Rag = StartRagdoll(P);
	if (!Rag) { UE_LOG(LogDovahWorld, Warning, TEXT("death: no ragdoll, body stays")); return; }
	P.bDead = true; P.DownFor = -1; P.PushFor = 0; P.Fly.Phase = 0; P.DiedAt = GetWorld()->GetTimeSeconds(); if (P.Ref) DeadRefs.Add(P.Ref);   // a dragon dead in the air falls as its ragdoll (OpenSky dragon-flight.md: a crash; ponytail: no crash-landing clip)
	// Death effects (OpenSky ragdoll.md "Death effects"; settings by name, Skyrim.esm values as defaults). The push: the last landed
	// hit within 2 s; its damage in fDeathForce[Ranged]DamageMin..Max maps to fDeathForce[Ranged]ForceMin..Max (held at the ends), a
	// spell = ranged x fDeathForceSpellImpactMult; a Havok impulse on the heaviest body, away from the attacker, lifted by a quarter.
	float Push = 0;
	if (GetWorld()->GetTimeSeconds() - P.HitAt <= 2.0 && P.HitDmg > 0 && !bWasDown)
	{
		const TCHAR* K = P.HitKind ? TEXT("Ranged") : TEXT("");
		const float D0 = Gf(*FString::Printf(TEXT("fDeathForce%sDamageMin"), K), 1), D1 = Gf(*FString::Printf(TEXT("fDeathForce%sDamageMax"), K), P.HitKind ? 50 : 40);
		const float F0 = Gf(*FString::Printf(TEXT("fDeathForce%sForceMin"), K), P.HitKind ? 10 : 4), F1 = Gf(*FString::Printf(TEXT("fDeathForce%sForceMax"), K), P.HitKind ? 30 : 12);
		Push = FMath::GetMappedRangeValueClamped(FVector2f(D0, D1), FVector2f(F0, F1), P.HitDmg) * (P.HitKind == 2 ? Gf(TEXT("fDeathForceSpellImpactMult"), 2) : 1.f);
		FBodyInstance* Heavy = nullptr; for (FBodyInstance* Bi : Rag->Bodies) if (Bi && (!Heavy || Bi->GetBodyMass() > Heavy->GetBodyMass())) Heavy = Bi;
		FVector Away = Rag->GetComponentLocation() - P.HitFrom; Away.Z = 0;
		const FVector Dir = Away.IsNearlyZero() ? FVector::UpVector : (Away.GetSafeNormal() + FVector(0, 0, 0.25f)).GetSafeNormal();
		if (Heavy) Heavy->AddImpulse(Dir * Push * FNif::HavokScale * GameXform::CM, false);   // kg x Havok m/s -> kg x cm/s
	}
	if (P.Weapon && P.Weapon->GetAttachSocketName() == TEXT("WEAPON") && FMath::RandRange(0, 99) < Gf(TEXT("iDeathDropWeaponChance"), 100))   // a drawn weapon falls under the hand
	{
		P.Weapon->DetachFromComponent(FDetachmentTransformRules::KeepWorldTransform);
		P.Weapon->SetWorldTransform(Rag->GetSocketTransform(TEXT("WEAPON")));
		if (P.Weapon->GetBodySetup() && P.Weapon->GetBodySetup()->AggGeom.GetElementCount() > 0)
		{ P.Weapon->SetCollisionProfileName(TEXT("PhysicsActor")); P.Weapon->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore); P.Weapon->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics); P.Weapon->SetSimulatePhysics(true); }
		else { FHitResult G; FCollisionQueryParams Q; Q.AddIgnoredComponent(Rag); const FVector At = P.Weapon->GetComponentLocation(); if (GetWorld()->LineTraceSingleByChannel(G, At, At - FVector(0, 0, 500 * GameXform::CM), ECC_WorldStatic, Q)) P.Weapon->SetWorldLocation(G.ImpactPoint); }   // no collision shape: laid on the ground below
	}
	else if (P.Weapon) P.Weapon->AttachToComponent(Rag, FAttachmentTransformRules::SnapToTargetNotIncludingScale, P.Weapon->GetAttachSocketName());   // sheathed: stays on the body (it hung in the air at the hidden standing body)
	UE_LOG(LogDovahWorld, Display, TEXT("death: ragdoll on%s, push %.1f (last hit %.1f, %s)"), bWasDown ? TEXT(" (was knocked down)") : TEXT(""), Push, P.HitDmg, P.HitKind == 2 ? TEXT("spell") : P.HitKind ? TEXT("ranged") : TEXT("melee"));
	if (Quests && P.Ref && Knob(TEXT("DK_ALLIES"), 1) != 0)                           // a summon leaves no corpse (OpenSky magic-archetypes.md): hidden after fSummonedCreatureFadeOutSeconds
		if (const FPapVal* By = Quests->State.FindOrAdd(FPapObj{P.Ref, -1}).Find(TEXT("commanded_by")); By && By->T == FPapVal::Obj && By->O.Form)   // ponytail: no fade shader; 3 s without the GMST (unmeasured)
		{
			TArray<TWeakObjectPtr<USceneComponent>> Hide; for (USkinnedMeshComponent* K : P.Parts) Hide.Add(K); Hide.Add(Rag); if (P.Weapon) Hide.Add(P.Weapon);
			const uint32 Ref = P.Ref;                                              // then its Summon Creature effect ends (OpenSky magic-archetypes.md: a commanded actor that dies ends its effect), so the caster's slot frees
			FTimerHandle H; GetWorldTimerManager().SetTimer(H, FTimerDelegate::CreateWeakLambda(this, [this, Hide, Ref]() {
				for (const TWeakObjectPtr<USceneComponent>& C : Hide) if (C.IsValid()) C->SetVisibility(false, true);
				if (!Quests) return;
				TArray<FPapObj> Ks; for (const TPair<FPapObj, FQuestRun::FEffect>& E : Quests->Effects) if (const TMap<FString, FPapVal>* S = Quests->State.Find(E.Key)) if (const FPapVal* Sm = S->Find(TEXT("summon")); Sm && Sm->T == FPapVal::Obj && Sm->O.Form == Ref) Ks.Add(E.Key);
				for (const FPapObj& K : Ks) { FPapVal V; float W = 0; Quests->Native(TEXT("activemagiceffect.dispel"), K, {}, V, W); }   // EndEffect (DovahNatives): OnEffectFinish, the summon disabled
			}), FMath::Max(0.01f, Gf(TEXT("fSummonedCreatureFadeOutSeconds"), 3.f)), false);
		}
	// More dead than iRemoveExcessDeadCount: the oldest dead at least fRemoveExcessDeadTime s, not held by a running quest's alias, goes
	// (OpenSky ragdoll.md). ponytail: checked at each death only; the body is hidden until its cell is built again (the game deletes it).
	auto Held = [this](uint32 Ref) { if (Quests) for (const TPair<uint32, FQuestRun::FRun>& Q : Quests->Quests) if (Q.Value.bRunning) for (const TPair<int32, uint32>& A : Q.Value.Refs) if (A.Value == Ref) return true; return false; };
	int32 Corpses = 0; for (const TSharedPtr<FPoser>& X : Posers) Corpses += X->bDead && X->Rag && !X->bPlayer;
	for (const double Now = GetWorld()->GetTimeSeconds(); Corpses > Gf(TEXT("iRemoveExcessDeadCount"), 15); --Corpses)
	{
		FPoser* Old = nullptr;
		for (const TSharedPtr<FPoser>& X : Posers) if (X->bDead && X->Rag && !X->bPlayer && Now - X->DiedAt >= Gf(TEXT("fRemoveExcessDeadTime"), 10) && !Held(X->Ref) && (!Old || X->DiedAt < Old->DiedAt)) Old = X.Get();
		if (!Old) break;
		Old->Rag->DestroyComponent(); Old->Rag = nullptr; for (USkinnedMeshComponent* C : Old->Parts) C->SetVisibility(false); if (Old->Weapon) Old->Weapon->SetVisibility(false);
		UE_LOG(LogDovahWorld, Display, TEXT("death: too many dead, the oldest body (%08X) removed"), Old->Ref);
	}
	if (Quests && P.Ref)                                                               // OnDying + OnDeath to the actor's scripts (Actor Script), unless a script killed it (Actor.Kill sent them)
	{
		if (Quests->State.FindOrAdd(FPapObj{P.Ref, -1}).FindRef(TEXT("dead")).Truth()) return;   // a script killed it: Actor.Kill sent all of this already
		uint32 DeathItem = 0;                                                        // NPC_ INAM (made load-order by the reader, GameFiles.cpp actor FormIDs): its leveled list rolls into the body at the actor's level (CK wiki NPC "Death Item")
		const FRef* Pr = Quests->Ref(P.Ref); const uint32 NpcId = P.Mind ? P.Mind->Npc : Pr ? Pr->Base : 0u;   // the combat callers drop the mind before Die: the placed ref's base then (ponytail: a leveled base LVLN has no INAM)
		if (const FRecordInfo* Nr = Game.Records.Find(NpcId); Nr && Nr->Sig == TEXT("NPC_")) GameFiles::ForSub(Nr->Raw, [&](const FString& S, const uint8* D, int32 Len) { if (S == TEXT("INAM") && Len >= 4) FMemory::Memcpy(&DeathItem, D, 4); });
		FPapVal V; float W = 0;
		if (DeathItem && Knob(TEXT("DK_DEATH_ITEM"), 1) != 0) Quests->Native(TEXT("objectreference.additem"), FPapObj{P.Ref, -1}, {FPapVal::Of(FPapObj{DeathItem, -1}), FPapVal::Of(1), FPapVal::Of(true)}, V, W);   // knob DK_DEATH_ITEM=0: no death item
		if (Knob(TEXT("DK_DEATH_KILL"), 1) != 0) Quests->Native(TEXT("actor.kill"), FPapObj{P.Ref, -1}, {FPapVal::Of(FPapObj{PlayerRef, -1})}, V, W);   // the runner's own Kill: OnDying + OnDeath, soul trap, health 0, combat state 0 (it calls back here; bDead is set). Knob DK_DEATH_KILL=0: the events only
		else { TMap<FString, FPapVal>& St = Quests->State.FindOrAdd(FPapObj{P.Ref, -1}); St.Add(TEXT("dead"), FPapVal::Of(true)); St.Add(TEXT("killer"), FPapVal::Of(FPapObj{PlayerRef, -1})); Quests->Event(FPapObj{P.Ref, -1}, TEXT("OnDying"), {FPapVal::Of(FPapObj{PlayerRef, -1})}); Quests->Event(FPapObj{P.Ref, -1}, TEXT("OnDeath"), {FPapVal::Of(FPapObj{PlayerRef, -1})}); }   // killer: the player (the only fighter here; unchecked)
	}
}

// The race's ragdoll takes over the body at its animated pose (death and knockdown share it); one already lying wakes.
USkeletalMeshComponent* ADovahWorld::StartRagdoll(FPoser& P)
{
	if (P.Rag) { P.Rag->WakeAllRigidBodies(); return P.Rag; }
	UPhysicsAsset* Pa = P.Sk ? RagdollAsset(*P.Sk, FString()) : nullptr;
	USkeletalMesh* Mesh = P.Lead ? Cast<USkeletalMesh>(P.Lead->GetSkinnedAsset()) : nullptr;
	if (!Pa || !Mesh) return nullptr;
	USkeletalMeshComponent* Rag = NewObject<USkeletalMeshComponent>(this); KeepAlive.Add(Rag);
	Rag->SetSkinnedAssetAndUpdate(Mesh); Rag->SetPhysicsAsset(Pa, true);
	Rag->SetupAttachment(GetRootComponent()); Rag->SetAbsolute(true, true, true);
	Rag->SetWorldTransform(P.Lead->GetComponentTransform());
	Rag->SetCollisionProfileName(TEXT("Ragdoll")); Rag->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	Rag->RegisterComponent();
	Rag->SetSimulatePhysics(true);
	int32 Laid = 0;
	for (USkeletalBodySetup* Bs : Pa->SkeletalBodySetups)                          // each body starts where the animated bone is now
		if (FBodyInstance* Bi = Rag->GetBodyInstance(Bs->BoneName)) { Bi->SetBodyTransform(P.Lead->GetBoneTransform(P.Lead->GetBoneIndex(Bs->BoneName)), ETeleportType::TeleportPhysics); ++Laid; }
	Rag->WakeAllRigidBodies();
	for (USkinnedMeshComponent* K : P.Parts) if (K != P.Lead) K->SetLeaderPoseComponent(Rag);
	P.Lead->SetVisibility(false); if (P.Body) P.Body->SetCollisionEnabled(ECollisionEnabled::NoCollision); P.Rag = Rag; P.DeadZ = Rag->GetBoneLocation(TEXT("NPC COM [COM ]")).Z;
	UE_LOG(LogDovahWorld, Display, TEXT("ragdoll on: %d bodies placed from the pose"), Laid);
	return Rag;
}

static uint32 RaceFlags(const FGameData& G, uint32 Race)   // RACE DATA flags: the u32 after the 4 height / weight floats (UESP RACE; offset 32 unproven: the reader takes heights at 16 / 20, stats from 36)
{
	uint32 F = 0; bool bSeen = false;
	if (const FRecordInfo* R = G.Records.Find(Race)) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("DATA") && L >= 36 && !bSeen) { bSeen = true; F = D[32] | D[33] << 8 | D[34] << 16 | uint32(D[35]) << 24; } });
	return F;
}

// Knocked down (OpenSky ragdoll.md "Knockdown"): a living actor falls as its ragdoll and gets up again. A race with "No Knockdowns"
// (RACE 0x400000, UESP: unproven) staggers instead. Every body gains Magnitude Havok m/s away from From (UE), times its share
// (torso and head 1, upper limbs 0.75, lower limbs 0.5, hands and feet 0.25: OpenSky's mapping, unverified; by bone name, other
// bones 1); a negative magnitude pulls. The graph takes RagdollInstant. The player's own knockdown: not here (player side).
bool ADovahWorld::Knockdown(FPoser& P, const FVector& From, float Magnitude)
{
	if (P.bDead || P.bPlayer || !P.Lead || !P.Sk || P.Fly.Phase) return false;
	if (RaceFlags(Game, P.Mind ? P.Mind->Race : 0) & 0x400000) { if (P.Beh) P.Beh->Event(P.Run, TEXT("staggerStart")); return false; }
	const bool bWas = P.Rag != nullptr;
	USkeletalMeshComponent* Rag = StartRagdoll(P);
	if (!Rag) return false;
	for (USkeletalBodySetup* Bs : Rag->GetPhysicsAsset()->SkeletalBodySetups)
		if (FBodyInstance* Bi = Rag->GetBodyInstance(Bs->BoneName))
		{
			const FString N = Bs->BoneName.ToString();
			const float Share = N.Contains(TEXT("Hand")) || N.Contains(TEXT("Foot")) ? 0.25f : N.Contains(TEXT("Forearm")) || N.Contains(TEXT("Calf")) ? 0.5f : N.Contains(TEXT("UpperArm")) || N.Contains(TEXT("Thigh")) ? 0.75f : 1.f;
			const FVector Away = (Bi->GetUnrealWorldTransform().GetLocation() - From).GetSafeNormal();
			Bi->AddImpulse(Away * Magnitude * Share * FNif::HavokScale * GameXform::CM, true);   // velocity change: Havok m/s -> cm/s
		}
	if (P.Weapon && P.Weapon->GetAttachParent() == P.Lead) P.Weapon->AttachToComponent(Rag, FAttachmentTransformRules::SnapToTargetNotIncludingScale, P.Weapon->GetAttachSocketName());   // in the hand of the falling body
	if (P.Beh) P.Beh->Event(P.Run, TEXT("RagdollInstant"));
	P.DownFor = 0; P.PushFor = 0;
	if (P.Mind) { P.Mind->Route.Reset(); P.Mind->CastFor = -1; P.Mind->BowDraw = -1; }   // a knocked-down actor does not fight
	UE_LOG(LogDovahWorld, Display, TEXT("knockdown: %s %s, %.1f Havok m/s"), P.Mind ? *P.Mind->Name : TEXT("-"), bWas ? TEXT("pushed while down") : TEXT("falls"), Magnitude);
	return true;
}

// A melee hit that lands and does not kill (OpenSky impulses.md "Hits"; GMSTs by name, defaults: the note's values, splits unproven):
// knockback (dmg x fKnockbackDamageMult + Base) x (fKnockbackAgilMult x 50 + AgilBase) units, at most fKnockbackForceMax, in
// fKnockbackTime s (a race with "Not Pushable", RACE 0x400 unproven: none); knockdown when dmg > fKnockdownBaseHealthThreshold % of
// base health, else when dmg > fKnockdownCurrentHealthThreshold % of current health by the chance (dmg x fKnockdownDamageMult + Base)
// / (fKnockdownAgilMult x 50 + AgilBase), at most fKnockdownChance. A knockdown's bodies gain the slide speed / 69.99 Havok m/s.
// Called after the damage is taken. ponytail: no NPC block, so no blocked-hit rule.
void ADovahWorld::HitKnock(FPoser& T, float Dmg, const FVector& From)
{
	if (T.bDead || T.bPlayer || T.Health <= 0 || !T.Lead || Dmg <= 0 || Knob(TEXT("DK_KNOCK"), 1) == 0) return;   // knob DK_KNOCK=0: no knockback / knockdown
	const float Dist = FMath::Min((Dmg * Gf(TEXT("fKnockbackDamageMult"), 5) + Gf(TEXT("fKnockbackDamageBase"), 50)) * (Gf(TEXT("fKnockbackAgilMult"), 0) * 50 + Gf(TEXT("fKnockbackAgilBase"), 0.6f)), Gf(TEXT("fKnockbackForceMax"), 128));
	const float Time = FMath::Max(0.05f, Gf(TEXT("fKnockbackTime"), 0.3f));
	FActorRec Npc; if (const FRecordInfo* Rn = Game.Records.Find(T.Mind ? T.Mind->Npc : 0)) GameFiles::ActorRec(*Rn, Npc);
	bool bDown = Npc.Health > 0 && Dmg > Gf(TEXT("fKnockdownBaseHealthThreshold"), 75) / 100.f * Npc.Health;
	if (!bDown && Dmg > Gf(TEXT("fKnockdownCurrentHealthThreshold"), 50) / 100.f * (T.Health + Dmg))
		bDown = FMath::FRand() < FMath::Min(Gf(TEXT("fKnockdownChance"), 0.25f), (Dmg * Gf(TEXT("fKnockdownDamageMult"), 0.3f) + Gf(TEXT("fKnockdownDamageBase"), 0)) / FMath::Max(1e-3f, Gf(TEXT("fKnockdownAgilMult"), 0) * 50 + Gf(TEXT("fKnockdownAgilBase"), 50)));
	if (bDown && Knockdown(T, From, Dist / Time / FNif::HavokScale)) return;
	if (RaceFlags(Game, T.Mind ? T.Mind->Race : 0) & 0x400) return;
	FVector Away = T.Lead->GetComponentLocation() - From; Away.Z = 0;
	T.PushVel = Away.GetSafeNormal() * (Dist / Time) * GameXform::CM; T.PushFor = Time;
}

// Each tick of a living actor (Think): the knockback slide, and a knocked-down body's get-up (OpenSky ragdoll.md "Knockdown"):
// when the faster of its COM / spine bodies moves under 0.025 Havok m^2/s^2 (about 11 units/s; after 0.5 s down), or after
// fExplosionKnockStateExplodeDownTime s, it stands over its COM on the ground below, facing from the COM to its neck; the graph
// takes iGetUpType 1 + GetUpStart. ponytail: no water get-up (2), no 1 s fade from the ragdoll pose into the get-up clip.
// Returns true while it lies.
bool ADovahWorld::KnockTick(FPoser& P, float Dt)
{
	if (P.PushFor > 0 && P.Lead && !P.Rag)
	{
		const float S = FMath::Min(Dt, P.PushFor); P.PushFor -= Dt;
		FTransform X = P.Lead->GetComponentTransform(); FVector L = X.GetLocation() + P.PushVel * S;
		FHitResult G; if (GetWorld()->LineTraceSingleByChannel(G, L + FVector(0, 0, 150), L - FVector(0, 0, 300), ECC_WorldStatic)) L.Z = G.ImpactPoint.Z;
		X.SetLocation(L); for (USkinnedMeshComponent* K : P.Parts) K->SetWorldTransform(X);
	}
	if (P.DownFor < 0 || !P.Rag || P.bDead) return false;
	P.DownFor += Dt;
	float Fast = 0; FVector Com = FVector::ZeroVector, Neck = FVector::ZeroVector; float Low = FLT_MAX;
	for (USkeletalBodySetup* Bs : P.Rag->GetPhysicsAsset()->SkeletalBodySetups)
		if (FBodyInstance* Bi = P.Rag->GetBodyInstance(Bs->BoneName))
		{
			const FString N = Bs->BoneName.ToString(); const FVector At = Bi->GetUnrealWorldTransform().GetLocation(); Low = FMath::Min(Low, float(At.Z));
			if (N.Contains(TEXT("COM")) || N.Contains(TEXT("Spine"))) Fast = FMath::Max(Fast, float(Bi->GetUnrealWorldVelocity().Size() / GameXform::CM));
			if (N.Contains(TEXT("COM")) || Com.IsZero()) Com = At;
			if (N.Contains(TEXT("Neck"))) Neck = At;
		}
	if (!(P.DownFor > 0.5f && Fast < FMath::Sqrt(0.025f) * FNif::HavokScale) && P.DownFor < Gf(TEXT("fExplosionKnockStateExplodeDownTime"), 15)) return true;
	FTransform X = P.Lead->GetComponentTransform();
	FHitResult G; FCollisionQueryParams Q; Q.AddIgnoredComponent(P.Rag);
	X.SetLocation(FVector(Com.X, Com.Y, GetWorld()->LineTraceSingleByChannel(G, Com + FVector(0, 0, 100), Com - FVector(0, 0, 500 * GameXform::CM), ECC_WorldStatic, Q) ? G.ImpactPoint.Z : Low));
	if (!Neck.IsZero() && !(Neck - Com).IsNearlyZero()) X.SetRotation(FRotator(0, FMath::RadiansToDegrees(FMath::Atan2(Neck.Y - Com.Y, Neck.X - Com.X)) + 90.f, 0).Quaternion());   // the body faces game +y = UE -y
	for (USkinnedMeshComponent* K : P.Parts) { K->SetWorldTransform(X); if (K != P.Lead) K->SetLeaderPoseComponent(P.Lead); }
	if (P.Weapon && P.Weapon->GetAttachParent() == P.Rag) P.Weapon->AttachToComponent(P.Lead, FAttachmentTransformRules::SnapToTargetNotIncludingScale, P.Weapon->GetAttachSocketName());
	P.Rag->DestroyComponent(); P.Rag = nullptr; P.Lead->SetVisibility(true);
	if (P.Beh) { P.Beh->SetVar(P.Run, TEXT("iGetUpType"), 1); P.Beh->Event(P.Run, TEXT("GetUpStart")); }
	UE_LOG(LogDovahWorld, Display, TEXT("knockdown: %s gets up after %.1f s (COM speed %.1f units/s)"), P.Mind ? *P.Mind->Name : TEXT("-"), P.DownFor, Fast);
	P.DownFor = -1;
	return false;
}

uint32 ADovahWorld::FootstepsOf(const FActorLooks& L) const
{
	// The feet piece first (ARMA slot 37 = bit 7), then ANY worn / skin addon with a set (creature skins such as NakedHorseAA have no
	// feet slot), then DefaultFootstepSet (OpenSky footstep-sounds.md "Which sound"). Worn comes before skin in both passes.
	TArray<uint32> All = L.Worn; All.Add(L.Skin);
	const bool bAny = Knob(TEXT("DK_FOOTSTEP_ANY"), 1) != 0;                   // knob DK_FOOTSTEP_ANY=0: the old rule (feet slot only, no default set)
	for (int32 Pass = 0; Pass < (bAny ? 2 : 1); ++Pass)
		for (uint32 Armo : All)
		{
			FActorRec Ar; if (const FRecordInfo* R = Game.Records.Find(Armo)) GameFiles::ActorRec(*R, Ar);
			for (uint32 Aa : Ar.List) { FActorRec A; if (const FRecordInfo* R = Game.Records.Find(Aa)) GameFiles::ActorRec(*R, A); if (A.Footsteps && (Pass || (A.Slots & 0x80))) return A.Footsteps; }
		}
	static uint32 Default = ~0u;                                                    // by name (a mod may move it); ponytail: looked up once per run
	if (!bAny) return 0;
	if (Default == ~0u) { Default = 0; for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("FSTS") && It.Value.Edid == TEXT("DefaultFootstepSet")) { Default = It.Key; break; } }
	return Default;
}

uint32 ADovahWorld::Footstep(uint32 Fsts, int32 Group, const FString& Tag, const FVector& At, FString* Said)
{
	FActorRec Set; if (const FRecordInfo* R = Game.Records.Find(Fsts)) GameFiles::ActorRec(*R, Set);
	int32 From = 0; for (int32 g = 0; g < Group && g < Set.Counts.Num(); ++g) From += Set.Counts[g];
	const int32 To = FMath::Min(Set.List.Num(), From + (Set.Counts.IsValidIndex(Group) ? Set.Counts[Group] : 0));
	FActorRec Step; uint32 StepId = 0;
	for (int32 i = From; i < To && !StepId; ++i) { FActorRec F; if (const FRecordInfo* R = Game.Records.Find(Set.List[i])) GameFiles::ActorRec(*R, F); if (F.Tag == Tag) { Step = F; StepId = Set.List[i]; } }
	const uint32 Ltex = GroundTexAt(At);
	uint32 Mat = 0; if (const FRecordInfo* R = Game.Records.Find(Ltex)) Mat = GameFiles::GroundMaterial(*R);
	FActorRec Ip; if (const FRecordInfo* R = Game.Records.Find(Step.ImpactSet)) GameFiles::ActorRec(*R, Ip);
	uint32 Impact = 0;
	for (uint32 M = Mat, n = 0; M && !Impact && n < 8; ++n)                       // the material, else its parents (MATT PNAM)
	{
		for (const TPair<uint32, uint32>& P : Ip.Impacts) if (P.Key == M) Impact = P.Value;
		FActorRec Mr; if (const FRecordInfo* R = Game.Records.Find(M)) GameFiles::ActorRec(*R, Mr); M = Mr.Parent;
	}
	FActorRec Ic; if (const FRecordInfo* R = Game.Records.Find(Impact)) GameFiles::ActorRec(*R, Ic);
	if (Said) *Said = FString::Printf(TEXT("%s group %d -> %s; ground %s -> %s -> %s -> %s"), *Game.Records.FindRef(Fsts).Edid, Group, StepId ? *Game.Records.FindRef(StepId).Edid : TEXT("(no step)"),
		*Game.Records.FindRef(Ltex).Edid, *Game.Records.FindRef(Mat).Edid, *Game.Records.FindRef(Impact).Edid, *Game.Records.FindRef(Ic.Sound1).Edid);
	bool bLoop = false;
	if (Ic.Sound1) if (UAudioComponent* Ac = MakeSound(Ic.Sound1, At, bLoop)) { Ac->bAutoDestroy = true; Ac->SetWorldLocation(At); Ac->RegisterComponent(); Ac->Play(); }
	if (const FRecordInfo* Ir = Game.Records.Find(Impact); Ir && !Ir->Model.IsEmpty() && Sprays.Num() < 64 && Knob(TEXT("DK_STEP_DUST"), 1) != 0)   // the IPCT's model (dust) at the feet (OpenSky footstep-sounds.md); knob DK_STEP_DUST=0: off
	{
		const FString Dust = TEXT("meshes\\") + Ir->Model.ToLower().Replace(TEXT("/"), TEXT("\\"));   // as MeshPath (below)
		if (!FxOf.Contains(Dust)) StartModel(Dust);                               // first step: loads it (no dust until the model is in)
		FSpray Sp; Sp.Fx = MakeFx(Dust, FTransform(At)); Sp.Vel = FVector::ZeroVector; Sp.Left = 1.f;   // ponytail: 1 s, the IPCT DATA effect duration not read; the sprays tick (DovahPlayer) removes it
		if (Sp.Fx.Num()) Sprays.Add(MoveTemp(Sp));
	}
	return Ic.Sound1;
}

void ADovahWorld::BodyHit(UPrimitiveComponent* Me, AActor*, UPrimitiveComponent* What, FVector Impulse, const FHitResult& Hit)
{
	static TMap<FString, int32> Seen;                                              // each kind of hit logged a few times (with its push)
	const UStaticMeshComponent* Sm = Cast<UStaticMeshComponent>(What);
	FString Name = What ? What->GetName() : TEXT("nothing");
	if (Sm && Sm->GetStaticMesh()) Name += TEXT(" mesh ") + Sm->GetStaticMesh()->GetName();
	if (Hit.Item != INDEX_NONE && Cast<UInstancedStaticMeshComponent>(What)) Name += FString::Printf(TEXT(" copy %d"), Hit.Item);
	const FString Key = (Me ? Me->GetName() : FString()) + TEXT(" > ") + (Sm && Sm->GetStaticMesh() ? Sm->GetStaticMesh()->GetName() : Name);
	if (Seen.FindOrAdd(Key)++ < 3) UE_LOG(LogDovahWorld, Display, TEXT("physics hit: %s hits %s at %s, push %.0f"), Me ? *Me->GetName() : TEXT("-"), *Name, *Hit.ImpactPoint.ToCompactString(), Impulse.Size());
	if (Knob(TEXT("DK_CART_HITS"), 0) > 0 && Impulse.Size() >= Knob(TEXT("DK_CART_HITS"), 0))   // knob DK_CART_HITS=<push>: every cart-part hit at least that hard, with the part's node (flip check)
		for (const TPair<uint32, TArray<UPrimitiveComponent*>>& Cb : CartBodies)
			if (const int32 b = Cb.Value.IndexOfByKey(Me); b != INDEX_NONE)
			{
				const FRef* Cr = Game.Refs.Find(Cb.Key); const FRecordInfo* Rb = Cr ? Game.Records.Find(Cr->Base) : nullptr;
				const TSharedPtr<FNif> Ph = Rb ? PhysOf.FindRef(TEXT("meshes\\") + Rb->Model.ToLower().Replace(TEXT("/"), TEXT("\\"))) : nullptr;
				UE_LOG(LogDovahWorld, Display, TEXT("cart hit %.2f s: cart %08X part %s hits %s at %s, push %.0f, normal %s"), GetWorld()->GetTimeSeconds(), Cb.Key, Ph && Ph->Bodies.IsValidIndex(b) ? *Ph->Bodies[b].Node : TEXT("?"), *Name, *Hit.ImpactPoint.ToCompactString(), Impulse.Size(), *Hit.ImpactNormal.ToCompactString());
			}
}

// A placed copy of a model with moving Havok bodies (PhysOf): each body simulated with its own mass, damping, gravity factor,
// friction and restitution, joined as the model's joints say (hinge: turns about its axis only; limited hinge: within its
// angles; ball-and-socket: turns freely; ragdoll: twist + cone). Bodies ignore pawns (riders and the player sit inside carts).
// ponytail: Havok's own solver, motors, breakable joints and "max velocity" are not copied.
TArray<UPrimitiveComponent*> ADovahWorld::MakePhysics(const FString& Model, const FTransform& At)
{
	TArray<UPrimitiveComponent*> Out;
	const TSharedPtr<FNif>* Ph = PhysOf.Find(Model); const TArray<UStaticMesh*>* Bm = BodyMeshes.Find(Model);
	if (!Ph || !Bm) return Out;
	for (int32 b = 0; b < (*Ph)->Bodies.Num(); ++b)
	{
		const FNif::FBody& B = (*Ph)->Bodies[b];
		UStaticMesh* SM = Bm->IsValidIndex(b) ? (*Bm)[b] : nullptr;
		if (!SM || !SM->GetBodySetup() || B.Mass <= 0) { Out.Add(nullptr); continue; }
		UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(this);
		C->SetMobility(EComponentMobility::Movable); C->SetStaticMesh(SM);
		C->SetupAttachment(GetRootComponent()); C->SetAbsolute(true, true, true); C->SetWorldTransform(At);
		C->SetCollisionProfileName(TEXT("PhysicsActor"));
		C->SetCollisionResponseToChannel(ECC_Pawn, ECR_Ignore); C->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
		UPhysicalMaterial* Pm = NewObject<UPhysicalMaterial>(this); Pm->Friction = B.Friction; Pm->Restitution = B.Restitution; KeepAlive.Add(Pm);   // tried 2026-11-06: Havok's sqrt(a x b) contact rule (roots + Multiply): cart flipped sooner (16.6 s vs none)
		C->SetPhysMaterialOverride(Pm);
		C->SetLinearDamping(B.LinDamp); C->SetAngularDamping(B.AngDamp); C->SetEnableGravity(B.Gravity > 0);
		C->BodyInstance.bUseCCD = B.Quality >= 4 && B.Quality <= 6 && Knob(TEXT("DK_BODY_CCD"), 1) != 0;   // the file's Havok quality MOVING / CRITICAL / BULLET: checked along its whole move, so it cannot pass through thin ground (unproven: that these mean continuous in Havok; knob DK_BODY_CCD=0 off). Cart wheel sank through a road piece and was squeezed out (2026-11-08)
		C->RegisterComponent();
		float Heaviest = 0; for (const FNif::FBody& X : (*Ph)->Bodies) Heaviest = FMath::Max(Heaviest, X.Mass);
		C->SetMassOverrideInKg(NAME_None, B.Mass < Heaviest ? B.Mass * Knob(TEXT("DK_LIGHT_MASS"), 1) : B.Mass, true);   // knob DK_LIGHT_MASS: x mass of all but the heaviest body (cart test)
		C->SetNotifyRigidBodyCollision(true); C->OnComponentHit.AddDynamic(this, &ADovahWorld::BodyHit);
		C->BodyInstance.PositionSolverIterationCount = 16; C->BodyInstance.VelocitySolverIterationCount = 8;   // UE solver steps for jointed bodies (default 8 / 1)
		C->SetSimulatePhysics(true);
		KeepAlive.Add(C); Out.Add(C);
	}
	for (const FNif::FJoint& J : (*Ph)->Joints)
	{
		if (!Out.IsValidIndex(J.A) || !Out.IsValidIndex(J.B) || !Out[J.A] || !Out[J.B]) continue;
		UPhysicsConstraintComponent* K = NewObject<UPhysicsConstraintComponent>(this);
		K->SetupAttachment(GetRootComponent()); K->SetAbsolute(true, true, true);
		const FVector Pv = At.TransformPosition(FVector(J.Pivot.X, -J.Pivot.Y, J.Pivot.Z) * GameXform::CM);
		const FVector Ax = At.TransformVectorNoScale(FVector(J.Axis.X, -J.Axis.Y, J.Axis.Z)).GetSafeNormal();
		K->SetWorldLocationAndRotation(Pv, Ax.IsNearlyZero() ? At.GetRotation() : FRotationMatrix::MakeFromX(Ax).ToQuat());   // the constraint's X = its twist axis = the hinge axis
		K->SetLinearXLimit(LCM_Locked, 0); K->SetLinearYLimit(LCM_Locked, 0); K->SetLinearZLimit(LCM_Locked, 0);
		const bool bHinge = J.Kind == TEXT("bhkHingeConstraint") || J.Kind == TEXT("bhkLimitedHingeConstraint");
		const float Lim = FMath::RadiansToDegrees(FMath::Max(FMath::Abs(J.Min), FMath::Abs(J.Max)));   // ponytail: UE twist limits are even both ways (MQ101's FrontBar: -0.698 / +0.698, even)
		if (bHinge) { K->SetAngularSwing1Limit(ACM_Locked, 0); K->SetAngularSwing2Limit(ACM_Locked, 0); K->SetAngularTwistLimit(J.Kind == TEXT("bhkLimitedHingeConstraint") ? ACM_Limited : ACM_Free, Lim); }
		else if (J.Kind == TEXT("bhkRagdollConstraint")) { const float Cone = FMath::RadiansToDegrees(J.Cone); K->SetAngularSwing1Limit(ACM_Limited, Cone); K->SetAngularSwing2Limit(ACM_Limited, Cone); K->SetAngularTwistLimit(ACM_Limited, Lim); }
		else { K->SetAngularSwing1Limit(ACM_Free, 0); K->SetAngularSwing2Limit(ACM_Free, 0); K->SetAngularTwistLimit(ACM_Free, 0); }   // ball and socket; stiff spring (ponytail: held at its start distance by the locked pivot, its own length not used)
		if (J.Break > 0) { K->SetLinearBreakable(true, J.Break * Knob(TEXT("DK_BREAK_FORCE"), 1)); K->SetAngularBreakable(true, J.Break * Knob(TEXT("DK_BREAK_FORCE"), 1)); }   // bhkBreakableConstraint threshold as a UE break force (unit unchecked; knob DK_BREAK_FORCE scales it)
		K->RegisterComponent();
		K->ConstraintInstance.ProfileInstance.bEnableProjection = true; K->ConstraintInstance.ProfileInstance.bEnableMassConditioning = true; K->ConstraintInstance.ProfileInstance.bDisableCollision = true;   // joined parts never touch (UE default lets them: wheels pushed on their own frame)   // UE side of the conversion: its joint solver needs these for a 12000 kg frame on 150 kg wheels (Havok copes on its own)
		K->SetConstrainedComponents(Out[J.A], NAME_None, Out[J.B], NAME_None);
		KeepAlive.Add(K);
	}
	for (int32 i = 0; i < Out.Num(); ++i) for (int32 j = i + 1; j < Out.Num(); ++j)   // one object's bodies never touch each other (Havok: one system group); jointed pairs already don't
		if (Out[i] && Out[j] && !(*Ph)->Joints.ContainsByPredicate([&](const FNif::FJoint& J) { return (J.A == i && J.B == j) || (J.A == j && J.B == i); }))
		{
			UPhysicsConstraintComponent* K = NewObject<UPhysicsConstraintComponent>(this); K->SetupAttachment(GetRootComponent()); K->SetAbsolute(true, true, true);
			K->SetWorldLocation(Out[i]->GetComponentLocation());
			K->SetLinearXLimit(LCM_Free, 0); K->SetLinearYLimit(LCM_Free, 0); K->SetLinearZLimit(LCM_Free, 0);
			K->SetAngularSwing1Limit(ACM_Free, 0); K->SetAngularSwing2Limit(ACM_Free, 0); K->SetAngularTwistLimit(ACM_Free, 0);
			K->ConstraintInstance.ProfileInstance.bDisableCollision = true;
			K->RegisterComponent(); K->SetConstrainedComponents(Out[i], NAME_None, Out[j], NAME_None);
			KeepAlive.Add(K);
		}
	return Out;
}

TSharedPtr<ADovahWorld::FSkel> ADovahWorld::SkelFor(const FString& Nif)
{
	if (const TSharedPtr<FSkel>* Have = Skels.Find(Nif)) return *Have;
	TSharedPtr<FSkel>& Sk = Skels.Add(Nif);
	const FString Hkx = HkxOf.Contains(Nif) ? HkxOf[Nif] : Nif.LeftChop(4) + TEXT(".hkx");   // a graph's own rig when it names one (first person: skeletonfirst.hkx), else next to the .nif
	TArray<uint8> Bytes; FHavok H; FString E;
	TArray<FString> Bn; TArray<int16> Pa; TArray<FHkBone> Re;
	const int32* A = InArchive.Find(Hkx);
	if (!A || !Archives[*A].Read(Hkx, Bytes) || !H.Load(Bytes, E) || !H.Skeleton(Bn, Pa, Re, E))
	{
		UE_LOG(LogDovahWorld, Warning, TEXT("skeleton %s: not read (%s), actor bodies drawn still"), *Hkx, A ? *E : TEXT("not in any archive"));
		return Sk;
	}
	Sk = MakeShared<FSkel>(); Sk->Hkx = Hkx;
	const int32 C = Nif.Find(TEXT("\\character assets"));
	Sk->Kind = C >= 0 ? Nif.Left(C) : FPaths::GetPath(Nif);
	for (int32 b = 0; b < Bn.Num(); ++b)
	{
		Sk->Names.Add(FName(*Bn[b])); Sk->Rest.Add(Re[b]);
		const int32 P = b == 0 ? -1 : Pa[b] >= 0 && Pa[b] < b ? Pa[b] : 0;       // UE allows one root: other parentless bones hang on bone 0
		if (b > 0 && P == 0 && Pa[b] != 0) UE_LOG(LogDovahWorld, Display, TEXT("skeleton %s: bone %s has no parent (%d), hung on %s"), *Hkx, *Bn[b], Pa[b], *Bn[0]);
		Sk->Parents.Add(P);
		Sk->Model.Add(P == 0 && Pa[b] != 0 || P < 0 ? UeLocal(Re[b]) : UeLocal(Re[b]) * Sk->Model[P]);   // parentless: its rest is already model space
	}
	UE_LOG(LogDovahWorld, Display, TEXT("skeleton %s: %d bones"), *Hkx, Bn.Num());
	return Sk;
}

TSharedPtr<FHkBehavior> ADovahWorld::BehaviorFor(const FString& Project)
{
	if (const TSharedPtr<FHkBehavior>* Have = Behaviors.Find(Project)) return *Have;
	TSharedPtr<FHkBehavior>& B = Behaviors.Add(Project);
	if (Hk.Classes.IsEmpty() || Project.IsEmpty()) return B;
	TSharedPtr<FHkBehavior> N = MakeShared<FHkBehavior>(); FString E;
	const double T0 = FPlatformTime::Seconds();
	if (!N->Load(Project, [this](const FString& P, TArray<uint8>& Bytes) { const int32* A = InArchive.Find(P); return A && Archives[*A].Read(P, Bytes); }, Hk, E))
	{ UE_LOG(LogDovahWorld, Warning, TEXT("behavior %s: %s"), *Project, *E); return B; }
	TArray<FString> Notes; for (const TPair<FString, int32>& It : N->Notes) Notes.Add(FString::Printf(TEXT("%s x%d"), *It.Key, It.Value));
	UE_LOG(LogDovahWorld, Display, TEXT("behavior %s (%.1f s): %s"), *Project, FPlatformTime::Seconds() - T0, *FString::Join(Notes, TEXT("; ")));
	UE_LOG(LogDovahWorld, Display, TEXT("behavior %s events: %s"), *Project, *FString::Join(N->EventNames, TEXT(",")));
	UE_LOG(LogDovahWorld, Display, TEXT("behavior %s variables: %s"), *Project, *FString::Join(N->VarNames, TEXT(",")));
	N->NotesOf = [this](const FString& C) -> const TArray<TPair<float, FString>>* { const FHavok::FAnim* A = ClipFor(C); return A ? &A->Notes : nullptr; };   // clip annotations raised in the graph (HavokFile Visit)
	B = N;
	return B;
}

const FHavok::FAnim* ADovahWorld::ClipFor(const FString& Path)
{
	if (const TSharedPtr<FHavok::FAnim>* Have = Clips.Find(Path)) return Have->Get();
	TSharedPtr<FHavok::FAnim>& A = Clips.Add(Path);
	TArray<uint8> Bytes; FHavok H; FString E;
	const int32* Ar = InArchive.Find(Path);
	TSharedPtr<FHavok::FAnim> N = MakeShared<FHavok::FAnim>();
	if (Ar && Archives[*Ar].Read(Path, Bytes) && H.Load(Bytes, E) && H.Animation(*N, E, &Hk) && N->Frames.Num() > 0) A = N;
	if (A && A->bAdditive)                                                    // check: an additive clip should hold small changes (turn near none, move near zero)
	{
		float Deg = 0, Move = 0;
		for (const TArray<FHkBone>& Fr : A->Frames) for (const FHkBone& K : Fr) { Deg = FMath::Max(Deg, FMath::RadiansToDegrees(K.Q.GetAngle())); Move = FMath::Max(Move, K.T.Size()); }
		UE_LOG(LogDovahWorld, Display, TEXT("clip %s is additive: %d tracks, largest turn %.1f deg, largest move %.2f units"), *Path, A->Tracks, Deg, Move);
	}
	else if (!A) UE_LOG(LogDovahWorld, Warning, TEXT("clip %s: not read (%s)"), *Path, Ar ? *E : TEXT("not in any archive"));
	return A.Get();
}

static uint32 U32At(const uint8* P) { uint32 V; FMemory::Memcpy(&V, P, 4); return V; }
static FString MeshPath(const FString& M) { return TEXT("meshes\\") + M.ToLower().Replace(TEXT("/"), TEXT("\\")); }

// A FaceGen expression TRI (FRTRI003, OpenSky tri.md from PyFFI tri.xml): 64-byte header, base + modifier points, triangles,
// quads, UVs (+ UV faces), then named targets: name, scale, int16 x3 per base point (offset = value x scale, part frame).
static bool ReadTri(const TArray<uint8>& B, int32 Points, TArray<TPair<FName, TArray<FVector3f>>>& Out)
{
	auto I = [&](int64 o) { return o + 4 <= B.Num() ? int32(U32At(B.GetData() + o)) : -1; };
	if (B.Num() < 64 || FMemory::Memcmp(B.GetData(), "FRTRI003", 8) || I(8) != Points) return false;
	const int32 Tc = I(12), Qc = I(16), Uv = I(28), HasUv = I(32), Mc = I(36), Mv = I(44);
	if (Tc < 0 || Qc < 0 || Uv < 0 || Mc < 0 || Mv < 0 || (HasUv != 0 && HasUv != 1)) return false;
	int64 o = 64 + int64(Points + Mv) * 12 + int64(Tc) * 12 + int64(Qc) * 16 + int64(Uv) * 8 + (HasUv ? int64(Tc) * 12 + int64(Qc) * 16 : 0);
	for (int32 m = 0; m < Mc; ++m)
	{
		const int32 Len = I(o); o += 4;
		if (Len <= 1 || o + Len + 4 + int64(Points) * 6 > B.Num()) break;
		const FName N(FString(Len - 1, (const ANSICHAR*)B.GetData() + o)); o += Len;
		float Sc; FMemory::Memcpy(&Sc, B.GetData() + o, 4); o += 4;
		TArray<FVector3f>& D = Out.Emplace_GetRef(N, TArray<FVector3f>()).Value; D.SetNumUninitialized(Points);
		for (int32 v = 0; v < Points; ++v, o += 6) { int16 C[3]; FMemory::Memcpy(C, B.GetData() + o, 6); D[v] = FVector3f(C[0], C[1], C[2]) * Sc; }
	}
	return Out.Num() > 0;
}

// An actor model's skinned parts as a UE skeletal mesh. Bones: the race skeleton's, in its order (so bone i = Havok track i),
// then any bone of the parts that the skeleton lacks (hung on the root). Each bone's bind spot = the part's own bone node
// (the pose its points are stored in), else the skeleton's rest. Logs how far the parts' bind pose is from the rest.
USkeletalMesh* ADovahWorld::MakeSkin(const FModel& M, const FSkel& Sk)
{
	auto Use = [](const FNifShape& S) { return S.Anim == -1 && S.Bones.Num() > 0 && S.SkinBone.Num() == S.Pos.Num() * 4; };
	if (!M.Nif.Shapes.ContainsByPredicate(Use)) return nullptr;
	if (ExprTri.IsEmpty())                                                     // HDPT editor id / model -> its expression TRI: the NAM0 1 "Tri" file of its NAM0 + NAM1 pairs (proven: xEdit wbDefinitionsTES5.pas HDPT Parts)
	{
		ExprTri.Add(FString(), FString());                                     // read once (also with no HDPT at all)
		for (const TPair<uint32, FRecordInfo>& R : Game.Records)
		{
			if (R.Value.Sig != TEXT("HDPT")) continue;
			uint32 Kind = ~0u; FString Tri;
			GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { if (S == TEXT("NAM0") && L >= 4) Kind = U32At(P); else if (S == TEXT("NAM1") && Kind == 1 && L > 1) Tri = MeshPath(FString(L - 1, (const ANSICHAR*)P)); });
			if (Tri.IsEmpty()) continue;
			ExprTri.Add(R.Value.Edid.ToLower(), Tri); if (!R.Value.Model.IsEmpty()) ExprTri.Add(MeshPath(R.Value.Model), Tri);
		}
	}
	int32 Morphs = 0;
	TArray<FName> Names = Sk.Names; TArray<int32> Parents = Sk.Parents; TArray<FTransform> Model = Sk.Model;
	TMap<FName, int32> Index; for (int32 b = 0; b < Names.Num(); ++b) Index.Add(Names[b], b);
	TSet<int32> Bound;
	float WorstT = 0, WorstDeg = 0; FName WorstT_Bone, WorstDeg_Bone;
	TArray<FString> Lacks;
	for (const FNifShape& S : M.Nif.Shapes)
		for (int32 b = 0; Use(S) && b < S.Bones.Num(); ++b)
		{
			const FName N(*S.Bones[b]);
			const FTransform At = UeXf(S.BoneAt[b]);
			int32* I = Index.Find(N);
			if (!I) { Lacks.AddUnique(S.Bones[b]); Index.Add(N, Names.Num()); Names.Add(N); Parents.Add(0); Model.Add(At); continue; }
			if (Bound.Contains(*I) || *I >= Sk.Names.Num()) continue;   // a bone not in the skeleton, met again in another part: added already (crashed here: index past the skeleton)
			Bound.Add(*I);
			const float Dt = FVector::Dist(At.GetLocation(), Sk.Model[*I].GetLocation()) / GameXform::CM;
			const float Dd = FMath::RadiansToDegrees(At.GetRotation().AngularDistance(Sk.Model[*I].GetRotation()));
			if (Dt > WorstT) { WorstT = Dt; WorstT_Bone = N; }
			if (Dd > WorstDeg) { WorstDeg = Dd; WorstDeg_Bone = N; }
			Model[*I] = At;
		}
	FReferenceSkeleton Ref;
	{
		FReferenceSkeletonModifier Mod(Ref, nullptr);
		for (int32 b = 0; b < Names.Num(); ++b)
			Mod.Add(FMeshBoneInfo(Names[b], Names[b].ToString(), Parents[b]), Parents[b] < 0 ? Model[b] : Model[b].GetRelativeTransform(Model[Parents[b]]));
	}
	FMeshDescription MD;
	FSkeletalMeshAttributes Attr(MD); Attr.Register();
	FSkinWeightsVertexAttributesRef SW = Attr.GetVertexSkinWeights();
	TArray<UMaterialInterface*> Mats; TArray<FName> SlotNames;
	FillMesh(M, MD, Mats, SlotNames, Use, [&](const FNifShape& S, const TArray<FVertexID>& Verts)
	{
		TArray<FBoneIndexType> Map; for (const FString& B : S.Bones) Map.Add(FBoneIndexType(Index[FName(*B)]));
		for (int32 v = 0; v < Verts.Num(); ++v)
		{
			FBoneIndexType Bi[4]; float W[4]; int32 n = 0;
			for (int32 k = 0; k < 4; ++k) if (S.SkinWeight[v * 4 + k] > 0) { Bi[n] = Map[S.SkinBone[v * 4 + k]]; W[n++] = S.SkinWeight[v * 4 + k]; }
			if (!n) { Bi[0] = 0; W[0] = 1; n = 1; }                                  // unweighted points (placed by their node): on the root
			SW.Set(Verts[v], UE::AnimationCore::FBoneWeights::Create(Bi, W, n));
		}
		// Face morphs (OpenSky tri.md "How a face finds its TRI"): a baked FaceGen head's shape is named after its HDPT, an assembled
		// part is matched by its model; the TRI must have the shape's point count. Targets become UE morph targets (FaceTick drives them).
		const FString* Tri = Knob(TEXT("DK_FACE"), 1) == 0 ? nullptr : ExprTri.Find(S.Name.ToLower()); if (!Tri && Knob(TEXT("DK_FACE"), 1) != 0) Tri = ExprTri.Find(M.Model);   // knob DK_FACE=0: no face morphs
		TArray<uint8> Tb; TArray<TPair<FName, TArray<FVector3f>>> Ts; const int32* Ta = Tri ? InArchive.Find(*Tri) : nullptr;
		if (Ta && Archives[*Ta].Read(*Tri, Tb) && ReadTri(Tb, Verts.Num(), Ts))   // ponytail: offsets taken in model space (the shape's own node turn not applied; FaceGen shapes sit at the origin)
			for (const TPair<FName, TArray<FVector3f>>& T : Ts)
			{
				if (!Attr.GetMorphTargetNames().Contains(T.Key)) Attr.RegisterMorphTargetAttribute(T.Key, false);
				TVertexAttributesRef<FVector3f> D = Attr.GetVertexMorphPositionDelta(T.Key);
				for (int32 v = 0; v < Verts.Num(); ++v) D[Verts[v]] = FVector3f(T.Value[v].X, -T.Value[v].Y, T.Value[v].Z) * GameXform::CM;
				++Morphs;
			}
	});
	if (Mats.IsEmpty()) return nullptr;
	const FName Clean(*(FPaths::GetBaseFilename(M.Model.Left(M.Model.Find(TEXT("|")) >= 0 ? M.Model.Find(TEXT("|")) : M.Model.Len())) + TEXT("_skin")));
	USkeletalMesh* SK = NewObject<USkeletalMesh>(this, MakeUniqueObjectName(this, USkeletalMesh::StaticClass(), Clean), RF_Transient);
	USkeleton* Skel = NewObject<USkeleton>(this, MakeUniqueObjectName(this, USkeleton::StaticClass(), Clean), RF_Transient);
	{
		FScopedSkeletalMeshPostEditChange Change(SK);
		SK->PreEditChange(nullptr);
		SK->SetRefSkeleton(Ref);
		SK->CalculateInvRefMatrices();
		SK->GetImportedModel()->LODModels.Add(new FSkeletalMeshLODModel);
		FSkeletalMeshLODInfo& LOD = SK->AddLODInfo();
		LOD.ReductionSettings.NumOfTrianglesPercentage = 1.0f; LOD.ReductionSettings.MaxNumOfTriangles = MAX_uint32; LOD.ReductionSettings.MaxNumOfTrianglesPercentage = MAX_uint32;
		LOD.ReductionSettings.NumOfVertPercentage = 1.0f; LOD.ReductionSettings.MaxNumOfVerts = MAX_uint32; LOD.ReductionSettings.MaxNumOfVertsPercentage = MAX_uint32;
		LOD.ReductionSettings.MaxDeviationPercentage = 0.0f;
		LOD.BuildSettings.bRecomputeNormals = LOD.BuildSettings.bRecomputeTangents = false;   // keep the model's own normals: rebuilt ones left dark triangles on every actor (cow, chicken: seen; the file's normals check sound)
		SK->CreateMeshDescription(0, MoveTemp(MD));
		SK->CommitMeshDescription(0);
		TArray<FSkeletalMaterial> SM;
		for (int32 i = 0; i < Mats.Num(); ++i) SM.Add(FSkeletalMaterial(Mats[i], SlotNames[i]));
		SK->SetMaterials(SM);
	}
	SK->SetSkeleton(Skel);
	Skel->MergeAllBonesToBoneTree(SK);
	FSkinnedAssetCompilingManager::Get().FinishCompilation({SK});
	int32 Tris = 0, Against = 0, Zero = 0;                                                // check: triangles facing against their points' normals (a sound mesh: ~none)
	for (const FNifShape& S : M.Nif.Shapes)
	{
		if (!Use(S) || S.Normal.Num() != S.Pos.Num()) continue;
		for (const FVector3f& N : S.Normal) if (!N.IsNormalized()) ++Zero;
		for (int32 t = 0; t + 2 < S.Index.Num(); t += 3, ++Tris)
		{
			const FVector3f& A = S.Pos[S.Index[t]]; const FVector3f F = FVector3f::CrossProduct(S.Pos[S.Index[t + 1]] - A, S.Pos[S.Index[t + 2]] - A);
			if (FVector3f::DotProduct(F, S.Normal[S.Index[t]] + S.Normal[S.Index[t + 1]] + S.Normal[S.Index[t + 2]]) < 0) ++Against;
		}
	}
	UE_LOG(LogDovahWorld, Display, TEXT("skin %s: %d bones bound, %d not in the skeleton%s%s; bind vs skeleton rest: max %.2f units (%s), max %.2f deg (%s); %d of %d triangles face against their normals, %d zero-length normals; %d face morphs read, %d built"), *M.Model, Bound.Num(), Lacks.Num(),
		Lacks.Num() ? TEXT(": ") : TEXT(""), *FString::Join(Lacks, TEXT(", ")), WorstT, *WorstT_Bone.ToString(), WorstDeg, *WorstDeg_Bone.ToString(), Against, Tris, Zero, Morphs, SK->GetMorphTargets().Num());
	return SK;
}

// The parts Use() picks, into MD (attributes already registered): points, triangles, one material slot per part.
// OnPoints(shape, its vertex IDs): skeletal meshes add the skin weights there.
TSharedPtr<ADovahWorld::FPoser> ADovahWorld::MakeBody(const FCell::FActorDraw& A, const FIntPoint& Key, TArray<USceneComponent*>& Parts)
{
	TArray<USkeletalMesh*> Skin;
	for (const FString& M : A.Models) if (USkeletalMesh* SK = Skins.FindRef(M)) Skin.Add(SK);
	if (Skin.IsEmpty()) return nullptr;
	TSharedPtr<FPoser> P = MakeShared<FPoser>();
	P->Sk = Skels.FindRef(A.Skeleton); P->Cell = Key; P->Phase = Posers.Num() * 0.37f; P->Footsteps = A.Footsteps; P->Ref = A.Ref; P->Armor = A.Armor;
	for (USkeletalMesh* SK : Skin)                                             // the first part leads (every part has all skeleton bones)
	{
		const bool bFace = P->Lead && !P->Face && SK->GetMorphTargets().Num() > 0;   // the face: a poseable follower too (UE's skeletal follower clears its morph weights each tick unless its leader is skeletal)
		const bool bLoose = P->Lead && !bFace && P->Sk && SK->GetRefSkeleton().GetNum() > P->Sk->Names.Num();   // bones not in the skeleton: a leader-pose follower holds them still at the root (the straps hung in the air)
		USkinnedMeshComponent* K = P->Lead && !bFace && !bLoose ? (USkinnedMeshComponent*)NewObject<USkeletalMeshComponent>(this, MakeUniqueObjectName(this, USkeletalMeshComponent::StaticClass(), SK->GetFName()))
			: (USkinnedMeshComponent*)NewObject<UPoseableMeshComponent>(this, MakeUniqueObjectName(this, UPoseableMeshComponent::StaticClass(), SK->GetFName()));
		K->SetMobility(EComponentMobility::Movable);
		K->SetSkinnedAssetAndUpdate(SK);
		K->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		K->SetupAttachment(GetRootComponent());
		K->SetAbsolute(true, true, true);
		K->SetWorldTransform(A.T);
		// Culling bounds from the posed bones: the race's ragdoll bodies (its own Havok shapes) on the lead, the other parts
		// use the lead's. Without it UE culls each part by its rest-pose box at the root: MQ101's cart riders sit 1.5-3.4 m
		// from their root (the seat idle's offset), so heads and bodies were culled while in view. ponytail: the lead's own
		// bounds use the physics asset only in editor builds (UE's CalcBounds); a packaged build needs it set another way.
		if (!P->Lead && P->Sk) K->SetPhysicsAsset(RagdollAsset(*P->Sk, FString()));
		if (bLoose) P->Loose.Add(Cast<UPoseableMeshComponent>(K));                // posed by copy in the pose loop
		else if (P->Lead) { K->bUseBoundsFromLeaderPoseComponent = true; K->SetLeaderPoseComponent(P->Lead); }   // UE recomputes a follower's box only when it moves: the pose loop refreshes it
		K->RegisterComponent();
		Parts.Add(K); P->Parts.Add(K);
		if (!P->Lead) P->Lead = Cast<UPoseableMeshComponent>(K);
		else if (bFace) P->Face = K;
	}
	if (A.Ref)                                                                 // an NPC: a capsule the player bumps into (moved with the body in the pose loop)
	{
		P->Body = NewObject<UCapsuleComponent>(this); KeepAlive.Add(P->Body);
		float Rad = 34.f, Half = 88.f;
		if (Knob(TEXT("DK_NPC_BBX"), 1) != 0 && !A.Skeleton.IsEmpty())           // capsule from the skeleton's root BSBound "BBX": r = (hx + hy) / 2, half height hz, x scale (OpenSky character-shapes.md; same rule as the player's, DovahPlayer). Knob DK_NPC_BBX=0 = fixed 34 x 88 cm
		{
			static TMap<FString, FVector3f> GBbx;                                // per skeleton, read once; zero = no BBX
			FVector3f* H = GBbx.Find(A.Skeleton);
			if (!H)
			{
				TArray<uint8> B; FNif N; FString E; FVector3f V = FVector3f::ZeroVector;
				if (const int32* Ai = InArchive.Find(A.Skeleton); Ai && Archives[*Ai].Read(A.Skeleton, B) && N.Parse(B, E) && N.BoundName == TEXT("BBX")) V = N.BoundHalf;
				H = &GBbx.Add(A.Skeleton, V);
			}
			if (H->Z > 0 && H->Z >= FMath::Max(H->X, H->Y))                    // ponytail: upright bodies only; long bodies (horse, 3 capsules) keep the fixed capsule (CART: horse vs cart)
			{ const float S = A.T.GetScale3D().X * GameXform::CM; Rad = (H->X + H->Y) / 2 * S; Half = FMath::Max(H->Z * S, Rad); }
		}
		P->Body->InitCapsuleSize(Rad, Half); P->Body->SetCollisionProfileName(TEXT("Pawn")); P->Body->SetCanEverAffectNavigation(false);
		P->Body->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Ignore); P->Body->SetCollisionResponseToChannel(ECC_Visibility, ECR_Ignore); P->Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);   // ground / sight / camera traces pass through: it only stops bodies
		P->Body->SetupAttachment(GetRootComponent()); P->Body->SetAbsolute(true, true, true); P->Body->SetWorldLocation(A.T.GetLocation() + FVector(0, 0, Half)); P->Body->RegisterComponent();
		Parts.Add(P->Body);
	}
	if (P->Sk)                                                                 // stand in the skeleton's rest pose (part files store their bones each their own way)
	{
		for (int32 b = 0; b < P->Sk->Names.Num() && b < P->Lead->BoneSpaceTransforms.Num(); ++b)
			P->Lead->BoneSpaceTransforms[b] = P->Sk->Parents[b] < 0 ? P->Sk->Model[b] : P->Sk->Model[b].GetRelativeTransform(P->Sk->Model[P->Sk->Parents[b]]);
		P->Lead->MarkRefreshTransformDirty();
	}
	if (P->Sk && (P->Beh = BehaviorFor(A.Behavior))) { P->Beh->Start(P->Run, Posers.Num() * 7919 + Key.X); P->Mo = AnimData.Projects.Find(FPaths::GetBaseFilename(A.Behavior).ToLower()); }
	return P;
}

const FPackage* ADovahWorld::TreeOf(const FPackage& P) const
{
	const FPackage* K = &P;
	for (int32 i = 0; i < 8 && K && K->Tree.IsEmpty(); ++i) K = Game.Packages.Find(K->Template);
	return K && K->Tree.Num() ? K : nullptr;
}

const FPackage::FInput* ADovahWorld::InputOf(const FPackage& P, int8 Index) const   // the package's own value, else its templates'
{
	const FPackage* K = &P;
	for (int32 d = 0; d < 8 && K; ++d, K = Game.Packages.Find(K->Template))
		for (int32 i = 0; i < K->Index.Num() && i < K->Inputs.Num(); ++i) if (K->Index[i] == Index) return &K->Inputs[i];
	return nullptr;
}

static float InputNumber(const FPackage::FInput* I)
{
	if (!I || I->Value.IsEmpty()) return 0;
	if (I->Type == TEXT("Float") && I->Value.Num() >= 4) { float F; FMemory::Memcpy(&F, I->Value.GetData(), 4); return F; }
	if (I->Value.Num() >= 4) { int32 V; FMemory::Memcpy(&V, I->Value.GetData(), 4); return float(V); }
	return I->Value[0];
}
float PackInputNumber(const FPackage::FInput* I) { return InputNumber(I); }   // for Procedures.cpp (DovahWorldParts.h)

// The NPC fight state the condition functions read (IsBlocking, IsAttacking, GetAttackState, IsLastHostileActor) and the
// NPC block phase (Think, NpcBlockCut). Keyed by the placed ref, kept in this file (no header change).
struct FNpcFight { float LastWait = 0, LastCast = -1, BlockIn = -1, BlockFor = 0; double SwingAt = -1e9; bool bBlocking = false; };
static TMap<uint32, FNpcFight> GNpcFight;
static uint32 GLastHostile = 0;                                                  // the last actor whose blow landed on the player

static uint32 NpcWeapon(const FGameData& G, uint32 Npc)                           // a melee NPC's weapon: its first WEAP item (Provoke's pick for an NPC without a bow, DovahPlayer.cpp)
{
	FActorRec N; if (const FRecordInfo* R = G.Records.Find(Npc)) GameFiles::ActorRec(*R, N);
	for (const TPair<uint32, int32>& It : N.Items) if (const FRecordInfo* Ri = G.Records.Find(It.Key); Ri && Ri->Sig == TEXT("WEAP")) return It.Key;
	return 0;
}

// Combat style (OpenSky combat-behavior.md "Combat style"): NPC_ ZNAM (file-relative, its TPLT chain when missing) ->
// CSTY CSGD floats in xEdit's order (wbDefinitionsTES5.pas CSTY: 0 Offensive, 1 Defensive, 2 Group Offensive, 3 Equipment Score
// Melee, 4 Magic, ...). A missing, not finite or not positive member = 0.5, the neutral value; no style = the settings unchanged.
// The scalings are OpenSky's (monotonic, clamped, unchanged at 0.5). Knob DK_CSTY=0: no style read.
struct FCombatStyle
{
	float Off = 0.5f, Def = 0.5f, Melee = 0.5f, Magic = 0.5f;
	float Wait() const { return FMath::Clamp(0.5f / Off, 0.5f, 2.f); }                       // attack interval and block time: base x 0.5 / offensive
	float Block(float Base) const { return FMath::Clamp(Base * Def / 0.5f, 0.f, 0.9f); }     // block chance: base x defensive / 0.5
	float CastIn() const { return FMath::Clamp(0.5f * 2.f * Magic / (Magic + Melee), 0.f, 0.9f); }   // in weapon reach (base 0.5)
	float CastOut() const { return FMath::Clamp(2.f * Magic / (Magic + Melee), 0.f, 1.f); }          // out of reach (base 1), once per approach
};
static FCombatStyle CombatStyleOf(const FGameData& G, uint32 Npc)
{
	static TMap<uint32, FCombatStyle> Got; if (const FCombatStyle* S = Got.Find(Npc)) return *S;
	FCombatStyle S; uint32 Cs = 0;
	static const bool bOn = Knob(TEXT("DK_CSTY"), 1) != 0;
	for (uint32 Id = Npc, n = 0; bOn && Id && !Cs && n < 8; ++n)
	{
		const FRecordInfo* R = G.Records.Find(Id); if (!R || R->Sig != TEXT("NPC_")) break;
		uint32 Tpl = 0;
		GameFiles::ForSub(R->Raw, [&](const FString& Sig, const uint8* P, int32 L) { if (L < 4) return; if (Sig == TEXT("ZNAM")) Cs = G.Global(R->Plugin, U32At(P)); else if (Sig == TEXT("TPLT")) Tpl = U32At(P); });   // ZNAM not made load-order by the reader (GameFiles IdsAt); TPLT is
		Id = Tpl;   // ponytail: the template's style taken whether or not its AI Data template flag is set
	}
	if (const FRecordInfo* C = Cs ? G.Records.Find(Cs) : nullptr; C && C->Sig == TEXT("CSTY"))
		GameFiles::ForSub(C->Raw, [&](const FString& Sig, const uint8* P, int32 L)
		{
			if (Sig != TEXT("CSGD")) return;
			auto F = [&](int32 i, float& Out) { if (L >= 4 * (i + 1)) { float V; FMemory::Memcpy(&V, P + 4 * i, 4); if (FMath::IsFinite(V) && V > 0) Out = V; } };
			F(0, S.Off); F(1, S.Def); F(3, S.Melee); F(4, S.Magic);
		});
	return Got.Add(Npc, S);
}
static TMap<uint32, int8> GCastApproach;                                          // per ref: this approach's out-of-reach cast roll (1 cast, 2 close in; none = not rolled)
static TMap<uint32, int32> GCombo;                                                // per ref: swings in the running one-hand combo
// NPC spell cost = SPIT cost x (1 - fMagicCasterSkillCostMult x (skill x fMagicCasterSkillCostBase 0.005) ^ fMagicSkillCostScale),
// skill = the NPC_ DNAM value of the first effect's school (OpenSky spellcasting.md: its reading of the names; defaults 1 / 0.65 unproven).
// The spell is rewritten with its NPC cost, so the pick, the charge and the concentration drain all use it. Knob DK_NPC_COST=0: SPIT cost.
static void NpcCost(const FGameData& G, uint32 Npc, FSpell& F, const FVector3f& Gm)   // Gm = the three GMSTs above
{
	if (Knob(TEXT("DK_NPC_COST"), 1) == 0 || F.Effects.IsEmpty()) return;
	static TMap<uint32, TArray<uint8>> SkillsOf;                                   // NPC_ -> DNAM skill values (read once)
	TArray<uint8>* Sv = SkillsOf.Find(Npc);
	if (!Sv) { FActorRec Nr; if (const FRecordInfo* R = G.Records.Find(Npc)) GameFiles::ActorRec(*R, Nr); Sv = &SkillsOf.Add(Npc, Nr.Skills); }
	FMagicEffect Fx; const FRecordInfo* Mr = G.Records.Find(F.Effects[0].Mgef);
	const int32 k = Mr && GameFiles::MagicEffect(*Mr, Fx) ? Fx.Skill - 6 : -1;     // actor values 6.. = the 18 skills (as the player's SpellCost)
	const float Skill = k >= 0 && k < 18 && Sv->IsValidIndex(k) ? (*Sv)[k] : 0;
	F.Cost = uint32(FMath::Max(0.f, F.Cost * (1.f - Gm.X * FMath::Pow(FMath::Clamp(Skill * Gm.Y, 0.f, 1.f), Gm.Z))));
}

// A blow on a blocking NPC (OpenSky combat-behavior.md "Blocking": the same formula as the player's block, BlockCut in DovahPlayer.cpp):
// in front of it (60 degrees each side), fBlockWeaponBase + fBlockWeaponScaling x the attacker's weapon damage x (1 + Block x
// fBlockSkillMult / 100) / 100, x fBlockPowerAttackMult on a power blow, at most fBlockMax; the blocked hit costs it fStaminaBlockBase +
// fStaminaBlockDmgMult x the hit (as the player's). Returns what is left of the hit (1 = not blocking). ponytail: no shields on NPCs.
float ADovahWorld::NpcBlockCut(FPoser& T, const FVector& From, float WeaponDamage, bool bPower, float Hit)
{
	const FNpcFight* F = T.Ref ? GNpcFight.Find(T.Ref) : nullptr;
	if (!F || !F->bBlocking || !T.Lead || !T.Mind || T.bDead) return 1.f;
	const FVector Ahead = T.Lead->GetComponentRotation().RotateVector(FVector(0, -1, 0));   // the body faces UE -y (as the HitFrame check)
	if (FVector::DotProduct(Ahead.GetSafeNormal2D(), (From - T.Lead->GetComponentLocation()).GetSafeNormal2D()) < 0.5f) return 1.f;
	float Skill = 0;
	if (Quests) { FPapVal Ret; float W = 0; if (Quests->Native(TEXT("actor.getactorvalue"), FPapObj{T.Ref, -1}, {FPapVal::Of(FString(TEXT("Block")))}, Ret, W)) Skill = Ret.AsFloat(); }
	const float Mult = 1.f + Skill * BlockSkillMult / 100.f;
	const float Cut = FMath::Min(BlockMax, (BlockWeaponBase + BlockWeaponScaling * WeaponDamage * Mult / 100.f) * (bPower ? BlockPowerMult : 1.f));
	if (Hit > 0) { T.Mind->Stamina = FMath::Max(0.f, T.Mind->Stamina - Gf(TEXT("fStaminaBlockBase"), 0) - Gf(TEXT("fStaminaBlockDmgMult"), 0.25f) * Hit); T.Mind->SinceStamina = 0; }   // NPC block stamina
	UE_LOG(LogDovahWorld, Display, TEXT("AI %s blocks the player's blow (%.0f%% off, stamina %.0f)"), *T.Mind->Name, Cut * 100.f, T.Mind->Stamina);
	return 1.f - Cut;
}

float ADovahWorld::Ask(const FCondition& C, const FMind& M, const FPackage* P, bool& bKnown) const
{
	bKnown = false;
	if (C.Op & 16) return 0;                                                       // swap subject and target (OpenSky conditions.md): no target kept yet: not run
	if (C.RunOn == Pk::RunCombatTarget)                                            // combat target (OpenSky conditions.md): a hostile actor fights the player; the player the nearest hostile living actor
	{
		uint32 T = 0;
		if (M.Ref != PlayerRef) T = M.bHostile ? PlayerRef : 0u;
		else { float Best = FLT_MAX; for (const TSharedPtr<FPoser>& X : Posers) if (X->Mind && X->Mind->bHostile && !DeadRefs.Contains(X->Mind->Ref)) if (const float D = FVector3f::DistSquared(X->Mind->Pos, M.Pos); D < Best) { Best = D; T = X->Mind->Ref; } }
		if (!T) return 0;
		FCondition D = C; D.RunOn = Pk::RunReference; D.Ref = T;
		return Ask(D, M, P, bKnown);
	}
	if (C.RunOn != Pk::RunSubject && C.RunOn != Pk::RunReference) return 0;
	bKnown = true;
	const uint32 Sub = C.RunOn == Pk::RunReference ? C.Ref : M.Ref;
	const FRef* Who = Game.Refs.Find(Sub);
	const FMind* WhoMind = nullptr;
	for (const TSharedPtr<FPoser>& X : Posers) if (X->Mind && X->Mind->Ref == (Who ? Who->Form : 0)) WhoMind = X->Mind.Get();
	const FPoser* WhoP = Sub == PlayerRef ? PlayerBody.Get() : nullptr;           // its body (speech, knockdown, water)
	if (!WhoP) for (const TSharedPtr<FPoser>& X : Posers) if (X->Ref == Sub) { WhoP = X.Get(); break; }
	FActorRec Npc; if (const FRecordInfo* R = Game.Records.Find(C.RunOn == Pk::RunReference ? (Who ? Who->Base : 0) : M.Npc)) GameFiles::ActorRec(*R, Npc);
	switch (C.Func)
	{
	case Pk::GetIsID: return (C.RunOn == Pk::RunReference ? (Who ? Who->Base : 0) : M.Npc) == C.P1;
	case Pk::GetDestroyed: return 0;
	case Pk::IsInScene: return ScenePacks.Contains(Sub) ? 1.f : 0.f;               // in a running scene: the scene's package holds it
	case Pk::GetDisabled: return Who && !GameFiles::StartsOn(Game, *Who) ? 1 : 0;   // off at a new game (no scripts enable or disable yet)
	case Pk::GetStage: case Pk::GetStageDone: case Pk::GetQuestCompleted: case Pk::GetGlobalValue:   // quests and globals run live (FQuestRun); none started: a new game, nothing has run
		if (Quests) return Quests->Ask(C, M.Ref, 0, bKnown);
		return 0;
	case Pk::IsScenePlaying: return ScenePlaying(C.P1) ? 1.f : 0.f;
	case Pk::IsRaining: case Pk::IsSnowing: return 0;        // unchecked: not wired to the live weather yet (clear)
	case Pk::GetCurrentTime: return float(Hour);
	case Pk::IsInInterior: if (M.Ref == PlayerRef && C.RunOn == Pk::RunSubject) return PlayerIn != 0; return WhoMind ? WhoMind->Cell != 0 : (Who && Game.Records.Contains(Who->Cell) && !Game.Records[Who->Cell].World);
	case Pk::HasLinkedRef: if (Who) for (const TPair<uint32, uint32>& L : Who->Links) if (L.Key == C.P1) return 1; return 0;
	case Pk::GetInFaction: case Pk::GetFactionRank:
		for (const TPair<uint32, int8>& F : Npc.Factions) if (F.Key == C.P1) return C.Func == Pk::GetInFaction ? 1.f : F.Value;
		return C.Func == Pk::GetInFaction ? 0.f : -1.f;      // UESP: rank -1 when not in it
	case Pk::GetNumericPackageData: return P ? InputNumber(InputOf(*P, int8(C.P1))) : 0;
	case Pk::GetDistance:
	{
		const FRef* To = Game.Refs.Find(C.P1);
		ACharacter* Pawn = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
		if (!To || !Pawn || !(Who && Who->Form == 0x14)) break;  // only the player's distance to a ref
		const FVector L = Pawn->GetActorLocation() / GameXform::CM;
		return FVector3f::Dist(FVector3f(L.X, -L.Y, L.Z), FVector3f(To->Pos[0], To->Pos[1], To->Pos[2]));
	}
	case Pk::GetSitting: return WhoMind ? float(WhoMind->Sitting) : 0.f;           // 0 standing, 2 getting ready, 3 sitting, 4 getting up (CK wiki GetSitting; 1 "loading": not kept)
	case Pk::IsCurrentFurnitureRef: return WhoMind && WhoMind->Sitting && WhoMind->Spot == C.P1 ? 1.f : 0.f;
	case Pk::IsFurnitureAnimType: return WhoMind && WhoMind->Sitting && WhoMind->SeatType == C.RawP1 ? 1.f : 0.f;   // the seat marker's type 1 sit, 2 lay, 4 lean (proven: xEdit wbFurnitureAnimEnum)
	case Pk::IsFurnitureEntryType: return WhoMind && WhoMind->Sitting && (uint32(WhoMind->Entry) << 16) == C.RawP1 ? 1.f : 0.f;    // the one side it entered from: parameter 0x10000 front, 0x20000 behind, 0x40000 right, 0x80000 left, 0x100000 up (proven: xEdit wbFurnitureEntryEnum = FNPR side bit << 16)
	case Pk::GetDetected: if (C.P1 != PlayerRef || !WhoMind) break; return WhoMind->Detect >= DetectedLevel ? 1.f : 0.f;   // only the player is a tracked target (OpenSky detection.md); others: the twin below
	case Pk::GetLineOfSight: if (C.P1 != PlayerRef || !WhoMind) break; return WhoMind->bLos ? 1.f : 0.f;              // its last detection ray (DetectPlayer)
	// The world's AI / combat / motion state (OpenSky condition-functions-world.md). Numbers: xEdit wbDefinitionsTES5.pas
	// condition table; 25, 66, 141, 415, 632, 638 also in the DumpRefs check against xEdit's names (proven), the rest unproven.
	case 25: case 589: case 621: case 623: case 683: case 704: case 446:   // IsMoving, GetMovementDirection, GetPathingTargetSpeed, GetMovementSpeed, GetPathingCurrentSpeed, IsPathing, GetVelocity(axis)
	{
		FVector V = FVector::ZeroVector; bool bPath = false;                     // game units / s, game axes (y = UE -y)
		const APawn* Pw = Sub == PlayerRef ? UGameplayStatics::GetPlayerPawn(GetWorld(), 0) : nullptr;
		if (Pw) { const FVector U = Pw->GetVelocity() / GameXform::CM; V = FVector(U.X, -U.Y, U.Z); }
		else if (WhoMind)
		{
			bPath = WhoMind->Route.IsValidIndex(WhoMind->Next);
			const FVector3f D = bPath ? (WhoMind->Route[WhoMind->Next] - WhoMind->Pos).GetSafeNormal2D() : FVector3f::ZeroVector;
			if (WhoMind->bMoving) V = FVector(D) * WhoMind->Speed;           // ponytail: its asked speed along the route, not the body's measured one
		}
		else { bKnown = false; return 0; }
		const float Sp = V.Size2D();
		if (C.Func == 704) return bPath ? 1.f : 0.f;
		if (C.Func == 621) return bPath ? Sp : 0.f;
		if (C.Func == 623 || C.Func == 683) return Sp;
		if (C.Func == 446) return C.RawP1 == 88 ? V.X : C.RawP1 == 89 ? V.Y : C.RawP1 == 90 ? V.Z : 0.f;   // axis 88 X / 89 Y / 90 Z (xEdit ptAxis, unproven here)
		if (Sp < 1.f) return 0;                                                   // slower than 1 unit/s stands
		if (C.Func == 25 || !Pw) return 1;                                        // an NPC walks forward along its route
		const FVector F = Pw->GetActorForwardVector().GetSafeNormal2D(), Rt = Pw->GetActorRightVector().GetSafeNormal2D(), U = Pw->GetVelocity().GetSafeNormal2D();
		const float Fd = FVector::DotProduct(U, F), Rd = FVector::DotProduct(U, Rt);
		return FMath::Abs(Fd) >= FMath::Abs(Rd) ? (Fd > 0 ? 1.f : 3.f) : (Rd > 0 ? 2.f : 4.f);   // 1 forward, 2 right, 3 back, 4 left
	}
	case 185:                                                                       // IsSwimming: the player's swim state; an NPC deeper than the player's swim depth (90 units, DovahPlayer)
	{
		if (Sub == PlayerRef) return bSwimming ? 1.f : 0.f;
		if (!WhoP || !WhoP->Lead) return 0;
		float Top; WaterFlow(WhoP->Lead->GetComponentLocation(), Top);
		return Top != FLT_MAX && Top - WhoP->Lead->GetComponentLocation().Z > 90 * GameXform::CM ? 1.f : 0.f;
	}
	case 329: return WhoMind && WhoMind->bFlee ? 1.f : 0.f;                         // IsFleeing
	case 66: return WhoMind && WhoMind->bHostile && C.P1 == PlayerRef ? 1.f : 0.f;   // GetShouldAttack(actor): ours fight only the player
	case 0: case 569:                                                               // GetWantBlocking, IsBlocking: the player's block key; an NPC's block phase (Think)
	{
		if (Sub == PlayerRef) { const ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0)); return Pc && Pc->bBlock && Pc->bDrawn ? 1.f : 0.f; }
		const FNpcFight* F = GNpcFight.Find(Sub); return F && F->bBlocking ? 1.f : 0.f;
	}
	case 672: case 574:                                                             // IsAttacking, GetAttackState
	{
		if (Sub == PlayerRef) { if (C.Func == 574) break; const ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0)); return Pc && Pc->bAttack && Pc->bDrawn ? 1.f : 0.f; }
		if (C.Func == 574 && GCombo.FindRef(Sub) > 0 && WhoMind && WhoMind->AttackWait > 0) return 4;   // waiting for the next swing of a combo (OpenSky: 4 next attack; unproven code)
		const FNpcFight* F = GNpcFight.Find(Sub); const double Since = F ? GetWorld()->GetTimeSeconds() - F->SwingAt : 1e9;
		const bool bBow = WhoMind && WhoMind->BowDraw >= 0;
		if (C.Func == 672) return Since < 0.8 || bBow ? 1.f : 0.f;               // a swing from its start to the end of its recovery (windup 0.45 + recovery 0.35 s: OpenSky combat-behavior.md)
		if (bBow) return WhoMind->BowDraw < 1.5f ? 9.f : 10.f;                     // codes (OpenSky ActorAttackState, from the CK wiki; unproven): 0 none, 2 swing, 5 follow-through, 9 drawing a bow, 10 bow drawn
		return Since < 0.45 ? 2.f : Since < 0.8 ? 5.f : 0.f;
	}
	case 632: if (Sub == PlayerRef) break; return WhoMind && WhoMind->CastFor >= 0 ? 1.f : 0.f;   // IsCasting (an NPC; the player's hands: not read here)
	case 627: if (Sub == PlayerRef) break; return 0;                                // IsDualCasting: NPCs cast with one hand
	case 141: return WhoP && WhoP->SpeakFor > 0 ? 1.f : 0.f;                        // IsTalking: saying a line now (Speak)
	// World answers for more condition functions (numbers / names: xEdit wbDefinitionsTES5.pas)
	case 313: return Pairs.ContainsByPredicate([&](const FPairRun& R) { return R.Lead == Sub || R.Partner == Sub; }) ? 1.f : 0.f;   // GetPairedAnimation: in a paired animation now (kill move pair)
	case 391: { const ADovahCharacter* Pc = Cast<ADovahCharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0)); if (!Pc) break; return Pc->bThird ? 0.f : 1.f; }   // IsPC1stPerson
	case 611: { const FPackage::FInput* I = P ? InputOf(*P, int8(C.P1)) : nullptr; return !I || (!I->bLoc && !I->bTarget && I->Value.IsEmpty()) ? 1.f : 0.f; }   // IsNullPackageData(packdata): no value set
	case 325:                                                                       // GetWithinPackageLocation(packdata): inside the running package's place (ponytail: uses the goal StartStep made, so right only for a package's one location input)
	{
		const FPackage::FInput* I = P ? InputOf(*P, int8(C.P1)) : nullptr;
		if (!I || !I->bLoc || !WhoMind || !WhoMind->Goal.bOk || P != Game.Packages.Find(WhoMind->Pack)) break;
		return FVector2f::Distance(FVector2f(WhoMind->Pos), FVector2f(WhoMind->Goal.At)) <= FMath::Max(WhoMind->Goal.Radius, float(I->Num)) ? 1.f : 0.f;
	}
	case 620:                                                                       // GetPathingTargetAngleOffset(axis): Z = from its heading to the next waypoint (getheadingangle's sense), X / Y 0
	{
		if (!WhoMind || !WhoP || !WhoP->Lead) break;
		if (C.RawP1 != 90 || !WhoMind->Route.IsValidIndex(WhoMind->Next)) return 0;
		const FVector3f W = WhoMind->Route[WhoMind->Next] - WhoMind->Pos;
		return FMath::FindDeltaAngleDegrees(-WhoP->Lead->GetComponentRotation().Yaw, FMath::RadiansToDegrees(FMath::Atan2(W.X, W.Y)));
	}
	case 434: return WhoP && WhoP->SpeakFor > 0 ? float(WhoP->Emotion) : 0.f;       // GetDialogueEmotion: the line's TRDT emotion type
	case 435: return WhoP && WhoP->SpeakFor > 0 ? WhoP->EmotionValue : 0.f;         // GetDialogueEmotionValue
	case 725: if (WhoP && WhoP->DownFor >= 0) break; return 0;                      // GetKnockedStateEnum: 0 standing; knocked down: its code is not known (not run)
	case 163:                                                                       // IsCurrentFurnitureObj(base): the furniture it sits on has that base
	{
		const FRef* Fu = WhoMind && WhoMind->Sitting && WhoMind->Spot ? Game.Refs.Find(WhoMind->Spot) : nullptr;
		return Fu && Fu->Base == C.P1 ? 1.f : 0.f;
	}
	case 644: return WhoMind && WhoMind->Sitting == 3 && WhoMind->SeatType == C.RawP1 ? 1.f : 0.f;   // IsInFurnitureState(anim type): seated on a marker of that type (the same enum as 613, unproven)
	case 143:                                                                       // GetCurrentAIProcedure, measured by OpenSky in the real game (1.7.104): Travel and Sit 17; no package / player / combat 0; others -1
	{
		if (Sub == PlayerRef || !WhoMind || WhoMind->bHostile || WhoMind->bFlee || WhoMind->Proc.IsEmpty()) return 0;
		return WhoMind->Proc == TEXT("Travel") || WhoMind->Proc == TEXT("Sit") ? 17.f : -1.f;
	}
	case 638:                                                                       // IsInFriendStateWithPlayer: relationship rank toward the player at least 1 (Friend)
	{
		if (!Quests || Sub == PlayerRef) return 0;
		FPapVal Ret; float W = 0; Quests->Native(TEXT("actor.getrelationshiprank"), FPapObj{Sub, -1}, {FPapVal::Of(FPapObj{PlayerRef, -1})}, Ret, W);
		return Ret.AsFloat() >= 1 ? 1.f : 0.f;
	}
	case 645:                                                                       // GetIsInjured: health share under the race's injured share (RACE DATA float 10, CK wiki GetIsInjured)
	{
		if (!WhoP || !WhoMind || WhoP->Health < 0 || Npc.Health <= 0) return 0;  // -1 = not hit yet: full
		FActorRec Race; if (const FRecordInfo* R = Game.Records.Find(WhoMind->Race)) GameFiles::ActorRec(*R, Race);
		return Race.Stats.IsValidIndex(10) && WhoP->Health / Npc.Health < Race.Stats[10] ? 1.f : 0.f;   // ponytail: DNAM health as the maximum (no auto-calc)
	}
	case 674: return Sub && Sub == GLastHostile ? 1.f : 0.f;                       // IsLastHostileActor: the last actor whose blow landed on the player
	case 288: { const TMap<FString, FPapVal>* S = StateOf(Quests.Get(), Sub); return S ? float(S->FindRef(TEXT("friendhit")).AsInt()) : 0.f; }   // GetFriendHit (xEdit index, unproven): the player's blows on it while it was not hostile (OpenSky condition-functions-world.md; counted in DovahPlayer HitActor, (b))
	case 415:                                                                       // GetGroupMemberCount: no combat groups: every NPC fighting is one group (OpenSky); the player 1
	{
		if (Sub == PlayerRef) return 1;
		if (!WhoMind || !WhoMind->bHostile) return 0;
		int32 N = 0; for (const TSharedPtr<FPoser>& X : Posers) N += X->Mind && X->Mind->bHostile && !X->bDead;
		return float(N);
	}
	case 676: case 102: return 0;                                                   // GetCurrentShoutVariation (no shout variations), IsTorchOut (no one holds a torch out: the left hand is not drawn)
	default: break;
	}
	if (Quests) { FCondition D = C; D.RunOn = Pk::RunSubject; return PapNatives::AskCondition(*Quests, D, Sub, 0, bKnown); }   // the rest: the Papyrus twin (DovahNatives.cpp)
	bKnown = false;
	return 0;
}

bool ADovahWorld::Pass(const TArray<FCondition>& Cs, const FMind& M, const FPackage* P) const   // the one rule: PassConditions (GameFiles.h)
{
	static TSet<uint16> Told;
	return PassConditions(Cs, [&](const FCondition& C, bool& bKnown)
		{ const float V = Ask(C, M, P, bKnown); if (!bKnown && !Told.Contains(C.Func)) { Told.Add(C.Func); UE_LOG(LogDovahWorld, Display, TEXT("AI: condition function %d not run (counts as false; run on %u, flags %02x)"), C.Func, C.RunOn, C.Op & 31); } return V; },
		[&](uint32 G, float& V)                                                        // the global's live value (scripts set it); no runner: its GLOB start value
		{
			const FRecordInfo* Gr0 = Game.Records.Find(G); const FString Ge = Gr0 ? Gr0->Edid : FString();                            // the clock owns GameHour / GameDaysPassed (OpenSky global-variables.md): read as GetValue reads them
			if (Quests && (Ge == TEXT("GameHour") || Ge == TEXT("GameDaysPassed"))) { FPapVal Gv; float W = 0; Quests->Native(TEXT("globalvariable.getvalue"), FPapObj{G, -1}, {}, Gv, W); V = Gv.AsFloat(); return true; }
			if (Quests) { if (const float* F = Quests->Globals.Find(G)) { V = *F; return true; } return false; }
			const FRecordInfo* R = Game.Records.Find(G); if (!R || R->Sig != TEXT("GLOB")) return false;
			FActorRec Gr; GameFiles::ActorRec(*R, Gr); V = Gr.Value; return true;
		});
}

bool ADovahWorld::OnSchedule(const FPackage& P) const
{
	if (P.Hour < 0) return true;                                                  // any time (month / day of week / date: all "any" in Riverwood's data, not read)
	const double From = P.Hour + FMath::Max<int32>(0, P.Minute) / 60.0;
	return FMath::Fmod(Hour - From + 48.0, 24.0) < P.Duration / 60.0;
}

// The tree is stored depth-first: a branch with PRCB is followed by its Children subtrees (checked: DumpRefs -Packages, Span).
static void Flatten(const FPackage& T, int32 i, TFunctionRef<bool(const FPackage::FBranch&)> Ok, TArray<int32>& Out, uint32 Seed = 0)
{
	const FPackage::FBranch& B = T.Tree[i];
	if (!Ok(B)) return;
	if (!B.bRoot) { Out.Add(i); return; }
	if (B.Type == TEXT("Random") && Knob(TEXT("DK_TREE_RANDOM"), 1) != 0)        // a Random branch runs one child, picked by a seed (OpenSky package-schedules.md; type name unproven); the next ones in turn if it has nothing to run. Knob DK_TREE_RANDOM=0: first that passes
	{
		TArray<int32> Kids; for (int32 c = 0, k = i + 1; c < B.Children && k < T.Tree.Num(); ++c, k += GameFiles::Span(T, k)) Kids.Add(k);
		const int32 First = Kids.Num() ? int32(FRandomStream(int32(Seed + i)).RandHelper(Kids.Num())) : 0;
		for (int32 n = 0; n < Kids.Num(); ++n) { const int32 Before = Out.Num(); Flatten(T, Kids[(First + n) % Kids.Num()], Ok, Out, Seed); if (Out.Num() > Before) break; }
		return;
	}
	for (int32 c = 0, k = i + 1; c < B.Children && k < T.Tree.Num(); ++c, k += GameFiles::Span(T, k))   // Sequence: each in turn; Simultaneous: all, the first with a place leads (unchecked); others: the first that passes (unchecked)
	{
		const int32 Before = Out.Num();
		Flatten(T, k, Ok, Out, Seed);
		if (B.Type != TEXT("Sequence") && B.Type != TEXT("Simultaneous") && Out.Num() > Before) break;
	}
}

// ---- AI packages ----------------------------------------------------------------------------------------------------
// The game's way, read live (GameFiles FPackage, every value checked against xEdit by DumpRefs -Packages): an actor runs
// the first package in its NPC_ list (PKID order) whose schedule (PSDT) and conditions (CTDA) pass, picked again as the
// game clock (GLOB GameHour, TimeScale) moves. The package's template holds the procedure tree; the package fills its
// inputs (UNAM index). Walks go along the navmesh (FNavGraph::Path) by root motion at the race's movement-type speed
// (MOVT SPED) given to the behavior graph (SpeedSampled). Inside an interior (not loaded) the actor is hidden; it goes
// in and out through the interior's door (XTEL), its walk inside timed by the interior's navmesh path.
// Unchecked (the exe decides, marked where used): tree order for Simultaneous branches, sandbox spot picks and their timing,
// arrival distance, speed without the Preferred Speed flag. Picked again every 15 game minutes, at schedule edges and on a clock
// jump back; sandbox inputs, meals, kind lengths, Follow gait, package idles, Say, DialogueActivate, idle marker claim:
// Procedures.cpp. Not done: eat loop clip, Orbit / Hover / Escort / UseWeapon / UseMagic / Shout / ForceGreet, Find + Acquire lists.
void ADovahWorld::Choose(FMind& M)
{
	uint32 Want = 0;
	if (!M.bLists)                                                                    // the AI Packages tab's other lists (CK wiki AI Packages Tab): the actor's own NPC_ (template chain: unchecked)
	{
		M.bLists = true; FActorRec N; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, N);
		M.Lists[0] = N.CombatOv; M.Lists[1] = N.Spectator; M.Lists[2] = N.Observe; M.Lists[3] = N.GuardWarn; M.Lists[4] = N.Defaults;
	}
	auto ListOf = [&](uint32 Fl) { FActorRec F; if (const FRecordInfo* R = Game.Records.Find(Fl); R && R->Sig == TEXT("FLST")) GameFiles::ActorRec(*R, F); return F.List; };
	// Pick order (OpenSky package-schedules.md, CK wiki AI Packages Tab): a scene's packages only; else the script package
	// (AddScriptPackage), the situation's override list, alias packages, its own, the default list DPLT. A fighter (hostile)
	// takes only its combat override list ECOR; none passes: it keeps the built-in fight.
	TArray<uint32> Try = ScenePacks.FindRef(M.Ref);
	if (Try.IsEmpty())
	{
		if (const FPackage* Cur = Game.Packages.Find(M.Pack); Cur && (Cur->Flags & 4) && M.Step < M.Steps.Num()) return;   // Must complete (PKDT bit 2, learned by DumpRefs -Packages): kept until its tree ends (CK wiki Package Flags)
		if (M.ScriptPack && M.ScriptPack == M.Pack) M.ScriptPack = 0;              // the script package goes at the next pick after it started (with Must Complete: when its tree ends, above)
		if (M.bHostile) Try = ListOf(M.Lists[0]);
		else
		{
			if (M.ScriptPack) Try.Add(M.ScriptPack);
			bool bFight = false, bBody = false;                                       // ranges OpenSky's (the wiki names the situations, not their ranges); guard warn needs the Guard procedure (not built)
			for (const TSharedPtr<FPoser>& X : Posers) if (X->Mind && X->Mind->Ref != M.Ref && X->Mind->Cell == M.Cell)
			{
				const float D = FVector3f::Dist(X->Mind->Pos, M.Pos);
				if (X->bDead) bBody |= D <= 1024.f; else if (X->Mind->bHostile) bFight |= D <= 2048.f;
			}
			if (bFight) Try.Append(ListOf(M.Lists[1]));                               // spectator: another actor fights within 2048 units
			if (bBody) Try.Append(ListOf(M.Lists[2]));                                // observe a dead body within 1024 units
			Try.Append(AliasPacks.FindRef(M.Ref)); Try.Append(M.List); Try.Append(ListOf(M.Lists[4]));
		}
	}
	// Once Per Day (CK wiki Package Flags; PKDT bit 10 0x400 unproven, xEdit wbPackageFlags name to check): a package with it
	// is not picked again within 24 game hours of its last start (the one running now stays). Knob DK_ONCE_PER_DAY=0.
	static const bool bOnce = Knob(TEXT("DK_ONCE_PER_DAY"), 1) != 0;
	static TMap<uint64, double> PackStarted;                                         // ref << 32 | package -> game hour it started
	const double GameNow = DaysGone * 24 + Hour;
	auto DayDone = [&](uint32 Id, const FPackage& P) { const double* At = bOnce && (P.Flags & 0x400) && Id != M.Pack ? PackStarted.Find(uint64(M.Ref) << 32 | Id) : nullptr; return At && GameNow - *At < 24; };
	const uint32* Rider = RiderOf.Find(M.Ref); FPoser* Rp = Rider ? PoserOf(*Rider) : nullptr;
	if (Rp && Rp->Mind) Want = Rp->Mind->Pack;                                    // ridden: the horse carries out its rider's package (ponytail: the exe's mounted AI is not read)
	else for (uint32 Id : Try)                                                     // the script package needs no schedule or conditions
		if (const FPackage* P = Game.Packages.Find(Id); P && (Id == M.ScriptPack || (OnSchedule(*P) && !DayDone(Id, *P) && Pass(P->Conds, M, P)))) { Want = Id; break; }
	if (Want && Want != M.Pack && !bAudit) PackStarted.Add(uint64(M.Ref) << 32 | Want, GameNow);
	if (M.bHostile && !Rp) { if (!Want) return; M.bOverride = true; }             // a combat override package runs in place of the fight (Think skips its steering and swings)
	else M.bOverride = false;
	if (Want == M.Pack) return;
	if (Quests && M.Ref && !bAudit)
	{
		if (M.Pack) Quests->PackageEvent(M.Pack, M.Ref, 2);   // replacement is a change, not successful completion
		if (Want) Quests->PackageEvent(Want, M.Ref, 0);
	}
	M.bDone = false;
	ON_SCOPE_EXIT { if (const uint32* H = MountOf.Find(M.Ref)) if (FPoser* Hp = PoserOf(*H); Hp && Hp->Mind) Choose(*Hp->Mind); };   // a rider's new package: its horse follows
	const FPackage* P = Game.Packages.Find(Want);
	const FPackage* T = P ? TreeOf(*P) : nullptr;
	TArray<int32> Steps;
	if (T) Flatten(*T, 0, [&](const FPackage::FBranch& B) { return Pass(B.Conds, M, P); }, Steps, M.Ref * 31u + Want + uint32(Quests ? Quests->GameDays : 0));   // seed: actor, package, game day (ours)
	if (T && Steps.IsEmpty())   // its data turns every branch off: real Skyrim keeps the last procedure (Hod 19-22 h: HodSleepingGiant19x3, all Location Times 0, stays leaning at the mill; devbench 2026-11-05)
	{
		if (!bAudit) UE_LOG(LogDovahWorld, Display, TEXT("AI %s %02d:%02d: package %s runs no procedure, keeps the last one"), *M.Name, int32(Hour), int32(FMath::Fmod(Hour, 1.0) * 60), *P->Edid);
		M.Pack = Want;
		return;
	}
	M.Pack = Want; M.Steps = MoveTemp(Steps); M.Step = 0; M.StartPos = M.Pos; M.StartCell = M.Cell;
	TArray<FString> Ps; for (int32 s : M.Steps) Ps.Add(T->Tree[s].Proc);
	if (!bAudit) UE_LOG(LogDovahWorld, Display, TEXT("AI %s %02d:%02d: package %s (template %s): %s"), *M.Name, int32(Hour), int32(FMath::Fmod(Hour, 1.0) * 60), P ? *P->Edid : TEXT("none passes"),
		T ? *T->Edid : TEXT("-"), *FString::Join(Ps, TEXT(", ")));
	StartStep(M);
}

// The route / arrival log lines: one per actor (and kind) every DK_AI_LOG_EVERY s (5); DK_AI_LOG=1: every one
static bool AiSay(uint32 Ref, int32 Kind, double Now)
{
	if (Knob(TEXT("DK_AI_LOG"), 0) != 0) return true;
	static TMap<uint64, double> Next; double& N = Next.FindOrAdd(uint64(Ref) << 1 | Kind, 0);
	if (Now < N) return false;
	N = Now + Knob(TEXT("DK_AI_LOG_EVERY"), 5.f); return true;
}

void ADovahWorld::StartStep(FMind& M)
{
	if (M.Sitting == 3 && !bAudit) { M.Sitting = 4; if (const uint32 Ex = IdleFor(0, M)) { FPapVal Ret; float W = 0; QuestNative(TEXT("actor.playidle"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{Ex, -1})}, Ret, W); } }   // a new package gets it up: the exit idle (ponytail: the package does not wait for the exit clip, OpenSky's does)
	M.Sitting = 0; M.Seat = -1; M.Entry = 0; M.bAtSpot = false;                    // the seat is freed with the package (OpenSky furniture.md)
	M.Goal = FMind::FGoal(); M.Route.Reset(); M.bWander = false; M.Pause = 0; M.Proc.Reset(); M.Spot = 0; M.bRepeat = false;
	const FPackage* P = Game.Packages.Find(M.Pack);
	const FPackage* T = P ? TreeOf(*P) : nullptr;
	for (; T && M.Step < M.Steps.Num(); ++M.Step)                                 // the first procedure (of a Simultaneous: the first) that has a place to be
	{
		const FPackage::FBranch& B = T->Tree[M.Steps[M.Step]];
		M.Proc = B.Proc;
		if (B.Proc == TEXT("UnlockDoors") || B.Proc == TEXT("LockDoors")) continue;   // doors are not locked here: nothing to do
		const FRef* Me = Game.Refs.Find(M.Ref);
		auto RefGoal = [&](uint32 Id, float R)
		{
			for (const TSharedPtr<FPoser>& O : Posers) if (O->Mind && O->Mind->Ref == Id && Id != M.Ref) { M.Goal.Cell = O->Mind->Cell; M.Goal.At = O->Mind->Pos; M.Goal.Radius = R; M.Goal.bOk = true; M.Goal.Ref = Id; return; }   // an actor: where it is now
			if (const FRef* X = Game.Refs.Find(Id)) { M.Goal.Cell = Game.Records.Contains(X->Cell) && !Game.Records[X->Cell].World ? X->Cell : 0; M.Goal.At = FVector3f(X->Pos[0], X->Pos[1], X->Pos[2]); M.Goal.Radius = R; M.Goal.bOk = true; M.Goal.Ref = Id; }
		};
		auto Linked = [&](uint32 Kw) { if (Me) for (const TPair<uint32, uint32>& L : Me->Links) if (L.Key == Kw) return L.Value; return 0u; };
		for (uint8 x : B.Inputs)
		{
			const FPackage::FInput* I = InputOf(*P, int8(x));
			if (!I || M.Goal.bOk) continue;
			if (I->bLoc)
			{
				switch (I->Kind)
				{
				case Pk::NearRef: RefGoal(I->Id, I->Num); break;
				case Pk::NearEditor: M.Goal = {M.HomeCell, M.Home, float(I->Num), true, M.Ref}; break;
				case Pk::LinkedRef: RefGoal(Linked(I->Id), I->Num); break;
				case Pk::InCell: if (Game.Records.Contains(I->Id) && !Game.Records[I->Id].World) { M.Goal.Cell = I->Id; M.Goal.At = M.Cell == I->Id ? M.Pos : FVector3f::ZeroVector; M.Goal.bOk = true; } break;   // anywhere in that interior
				case Pk::NearPackStart: M.Goal = {M.StartCell, M.StartPos, float(I->Num), true, 0}; break;
				default: break;
				}
				if (M.Goal.bOk) M.Goal.What = FString::Printf(TEXT("location type %d %08X r %d"), I->Kind, I->Id, I->Num);
			}
			else if (I->bTarget)
			{
				if (I->Kind == Pk::SpecificRef) RefGoal(I->Id, 0);   // PTDA Num is a count, not a radius
				else if (I->Kind == Pk::TLinkedRef) RefGoal(Linked(I->Id), 0);
				if (M.Goal.bOk) M.Goal.What = FString::Printf(TEXT("target type %d %08X"), I->Kind, M.Goal.Ref);
			}
		}
		StartProc(M, *P, B);                                                       // Procedures.cpp (PlayerRef target, Say, idle marker claim)
		if (M.Goal.bOk) { const FPackage::FInput* W = nullptr;   // Sandbox: wander if its input named "Allow Wandering" says so
			for (const FPackage::FName& N : T->Names) if (N.Name == TEXT("Allow Wandering")) W = InputOf(*P, N.Index);
			M.Energy = 50; for (const FPackage::FName& N : T->Names) if (N.Name == TEXT("Energy")) if (const FPackage::FInput* E = InputOf(*P, N.Index)) M.Energy = InputNumber(E);   // the template's input named Energy (OpenSky sandbox.md: index 8 in vanilla Sandbox)
			M.bWander = (B.Proc == TEXT("Sandbox") || B.Proc == TEXT("Wander")) && (!W || InputNumber(W) != 0);
			break; }
	}
	if (bAudit) return;
	if (T && !M.Steps.IsEmpty() && M.Step >= M.Steps.Num() && !M.bDone)
	{
		M.bDone = true;   // completion belongs to this run, even if Choose keeps the same package
		if (Quests) Quests->PackageEvent(M.Pack, M.Ref, 1);
	}
	if (!M.Goal.bOk)
	{
		FString Ins; if (P) for (const FPackage::FInput& I : P->Inputs) Ins += FString::Printf(TEXT(" %s%s kind %d id %08X n %d;"), *I.Type, I.bLoc ? TEXT("(loc)") : I.bTarget ? TEXT("(target)") : TEXT(""), I.Kind, I.Id, I.Num);
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: no procedure with a place (%s), stays; package %s inputs:%s"), *M.Name, *M.Proc, P ? *P->Edid : TEXT("-"), *Ins);
		return;
	}
	Plan(M);
}

// NPC_Default_MT (the walk / run speeds of races with no WKMV / RNMV), found by name once a run (a mod may move it). Was a scan of
// every record on each route and each combat steer.
static uint32 DefaultMovt(const TMap<uint32, FRecordInfo>& Records)
{
	static uint32 Id = ~0u;
	if (Id == ~0u) { Id = 0; for (const TPair<uint32, FRecordInfo>& It : Records) if (It.Value.Sig == TEXT("MOVT") && It.Value.Edid == TEXT("NPC_Default_MT")) { Id = It.Key; break; } }
	return Id;
}

void ADovahWorld::Plan(FMind& M)
{
	// AI limit (ours; OpenSky package-schedules.md caps path walkers at 8, Skyrim's process levels are not read): at most
	// DK_AI_PLANS new routes a frame, and an actor that has not moved since its last route waits DK_AI_REPLAN s (this stops a
	// re-route loop; a walker's next leg is not held). Over it: stands, Think asks again next frame.
	static uint64 Frame = 0; static int32 Made = 0;
	if (Frame != GFrameCounter) { Frame = GFrameCounter; Made = 0; }
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0;
	const bool bStill = FVector3f::Dist(M.Pos, M.PlannedPos) < 12.f && Now - M.PlannedAt < Knob(TEXT("DK_AI_REPLAN"), 1.f);
	if (!bAudit && (Made >= Knob(TEXT("DK_AI_PLANS"), 8.f) || bStill)) { M.Route.Reset(); M.bPlanWait = true; return; }
	++Made; M.PlannedAt = Now; M.PlannedPos = M.Pos; M.bPlanWait = false;
	// The first graph pose can still name the generic movement type. Resolve again on each leg, rather than keeping that fallback for the whole patrol.
	if (const FPackage* P = Game.Packages.Find(M.Pack))
	{
	const FPackage& Pp = *P;                                                      // speed: the package's own only with its Preferred Speed flag (else walk: unchecked)
	FActorRec Race, Mv; if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Race);
	const bool bPref = (Pp.Flags & (1u << Pk::FlagPreferredSpeed)) != 0;
	const bool bRun = bPref && Pp.Speed == Pk::SpeedRun, bFast = bPref && Pp.Speed == 3;   // PKDT speed: 0 walk, 2 run, 3 fast walk
	if (MoveByName.IsEmpty())                                                     // MOVT by its MNAM name
		for (const TPair<uint32, FRecordInfo>& It : Game.Records) if (It.Value.Sig == TEXT("MOVT"))
			GameFiles::ForSub(It.Value.Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("MNAM") && L > 1) MoveByName.Add(FString(UTF8_TO_TCHAR((const char*)D)), It.Key); });
	// the movement type named like the graph's state tag on its playing path (horse: HorseDefault_iStateGen -> MOVT MNAM "HorseDefault",
	// Horse_Default_MT walk 125.11 run 450: no record names it by FormID); else the race's WKMV / RNMV, else NPC_Default_MT
	FString Tag; if (FPoser* Pz = PoserOf(M.Ref); Pz && Pz->Beh) Tag = Pz->Beh->StateTag(Pz->Run);
	Tag.RemoveFromEnd(TEXT("_iStateGen"), ESearchCase::IgnoreCase);
	const uint32* ByTag = Tag.IsEmpty() ? nullptr : MoveByName.Find(Tag);
	const uint32* Mt = ByTag ? ByTag : Race.Moves.Find(bRun ? TEXT("RNMV") : TEXT("WKMV"));
	const uint32 Default = DefaultMovt(Game.Records);
	if (const FRecordInfo* R = Game.Records.Find(Mt ? *Mt : Default)) GameFiles::ActorRec(*R, Mv);   // races with no WKMV (humans): NPC_Default_MT (unchecked)
	if (Mv.Speeds.Num() >= 9)
	{
		M.Speed = bRun ? Mv.Speeds[5] : bFast ? Mv.Speeds[4] + FastWalkMix * (Mv.Speeds[5] - Mv.Speeds[4]) : Mv.Speeds[4];   // SPED: 4 Forward Walk, 5 Forward Run, 8 Rotate in Place Walk (xEdit names)
		M.TurnRate = FMath::RadiansToDegrees(Mv.Speeds[8]);   // standing (facing someone)
		M.MoveTurn = FMath::Max(M.TurnRate, Knob(TEXT("DK_ROUTE_TURN"), 360.f));   // walking a route: OpenSky navigation.md "at most one full turn per second" (author's choice, 2026-11-09; was the file's 90 deg/s: a 111-unit circle, horses cut corners / spun); DK_ROUTE_TURN=0: the file's.   Was: walking a route too (SPED 10 Rotate while Moving Run = 270 deg/s for the cart horse: a run value, flipped the cart sooner)
		{ static TSet<uint32> Told; if (const uint32 Id = Mt ? *Mt : Default; !Told.Contains(Id)) { Told.Add(Id); FString Sp; for (float V : Mv.Speeds) Sp += FString::Printf(TEXT(" %.2f"), V); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: movement type %08X SPED%s"), *M.Name, Id, *Sp); } }
	}
	}
	M.Route.Reset(); M.Next = 1; M.RouteCell = 0; M.Door = 0; M.After = FVector3f::ZeroVector;
	auto Inside = [&](uint32 Cell, const FVector3f& From, const FVector3f& To)    // a walk in an interior: hidden, timed by its navmesh
	{
		if (!Nav.Path(0, From, To, M.Route, nullptr, Cell) || M.Route.Num() < 2) M.Route = {From, To};
		M.RouteCell = Cell;
	};
	const TArray<uint32>* Out = M.Cell ? DoorsOut.Find(M.Cell) : nullptr;
	if (M.Cell && M.Goal.Cell != M.Cell && Out && Out->Num())                   // out through the interior's door (ponytail: its first door to the open world)
	{
		const FRef& D = Game.Refs[(*Out)[0]];
		Inside(M.Cell, M.Pos, FVector3f(D.Pos[0], D.Pos[1], D.Pos[2]));
		M.Door = D.Form; M.bOut = true;
	}
	else if (!M.Cell && M.Goal.Cell)                                              // in: to the open-world side of the goal interior's door
	{
		const TArray<uint32>* In = DoorsOut.Find(M.Goal.Cell);
		if (!In || In->IsEmpty()) { UE_LOG(LogDovahWorld, Display, TEXT("AI %s: interior %08X has no door to the open world"), *M.Name, M.Goal.Cell); return; }
		const FRef& D = Game.Refs[(*In)[0]]; const FRef* O = Game.Refs.Find(D.Door);   // walk up to its door outside (then through it, Think)
		const FVector3f At = O ? FVector3f(O->Pos[0], O->Pos[1], O->Pos[2]) : FVector3f(D.DoorPos[0], D.DoorPos[1], D.DoorPos[2]);
		if (!Nav.Path(Tamriel, M.Pos, At, M.Route)) M.Route.Reset();
		M.Door = D.Form; M.bOut = false;
	}
	else if (M.Cell == M.Goal.Cell && M.Proc == TEXT("Patrol") && PackInput(M, TEXT("Static Pathing?"), 0) != 0)
	{
		M.Route = {M.Pos, M.Goal.At};   // PACK's named input: authored straight legs (MQ101 uses these), independent of navmesh coverage
		M.RouteCell = M.Cell;
		UE_LOG(LogDovahWorld, Display, TEXT("AI static patrol %08X: package %s, marker %08X, %s -> %s"), M.Ref, *Game.Packages.FindRef(M.Pack).Edid, M.Goal.Ref, *M.Pos.ToString(), *M.Goal.At.ToString());
	}
	else if (!M.Cell && !Nav.Path(Tamriel, M.Pos, M.Goal.At, M.Route)) M.Route.Reset();
	else if (M.Cell && M.Goal.Cell == M.Cell && M.Goal.At != FVector3f::ZeroVector) Inside(M.Cell, M.Pos, M.Goal.At);
	if (!M.Door && M.Goal.Radius > 0)                                             // arrive where the route enters the package's radius (PLDT), not on the spot itself (unchecked against the exe)
		for (int32 i = 0; i < M.Route.Num(); ++i)
		{
			auto Off = [&](const FVector3f& X) { return FVector2f::Distance(FVector2f(X), FVector2f(M.Goal.At)) - M.Goal.Radius; };
			if (i == 0 && Off(M.Route[i]) > 0 && Off(M.Route[i]) <= InsideSlack(M)) { M.Route.SetNum(1); break; }   // fSandBoxRadiusHysteresis (Procedures.cpp; Sandbox only, 0 for the rest)
			if (Off(M.Route[i]) > 0) continue;
			if (i > 0) { FVector3f A = M.Route[i - 1], B = M.Route[i]; for (int32 k = 0; k < 12; ++k) { const FVector3f C = (A + B) * 0.5f; (Off(C) > 0 ? A : B) = C; } M.Route[i] = B; }   // the circle's edge on that leg
			M.Route.SetNum(i + 1);
			break;
		}
	if (M.Proc == TEXT("Patrol") && M.Goal.Ref && !M.Door)                       // the patrol's next marker (XLKR, no keyword): the turn there starts before it (real Skyrim's cart horse: a 34 deg bend
		if (const FRef* At = Game.Refs.Find(M.Goal.Ref))                           // spread over ~3 s at ~18 deg/s, devbench 2026-11-06; ours snapped 70 deg/s at the marker and swung its cart)
			for (const TPair<uint32, uint32>& L : At->Links) if (!L.Key) { if (const FRef* N = Game.Refs.Find(L.Value)) M.After = FVector3f(N->Pos[0], N->Pos[1], N->Pos[2]); break; }
	float Len = 0; for (int32 i = 1; i < M.Route.Num(); ++i) Len += FVector3f::Dist(M.Route[i - 1], M.Route[i]);
	if (AiSay(M.Ref, 0, Now)) UE_LOG(LogDovahWorld, Display, TEXT("AI %s: %s to %s (now %08X at %.0f %.0f %.0f)%s (%s): %d points, %.0f units%s, speed %.1f"), *M.Name, *M.Proc, *M.Goal.What, M.Goal.Ref, M.Goal.At.X, M.Goal.At.Y, M.Goal.At.Z, M.Goal.Cell ? *FString::Printf(TEXT(" in %s"), *Game.Records.FindRef(M.Goal.Cell).Edid) : TEXT(""),
		M.Cell ? *FString::Printf(TEXT("now inside %s"), *Game.Records.FindRef(M.Cell).Edid) : TEXT("now outside"), M.Route.Num(), Len, M.Door ? (M.bOut ? TEXT(", then out of the door") : TEXT(", then in at the door")) : TEXT(""), M.Speed);
	if (M.Route.Num() == 1) M.Route.Insert(M.Pos, 0);                              // already there: arrives at once (doors, next procedure)
}

void ADovahWorld::AuditAI()
{
	const double Was = Hour;
	int32 Actors = 0, WithGaps = 0;
	bAudit = true;
	for (const TSharedPtr<FPoser>& P : Posers)
	{
		if (!P->Mind) continue;
		++Actors;
		FString Gaps; TCHAR Last = 0; int32 From = 0;
		auto Close = [&](int32 To) { if (Last) Gaps += FString::Printf(TEXT(" %s %02d:%02d-%02d:%02d,"), Last == 'n' ? TEXT("no package") : TEXT("nowhere to go"), From / 2, From % 2 * 30, To / 2, To % 2 * 30); };
		for (int32 h = 0; h <= 48; ++h)
		{
			TCHAR Now = 0;
			if (h < 48)
			{
				FMind C = *P->Mind; C.Pack = ~1u; C.Steps.Reset(); C.Goal = FMind::FGoal(); Hour = h * 0.5;
				Choose(C);
				const FPackage* Pc = Game.Packages.Find(C.Pack);
				const bool bKeeps = Pc && TreeOf(*Pc) && C.Steps.IsEmpty();   // its tree runs nothing: keeps the last procedure, as the game does
				Now = !C.Pack ? 'n' : !C.Goal.bOk && !bKeeps ? 'g' : 0;
			}
			if (Now != Last) { Close(h); Last = Now; From = h; }
		}
		if (!Gaps.IsEmpty()) { ++WithGaps; UE_LOG(LogDovahWorld, Display, TEXT("AI check %s (%08X):%s"), *P->Mind->Name, P->Mind->Ref, *Gaps.LeftChop(1)); }
	}
	bAudit = false; Hour = Was;
	UE_LOG(LogDovahWorld, Display, TEXT("AI check: %d loaded actors, %d with hours that do nothing (new game, clear weather)"), Actors, WithGaps);
}

// ---- Sandbox spots: idle markers and furniture seats (OpenSky idle-runtime.md, furniture.md) ----

static FTransform RefXform(const FRef& X)                                         // a placed ref's UE transform (cm; an interior's shift not added)
{
	const double Deg[3] = {FMath::RadiansToDegrees(X.Rot[0]), FMath::RadiansToDegrees(X.Rot[1]), FMath::RadiansToDegrees(X.Rot[2])};
	double L[3], Ro[3]; GameXform::ToUE(X.Pos, Deg, L, Ro);
	return FTransform(FRotator(Ro[0], Ro[1], Ro[2]), FVector(L[0], L[1], L[2]), FVector(X.Scale));
}

static const TArray<FNif::FMarker>* SeatsOf(const TMap<FString, TArray<FNif::FMarker>>& Markers, const FRecordInfo& B)   // the furniture model's markers (BSFurnitureMarkerNode; loaded models only)
{
	return B.Model.IsEmpty() ? nullptr : Markers.Find(TEXT("meshes\\") + B.Model.ToLower().Replace(TEXT("/"), TEXT("\\")));
}

static FVector3f SeatAt(const FRef& X, const FNif::FMarker& K, bool bMarkerZ)     // a seat marker in game units; without its z: the root on the furniture's own floor (OpenSky furniture.md)
{
	const FVector W = RefXform(X).TransformPosition(FVector(K.At.X, -K.At.Y, bMarkerZ ? K.At.Z : 0.f) * GameXform::CM) / GameXform::CM;
	return FVector3f(W.X, -W.Y, W.Z);
}

static FVector SpotAhead(const FRef& X, const FNif::FMarker* K, bool bRight)       // UE direction the spot faces (marker heading + the ref's rotation), or its right
{
	const FRotator H(0, K ? -FMath::RadiansToDegrees(K->Heading) : 0.f, 0);        // game heading round z -> UE (y flipped, so the turn flips: unchecked against the game)
	return RefXform(X).TransformVectorNoScale(H.RotateVector(bRight ? FVector(1, 0, 0) : FVector(0, -1, 0))).GetSafeNormal2D();   // game +y ahead = UE -y (as the bodies), game +x right
}

// The idle that plays for one candidate: its first passing child in sibling order, else itself when it has an event (ENAM)
// (CK; OpenSky idle-runtime.md). Id 0 = the ActionActivate tree (furniture entry / exit idles).
uint32 ADovahWorld::IdleFor(uint32 Id, const FMind& M, int32 Depth)
{
	if (IdleKids.IsEmpty())                                                         // once: IDLE / AACT -> children, by the previous-sibling links (ANAM; OpenSky formats/idle.md)
	{
		TMap<uint32, TArray<TPair<uint32, uint32>>> By;
		for (const TPair<uint32, FRecordInfo>& It : Game.Records)
		{
			if (It.Value.Sig == TEXT("AACT") && It.Value.Edid == TEXT("ActionActivate")) ActivateAction = It.Key;
			FIdle I; if (GameFiles::Idle(Game, It.Value, I)) By.FindOrAdd(I.Parent).Add({It.Key, I.Prev});
		}
		for (const TPair<uint32, TArray<TPair<uint32, uint32>>>& G : By)
		{
			TArray<uint32>& Out = IdleKids.Add(G.Key);
			TMap<uint32, uint32> After; for (const TPair<uint32, uint32>& E : G.Value) After.Add(E.Value, E.Key);   // previous -> next
			for (uint32 Cur = After.FindRef(0); Cur && !Out.Contains(Cur); Cur = After.FindRef(Cur)) Out.Add(Cur);   // from the one with no previous
			for (const TPair<uint32, uint32>& E : G.Value) if (!Out.Contains(E.Key)) Out.Add(E.Key);   // a split chain: the rest (map order)
		}
		IdleKids.Add(~0u);                                                            // built, also with no IDLE loaded
	}
	if (!Id) Id = ActivateAction;
	const FRecordInfo* R = Id ? Game.Records.Find(Id) : nullptr;
	if (!R || Depth > 10) return 0;                                                   // vanilla: no parent loop, 8 levels deepest (OpenSky formats/idle.md)
	FIdle I; const bool bIdle = GameFiles::Idle(Game, *R, I);
	if (bIdle && !Pass(I.Conds, M, nullptr)) return 0;
	if (const TArray<uint32>* Kids = IdleKids.Find(Id)) for (uint32 K : *Kids) if (const uint32 X = IdleFor(K, M, Depth + 1)) return X;
	return bIdle && !I.Event.IsEmpty() ? Id : 0;
}

// An idle marker's list (OpenSky idle-runtime.md): IDLF 0x01 in order from after the last played, the first that passes;
// else a random passing one; 0x04 each once at this marker.
uint32 ADovahWorld::PickIdle(const TArray<uint32>& List, uint8 Flags, FMind& M)
{
	TArray<TPair<int32, uint32>> Ok;
	for (int32 k = 1; k <= List.Num(); ++k)
	{
		const int32 i = (Flags & 1) ? (M.IdleLast + k) % List.Num() : k - 1;
		if ((Flags & 4) && M.IdlesDone.Contains(List[i])) continue;
		if (const uint32 X = IdleFor(List[i], M)) { Ok.Add({i, X}); if (Flags & 1) break; }
	}
	if (Ok.IsEmpty()) return 0;
	const TPair<int32, uint32> Pick = Ok[(Flags & 1) ? 0 : FMath::RandHelper(Ok.Num())];
	M.IdleLast = Pick.Key; M.IdlesDone.AddUnique(List[Pick.Key]);
	return Pick.Value;
}

// At its sandbox spot: turn to the spot's facing, then play the marker's idles (next pick after the longer of clip and IDLT,
// at least 1 s), or sit on the furniture seat; getting up ends here.
void ADovahWorld::SpotIdle(FPoser& P, float Dt)
{
	FMind& M = *P.Mind;
	const FRef* X = Game.Refs.Find(M.Spot); const FRecordInfo* B = X ? Game.Records.Find(X->Base) : nullptr;
	if (!X || !B) { M.bAtSpot = false; return; }
	const bool bFurn = B->Sig == TEXT("FURN");
	const TArray<FNif::FMarker>* Mk = bFurn ? SeatsOf(MarkersOf, *B) : nullptr;
	const FNif::FMarker* K = Mk && Mk->IsValidIndex(M.Seat) ? &(*Mk)[M.Seat] : nullptr;
	if (bFurn && !K) { M.bAtSpot = false; return; }                                  // no seat marker known (model not loaded): stands there
	const bool bDrawn = P.Lead && M.BodyIn != FMind::Hidden;
	auto Play = [&](uint32 Id) { if (!Id) return; FPapVal Ret; float W = 0; QuestNative(TEXT("actor.playidle"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{Id, -1})}, Ret, W); M.bIdleTimed = false; };
	const FVector Ah = SpotAhead(*X, K, false), Rt = SpotAhead(*X, K, true);
	if (!M.bFaced)                                                                  // turn on the spot; the first idle starts within 1 degree, furniture 10 (OpenSky idle-runtime.md: clean-room exe read)
	{
		const float Want = FMath::RadiansToDegrees(FMath::Atan2(Ah.Y, Ah.X)) + 90.f;   // body yaw for that facing (as the fight's)
		if (bDrawn)
		{
			const float Now = P.Lead->GetComponentRotation().Yaw, Off = FMath::FindDeltaAngleDegrees(Now, Want);
			if (FMath::Abs(Off) > (bFurn ? 10.f : 1.f)) { const float Step = FMath::Clamp(Off, -M.TurnRate * Dt, M.TurnRate * Dt); for (USkinnedMeshComponent* Q : P.Parts) Q->SetWorldRotation(FRotator(0, Now + Step, 0)); return; }
		}
		M.bFaced = true; M.IdleWait = 0; M.bIdleTimed = true;
		if (bFurn)                                                                    // sit (OpenSky furniture.md): entry side, root under the seat, the ActionActivate tree's entry idle
		{
			FFurniture Fu; GameFiles::Furniture(*B, Fu, &Game);
			const uint16 Sides = K->Entry & ~Fu.EntryOff.FindRef(M.Seat);              // NAM0 turns sides off
			const FVector3f S = SeatAt(*X, *K, false);
			const FVector D = FVector(M.Came.X - S.X, -(M.Came.Y - S.Y), 0).GetSafeNormal();   // UE: from the seat to where it came from (the route's last leg)
			const float Fa = FVector::DotProduct(D, Ah), Fr = FVector::DotProduct(D, Rt), Dot[4] = {Fa, -Fa, Fr, -Fr};   // front, behind, right, left
			float Most = -2; M.Entry = 0;
			for (int32 s = 0; s < 4; ++s) if ((Sides & (1 << s)) && Dot[s] > Most) { Most = Dot[s]; M.Entry = uint16(1 << s); }
			if (!M.Entry && (Sides & 16)) M.Entry = 16;                                // up only when no side is allowed (OpenSky's reading)
			if (bDrawn)
			{
				const FVector3f G = S + ShiftOf(M.Cell);
				FTransform T = P.Lead->GetComponentTransform(); T.SetLocation(FVector(G.X, -G.Y, G.Z) * GameXform::CM); T.SetRotation(FRotator(0, Want, 0).Quaternion());
				for (USkinnedMeshComponent* Q : P.Parts) Q->SetWorldTransform(T);
			}
			M.Pos = S; M.Sitting = 2;                                                   // GetSitting 2 while the tree picks
			const uint32 Id = IdleFor(0, M);
			M.Sitting = 3; Play(Id);                                                    // ponytail: 3 at once (no "loading" 1); no entry idle passes: stands on the seat
			UE_LOG(LogDovahWorld, Display, TEXT("AI %s: sits on %s seat %d (type %d, entry %d): %s"), *M.Name, *B->Edid, M.Seat, K->Type, M.Entry, Id ? *Game.Records.FindRef(Id).Edid : TEXT("no entry idle passes"));
		}
	}
	if (!M.bIdleTimed)                                                              // the clip the idle started (a tick later: the graph takes it on its tick)
	{
		M.bIdleTimed = true; float Len = 0;
		for (const FHkBehavior::FClip& C : P.Playing) if (C.Weight > 0.5f) if (const FHavok::FAnim* A = ClipFor(C.Path)) Len = FMath::Max(Len, A->Duration);
		M.IdleWait = FMath::Max(M.IdleWait, Len);
	}
	if ((M.IdleWait -= Dt) > 0) return;
	if (M.Sitting == 4)                                                             // up: the exit clip ended (or 1 s with none); the body did not move: 48 units out on the entry side (OpenSky furniture.md, its stand distance)
	{
		if (bDrawn && FMath::Abs(P.Moved - M.StandMoved) < 1.f && M.Entry && M.Entry != 16)
		{
			const FVector Out = (M.Entry == 1 ? Ah : M.Entry == 2 ? -Ah : M.Entry == 4 ? Rt : -Rt) * 48.f * GameXform::CM;
			for (USkinnedMeshComponent* Q : P.Parts) Q->SetWorldLocation(Q->GetComponentLocation() + Out);
		}
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: up from %s"), *M.Name, *B->Edid);
		M.Sitting = 0; M.Seat = -1; M.Entry = 0; M.bAtSpot = false;
		return;
	}
	if (bFurn) return;                                                              // seated: holds until the sandbox time is up (LeaveSpot)
	FIdleMarker Im; GameFiles::IdleMarker(*B, Im);
	const uint32 Id = PickIdle(Im.Idles, Im.Flags, M);
	Play(Id); M.IdleWait = FMath::Max(1.f, Im.Timer);                              // IDLT: seconds (game or real: unchecked)
	if (!Id) { static TSet<uint32> Told; if (!Told.Contains(X->Base)) { Told.Add(X->Base); UE_LOG(LogDovahWorld, Display, TEXT("AI %s: idle marker %s: none of its %d idles passes"), *M.Name, *B->Edid, Im.Idles.Num()); } }
}

int32 ADovahWorld::SeatFor(FMind& M, uint32 Spot)                                // which seat (OpenSky furniture.md): MNAM bit on, not held, keyed (FNMK) only with the NPC_ keyword; keyed first, then the nearest
{
	const FRef* X = Game.Refs.Find(Spot); const FRecordInfo* B = X ? Game.Records.Find(X->Base) : nullptr;
	const TArray<FNif::FMarker>* Mk = B ? SeatsOf(MarkersOf, *B) : nullptr;
	if (!Mk) return -1;
	FFurniture Fu; GameFiles::Furniture(*B, Fu, &Game);
	FActorRec Np; if (const FRecordInfo* Nr = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*Nr, Np);
	float Best = FLT_MAX; int32 Seat = -1;
	for (int32 k = 0; k < Mk->Num(); ++k)
	{
		if (k < 24 && !(Fu.Seats & (1u << k))) continue;
		if (Posers.ContainsByPredicate([&](const TSharedPtr<FPoser>& O) { return O->Mind && O->Mind.Get() != &M && O->Mind->Spot == Spot && O->Mind->Seat == k; })) continue;
		const uint32* Kw = Fu.SeatKeyword.Find(k);
		if (Kw && !Np.Keywords.Contains(*Kw)) continue;
		const float D = FVector3f::Dist(SeatAt(*X, (*Mk)[k], true), M.Pos) - (Kw ? 1e7f : 0.f);
		if (D < Best) { Best = D; Seat = k; }
	}
	if (Seat >= 0) M.SeatType = uint8((*Mk)[Seat].Type);
	return Seat;
}

bool ADovahWorld::LeaveSpot(FPoser& P)                                            // the spot's time is up: false while it still gets up (the next spot waits for the exit clip)
{
	FMind& M = *P.Mind;
	if (M.Sitting == 3)
	{
		M.Sitting = 4; M.StandMoved = P.Moved; M.IdleWait = 1;                     // GetSitting 4: the same tree picks the exit idle (ExitChair ...); none: 4 for 1 s (OpenSky idle-runtime.md)
		const uint32 Id = IdleFor(0, M);
		if (Id) { FPapVal Ret; float W = 0; QuestNative(TEXT("actor.playidle"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{Id, -1})}, Ret, W); M.bIdleTimed = false; }
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s: gets up: %s"), *M.Name, Id ? *Game.Records.FindRef(Id).Edid : TEXT("no exit idle passes"));
		return false;
	}
	if (M.Sitting) return false;                                                      // getting up (SpotIdle ends it)
	M.bAtSpot = false;
	return true;
}

// One actor's tick: pick the package (each game minute: unchecked), walk hidden routes, arrivals, doors, sandbox spots.
// Commanded allies (OpenSky magic-archetypes.md "Summon Creature", combat.md; CK wiki fSummonedCreature* settings). An
// actor whose script state names the player as `commanded_by` (the Summon Creature archetype writes it, DovahNatives.cpp) is calm
// to the player and keeps no packages; it walks back once fSummonedCreatureMaxFollowDist (300) from the player and stops
// fSummonedCreatureMinFollowDist (150) from it; it fights the nearest living hostile actor within 2048 units of the player (its graph's
// HitFrame lands the blow: weapon or race unarmed damage); dead, Die hides it after fSummonedCreatureFadeOutSeconds (no corpse).
// Foes fight back (OpenSky combat.md "Allies"): a hostile actor fights the nearest of the player and the player's allies;
// an ally nearer to it than the player (same cell) is walked to and struck here (its own Damage / Reach, as on the player); the
// player nearer again = the player's fight in Think. Knob DK_FOES_HIT_ALLIES=0: foes keep the player only.
// ponytail: player-led only (an NPC caster's summon stands); "detected" not checked for allies; a script's StartCombat at the player
// is not kept (no flag); archers keep the player; no fade shader (hidden at the end); walks at its own speed. Knob DK_ALLIES=0: off.
bool ADovahWorld::AllyTick(FPoser& P, float Dt)
{
	static const bool bOn = Knob(TEXT("DK_ALLIES"), 1) != 0, bFoes = Knob(TEXT("DK_FOES_HIT_ALLIES"), 1) != 0;
	if (!bOn || !P.Ref || !P.Mind) return false;
	auto IsAlly = [this](const FPoser& X) { const TMap<FString, FPapVal>* S = X.Ref ? StateOf(Quests.Get(), X.Ref) : nullptr; const FPapVal* B = S ? S->Find(TEXT("commanded_by")) : nullptr; return B && B->T == FPapVal::Obj && B->O.Form == PlayerRef; };
	const bool bAlly = IsAlly(P);
	FMind& M = *P.Mind;
	if (!bAlly && (!bFoes || !M.bHostile || M.bFlee || M.bOverride || P.bDead || P.Fly.Phase != 0 || M.ArrowProj.Speed > 0)) return false;
	if (P.bDead) return true;                                                      // its fade: Die
	if (bAlly) { M.bHostile = M.bFlee = false; M.Repick = 60; }                    // never turns on its caster; its packages wait
	ACharacter* Me = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	if (!Me || !P.Lead) return bAlly;
	static TMap<uint32, TPair<float, float>> Arms;                                  // per NPC_: reach, damage (as Provoke: weapon x fCombatDistance, else race unarmed DATA 15 / 16)
	if (!Arms.Contains(M.Npc))
	{
		FActorRec Rr; if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Rr);
		FWeapon W; const uint32 Wid = NpcWeapon(Game, M.Npc); const bool bW = Wid && Game.Records.Contains(Wid) && GameFiles::Weapon(Game.Records[Wid], W);
		Arms.Add(M.Npc, {bW ? CombatDistance * FMath::Max(0.1f, W.Reach) : (Rr.Stats.IsValidIndex(16) ? Rr.Stats[16] : CombatDistance), bW ? W.Damage : (Rr.Stats.IsValidIndex(15) ? Rr.Stats[15] : 0.f)});
	}
	const float ArmReach = bAlly ? Arms[M.Npc].Key * P.Lead->GetComponentScale().X : M.Reach, Damage = bAlly ? Arms[M.Npc].Value : M.Damage * (M.bPower ? 1.f + PowerBonus : 1.f);   // a foe: its own blow, as on the player (ponytail: the ally's armour and perks not read)
	static TMap<uint32, uint32> FoeOf; uint32& FoeRef = FoeOf.FindOrAdd(P.Ref);
	FPoser* Foe = nullptr; for (const TSharedPtr<FPoser>& X : Posers) if (X->Ref == FoeRef && FoeRef) Foe = X.Get();
	if (Foe && (Foe->bDead || !Foe->Mind || !(bAlly ? Foe->Mind->bHostile : IsAlly(*Foe)))) { Foe = nullptr; FoeRef = 0; }
	const FVector L = Me->GetActorLocation() / GameXform::CM; const FVector3f Pl = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell);
	static TMap<uint32, float> FoeLook;                                              // a foe with no ally picked looks for a nearer one twice a second (its own clock: the player fight ticks only outdoors)
	if (!bAlly && !Foe) { float& Lk = FoeLook.FindOrAdd(P.Ref); if ((Lk -= Dt) > 0) return false; Lk = 0.5f; M.CombatTick = 0; }
	if ((M.CombatTick -= Dt) <= 0)                                                 // twice a second: pick the foe, then the route (as the fight's command tick)
	{
		M.CombatTick = 0.5f;
		const float Join = 2048.f; float Best = Join * Join;                       // OpenSky combat.md: foes within 2048 of the player
		if (!bAlly) { Best = FMath::Min(Best, FVector3f::DistSquared(Pl, M.Pos)); Foe = nullptr; FoeRef = 0; }   // a foe: the nearest of the player and the allies, re-picked each tick
		if (!Foe) for (const TSharedPtr<FPoser>& X : Posers)
			if (X.Get() != &P && X->Mind && !X->bDead && X->Mind->Cell == M.Cell && (bAlly ? X->Mind->bHostile && FVector3f::DistSquared(X->Mind->Pos, Pl) < Join * Join : IsAlly(*X)))
				if (const float D = FVector3f::DistSquared(X->Mind->Pos, M.Pos); D < Best) { Best = D; Foe = X.Get(); FoeRef = X->Ref; }
		if (!bAlly && !Foe) { M.CombatTick = 0; return false; }                    // the player is nearest: the player's fight (Think) takes this tick
		const uint32 W = M.Cell ? 0 : Tamriel;
		auto Go = [&](const FVector3f& To, const TCHAR* What)
		{
			M.Goal = FMind::FGoal(); M.Goal.bOk = true; M.Goal.What = What; M.Goal.At = To; M.Proc = Foe || !bAlly ? TEXT("Combat") : TEXT("Follow");
			if (!Nav.Path(W, M.Pos, To, M.Route, nullptr, M.Cell) || M.Route.Num() < 2) M.Route = {M.Pos, To};   // no navmesh between: straight at it
			M.Next = 1; M.RouteCell = M.Cell; M.Door = 0;
		};
		const float ToPl = FVector2f::Distance(FVector2f(M.Pos), FVector2f(Pl));
		if (Foe) { if (FVector2f::Distance(FVector2f(M.Pos), FVector2f(Foe->Mind->Pos)) > ArmReach) Go(Foe->Mind->Pos, bAlly ? TEXT("its caster's foe") : TEXT("the player's ally")); else M.Route.Reset(); }
		else if (ToPl > Gf(TEXT("fSummonedCreatureMaxFollowDist"), 300.f) || (M.Route.Num() && ToPl > Gf(TEXT("fSummonedCreatureMinFollowDist"), 150.f)))
			Go(Pl + (M.Pos - Pl).GetSafeNormal2D() * Gf(TEXT("fSummonedCreatureMinFollowDist"), 150.f), TEXT("its caster"));
		else if (M.Route.Num()) M.Route.Reset();
	}
	if (Foe && Foe->Lead && !M.Route.Num() && P.Beh)                               // in reach: face the foe, swing, its HitFrame lands
	{
		const FVector To = Foe->Lead->GetComponentLocation() - P.Lead->GetComponentLocation();
		const float Want = FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)) + 90.f, Now = P.Lead->GetComponentRotation().Yaw;   // as the fight's facing (Think)
		const float Step = FMath::Clamp(FMath::FindDeltaAngleDegrees(Now, Want), -M.TurnRate * Dt, M.TurnRate * Dt);
		for (USkinnedMeshComponent* K : P.Parts) K->SetWorldRotation(FRotator(0, Now + Step, 0));
		if ((M.AttackWait -= Dt) <= 0) { M.AttackWait = FMath::FRandRange(0.9f, 2.f) * CombatStyleOf(Game, M.Npc).Wait(); P.Beh->Event(P.Run, TEXT("attackStart")); }
		if (P.Run.Fired.ContainsByPredicate([&P](int32 e) { return P.Beh->EventNames.IsValidIndex(e) && P.Beh->EventNames[e] == TEXT("HitFrame"); }) && To.Size2D() <= (ArmReach + 40.f) * GameXform::CM)   // ponytail: 40 units for the foe's body
		{
			if (Foe->Health < 0) { FActorRec Fn; if (const FRecordInfo* R = Game.Records.Find(Foe->Mind->Npc)) GameFiles::ActorRec(*R, Fn); Foe->Health = Fn.Health; }   // as HitActor: NPC_ DNAM at the first hit
			Foe->Health -= Damage;
			UE_LOG(LogDovahWorld, Display, TEXT("AI %s (%s) hits %s for %.0f, health %.0f"), *M.Name, bAlly ? TEXT("summon") : TEXT("foe"), *Foe->Mind->Name, Damage, Foe->Health);
			if (Foe->Health <= 0) { Die(*Foe); if (Foe->bDead) Foe->Mind.Reset(); FoeRef = 0; }
		}
	}
	return true;
}

static TSet<uint32> GLanded;                                                     // actors whose blow just landed on the player (Think's combat lines)

void ADovahWorld::Think(FPoser& P, float Dt)
{
	FrameSplit::Lap(TEXT("AI body"));   // books the previous actor's last part (body + graph, after "AI walk")
	if (bCover && Knob(TEXT("DK_COVER_AI"), 1) != 0) return;   // author's choice, 2026-11-09: nobody walks while a loading screen is up (the cart ride starts when it lifts, as the real intro's 5-7 s after New Game); DK_COVER_AI=0: they walk
	if (PlayerMount && P.Ref == PlayerMount) return;   // the ridden horse runs no package (OpenSky riding.md: taken from its AI packages while ridden)
	FMind& M = *P.Mind;
	if (Rides.Contains(P.Ref) || PendingRides.Contains(P.Ref)) { M.bMoving = false; M.Route.Reset(); return; }   // vehicle owns the root and seat pose; no walking / moveStop over its idle
	if (const TMap<FString, FPapVal>* Dk = P.Ref && !P.bDead ? StateOf(Quests.Get(), P.Ref) : nullptr; Dk && Dk->FindRef(TEXT("deferred_dead")).Truth() && !Dk->FindRef(TEXT("deferred_kill")).Truth()) { Die(P); if (P.bDead) return; }   // EndDeferredKill after the killing blow: dies now (Die)
	if (const TMap<FString, FPapVal>* Ai = P.Ref ? StateOf(Quests.Get(), P.Ref) : nullptr; Ai && Knob(TEXT("DK_AI_FLAGS"), 1) != 0)   // knob DK_AI_FLAGS=0: these two ignored
	{
		const FPapVal* En = Ai->Find(TEXT("enableai"));
		if ((En && !En->Truth()) || Ai->FindRef(TEXT("isbleedingout")).Truth()) { M.Route.Reset(); M.bHostile = false; return; }   // EnableAI(false) (CK wiki: no packages, no combat; IsAIEnabled reads the same flag) / kneeling in bleedout (Die)
	}
	if (KnockTick(P, Dt)) return;                                                // knocked down: lies until it gets up (no packages, no fight)
	// Influence archetypes in the combat loop (OpenSky magic-archetypes.md; numbers as DovahNatives' level gate: 6 Calm,
	// 7 Demoralize, 8 Frenzy, 21 Paralysis, 24 Turn Undead, 38 Rally, xEdit MGEF enum, unproven here). Calm: leaves the fight and
	// does not start one (GCalm, read by the hostility test below); Frenzy: fights (ours fight only the player); Demoralize / Turn
	// Undead: flee; Rally: never flees; Paralysis: stands still. ponytail: Etherealize (no number) and the paralysed player not done.
	// Knob DK_INFLUENCE=0: off.
	static TSet<uint32> GCalm;
	if (Quests && P.Ref && Knob(TEXT("DK_INFLUENCE"), 1) != 0)
	{
		static TMap<uint32, uint32> ArchOf;                                        // MGEF -> archetype (read once)
		bool bCalm = false, bFrenzy = false, bFear = false, bRally = false, bPara = false;
		for (const TPair<FPapObj, FQuestRun::FEffect>& E : Quests->Effects)
		{
			if (E.Value.Target != P.Ref || E.Value.bOff) continue;
			uint32* A = ArchOf.Find(E.Value.Mgef);
			if (!A) { FMagicEffect Mfx; const FRecordInfo* Mr = Game.Records.Find(E.Value.Mgef); A = &ArchOf.Add(E.Value.Mgef, Mr && GameFiles::MagicEffect(*Mr, Mfx) ? Mfx.Archetype : 0); }
			bCalm |= *A == 6; bFear |= *A == 7 || *A == 24; bFrenzy |= *A == 8; bPara |= *A == 21; bRally |= *A == 38;
		}
		if (bCalm) GCalm.Add(P.Ref); else GCalm.Remove(P.Ref);
		if (bPara) { M.Route.Reset(); return; }                                    // stands still: no packages, no swings (ponytail: no paralysis pose / ragdoll)
		if (bCalm && (M.bHostile || M.bFlee)) { M.bHostile = M.bFlee = false; M.Route.Reset(); M.Repick = 0; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: calmed, leaves the fight"), *M.Name); }
		else if (bFrenzy && !M.bHostile && !P.bDead) { M.bHostile = true; M.bFlee = false; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: frenzied, attacks"), *M.Name); }
		if (bFear && !bRally && !M.bFlee && !bCalm) { M.bFlee = true; M.Route.Reset(); }
		if (bRally) M.bFlee = false;
	}
	if (P.Lead && !P.bDead && !P.Rag && P.Loose.IsEmpty() && P.Fly.Phase == 0 && Knob(TEXT("DK_NPC_WATER"), 1) != 0)   // a current pushes a swimming NPC (WaterPush, OpenSky water-physics.md); not a harnessed horse (Loose parts: the cart's) or a flyer; knob DK_NPC_WATER=0: off
	{
		FTransform X = P.Lead->GetComponentTransform(); const FVector Feet = X.GetLocation(); float Top; bool bKnock = false;
		WaterFlow(Feet, Top);
		if (Top != FLT_MAX && Top - Feet.Z > 90 * GameXform::CM)                  // swimming: deeper than the player's swim depth (DovahPlayer)
		{
			const FVector Push = WaterPush(Feet, FVector::ZeroVector, M.Speed * GameXform::CM, true, Gf(TEXT("fWaterKnockdownSizeNormal"), 0.75f), bKnock);   // ponytail: its own velocity not measured (zero), every race Normal size
			if (!Push.IsNearlyZero()) { X.AddToTranslation(FVector(Push.X, Push.Y, 0) * Dt); for (USkinnedMeshComponent* K : P.Parts) K->SetWorldTransform(X); }
		}
	}
	BeastTick(P);                                                                  // Actor.SetRace: the body of the new race (werewolf, vampire lord ...)
	if (P.Lead && M.BodyIn == M.Cell) { const FVector L = P.Lead->GetComponentLocation() / GameXform::CM; M.Pos = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell); }   // drawn: the body is where it is
	static const bool bSitEv = Knob(TEXT("DK_SIT_EVENTS"), 1) != 0;
	if (bSitEv && Quests && P.Ref)   // OnSit / OnGetUp (Actor Script, CK wiki) to its scripts, OnActivate to the furniture it sat on (OpenSky furniture.md); knob DK_SIT_EVENTS=0: none
	{
		static TMap<uint32, TPair<uint8, uint32>> WasSat; TPair<uint8, uint32>& Was = WasSat.FindOrAdd(P.Ref);
		if (Was.Key != 3 && M.Sitting == 3 && M.Spot) { Quests->Event(FPapObj{M.Spot, -1}, TEXT("OnActivate"), {FPapVal::Of(FPapObj{P.Ref, -1})}); Quests->Event(FPapObj{P.Ref, -1}, TEXT("OnSit"), {FPapVal::Of(FPapObj{M.Spot, -1})}); Was.Value = M.Spot; }
		else if (Was.Key == 3 && M.Sitting != 3 && Was.Value) Quests->Event(FPapObj{P.Ref, -1}, TEXT("OnGetUp"), {FPapVal::Of(FPapObj{Was.Value, -1})});
		Was.Key = M.Sitting;
	}
	// Speaker focus (OpenSky dialogue-camera.md): the NPC the player talks to (TalkingTo) stops walking, holds its package
	// and turns its body to the player at its turn rate (not at a sandbox spot: the head tracks); seated on furniture with the FURN
	// record flag 0x10000000 Must Exit To Talk (unproven) it gets up first (LeaveSpot). Released: a fresh package pick at once.
	// Knob DK_SPEAKER_FOCUS=0.
	static const bool bFocus = Knob(TEXT("DK_SPEAKER_FOCUS"), 1) != 0;
	static uint32 Focused = 0;
	if (bFocus && P.Ref && Focused == P.Ref && TalkingTo != P.Ref) { Focused = 0; M.Repick = 0; }
	if (bFocus && P.Ref && TalkingTo == P.Ref && !M.bHostile && !P.bDead)
	{
		if (Focused != P.Ref && M.Sitting == 3 && M.Spot) if (const FRef* X = Game.Refs.Find(M.Spot)) if (const FRecordInfo* B = Game.Records.Find(X->Base); B && B->Sig == TEXT("FURN") && (B->Flags & 0x10000000)) LeaveSpot(P);
		Focused = P.Ref; M.Route.Reset(); M.Repick = FMath::Max(M.Repick, 1.f);
		if (M.Sitting == 0)
		{
			ACharacter* Pl = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
			if (Pl && P.Lead && !M.Spot)
			{
				const FVector To = Pl->GetActorLocation() - P.Lead->GetComponentLocation();
				const float Want = FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)) + 90.f, Now = P.Lead->GetComponentRotation().Yaw;   // as the fight's facing (below)
				const float Step = FMath::Clamp(FMath::FindDeltaAngleDegrees(Now, Want), -M.TurnRate * Dt, M.TurnRate * Dt);
				for (USkinnedMeshComponent* K : P.Parts) K->SetWorldRotation(FRotator(0, Now + Step, 0));
			}
			if (P.Beh)                                                                 // stand: the walk's tail below, with no route
			{
				for (const TCHAR* V : {TEXT("Speed"), TEXT("SpeedSampled"), TEXT("HorseSpeedSampled")}) P.Beh->SetVar(P.Run, V, 0);
				if (M.bMoving) { M.bMoving = false; M.bSent = false; M.SentFor = 0; }
				if (!M.bSent) M.bSent = P.Beh->Event(P.Run, TEXT("moveStop")) > 0;
			}
			return;
		}
	}
	if (AllyTick(P, Dt)) return;                                                   // a summoned / commanded actor follows and fights for its caster (below)
	if ((!M.bHostile || M.Lists[0]) && !M.bFlee && M.Favor < 2 && M.Proc != TEXT("Confront") && (M.Repick -= Dt * TimeScale) <= 0) { M.Repick = 60; Choose(M); }   // a fighter with a combat override list (ECOR) picks from it; a follower's favour and a guard's walk hold its packages
	if (M.Repick == 60.f) M.Repick = RepickEvery();                               // just reset above: every 15 game min (Procedures.cpp; DK_REPICK_15=0 keeps 60)
	ACharacter* Me = Cast<ACharacter>(UGameplayStatics::GetPlayerPawn(GetWorld(), 0));
	FrameSplit::Lap(TEXT("AI early"));
	if (Me && !P.bDead && PlayerIn == M.Cell && M.BodyIn != FMind::Hidden && (M.DetectFor += Dt) >= 0.25f
		&& [] { static uint64 Frame = 0; static int32 Done = 0; if (GFrameCounter != Frame) { Frame = GFrameCounter; Done = 0; } return Done++ < 8; }())   // 2026-11-13: at most 8 checks a frame (OpenSky's 8 pairs a step): all actors' timers ran in step, so every check landed in one frame (40-96 ms freezes); the rest wait a frame with their time kept. ponytail: every 0.25 s per drawn actor near the player; OpenSky slices 8 pairs per 1/60 s step, 64 pairs at most
	{
		DetectPlayer(P, M.DetectFor);
		const FPackage* Cur = Game.Packages.Find(M.Pack);
		int32 Engaged = 0; for (const TSharedPtr<FPoser>& X : Posers) Engaged += X->Mind && !X->bDead && X->Mind->bHostile;
		if (!M.bHostile && !M.bFlee && !GCalm.Contains(P.Ref) && M.Detect >= DetectedLevel && Av[0] > 0 && Engaged < 8 && !(Cur && (Cur->Flags & 0x100000)) && Knob(TEXT("DK_HOSTILITY"), 1) != 0 && HostileOnSight(M))
			Provoke(P, TEXT("hostile on sight: it detected the player"), true);   // OpenSky combat.md "Entering a fight": at most 8 engaged; a package with Ignore Combat (PKDT bit 20, proven: xEdit wbPackageFlags) never engages
		GuardTick(P, M.DetectFor); SocialTick(P, M.DetectFor);
		M.DetectFor = 0;
	}
	FrameSplit::Lap(TEXT("AI detect"));
	FavorTick(P, Dt);
	if (FlyTick(P, Dt)) return;                                                    // a dragon in the air: the flight moves it (DovahTown.cpp)
	if (M.bHostile && Av[0] <= 0) { M.bHostile = false; M.Route.Reset(); M.Repick = 0; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: the player is down, back to its packages"), *M.Name); }   // ponytail: the exe's own after-combat rules
	// AI spell use (OpenSky ai-spell-use.md, combat-behavior.md "Swing or spell"): read the first time the fight asks: NPC_ + race
	// SPLO, leveled spell lists rolled at level 1, kept when a spell (SPIT type 0), aimed (delivery 2), fire-and-forget or
	// concentration (proven: xEdit SPEL, wbCastEnum, wbDeliveryEnum) with a hostile effect (MGEF DATA flag bit 0). The pick: the
	// dearest it can afford and reach (ties: list order). ponytail: right hand only, first effect, no CSTY, no ACBS Use Spell List.
	const FCombatStyle Cs = CombatStyleOf(Game, M.Npc);                          // its CSTY scales the attack gap, block and cast chances (above)
	FSpell Sp; int32 Sn = -1; float SpD = 0;
	if (M.bHostile && !M.bOverride && Me && P.Lead && M.ArrowProj.Speed <= 0)
	{
		if (!M.bSpellsRead)
		{
			M.bSpellsRead = true; FActorRec Nr, Rr; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, Nr); if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Rr);
			TArray<TPair<uint32, int32>> All; FRandomStream Rs(int32(M.Ref)); for (uint32 S : Nr.Spells) GameFiles::Roll(Game, S, 1, 1, Rs, All, 0); for (uint32 S : Rr.Spells) All.Add({S, 1});
			for (const TPair<uint32, int32>& S : All)
			{
				FSpell F; const FRecordInfo* R = Game.Records.Find(S.Key);
				if (!R || R->Sig != TEXT("SPEL") || !GameFiles::Spell(*R, F) || F.Type != 0 || F.Delivery != 2 || F.CastType == 0 || F.Effects.IsEmpty()) continue;
				if (!F.Effects.ContainsByPredicate([&](const FSpell::FEffect& X) { FMagicEffect Fx; const FRecordInfo* Mr = Game.Records.Find(X.Mgef); return Mr && GameFiles::MagicEffect(*Mr, Fx) && (Fx.Flags & 1); })) continue;
				M.Spells.AddUnique(S.Key);
				FMagicEffect Mfx; const FRecordInfo* Mr = Game.Records.Find(F.Effects[0].Mgef); const FRecordInfo* Pr = Mr && GameFiles::MagicEffect(*Mr, Mfx) ? Game.Records.Find(Mfx.Projectile) : nullptr;
				if (Pr && !Pr->Model.IsEmpty()) StartModel(MeshPath(Pr->Model));      // its projectile's model, drawn when it flies
			}
			M.Magicka = M.MagickaMax = Nr.Magicka; M.MagickaRegen = Rr.Stats.IsValidIndex(13) ? Rr.Stats[13] : 0;   // NPC_ DNAM magicka (as Provoke's stamina), race regen %/s
			if (M.Spells.Num()) UE_LOG(LogDovahWorld, Display, TEXT("AI %s: %d combat spells of %d known, magicka %.0f"), *M.Name, M.Spells.Num(), All.Num(), M.Magicka);
		}
		SpD = FVector::Dist(P.Lead->GetComponentLocation(), Me->GetActorLocation()) / GameXform::CM;
		const bool bAdvance = Knob(TEXT("DK_ADVANCE"), 1) != 0;                   // fAIUseWeaponDistance / fCombatAbsoluteMaxRangeMult / fCombatCurrentWeaponAbsoluteMaxRangeMult (OpenSky combat-behavior.md). Knob DK_ADVANCE=0: off
		if (bAdvance && SpD > Gf(TEXT("fAIUseWeaponDistance"), 15000.f)) SpD = 1e9f;   // no spell at a target past fAIUseWeaponDistance (every range test below fails)
		const FVector3f CostG(Gf(TEXT("fMagicCasterSkillCostMult"), 1.f), Gf(TEXT("fMagicCasterSkillCostBase"), 0.005f), Gf(TEXT("fMagicSkillCostScale"), 0.65f));
		for (int32 i = 0; i < M.Spells.Num(); ++i) { FSpell F; const FRecordInfo* R = Game.Records.Find(M.Spells[i]); const bool bOk = R && GameFiles::Spell(*R, F); if (bOk) NpcCost(Game, M.Npc, F, CostG); if (bOk && F.Cost <= M.Magicka && SpD <= (F.Range > 0 ? F.Range : 4000.f) && (Sn < 0 || F.Cost > Sp.Cost)) { Sn = i; Sp = F; } }   // SPIT range, else 4,000 (OpenSky's aimed limit)
		if (M.CastFor < 0 || Gf(TEXT("bRegenNPCMagickaDuringCast"), 0) != 0 || Knob(TEXT("DK_NPC_COST"), 1) == 0)   // no magicka regen while it casts (bRegenNPCMagickaDuringCast, false: OpenSky spellcasting.md)
			M.Magicka = FMath::Min(M.MagickaMax, M.Magicka + M.MagickaMax * M.MagickaRegen / 100.f * CombatRegen[1] * Dt);
		if (P.Ref && Sn >= 0 && M.CastFor < 0)                                      // out of reach it casts with the style's ranged cast chance, rolled once per approach (OpenSky); back in reach = a new approach
		{
			if (SpD > M.Reach) { int8& A = GCastApproach.FindOrAdd(P.Ref); if (!A) A = FMath::FRand() < Cs.CastOut() ? 1 : 2; if (A == 2 && !(bAdvance && SpD > M.Reach * Gf(TEXT("fCombatAbsoluteMaxRangeMult"), 4.f))) Sn = -1; }   // 2: closes in and swings; a closer still casts past reach x fCombatAbsoluteMaxRangeMult (OpenSky combat-behavior.md)
			else GCastApproach.Remove(P.Ref);
		}
		// Self-heal (OpenSky combat-behavior.md): under iAICombatRestoreHealthPercentage % health, the costliest affordable self heal:
		// SPEL delivery 0 Self, an effect of archetype 0 Value Modifier on actor value 24 Health, not hostile (0 and 24: unproven).
		// ponytail: the heal lands at once (magnitude x duration, at least 1 s), no cast clip or hand art. Knob DK_NPC_HEAL=0: off.
		static TMap<uint32, TArray<uint32>> HealsOf;                                  // NPC_ -> its self heals (read once)
		if (P.Health >= 0 && Knob(TEXT("DK_NPC_HEAL"), 1) != 0)
		{
			if (!HealsOf.Contains(M.Npc))
			{
				TArray<uint32>& Hs = HealsOf.Add(M.Npc); FActorRec Nr, Rr; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, Nr); if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Rr);
				TArray<TPair<uint32, int32>> All; FRandomStream Rs(int32(M.Ref)); for (uint32 S : Nr.Spells) GameFiles::Roll(Game, S, 1, 1, Rs, All, 0); for (uint32 S : Rr.Spells) All.Add({S, 1});
				for (const TPair<uint32, int32>& S : All)
				{
					FSpell F; const FRecordInfo* R = Game.Records.Find(S.Key);
					if (R && R->Sig == TEXT("SPEL") && GameFiles::Spell(*R, F) && F.Type == 0 && F.Delivery == 0 && F.Effects.ContainsByPredicate([&](const FSpell::FEffect& X) { FMagicEffect Fx; const FRecordInfo* Mr = Game.Records.Find(X.Mgef); return Mr && GameFiles::MagicEffect(*Mr, Fx) && Fx.Archetype == 0 && Fx.ActorValue == 24 && !(Fx.Flags & 1); })) Hs.AddUnique(S.Key);
				}
			}
			FActorRec Nh; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, Nh);
			const float Full = Nh.Health > 0 ? float(Nh.Health) : 0.f;
			if (Full > 0 && P.Health < Full * Gf(TEXT("iAICombatRestoreHealthPercentage"), 60) / 100.f)
			{
				FSpell Best; uint32 BestId = 0;
				for (uint32 H : HealsOf[M.Npc]) { FSpell F; if (const FRecordInfo* R = Game.Records.Find(H); R && GameFiles::Spell(*R, F) && F.Cost > 0 && F.Cost <= M.Magicka && (!BestId || F.Cost > Best.Cost)) { Best = F; BestId = H; } }
				if (BestId)
				{
					float Heal = 0; for (const FSpell::FEffect& X : Best.Effects) Heal += X.Magnitude * FMath::Max(1.f, float(X.Duration));
					M.Magicka -= Best.Cost; P.Health = FMath::Min(Full, P.Health + Heal);
					UE_LOG(LogDovahWorld, Display, TEXT("AI %s: heals itself with %s (+%.0f, health %.0f / %.0f)"), *M.Name, *Game.Records.FindRef(BestId).Edid, Heal, P.Health, Full);
				}
			}
		}
	} else M.CastFor = -1;                                                       // a cast is dropped in one place: out of the fight
	if ((M.bHostile || M.bFlee) && !M.bOverride && !M.Cell && Me && (M.CombatTick -= Dt) <= 0)       // fight or run: steer at / away from the player twice a second (ponytail: no combat style)
	{
		M.CombatTick = 0.5f;
		const FVector Pl = Me->GetActorLocation() / GameXform::CM; FVector3f Pg(Pl.X, -Pl.Y, Pl.Z);
		{                                                                          // line of sight from its eyes (120 units up) to the player: walls block (game: unseen = combat state 2, searching)
			FHitResult Sh; FCollisionQueryParams Sq; Sq.AddIgnoredActor(Me);
			const FVector Eye = (P.Lead ? P.Lead->GetComponentLocation() : FVector(M.Pos.X, -M.Pos.Y, M.Pos.Z) * GameXform::CM) + FVector(0, 0, 120 * GameXform::CM);
			M.bSees = !GetWorld()->LineTraceSingleByChannel(Sh, Eye, Me->GetActorLocation(), ECC_WorldStatic, Sq);
			if (M.bSees && PlayerHidden && M.LastSeen != FVector3f::ZeroVector) M.bSees = false;   // lost by the stealth points (DovahTown; never before a first sighting)
			if (M.bSees) { M.LastSeen = Pg; M.Unseen = 0; } else { Pg = M.LastSeen; M.Unseen += 0.5f; }   // unseen: goes to where it last saw the player (ponytail: the exe's search and detection rules not copied)
			if (M.bHostile && M.Unseen >= 22.f) { M.bHostile = false; M.Route.Reset(); M.Repick = 0; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: lost the player for %.0f s, back to its packages"), *M.Name, M.Unseen); return; }   // measured (bandit, player 2500 away out of sight): fights ~10 s, searches ~12 s, out of combat at ~22 s
		}
		const FVector Bu = P.Lead ? P.Lead->GetComponentLocation() / GameXform::CM : FVector(M.Pos.X, -M.Pos.Y, M.Pos.Z);   // where the body really stands (it walks by root motion, behind its route)
		const float D = FVector2f::Distance(FVector2f(Bu.X, -Bu.Y), FVector2f(Pg));
		if (M.bFlee && D > FleeDistance + 400.f && Knob(TEXT("DK_FLEE_BREAK"), 1) != 0)   // past the flee distance + 400 it leaves the fight (OpenSky combat-behavior.md "Fleeing"); knob DK_FLEE_BREAK=0: runs on, as before
		{ M.bFlee = false; M.Route.Reset(); M.Repick = 0; UE_LOG(LogDovahWorld, Display, TEXT("AI %s: fled %.0f units, leaves the fight"), *M.Name, D); return; }
		FActorRec Race, Mv; if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Race);
		const uint32* Rn = Race.Moves.Find(TEXT("RNMV"));
		const uint32 Def = DefaultMovt(Game.Records);
		if (const FRecordInfo* R = Game.Records.Find(Rn ? *Rn : Def)) GameFiles::ActorRec(*R, Mv);
		M.Speed = Mv.Speeds.Num() > 5 ? Mv.Speeds[5] : 370.f;                     // its run (MOVT Forward Run)
		const bool bBow = M.ArrowProj.Speed > 0;
		const float Away = M.bFlee ? FleeDistance : bBow && D < M.Reach * 0.9f ? M.Reach : 0;   // runs to fCombatFleeDistanceExterior (by name, unmeasured); an archer backs off to its stand-off (measured: holds 1000-1060 = fCombatRangedDistance 1024)
		const float Hold = Knob(TEXT("DK_ADVANCE"), 1) != 0 && M.AttackWait > Dt && !bBow ? Gf(TEXT("fCombatCurrentWeaponAbsoluteMaxRangeMult"), 1.25f) : 1.f;   // waiting for its next swing it holds within reach x 1.25 (OpenSky combat-behavior.md)
		if ((Away > 0 && D < Away) || (D > M.Reach * Hold && (Sn < 0 || !M.bSees)))   // a caster with a spell that reaches stands and casts (ranged cast chance 1); else closes in to its reach (measured: iron sword swings start 139-155 apart)
		{
			M.Goal = FMind::FGoal(); M.Goal.bOk = true; M.Goal.What = Away > 0 ? TEXT("away from the player") : TEXT("the player");
			M.Goal.At = Away > 0 ? Pg + (M.Pos - Pg).GetSafeNormal2D() * Away : Pg; M.Proc = M.bFlee ? TEXT("Flee") : TEXT("Combat");
			if (!Nav.Path(Tamriel, M.Pos, M.Goal.At, M.Route) || M.Route.Num() < 2) M.Route = {M.Pos, M.Goal.At};   // same navmesh piece: straight at it
			M.Next = 1; M.RouteCell = 0; M.Door = 0;
		}
		else if (M.Route.Num()) M.Route.Reset();                                   // in reach: stand and swing
		if (M.bMoving && M.Route.Num() && FMath::IsNearlyEqual(P.Moved, M.StallAt, 1.f)) { M.bSent = false; M.SentFor = 0; }   // a fighter whose graph dropped its walk (drawing, staggered): moveStart again (unchecked: when the exe resends)
		M.StallAt = P.Moved;
		static float LogAt = 0; if ((LogAt -= 0.5f) <= 0) { LogAt = 2; UE_LOG(LogDovahWorld, Display, TEXT("AI %s %s: %.0f game units from the player (reach %.0f), route %d points, moving %d, body walked %.0f"), *M.Name, M.bFlee ? TEXT("runs") : TEXT("fights"), D, M.Reach, M.Route.Num(), M.bMoving, P.Moved / GameXform::CM); }
	}
	if (M.bHostile && !M.bOverride && M.bSees && Me && P.Lead && !P.bDead && !M.Route.Num())     // in reach and in sight: face the player, swing (ponytail: every 2 s), its own HitFrame lands the blow
	{
		const FVector To = Me->GetActorLocation() - P.Lead->GetComponentLocation();
		const float Want = FMath::RadiansToDegrees(FMath::Atan2(To.Y, To.X)) + 90.f, Now = P.Lead->GetComponentRotation().Yaw;   // the body faces game +y = UE -y (as the player's)
		const float Step = FMath::Clamp(FMath::FindDeltaAngleDegrees(Now, Want), -M.TurnRate * Dt, M.TurnRate * Dt);
		for (USkinnedMeshComponent* K : P.Parts) K->SetWorldRotation(FRotator(0, Now + Step, 0));
		if (M.ArrowProj.Speed > 0 && P.Beh)                                          // a bow: draw, hold, release an arrow at the player's middle
		{                                                                          // measured (bandit, hunting bow, 1243 units): draw 1.4-1.8 s, hold 0.2-1.1 s, a shot every 3.2-3.6 s, 3 of 12 hit a still player
			if (M.BowDraw < 0 && (M.AttackWait -= Dt) <= 0) { M.BowDraw = 0; M.BowHold = 1.5f + FMath::FRandRange(BowHoldMin, BowHoldMax); P.Beh->Event(P.Run, TEXT("bowAttackStart")); }   // draw 1.5 s (measured) + hold fCombatRangedAttackHoldTimeMin..Max
			else if (M.BowDraw >= 0 && (M.BowDraw += Dt) >= M.BowHold)
			{
				M.BowDraw = -1; M.AttackWait = FMath::FRandRange(0.4f, 1.2f); P.Beh->Event(P.Run, TEXT("BowRelease"));   // measured: release to next draw 0.4-1.2 s
				const FVector From = P.Lead->GetComponentLocation() + FVector(0, 0, 150) + To.GetSafeNormal2D() * 40.f;
				Shoot(From, FMath::VRandCone((Me->GetActorLocation() - From).GetSafeNormal(), FMath::DegreesToRadians(4.f)), M.ArrowProj, M.ArrowModel, M.ArrowDamage, true);   // ponytail: 4-degree cone fitted to 1 in 4 hits at 1243; fCombatRangedAimVariance 0.9's rule unknown
				UE_LOG(LogDovahWorld, Display, TEXT("AI %s shoots at the player (%.0f game units)"), *M.Name, To.Size() / GameXform::CM);
			}
		}
		else if (P.Beh && (M.CastFor >= 0 || (Sn >= 0 && M.AttackWait <= Dt && (SpD > M.Reach || FMath::FRand() < Cs.CastIn()))))   // a spell: out of reach by the approach roll above, in reach by the style's cast chance (base 0.5: OpenSky combat-behavior.md Settings)
		{
			if (M.CastFor < 0) { M.CastFor = 0; M.CastSpell = M.Spells[Sn]; P.Beh->Event(P.Run, TEXT("BeginCastRight")); P.Beh->Event(P.Run, Sp.CastType == 2 ? TEXT("MRh_SpellAimedConcentrationStart") : TEXT("MRh_SpellAimedStart")); }   // the player's cast events (unchecked on NPC graphs)
			FSpell F; FMagicEffect Mfx; FProjectile Pj; const FRecordInfo* Cr = Game.Records.Find(M.CastSpell);
			if (Cr && GameFiles::Spell(*Cr, F)) NpcCost(Game, M.Npc, F, FVector3f(Gf(TEXT("fMagicCasterSkillCostMult"), 1.f), Gf(TEXT("fMagicCasterSkillCostBase"), 0.005f), Gf(TEXT("fMagicSkillCostScale"), 0.65f)));
			if (const FRecordInfo* Mr = F.Effects.Num() ? Game.Records.Find(F.Effects[0].Mgef) : nullptr) GameFiles::MagicEffect(*Mr, Mfx);
			const FRecordInfo* Pr = Game.Records.Find(Mfx.Projectile); if (Pr) GameFiles::Projectile(*Pr, Pj);
			const float Was = M.CastFor, Mag = F.Effects.Num() ? F.Effects[0].Magnitude : 0.f; M.CastFor += Dt;
			const FVector From = P.Lead->GetComponentLocation() + FVector(0, 0, 120 * GameXform::CM) + To.GetSafeNormal2D() * 40.f;   // from its eyes at the player's middle (OpenSky)
			if (F.CastType == 1 && Was < F.ChargeTime && M.CastFor >= F.ChargeTime)  // fire-and-forget: its PROJ at the charge's end (no speed: lands at once)
			{
				M.Magicka = FMath::Max(0.f, M.Magicka - F.Cost);
				if (Pj.Speed > 0) Shoot(From, (Me->GetActorLocation() - From).GetSafeNormal(), Pj, Pr && !Pr->Model.IsEmpty() ? MeshPath(Pr->Model) : FString(), Mag, true); else Av[0] = FMath::Max(0.f, Av[0] - Mag);
				UE_LOG(LogDovahWorld, Display, TEXT("AI %s casts %s at the player (%.0f game units, magnitude %.0f, magicka left %.0f)"), *M.Name, Cr ? *Cr->Edid : TEXT("?"), SpD, Mag, M.Magicka);
			}
			else if (F.CastType == 2 && M.CastFor >= F.ChargeTime) { Av[0] = FMath::Max(0.f, Av[0] - Mag * Dt); M.Magicka = FMath::Max(0.f, M.Magicka - F.Cost * Dt); }   // concentration: magnitude and cost a second, as the player's
			if (!Cr || M.CastFor >= F.ChargeTime + (F.CastType == 2 ? 1.5f : 0.f) || M.Magicka <= 0)   // held 1.5 s (OpenSky's held spell time)
			{ M.CastFor = -1; M.AttackWait = FMath::FRandRange(0.9f, 2.f); P.Beh->Event(P.Run, TEXT("MRh_SpellRelease_Event")); P.Beh->Event(P.Run, TEXT("MagicCastStop")); }
		}
		else if ((M.AttackWait -= Dt) <= 0 && P.Beh)                                 // next swing (measured: 0.75-2.7 s apart, mean 1.4; ponytail: a random gap, not the exe's fCombatAttackChance* / CSTY Offensive Mult rule)
		{
			M.AttackWait = FMath::FRandRange(0.9f, 2.f) * Cs.Wait();                  // x the style's 0.5 / offensive (0.5..2)
			M.bPower = M.Stamina > 0 && FMath::FRand() * 100.f < PowerChance;          // fAIPowerAttackNPCChance % with stamina left (measured: 3 of 24 swings, none at 0 stamina)
			if (M.bPower) { M.Stamina = FMath::Max(0.f, M.Stamina - M.PowerCost); M.SinceStamina = 0; }
			P.Beh->Event(P.Run, M.bPower ? TEXT("attackPowerStartForward") : TEXT("attackStart"));
		}
	}
	if (P.Ref)   // the swing time the conditions read (IsAttacking, GetAttackState) and the NPC block phase (OpenSky combat-behavior.md)
	{
		FNpcFight& F = GNpcFight.FindOrAdd(P.Ref);
		const bool bMelee = M.bHostile && M.ArrowProj.Speed <= 0 && P.Beh && !P.bDead;
		if (bMelee && M.AttackWait > F.LastWait + 0.05f && F.LastCast < 0 && M.CastFor < 0)   // a swing started this tick (its gap was just rolled)
		{
			F.SwingAt = GetWorld()->GetTimeSeconds();
			static const float Chance = Knob(TEXT("DK_NPC_BLOCK"), 0.35f);          // block chance once per attack gap (OpenSky); knob DK_NPC_BLOCK=0: no NPC block
			const float Room = M.AttackWait - 0.8f;                                // after windup 0.45 + recovery 0.35 s (OpenSky), until the next swing
			if (Room >= 0.3f && FMath::FRand() < Cs.Block(Chance)) { F.BlockIn = 0.8f; F.BlockFor = FMath::Min(1.6f * Cs.Wait(), Room - 0.1f); }   // chance x defensive / 0.5 (at most 0.9), time x 0.5 / offensive   // block time 1.6 s at most (OpenSky); ponytail: our measured gap (0.9-2 s) is shorter than OpenSky's 1.6 s interval, so the block fills what is left of it
		}
		if (F.BlockIn >= 0 && (F.BlockIn -= Dt) < 0 && bMelee) { F.bBlocking = true; P.Beh->Event(P.Run, TEXT("blockStart")); }
		if (F.bBlocking && (!bMelee || (F.BlockFor -= Dt) <= 0 || M.AttackWait <= 0.1f)) { F.bBlocking = false; F.BlockIn = -1; if (P.Beh) P.Beh->Event(P.Run, TEXT("blockStop")); }
		F.LastWait = M.AttackWait; F.LastCast = M.CastFor;
	}
	if (M.bHostile && Me && P.Beh && M.ArrowProj.Speed <= 0 && P.Run.Fired.ContainsByPredicate([&P](int32 e) { return P.Beh->EventNames.IsValidIndex(e) && P.Beh->EventNames[e] == TEXT("HitFrame"); }))
	{
		const FVector To = Me->GetActorLocation() - P.Lead->GetComponentLocation();
		const FVector Ahead = P.Lead->GetComponentRotation().RotateVector(FVector(0, -1, 0));
		const bool bHit = To.Size2D() <= M.Reach * GameXform::CM + Me->GetCapsuleComponent()->GetScaledCapsuleRadius() && FVector::DotProduct(To.GetSafeNormal2D(), Ahead) > 0.5f;   // reach to the player's body edge (measured: iron sword hits to ~165-180 apart, misses from ~180)
		float Crit = 0, Pre = M.Damage * (M.bPower ? 1.f + PowerBonus : 1.f), Armor = PlayerDraw.Armor;   // power x (1 + fPowerAttackDefaultBonus) (measured: 4.7 -> 9.6)
		if (bHit && Quests && Knob(TEXT("DK_NPC_PERKS"), 1) != 0)                  // both sides' weapon-hit perk entry points, as the player's blows; knob DK_NPC_PERKS=0: none
		{ const uint32 Wid = NpcWeapon(Game, M.Npc); Pre = PapNatives::StrikePerks(*Quests, P.Ref, Wid, PlayerRef, Pre, 0.f, M.bPower ? 1 : 0, Crit); Armor = PapNatives::TargetArmorPerks(*Quests, P.Ref, Wid, PlayerRef, Armor); }
		const float Raw = Pre * ArmorCut(Armor) + Crit; const float Dmg = Raw * BlockCut(Me, -To, M.Damage, M.bPower, bHit ? Raw : 0.f);   // the player's worn armor, the critical part, then the block (attacker terms; Block XP and stamina only for a blow that landed)
		if (bHit) GLastHostile = P.Ref;
		if (bHit) { Av[0] = FMath::Max(0.f, Av[0] - Dmg); if (PlayerBody) { PlayerBody->HitDmg = Dmg; PlayerBody->HitAt = GetWorld()->GetTimeSeconds(); PlayerBody->HitKind = 0; PlayerBody->HitFrom = P.Lead->GetComponentLocation(); } }   // the last hit: the death push (Die)
		if (bHit) PlayerStruck(P, M.Stagger, M.bPower, Dmg < Raw);   // stagger or recoil the player; a block may recoil the attacker (DovahPlayer.cpp)
		if (bHit) GLanded.Add(P.Ref);                                              // its ATCK line roll (combat lines, below)
		{                                                                          // one-hand combo (OpenSky combat-behavior.md "Combos"): at contact a sword / dagger / axe / mace (WEAP anim type 1-4, xEdit enum: unproven) rolls
			static const float Combo = Knob(TEXT("DK_NPC_COMBO"), 0.3f);            // 0.3; on a hit the next swing starts halfway through the 0.35 s recovery; at most 3 swings a chain; a miss ends it. Knob DK_NPC_COMBO = chance, 0 = off
			int32& Cn = GCombo.FindOrAdd(P.Ref);
			if (bHit && !M.bPower && M.HandType >= 1 && M.HandType <= 4 && Cn < 2 && FMath::FRand() < Combo) { ++Cn; M.AttackWait = FMath::Min(M.AttackWait, 0.175f); }
			else Cn = 0;
		}
		UE_LOG(LogDovahWorld, Display, TEXT("AI %s swings at the player%s (%.0f game units, reach %.0f, stamina %.0f): %s"), *M.Name, M.bPower ? TEXT(" (power)") : TEXT(""), To.Size2D() / GameXform::CM, M.Reach, M.Stamina, bHit ? *FString::Printf(TEXT("hit for %.1f, player health %.1f%s"), Dmg, Av[0], Av[0] <= 0 ? TEXT(" - player down") : TEXT("")) : TEXT("missed"));
	}
	static const bool bLines = Knob(TEXT("DK_COMBAT_LINES"), 1) != 0;
	if (bLines && P.Ref && !P.bDead)   // combat lines (OpenSky dialogue.md settings table): ATCK on a landed blow (fCombatSpeakAttackChance), HIT_ on a
	{                                                                              // blow of at least fCombatSpeakHitThreshold of its max health (fCombatSpeakHitChance), TAUT per 1/60 s (fCombatSpeakTauntChance); each kind
		struct FSay { float Next[3] = {0, 0, 0}; float Hp = -1; };                 // waits fCombatDialogue(Attack|Taunt)(Min|Max)ElapsedTime after it spoke. Knob DK_COMBAT_LINES=0: silent fights, as before
		static TMap<uint32, FSay> Says; static TMap<uint32, float> MaxHp; FSay& S = Says.FindOrAdd(P.Ref);
		const float Now = GetWorld()->GetTimeSeconds();
		if (!MaxHp.Contains(M.Npc)) { FActorRec Fn; if (const FRecordInfo* R = Game.Records.Find(M.Npc)) GameFiles::ActorRec(*R, Fn); MaxHp.Add(M.Npc, FMath::Max(1.f, float(Fn.Health))); }   // ponytail: NPC_ DNAM base health (no level / race part)
		auto Say = [&](int32 k, const TCHAR* Sub, float Chance)
		{
			if (Now < S.Next[k] || FMath::FRand() >= Chance) return;
			const bool bT = k == 2; S.Next[k] = Now + FMath::FRandRange(Gf(bT ? TEXT("fCombatDialogueTauntMinElapsedTime") : TEXT("fCombatDialogueAttackMinElapsedTime"), bT ? 10.f : 5.f), Gf(bT ? TEXT("fCombatDialogueTauntMaxElapsedTime") : TEXT("fCombatDialogueAttackMaxElapsedTime"), bT ? 30.f : 10.f));
			SayType(P.Ref, Sub);
		};
		if (GLanded.Remove(P.Ref) && M.bHostile) Say(0, TEXT("ATCK"), Gf(TEXT("fCombatSpeakAttackChance"), 0.01f));
		if (M.bHostile && S.Hp >= 0 && P.Health >= 0 && S.Hp - P.Health >= Gf(TEXT("fCombatSpeakHitThreshold"), 0.01f) * MaxHp[M.Npc]) Say(1, TEXT("HIT_"), Gf(TEXT("fCombatSpeakHitChance"), 0.01f));
		if (M.bHostile) Say(2, TEXT("TAUT"), 1.f - FMath::Pow(1.f - Gf(TEXT("fCombatSpeakTauntChance"), 0.01f), Dt * 60.f));   // per 1/60 s at any frame rate
		S.Hp = P.Health;
	}
	FrameSplit::Lap(TEXT("AI combat"));
	M.Since += Dt;
	if (M.bHostile && (M.SinceStamina += Dt) > RegenDelay[2]) M.Stamina = FMath::Min(M.StaminaMax, M.Stamina + M.StaminaMax * M.StaminaRegen / 100.f * CombatRegen[2] * Dt);   // as the player's (game bandit: 0 -> 11 in ~13 s)
	if (!M.bHostile && !M.bFlee && !M.Sitting && Me && !M.Route.Num() && M.BodyIn != FMind::Hidden && PlayerIn == M.Cell)   // step aside (not while seated): the player stands closer than fBumpReactionMinMoveDist for fBumpReactionSmallDelayTime ->
	{                                                                                 // walk fBumpReactionIdealMoveDist away from the player, then wait fBumpReactionSmallWaitTimer (game: Frodnar turned at ~1 s, then walked off; which GMST does which: unchecked)
		const FVector L = Me->GetActorLocation() / GameXform::CM; const FVector3f Pl = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell);
		if (FVector2f::Distance(FVector2f(M.Pos), FVector2f(Pl)) >= BumpMin) M.BumpFor = 0;
		else if ((M.BumpFor += Dt) >= BumpDelay)
		{
			M.BumpFor = 0;
			static TMap<uint32, double> BumpSaid; static const bool bBumpLine = Knob(TEXT("DK_BUMP_LINE"), 1) != 0;   // the bump line (OpenSky bump-reactions.md): a DIAL subtype ACAC line first, one per speaker per fBumpReactionSmallWaitTimer (3 s); not in a scene (ponytail: its own scene state not checked); knob DK_BUMP_LINE=0: steps only
			if (const double Now = GetWorld()->GetTimeSeconds(); bBumpLine && P.Ref && Now >= BumpSaid.FindRef(P.Ref)) { BumpSaid.Add(P.Ref, Now + Gf(TEXT("fBumpReactionSmallWaitTimer"), 3.f)); SayType(P.Ref, TEXT("ACAC")); }
			const uint32 W = M.Cell ? 0 : Tamriel; uint32 Mesh; int32 Tri;
			const FVector3f Away = M.Pos + (M.Pos - Pl).GetSafeNormal2D() * BumpDist;
			if (Nav.Locate(W, Away, Mesh, Tri, M.Cell) && Nav.Path(W, M.Pos, Away, M.Route, nullptr, M.Cell) && M.Route.Num() >= 2) { M.Next = 1; M.RouteCell = M.Cell; M.bBump = true; }
			else M.Route.Reset();
			UE_LOG(LogDovahWorld, Display, TEXT("AI %s: the player is %.0f units away, steps aside %s"), *M.Name, FVector2f::Distance(FVector2f(M.Pos), FVector2f(Pl)), M.bBump ? TEXT("125 units") : TEXT("(no navmesh there)"));
		}
	}
	ProcTick(P, Dt);                                                               // Procedures.cpp (repick clock, Follow gait, package idles, furniture spell)
	FrameSplit::Lap(TEXT("AI procedures"));
	if (M.bAtSpot && !M.Route.Num()) SpotIdle(P, Dt);                              // at its sandbox spot: face it, idles, sit / get up
	if (M.bPlanWait && !M.Route.Num()) Plan(M);                                    // held back by the AI limit (Plan): its turn again
	if (M.Route.Num())
	{
		if (M.RouteCell && !Built(M.RouteCell))                                  // hidden (interior not built): walk the route at the speed
		{
			float Left = M.Speed * Dt;
			while (Left > 0 && M.Next < M.Route.Num())
			{
				const float D = FVector3f::Dist(M.Pos, M.Route[M.Next]);
				if (D <= Left) { M.Pos = M.Route[M.Next++]; Left -= D; M.Walked += D; }
				else { M.Pos += (M.Route[M.Next] - M.Pos) / D * Left; M.Walked += Left; Left = 0; }
			}
		}
		else while (M.Next < M.Route.Num() && FVector2f::Distance(FVector2f(M.Pos), FVector2f(M.Route[M.Next])) < FMath::Max(Knob(TEXT("DK_REACH"), 12.f),   // arrival: OpenSky navigation.md 12 units (was 40 / 60, unchecked), never under the body's own
			M.MoveTurn > 0 ? M.Speed / FMath::DegreesToRadians(M.MoveTurn) : 0.f)) ++M.Next;   // turning radius (speed / turn rate; MQ101 cart horse 174 / 90 deg = 111 units): a point inside it can't be reached, the body loops round it (cart flipped)
		if (M.Next >= M.Route.Num())
		{
			float Len = 0; for (int32 i = 1; i < M.Route.Num(); ++i) Len += FVector3f::Dist(M.Route[i - 1], M.Route[i]);
			if (AiSay(M.Ref, 1, GetWorld()->GetTimeSeconds())) UE_LOG(LogDovahWorld, Display, TEXT("AI %s: arrived (%s, %s) %02d:%02d after %.0f s, route %.0f units, body walked %.0f"), *M.Name, *M.Proc, M.RouteCell ? (Built(M.RouteCell) ? TEXT("inside, drawn") : TEXT("hidden inside")) : TEXT("outside"),
				int32(Hour), int32(FMath::Fmod(Hour, 1.0) * 60), M.Since, Len, P.Moved / GameXform::CM - M.BodyAt);
			M.BodyAt = P.Moved / GameXform::CM;
			M.Came = M.Route.Num() >= 2 ? M.Route[M.Route.Num() - 2] : M.Pos;   // where it came from (a seat's entry side)
			M.Route.Reset(); M.Since = 0;
			if (M.bBump) { M.bBump = false; M.Pause = FMath::Max(M.Pause, BumpWait); }   // stepped aside: waits, then back to what it was doing
			else if (M.Door)
			{
				const FRef& D = Game.Refs[M.Door];
				// through the doorway like the player: the same spot and facing on the other side (OtherSide); a door with no
				// doorway: where the door sends you
				const uint32 Through = M.bOut ? M.Door : D.Door;
				FDoorway* W = Doorways.FindByPredicate([&](const FDoorway& X) { return X.Ref == Through; });
				float Turn = 0; bool bWalked = false;
				if (Knob(TEXT("DK_PORTALS"), 0) == 0 && W)                              // the game's way (as the player's E): on that door's own XTEL spot. ponytail: the body keeps its facing, its next route turns it
					M.Pos = FVector3f(Game.Refs[Through].DoorPos[0], Game.Refs[Through].DoorPos[1], Game.Refs[Through].DoorPos[2]);
				else if (W && W->Other != INDEX_NONE && DoorShape(*W) && DoorShape(Doorways[W->Other]))
				{
					const FVector3f T = OtherSide(*W, M.Pos, Turn) - ShiftOf(W->ToSpace);
					M.Pos = FVector3f(T.X, T.Y, M.Pos.Z + (T.Z - M.Pos.Z));
					bWalked = true;
				}
				else if (M.bOut) M.Pos = FVector3f(D.DoorPos[0], D.DoorPos[1], D.DoorPos[2]);
				else M.Pos = FVector3f(D.Pos[0], D.Pos[1], D.Pos[2]);
				M.Cell = M.bOut ? 0 : D.Cell;
				UE_LOG(LogDovahWorld, Display, TEXT("AI %s: %s by door %08X (%s)%s"), *M.Name, M.bOut ? TEXT("comes out") : TEXT("goes in"), M.Door, *Game.Records.FindRef(D.Cell).Edid,
					bWalked ? *FString::Printf(TEXT(", walked through the doorway, turned %.0f"), -FMath::RadiansToDegrees(Turn)) : TEXT(", at the door's XTEL spot"));
				if (P.Lead && (M.bOut || Built(D.Cell)))                           // the body steps to its spot on the other side, turned the same way
				{
					FTransform X = P.Lead->GetComponentTransform();
					const FVector3f G = M.Pos + ShiftOf(M.Cell);
					X.SetLocation(FVector(G.X, -G.Y, G.Z) * GameXform::CM);
					X.SetRotation(FQuat(FVector::UpVector, -Turn) * X.GetRotation());
					for (USkinnedMeshComponent* K : P.Parts) K->SetWorldTransform(X);
					M.BodyIn = M.Cell;
					for (USkinnedMeshComponent* K : P.Parts) InSpace(K, M.Cell != 0);
				}
				M.Door = 0;
				Plan(M);
			}
			else if (M.Proc == TEXT("Patrol") && M.Goal.Ref && [&] {               // patrol: on to the marker it links to (XLKR, no keyword); none: done (ponytail: the loop flag not run)
				const FRef* At = Game.Refs.Find(M.Goal.Ref); uint32 Nx = 0;
				if (At && M.Waited != M.Goal.Ref && At->Patrol.Num() && At->Patrol[0].Idle > 0)   // the marker's patrol data (REFR XPRD idle time s, INAM idle): wait, playing that idle (unchecked: game or real seconds)
				{
					M.Waited = M.Goal.Ref; M.PatrolWait = At->Patrol[0].Idle;
					if (At->Patrol[0].IdleAnim) { FPapVal Ret; float W = 0; QuestNative(TEXT("actor.playidle"), FPapObj{M.Ref, -1}, {FPapVal::Of(FPapObj{At->Patrol[0].IdleAnim, -1})}, Ret, W); }
					UE_LOG(LogDovahWorld, Display, TEXT("AI %s: waits %.0f s at patrol marker %08X (idle %s)"), *M.Name, M.PatrolWait, M.Goal.Ref, *Game.Records.FindRef(At->Patrol[0].IdleAnim).Edid);
					return true;
				}
				if (At) for (const TPair<uint32, uint32>& L : At->Links) if (!L.Key) { Nx = L.Value; break; }
				const FRef* N = Nx ? Game.Refs.Find(Nx) : nullptr;
				if (!N) return false;
				M.Goal.Ref = Nx; M.Goal.At = FVector3f(N->Pos[0], N->Pos[1], N->Pos[2]); Plan(M); return true; }()) {}
			else if (M.Proc == TEXT("Activate") && M.Goal.Ref && [&] {               // Activate completes "when the actor activates the target" (CK wiki Activate (Procedure)); furniture: it sits in it (OpenSky furniture.md)
				const FRef* ActRef = Game.Refs.Find(M.Goal.Ref); const FRecordInfo* ActBase = ActRef ? Game.Records.Find(ActRef->Base) : nullptr;
				if (!ActBase || ActBase->Sig != TEXT("FURN")) { if (Quests) Quests->Event(FPapObj{M.Goal.Ref, -1}, TEXT("OnActivate"), {FPapVal::Of(FPapObj{M.Ref, -1})}); return false; }   // not furniture: activated once, the step ends below (ponytail: Number to Activate not read, the wiki itself is unsure)
				const int32 ActSeat = SeatFor(M, M.Goal.Ref);
				if (ActSeat < 0) return false;                                             // no free seat (or model not loaded): the step ends below, a repeat waits
				M.Spot = M.Goal.Ref; M.Seat = ActSeat; M.bAtSpot = true; M.bFaced = false; M.IdleWait = 0; M.IdleLast = -1; M.IdlesDone.Reset();   // SpotIdle sits it (OnActivate / OnSit there); it stays seated until the package changes (StartStep gets it up)
				return true; }()) {}                                                  // ponytail: a seated Activate never "completes", so a non-repeating tree's end fragment does not run while seated
			else if (M.Proc == TEXT("Travel") || M.Proc == TEXT("Patrol") || M.Proc == TEXT("Activate") || M.Proc == TEXT("Find") || M.Proc == TEXT("Acquire"))   // these end on arrival (unchecked: no pick-up animation is played)
			{
				++M.Step;
				const FPackage* Pk_ = Game.Packages.Find(M.Pack); const FPackage* T = Pk_ ? TreeOf(*Pk_) : nullptr;
				if (M.Step >= M.Steps.Num() && T && (T->Tree[0].RootFlags & 1)) { M.Step = 0; M.bRepeat = true; M.Pause = Knob(TEXT("DK_REPEAT_WAIT"), 1.f); }   // root flag "Repeat when Complete" (bit 0, DumpRefs -Packages): waits before the next round (was at once: an Activate already there re-routed every frame). Wait s unchecked
				if (M.Step >= M.Steps.Num()) M.Repick = 0;                            // the tree ended: pick again at once (OpenSky package-schedules.md); the same package again changes nothing
				if (!M.bRepeat) StartStep(M);
			}
			else if (M.Proc == TEXT("Follow")) M.Pause = 5;                       // follow: look again soon (unchecked timing)
			else if (M.Proc == TEXT("Favor") || M.Proc == TEXT("Confront")) {}    // FavorTick / GuardTick act on arrival
			else { const bool bFurn = M.Spot && Game.Records.FindRef(Game.Refs[M.Spot].Base).Sig == TEXT("FURN");   // sandbox activity (CK wiki Sandbox page, OpenSky sandbox.md): fSandboxDurationBase x kind mult x (1 + Energy x fSandboxEnergyMult x kind energy mult), +- fSandboxDurationRangeMult, game hours
				const float Dur = !M.Spot ? SandboxMultWander : bFurn ? SandboxMultFurniture : SandboxMultMarker, En = !M.Spot ? SandboxEnergyWander : bFurn ? SandboxEnergyFurniture : SandboxEnergyMarker;
				M.Pause = FMath::Max(0.f, SandboxBase * Dur * (1 + M.Energy * SandboxEnergyMult * En)) * FMath::FRandRange(1 - SandboxRange, 1 + SandboxRange) * 3600.f / FMath::Max(1.f, TimeScale);   // sandbox: stays fSandboxDurationBase game hours x the spot kind's mult (unit hours: unchecked)
				{ float Dur2 = Dur, En2 = En; SandboxArrived(M, bFurn, Dur2, En2); if (Dur2 != Dur || En2 != En) M.Pause = FMath::Max(0.f, SandboxBase * Dur2 * (1 + M.Energy * SandboxEnergyMult * En2)) * FMath::FRandRange(1 - SandboxRange, 1 + SandboxRange) * 3600.f / FMath::Max(1.f, TimeScale); }   // Procedures.cpp kind mults (sitting / sleeping / eating) + last spot
				M.bAtSpot = M.Spot != 0; M.bFaced = false; M.IdleWait = 0; M.IdleLast = -1; M.IdlesDone.Reset(); }   // at a marker / furniture: SpotIdle takes over
		}
	}
	else if (M.bRepeat && (M.Pause -= Dt) <= 0) StartStep(M);                    // the repeat's wait is over: the tree's next round (StartStep clears bRepeat)
	else if (M.Proc == TEXT("Follow") && (M.Pause -= Dt) <= 0) { StartStep(M); if (M.Proc == TEXT("Follow")) M.Pause = 5; }   // the wait is set after StartStep (it zeroes Pause: was a new route every frame beside the leader)
	else if (M.Proc == TEXT("Patrol") && M.PatrolWait > 0 && (M.PatrolWait -= Dt) <= 0) { M.PatrolWait = 0; M.Route = {M.Pos}; M.Next = 1; }   // waited: arrives again, on to the next marker
	else if (M.bWander && (M.Pause -= Dt) <= 0 && LeaveSpot(P))                     // the next sandbox spot (once it has got up): a free furniture / idle marker inside the radius, else a free navmesh spot
	{
		M.Pause = 20; M.Spot = 0; M.Seat = -1; M.bPlanWait = false;                // its own spot search makes the route (a held-back Plan is dropped)
		for (const TSharedPtr<FPoser>& O : Posers) if (O->Mind && O->Mind->Ref == M.Goal.Ref && M.Goal.Ref != M.Ref) { M.Goal.Cell = O->Mind->Cell; M.Goal.At = O->Mind->Pos; }   // round an actor: where it is now
		if (M.Goal.Cell != M.Cell) Plan(M);
		else                                                                       // outside on the open world's navmesh, inside on the interior's
		{
			FVector3f Pl(FLT_MAX); if (Me && PlayerIn == M.Cell) { const FVector L = Me->GetActorLocation() / GameXform::CM; Pl = FVector3f(L.X, -L.Y, L.Z) - ShiftOf(M.Cell); }
			auto Free = [&](const FVector3f& At, uint32 Spot)                          // nobody stands or is headed there (keep apart: fBumpReactionIdealMoveDist, its use here unchecked)
			{
				if (FVector2f::Distance(FVector2f(At), FVector2f(Pl)) < BumpDist) return false;
				for (const TSharedPtr<FPoser>& O : Posers)
				{
					const FMind* X = O->Mind.Get();
					if (!X || X == &M || X->Cell != M.Cell || O->bDead) continue;
					if ((Spot && X->Spot == Spot) || FVector2f::Distance(FVector2f(At), FVector2f(X->Pos)) < BumpDist || (X->Route.Num() && FVector2f::Distance(FVector2f(At), FVector2f(X->Route.Last())) < BumpDist)) return false;
				}
				return true;
			};
			auto Usable = [&](const FRef& X)                                           // an idle marker: one of its idles is an event in this actor's graph; furniture: the graph can start furniture
			{
				const FRecordInfo* B = Game.Records.Find(X.Base);
				if (!B || !P.Beh) return false;
				static TMap<uint32, bool> DragonRace;                                  // perches (OpenSky furniture.md): MNAM 0x04000000 Is Perch (unproven) only for a race with ActorTypeDragon, and a dragon uses nothing else; knob DK_PERCH_RULE=0: off
				static const bool bPerchRule = Knob(TEXT("DK_PERCH_RULE"), 1) != 0;
				if (bPerchRule && !DragonRace.Contains(M.Race)) { FActorRec Rr; if (const FRecordInfo* R = Game.Records.Find(M.Race)) GameFiles::ActorRec(*R, Rr); bool bD = false; for (uint32 K : Rr.Keywords) bD |= Game.Records.FindRef(K).Edid == TEXT("ActorTypeDragon"); DragonRace.Add(M.Race, bD); }
				const bool bDragon = bPerchRule && DragonRace.FindRef(M.Race);
				if (B->Sig == TEXT("FURN")) { FFurniture Fu; GameFiles::Furniture(*B, Fu, &Game); if (Fu.FFlags & 0x02) return false; if (bPerchRule && ((Fu.Seats != ~0u && (Fu.Seats & 0x04000000)) != bDragon)) return false; }   // FNAM 0x02 Ignored By Sandbox (proven: xEdit FURN FNAM)
				else if (bDragon) return false;
				else { FIdleMarker Im; GameFiles::IdleMarker(*B, Im); if (Im.Flags & 0x10) return false; }                          // IDLF 0x10 ignored by sandbox (proven: xEdit IDLF flags)
				if (B->Sig == TEXT("FURN")) return P.Beh->EventNames.Contains(TEXT("IdleFurnitureStart"));   // seen (log below): people's graphs have it, chicken / cow / dog graphs do not
				if (!SpotEvents.Contains(X.Base))
				{
					TArray<FString>& Ev = SpotEvents.Add(X.Base);
					GameFiles::ForSub(B->Raw, [&](const FString& S, const uint8* D, int32 L) { if (S == TEXT("IDLA")) for (int32 k = 0; k + 4 <= L; k += 4) if (const FRecordInfo* I = Game.Records.Find(*(const uint32*)(D + k)))   // load-order FormIDs (GameFiles IdsAt)
						GameFiles::ForSub(I->Raw, [&](const FString& S2, const uint8* D2, int32 L2) { if (S2 == TEXT("ENAM") && L2 > 1) Ev.Add(FString(UTF8_TO_TCHAR((const char*)D2))); }); });
				}
				for (const FString& E : SpotEvents[X.Base]) if (P.Beh->EventNames.Contains(E)) return true;
				return false;
			};
			static TSet<const void*> Told;                                            // once per graph: its furniture-like events (to check the furniture rule)
			if (P.Beh && !Told.Contains(P.Beh.Get())) { Told.Add(P.Beh.Get()); TArray<FString> F; for (const FString& E : P.Beh->EventNames) if (E.Contains(TEXT("Furniture")) || E.Contains(TEXT("Chair")) || E.Contains(TEXT("Sit"))) F.Add(E);
				UE_LOG(LogDovahWorld, Display, TEXT("AI %s graph: %d events; furniture-like: %s"), *M.Name, P.Beh->EventNames.Num(), *FString::Join(F, TEXT(" "))); }
			FRandomStream R(int32(M.Ref * 31 + P.Moved));
			TArray<uint32> Near;                                                   // ponytail: scans every spot each pick; a per-cell list if it shows in the profile
			for (uint32 S : SandboxSpots)
			{
				const FRef& X = Game.Refs[S]; const FVector3f At(X.Pos[0], X.Pos[1], X.Pos[2]);
				const FRecordInfo* C = Game.Records.Find(X.Cell); const bool bHere = M.Cell ? X.Cell == M.Cell : C && C->World != 0;
				const float Dz = At.Z - M.Goal.At.Z;                                    // inside the sandbox cylinder (fSandboxCylinderBottom / Top round the centre)
				if (bHere && FVector2f::Distance(FVector2f(At), FVector2f(M.Goal.At)) <= M.Goal.Radius && !SandboxAllows(M, X, S)) continue;   // package inputs, owners, last spot, child seats (Procedures.cpp)
				if (bHere && FVector2f::Distance(FVector2f(At), FVector2f(M.Goal.At)) <= M.Goal.Radius && Dz >= SandboxBottom && Dz <= SandboxTop && Free(At, S) && Usable(X)) Near.Add(S);
			}
			const uint32 W = M.Cell ? 0 : Tamriel;
			uint32 Mesh; int32 Tri; FVector3f To; bool bTo = false;
			if (Near.Num())
			{
				M.Spot = Near[R.RandHelper(Near.Num())]; const FRef& X = Game.Refs[M.Spot]; To = FVector3f(X.Pos[0], X.Pos[1], X.Pos[2]); bTo = true;
				const FRecordInfo* B = Game.Records.Find(X.Base);                     // furniture: one of its model's own spots (BSFurnitureMarkerNode), placed with the ref (loaded models only)
				if (const TArray<FNif::FMarker>* Mk = B ? SeatsOf(MarkersOf, *B) : nullptr; Mk && Mk->Num())
				{
					M.Seat = SeatFor(M, M.Spot);
					if (M.Seat < 0) { M.Spot = 0; bTo = false; }                     // every seat off or held: a navmesh spot instead
					else To = SeatAt(X, (*Mk)[M.Seat], true);
				}
			}
			for (int32 Try = 0; !bTo && Try < 8; ++Try)
			{
				const float A = R.FRand() * UE_TWO_PI, Rd = FMath::Sqrt(R.FRand()) * M.Goal.Radius;
				if (Nav.Locate(W, M.Goal.At + FVector3f(FMath::Cos(A) * Rd, FMath::Sin(A) * Rd, 0), Mesh, Tri, M.Cell) && Free(Nav.Centre(Mesh, Tri), 0)) { To = Nav.Centre(Mesh, Tri); bTo = true; }
			}
			if (bTo && Nav.Path(W, M.Pos, To, M.Route, nullptr, M.Cell)) { M.Next = 1; M.RouteCell = M.Cell; }
			else { M.Route.Reset(); M.Spot = 0; M.Seat = -1; }                          // unreachable: lets go of the spot (ponytail: not remembered as skipped, OpenSky skips it for that actor)
			UE_LOG(LogDovahWorld, Display, TEXT("AI %s: sandbox to %s (%d free spots in r %.0f)"), *M.Name, M.Spot ? *Game.Records.FindRef(Game.Refs[M.Spot].Base).Edid : bTo ? TEXT("a navmesh spot") : TEXT("nowhere free, stays"), Near.Num(), M.Goal.Radius);
		}
	}
	FrameSplit::Lap(TEXT("AI walk"));
	const uint32 Body = !M.Cell ? 0 : Built(M.Cell) ? M.Cell : FMind::Hidden;   // outside, drawn in its built interior, or hidden
	if (Body != M.BodyIn)
	{
		if (P.Lead && Body && Body != FMind::Hidden)                            // into a built interior: the body goes to its spot there (the interior's shift added)
		{
			const FVector3f G = M.Pos + ShiftOf(Body);
			FTransform X = P.Lead->GetComponentTransform();
			X.SetLocation(FVector(G.X, -G.Y, G.Z) * GameXform::CM);
			for (USkinnedMeshComponent* K : P.Parts) K->SetWorldTransform(X);
			UE_LOG(LogDovahWorld, Display, TEXT("AI %s: drawn inside %s at game %.0f %.0f %.0f"), *M.Name, *Game.Records.FindRef(Body).Edid, M.Pos.X, M.Pos.Y, M.Pos.Z);
		}
		if ((Body == FMind::Hidden) != (M.BodyIn == FMind::Hidden)) for (USkinnedMeshComponent* K : P.Parts) K->SetVisibility(Body != FMind::Hidden);
		if (Body != FMind::Hidden) for (USkinnedMeshComponent* K : P.Parts) InSpace(K, Body != 0);
		M.BodyIn = Body;
	}
	const bool bMove = Body != FMind::Hidden && M.Route.Num();
	if (bMove != M.bMoving) { M.bMoving = bMove; M.bSent = false; M.SentFor = 0; }
	if (P.Beh) for (const TCHAR* V : {TEXT("Speed"), TEXT("SpeedSampled"), TEXT("HorseSpeedSampled")}) P.Beh->SetVar(P.Run, V, bMove ? M.Speed : 0);   // every tick: the gait blends read it (horse ForwardLocomotionBlend_Horse: blend parameter HorseSpeedSampled, gaits at 5 / 125.11 / 214 / 303.91 / 450; unset = slow walk at 174 = gliding)
	if (P.Beh && Knob(TEXT("DK_DRIVE"), 0) != 0)                               // knob DK_DRIVE=1: the engine's graph variables through Drive (off until a Helgen test)
	{
		FHkBehavior::FDrive D = P.Beh->Current(P.Run);                         // what the graph holds now: only the lines below change it
		D.bEdges = false; D.bPlayer = false;                                     // moveStart / moveStop stay with the retry loop below
		D.Speed = bMove ? M.Speed : 0;
		D.bDrawn = M.bHostile; D.RightType = M.HandType;                         // fighting = weapon out (ponytail: no NPC draw state yet); HandType = WEAP anim type, as iRightHandType
		D.RightType = GraphHand(M.HandType);                                     // WEAP DNAM -> graph hand number (crossbow 12), as the player's
		D.bCastR = M.CastFor >= 0;
		P.Beh->Drive(P.Run, D);
	}
	if (!M.bSent && P.Beh)                                                        // walk / stop through the graph: sent each tick until a transition takes it
	{
		M.bSent = P.Beh->Event(P.Run, bMove ? TEXT("moveStart") : TEXT("moveStop")) > 0;
		if (M.bSent && M.SentFor > 0.5f) UE_LOG(LogDovahWorld, Display, TEXT("AI %s: graph took %s after %.1f s"), *M.Name, bMove ? TEXT("moveStart") : TEXT("moveStop"), M.SentFor);
		if (!M.bSent && (M.SentFor += Dt) > 10 && M.SentFor - Dt <= 10) UE_LOG(LogDovahWorld, Display, TEXT("AI %s: graph takes no %s for 10 s"), *M.Name, bMove ? TEXT("moveStart") : TEXT("moveStop"));
	}
}

// ---- Quests in the world: FQuestRun (PexFile) runs the game's own scripts; the engine commands they call that touch the
// world are here. New game starts MQ101 (knob DK_QUEST=<QUST editor id>: start one at Play, for tests). What is not here
// yet is counted (log "quests: not run"), never faked. Scene rules: a phase with
// completion conditions ends when they pass, else when its actions that end in it are done (unchecked against the exe).

void ADovahWorld::SetPlayerLooks(uint32 Race, int32 Female)
{
	FActorLooks L;
	if (!GameFiles::Looks(Game, 7, 1, ActorRand, L, Race, Female)) return;
	if (PlayerWeight >= 0) L.Weight = PlayerWeight;   // the race menu's weight slider
	{ TArray<uint32> W; if (PlayerWorn(W)) L.Worn = W; }   // the worn set once anything changed it (DovahPlayer.cpp)
	PlayerDraw = FCell::FActorDraw(); FirstDraw = FCell::FActorDraw();
	ActorDraw(L, PlayerDraw); PlayerDraw.T.SetScale3D(FVector(L.Height * PlayerScale)); ActorDraw(L, FirstDraw, true); FirstDraw.T.SetScale3D(FVector(L.Height * PlayerScale));
	for (USceneComponent* C : PlayerParts) if (C) C->DestroyComponent();
	PlayerParts.Reset();
	Posers.Remove(PlayerBody); Posers.Remove(FirstBody); PlayerBody.Reset(); FirstBody.Reset(); bPlayerTried = bFirstTried = false;   // made again when the new models are read
	PlayerRace = L.Race; bPlayerFemale = L.bFemale;
	UE_LOG(LogDovahWorld, Display, TEXT("character menu: player now %s %s (%d models)"), *Game.Records.FindRef(L.Race).Edid, L.bFemale ? TEXT("female") : TEXT("male"), PlayerDraw.Models.Num());
}

TArray<uint32> ADovahWorld::PlayableRaces() const
{
	TArray<uint32> Out;
	for (const TPair<uint32, FRecordInfo>& R : Game.Records)
		if (R.Value.Sig == TEXT("RACE"))
			GameFiles::ForSub(R.Value.Raw, [&](const FString& S, const uint8* P, int32 L) { uint32 F = 0; if (S == TEXT("DATA") && L >= 36) { FMemory::Memcpy(&F, P + 32, 4); if (F & 1) Out.Add(R.Key); } });   // UESP RACE DATA: flags at byte 32, bit 0 Playable
	return Out;
}

// Head part assembly (OpenSky head-part-assembly.md), for a head with no baked FaceGen file (the player; a mod's NPC): a race
// with the FaceGen Head flag (RACE DATA flags 0x2, proven: xEdit wbRACE_DATAFlags01) -> its HEAD parts for this sex (after the
// NAM0 head data marker, MNAM male / FNAM female); each NPC_ PNAM part replaces the default of its HDPT PNAM type (0 misc adds);
// each part's HNAM extra parts depth first, once each; a part whose RNAM valid races (FLST) lack the race dropped (proven: xEdit
// HDPT / RACE head data). Returns the parts' models (a part with a TNAM texture set as "<model>@<TXST>"). ponytail: no hair colour (HCLF), no race / chargen TRI.
TArray<FString> ADovahWorld::HeadParts(const FActorLooks& L)
{
	TArray<FString> Out; TArray<uint32> Parts; uint32 Flags = 0; bool bHead = false, bFemale = false;
	const FRecordInfo* Race = Game.Records.Find(L.Race); const FRecordInfo* Npc = Game.Records.Find(L.Traits);
	if (!Race) return Out;
	GameFiles::ForSub(Race->Raw, [&](const FString& S, const uint8* P, int32 N)
	{
		if (S == TEXT("DATA") && N >= 36 && !bHead) Flags = U32At(P + 32);    // as PlayableRaces (UESP RACE DATA: flags at byte 32)
		else if (S == TEXT("NAM0")) bHead = true;
		else if (bHead && (S == TEXT("MNAM") || S == TEXT("FNAM"))) bFemale = S == TEXT("FNAM");
		else if (bHead && S == TEXT("HEAD") && N >= 4 && bFemale == L.bFemale) Parts.Add(Game.Global(Race->Plugin, U32At(P)));   // RACE HEAD / NPC_ PNAM / HDPT: file-relative FormIDs
	});
	if (!(Flags & 2)) return Out;
	auto Type = [&](uint32 H) { uint32 T = 0; if (const FRecordInfo* R = Game.Records.Find(H)) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == TEXT("PNAM") && N >= 4) T = U32At(P); }); return T; };
	if (Npc) GameFiles::ForSub(Npc->Raw, [&](const FString& S, const uint8* P, int32 N)
	{
		if (S != TEXT("PNAM") || N < 4) return;
		const uint32 H = Game.Global(Npc->Plugin, U32At(P)), T = Type(H);
		if (T) Parts.RemoveAll([&](uint32 X) { return Type(X) == T; });
		Parts.Add(H);
	});
	TSet<uint32> Seen;
	TFunction<void(uint32)> Add = [&](uint32 H)
	{
		const FRecordInfo* R = Game.Records.Find(H);
		if (!R || R->Sig != TEXT("HDPT") || Seen.Contains(H)) return;
		Seen.Add(H); uint32 Valid = 0, Tnam = 0; TArray<uint32> Extra;
		GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* P, int32 N) { if (S == TEXT("RNAM") && N >= 4) Valid = Game.Global(R->Plugin, U32At(P)); else if (S == TEXT("HNAM") && N >= 4) Extra.Add(Game.Global(R->Plugin, U32At(P))); else if (S == TEXT("TNAM") && N >= 4) Tnam = Game.Global(R->Plugin, U32At(P)); });
		FActorRec Fl; if (const FRecordInfo* F = Valid ? Game.Records.Find(Valid) : nullptr; F && F->Sig == TEXT("FLST")) GameFiles::ActorRec(*F, Fl);
		if (Valid && Fl.List.Num() && !Fl.List.Contains(L.Race)) return;
		const FRecordInfo* Tx = Tnam && Knob(TEXT("DK_HEAD_TNAM"), 1) != 0 ? Game.Records.Find(Tnam) : nullptr;   // HDPT TNAM texture set replaces the part's textures ("<model>@<TXST>", StartModel). Knob DK_HEAD_TNAM=0
		if (!R->Model.IsEmpty()) Out.AddUnique(Tx && Tx->Sig == TEXT("TXST") ? FString::Printf(TEXT("%s@%08X"), *MeshPath(R->Model), Tnam) : MeshPath(R->Model));
		for (uint32 E : Extra) Add(E);
	};
	for (uint32 H : Parts) Add(H);
	UE_LOG(LogDovahWorld, Display, TEXT("head parts for %s: %d models from %d parts"), *Game.Records.FindRef(L.Traits).Edid, Out.Num(), Parts.Num());
	return Out;
}

// The behavior graph's pose modifiers (FHkBehavior::FRun::Poses), on the blended pose in Havok bone space (game units).
// hkbTwistModifier: twistAngle shared along startBoneIndex..endBoneIndex (LINEAR even / RAMPED growing, exe enum names), about
// axisOfRotation in each bone's own or the model's frame. hkbFootIkModifier: each leg's ankle onto the ground under it (a straight
// down trace from raycastDistanceUp to raycastDistanceDown), held to min / maxAnkleHeightMS, hip + knee bent by UE's two-bone IK
// (AnimationCore). unchecked: the gains (on/off, ascending, descending), pelvis drop and foot tilt are not run; feet only rise
// onto higher ground. BSLookAt / BSDirectAt / BSLimbIK: read; they wait for a target the engine sets (counted once in the log).
void ADovahWorld::PoseMods(FPoser& P, TArray<FHkBone>& Base)
{
	const FHkBehavior::FRun& R = P.Run;
	if (!P.Sk) return;
	const TArray<int32>& Par = P.Sk->Parents; const int32 NB = Base.Num();
	TArray<FQuat4f> MQ; TArray<FVector3f> MT; MQ.SetNum(NB); MT.SetNum(NB);
	auto Model = [&]                                                            // model space from the bone space pose (parents come first)
	{
		for (int32 b = 0; b < NB; ++b)
		{
			const int32 p = Par.IsValidIndex(b) ? Par[b] : -1;
			if (p < 0 || p >= b) { MQ[b] = Base[b].Q; MT[b] = Base[b].T; continue; }
			MQ[b] = MQ[p] * Base[b].Q; MT[b] = MT[p] + MQ[p].RotateVector(Base[b].T * Base[p].S);
		}
	};
	auto SetModelTurn = [&](int32 b, const FQuat4f& Q) { const int32 p = Par.IsValidIndex(b) ? Par[b] : -1; Base[b].Q = (p >= 0 ? MQ[p].Inverse() * Q : Q).GetNormalized(); };
	static TSet<FString> Told;
	for (const FHkBehavior::FRun::FPoseMod& Pm : R.Poses)
	{
		const FHkMod& M = *Pm.M;
		if (!Told.Contains(M.Class)) { Told.Add(M.Class); UE_LOG(LogDovahWorld, Display, TEXT("pose modifier: first %s on %s%s"), *M.Class, P.Mind ? *P.Mind->Name : TEXT("an actor"), M.Class.StartsWith(TEXT("BSLookAt")) || M.Class.StartsWith(TEXT("BSDirectAt")) || M.Class.StartsWith(TEXT("BSLimbIK")) ? TEXT(" (waits for its target: unchecked)") : TEXT("")); }
		if (M.Class == TEXT("hkbTwistModifier"))
		{
			const int32 S = int32(M.F.FindRef(TEXT("startBoneIndex"))), E = int32(M.F.FindRef(TEXT("endBoneIndex")));
			TArray<int32> Chain; for (int32 b = E; b >= 0 && b < NB && Chain.Num() < 64; b = Par.IsValidIndex(b) ? Par[b] : -1) { Chain.Insert(b, 0); if (b == S) break; }
			if (Chain.IsEmpty() || Chain[0] != S) continue;
			const FVector4f* Ax4 = M.V.Find(TEXT("axisOfRotation")); FVector3f Ax = Ax4 ? FVector3f(Ax4->X, Ax4->Y, Ax4->Z).GetSafeNormal() : FVector3f::UpVector;
			const float Angle = M.In(R.Vars, TEXT("twistAngle")) * Pm.Weight; const bool bRamp = M.F.FindRef(TEXT("setAngleMethod")) == 1, bLocal = M.F.FindRef(TEXT("rotationAxisCoordinates")) == 1;
			float Tot = 0; for (int32 i = 0; i < Chain.Num(); ++i) Tot += bRamp ? i + 1 : 1;
			Model();
			for (int32 i = 0; i < Chain.Num(); ++i)
			{
				const int32 b = Chain[i]; const float A = Angle * (bRamp ? i + 1 : 1) / FMath::Max(Tot, 1.f);
				const FVector3f La = bLocal ? Ax : MQ[b].Inverse().RotateVector(Ax);
				Base[b].Q = (Base[b].Q * FQuat4f(La, A)).GetNormalized();
			}
		}
		else if (M.Class == TEXT("hkbFootIkModifier") && P.Lead && P.Lead->IsVisible())
		{
			const FTransform Wx = P.Lead->GetComponentTransform(); const float CM = GameXform::CM, Sc = float(Wx.GetScale3D().Z);
			auto World = [&](const FVector3f& V) { return Wx.TransformPosition(FVector(V.X, -V.Y, V.Z) * CM); };
			const float Up = M.In(R.Vars, TEXT("raycastDistanceUp"), 50), Down = M.In(R.Vars, TEXT("raycastDistanceDown"), 50);
			for (const TMap<FString, float>& L : M.Items)
			{
				const int32 H = int32(L.FindRef(TEXT("hipIndex"))), K = int32(L.FindRef(TEXT("kneeIndex"))), A = int32(L.FindRef(TEXT("ankleIndex")));
				if (!Base.IsValidIndex(H) || !Base.IsValidIndex(K) || !Base.IsValidIndex(A)) continue;
				Model();
				const FVector Aw = World(MT[A]); FHitResult Hit; FCollisionQueryParams Q; for (USkinnedMeshComponent* C : P.Parts) Q.AddIgnoredComponent(C); if (P.Body) Q.AddIgnoredComponent(P.Body);
				if (!GetWorld()->LineTraceSingleByChannel(Hit, Aw + FVector(0, 0, Up * CM * Sc), Aw - FVector(0, 0, Down * CM * Sc), ECC_WorldStatic, Q)) continue;
				const float Rise = float(Hit.ImpactPoint.Z - Wx.GetLocation().Z) / (CM * Sc);   // the ground under this foot vs the ground the actor stands on (model units)
				if (Rise <= 0.5f) continue;
				const float Hi = L.Contains(TEXT("maxAnkleHeightMS")) ? L.FindRef(TEXT("maxAnkleHeightMS")) : 1e6f;
				const FVector3f Goal(MT[A].X, MT[A].Y, FMath::Min(MT[A].Z + Rise, FMath::Max(MT[A].Z, Hi)));   // no higher than maxAnkleHeightMS (unless the clip has it higher)
				const FVector Hp(MT[H]), Kp(MT[K]), Ap(MT[A]); FVector Kn, An;
				AnimationCore::SolveTwoBoneIK(Hp, Kp, Ap, Kp + (Kp - (Hp + Ap) * 0.5) * 2, FVector(Goal), Kn, An, false, 1.0, 1.0);   // pole: the knee's own bend side
				const FQuat4f Dh = FQuat4f::FindBetweenVectors(FVector3f(Kp - Hp), FVector3f(Kn - Hp));
				SetModelTurn(H, Dh * MQ[H]); Model();
				const FQuat4f Dk = FQuat4f::FindBetweenVectors(FVector3f(MT[A] - MT[K]), FVector3f(An - Kn));
				const FQuat4f NewK = Dk * MQ[K]; SetModelTurn(K, NewK); MQ[K] = NewK; if (Par.IsValidIndex(A) && Par[A] == K) SetModelTurn(A, MQ[A]);   // the ankle keeps its model-space turn (foot tilt not run)
			}
		}
	}
	// Head tracking (OpenSky head-tracking.md; limits, speeds, hold: GMSTs, CK wiki Settings defaults): what it looks at = a given
	// target (Speak: a scene line's HTID alias, for the line), else a script's SetLookAt, else the player within 384 units and
	// fAIHoldDefaultHeadTrackTimer s after; nothing when dead, SetHeadTracking(false), or the target is over 108 degrees round.
	// The turn (yaw, pitch from an eye point 120 units up) goes on top of the clip: 40% on NPC Neck [Neck], the rest on NPC Head [Head].
	const float Dt = GetWorld()->GetDeltaSeconds();
	FaceTick(P, Dt);
	// BleedTick (Die's bleedout): back up with full health after fEssentialDeathTime s, sooner once it knelt fBleedoutMin s and its
	// health (fBleedoutRate % a second) is fBleedoutRecover over its ratio (0 here); SetNoBleedoutRecovery(true) holds it (OpenSky ragdoll.md).
	if (TMap<FString, FPapVal>* Bs = P.Ref && Quests && !P.bDead ? Quests->State.Find(FPapObj{P.Ref, -1}) : nullptr; Bs && Bs->FindRef(TEXT("isbleedingout")).Truth())
	{
		FActorRec Nr; if (const FRecordInfo* Nrec = P.Mind ? Game.Records.Find(P.Mind->Npc) : nullptr) GameFiles::ActorRec(*Nrec, Nr);
		const float Full = Nr.Health > 0 ? float(Nr.Health) : 100.f, Since = float(GetWorld()->GetTimeSeconds()) - Bs->FindRef(TEXT("bleedout_at")).AsFloat();
		P.Health = FMath::Min(Full, FMath::Max(P.Health, 0.f) + Full * Gf(TEXT("fBleedoutRate"), 0) / 100.f * Dt);
		const bool bEarly = Since >= Gf(TEXT("fBleedoutMin"), 1e9f) && P.Health / Full >= Gf(TEXT("fBleedoutRecover"), 1e9f);
		if (!Bs->FindRef(TEXT("setnobleedoutrecovery")).Truth() && (bEarly || Since >= Gf(TEXT("fEssentialDeathTime"), 20)))
		{
			Bs->Add(TEXT("isbleedingout"), FPapVal::Of(false)); P.Health = -1;     // -1: its NPC_ DNAM health again at the next hit (full)
			if (P.Beh) P.Beh->Event(P.Run, TEXT("BleedOutStop"));                    // the name: unproven (OpenSky lists only bleedOutStart)
			UE_LOG(LogDovahWorld, Display, TEXT("bleedout: %08X stands up after %.1f s"), P.Ref, Since);
		}
	}
	const int32 Ni = P.Sk->Names.IndexOfByKey(FName(TEXT("NPC Neck [Neck]"))), Hi = P.Sk->Names.IndexOfByKey(FName(TEXT("NPC Head [Head]")));
	if (Ni < 0 || Hi < 0 || Ni >= NB || Hi >= NB || !P.Lead || P.bPlayer) return;   // no neck and head (horses ...): left as it is
	float GoalYaw = 0, GoalPitch = 0; bool bGoal = false;
	const TMap<FString, FPapVal>* St = P.Ref ? StateOf(Quests.Get(), P.Ref) : nullptr; const FPapVal* Ht = St ? St->Find(TEXT("setheadtracking")) : nullptr;
	static TSet<uint32> GraphHeadOff;                                                // the graph's HeadTrackingOff / HeadTrackingOn events (OpenSky animation-events.md): off = the head stays forward on its clip
	if (P.Beh) for (int32 e : P.Run.Fired) if (P.Beh->EventNames.IsValidIndex(e))
	{
		const FString& En = P.Beh->EventNames[e];
		if (En.Equals(TEXT("HeadTrackingOff"), ESearchCase::IgnoreCase)) GraphHeadOff.Add(P.Ref); else if (En.Equals(TEXT("HeadTrackingOn"), ESearchCase::IgnoreCase)) GraphHeadOff.Remove(P.Ref);
	}
	if (!P.bDead && !(Ht && !Ht->Truth()) && !(GraphHeadOff.Contains(P.Ref) && Knob(TEXT("DK_HEADTRACK_GRAPH"), 1) != 0) && Knob(TEXT("DK_HEADTRACK"), 1) != 0)   // knob DK_HEADTRACK_GRAPH=0: graph events ignored
	{
		auto Spot = [&](uint32 Ref, FVector& Out)
		{
			if (Ref == PlayerRef) { APawn* Pw = UGameplayStatics::GetPlayerPawn(GetWorld(), 0); if (Pw) Out = Pw->GetPawnViewLocation(); return Pw != nullptr; }
			const FPoser* O = PoserOf(Ref); if (!O || !O->Lead || O == &P) return false;
			Out = O->Lead->GetComponentLocation() + FVector(0, 0, 120 * GameXform::CM * O->Lead->GetComponentScale().Z); return true;
		};
		uint32 Want = (P.LookFor -= Dt) > 0 ? P.LookAt : 0u;
		if (!Want && St) if (const FPapVal* La = St->Find(TEXT("setlookat")); La && La->O.Form) Want = Quests->RefOf(La->O);   // ponytail: set on the actor's own script (an alias script's SetLookAt is kept on the alias)
		FVector At;
		if (!Want && Spot(PlayerRef, At) && FVector::Dist2D(At, P.Lead->GetComponentLocation()) <= 384 * GameXform::CM) P.LookHold = Gf(TEXT("fAIHoldDefaultHeadTrackTimer"), 5);   // 384: OpenSky's own number
		if (!Want && (P.LookHold -= Dt) > 0) Want = PlayerRef;
		if (Want && Spot(Want, At))
		{
			const FVector L = P.Lead->GetComponentTransform().InverseTransformPosition(At) / GameXform::CM; const FVector3f V(L.X, -L.Y, L.Z - 120);   // model units from its eyes (the body faces +y)
			const float Y = FMath::RadiansToDegrees(FMath::Atan2(-V.X, V.Y)), Pt = FMath::RadiansToDegrees(FMath::Atan2(V.Z, FVector2f(V.X, V.Y).Size()));   // + yaw = left, + pitch = up
			const float Xy = Gf(TEXT("fTrackXY"), 60);
			if (FMath::Abs(Y) <= 108) { bGoal = true; GoalYaw = FMath::Clamp(Y, -Xy, Xy); GoalPitch = FMath::Clamp(Pt, Gf(TEXT("fTrackMinZ"), -60), Gf(TEXT("fTrackMaxZ"), 60)); }   // further round: behind, looks ahead (108: OpenSky's)
		}
	}
	const bool bStay = bGoal && !P.bLookTurning && FMath::Abs(GoalYaw - P.LookYaw) <= Gf(TEXT("fTrackDeadZoneXY"), 8) && FMath::Abs(GoalPitch - P.LookPitch) <= Gf(TEXT("fTrackDeadZoneZ"), 8);   // at rest: stays while the goal is in the dead zone
	if (!bStay)
	{
		const FVector2f Angles(Gf(TEXT("fHeadTrackSpeedMinAngle"), 5), Gf(TEXT("fHeadTrackSpeedMaxAngle"), 10)), Speeds(Gf(TEXT("fHeadTrackSpeedMin"), 60), Gf(TEXT("fHeadTrackSpeedMax"), 200));
		auto Turn = [&](float& Now, float Goal) { const float Go = Goal - Now, S = FMath::GetMappedRangeValueClamped(Angles, Speeds, FMath::Abs(Go)) * Dt; Now += FMath::Clamp(Go, -S, S); return FMath::Abs(Goal - Now) > 0.01f; };   // degrees a second, blended between the two angles still to go
		const bool bYaw = Turn(P.LookYaw, GoalYaw), bPitch = Turn(P.LookPitch, GoalPitch);
		P.bLookTurning = bYaw || bPitch;
	}
	const float Yaw = FMath::DegreesToRadians(P.LookYaw) + P.LipHead.Z, Pitch = FMath::DegreesToRadians(P.LookPitch) + P.LipHead.X, Roll = P.LipHead.Y;   // + the lip track's turn (no limit, no speed)
	if (FMath::Abs(Yaw) + FMath::Abs(Pitch) + FMath::Abs(Roll) < 1e-4f) return;
	const FQuat4f Q = FQuat4f(FVector3f(0, 0, 1), Yaw) * FQuat4f(FVector3f(1, 0, 0), Pitch) * FQuat4f(FVector3f(0, 1, 0), Roll);   // model space: z up, +y ahead, +x its right (roll sign unknown: OpenSky lip.md)
	Model(); SetModelTurn(Ni, FQuat4f::Slerp(FQuat4f::Identity, Q, 0.4f) * MQ[Ni]);   // the neck about its own spot, every bone under it along
	Model(); SetModelTurn(Hi, FQuat4f::Slerp(FQuat4f::Identity, Q, 0.6f) * MQ[Hi]);   // then the head about its new spot
}

// Face morphs (OpenSky face-morphs.md, lip-sync.md) on the face part's morph targets (MakeSkin): an automatic layer (fear when
// it flees; anger in a fight; the line's TRDT emotion while it speaks; each weight moves to its goal at 2 + the goal's strength
// a second), blinks (fBlinkDownTime / UpTime, next after fBlinkDelayMin..Max), and the voice line's lip track (30 rows a second;
// slots 0-29 = TRI targets, 30-32 = head pitch, roll, yaw in radians; fades out over 0.15 s). Weights add, clamped 0..1.
// Eye drift on LookLeft / Right / Up / Down. ponytail: no dialogue menu (no such menu yet).
void ADovahWorld::FaceTick(FPoser& P, float Dt)
{
	static const TCHAR* Slot[30] = {TEXT("Aah"), TEXT("BigAah"), TEXT("BMP"), TEXT("ChJSh"), TEXT("DST"), TEXT("Eee"), TEXT("Eh"), TEXT("FV"), TEXT("I"), TEXT("K"), TEXT("N"), TEXT("Oh"), TEXT("OohQ"), TEXT("R"), TEXT("Th"), TEXT("W"),
		TEXT("BlinkLeft"), TEXT("BlinkRight"), TEXT("BrowDownLeft"), TEXT("BrowDownRight"), TEXT("BrowInLeft"), TEXT("BrowInRight"), TEXT("BrowUpLeft"), TEXT("BrowUpRight"), TEXT("LookDown"), TEXT("LookLeft"), TEXT("LookRight"), TEXT("LookUp"), TEXT("SquintLeft"), TEXT("SquintRight")};   // OpenSky lip.md (inferred there)
	static const TCHAR* Emo[8] = {nullptr, TEXT("DialogueAnger"), TEXT("DialogueDisgusted"), TEXT("DialogueFear"), TEXT("DialogueSad"), TEXT("DialogueHappy"), TEXT("DialogueSurprise"), TEXT("DialoguePuzzled")};   // TRDT emotion type (proven: xEdit wbEmotionTypeEnum) -> its TRI target (OpenSky face-morphs.md)
	TMap<FName, float> W;
	P.LipHead = FVector3f::ZeroVector; P.SpeakFor -= Dt;
	const FLipTrack& L = P.Lip;
	if (P.LipT >= 0 && L.Frames > 0 && L.Slots > 0 && L.Grid.Num() >= L.Frames * L.Slots)
	{
		P.LipT += Dt;
		const float End = (L.First + L.Frames) / 30.f, Fade = P.LipT <= End ? 1.f : 1.f - (P.LipT - End) / 0.15f;
		const float Row = FMath::Clamp(FMath::Min(P.LipT, End) * 30.f - L.First, 0.f, float(L.Frames - 1)); const int32 R0 = int32(Row), R1 = FMath::Min(R0 + 1, L.Frames - 1);
		auto At = [&](int32 s) { return s < L.Slots ? FMath::Lerp(L.Grid[R0 * L.Slots + s], L.Grid[R1 * L.Slots + s], Row - R0) * FMath::Max(Fade, 0.f) : 0.f; };
		for (int32 s = 0; s < 30 && s < L.Slots && L.Slots >= 30; ++s) if (const float V = At(s)) W.FindOrAdd(Slot[s]) += V;   // 8-slot creature tracks drive nothing
		if (L.Slots >= 33) P.LipHead = FVector3f(At(30), At(31), At(32));
		if (Fade <= 0) P.LipT = -1;
	}
	USkinnedMeshComponent* K = P.Face; USkeletalMesh* SK = K ? Cast<USkeletalMesh>(K->GetSkinnedAsset()) : nullptr;
	if (!SK || !K->IsVisible() || Knob(TEXT("DK_FACE"), 1) == 0) return;
	TMap<FName, float> Goal;
	const FMind* M = P.Mind.Get(); const bool bSpeaks = P.SpeakFor > 0;
	if (M && M->bFlee) Goal.Add(TEXT("DialogueFear"), 1);
	else if (M && M->bHostile) Goal.Add(bSpeaks ? TEXT("DialogueAnger") : TEXT("CombatAnger"), 1);
	else if (bSpeaks && P.Emotion > 0 && P.Emotion < 8) Goal.Add(Emo[P.Emotion], FMath::Clamp(P.EmotionValue / 100.f, 0.f, 1.f));
	else if (M && M->Npc && Knob(TEXT("DK_MOOD_FACE"), 1) != 0)                      // rule 4: the Mood actor value's Mood* target at 0.5 (OpenSky face-morphs.md); knob DK_MOOD_FACE=0: off
	{
		static const TCHAR* MoodT[8] = {nullptr, TEXT("MoodAnger"), TEXT("MoodFear"), TEXT("MoodHappy"), TEXT("MoodSad"), TEXT("MoodSurprise"), TEXT("MoodPuzzled"), TEXT("MoodDisgusted")};   // Mood 0-7 order: OpenSky's table (unproven against xEdit's mood enum)
		static TMap<uint32, uint8> MoodOf;                                           // NPC_ -> AIDT byte 4 (the base value; ponytail: a script's SetActorValue("Mood") is not seen here)
		uint8* Mo = MoodOf.Find(M->Npc);
		if (!Mo) { uint8 V = 0; if (const FRecordInfo* R = Game.Records.Find(M->Npc)) GameFiles::ForSub(R->Raw, [&](const FString& S, const uint8* D, int32 Len) { if (S == TEXT("AIDT") && Len > 4) V = D[4]; }); Mo = &MoodOf.Add(M->Npc, V); }
		if (*Mo > 0 && *Mo < 8) Goal.Add(MoodT[*Mo], 0.5f);
	}
	float Strong = 0; for (const TPair<FName, float>& G : Goal) { Strong = FMath::Max(Strong, G.Value); P.Expr.FindOrAdd(G.Key); }
	const float Step = (2 + Strong) * Dt;
	for (TPair<FName, float>& E : P.Expr) { const float To = Goal.FindRef(E.Key); E.Value = FMath::Abs(To - E.Value) <= Step ? To : E.Value + FMath::Sign(To - E.Value) * Step; W.FindOrAdd(E.Key) += E.Value; }
	if (Knob(TEXT("DK_EYE_DRIFT"), 1) != 0)                                         // eye drift (OpenSky face-morphs.md): a new point every fAIHeadTrackPickNewOffsetTimer s, random in the shown
	{                                                                              // emotion's fEye(Heading|Pitch)(Min|Max)OffsetEmotion<E> (radians), as LookLeft/Right/Up/Down = degrees / fTrackEyeXY (28) / fTrackEyeZ (20). Knob DK_EYE_DRIFT=0
		static TMap<const FPoser*, FVector3f> Drift;                               // heading, pitch, seconds to the next pick. ponytail: entries of unloaded actors stay (a few bytes each)
		FVector3f& D = Drift.FindOrAdd(&P, FVector3f(0, 0, FMath::FRand() * 2));
		if ((D.Z -= Dt) <= 0)
		{
			const TCHAR* E = TEXT("Neutral");
			for (const TPair<FName, float>& G : Goal) { const FString N = G.Key.ToString(); if (N.EndsWith(TEXT("Anger"))) E = TEXT("Angry"); else if (N.EndsWith(TEXT("Fear"))) E = TEXT("Fear"); else if (N.EndsWith(TEXT("Happy"))) E = TEXT("Happy"); else if (N.EndsWith(TEXT("Sad"))) E = TEXT("Sad"); }
			auto R = [&](const TCHAR* Axis) { return FMath::FRandRange(Gf(*FString::Printf(TEXT("fEye%sMinOffsetEmotion%s"), Axis, E), 0.f), Gf(*FString::Printf(TEXT("fEye%sMaxOffsetEmotion%s"), Axis, E), 0.f)); };   // missing GMST = 0 (the wiki values are not typed here)
			D = FVector3f(R(TEXT("Heading")), R(TEXT("Pitch")), Gf(TEXT("fAIHeadTrackPickNewOffsetTimer"), 2.f));
		}
		const float H = FMath::RadiansToDegrees(D.X) / Gf(TEXT("fTrackEyeXY"), 28.f), Pt = FMath::RadiansToDegrees(D.Y) / Gf(TEXT("fTrackEyeZ"), 20.f);
		W.FindOrAdd(H > 0 ? TEXT("LookLeft") : TEXT("LookRight")) += FMath::Abs(H); W.FindOrAdd(Pt > 0 ? TEXT("LookUp") : TEXT("LookDown")) += FMath::Abs(Pt);
	}
	if (P.BlinkT < 0 && (P.BlinkIn -= Dt) <= 0) P.BlinkT = 0;
	if (P.BlinkT >= 0)
	{
		const float Dn = Gf(TEXT("fBlinkDownTime"), 0.04f), Up = Gf(TEXT("fBlinkUpTime"), 0.14f);
		const float B = (P.BlinkT += Dt) < Dn ? P.BlinkT / Dn : FMath::Max(0.f, 1 - (P.BlinkT - Dn) / Up);
		W.FindOrAdd(TEXT("BlinkLeft")) += B; W.FindOrAdd(TEXT("BlinkRight")) += B;
		if (P.BlinkT >= Dn + Up) { P.BlinkT = -1; P.BlinkIn = FMath::FRandRange(Gf(TEXT("fBlinkDelayMin"), 0.5f), Gf(TEXT("fBlinkDelayMax"), 2.5f)); }   // each face its own times
	}
	K->ActiveMorphTargets.Reset(); K->MorphTargetWeights.Init(0.f, SK->GetMorphTargets().Num());
	int32 Missing = 0;
	for (const TPair<FName, float>& X : W)
	{
		int32 i = -1; UMorphTarget* T = X.Value > 1e-3f ? SK->FindMorphTargetAndIndex(X.Key, i) : nullptr;   // names match without case (FName): BMp, w ... (OpenSky lip.md)
		if (T && K->MorphTargetWeights.IsValidIndex(i)) { K->ActiveMorphTargets.Add(T, i); K->MorphTargetWeights[i] = FMath::Clamp(X.Value, 0.f, 1.f); }
		else Missing += X.Value > 1e-3f;
	}
	K->MarkRenderDynamicDataDirty();
	static int32 Told = 0; if (Missing && Told++ < 3) UE_LOG(LogDovahWorld, Display, TEXT("face %s: %d weights name no target of its TRI (counted, nothing changed)"), *K->GetName(), Missing);
}

// A line said by Ref (scene lines: DovahQuests): its .fuz lip track (FUZE header, lip size at byte 8, the lip block at 12: OpenSky
// fuz.md), its emotion (TRDT), who it looks at for Seconds (the action's HTID alias; 0 = no one given).
void ADovahWorld::Speak(uint32 Ref, const FString& Fuz, uint32 LookAt, uint32 Emotion, uint32 EmotionValue, float Seconds)
{
	FPoser* P = PoserOf(Ref);
	if (!P) return;
	P->LookAt = LookAt; P->LookFor = LookAt ? Seconds : 0; P->SpeakFor = Seconds; P->Emotion = Emotion; P->EmotionValue = EmotionValue;
	P->Lip = FLipTrack(); P->LipT = -1;
	TArray<uint8> B; const int32* A = Fuz.IsEmpty() ? nullptr : InArchive.Find(Fuz);
	if (A && Archives[*A].Read(Fuz, B) && B.Num() >= 12 && !FMemory::Memcmp(B.GetData(), "FUZE", 4) && 12 + int64(U32At(B.GetData() + 8)) <= B.Num() && GameFiles::Lip(B.GetData() + 12, int32(U32At(B.GetData() + 8)), P->Lip)) P->LipT = 0;
	else if (!Fuz.IsEmpty()) { static int32 Told = 0; if (Told++ < 3) UE_LOG(LogDovahWorld, Display, TEXT("lip sync: %s has no readable lip track (mouth still)"), *Fuz); }   // ponytail: a loose .lip beside a .xwm not looked for
	if (B.Num() && P->Lead) { const int32 Hb = P->Lead->GetBoneIndex(TEXT("NPC Head [Head]")); PlayVoice(Ref, Hb != INDEX_NONE ? P->Lead->GetBoneLocation(TEXT("NPC Head [Head]")) : P->Lead->GetComponentLocation(), B); }   // the voice (DovahFx PlayVoice)
}
