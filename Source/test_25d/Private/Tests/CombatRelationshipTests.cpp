// 调用链：Automation → 临时世界中的真实 ASC/翻滚/开关火球/控制 GE → 检查活动实例与输入恢复。
#include "Misc/AutomationTest.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "AbilityGraphTestFixture.h"
#include "AbilityPrototypeOrbitTestTypes.h"
#include "CombatRelationshipTestTypes.h"
#include "AbilitySystem/Ability/PerfectDodgeAbility.h"
#include "AbilitySystem/Ability/MyOrbitingFireBoltAbility.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/Data/AbilityTagRelationshipMapping.h"
#include "AbilitySystem/Unified/AbilityStatusService.h"
#include "MyGameplayTags.h"

namespace
{
    /** 通过原输入槽授予测试 GA，模拟正式输入来源。 */
    FGameplayAbilitySpecHandle GiveSlotted(UMyAbilitySystemComponent& ASC, UClass* Class, FGameplayTag Input)
    {
        FGameplayAbilitySpec Spec(Class, 1);
        Spec.GetDynamicSpecSourceTags().AddTag(Input);
        return ASC.GiveAbility(Spec);
    }
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatRelationDodge, "test_25d.CombatRelationships.OrbitAndDodge",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
/** 复现持续开关占用输入槽、导致真实翻滚无法启动的问题。 */
bool FCombatRelationDodge::RunTest(const FString&)
{
    FAbilityGraphTestFixture F;
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(F.ASC);
    FString Error;
    if (!TestNotNull(TEXT("Default asset bound"), ASC->TagRelationshipMapping.Get()) ||
        !TestTrue(TEXT("Rules validate"), ASC->TagRelationshipMapping->ValidateRules(Error)))
    {
        AddError(Error);
        return false;
    }
    auto* Orbit = LoadClass<UMyOrbitingFireBoltAbility>(
        nullptr,
        TEXT(
            "/Game/BluePrints/AbilitySystem/Player/Ability/PassiveSpell/OrbitingFireBolt/GA_OrbitingFireBolt.GA_OrbitingFireBolt_C"));
    if (!TestNotNull(TEXT("Real orbit asset"), Orbit))
    {
        return false;
    }
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxManaAttribute(), 100.f);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetManaAttribute(), 100.f);
    const auto& Tags = FMyGameplayTags::Get();
    const auto Toggle = GiveSlotted(*ASC, Orbit, Tags.InputTag_1);
    const auto Dodge = GiveSlotted(*ASC, UPerfectDodgeAbility::StaticClass(), Tags.InputTag_Dodge);
    F.Source->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    TestTrue(TEXT("Toggle starts"), ASC->TryActivateAbility(Toggle));
    ASC->AbilityInputTagPressed(Tags.InputTag_Dodge);
    TestTrue(TEXT("Input starts real dodge"), ASC->FindAbilitySpecFromHandle(Dodge)->IsActive());
    TestTrue(TEXT("Orbit stays active"), ASC->FindAbilitySpecFromHandle(Toggle)->IsActive());
    TestFalse(TEXT("Cannot steer during dodge"), ASC->RequestOrdinaryMovement());
    ASC->CancelAbilityHandle(Dodge);
    TestTrue(TEXT("Ordinary movement restored"), ASC->RequestOrdinaryMovement());
    ASC->CancelAbilityHandle(Toggle);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatRelationChannel, "test_25d.CombatRelationships.ChannelAndInput",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
/** 预检不能产生副作用。成功打断要归还移动，长按不立刻重开。 */
bool FCombatRelationChannel::RunTest(const FString&)
{
    FAbilityGraphTestFixture F;
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(F.ASC);
    const auto& Tags = FMyGameplayTags::Get();
    const auto Channel = GiveSlotted(*ASC, URelationshipChannelProbe::StaticClass(), Tags.InputTag_1);
    const auto Dodge = GiveSlotted(*ASC, UPerfectDodgeAbility::StaticClass(), Tags.InputTag_Dodge);
    const FGameplayTagContainer Beam(FGameplayTag::RequestGameplayTag(TEXT("Abilities.Prototype.Beam")));
    ASC->AbilityInputTagHeld(Tags.InputTag_1);
    TestTrue(TEXT("Hold starts channel"), ASC->FindAbilitySpecFromHandle(Channel)->IsActive());
    TestFalse(TEXT("Second channel blocked"), ASC->CanStartAction(Beam));
    TestTrue(TEXT("Self recheck permitted"), ASC->CanStartAction(Beam, Channel));
    TestTrue(TEXT("Move accepted"), ASC->RequestOrdinaryMovement());
    TestFalse(TEXT("Move cancels"), ASC->FindAbilitySpecFromHandle(Channel)->IsActive());
    ASC->AbilityInputTagHeld(Tags.InputTag_1);
    TestFalse(TEXT("No held restart"), ASC->FindAbilitySpecFromHandle(Channel)->IsActive());
    ASC->AbilityInputTagReleased(Tags.InputTag_1);
    ASC->AbilityInputTagHeld(Tags.InputTag_1);
    const auto Cooldown = FGameplayTag::RequestGameplayTag(TEXT("Cooldown.Common.PerfectDodge"));
    ASC->AddLooseGameplayTag(Cooldown);
    TestFalse(TEXT("Cooldown rejects"), ASC->TryActivateAbility(Dodge));
    TestTrue(TEXT("Rejection keeps channel"), ASC->FindAbilitySpecFromHandle(Channel)->IsActive());
    ASC->RemoveLooseGameplayTag(Cooldown);
    TestTrue(TEXT("Dodge requests handoff"), ASC->TryActivateAbility(Dodge));
    TestFalse(TEXT("Dodge cancels channel"), ASC->FindAbilitySpecFromHandle(Channel)->IsActive());
    TestTrue(TEXT("Ground check after cancellation succeeds"), ASC->FindAbilitySpecFromHandle(Dodge)->IsActive());
    ASC->CancelAllAbilities();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatRelationState, "test_25d.CombatRelationships.StateLifecycle",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
/** 控制 GE 进入、叠加、驱散与死亡标记不得遗留关系封锁。 */
bool FCombatRelationState::RunTest(const FString&)
{
    FAbilityGraphTestFixture F;
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(F.Target->GetAbilitySystemComponent());
    const auto Attack = ASC->GiveAbility(FGameplayAbilitySpec(UPrototypeOrbitCommittedTestAbility::StaticClass(), 1));
    const auto Channel = ASC->GiveAbility(FGameplayAbilitySpec(URelationshipChannelProbe::StaticClass(), 1));
    const auto& Tags = FMyGameplayTags::Get();
    TestTrue(TEXT("Attack started"), ASC->TryActivateAbility(Attack));
    ASC->AddLooseGameplayTag(Tags.Effects_HitReact);
    TestFalse(TEXT("Hit interrupts attack"), ASC->FindAbilitySpecFromHandle(Attack)->IsActive());
    ASC->RemoveLooseGameplayTag(Tags.Effects_HitReact);
    TestTrue(TEXT("Channel started"), ASC->TryActivateAbility(Channel));
    TestTrue(TEXT("Petrify applied"),
             AbilityStatusService::ApplyPetrify(F.Source, FPureMassCombatTarget::FromActor(F.Target), 2.f, nullptr));
    TestTrue(TEXT("Separate petrify tag"), ASC->HasMatchingGameplayTag(CombatActionTags::Petrified));
    TestFalse(TEXT("Control cancels"), ASC->FindAbilitySpecFromHandle(Channel)->IsActive());
    TestFalse(TEXT("No movement"), ASC->RequestOrdinaryMovement());
    TestFalse(TEXT("Cannot attack"), ASC->TryActivateAbility(Attack));
    TestFalse(TEXT("Cannot channel"), ASC->TryActivateAbility(Channel));
    // 额外眩晕与生产 GE 采用相同的复制策略，不改变已有标签的复制状态。
    ASC->AddLooseGameplayTag(Tags.Debuff_Stun, 1, EGameplayTagReplicationState::SimulatedTagOnly);
    ASC->RemoveActiveEffectsWithGrantedTags(FGameplayTagContainer(CombatActionTags::Petrified));
    TestFalse(TEXT("Dispel clears petrify"), ASC->HasMatchingGameplayTag(CombatActionTags::Petrified));
    TestFalse(TEXT("Other stun still blocks"), ASC->TryActivateAbility(Attack));
    ASC->RemoveLooseGameplayTag(Tags.Debuff_Stun, 1, EGameplayTagReplicationState::SimulatedTagOnly);
    TestTrue(TEXT("Can attack again"), ASC->TryActivateAbility(Attack));
    ASC->AddLooseGameplayTag(CombatActionTags::Dead);
    TestFalse(TEXT("Death cancels attack"), ASC->FindAbilitySpecFromHandle(Attack)->IsActive());
    TestFalse(TEXT("Dead cannot move"), ASC->RequestOrdinaryMovement());
    TestFalse(TEXT("Dead cannot attack"), ASC->TryActivateAbility(Attack));
    ASC->RemoveLooseGameplayTag(CombatActionTags::Dead);
    TestTrue(TEXT("Revive unblocks"), ASC->TryActivateAbility(Attack));
    ASC->CancelAllAbilities();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCombatRelationPolicy, "test_25d.CombatRelationships.AssetOverride",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
/** 在独立 ASC 上替换规则，验证标签层级、例外、阻止优先、拥有者要求及自然解除。 */
bool FCombatRelationPolicy::RunTest(const FString&)
{
    FAbilityGraphTestFixture F;
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(F.ASC);
    auto* Policy = NewObject<UAbilityTagRelationshipMapping>(ASC);
    ASC->TagRelationshipMapping = Policy;
    const auto& Tags = FMyGameplayTags::Get();
    const auto Attack = ASC->GiveAbility(FGameplayAbilitySpec(UPrototypeOrbitCommittedTestAbility::StaticClass(), 1));
    const auto Channel = ASC->GiveAbility(FGameplayAbilitySpec(URelationshipChannelProbe::StaticClass(), 1));
    auto& Limit = Policy->Rules.AddDefaulted_GetRef();
    Limit.SourceTags.AddTag(Tags.Abilities_Attack);
    Limit.BlockTags.AddTag(FGameplayTag::RequestGameplayTag(TEXT("Abilities.Thunder")));
    auto& Interrupt = Policy->Rules.AddDefaulted_GetRef();
    Interrupt.SourceTags.AddTag(Tags.Abilities_Thunder_Electrocute);
    Interrupt.CancelTags.AddTag(Tags.Abilities_Attack);
    Interrupt.RequiredOwnerTags.AddTag(Tags.Debuff_Burn);
    TestTrue(TEXT("Start attack"), ASC->TryActivateAbility(Attack));
    ASC->AddLooseGameplayTag(Tags.Debuff_Burn);
    TestFalse(TEXT("Parent block wins over incoming cancellation"), ASC->TryActivateAbility(Channel));
    TestTrue(TEXT("Failed cast preserves prior action"), ASC->FindAbilitySpecFromHandle(Attack)->IsActive());
    Policy->Rules[0].ExceptTags.AddTag(Tags.Abilities_Thunder_Electrocute);
    ASC->RemoveLooseGameplayTag(Tags.Debuff_Burn);
    TestFalse(TEXT("Required owner tag missing"), ASC->TryActivateAbility(Channel));
    ASC->AddLooseGameplayTag(Tags.Debuff_Burn);
    TestTrue(TEXT("Exemption and requirement permit handoff"), ASC->TryActivateAbility(Channel));
    TestFalse(TEXT("Configured target actually cancelled"), ASC->FindAbilitySpecFromHandle(Attack)->IsActive());
    ASC->CancelAllAbilities();
    ASC->RemoveLooseGameplayTag(Tags.Debuff_Burn);
    Interrupt.BlockedOwnerTags.AddTag(Tags.Debuff_Burn);
    FString Error;
    TestFalse(TEXT("Reject contradictory requirements"), Policy->ValidateRules(Error));
    return true;
}
#endif
