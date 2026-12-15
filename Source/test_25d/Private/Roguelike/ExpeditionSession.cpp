// 正式单人/监听房主写权威日志，角色所在机器写个人票据。两个磁盘只通过角色的幂等结算交互。
// 个人安全点：房主成功提交 → 所属控制器 RPC → ReceivePersonalCheckpoint → 本机条件写入或定时重试。
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionRecordFiles.h"
#include "Roguelike/ExpeditionSaveInspection.h"
#include "Game/MyGameInstance.h"
#include "Misc/SecureHash.h"
#include "Roguelike/ExpeditionQuests.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Roguelike/ExpeditionRuneState.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Game/JsonSaveCodec.h"
#include "Game/VerifiedLocalSave.h"
#include "Backpack/InventorySaveLock.h"
#include "Game/MyGameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerState.h"
#include "Online/RoomSubsystem.h"

namespace ExpeditionRecordFiles
{
    // 房主文件只使用稳定的远征标识。
    FString RunSlot(const FGuid& Id)
    {
        return TEXT("ExpeditionRun_") + Id.ToString(EGuidFormats::Digits);
    }

    // 票据通过角色身份定位，不借用可重复利用的选档槽号。
    FString TicketSlot(const FGuid& Id)
    {
        return TEXT("ExpeditionTicket_") + Id.ToString(EGuidFormats::Digits);
    }

    // 主档与历史备份使用相同的协议检查。
    bool IsCurrentFormat(const UExpeditionJournal* Data, const FGuid& Id)
    {
        return Data && Id.IsValid() && Data->Expedition == Id && Data->Version == 1 &&
               Data->ContentVersion == URoomSubsystem::GetContentVersion() && Data->PartySize >= 1 &&
               Data->PartySize <= 2 && Data->Members.Num() <= Data->PartySize;
    }
} // namespace ExpeditionRecordFiles

namespace
{
    using ExpeditionRecordFiles::IsCurrentFormat;
    using ExpeditionRecordFiles::RunSlot;
    using ExpeditionRecordFiles::TicketSlot;

    bool Reject(FText& Error, const TCHAR* Reason)
    {
        Error = FText::FromString(Reason);
        return false;
    }

    /** 从同一批实际字节读出要更新的房主日志，避免营地决定覆盖仍在提交的战斗结果。 */
    UExpeditionJournal* ReadForUpdate(const FGuid& Id, TArray<uint8>& Bytes, FText& Error)
    {
        UExpeditionJournal* Record = nullptr;
        if (Id.IsValid() && FVerifiedLocalSave::LoadDataFromSlot(Bytes, RunSlot(Id), 0))
        {
            Record = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Bytes));
        }
        if (!IsCurrentFormat(Record, Id))
        {
            Reject(Error, TEXT("无法读取或识别原房主远征记录，请保留角色票据。"));
            return nullptr;
        }
        return Record;
    }

    /** 在营地更新冷存档，无需载入旧楼层或替换当前正在运行的子系统会话。 */
    bool CommitOffline(UExpeditionJournal& Record, const TArray<uint8>& Original, FText& Error)
    {
        TArray<uint8> Bytes;
        if (!FJsonSaveCodec::Encode(Record, Bytes, Error))
        {
            return Reject(Error, TEXT("无法序列化远征决定。"));
        }
        return FVerifiedLocalSave::WriteJson(RunSlot(Record.Expedition), 0, Bytes, &Original, Error);
    }
} // namespace

FString UExpeditionSessionSubsystem::GetMemberNetworkIdentity(const APlayerController& Controller)
{
    FString Result;
    if (Controller.PlayerState)
    {
        AMyGameModeBase::ResolveStablePlayerIdForLogin({}, Controller.PlayerState->GetUniqueId(), Result);
    }
    return Result;
}

bool UExpeditionSessionSubsystem::AbandonAtCamp(const FGuid& Id, const FGuid& HostCharacter, FText& Error)
{
    const auto* Ticket = ReadTicket(HostCharacter, Error);
    if (!Ticket || !Ticket->bHost || Ticket->bClosed || Ticket->Expedition != Id)
    {
        return Reject(Error, TEXT("只能从原房主角色的活动票据终止远征。"));
    }
    TArray<uint8> OriginalBytes;
    auto* Record = ReadForUpdate(Id, OriginalBytes, Error);
    if (!Record)
    {
        return false;
    }
    if (Record->Outcome != EExpeditionOutcome::Active)
    {
        return true;
    }
    Record->Outcome = EExpeditionOutcome::Abandoned;
    for (auto& Member : Record->Members)
    {
        const auto* AtCheckpoint = Record->Floor.AbandonReturns.Find(Member.Character);
        if (Record->Floor.Revision > 0 && !AtCheckpoint)
        {
            return Reject(Error, TEXT("安全点缺少成员的消耗记录，已保留远征供恢复。"));
        }
        Member.Returned = AtCheckpoint ? *AtCheckpoint : Member.Brought;
        const int32* Balance = Record->Floor.AbandonOrbBalances.Find(Member.Character);
        if ((Balance && (*Balance < 0 || *Balance > Member.BroughtOrbs)) ||
            (!Balance && Record->Floor.Revision > 0 && Member.BroughtOrbs > 0))
        {
            return Reject(Error, TEXT("安全点缺少该角色的带入元素球结算。"));
        }
        Member.ReturnedOrbs = Balance ? *Balance : Member.BroughtOrbs;
    }
    return CommitOffline(*Record, OriginalBytes, Error);
}

bool UExpeditionSessionSubsystem::AcknowledgeAtCamp(const FGuid& Id, const FGuid& Character, FText& Error)
{
    TArray<uint8> OriginalBytes;
    auto* Record = ReadForUpdate(Id, OriginalBytes, Error);
    if (!Record || Record->Outcome == EExpeditionOutcome::Active)
    {
        return Reject(Error, TEXT("原远征还没有可确认的决定。"));
    }
    for (auto& Member : Record->Members)
    {
        if (Member.Character == Character)
        {
            if (Member.bAcknowledged)
            {
                return true;
            }
            Member.bAcknowledged = true;
            return CommitOffline(*Record, OriginalBytes, Error);
        }
    }
    return Reject(Error, TEXT("找不到该角色的个人收据。"));
}

// 营地需要确认时同时保留所见原文摘要，普通读取只验证身份和版本，不额外计算摘要。
const UExpeditionJournal* UExpeditionSessionSubsystem::ReadJournal(const FGuid& Id, FString* OutDigest)
{
    if (OutDigest)
    {
        TArray<uint8> Bytes;
        FText Error;
        const auto* Record = ReadForUpdate(Id, Bytes, Error);
        *OutDigest = Record ? FSHA1::HashBuffer(Bytes.GetData(), Bytes.Num()).ToString() : FString();
        return Record;
    }
    const auto* Data =
        Id.IsValid() ? Cast<UExpeditionJournal>(FVerifiedLocalSave::LoadGameFromSlot(RunSlot(Id), 0)) : nullptr;
    return IsCurrentFormat(Data, Id) ? Data : nullptr;
}

// 读取已有日志时保留原字节。新版 JSON 或旧 GVAS 解码失败都要中止恢复，不能创建同名新局。
bool UExpeditionSessionSubsystem::Open(const FGuid& Id, int32 PartySize, int32 Seed, const FString& Digest,
                                       FText& Error, int32 Floor, bool bRequireRecord, const FExpeditionFloorContent* Content)
{
    if (!Id.IsValid() || PartySize < 1 || PartySize > 2 || Digest.IsEmpty())
    {
        return Reject(Error, TEXT("远征人数或楼层清单无效。"));
    }
    Original.Reset();
    Journal = nullptr;
    if (FVerifiedLocalSave::DoesSaveGameExist(RunSlot(Id), 0))
    {
        if (!FVerifiedLocalSave::LoadDataFromSlot(Original, RunSlot(Id), 0))
        {
            return Reject(Error, TEXT("无法读取房主的远征记录。"));
        }
        auto* Data = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Original));
        if (!IsCurrentFormat(Data, Id) || Data->PartySize != PartySize || Data->Outcome != EExpeditionOutcome::Active ||
            (Data->DestinationFloor != 0
                 ? Data->DestinationFloor != Floor || Data->DestinationSeed != Seed
                 : Data->Floor.Number != Floor || Data->Floor.Seed != Seed || Data->Floor.LayoutDigest != Digest))
        {
            return Reject(Error, TEXT("远征版本、队伍或地形不匹配，或本局已有结算。"));
        }
        Journal = Data;
        return true;
    }
    if (Floor != 1 || bRequireRecord)
    {
        return Reject(Error, TEXT("恢复时找不到原房主记录，请在营地核对存档。"));
    }
    auto* Data = NewObject<UExpeditionJournal>(this);
    Data->Expedition = Id;
    Data->ContentVersion = URoomSubsystem::GetContentVersion();
    Data->PartySize = PartySize;
    Data->Floor.Seed = Seed;
    Data->Floor.LayoutDigest = Digest;
    if (Content)
    {
        Data->Floor.Content = *Content;
    }
    return Publish(Data, Error);
}

// 仅在整份日志核验成功后推进内存会话和下次提交的比较基线。失败时仍可重试当前安全点。
bool UExpeditionSessionSubsystem::Publish(UExpeditionJournal* Next, FText& Error, bool bVerifyCheckpoint)
{
    TArray<uint8> Bytes;
    if (!Next || !FJsonSaveCodec::Encode(*Next, Bytes, Error))
    {
        return Reject(Error, TEXT("无法序列化远征记录。"));
    }
    const TArray<uint8>* Expected = Original.IsEmpty() ? nullptr : &Original;
    if (!FVerifiedLocalSave::WriteJson(RunSlot(Next->Expedition), 0, Bytes, Expected, Error))
    {
        // 原子替换可能已成功，而写后回读暂时失败。只接纳全日志逐字节相同的结果。
        // 不能用最新磁盘内容更新旧基线后强写，否则会覆盖另一进程的终局或新一代进度。
        TArray<uint8> CurrentBytes;
        if (!bVerifyCheckpoint || !Expected ||
            !FVerifiedLocalSave::LoadDataFromSlot(CurrentBytes, RunSlot(Next->Expedition), 0) || CurrentBytes != Bytes)
        {
            return false;
        }
        Error = FText::GetEmpty();
    }
    Journal = Next;
    Original = MoveTemp(Bytes);
    return true;
}

const FExpeditionMemberRecord* UExpeditionSessionSubsystem::FindMember(const FGuid& Id) const
{
    return Journal ? Journal->Members.FindByPredicate(
                         [Id](const FExpeditionMemberRecord& Member)
                         {
                             return Member.Character == Id;
                         })
                   : nullptr;
}

bool UExpeditionSessionSubsystem::Admit(const FGuid& Id, const FString& NetworkIdentity, int64 Generation,
                                        const FBackpackSnapshot& Inventory, FText& Error, int32 BroughtOrbs,
                                        const FExpeditionCharacterBuild* Build, const FString& Proof, bool bVerifiedLegacyHost)
{
    if (!Journal || !Id.IsValid() || !ExpeditionMemberIdentity::IsProof(Proof) || Generation < 0 || BroughtOrbs < 0 ||
        BroughtOrbs > FExpeditionRuneState::MaxBalance || Journal->Outcome != EExpeditionOutcome::Active)
    {
        return Reject(Error, TEXT("角色或远征已失效。"));
    }
    if (const auto* Existing = FindMember(Id))
    {
        if (Existing->InventoryGeneration == Generation &&
            ExpeditionMemberIdentity::Matches(*Existing, Proof, NetworkIdentity, bVerifiedLegacyHost) &&
            Existing->BroughtOrbs == BroughtOrbs)
        {
            if (Existing->MemberProof.IsEmpty())
            {
                // 首次成功恢复旧成员后，下一次进程重启也可以用本机角色凭据。
                const int32 Index = Existing - Journal->Members.GetData();
                auto* Upgraded = DuplicateObject(Journal.Get(), this);
                Upgraded->Members[Index].MemberProof = Proof;
                return Publish(Upgraded, Error);
            }
            return true;
        }
        return Reject(Error, TEXT("角色背包已被另一局修改，请先处理原有远征。"));
    }
    if (Journal->Members.Num() >= Journal->PartySize || Journal->Floor.Revision > 0)
    {
        return Reject(Error, TEXT("远征名单已锁定。"));
    }
    auto* Next = DuplicateObject(Journal.Get(), this);
    auto& Member = Next->Members.AddDefaulted_GetRef();
    Member.Character = Id;
    Member.NetworkIdentity = NetworkIdentity;
    Member.MemberProof = Proof;
    if (Build)
    {
        Member.CharacterBuild = *Build;
    }
    Member.InventoryGeneration = Generation;
    Member.Brought = Inventory;
    Member.BroughtOrbs = BroughtOrbs;
    return Publish(Next, Error);
}

bool UExpeditionSessionSubsystem::SaveCheckpoint(const FExpeditionFloorCheckpoint& Point, FText& Error, bool bRetry)
{
    if (!Journal || Journal->Outcome != EExpeditionOutcome::Active || Journal->Members.Num() != Journal->PartySize ||
        Point.SafeRoom.IsNone() || Point.RuntimeState.IsEmpty() || Point.LayoutDigest.IsEmpty() ||
        (Journal->DestinationFloor != 0
             ? Point.Number != Journal->DestinationFloor || Point.Seed != Journal->DestinationSeed
             : Point.Number != Journal->Floor.Number || Point.Seed != Journal->Floor.Seed ||
                   Point.LayoutDigest != Journal->Floor.LayoutDigest) ||
        Point.Revision <= 0 || Point.Revision - 1 != Journal->Floor.Revision)
    {
        return Reject(Error, TEXT("安全点与当前远征代次不符。"));
    }
    // 历史调用可保留空表，已有非零带入余额的角色必须由本次安全点明确给出失败退回额。
    if (Point.AbandonOrbBalances.Num() > Journal->Members.Num())
    {
        return Reject(Error, TEXT("安全点包含多余的元素球账户。"));
    }
    for (const auto& Member : Journal->Members)
    {
        const int32* Balance = Point.AbandonOrbBalances.Find(Member.Character);
        if ((Balance && (*Balance < 0 || *Balance > Member.BroughtOrbs)) ||
            (!Balance && (Member.BroughtOrbs > 0 || !Point.AbandonOrbBalances.IsEmpty())))
        {
            return Reject(Error, TEXT("安全点的个人元素球消耗与出发时不符。"));
        }
    }
    auto* Next = DuplicateObject(Journal.Get(), this);
    Next->PreviousSafePoint = Point.Number == Journal->Floor.Number ? Journal->Floor : FExpeditionFloorCheckpoint{};
    Next->bRestoreFailed = false;
    Next->Floor = Point;
    Next->DestinationFloor = 0;
    Next->DestinationSeed = 0;
    Next->DestinationContent = {};
    return Publish(Next, Error, bRetry);
}

bool UExpeditionSessionSubsystem::StartNextFloor(int32 NextSeed, FText& Error)
{
    if (!Journal || Journal->Floor.Number != 1 || Journal->Floor.Revision <= 0 || Journal->DestinationFloor ||
        Journal->Outcome != EExpeditionOutcome::Active)
    {
        return Reject(Error, TEXT("当前安全点无法继续深入。"));
    }
    auto* Next = DuplicateObject(Journal.Get(), this);
    Next->DestinationFloor = Journal->Floor.Number + 1;
    if (!GetDefault<UExpeditionGuideSettings>()->CaptureFloorContent(
            Next->DestinationFloor, Next->DestinationContent, Next->Floor.Content.bVeteranBounty))
    {
        return Reject(Error, TEXT("目的地区尚未配置，保留当前安全点。"));
    }
    Next->DestinationSeed = NextSeed;
    return Publish(Next, Error);
}

void UExpeditionSessionSubsystem::NoteRestoreFailure()
{
    if (!Journal || Journal->bRestoreFailed || Journal->Outcome != EExpeditionOutcome::Active ||
        Journal->DestinationFloor || Journal->PreviousSafePoint.RuntimeState.IsEmpty())
    {
        return;
    }
    auto* Next = DuplicateObject(Journal.Get(), this);
    Next->bRestoreFailed = true;
    FText Error;
    if (!Publish(Next, Error))
    {
        UE_LOG(LogTemp, Warning, TEXT("Expedition restore marker: %s"), *Error.ToString());
    }
}

// 原房主在营地二次确认后复查，旧确认不能跨越新的结算、凭据替换或同代次的文件修改。
bool UExpeditionSessionSubsystem::UsePreviousCheckpoint(const UMyGameInstance& Game, FGuid Run, int64 FailedRevision,
                                                        const FString& ReviewedDigest, FText& Error)
{
    const FGuid CharacterId = Game.SelectedCharacterId;
    if (!CharacterId.IsValid() || ReviewedDigest.IsEmpty())
    {
        return Reject(Error, TEXT("请重新选择原房主角色并打开远征记录。"));
    }
    FSystemWideCriticalSection Guard(InventorySaveLock::CharacterInventory(CharacterId));
    if (!Guard.IsValid())
    {
        return Reject(Error, TEXT("角色正在保存，请稍后重新打开记录。"));
    }
    const auto* Ticket = ReadTicket(CharacterId, Error);
    if (!Ticket || !Ticket->bHost || Ticket->bClosed || Ticket->Expedition != Run)
    {
        return Reject(Error, TEXT("只有此远征的房主角色能恢复上一安全点。"));
    }
    TArray<uint8> OriginalBytes;
    auto* Record = ReadForUpdate(Run, OriginalBytes, Error);
    if (!Record || Record->Floor.Revision != FailedRevision ||
        FSHA1::HashBuffer(OriginalBytes.GetData(), OriginalBytes.Num()).ToString() != ReviewedDigest ||
        !FExpeditionSaveInspection::CanReviewPrevious(Game, *Ticket, *Record))
    {
        return Reject(Error, TEXT("可恢复的安全点已变化，请重新打开记录。"));
    }
    Record->Floor = MoveTemp(Record->PreviousSafePoint);
    Record->PreviousSafePoint = {};
    // 内容退回一代，发布号始终向前，客人的旧到达消息不能覆盖恢复结果。
    Record->Floor.Revision = FailedRevision + 1;
    Record->bRestoreFailed = false;
    return CommitOffline(*Record, OriginalBytes, Error);
}

bool UExpeditionSessionSubsystem::Decide(EExpeditionOutcome Outcome, const TMap<FGuid, FBackpackSnapshot>& Returned,
                                         FText& Error, const TMap<FGuid, FExpeditionDebrief>* Reports,
                                         const TMap<FGuid, FExpeditionReturnRewards>* Rewards)
{
    if (!Journal || !IsTerminalExpeditionOutcome(Outcome))
    {
        return Reject(Error, TEXT("没有可结算的远征。"));
    }
    if (Journal->Outcome != EExpeditionOutcome::Active)
    {
        return Journal->Outcome == Outcome || Reject(Error, TEXT("远征已经按其他结果结算。"));
    }
    if (Journal->Members.Num() != Journal->PartySize || Returned.Num() != Journal->Members.Num())
    {
        return Reject(Error, TEXT("尚未收齐成员的结算清单。"));
    }
    auto* Next = DuplicateObject(Journal.Get(), this);
    for (auto& Member : Next->Members)
    {
        const auto* Snapshot = Returned.Find(Member.Character);
        if (!Snapshot)
        {
            return Reject(Error, TEXT("缺少该角色的结算清单。"));
        }
        Member.Returned = *Snapshot;
        if (Rewards)
        {
            const auto* Payout = Rewards->Find(Member.Character);
            // 先在候选日志验证个人凭证。任何成员的非法面值或失败收益都不允许进入重放通路。
            if (!Payout || !ExpeditionQuests::IsValidMask(Payout->QuestMask) || !Payout->EventReward.IsValid() ||
                (Outcome != EExpeditionOutcome::Extracted &&
                 (Payout->QuestMask != 0 || !Payout->EventReward.IsEmpty())) ||
                Payout->Orbs < 0 || Payout->Orbs > FExpeditionRuneState::MaxBalance ||
                Payout->PendingTrophies.Num() > 2 ||
                Payout->PendingTrophies.ContainsByPredicate(
                    [](const FPrimaryAssetId& Id)
                    {
                        return !Id.IsValid();
                    }) ||
                (Outcome != EExpeditionOutcome::Extracted &&
                 (Payout->Orbs > Member.BroughtOrbs || !Payout->PendingTrophies.IsEmpty())))
            {
                return Reject(Error, TEXT("个人奖励清单与该角色的远征结果不符。"));
            }
            Member.ReturnedOrbs = Payout->Orbs;
            Member.QuestMask = Payout->QuestMask;
            Member.EventReward = Payout->EventReward;
            Member.PendingTrophies = Payout->PendingTrophies;
        }
        if (const auto* Report = Reports ? Reports->Find(Member.Character) : nullptr)
        {
            Member.Debrief = *Report;
        }
    }
    Next->Outcome = Outcome;
    return Publish(Next, Error);
}

bool UExpeditionSessionSubsystem::AdvanceCampQuest(const FGuid& Id, FName Resident, int32 NextStep, FText& Error)
{
    const auto* Member = FindMember(Id);
    if (!Member || Journal->Outcome != EExpeditionOutcome::Active)
    {
        return Reject(Error, TEXT("当前角色未加入活动远征。"));
    }
    const int32 Index = static_cast<int32>(Member - Journal->Members.GetData());
    auto* Next = DuplicateObject(Journal.Get(), this);
    auto& Changed = Next->Members[Index];
    if (Resident.IsNone())
    {
        if (NextStep != Member->RunePuzzleStep + 1 || NextStep < 1 || NextStep > 2)
        {
            return Reject(Error, TEXT("元素机关步骤已经改变。"));
        }
        Changed.RunePuzzleStep = NextStep;
    }
    else
    {
        if (Resident != TEXT("Smith") && Resident != TEXT("Cartographer") && Resident != TEXT("RuneTutor"))
        {
            return Reject(Error, TEXT("未知的营地居民。"));
        }
        if (Member->RescuedResidents.Contains(Resident))
        {
            return true;
        }
        if (Resident == TEXT("RuneTutor") && Changed.RunePuzzleStep != 2)
        {
            return Reject(Error, TEXT("需先完成元素机关。"));
        }
        Changed.RescuedResidents.Add(Resident);
        if (Resident == TEXT("Cartographer"))
        {
            Changed.SurveySeed = Journal->Floor.Seed;
        }
    }
    return Publish(Next, Error);
}

bool UExpeditionSessionSubsystem::Acknowledge(const FGuid& Id, FText& Error)
{
    const auto* Member = FindMember(Id);
    if (!Member || Journal->Outcome == EExpeditionOutcome::Active)
    {
        return Reject(Error, TEXT("未找到这名队员的已提交结算。"));
    }
    if (Member->bAcknowledged)
    {
        return true;
    }
    const int32 Index = static_cast<int32>(Member - Journal->Members.GetData());
    auto* Next = DuplicateObject(Journal.Get(), this);
    Next->Members[Index].bAcknowledged = true;
    return Publish(Next, Error);
}

// 只有从未写票据时才允许以空记录继续；存在但不可读的票据必须阻止重复出征和结算。
const UExpeditionMemberTicket* UExpeditionSessionSubsystem::ReadTicket(const FGuid& Character, FText& Error)
{
    Error = FText::GetEmpty();
    if (!Character.IsValid() || !FVerifiedLocalSave::DoesSaveGameExist(TicketSlot(Character), 0))
    {
        return nullptr;
    }
    const auto* Ticket =
        Cast<UExpeditionMemberTicket>(FVerifiedLocalSave::LoadGameFromSlot(TicketSlot(Character), 0));
    if (!Ticket || Ticket->Character != Character || !Ticket->Expedition.IsValid())
    {
        Reject(Error, TEXT("个人远征票据损坏，请保留原档。"));
        return nullptr;
    }
    return Ticket;
}

// 在角色所在机器创建或关闭个人票据，重复确认同一决定时保留已落盘的结果。
bool UExpeditionSessionSubsystem::SetTicket(const FGuid& Character, const FGuid& Run, bool bHost, bool bClose,
                                            FText& Error, bool bForfeit, bool bFinalGuardian)
{
    if (!Character.IsValid() || !Run.IsValid() || (bForfeit && !bClose) || (bFinalGuardian && (!bClose || bForfeit)))
    {
        return Reject(Error, TEXT("远征票据身份无效。"));
    }
    const FString Slot = TicketSlot(Character);
    TArray<uint8> Previous;
    UExpeditionMemberTicket* Prior = nullptr;
    bool bVeteran = bFinalGuardian;
    if (FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
    {
        auto* Old = FVerifiedLocalSave::LoadDataFromSlot(Previous, Slot, 0)
                        ? Cast<UExpeditionMemberTicket>(FJsonSaveCodec::Decode(Previous))
                        : nullptr;
        if (!Old || Old->Character != Character || (!Old->bClosed && Old->Expedition != Run) ||
            (bClose && Old->Expedition != Run))
        {
            return Reject(Error, TEXT("请先在营地处理此角色原有的远征票据。"));
        }
        bVeteran |= Old->CanLeadBounty();
        if (Old->Expedition == Run)
        {
            Prior = Old;
            if (Old->bHost != bHost || (Old->bClosed && !bClose))
            {
                return Reject(Error, TEXT("这张票据已经终止或本机身份不符。"));
            }
            if (Old->bClosed == bClose && !(bFinalGuardian && !Old->CanLeadBounty() && !Old->bForfeited))
            {
                return Old->bForfeited == bForfeit || Reject(Error, TEXT("此角色已按其他决定关闭远征票据。"));
            }
        }
    }
    else if (bClose)
    {
        return Reject(Error, TEXT("没有可关闭的远征票据。"));
    }
    auto* Ticket = Prior ? DuplicateObject(Prior, GetTransientPackage()) : NewObject<UExpeditionMemberTicket>();
    Ticket->Character = Character;
    Ticket->Expedition = Run;
    Ticket->bHost = bHost;
    Ticket->bClosed = bClose;
    Ticket->bForfeited = bForfeit;
    Ticket->bVeteranBounty = bVeteran;
    TArray<uint8> Bytes;
    if (!FJsonSaveCodec::Encode(*Ticket, Bytes, Error))
    {
        return Reject(Error, TEXT("无法序列化个人远征票据。"));
    }
    return FVerifiedLocalSave::WriteJson(Slot, 0, Bytes, Previous.IsEmpty() ? nullptr : &Previous, Error);
}

// 战报只随本角色本局的票据写入，顺序较晚的重复通知不会覆盖首次提交。
bool UExpeditionSessionSubsystem::StoreDebrief(FGuid CharacterId, FGuid ExpeditionId, const FExpeditionDebrief& Report,
                                               FText& Error)
{
    if (Report.Floor <= 0)
    {
        return true;
    }
    const FString Slot = TicketSlot(CharacterId);
    TArray<uint8> CurrentBytes;
    auto* Ticket = FVerifiedLocalSave::LoadDataFromSlot(CurrentBytes, Slot, 0)
                       ? Cast<UExpeditionMemberTicket>(FJsonSaveCodec::Decode(CurrentBytes))
                       : nullptr;
    if (!Ticket || Ticket->Character != CharacterId || Ticket->Expedition != ExpeditionId || Ticket->bForfeited)
    {
        return Reject(Error, TEXT("个人战报与当前远征记录不符。"));
    }
    if (Ticket->Debrief.Floor > 0)
    {
        return true;
    }
    Ticket->Debrief = Report;
    TArray<uint8> Bytes;
    return FJsonSaveCodec::Encode(*Ticket, Bytes, Error) &&
           FVerifiedLocalSave::WriteJson(Slot, 0, Bytes, &CurrentBytes, Error);
}

// 记录角色可在失联后结算的保底库存，与关闭票据共用决策锁并按实际文件内容校验。
bool UExpeditionSessionSubsystem::SetTicketFallback(const FGuid& Character, const FGuid& Run, int64 Generation,
                                                    const FBackpackSnapshot& Snapshot, FText& Error, int64 Revision,
                                                    int32 ProtectedOrbs)
{
    bool bRetry = false;
    return WritePersonalCheckpoint(Character, Run, Generation, Snapshot, Error, Revision, ProtectedOrbs, bRetry);
}

// 每次重试都从本机重新读取活动票据，不能用之前缓存的整张票据覆盖战报或已经完成的结算。
bool UExpeditionSessionSubsystem::WritePersonalCheckpoint(const FGuid& Character, const FGuid& Run, int64 Generation,
                                                          const FBackpackSnapshot& Snapshot, FText& Error,
                                                          int64 Revision, int32 ProtectedOrbs, bool& bRetry)
{
    Error = FText::GetEmpty();
    bRetry = false;
    if (!Character.IsValid() || !Run.IsValid() || Generation < 0 || Revision < 0 || Snapshot.Capacity <= 0 ||
        ProtectedOrbs < INDEX_NONE || ProtectedOrbs > FExpeditionRuneState::MaxBalance)
    {
        return Reject(Error, TEXT("个人安全点清单无效。"));
    }
    FSystemWideCriticalSection Decision(
        InventorySaveLock::Name(TEXT("Test25D_ExpeditionDecision_"), Character.ToString()));
    if (!Decision.IsValid())
    {
        bRetry = true;
        return Reject(Error, TEXT("该角色正在关闭票据，请重新查询最新安全点或终局。"));
    }
    TArray<uint8> Before;
    const FString Slot = TicketSlot(Character);
    if (!FVerifiedLocalSave::LoadDataFromSlot(Before, Slot, 0))
    {
        bRetry = true;
        return Reject(Error, TEXT("暂时无法读取本机个人票据。"));
    }
    auto* Ticket = Cast<UExpeditionMemberTicket>(FJsonSaveCodec::Decode(Before));
    if (!Ticket || Ticket->Character != Character || Ticket->Expedition != Run || Ticket->bClosed ||
        (Ticket->FallbackGeneration >= 0 && Ticket->FallbackGeneration != Generation))
    {
        return Reject(Error, TEXT("安全点库存与当前活动票据不符。"));
    }
    if (Ticket->FallbackGeneration >= 0 && Ticket->FallbackRevision >= Revision)
    {
        return true;
    }
    Ticket->FallbackRevision = Revision;
    Ticket->FallbackGeneration = Generation;
    Ticket->FallbackInventory = Snapshot;
    Ticket->FallbackOrbs = ProtectedOrbs;
    TArray<uint8> Bytes;
    if (!FJsonSaveCodec::Encode(*Ticket, Bytes, Error))
    {
        return Reject(Error, TEXT("无法保存个人安全点库存。"));
    }
    bRetry = !FVerifiedLocalSave::WriteJson(Slot, 0, Bytes, &Before, Error);
    return !bRetry;
}

// 可靠 RPC 仍可能在跨图恢复时重发。已知更新的一份尚未落盘时，旧消息不能替换或清除它。
bool UExpeditionSessionSubsystem::ReceivePersonalCheckpoint(const FGuid& Character, const FGuid& Run, int64 Generation,
                                                            const FBackpackSnapshot& Snapshot, FText& Error,
                                                            int64 Revision, int32 ProtectedOrbs)
{
    const auto Key = TPair<FGuid, FGuid>(Character, Run);
    const auto* Pending = PendingPersonalSaves.Find(Key);
    if (Pending && (Generation != Pending->Generation || Revision <= Pending->Revision))
    {
        return Reject(Error, TEXT("已保留较新的个人安全点，未应用旧清单。"));
    }
    bool bRetry = false;
    if (WritePersonalCheckpoint(Character, Run, Generation, Snapshot, Error, Revision, ProtectedOrbs, bRetry))
    {
        PendingPersonalSaves.Remove(Key);
        return true;
    }
    if (bRetry)
    {
        PendingPersonalSaves.Add(Key, FPersonalCheckpoint{Generation, Revision, ProtectedOrbs, Snapshot});
        if (!PersonalSaveTicker.IsValid())
        {
            PersonalSaveTicker = FTSTicker::GetCoreTicker().AddTicker(
                FTickerDelegate::CreateUObject(this, &UExpeditionSessionSubsystem::RetryPersonalSaves), 2.f);
        }
    }
    return false;
}

// 本机查询不会触发新写入，远端玩家也不会收到这项磁盘状态。
int64 UExpeditionSessionSubsystem::PendingPersonalRevision(const FGuid& Character, const FGuid& Run) const
{
    const auto* Pending = PendingPersonalSaves.Find(TPair<FGuid, FGuid>(Character, Run));
    return Pending ? Pending->Revision : INDEX_NONE;
}

// 仅重试原有清单。票据已经完成、换局或出现不匹配时停止，禁止重开旧票据。
void UExpeditionSessionSubsystem::FlushPersonalCheckpoints()
{
    for (auto It = PendingPersonalSaves.CreateIterator(); It; ++It)
    {
        const auto& Point = It.Value();
        FText Error;
        bool bRetry = false;
        WritePersonalCheckpoint(It.Key().Key, It.Key().Value, Point.Generation, Point.Snapshot, Error, Point.Revision,
                                Point.ProtectedOrbs, bRetry);
        if (!bRetry)
        {
            It.RemoveCurrent();
        }
    }
}

// 核心计时器随游戏实例跨过地图切换。返回 false 自动解绑，避免空闲时持续访问磁盘。
bool UExpeditionSessionSubsystem::RetryPersonalSaves(float)
{
    FlushPersonalCheckpoints();
    if (PendingPersonalSaves.IsEmpty())
    {
        PersonalSaveTicker.Reset();
        return false;
    }
    return true;
}

// 正常退出时尽力提交剩余清单。无法写入时不虚构成功，也不绕过决策锁。
void UExpeditionSessionSubsystem::Deinitialize()
{
    FTSTicker::GetCoreTicker().RemoveTicker(PersonalSaveTicker);
    PersonalSaveTicker.Reset();
    FlushPersonalCheckpoints();
    PendingPersonalSaves.Reset();
    Journal = nullptr;
    Original.Reset();
    Super::Deinitialize();
}
