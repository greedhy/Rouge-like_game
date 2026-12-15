// 调用链：隔离联机探针 → 固定翻滚输入与真实 GAS → 按服务端动作秒触发共享命中入口 → 双端报告。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

struct FExpeditionDodgeProbe
{
    /** 复用真实生成房的受控敌人和两个已经入局的玩家。 */
    static bool PrepareArena(APlayerController& Host, FJsonObject& Result, FString& Error);
    /** 在权威端监听指定角色的下次正式翻滚，选择固定的撞击时间。 */
    static bool Arm(APlayerController& Host, bool bGuest, const FString& Timing, FString& Error);
    /** 由本机已有的固定输入槽请求激活，不在客户端开启防御窗口。 */
    static bool Press(APlayerController& Local, FString& Error);
    /** 报告冷却、实际 HUD 可见性和权威测试观察。 */
    static void WriteState(const APlayerController& Local, FJsonObject& State);
};
#endif
