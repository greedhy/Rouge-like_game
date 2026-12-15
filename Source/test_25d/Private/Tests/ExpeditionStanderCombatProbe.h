// 调用链：隔离远征测试 → 正式键位和鼠标瞄准 → Stander 共享动作 → 权威伤害与蒙太奇报告。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

struct FExpeditionStanderCombatProbe
{
    /** 将两个真实敌人放到客人侧向，并监听对应的正式能力。 */
    static bool Prepare(APlayerController& Host, bool bGuard, FJsonObject& Result, FString& Error);
    /** 实际设置客户端光标并发出已有鼠标技能槽输入。 */
    static bool Act(APlayerController& Local, const FString& Location, bool bGuard, FString& Error);
    /** 报告权威激活、蒙太奇、命中、弹反和格挡清理。 */
    static void WriteState(const APlayerController& Local, FJsonObject& State);
};
#endif
