// 调用链：Automation → 大厅玩家加入、本人准备或取消、离开 → 房主出发判定与异步复核版本。
#include "Misc/AutomationTest.h"
#include "Engine/World.h"
#include "Online/RoomLobby.h"
#include "Player/MyPlayerState.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionLobbyReadiness, "test_25d.Expedition.Lobby.MemberReadiness",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 验证真实 GameState 和 Controller 上的权威操作，以及玩家离开或取消使旧出发请求失效。
bool FExpeditionLobbyReadiness::RunTest(const FString& Parameters)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    auto* Lobby = World->SpawnActor<ARoomLobbyGameState>();
    World->SetGameState(Lobby);
    auto* Host = World->SpawnActor<ARoomLobbyController>();
    Host->PlayerState = World->SpawnActor<AMyPlayerState>();
    Host->GetPlayerState<AMyPlayerState>()->Profession = EPlayerProfession::Mage;
    Lobby->AddPlayerState(Host->PlayerState);
    Lobby->RoomOwner = Host->PlayerState;
    TestTrue(TEXT("The host can confirm a one-player party with Start"), Lobby->CanStartRoom(Host));

    auto* Guest = World->SpawnActor<ARoomLobbyController>();
    Guest->PlayerState = World->SpawnActor<AMyPlayerState>();
    Guest->GetPlayerState<AMyPlayerState>()->Profession = EPlayerProfession::Stander;
    Lobby->AddPlayerState(Guest->PlayerState);
    TestFalse(TEXT("Joining does not automatically ready a guest"), Lobby->CanStartRoom(Host));
    // 此无 BeginPlay 的轻量 World 直接执行 RPC 的服务端接收端；实际网络投递由双进程按钮测试覆盖。
    Guest->ServerSetReady_Implementation(true);
    TestTrue(TEXT("The receiving controller readies its own state"), Lobby->IsMemberReady(Guest->PlayerState));
    TestFalse(TEXT("A ready guest still cannot start travel"), Lobby->CanStartRoom(Guest));
    TestTrue(TEXT("The host can now start both players"), Lobby->CanStartRoom(Host));
    const uint32 ApprovedRevision = Lobby->GetReadinessRevision();
    Guest->ServerSetReady_Implementation(true);
    TestEqual(TEXT("Repeating the same request preserves the approval"), Lobby->GetReadinessRevision(),
              ApprovedRevision);
    Guest->ServerSetReady_Implementation(false);
    TestFalse(TEXT("Cancellation revokes start permission"), Lobby->CanStartRoom(Host));
    Guest->ServerSetReady_Implementation(true);
    TestNotEqual(TEXT("A prior start callback must not consume a new approval"), Lobby->GetReadinessRevision(),
                 ApprovedRevision);

    const uint32 BeforeDeparture = Lobby->GetReadinessRevision();
    Lobby->RemovePlayerState(Guest->PlayerState);
    TestNotEqual(TEXT("A departure invalidates a captured roster"), Lobby->GetReadinessRevision(), BeforeDeparture);
    Guest->ServerSetReady_Implementation(true);
    TestFalse(TEXT("A former member cannot leave an approval behind"), Lobby->IsMemberReady(Guest->PlayerState));
    Lobby->AddPlayerState(Guest->PlayerState);
    TestFalse(TEXT("Rejoining requires a fresh confirmation"), Lobby->CanStartRoom(Host));
    Lobby->bStarting = true;
    Guest->ServerSetReady_Implementation(true);
    TestFalse(TEXT("Travel freezes the ready roster"), Lobby->IsMemberReady(Guest->PlayerState));
    TestFalse(TEXT("The host cannot start twice"), Lobby->CanStartRoom(Host));
    World->DestroyWorld(false);
    return true;
}
#endif
