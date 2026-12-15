// 调用链：GA CanActivate/移动意图 → ASC 预检；GAS PreActivate/状态变化 → 按标签取消并走原 EndAbility。
#include "AbilitySystem/Data/AbilityTagRelationshipMapping.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystemGlobals.h"
#include "Character/BaseCharacter.h"
#include "MyGameplayTags.h"
#include "UObject/ConstructorHelpers.h"
#if WITH_EDITOR
#include "Misc/DataValidation.h"
#endif

namespace CombatActionTags
{
    UE_DEFINE_GAMEPLAY_TAG(Move, "Action.Move");
    UE_DEFINE_GAMEPLAY_TAG(Dead, "State.Combat.Dead");
    UE_DEFINE_GAMEPLAY_TAG(Petrified, "State.Combat.Petrified");
} // namespace CombatActionTags

bool UAbilityTagRelationshipMapping::ValidateRules(FString& Error) const
{
    Error.Reset();
    if (Rules.IsEmpty())
    {
        Error = TEXT("No combat relationships configured.");
        return false;
    }
    for (int32 Index = 0; Index < Rules.Num(); ++Index)
    {
        const auto& Rule = Rules[Index];
        const bool bActivation = !Rule.RequiredOwnerTags.IsEmpty() || !Rule.BlockedOwnerTags.IsEmpty() ||
                                 Rule.bWaitForReleaseAfterCancel || Rule.bRestoresMovementOnCancel;
        if (Rule.SourceTags.IsEmpty() || (Rule.bOwnerState && bActivation) ||
            (!bActivation && Rule.BlockTags.IsEmpty() && Rule.CancelTags.IsEmpty()) ||
            Rule.RequiredOwnerTags.HasAny(Rule.BlockedOwnerTags))
        {
            Error = FString::Printf(TEXT("Rule %d has empty, conflicting or inapplicable tags."), Index);
            return false;
        }
    }
    return true;
}

#if WITH_EDITOR
/** 将规则错误直接报告给编辑器的资产验证器。 */
EDataValidationResult UAbilityTagRelationshipMapping::IsDataValid(FDataValidationContext& Context) const
{
    FString Error;
    if (!ValidateRules(Error))
    {
        Context.AddError(FText::FromString(Error));
        return EDataValidationResult::Invalid;
    }
    return Super::IsDataValid(Context) == EDataValidationResult::Invalid ? EDataValidationResult::Invalid
                                                                         : EDataValidationResult::Valid;
}
#endif

namespace
{
    /** 只检查活动实例。兼容在 Activate 内再次 CanActivate 的前端，不能用自己的规则封锁自己。 */
    bool HasOtherAction(const UMyAbilitySystemComponent& ASC, const FGameplayTagContainer& Tags,
                        FGameplayAbilitySpecHandle Ignore)
    {
        for (const auto& Spec : ASC.GetActivatableAbilities())
        {
            if (Spec.Handle != Ignore && Spec.IsActive() && Spec.Ability && Spec.Ability->GetAssetTags().HasAny(Tags))
            {
                return true;
            }
        }
        return false;
    }

    /** 返回该行是否允许来源打断指定目标。 */
    bool Cancels(const FAbilityTagRelationship& Rule, const FGameplayTagContainer& Target)
    {
        return Target.HasAny(Rule.CancelTags) && !Target.HasAny(Rule.ExceptTags);
    }
} // namespace

UMyAbilitySystemComponent::UMyAbilitySystemComponent()
{
    static ConstructorHelpers::FObjectFinder<UAbilityTagRelationshipMapping> Defaults(
        TEXT("/Game/BluePrints/AbilitySystem/Data/DA_CombatTagRelationships.DA_CombatTagRelationships"));
    TagRelationshipMapping = Defaults.Object;
}

bool UMyAbilitySystemComponent::CanStartAction(const FGameplayTagContainer& Action, FGameplayAbilitySpecHandle Handle,
                                               FGameplayTagContainer* FailureTags) const
{
    if (!TagRelationshipMapping || Action.IsEmpty())
    {
        return true;
    }
    const auto* Character = Cast<ABaseCharacter>(GetAvatarActor());
    // 死亡来自当前 Avatar，复活、池化重用或 PlayerState 换 Pawn 都不会留下旧生命的 LooseTag。
    const bool bDead = Character && Character->IsDead_Implementation();
    const auto& Owned = GetOwnedGameplayTags();
    for (const auto& Rule : TagRelationshipMapping->Rules)
    {
        const bool bCheckActivation = !Rule.bOwnerState && Action.HasAny(Rule.SourceTags);
        const bool bMissing = bCheckActivation && !Owned.HasAll(Rule.RequiredOwnerTags);
        bool bBlocked = bCheckActivation && Owned.HasAny(Rule.BlockedOwnerTags);
        if (Action.HasAny(Rule.BlockTags) && !Action.HasAny(Rule.ExceptTags))
        {
            if (Rule.bOwnerState)
            {
                bBlocked |= Owned.HasAny(Rule.SourceTags) ||
                            (bDead && CombatActionTags::Dead.GetTag().MatchesAny(Rule.SourceTags));
            }
            else
            {
                bBlocked |= HasOtherAction(*this, Rule.SourceTags, Handle);
            }
        }
        if (bMissing || bBlocked)
        {
            if (FailureTags)
            {
                const auto& Globals = UAbilitySystemGlobals::Get();
                FailureTags->AddTag(bBlocked ? Globals.ActivateFailTagsBlockedTag : Globals.ActivateFailTagsMissingTag);
                FailureTags->AppendTags(Rule.SourceTags);
            }
            return false;
        }
    }
    return true;
}

bool UMyAbilitySystemComponent::CanRecoverMovementFromCancel(const FGameplayTagContainer& Action) const
{
    if (!TagRelationshipMapping)
    {
        return false;
    }
    for (const auto& Spec : GetActivatableAbilities())
    {
        const auto* Instance = Spec.GetPrimaryInstance();
        if (!Spec.IsActive() || !Instance || !Instance->CanBeCanceled())
        {
            continue;
        }
        bool bCancelled = false;
        bool bRestores = false;
        for (const auto& Rule : TagRelationshipMapping->Rules)
        {
            if (!Rule.bOwnerState)
            {
                bCancelled |= Action.HasAny(Rule.SourceTags) && Cancels(Rule, Instance->GetAssetTags());
                bRestores |= Rule.bRestoresMovementOnCancel && Instance->GetAssetTags().HasAny(Rule.SourceTags);
            }
        }
        if (bCancelled && bRestores)
        {
            return true;
        }
    }
    return false;
}

/** 每行独立处理例外。GAS 负责实例选择、可取消性、预测键和取消复制。 */
void UMyAbilitySystemComponent::CancelRelatedActions(const FGameplayTagContainer& Source, bool bState,
                                                     UGameplayAbility* Ignore)
{
    if (!TagRelationshipMapping)
    {
        return;
    }
    for (const auto& Rule : TagRelationshipMapping->Rules)
    {
        if (Rule.bOwnerState == bState && !Rule.CancelTags.IsEmpty() && Source.HasAny(Rule.SourceTags))
        {
            CancelAbilities(&Rule.CancelTags, &Rule.ExceptTags, Ignore);
        }
    }
}

/** GAS 已经接受激活才取消旧动作。原蓝图阻止标签仍成对交给引擎管理。 */
void UMyAbilitySystemComponent::ApplyAbilityBlockAndCancelTags(
    const FGameplayTagContainer& AbilityTags, UGameplayAbility* RequestingAbility, bool bEnableBlockTags,
    const FGameplayTagContainer& BlockTags, bool bExecuteCancelTags, const FGameplayTagContainer& CancelTags)
{
    Super::ApplyAbilityBlockAndCancelTags(AbilityTags, RequestingAbility, bEnableBlockTags, BlockTags,
                                          bExecuteCancelTags, CancelTags);
    if (bExecuteCancelTags)
    {
        CancelRelatedActions(AbilityTags, false, RequestingAbility);
    }
}

void UMyAbilitySystemComponent::OnTagUpdated(const FGameplayTag& Tag, bool TagExists)
{
    Super::OnTagUpdated(Tag, TagExists);
    if (TagExists && TagRelationshipMapping && IsOwnerActorAuthoritative() && HasMatchingGameplayTag(Tag))
    {
        CancelRelatedActions(FGameplayTagContainer(Tag), true);
    }
}

void UMyAbilitySystemComponent::HandleCombatDeath()
{
    if (IsOwnerActorAuthoritative())
    {
        CancelRelatedActions(FGameplayTagContainer(CombatActionTags::Dead), true);
    }
}

bool UMyAbilitySystemComponent::RequestOrdinaryMovement()
{
    static const FGameplayTagContainer Move(CombatActionTags::Move);
    if (HasMatchingGameplayTag(FMyGameplayTags::Get().Player_Block_InputPressed) ||
        (!IsOwnerActorAuthoritative() && bServerBlocksMoveInput) || !CanStartAction(Move))
    {
        return false;
    }
    CancelRelatedActions(Move, false);
    return true;
}

/** 本地引导被打断时锁住该次按住输入。松键、新按下、切换 Pawn 都会清理。 */
void UMyAbilitySystemComponent::NotifyAbilityEnded(FGameplayAbilitySpecHandle Handle, UGameplayAbility* Ability,
                                                   bool bWasCancelled)
{
    if (bWasCancelled && Ability && TagRelationshipMapping && AbilityActorInfo.IsValid() &&
        AbilityActorInfo->IsLocallyControlled())
    {
        for (const auto& Rule : TagRelationshipMapping->Rules)
        {
            if (!Rule.bOwnerState && Rule.bWaitForReleaseAfterCancel && Ability->GetAssetTags().HasAny(Rule.SourceTags))
            {
                if (const auto* Spec = FindAbilitySpecFromHandle(Handle); Spec && Spec->InputPressed)
                {
                    const auto Input = GetInputTagFromSpec(*Spec);
                    if (Input.IsValid())
                    {
                        InterruptedInputs.Add(Input);
                    }
                }
                break;
            }
        }
    }
    Super::NotifyAbilityEnded(Handle, Ability, bWasCancelled);
}
