// 出口或失败判定 → 房主终局日志 → 所属客户端的收据和角色存档使用同一结局类型。
#pragma once

#include "CoreMinimal.h"
#include "ExpeditionOutcome.generated.h"

UENUM()
enum class EExpeditionOutcome : uint8
{
    Active,
    Extracted,
    Defeated,
    Abandoned
};

/** 活动远征仍可继续，只有已决定的撤离、战败或放弃能够提交库存。 */
inline constexpr bool IsTerminalExpeditionOutcome(EExpeditionOutcome Outcome)
{
    return Outcome == EExpeditionOutcome::Extracted || Outcome == EExpeditionOutcome::Defeated ||
           Outcome == EExpeditionOutcome::Abandoned;
}
