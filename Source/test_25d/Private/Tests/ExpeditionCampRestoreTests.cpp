// 调用链：Automation → 编码独立角色和真实格式清单 → 多次 Step → 从隔离目录检查每一步的原件与结果。
// 故障只注入随机预演目录，测试不访问本机玩家的选档槽。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "HAL/FileManager.h"
#include "Hash/Blake3.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Roguelike/ExpeditionCampRestore.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"
#include "Roguelike/ExpeditionSession.h"

namespace CampRestoreTests
{
    using EStep = ExpeditionCampRestore::EResult;

    /** 夹具独立编码原文，先核对期望的物品及归属，再提交给正式预演校验。 */
    TArray<uint8> Encode(const USaveGame* Save)
    {
        TArray<uint8> Bytes;
        FText Error;
        if (!Save || !FJsonSaveCodec::Encode(*Save, Bytes, Error))
        {
            return {};
        }
        return Bytes;
    }

    /** 以固定外部顺序创建完整清单。缺省项保留在清单中，不编造关票和入账。 */
    TArray<uint8> Archive(const ULoadScreenSaveGame* Player, const UExpeditionCampSave* Camp = nullptr,
                          const UCharacterLegacyInventoryClaim* Ledger = nullptr,
                          const UExpeditionMemberTicket* Ticket = nullptr)
    {
        auto* Save = NewObject<UExpeditionCampSnapshotSave>();
        Save->Character = Player->CharacterId;
        Save->InventoryGeneration = Player->InventoryGeneration;
        Player->InventoryExtractionReceipts.GetKeys(Save->Receipts);
        Save->Receipts.Sort();
        const USaveGame* Sources[] = {Player, Camp, Ticket, nullptr, Ledger};
        const TCHAR* Roles[] = {TEXT("Profile"), TEXT("Camp"), TEXT("Ticket"), TEXT("HostJournal"),
                                TEXT("LegacyClaim")};
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Sources); ++Index)
        {
            auto& File = Save->Files.AddDefaulted_GetRef();
            File.Role = Roles[Index];
            if (Sources[Index])
            {
                File.bPresent = true;
                File.Bytes = Encode(Sources[Index]);
                File.Size = File.Bytes.Num();
                FBlake3 Hash;
                Hash.Update(File.Bytes.GetData(), File.Size);
                const auto Digest = Hash.Finalize();
                File.Digest = BytesToHex(Digest.GetBytes(), sizeof(Digest.GetBytes()));
            }
        }
        return Encode(Save);
    }

    /** 隔离目录只由随机操作号定位；重试不保留上一次反序列化的对象或内存进度。 */
    struct FCase
    {
        ExpeditionCampRestore::FInput Input;
        ULoadScreenSaveGame* Player = NewObject<ULoadScreenSaveGame>();
        UExpeditionCampSave* Town = NewObject<UExpeditionCampSave>();
        FText Error;

        // 从空角色进入持有一瓶药水且已救回绘图师的后续代次。
        FCase()
        {
            Input.Operation = FGuid::NewGuid();
            Input.Character = FGuid::NewGuid();
            Player->SaveSlotStatus = Taken;
            Player->CharacterId = Input.Character;
            Player->Profession = EPlayerProfession::Mage;
            Input.Before = Archive(Player);
            Player->InventoryGeneration = 1;
            Player->Inventory.Capacity = 1;
            auto& Slot = Player->Inventory.Slots.AddDefaulted_GetRef();
            Slot.ItemInstanceId = FGuid::NewGuid();
            Slot.ItemDefinitionId = FPrimaryAssetId(TEXT("BackpackItem"), TEXT("HealthPotion"));
            Slot.Quantity = 1;
            Town->CharacterId = Input.Character;
            Town->CartographerLayoutSeed = 154;
            Town->RescueOrigins.Add(TEXT("Cartographer"), FGuid::NewGuid());
            Input.After = Archive(Player, Town);
        }

        // 直接核对实际输出，避免只验证步骤返回码。
        FString Path(const TCHAR* Name) const
        {
            return FPaths::ProjectSavedDir() / TEXT("CampRestoreRehearsals") /
                   Input.Operation.ToString(EGuidFormats::Digits) / Name;
        }

        // 读取独立路径上的原始字节，不经过恢复函数的缓存。
        bool Matches(const TCHAR* Name, const TArray<uint8>& Expected) const
        {
            TArray<uint8> Actual;
            return !Expected.IsEmpty() && FFileHelper::LoadFileToArray(Actual, *Path(Name)) && Actual == Expected;
        }

        // 只接受有解释的失败。拒绝时不得写出半套记录。
        bool Refused()
        {
            Error = FText::GetEmpty();
            return Step(Input, Error) == EStep::Rejected && !Error.IsEmpty() &&
                   !IFileManager::Get().DirectoryExists(*FPaths::GetPath(Path(TEXT("Before.json"))));
        }
    };
} // namespace CampRestoreTests

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreResumeTest, "test_25d.Expedition.CampRestore.ResumeAndReplay",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 每次调用都丢弃上次内存。先记录计划和原件，依赖优先，最后发布角色。重放不会重新记账。
bool FCampRestoreResumeTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    auto* Old = Cast<UExpeditionCampSnapshotSave>(FJsonSaveCodec::Decode(Case.Input.Before));
    if (!TestTrue(TEXT("Original fixture encoded"), Old && Old->Files.Num() == 5) ||
        !TestTrue(TEXT("Seal all originals first"), Step(Case.Input, Case.Error) == EStep::Prepared))
    {
        return false;
    }
    TestTrue(TEXT("Stage exact original"), Case.Matches(TEXT("Profile.bytes"), Old->Files[0].Bytes));
    TestTrue(TEXT("Advance camp"), Step(Case.Input, Case.Error) == EStep::Advanced);
    TestTrue(TEXT("Camp first"), Case.Matches(TEXT("Camp.bytes"), Encode(Case.Town)));
    TestTrue(TEXT("Unchanged profile until dependencies complete"),
             Case.Matches(TEXT("Profile.bytes"), Old->Files[0].Bytes));
    TestTrue(TEXT("Advance profile"), Step(Case.Input, Case.Error) == EStep::Advanced);
    TestTrue(TEXT("Exact new profile"), Case.Matches(TEXT("Profile.bytes"), Encode(Case.Player)));
    TestTrue(TEXT("Recheck all output before publishing completion"), Step(Case.Input, Case.Error) == EStep::Completed);
    TestTrue(TEXT("Repeat is a read"), Step(Case.Input, Case.Error) == EStep::AlreadyApplied);
    TestTrue(TEXT("Original retained"), Case.Matches(TEXT("Before.json"), Case.Input.Before));
    TestTrue(TEXT("Candidate retained"), Case.Matches(TEXT("After.json"), Case.Input.After));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreConflictTest, "test_25d.Expedition.CampRestore.IdentityAndProgress",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同代也可能分叉，库存代次不能证明独立的职业、等级或技能历史允许被替换。
bool FCampRestoreConflictTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    auto& Input = Case.Input;
    Swap(Input.Before, Input.After);
    TestTrue(TEXT("Reject older inventory and missing camp"), Case.Refused());
    Swap(Input.Before, Input.After);
    Input.Character = FGuid::NewGuid();
    TestTrue(TEXT("External selection wins"), Case.Refused());
    Input.Character = Case.Player->CharacterId;
    Case.Player->Profession = EPlayerProfession::Stander;
    Input.After = Archive(Case.Player, Case.Town);
    TestTrue(TEXT("Profession mismatch"), Case.Refused());
    Case.Player->Profession = EPlayerProfession::Mage;
    Input.Before = Archive(Case.Player);
    Case.Player->Inventory.Slots[0].Quantity = 2;
    Input.After = Archive(Case.Player, Case.Town);
    TestTrue(TEXT("Same generation divergent bag"), Case.Refused());
    Case.Player->XP = 30;
    Input.Before = Archive(Case.Player);
    Case.Player->XP = 20;
    ++Case.Player->InventoryGeneration;
    Input.After = Archive(Case.Player, Case.Town);
    TestTrue(TEXT("Newer inventory cannot roll XP back"), Case.Refused());
    auto* Open = NewObject<UExpeditionMemberTicket>();
    Open->Character = Input.Character;
    Open->Expedition = FGuid::NewGuid();
    Input.Before = Archive(Case.Player, nullptr, nullptr, Open);
    TestTrue(TEXT("Unsettled original"), Case.Refused());
    Input.Before = Input.After;
    TestTrue(TEXT("Identical archives are valid"), Step(Input, Case.Error) == EStep::Prepared);
    TestTrue(TEXT("No replacement required"), Step(Input, Case.Error) == EStep::Completed);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreOwnerTest, "test_25d.Expedition.CampRestore.OtherOwners",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 两个单独都合法的角色仍可能持有同一实例；物品定义相同且实例不同应放行。
bool FCampRestoreOwnerTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    auto& Others = Case.Input.OtherProfiles;
    Others.Add(Encode(Case.Player));
    TestTrue(TEXT("Duplicate character in different slot"), Case.Refused());
    Case.Player->CharacterId = FGuid::NewGuid();
    Others[0] = Encode(Case.Player);
    TestTrue(TEXT("Same instance in another bag"), Case.Refused());
    Case.Player->CampVault.Add(Case.Player->Inventory.Slots[0]);
    Case.Player->Inventory.Slots[0].Clear();
    Others[0] = Encode(Case.Player);
    TestTrue(TEXT("Same instance in another vault"), Case.Refused());
    auto& Gear = Case.Player->Inventory.Equipment.AddDefaulted_GetRef();
    Gear.SlotTag = FGameplayTag::RequestGameplayTag(TEXT("Equipment.Slot.Ring.Left"));
    Gear.ItemInstanceId = Case.Player->CampVault[0].ItemInstanceId;
    Gear.ItemDefinitionId = FPrimaryAssetId(TEXT("BackpackItem"), TEXT("CampTestRing"));
    Case.Player->CampVault[0].ItemInstanceId = FGuid::NewGuid();
    Others[0] = Encode(Case.Player);
    TestTrue(TEXT("Equipped instance also has an exclusive owner"), Case.Refused());
    Gear.ItemInstanceId = FGuid::NewGuid();
    Others[0] = Encode(Case.Player);
    TestTrue(TEXT("Distinct instance of same item"), Step(Case.Input, Case.Error) == EStep::Prepared);
    Others[0].Reset();
    TestTrue(TEXT("Unreadable ownership on re-entry"), Step(Case.Input, Case.Error) == EStep::Rejected);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreWriteTest, "test_25d.Expedition.CampRestore.IOConflict",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 暂存拒写解除后可续做。外部改动即使出现在最后一个文件，也要先停下并保留所有版本。
bool FCampRestoreWriteTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    if (!TestTrue(TEXT("Prepared"), Step(Case.Input, Case.Error) == EStep::Prepared))
    {
        return false;
    }
    const FString Block = Case.Path(TEXT("Camp.bytes.pending"));
    if (!TestTrue(TEXT("Block staging"), IFileManager::Get().MakeDirectory(*Block)))
    {
        return false;
    }
    TestTrue(TEXT("Refuse partial commit"), Step(Case.Input, Case.Error) == EStep::Rejected);
    TestTrue(TEXT("Unblock"), IFileManager::Get().DeleteDirectory(*Block, false, false));
    const TArray<uint8> Bad = {1, 2, 3};
    TestTrue(TEXT("Interrupted write left a short pending file"), FFileHelper::SaveArrayToFile(Bad, *Block));
    TestTrue(TEXT("Retry from disk"), Step(Case.Input, Case.Error) == EStep::Advanced);
    TestTrue(TEXT("Rebuild from approved bytes"), Case.Matches(TEXT("Camp.bytes"), Encode(Case.Town)));
    TestFalse(TEXT("No stale temporary file"), IFileManager::Get().FileExists(*Block));
    TestTrue(TEXT("Inject third version"), FFileHelper::SaveArrayToFile(Bad, *Case.Path(TEXT("Profile.bytes"))));
    TestTrue(TEXT("Do not overwrite external bytes"), Step(Case.Input, Case.Error) == EStep::Rejected);
    TestTrue(TEXT("Retain external bytes"), Case.Matches(TEXT("Profile.bytes"), Bad));
    TestTrue(TEXT("Retain original"), Case.Matches(TEXT("Before.json"), Case.Input.Before));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreHistoryTest, "test_25d.Expedition.CampRestore.ReceiptBranches",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 两份库存都能单独读出，候选代次较大。它仍不能遗漏已知收据或补入原有代次之前的另一分支收据。
bool FCampRestoreHistoryTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    auto* Ticket = NewObject<UExpeditionMemberTicket>();
    Ticket->Character = Case.Input.Character;
    Ticket->bClosed = true;
    Ticket->Expedition = FGuid::NewGuid();
    const FGuid First = Ticket->Expedition;
    FCharacterInventoryReceipt Receipt;
    Receipt.BaselineGeneration = 0;
    Receipt.Outcome = EExpeditionOutcome::Extracted;
    Receipt.SnapshotDigest = TEXT("OldReceipt");
    auto& Records = Case.Player->InventoryExtractionReceipts;
    Records.Add(First, Receipt);
    Case.Player->InventoryGeneration = 3;
    Case.Input.Before = Archive(Case.Player, Case.Town, nullptr, Ticket);

    // 最新一局及保留的营地完全合法，但早先收据是两条互不相容的历史。
    Case.Player->InventoryGeneration = 6;
    Ticket->Expedition = FGuid::NewGuid();
    Receipt.BaselineGeneration = 4;
    Receipt.SnapshotDigest = TEXT("LatestReceipt");
    Records.Add(Ticket->Expedition, Receipt);
    const auto FirstReceipt = Records.FindChecked(First);
    Records.Remove(First);
    Case.Input.After = Archive(Case.Player, Case.Town, nullptr, Ticket);
    TestTrue(TEXT("Newer inventory cannot hide loss of a receipt"), Case.Refused());
    Records.Add(First, FirstReceipt);
    const FGuid Extra = FGuid::NewGuid();
    Receipt.BaselineGeneration = 1;
    Receipt.SnapshotDigest = TEXT("DifferentBranch");
    Records.Add(Extra, Receipt);
    Case.Input.After = Archive(Case.Player, Case.Town, nullptr, Ticket);
    TestTrue(TEXT("Reject a new historical receipt predating the original generation"), Case.Refused());
    // 正向对照独立执行，拒绝路径若意外创建了预演，也不应干扰后面的判断。
    Case.Input.Operation = FGuid::NewGuid();
    Records.Remove(Extra);
    Case.Input.After = Archive(Case.Player, Case.Town, nullptr, Ticket);
    TestTrue(TEXT("Forward transition with intact history"), Step(Case.Input, Case.Error) == EStep::Prepared);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreClaimSpelling, "test_25d.Expedition.CampRestore.ClaimSpelling",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 旧身份大小写参与账本哈希和原件槽名。仅改变一个字符也可能命中另一个文件，不能按普通 UI 字符串比较。
bool FCampRestoreClaimSpelling::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    auto* Bag = NewObject<UBackpackPersistenceSaveGame>();
    Bag->PlayerId = TEXT("CaseOwner");
    Bag->Snapshot = Case.Player->Inventory;
    auto* Claim = NewObject<UCharacterLegacyInventoryClaim>();
    Claim->LegacyPlayerId = Bag->PlayerId;
    Claim->LegacyBytes = Encode(Bag);
    Claim->CharacterId = Case.Input.Character;
    Case.Player->ClaimedLegacyInventory = TEXT("caseowner");
    Case.Input.After = Archive(Case.Player, nullptr, Claim);
    TestTrue(TEXT("Profile and ledger must address the same file"), Case.Refused());

    // 角色、账本改为另一种拼写，冻结的旧包仍属于原拼写。使用独立操作号排除已启动预演的干扰。
    Case.Input.Operation = FGuid::NewGuid();
    Claim->LegacyPlayerId = Case.Player->ClaimedLegacyInventory;
    Case.Input.After = Archive(Case.Player, nullptr, Claim);
    TestTrue(TEXT("Frozen bag must match the claim spelling"), Case.Refused());

    Case.Input.Operation = FGuid::NewGuid();
    Bag->PlayerId = Claim->LegacyPlayerId;
    Claim->LegacyBytes = Encode(Bag);
    Case.Input.After = Archive(Case.Player, nullptr, Claim);
    return TestTrue(TEXT("Fully matching claim is accepted"), Step(Case.Input, Case.Error) == EStep::Prepared);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestoreLegacyTest, "test_25d.Expedition.CampRestore.LegacyAndSeal",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 旧账本优先于个人库存发布。模拟初始化中断、预演进行中更换候选以及完成后标记受损。
bool FCampRestoreLegacyTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    auto* Bag = NewObject<UBackpackPersistenceSaveGame>();
    Bag->PlayerId = Case.Input.Character.ToString(EGuidFormats::Digits).Left(20);
    Bag->Snapshot = Case.Player->Inventory;
    auto* Claim = NewObject<UCharacterLegacyInventoryClaim>();
    Claim->LegacyPlayerId = Bag->PlayerId;
    Claim->LegacyBytes = Encode(Bag);
    Claim->CharacterId = Case.Input.Character;
    Case.Player->ClaimedLegacyInventory = Bag->PlayerId;
    Case.Input.After = Archive(Case.Player, nullptr, Claim);
    const FString Block = Case.Path(TEXT("Prepared.seal.pending"));
    if (!TestTrue(TEXT("Block preparation marker"), IFileManager::Get().MakeDirectory(*Block, true)))
    {
        return false;
    }
    TestTrue(TEXT("Preparation interrupted"), Step(Case.Input, Case.Error) == EStep::Rejected);
    TestTrue(TEXT("Both original sets preserved"), Case.Matches(TEXT("Before.json"), Case.Input.Before) &&
                                                       Case.Matches(TEXT("After.json"), Case.Input.After));
    TestTrue(TEXT("Allow preparation"), IFileManager::Get().DeleteDirectory(*Block, false, false));
    TestTrue(TEXT("Resume before first replacement"), Step(Case.Input, Case.Error) == EStep::Prepared);
    TestTrue(TEXT("Ledger first"),
             Step(Case.Input, Case.Error) == EStep::Advanced && Case.Matches(TEXT("LegacyClaim.bytes"), Encode(Claim)));
    const auto Original = Case.Input.After;
    Case.Input.After = Archive(Case.Player, Case.Town, Claim);
    TestTrue(TEXT("Do not switch candidates mid-transaction"), Step(Case.Input, Case.Error) == EStep::Rejected);
    Case.Input.After = Original;
    TestTrue(TEXT("Resume profile"), Step(Case.Input, Case.Error) == EStep::Advanced);
    TestTrue(TEXT("Finish"), Step(Case.Input, Case.Error) == EStep::Completed);
    const TArray<uint8> Broken = {77};
    TestTrue(TEXT("Damage marker"), FFileHelper::SaveArrayToFile(Broken, *Case.Path(TEXT("Completed.seal"))));
    TestTrue(TEXT("No blind replay"), Step(Case.Input, Case.Error) == EStep::Rejected);
    TestTrue(TEXT("Damaged marker preserved"), Case.Matches(TEXT("Completed.seal"), Broken));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampRestorePrefixTest, "test_25d.Expedition.CampRestore.OutOfOrder",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 即使每一份单独文件都确实来自两套合法快照，顺序颠倒也不是本次操作可以产生的中断现场。
bool FCampRestorePrefixTest::RunTest(const FString&)
{
    using namespace CampRestoreTests;
    FCase Case;
    if (!TestTrue(TEXT("Start from approved inputs"), Step(Case.Input, Case.Error) == EStep::Prepared))
    {
        return false;
    }
    const auto Profile = Encode(Case.Player);
    TestTrue(TEXT("Put final profile ahead of camp"),
             FFileHelper::SaveArrayToFile(Profile, *Case.Path(TEXT("Profile.bytes"))));
    TestTrue(TEXT("Reject out-of-order replacement"), Step(Case.Input, Case.Error) == EStep::Rejected);
    TestTrue(TEXT("Do not touch external profile"), Case.Matches(TEXT("Profile.bytes"), Profile));
    TestFalse(TEXT("No attempt to fill a gap"), IFileManager::Get().FileExists(*Case.Path(TEXT("Camp.bytes"))));
    TestFalse(TEXT("Cannot mark as complete"), IFileManager::Get().FileExists(*Case.Path(TEXT("Completed.seal"))));
    return true;
}
#endif
