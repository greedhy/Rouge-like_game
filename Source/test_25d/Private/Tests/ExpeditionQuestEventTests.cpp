// 自动化 → 真实发布种子与候选目标 → 个人接取和归档。进程重启与结算通过双端脚本验证。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Roguelike/DungeonGenerationProfile.h"
#include "Roguelike/DungeonLayoutLibrary.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunTypes.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Roguelike/ExpeditionQuests.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPublishedEventRoutes, "test_25d.Expedition.Quests.EventRoutes",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 用两个正式生成器检查事件选址，且必须能从冻结配置复算，空目录保留旧布局摘要。
bool FPublishedEventRoutes::RunTest(const FString&)
{
    const auto* Guide = GetDefault<UExpeditionGuideSettings>();
    for (int32 Floor : {1, 2})
    {
        FExpeditionFloorContent Content;
        if (!TestTrue(TEXT("Published quest catalogue"), Guide->CaptureFloorContent(Floor, Content)) ||
            !TestEqual(TEXT("Three event definitions"), Content.EventCatalog.Num(), 3))
        {
            return false;
        }
        auto Invalid = Content.EventCatalog;
        Invalid[1] = Invalid[0];
        TestFalse(TEXT("Duplicate rule"), ExpeditionEvents::ValidateCatalog(Invalid));
        Invalid = Content.EventCatalog;
        Invalid[1].Version = 999;
        TestFalse(TEXT("Unknown rule"), ExpeditionEvents::ValidateCatalog(Invalid));
        const auto* Original = Content.GenerationProfile.LoadSynchronous();
        if (!TestNotNull(TEXT("Published generation DA"), Original))
        {
            return false;
        }
        auto* Local = DuplicateObject(Original, GetTransientPackage());
        auto& Settings = Local->FloorSettings;
        Settings.MainRoomsMin = Content.MainRooms;
        Settings.MainRoomsMax = Content.MainRooms;
        Settings.SideRoomsMin = Content.SideRooms;
        Settings.SideRoomsMax = Content.SideRooms;
        Settings.BranchesMin = Content.Branches;
        Settings.BranchesMax = Content.Branches;
        int32 Complete = 0;
        int32 Eligible = 0;
        for (int32 Seed = 1; Seed <= 130; ++Seed)
        {
            FDungeonLayout Layout;
            FString Error;
            if (!TestTrue(TEXT("Build floor"), UDungeonLayoutLibrary::BuildFloor(Local, Seed, Layout, Error)))
            {
                return false;
            }
            const int32 Bounty = Content.FindBountyRoom(Layout);
            if (!TestTrue(TEXT("Published bounty"), Layout.Rooms.IsValidIndex(Bounty)))
            {
                return false;
            }
            const auto Plan = FExpeditionFloorEvent::Build(Layout, Bounty, Content.EventCatalog);
            const auto Old = FExpeditionFloorEvent::Build(Layout, Bounty, {});
            FString Digest;
            Old.AppendDigest(Digest);
            TestTrue(TEXT("Old empty assignment"), Digest.IsEmpty() && Old.RoomId.IsNone());
            TestTrue(TEXT("Frozen placement"),
                     Plan == FExpeditionFloorEvent::Build(Layout, Bounty, Content.EventCatalog));
            const auto* Event = Layout.Rooms.FindByPredicate(
                [&Plan](const auto& R)
                {
                    return R.RoomId == Plan.RoomId;
                });
            if (!TestTrue(TEXT("At least one offer"), !Plan.Offers.IsEmpty()) ||
                !TestTrue(TEXT("Only optional dead ends"), Event && Event->BranchId >= 0 &&
                                                               Event->Role == EDungeonRoomRole::Treasure &&
                                                               Event->BranchId != Layout.Rooms[Bounty].BranchId))
            {
                return false;
            }
            Plan.AppendDigest(Digest);
            FString Changed;
            auto Other = Plan;
            Other.Offers[0].Reward.Marks = Plan.Offers[0].Reward.Marks == 5 ? 4 : 5;
            Other.AppendDigest(Changed);
            TestNotEqual(TEXT("Face value part of layout digest"), Changed, Digest);
            TestEqual(TEXT("Manifest target exists on each route"), Plan.Offers[0].Reward.Id,
                      FName(TEXT("LostManifest")));
            for (const auto& Offer : Plan.Offers)
            {
                TestTrue(TEXT("Event source excluded"), Offer.IsValid() && !Offer.Targets.Contains(Plan.RoomId));
                TestFalse(TEXT("Bounty target protected"), Offer.Targets.Contains(Layout.Rooms[Bounty].RoomId));
            }
            ++Eligible;
            if (Plan.Offers.Num() == 3)
            {
                ++Complete;
                if (Complete <= 3)
                {
                    AddInfo(FString::Printf(TEXT("EventFixture Floor=%d Seed=%d Room=%s"), Floor, Seed,
                                            *Plan.RoomId.ToString()));
                }
            }
        }
        AddInfo(FString::Printf(TEXT("EventCoverage Floor=%d Eligible=%d AllThree=%d"), Floor, Eligible, Complete));
        TestTrue(TEXT("All event types exercised"), Complete > 0);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPersonalEventContracts, "test_25d.Expedition.Quests.PersonalEvents",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 个人目标只认接取后的指定房号，拒绝清完再签、错层顶替及没有个人交付记录的已完成存档。
bool FPersonalEventContracts::RunTest(const FString&)
{
    using ERole = EDungeonRoomRole;
    TArray<FDungeonRoomProgress> Rooms;
    const auto AddRoom = [&Rooms](FName Id, ERole Role)
    {
        auto& R = Rooms.AddDefaulted_GetRef();
        R.RoomId = Id;
        R.Role = Role;
        R.bVisited = true;
        R.Phase = EDungeonRoomPhase::Cleared;
    };
    AddRoom(TEXT("Board"), ERole::Event);
    AddRoom(TEXT("Box"), ERole::Treasure);
    AddRoom(TEXT("Guard"), ERole::Elite);
    AddRoom(TEXT("First"), ERole::Combat);
    AddRoom(TEXT("Second"), ERole::Combat);
    FExpeditionFloorEvent Plan;
    Plan.RoomId = TEXT("Board");
    const auto AddOffer = [&Plan](FName Id, TArray<FName> Targets)
    {
        auto& Offer = Plan.Offers.AddDefaulted_GetRef();
        Offer.Reward.Id = Id;
        Offer.Reward.Version = 1;
        Offer.Reward.Marks = 2;
        Offer.Targets = MoveTemp(Targets);
    };
    AddOffer(TEXT("LostManifest"), {TEXT("Box")});
    AddOffer(TEXT("GuardChallenge"), {TEXT("Guard")});
    AddOffer(TEXT("BrokenPassage"), {TEXT("First"), TEXT("Second")});
    FExpeditionEventProgress A;
    FExpeditionEventProgress B;
    FDungeonEconomyAccount Ledger;
    TestFalse(TEXT("Bad selection"), A.Accept(1, Plan, -1, Rooms, 1));
    TestFalse(TEXT("Already claimed"), A.Accept(1, Plan, 0, Rooms, 0));
    TestFalse(TEXT("Already defeated"), A.Accept(1, Plan, 1, Rooms, 1));
    TestTrue(TEXT("Partially claimed"), A.Accept(1, Plan, 0, Rooms, 1));
    TestFalse(TEXT("Cannot switch on replay"), A.Accept(1, Plan, 1, Rooms, 1));
    A.Record(1, TEXT("Unknown"), ERole::Treasure, true);
    A.Record(2, TEXT("Box"), ERole::Treasure, true);
    A.Record(1, TEXT("Box"), ERole::Elite, true);
    TestTrue(TEXT("Wrong box/floor/role ignored"), A.Reward().IsEmpty());
    A.Record(1, TEXT("Box"), ERole::Treasure, true);
    A.Record(1, TEXT("Box"), ERole::Treasure, true);
    TestEqual(TEXT("One completion"), A.Reward().Marks, 2);
    TestFalse(TEXT("Cannot invent a chest receipt"), A.MatchesCheckpoint(1, Plan, Rooms, Ledger));
    Ledger.Chests.Add(TEXT("Box")).Quantity = 1;
    TestTrue(TEXT("Valid chest receipt"), A.MatchesCheckpoint(1, Plan, Rooms, Ledger));
    auto Corrupt = A;
    Corrupt.Contract.Reward.Marks = 4;
    TestFalse(TEXT("Wrong face value"), Corrupt.MatchesCheckpoint(1, Plan, Rooms, Ledger));
    TestFalse(TEXT("Missing floor handoff"), A.MatchesCheckpoint(2, {}, {}, {}));
    auto Unfinished = A;
    Unfinished.Completed = 0;
    Unfinished.FinalizeFloor(1);
    TestTrue(TEXT("Unfinished contract expires"), Unfinished.bMissed && Unfinished.MatchesCheckpoint(2, {}, {}, {}));
    Unfinished.bMissed = false;
    Unfinished.Completed = 1;
    TestFalse(TEXT("No invented completion after handoff"), Unfinished.MatchesCheckpoint(2, {}, {}, {}));
    A.FinalizeFloor(1);
    TestTrue(TEXT("Retained across floors"), A.MatchesCheckpoint(2, {}, {}, {}));
    A.Contract.Reward.Marks = 4;
    TestFalse(TEXT("Cannot reprice previous floor"), A.MatchesCheckpoint(2, {}, {}, {}));
    Rooms[3].Phase = EDungeonRoomPhase::Hidden;
    TestFalse(TEXT("Second segment already cleared"), B.Accept(1, Plan, 2, Rooms, 0));
    Rooms[4].Phase = EDungeonRoomPhase::Hidden;
    TestTrue(TEXT("Available pair"), B.Accept(1, Plan, 2, Rooms, 0));
    B.Record(1, TEXT("First"), ERole::Combat, true);
    B.Record(1, TEXT("First"), ERole::Combat, true);
    TestEqual(TEXT("Next room after first clear"), B.NextTarget(1), FName(TEXT("Second")));
    auto Missed = B;
    Missed.Record(1, TEXT("Second"), ERole::Combat, false);
    TestTrue(TEXT("Outside room cannot claim"), Missed.bMissed && Missed.Reward().IsEmpty());
    B.Record(1, TEXT("Second"), ERole::Combat, true);
    TestEqual(TEXT("Completed passage"), B.Reward().Marks, 2);
    return true;
}
#endif
