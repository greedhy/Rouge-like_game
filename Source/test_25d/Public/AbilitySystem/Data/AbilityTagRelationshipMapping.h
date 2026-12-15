// 调用链：ASC 查询行为/状态关系 → GA 预检或普通移动 → GAS 取消匹配的活动实例。
#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "GameplayTagContainer.h"
#include "NativeGameplayTags.h"
#include "AbilityTagRelationshipMapping.generated.h"

namespace CombatActionTags
{
    TEST_25D_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Move);
    TEST_25D_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Dead);
    TEST_25D_API UE_DECLARE_GAMEPLAY_TAG_EXTERN(Petrified);
} // namespace CombatActionTags

/** 同一行的来源取任一匹配，父标签覆盖子标签。多行叠加，禁止优先于取消。 */
USTRUCT(BlueprintType)
struct TEST_25D_API FAbilityTagRelationship
{
    GENERATED_BODY()

    /** 默认匹配 GA AssetTags 或普通移动。勾选后匹配持有的状态标签或死亡状态。 */
    UPROPERTY(EditAnywhere, Category = "Relationship")
    bool bOwnerState = false;

    UPROPERTY(EditAnywhere, Category = "Relationship")
    FGameplayTagContainer SourceTags;

    /** 来源持续期间阻止这些行为启动。 */
    UPROPERTY(EditAnywhere, Category = "Relationship")
    FGameplayTagContainer BlockTags;

    /** 来源生效时中断这些行为，取消仍受 GAS 可取消性限制。 */
    UPROPERTY(EditAnywhere, Category = "Relationship")
    FGameplayTagContainer CancelTags;

    /** 只豁免本行的阻止与取消。 */
    UPROPERTY(EditAnywhere, Category = "Relationship")
    FGameplayTagContainer ExceptTags;

    UPROPERTY(EditAnywhere, Category = "Activation", meta = (EditCondition = "!bOwnerState"))
    FGameplayTagContainer RequiredOwnerTags;

    UPROPERTY(EditAnywhere, Category = "Activation", meta = (EditCondition = "!bOwnerState"))
    FGameplayTagContainer BlockedOwnerTags;

    /** 引导被打断后，按住原键不会每帧重启。 */
    UPROPERTY(EditAnywhere, Category = "Activation", meta = (EditCondition = "!bOwnerState"))
    bool bWaitForReleaseAfterCancel = false;

    /** 此动作会在取消时归还 MOVE_None，允许翻滚先做预检，实际位移仍须重新验证地面。 */
    UPROPERTY(EditAnywhere, Category = "Activation", meta = (EditCondition = "!bOwnerState"))
    bool bRestoresMovementOnCancel = false;
};

/** 项目共享只读策略，活动状态由 ASC 的 Spec、角色和 GE 提供。 */
UCLASS(BlueprintType)
class TEST_25D_API UAbilityTagRelationshipMapping : public UDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "Relationships", meta = (TitleProperty = "SourceTags"))
    TArray<FAbilityTagRelationship> Rules;

    /** 校验空来源、无效行与互相矛盾的标签。 */
    bool ValidateRules(FString& Error) const;

#if WITH_EDITOR
    virtual EDataValidationResult IsDataValid(FDataValidationContext& Context) const override;
#endif
};
