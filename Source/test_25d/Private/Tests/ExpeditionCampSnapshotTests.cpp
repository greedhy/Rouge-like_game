// 调用链：Automation → 随机离线营地角色 → 真实快照创建与只读核验 → 比对角色、票据、快照及上一版原文。
// 故障仅注入本用例独占的 QA 槽。测试不调用正式选角、世界旅行或存档导入。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS

#include "Engine/Engine.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Roguelike/ExpeditionCampSnapshot.h"
#include "Roguelike/ExpeditionCampSnapshotInternal.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Roguelike/ExpeditionRecordFiles.h"
#include "Roguelike/ExpeditionSession.h"

namespace CampSnapshotTests
{
    /** 角色、票据、密钥和快照全部按同一个随机身份隔离。测试不依赖本机玩家已有的档案。 */
    struct FCase
    {
        const FGuid Character = FGuid::NewGuid();
        const FGuid Run = FGuid::NewGuid();
        const FString Id = Character.ToString(EGuidFormats::Digits);
        const FString Profile = TEXT("CampSnapshotQA_") + Id;
        const FString Camp = TEXT("ExpeditionCamp_") + Id;
        const FString Ticket = ExpeditionRecordFiles::TicketSlot(Character);
        const FString Key = TEXT("ExpeditionCharacterKey_") + Id;
        const FString Snapshot = TEXT("CampSnapshot_") + Id;
        const TArray<FString> Slots = {Profile, Camp, Ticket, Key, Snapshot};
        bool bOwnsSlots = false;

        // 只有整套隔离路径均为空时才允许创建和清理，任何提前失败都不能删除其他角色的记录。
        UMyGameInstance* CreateProfile()
        {
            for (const FString& Slot : Slots)
            {
                if (FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
                {
                    return nullptr;
                }
            }
            bOwnsSlots = true;
            auto* Save = NewObject<ULoadScreenSaveGame>();
            Save->SaveSlotStatus = Taken;
            Save->CharacterId = Character;
            Save->SlotName = Profile;
            Save->PlayerName = TEXT("快照核验");
            Save->Profession = EPlayerProfession::Mage;
            if (!FVerifiedLocalSave::SaveGameToSlot(Save, Profile, 0))
            {
                return nullptr;
            }
            auto* Game = NewObject<UMyGameInstance>(GEngine);
            Game->SelectedCharacterId = Character;
            Game->LoadSlotName = Profile;
            Game->LoadSlotIndex = 0;
            return Game;
        }

        // 借助正式删除入口清除本场产生的主档、暂存、备份和二进制凭据。
        ~FCase()
        {
            if (bOwnsSlots)
            {
                for (const FString& Slot : Slots)
                {
                    FVerifiedLocalSave::DeleteGameInSlot(Slot, 0);
                }
            }
        }

        // 快照主档始终重新从磁盘解码，不保留上一轮核验的对象。
        UExpeditionCampSnapshotSave* ReadSnapshot() const
        {
            return Cast<UExpeditionCampSnapshotSave>(FVerifiedLocalSave::LoadGameFromSlot(Snapshot, 0));
        }

        // 比较原始字节，避免遗漏内容相近但已被重新编码的写入。
        static bool Unchanged(const FString& Slot, const TArray<uint8>& Expected)
        {
            TArray<uint8> Actual;
            return FVerifiedLocalSave::LoadDataFromSlot(Actual, Slot, 0) && Actual == Expected;
        }
    };

    /** 最小可用角色背包。代次由正式入账或保存逻辑推进。 */
    FBackpackSnapshot EmptyBag()
    {
        FBackpackSnapshot Bag;
        Bag.Capacity = 1;
        Bag.Slots.SetNum(Bag.Capacity);
        return Bag;
    }
} // namespace CampSnapshotTests

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampSnapshotProfileTest, "test_25d.Expedition.CampSnapshot.NewProfileAndCamp",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 新建角色尚无居民、远征和凭据也应可快照。同角色营地增加时要识别过期，换成他人营地必须拒绝。
bool FCampSnapshotProfileTest::RunTest(const FString&)
{
    CampSnapshotTests::FCase Case;
    auto* Game = Case.CreateProfile();
    FText Message;
    TArray<uint8> Profile;
    TArray<uint8> First;
    if (!TestNotNull(TEXT("Isolated character"), Game) ||
        !TestTrue(TEXT("Read original profile"), FVerifiedLocalSave::LoadDataFromSlot(Profile, Case.Profile, 0)))
    {
        return false;
    }
    TestFalse(TEXT("No snapshot to verify"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestFalse(TEXT("Verify did not create a snapshot"), FVerifiedLocalSave::DoesSaveGameExist(Case.Snapshot, 0));
    if (!TestTrue(TEXT("Create without a campaign"), FExpeditionCampSnapshot::Create(*Game, Message)) ||
        !TestTrue(TEXT("Capture first publish"), FVerifiedLocalSave::LoadDataFromSlot(First, Case.Snapshot, 0)))
    {
        return false;
    }
    const auto* Saved = Case.ReadSnapshot();
    TestTrue(TEXT("Manifest holds the exact original profile"),
             Saved && Saved->Character == Case.Character && Saved->Receipts.IsEmpty() &&
                 Saved->Files.ContainsByPredicate(
                     [&Profile](const FCampSnapshotFile& Row)
                     {
                         return Row.bPresent && Row.Bytes == Profile && Row.Size == Profile.Num() &&
                                !Row.Digest.IsEmpty();
                     }));
    TestTrue(TEXT("Verify first publish"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestTrue(TEXT("Repeat the same request"), FExpeditionCampSnapshot::Create(*Game, Message));
    TestTrue(TEXT("Identical snapshot bytes"), Case.Unchanged(Case.Snapshot, First));
    const FString Backup = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Case.Snapshot + TEXT(".json.bak"));
    TestFalse(TEXT("No needless rotation"), IFileManager::Get().FileExists(*Backup));
    for (const FString* Slot : {&Case.Camp, &Case.Ticket, &Case.Key})
    {
        TestFalse(TEXT("No new dependency fabricated"), FVerifiedLocalSave::DoesSaveGameExist(*Slot, 0));
    }

    if (!TestTrue(TEXT("Rescue cartographer"),
                  ExpeditionCamp::RecordCartographerRescue(*Game, 1551627514, Message, Case.Run)))
    {
        return false;
    }
    TestFalse(TEXT("New resident made snapshot stale"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestTrue(TEXT("Read-only inspection kept the prior snapshot"), Case.Unchanged(Case.Snapshot, First));
    TArray<uint8> Updated;
    TArray<uint8> Previous;
    if (!TestTrue(TEXT("Refresh after rescue"), FExpeditionCampSnapshot::Create(*Game, Message)) ||
        !TestTrue(TEXT("New camp is current"), FExpeditionCampSnapshot::Verify(*Game, Message)) ||
        !TestTrue(TEXT("Updated snapshot"),
                  FVerifiedLocalSave::LoadDataFromSlot(Updated, Case.Snapshot, 0) && Updated != First) ||
        !TestTrue(TEXT("Backup holds first publish"),
                  FVerifiedLocalSave::LoadJsonBackup(Case.Snapshot, 0, Previous, Message) && Previous == First))
    {
        return false;
    }
    auto* Foreign = NewObject<UExpeditionCampSave>();
    Foreign->CharacterId = FGuid::NewGuid();
    Foreign->CartographerLayoutSeed = 1551627514;
    if (!TestTrue(TEXT("Inject mismatched owner"), FVerifiedLocalSave::SaveGameToSlot(Foreign, Case.Camp, 0)))
    {
        return false;
    }
    TestFalse(TEXT("Do not trust a foreign camp"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestFalse(TEXT("Do not publish a mixed set"), FExpeditionCampSnapshot::Create(*Game, Message));
    TestTrue(TEXT("Keep the last matching snapshot"), Case.Unchanged(Case.Snapshot, Updated));
    TestTrue(TEXT("All actions preserved original character"), Case.Unchanged(Case.Profile, Profile));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampSnapshotManifestTest, "test_25d.Expedition.CampSnapshot.ManifestIntegrity",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 用合法外层 JSON 携带次序错误或字节摘要错误的清单，防止只检查外层能否反序列化。
bool FCampSnapshotManifestTest::RunTest(const FString&)
{
    CampSnapshotTests::FCase Case;
    auto* Game = Case.CreateProfile();
    FText Message;
    TArray<uint8> Profile;
    if (!TestNotNull(TEXT("Isolated character"), Game) ||
        !TestTrue(TEXT("Read original profile"), FVerifiedLocalSave::LoadDataFromSlot(Profile, Case.Profile, 0)) ||
        !TestTrue(TEXT("Publish valid manifest"), FExpeditionCampSnapshot::Create(*Game, Message)))
    {
        return false;
    }
    auto* Saved = Case.ReadSnapshot();
    if (!TestTrue(TEXT("Manifest includes absent dependencies"), Saved && Saved->Files.Num() >= 2))
    {
        return false;
    }
    // 即使上一份备份完全可用，只读核验也不能回退或修补主文件。
    Saved->Files.Swap(0, 1);
    TArray<uint8> Reordered;
    if (!TestTrue(TEXT("Inject reordered manifest"), FVerifiedLocalSave::SaveGameToSlot(Saved, Case.Snapshot, 0)) ||
        !TestTrue(TEXT("Read reordered bytes"), FVerifiedLocalSave::LoadDataFromSlot(Reordered, Case.Snapshot, 0)))
    {
        return false;
    }
    TestFalse(TEXT("Reject reordered manifest"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestTrue(TEXT("No automatic rollback"), Case.Unchanged(Case.Snapshot, Reordered));
    Saved->Files.Swap(0, 1);
    auto* Row = Saved->Files.FindByPredicate(
        [](const FCampSnapshotFile& File)
        {
            return File.bPresent && !File.Digest.IsEmpty();
        });
    if (!TestNotNull(TEXT("Published digest"), Row))
    {
        return false;
    }
    Row->Digest[0] = Row->Digest[0] == TEXT('0') ? TEXT('1') : TEXT('0');
    if (!TestTrue(TEXT("Inject mismatched digest"), FVerifiedLocalSave::SaveGameToSlot(Saved, Case.Snapshot, 0)))
    {
        return false;
    }
    TestFalse(TEXT("Reject altered digest"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestTrue(TEXT("No changes to live character"), Case.Unchanged(Case.Profile, Profile));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampSnapshotReceiptTest, "test_25d.Expedition.CampSnapshot.PendingAndClosedReceipt",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 模拟客人已经入账、但关票尚未成功的间隙。只允许在个人结算完成后更新快照。
bool FCampSnapshotReceiptTest::RunTest(const FString&)
{
    CampSnapshotTests::FCase Case;
    auto* Game = Case.CreateProfile();
    const FBackpackSnapshot Bag = CampSnapshotTests::EmptyBag();
    FText Message;
    FString Proof;
    TArray<uint8> First;
    if (!TestNotNull(TEXT("Isolated character"), Game) ||
        !TestTrue(TEXT("Create before departure"), FExpeditionCampSnapshot::Create(*Game, Message)) ||
        !TestTrue(TEXT("Read baseline snapshot"), FVerifiedLocalSave::LoadDataFromSlot(First, Case.Snapshot, 0)) ||
        !TestTrue(TEXT("Establish guest credential"),
                  ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, Proof, Message)) ||
        !TestTrue(TEXT("Open guest ticket"),
                  UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, false, false, Message)) ||
        !TestTrue(TEXT("Protect carried inventory"),
                  UExpeditionSessionSubsystem::SetTicketFallback(Case.Character, Case.Run, 0, Bag, Message, 1, 0)))
    {
        return false;
    }
    TestFalse(TEXT("Active run blocks snapshot"), FExpeditionCampSnapshot::Create(*Game, Message));
    TArray<uint8> Profile;
    TArray<uint8> Ticket;
    if (!TestTrue(TEXT("Commit guest extraction"),
                  FCharacterInventoryStore::ApplyExpeditionDecision(*Game, Case.Run, EExpeditionOutcome::Extracted, Bag,
                                                                    0, Message, false, 1)) ||
        !TestTrue(TEXT("Read paid profile"), FVerifiedLocalSave::LoadDataFromSlot(Profile, Case.Profile, 0)) ||
        !TestTrue(TEXT("Read unclosed ticket"), FVerifiedLocalSave::LoadDataFromSlot(Ticket, Case.Ticket, 0)))
    {
        return false;
    }
    TestFalse(TEXT("Receipt does not imply closure"), FExpeditionCampSnapshot::Create(*Game, Message));
    TestFalse(TEXT("Unclosed receipt cannot match an old snapshot"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestTrue(TEXT("No implicit close or second payout"), Case.Unchanged(Case.Profile, Profile) &&
                                                             Case.Unchanged(Case.Ticket, Ticket) &&
                                                             Case.Unchanged(Case.Snapshot, First));
    if (!TestTrue(TEXT("Close guest ticket"),
                  UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, false, true, Message)) ||
        !TestTrue(TEXT("Publish settled guest"), FExpeditionCampSnapshot::Create(*Game, Message)))
    {
        return false;
    }
    const auto* Saved = Case.ReadSnapshot();
    TestTrue(TEXT("Index only that guest's completed run"),
             Saved && Saved->InventoryGeneration == 1 && Saved->Receipts.Num() == 1 && Saved->Receipts[0] == Case.Run);
    TestTrue(TEXT("Verify without original host's journal"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestTrue(TEXT("Preserve the original guest payment"), Case.Unchanged(Case.Profile, Profile));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampSnapshotRevisionTest,
                                 "test_25d.Expedition.CampSnapshot.GenerationAndWriteFailure",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 快照拒写不会回滚已提交的真实背包。随后把测试角色退回旧代次，验证旧角色不能覆盖较新快照。
bool FCampSnapshotRevisionTest::RunTest(const FString&)
{
    CampSnapshotTests::FCase Case;
    auto* Game = Case.CreateProfile();
    FText Message;
    TArray<uint8> Original;
    TArray<uint8> Current;
    TArray<uint8> First;
    int64 Generation = 0;
    if (!TestNotNull(TEXT("Isolated character"), Game) ||
        !TestTrue(TEXT("Read baseline profile"), FVerifiedLocalSave::LoadDataFromSlot(Original, Case.Profile, 0)) ||
        !TestTrue(TEXT("Create baseline snapshot"), FExpeditionCampSnapshot::Create(*Game, Message)) ||
        !TestTrue(TEXT("Read baseline snapshot"), FVerifiedLocalSave::LoadDataFromSlot(First, Case.Snapshot, 0)) ||
        !TestTrue(TEXT("Advance inventory"),
                  FCharacterInventoryStore::Save(*Game, CampSnapshotTests::EmptyBag(), 0, Generation, Message) &&
                      Generation == 1) ||
        !TestTrue(TEXT("Read updated profile"), FVerifiedLocalSave::LoadDataFromSlot(Current, Case.Profile, 0)))
    {
        return false;
    }
    {
        const FString Pending = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Case.Snapshot + TEXT(".json.pending"));
        IFileManager& Files = IFileManager::Get();
        if (!TestTrue(TEXT("Block only the QA snapshot"),
                      !Files.DirectoryExists(*Pending) && Files.MakeDirectory(*Pending, false)))
        {
            return false;
        }
        ON_SCOPE_EXIT
        {
            Files.DeleteDirectory(*Pending, false, false);
        };
        TestFalse(TEXT("Reject blocked update"), FExpeditionCampSnapshot::Create(*Game, Message));
        TestTrue(TEXT("Both committed files survive refusal"),
                 Case.Unchanged(Case.Profile, Current) && Case.Unchanged(Case.Snapshot, First));
    }
    TArray<uint8> Second;
    if (!TestTrue(TEXT("Publish after unblocking"), FExpeditionCampSnapshot::Create(*Game, Message)) ||
        !TestTrue(TEXT("Read newer snapshot"),
                  FVerifiedLocalSave::LoadDataFromSlot(Second, Case.Snapshot, 0) && Second != First) ||
        !TestTrue(TEXT("Simulate rollback of only the QA profile"),
                  FVerifiedLocalSave::WriteJson(Case.Profile, 0, Original, &Current, Message)))
    {
        return false;
    }
    TestFalse(TEXT("Detect newer snapshot"), FExpeditionCampSnapshot::Verify(*Game, Message));
    TestFalse(TEXT("Refuse downgrade"), FExpeditionCampSnapshot::Create(*Game, Message));
    TestTrue(TEXT("Preserve newer snapshot and do not restore it automatically"),
             Case.Unchanged(Case.Snapshot, Second) && Case.Unchanged(Case.Profile, Original));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampSnapshotHistoryTest, "test_25d.Expedition.CampSnapshot.ResidentHistory",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 即使角色、库存代次和文件格式都相同，也不能用缺失锻造图样或变更救援来源的营地覆盖快照。
bool FCampSnapshotHistoryTest::RunTest(const FString&)
{
    CampSnapshotTests::FCase Case;
    auto* Game = Case.CreateProfile();
    auto* Town = NewObject<UExpeditionCampSave>();
    Town->CharacterId = Case.Character;
    Town->CartographerLayoutSeed = 1551627514;
    Town->RescueOrigins.Add(TEXT("Cartographer"), Case.Run);
    Town->RescueOrigins.Add(TEXT("Smith"), FGuid::NewGuid());
    const FPrimaryAssetId Pattern(TEXT("BackpackItem"), TEXT("TestPattern"));
    Town->SmithPatterns.Add(Pattern);
    FText Message;
    TArray<uint8> Expected;
    if (!TestNotNull(TEXT("Isolated character"), Game) ||
        !TestTrue(TEXT("Seed camp services"), FVerifiedLocalSave::SaveGameToSlot(Town, Case.Camp, 0)) ||
        !TestTrue(TEXT("Publish resident history"), FExpeditionCampSnapshot::Create(*Game, Message)) ||
        !TestTrue(TEXT("Read history"), FVerifiedLocalSave::LoadDataFromSlot(Expected, Case.Snapshot, 0)))
    {
        return false;
    }
    Town->SmithPatterns.Reset();
    TestTrue(TEXT("Simulate lost pattern"), FVerifiedLocalSave::SaveGameToSlot(Town, Case.Camp, 0));
    TestFalse(TEXT("Preserve learned pattern"), FExpeditionCampSnapshot::Create(*Game, Message));
    Town->SmithPatterns.Add(Pattern);
    Town->RescueOrigins.Add(TEXT("Smith"), FGuid::NewGuid());
    TestTrue(TEXT("Change rescue source"), FVerifiedLocalSave::SaveGameToSlot(Town, Case.Camp, 0));
    TestFalse(TEXT("Reject other rescue"), FExpeditionCampSnapshot::Create(*Game, Message));
    TestTrue(TEXT("Original history is intact"), Case.Unchanged(Case.Snapshot, Expected));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampSnapshotLegacyClaimTest, "test_25d.Expedition.CampSnapshot.LegacyClaim",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 正式认领后只备份冻结的归属账本。删除原始背包不影响核对，账本换人必须拒绝。
bool FCampSnapshotLegacyClaimTest::RunTest(const FString&)
{
    CampSnapshotTests::FCase Case;
    auto* Game = Case.CreateProfile();
    const FString PlayerId = Case.Id.Left(20);
    const FString Source = FServerLocalBackpackPersistenceProvider::MakeSaveSlotName(PlayerId);
    const FString Ledger = FCharacterInventoryStore::LegacyClaimSlotName(PlayerId);
    if (!TestNotNull(TEXT("Isolated character"), Game) ||
        !TestFalse(TEXT("Isolated source"), FVerifiedLocalSave::DoesSaveGameExist(Source, 0)) ||
        !TestFalse(TEXT("Isolated claim"), FVerifiedLocalSave::DoesSaveGameExist(Ledger, 0)))
    {
        return false;
    }
    ON_SCOPE_EXIT
    {
        FVerifiedLocalSave::DeleteGameInSlot(Source, 0);
        FVerifiedLocalSave::DeleteGameInSlot(Ledger, 0);
    };
    FServerLocalBackpackPersistenceProvider Provider;
    FBackpackSnapshot Bag = CampSnapshotTests::EmptyBag();
    Bag.Slots[0].ItemDefinitionId = FPrimaryAssetId(TEXT("BackpackItem"), TEXT("HealthPotion"));
    Bag.Slots[0].ItemInstanceId = FGuid::NewGuid();
    Bag.Slots[0].Quantity = 1;
    TArray<uint8> Frozen;
    FText Message;
    if (!TestTrue(TEXT("Seed old bag"), Provider.Save(PlayerId, Bag)) ||
        !TestTrue(TEXT("Claim old bag"), FCharacterInventoryStore::ClaimLegacy(*Game, PlayerId, Message)) ||
        !TestTrue(TEXT("Read actual claim"), FVerifiedLocalSave::LoadDataFromSlot(Frozen, Ledger, 0)) ||
        !TestTrue(TEXT("Capture after claim"), FExpeditionCampSnapshot::Create(*Game, Message)))
    {
        return false;
    }
    const auto* Snapshot = Case.ReadSnapshot();
    TestTrue(TEXT("Exact ledger captured"), Snapshot && !Snapshot->Files.IsEmpty() &&
                                                Snapshot->Files.Last().Role == TEXT("LegacyClaim") &&
                                                Snapshot->Files.Last().Bytes == Frozen);
    TestTrue(TEXT("Remove QA source"), FVerifiedLocalSave::DeleteGameInSlot(Source, 0));
    TestTrue(TEXT("Claim stands without original file"), FExpeditionCampSnapshot::Verify(*Game, Message));
    auto* Foreign = Cast<UCharacterLegacyInventoryClaim>(FVerifiedLocalSave::LoadGameFromSlot(Ledger, 0));
    if (!TestNotNull(TEXT("Decode claim"), Foreign))
    {
        return false;
    }
    Foreign->CharacterId = FGuid::NewGuid();
    TestTrue(TEXT("Inject foreign claim"), FVerifiedLocalSave::SaveGameToSlot(Foreign, Ledger, 0));
    TestFalse(TEXT("Reject foreign claim"), FExpeditionCampSnapshot::Create(*Game, Message));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampPreflightForward, "test_25d.Expedition.CampPreflight.ForwardOnly",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 真实存档退回较早代次以模拟换机。预检可识别更完整的快照，但反向不能覆盖已经提交的库存。
bool FCampPreflightForward::RunTest(const FString&)
{
    using namespace CampSnapshotTests;
    FCase Current;
    FCase Right;
    FCase Left;
    auto* Game = Current.CreateProfile();
    const TArray<FString> Profiles = {Left.Profile, Current.Profile, Right.Profile};
    FText Error;
    TArray<uint8> Original;
    TArray<uint8> Advanced;
    TArray<uint8> Snapshot;
    int64 Generation = 0;
    if (!TestNotNull(TEXT("Middle profile"), Game))
    {
        return false;
    }
    Game->LoadSlotIndex = 1;
    if (!TestTrue(TEXT("Original bytes"), FVerifiedLocalSave::LoadDataFromSlot(Original, Current.Profile, 0)) ||
        !TestTrue(TEXT("Create initial candidate"), FExpeditionCampSnapshot::Create(*Game, Error)) ||
        !TestTrue(TEXT("Same data"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error)) ||
        !TestTrue(TEXT("Advance live inventory"),
                  FCharacterInventoryStore::Save(*Game, EmptyBag(), 0, Generation, Error)))
    {
        return false;
    }
    TestFalse(TEXT("No rollback"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    if (!TestTrue(TEXT("Capture the new generation"), FExpeditionCampSnapshot::Create(*Game, Error)) ||
        !TestTrue(TEXT("Read current snapshot"), FVerifiedLocalSave::LoadDataFromSlot(Snapshot, Current.Snapshot, 0)) ||
        !TestTrue(TEXT("Read new generation"), FVerifiedLocalSave::LoadDataFromSlot(Advanced, Current.Profile, 0)) ||
        !TestTrue(TEXT("Restore only the isolated original"),
                  FVerifiedLocalSave::WriteJson(Current.Profile, 0, Original, &Advanced, Error)))
    {
        return false;
    }
    TestFalse(TEXT("Candidate is not identical"), FExpeditionCampSnapshot::Verify(*Game, Error));
    TestTrue(TEXT("Allow a compatible forward check"),
             ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    TArray<uint8> Backup;
    TestTrue(TEXT("Inspecting never applies the candidate or rotates the backup"),
             Current.Unchanged(Current.Profile, Original) && Current.Unchanged(Current.Snapshot, Snapshot) &&
                 FVerifiedLocalSave::LoadJsonBackup(Current.Profile, 0, Backup, Error) && Backup == Advanced);
    Game->LoadSlotIndex = 2;
    TestFalse(TEXT("Selected slot changed"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampPreflightOwners, "test_25d.Expedition.CampPreflight.OtherSlots",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 不能只看所选槽。第三个槽可能持有同一实例，第二个槽也可能是同一角色拷贝。
bool FCampPreflightOwners::RunTest(const FString&)
{
    using namespace CampSnapshotTests;
    FCase Current;
    FCase Middle;
    FCase Last;
    auto* Game = Current.CreateProfile();
    const TArray<FString> Profiles = {Current.Profile, Middle.Profile, Last.Profile};
    FText Error;
    auto Bag = EmptyBag();
    auto& Item = Bag.Slots[0];
    Item.ItemDefinitionId = FPrimaryAssetId(TEXT("BackpackItem"), TEXT("HealthPotion"));
    Item.ItemInstanceId = FGuid::NewGuid();
    Item.Quantity = 1;
    int64 Generation = 0;
    if (!TestNotNull(TEXT("Selected owner"), Game) || !TestNotNull(TEXT("Second owner"), Middle.CreateProfile()) ||
        !TestNotNull(TEXT("Third owner"), Last.CreateProfile()) ||
        !TestTrue(TEXT("Own one item"), FCharacterInventoryStore::Save(*Game, Bag, 0, Generation, Error)) ||
        !TestTrue(TEXT("Freeze owner"), FExpeditionCampSnapshot::Create(*Game, Error)))
    {
        return false;
    }
    TestTrue(TEXT("Three independent owners"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    auto* Other = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Last.Profile, 0));
    if (!TestNotNull(TEXT("Read third slot"), Other))
    {
        return false;
    }
    Other->InventoryGeneration = 1;
    Other->Inventory = EmptyBag();
    Other->CampVault.Add(Item);
    TestTrue(TEXT("Third slot is internally valid"), FCharacterInventoryStore::CheckSavedProfile(*Other, Error));
    TestTrue(TEXT("Seed vault conflict"), FVerifiedLocalSave::SaveGameToSlot(Other, Last.Profile, 0));
    TestFalse(TEXT("Reject another vault's instance"),
              ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    Other->CampVault[0].ItemInstanceId = FGuid::NewGuid();
    TestTrue(TEXT("Replace with unrelated instance"), FVerifiedLocalSave::SaveGameToSlot(Other, Last.Profile, 0));
    TestTrue(TEXT("Unrelated vault is allowed"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    Other->CharacterId = Current.Character;
    TestTrue(TEXT("Copy selected identity"), FVerifiedLocalSave::SaveGameToSlot(Other, Middle.Profile, 0));
    TestFalse(TEXT("Reject duplicate GUID"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampPreflightPendingLedger, "test_25d.Expedition.CampPreflight.IndependentClaim",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 旧背包先登记独立账本，再改角色。只保留第一步时，角色与自己的快照完全相同，也不能放行。
bool FCampPreflightPendingLedger::RunTest(const FString&)
{
    using namespace CampSnapshotTests;
    FCase Current;
    FCase Other;
    FCase Vacant;
    auto* Game = Current.CreateProfile();
    const TArray<FString> Profiles = {Current.Profile, Other.Profile, Vacant.Profile};
    const FString Id = Current.Id.Left(20);
    const FString Source = FServerLocalBackpackPersistenceProvider::MakeSaveSlotName(Id);
    const FString Ledger = FCharacterInventoryStore::LegacyClaimSlotName(Id);
    TArray<uint8> Original;
    TArray<uint8> Claimed;
    FText Error;
    if (!TestNotNull(TEXT("Original owner"), Game) ||
        !TestFalse(TEXT("No old source"), FVerifiedLocalSave::DoesSaveGameExist(Source, 0)) ||
        !TestFalse(TEXT("No original reservation"), FVerifiedLocalSave::DoesSaveGameExist(Ledger, 0)))
    {
        return false;
    }
    ON_SCOPE_EXIT
    {
        FVerifiedLocalSave::DeleteGameInSlot(Source, 0);
        FVerifiedLocalSave::DeleteGameInSlot(Ledger, 0);
    };
    auto Bag = EmptyBag();
    Bag.Slots[0].ItemDefinitionId = FPrimaryAssetId(TEXT("BackpackItem"), TEXT("HealthPotion"));
    Bag.Slots[0].ItemInstanceId = FGuid::NewGuid();
    Bag.Slots[0].Quantity = 1;
    FServerLocalBackpackPersistenceProvider Provider;
    if (!TestTrue(TEXT("Read original profile"), FVerifiedLocalSave::LoadDataFromSlot(Original, Current.Profile, 0)) ||
        !TestTrue(TEXT("Freeze before claim"), FExpeditionCampSnapshot::Create(*Game, Error)) ||
        !TestTrue(TEXT("Real legacy bag"), Provider.Save(Id, Bag)) ||
        !TestTrue(TEXT("Real legacy claim"), FCharacterInventoryStore::ClaimLegacy(*Game, Id, Error)) ||
        !TestTrue(TEXT("Claimed profile"), FVerifiedLocalSave::LoadDataFromSlot(Claimed, Current.Profile, 0)) ||
        !TestTrue(TEXT("Replay interrupted claim"),
                  FVerifiedLocalSave::WriteJson(Current.Profile, 0, Original, &Claimed, Error)))
    {
        return false;
    }
    TestTrue(TEXT("Basic verification cannot see an external claim"), FExpeditionCampSnapshot::Verify(*Game, Error));
    TestFalse(TEXT("Detect pending claim without a profile field"),
              ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    TestTrue(TEXT("Complete original claim"),
             FVerifiedLocalSave::WriteJson(Current.Profile, 0, Claimed, &Original, Error));
    TestTrue(TEXT("Capture a completed claim"), FExpeditionCampSnapshot::Create(*Game, Error));
    TestTrue(TEXT("Unambiguous owner"), ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    // 新机器只带回快照和未认领的旧背包时，来源若已被另一进程更新，不能按过期内容建立归属。
    if (!TestTrue(TEXT("Simulate an earlier profile on another machine"),
                  FVerifiedLocalSave::WriteJson(Current.Profile, 0, Original, &Claimed, Error)) ||
        !TestTrue(TEXT("No ledger on destination"), FVerifiedLocalSave::DeleteGameInSlot(Ledger, 0)) ||
        !TestTrue(TEXT("Matching original permits preflight"),
                  ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error)))
    {
        return false;
    }
    Bag.Slots[0].Quantity = 2;
    TestTrue(TEXT("Advance the destination source"), Provider.Save(Id, Bag));
    TestFalse(TEXT("Newer original blocks an old claim"),
              ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error));
    TestFalse(TEXT("No new reservation on refusal"), FVerifiedLocalSave::DoesSaveGameExist(Ledger, 0));
    return true;
}

#endif
