// 自动化 → 独立角色槽与房主日志 → 真实终局导入、票据关闭和确认 → 重读磁盘核对物品与代次。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Engine/Engine.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/CampSupplies.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/LocalCharacterIdentity.h"
#include "Game/MyGameInstance.h"
#include "HAL/FileManager.h"
#include "Game/VerifiedLocalSave.h"
#include "Game/JsonSaveCodec.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionCheckpointAdapter.h"
#include "Roguelike/ExpeditionCheckpointSave.h"
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionQuestEvents.h"

namespace
{
    struct FSettlementTestCharacter
    {
        const FGuid Id = FGuid::NewGuid();
        const FString Slot = TEXT("ExpeditionSettlementQA_") + Id.ToString(EGuidFormats::Digits);
        const FString TicketSlot = TEXT("ExpeditionTicket_") + Id.ToString(EGuidFormats::Digits);

        // 夹具只回收自己创建的随机角色和票据。
        ~FSettlementTestCharacter()
        {
            FVerifiedLocalSave::DeleteGameInSlot(Slot, 0);
            FVerifiedLocalSave::DeleteGameInSlot(TicketSlot, 0);
        }

        // 使用相同名字，回执的归属仍以持久角色 GUID 为准。
        bool Create() const
        {
            auto* Save = NewObject<ULoadScreenSaveGame>();
            Save->CharacterId = Id;
            Save->SaveSlotStatus = Taken;
            Save->PlayerName = TEXT("Expedition QA");
            Save->Profession = EPlayerProfession::Stander;
            return FVerifiedLocalSave::SaveGameToSlot(Save, Slot, 0);
        }

        // 重新走选档读取，测试实例不继承旧 GameInstance 上的内存状态。
        UMyGameInstance* Reopen(FText& Error) const
        {
            const auto* Save = FLocalCharacterIdentity::ResolveForPlay(Slot, 0, Error);
            if (!Save || Save->CharacterId != Id)
            {
                return nullptr;
            }
            auto* Game = NewObject<UMyGameInstance>(GEngine);
            Game->SelectedCharacterId = Id;
            Game->LoadSlotName = Slot;
            Game->LoadSlotIndex = 0;
            return Game;
        }
    };

    // 用目录占住生成的暂存路径。真正的 SaveGame 文件保持可读，写入走正式失败分支。
    class FScopedSaveWriteBlock
    {
    public:
        explicit FScopedSaveWriteBlock(const FString& Slot)
            : BlockedPath(FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Slot + TEXT(".json.pending")))
        {
            IFileManager& Files = IFileManager::Get();
            bCreated = !Files.DirectoryExists(*BlockedPath) && !Files.FileExists(*BlockedPath) &&
                       Files.MakeDirectory(*BlockedPath);
        }

        ~FScopedSaveWriteBlock()
        {
            if (bCreated)
            {
                IFileManager::Get().DeleteDirectory(*BlockedPath);
            }
        }

        FScopedSaveWriteBlock(const FScopedSaveWriteBlock&) = delete;
        FScopedSaveWriteBlock& operator=(const FScopedSaveWriteBlock&) = delete;

        bool IsBlocked() const
        {
            return bCreated;
        }

    private:
        FString BlockedPath;
        bool bCreated = false;
    };

    // 定义来自真实目录，每件测试物品使用可在返还后对照的实例标识。
    FBackpackSnapshotSlot MakeItem(FName Definition)
    {
        FBackpackSnapshotSlot Item;
        Item.ItemDefinitionId = FPrimaryAssetId(FPrimaryAssetType(TEXT("BackpackItem")), Definition);
        Item.ItemInstanceId = FGuid::NewGuid();
        Item.Quantity = 1;
        return Item;
    }

    // 提供一个带入格和一个可返还战利品的空格。
    FBackpackSnapshot MakeBag(FName Brought)
    {
        FBackpackSnapshot Bag;
        Bag.Capacity = 2;
        Bag.Slots.SetNum(Bag.Capacity);
        Bag.Slots[0] = MakeItem(Brought);
        return Bag;
    }

    // 保存接取时冻结的版本和面值，交割与重送都不依赖本机当前的任务配置。
    FExpeditionEventReward ManifestReceipt(int32 Marks)
    {
        FExpeditionEventReward Reward;
        Reward.Id = TEXT("LostManifest");
        Reward.Version = 1;
        Reward.Marks = Marks;
        return Reward;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionSettlementConflictingOutcome,
                                 "test_25d.Expedition.Settlement.ConflictingOutcomePreservesFirst",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 即使败退和撤离返回完全相同的物品，客户端也只能确认房主已交付过的那种结果。
bool FExpeditionSettlementConflictingOutcome::RunTest(const FString&)
{
    const FSettlementTestCharacter Character;
    const FGuid Run = FGuid::NewGuid();
    const FBackpackSnapshot Returned = MakeBag(TEXT("UniqueStormforgedHelm"));
    FText Error;
    if (!TestTrue(TEXT("Create the test role"), Character.Create()))
    {
        return false;
    }
    auto* Game = Character.Reopen(Error);
    if (!TestNotNull(TEXT("Open the test role"), Game) ||
        !TestTrue(TEXT("Reserve the member ticket"),
                  UExpeditionSessionSubsystem::SetTicket(Character.Id, Run, false, false, Error)) ||
        !TestTrue(TEXT("Accept the first terminal decision"),
                  FExpeditionRecovery::ImportDecision(*Game, Run, Character.Id, EExpeditionOutcome::Defeated,
                                                      0, Returned, Error, 0)))
    {
        return false;
    }

    TArray<uint8> First;
    if (!TestTrue(TEXT("Read the first committed profile"), FVerifiedLocalSave::LoadDataFromSlot(First, Character.Slot, 0)))
    {
        return false;
    }
    auto* Saved = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(First));
    auto* SavedReceipt = Saved ? Saved->InventoryExtractionReceipts.Find(Run) : nullptr;
    if (!TestNotNull(TEXT("A terminal receipt was saved alongside inventory"), SavedReceipt))
    {
        return false;
    }
    TestEqual(TEXT("The first outcome survives a fresh read"), SavedReceipt->Outcome, EExpeditionOutcome::Defeated);
    Game = Character.Reopen(Error);
    if (!TestNotNull(TEXT("Reopen the committed role"), Game))
    {
        return false;
    }
    const bool bAcceptedAlternate =
        FExpeditionRecovery::ImportDecision(*Game, Run, Character.Id, EExpeditionOutcome::Extracted,
                                            0, Returned, Error, 0);
    TestFalse(TEXT("Same inventory with a different terminal outcome must not be acknowledged"), bAcceptedAlternate);
    TestFalse(TEXT("Outcome disagreement is reported"), Error.IsEmpty());
    TestTrue(TEXT("Original decision is still replayable"),
             FExpeditionRecovery::ImportDecision(*Game, Run, Character.Id, EExpeditionOutcome::Defeated,
                                                 0, Returned, Error, 0));
    TArray<uint8> After;
    TestTrue(TEXT("Replay leaves the committed bytes unchanged"),
             FVerifiedLocalSave::LoadDataFromSlot(After, Character.Slot, 0) && After == First);

    // 缺少结局字段的历史档采用结构默认值，保留原有确认能力且不会再次提交库存。
    SavedReceipt->Outcome = EExpeditionOutcome::Active;
    if (!TestTrue(TEXT("Save the legacy receipt fixture"), FVerifiedLocalSave::SaveGameToSlot(Saved, Character.Slot, 0)))
    {
        return false;
    }
    TArray<uint8> Legacy;
    TestTrue(TEXT("Read the legacy bytes"), FVerifiedLocalSave::LoadDataFromSlot(Legacy, Character.Slot, 0));
    TestTrue(TEXT("A matching legacy receipt still acknowledges"),
             FExpeditionRecovery::ImportDecision(*Game, Run, Character.Id, EExpeditionOutcome::Defeated,
                                                 0, Returned, Error, 0));
    TestTrue(TEXT("Legacy replay makes no inventory write"),
             FVerifiedLocalSave::LoadDataFromSlot(After, Character.Slot, 0) && After == Legacy);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionSettlementRecovery,
                                 "test_25d.Expedition.Settlement.WriteFailureAndLostAck",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 分别拦截角色库存和票据写入，再从原房主日志重送。两次文件提交之间的中断不能重复发物。
bool FExpeditionSettlementRecovery::RunTest(const FString&)
{
    const FSettlementTestCharacter Host;
    const FSettlementTestCharacter Guest;
    const FGuid Run = FGuid::NewGuid();
    const FString JournalSlot = TEXT("ExpeditionRun_") + Run.ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT
    {
        FVerifiedLocalSave::DeleteGameInSlot(JournalSlot, 0);
    };

    FText Error;
    if (!TestTrue(TEXT("Create independent same-name roles"), Host.Create() && Guest.Create()))
    {
        return false;
    }
    auto* HostGame = Host.Reopen(Error);
    auto* GuestGame = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Select host"), HostGame) || !TestNotNull(TEXT("Select guest"), GuestGame))
    {
        return false;
    }
    auto* HostSession = NewObject<UExpeditionSessionSubsystem>(HostGame);
    const FBackpackSnapshot HostBag = MakeBag(TEXT("UniqueAshenCrown"));
    const FBackpackSnapshot GuestBag = MakeBag(TEXT("UniqueStormforgedHelm"));
    FBackpackSnapshot GuestPayout = GuestBag;
    GuestPayout.Slots[1] = MakeItem(TEXT("UniqueCinderOathBoots"));
    const FGuid Loot = GuestPayout.Slots[1].ItemInstanceId;
    int64 HostGeneration = 0;
    int64 GuestGeneration = 0;
    if (!TestTrue(TEXT("Save the host baseline"),
                  FCharacterInventoryStore::Save(*HostGame, HostBag, 0, HostGeneration, Error)) ||
        !TestTrue(TEXT("Save the guest baseline"),
                  FCharacterInventoryStore::Save(*GuestGame, GuestBag, 0, GuestGeneration, Error)) ||
        !TestTrue(TEXT("Open the two-member host journal"),
                  HostSession->Open(Run, 2, 713, TEXT("Settlement-Test"), Error)) ||
        !TestTrue(TEXT("Admit both identities at their actual generation"),
                  HostSession->Admit(Host.Id, TEXT("Host"), HostGeneration, HostBag, Error, 0, nullptr,
                                     FString::ChrN(64, TEXT('A')), false) &&
                  HostSession->Admit(Guest.Id, TEXT("Guest"), GuestGeneration, GuestBag, Error, 0, nullptr,
                                     FString::ChrN(64, TEXT('B')), false)) ||
        !TestTrue(TEXT("Reserve both members"),
                  UExpeditionSessionSubsystem::SetTicket(Host.Id, Run, true, false, Error) &&
                  UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)))
    {
        return false;
    }
    const TMap<FGuid, FBackpackSnapshot> Results{{Host.Id, HostBag}, {Guest.Id, GuestPayout}};
    FExpeditionDebrief GuestDebrief;
    GuestDebrief.Floor = 2;
    GuestDebrief.bFinalGuardian = true;
    GuestDebrief.QuestMarks = 3;
    const TMap<FGuid, FExpeditionDebrief> Debriefs{{Guest.Id, GuestDebrief}};
    TMap<FGuid, FExpeditionReturnRewards> Rewards;
    Rewards.Add(Host.Id);
    auto& GuestRewards = Rewards.Add(Guest.Id);
    GuestRewards.EventReward = ManifestReceipt(2);
    TestFalse(TEXT("Host cannot award an event on defeat"),
              HostSession->Decide(EExpeditionOutcome::Defeated, Results, Error, nullptr, &Rewards));
    GuestRewards.EventReward = ManifestReceipt(6);
    TestFalse(TEXT("Host cannot commit an invalid event price"),
              HostSession->Decide(EExpeditionOutcome::Extracted, Results, Error, nullptr, &Rewards));
    // 领清指定宝箱可以同时完成基础开箱委托和事件货单，按同一场撤离登记。
    GuestRewards.QuestMask = 2;
    GuestRewards.EventReward = ManifestReceipt(2);
    GuestRewards.Orbs = 2;
    const FPrimaryAssetId DeferredTrophy(FPrimaryAssetType(TEXT("BackpackItem")), FName(TEXT("HealthPotion")));
    GuestRewards.PendingTrophies.Add(DeferredTrophy);
    if (!TestTrue(TEXT("Host saves the full team decision before delivery"),
                  HostSession->Decide(EExpeditionOutcome::Extracted, Results, Error, &Debriefs, &Rewards)))
    {
        return false;
    }
    const auto* ClosedRun = UExpeditionSessionSubsystem::ReadJournal(Run);
    if (!TestNotNull(TEXT("Read back the committed host decision before sending"), ClosedRun))
    {
        return false;
    }
    const auto* Receipt = ClosedRun->Members.FindByPredicate([&Guest](const FExpeditionMemberRecord& Entry)
    {
        return Entry.Character == Guest.Id;
    });
    if (!TestNotNull(TEXT("Host journal recorded the guest payout"), Receipt))
    {
        return false;
    }
    // 使用同一份持久收据模拟局内发送和大厅重送。
    const FExpeditionSettlementExtras Extras = Receipt->BuildSettlementExtras();
    TestTrue(TEXT("Host persisted both quest sources for the guest"),
             Extras.QuestMask == 2 && Extras.EventReward == ManifestReceipt(2));
    const auto Deliver = [&](const UMyGameInstance& Game)
    {
        return FExpeditionRecovery::ImportDecision(Game, Run, Receipt->Character, ClosedRun->Outcome,
                                                   Receipt->InventoryGeneration, Receipt->Returned, Error,
                                                   Extras.ReturnedOrbs, Extras.PendingTrophies, Extras.bFinalGuardian,
                                                   Extras.QuestMask, Extras.EventReward);
    };

    TestFalse(TEXT("Same-name host cannot import the guest reward"), Deliver(*HostGame));
    {
        const FScopedSaveWriteBlock UnwritableInventory(Guest.Slot);
        if (!TestTrue(TEXT("Block only the guest inventory write"), UnwritableInventory.IsBlocked()))
        {
            return false;
        }
        TestFalse(TEXT("Failed inventory write cannot be acknowledged"), Deliver(*GuestGame));
    }
    FBackpackSnapshot ReadBack;
    int64 ReadGeneration = 0;
    if (!TestTrue(TEXT("Read the intact guest baseline"),
                  FCharacterInventoryStore::Load(*GuestGame, ReadBack, ReadGeneration, Error)))
    {
        return false;
    }
    TestEqual(TEXT("Failed write keeps the departure generation"), ReadGeneration, GuestGeneration);
    TestTrue(TEXT("Failed write gives no loot"), ReadBack.Slots.IsValidIndex(1) && ReadBack.Slots[1].IsEmpty());
    {
        const FScopedSaveWriteBlock UnwritableTicket(Guest.TicketSlot);
        if (!TestTrue(TEXT("Block only the guest ticket write"), UnwritableTicket.IsBlocked()))
        {
            return false;
        }
        TestFalse(TEXT("Failed ticket closure cannot be acknowledged"), Deliver(*GuestGame));
    }
    GuestGame = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Reopen guest after the interrupted ticket closure"), GuestGame))
    {
        return false;
    }
    TestFalse(TEXT("Normal inventory access remains reserved until ticket closes"),
              FExpeditionRecovery::IsCharacterFree(Guest.Id, Error));
    TestTrue(TEXT("Resending the original payout completes the interrupted ticket closure"), Deliver(*GuestGame));
    TestTrue(TEXT("Guest can re-enter solo after ticket closure"), FExpeditionRecovery::IsCharacterFree(Guest.Id, Error));
    const auto* ClosedTicket = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    TestTrue(TEXT("Recovered closure preserves final-guardian eligibility"), ClosedTicket && ClosedTicket->CanLeadBounty());
    TestFalse(TEXT("Host has received no ACK yet"), Receipt->bAcknowledged);
    TestTrue(TEXT("Duplicate delivery after a lost ACK is safe"), Deliver(*GuestGame));
    TestTrue(TEXT("Host accepts the delayed ACK"), UExpeditionSessionSubsystem::AcknowledgeAtCamp(Run, Guest.Id, Error));
    TestTrue(TEXT("Host accepts repeated ACKs idempotently"),
             UExpeditionSessionSubsystem::AcknowledgeAtCamp(Run, Guest.Id, Error));
    const auto* Acknowledged = UExpeditionSessionSubsystem::ReadJournal(Run);
    if (!TestNotNull(TEXT("Reload host ACK from the journal"), Acknowledged))
    {
        return false;
    }
    for (const auto& Member : Acknowledged->Members)
    {
        TestEqual(TEXT("Only the guest receipt is acknowledged"), Member.bAcknowledged, Member.Character == Guest.Id);
    }

    int32 ReadOrbs = 0;
    TArray<FPrimaryAssetId> PendingTrophies;
    if (!TestTrue(TEXT("Read the guest reward independently"),
                  FCharacterInventoryStore::Load(*GuestGame, ReadBack, ReadGeneration, Error,
                                                 &ReadOrbs, &PendingTrophies)) ||
        !TestEqual(TEXT("Guest inventory has the saved capacity"), ReadBack.Slots.Num(), GuestPayout.Capacity))
    {
        return false;
    }
    TestEqual(TEXT("The guest inventory committed exactly once"), ReadGeneration, GuestGeneration + 1);
    TestEqual(TEXT("Original guest instance retained"), ReadBack.Slots[0].ItemInstanceId, GuestBag.Slots[0].ItemInstanceId);
    TestEqual(TEXT("Guest loot instance survives replay"), ReadBack.Slots[1].ItemInstanceId, Loot);
    TestEqual(TEXT("Only one copy was received"), ReadBack.Slots[1].Quantity, 1);
    TestEqual(TEXT("Replaying the decision does not multiply returned orbs"), ReadOrbs, 2);
    FExpeditionQuestAccount GuestAccount;
    TestTrue(TEXT("Chest and event paid once with one career advance after restart and ACK loss"),
             FCharacterInventoryStore::ReadQuestShop(*GuestGame, GuestAccount, ReadGeneration, ReadOrbs, Error) &&
                 GuestAccount.Marks == 3 && GuestAccount.SuccessfulRuns == 1);
    TestTrue(TEXT("Full-bag trophy stays available exactly once"),
             PendingTrophies.Num() == 1 && PendingTrophies[0] == DeferredTrophy);
    if (!TestTrue(TEXT("Read the separate host profile"),
                  FCharacterInventoryStore::Load(*HostGame, ReadBack, ReadGeneration, Error)) ||
        !TestEqual(TEXT("Host inventory has the saved capacity"), ReadBack.Slots.Num(), HostBag.Capacity))
    {
        return false;
    }
    TestTrue(TEXT("Guest loot never appears in the host bag"), ReadBack.Slots[1].IsEmpty());
    TestEqual(TEXT("Guest receipt never advances the host profile"), ReadGeneration, HostGeneration);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionSettlementOfflineForfeit,
                                 "test_25d.Expedition.Settlement.OfflineForfeitKeepsProtectedItems",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 客人离线放弃后保留带入装备及剩余药品，关票前的中断也不能转成迟到的撤离成功。
bool FExpeditionSettlementOfflineForfeit::RunTest(const FString&)
{
    const FSettlementTestCharacter Guest;
    const FGuid Run = FGuid::NewGuid();
    FBackpackSnapshot Brought = MakeBag(TEXT("UniqueStormforgedHelm"));
    Brought.Slots[1] = MakeItem(TEXT("HealthPotion"));
    Brought.Slots[1].Quantity = 3;
    FBackpackSnapshot Protected = Brought;
    Protected.Slots[1].Quantity = 1;
    FText Error;
    if (!TestTrue(TEXT("Create an offline guest role"), Guest.Create()))
    {
        return false;
    }
    auto* Game = Guest.Reopen(Error);
    int64 Generation = 0;
    if (!TestNotNull(TEXT("Open the guest role"), Game) ||
        !TestTrue(TEXT("Save the equipped-run baseline"),
                  FCharacterInventoryStore::Save(*Game, Brought, 0, Generation, Error)) ||
        !TestTrue(TEXT("Reserve the guest ticket"),
                  UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)) ||
        !TestTrue(TEXT("Record the latest protected inventory"),
                  UExpeditionSessionSubsystem::SetTicketFallback(Guest.Id, Run, Generation, Protected, Error, 2, 0)))
    {
        return false;
    }
    {
        const FScopedSaveWriteBlock UnwritableTicket(Guest.TicketSlot);
        if (!TestTrue(TEXT("Simulate failure between committing forfeit and closing the ticket"),
                      UnwritableTicket.IsBlocked()))
        {
            return false;
        }
        TestFalse(TEXT("An unclosed ticket cannot report a completed forfeit"),
                  FExpeditionRecovery::ForfeitOffline(*Game, Run, Error));
    }
    Game = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Reopen the interrupted role"), Game))
    {
        return false;
    }
    TestFalse(TEXT("A late extraction cannot reverse an already saved forfeit"),
              FExpeditionRecovery::ImportDecision(*Game, Run, Guest.Id, EExpeditionOutcome::Extracted,
                                                  Generation, Protected, Error, 0));
    TestTrue(TEXT("Retry closes the original forfeit"),
             FExpeditionRecovery::ForfeitOffline(*Game, Run, Error));
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    TestTrue(TEXT("The ticket remains closed as forfeited"), Ticket && Ticket->bClosed && Ticket->bForfeited);
    TestFalse(TEXT("A late payout cannot reopen the closed ticket"),
              FExpeditionRecovery::ImportDecision(*Game, Run, Guest.Id, EExpeditionOutcome::Extracted,
                                                  Generation, Protected, Error, 0));
    FBackpackSnapshot ReadBack;
    int64 ReadGeneration = 0;
    if (!TestTrue(TEXT("Reload the protected inventory"),
                  FCharacterInventoryStore::Load(*Game, ReadBack, ReadGeneration, Error)) ||
        !TestEqual(TEXT("The protected inventory keeps its slots"), ReadBack.Slots.Num(), Brought.Capacity))
    {
        return false;
    }
    TestEqual(TEXT("Forfeit was committed once"), ReadGeneration, Generation + 1);
    TestEqual(TEXT("Brought equipment is restored under its original ID"),
              ReadBack.Slots[0].ItemInstanceId, Brought.Slots[0].ItemInstanceId);
    TestEqual(TEXT("Only the unconsumed potion remains"), ReadBack.Slots[1].Quantity, 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionPersonalRetryTest, "test_25d.Expedition.Autosave.PersonalTicketRetry",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 房主连续提交时，个人票据只补写同角色同一局的最新清单。旧通知、换局和关票都会重新核验。
bool FExpeditionPersonalRetryTest::RunTest(const FString&)
{
    FSettlementTestCharacter Guest;
    FText Error;
    const FGuid Run = FGuid::NewGuid();
    auto* Game = NewObject<UMyGameInstance>(GEngine);
    auto* Session = NewObject<UExpeditionSessionSubsystem>(Game);
    ON_SCOPE_EXIT
    {
        Session->Deinitialize();
    };
    FBackpackSnapshot Items;
    Items.Capacity = 1;
    Items.Slots.SetNum(1);
    if (!TestTrue(TEXT("Reserve personal ticket"),
                  UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)) ||
        !TestTrue(TEXT("Publish initial balance"),
                  Session->ReceivePersonalCheckpoint(Guest.Id, Run, 0, Items, Error, 1, 2)))
    {
        return false;
    }
    {
        const FScopedSaveWriteBlock Block(Guest.TicketSlot);
        if (!TestTrue(TEXT("Block only the personal ticket"), Block.IsBlocked()))
        {
            return false;
        }
        TestFalse(TEXT("Queue first spend"), Session->ReceivePersonalCheckpoint(Guest.Id, Run, 0, Items, Error, 2, 1));
        TestFalse(TEXT("Queue final spend"), Session->ReceivePersonalCheckpoint(Guest.Id, Run, 0, Items, Error, 3, 0));
        TestFalse(TEXT("Ignore delayed spend"),
                  Session->ReceivePersonalCheckpoint(Guest.Id, Run, 0, Items, Error, 2, 1));
        TestFalse(TEXT("Reject different inventory"),
                  Session->ReceivePersonalCheckpoint(Guest.Id, Run, 1, Items, Error, 4, 2));
        Session->FlushPersonalCheckpoints();
        TestTrue(TEXT("Only the latest spend is pending"), Session->PendingPersonalRevision(Guest.Id, Run) == 3);
        TestTrue(TEXT("No cross-character hint"),
                 Session->PendingPersonalRevision(FGuid::NewGuid(), Run) == INDEX_NONE);
        const auto* Before = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
        TestTrue(TEXT("Failed retry did not partially update ticket"),
                 Before && Before->FallbackRevision == 1 && Before->FallbackOrbs == 2);
    }
    Session->FlushPersonalCheckpoints();
    const auto* Saved = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    TestTrue(TEXT("Latest consumption survived retry"),
             Saved && Saved->FallbackRevision == 3 && Saved->FallbackOrbs == 0);
    TestTrue(TEXT("Retry clears pending state"), Session->PendingPersonalRevision(Guest.Id, Run) == INDEX_NONE);
    {
        const FScopedSaveWriteBlock Block(Guest.TicketSlot);
        if (!TestTrue(TEXT("Block another update"), Block.IsBlocked()))
        {
            return false;
        }
        TestFalse(TEXT("Queue later revision"),
                  Session->ReceivePersonalCheckpoint(Guest.Id, Run, 0, Items, Error, 4, 0));
    }
    const FGuid Next = FGuid::NewGuid();
    TestTrue(TEXT("Close ticket before retry"),
             UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, true, Error));
    TestTrue(TEXT("Open a different run"), UExpeditionSessionSubsystem::SetTicket(Guest.Id, Next, false, false, Error));
    Session->FlushPersonalCheckpoints();
    const auto* Current = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    TestTrue(TEXT("Retry cannot contaminate next run"),
             Current && Current->Expedition == Next && Current->FallbackGeneration == INDEX_NONE);
    TestTrue(TEXT("Obsolete work retired"), Session->PendingPersonalRevision(Guest.Id, Run) == INDEX_NONE);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionQuestReceiptTest, "test_25d.Expedition.Quests.ReceiptAndShop",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 用真实磁盘拒写打断角色交割与商店消费，再从独立 GameInstance 复核原始回执不能重复计奖。
bool FExpeditionQuestReceiptTest::RunTest(const FString&)
{
    const FSettlementTestCharacter Guest;
    const FGuid Run = FGuid::NewGuid();
    const FBackpackSnapshot Bag = MakeBag(TEXT("HealthPotion"));
    FText Error;
    if (!TestTrue(TEXT("Create isolated profile"), Guest.Create()))
    {
        return false;
    }
    auto* Game = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Read profile"), Game) ||
        !TestTrue(TEXT("Reserve character"), UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)))
    {
        return false;
    }
    const auto Receive = [&](uint8 Mask, EExpeditionOutcome Outcome = EExpeditionOutcome::Extracted)
    {
        return FExpeditionRecovery::ImportDecision(*Game, Run, Guest.Id, Outcome, 0, Bag, Error, 0, {}, false, Mask);
    };
    FExpeditionQuestAccount Account;
    int64 Generation = 0;
    int32 Orbs = 0;
    const auto CheckBalance = [&](int64 ExpectedGeneration, int64 Marks, int32 Runs, int32 ExpectedOrbs)
    {
        return FCharacterInventoryStore::ReadQuestShop(*Game, Account, Generation, Orbs, Error) &&
               ExpectedGeneration == Generation && Account.Marks == Marks && Account.SuccessfulRuns == Runs &&
               Orbs == ExpectedOrbs;
    };
    TestFalse(TEXT("No marks on defeat"), Receive(15, EExpeditionOutcome::Defeated));
    TestFalse(TEXT("No marks on abandon"), Receive(15, EExpeditionOutcome::Abandoned));
    TestFalse(TEXT("Unknown bit rejected"), Receive(128));
    {
        const FScopedSaveWriteBlock Block(Guest.Slot);
        TestTrue(TEXT("Block character write"), Block.IsBlocked());
        TestFalse(TEXT("Settlement write fails"), Receive(15));
    }
    TestTrue(TEXT("Failed write left old account"), CheckBalance(0, 0, 0, 0));
    {
        const FScopedSaveWriteBlock Block(Guest.TicketSlot);
        TestTrue(TEXT("Block ticket close"), Block.IsBlocked());
        TestFalse(TEXT("No ACK until ticket closes"), Receive(15));
        TestTrue(TEXT("Pending receipt has one payout"), CheckBalance(1, 6, 1, 0));
        TestFalse(TEXT("Pending ticket blocks purchases"),
                  FCharacterInventoryStore::RedeemQuestOffer(*Game, EExpeditionQuestOffer::Orb, 1, Error));
    }
    TestTrue(TEXT("Retry finishes the same ticket"), Receive(15));
    TestFalse(TEXT("Changed mask rejected"), Receive(7));
    {
        const FScopedSaveWriteBlock Block(Guest.Slot);
        TestTrue(TEXT("Block purchase"), Block.IsBlocked());
        TestFalse(TEXT("Shop reports failure"),
                  FCharacterInventoryStore::RedeemQuestOffer(*Game, EExpeditionQuestOffer::Permit, 1, Error));
    }
    TestTrue(TEXT("No permit or cost persisted"), CheckBalance(1, 6, 1, 0) && !Account.bSupplyPermit);
    TestTrue(TEXT("Purchase permit"),
             FCharacterInventoryStore::RedeemQuestOffer(*Game, EExpeditionQuestOffer::Permit, 1, Error));
    TestFalse(TEXT("No stale purchase"),
              FCharacterInventoryStore::RedeemQuestOffer(*Game, EExpeditionQuestOffer::Bundle, 1, Error));
    TestTrue(TEXT("Purchase bundle"),
             FCharacterInventoryStore::RedeemQuestOffer(*Game, EExpeditionQuestOffer::Bundle, 2, Error));
    Game = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Cold read"), Game))
    {
        return false;
    }
    TestTrue(TEXT("Old receipt can still be acknowledged after spending"), Receive(15));
    TestTrue(TEXT("No extra currency, orbs or progress"), CheckBalance(3, 0, 1, 2) && Account.bSupplyPermit);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionEventReceiptTest, "test_25d.Expedition.Quests.EventReceipt",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 单独完成支线也能推动长期任务。成功消费后复读，过期或被篡改的收据不能成为新一次入账。
bool FExpeditionEventReceiptTest::RunTest(const FString&)
{
    const FSettlementTestCharacter Guest;
    const FGuid Run = FGuid::NewGuid();
    const FBackpackSnapshot Bag = MakeBag(TEXT("HealthPotion"));
    FText Error;
    if (!TestTrue(TEXT("Create event profile"), Guest.Create()))
    {
        return false;
    }
    auto* Game = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Read event profile"), Game) ||
        !TestTrue(TEXT("Reserve character"), UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)))
    {
        return false;
    }
    const auto Receive = [&](const FExpeditionEventReward& Event,
                             EExpeditionOutcome Outcome = EExpeditionOutcome::Extracted)
    {
        return FExpeditionRecovery::ImportDecision(*Game, Run, Guest.Id, Outcome, 0, Bag, Error, 0, {}, false, 0, Event);
    };
    const auto Reward = ManifestReceipt(2);
    TestFalse(TEXT("No event credit on defeat"), Receive(Reward, EExpeditionOutcome::Defeated));
    TestFalse(TEXT("No event credit on abandon"), Receive(Reward, EExpeditionOutcome::Abandoned));
    TestFalse(TEXT("Excess payout refused"), Receive(ManifestReceipt(6)));
    auto Invalid = Reward;
    Invalid.Version = 0;
    TestFalse(TEXT("Missing rule version refused"), Receive(Invalid));
    Invalid = Reward;
    Invalid.Id = NAME_None;
    TestFalse(TEXT("Amount without event identity refused"), Receive(Invalid));
    if (!TestTrue(TEXT("Event-only settlement"), Receive(Reward)))
    {
        return false;
    }
    TestTrue(TEXT("Event marks can be spent"),
             FCharacterInventoryStore::RedeemQuestOffer(*Game, EExpeditionQuestOffer::Orb, 1, Error));
    Game = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Reopen event profile"), Game))
    {
        return false;
    }
    TestTrue(TEXT("Exact replay after spending"), Receive(Reward));
    TestFalse(TEXT("Omitted event conflicts with original receipt"), Receive({}));
    TestFalse(TEXT("Repriced event conflicts with original receipt"), Receive(ManifestReceipt(3)));
    FExpeditionQuestAccount Account;
    int64 Generation = 0;
    int32 Orbs = 0;
    TestTrue(TEXT("Exactly one event credit, career tick and purchase"),
             FCharacterInventoryStore::ReadQuestShop(*Game, Account, Generation, Orbs, Error) && Generation == 2 &&
                 Account.Marks == 0 && Account.SuccessfulRuns == 1 && Orbs == 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSupplyVaultTest, "test_25d.Expedition.Supplies.Inventory",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 真实角色档往返验证拆堆、代次、写盘失败、跨容器重复身份以及远征预留。
bool FSupplyVaultTest::RunTest(const FString&)
{
    const FSettlementTestCharacter User;
    FText Error;
    if (!TestTrue(TEXT("Create character"), User.Create()))
    {
        return false;
    }
    auto* Game = User.Reopen(Error);
    FCampSuppliesView View;
    if (!TestNotNull(TEXT("Open slot"), Game) ||
        !TestTrue(TEXT("New slot preserves spawn inventory"), CampSupplies::Read(*Game, View, Error) &&
                                                                  View.Generation == 0 &&
                                                                  !View.ReadOnlyReason.IsEmpty() && View.Bag.IsEmpty()))
    {
        return false;
    }
    auto Bag = MakeBag(TEXT("HealthPotion"));
    Bag.Slots[0].Quantity = 3;
    const FGuid Origin = Bag.Slots[0].ItemInstanceId;
    int64 Revision = 0;
    if (!TestTrue(TEXT("Supply fixture"), FCharacterInventoryStore::Save(*Game, Bag, 0, Revision, Error) &&
                                              CampSupplies::Read(*Game, View, Error) && View.Bag.Num() == 1))
    {
        return false;
    }
    auto Wrong = View;
    Wrong.Character = FGuid::NewGuid();
    TestFalse(TEXT("Wrong selected slot"), CampSupplies::Move(*Game, Wrong, false, Origin, 1, Error));
    TestFalse(TEXT("Underflow"), CampSupplies::Move(*Game, View, false, Origin, -1, Error));
    TestFalse(TEXT("Overdraw"), CampSupplies::Move(*Game, View, false, Origin, 4, Error));
    {
        const FScopedSaveWriteBlock Block(User.Slot);
        TestTrue(TEXT("Reject disk commit"), Block.IsBlocked());
        TestFalse(TEXT("No partial move"), CampSupplies::Move(*Game, View, false, Origin, 1, Error));
    }
    TestTrue(TEXT("Partial deposit"), CampSupplies::Move(*Game, View, false, Origin, 1, Error));
    TestFalse(TEXT("Reject old preview"), CampSupplies::Move(*Game, View, false, Origin, 1, Error));
    Game = User.Reopen(Error);
    if (!Game || !TestTrue(TEXT("Separate stacks"),
                           CampSupplies::Read(*Game, View, Error) && View.Bag.Num() == 1 && View.Vault.Num() == 1))
    {
        return false;
    }
    const auto Split = View.Vault[0].Instance;
    TestTrue(TEXT("New identity for split"), Split.IsValid() && Split != Origin && View.Bag[0].Instance == Origin &&
                                                 View.Bag[0].Quantity == 2 && View.Vault[0].Quantity == 1);
    TestTrue(TEXT("Only carried bag exported"), FCharacterInventoryStore::Load(*Game, Bag, Revision, Error) &&
                                                    Bag.Slots[0].Quantity == 2 && Bag.Slots[1].IsEmpty());
    Bag.Slots[1] = MakeItem(TEXT("HealthPotion"));
    Bag.Slots[1].ItemInstanceId = Split;
    TestFalse(TEXT("Reject duplicate from external inventory save"),
              FCharacterInventoryStore::Save(*Game, Bag, Revision, Revision, Error));
    TestTrue(TEXT("Merge into original"), CampSupplies::Move(*Game, View, true, Split, 1, Error));
    if (!TestTrue(TEXT("Merged quantities"), CampSupplies::Read(*Game, View, Error) && View.Vault.IsEmpty() &&
                                                 View.Bag.Num() == 1 && View.Bag[0].Quantity == 3 &&
                                                 View.Bag[0].Instance == Origin))
    {
        return false;
    }
    TestTrue(TEXT("Move whole stack"), CampSupplies::Move(*Game, View, false, Origin, 3, Error));
    TestTrue(TEXT("Preserve identity"), CampSupplies::Read(*Game, View, Error) && View.Bag.IsEmpty() &&
                                            View.Vault.Num() == 1 && View.Vault[0].Instance == Origin);
    TestTrue(TEXT("Reserve for departure"),
             UExpeditionSessionSubsystem::SetTicket(User.Id, FGuid::NewGuid(), false, false, Error));
    TestFalse(TEXT("No storage during a run"), CampSupplies::Move(*Game, View, true, Origin, 1, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSupplyResidentTest, "test_25d.Expedition.Supplies.Residents",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 按两种职业分别救援、购买、冷读。交付和扣款共用一次角色槽写入，锻造图样与样品学习去重。
bool FSupplyResidentTest::RunTest(const FString&)
{
    for (auto Profession : {EPlayerProfession::Mage, EPlayerProfession::Stander})
    {
        const FSettlementTestCharacter User;
        const FString CampSlot = TEXT("ExpeditionCamp_") + User.Id.ToString(EGuidFormats::Digits);
        ON_SCOPE_EXIT
        {
            FVerifiedLocalSave::DeleteGameInSlot(CampSlot, 0);
        };
        auto* Profile = NewObject<ULoadScreenSaveGame>();
        Profile->CharacterId = User.Id;
        Profile->SaveSlotStatus = Taken;
        Profile->Profession = Profession;
        Profile->QuestAccount.Marks = 30;
        Profile->Inventory = MakeBag(TEXT("HealthPotion"));
        Profile->InventoryGeneration = 1;
        FText Error;
        if (!TestTrue(TEXT("Create funded character"), FVerifiedLocalSave::SaveGameToSlot(Profile, User.Slot, 0)))
        {
            return false;
        }
        auto* Game = User.Reopen(Error);
        FCampSuppliesView View;
        if (!Game || !TestTrue(TEXT("Shop opens"), CampSupplies::Read(*Game, View, Error) && View.Offers.Num() == 4))
        {
            return false;
        }
        const auto Buy = [&](FName Id)
        {
            return CampSupplies::Buy(*Game, View, Id, Error);
        };
        TestFalse(TEXT("Cartographer required"), Buy(TEXT("BranchChart")));
        TestFalse(TEXT("Smith required"), Buy(TEXT("ForgeKit")));
        TestFalse(TEXT("Tutor required"), Buy(TEXT("TutorKit")));
        TestTrue(TEXT("Rescue residents"),
                 ExpeditionCamp::RecordCartographerRescue(*Game, 37, Error, FGuid::NewGuid()) &&
                     ExpeditionCamp::RecordRescue(*Game, TEXT("Smith"), FGuid::NewGuid(), Error) &&
                     ExpeditionCamp::RecordRescue(*Game, TEXT("RuneTutor"), FGuid::NewGuid(), Error));
        TestTrue(TEXT("Refresh"), CampSupplies::Read(*Game, View, Error));
        {
            const FScopedSaveWriteBlock Block(User.Slot);
            TestTrue(TEXT("Block supplies"), Block.IsBlocked());
            TestFalse(TEXT("Interrupted purchase"), Buy(TEXT("ForgeKit")));
        }
        TestTrue(TEXT("Buy materials"), Buy(TEXT("ForgeKit")));
        TestFalse(TEXT("Prevent double purchase"), Buy(TEXT("ForgeKit")));
        if (!TestTrue(TEXT("Two distinct samples"), CampSupplies::Read(*Game, View, Error) && View.Marks == 28 &&
                                                        View.Vault.Num() == 2 &&
                                                        View.Vault[0].Instance != View.Vault[1].Instance))
        {
            return false;
        }
        const auto Item = View.Vault[0].Instance;
        TestTrue(TEXT("Withdraw sample"), CampSupplies::Move(*Game, View, true, Item, 1, Error));
        if (!TestTrue(TEXT("Full bag"),
                      CampSupplies::Read(*Game, View, Error) && View.BagFree == 0 && View.Vault.Num() == 1))
        {
            return false;
        }
        TestFalse(TEXT("No room for other sample"),
                  CampSupplies::Move(*Game, View, true, View.Vault.Last().Instance, 1, Error));
        TestTrue(TEXT("Buy profession pattern"), Buy(TEXT("ClassPattern")));
        TestTrue(TEXT("Refresh"), CampSupplies::Read(*Game, View, Error));
        TestFalse(TEXT("No duplicate pattern"), Buy(TEXT("ClassPattern")));
        TestTrue(TEXT("Permanent branch chart"), Buy(TEXT("BranchChart")));
        TestTrue(TEXT("Refresh"), CampSupplies::Read(*Game, View, Error));
        TestFalse(TEXT("No duplicate chart"), Buy(TEXT("BranchChart")));
        TestTrue(TEXT("Tutor kit"), Buy(TEXT("TutorKit")));
        Game = User.Reopen(Error);
        int32 Seed = 0;
        TestTrue(TEXT("Chart does not replace original"), Game && CampSupplies::HasBranchChart(*Game) &&
                                                              ExpeditionCamp::FindChart(*Game, Seed, Error) &&
                                                              Seed == 37);
        TestTrue(TEXT("Cold balance"), Game && CampSupplies::Read(*Game, View, Error) && View.Marks == 19 &&
                                           View.Orbs == 1 && View.Vault.Num() == 2 && View.Vault.Last().Quantity == 2);
        auto* Saved = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(User.Slot, 0));
        const bool bMage = Profession == EPlayerProfession::Mage;
        if (!TestTrue(TEXT("Personalized goods"), Saved && Saved->CampVault.Num() == 2 &&
                                                      Saved->CampVault.Last().ItemDefinitionId.PrimaryAssetName ==
                                                          (bMage ? TEXT("ManaPotion") : TEXT("HealthPotion")) &&
                                                      Saved->QuestAccount.ForgePattern.PrimaryAssetName ==
                                                          (bMage ? TEXT("NoviceScholarRobe") : TEXT("NoviceIronMail"))))
        {
            return false;
        }
        while (Saved->CampVault.Num() < CampSupplies::VaultCapacity - 1)
        {
            Saved->CampVault.Add(MakeItem(TEXT("HealthPotion")));
        }
        TestTrue(TEXT("Near full vault"), FVerifiedLocalSave::SaveGameToSlot(Saved, User.Slot, 0) &&
                                              CampSupplies::Read(*Game, View, Error) && View.VaultFree == 1);
        TestFalse(TEXT("Cannot partially receive kit"), Buy(TEXT("ForgeKit")));
        TestTrue(TEXT("No charge and no partial delivery"),
                 CampSupplies::Read(*Game, View, Error) && View.Marks == 19 && View.VaultFree == 1);
        // 还原一份尚未购图的角色用于模拟另一个进程在玩家预览后完成了免费登记。
        const auto Learned = Saved->QuestAccount.ForgePattern;
        Saved->QuestAccount.ForgePattern = {};
        Saved->QuestAccount.bBranchChart = false;
        ++Saved->InventoryGeneration;
        if (!TestTrue(TEXT("Before free registration"),
                      FVerifiedLocalSave::SaveGameToSlot(Saved, User.Slot, 0) && CampSupplies::Read(*Game, View, Error)))
        {
            return false;
        }
        TestTrue(TEXT("Learn after preview"), ExpeditionCamp::UpdateResidentServices(
                                                  *Game,
                                                  [&](UExpeditionCampSave& Record, FText&)
                                                  {
                                                      Record.SmithPatterns.AddUnique(Learned);
                                                      Record.CartographerLayoutSeed = CampSupplies::BranchSeed;
                                                      return true;
                                                  },
                                                  Error));
        TestFalse(TEXT("No charge after free registration"), Buy(TEXT("ClassPattern")));
        TestFalse(TEXT("No charge for an identical chart obtained in LAN"), Buy(TEXT("BranchChart")));
        TestTrue(TEXT("No redundant purchase"), CampSupplies::Read(*Game, View, Error) && View.Marks == 19 &&
                                                    View.Generation == Saved->InventoryGeneration);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionGuestCheckpointCold,
                                 "test_25d.Expedition.GuestResync.ColdRestartAndForfeit",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 票据持续拒写至进程结束。重开后主动联系原房主，确认离线放弃按核对后的新清单扣减。
bool FExpeditionGuestCheckpointCold::RunTest(const FString&)
{
    FSettlementTestCharacter Guest;
    FText Error;
    const FGuid Run = FGuid::NewGuid();
    auto* Game = Guest.Create() ? Guest.Reopen(Error) : nullptr;
    if (!TestNotNull(TEXT("Independent guest"), Game))
    {
        return false;
    }
    FBackpackSnapshot Bag = MakeBag(TEXT("UniqueStormforgedHelm"));
    Bag.Slots[1] = MakeItem(TEXT("HealthPotion"));
    Bag.Slots[1].Quantity = 3;
    int64 Generation = 0;
    if (!TestTrue(TEXT("Save original gear and potions"),
                  FCharacterInventoryStore::Save(*Game, Bag, 0, Generation, Error)) ||
        !TestTrue(TEXT("Open ticket"), UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)) ||
        !TestTrue(TEXT("Initial personal record"),
                  UExpeditionSessionSubsystem::SetTicketFallback(Guest.Id, Run, Generation, Bag, Error, 2, 0)))
    {
        return false;
    }
    FExpeditionPersonalCheckpoint Latest;
    Latest.Generation = Generation;
    Latest.Revision = 4;
    Latest.ProtectedOrbs = 0;
    Latest.Snapshot = Bag;
    Latest.Snapshot.Slots[1].Quantity = 1;
    {
        const FScopedSaveWriteBlock Block(Guest.TicketSlot);
        auto* Previous = NewObject<UExpeditionSessionSubsystem>(Game);
        TestTrue(TEXT("Block ticket through shutdown"), Block.IsBlocked());
        TestFalse(TEXT("Queue rejected write"),
                  Previous->ReceivePersonalCheckpoint(Guest.Id, Run, Generation, Latest.Snapshot, Error,
                                                      Latest.Revision, Latest.ProtectedOrbs));
        Previous->Deinitialize();
    }

    Game = Guest.Reopen(Error);
    if (!TestNotNull(TEXT("Cold character"), Game))
    {
        return false;
    }
    auto* Session = NewObject<UExpeditionSessionSubsystem>(Game);
    ON_SCOPE_EXIT
    {
        Session->Deinitialize();
    };
    const auto* Old = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    if (!TestTrue(TEXT("Only older revision survived shutdown"), Old && Old->FallbackRevision == 2) ||
        !TestTrue(TEXT("Accept verified active personal checkpoint"),
                  Session->ReconcileGuestCheckpoint(Guest.Id, Run, Latest, Error)))
    {
        return false;
    }
    const auto* Updated = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    TestTrue(TEXT("Stored only the updated ticket"), Updated && !Updated->bClosed && Updated->FallbackRevision == 4 &&
                                                         Updated->FallbackInventory.Slots[1].Quantity == 1);
    const auto* Profile = FCharacterInventoryStore::ReadVerifiedProfile(*Game, Error);
    TestTrue(TEXT("No payout during query"), Profile && Profile->InventoryGeneration == Generation &&
                                                 Profile->InventoryExtractionReceipts.IsEmpty() &&
                                                 Profile->Inventory.Slots[1].Quantity == 3);
    TestTrue(TEXT("Identical replay accepted"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Latest, Error));
    auto Wrong = Latest;
    Wrong.Snapshot.Slots[1].Quantity = 2;
    TestFalse(TEXT("Same revision different payload"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Wrong, Error));
    Wrong.Revision = 3;
    TestFalse(TEXT("Old host revision"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Wrong, Error));
    Wrong.Revision = 5;
    Wrong.Snapshot.Slots[0].ItemInstanceId = FGuid::NewGuid();
    TestFalse(TEXT("No substituted gear"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Wrong, Error));
    Wrong.Snapshot.Slots[0].Clear();
    TestFalse(TEXT("Gear cannot be consumed"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Wrong, Error));
    Wrong.Snapshot = Bag;
    Wrong.Snapshot.Slots[1].Quantity = 4;
    TestFalse(TEXT("Cannot exceed the departure stack"),
              Session->ReconcileGuestCheckpoint(Guest.Id, Run, Wrong, Error));
    {
        const FScopedSaveWriteBlock Block(Guest.TicketSlot);
        TestTrue(TEXT("Simulate loss between import and closure"), Block.IsBlocked());
        TestFalse(TEXT("Forfeit succeeded but ticket still open"),
                  FExpeditionRecovery::ForfeitOffline(*Game, Run, Error));
    }
    TestFalse(TEXT("Late active reply cannot touch a paid profile"),
              Session->ReconcileGuestCheckpoint(Guest.Id, Run, Latest, Error));
    TestTrue(TEXT("Complete only closure"), FExpeditionRecovery::FinishRecordedGuest(*Game, Run, Error));
    TestFalse(TEXT("Cannot reopen a closed ticket"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Latest, Error));
    const auto* Final = FCharacterInventoryStore::ReadVerifiedProfile(*Game, Error);
    return TestTrue(TEXT("Spent two potions exactly once and preserved the original item"),
                    Final && Final->InventoryGeneration == Generation + 1 &&
                        Final->InventoryExtractionReceipts.Num() == 1 && Final->Inventory.Slots[1].Quantity == 1 &&
                        Final->Inventory.Slots[0].ItemInstanceId == Bag.Slots[0].ItemInstanceId);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionGuestCheckpointReplay, "test_25d.Expedition.GuestResync.OwnershipAndRetry",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 第零代角色由服务器初始化空背包。新连接上的角色、局号、出发代次和余额都要与本机一致。
bool FExpeditionGuestCheckpointReplay::RunTest(const FString&)
{
    FSettlementTestCharacter Guest;
    FText Error;
    const FGuid Run = FGuid::NewGuid();
    auto* Game = Guest.Create() ? Guest.Reopen(Error) : nullptr;
    if (!TestNotNull(TEXT("Fresh guest"), Game) ||
        !TestTrue(TEXT("Open before first checkpoint"),
                  UExpeditionSessionSubsystem::SetTicket(Guest.Id, Run, false, false, Error)))
    {
        return false;
    }
    auto* Session = NewObject<UExpeditionSessionSubsystem>(Game);
    ON_SCOPE_EXIT
    {
        Session->Deinitialize();
    };
    FExpeditionPersonalCheckpoint Point;
    Point.Generation = 0;
    Point.Revision = 2;
    Point.ProtectedOrbs = 0;
    Point.Snapshot.Capacity = 16;
    Point.Snapshot.Slots.SetNum(16);
    TestFalse(TEXT("Wrong role"), Session->ReconcileGuestCheckpoint(FGuid::NewGuid(), Run, Point, Error));
    TestFalse(TEXT("Wrong run"), Session->ReconcileGuestCheckpoint(Guest.Id, FGuid::NewGuid(), Point, Error));
    Point.Generation = 1;
    TestFalse(TEXT("No generation change before first projection"),
              Session->ReconcileGuestCheckpoint(Guest.Id, Run, Point, Error));
    Point.Generation = 0;
    Point.ProtectedOrbs = 1;
    TestFalse(TEXT("Cannot import newly earned orbs"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Point, Error));
    Point.ProtectedOrbs = 0;
    Point.Snapshot.Slots[0] = MakeItem(TEXT("HealthPotion"));
    TestFalse(TEXT("No personal loot in a first bag"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Point, Error));
    Point.Snapshot.Slots[0].Clear();
    {
        const FScopedSaveWriteBlock Block(Guest.TicketSlot);
        TestTrue(TEXT("Block lobby refresh"), Block.IsBlocked());
        TestFalse(TEXT("No false success"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Point, Error));
        TestFalse(TEXT("Same revision is still pending"),
                  Session->ReconcileGuestCheckpoint(Guest.Id, Run, Point, Error));
        Point.Revision = 1;
        TestFalse(TEXT("Stale query while waiting"), Session->ReconcileGuestCheckpoint(Guest.Id, Run, Point, Error));
        TestEqual(TEXT("Refresh queued"), Session->PendingPersonalRevision(Guest.Id, Run), int64(2));
    }
    Session->FlushPersonalCheckpoints();
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Guest.Id, Error);
    return TestTrue(TEXT("Retry applies the starter bag"), Ticket && Ticket->FallbackGeneration == 0 &&
                                                               Ticket->FallbackRevision == 2 &&
                                                               Ticket->FallbackInventory.Capacity == 16);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionGuestCheckpointHost, "test_25d.Expedition.GuestResync.HostProjection",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 将两名成员按不同顺序写入日志和安全点。只认可对应 GUID 的消耗，换层途中继续取来源层已提交版本。
bool FExpeditionGuestCheckpointHost::RunTest(const FString&)
{
    auto* Journal = NewObject<UExpeditionJournal>();
    Journal->PartySize = 2;
    Journal->Expedition = FGuid::NewGuid();
    auto* State = NewObject<UExpeditionCheckpointSave>();
    State->Expedition = Journal->Expedition;
    State->Format = 1;
    State->Phase = EDungeonRunPhase::Exploring;
    auto& Point = Journal->Floor;
    State->Floor = Point.Number;
    State->SafeRoom = Point.SafeRoom = TEXT("R01");
    auto& Room = State->Rooms.AddDefaulted_GetRef();
    Room.RoomId = Point.SafeRoom;
    Room.Phase = EDungeonRoomPhase::Cleared;
    FText Error;
    for (int32 Index = 0; Index < 2; ++Index)
    {
        auto& Member = Journal->Members.AddDefaulted_GetRef();
        Member.Character = FGuid::NewGuid();
        Member.BroughtOrbs = 1;
        Member.InventoryGeneration = 3 + Index;
        Member.Brought = MakeBag(TEXT("HealthPotion"));
        Member.Brought.Slots[0].Quantity = 3;
        auto& Saved = State->Members.AddDefaulted_GetRef();
        Saved.Character = Member.Character;
        Saved.Health = 100.f;
        Saved.Runes.BroughtOrbs = 1;
        Saved.Runes.SpentBroughtOrbs = Index;
        Saved.Runes.SpentOrbs = Index;
        Saved.Consumptions.Add(Member.Brought.Slots[0].ItemDefinitionId, 1 + Index);
        auto* Progress = NewObject<ULoadScreenSaveGame>();
        Progress->CharacterId = Member.Character;
        if (!TestTrue(TEXT("Encode player progress"), FJsonSaveCodec::Encode(*Progress, Saved.Progress, Error)))
        {
            return false;
        }
        auto Remaining = Member.Brought;
        Remaining.Slots[0].Quantity = 2 - Index;
        Point.AbandonReturns.Add(Member.Character, Remaining);
        Point.AbandonOrbBalances.Add(Member.Character, 1 - Index);
    }
    State->Members.Swap(0, 1);
    FExpeditionPersonalCheckpoint Out;
    const FGuid Guest = Journal->Members[1].Character;
    TestFalse(TEXT("No committed checkpoint"),
              ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, Guest, Out, Error));
    Point.Revision = 9;
    Journal->DestinationFloor = 2;
    if (!TestTrue(TEXT("Save shared state"), FJsonSaveCodec::Encode(*State, Point.RuntimeState, Error)) ||
        !TestTrue(TEXT("Valid safe room"), ExpeditionCheckpoint::CheckSavedPoint(*Journal, Point)) ||
        !TestTrue(TEXT("Extract one guest"), ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, Guest, Out, Error)))
    {
        return false;
    }
    TestTrue(TEXT("Guest data only"),
             Out.Generation == 4 && Out.Revision == 9 && Out.ProtectedOrbs == 0 &&
                 Out.Snapshot.Slots[0].Quantity == 1 &&
                 Out.Snapshot.Slots[0].ItemInstanceId == Journal->Members[1].Brought.Slots[0].ItemInstanceId);
    Point.AbandonOrbBalances[Guest] = 1;
    TestFalse(TEXT("Detect a stale orb balance"),
              ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, Guest, Out, Error));
    Point.AbandonOrbBalances[Guest] = 0;
    Point.AbandonReturns[Guest].Slots[1] = MakeItem(TEXT("HealthPotion"));
    TestFalse(TEXT("No run loot on forfeit"),
              ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, Guest, Out, Error));
    Point.AbandonReturns[Guest].Slots[1].Clear();
    // 独立游戏的 JSON 会把空字面量读成文化无关文本。最后一瓶扣空后与默认构造的空槽等价。
    auto& LastStack = Point.AbandonReturns[Guest].Slots[0];
    State->Members[0].Consumptions[LastStack.ItemDefinitionId] = 3;
    LastStack.Clear();
    LastStack.RollData.RarityName = FText::AsCultureInvariant(FString());
    TestTrue(TEXT("Encode full consumption"), FJsonSaveCodec::Encode(*State, Point.RuntimeState, Error));
    TestTrue(TEXT("Empty literal survives last potion"),
             ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, Guest, Out, Error));
    Journal->Outcome = EExpeditionOutcome::Extracted;
    TestFalse(TEXT("Final record uses the receipt path"),
              ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, Guest, Out, Error));
    return TestTrue(TEXT("No stale output after refusal"), Out.Snapshot.Slots.IsEmpty());
}
#endif
