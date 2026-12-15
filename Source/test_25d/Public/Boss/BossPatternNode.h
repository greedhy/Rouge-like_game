// 调用链：Schema 2 的 Origin 端口 → 锁定场地 → Advance 到预警终点 → 释放与退出。
#pragma once
#include "AbilitySystem/Unified/AbilityNodeExecution.h"
#include "Boss/BossPatternTypes.h"
#include "BossPatternNode.generated.h"
class FAbilityNodeRegistry;
class ABossPatternField;
class UAbilityMovementOwnershipComponent;

/** 供敌人图复用独立预警动作。正式 Boss GA 由蒙太奇派发同一动作，不重复启动节点。 */
UCLASS()
class TEST_25D_API UBossPatternNodeConfig final : public UAbilityNodeConfig
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, Category = "Pattern")
    FBossPatternTuning Pattern;
    /** 有界预警、数量和持续时间在图编译时验证。 */
    virtual bool Validate(FString& Error) const override;
};

UCLASS(Transient)
class TEST_25D_API UBossPatternNodeExecution final : public UAbilityNodeExecution
{
    GENERATED_BODY()
public:
    /** 用原来源和可选目标建立场地，不启动另一个完整 GA。 */
    virtual bool Start(UAbilityGraphInstance& Owner, const FGuid& Id, const UAbilityNodeConfig& Config,
                       const FAbilityNodeInput& InInput, FString& Error) override;
    /** 计到配置的告警终点时，仅允许一次释放。 */
    virtual void Advance(float DeltaSeconds) override;
    /** 取消未完成的警告和冲锋，返还本次移动占用。 */
    virtual void Stop(EAbilityGraphEndReason Reason) override;

private:
    TWeakObjectPtr<ABossPatternField> Field;
    TWeakObjectPtr<UAbilityMovementOwnershipComponent> Movement;
    FGuid Lease;
    float Remaining = 0;
    bool bReleased = false;
};

namespace BossPatternNodes
{
    /** 登记实际配置、动作和 Origin 端口。 */
    TEST_25D_API void Register(FAbilityNodeRegistry& Registry);
} // namespace BossPatternNodes
