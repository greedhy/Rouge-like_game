// 验证链：房间事件 → UnLua 候选 → 服务端选择 → 后续金币结算、重复请求及新局隔离。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "Player/MyPlayerState.h"
#include "Player/PlayerKillScore.h"
#include "Roguelike/DungeonAugmentComponent.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "UnLuaModule.h"

namespace
{
    bool OfferContains(const FDungeonAugmentView& Offer, FName Id)
    {
        return Offer.Choices.ContainsByPredicate(
            [Id](const FDungeonAugmentCard& Card)
            {
                return Card.Id == Id;
            });
    }

    // 用稳定局号遍历真实 Lua 候选，测试与可迭代卡池的固定排列解耦。
    FGuid RollCard(UDungeonAugmentComponent& Augments, FName Id)
    {
        for (uint32 Seed = 1; Seed <= 40; ++Seed)
        {
            const FGuid Run(1, 2, 3, Seed);
            Augments.HandleRoomClear(Run, TEXT("A"), 1);
            if (OfferContains(Augments.GetView(), Id))
            {
                return Run;
            }
        }
        return {};
    }
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentChoiceTest, "test_25d.Roguelike.Augments.OfferAndChoice",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 验证待选卡不被覆盖，非法请求无效，选中的收益不会重复作用于同一个房间。
bool FDungeonAugmentChoiceTest::RunTest(const FString&)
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
    auto* Controller = World->SpawnActor<ADungeonRunController>();
    auto* Augments = Controller->FindComponentByClass<UDungeonAugmentComponent>();
    if (!TestNotNull(TEXT("Dungeon controller owns the augment component"), Augments))
    {
        return false;
    }

    const FName CoinId(TEXT("silver_vein"));
    const FGuid Run = RollCard(*Augments, CoinId);
    if (!TestTrue(TEXT("First milestone can roll the coin card"), Run.IsValid()))
    {
        return false;
    }
    auto FirstOffer = Augments->GetView();
    if (!TestEqual(TEXT("First milestone yields three options"), FirstOffer.Choices.Num(), 3))
    {
        return false;
    }
    for (const auto& Card : FirstOffer.Choices)
    {
        if (Card.Id == CoinId)
        {
            TestTrue(TEXT("Silver Vein freezes its common rarity"), Card.Rarity == EDungeonAugmentRarity::Common);
        }
    }
    TestFalse(TEXT("Choices from another run are rejected"),
              Augments->TryChoose(FGuid(5, 6, 7, 8), FirstOffer.OfferSerial, FirstOffer.Choices[0].Id));
    TestFalse(TEXT("Forged option is rejected"),
              Augments->TryChoose(Run, FirstOffer.OfferSerial, TEXT("not_in_offer")));
    Augments->HandleRoomClear(Run, TEXT("B"), 2);
    Augments->HandleRoomClear(Run, TEXT("C"), 3);
    TestEqual(TEXT("Second milestone keeps an outstanding offer"), Augments->GetView().OfferSerial,
              FirstOffer.OfferSerial);

    TestTrue(TEXT("Real candidate can be accepted"), Augments->TryChoose(Run, FirstOffer.OfferSerial, CoinId));
    TestFalse(TEXT("Old offer cannot be replayed"), Augments->TryChoose(Run, FirstOffer.OfferSerial, CoinId));

    const auto SecondOffer = Augments->GetView();
    TestEqual(TEXT("Queued milestone yields three new choices"), SecondOffer.Choices.Num(), 3);
    TestFalse(TEXT("Selected ID is excluded"), OfferContains(SecondOffer, CoinId));
    TestEqual(TEXT("Next room gets the actual coin bonus"), Augments->HandleRoomClear(Run, TEXT("D"), 4), 8);
    TestEqual(TEXT("Repeating the same room cannot grant the bonus"), Augments->HandleRoomClear(Run, TEXT("D"), 4), 0);

    const FGuid NewRun(4, 3, 2, 1);
    Augments->ObserveRun(NewRun);
    TestTrue(TEXT("New run has no owned or pending cards"),
             Augments->GetView().OwnedTitles.IsEmpty() && Augments->GetView().Choices.IsEmpty());
    TestEqual(TEXT("Old coin bonus does not carry"), Augments->HandleRoomClear(NewRun, TEXT("A"), 1), 0);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentCommissionTest, "test_25d.Roguelike.Augments.DirectedCommission",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 走已确认击杀的计分归属和原金币账本，核验每房间去重、单人进度和同房间升级收益。
bool FDungeonAugmentCommissionTest::RunTest(const FString&)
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

    auto AddPlayer = [World](int32 Id)
    {
        auto* Controller = World->SpawnActor<ADungeonRunController>();
        auto* State = World->SpawnActor<AMyPlayerState>();
        Controller->PlayerState = State;
        State->SetOwner(Controller);
        State->SetPlayerId(Id);
        return Controller;
    };
    auto* Player = AddPlayer(1);
    auto* Teammate = AddPlayer(2);
    auto* Augments = Player->FindComponentByClass<UDungeonAugmentComponent>();
    auto* Director = World->SpawnActor<ADungeonRunDirector>();
    const FName CardId(TEXT("directed_commission"));
    const FGuid Run = RollCard(*Augments, CardId);
    if (!TestTrue(TEXT("An ordinary player can roll Directed Commission"), Run.IsValid()))
    {
        return false;
    }
    for (const auto& Card : Augments->GetView().Choices)
    {
        if (Card.Id == CardId)
        {
            TestTrue(TEXT("Directed Commission freezes its rare rarity"), Card.Rarity == EDungeonAugmentRarity::Rare);
        }
    }

    Director->RunId = Run;
    Director->Phase = EDungeonRunPhase::Encounter;
    auto EnterRoom = [Director](FName Id, EDungeonRoomRole Role)
    {
        auto& Room = Director->Rooms.AddDefaulted_GetRef();
        Room.RoomId = Id;
        Room.Role = Role;
        Room.Phase = EDungeonRoomPhase::Active;
        Director->ActiveRoom = Director->Rooms.Num() - 1;
    };
    auto CreditKill = [World](ADungeonRunController* Killer, FName Room, bool bElite)
    {
        PlayerKillScore::Credit(Killer->PlayerState, World, Room, bElite);
    };

    EnterRoom(TEXT("A"), EDungeonRoomRole::Combat);
    CreditKill(Player, TEXT("A"), true);
    TestTrue(TEXT("Player accepts the frozen commission"),
             Augments->TryChoose(Run, Augments->GetView().OfferSerial, CardId));
    TestEqual(TEXT("HUD goal is replicated from the chosen Lua card"), Augments->GetView().Commission.Goal, 2);
    TestEqual(TEXT("Pre-choice kills are not counted"), Augments->GetView().Commission.Progress, 0);
    Teammate->ObserveAugmentRun(Run);
    EnterRoom(TEXT("B"), EDungeonRoomRole::Combat);
    CreditKill(Teammate, TEXT("B"), true);
    CreditKill(Player, TEXT("B"), false);
    CreditKill(Player, TEXT("Elsewhere"), true);
    TestEqual(TEXT("Team, ordinary and out-of-room kills do not count"), Augments->GetView().Commission.Progress, 0);
    CreditKill(Player, TEXT("B"), true);
    CreditKill(Player, TEXT("B"), true);
    TestEqual(TEXT("Two elite kills in the same room advance once"), Augments->GetView().Commission.Progress, 1);
    TestEqual(TEXT("Teammate's HUD contains no owned commission"), Teammate->GetAugmentView().Commission.Goal, 0);

    auto* Economy = NewObject<UDungeonRunEconomy>(Director);
    TestTrue(TEXT("Original ledger accepts the run"), Economy->Initialize(Run));
    const int32 BaseBonus = Player->HandleAugmentRoomClear(Run, TEXT("B"), 2);
    TestEqual(TEXT("First clear pays the base bonus"), BaseBonus, 4);
    TestTrue(TEXT("Base and augment go into one credit"), Economy->CreditClear(1, TEXT("B"), 15 + BaseBonus));
    TestEqual(TEXT("Personal balance includes the base bonus"), Economy->GetBalance(1), 19);

    EnterRoom(TEXT("Boss"), EDungeonRoomRole::Boss);
    CreditKill(Player, TEXT("Boss"), true);
    TestEqual(TEXT("Boss rooms cannot advance the commission"), Augments->GetView().Commission.Progress, 1);
    EnterRoom(TEXT("C"), EDungeonRoomRole::Elite);
    CreditKill(Player, TEXT("C"), true);
    TestEqual(TEXT("Second distinct eligible room completes the HUD view"), Augments->GetView().Commission.Progress, 2);
    const int32 CompletedBonus = Player->HandleAugmentRoomClear(Run, TEXT("C"), 3);
    TestEqual(TEXT("Completion room pays the upgraded bonus"), CompletedBonus, 12);
    TestTrue(TEXT("Completion credit succeeds once"), Economy->CreditClear(1, TEXT("C"), 20 + CompletedBonus));
    TestFalse(TEXT("Ledger rejects duplicate completion credit"),
              Economy->CreditClear(1, TEXT("C"), 20 + CompletedBonus));
    TestEqual(TEXT("Total balance includes both bonuses exactly once"), Economy->GetBalance(1), 51);
    TestEqual(TEXT("Component also rejects the duplicate clear"), Player->HandleAugmentRoomClear(Run, TEXT("C"), 3), 0);
    TestEqual(TEXT("Later clears retain the upgraded bonus"), Player->HandleAugmentRoomClear(Run, TEXT("D"), 4), 12);
    Player->ObserveAugmentRun({});
    TestEqual(TEXT("Run exit clears the HUD goal"), Augments->GetView().Commission.Goal, 0);
    TestEqual(TEXT("Run exit clears the HUD progress"), Augments->GetView().Commission.Progress, 0);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDungeonAugmentRerollTest, "test_25d.Roguelike.Augments.Reroll",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 以真实 Lua 候选和个人金币账本验证原子扣费、候选更替及跨里程碑限次。
bool FDungeonAugmentRerollTest::RunTest(const FString&)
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
    auto* Controller = World->SpawnActor<ADungeonRunController>();
    auto* State = World->SpawnActor<AMyPlayerState>();
    Controller->PlayerState = State;
    State->SetOwner(Controller);
    State->SetPlayerId(1);
    auto* Augments = Controller->FindComponentByClass<UDungeonAugmentComponent>();
    auto* Economy = NewObject<UDungeonRunEconomy>(World);
    const FGuid Run(1, 2, 3, 4);
    Economy->Initialize(Run);
    Augments->HandleRoomClear(Run, TEXT("A"), 1);
    const auto Original = Augments->GetView();
    if (!TestEqual(TEXT("Original offer has three choices"), Original.Choices.Num(), 3))
    {
        return false;
    }
    TestEqual(TEXT("Price is frozen with the offer"), Original.RerollCost, 5);
    Economy->CreditClear(1, TEXT("A"), 4);
    Economy->CreditClear(2, TEXT("A"), 15);
    TestFalse(TEXT("Insufficient funds leave offer intact"), Augments->TryReroll(Run, Original.OfferSerial, *Economy));
    TestEqual(TEXT("Failed reroll leaves the same serial"), Augments->GetView().OfferSerial, Original.OfferSerial);
    TestEqual(TEXT("Failed reroll does not debit the player"), Economy->GetBalance(1), 4);
    Economy->CreditClear(1, TEXT("B"), 11);
    TestFalse(TEXT("Wrong run is rejected"), Augments->TryReroll(FGuid(4, 3, 2, 1), Original.OfferSerial, *Economy));
    TestFalse(TEXT("Wrong serial is rejected"), Augments->TryReroll(Run, Original.OfferSerial + 1, *Economy));
    TestEqual(TEXT("Forged requests cannot debit the player"), Economy->GetBalance(1), 15);
    if (!TestTrue(TEXT("A funded current offer rerolls"), Augments->TryReroll(Run, Original.OfferSerial, *Economy)))
    {
        return false;
    }

    const auto Replacement = Augments->GetView();
    TestEqual(TEXT("Exactly one debit succeeds"), Economy->GetBalance(1), 10);
    TestEqual(TEXT("Other player's account is unaffected"), Economy->GetBalance(2), 15);
    TestEqual(TEXT("Replacement advances one serial"), Replacement.OfferSerial, Original.OfferSerial + 1);
    TestEqual(TEXT("Replacement has three choices"), Replacement.Choices.Num(), 3);
    TestTrue(TEXT("Replacement includes a new card"), Replacement.Choices.ContainsByPredicate(
                                                          [&Original](const FDungeonAugmentCard& Card)
                                                          {
                                                              return !OfferContains(Original, Card.Id);
                                                          }));
    TestTrue(TEXT("Reroll consumes no choice"), Replacement.OwnedTitles.IsEmpty());
    TestFalse(TEXT("Old requests cannot debit again"), Augments->TryReroll(Run, Original.OfferSerial, *Economy));
    TestFalse(TEXT("New serial cannot bypass the once-per-run limit"),
              Augments->TryReroll(Run, Replacement.OfferSerial, *Economy));
    TestFalse(TEXT("Account receipt rejects a second raw debit"), Economy->SpendAugmentReroll(Run, *State, 5));
    TestFalse(TEXT("An old selection request cannot confirm a replacement card"),
              Augments->TryChoose(Run, Original.OfferSerial, Replacement.Choices[0].Id));
    TestTrue(TEXT("A replacement can still be selected"),
             Augments->TryChoose(Run, Replacement.OfferSerial, Replacement.Choices[0].Id));
    Augments->HandleRoomClear(Run, TEXT("B"), 2);
    Augments->HandleRoomClear(Run, TEXT("C"), 3);
    TestEqual(TEXT("Later milestone keeps the used reroll consumed"), Augments->GetView().RerollCost, 0);
    TestEqual(TEXT("The player paid only one fee"), Economy->GetBalance(1), 10);

    const FGuid NextRun(4, 3, 2, 1);
    Economy->Initialize(NextRun);
    Augments->HandleRoomClear(NextRun, TEXT("A"), 1);
    Economy->CreditClear(1, TEXT("A"), 15);
    TestEqual(TEXT("New run offers a fresh reroll"), Augments->GetView().RerollCost, 5);
    TestTrue(TEXT("New ledger accepts a fresh reroll"),
             Augments->TryReroll(NextRun, Augments->GetView().OfferSerial, *Economy));
    return true;
}
#endif
