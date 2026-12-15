// 调用链：关底调度 → GAS 独立冷却 → 原预警 GA 蒙太奇接触事件 → 场地动作 → 原伤害服务。
#pragma once
#include "AbilitySystem/Ability/TelegraphedEnemyAbility.h"
#include "Boss/BossPatternTypes.h"
#include "BossPatternAbility.generated.h"
class ABossPatternField;

/** 动画前端只负责锁定、提交与释放。脱手动作不持有 GA 或其定时器。 */
UCLASS(Abstract)
class TEST_25D_API UBossPatternAbility : public UTelegraphedEnemyAbility
{
    GENERATED_BODY()
public:
    /** 显式映射使授予、AI 选招与测试使用同一 GA 身份。 */
    static TSubclassOf<UGameplayAbility> ForPattern(EBossPattern Pattern);
    /** 按玩法键查找唯一的设置行。未配置或重复配置时返回不可激活行。 */
    static const FBossPatternTuning& GetTuning(EBossPattern Pattern);
    /** 读取原怪物对应骨架的攻击片段，供 GA 和图共用。 */
    static bool AnimationFor(const ATelegraphedEnemyCharacter& Actor, const FBossPatternTuning& Row,
                             FStoneGolemAttackTuning& Out);
    /** 未出手或仍由角色执行的冲锋随主人收尾，已经独立的场地保留。 */
    virtual void EndAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                            FGameplayAbilityActivationInfo Activation, bool Replicate, bool Cancelled) override;

protected:
    /** 从原有接触时间倒推播片延迟，保证不会提前出手。 */
    virtual bool ReadAttackTuning(const ATelegraphedEnemyCharacter& Actor, FStoneGolemAttackTuning& Out) const override;
    /** 一次性锁定方向、落点及各走廊，不在蓄力后移动提示。 */
    virtual bool UpdateAim() override;
    /** 唯一释放入口，按真实接触事件推进。 */
    virtual void ResolveHit() override;
    EBossPattern Kind = EBossPattern::PhaseRoar;

private:
    TWeakObjectPtr<ABossPatternField> Field;
};

UCLASS()
class TEST_25D_API UBossPhaseRoarAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 PhaseRoar 的独立激活与冷却标签。 */
    UBossPhaseRoarAbility();
};

UCLASS()
class TEST_25D_API UBossDelayedCirclesAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 DelayedCircles 的独立激活与冷却标签。 */
    UBossDelayedCirclesAbility();
};

UCLASS()
class TEST_25D_API UBossChargeAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 Charge 的独立激活与冷却标签。 */
    UBossChargeAbility();
};

UCLASS()
class TEST_25D_API UBossNovaAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 Nova 的独立激活与冷却标签。 */
    UBossNovaAbility();
};

UCLASS()
class TEST_25D_API UBossBarrageAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 Barrage 的独立激活与冷却标签。 */
    UBossBarrageAbility();
};

UCLASS()
class TEST_25D_API UBossPillarsAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 Pillars 的独立激活与冷却标签。 */
    UBossPillarsAbility();
};

UCLASS()
class TEST_25D_API UBossSpinningAxeAbility : public UBossPatternAbility
{
    GENERATED_BODY()
public:
    /** 绑定 SpinningAxe 的独立激活与冷却标签。 */
    UBossSpinningAxeAbility();
};
