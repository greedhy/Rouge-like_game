// 调用链：隔离包体探针 → 现有房间和波次 → 所属端技能槽 → 权威战斗负载记录。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

struct FExpeditionCombatPerformanceProbe
{
    /** 给两个测试角色留足持续采样所需的生命与法力。 */
    static bool PrepareParty(APlayerController& Host, FString& Error);
    /** 等待正式波次生成，再固定测试生命。压力场景在同房间补齐 200 个实体。 */
    static bool ArmWave(APlayerController& Host, const FString& Scene, FJsonObject& Result, FString& Error);
    /** 在所属端投影当前最近敌人的坐标，并发送默认攻击槽的真实输入。 */
    static bool Pulse(APlayerController& Local, FString& Error);
    /** 权威端记录场内存活目标、技能激活与真实生命消耗。 */
    static void WriteState(const APlayerController& Local, FJsonObject& State);
};
#endif
