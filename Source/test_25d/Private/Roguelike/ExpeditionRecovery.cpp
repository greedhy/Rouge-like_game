// 选档营地、大厅回执与局内结算共用本机导入顺序。ACK 只能在角色槽和个人票据均成功提交后发出。
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Backpack/InventorySaveLock.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"

namespace
{
    bool Refuse(FText& Error, const TCHAR* Reason)
    {
        Error = FText::FromString(Reason);
        return false;
    }

    /** 两个使用相同用户目录的进程不能同时对同一角色执行“导入”和“放弃”。 */
    FString DecisionMutex(const FGuid& Id)
    {
        return InventorySaveLock::Name(TEXT("Test25D_ExpeditionDecision_"), Id.ToString());
    }
}

bool FExpeditionRecovery::IsCharacterFree(const FGuid& Character, FText& Error)
{
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Character, Error);
    if (!Error.IsEmpty())
    {
        return false;
    }
    return !Ticket || Ticket->bClosed || Refuse(Error, TEXT("该角色仍有未处理的远征，请先在营地的远征记录中继续、结算或放弃。"));
}

bool FExpeditionRecovery::Reserve(const UMyGameInstance& Game, const FGuid& Run, bool bHost, int64 Generation,
                                  const FExpeditionCharacterBuild& SubmittedBuild, FText& Error)
{
    FSystemWideCriticalSection Guard(InventorySaveLock::CharacterInventory(Game.SelectedCharacterId));
    FBackpackSnapshot Inventory;
    FExpeditionCharacterBuild CurrentBuild;
    int64 Actual = 0;
    if (!Guard.IsValid() || !FCharacterInventoryStore::Load(Game, Inventory, Actual, Error, nullptr, nullptr, &CurrentBuild) ||
        Actual != Generation || !FExpeditionCharacterBuild::StaticStruct()->CompareScriptStruct(&CurrentBuild, &SubmittedBuild, 0))
    {
        return Error.IsEmpty() ? Refuse(Error, TEXT("角色装备已发生变化，请重新载入后再出征。")) : false;
    }
    return UExpeditionSessionSubsystem::SetTicket(Game.SelectedCharacterId, Run, bHost, false, Error);
}

// 局内送达、大厅补领与本机恢复使用同一份签发时的奖励明细，库存提交负责核对重放内容。
bool FExpeditionRecovery::ImportDecision(const UMyGameInstance& Game, const FGuid& Run, const FGuid& Character,
                                         EExpeditionOutcome Outcome, int64 Generation,
                                         const FBackpackSnapshot& Returned, FText& Error, int32 ReturnedOrbs,
                                         const TArray<FPrimaryAssetId>& PendingTrophies, bool bFinalGuardian,
                                         uint8 QuestMask, const FExpeditionEventReward& EventReward)
{
    Error = FText::GetEmpty();
    if (!Character.IsValid() || Game.SelectedCharacterId != Character || !Run.IsValid() ||
        !IsTerminalExpeditionOutcome(Outcome) ||
        (Outcome != EExpeditionOutcome::Extracted && (!PendingTrophies.IsEmpty() || bFinalGuardian)))
    {
        return Refuse(Error, TEXT("这项决定与当前角色或远征不符。"));
    }
    FSystemWideCriticalSection Lock(DecisionMutex(Character));
    if (!Lock.IsValid())
    {
        return Refuse(Error, TEXT("角色正在处理另一笔结算，请重试。"));
    }
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Character, Error);
    if (!Ticket || Ticket->Expedition != Run || Ticket->bForfeited)
    {
        return Refuse(Error, TEXT("个人票据已放弃或与本次收据不符。"));
    }
    // 若上次更新角色后关机，本次会核对已提交记录，再完成关闭票据。失败型结果也需保留耗掉的带入药品。
    return FCharacterInventoryStore::ApplyExpeditionDecision(Game, Run, Outcome, Returned, Generation, Error, false,
                                                              ReturnedOrbs, PendingTrophies, bFinalGuardian, QuestMask,
                                                              EventReward) &&
           UExpeditionSessionSubsystem::SetTicket(Character, Run, Ticket->bHost, true, Error, false, bFinalGuardian);
}

bool FExpeditionRecovery::ProcessHostRecord(const UMyGameInstance& Game, const FGuid& Run, bool bAbandon, FText& Error)
{
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Game.SelectedCharacterId, Error);
    if (!Ticket || Ticket->Expedition != Run || !Ticket->bHost)
    {
        return Refuse(Error, TEXT("请选择原房主的角色档案。"));
    }
    const auto* Baseline = UExpeditionSessionSubsystem::ReadJournal(Run);
    if (!Baseline || !ExpeditionMemberIdentity::CheckLocalHost(Game, *Baseline, Error))
    {
        return Error.IsEmpty() ? Refuse(Error, TEXT("无法验证原房主的远征记录。")) : false;
    }
    if (bAbandon && !UExpeditionSessionSubsystem::AbandonAtCamp(Run, Game.SelectedCharacterId, Error))
    {
        return false;
    }
    const auto* Record = UExpeditionSessionSubsystem::ReadJournal(Run);
    if (!Record || Record->Outcome == EExpeditionOutcome::Active)
    {
        return Refuse(Error, TEXT("尚无可导入的终局。可以恢复原远征，或明确放弃。"));
    }
    for (const auto& Member : Record->Members)
    {
        if (Member.Character == Game.SelectedCharacterId)
        {
            const auto Extras = Member.BuildSettlementExtras();
            return ExpeditionCamp::DeliverResidents(Game, Run, Member.Character, Extras.SurveySeed,
                                                     Extras.RescuedResidents, Error) &&
                   ImportDecision(Game, Run, Member.Character, Record->Outcome, Member.InventoryGeneration,
                                  Member.Returned, Error, Extras.ReturnedOrbs, Extras.PendingTrophies,
                                  Extras.bFinalGuardian, Extras.QuestMask, Extras.EventReward) &&
                   UExpeditionSessionSubsystem::AcknowledgeAtCamp(Run, Member.Character, Error);
        }
    }
    // 出生前失败时成员可能尚未登记，因此没有可导入的库存。
    if (Record->Outcome == EExpeditionOutcome::Abandoned && Record->Floor.Revision == 0)
    {
        return UExpeditionSessionSubsystem::SetTicket(Game.SelectedCharacterId, Run, true, true, Error);
    }
    return Refuse(Error, TEXT("终局记录中没有这个角色的收据。"));
}

// 客人离线放弃时先核对本机票据与所选角色的回执，再决定是否补记消耗并关票。
bool FExpeditionRecovery::ForfeitOffline(const UMyGameInstance& Game, const FGuid& Run, FText& Error)
{
    return CloseGuestTicket(Game, Run, true, Error);
}

// 单独的确认路径只允许完成之前的决定。界面展示后若本地档案有变，不能退化为放弃。
bool FExpeditionRecovery::FinishRecordedGuest(const UMyGameInstance& Game, const FGuid& Run, FText& Error)
{
    return CloseGuestTicket(Game, Run, false, Error);
}

// 两种操作共用角色互斥锁，避免在收到迟到回执时重复应用消耗或清单。
bool FExpeditionRecovery::CloseGuestTicket(const UMyGameInstance& Game, const FGuid& Run, bool bAllowForfeit,
                                           FText& Error)
{
    const auto Id = Game.SelectedCharacterId;
    // 补写须在获取决策锁前执行。只要本机还有更新的清单，便不能拿旧票据结算离线消耗。
    auto* Session = Game.GetSubsystem<UExpeditionSessionSubsystem>();
    if (bAllowForfeit && Session && Session->PendingPersonalRevision(Id, Run) != INDEX_NONE)
    {
        Session->FlushPersonalCheckpoints();
    }
    FSystemWideCriticalSection Lock(DecisionMutex(Id));
    if (!Lock.IsValid())
    {
        return Refuse(Error, TEXT("角色正在导入结算，请重试。"));
    }
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Id, Error);
    if (!Ticket || Ticket->Expedition != Run || Ticket->bHost || Ticket->bClosed)
    {
        return Refuse(Error, TEXT("个人票据已变化，请刷新远征记录。"));
    }
    const auto* Profile = FCharacterInventoryStore::ReadVerifiedProfile(Game, Error);
    if (!Profile)
    {
        return false;
    }
    // 两个文件之间掉电时，以角色档内已提交的决定为准，继续关票，不再重新计算消耗。
    const auto* Receipt = Profile->InventoryExtractionReceipts.Find(Run);
    if (Receipt && !FCharacterInventoryStore::MatchesOpenReceipt(*Profile, Run, Ticket->FallbackGeneration))
    {
        return Refuse(Error, TEXT("个人收据与本局库存不符。请保留原档，远征仍处于待确认状态。"));
    }
    if (!Receipt && !bAllowForfeit)
    {
        return Refuse(Error, TEXT("未找到本局已保存的结果，请重新查询。未放弃远征。"));
    }
    if (!Receipt && Session && Session->PendingPersonalRevision(Id, Run) != INDEX_NONE)
    {
        return Refuse(Error, TEXT("个人消耗记录仍在自动重试，请检查本机存档写入权限或重新联系房主。未放弃远征。"));
    }
    if (!Receipt && Ticket->FallbackGeneration >= 0 &&
        !FCharacterInventoryStore::ApplyExpeditionDecision(Game, Run, EExpeditionOutcome::Abandoned,
                                                           Ticket->FallbackInventory, Ticket->FallbackGeneration, Error,
                                                           true, Ticket->FallbackOrbs))
    {
        return false;
    }
    return UExpeditionSessionSubsystem::SetTicket(Id, Run, false, true, Error, !Receipt || Receipt->bOfflineForfeit,
                                                  Receipt && Receipt->FinalGuardianState == 1);
}
