// 调用链：持续次级属性 GE 重新聚合 → 最大生命/法力 MMC → 解析本次效果的等级来源。
#pragma once

#include "Character/PlayerCharacter.h"
#include "GameplayEffectTypes.h"
#include "Interface/CombatInterface.h"
#include "Player/MyPlayerState.h"

namespace SecondaryAttributeLevel
{
    /** 保留正常战斗接口的等级语义。切图时只回退到原效果的施加者，避免借用新世界的角色。 */
    inline int32 Resolve(const FGameplayEffectContextHandle& Context)
    {
        UObject* Source = Context.GetSourceObject();
        if (IsValid(Source))
        {
            // 玩家 Pawn 可能先于自身销毁而解绑 PlayerState。此时调用玩家等级接口会触发断言。
            const auto* Player = Cast<APlayerCharacter>(Source);
            if (!Player || IsValid(Player->GetPlayerState<AMyPlayerState>()))
            {
                return Source->Implements<UCombatInterface>() ? ICombatInterface::Execute_GetPlayerLevel(Source) : 1;
            }
        }

        // 效果上下文弱引用旧 Avatar，PlayerState 上的 ASC 在返营清理期间仍可能重新计算派生属性。
        const auto* State = Cast<AMyPlayerState>(Context.GetInstigator());
        return IsValid(State) ? State->GetPlayerLevel() : 1;
    }
} // namespace SecondaryAttributeLevel
