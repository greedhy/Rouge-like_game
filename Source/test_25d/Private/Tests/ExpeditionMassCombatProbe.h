// 调用链：开发联机探针 → 正式导演登记并生成 Mass → 玩家原技能槽 → 快照与个人击杀/经验读回。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

struct FExpeditionMassCombatProbe
{
    /** 在正式生成的房间内缩小波次，复用导演的生成预算、图鉴类型和击杀登记。 */
    static bool Prepare(APlayerController& Host, FJsonObject& Result, FString& Error);
    /** 让原实体进入近战距离并恢复自身 AI 出手，或把它放回原远程测试位置。 */
    static bool SetAttackTrial(APlayerController& Host, bool bEnable, FString& Error);
    /** 仅观察本次房间指定的三条 Mass 生命，双方分别使用各自世界的查询快照。 */
    static bool Watch(APlayerController& Local, const FString& Entities, FString& Error);
    /** 输出服务器状态、所属端经验和客户端实际复制到的实体。 */
    static void WriteState(const APlayerController& Local, FJsonObject& State);
};
#endif
