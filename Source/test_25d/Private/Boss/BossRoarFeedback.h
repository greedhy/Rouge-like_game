// 调用链：战吼实际接触 → 重新解析目标生命 → 限时 GE 与所属控制器震屏。GE 由目标 ASC 到时清除。
#pragma once
#include "Camera/CameraShakeBase.h"
#include "AbilitySystem/Unified/AbilityDamageService.h"
#include "BossRoarFeedback.generated.h"

UCLASS()
class UBossRoarShakePattern final : public UCameraShakePattern
{
    GENERATED_BODY()
private:
    /** 固定短脉冲，不在玩家镜头上遗留持续震动。 */
    virtual void GetShakePatternInfoImpl(FCameraShakeInfo& Out) const override;
    /** 复用相机实例时从头开始衰减。 */
    virtual void StartShakePatternImpl(const FCameraShakePatternStartParams&) override;
    /** 使用相机实际帧间隔。 */
    virtual void UpdateShakePatternImpl(const FCameraShakePatternUpdateParams& Params,
                                        FCameraShakePatternUpdateResult& Out) override;
    /** 达到时长后相机管理器移除本实例。 */
    virtual bool IsFinishedImpl() const override;
    /** 支持本地关闭镜头震动。 */
    virtual void StopShakePatternImpl(const FCameraShakePatternStopParams&) override;
    float Elapsed = 0;
};

UCLASS()
class UBossRoarShake final : public UCameraShakeBase
{
    GENERATED_BODY()
public:
    /** 只在被击中的玩家所属客户端启动。 */
    UBossRoarShake(const FObjectInitializer& Init);
};

namespace BossRoarFeedback
{
    /** 只处理未死亡且未规避此次命中的原目标。 */
    void Apply(const FAbilitySourceToken& Source, const FAbilityTargetToken& Target, float Duration);
} // namespace BossRoarFeedback
