// 调用链：自动化临时世界 → 玩家 ASC 应用正式次级属性 GE → 旧 Pawn 销毁后重新聚合 → 校验两项上限。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AbilityGraphTestFixture.h"
#include "DungeonPlayerRunTestTypes.h"
#include "AbilitySystem/MMC/SecondaryAttributeLevel.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "GameplayEffect.h"
#include "UObject/Script.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSecondaryAttributeTravelTest,
                                 "test_25d.Expedition.Travel.RecalculateAfterPawnDestroyed",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
/** 复现返营拆除顺序，旧角色失效后仍由原 PlayerState 的持续 GE 响应智力和体力变化。 */
bool FSecondaryAttributeTravelTest::RunTest(const FString&)
{
    // 夹具世界未 BeginPlay，允许战斗接口的 BlueprintNativeEvent 分派到真实玩家等级实现。
    FEditorScriptExecutionGuard Guard;
    FAbilityGraphTestFixture Fixture;
    auto* State = Fixture.World->SpawnActor<AMyPlayerState>();
    auto* Pawn = Fixture.World->SpawnActor<ADungeonPlayerRunTestPawn>();
    State->SetLevel(7);
    Pawn->AttachState(State);
    auto* ASC = State->GetAbilitySystemComponent();
    ASC->AddAttributeSetSubobject(CastChecked<UMyAttributeSet>(State->GetAttributeSet()));
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetIntelligenceAttribute(), 3.f);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetVigorAttribute(), 4.f);
    const auto* Effect = LoadClass<UGameplayEffect>(
        nullptr, TEXT("/Game/BluePrints/AbilitySystem/Player/Effect/GE_SecondaryAttributes.GE_SecondaryAttributes_C"));
    if (!TestNotNull(TEXT("Player secondary effect exists"), Effect))
    {
        return false;
    }

    auto Context = ASC->MakeEffectContext();
    Context.AddSourceObject(Pawn);
    TestEqual(TEXT("Live source uses the bound player level"), SecondaryAttributeLevel::Resolve(Context), 7);
    const auto Handle = ASC->ApplyGameplayEffectToSelf(Effect->GetDefaultObject<UGameplayEffect>(), 1.f, Context);
    if (!TestTrue(TEXT("Infinite effect active"), Handle.IsValid()))
    {
        return false;
    }
    TestEqual(TEXT("Live mana"), ASC->GetNumericAttribute(UMyAttributeSet::GetMaxManaAttribute()), 150.f);
    TestEqual(TEXT("Live health"), ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()), 160.f);

    Pawn->Destroy();
    TestNull(TEXT("Context no longer resolves the old avatar"), Context.GetSourceObject());
    TestTrue(TEXT("Original instigator survives"), Context.GetInstigator() == State);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetIntelligenceAttribute(), 1.f);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetVigorAttribute(), 2.f);
    TestEqual(TEXT("Mana still uses level seven"), ASC->GetNumericAttribute(UMyAttributeSet::GetMaxManaAttribute()),
              130.f);
    TestEqual(TEXT("Health still uses level seven"), ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()),
              155.f);
    ASC->RemoveActiveGameplayEffect(Handle);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSecondaryAttributeContextTest, "test_25d.Expedition.Travel.DetachedLevelSource",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
/** 覆盖尚未绑定 PlayerState 的 Pawn，以及所有弱来源都失效的效果。 */
bool FSecondaryAttributeContextTest::RunTest(const FString&)
{
    FAbilityGraphTestFixture Fixture;
    auto* State = Fixture.World->SpawnActor<AMyPlayerState>();
    auto* Detached = Fixture.World->SpawnActor<ADungeonPlayerRunTestPawn>();
    State->SetLevel(6);
    FGameplayEffectContextHandle Context(new FGameplayEffectContext());
    Context.AddInstigator(State, Detached);
    Context.AddSourceObject(Detached);
    TestEqual(TEXT("Detached player skips checked interface"), SecondaryAttributeLevel::Resolve(Context), 6);
    State->Destroy();
    TestEqual(TEXT("Lost both level sources"), SecondaryAttributeLevel::Resolve(Context), 1);
    TestEqual(TEXT("Empty context"), SecondaryAttributeLevel::Resolve(FGameplayEffectContextHandle()), 1);
    return true;
}
#endif
