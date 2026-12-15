// 调用链：关底范围 Actor 收到预警/释放状态 → Build → Tick 使用服务器经过时间 Move → 清场 Reset。
#pragma once

#include "CoreMinimal.h"

class UProceduralMeshComponent;
struct FBossPatternState;

/** 仅保存本机的临时网格引用。Actor 持有注册后的组件，表现层不拥有任何伤害、阻挡或计时任务。 */
struct FBossPatternVisuals
{
    /** 覆盖上一阶段，按复制的轨迹重建预警或实体。晚加入时直接定位到当前时刻。 */
    void Build(AActor& Host, const FBossPatternState& State, bool bActive, float Seconds = 0.f);

    /** 以同一条轨迹更新危险圈和实体，独立于怪物当前姿态与其后续施法。 */
    void Move(const FBossPatternState& State, float Seconds);

    /** 重新复制阶段、取消或退出世界时幂等清理，仅销毁表现组件。 */
    void Reset();

private:
    struct FLaneView
    {
        TWeakObjectPtr<UProceduralMeshComponent> Marker;
        TWeakObjectPtr<UProceduralMeshComponent> Body;
    };
    TArray<FLaneView> Views;
};
