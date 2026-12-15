// 调用链：隔离 LAN 探针 → 服务端布置生成房的测试波次 → 所属端技能槽 → 服务端记录真实属性变化。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

/** 远征验收探针。仅由使用隔离存档和显式启动参数的 Development 联机进程调用。 */
struct FExpeditionFireBoltProbe
{
    /** 由正式导演登记两个敌人。元素场景提高测试生命以容纳多次真实命中。 */
    static bool PrepareEncounter(APlayerController& Host, bool bElite, FJsonObject& Result, FString& Error,
                                 bool bWatchFireBolt = true, bool bElementalTrial = false);
    /** 各进程绑定同一房间内的两个复制目标，采样本机实际的冰霜状态和投射物组件。 */
    static bool WatchElementalTargets(APlayerController& Local, const FString& First, const FString& Second,
                                      FString& Error);
    /** 从已授予的正式 FireBolt Spec 取当前技能槽，并按投影位置设置原鼠标目标。 */
    static bool CastAt(APlayerController& Owner, const FString& TargetLocation, FString& Error);
    /** 瞄准客户端真实 Mass 快照后使用原技能槽，走正式鼠标任务与飞行碰撞。 */
    static bool CastAtMass(APlayerController& Owner, int32 Entity, FString& Error);
    /** 向两个进程报告所属端技能状态，只向权威世界报告伤害和施法记录。 */
    static void WriteState(const APlayerController& LocalPlayer, FJsonObject& State);
};
#endif
