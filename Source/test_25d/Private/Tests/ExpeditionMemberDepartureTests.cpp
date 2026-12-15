// 自动化：生成器接收两名队员的就绪上报 → 一名队员离开 → 权威 Tick 重新核对仍在场的上报者。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/World.h"
#include "GameFramework/PlayerState.h"
#include "Misc/ScopeExit.h"
#include "Roguelike/DungeonGenerationController.h"
#include "Roguelike/DungeonGenerationProfile.h"
#include "Roguelike/DungeonGenerationRuntime.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionLoadDisconnectTest, "test_25d.Expedition.Entry.LoadDisconnect",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 在装配中的真实生成器上交错上报和离场。即使新控制器复用数字 PlayerId，也须重新确认本次清单。
bool FExpeditionLoadDisconnectTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create isolated world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
    };

    auto* Generator = World->SpawnActor<ADungeonGenerationRuntime>();
    Generator->Profile = LoadObject<UDungeonGenerationProfile>(
        nullptr, TEXT("/Game/RoguelikeGeneration/DA_RoguelikeFloor.DA_RoguelikeFloor"));
    if (!TestNotNull(TEXT("Load floor profile"), Generator->Profile.Get()))
    {
        return false;
    }
    Generator->ExpectedPlayers = 2;
    Generator->DispatchBeginPlay();
    if (!TestTrue(TEXT("Generator started this layout"), Generator->Manifest.GenerationId.IsValid()))
    {
        return false;
    }

    auto AddMember = [World](int32 Id)
    {
        auto* Controller = World->SpawnActor<ADungeonGenerationController>();
        auto* State = World->SpawnActor<APlayerState>();
        State->SetPlayerId(Id);
        Controller->PlayerState = State;
        World->AddController(Controller);
        return Controller;
    };
    auto Report = [Generator](ADungeonGenerationController* Controller)
    {
        Generator->ReportReady(Controller, Generator->Manifest.GenerationId, Generator->Manifest.Digest);
    };

    ADungeonGenerationController* Host = AddMember(1);
    ADungeonGenerationController* Departing = AddMember(2);
    Report(Departing);
    TestEqual(TEXT("Guest initially counted"), Generator->ReadyPlayers, 1);
    World->RemoveController(Departing);
    ADungeonGenerationController* Replacement = AddMember(2);
    Report(Host);
    Generator->Tick(0.1f);
    TestEqual(TEXT("Disconnected guest cannot release the two-player gate"), Generator->ReadyPlayers, 1);
    Report(Departing);
    TestEqual(TEXT("Departed controller cannot submit late ready"), Generator->ReadyPlayers, 1);
    Report(Replacement);
    TestEqual(TEXT("Replacement counts after its own acknowledgment"), Generator->ReadyPlayers, 2);
    // 所有上报已经到齐，但开门 Tick 之前失去一名成员；后续不会再有 RPC 触发复核。
    World->RemoveController(Host);
    Generator->Tick(0.1f);
    TestEqual(TEXT("Gate tick alone withdraws a ready member who left"), Generator->ReadyPlayers, 1);
    return true;
}
#endif
