// 调用链：原行为树 / 关底轮换 → 新 GA → 父类预警与接触派发 → 场地释放，正常收尾恢复原移动。
#include "Boss/BossPatternAbility.h"
#include "Boss/BossPatternDirectorComponent.h"
#include "Boss/BossPatternField.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "AbilitySystem/Ability/GruxEnemyAbility.h"
#include "StoneGolem/StoneGolemAbility.h"
#include "Animation/AnimMontage.h"
#include "NativeGameplayTags.h"

UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossPhaseRoar, "Abilities.Boss.PhaseRoar");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossPhaseRoarCooldown, "Cooldown.Boss.PhaseRoar");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossDelayedCircles, "Abilities.Boss.DelayedCircles");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossDelayedCirclesCooldown, "Cooldown.Boss.DelayedCircles");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossCharge, "Abilities.Boss.Charge");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossChargeCooldown, "Cooldown.Boss.Charge");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossNova, "Abilities.Boss.Nova");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossNovaCooldown, "Cooldown.Boss.Nova");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossBarrage, "Abilities.Boss.Barrage");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossBarrageCooldown, "Cooldown.Boss.Barrage");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossPillars, "Abilities.Boss.Pillars");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossPillarsCooldown, "Cooldown.Boss.Pillars");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossSpinningAxe, "Abilities.Boss.SpinningAxe");
UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_BossSpinningAxeCooldown, "Cooldown.Boss.SpinningAxe");

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossPhaseRoarAbility::UBossPhaseRoarAbility()
{
    Kind = EBossPattern::PhaseRoar;
    SetAssetTags(FGameplayTagContainer(TAG_BossPhaseRoar));
    CooldownIdentity = TAG_BossPhaseRoarCooldown;
}

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossDelayedCirclesAbility::UBossDelayedCirclesAbility()
{
    Kind = EBossPattern::DelayedCircles;
    SetAssetTags(FGameplayTagContainer(TAG_BossDelayedCircles));
    CooldownIdentity = TAG_BossDelayedCirclesCooldown;
}

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossChargeAbility::UBossChargeAbility()
{
    Kind = EBossPattern::Charge;
    SetAssetTags(FGameplayTagContainer(TAG_BossCharge));
    CooldownIdentity = TAG_BossChargeCooldown;
}

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossNovaAbility::UBossNovaAbility()
{
    Kind = EBossPattern::Nova;
    SetAssetTags(FGameplayTagContainer(TAG_BossNova));
    CooldownIdentity = TAG_BossNovaCooldown;
}

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossBarrageAbility::UBossBarrageAbility()
{
    Kind = EBossPattern::Barrage;
    SetAssetTags(FGameplayTagContainer(TAG_BossBarrage));
    CooldownIdentity = TAG_BossBarrageCooldown;
}

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossPillarsAbility::UBossPillarsAbility()
{
    Kind = EBossPattern::Pillars;
    SetAssetTags(FGameplayTagContainer(TAG_BossPillars));
    CooldownIdentity = TAG_BossPillarsCooldown;
}

// 同一技能可由不同关底使用，冷却归各自 ASC。
UBossSpinningAxeAbility::UBossSpinningAxeAbility()
{
    Kind = EBossPattern::SpinningAxe;
    SetAssetTags(FGameplayTagContainer(TAG_BossSpinningAxe));
    CooldownIdentity = TAG_BossSpinningAxeCooldown;
}

// 未知枚举不回落到第一个技能。
TSubclassOf<UGameplayAbility> UBossPatternAbility::ForPattern(EBossPattern Pattern)
{
    switch (Pattern)
    {
    case EBossPattern::PhaseRoar:
        return UBossPhaseRoarAbility::StaticClass();
    case EBossPattern::DelayedCircles:
        return UBossDelayedCirclesAbility::StaticClass();
    case EBossPattern::Charge:
        return UBossChargeAbility::StaticClass();
    case EBossPattern::Nova:
        return UBossNovaAbility::StaticClass();
    case EBossPattern::Barrage:
        return UBossBarrageAbility::StaticClass();
    case EBossPattern::Pillars:
        return UBossPillarsAbility::StaticClass();
    case EBossPattern::SpinningAxe:
        return UBossSpinningAxeAbility::StaticClass();
    default:
        return nullptr;
    }
}

// 编辑器增删行后重新查找，不能持有上一次读出的数组指针。
const FBossPatternTuning& UBossPatternAbility::GetTuning(EBossPattern Pattern)
{
    static const FBossPatternTuning Invalid = []()
    {
        FBossPatternTuning Row;
        Row.ActivationRange = 0;
        return Row;
    }();
    const FBossPatternTuning* Found = nullptr;
    for (const auto& Row : GetDefault<UBossPatternSettings>()->Patterns)
    {
        if (Row.Kind == Pattern)
        {
            if (Found)
            {
                return Invalid;
            }
            Found = &Row;
        }
    }
    return Found ? *Found : Invalid;
}

// 按原 GA 类而非攻击数组顺序找素材。沿用已调校的 Slot、接触位置、播放速率与命中表现。
bool UBossPatternAbility::AnimationFor(const ATelegraphedEnemyCharacter& Actor, const FBossPatternTuning& Row,
                                       FStoneGolemAttackTuning& Out)
{
    const auto* Combat = Actor.GetCombatConfig();
    FString Error;
    if (!Combat || !Row.Validate(Error))
    {
        return false;
    }
    const bool Dash = Row.Kind == EBossPattern::Charge;
    const bool Throw = Row.Kind == EBossPattern::Barrage || Row.Kind == EBossPattern::SpinningAxe;
    const UClass* StoneClass = Dash || Throw ? UStoneGolemShieldBash::StaticClass() : UStoneGolemQuake::StaticClass();
    const UClass* GruxClass = Dash ? UGruxChargeAbility::StaticClass()
                                   : (Row.Kind == EBossPattern::PhaseRoar || Row.Kind == EBossPattern::Pillars
                                          ? UGruxRoarAbility::StaticClass()
                                          : UGruxComboAbility::StaticClass());
    for (const auto& Class : Combat->Attacks)
    {
        if (!Class || (!Class->IsChildOf(StoneClass) && !Class->IsChildOf(GruxClass)))
        {
            continue;
        }
        const auto* Template = Class->GetDefaultObject<UTelegraphedEnemyAbility>()->AttackConfig.Get();
        if (!Template || !Template->Tuning.Validate(Error))
        {
            return false;
        }
        Out = Template->Tuning;
        Out.ActivationRange = Row.ActivationRange;
        Out.Cooldown = Row.Cooldown;
        Out.DamageMultiplier = Row.DamageScale;
        Out.bExclamation = true;
        // 地面图形由相同的场地实例投影，禁止额外绘制旧怪物的攻击范围。
        Out.bDrawFootprint = false;
        Out.CenterOffset = FVector::ZeroVector;
        Out.bTargetGround = false;
        Out.bSingleTarget = false;
        Out.LockTime = 0;
        Out.AnimationDelay = FMath::Max(0.f, Row.Warning - Out.ContactTime / Out.PlayRate);
        const float Recovery = Dash ? Row.Duration + .15f : .3f;
        Out.RecoveryEnd =
            FMath::Max(Out.AnimationDelay + Out.Montage->GetPlayLength() / Out.PlayRate, Out.HitTime() + Recovery);
        Out.ContactTolerance = FMath::Max(.075f, Out.ContactTolerance);
        return Out.Validate(Error);
    }
    return false;
}

// CanActivate 与 Activate 通过同一入口核对作者参数与角色骨架。
bool UBossPatternAbility::ReadAttackTuning(const ATelegraphedEnemyCharacter& Actor, FStoneGolemAttackTuning& Out) const
{
    return AnimationFor(Actor, GetTuning(Kind), Out);
}

// 预警在 Commit 之前准备，无法落实的落点不占冷却。提交失败时 EndAbility 立即销毁未释放场地。
bool UBossPatternAbility::UpdateAim()
{
    if (!Super::UpdateAim() || !SelectedTarget.IsValid() || Golem->IsIceFrozen())
    {
        return false;
    }
    FAbilityNodeInput Input;
    FString Error;
    if (!AbilityExecutionIdentity::CaptureSource(Golem.Get(), Input.SourceToken, Error))
    {
        return false;
    }
    Input.Origin = Center;
    Input.Direction = FRotator(0, Yaw, 0).Vector();
    Input.DamageParams = MakeDamageEffectParamsFromClassDefaults();
    Input.DamageParams.DamageGameplayEffectClass = SnapshotDamageEffect;
    Input.DamageParams.DamageType = SnapshotDamageType;
    Input.DamageParams.BaseDamage = SnapshotDamage;
    Field = ABossPatternField::Warn(Input, GetTuning(Kind), Snapshot, SelectedTarget->GetActorLocation(), DodgeAttackId,
                                    Error);
    return Field.IsValid();
}

// 原执行会话只派发一次接触。击退或反击可能同步结束 GA，回调后重新确认代次。
void UBossPatternAbility::ResolveHit()
{
    const auto Caster = Golem;
    const int32 OriginalLease = Lease;
    if (!Field.IsValid() || !Field->Release())
    {
        if (IsActive())
        {
            Abort();
        }
        return;
    }
    if (Kind == EBossPattern::PhaseRoar && Caster.IsValid() && Caster->GetDungeonPoolLease() == OriginalLease)
    {
        UBossPatternDirectorComponent::NotifyRoarImpact(*Caster);
    }
    if (!IsActive() || !Golem.IsValid() || !Golem->IsAttackCurrent(Serial, Lease))
    {
        return;
    }
    Golem->ShowImpact(Serial, Center);
}

// 脱手后由世界内的场地自行核对来源生命，不持有本次技能实例。
void UBossPatternAbility::EndAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                                     FGameplayAbilityActivationInfo Activation, bool Replicate, bool Cancelled)
{
    if (Field.IsValid() && !Field->IsDetached())
    {
        Field->Destroy();
    }
    Field.Reset();
    Super::EndAbility(Handle, Info, Activation, Replicate, Cancelled);
}
