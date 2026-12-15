// 自动化 → 个人房间事件 → 完成集合、跨局目标与营地消费。真实角色回执另见 ExpeditionSettlementTests。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Roguelike/DungeonGenerationTypes.h"
#include "Roguelike/DungeonRunTypes.h"
#include "Roguelike/ExpeditionQuests.h"
#include "Roguelike/ExpeditionRuneState.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionQuestRoomRules, "test_25d.Expedition.Quests.RoomRules",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同一玩家重进房间和不同楼层复用房号的处理不同。两名玩家独立接取、开箱和记账。
bool FExpeditionQuestRoomRules::RunTest(const FString&)
{
    FExpeditionQuestProgress Host;
    FExpeditionQuestProgress Guest;
    const FName Room(TEXT("R01"));
    Host.RecordClear(1, Room, EDungeonRoomRole::Combat, false);
    Host.RecordClear(1, Room, EDungeonRoomRole::Elite, false);
    TestTrue(TEXT("Outside room has no credit"), Host.Describe().Contains(TEXT("清剿道路 0/2")));
    Host.RecordClear(1, Room, EDungeonRoomRole::Combat, true);
    Host.RecordClear(1, Room, EDungeonRoomRole::Combat, true);
    Host.RecordChest(2, 1);
    Host.RecordChest(0, 0);
    Host.RecordClear(1, TEXT("R09"), EDungeonRoomRole::Boss, true);
    TestEqual(TEXT("Replay, partial chest, empty transaction and unsigned boss"), int32(Host.Mask()), 0);
    Host.RecordClear(2, Room, EDungeonRoomRole::Combat, true);
    Host.RecordClear(2, TEXT("R02"), EDungeonRoomRole::Elite, true);
    Guest.RecordClear(2, TEXT("R02"), EDungeonRoomRole::Elite, true);
    Host.RecordChest(1, 0);
    Host.RecordChest(1, 0);
    TestEqual(TEXT("Two roads plus one chest and one elite"), int32(Host.Mask()), 7);
    TestTrue(TEXT("Offer can be accepted"), Host.Accept(2));
    TestFalse(TEXT("Repeated acceptance refused"), Host.Accept(2));
    Host.RecordClear(1, TEXT("R09"), EDungeonRoomRole::Boss, true);
    TestEqual(TEXT("Wrong floor cannot finish contract"), int32(Host.Mask()), 7);
    Host.RecordClear(2, TEXT("R09"), EDungeonRoomRole::Boss, true);
    Guest.RecordClear(2, TEXT("R09"), EDungeonRoomRole::Boss, true);
    TestTrue(TEXT("Owner has all contracts"), Host.IsValid(2) && Host.Mask() == 15);
    TestFalse(TEXT("Cannot load future progress"), Host.IsValid(1));
    TestEqual(TEXT("Six marks for the entire ledger"), ExpeditionQuests::Reward(Host.Mask()), 6);
    TestEqual(TEXT("Teammate only completed elite"), ExpeditionQuests::Reward(Guest.Mask()), 2);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionQuestCheckpoint, "test_25d.Expedition.Quests.Checkpoint",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同层任务必须有来源房间。换层后复用房号不会撤销先前楼层的已确认进度。
bool FExpeditionQuestCheckpoint::RunTest(const FString&)
{
    FExpeditionQuestProgress Progress;
    TArray<FDungeonRoomProgress> Rooms;
    auto& Road = Rooms.AddDefaulted_GetRef();
    Road.RoomId = TEXT("R01");
    Road.Role = EDungeonRoomRole::Combat;
    Progress.RecordClear(1, TEXT("R01"), EDungeonRoomRole::Combat, true);
    TestFalse(TEXT("Uncleared room refused"), Progress.MatchesCheckpoint(1, Rooms));
    Road.Phase = EDungeonRoomPhase::Cleared;
    TestTrue(TEXT("Confirmed room"), Progress.MatchesCheckpoint(1, Rooms));
    Road.Role = EDungeonRoomRole::Treasure;
    TestFalse(TEXT("Not a combat room"), Progress.MatchesCheckpoint(1, Rooms));
    Road.RoomId = TEXT("R02");
    Road.Role = EDungeonRoomRole::Combat;
    TestFalse(TEXT("Missing room refused"), Progress.MatchesCheckpoint(1, Rooms));
    TestTrue(TEXT("Previous floor still valid"), Progress.MatchesCheckpoint(2, Rooms));
    Progress.RecordClear(2, TEXT("R02"), EDungeonRoomRole::Combat, true);
    Progress.Accept(2);
    Progress.RecordClear(2, TEXT("R09"), EDungeonRoomRole::Boss, true);
    TestFalse(TEXT("No guardian clear for the oath"), Progress.MatchesCheckpoint(2, Rooms));
    auto& Boss = Rooms.AddDefaulted_GetRef();
    Boss.RoomId = TEXT("R09");
    Boss.Role = EDungeonRoomRole::Boss;
    Boss.Phase = EDungeonRoomPhase::Cleared;
    TestTrue(TEXT("Both floors and oath validated"), Progress.MatchesCheckpoint(2, Rooms));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionQuestCareer, "test_25d.Expedition.Quests.CareerAndShop",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 进度按成功局数增加，完成多项只算一局。永久许可只买一次，余额和球都必须能完整提交。
bool FExpeditionQuestCareer::RunTest(const FString&)
{
    FExpeditionQuestAccount Account;
    FText Error;
    int32 Orbs = 0;
    TestTrue(TEXT("Empty receipt accepted"), Account.Credit(0));
    TestFalse(TEXT("Unknown contract refused"), Account.Credit(16));
    TestFalse(TEXT("No negative balance"), Account.Redeem(EExpeditionQuestOffer::Orb, Orbs, Error));
    TestTrue(TEXT("First two runs"), Account.Credit(15) && Account.Credit(1));
    TestTrue(TEXT("First two paid without milestone"), Account.Marks == 7 && Account.SuccessfulRuns == 2);
    TestTrue(TEXT("Third and fourth"), Account.Credit(1) && Account.Credit(1));
    TestTrue(TEXT("One milestone only"), Account.Marks == 12 && Account.SuccessfulRuns == 3);
    TestFalse(TEXT("Bundle locked"), Account.Redeem(EExpeditionQuestOffer::Bundle, Orbs, Error));
    TestTrue(TEXT("Buy permanent permit"), Account.Redeem(EExpeditionQuestOffer::Permit, Orbs, Error));
    TestFalse(TEXT("Second permit refused"), Account.Redeem(EExpeditionQuestOffer::Permit, Orbs, Error));
    TestTrue(TEXT("Bundle and single orb"), Account.Redeem(EExpeditionQuestOffer::Bundle, Orbs, Error) &&
                                                Account.Redeem(EExpeditionQuestOffer::Orb, Orbs, Error));
    TestTrue(TEXT("Spent eight marks"), Account.Marks == 4 && Orbs == 3 && Account.bSupplyPermit);
    Orbs = FExpeditionRuneState::MaxBalance - 1;
    TestFalse(TEXT("Partial delivery refused"), Account.Redeem(EExpeditionQuestOffer::Bundle, Orbs, Error));
    TestFalse(TEXT("Unknown offer refused"), Account.Redeem(static_cast<EExpeditionQuestOffer>(99), Orbs, Error));
    TestTrue(TEXT("No debit on refusal"), Account.Marks == 4 && Orbs == FExpeditionRuneState::MaxBalance - 1);
    return true;
}
#endif
