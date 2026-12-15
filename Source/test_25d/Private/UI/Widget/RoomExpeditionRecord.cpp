// 营地或大厅 → 当前角色票据 → 单人恢复、房主决定或客人补领 → 同一记录页显示写盘结果。
#include "UI/Widget/RoomMenuWidget.h"
#include "Components/Button.h"
#include "Components/PanelWidget.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/WidgetSwitcher.h"
#include "Game/MyGameInstance.h"
#include "Online/RoomLobby.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionSaveInspection.h"
#include "Roguelike/ExpeditionSession.h"

namespace
{
    /** 折叠按钮的定高外框，让不可用的操作同时释放布局空间。 */
    void ShowAction(UButton* Button, bool bShow)
    {
        Button->GetParent()->SetVisibility(bShow ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    }

    const TCHAR* OutcomeText(EExpeditionOutcome Outcome)
    {
        switch (Outcome)
        {
        case EExpeditionOutcome::Extracted:
            return TEXT("撤离成功");
        case EExpeditionOutcome::Defeated:
            return TEXT("远征战败");
        case EExpeditionOutcome::Abandoned:
            return TEXT("房主已放弃远征");
        default:
            return TEXT("远征进行中");
        }
    }
}

void URoomMenuWidget::BuildRecordPage()
{
    RecordPage = AddPage(TEXT("远征记录"), TEXT("查看当前角色的远征、安全点与个人结算。"));
    RecordSummary = AddText(RecordPage, TEXT(""), 21, TEXT("ExpeditionRecordSummary"));
    RecordFeedback = AddText(RecordPage, TEXT(""), 18, TEXT("ExpeditionRecordFeedback"));
    PreviousPointButton = AddButton(RecordPage, TEXT("RestorePreviousSafeRoom"), TEXT("恢复上一安全点…"));
    PreviousPointButton->OnClicked.AddDynamic(this, &ThisClass::RestorePreviousRecord);
    ResumeRecordButton = AddButton(RecordPage, TEXT("ResumeExpedition"), TEXT("继续远征"));
    ResumeRecordButton->OnClicked.AddDynamic(this, &ThisClass::ResumeRecord);
    ReconcileRecordButton = AddButton(RecordPage, TEXT("ReconcileExpedition"), TEXT("处理个人结算"));
    ReconcileRecordButton->OnClicked.AddDynamic(this, &ThisClass::ReconcileRecord);
    AbandonRecordButton = AddButton(RecordPage, TEXT("AbandonExpedition"), TEXT("放弃远征…"));
    AbandonRecordButton->OnClicked.AddDynamic(this, &ThisClass::AskAbandonRecord);
    ConfirmAbandonButton = AddButton(RecordPage, TEXT("ConfirmAbandonExpedition"), TEXT("确认放弃"));
    ConfirmAbandonButton->OnClicked.AddDynamic(this, &ThisClass::ConfirmAbandonRecord);
    AddButton(RecordPage, TEXT("BackFromRecord"), TEXT("返回"))->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

// 磁盘读取仅发生在打开页面、操作完成或收到匹配回执时。按钮显示取决于当前角色的持久票据。
void URoomMenuWidget::OpenRecordPage()
{
    Pages->SetActiveWidget(RecordPage);
    DisplayedRun.Invalidate();
    DisplayedCharacter.Invalidate();
    DisplayedFailedRevision = 0;
    DisplayedJournalDigest.Reset();
    bConfirmPrevious = false;
    ShowAction(PreviousPointButton, false);
    RecordFeedback->SetText(FText::GetEmpty());
    ShowAction(ResumeRecordButton, false);
    ShowAction(ReconcileRecordButton, false);
    ShowAction(AbandonRecordButton, false);
    ShowAction(ConfirmAbandonButton, false);

    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    if (!Game || !Game->SelectedCharacterId.IsValid())
    {
        RecordSummary->SetText(FText::FromString(TEXT("请先选择角色。")));
        return;
    }
    DisplayedCharacter = Game->SelectedCharacterId;
    EntryStatus = FExpeditionEntryStatus::ReadSelected(*Game);
    CastChecked<UTextBlock>(ReconcileRecordButton->GetContent())->SetText(FText::FromString(TEXT("处理个人结算")));
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(DisplayedCharacter, Error);
    if (!Ticket)
    {
        RecordSummary->SetText(Error.IsEmpty() ? FText::FromString(TEXT("该角色暂无远征记录。")) : Error);
        return;
    }
    DisplayedRun = Ticket->Expedition;
    if (EntryStatus.Action == EExpeditionEntry::CheckSave)
    {
        RecordSummary->SetText(
            FText::FromString(TEXT("角色、票据或房主日志无法核对。请保留存档目录和备份，核对游戏版本后重试。")));
        return;
    }
    if (Ticket->bForfeited)
    {
        RecordSummary->SetText(FText::FromString(TEXT("已放弃本局未确认收益。当前角色可开始新的远征。")));
        return;
    }
    if (!Ticket->bHost)
    {
        const bool bCanQueryHost = bLobby && Rooms() && !Rooms()->IsHosting();
        const bool bLocalFinish = EntryStatus.Action == EExpeditionEntry::FinishGuest && !bLobby;
        if (bCanQueryHost && EntryStatus.Action == EExpeditionEntry::Guest)
        {
            CastChecked<UTextBlock>(ReconcileRecordButton->GetContent())
                ->SetText(FText::FromString(TEXT("核对消耗与结算")));
        }
        if (bLocalFinish)
        {
            CastChecked<UTextBlock>(ReconcileRecordButton->GetContent())
                ->SetText(FText::FromString(TEXT("完成个人确认")));
        }
        const FString Guidance = Ticket->bClosed ? FString(TEXT("个人结算已处理。可以在原房主大厅再次确认送达。"))
                                                 : EntryStatus.Hint(bLobby, !bCanQueryHost);
        RecordSummary->SetText(FText::FromString(Guidance));
        ShowAction(ReconcileRecordButton, bCanQueryHost || bLocalFinish);
        if (Ticket->Debrief.Floor > 0)
        {
            RecordSummary->SetText(
                FText::FromString(RecordSummary->GetText().ToString() + TEXT("\n") + Ticket->Debrief.Describe()));
        }
        ShowAction(AbandonRecordButton, !Ticket->bClosed && !bLobby && !bLocalFinish);
        return;
    }

    const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(DisplayedRun, &DisplayedJournalDigest);
    if (!Journal)
    {
        RecordSummary->SetText(FText::FromString(TEXT("无法读取此房主的远征记录。请检查本机存档及游戏内容版本。")));
        return;
    }
    FString Summary = FString::Printf(TEXT("%s · %d 人 · 第 %d 层"), OutcomeText(Journal->Outcome), Journal->PartySize,
                                      Journal->Floor.Number);
    if (!EntryStatus.Location.IsEmpty())
    {
        Summary += TEXT("\n") + EntryStatus.Location;
    }
    RecordSummary->SetText(FText::FromString(Summary));
    const bool bActive = Journal->Outcome == EExpeditionOutcome::Active && !Ticket->bClosed;
    if (const auto* Member = Journal->Members.FindByPredicate(
            [this](const FExpeditionMemberRecord& Row)
            {
                return Row.Character == DisplayedCharacter;
            });
        Member && Member->Debrief.Floor > 0)
    {
        RecordSummary->SetText(
            FText::FromString(RecordSummary->GetText().ToString() + TEXT("\n") + Member->Debrief.Describe()));
    }
    if (bActive && Journal->PartySize > 1)
    {
        RecordFeedback->SetText(FText::FromString(TEXT("请用原房主角色创建大厅，等待原队友带同一角色加入并准备。")));
    }
    const bool bHostControls = !bLobby || (Rooms() && Rooms()->IsHosting());
    // 只展示能够核对的日志内安全点。不能仅凭一份可读的 .bak 或旧版本号提供恢复操作。
    if (bActive && bHostControls && Journal->bRestoreFailed)
    {
        if (FExpeditionSaveInspection::CanReviewPrevious(*Game, *Ticket, *Journal))
        {
            ShowAction(PreviousPointButton, true);
            DisplayedFailedRevision = Journal->Floor.Revision;
        }
        else
        {
            RecordFeedback->SetText(FText::FromString(TEXT("无法核实上一安全点。请回到选档页核对存档。")));
        }
    }
    ShowAction(ResumeRecordButton, bActive && bHostControls && (Journal->PartySize == 1 ? !bLobby : bLobby));
    ShowAction(AbandonRecordButton, bActive && bHostControls);
    ShowAction(ReconcileRecordButton, Journal->Outcome != EExpeditionOutcome::Active && bHostControls);
}

void URoomMenuWidget::ResumeRecord()
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(DisplayedCharacter, Error);
    if (!Game || Game->SelectedCharacterId != DisplayedCharacter || !Ticket || Ticket->Expedition != DisplayedRun)
    {
        OpenRecordPage();
        return;
    }
    if (auto* Service = Rooms())
    {
        Service->ResumeExpedition();
    }
}

// 首次点击说明损失，第二次才请求恢复；会话会重新校验当前磁盘证据，失败时不写盘。
void URoomMenuWidget::RestorePreviousRecord()
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    if (!Game || Game->SelectedCharacterId != DisplayedCharacter || DisplayedFailedRevision <= 0)
    {
        OpenRecordPage();
        return;
    }
    if (!bConfirmPrevious)
    {
        bConfirmPrevious = true;
        RecordFeedback->SetText(
            FText::FromString(TEXT("这会退回全队上一份已保存的房间、背包和构筑。再次点击确认恢复。")));
        return;
    }
    FText Error;
    const bool bSaved = UExpeditionSessionSubsystem::UsePreviousCheckpoint(*Game, DisplayedRun, DisplayedFailedRevision,
                                                                           DisplayedJournalDigest, Error);
    OpenRecordPage();
    RecordFeedback->SetText(bSaved ? FText::FromString(TEXT("已恢复上一安全点，可以继续远征。")) : Error);
}

void URoomMenuWidget::ReconcileRecord()
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(DisplayedCharacter, Error);
    if (!Game || Game->SelectedCharacterId != DisplayedCharacter || !Ticket || Ticket->Expedition != DisplayedRun)
    {
        OpenRecordPage();
        return;
    }
    if (Ticket->bHost)
    {
        const bool bSaved = FExpeditionRecovery::ProcessHostRecord(*Game, DisplayedRun, false, Error);
        OpenRecordPage();
        RecordFeedback->SetText(bSaved ? FText::FromString(TEXT("个人结算已保存到当前角色。")) : Error);
        return;
    }
    if (!bLobby && EntryStatus.Action == EExpeditionEntry::FinishGuest)
    {
        const bool bSaved = FExpeditionRecovery::FinishRecordedGuest(*Game, DisplayedRun, Error);
        OpenRecordPage();
        RecordFeedback->SetText(bSaved ? FText::FromString(TEXT("本局结果已确认，可开始新的远征。")) : Error);
        return;
    }
    if (auto* Controller = Cast<ARoomLobbyController>(GetOwningPlayer()))
    {
        RecordFeedback->SetText(FText::FromString(TEXT("正在向原房主查询个人消耗与结算…")));
        Controller->RequestPersonalExpeditionRecord(DisplayedRun, DisplayedCharacter);
    }
}

void URoomMenuWidget::AskAbandonRecord()
{
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(DisplayedCharacter, Error);
    if (!Ticket || Ticket->bClosed || Ticket->Expedition != DisplayedRun)
    {
        OpenRecordPage();
        return;
    }
    RecordFeedback->SetText(FText::FromString(Ticket->bHost
        ? TEXT("放弃会结束全队本次远征。已保存的消耗生效，本局战利品作废。")
        : TEXT("放弃将按本机记录扣除消耗，永久失去未确认收益。若上次保存失败，请先回原房主大厅核对消耗。")));
    ShowAction(ResumeRecordButton, false);
    ShowAction(AbandonRecordButton, false);
    ShowAction(ConfirmAbandonButton, true);
}

void URoomMenuWidget::ConfirmAbandonRecord()
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(DisplayedCharacter, Error);
    if (!Game || Game->SelectedCharacterId != DisplayedCharacter || !Ticket || Ticket->Expedition != DisplayedRun ||
        Ticket->bClosed || (!Ticket->bHost && bLobby))
    {
        OpenRecordPage();
        return;
    }
    const bool bSaved = Ticket->bHost ? FExpeditionRecovery::ProcessHostRecord(*Game, DisplayedRun, true, Error)
                                      : FExpeditionRecovery::ForfeitOffline(*Game, DisplayedRun, Error);
    OpenRecordPage();
    RecordFeedback->SetText(bSaved ? FText::FromString(TEXT("已保存本次远征决定。")) : Error);
}

// 玩家可能在请求尚未结束时离开记录页。只处理本角色、本局的迟到回复，更新引导且不抢回界面焦点。
void URoomMenuWidget::ShowExpeditionReply(FGuid Run, FGuid Character, const FText& Message)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Pages || DisplayedRun != Run || DisplayedCharacter != Character || !Game ||
        Game->SelectedCharacterId != Character)
    {
        return;
    }
    if (Pages->GetActiveWidget() == RecordPage)
    {
        OpenRecordPage();
        if (DisplayedRun == Run)
        {
            RecordFeedback->SetText(Message);
        }
    }
    else
    {
        RefreshCampObjective();
        Refresh();
    }
}
