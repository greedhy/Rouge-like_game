// 调用链：旧周期减益或装备校验用例 → 配置未施加的临时 GE → GAS 读取原生堆叠策略。
#pragma once

#include "GameplayEffect.h"
#include "UObject/UnrealType.h"

namespace LegacyGameplayEffectStacking
{
    // UE 5.8 的编辑器 setter 未导出，游戏目标也没有公开 setter。只配置自己构造的临时定义。
    inline bool ConfigureTransient(UGameplayEffect& Effect, EGameplayEffectStackingType Policy)
    {
        static const FEnumProperty* Property =
            FindFProperty<FEnumProperty>(UGameplayEffect::StaticClass(), TEXT("StackingType"));
        if (Effect.GetOutermost() != GetTransientPackage() ||
            Effect.HasAnyFlags(RF_ClassDefaultObject) || !Property ||
            Property->GetEnum() != StaticEnum<EGameplayEffectStackingType>())
        {
            return false;
        }
        Property->GetUnderlyingProperty()->SetIntPropertyValue(
            Property->ContainerPtrToValuePtr<void>(&Effect), static_cast<uint64>(Policy));
        return Effect.GetStackingType() == Policy;
    }
}
