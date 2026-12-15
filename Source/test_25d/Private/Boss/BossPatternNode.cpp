// 调用链：图节点先建立真实红区，再按图时钟派发一次。动画 GA 则由接触帧调用完全相同的场地方法。
#include "Boss/BossPatternNode.h"
#include "Boss/BossPatternField.h"
#include "Boss/BossPatternAbility.h"
#include "AbilitySystem/Unified/AbilityNodeRegistry.h"
#include "AbilitySystem/Unified/AbilityGraphInstance.h"
#include "AbilitySystem/Unified/Nodes/AbilityMovementNodeExecutions.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "GameFramework/CharacterMovementComponent.h"

// 与正式 GA 共用边界校验。
bool UBossPatternNodeConfig::Validate(FString& Error) const
{
    return Pattern.Validate(Error);
}

// 只接受具有可核验动画和地面材质的怪物，图不能替玩家取得关底移动控制权。
bool UBossPatternNodeExecution::Start(UAbilityGraphInstance& Owner, const FGuid& Id, const UAbilityNodeConfig& Config,
                                      const FAbilityNodeInput& InInput, FString& Error)
{
    if (!Super::Start(Owner, Id, Config, InInput, Error))
    {
        return false;
    }
    const auto& Row = CastChecked<UBossPatternNodeConfig>(&Config)->Pattern;
    auto* Enemy = Cast<ATelegraphedEnemyCharacter>(Input.SourceToken.Avatar.Get());
    FStoneGolemAttackTuning Animation;
    FVector Aim = Input.Origin;
    if (!Enemy || Enemy->IsAttacking() || !UBossPatternAbility::AnimationFor(*Enemy, Row, Animation) ||
        (Input.LiveTargetToken.IsSet() &&
         !AbilityExecutionIdentity::ResolveTarget(Input.SourceToken, *Input.LiveTargetToken, Aim)) ||
        FVector::Dist2D(Enemy->GetActorLocation(), Aim) > Row.ActivationRange)
    {
        Error = TEXT("Boss field needs a free presentation host with a valid target.");
        return false;
    }
    Movement = UAbilityMovementOwnershipComponent::FindOrCreate(Enemy);
    Lease = Movement.IsValid() ? Movement->TryAcquire(this, Input.SourceToken, Error) : FGuid();
    if (!Lease.IsValid())
    {
        return false;
    }
    Enemy->GetCharacterMovement()->StopMovementImmediately();
    Enemy->GetCharacterMovement()->DisableMovement();
    auto Data = Input;
    Data.DamageParams.BaseDamage *= Row.DamageScale;
    Field = ABossPatternField::Warn(Data, Row, Animation, Aim, FGuid::NewGuid(), Error);
    Remaining = Row.Warning;
    if (!Field.IsValid())
    {
        Movement->Release(this, Lease);
        Lease.Invalidate();
        return false;
    }
    return true;
}

// Applied 表示释放已提交。Completed 表示宿主可继续，持续场地自行到期。
void UBossPatternNodeExecution::Advance(float DeltaSeconds)
{
    if (bStopped || !GraphOwner.IsValid())
    {
        return;
    }
    auto* Enemy = Cast<ATelegraphedEnemyCharacter>(Input.SourceToken.Avatar.Get());
    if (!Enemy || Enemy->bIsStunned || Enemy->IsIceFrozen() || Enemy->IsCombatReactionBlocking())
    {
        GraphOwner->Cancel(EAbilityGraphEndReason::Cancelled);
        return;
    }
    if (!bReleased)
    {
        Remaining -= DeltaSeconds;
        if (Remaining > 0)
        {
            return;
        }
        if (!Field.IsValid() || !Field->Release())
        {
            if (!bStopped && GraphOwner.IsValid())
            {
                GraphOwner->Cancel(EAbilityGraphEndReason::Failed);
            }
            return;
        }
        bReleased = true;
        if (bStopped || !GraphOwner.IsValid() || !GraphOwner->Publish(InvocationId, TEXT("Applied"), Input))
        {
            return;
        }
    }
    if (!bStopped && GraphOwner.IsValid() && (!Field.IsValid() || Field->IsDetached()))
    {
        GraphOwner->Publish(InvocationId, TEXT("Completed"), Input);
    }
}

// 先撤销回调，再归还移动。世界接管的飞行物和柱体没有图/GA 强引用。
void UBossPatternNodeExecution::Stop(EAbilityGraphEndReason Reason)
{
    if (bStopped)
    {
        return;
    }
    Super::Stop(Reason);
    if (Field.IsValid() && !Field->IsDetached())
    {
        Field->Destroy();
    }
    if (Movement.IsValid() && Lease.IsValid())
    {
        Movement->Release(this, Lease);
    }
}

// 本节点的作用结果是释放事件，不把预警落点当作已经命中的活目标。
void BossPatternNodes::Register(FAbilityNodeRegistry& Registry)
{
    FAbilityNodeDescriptor Descriptor;
    Descriptor.TypeId = TEXT("Field.BossPattern");
    if (Registry.Find(Descriptor.TypeId))
    {
        return;
    }
    Descriptor.ConfigClass = UBossPatternNodeConfig::StaticClass();
    Descriptor.ExecutionClass = UBossPatternNodeExecution::StaticClass();
    Descriptor.InputPayload = EAbilityPortPayload::Origin;
    Descriptor.bIsAsync = true;
    Descriptor.bSupportsActorTargets = true;
    Descriptor.Ports = {{TEXT("Applied"), EAbilityPortPayload::Origin, false},
                        {TEXT("Completed"), EAbilityPortPayload::Origin, true},
                        {TEXT("Cancelled"), EAbilityPortPayload::Origin, true},
                        {TEXT("Failed"), EAbilityPortPayload::Origin, true}};
    FString Error;
    ensureAlwaysMsgf(Registry.Register(Descriptor, Error), TEXT("Boss pattern registration failed: %s"), *Error);
}
