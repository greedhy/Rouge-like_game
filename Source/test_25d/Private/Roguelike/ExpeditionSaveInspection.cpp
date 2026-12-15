// 选档页按槽核对 → 本机角色与备份 → 成员票据 → 房主日志、凭据、安全点及本局收据。
// 整条路径只读取现有文件。临时 SaveGame 仅用于本次游戏线程调用，界面只持有结果文字。
#include "Roguelike/ExpeditionSaveInspection.h"

#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "Roguelike/ExpeditionCheckpointAdapter.h"
#include "Roguelike/ExpeditionEntryStatus.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Roguelike/ExpeditionRecordFiles.h"
#include "Roguelike/ExpeditionSession.h"

namespace ExpeditionInspection
{
    /** 行文区分已读取的事实和下一步建议。证据冲突时，不能同时提示玩家继续或补领。 */
    struct FReport
    {
        TArray<FString> Lines;
        FString Next;
        bool bConflict = false;
        bool bPreviousVerified = false;

        // 一个异常不应阻止同次核对展示其他独立证据。
        void Warn(const FString& Detail)
        {
            bConflict = true;
            Lines.Add(Detail);
        }

        // 文件可能被另一个进程修改，报告不缓存、不参与实际选角、关票或恢复决定。
        FString Finish()
        {
            if (bConflict)
            {
                Lines.Insert(TEXT("请保留整个存档目录，关闭其他游戏进程后再核对。勿删除角色或单独覆盖备份。"), 1);
            }
            else if (!Next.IsEmpty())
            {
                Lines.Insert(Next, 1);
            }
            return FString::Join(Lines, TEXT("\n"));
        }
    };

    // 不依赖角色对象里的 SlotIndex，旧角色与当前新建角色都可能保留默认值。
    bool UsableProfile(const ULoadScreenSaveGame& Profile, FText& Error)
    {
        return (Profile.Profession == EPlayerProfession::Mage || Profile.Profession == EPlayerProfession::Stander) &&
               FCharacterInventoryStore::CheckSavedProfile(Profile, Error);
    }

    // 备份只用于比对代次和身份。主档丢失时，不能用备份的角色号查出一批文件后冒充当前角色。
    void CheckProfileBackup(FReport& Report, const ULoadScreenSaveGame* Profile, const USaveGame* Backup, bool bExists)
    {
        if (!bExists)
        {
            Report.Lines.Add(TEXT("上一份备份 · 尚无"));
            return;
        }
        const auto* Old = Cast<ULoadScreenSaveGame>(Backup);
        FText Error;
        if (Old && Old->SaveSlotStatus == Taken && !Old->CharacterId.IsValid())
        {
            Report.Lines.Add(TEXT("上一份备份 · 旧角色未分配身份，无法确认归属"));
        }
        else if (!Old || !UsableProfile(*Old, Error))
        {
            Report.Lines.Add(TEXT("上一份备份 · 无法读取或角色数据无效，请另行保留原件"));
        }
        else if (!Profile || !Profile->CharacterId.IsValid())
        {
            Report.Lines.Add(TEXT("上一份备份 · 可读取，无法确认是否属于当前角色"));
        }
        else if (Old->CharacterId != Profile->CharacterId)
        {
            Report.Warn(TEXT("上一份备份 · 属于其他角色，不能用于此槽"));
        }
        else if (Old->InventoryGeneration > Profile->InventoryGeneration)
        {
            Report.Warn(TEXT("上一份备份 · 库存代次高于主档，请核对同一时期的文件"));
        }
        else
        {
            Report.Lines.Add(
                FString::Printf(TEXT("上一份备份 · 可读取，同一角色，库存第 %lld 代"), Old->InventoryGeneration));
        }
    }

    // 营地独立保存救援结果。未解锁居民时允许无文件，不因为远征回退而建议回退营地。
    void CheckCamp(FReport& Report, FGuid Character)
    {
        const FString Slot = TEXT("ExpeditionCamp_") + Character.ToString(EGuidFormats::Digits);
        if (!FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
        {
            Report.Lines.Add(TEXT("营地 · 尚无独立记录"));
            return;
        }
        const auto* Camp = Cast<UExpeditionCampSave>(FVerifiedLocalSave::LoadGameFromSlot(Slot, 0));
        if (Camp && Camp->FormatVersion == 1 && Camp->CharacterId == Character)
        {
            Report.Lines.Add(TEXT("营地 · 与角色一致"));
        }
        else
        {
            Report.Warn(TEXT("营地 · 记录无法读取、版本或角色不符，请核对居民救援记录"));
        }
    }

    // 远征第一次入场前可以没有凭据。客人无法离线读取原房主的登记结果。
    void CheckCredential(FReport& Report, FGuid Character, FGuid Run, const FExpeditionMemberRecord* Member,
                         bool bNeedsProof)
    {
        using ExpeditionMemberIdentity::ECredentialCheck;
        const FString Expected = Member ? Member->MemberProof : FString();
        switch (ExpeditionMemberIdentity::InspectCredential(Character, Run, Expected))
        {
        case ECredentialCheck::Missing:
            if (bNeedsProof || !Expected.IsEmpty())
            {
                Report.Warn(TEXT("本机凭据 · 缺失，请找回该角色原来的凭据文件"));
            }
            else
            {
                Report.Lines.Add(TEXT("本机凭据 · 未找到，首次出征前或旧版角色可能尚未生成"));
            }
            break;
        case ECredentialCheck::Unreadable:
            Report.Warn(TEXT("本机凭据 · 无法读取，请核对原文件"));
            break;
        case ECredentialCheck::LocalOnly:
            Report.Lines.Add(TEXT("本机凭据 · 文件可读，缺少原房主的登记值，未验证匹配"));
            break;
        case ECredentialCheck::Match:
            Report.Lines.Add(TEXT("本机凭据 · 匹配本局房主登记"));
            break;
        case ECredentialCheck::Mismatch:
            Report.Warn(TEXT("本机凭据 · 与原房主登记不符，请找回原文件"));
            break;
        }
    }

    // 上一张票据可能指向旧局，只能确认其角色归属。绝不改用旧局号查询当前决定。
    void CheckTicketBackup(FReport& Report, FGuid Character, const UExpeditionMemberTicket* Ticket)
    {
        bool bExists = false;
        const auto* Old = Cast<UExpeditionMemberTicket>(
            FVerifiedLocalSave::InspectJsonBackup(ExpeditionRecordFiles::TicketSlot(Character), 0, bExists));
        if (!bExists)
        {
            Report.Lines.Add(TEXT("票据备份 · 尚无"));
        }
        else if (!Old || !Old->Expedition.IsValid())
        {
            Report.Lines.Add(TEXT("票据备份 · 无法读取或缺少远征身份"));
        }
        else if (Old->Character != Character)
        {
            Report.Warn(TEXT("票据备份 · 属于其他角色"));
        }
        else if (!Ticket || Old->Expedition != Ticket->Expedition)
        {
            Report.Lines.Add(TEXT("票据备份 · 同一角色的历史记录，不代表当前远征"));
        }
        else if (Old->bHost != Ticket->bHost || (Old->bClosed && !Ticket->bClosed))
        {
            Report.Warn(TEXT("票据备份 · 本局身份或关闭顺序与当前票据冲突"));
        }
        else
        {
            Report.Lines.Add(TEXT("票据备份 · 同一角色、同一远征"));
        }
    }

    // 关闭后正常消费会继续增加库存代次，只有尚未关闭的票据需要精确比对当前内容。
    void CheckReceipt(FReport& Report, const ULoadScreenSaveGame& Profile, const UExpeditionMemberTicket& Ticket,
                      const FCharacterInventoryReceipt* Receipt)
    {
        if (Ticket.FallbackGeneration < INDEX_NONE || Ticket.FallbackRevision < 0 ||
            (Ticket.bForfeited && (!Ticket.bClosed || Ticket.bHost)))
        {
            Report.Warn(TEXT("个人票据 · 放弃标记或安全点代次不符"));
        }
        if (!Receipt)
        {
            if (Ticket.FallbackGeneration >= 0 && !Ticket.bClosed &&
                Ticket.FallbackGeneration != Profile.InventoryGeneration)
            {
                Report.Warn(TEXT("个人收据 · 尚未入账，角色库存与出发代次不符"));
            }
            else if (Ticket.bClosed && !Ticket.bHost && (!Ticket.bForfeited || Ticket.FallbackGeneration >= 0))
            {
                Report.Warn(TEXT("个人收据 · 票据已关闭，但缺少本局收据"));
            }
            else
            {
                Report.Lines.Add(TEXT("个人收据 · 未记录本局入账"));
            }
            return;
        }
        if (Receipt->BaselineGeneration < 0 || Receipt->BaselineGeneration >= Profile.InventoryGeneration ||
            Receipt->SnapshotDigest.IsEmpty() ||
            (Ticket.FallbackGeneration >= 0 && Ticket.FallbackGeneration != Receipt->BaselineGeneration) ||
            (Ticket.bClosed && Ticket.bForfeited != Receipt->bOfflineForfeit) ||
            (!Ticket.bClosed &&
             !FCharacterInventoryStore::MatchesOpenReceipt(Profile, Ticket.Expedition, Ticket.FallbackGeneration)))
        {
            Report.Warn(TEXT("个人收据 · 与库存、票据或出发代次不符，请勿重复领取"));
            return;
        }
        Report.Lines.Add(Receipt->bOfflineForfeit ? TEXT("个人收据 · 已记录离线放弃")
                                                  : TEXT("个人收据 · 已记录本局结果"));
    }

    // 房主记录必须包含唯一的本地角色。开始登记前中断允许尚未入册，不能由此推断已有返还清单。
    const FExpeditionMemberRecord* FindLocalMember(FReport& Report, const UExpeditionJournal& Journal, FGuid Character)
    {
        TSet<FGuid> Seen;
        const FExpeditionMemberRecord* Found = nullptr;
        for (const auto& Member : Journal.Members)
        {
            if (!Member.Character.IsValid() || Seen.Contains(Member.Character))
            {
                Report.Warn(TEXT("房主日志 · 成员身份缺失或重复"));
                return nullptr;
            }
            Seen.Add(Member.Character);
            if (Member.Character == Character)
            {
                Found = &Member;
            }
        }
        if (!Found)
        {
            if (Journal.Floor.Revision == 0 &&
                (Journal.Outcome == EExpeditionOutcome::Active || Journal.Outcome == EExpeditionOutcome::Abandoned))
            {
                Report.Lines.Add(TEXT("成员 · 在首次登记前中断，尚无个人返还清单"));
            }
            else
            {
                Report.Warn(TEXT("房主日志 · 名单中缺少本角色"));
            }
        }
        return Found;
    }

    // 历史文件可能尚未包含已完成的终局。即使能读取，也不能据此推翻当前日志或断定可以重开。
    void CheckJournalBackup(FReport& Report, const UExpeditionMemberTicket& Ticket, const UExpeditionJournal* Journal)
    {
        bool bExists = false;
        const auto* Old = Cast<UExpeditionJournal>(
            FVerifiedLocalSave::InspectJsonBackup(ExpeditionRecordFiles::RunSlot(Ticket.Expedition), 0, bExists));
        if (!bExists)
        {
            Report.Lines.Add(TEXT("日志备份 · 尚无"));
        }
        else if (!ExpeditionRecordFiles::IsCurrentFormat(Old, Ticket.Expedition))
        {
            Report.Lines.Add(TEXT("日志备份 · 无法读取、版本或远征身份不符"));
        }
        else if (Journal && ((Old->Outcome != EExpeditionOutcome::Active && Old->Outcome != Journal->Outcome) ||
                             Old->Floor.Revision > Journal->Floor.Revision))
        {
            Report.Warn(TEXT("日志备份 · 终局或安全点版本先后冲突，请核对同期文件"));
        }
        else
        {
            Report.Lines.Add(TEXT("日志备份 · 可读取，仅供比对本局历史"));
        }
    }

    // 只在活动房主的有效票据下提供原有的营地恢复入口提示。上一安全点属于当前日志内部。
    void CheckActivePoint(FReport& Report, const UExpeditionJournal& Journal)
    {
        const auto& Point = Journal.Floor;
        if (Point.Revision == 0 && Point.RuntimeState.IsEmpty())
        {
            Report.Lines.Add(TEXT("安全点 · 等待建立首个安全点"));
            return;
        }
        const bool bCurrent = ExpeditionCheckpoint::CheckSavedPoint(Journal, Point);
        const auto& Previous = Journal.PreviousSafePoint;
        const bool bCanReviewPrevious = Journal.bRestoreFailed && !Journal.DestinationFloor && Point.Revision > 0 &&
                                        Point.Revision < MAX_int64 && Previous.Number == Point.Number &&
                                        Previous.Revision < Point.Revision &&
                                        Previous.LayoutDigest == Point.LayoutDigest && Previous.Seed == Point.Seed &&
                                        ExpeditionCheckpoint::CheckSavedPoint(Journal, Previous);
        if (bCurrent)
        {
            Report.Lines.Add(FString::Printf(TEXT("安全点 · 第 %d 层，记录版本 %lld，成员与房间一致"), Point.Number,
                                             Point.Revision));
        }
        if (bCanReviewPrevious)
        {
            Report.bPreviousVerified = true;
            Report.Next = TEXT("本次恢复失败。可到营地「远征记录」查看「恢复上一安全点…」，确认后会舍弃此后的进度。");
        }
        else if (Journal.bRestoreFailed)
        {
            Report.Warn(TEXT("安全点 · 无法核实上一安全点，请核对原房主的完整存档"));
        }
        else if (!bCurrent)
        {
            Report.Warn(TEXT("安全点 · 记录不一致，请核对原房主的完整存档"));
        }
    }

    // 只检查本机房主记录。客人的个人收据不等于原房主授权，不能用本机同名文件代替远端日志。
    void CheckHost(FReport& Report, const ULoadScreenSaveGame& Profile, const UExpeditionMemberTicket& Ticket,
                   const FCharacterInventoryReceipt* Receipt, const UExpeditionJournal* Journal)
    {
        CheckJournalBackup(Report, Ticket, Journal);
        if (!Journal)
        {
            const bool bPresent =
                FVerifiedLocalSave::DoesSaveGameExist(ExpeditionRecordFiles::RunSlot(Ticket.Expedition), 0);
            if (Ticket.bClosed && !bPresent)
            {
                Report.Lines.Add(TEXT("房主日志 · 已关票，未保留历史日志，无法复核原清单"));
            }
            else
            {
                Report.Warn(TEXT("房主日志 · 缺失、无法读取或版本不符，请找回原房主的本局记录"));
            }
            CheckCredential(Report, Ticket.Character, Ticket.Expedition, nullptr, false);
            return;
        }
        const auto* Member = FindLocalMember(Report, *Journal, Ticket.Character);
        CheckCredential(Report, Ticket.Character, Ticket.Expedition, Member, false);
        const int64 Generation = Receipt ? Receipt->BaselineGeneration : Profile.InventoryGeneration;
        if (Member && (Member->InventoryGeneration != Generation || Member->InventoryGeneration < 0))
        {
            Report.Warn(TEXT("房主日志 · 本角色的出发代次不符"));
        }
        const auto Entry = FExpeditionEntryStatus::Resolve(Profile, &Ticket, Journal);
        if (Journal->Outcome == EExpeditionOutcome::Active)
        {
            Report.Lines.Add(TEXT("房主日志 · 进行中"));
            if (Ticket.bClosed || Receipt || (Member && Member->bAcknowledged) ||
                Ticket.FallbackRevision > Journal->Floor.Revision)
            {
                Report.Warn(TEXT("房主日志 · 进行中的记录与票据、收据或安全点版本冲突"));
                return;
            }
            Report.Next = Entry.Hint(false, true);
            CheckActivePoint(Report, *Journal);
            return;
        }
        if (!IsTerminalExpeditionOutcome(Journal->Outcome))
        {
            Report.Warn(TEXT("房主日志 · 无法识别本局结果"));
            return;
        }
        Report.Lines.Add(Journal->Outcome == EExpeditionOutcome::Extracted  ? TEXT("房主日志 · 已撤离")
                         : Journal->Outcome == EExpeditionOutcome::Defeated ? TEXT("房主日志 · 已战败")
                                                                            : TEXT("房主日志 · 已放弃"));
        if (!Member)
        {
            if (Receipt)
            {
                Report.Warn(TEXT("个人收据 · 找不到对应的成员清单"));
            }
        }
        else if (!FCharacterInventoryStore::CheckHostReturn(Ticket.Expedition, Journal->Outcome, *Member, Receipt) ||
                 (!Receipt && (Member->bAcknowledged || Ticket.bClosed)) || (Member->bAcknowledged && !Ticket.bClosed))
        {
            Report.Warn(TEXT("终局核对 · 房主返还清单与个人收据或确认状态冲突，请勿重复领取"));
        }
        else
        {
            Report.Lines.Add(Receipt ? TEXT("终局核对 · 个人收据与返还清单一致")
                                     : TEXT("终局核对 · 房主已记录清单，等待个人入账"));
        }
        Report.Next = Entry.Hint(false, true);
    }

    // 票据是唯一的远征索引。没有票据时不遍历其他人物或试探历史局号。
    void CheckExpedition(FReport& Report, const ULoadScreenSaveGame& Profile)
    {
        FText Error;
        const FGuid Character = Profile.CharacterId;
        const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Character, Error);
        if (!Ticket)
        {
            if (!Error.IsEmpty())
            {
                Report.Warn(TEXT("个人票据 · 无法读取或角色不符，无法确定当前远征。请找回原票据"));
                CheckTicketBackup(Report, Character, nullptr);
            }
            else if (!Profile.InventoryExtractionReceipts.IsEmpty())
            {
                Report.Warn(TEXT("个人票据 · 角色已有结算记录，但未找到票据，无法核实最后一次确认"));
            }
            else
            {
                Report.Lines.Add(TEXT("个人票据 · 未找到远征记录"));
            }
            CheckCredential(Report, Character, {}, nullptr, false);
            return;
        }
        Report.Lines.Add(FString::Printf(TEXT("个人票据 · %s，%s"), Ticket->bHost ? TEXT("房主") : TEXT("客人"),
                                         Ticket->bClosed ? TEXT("已关闭") : TEXT("尚未关闭")));
        CheckTicketBackup(Report, Character, Ticket);
        const auto* Receipt = Profile.InventoryExtractionReceipts.Find(Ticket->Expedition);
        CheckReceipt(Report, Profile, *Ticket, Receipt);
        if (Ticket->bHost)
        {
            CheckHost(Report, Profile, *Ticket, Receipt, UExpeditionSessionSubsystem::ReadJournal(Ticket->Expedition));
            return;
        }
        Report.Lines.Add(TEXT("房主日志 · 保存在原房主的电脑上，本机无法核实终局"));
        CheckCredential(Report, Character, Ticket->Expedition, nullptr, !Ticket->bClosed && !Receipt);
        Report.Next = FExpeditionEntryStatus::Resolve(Profile, Ticket, nullptr).Hint(false, false);
    }

    // 未解码、无身份或业务数据不合法的主档均不可用作恢复依据。空槽不创建默认 SaveGame。
    FString InspectLocal(const FString& Slot, int32 Index)
    {
        FReport Report;
        Report.Lines.Add(FString::Printf(TEXT("存档 %d · 只读核对，未改写任何记录"), Index + 1));
        if (!FVerifiedLocalSave::DoesSaveGameExist(Slot, Index))
        {
            Report.Lines.Add(TEXT("角色主档 · 空槽"));
            Report.Lines.Add(TEXT("上一份备份 · 尚无"));
            return Report.Finish();
        }
        const auto* Profile = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Slot, Index));
        FText Error;
        bool bValid = false;
        if (!Profile || Profile->SaveSlotStatus != Taken)
        {
            Report.Warn(TEXT("角色主档 · 无法读取，请核对游戏版本和完整存档目录"));
        }
        else if (!Profile->CharacterId.IsValid())
        {
            Report.Lines.Add(TEXT("角色主档 · 可读取，旧角色尚未分配身份。本次未迁移，无法核对关联记录。"));
        }
        else if (!UsableProfile(*Profile, Error))
        {
            Report.Warn(TEXT("角色主档 · 角色数据异常。") + Error.ToString());
        }
        else
        {
            bValid = true;
            Report.Lines.Add(
                FString::Printf(TEXT("角色主档 · 可读取，%s，库存第 %lld 代"),
                                Profile->Profession == EPlayerProfession::Mage ? TEXT("法师") : TEXT("Stander"),
                                Profile->InventoryGeneration));
        }
        bool bExists = false;
        const auto* Backup = FVerifiedLocalSave::InspectJsonBackup(Slot, Index, bExists);
        CheckProfileBackup(Report, bValid ? Profile : nullptr, Backup, bExists);
        if (bValid)
        {
            CheckCamp(Report, Profile->CharacterId);
            CheckExpedition(Report, *Profile);
        }
        return Report.Finish();
    }
} // namespace ExpeditionInspection

// 固定的三个角色槽与选档 VM 保持一致。界面不能借此加载任意路径。
FString FExpeditionSaveInspection::Inspect(int32 SlotIndex)
{
    if (SlotIndex < 0 || SlotIndex >= 3)
    {
        return TEXT("只读核对 · 无效槽位");
    }
    return ExpeditionInspection::InspectLocal(FString::Printf(TEXT("LoadSlot_%d"), SlotIndex), SlotIndex);
}

// 与选档共用判定条件。只消费本次实际读取的对象，日志内容变化由写入方额外比较原始字节。
bool FExpeditionSaveInspection::CanReviewPrevious(const UMyGameInstance& Game, const UExpeditionMemberTicket& Ticket,
                                                  const UExpeditionJournal& Journal)
{
    using namespace ExpeditionInspection;
    if (!Ticket.bHost || Ticket.bClosed || Ticket.Character != Game.SelectedCharacterId ||
        !ExpeditionRecordFiles::IsCurrentFormat(&Journal, Ticket.Expedition) || !Journal.bRestoreFailed ||
        Journal.Outcome != EExpeditionOutcome::Active || Journal.DestinationFloor != 0)
    {
        return false;
    }
    FText Error;
    const auto* Profile = FCharacterInventoryStore::ReadVerifiedProfile(Game, Error);
    if (!Profile || Profile->InventoryExtractionReceipts.Contains(Ticket.Expedition) ||
        (Profile->Profession != EPlayerProfession::Mage && Profile->Profession != EPlayerProfession::Stander))
    {
        return false;
    }
    FReport Report;
    bool bExists = false;
    const auto* Backup = FVerifiedLocalSave::InspectJsonBackup(Game.LoadSlotName, Game.LoadSlotIndex, bExists);
    CheckProfileBackup(Report, Profile, Backup, bExists);
    CheckCamp(Report, Ticket.Character);
    CheckTicketBackup(Report, Ticket.Character, &Ticket);
    CheckReceipt(Report, *Profile, Ticket, nullptr);
    CheckHost(Report, *Profile, Ticket, nullptr, &Journal);
    return Report.bPreviousVerified && !Report.bConflict;
}

#if WITH_DEV_AUTOMATION_TESTS
// 测试槽由随机角色夹具持有，避免依赖用户的三个正式槽位。
FString FExpeditionSaveInspection::InspectTestSlot(const FString& Slot)
{
    return ExpeditionInspection::InspectLocal(Slot, 0);
}
#endif
