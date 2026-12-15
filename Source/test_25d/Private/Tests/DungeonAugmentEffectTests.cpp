// 自动化调用链：真实地下城玩家归属 → 刻印恢复/Cue 或 FireBolt 配方 → 原生 ASC 和命中结果。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AbilityNativeFireBoltProfileTestTypes.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/AbilityExecutionIdentity.h"
#include "AbilitySystem/Unified/AbilityGraphDefinition.h"
#include "AbilitySystem/Unified/AbilityGraphWorldSubsystem.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeComponent.h"
#include "AbilitySystem/Unified/Nodes/AbilityInputDamageNode.h"
#include "Actor/MyProjectile.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystemGlobals.h"
#include "DungeonPlayerRunTestTypes.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameplayCueManager.h"
#include "Misc/ScopeExit.h"
#include "MyGameplayTags.h"
#include "PureMass/PureMassSubsystem.h"
#include "Roguelike/DungeonAugmentComponent.h"
#include "Roguelike/DungeonAugmentEffects.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "UnLuaModule.h"
#include "UObject/Script.h"

namespace
{
    // 在无地图的游戏世界中建立正常的 Pawn、PlayerState 和 ASC 所有权。
    struct FAugmentTestPlayer
    {
        explicit FAugmentTestPlayer(UWorld& World)
        {
            Controller = World.SpawnActor<ADungeonRunController>();
            auto* State = World.SpawnActor<AMyPlayerState>();
            Pawn = World.SpawnActor<ADungeonPlayerRunTestPawn>();
            if (!Controller || !State || !Pawn)
            {
                return;
            }
            Controller->PlayerState = State;
            State->SetOwner(Controller);
            Pawn->APawn::PossessedBy(Controller);
            Controller->SetPawn(Pawn);
            Pawn->AttachState(State);
            ASC = State->GetAbilitySystemComponent();
            ASC->AddAttributeSetSubobject(CastChecked<UMyAttributeSet>(State->GetAttributeSet()));
            ASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxHealthAttribute(), 200.f);
            ASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxManaAttribute(), 100.f);
            ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 100.f);
            ASC->SetNumericAttributeBase(UMyAttributeSet::GetManaAttribute(), 50.f);
        }

        ADungeonRunController* Controller = nullptr;
        ADungeonPlayerRunTestPawn* Pawn = nullptr;
        UAbilitySystemComponent* ASC = nullptr;
    };
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentRestoreTest, "test_25d.Roguelike.Augments.RestoreResources",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 独立临时世界核验最大值比例、实际收益、上限和倒地门禁，不依赖真实关卡或角色资产。
bool FDungeonAugmentRestoreTest::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    };

    const FAugmentTestPlayer Player(*World);
    auto* Controller = Player.Controller;
    auto* Pawn = Player.Pawn;
    auto* ASC = Player.ASC;
    if (!TestNotNull(TEXT("Dungeon player has a valid ASC"), ASC))
    {
        return false;
    }
    const auto Health = UMyAttributeSet::GetHealthAttribute();
    const auto Mana = UMyAttributeSet::GetManaAttribute();

    TestTrue(TEXT("Health restoration succeeds"), DungeonAugmentEffects::Restore(*Controller, false, 18));
    TestEqual(TEXT("Health uses 18 percent of maximum health"), ASC->GetNumericAttribute(Health), 136.f);
    TestTrue(TEXT("Mana restoration succeeds"), DungeonAugmentEffects::Restore(*Controller, true, 12));
    TestEqual(TEXT("Mana uses 12 percent of maximum mana"), ASC->GetNumericAttribute(Mana), 62.f);

    ASC->SetNumericAttributeBase(Health, 195.f);
    ASC->SetNumericAttributeBase(Mana, 97.f);
    TestTrue(TEXT("Partial health recovery still counts"), DungeonAugmentEffects::Restore(*Controller, false, 25));
    TestTrue(TEXT("Partial mana recovery still counts"), DungeonAugmentEffects::Restore(*Controller, true, 12));
    TestEqual(TEXT("Health stays within the current maximum"), ASC->GetNumericAttribute(Health), 200.f);
    TestEqual(TEXT("Mana stays within the current maximum"), ASC->GetNumericAttribute(Mana), 100.f);
    TestFalse(TEXT("Full resources give no recovery success"), DungeonAugmentEffects::Restore(*Controller, true, 12));

    ASC->SetNumericAttributeBase(Health, 50.f);
    ASC->SetNumericAttributeBase(Mana, 25.f);
    TestFalse(TEXT("Out of range percentage is rejected"), DungeonAugmentEffects::Restore(*Controller, false, 101));
    Pawn->Die(FVector::ZeroVector);
    TestTrue(TEXT("The normal dungeon death path downed the pawn"), Pawn->IsDungeonDowned());
    TestFalse(TEXT("Downed players cannot gain health"), DungeonAugmentEffects::Restore(*Controller, false, 18));
    TestFalse(TEXT("Downed players cannot gain mana"), DungeonAugmentEffects::Restore(*Controller, true, 12));
    TestEqual(TEXT("Rejected health recovery leaves health unchanged"), ASC->GetNumericAttribute(Health), 50.f);
    TestEqual(TEXT("Rejected mana recovery leaves mana unchanged"), ASC->GetNumericAttribute(Mana), 25.f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentWarmEchoTest, "test_25d.Roguelike.Augments.WarmEcho",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 由实际 Lua 候选领取守炉火种，再观察正常清场通路派发的 GAS Cue。
bool FDungeonAugmentWarmEchoTest::RunTest(const FString&)
{
    auto& UnLua = IUnLuaModule::Get();
    const bool bWasActive = UnLua.IsActive();
    UnLua.SetActive(true);
    ON_SCOPE_EXIT
    {
        UnLua.SetActive(bWasActive);
    };

    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    };
    const FAugmentTestPlayer Player(*World);
    auto* Manager = UAbilitySystemGlobals::Get().GetGameplayCueManager();
    auto* Augments = Player.Controller ? Player.Controller->FindComponentByClass<UDungeonAugmentComponent>() : nullptr;
    if (!TestNotNull(TEXT("Dungeon player has a valid ASC"), Player.ASC) ||
        !TestNotNull(TEXT("Dungeon controller owns the augment component"), Augments) ||
        !TestNotNull(TEXT("GAS cue manager exists"), Manager))
    {
        return false;
    }

    int32 Executions = 0;
    const FName CueName(TEXT("GameplayCue.Dungeon.WarmEcho"));
    const auto CueHandle = Manager->OnGameplayCueRouted().AddLambda(
        [&](AActor* Target, FGameplayTag Tag, EGameplayCueEvent::Type Event, const FGameplayCueParameters&,
            EGameplayCueExecutionOptions)
        {
            if (Target == Player.Pawn && Tag.GetTagName() == CueName && Event == EGameplayCueEvent::Executed)
            {
                ++Executions;
            }
        });
    ON_SCOPE_EXIT
    {
        Manager->OnGameplayCueRouted().Remove(CueHandle);
    };

    const FGuid Run(12, 24, 35, 48);
    const FName Campfire(TEXT("campfire_ward"));
    Augments->HandleRoomClear(Run, TEXT("A"), 1);
    if (!Augments->TryChoose(Run, Augments->GetView().OfferSerial, Campfire))
    {
        if (!TestTrue(TEXT("When campfire is not offered, coin card can be taken"),
                      Augments->TryChoose(Run, Augments->GetView().OfferSerial, TEXT("silver_vein"))))
        {
            return false;
        }
        Augments->HandleRoomClear(Run, TEXT("B"), 2);
        Augments->HandleRoomClear(Run, TEXT("C"), 3);
        if (!TestTrue(TEXT("Campfire can be taken at the next milestone"),
                      Augments->TryChoose(Run, Augments->GetView().OfferSerial, Campfire)))
        {
            return false;
        }
    }
    TestEqual(TEXT("Choice does not execute the cue"), Executions, 0);

    const auto Health = UMyAttributeSet::GetHealthAttribute();
    Augments->HandleRoomClear(Run, TEXT("D"), 4);
    TestEqual(TEXT("A real health restoration routes a cue"), Executions, 1);
    TestEqual(TEXT("Campfire restored 18 percent of maximum health"), Player.ASC->GetNumericAttribute(Health), 136.f);
    Augments->HandleRoomClear(Run, TEXT("E"), 5);
    TestEqual(TEXT("Same frame merges presentation only"), Executions, 1);
    TestEqual(TEXT("Both unique clear receipts still restore health"), Player.ASC->GetNumericAttribute(Health), 172.f);
    ++GFrameCounter;
    Augments->HandleRoomClear(Run, TEXT("E"), 5);
    TestEqual(TEXT("Repeated room gives no later cue"), Executions, 1);

    Augments->HandleRoomClear(Run, TEXT("F"), 6);
    TestEqual(TEXT("A later partial restoration may play again"), Executions, 2);
    TestEqual(TEXT("Partial recovery stays within cap"), Player.ASC->GetNumericAttribute(Health), 200.f);
    ++GFrameCounter;
    Augments->HandleRoomClear(Run, TEXT("G"), 7);
    TestEqual(TEXT("Full health does not route a cue"), Executions, 2);
    Player.ASC->SetNumericAttributeBase(Health, 50.f);
    Player.Pawn->Die(FVector::ZeroVector);
    Augments->HandleRoomClear(Run, TEXT("H"), 8);
    TestEqual(TEXT("Downed pawn does not route a cue"), Executions, 2);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentFireAfterglowTest, "test_25d.Roguelike.Augments.FireAfterglow",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 使用生产 FireBolt 的 ASC 激活、发射通知和弹体接触桥，断言 Mass 真实扣血以及来源撤销。
bool FDungeonAugmentFireAfterglowTest::RunTest(const FString&)
{
    auto& UnLua = IUnLuaModule::Get();
    const bool bWasActive = UnLua.IsActive();
    UnLua.SetActive(true);
    FEditorScriptExecutionGuard ScriptGuard;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
        UnLua.SetActive(bWasActive);
    };

    const FAugmentTestPlayer Player(*World);
    Player.Pawn->Tags.AddUnique(TEXT("Player"));
    auto* Augments = Player.Controller->FindComponentByClass<UDungeonAugmentComponent>();
    auto* State = Player.Controller->GetPlayerState<AMyPlayerState>();
    auto* Recipes = State->RuntimeRecipeComponent.Get();
    const auto& Tags = FMyGameplayTags::Get();
    const auto Tag = Tags.Abilities_Fire_FireBolt;
    const FName CardId(TEXT("fire_afterglow"));
    auto* ActualFireBolt = LoadClass<UMyFireBolt>(
        nullptr, TEXT("/Game/BluePrints/AbilitySystem/Player/Ability/Fire/FireBolt/GA_FireBolt.GA_FireBolt_C"));
    if (!TestNotNull(TEXT("The production FireBolt Blueprint loads"), ActualFireBolt))
    {
        return false;
    }
    FGameplayAbilitySpec ActualSpec(ActualFireBolt, 1, INDEX_NONE, State->RuntimeRecipeComponent);
    ActualSpec.GetDynamicSpecSourceTags().AddTag(Tags.Abilities_Status_Equipped);
    const auto PreviewHandle = Player.ASC->GiveAbility(ActualSpec);
    TestNull(TEXT("A workshop-owned spec cannot qualify"),
             DungeonAugmentEffects::FindLearnedFireBolt(*Player.Controller));
    Player.ASC->ClearAbility(PreviewHandle);
    ActualSpec.SourceObject = State;
    const auto ActualHandle = Player.ASC->GiveAbility(ActualSpec);
    TestNotNull(TEXT("The production Blueprint qualifies when granted as a learned formal spec"),
                DungeonAugmentEffects::FindLearnedFireBolt(*Player.Controller));
    Player.ASC->ClearAbility(ActualHandle);

    auto* TestDefaults = GetMutableDefault<UAbilityNativeFireBoltProfileTest>();
#if WITH_EDITOR
    // 测试类 CDO 可能先于项目标签注册。只为这个编辑器测试夹具补齐身份。
    TGuardValue<FGameplayTagContainer> FixtureTags(TestDefaults->EditorGetAssetTags(), FGameplayTagContainer(Tag));
#endif
    FGameplayAbilitySpec Spec(UAbilityNativeFireBoltProfileTest::StaticClass(), 2);
    Spec.GetDynamicSpecSourceTags().AddTag(Tags.Abilities_Status_Eligible);
    const auto Handle = Player.ASC->GiveAbility(Spec);
    auto* Granted = Player.ASC->FindAbilitySpecFromHandle(Handle);
    auto* Ability = CastChecked<UAbilityNativeFireBoltProfileTest>(Granted->GetPrimaryInstance());

    auto Offered = [&]()
    {
        return Augments->GetView().Choices.ContainsByPredicate(
            [CardId](const FDungeonAugmentCard& Card)
            {
                return Card.Id == CardId;
            });
    };
    auto Roll = [&](int32 SeedOffset)
    {
        for (int32 Seed = SeedOffset; Seed < SeedOffset + 32; ++Seed)
        {
            const FGuid Run(7, 3, 6, Seed);
            Augments->HandleRoomClear(Run, TEXT("A"), 1);
            if (Offered())
            {
                return Run;
            }
        }
        return FGuid();
    };
    TestFalse(TEXT("A skill available to learn does not qualify"), Roll(1).IsValid());
    Granted->GetDynamicSpecSourceTags().RemoveTag(Tags.Abilities_Status_Eligible);
    Granted->GetDynamicSpecSourceTags().AddTag(Tags.Abilities_Status_Equipped);
    FGuid Run = Roll(33);
    if (!TestTrue(TEXT("The learned formal ability can roll Fire Afterglow"), Run.IsValid()))
    {
        return false;
    }
    const auto Stale = Augments->GetView().OfferSerial;
    Granted->GetDynamicSpecSourceTags().RemoveTag(Tags.Abilities_Status_Equipped);
    TestFalse(TEXT("Losing the skill rejects the old Fire Afterglow choice"), Augments->TryChoose(Run, Stale, CardId));
    TestTrue(TEXT("Keeps the milestone and replaces the stale card"),
             !Offered() && Augments->GetView().Choices.Num() == 3 && Augments->GetView().OwnedTitles.IsEmpty() &&
                 Augments->GetView().OfferSerial != Stale);
    Granted->GetDynamicSpecSourceTags().AddTag(Tags.Abilities_Status_Equipped);
    Run = Roll(65);
    FString Error;
    auto* Base = Ability->BuildRuntimeBaseGraph(World, Error);
    FAbilityRuntimeRecipeContribution Other;
    Other.SourceId = TEXT("Test.IndependentRecipe");
    if (!TestTrue(TEXT("Player already has another source"),
                  Recipes->RegisterBase(Tag, Base, Error) && Recipes->SetContribution(Tag, Other, Error)) ||
        !TestTrue(TEXT("Lua offer installs its branch in the formal recipe"),
                  Run.IsValid() && Augments->TryChoose(Run, Augments->GetView().OfferSerial, CardId)))
    {
        AddInfo(Error + Recipes->GetLastError());
        return false;
    }
    FAbilityRuntimeRecipeSnapshot Patched;
    if (!TestTrue(TEXT("The authoritative source compiles the appended branch"),
                  Recipes->CreateCastSnapshot(Tag, World, Patched, Error)))
    {
        return false;
    }
    const auto* Limit = Patched.Graph->Nodes.FindByPredicate(
        [](const FAbilityGraphNode& Node)
        {
            return Node.TypeId == TEXT("Control.DamageTriggerLimit");
        });
    if (!TestNotNull(TEXT("The patch has one real cast limiter"), Limit))
    {
        return false;
    }
    FAbilityRuntimeRecipeContribution Dependent;
    Dependent.SourceId = TEXT("Test.InvalidDependency");
    auto& Dependency = Dependent.Patches.AddDefaulted_GetRef();
    Dependency.TargetNodeId = Limit->NodeId;
    TestFalse(TEXT("Ordinary edits cannot depend on the run-scoped branch"),
              Recipes->SetContribution(Tag, Dependent, Error));

    auto* Mass = World->GetSubsystem<UPureMassSubsystem>();
    Mass->Enable();
    auto* Type = NewObject<UPureMassMonsterType>(World);
    Type->Health = 100.f;
    Type->Speed = 0.f;
    Type->XPReward = 0;
    const int32 First = Mass->SpawnMonster(Type, FVector(400, -60, 0));
    const int32 Second = Mass->SpawnMonster(Type, FVector(400, 60, 0));
    const int32 Third = Mass->SpawnMonster(Type, FVector(650, 60, 0));
    const int32 Fourth = Mass->SpawnMonster(Type, FVector(650, -60, 0));
    FAbilitySourceToken Source;
    if (!TestTrue(TEXT("Live player ASC and avatar have a valid source token"),
                  AbilityExecutionIdentity::CaptureSource(Player.Pawn, Source, Error)))
    {
        AddInfo(Error);
        return false;
    }
    auto Health = [&](int32 Id)
    {
        FPureMassView View;
        return Mass->Resolve(Id, View) ? View.Health : -1.f;
    };
    auto Fire = [&]()
    {
        TArray<AMyProjectile*> Shots;
        if (Player.ASC->TryActivateAbility(Handle))
        {
            Ability->SpawnProjectiles(FVector(800, 0, 0), {}, false, 0.f, nullptr);
            for (TActorIterator<AMyProjectile> Shot(World); Shot; ++Shot)
            {
                if (!Shot->IsActorBeingDestroyed())
                {
                    Shots.Add(*Shot);
                }
            }
            Ability->EndAbility(Handle, Player.ASC->AbilityActorInfo.Get(), Ability->GetCurrentActivationInfo(), true,
                                false);
        }
        return Shots;
    };
    auto Hit = [&](AMyProjectile* Shot, int32 Id)
    {
        FPureMassView View;
        FAbilityTargetToken Target;
        if (TestTrue(TEXT("Physical projectile has a live Mass contact"),
                     Mass->Resolve(Id, View) &&
                         AbilityExecutionIdentity::CaptureTarget(Source, FPureMassCombatTarget(Id), Target, Error)))
        {
            Shot->DispatchGraphDeliveryContact(Target, View.Location, FVector::ForwardVector);
            World->GetSubsystem<UAbilityGraphWorldSubsystem>()->Tick(.01f);
        }
    };

    auto Shots = Fire();
    if (!TestEqual(TEXT("Level two keeps its two physical bolts"), Shots.Num(), 2))
    {
        return false;
    }
    Augments->ObserveRun({});
    TestTrue(TEXT("Run exit preserves unrelated sources"), Recipes->HasContributions(Tag));
    Hit(Shots[0], First);
    Hit(Shots[1], Second);
    TestEqual(TEXT("In-flight first hit keeps the frozen 25 percent bonus"), Health(First), 68.75f);
    TestEqual(TEXT("Second projectile of the same cast has only the main hit"), Health(Second), 75.f);

    Shots = Fire();
    if (!TestEqual(TEXT("Next cast still has its original delivery"), Shots.Num(), 2))
    {
        return false;
    }
    Hit(Shots[0], Third);
    Hit(Shots[1], Fourth);
    TestEqual(TEXT("First new hit after run exit has only the main hit"), Health(Third), 75.f);
    TestEqual(TEXT("Second new hit after run exit has only the main hit"), Health(Fourth), 75.f);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentRerollEligibilityTest,
                                 "test_25d.Roguelike.Augments.RerollPreservesEligibility",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 已领到免费替补后，原配方仍不兼容的卡不能被当作付费重抽的新选项。
bool FDungeonAugmentRerollEligibilityTest::RunTest(const FString&)
{
    auto& UnLua = IUnLuaModule::Get();
    const bool bWasActive = UnLua.IsActive();
    UnLua.SetActive(true);
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
        UnLua.SetActive(bWasActive);
    };
    const FAugmentTestPlayer Player(*World);
    auto* State = Player.Controller->GetPlayerState<AMyPlayerState>();
    State->SetPlayerId(1);
    auto* Augments = Player.Controller->FindComponentByClass<UDungeonAugmentComponent>();
    auto* ActualFireBolt = LoadClass<UMyFireBolt>(
        nullptr, TEXT("/Game/BluePrints/AbilitySystem/Player/Ability/Fire/FireBolt/GA_FireBolt.GA_FireBolt_C"));
    if (!TestNotNull(TEXT("Formal Fire Bolt is available"), ActualFireBolt))
    {
        return false;
    }
    FGameplayAbilitySpec Spec(ActualFireBolt, 1, INDEX_NONE, State);
    const auto& Tags = FMyGameplayTags::Get();
    Spec.GetDynamicSpecSourceTags().AddTag(Tags.Abilities_Status_Equipped);
    Player.ASC->GiveAbility(Spec);

    auto* IncompatibleBase = NewObject<UAbilityGraphDefinition>(World);
    IncompatibleBase->SchemaVersion = 2;
    IncompatibleBase->CompatibilityProfile = TEXT("UnifiedV2");
    IncompatibleBase->EntryNodeId = FGuid::NewGuid();
    IncompatibleBase->Nodes = {
        {IncompatibleBase->EntryNodeId, TEXT("Control.Delay"), NewObject<UAbilityDelayNodeConfig>(IncompatibleBase)}};
    FString Error;
    if (!TestTrue(TEXT("An accepted base without Fire Bolt's main damage anchor is registered"),
                  State->RuntimeRecipeComponent->RegisterBase(Tags.Abilities_Fire_FireBolt, IncompatibleBase, Error)))
    {
        AddInfo(Error);
        return false;
    }

    auto* Economy = NewObject<UDungeonRunEconomy>(World);
    const FName Afterglow(TEXT("fire_afterglow"));
    auto ContainsAfterglow = [Augments, Afterglow]()
    {
        return Augments->GetView().Choices.ContainsByPredicate(
            [Afterglow](const FDungeonAugmentCard& Card)
            {
                return Card.Id == Afterglow;
            });
    };
    int32 Cases = 0;
    for (uint32 Seed = 1; Seed <= 48 && Cases < 8; ++Seed)
    {
        const FGuid Run(5, 4, 3, Seed);
        Augments->HandleRoomClear(Run, TEXT("A"), 1);
        if (!ContainsAfterglow())
        {
            continue;
        }
        ++Cases;
        Economy->Initialize(Run);
        Economy->CreditClear(1, TEXT("A"), 15);
        TestFalse(TEXT("Incompatible Fire Afterglow fails to install"),
                  Augments->TryChoose(Run, Augments->GetView().OfferSerial, Afterglow));
        TestFalse(TEXT("Free replacement filters the rejected skill card"), ContainsAfterglow());
        TestTrue(TEXT("Other valid cards still allow a paid reroll"),
                 Augments->TryReroll(Run, Augments->GetView().OfferSerial, *Economy));
        TestFalse(TEXT("Paid reroll keeps the rejected skill card out of this offer"), ContainsAfterglow());
        TestEqual(TEXT("There is one debit for the valid replacement"), Economy->GetBalance(1), 10);
    }
    TestTrue(TEXT("Run seeds exercise multiple Fire Afterglow offers"), Cases >= 4);
    return true;
}
#endif
