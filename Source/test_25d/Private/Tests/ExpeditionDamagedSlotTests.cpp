// 调用链：Automation → 随机角色出征与提交 → 截断一份主档 → 选角、续局或结算重试 → 核对主档、备份与个人收据。
// 仅夹具持有截断前的完整字节。重新放回这份副本用于验证后续操作；游戏不会自行将较旧的 .bak 提升为主档。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS

#include "Engine/Engine.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/LocalCharacterIdentity.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Roguelike/ExpeditionCheckpointSave.h"
#include "Roguelike/ExpeditionEntryStatus.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionSaveInspection.h"
#include "Roguelike/ExpeditionSession.h"

namespace ExpeditionDamageTests
{
    /** 所有正式存档接口均使用随机角色和远征 ID。若任何槽位已占用，连清理操作也不允许执行。 */
    struct FIsolatedExpedition
    {
        const FGuid Character = FGuid::NewGuid();
        const FGuid Run = FGuid::NewGuid();
        const FString Profile = TEXT("ExpeditionDamageQA_") + Character.ToString(EGuidFormats::Digits);
        const FString Ticket = TEXT("ExpeditionTicket_") + Character.ToString(EGuidFormats::Digits);
        const FString Journal = TEXT("ExpeditionRun_") + Run.ToString(EGuidFormats::Digits);
        const FString Key = TEXT("ExpeditionCharacterKey_") + Character.ToString(EGuidFormats::Digits);
        bool bOwnsSlots = false;

        // 只创建本场测试所需的角色。票据、日志和本机角色凭据由正常业务入口按需写入。
        UMyGameInstance* Create()
        {
            for (const FString* Slot : {&Profile, &Ticket, &Journal, &Key})
            {
                if (FVerifiedLocalSave::DoesSaveGameExist(*Slot, 0))
                {
                    return nullptr;
                }
            }
            bOwnsSlots = true;
            auto* Save = NewObject<ULoadScreenSaveGame>();
            Save->SlotName = Profile;
            Save->CharacterId = Character;
            Save->SaveSlotStatus = Taken;
            return FVerifiedLocalSave::SaveGameToSlot(Save, Profile, 0) ? Reopen() : nullptr;
        }

        // 新建独立实例，避免利用上一轮保留的会话或角色内存绕过磁盘读取。
        UMyGameInstance* Reopen() const
        {
            FText Error;
            const auto* Save = FLocalCharacterIdentity::ResolveForPlay(Profile, 0, Error);
            if (!Save || Save->CharacterId != Character)
            {
                return nullptr;
            }
            auto* Game = NewObject<UMyGameInstance>(GEngine);
            Game->SelectedCharacterId = Character;
            Game->LoadSlotName = Profile;
            Game->LoadSlotIndex = 0;
            return Game;
        }

        // 提前失败时同样清除本例使用的独立主档、备份与成员凭据。
        ~FIsolatedExpedition()
        {
            if (bOwnsSlots)
            {
                for (const FString* Slot : {&Profile, &Ticket, &Journal, &Key})
                {
                    FVerifiedLocalSave::DeleteGameInSlot(*Slot, 0);
                }
            }
        }
    };

    /** 固定一份主档及其上一代，损坏窗口内不允许业务路径改写任一文件。 */
    struct FTruncation
    {
        const FString Slot;
        const FString Path = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Slot + TEXT(".json"));
        TArray<uint8> Committed;
        TArray<uint8> Backup;
        TArray<uint8> Broken;

        // 槽名来自本例的随机角色或远征，不接受外部玩家路径。
        explicit FTruncation(const FString& InSlot) : Slot(InSlot)
        {
        }

        // 只在当前主档和可独立解码的备份同时存在时注入故障。
        bool Inject()
        {
            FText Error;
            if (!FVerifiedLocalSave::LoadDataFromSlot(Committed, Slot, 0) || !FJsonSaveCodec::Decode(Committed) ||
                !FVerifiedLocalSave::LoadJsonBackup(Slot, 0, Backup, Error) || Backup == Committed)
            {
                return false;
            }
            Broken.Append(Committed.GetData(), Committed.Num() / 2);
            return FFileHelper::SaveArrayToFile(Broken, *Path);
        }

        // 对比原始字节；只验证“依旧读不出来”无法发现再次写坏主档或轮换旧备份的问题。
        bool Preserved() const
        {
            TArray<uint8> Actual;
            FText Error;
            return FVerifiedLocalSave::DoesSaveGameExist(Slot, 0) && !FVerifiedLocalSave::LoadGameFromSlot(Slot, 0) &&
                   FFileHelper::LoadFileToArray(Actual, *Path) && Actual == Broken &&
                   FVerifiedLocalSave::LoadJsonBackup(Slot, 0, Actual, Error) && Actual == Backup;
        }

        // 在独立测试目录撤销故障，恢复截断之前的最新字节，绝不使用较早的备份模拟已入账角色。
        bool Undo() const
        {
            return Preserved() && FFileHelper::SaveArrayToFile(Committed, *Path);
        }
    };

    // 用同一物品实例跨代次比对数量，既能识别重复发奖，也能识别错误回到未消耗状态。
    FBackpackSnapshot Potions(int32 Count)
    {
        FBackpackSnapshot Bag;
        Bag.Capacity = 1;
        auto& Item = Bag.Slots.AddDefaulted_GetRef();
        Item.ItemDefinitionId = FPrimaryAssetId(FPrimaryAssetType(TEXT("BackpackItem")), FName(TEXT("HealthPotion")));
        Item.ItemInstanceId = FGuid::NewGuid();
        Item.Quantity = Count;
        return Bag;
    }
} // namespace ExpeditionDamageTests

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionInspectCredentials, "test_25d.Expedition.Inspection.Credentials",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 先模拟从别处拷贝来的有效房主日志。缺失或更换过的本地密钥都不应被核对功能重新创建。
bool FExpeditionInspectCredentials::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    if (!Game)
    {
        return false;
    }
    FText Error;
    auto* Host = NewObject<UExpeditionSessionSubsystem>(Game);
    const FString OtherProof = FString::ChrN(64, TEXT('A'));
    if (!Host->Open(Case.Run, 1, 713, TEXT("InspectCredentialQA"), Error) ||
        !Host->Admit(Case.Character, TEXT("Host"), 0, Potions(1), Error, 0, nullptr, OtherProof, false) ||
        !UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, true, false, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    const auto Missing = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Missing key is visible, not a new departure"),
             Missing.Contains(TEXT("本机凭据 · 缺失")) && !Missing.Contains(TEXT("继续本次远征")));
    TestFalse(TEXT("Inspection never makes a credential"), FVerifiedLocalSave::DoesSaveGameExist(Case.Key, 0));
    const auto Query = ExpeditionMemberIdentity::EProofAccess::ExistingOrLegacy;
    FString QueryProof;
    TestTrue(TEXT("Missing credential can only try legacy matching"),
             ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, QueryProof, Error, Query) && QueryProof.IsEmpty() &&
                 !ExpeditionMemberIdentity::Matches(Host->Current()->Members[0], QueryProof, TEXT("Host")));
    TestFalse(TEXT("Lobby query never replaces a key"), FVerifiedLocalSave::DoesSaveGameExist(Case.Key, 0));
    FString RealProof;
    if (!ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, RealProof, Error))
    {
        return false;
    }
    const auto Mismatch = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Wrong credential is flagged"), Mismatch.Contains(TEXT("与原房主登记不符")));
    TestFalse(TEXT("Never print proof values"), Mismatch.Contains(RealProof) || Mismatch.Contains(OtherProof));
    FString Reread;
    TestTrue(TEXT("Existing credential preserved"),
             ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, Reread, Error) && Reread == RealProof);
    TestTrue(TEXT("Lobby reuses the original proof"),
             ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, QueryProof, Error, Query) && QueryProof == RealProof);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionInspectSettlement, "test_25d.Expedition.Inspection.HostSettlement",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 原始交付完成后玩家可以消耗物资。核对旧局不能把正常消耗判成篡改，也不能放过原始清单被调换。
bool FExpeditionInspectSettlement::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    if (!Game)
    {
        return false;
    }
    FText Error;
    FString Proof;
    auto* Host = NewObject<UExpeditionSessionSubsystem>(Game);
    auto Returned = Potions(2);
    const TMap<FGuid, FBackpackSnapshot> Results{{Case.Character, Returned}};
    if (!ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, Proof, Error) ||
        !Host->Open(Case.Run, 1, 713, TEXT("InspectSettlementQA"), Error) ||
        !Host->Admit(Case.Character, TEXT("Host"), 0, Potions(1), Error, 0, nullptr, Proof, false) ||
        !UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, true, false, Error) ||
        !Host->Decide(EExpeditionOutcome::Extracted, Results, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    const auto Pending = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Only the host decision exists"), Pending.Contains(TEXT("等待个人入账")));
    const auto* Unpaid = FCharacterInventoryStore::ReadVerifiedProfile(*Game, Error);
    TestTrue(TEXT("No delivery performed"), Unpaid && Unpaid->InventoryExtractionReceipts.IsEmpty());
    if (!FExpeditionRecovery::ProcessHostRecord(*Game, Case.Run, false, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    Returned.Slots[0].Quantity = 1;
    int64 Generation = 0;
    if (!FCharacterInventoryStore::Save(*Game, Returned, 1, Generation, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    const auto Paid = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Historical payout survives a later purchase"), Generation == 2 &&
                                                                      Paid.Contains(TEXT("个人收据与返还清单一致")) &&
                                                                      !Paid.Contains(TEXT("请保留整个存档目录")));
    auto* Journal = Cast<UExpeditionJournal>(FVerifiedLocalSave::LoadGameFromSlot(Case.Journal, 0));
    if (!Journal || Journal->Members.Num() != 1)
    {
        return false;
    }
    // 数量相同但物品实例已被替换。只有完整历史快照摘要能区分两次交付。
    Journal->Members[0].Returned.Slots[0].ItemInstanceId = FGuid::NewGuid();
    if (!FVerifiedLocalSave::SaveGameToSlot(Journal, Case.Journal, 0))
    {
        return false;
    }
    const auto Conflict = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Wrong instance cannot match old payout"),
             Conflict.Contains(TEXT("返还清单与个人收据或确认状态冲突")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionInspectLegacy, "test_25d.Expedition.Inspection.SlotOwnership",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同一槽号不证明是同一角色。检查主档时不迁移无身份旧档，也不把身份不同的历史记录用于当前角色。
bool FExpeditionInspectLegacy::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    if (!Case.Create())
    {
        return false;
    }
    auto* Other = NewObject<ULoadScreenSaveGame>();
    Other->SaveSlotStatus = Taken;
    Other->CharacterId = FGuid::NewGuid();
    if (!FVerifiedLocalSave::SaveGameToSlot(Other, Case.Profile, 0))
    {
        return false;
    }
    const auto Swapped = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Different character in backup"), Swapped.Contains(TEXT("属于其他角色")));
    Other->CharacterId.Invalidate();
    TArray<uint8> Before;
    if (!FVerifiedLocalSave::SaveGameToSlot(Other, Case.Profile, 0) ||
        !FVerifiedLocalSave::LoadDataFromSlot(Before, Case.Profile, 0))
    {
        return false;
    }
    const auto Legacy = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TArray<uint8> After;
    TestTrue(TEXT("Legacy profile unchanged"), Legacy.Contains(TEXT("本次未迁移")) &&
                                                   FVerifiedLocalSave::LoadDataFromSlot(After, Case.Profile, 0) &&
                                                   Before == After);
    TestFalse(TEXT("No ticket derived from the last occupant"), Legacy.Contains(TEXT("个人票据")));
    TestTrue(TEXT("Reject invalid slot indices"), FExpeditionSaveInspection::Inspect(-1).Contains(TEXT("无效槽位")) &&
                                                      FExpeditionSaveInspection::Inspect(3).Contains(TEXT("无效槽位")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionGuestConfirmation, "test_25d.Expedition.Entry.GuestLocalConfirmation",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 只有已经入账的收据才能离线补完关票。前后都不能触发一次新的奖励，未入账时也不能偷偷转成放弃。
bool FExpeditionGuestConfirmation::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    FText Error;
    if (!Game || !UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, false, false, Error))
    {
        return false;
    }
    TestTrue(TEXT("Await original host"),
             FExpeditionEntryStatus::ReadSelected(*Game).Action == EExpeditionEntry::Guest);
    const auto Guest = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Guest has no local authoritative journal"),
             Guest.Contains(TEXT("保存在原房主的电脑上")) && !Guest.Contains(TEXT("房主日志 · 缺失")));
    TestFalse(TEXT("Closing without a receipt is not a forfeit"),
              FExpeditionRecovery::FinishRecordedGuest(*Game, Case.Run, Error));
    TestFalse(TEXT("Unpaid guest still reserved"), FExpeditionRecovery::IsCharacterFree(Case.Character, Error));
    TArray<uint8> Paid;
    const auto Rewards = Potions(2);
    if (!FCharacterInventoryStore::ApplyExpeditionDecision(*Game, Case.Run, EExpeditionOutcome::Extracted, Rewards, 0,
                                                           Error, false, 1, {}, false, 4) ||
        !FVerifiedLocalSave::LoadDataFromSlot(Paid, Case.Profile, 0))
    {
        AddError(Error.ToString());
        return false;
    }
    Game = Case.Reopen();
    if (!Game)
    {
        return false;
    }
    // 同一份奖励可能来自房主重发，也可能来自重新解码的本地库存。两者都必须命中旧收据。
    const auto* SavedProfile = FCharacterInventoryStore::ReadVerifiedProfile(*Game, Error);
    if (!SavedProfile)
    {
        AddError(Error.ToString());
        return false;
    }
    TestTrue(TEXT("Original delivery recognized"),
             FCharacterInventoryStore::ApplyExpeditionDecision(*Game, Case.Run, EExpeditionOutcome::Extracted, Rewards,
                                                               0, Error, false, 1, {}, false, 4));
    TestTrue(TEXT("Reloaded snapshot recognized"), FCharacterInventoryStore::ApplyExpeditionDecision(
                                                       *Game, Case.Run, EExpeditionOutcome::Extracted,
                                                       SavedProfile->Inventory, 0, Error, false, 1, {}, false, 4));
    // 独立游戏的 JSON 阅读器把普通空字符串读成 INVTEXT("")。同一份奖励不能因运行环境而冲突。
    auto GameSnapshot = Rewards;
    GameSnapshot.Slots[0].RollData.RarityName = FText::AsCultureInvariant(TEXT(""));
    TestTrue(TEXT("Standalone empty label recognized"),
             FCharacterInventoryStore::ApplyExpeditionDecision(*Game, Case.Run, EExpeditionOutcome::Extracted,
                                                               GameSnapshot, 0, Error, false, 1, {}, false, 4));
    TestTrue(TEXT("Offer completion after cold start"),
             FExpeditionEntryStatus::ReadSelected(*Game).Action == EExpeditionEntry::FinishGuest);
    TestFalse(TEXT("Wrong run cannot close this ticket"),
              FExpeditionRecovery::FinishRecordedGuest(*Game, FGuid::NewGuid(), Error));
    const auto Ready = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Guest can finish an existing local receipt"), Ready.Contains(TEXT("无需等待原房主")));
    TestTrue(TEXT("Complete locally"), FExpeditionRecovery::FinishRecordedGuest(*Game, Case.Run, Error));
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Case.Character, Error);
    TestTrue(TEXT("Closed without forfeiting"), Ticket && Ticket->bClosed && !Ticket->bForfeited);
    TestTrue(TEXT("Free after local commit"),
             FExpeditionEntryStatus::ReadSelected(*Game).Action == EExpeditionEntry::Free);
    TArray<uint8> Final;
    TestTrue(TEXT("Character and all rewards unchanged"),
             FVerifiedLocalSave::LoadDataFromSlot(Final, Case.Profile, 0) && Paid == Final);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionMixedGuestReceipt, "test_25d.Expedition.Entry.MixedGuestReceipt",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 模拟把可读取但不属于本次库存代次的收据混入角色。不能只看远征 ID 就认定已发奖并解除预留。
bool FExpeditionMixedGuestReceipt::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    FText Error;
    const auto Rewards = Potions(2);
    if (!Game || !UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, false, false, Error) ||
        !UExpeditionSessionSubsystem::SetTicketFallback(Case.Character, Case.Run, 0, Rewards, Error, 1, 0) ||
        !FCharacterInventoryStore::ApplyExpeditionDecision(*Game, Case.Run, EExpeditionOutcome::Extracted, Rewards, 0,
                                                           Error, false, 1, {}, true, 4))
    {
        return false;
    }
    auto* Profile = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Case.Profile, 0));
    if (!Profile || !Profile->InventoryExtractionReceipts.Contains(Case.Run))
    {
        return false;
    }
    auto& Receipt = Profile->InventoryExtractionReceipts.FindChecked(Case.Run);
    const auto Original = Receipt;
    for (int32 Fault = 0; Fault < 7; ++Fault)
    {
        Receipt = Original;
        Profile->InventoryGeneration = 1;
        Profile->Inventory = Rewards;
        switch (Fault)
        {
        case 0:
            Receipt.BaselineGeneration = 1;
            break;
        case 1:
            Receipt.SnapshotDigest = TEXT("WrongInventory");
            break;
        case 2:
            Receipt.Outcome = EExpeditionOutcome::Defeated;
            break;
        case 3:
            Profile->InventoryGeneration = 2;
            Receipt.BaselineGeneration = 1;
            break;
        case 4:
            ++Profile->Inventory.Slots[0].Quantity;
            break;
        case 5:
            Profile->Inventory.Slots[0].ItemInstanceId = FGuid::NewGuid();
            break;
        default:
            ++Receipt.ReturnedOrbs;
            break;
        }
        if (!TestTrue(TEXT("Save parseable conflicting receipt"),
                      FVerifiedLocalSave::SaveGameToSlot(Profile, Case.Profile, 0)))
        {
            return false;
        }
        TestTrue(TEXT("No local confirmation offered"),
                 FExpeditionEntryStatus::ReadSelected(*Game).Action == EExpeditionEntry::CheckSave);
        const auto Report = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
        TestTrue(TEXT("Conflicting guest result cannot recommend confirmation"),
                 Report.Contains(TEXT("请保留整个存档目录")) && !Report.Contains(TEXT("无需等待原房主")));
        TestFalse(TEXT("Confirmation cannot accept a conflicting receipt"),
                  FExpeditionRecovery::FinishRecordedGuest(*Game, Case.Run, Error));
        TestFalse(TEXT("Explicit forfeit cannot endorse a conflicting receipt either"),
                  FExpeditionRecovery::ForfeitOffline(*Game, Case.Run, Error));
        const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Case.Character, Error);
        TestTrue(TEXT("No new bounty or ticket closure"), Ticket && !Ticket->bClosed && !Ticket->CanLeadBounty());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionEntryPriority, "test_25d.Expedition.Entry.Priority",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 所有菜单使用同一个判定。只提示当前角色的确认，不能因为别的队友尚未补领而阻止房主再次游玩。
bool FExpeditionEntryPriority::RunTest(const FString&)
{
    auto* Profile = NewObject<ULoadScreenSaveGame>();
    auto* Ticket = NewObject<UExpeditionMemberTicket>();
    auto* Journal = NewObject<UExpeditionJournal>();
    Profile->CharacterId = FGuid::NewGuid();
    Ticket->Character = Profile->CharacterId;
    Ticket->bHost = true;
    Ticket->Expedition = FGuid::NewGuid();
    Journal->Expedition = Ticket->Expedition;
    Journal->PartySize = 1;
    const auto Resolve = [&]()
    {
        return FExpeditionEntryStatus::Resolve(*Profile, Ticket, Journal);
    };
    TestTrue(TEXT("Missing host journal is not a new run"),
             FExpeditionEntryStatus::Resolve(*Profile, Ticket, nullptr).Action == EExpeditionEntry::CheckSave);
    TestTrue(TEXT("Handshake pending"),
             Resolve().Action == EExpeditionEntry::Solo && Resolve().Location.Contains(TEXT("尚未")));
    Journal->Floor.SafeRoom = TEXT("R07");
    Journal->Floor.Revision = 1;
    TestTrue(TEXT("Committed solo room"), Resolve().Hint(false, false).Contains(TEXT("R07")));
    Journal->PartySize = 2;
    Journal->DestinationFloor = 2;
    TestTrue(TEXT("Committed travel beats the previous floor"), Resolve().Action == EExpeditionEntry::Host &&
                                                                    Resolve().Location.Contains(TEXT("楼层入口")) &&
                                                                    !Resolve().Location.Contains(TEXT("R07")));
    Journal->Outcome = EExpeditionOutcome::Extracted;
    Journal->Members.AddDefaulted_GetRef().Character = Ticket->Character;
    Journal->Members.AddDefaulted_GetRef().Character = FGuid::NewGuid();
    TestTrue(TEXT("Settling before travel"), Resolve().Action == EExpeditionEntry::Settlement);
    Ticket->bClosed = true;
    TestTrue(TEXT("Local host ACK missing"), Resolve().Action == EExpeditionEntry::Settlement);
    Journal->Members[0].bAcknowledged = true;
    TestTrue(TEXT("Only teammate pending"), Resolve().Action == EExpeditionEntry::Free);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionDamagedCharacter, "test_25d.Expedition.Json.Disk.DamagedCharacter",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 角色已经获得战利品和精英委托奖励，但关票尚未发生。备份里没有收据，不能拿它重演一次支付。
bool FExpeditionDamagedCharacter::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    FText Error;
    constexpr uint8 Elite = 4;
    const FBackpackSnapshot Payout = Potions(2);
    FTruncation Damage{Case.Profile};
    if (!TestNotNull(TEXT("Create isolated guest"), Game) ||
        !TestTrue(TEXT("Open ticket"),
                  UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, false, false, Error)) ||
        !TestTrue(TEXT("Commit just the character, without closing the ticket"),
                  FCharacterInventoryStore::ApplyExpeditionDecision(*Game, Case.Run, EExpeditionOutcome::Extracted,
                                                                    Payout, 0, Error, false, 1, {}, false, Elite)) ||
        !TestTrue(TEXT("Truncate paid profile"), Damage.Inject()))
    {
        return false;
    }
    const auto* Before = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Damage.Backup));
    const auto Inspection = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Do not promote old role"), Inspection.Contains(TEXT("角色主档 · 无法读取")) &&
             Inspection.Contains(TEXT("上一份备份 · 可读取")) && !Inspection.Contains(TEXT("个人票据")));
    TestTrue(TEXT("Backup predates the payout"), Before && Before->CharacterId == Case.Character &&
                                                     Before->InventoryGeneration == 0 &&
                                                     Before->InventoryExtractionReceipts.IsEmpty());
    TestNull(TEXT("Cannot select an earlier character"),
             FLocalCharacterIdentity::ResolveForPlay(Case.Profile, 0, Error));
    TestFalse(TEXT("Selection reports damage"), Error.IsEmpty());
    TestFalse(TEXT("Do not replay against the old balance"),
              FExpeditionRecovery::ImportDecision(*Game, Case.Run, Case.Character, EExpeditionOutcome::Extracted, 0,
                                                  Payout, Error, 1, {}, false, Elite));
    TestFalse(TEXT("No blind forfeit"), FExpeditionRecovery::ForfeitOffline(*Game, Case.Run, Error));
    TestTrue(TEXT("Unreadable profile does not offer departure"),
             FExpeditionEntryStatus::ReadSelected(*Game).Action == EExpeditionEntry::CheckSave);
    const auto* Open = UExpeditionSessionSubsystem::ReadTicket(Case.Character, Error);
    if (!TestTrue(TEXT("Still reserved"), Open && !Open->bClosed && Open->Expedition == Case.Run) ||
        !TestTrue(TEXT("Both files survived, remove test fault"), Damage.Undo()))
    {
        return false;
    }

    Game = Case.Reopen();
    if (!TestNotNull(TEXT("Reopen the paid profile"), Game) ||
        !TestTrue(TEXT("Replay can finish closing the ticket"),
                  FExpeditionRecovery::ImportDecision(*Game, Case.Run, Case.Character, EExpeditionOutcome::Extracted, 0,
                                                      Payout, Error, 1, {}, false, Elite)))
    {
        return false;
    }
    TArray<uint8> After;
    TestTrue(TEXT("No second profile commit"),
             FVerifiedLocalSave::LoadDataFromSlot(After, Case.Profile, 0) && After == Damage.Committed);
    const auto* Paid = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(After));
    TestTrue(TEXT("One receipt, one item stack and one quest credit"),
             Paid && Paid->InventoryGeneration == 1 && Paid->InventoryExtractionReceipts.Num() == 1 &&
                 Paid->InventoryExtractionReceipts.Contains(Case.Run) && Paid->QuestAccount.Marks == 2 &&
                 Paid->QuestAccount.SuccessfulRuns == 1 && Paid->Inventory.Slots.Num() == 1 &&
                 Paid->Inventory.Slots[0].ItemInstanceId == Payout.Slots[0].ItemInstanceId &&
                 Paid->Inventory.Slots[0].Quantity == 2);
    const auto* Closed = UExpeditionSessionSubsystem::ReadTicket(Case.Character, Error);
    TestTrue(TEXT("Closed for this run"),
             Closed && Closed->Expedition == Case.Run && Closed->bClosed && !Closed->bForfeited);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionDamagedTicket, "test_25d.Expedition.Json.Disk.DamagedTicket",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 客人已消耗两瓶药，旧票据仍保留三瓶。读不到最新票据时，禁止解除预留、补领或按旧数量结清。
bool FExpeditionDamagedTicket::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    FText Error;
    int64 Generation = 0;
    const FBackpackSnapshot Original = Potions(3);
    FBackpackSnapshot Remaining = Original;
    Remaining.Slots[0].Quantity = 1;
    TArray<uint8> Baseline;
    FTruncation Damage{Case.Ticket};
    if (!TestNotNull(TEXT("Create isolated guest"), Game) ||
        !TestTrue(TEXT("Save three potions"), FCharacterInventoryStore::Save(*Game, Original, 0, Generation, Error)) ||
        !TestTrue(TEXT("Capture profile"), FVerifiedLocalSave::LoadDataFromSlot(Baseline, Case.Profile, 0)) ||
        !TestTrue(TEXT("Reserve guest"),
                  UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, false, false, Error)) ||
        !TestTrue(TEXT("Initial checkpoint"), UExpeditionSessionSubsystem::SetTicketFallback(
                                                  Case.Character, Case.Run, Generation, Original, Error, 1, 0)) ||
        !TestTrue(TEXT("Latest checkpoint"), UExpeditionSessionSubsystem::SetTicketFallback(
                                                 Case.Character, Case.Run, Generation, Remaining, Error, 2, 0)) ||
        !TestTrue(TEXT("Truncate active ticket"), Damage.Inject()))
    {
        return false;
    }
    const auto* Old = Cast<UExpeditionMemberTicket>(FJsonSaveCodec::Decode(Damage.Backup));
    const auto Inspection = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Earlier ticket is history only"), Inspection.Contains(TEXT("个人票据 · 无法读取")) &&
                                                         Inspection.Contains(TEXT("同一角色的历史记录")) &&
                                                         !Inspection.Contains(TEXT("继续本次远征")));
    TestTrue(TEXT("Stale checkpoint is inspectable"),
             Old && Old->Expedition == Case.Run && Old->FallbackRevision == 1 &&
                 Old->FallbackInventory.Slots.Num() == 1 && Old->FallbackInventory.Slots[0].Quantity == 3);
    TestNull(TEXT("Do not load stale ticket"), UExpeditionSessionSubsystem::ReadTicket(Case.Character, Error));
    TestFalse(TEXT("Distinguish damage from absence"), Error.IsEmpty());
    TestTrue(TEXT("Menu cannot bypass a corrupt ticket"),
             FExpeditionEntryStatus::ReadSelected(*Game).Action == EExpeditionEntry::CheckSave);
    TestFalse(TEXT("Cannot bypass reservation"), FExpeditionRecovery::IsCharacterFree(Case.Character, Error));
    TestFalse(TEXT("Cannot open another expedition"),
              UExpeditionSessionSubsystem::SetTicket(Case.Character, FGuid::NewGuid(), false, false, Error));
    TestFalse(TEXT("Cannot import a payout"),
              FExpeditionRecovery::ImportDecision(*Game, Case.Run, Case.Character, EExpeditionOutcome::Extracted,
                                                  Generation, Remaining, Error, 0));
    TestFalse(TEXT("Cannot forfeit using stale supplies"), FExpeditionRecovery::ForfeitOffline(*Game, Case.Run, Error));
    TArray<uint8> Actual;
    if (!TestTrue(TEXT("No character write while ticket was unreadable"),
                  FVerifiedLocalSave::LoadDataFromSlot(Actual, Case.Profile, 0) && Actual == Baseline) ||
        !TestTrue(TEXT("Both ticket generations survived, remove test fault"), Damage.Undo()))
    {
        return false;
    }
    Game = Case.Reopen();
    if (!TestNotNull(TEXT("Reopen guest"), Game) ||
        !TestTrue(TEXT("Forfeit with current ticket"), FExpeditionRecovery::ForfeitOffline(*Game, Case.Run, Error)))
    {
        return false;
    }
    TestFalse(TEXT("Late payout cannot reverse forfeit"),
              FExpeditionRecovery::ImportDecision(*Game, Case.Run, Case.Character, EExpeditionOutcome::Extracted,
                                                  Generation, Original, Error, 0));
    FBackpackSnapshot Final;
    int64 FinalGeneration = 0;
    TestTrue(TEXT("Only the remaining potion is retained"),
             FCharacterInventoryStore::Load(*Game, Final, FinalGeneration, Error) &&
                 FinalGeneration == Generation + 1 && Final.Slots.Num() == 1 && Final.Slots[0].Quantity == 1 &&
                 Final.Slots[0].ItemInstanceId == Original.Slots[0].ItemInstanceId);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionUnverifiedCheckpoint,
                                 "test_25d.Expedition.Autosave.PublishedBeforeReadback",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 构造主档已经替换、旧会话尚未收到写后验证结果的窗口。只能接纳完整相同的候选，不能覆盖其他版本。
bool FExpeditionUnverifiedCheckpoint::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    if (!Game)
    {
        return false;
    }
    FText Error;
    FString Proof;
    auto* Host = NewObject<UExpeditionSessionSubsystem>(Game);
    if (!ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, Proof, Error) ||
        !Host->Open(Case.Run, 1, 741, TEXT("CheckpointReadbackQA"), Error) ||
        !Host->Admit(Case.Character, TEXT("Host"), 0, Potions(1), Error, 0, nullptr, Proof, false))
    {
        AddError(Error.ToString());
        return false;
    }
    auto Point = Host->Current()->Floor;
    Point.SafeRoom = TEXT("R01");
    ++Point.Revision;
    auto* Runtime = NewObject<UExpeditionCheckpointSave>();
    Runtime->Expedition = Case.Run;
    Runtime->SafeRoom = Point.SafeRoom;
    if (!FJsonSaveCodec::Encode(*Runtime, Point.RuntimeState, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    // 同一份上代记录派生磁盘候选，跳过内存指针更新，模拟原子替换与回读之间发生错误。
    auto* Published = DuplicateObject(Host->Current(), Game);
    Published->PreviousSafePoint = Host->Current()->Floor;
    Published->Floor = Point;
    TArray<uint8> Expected;
    TArray<uint8> Backup;
    if (!FVerifiedLocalSave::SaveGameToSlot(Published, Case.Journal, 0) ||
        !FVerifiedLocalSave::LoadDataFromSlot(Expected, Case.Journal, 0) ||
        !FVerifiedLocalSave::LoadJsonBackup(Case.Journal, 0, Backup, Error))
    {
        return false;
    }
    auto Different = Point;
    Different.SafeRoom = TEXT("R02");
    TestFalse(TEXT("Different point cannot overwrite the journal"), Host->SaveCheckpoint(Different, Error, true));
    TestFalse(TEXT("Ordinary writer retains strict comparison"), Host->SaveCheckpoint(Point, Error));
    TestEqual(TEXT("No speculative revision"), Host->Current()->Floor.Revision, Point.Revision - 1);
    TestTrue(TEXT("Recognize exact published bytes"), Host->SaveCheckpoint(Point, Error, true));
    TestTrue(TEXT("Resolved the write error"), Error.IsEmpty());
    TestEqual(TEXT("Adopted exactly one revision"), Host->Current()->Floor.Revision, Point.Revision);
    TArray<uint8> Actual;
    TestTrue(TEXT("Did not rewrite main or backup"),
             FVerifiedLocalSave::LoadDataFromSlot(Actual, Case.Journal, 0) && Actual == Expected &&
                 FVerifiedLocalSave::LoadJsonBackup(Case.Journal, 0, Actual, Error) && Actual == Backup);
    ++Point.Revision;
    TestTrue(TEXT("Next commit uses the verified bytes as its baseline"), Host->SaveCheckpoint(Point, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionDamagedJournal, "test_25d.Expedition.Json.Disk.DamagedJournal",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 已撤离但房主尚未领取，早一代日志仍为进行中。不能重开这局、改判放弃或对不可读的决定发出确认。
bool FExpeditionDamagedJournal::RunTest(const FString&)
{
    using namespace ExpeditionDamageTests;
    FIsolatedExpedition Case;
    auto* Game = Case.Create();
    if (!TestNotNull(TEXT("Create isolated host"), Game))
    {
        return false;
    }
    FText Error;
    FString Proof;
    const FString Digest = TEXT("DamagedJournalQA");
    auto* Host = NewObject<UExpeditionSessionSubsystem>(Game);
    const FBackpackSnapshot Brought = Potions(1);
    FBackpackSnapshot Returned = Brought;
    Returned.Slots[0].Quantity = 2;
    const TMap<FGuid, FBackpackSnapshot> Results{{Case.Character, Returned}};
    FTruncation Damage{Case.Journal};
    if (!TestTrue(TEXT("Create isolated member proof"),
                  ExpeditionMemberIdentity::MakeProof(*Game, Case.Run, Proof, Error)) ||
        !TestTrue(TEXT("Open run"), Host->Open(Case.Run, 1, 713, Digest, Error)) ||
        !TestTrue(TEXT("Admit host"),
                  Host->Admit(Case.Character, TEXT("Host"), 0, Brought, Error, 0, nullptr, Proof, false)) ||
        !TestTrue(TEXT("Reserve host"),
                  UExpeditionSessionSubsystem::SetTicket(Case.Character, Case.Run, true, false, Error)) ||
        !TestTrue(TEXT("Commit extraction"), Host->Decide(EExpeditionOutcome::Extracted, Results, Error)) ||
        !TestTrue(TEXT("Truncate terminal journal"), Damage.Inject()))
    {
        return false;
    }
    const auto* Old = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Damage.Backup));
    const auto Inspection = FExpeditionSaveInspection::InspectTestSlot(Case.Profile);
    TestTrue(TEXT("Never infer the terminal outcome from a backup"),
             Inspection.Contains(TEXT("日志备份 · 可读取")) && Inspection.Contains(TEXT("请找回原房主的本局记录")) &&
                 !Inspection.Contains(TEXT("继续本次远征")));
    TestTrue(TEXT("Backup is an earlier active expedition"), Old && Old->Expedition == Case.Run &&
                                                                 Old->Outcome == EExpeditionOutcome::Active &&
                                                                 Old->Members.Num() == 1);
    Game = Case.Reopen();
    if (!TestNotNull(TEXT("Reopen original host"), Game))
    {
        return false;
    }
    auto* Cold = NewObject<UExpeditionSessionSubsystem>(Game);
    TestNull(TEXT("Do not resurrect the active backup"), UExpeditionSessionSubsystem::ReadJournal(Case.Run));
    TestFalse(TEXT("Do not create or resume over damage"), Cold->Open(Case.Run, 1, 713, Digest, Error));
    TestNull(TEXT("No world state was published"), Cold->Current());
    TestFalse(TEXT("No payout without decision"),
              FExpeditionRecovery::ProcessHostRecord(*Game, Case.Run, false, Error));
    TestFalse(TEXT("Cannot replace decision with abandonment"),
              UExpeditionSessionSubsystem::AbandonAtCamp(Case.Run, Case.Character, Error));
    TestFalse(TEXT("No acknowledgement without decision"),
              UExpeditionSessionSubsystem::AcknowledgeAtCamp(Case.Run, Case.Character, Error));
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Case.Character, Error);
    const auto* Pending = FLocalCharacterIdentity::ResolveForPlay(Case.Profile, 0, Error);
    if (!TestTrue(TEXT("No delivery and no ticket closure"),
                  Ticket && !Ticket->bClosed && Ticket->Expedition == Case.Run && Pending &&
                      Pending->InventoryGeneration == 0 && Pending->InventoryExtractionReceipts.IsEmpty()) ||
        !TestTrue(TEXT("Both journal generations survived, remove test fault"), Damage.Undo()))
    {
        return false;
    }
    TestFalse(TEXT("A terminal run cannot resume either"), Cold->Open(Case.Run, 1, 713, Digest, Error));
    if (!TestTrue(TEXT("Import the original decision"),
                  FExpeditionRecovery::ProcessHostRecord(*Game, Case.Run, false, Error)) ||
        !TestTrue(TEXT("Replay acknowledged decision"),
                  FExpeditionRecovery::ProcessHostRecord(*Game, Case.Run, false, Error)))
    {
        return false;
    }
    const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Case.Run);
    TestTrue(TEXT("Acknowledged extraction survives"), Journal && Journal->Outcome == EExpeditionOutcome::Extracted &&
                                                           Journal->Members.Num() == 1 &&
                                                           Journal->Members[0].bAcknowledged);
    const auto* Paid = FLocalCharacterIdentity::ResolveForPlay(Case.Profile, 0, Error);
    TestTrue(TEXT("Exactly one payout with original identity"),
             Paid && Paid->InventoryGeneration == 1 && Paid->InventoryExtractionReceipts.Num() == 1 &&
                 Paid->InventoryExtractionReceipts.Contains(Case.Run) && Paid->Inventory.Slots.Num() == 1 &&
                 Paid->Inventory.Slots[0].Quantity == 2 &&
                 Paid->Inventory.Slots[0].ItemInstanceId == Returned.Slots[0].ItemInstanceId);
    return true;
}

#endif
