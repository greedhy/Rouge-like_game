// 调用链：营地存档页 → 创建、核对与预检共用 Collect → 锁定来源 → 核实本机角色、活动票据与结算。
// 仅游戏线程同步运行。来源原件始终只读，成员密钥不随快照保存，也不从快照驱动角色入账。
#include "Roguelike/ExpeditionCampSnapshot.h"

#include "Backpack/InventorySaveLock.h"
#include "Engine/World.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "Hash/Blake3.h"
#include "Kismet/GameplayStatics.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/ExpeditionCampSnapshotInternal.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"
#include "Roguelike/ExpeditionEntryStatus.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Roguelike/ExpeditionRecordFiles.h"
#include "Roguelike/ExpeditionSession.h"

namespace ExpeditionCampSnapshot
{
    /** 所有拒绝均向当前角色返回可展示的原因，不在界面打印密钥、路径或他人身份。 */
    bool Reject(FText& Message, const TCHAR* Reason)
    {
        Message = FText::FromString(Reason);
        return false;
    }

    /** 入口再次验证选角和地图状态。即使旧页面委托迟到，也不在战斗、联机或建立房间时创建快照。 */
    bool IsLocalCamp(const UMyGameInstance& Game)
    {
        if (!IsInGameThread() || !Game.SelectedCharacterId.IsValid())
        {
            return false;
        }
        const UWorld* World = Game.GetWorld();
#if WITH_DEV_AUTOMATION_TESTS
        // 无世界的磁盘自动化只允许自己的随机槽，不给正式角色槽放宽地图条件。
        if (!World && Game.LoadSlotName.StartsWith(TEXT("CampSnapshotQA_")))
        {
            return true;
        }
#endif
        const auto* Rooms = Game.GetSubsystem<URoomSubsystem>();
        return World && World->GetNetMode() == NM_Standalone && Rooms && Rooms->State == ERoomFlowState::Idle &&
               (UGameplayStatics::GetCurrentLevelName(World, true) == TEXT("LoadMenu") ||
                UGameplayStatics::GetCurrentLevelName(World, true) == TEXT("L_Sanctuary")) && Game.LoadSlotIndex >= 0 &&
               Game.LoadSlotIndex < 3 && Game.LoadSlotName == FString::Printf(TEXT("LoadSlot_%d"), Game.LoadSlotIndex);
    }

    /** 逐文件校验完整原文，检测截断、混用及静默改动；摘要不用于签名或联网授权。 */
    FString Hash(const TArray<uint8>& Bytes)
    {
        FBlake3 Hasher;
        Hasher.Update(Bytes.GetData(), Bytes.Num());
        const FBlake3Hash Digest = Hasher.Finalize();
        return BytesToHex(Digest.GetBytes(), sizeof(Digest.GetBytes()));
    }

    /** 角色档和票据决定依赖的槽名。初读后会对同一批文件加锁并再比原字节。 */
    bool ReadFile(const FString& Slot, FCampSnapshotFile& Row, FText& Error)
    {
        if (Slot.IsEmpty() || !FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
        {
            return true;
        }
        if (!FVerifiedLocalSave::LoadDataFromSlot(Row.Bytes, Slot, 0))
        {
            return Reject(Error, TEXT("部分存档不可读或只剩备份，请在选档页核对原件。"));
        }
        Row.bPresent = true;
        Row.Size = Row.Bytes.Num();
        Row.Digest = Hash(Row.Bytes);
        return true;
    }

    /** 先校验固定清单和每份字节，再按来源严格区分缺失、损坏和类型不符。 */
    template <typename T> bool DecodeFile(const FCampSnapshotFile& File, const T*& Out)
    {
        Out = nullptr;
        if (!File.bPresent)
        {
            return File.Size == 0 && File.Bytes.IsEmpty() && File.Digest.IsEmpty();
        }
        if (File.Bytes.IsEmpty() || File.Size != File.Bytes.Num() || File.Digest != Hash(File.Bytes))
        {
            return false;
        }
        Out = Cast<T>(FJsonSaveCodec::Decode(File.Bytes));
        return Out != nullptr;
    }

    /** 只接受本角色已关闭的票据。没有出发过的全新角色允许没有票据、营地和收据。 */
    bool CheckTicket(const FRecords& Data, FText& Error)
    {
        const auto& Player = *Data.Character;
        const auto* Local = Data.Participation;
        if (!Local)
        {
            return (!Data.Decision && Player.InventoryExtractionReceipts.IsEmpty()) ||
                   Reject(Error, TEXT("缺少与角色收据对应的远征票据，请核对原件。"));
        }
        if (!Local->bClosed)
        {
            return Reject(Error, TEXT("远征尚未结束或结算尚未确认，请先处理营地的远征记录。"));
        }
        if (Local->Character != Player.CharacterId || !Local->Expedition.IsValid() ||
            Local->FallbackGeneration < INDEX_NONE || Local->FallbackRevision < 0 ||
            (Local->bHost && Local->bForfeited) || Local->bHost != (Data.Decision != nullptr))
        {
            return Reject(Error, TEXT("远征票据、角色或房主日志不匹配，请保留原件。"));
        }
        const auto* Receipt = Player.InventoryExtractionReceipts.Find(Local->Expedition);
        if (Receipt)
        {
            // 已关闭后可以继续购物和整理仓库。仅比较当时的出发代次，不能要求现在的背包仍是结算时的背包。
            if ((Local->FallbackGeneration >= 0 && Local->FallbackGeneration != Receipt->BaselineGeneration) ||
                Local->bForfeited != Receipt->bOfflineForfeit)
            {
                return Reject(Error, TEXT("个人收据与远征票据的出发代次或放弃记录不符。"));
            }
            for (const auto& Pair : Player.InventoryExtractionReceipts)
            {
                if (Pair.Value.BaselineGeneration > Receipt->BaselineGeneration)
                {
                    return Reject(Error, TEXT("此角色已有更新的远征收据，当前票据属于较早的远征。"));
                }
            }
        }
        else if (!Local->bHost && (!Local->bForfeited || Local->FallbackGeneration != INDEX_NONE))
        {
            return Reject(Error, TEXT("远征票据已关闭，但缺少本角色的结算收据。"));
        }
        if (FExpeditionEntryStatus::Resolve(Player, Local, Data.Decision).Action != EExpeditionEntry::Free)
        {
            return Reject(Error, TEXT("仍有待确认的远征结果，请先处理远征记录。"));
        }
        return true;
    }

    /** 房主只核对本机持有的权威决定，不能从客人的同名文件推断原房主已确认。 */
    bool CheckDecision(const FRecords& Data, FText& Error)
    {
        if (!Data.Decision)
        {
            return true;
        }
        const auto& Journal = *Data.Decision;
        const auto& Local = *Data.Participation;
        if (!ExpeditionRecordFiles::IsCurrentFormat(&Journal, Local.Expedition) ||
            !IsTerminalExpeditionOutcome(Journal.Outcome) || Local.FallbackRevision > Journal.Floor.Revision)
        {
            return Reject(Error, TEXT("房主远征日志尚未结算，或版本与个人票据不符。"));
        }
        const auto* Receipt = Data.Character->InventoryExtractionReceipts.Find(Local.Expedition);
        const FExpeditionMemberRecord* Owner = nullptr;
        TSet<FGuid> Seen;
        for (const auto& Member : Journal.Members)
        {
            if (!Member.Character.IsValid() || Seen.Contains(Member.Character))
            {
                return Reject(Error, TEXT("房主远征日志存在缺失或重复的队员身份。"));
            }
            Seen.Add(Member.Character);
            if (Member.Character == Local.Character)
            {
                Owner = &Member;
            }
        }
        if (!Owner)
        {
            // 首次登记前就放弃的远征可能没有个人清单。仅接受没有任何入账和安全点的明确放弃。
            return (!Receipt && Local.FallbackGeneration == INDEX_NONE && Journal.Floor.Revision == 0 &&
                    Journal.Outcome == EExpeditionOutcome::Abandoned) ||
                   Reject(Error, TEXT("房主日志中缺少当前角色的结算清单。"));
        }
        if (!Owner->bAcknowledged || !Receipt ||
            !FCharacterInventoryStore::CheckHostReturn(Local.Expedition, Journal.Outcome, *Owner, Receipt))
        {
            return Reject(Error, TEXT("房主远征清单与个人入账记录不一致，或结果尚未确认。"));
        }
        return true;
    }

    /** 核实本机已有凭据，绝不调用生成入口。客人离线时只能确认本机文件可读。 */
    bool CheckCredential(const FRecords& Data, FText& Error)
    {
        const auto* Local = Data.Participation;
        if (!Local)
        {
            return true;
        }
        FString Proof;
        if (Data.Decision)
        {
            for (const auto& Member : Data.Decision->Members)
            {
                if (Member.Character == Local->Character)
                {
                    Proof = Member.MemberProof;
                    break;
                }
            }
        }
        using ExpeditionMemberIdentity::ECredentialCheck;
        const auto Result = ExpeditionMemberIdentity::InspectCredential(Local->Character, Local->Expedition, Proof);
        if (Result == ECredentialCheck::Unreadable || Result == ECredentialCheck::Mismatch ||
            (Result == ECredentialCheck::Missing &&
             (!Proof.IsEmpty() || (!Local->bHost && Local->FallbackGeneration >= 0))))
        {
            return Reject(Error, TEXT("本机角色凭据缺失、损坏或不匹配。请核对原件，快照不包含密钥。"));
        }
        return true;
    }

    /** 校验角色与历史收据的归属。每次个人入账占用唯一出发代次，后续营地交易可产生间隔。 */
    bool CheckProfile(const ULoadScreenSaveGame& Player, const UExpeditionCampSnapshotSave& Archive, FText& Error)
    {
        if (Player.CharacterId != Archive.Character || Player.InventoryGeneration != Archive.InventoryGeneration ||
            (Player.Profession != EPlayerProfession::Mage && Player.Profession != EPlayerProfession::Stander) ||
            !FCharacterInventoryStore::CheckSavedProfile(Player, Error))
        {
            return Reject(Error, TEXT("角色身份、库存或物品记录无效，请先核对所选角色。"));
        }
        TArray<FGuid> ReceiptIds;
        Player.InventoryExtractionReceipts.GetKeys(ReceiptIds);
        ReceiptIds.Sort();
        if (ReceiptIds != Archive.Receipts)
        {
            return Reject(Error, TEXT("快照收据索引与角色记录不一致。"));
        }
        TSet<int64> Generations;
        for (const auto& Pair : Player.InventoryExtractionReceipts)
        {
            const auto& Record = Pair.Value;
            if (!Pair.Key.IsValid() || Record.BaselineGeneration < 0 ||
                Record.BaselineGeneration >= Player.InventoryGeneration ||
                Generations.Contains(Record.BaselineGeneration) || Record.SnapshotDigest.IsEmpty())
            {
                return Reject(Error, TEXT("远征收据的身份或库存代次不一致，请保留原件。"));
            }
            Generations.Add(Record.BaselineGeneration);
            if (Record.BaselineGeneration == Player.InventoryGeneration - 1 &&
                !FCharacterInventoryStore::MatchesOpenReceipt(Player, Pair.Key, Record.BaselineGeneration))
            {
                return Reject(Error, TEXT("最新入账清单与相同代次的角色库存不符。"));
            }
        }
        return true;
    }

    /** 旧营地可能只有勘测图。若已经认领过旧背包，必须同时保留唯一归属账本。 */
    bool CheckDependencies(const FRecords& Data, FText& Error)
    {
        const auto& Player = *Data.Character;
        const auto* Town = Data.Residents;
        if (Town && (Town->CharacterId != Player.CharacterId || Town->FormatVersion != 1))
        {
            return Reject(Error, TEXT("营地存档的角色或版本不符。"));
        }
        const auto* Ledger = Data.Claim;
        if (Player.ClaimedLegacyInventory.IsEmpty())
        {
            return !Ledger || Reject(Error, TEXT("快照包含不属于本角色的旧背包账本。"));
        }
        // 旧包槽名和归属账本按原始字符编码。忽略大小写会把不同的文件误认成同一来源。
        if (!FServerLocalBackpackPersistenceProvider::IsValidPlayerId(Player.ClaimedLegacyInventory) || !Ledger ||
            Ledger->CharacterId != Player.CharacterId ||
            !Ledger->LegacyPlayerId.Equals(Player.ClaimedLegacyInventory, ESearchCase::CaseSensitive) ||
            Ledger->LegacyBytes.IsEmpty())
        {
            return Reject(Error, TEXT("缺少本角色的旧背包归属记录或其内容不匹配。"));
        }
        const auto* Legacy = Cast<UBackpackPersistenceSaveGame>(FJsonSaveCodec::Decode(Ledger->LegacyBytes));
        return (Legacy && Legacy->PlayerId.Equals(Ledger->LegacyPlayerId, ESearchCase::CaseSensitive)) ||
               Reject(Error, TEXT("旧背包归属账本无法核验。"));
    }

    /** 新候选和磁盘上的旧快照均走此处。即使单份文件摘要正确，也要核对文件之间的业务关系。 */
    bool Validate(const UExpeditionCampSnapshotSave& Archive, FGuid CharacterId, FRecords& Data, FText& Error)
    {
        const auto& Files = Archive.Files;
        if (Archive.FormatVersion != 1 || Archive.Character != CharacterId || Files.Num() != Count)
        {
            return Reject(Error, TEXT("快照版本、角色身份或文件数量不符。"));
        }
        for (int32 Index = 0; Index < Count; ++Index)
        {
            if (Files[Index].Role != Roles[Index])
            {
                return Reject(Error, TEXT("快照文件清单不完整或顺序错误。"));
            }
        }
        if (!DecodeFile(Files[Profile], Data.Character) || !Data.Character ||
            !DecodeFile(Files[Camp], Data.Residents) || !DecodeFile(Files[Ticket], Data.Participation) ||
            !DecodeFile(Files[HostJournal], Data.Decision) || !DecodeFile(Files[LegacyClaim], Data.Claim))
        {
            return Reject(Error, TEXT("存档文件缺失、类型不符或内容损坏。"));
        }
        return CheckProfile(*Data.Character, Archive, Error) && CheckDependencies(Data, Error) &&
               CheckTicket(Data, Error) && CheckDecision(Data, Error);
    }

    /** 先按角色和当前票据找出精确依赖。未出征角色仍记录可选槽不存在，不枚举其他角色和历史远征。 */
    bool Collect(const UMyGameInstance& Game, UExpeditionCampSnapshotSave& Archive, TArray<FString>& Slots,
                 FText& Error)
    {
        const FGuid Id = Game.SelectedCharacterId;
        Archive.Character = Id;
        Archive.Files.SetNum(Count);
        Slots.SetNum(Count);
        Slots[Profile] = Game.LoadSlotName;
        Slots[Camp] = TEXT("ExpeditionCamp_") + Id.ToString(EGuidFormats::Digits);
        Slots[Ticket] = ExpeditionRecordFiles::TicketSlot(Id);
        int64 Total = 0;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            auto& Row = Archive.Files[Index];
            Row.Role = Roles[Index];
            if (!ReadFile(Slots[Index], Row, Error))
            {
                return false;
            }
            // 原始字节在外层 JSON 按 Base64 编码。最终仍需通过编解码器的整份大小限制。
            Total += Row.Size;
            if (Total > FJsonSaveCodec::MaxBytes * 3 / 4)
            {
                return Reject(Error, TEXT("整套快照超出本版本的存档容量，原存档未修改。"));
            }
            if (Index == Profile)
            {
                const auto* Player = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Row.Bytes));
                if (!Player || Player->CharacterId != Id)
                {
                    return Reject(Error, TEXT("当前角色已变化或无法读取，请返回选档页核对。"));
                }
                Archive.InventoryGeneration = Player->InventoryGeneration;
                Player->InventoryExtractionReceipts.GetKeys(Archive.Receipts);
                Archive.Receipts.Sort();
                if (!Player->ClaimedLegacyInventory.IsEmpty())
                {
                    Slots[LegacyClaim] = FCharacterInventoryStore::LegacyClaimSlotName(Player->ClaimedLegacyInventory);
                }
            }
            else if (Index == Ticket && Row.bPresent)
            {
                const auto* Local = Cast<UExpeditionMemberTicket>(FJsonSaveCodec::Decode(Row.Bytes));
                if (!Local || Local->Character != Id || !Local->Expedition.IsValid())
                {
                    return Reject(Error, TEXT("个人远征票据损坏或属于其他角色。"));
                }
                const auto* Session = Game.GetSubsystem<UExpeditionSessionSubsystem>();
                if (!Local->bClosed ||
                    (Session && Session->PendingPersonalRevision(Id, Local->Expedition) != INDEX_NONE))
                {
                    return Reject(Error, TEXT("远征或个人结算尚未完成，请先处理远征记录并等待本机写入。"));
                }
                if (Local->bHost)
                {
                    Slots[HostJournal] = ExpeditionRecordFiles::RunSlot(Local->Expedition);
                }
            }
        }
        return true;
    }

    /** 初读后任一来源被替换、删除或从不存在变为存在，整次操作失效，不跟随新票据重选依赖。 */
    bool Unchanged(const UExpeditionCampSnapshotSave& Archive, const TArray<FString>& Slots)
    {
        TArray<uint8> Current;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const auto& File = Archive.Files[Index];
            const auto& Slot = Slots[Index];
            if (!Slot.IsEmpty() &&
                (FVerifiedLocalSave::DoesSaveGameExist(Slot, 0) != File.bPresent ||
                 (File.bPresent && (!FVerifiedLocalSave::LoadDataFromSlot(Current, Slot, 0) || Current != File.Bytes))))
            {
                return false;
            }
        }
        return true;
    }

    /** 正常消费允许余额下降，但不能把丢失收据、居民或旧背包归属的档案覆盖到上一份完整快照上。 */
    bool PreservesHistory(const FRecords& Old, const FRecords& Current)
    {
        const auto& Prior = *Old.Character;
        const auto& Next = *Current.Character;
        const auto& Before = Prior.QuestAccount;
        const auto& After = Next.QuestAccount;
        if (After.SuccessfulRuns < Before.SuccessfulRuns || (Before.bSupplyPermit && !After.bSupplyPermit) ||
            (Before.bBranchChart && !After.bBranchChart) ||
            (Before.ForgePattern.IsValid() && Before.ForgePattern != After.ForgePattern))
        {
            return false;
        }
        if (Next.InventoryGeneration < Prior.InventoryGeneration || (Old.Participation && !Current.Participation) ||
            (Old.Residents && !Current.Residents) ||
            (Old.Claim &&
             (!Current.Claim ||
              !Old.Claim->LegacyPlayerId.Equals(Current.Claim->LegacyPlayerId, ESearchCase::CaseSensitive) ||
              Old.Claim->LegacyBytes != Current.Claim->LegacyBytes)))
        {
            return false;
        }
        for (const auto& Pair : Prior.InventoryExtractionReceipts)
        {
            const auto* Updated = Next.InventoryExtractionReceipts.Find(Pair.Key);
            if (!Updated || Updated->BaselineGeneration != Pair.Value.BaselineGeneration ||
                Updated->SnapshotDigest != Pair.Value.SnapshotDigest || Updated->Outcome != Pair.Value.Outcome ||
                Updated->bOfflineForfeit != Pair.Value.bOfflineForfeit ||
                Updated->ReturnedOrbs != Pair.Value.ReturnedOrbs || Updated->QuestMask != Pair.Value.QuestMask ||
                Updated->EventReward != Pair.Value.EventReward ||
                Updated->PendingTrophies != Pair.Value.PendingTrophies ||
                Updated->FinalGuardianState != Pair.Value.FinalGuardianState ||
                (Updated->ClaimedTrophyMask & Pair.Value.ClaimedTrophyMask) != Pair.Value.ClaimedTrophyMask)
            {
                return false;
            }
        }
        if (Old.Residents)
        {
            if (Old.Residents->CartographerLayoutSeed != Current.Residents->CartographerLayoutSeed)
            {
                return false;
            }
            for (const auto& Pattern : Old.Residents->SmithPatterns)
            {
                if (!Current.Residents->SmithPatterns.Contains(Pattern))
                {
                    return false;
                }
            }
            for (const auto& Pair : Old.Residents->RescueOrigins)
            {
                const auto* Origin = Current.Residents->RescueOrigins.Find(Pair.Key);
                if (!Origin || *Origin != Pair.Value)
                {
                    return false;
                }
            }
        }
        return true;
    }

    /** 目标槽按角色定位，原档和快照字节始终分开。只读路径在调用任何写入接口之前返回。 */
    bool CompareOrPublish(const UExpeditionCampSnapshotSave& Candidate, const FRecords& Current, bool bCreate,
                          FText& Message)
    {
        const FString Destination = TEXT("CampSnapshot_") + Candidate.Character.ToString(EGuidFormats::Digits);
        const bool bExists = FVerifiedLocalSave::DoesSaveGameExist(Destination, 0);
        TArray<uint8> PriorBytes;
        if (bExists)
        {
            const auto* Previous = FVerifiedLocalSave::LoadDataFromSlot(PriorBytes, Destination, 0)
                                       ? Cast<UExpeditionCampSnapshotSave>(FJsonSaveCodec::Decode(PriorBytes))
                                       : nullptr;
            FRecords Old;
            if (!Previous || !Validate(*Previous, Candidate.Character, Old, Message))
            {
                return Reject(Message, TEXT("营地快照损坏、缺失或归属不符。请保留原件，未覆盖任何存档。"));
            }
            bool bSame = true;
            for (int32 Index = 0; Index < Count; ++Index)
            {
                if (Previous->Files[Index].Bytes != Candidate.Files[Index].Bytes)
                {
                    bSame = false;
                    break;
                }
            }
            if (bSame)
            {
                const TCHAR* Status = bCreate ? TEXT("快照已是最新") : TEXT("核验通过");
                Message = FText::FromString(FString::Printf(
                    TEXT("%s。快照与当前角色进度一致。\n元素球 %d 枚 · 印记 %lld 枚 · 远征收据 %d 份"), Status,
                    Current.Character->ElementOrbs, Current.Character->QuestAccount.Marks, Candidate.Receipts.Num()));
                return true;
            }
            if (!PreservesHistory(Old, Current))
            {
                return Reject(Message, TEXT("当前档案比快照更早或缺少已记录的进度。请核对原件，已保留原快照。"));
            }
            if (!bCreate)
            {
                return Reject(Message,
                              TEXT("快照完整，当前进度已变化。\n核对不会修改存档。可点击「创建快照」备份新进度。"));
            }
        }
        else if (!bCreate)
        {
            return Reject(Message, TEXT("当前角色还没有营地快照。结束远征并完成结算后可创建。"));
        }

        TArray<uint8> Bytes;
        if (!FJsonSaveCodec::Encode(Candidate, Bytes, Message))
        {
            return false;
        }
        // 发布前核实整包可以还原到内存，且每一项仍是同一份原始文件。正式存档从未成为写入目标。
        const auto* RoundTrip = Cast<UExpeditionCampSnapshotSave>(FJsonSaveCodec::Decode(Bytes));
        FRecords Checked;
        if (!RoundTrip || !Validate(*RoundTrip, Candidate.Character, Checked, Message))
        {
            return Reject(Message, TEXT("营地快照未通过写入前核验，已保留原件。"));
        }
        for (int32 Index = 0; Index < Count; ++Index)
        {
            if (RoundTrip->Files[Index].Bytes != Candidate.Files[Index].Bytes)
            {
                return Reject(Message, TEXT("营地快照的文件内容不一致，已取消创建。"));
            }
        }
        if (!FVerifiedLocalSave::WriteJson(Destination, 0, Bytes, bExists ? &PriorBytes : nullptr, Message))
        {
            return false;
        }
        Message = FText::FromString(
            FString::Printf(TEXT("已创建营地快照。库存第 %lld 代，远征收据 %d 份。\n可随时核对，当前进度未修改。"),
                            Candidate.InventoryGeneration, Candidate.Receipts.Num()));
        return true;
    }

    /** 决策锁先于角色库存锁，与结算调用顺序相同。营地、票据及房主日志还有各自独立的文件写入者。 */
    bool Process(const UMyGameInstance& Game, bool bCreate, FText& Message)
    {
        Message = FText::GetEmpty();
        if (!IsLocalCamp(Game))
        {
            return Reject(Message, TEXT("请在离线营地选择当前角色后再操作。"));
        }
        const FGuid Id = Game.SelectedCharacterId;
        FSystemWideCriticalSection Decision(
            InventorySaveLock::Name(TEXT("Test25D_ExpeditionDecision_"), Id.ToString()));
        if (!Decision.IsValid())
        {
            return Reject(Message, TEXT("个人结算仍在写入，请稍后重试。"));
        }
        FSystemWideCriticalSection Inventory(InventorySaveLock::CharacterInventory(Id));
        if (!Inventory.IsValid())
        {
            return Reject(Message, TEXT("角色库存仍在写入，请稍后重试。"));
        }

        auto* Candidate = NewObject<UExpeditionCampSnapshotSave>();
        TArray<FString> Slots;
        if (!Collect(Game, *Candidate, Slots, Message))
        {
            return false;
        }
        TArray<FString> Sources = Slots;
        Sources.Remove(FString());
        Sources.Add(TEXT("ExpeditionCharacterKey_") + Id.ToString(EGuidFormats::Digits));
        return FVerifiedLocalSave::WithLockedSources(
            Sources,
            [&]()
            {
                if (!Unchanged(*Candidate, Slots))
                {
                    return Reject(Message, TEXT("收集期间存档发生变化，请重新核对。"));
                }
                FRecords Current;
                return Validate(*Candidate, Id, Current, Message) && CheckCredential(Current, Message) &&
                       CompareOrPublish(*Candidate, Current, bCreate, Message);
            },
            Message);
    }
} // namespace ExpeditionCampSnapshot

// 仅按钮确认后的显式创建走写入分支；所有临时数据在同步调用结束后交回引擎回收。
bool FExpeditionCampSnapshot::Create(const UMyGameInstance& Game, FText& OutMessage)
{
    return ExpeditionCampSnapshot::Process(Game, true, OutMessage);
}

// 核对不补建缺失文件，也不选择上一版覆盖主档。
bool FExpeditionCampSnapshot::Verify(const UMyGameInstance& Game, FText& OutMessage)
{
    return ExpeditionCampSnapshot::Process(Game, false, OutMessage);
}
