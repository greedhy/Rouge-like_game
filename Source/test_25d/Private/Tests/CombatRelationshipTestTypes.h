// 调用链：关系回归 → ASC 激活带真实身份的最小引导 → 取消时还原移动模式。
#pragma once

#include "AbilitySystem/Ability/MyGameplayAbility.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "CombatRelationshipTestTypes.generated.h"

UCLASS(Transient, NotBlueprintable)
class URelationshipChannelProbe : public UMyGameplayAbility
{
    GENERATED_BODY()
public:
    /** 不依赖鼠标或动画，保留引导实际使用的标签和移动锁。 */
    URelationshipChannelProbe()
    {
        InstancingPolicy = EGameplayAbilityInstancingPolicy::InstancedPerActor;
        NetExecutionPolicy = EGameplayAbilityNetExecutionPolicy::LocalPredicted;
        SetAssetTags(FGameplayTagContainer(FGameplayTag::RequestGameplayTag(TEXT("Abilities.Thunder.Electrocute"))));
    }

    /** 在生产预检和取消管线后进入引导。 */
    virtual void ActivateAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                                 FGameplayAbilityActivationInfo Activation, const FGameplayEventData* Event) override
    {
        CastChecked<ACharacter>(Info->AvatarActor.Get())->GetCharacterMovement()->DisableMovement();
    }

    /** 模拟引导的移动归还，让真实翻滚重新进行地面检查。 */
    virtual void EndAbility(FGameplayAbilitySpecHandle Handle, const FGameplayAbilityActorInfo* Info,
                            FGameplayAbilityActivationInfo Activation, bool bReplicate, bool bCancelled) override
    {
        CastChecked<ACharacter>(Info->AvatarActor.Get())->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
        Super::EndAbility(Handle, Info, Activation, bReplicate, bCancelled);
    }
};
