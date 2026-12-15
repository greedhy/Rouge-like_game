// 权威致命伤上下文 → 可读伤害来源 → 所属控制器的倒地提示与最终战报。
#pragma once

#include "CoreMinimal.h"

class ADungeonPlayerCharacter;
class ADungeonRunDirector;
struct FEffectProperties;

namespace DungeonDownCause
{
    /** 在死亡回调前读取当前命中的来源，以免池化 Actor 或地面状态随后失效。 */
    FString DescribeHit(const FEffectProperties& Props, bool bPeriodic);
    /** 仅对刚发生真实倒地的成员写入房间与原因，技术中断不进入此函数。 */
    void Record(ADungeonRunDirector& Director, ADungeonPlayerCharacter& Player, const FString& Cause);
} // namespace DungeonDownCause
