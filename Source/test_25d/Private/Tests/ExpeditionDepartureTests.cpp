// 调用链：自动化 → 已选角色的房间子系统和地牢生成器 → 待旅行 URL 与权威清单。
#include "Misc/AutomationTest.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Game/MyGameInstance.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/DungeonGenerationProfile.h"
#include "Roguelike/DungeonGenerationRuntime.h"

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionSoloEntryTest, "test_25d.Expedition.Entry.SoloTravel",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 用旧地图的角色选择验证正式入口，避免仅根据当前蓝图的默认地图得出通过结果。
bool FExpeditionSoloEntryTest::RunTest(const FString&)
{
    auto* Instance = NewObject<UMyGameInstance>(GEngine);
    Instance->InitializeStandalone();
    UWorld* World = Instance->GetWorld();
    auto* Rooms = Instance->GetSubsystem<URoomSubsystem>();
    Instance->LoadSlotName = TEXT("ExpeditionEntryFixture");
    Instance->PlayerStartTag = TEXT("Dungeon1PlayerStart1");
    Rooms->ConfigureSelection(TEXT("出征测试"), TSoftObjectPtr<UWorld>(
        FSoftObjectPath(TEXT("/Game/levels/Dungeon.Dungeon"))));
    if (UFunction* Start = Rooms->FindFunction(TEXT("StartSingleExpedition")))
    {
        // 旧地图选项不等于已绑定的角色身份。用全新的 GUID 避免读取真实玩家的远征票据。
        Rooms->ProcessEvent(Start, nullptr);
        TestTrue(TEXT("A missing character identity keeps the player in camp"), Instance->GetWorldContext()->TravelURL.IsEmpty());
        Instance->SelectedCharacterId = FGuid::NewGuid();
        Rooms->ProcessEvent(Start, nullptr);
    }
    const FURL Destination(nullptr, *Instance->GetWorldContext()->TravelURL, TRAVEL_Absolute);
    TestEqual(TEXT("Expedition selects the authored run map"), Destination.Map,
              FString(TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun")));
    TestEqual(TEXT("Generated floor receives the solo roster"),
              FString(Destination.GetOption(TEXT("ExpeditionPlayers="), TEXT(""))), FString(TEXT("1")));
    TestTrue(TEXT("Authority selects a floor seed"), Destination.HasOption(TEXT("ExpeditionSeed=")));
    FGuid ExpeditionId;
    TestTrue(TEXT("New departures carry a persistent expedition identity"),
             FGuid::ParseExact(Destination.GetOption(TEXT("ExpeditionId="), TEXT("")), EGuidFormats::Digits, ExpeditionId) &&
             ExpeditionId.IsValid());
    TestFalse(TEXT("A fresh departure may create the host log"), Destination.HasOption(TEXT("ResumeExpedition")));
    TestEqual(TEXT("Arrival uses the generated entrance"),
              FString(Destination.GetOption(TEXT("ArrivalGroup="), TEXT(""))), FString(TEXT("RG_Entrance")));
    TestEqual(TEXT("Original save checkpoint preserved"), Instance->PlayerStartTag, FName(TEXT("Dungeon1PlayerStart1")));
    Instance->GetWorldContext()->TravelURL.Empty();
    Instance->Shutdown();
    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionGeneratorEntryTest, "test_25d.Expedition.Entry.AuthorityManifest",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 通过真实生成器 BeginPlay 检查参数在清单发布前生效，直接 PIE 沿用作者配置。
bool FExpeditionGeneratorEntryTest::RunTest(const FString&)
{
    const TCHAR* ProfilePath = TEXT("/Game/RoguelikeGeneration/DA_RoguelikeFloor.DA_RoguelikeFloor");
    auto* Profile = LoadObject<UDungeonGenerationProfile>(nullptr, ProfilePath);
    if (!TestNotNull(TEXT("Production floor profile is present"), Profile))
    {
        return false;
    }
    auto Check = [this, Profile](const TCHAR* Options, int32 ExpectedSeed, int32 ExpectedCount, bool bInvalid)
    {
        UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
        World->URL = FURL(nullptr, Options, TRAVEL_Absolute);
        auto* Generator = World->SpawnActor<ADungeonGenerationRuntime>();
        Generator->Seed = 41;
        Generator->ExpectedPlayers = 1;
        Generator->Profile = Profile;
        Generator->DispatchBeginPlay();
        if (bInvalid)
        {
            TestEqual(TEXT("Bad departure rejected before assembly"), Generator->FailureReason,
                      FString(TEXT("InvalidExpeditionDeparture")));
            TestFalse(TEXT("A rejected departure has no generation identity"), Generator->Manifest.GenerationId.IsValid());
        }
        else
        {
            TestTrue(TEXT("Authority built the floor manifest"), Generator->Manifest.GenerationId.IsValid());
            TestEqual(TEXT("Floor used the requested seed"), Generator->Manifest.Layout.Seed, ExpectedSeed);
            TestEqual(TEXT("Ready barrier size matches departure"), Generator->Manifest.ExpectedPlayers, ExpectedCount);
        }
        World->DestroyWorld(false);
    };
    Check(TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun?ExpeditionSeed=1357?ExpeditionPlayers=2"), 1357, 2, false);
    Check(TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun"), 41, 1, false);
    Check(TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun?ExpeditionSeed=123oops?ExpeditionPlayers=2"), 0, 0, true);
    Check(TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun?ExpeditionPlayers=2"), 0, 0, true);
    Check(TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun?ExpeditionSeed=5?ExpeditionPlayers=3"), 0, 0, true);
    return true;
}
#endif
