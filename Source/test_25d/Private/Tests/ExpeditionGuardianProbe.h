// 调用链：远征开发探针 → 正式守关遭遇 → 原生 AI 与 GAS → 倒地、清场和保存验收。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

struct FExpeditionGuardianProbe
{
    /** 把队伍放入真实生成的关底房，让正常房间检测启动守关遭遇。 */
    static bool Enter(APlayerController& Host, FJsonObject& Result, FString& Error);
    /** 同一个查看端持续采样真实预警组件和蒙太奇，离开当前世界后释放。 */
    static bool Watch(APlayerController& Local, FString& Error);
    /** 读取正式波次与 AI 并固定测试站位，留下守关者自己的 AI 与技能选择。 */
    static bool StageDuel(APlayerController& Host, FJsonObject& Result, FString& Error);
    /** 仅隔离的远征开发进程可布置站位，并按正式授予句柄触发技能。 */
    static bool TestPattern(APlayerController& Host, const FString& Name, FJsonObject& Result, FString& Error);
    /** 对已锁定的 Grux 测试目标，从正式授予列表启动第一斧。 */
    static bool TryGruxCombo(APlayerController& Host, FJsonObject& Result, FString& Error);
    /** 通过正式伤害结算处理必杀随从，再给玩家留下守关者的最后一击。 */
    static bool PrepareFinisher(APlayerController& Host, FJsonObject& Result, FString& Error);
    /** 清场且复活后把存活队伍放回正常出口的按钮交互距离。 */
    static bool GatherAtExit(APlayerController& Host, FString& Error);
    /** 从两端实际世界读取施法、倒地和关底状态。 */
    static void WriteState(const APlayerController& Local, FJsonObject& State);
};
#endif
