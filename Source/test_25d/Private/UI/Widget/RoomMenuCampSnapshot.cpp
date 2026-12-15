// 调用链：离线营地首页 → OpenCampSnapshotPage → 创建、核对或预检 → FExpeditionCampSnapshot → 本机结果提示。
#include "UI/Widget/RoomMenuWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/ScrollBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/World.h"
#include "Game/MyGameInstance.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/ExpeditionCampSnapshot.h"

// 为反馈分配独立滚动区域，长错误提示不挤走核对和返回按钮。首个键盘焦点默认只读。
void URoomMenuWidget::BuildCampSnapshotPage()
{
    CampSnapshotPage = AddPage(TEXT("营地存档"), TEXT("快照只用于备份和核对，不会覆盖当前进度。"));
    CampSnapshotVerify = AddButton(CampSnapshotPage, TEXT("VerifyCampSnapshot"), TEXT("核对最近的快照"));
    CampSnapshotVerify->OnClicked.AddDynamic(this, &ThisClass::VerifyLocalCampSnapshot);
    CampSnapshotPreflight = AddButton(CampSnapshotPage, TEXT("PreflightCampSnapshot"), TEXT("恢复前预检"));
    CampSnapshotPreflight->OnClicked.AddDynamic(this, &ThisClass::PreflightLocalCampSnapshot);
    CampSnapshotCreate = AddButton(CampSnapshotPage, TEXT("CreateCampSnapshot"), TEXT("创建快照"));
    CampSnapshotCreate->OnClicked.AddDynamic(this, &ThisClass::CreateLocalCampSnapshot);

    CampSnapshotScroll = WidgetTree->ConstructWidget<UScrollBox>();
    CampSnapshotPage->AddChildToVerticalBox(CampSnapshotScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Report = WidgetTree->ConstructWidget<UVerticalBox>();
    CampSnapshotScroll->AddChild(Report);
    CampSnapshotFeedback = AddText(Report, FString(), 19, TEXT("CampSnapshotFeedback"));
    AddButton(CampSnapshotPage, TEXT("ReturnFromCampSnapshot"), TEXT("返回营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

// 本页只服务当前本机角色。是否有未结束的远征或未入账的收据由持久层在点击时重新核实。
bool URoomMenuWidget::CanUseCampSnapshots() const
{
    const auto* Service = Rooms();
    const auto* Game = GetGameInstance<UMyGameInstance>();
    return !bLobby && Service && Service->State == ERoomFlowState::Idle && Service->LastError.IsEmpty() && GetWorld() &&
           GetWorld()->GetNetMode() == NM_Standalone && Game && Game->SelectedCharacterId.IsValid();
}

// 每次打开清掉前一个角色的反馈，不把快照结果当作当前远征状态，也不自动创建文件。
void URoomMenuWidget::OpenCampSnapshotPage()
{
    if (Pages->GetActiveWidgetIndex() != 0 || !CanUseCampSnapshots())
    {
        return;
    }
    SnapshotCharacter = GetGameInstance<UMyGameInstance>()->SelectedCharacterId;
    CampSnapshotFeedback->SetText(FText::FromString(
        TEXT("完成远征结算后可创建快照。\n「恢复前预检」会检查三个角色槽和物品归属，不会改动存档。")));
    CampSnapshotFeedback->SetColorAndOpacity(FLinearColor(.93f, .88f, .76f));
    CampSnapshotScroll->ScrollToStart();
    Pages->SetActiveWidget(CampSnapshotPage);
    Refresh();
}

// 菜单会统一重设全部按钮，此处再按页面和角色收窄可操作范围，不向大厅同步本地备份状态。
void URoomMenuWidget::RefreshCampSnapshotControls()
{
    const bool bAvailable = CanUseCampSnapshots();
    CampSnapshotEntry->SetIsEnabled(bAvailable && Pages->GetActiveWidgetIndex() == 0);
    const bool bSelected = bAvailable && Pages->GetActiveWidget() == CampSnapshotPage &&
                           GetGameInstance<UMyGameInstance>()->SelectedCharacterId == SnapshotCharacter;
    CampSnapshotCreate->SetIsEnabled(bSelected);
    CampSnapshotVerify->SetIsEnabled(bSelected);
    CampSnapshotPreflight->SetIsEnabled(bSelected);
}

// 只在玩家明确点击时请求写入独立快照。
void URoomMenuWidget::CreateLocalCampSnapshot()
{
    RunCampSnapshotAction(ECampSnapshotAction::Create);
}

// 核对失败只报告原因，不尝试通过创建新快照修复。
void URoomMenuWidget::VerifyLocalCampSnapshot()
{
    RunCampSnapshotAction(ECampSnapshotAction::Verify);
}

// 快照本身完整也可能与其他角色冲突。检查结果仅供本次查阅，不保留跨页面的许可。
void URoomMenuWidget::PreflightLocalCampSnapshot()
{
    RunCampSnapshotAction(ECampSnapshotAction::Preflight);
}

// 处理到达时再次检查页面和角色，避免点击排队期间换档后误操作其他角色。
void URoomMenuWidget::RunCampSnapshotAction(ECampSnapshotAction Action)
{
    if (Pages->GetActiveWidget() != CampSnapshotPage)
    {
        return;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Message;
    bool bSucceeded = false;
    if (!CanUseCampSnapshots() || !Game || Game->SelectedCharacterId != SnapshotCharacter)
    {
        Message = FText::FromString(TEXT("当前角色或房间状态已改变，请返回离线营地后重新打开存档页。"));
    }
    else
    {
        switch (Action)
        {
        case ECampSnapshotAction::Verify:
            bSucceeded = FExpeditionCampSnapshot::Verify(*Game, Message);
            break;
        case ECampSnapshotAction::Preflight:
            bSucceeded = FExpeditionCampSnapshot::Preflight(*Game, Message);
            break;
        case ECampSnapshotAction::Create:
            bSucceeded = FExpeditionCampSnapshot::Create(*Game, Message);
            break;
        }
    }
    CampSnapshotFeedback->SetText(Message);
    CampSnapshotFeedback->SetColorAndOpacity(bSucceeded ? FLinearColor(.62f, .94f, .73f)
                                                        : FLinearColor(1.f, .76f, .44f));
    CampSnapshotScroll->ScrollToStart();
}
