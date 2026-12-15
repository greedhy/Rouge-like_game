// 主要调用链：行为树攻击标签 → 选择器 TryChooseAttack → ActivateAbility 建立预警 → Advance 按蒙太奇接触时间结算 → EndAbility 清理。
#include "AbilitySystem/Ability/TelegraphedEnemyAbility.h"
#include "AbilitySystem/Unified/Nodes/AbilityCharacterNodeExecutions.h"
#include "AbilitySystem/Unified/Nodes/AbilityMovementNodeExecutions.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "NativeGameplayTags.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystem/MyAbilitySystemLibrary.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "AIController.h"
#include "TimerManager.h"
#include "MyGameplayTags.h"
#include "Roguelike/DungeonRunDirector.h"

UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_SGSelect, "Abilities.Attack.ConfiguredMonster");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_DemonClaw, "Abilities.Demon.Claw");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_DemonTail, "Abilities.Demon.Tailspin");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_DemonClawCD, "Cooldown.Demon.Claw");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_DemonTailCD, "Cooldown.Demon.Tailspin");
UDemonClawAbility::UDemonClawAbility()
{
    SetAssetTags(FGameplayTagContainer(TAG_DemonClaw));
    CooldownIdentity = TAG_DemonClawCD;
}
UDemonTailspinAbility::UDemonTailspinAbility()
{
    SetAssetTags(FGameplayTagContainer(TAG_DemonTail));
    CooldownIdentity = TAG_DemonTailCD;
}

UStoneGolemCooldownEffect::UStoneGolemCooldownEffect()
{
    DurationPolicy = EGameplayEffectDurationType::HasDuration;
    DurationMagnitude = FScalableFloat(1.f);
}
UTelegraphedEnemyAbility::UTelegraphedEnemyAbility()
{
    InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerActor;
    NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerOnly;
    DebuffChance = 0;
    KnockbackChance = 0;
    DeathImpulseMagnitude = 0;
    KnockbackForceMagnitude = 0;
    bIsRadialDamage = false;
}
// 保持原怪物资产只读，激活时复制一次完整的动作参数。
bool UTelegraphedEnemyAbility::ReadAttackTuning(const ATelegraphedEnemyCharacter&, FStoneGolemAttackTuning& Out) const
{
    if (!AttackConfig)
    {
        return false;
    }
    Out = AttackConfig->Tuning;
    return true;
}

// 检查配置、骨骼、生命状态、目标阵营、距离和视线，再交由 GAS 检查激活条件。
bool UTelegraphedEnemyAbility::CanActivateAbility(FGameplayAbilitySpecHandle Handle,
                                                  const FGameplayAbilityActorInfo* Info,
                                                  const FGameplayTagContainer* Source,
                                                  const FGameplayTagContainer* Target,
                                                  FGameplayTagContainer* Relevant) const
{
    auto* Actor = Info ? Cast<ATelegraphedEnemyCharacter>(Info->AvatarActor.Get()) : nullptr;
    if (UAbilityMovementOwnershipComponent::HasActiveClaim(Actor))
    {
        return false;
    }
    FString Error;
    FStoneGolemAttackTuning Tuning;
    if (!Actor || !Info->AbilitySystemComponent.IsValid() || !ReadAttackTuning(*Actor, Tuning) || !Tuning.Validate(Error) ||
        !Actor->GetCombatConfig() || !Actor->GetCombatConfig()->DamageEffect ||
        !FMath::IsFinite(Actor->GetCombatConfig()->BaseDamage) || Actor->GetCombatConfig()->BaseDamage < 0 ||
        Actor->IsDead_Implementation() || Actor->IsDungeonPoolSleeping() || Actor->IsAttacking() || Actor->bIsStunned ||
        Actor->IsCombatReactionBlocking() ||
        !Actor->GetMesh()->GetAnimInstance() || !Actor->GetMesh()->GetSkeletalMeshAsset() ||
        Actor->GetMesh()->GetSkeletalMeshAsset()->GetSkeleton() != Tuning.Montage->GetSkeleton())
        return false;
    AActor* Victim = Actor->CombatTarget;
    if (!IsValid(Victim) || !Victim->Implements<UCombatInterface>() || ICombatInterface::Execute_IsDead(Victim) ||
        !UMyAbilitySystemLibrary::IsNotFriend(Actor, Victim) || !ADungeonRunDirector::AllowsCombat(Actor, Victim) ||
        Actor->GetDistanceTo(Victim) > Tuning.ActivationRange)
        return false;
    if (Tuning.bRequireLineOfSight &&
        !StoneGolemGeometry::Visible(Actor->GetWorld(), Actor, Actor->GetActorLocation(), Victim->GetActorLocation()))
        return false;
    return Super::CanActivateAbility(Handle, Info, Source, Target, Relevant);
}
// 以技能独立的冷却标签判断是否仍在冷却。
bool UTelegraphedEnemyAbility::CheckCooldown(FGameplayAbilitySpecHandle, const FGameplayAbilityActorInfo* Info,
                                             FGameplayTagContainer*) const
{
    return Info && Info->AbilitySystemComponent.IsValid() && CooldownIdentity.IsValid() &&
           !Info->AbilitySystemComponent->HasMatchingGameplayTag(CooldownIdentity);
}
// 仅在权威端把本次快照的冷却时长写入自身 GE。
void UTelegraphedEnemyAbility::ApplyCooldown(FGameplayAbilitySpecHandle, const FGameplayAbilityActorInfo* Info,
                                             FGameplayAbilityActivationInfo) const
{
    if (!Info || !Info->IsNetAuthority())
        return;
    auto* ASC = Info->AbilitySystemComponent.Get();
    auto Spec = ASC->MakeOutgoingSpec(UStoneGolemCooldownEffect::StaticClass(), 1, ASC->MakeEffectContext());
    if (Spec.IsValid())
    {
        Spec.Data->SetDuration(Snapshot.Cooldown / AttackRate, true);
        Spec.Data->DynamicGrantedTags.AddTag(CooldownIdentity);
        ASC->ApplyGameplayEffectSpecToSelf(*Spec.Data.Get());
    }
}
// 冻结攻击参数和对象池租约，建立预警并暂停移动，启动阶段定时器。
void UTelegraphedEnemyAbility::ActivateAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                                               FGameplayAbilityActivationInfo Activation, const FGameplayEventData*)
{
    Serial = 0;
    DodgeAttackId = FGuid::NewGuid();
    bHit = false;
    bLocked = false;
    bMontageStarted = false;
    LockedSurface.Reset();
    LockedTriangles.Reset();
    if (!Info || !Info->IsNetAuthority() || !CanActivateAbility(Handle, Info))
    {
        Abort();
        return;
    }
    Golem = Cast<ATelegraphedEnemyCharacter>(Info->AvatarActor.Get());
    // 冻结本次伤害与池租约，后续回调必须仍属于同一次生命和攻击。
    if (!ReadAttackTuning(*Golem, Snapshot))
    {
        Abort();
        return;
    }
    SnapshotDamage = Golem->GetCombatConfig()->BaseDamage * Snapshot.DamageMultiplier;
    SelectedTarget = Golem->CombatTarget;
    SnapshotDamageEffect = Golem->GetCombatConfig()->DamageEffect;
    SnapshotDamageType =
        AttackConfig && AttackConfig->DamageType.IsValid() ? AttackConfig->DamageType : FMyGameplayTags::Get().Damage_Physics;
    Lease = Golem->GetDungeonPoolLease();
    ResetAttackClock();
    if (!UpdateAim() || !CommitAbility(Handle, Info, Activation))
    {
        Abort();
        return;
    }
    Serial = Golem->BeginAttack(Snapshot, Center, Yaw);
    if (!Serial)
    {
        Abort();
        return;
    }
    // 攻击期间撤销 AI 移动与焦点，保存移动配置供正常收尾恢复。
    auto* Movement = Golem->GetCharacterMovement();
    PreviousMovementMode = Movement->MovementMode;
    PreviousDesiredRotation = Movement->bUseControllerDesiredRotation;
    Movement->StopMovementImmediately();
    Movement->DisableMovement();
    Movement->bUseControllerDesiredRotation = false;
    if (auto* AI = Cast<AAIController>(Golem->GetController()))
    {
        AI->StopMovement();
        AI->ClearFocus(EAIFocusPriority::Gameplay);
    }
    bLocked = Snapshot.LockTime <= 0;
    if (bLocked)
        StoneGolemGeometry::BuildSurface(GetWorld(), Golem.Get(), Snapshot, Center, Yaw, LockedSurface,
                                         LockedTriangles);
    GetWorld()->GetTimerManager().SetTimer(UpdateTimer, this, &ThisClass::Advance, .01f, true);
    Advance();
}
// 锁定前更新朝向与地面中心；地面目标使用激活时选定的目标。
bool UTelegraphedEnemyAbility::UpdateAim()
{
    if (!Golem.IsValid())
        return false;
    if (IsValid(Golem->CombatTarget))
    {
        const FVector Direction = Golem->CombatTarget->GetActorLocation() - Golem->GetActorLocation();
        if (!Direction.IsNearlyZero())
            Yaw = Direction.Rotation().Yaw;
    }
    FVector Origin =
        Golem->GetActorLocation() - FVector(0, 0, Golem->GetCapsuleComponent()->GetScaledCapsuleHalfHeight());
    if (Snapshot.bTargetGround)
    {
        if (!SelectedTarget.IsValid())
            return false;
        Origin = SelectedTarget->GetActorLocation();
        if (const auto* Character = Cast<ACharacter>(SelectedTarget.Get()))
            Origin.Z -= Character->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    }
    const FVector Candidate = Origin + FRotator(0, Yaw, 0).RotateVector(Snapshot.CenterOffset);
    if (!StoneGolemGeometry::Project(GetWorld(), Golem.Get(), Candidate, Snapshot.HeightTolerance, Center))
        return false;
    Golem->SetActorRotation(FRotator(0, Yaw, 0));
    return true;
}
void UTelegraphedEnemyAbility::ResetAttackClock()
{
    LastWarning = LastAttackSample = GetWorld()->GetTimeSeconds();
    AttackElapsed = 0.f;
    AttackRate = Golem->GetIceAttackRate();
}

// 先结算上一采样段，再同步新速度；始终用蒙太奇位置判定接触帧，避免在命中前后跳帧。
float UTelegraphedEnemyAbility::SampleAttackClock(double Now)
{
    AttackElapsed += (Now - LastAttackSample) * AttackRate;
    LastAttackSample = Now;
    const float NewRate = Golem->GetIceAttackRate();
    if (NewRate != AttackRate)
    {
        AttackRate = NewRate;
        auto* ASC = CurrentActorInfo->AbilitySystemComponent.Get();
        if (bMontageStarted && ASC && ASC->GetAnimatingAbility() == this)
        {
            ASC->CurrentMontageSetPlayRate(Snapshot.PlayRate * AttackRate);
        }
    }
    return AttackElapsed;
}

// 检查攻击归属，推进锁定、动画、唯一命中窗口与后摇结束。
void UTelegraphedEnemyAbility::Advance()
{
    if (!IsActive())
        return;
    if (!Golem.IsValid() || !Golem->IsAttackCurrent(Serial, Lease) || Golem->bIsStunned || Golem->IsIceFrozen())
    {
        Abort();
        return;
    }
    const double Now = GetWorld()->GetTimeSeconds();
    const float Elapsed = SampleAttackClock(Now);
    // 锁定之前同步预警；锁定时保存地表三角形，命中沿用同一范围。
    if (!bLocked)
    {
        if (!UpdateAim())
        {
            Abort();
            return;
        }
        if (Elapsed >= Snapshot.LockTime || Now - LastWarning >= .1)
        {
            Golem->UpdateWarning(Serial, Center, Yaw, &Snapshot);
            LastWarning = Now;
        }
        bLocked = Elapsed >= Snapshot.LockTime;
        if (bLocked)
            StoneGolemGeometry::BuildSurface(GetWorld(), Golem.Get(), Snapshot, Center, Yaw, LockedSurface,
                                             LockedTriangles);
    }
    if (!bMontageStarted && Elapsed >= Snapshot.AnimationDelay)
    {
        bMontageStarted = true;
        if (CurrentActorInfo->AbilitySystemComponent->PlayMontage(this, CurrentActivationInfo, Snapshot.Montage,
                                                                  Snapshot.PlayRate * AttackRate) <= 0)
        {
            Abort();
            return;
        }
    }
    // 以动画位置作为唯一命中时钟，超出容差则取消而不补发迟到伤害。
    if (bMontageStarted && !bHit)
    {
        auto* Anim = Golem->GetMesh()->GetAnimInstance();
        if (!Anim || !Anim->Montage_IsActive(Snapshot.Montage))
        {
            Abort();
            return;
        }
        const float Position = Anim->Montage_GetPosition(Snapshot.Montage);
        if (Position >= Snapshot.ContactTime)
        {
            // The montage is the only hit clock; missed windows do not generate delayed damage.
            if (Position > Snapshot.ContactTime + Snapshot.ContactTolerance)
            {
                Abort();
                return;
            }
            bHit = true;
            const TWeakObjectPtr<UTelegraphedEnemyAbility> WeakThis(this);
            // 每段重新预警产生新的Serial；同段通知只执行一次，子类仍复用原专属命中动作。
            if (!DispatchExecutionAction(TEXT("Enemy.Contact"), Serial,
                                         [WeakThis](int32)
                                         {
                                             if (auto* Self = WeakThis.Get())
                                             {
                                                 Self->ResolveHit();
                                             }
                                         }))
            {
                Abort();
                return;
            }
            if (!IsActive())
                return;
        }
    }
    if (Elapsed > Snapshot.RecoveryEnd + .25f || (Elapsed >= Snapshot.RecoveryEnd && bHit))
        EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, !bHit);
}
// 先粗查附近存活角色，再按阵营、锁定地面、几何形状和视线筛选实际受击者。
void UTelegraphedEnemyAbility::GatherTargets(TArray<AActor*>& Out) const
{
    Out.Reset();
    FAbilitySourceToken Source;
    FString Error;
    if (!Golem.IsValid() || !Golem->IsAttackCurrent(Serial, Lease) ||
        !AbilityExecutionIdentity::CaptureSource(Golem.Get(), Source, Error))
    {
        return;
    }
    AbilityCharacterActions::GatherTelegraphedTargets(Source, Snapshot, Center, Yaw, LockedSurface, LockedTriangles,
                                                      SelectedTarget.Get(), Out);
}
// 计算命中特效落点，并将当前合法目标交给伤害结算。
void UTelegraphedEnemyAbility::ResolveHit()
{
    if (!Golem.IsValid() || !Golem->IsAttackCurrent(Serial, Lease))
        return;
    FVector Impact = Center;
    const FVector Weapon = Snapshot.bTargetGround ? Center
                           : Snapshot.bImpactAtTarget && SelectedTarget.IsValid()
                               ? SelectedTarget->GetActorLocation()
                               : Golem->GetMesh()->GetSocketLocation(Snapshot.ImpactSocket);
    FVector Projected;
    if (StoneGolemGeometry::Project(GetWorld(), Golem.Get(), FVector(Weapon.X, Weapon.Y, Center.Z),
                                    Snapshot.HeightTolerance, Projected))
        Impact = Projected;
    Golem->ShowImpact(Serial, Impact);
    FAbilitySourceToken Source;
    FString Error;
    if (!AbilityExecutionIdentity::CaptureSource(Golem.Get(), Source, Error))
    {
        return;
    }
    AbilityCharacterActions::ObserveTelegraphedAttack(Source, Snapshot, Center, Yaw, LockedSurface,
        LockedTriangles, SelectedTarget.Get(), DodgeAttackId);
    TArray<AActor*> Targets;
    GatherTargets(Targets);
    ApplyHitTargets(Targets);
}
// 逐个目标重新检查攻击归属，使用伤害快照与击退参数走统一 GAS 伤害通路。
void UTelegraphedEnemyAbility::ApplyHitTargets(const TArray<AActor*>& Targets)
{
    FAbilitySourceToken Source;
    FString Error;
    if (!Golem.IsValid() || !Golem->IsAttackCurrent(Serial, Lease) ||
        !AbilityExecutionIdentity::CaptureSource(Golem.Get(), Source, Error))
    {
        return;
    }
    auto Params = MakeDamageEffectParamsFromClassDefaults();
    Params.DamageGameplayEffectClass = SnapshotDamageEffect;
    Params.DamageType = SnapshotDamageType;
    Params.BaseDamage = SnapshotDamage;
    FAbilityCharacterActionCallbacks Callbacks;
    Callbacks.BeforeActorDamage = [this](AActor* Target)
    {
        ReportOffensiveAttack(Target);
    };
    Callbacks.IsCurrent = [this, Session = GetExecutionSession()]()
    {
        return Session && Session->IsSourceCurrent() && GetExecutionSession() == Session && IsActive() &&
               Golem.IsValid() && Golem->IsAttackCurrent(Serial, Lease);
    };
    AbilityCharacterActions::ApplyTelegraphedTargets(Source, Params, Snapshot, Targets, Callbacks, DodgeAttackId);
}
// 将异常、中断或失效统一转入取消收尾。
void UTelegraphedEnemyAbility::Abort()
{
    EndAbility(CurrentSpecHandle, CurrentActorInfo, CurrentActivationInfo, true, true);
}
// 停定时器和所属蒙太奇，结束预警；仅同一租约的存活角色恢复移动。
void UTelegraphedEnemyAbility::EndAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                                          FGameplayAbilityActivationInfo Activation, bool Replicate, bool Cancelled)
{
    CloseExecutionSession(Cancelled);
    if (GetWorld())
        GetWorld()->GetTimerManager().ClearTimer(UpdateTimer);
    if (Serial && Golem.IsValid())
    {
        if (Info && Info->AbilitySystemComponent.IsValid() &&
            Info->AbilitySystemComponent->GetAnimatingAbility() == this)
            Info->AbilitySystemComponent->CurrentMontageStop(.15f);
        Golem->FinishAttack(Serial);
        if (!Golem->IsAttacking() && !Golem->IsDead_Implementation() && !Golem->IsDungeonPoolSleeping() &&
            Golem->GetDungeonPoolLease() == Lease)
        {
            Golem->GetCharacterMovement()->SetMovementMode(EMovementMode(PreviousMovementMode));
            Golem->GetCharacterMovement()->bUseControllerDesiredRotation = PreviousDesiredRotation;
            Golem->RefreshMovementSpeed();
        }
    }
    Serial = 0;
    Golem.Reset();
    SelectedTarget.Reset();
    Super::EndAbility(Handle, Info, Activation, Replicate, Cancelled);
}
UTelegraphedSelectAttack::UTelegraphedSelectAttack()
{
    InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerActor;
    NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::ServerOnly;
    SetAssetTags(FGameplayTagContainer(TAG_SGSelect));
}
// 在服务器把行为树的通用攻击请求转交角色选招，然后立即结束选择器。
void UTelegraphedSelectAttack::ActivateAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                                               FGameplayAbilityActivationInfo Activation, const FGameplayEventData*)
{
    if (Info && Info->IsNetAuthority())
        if (auto* Actor = Cast<ATelegraphedEnemyCharacter>(Info->AvatarActor.Get()))
            Actor->TryChooseAttack();
    EndAbility(Handle, Info, Activation, true, false);
}
