// Automation → 隔离 World 与真实角色 ASC → 模拟自动保存受阻 → 核对操作限制及恢复后的加点。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "DungeonPlayerRunTestTypes.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "MyGameplayTags.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionAutosaveActions, "test_25d.Expedition.Autosave.BlockedActions",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 主动回营、投票、角色菜单与结算不能绕过待提交状态。无连接的测试世界直接调用加点 RPC 的服务端实现。
bool FExpeditionAutosaveActions::RunTest(const FString&)
{
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT
    {
        GEngine->DestroyWorldContext(World);
        World->DestroyWorld(false);
    };
    // 玩家接口使用 ProcessEvent，未初始化的编辑器测试世界会忽略它，导致加点对照组也无法扣点。
    World->InitializeActorsForPlay(FURL());
    auto* Director = World->SpawnActor<ADungeonRunDirector>();
    auto* Controller = World->SpawnActor<ADungeonRunController>();
    auto* State = World->SpawnActor<AMyPlayerState>();
    auto* Pawn = World->SpawnActor<ADungeonPlayerRunTestPawn>();
    if (!Director || !Controller || !State || !Pawn)
    {
        AddError(TEXT("Unable to create autosave test actors"));
        return false;
    }
    Pawn->AttachState(State);
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent());
    State->SetAttributePoints(4);
    FGameplayAbilitySpec Active(UDungeonPlayerRunTestTaggedAbility::StaticClass());
    Active.GetDynamicSpecSourceTags().AddTag(FMyGameplayTags::Get().InputTag_LMB);
    const auto Handle = ASC->GiveAbility(Active);
    const auto CanCast = [&]()
    {
        return Active.Ability->CanActivateAbility(Handle, ASC->AbilityActorInfo.Get());
    };
    TestTrue(TEXT("Input ability starts available"), CanCast());
    Director->RunId = FGuid::NewGuid();
    Director->ExpeditionId = FGuid::NewGuid();
    Director->Phase = EDungeonRunPhase::Exploring;
    Director->CommittedSafeRoom = TEXT("R01");
    const auto Attribute = FMyGameplayTags::Get().Attributes_Primary_Strength;
    int32 UpgradeEvents = 0;
    auto& Events = ASC->GenericGameplayEventCallbacks.FindOrAdd(Attribute);
    const FDelegateHandle Listener = Events.AddLambda(
        [&UpgradeEvents](const FGameplayEventData*)
        {
            ++UpgradeEvents;
        });
    ON_SCOPE_EXIT
    {
        ASC->GenericGameplayEventCallbacks.FindChecked(Attribute).Remove(Listener);
    };
    for (auto Stage :
         {EExpeditionAutosave::BeforeEncounter, EExpeditionAutosave::RoomCleared, EExpeditionAutosave::RoomService})
    {
        Director->BlockedAutosave = Stage;
        TestFalse(TEXT("Delayed ability input cannot spend mana"), CanCast());
        FText Error;
        TestFalse(TEXT("No implicit camp overwrite"), Director->SaveBeforeCamp(Error));
        TestFalse(TEXT("No second checkpoint"), Director->SaveExpeditionAt(TEXT("R02"), Error));
        TestFalse(TEXT("Cannot vote while blocked"), Director->VoteAtExit(*Controller, TEXT("R02"), false, Error));
        TestFalse(TEXT("No extraction while blocked"),
                  Director->SettleExpedition(EExpeditionOutcome::Extracted, Error));
        ASC->ServerUpgradeAttribute_Implementation(Attribute);
        TestEqual(TEXT("No upgrade event while frozen"), UpgradeEvents, 0);
        TestEqual(TEXT("Frozen attribute points"), State->GetAttributePoints(), 4);
        TestEqual(TEXT("Last committed room remains visible"), Director->CommittedSafeRoom, FName(TEXT("R01")));
        TestTrue(TEXT("Retry guidance"), Director->GetAutosaveNotice().ToString().Contains(TEXT("重试")));
    }
    Director->BlockedAutosave = EExpeditionAutosave::None;
    TestTrue(TEXT("Input ability available after retry"), CanCast());
    ASC->ServerUpgradeAttribute_Implementation(Attribute);
    TestEqual(TEXT("One upgrade event after recovery"), UpgradeEvents, 1);
    TestEqual(TEXT("Attribute spending resumes exactly once"), State->GetAttributePoints(), 3);
    TestTrue(TEXT("No stale warning"), Director->GetAutosaveNotice().IsEmpty());
    return true;
}

#endif
