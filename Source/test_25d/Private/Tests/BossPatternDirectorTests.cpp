// 自动化入口：真实角色 ASC 授予 → 生产选招状态 → 模拟冲击与打断 → 角色退出后拒绝旧阶段。
#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystemComponent.h"
#include "Boss/BossPatternAbility.h"
#include "Boss/BossPatternDirectorComponent.h"
#include "Character/GruxEnemyCharacter.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Roguelike/DungeonRunDirector.h"
#include "StoneGolem/StoneGolemCharacter.h"
#include "UObject/Script.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBossPatternRotationTest, "test_25d.BossPatterns.GuardianRotation",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 只验证调度行为与真实 GAS 授予，控制器、动画、命中和双端画面需要独立场景验证。
bool FBossPatternRotationTest::RunTest(const FString&)
{
    FEditorScriptExecutionGuard Guard;
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Director = World->SpawnActor<ADungeonRunDirector>();
    Director->Phase = EDungeonRunPhase::Encounter;
    auto* Stone = World->SpawnActor<AStoneGolemCharacter>();
    auto* Grux = World->SpawnActor<AGruxEnemyCharacter>(FVector(600, 0, 0), FRotator::ZeroRotator);
    const auto InitCaster = [](ATelegraphedEnemyCharacter& Caster)
    {
        Caster.bDungeonEncounter = true;
        auto* ASC = Caster.GetAbilitySystemComponent();
        ASC->InitAbilityActorInfo(&Caster, &Caster);
        ASC->AddAttributeSetSubobject(NewObject<UMyAttributeSet>(&Caster));
    };
    InitCaster(*Stone);
    InitCaster(*Grux);
    Director->Boss = Stone;
    TestFalse(TEXT("Legacy director is unchanged"), UBossPatternDirectorComponent::Install(*Director));
    TestFalse(TEXT("Ordinary elite has no added selector"), UBossPatternDirectorComponent::TrySelect(*Grux));

    Director->ExpeditionId = FGuid::NewGuid();
    auto* ASC = Stone->GetAbilitySystemComponent();
    const auto Existing = ASC->GiveAbility(FGameplayAbilitySpec(UTelegraphedSelectAttack::StaticClass(), Stone->Level));
    TestTrue(TEXT("Published guardian receives patterns"), UBossPatternDirectorComponent::Install(*Director));
    TestTrue(TEXT("Repeated setup accepted"), UBossPatternDirectorComponent::Install(*Director));
    TestTrue(TEXT("Original selector retained"), ASC->FindAbilitySpecFromHandle(Existing) != nullptr);
    TestEqual(TEXT("Selector plus seven unique specs"), ASC->GetActivatableAbilities().Num(), 8);

    auto* AI = Stone->FindComponentByClass<UBossPatternDirectorComponent>();
    TArray<EBossPattern> Choices;
    if (TestNotNull(TEXT("Guardian has an authority-only selector"), AI))
    {
        TestFalse(TEXT("No replicated AI state"), AI->GetIsReplicated());
        AI->BuildCandidates(0., 150.f, Choices);
        TestTrue(TEXT("Keep the original opener"), Choices.IsEmpty());
        AI->BuildCandidates(5., 150.f, Choices);
        TestTrue(TEXT("Stone opens with ground markers"), Choices.Num() == 6 &&
                                                              Choices[0] == EBossPattern::DelayedCircles &&
                                                              !Choices.Contains(EBossPattern::PhaseRoar));
        for (const auto Kind : Choices)
        {
            TestTrue(TEXT("Each candidate resolves to a real spec"),
                     ASC->FindAbilitySpecFromClass(UBossPatternAbility::ForPattern(Kind)) != nullptr);
        }
        AI->RecordStart(EBossPattern::DelayedCircles, 5.);
        AI->BuildCandidates(9.9, 150.f, Choices);
        TestTrue(TEXT("Original attacks get a turn"), Choices.IsEmpty());
        AI->BuildCandidates(10., 900.f, Choices);
        TestTrue(TEXT("Long range skips nova and advances the rotation"),
                 !Choices.IsEmpty() && Choices[0] == EBossPattern::Pillars && !Choices.Contains(EBossPattern::Nova));

        AI->RecordStart(EBossPattern::Pillars, 10.);
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxHealthAttribute(), 1000.f);
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 501.f);
        World->TimeSeconds = 11.;
        TestFalse(TEXT("Regular turn is not due yet"), UBossPatternDirectorComponent::TrySelect(*Stone));
        AI->BuildCandidates(11., 150.f, Choices);
        TestTrue(TEXT("No early phase transition"), Choices.IsEmpty());
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 500.f);
        Stone->bIsStunned = true;
        TestFalse(TEXT("Stunned guardian cannot cast"), UBossPatternDirectorComponent::TrySelect(*Stone));
        TestTrue(TEXT("Crossing the threshold during stun is remembered"), AI->bRoarPending && AI->NextCheck == 0.);
        Stone->bIsStunned = false;
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 600.f);
        TestFalse(TEXT("An absent brain cannot cast"), UBossPatternDirectorComponent::TrySelect(*Stone));
        AI->BuildCandidates(11., 150.f, Choices);
        TestTrue(TEXT("Half health cuts ahead of the rotation"),
                 Choices.Num() == 1 && Choices[0] == EBossPattern::PhaseRoar);
        AI->RecordStart(EBossPattern::PhaseRoar, 11.);
        AI->BuildCandidates(15., 150.f, Choices);
        TestTrue(TEXT("A cancelled windup does not spend the phase"),
                 Choices.Num() == 1 && Choices[0] == EBossPattern::PhaseRoar);
        AI->RecordStart(EBossPattern::PhaseRoar, 15.);
        World->TimeSeconds = 16.;
        UBossPatternDirectorComponent::NotifyRoarImpact(*Stone);
        AI->ObserveHealth(100.f, 1000.f);
        AI->BuildCandidates(19.5, 150.f, Choices);
        TestTrue(TEXT("Actual impact shortens cadence and retires the roar"),
                 AI->bSecondPhase && Choices.Num() == 6 && !Choices.Contains(EBossPattern::PhaseRoar));
        AI->RecordStart(EBossPattern::Pillars, 19.5);
        UBossPatternDirectorComponent::NotifyRoarImpact(*Stone);
        AI->BuildCandidates(22.9, 150.f, Choices);
        TestTrue(TEXT("Duplicate impact cannot rewind the timer"), Choices.IsEmpty());
    }

    Director->Boss = Grux;
    TestTrue(TEXT("Second guardian receives a fresh rotation"), UBossPatternDirectorComponent::Install(*Director));
    auto* AxeAI = Grux->FindComponentByClass<UBossPatternDirectorComponent>();
    if (TestNotNull(TEXT("Grux has its own selector"), AxeAI))
    {
        AxeAI->BuildCandidates(World->GetTimeSeconds() + 5., 150.f, Choices);
        TestTrue(TEXT("Grux starts with the moving axe"),
                 !Choices.IsEmpty() && Choices[0] == EBossPattern::SpinningAxe);
        AxeAI->ObserveHealth(40.f, 100.f);
        Director->Phase = EDungeonRunPhase::Exploring;
        UBossPatternDirectorComponent::NotifyRoarImpact(*Grux);
        TestFalse(TEXT("Late callback outside the fight ignored"), AxeAI->bSecondPhase);
        Director->Phase = EDungeonRunPhase::Encounter;
        Grux->EnableDungeonPooling(0.f);
        TestFalse(TEXT("A different lease cannot reuse the selector"), AxeAI->IsCurrent(*Grux));
        TestFalse(TEXT("Pooled actors cannot install boss patterns"),
                  UBossPatternDirectorComponent::Install(*Director));
    }
    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}

#endif
