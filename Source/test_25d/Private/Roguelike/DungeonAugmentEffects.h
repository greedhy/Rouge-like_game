// 调用链：地下城刻印效果 → 当前角色的 ASC / PlayerState 配方 → 统一资源恢复或伤害分支。
#pragma once

#include "CoreMinimal.h"

class ADungeonRunController;
class APawn;
class UAbilityRuntimeRecipeComponent;
class UMyFireBolt;

namespace DungeonAugmentEffects
{
    /** 按最高资源的百分比恢复。仅当前存活玩家确实获得恢复时返回成功。 */
    bool Restore(ADungeonRunController& Controller, bool bMana, int32 Percent);

    /** 在已确认恢复的当前生命上通过 GAS 发出瞬时表现。 */
    void ExecuteWarmEcho(APawn& Target);

    /** 只从当前玩家已学会的正式 Spec 查找支持刻印的火球术。 */
    const UMyFireBolt* FindLearnedFireBolt(const ADungeonRunController& Controller);
    /** 按当前施法图追加一次有限余波，成功后才由刻印组件提交所有权。 */
    bool InstallFireAfterglow(UAbilityRuntimeRecipeComponent& Recipes, FName SourceId, int32 Percent, FString& Error);
    /** 撤销这个刻印自己的来源，已有的每次施法快照继续由各自的 GA 持有。 */
    void RemoveFireAfterglow(UAbilityRuntimeRecipeComponent& Recipes, FName SourceId);
} // namespace DungeonAugmentEffects
