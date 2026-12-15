// 调用链：角色选档 → 营地委托、仓库整备、单人远征或 LAN 大厅 → 个人兑换或出发 → 显示结果和拒绝原因。
// 营地首页的备份与核对入口单独打开存档页，不进入退出确认或远征恢复流程。
// 步行信使在大厅提供只读手册，在离线营地进入委托。居民整备结束后返回原岗位。
#include "UI/Widget/RoomMenuWidget.h"
#include "Camp/CampSanctuary.h"
#include "Kismet/GameplayStatics.h"
#include "UI/Widget/ExpeditionCampWalkWidget.h"
#include "Online/RoomSubsystem.h"
#include "Online/RoomLobby.h"
#include "Game/ExpeditionCamp.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Game/MyGameInstance.h"
#include "UI/HUD/LoadScreenHUD.h"
#include "UI/ViewModel/MVVM_LoadScreen.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Components/EditableTextBox.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"
#include "Components/ScaleBox.h"
#include "Components/ScrollBox.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Components/Image.h"
#include "GameFramework/PlayerState.h"
#include "Player/MyPlayerState.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "Styling/CoreStyle.h"
#include "UObject/ConstructorHelpers.h"

URoomMenuWidget::URoomMenuWidget(const FObjectInitializer& Init) : Super(Init)
{
    SetIsFocusable(true);
    static ConstructorHelpers::FObjectFinder<UTexture2D> Normal(TEXT("/Game/Assets/UI/Wide_Button_Red/WideButton"));
    static ConstructorHelpers::FObjectFinder<UTexture2D> Hover(
        TEXT("/Game/Assets/UI/Wide_Button_Red/WideButton_Highlighted"));
    ButtonNormal = Normal.Object;
    ButtonHover = Hover.Object;
}
URoomSubsystem* URoomMenuWidget::Rooms() const
{
    return GetGameInstance() ? GetGameInstance()->GetSubsystem<URoomSubsystem>() : nullptr;
}
TSharedRef<SWidget> URoomMenuWidget::RebuildWidget()
{
    if (!Pages)
        BuildTree();
    return Super::RebuildWidget();
}
UTextBlock* URoomMenuWidget::AddText(UVerticalBox* Parent, const FString& Text, int32 Size, FName Name)
{
    auto* W = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
    W->SetText(FText::FromString(Text));
    W->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), Size));
    W->SetColorAndOpacity(FLinearColor(.93f, .88f, .76f));
    W->SetJustification(ETextJustify::Center);
    W->SetAutoWrapText(true);
    auto* TextSlot = Parent->AddChildToVerticalBox(W);
    TextSlot->SetPadding(FMargin(12, 10));
    return W;
}
UButton* URoomMenuWidget::AddButton(UVerticalBox* Parent, FName Name, const FString& Text)
{
    auto* W = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
    FButtonStyle Style = W->GetStyle();
    if (ButtonNormal)
    {
        Style.Normal.SetResourceObject(ButtonNormal);
        Style.Normal.DrawAs = ESlateBrushDrawType::Box;
        Style.Normal.Margin = FMargin(.2f);
    }
    Style.Hovered = Style.Normal;
    if (ButtonHover)
        Style.Hovered.SetResourceObject(ButtonHover);
    Style.Pressed = Style.Hovered;
    Style.Disabled = Style.Normal;
    Style.Disabled.TintColor = FLinearColor(.4f, .4f, .4f, .75f);
    W->SetStyle(Style);
    auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
    Label->SetText(FText::FromString(Text));
    Label->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 23));
    Label->SetColorAndOpacity(FLinearColor(1, .94f, .8f));
    Label->SetJustification(ETextJustify::Center);
    W->AddChild(Label);
    auto* Size = WidgetTree->ConstructWidget<USizeBox>();
    Size->SetHeightOverride(58);
    Size->AddChild(W);
    Parent->AddChildToVerticalBox(Size)->SetPadding(FMargin(50, 8));
    ActionButtons.Add(W);
    return W;
}
UEditableTextBox* URoomMenuWidget::AddPassword(UVerticalBox* Parent, FName Name)
{
    auto* W = WidgetTree->ConstructWidget<UEditableTextBox>(UEditableTextBox::StaticClass(), Name);
    W->SetHintText(FText::FromString(TEXT("输入 6–12 位字母或数字")));
    W->WidgetStyle.SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 25));
    W->WidgetStyle.ForegroundColor = FLinearColor(.06f, .06f, .06f);
    W->SetJustification(ETextJustify::Center);
    auto* Size = WidgetTree->ConstructWidget<USizeBox>();
    Size->SetHeightOverride(52);
    Size->AddChild(W);
    Parent->AddChildToVerticalBox(Size)->SetPadding(FMargin(50, 10));
    return W;
}
UVerticalBox* URoomMenuWidget::AddPage(const FString& Title, const FString& Subtitle)
{
    auto* Box = WidgetTree->ConstructWidget<UVerticalBox>();
    Pages->AddChild(Box);
    AddText(Box, Title, 38);
    AddText(Box, Subtitle, 18);
    return Box;
}
// 首次创建菜单时建立全部页面，后续切换只刷新所选角色与当前可用服务。
void URoomMenuWidget::BuildTree()
{
    auto* Root = WidgetTree->ConstructWidget<UOverlay>();
    WidgetTree->RootWidget = Root;
    auto* Back = WidgetTree->ConstructWidget<UImage>();
    Backdrop = Back;
    const bool bInSanctuary = GetOwningPlayer()->IsA<ACampSanctuaryController>() ||
                              GetOwningPlayer()->IsA<ARoomLobbyController>();
    Back->SetColorAndOpacity(bInSanctuary ? FLinearColor(.004f, .008f, .02f, .48f) : FLinearColor(.13f, .15f, .17f, 1));
    auto* BackSlot = Root->AddChildToOverlay(Back);
    BackSlot->SetHorizontalAlignment(HAlign_Fill);
    BackSlot->SetVerticalAlignment(VAlign_Fill);
    auto* Scale = WidgetTree->ConstructWidget<UScaleBox>();
    MenuFrame = Scale;
    Scale->SetStretch(EStretch::ScaleToFit);
    auto* ScaleSlot = Root->AddChildToOverlay(Scale);
    ScaleSlot->SetHorizontalAlignment(HAlign_Center);
    ScaleSlot->SetVerticalAlignment(VAlign_Center);
    auto* Size = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("RoomFrame"));
    Size->SetWidthOverride(760);
    Size->SetHeightOverride(560);
    Scale->AddChild(Size);
    auto* Panel = WidgetTree->ConstructWidget<UBorder>();
    Panel->SetBrushColor(FLinearColor(.035f, .035f, .04f, .96f));
    Panel->SetPadding(FMargin(28));
    Size->AddChild(Panel);
    auto* Column = WidgetTree->ConstructWidget<UVerticalBox>();
    Panel->AddChild(Column);
    Pages = WidgetTree->ConstructWidget<UWidgetSwitcher>(UWidgetSwitcher::StaticClass(), TEXT("RoomPages"));
    Column->AddChildToVerticalBox(Pages)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    StatusText = AddText(Column, TEXT(""), 17);
    auto* Camp = WidgetTree->ConstructWidget<UVerticalBox>();
    Pages->AddChild(Camp);
    AddText(Camp, TEXT("远征营地"), 38);
    CampObjectiveText = AddText(Camp, FString(), 18, TEXT("CampObjective"));
    // 营地服务随角色进度增减；只滚动按钮区域，当前角色和标题保留在视口内。
    auto* CampActions = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("CampActions"));
    Camp->AddChildToVerticalBox(CampActions)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Mode = WidgetTree->ConstructWidget<UVerticalBox>();
    CampActions->AddChild(Mode);
    AddButton(Mode, TEXT("SinglePlayerButton"), TEXT("单人远征"))
        ->OnClicked.AddDynamic(this, &ThisClass::SingleClicked);
    AddButton(Mode, TEXT("ExpeditionRecordButton"), TEXT("远征记录"))
        ->OnClicked.AddDynamic(this, &ThisClass::OpenRecordPage);
    CampSnapshotEntry = AddButton(Mode, TEXT("CampSnapshotButton"), TEXT("营地存档 · 备份与核对"));
    CampSnapshotEntry->OnClicked.AddDynamic(this, &ThisClass::OpenCampSnapshotPage);
    AddButton(Mode, TEXT("ExploreCamp"), TEXT("返回营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::OpenCampWalk);
    AddButton(Mode, TEXT("ContinueCharacterButton"), TEXT("进入原有地图"))
        ->OnClicked.AddDynamic(this, &ThisClass::ContinueClicked);
    AddButton(Mode, TEXT("SwordShieldTrialButton"), TEXT("单人剑盾试炼"))
        ->OnClicked.AddDynamic(this, &ThisClass::SwordTrialClicked);
    AddButton(Mode, TEXT("MultiplayerButton"), TEXT("多人模式"))
        ->OnClicked.AddDynamic(this, &ThisClass::MultiplayerClicked);
    AddButton(Mode, TEXT("CampQuests"), TEXT("委托与兑换 · 仓库整备"))
        ->OnClicked.AddDynamic(this, &ThisClass::OpenQuestPage);
    AddButton(Mode, TEXT("CampCartographerButton"), TEXT("绘图师 · 线索与勘测图"))
        ->OnClicked.AddDynamic(this, &ThisClass::ChartClicked);
    AddButton(Mode, TEXT("ExpeditionGuideButton"), TEXT("远征手册"))
        ->OnClicked.AddDynamic(this, &ThisClass::GuideClicked);
    AddButton(Mode, TEXT("CampForge"), TEXT("锻造师 · 工房"))->OnClicked.AddDynamic(this, &ThisClass::OpenForge);
    AddButton(Mode, TEXT("CampTutor"), TEXT("符文导师 · 配方手册"))->OnClicked.AddDynamic(this, &ThisClass::OpenTutor);
    AddButton(Mode, TEXT("ExpeditionPreferencesButton"), TEXT("设置 · 声音、画质、减闪与键位"))
        ->OnClicked.AddDynamic(this, &ThisClass::PreferencesClicked);
    LegacyInventoryEntry = AddButton(Mode, TEXT("LegacyInventoryEntry"), TEXT("旧背包归属"));
    LegacyInventoryEntry->OnClicked.AddDynamic(this, &ThisClass::PreviewLegacyInventory);
    LegacyInventoryEntry->GetParent()->SetVisibility(ESlateVisibility::Collapsed);
    AddButton(Mode, TEXT("ReturnToSaveButton"), TEXT("返回存档选择"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    AddButton(Mode, TEXT("CampExitButton"), TEXT("返回标题 / 退出游戏"))
        ->OnClicked.AddDynamic(this, &ThisClass::CampExitClicked);
    auto* Multi = AddPage(TEXT("多人模式"), TEXT("与同一局域网内的朋友一起冒险"));
    AddButton(Multi, TEXT("CreateRoomButton"), TEXT("创建房间"))->OnClicked.AddDynamic(this, &ThisClass::CreateClicked);
    AddButton(Multi, TEXT("OpenJoinButton"), TEXT("加入房间"))->OnClicked.AddDynamic(this, &ThisClass::JoinPageClicked);
    AddButton(Multi, TEXT("ReturnToModeButton"), TEXT("返回"))->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    auto* Join = AddPage(TEXT("加入房间"), TEXT("向房主获取房间密码，输入后进行匹配"));
    JoinPassword = AddPassword(Join, TEXT("JoinPassword"));
    AddButton(Join, TEXT("JoinRoomButton"), TEXT("匹配并加入"))->OnClicked.AddDynamic(this, &ThisClass::JoinClicked);
    AddButton(Join, TEXT("ReturnToMultiplayerButton"), TEXT("返回"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    auto* LobbyPage = AddPage(TEXT("房间大厅"), TEXT("将房间密码分享给同一局域网内的朋友"));
    auto* LobbyScroll = WidgetTree->ConstructWidget<UScrollBox>();
    LobbyPage->AddChildToVerticalBox(LobbyScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Lobby = WidgetTree->ConstructWidget<UVerticalBox>();
    LobbyScroll->AddChild(Lobby);
    PasswordText = AddText(Lobby, TEXT("房间密码：正在读取…"), 30);
    MembersText = AddText(Lobby, TEXT("正在读取玩家列表…"), 21);
    NewPassword = AddPassword(Lobby, TEXT("NewRoomPassword"));
    ChangeButton = AddButton(Lobby, TEXT("ChangePasswordButton"), TEXT("设置密码"));
    ChangeButton->OnClicked.AddDynamic(this, &ThisClass::ChangeClicked);
    StartButton = AddButton(Lobby, TEXT("StartRoomButton"), TEXT("开始游戏"));
    StartButton->OnClicked.AddDynamic(this, &ThisClass::StartClicked);
    LobbyChartButton = AddButton(Lobby, TEXT("LobbyCartographerButton"), TEXT("绘图师 · 选择勘测图"));
    LobbyChartButton->OnClicked.AddDynamic(this, &ThisClass::ChartClicked);
    ReadyButton = AddButton(Lobby, TEXT("ReadyRoomButton"), TEXT("准备出发"));
    ReadyButton->OnClicked.AddDynamic(this, &ThisClass::ReadyClicked);
    AddButton(Lobby, TEXT("LeaveRoomButton"), TEXT("离开房间"))->OnClicked.AddDynamic(this, &ThisClass::LeaveClicked);
    LobbyHint = AddText(Lobby, TEXT("等待房主开始游戏"), 16, TEXT("ExpeditionLobbyHint"));
    AddButton(Lobby, TEXT("ExploreLobbyCamp"), TEXT("与队友探访营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::OpenCampWalk);
    AddButton(Lobby, TEXT("LobbyExpeditionRecordButton"), TEXT("远征记录"))
        ->OnClicked.AddDynamic(this, &ThisClass::OpenRecordPage);
    ProfessionPage = AddPage(TEXT("选择职业"), TEXT("职业随存档固定，适用于单人和多人模式。"));
    AddButton(ProfessionPage, TEXT("MageProfessionButton"), TEXT("魔法师"))
        ->OnClicked.AddDynamic(this, &ThisClass::MageProfessionClicked);
    AddButton(ProfessionPage, TEXT("StanderProfessionButton"), TEXT("Standard"))
        ->OnClicked.AddDynamic(this, &ThisClass::StanderProfessionClicked);
    AddButton(ProfessionPage, TEXT("CancelProfessionButton"), TEXT("返回存档选择"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    ProfessionError = AddText(ProfessionPage, TEXT(""), 17);
    ChartPage = AddPage(TEXT("绘图师"), TEXT("救援消息会立即存入角色档案，战败后仍会保留。"));
    ChartMessage = AddText(ChartPage, TEXT(""), 19);
    BuildResidentOffer(ChartPage, TEXT("BranchChart"));
    ChartStartButton = AddButton(ChartPage, TEXT("ChartDepartureButton"), TEXT("按勘测图出征"));
    ChartStartButton->OnClicked.AddDynamic(this, &ThisClass::ChartStartClicked);
    BranchChartButton = AddButton(ChartPage, TEXT("BranchChartDeparture"), TEXT("按支路勘测图出征"));
    BranchChartButton->OnClicked.AddDynamic(this, &ThisClass::BranchChartClicked);
    BranchChartButton->GetParent()->SetVisibility(ESlateVisibility::Collapsed);
    VeteranChartButton = AddButton(ChartPage, TEXT("VeteranChartButton"), TEXT("悬赏勘测 · 再次挑战"));
    VeteranChartButton->OnClicked.AddDynamic(this, &ThisClass::VeteranChartClicked);
    AddButton(ChartPage, TEXT("ReturnFromChartButton"), TEXT("返回"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    CampExitPage = AddPage(TEXT("离开营地"), TEXT("已保存的角色和营地成长将在下次进入时保留。"));
    AddButton(CampExitPage, TEXT("ReturnToTitleButton"), TEXT("返回标题"))
        ->OnClicked.AddDynamic(this, &ThisClass::TitleClicked);
    AddButton(CampExitPage, TEXT("QuitGameButton"), TEXT("退出游戏"))
        ->OnClicked.AddDynamic(this, &ThisClass::QuitClicked);
    AddButton(CampExitPage, TEXT("ReturnToCampButton"), TEXT("返回营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    CampConfirmationPage = AddPage(TEXT("确认离开"), TEXT("再次进入游戏时，可以从营地开始新的远征。"));
    CampConfirmation = AddText(CampConfirmationPage, TEXT(""), 24);
    AddButton(CampConfirmationPage, TEXT("ConfirmCampExitButton"), TEXT("确认"))
        ->OnClicked.AddDynamic(this, &ThisClass::ConfirmExitClicked);
    AddButton(CampConfirmationPage, TEXT("CancelCampExitButton"), TEXT("取消"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    BuildLegacyInventoryPage();
    BuildRecordPage();
    BuildResidentPages();
    GuidePage = AddPage(TEXT("远征手册"), TEXT("查看本层目标、失踪居民的线索与各房间用途。"));
    auto* GuideScroll = WidgetTree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("ExpeditionGuideList"));
    GuidePage->AddChildToVerticalBox(GuideScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    GuideEntries = WidgetTree->ConstructWidget<UVerticalBox>();
    GuideScroll->AddChild(GuideEntries);
    GuideClaimFeedback = AddText(GuidePage, TEXT(""), 17);
    CollectGuideButton = AddButton(GuidePage, TEXT("CollectDeferredTrophies"), TEXT("领取待整理的首领赏格"));
    CollectGuideButton->OnClicked.AddDynamic(this, &ThisClass::CollectGuideTrophies);
    AddButton(GuidePage, TEXT("ReturnFromGuideButton"), TEXT("返回营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    BuildPreferencesPage();
    BuildQuestPage();
    BuildSuppliesPage();
    BuildCampSnapshotPage();
    // 单独追加，保留原有页面索引和存档、建房、入房的请求校验。
    DeparturePage = AddPage(TEXT("出征星盘"), TEXT("独自踏入地牢，或与同一局域网内的伙伴同行。"));
    AddButton(DeparturePage, TEXT("SanctuarySolo"), TEXT("单人远征"))->OnClicked.AddDynamic(this, &ThisClass::DepartSolo);
    AddButton(DeparturePage, TEXT("SanctuaryCreate"), TEXT("创建房间"))->OnClicked.AddDynamic(this, &ThisClass::CreateClicked);
    AddButton(DeparturePage, TEXT("SanctuaryJoin"), TEXT("加入房间"))->OnClicked.AddDynamic(this, &ThisClass::JoinPageClicked);
    AddButton(DeparturePage, TEXT("SanctuaryRecord"), TEXT("远征记录"))->OnClicked.AddDynamic(this, &ThisClass::OpenRecordPage);
    AddButton(DeparturePage, TEXT("SanctuaryBack"), TEXT("返回营地"))->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    Modal = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("RoomErrorDialog"));
    Modal->SetBrushColor(FLinearColor(.025f, .025f, .03f, .99f));
    Modal->SetPadding(FMargin(32));
    auto* ModalSize = WidgetTree->ConstructWidget<USizeBox>();
    ModalSize->SetWidthOverride(620);
    ModalSize->AddChild(Modal);
    auto* ModalSlot = Root->AddChildToOverlay(ModalSize);
    ModalSlot->SetHorizontalAlignment(HAlign_Center);
    ModalSlot->SetVerticalAlignment(VAlign_Center);
    auto* ModalColumn = WidgetTree->ConstructWidget<UVerticalBox>();
    Modal->AddChild(ModalColumn);
    AddText(ModalColumn, TEXT("提示"), 30);
    ModalText = AddText(ModalColumn, TEXT(""), 22);
    auto* Dismiss = AddButton(ModalColumn, TEXT("DismissRoomErrorButton"), TEXT("确定"));
    ActionButtons.Remove(Dismiss);
    Dismiss->OnClicked.AddDynamic(this, &ThisClass::DismissClicked);
    Modal->SetVisibility(ESlateVisibility::Collapsed);
}
void URoomMenuWidget::NativeConstruct()
{
    Super::NativeConstruct();
    if (auto* R = Rooms())
        ChangeHandle = R->OnChanged.AddUObject(this, &ThisClass::Refresh);
    Refresh();
}
void URoomMenuWidget::NativeDestruct()
{
    CloseCampWalk();
    if (auto* R = Rooms())
        R->OnChanged.Remove(ChangeHandle);
    Super::NativeDestruct();
}
void URoomMenuWidget::NativeTick(const FGeometry& G, float Delta)
{
    Super::NativeTick(G, Delta);
    RefreshElapsed += Delta;
    if (RefreshElapsed > .25f)
    {
        RefreshElapsed = 0;
        Refresh();
    }
    FocusActivePage();
}

void URoomMenuWidget::FocusActivePage()
{
    auto* Owner = GetOwningPlayer();
    if (!Owner || !Pages)
    {
        LastFocusPage.Reset();
        return;
    }
    if (CampWalk && CampWalk->IsVisible())
    {
        // 初次加到视口时控件路径可能尚未就绪。只在切换时重试，不抢回 Alt+Tab 后的焦点。
        if (LastFocusPage.Get() != CampWalk && !CampWalk->HasUserFocus(Owner))
        {
            CampWalk->SetUserFocus(Owner);
        }
        if (CampWalk->HasUserFocus(Owner))
        {
            LastFocusPage = CampWalk;
        }
        return;
    }
    UWidget* Page = Modal && Modal->IsVisible() ? static_cast<UWidget*>(Modal.Get()) : Pages->GetActiveWidget();
    if (!Page || Page == LastFocusPage.Get())
    {
        return;
    }
    if (Page->HasUserFocus(Owner) || Page->HasUserFocusedDescendants(Owner))
    {
        LastFocusPage = Page;
        return;
    }
    UWidget* Target = nullptr;
    if (Page == Modal)
    {
        Target = GetWidgetFromName(TEXT("DismissRoomErrorButton"));
    }
    else if (Page == CampConfirmationPage)
    {
        Target = GetWidgetFromName(TEXT("CancelCampExitButton"));
    }
    else
    {
        // 检查祖先，防止选到尚未解锁的 NPC 按钮或大厅里仅房主可见的操作。
        for (const auto& Button : ActionButtons)
        {
            UWidget* Parent = Button.Get();
            while (Parent && Parent != Page && Parent->IsVisible() && Parent->GetIsEnabled())
            {
                Parent = Parent->GetParent();
            }
            if (Parent == Page)
            {
                Target = Button;
                break;
            }
        }
    }
    if (Target && Target->GetCachedWidget().IsValid())
    {
        Target->SetUserFocus(Owner);
        LastFocusPage = Page;
    }
}
void URoomMenuWidget::ShowModeSelection()
{
    CloseCampWalk();
    if (auto* Audio = GetWorld() ? GetWorld()->GetSubsystem<UExpeditionAudioPreferences>() : nullptr)
    {
        Audio->SetMusicStage(EExpeditionMusicStage::Camp);
    }
    bLobby = false;
    if (Pages)
    {
        RefreshLegacyInventoryEntry();
        Pages->SetActiveWidgetIndex(0);
        RefreshCampObjective();
    }
    Refresh();
}
void URoomMenuWidget::ShowProfessionSelection()
{
    bLobby = false;
    ProfessionError->SetText(FText::GetEmpty());
    Pages->SetActiveWidget(ProfessionPage);
    Refresh();
}

void URoomMenuWidget::ShowLobby()
{
    CloseCampWalk();
    if (auto* Audio = GetWorld() ? GetWorld()->GetSubsystem<UExpeditionAudioPreferences>() : nullptr)
    {
        Audio->SetMusicStage(EExpeditionMusicStage::Camp);
    }
    bLobby = true;
    if (Pages)
    {
        Pages->SetActiveWidgetIndex(3);
        RefreshCampObjective();
    }
    Refresh();
}
// 子系统通知及菜单定时调用。根据当前页面、选档状态和大厅权限更新可交互性。
void URoomMenuWidget::Refresh()
{
    auto* R = Rooms();
    if (!R || !Pages)
        return;
    const int32 PageIndex = Pages->GetActiveWidgetIndex();
    const bool bSupplies = Pages->GetActiveWidget() == SuppliesPage;
    const bool bTallPage = PageIndex == 0 || Pages->GetActiveWidget() == QuestPage || bSupplies ||
                           Pages->GetActiveWidget() == RecordPage || Pages->GetActiveWidget() == ForgePage ||
                           Pages->GetActiveWidget() == TutorPage ||
                           (Pages->GetActiveWidget() == ChartPage && bHasChart);
    const float FrameHeight = PageIndex == 3 ? 910.f : (bTallPage ? 840.f : 660.f);
    auto* Frame = CastChecked<USizeBox>(GetWidgetFromName(TEXT("RoomFrame")));
    Frame->SetWidthOverride(bSupplies ? 920.f : 760.f);
    Frame->SetHeightOverride(FrameHeight);
    const bool Busy = R->IsBusy();
    const bool HasError = !R->LastError.IsEmpty();
    if (CampWalk && (Busy || HasError))
    {
        CloseCampWalk();
    }
    // 步行接管输入时，周期刷新也不能重新启用被隐藏的营地菜单。
    Pages->SetIsEnabled(!HasError && (!CampWalk || !CampWalk->IsVisible()));
    for (const auto& B : ActionButtons)
        if (B)
            B->SetIsEnabled(!Busy && !HasError);
    RefreshCampSnapshotControls();
    const bool bNeedsRecord = EntryStatus.Action != EExpeditionEntry::Free;
    // 未结远征、读档异常或大厅切换期间只显示价格。返回营地仍然可用。
    const bool bCanShop = R->State == ERoomFlowState::Idle && !HasError && !bLobby &&
                          Pages->GetActiveWidget() == QuestPage && QuestCharacter.IsValid() && QuestGeneration >= 0;
    for (const auto& Offer : QuestOfferButtons)
    {
        Offer->SetIsEnabled(bCanShop);
    }
    QuestConfirm->SetIsEnabled(bCanShop && PendingQuestOffer.IsSet());
    RefreshSupplyControls(bSupplies && R->State == ERoomFlowState::Idle && !bLobby && !Busy && !HasError);
    JoinPassword->SetIsEnabled(!Busy && !HasError);
    ChartStartButton->SetIsEnabled(!bNeedsRecord && bHasChart && !Busy && !HasError && !bLobby);
    BranchChartButton->SetIsEnabled(bHasBranchChart && ChartStartButton->GetIsEnabled());
    VeteranChartButton->SetIsEnabled(!bNeedsRecord && bCanLeadBounty && !Busy && !HasError && !bLobby);
    FString Status;
    switch (R->State)
    {
    case ERoomFlowState::Creating:
        Status = TEXT("正在创建房间…");
        break;
    case ERoomFlowState::Searching:
        Status = TEXT("正在搜索局域网房间…");
        break;
    case ERoomFlowState::Joining:
        Status = TEXT("正在连接房间…");
        break;
    case ERoomFlowState::Updating:
        Status = TEXT("正在更新房间密码…");
        break;
    case ERoomFlowState::Starting:
        Status = TEXT("正在进入游戏…");
        break;
    case ERoomFlowState::Leaving:
        Status = TEXT("正在离开房间…");
        break;
    default:
        Status = TEXT("当前存档：") + R->SelectedPlayerName;
    }
    StatusText->SetText(Pages->GetActiveWidget() == ProfessionPage ? FText::GetEmpty() : FText::FromString(Status));
    if (HasError)
    {
        ModalText->SetText(R->LastError);
        Modal->SetVisibility(ESlateVisibility::Visible);
    }
    else
        Modal->SetVisibility(ESlateVisibility::Collapsed);
    if (!bLobby)
        return;
    const auto* GS = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (!GS)
        return;
    PasswordText->SetText(FText::FromString(TEXT("房间密码：") + GS->RoomPassword));
    FString Members = FString::Printf(TEXT("房间玩家  %d / %d\n"), GS->PlayerArray.Num(), GS->Capacity);
    if (GS->bVeteranBounty)
    {
        Members += TEXT("悬赏勘测 · 悬赏房普通护卫生命额外增加 25%，个人悬赏金币翻倍\n");
    }
    for (const APlayerState* Player : GS->PlayerArray)
    {
        if (!IsValid(Player))
        {
            continue;
        }
        const AMyPlayerState* State = Cast<AMyPlayerState>(Player);
        FString Profession = TEXT("正在读取职业");
        if (State && State->Profession == EPlayerProfession::Mage)
        {
            Profession = TEXT("法师");
        }
        else if (State && State->Profession == EPlayerProfession::Stander)
        {
            Profession = TEXT("Stander");
        }
        const TCHAR* Role = TEXT("未准备");
        if (Player == GS->RoomOwner)
        {
            Role = TEXT("房主");
        }
        else if (GS->IsMemberReady(Player))
        {
            Role = TEXT("已准备");
        }
        Members += FString::Printf(TEXT("%s  · %s  · %s\n"), *Player->GetPlayerName(), *Profession, Role);
    }
    MembersText->SetText(FText::FromString(Members.TrimEnd()));
    const bool Host = GS->RoomOwner && GetOwningPlayer() && GS->RoomOwner == GetOwningPlayer()->PlayerState;
    NewPassword->SetVisibility(Host ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    NewPassword->SetIsEnabled(!Busy && !HasError);
    ChangeButton->SetIsEnabled(Host && !Busy && !HasError && !GS->bStarting);
    const bool bCanStart = GS->CanStartRoom(GetOwningPlayer());
    StartButton->SetIsEnabled(!Busy && !HasError && bCanStart);
    CastChecked<UTextBlock>(StartButton->GetContent())
        ->SetText(FText::FromString(bNeedsRecord ? TEXT("查看远征记录") : TEXT("开始游戏")));
    ChangeButton->SetVisibility(Host ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    StartButton->SetVisibility(Host ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    LobbyChartButton->GetParent()->SetVisibility(Host ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    LobbyChartButton->SetIsEnabled(!bNeedsRecord && Host && !Busy && !HasError && !GS->bStarting);
    ChartStartButton->SetIsEnabled(!bNeedsRecord && bHasChart && Host && bCanStart && !Busy && !HasError &&
                                   !GS->bStarting);
    BranchChartButton->SetIsEnabled(bHasBranchChart && !GS->bVeteranBounty && ChartStartButton->GetIsEnabled());
    CastChecked<UTextBlock>(BranchChartButton->GetContent())
        ->SetText(FText::FromString(GS->bVeteranBounty ? TEXT("支路图 · 请先改回普通远征") : TEXT("按支路勘测图出征")));
    VeteranChartButton->SetIsEnabled(!bNeedsRecord && (bCanLeadBounty || GS->bVeteranBounty) && Host && !Busy &&
                                     !HasError && !GS->bStarting);
    if (auto* Label = Cast<UTextBlock>(VeteranChartButton->GetContent()))
    {
        Label->SetText(FText::FromString(GS->bVeteranBounty ? TEXT("改回普通远征") : TEXT("向队伍公布悬赏勘测")));
    }
    const auto* LocalMember = GetOwningPlayerState<AMyPlayerState>();
    const bool bShowReady = GS->RoomOwner && LocalMember && !Host;
    ReadyButton->SetVisibility(bShowReady ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    ReadyButton->SetIsEnabled(bShowReady && LocalMember->Profession != EPlayerProfession::Unselected &&
                              GS->PlayerArray.Contains(LocalMember) && !Busy && !HasError && !GS->bStarting);
    const bool bLocalReady = GS->IsMemberReady(LocalMember);
    CastChecked<UTextBlock>(ReadyButton->GetChildAt(0))->SetText(
        FText::FromString(bLocalReady ? TEXT("取消准备") : TEXT("准备出发")));
    FString Hint = TEXT("确认职业后准备出发");
    if (GS->bStarting)
    {
        Hint = TEXT("队伍已出发，正在加载地图…");
    }
    else if (bNeedsRecord)
    {
        Hint = EntryStatus.Hint(true, Host);
    }
    else if (Host)
    {
        Hint = bCanStart ? TEXT("点击开始，一起进入地牢远征") : TEXT("等待队友准备出发");
    }
    else if (bLocalReady)
    {
        Hint = TEXT("已准备，等待房主开始远征");
    }
    LobbyHint->SetText(FText::FromString(Hint));
}

// 公开远征入口由子系统生成本次出征参数。
void URoomMenuWidget::SingleClicked()
{
    if (auto* RoomService = Rooms())
    {
        RoomService->StartSingleExpedition();
    }
}

// 角色、灯光和地形都属于当前关卡。只在最上层放透明的交互提示和键盘输入。
void URoomMenuWidget::OpenCampWalk()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || !Game->SelectedCharacterId.IsValid() || !Rooms() || Rooms()->IsBusy() ||
        !Rooms()->LastError.IsEmpty() ||
        (!GetOwningPlayer()->IsA<ACampSanctuaryController>() && !GetOwningPlayer()->IsA<ARoomLobbyController>()))
    {
        return;
    }
    if (!CampWalk)
    {
        CampWalk = CreateWidget<UExpeditionCampWalkWidget>(GetOwningPlayer(), UExpeditionCampWalkWidget::StaticClass());
        if (!CampWalk)
        {
            return;
        }
        CampWalk->bLobbyVisit = bLobby;
        CampWalk->OnDestination.BindUObject(this, &ThisClass::VisitCampStation);
        auto* Overlay = CastChecked<UOverlay>(WidgetTree->RootWidget);
        auto* WalkSlot = Overlay->AddChildToOverlay(CampWalk);
        WalkSlot->SetHorizontalAlignment(HAlign_Fill);
        WalkSlot->SetVerticalAlignment(VAlign_Fill);
    }
    bFromDeparture = false;
    Backdrop->SetVisibility(ESlateVisibility::Collapsed);
    MenuFrame->SetVisibility(ESlateVisibility::Collapsed);
    Pages->SetIsEnabled(false);
    CampWalk->ResumeWalk();
}

// 只有从星盘打开的加入页和记录页才回到星盘。大厅中直接使用原房主/准备页。
void URoomMenuWidget::ShowDeparture()
{
    bFromDeparture = true;
    RefreshCampObjective();
    auto* Solo = CastChecked<UButton>(GetWidgetFromName(TEXT("SanctuarySolo")));
    auto* Label = CastChecked<UTextBlock>(Solo->GetContent());
    Label->SetText(FText::FromString(EntryStatus.Action == EExpeditionEntry::Free ? TEXT("单人远征")
                                                                                  : TEXT("继续或处理上次远征")));
    Pages->SetActiveWidget(DeparturePage);
    Refresh();
}

// 有未结的票据时先让本人选择恢复、结算或放弃，避免误开新局。
void URoomMenuWidget::DepartSolo()
{
    if (EntryStatus.Action != EExpeditionEntry::Free)
    {
        OpenRecordPage();
        return;
    }
    SingleClicked();
}

// 打开服务前再次读取所属角色的服务资格；已离开或旅行的旧视口不会提交营地事务。
void URoomMenuWidget::VisitCampStation(FName Station)
{
    if (!CampWalk)
    {
        return;
    }
    if (Station.IsNone() || !Rooms() || Rooms()->IsBusy() || !Rooms()->LastError.IsEmpty())
    {
        CloseCampWalk();
        SetUserFocus(GetOwningPlayer());
        return;
    }
    CampWalk->SetVisibility(ESlateVisibility::Collapsed);
    Backdrop->SetVisibility(ESlateVisibility::HitTestInvisible);
    MenuFrame->SetVisibility(ESlateVisibility::Visible);
    Pages->SetIsEnabled(true);
    if (Station == TEXT("Departure"))
    {
        if (bLobby)
        {
            ShowLobby();
        }
        else
        {
            ShowDeparture();
        }
    }
    else if (Station == TEXT("Courier"))
    {
        if (bLobby)
        {
            GuideClicked();
        }
        else if (Rooms()->State == ERoomFlowState::Idle)
        {
            OpenQuestPage();
        }
        else
        {
            CloseCampWalk();
        }
    }
    else if (Station == TEXT("Cartographer"))
    {
        ChartClicked();
    }
    else if (Station == TEXT("Smith"))
    {
        OpenForge();
    }
    else if (Station == TEXT("RuneTutor"))
    {
        OpenTutor();
    }
    SetUserFocus(GetOwningPlayer());
}

// 解除菜单回调、还原 UI。这里不销毁世界或受控角色。
void URoomMenuWidget::CloseCampWalk()
{
    if (CampWalk)
    {
        Backdrop->SetVisibility(ESlateVisibility::HitTestInvisible);
        MenuFrame->SetVisibility(ESlateVisibility::Visible);
        Pages->SetIsEnabled(true);
        CampWalk->OnDestination.Unbind();
        CampWalk->RemoveFromParent();
        CampWalk = nullptr;
    }
}

// 绘图师可提供获救时的地形、支路图和悬赏勘测，分别核对各自解锁条件。
void URoomMenuWidget::ChartClicked()
{
    // 只在打开对话时读角色记录。周期性的 Refresh 仅根据缓存状态与大厅成员就绪状态更新按钮。
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    int32 Seed = 0;
    bHasChart = Game && ExpeditionCamp::FindChart(*Game, Seed, Error);
    bHasBranchChart = bHasChart && CampSupplies::HasBranchChart(*Game);
    if (!Game)
    {
        Error = FText::FromString(TEXT("无法读取当前角色的营地档案。"));
    }
    FText Message;
    if (!Error.IsEmpty())
    {
        Message = Error;
    }
    else if (const auto* Resident = GetDefault<UExpeditionGuideSettings>()->FindPublishedResident(TEXT("Cartographer")))
    {
        Message = UExpeditionLocalSettings::FormatInteractionText(bHasChart ? Resident->ServiceHint : Resident->RescueHint);
    }
    else
    {
        Message = FText::FromString(bHasChart ? TEXT("绘图师已在营地登记。") : TEXT("手册中暂无绘图师线索。"));
    }
    const auto* Ticket = Game && bHasChart ? UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Error) : nullptr;
    bCanLeadBounty = Ticket && Ticket->bClosed && Ticket->CanLeadBounty();
    if (bHasChart)
    {
        FString Extra = bCanLeadBounty
                            ? TEXT("\n悬赏勘测已解锁。两层悬赏房的普通护卫生命额外增加 25%，个人悬赏金币翻倍。")
                            : TEXT("\n击败第二层守关者，从关底撤离并完成结算后，可发起悬赏勘测。");
        if (bHasBranchChart)
        {
            Extra += TEXT("\n支路图已解锁。首层可先到委托房，从三种支线中选一份。");
        }
        Message = Error.IsEmpty() ? FText::FromString(Message.ToString() + Extra) : Error;
    }
    ChartMessage->SetText(Message);
    ReadResidentOffer(TEXT("BranchChart"), bHasChart && Error.IsEmpty(),
                      bHasBranchChart || Seed == CampSupplies::BranchSeed);
    BranchChartButton->GetParent()->SetVisibility(bHasBranchChart ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    if (!bLobby)
    {
        CastChecked<UTextBlock>(BranchChartButton->GetContent())->SetText(FText::FromString(TEXT("按支路勘测图出征")));
        CastChecked<UTextBlock>(VeteranChartButton->GetContent())->SetText(FText::FromString(TEXT("按悬赏勘测图出征")));
    }
    VeteranChartButton->GetParent()->SetVisibility(bHasChart ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    ChartStartButton->GetParent()->SetVisibility(bHasChart ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    Pages->SetActiveWidget(ChartPage);
    Refresh();
}

void URoomMenuWidget::ChartStartClicked()
{
    if (auto* Service = Rooms())
    {
        Service->StartChartExpedition();
    }
}

// 已购许可仅用于入口展示，进入单人游戏或带队时仍需居民资格和当前房间状态校验。
void URoomMenuWidget::BranchChartClicked()
{
    if (auto* Service = Rooms(); Service && Pages->GetActiveWidget() == ChartPage && bHasBranchChart &&
                                 BranchChartButton->GetIsEnabled())
    {
        Service->StartBranchExpedition();
    }
}

void URoomMenuWidget::VeteranChartClicked()
{
    if (auto* Service = Rooms())
    {
        Service->ChooseVeteranChart();
        if (bLobby && Service->LastError.IsEmpty())
        {
            ShowLobby();
        }
    }
}

void URoomMenuWidget::CampExitClicked()
{
    Pages->SetActiveWidget(CampExitPage);
}

void URoomMenuWidget::TitleClicked()
{
    bConfirmQuit = false;
    CampConfirmation->SetText(FText::FromString(TEXT("返回游戏标题画面？")));
    Pages->SetActiveWidget(CampConfirmationPage);
}

void URoomMenuWidget::QuitClicked()
{
    bConfirmQuit = true;
    CampConfirmation->SetText(FText::FromString(TEXT("现在退出游戏？")));
    Pages->SetActiveWidget(CampConfirmationPage);
}

void URoomMenuWidget::ConfirmExitClicked()
{
    if (Pages->GetActiveWidget() == CampConfirmationPage && Rooms())
    {
        Rooms()->LeaveCamp(bConfirmQuit);
    }
}

void URoomMenuWidget::ContinueClicked()
{
    if (auto* RoomService = Rooms())
    {
        RoomService->StartSinglePlayer();
    }
}
void URoomMenuWidget::SwordTrialClicked()
{
    if (Rooms())
        Rooms()->StartSwordShieldTrial();
}
void URoomMenuWidget::MageProfessionClicked()
{
    ConfirmProfession(EPlayerProfession::Mage);
}

void URoomMenuWidget::StanderProfessionClicked()
{
    ConfirmProfession(EPlayerProfession::Stander);
}

void URoomMenuWidget::ConfirmProfession(EPlayerProfession Profession)
{
    auto* HUD = Cast<ALoadScreenHUD>(GetOwningPlayer()->GetHUD());
    if (!HUD || !HUD->LoadScreenViewModel || !HUD->LoadScreenViewModel->ConfirmNewSlotProfession(Profession))
    {
        ProfessionError->SetText(FText::FromString(TEXT("无法创建存档，请确认存档槽位可用后重试。")));
    }
}
void URoomMenuWidget::MultiplayerClicked()
{
    Pages->SetActiveWidgetIndex(1);
}
void URoomMenuWidget::CreateClicked()
{
    if (Rooms())
        Rooms()->CreateRoom();
}
void URoomMenuWidget::JoinPageClicked()
{
    Pages->SetActiveWidgetIndex(2);
    JoinPassword->SetKeyboardFocus();
}
void URoomMenuWidget::JoinClicked()
{
    if (Rooms())
        Rooms()->JoinRoom(JoinPassword->GetText().ToString());
}
// 按当前页面回到上一级；离开整备页先清除报价，再读取可能已变更的印记与元素球。
void URoomMenuWidget::BackClicked()
{
    if (Pages->GetActiveWidget() == SuppliesPage)
    {
        LeaveSupplies();
        return;
    }
    if (bFromDeparture && (Pages->GetActiveWidgetIndex() == 2 || Pages->GetActiveWidget() == RecordPage))
    {
        ShowDeparture();
        return;
    }
    if (Pages->GetActiveWidget() == DeparturePage)
    {
        Pages->SetActiveWidgetIndex(0);
        OpenCampWalk();
        return;
    }
    if (CampWalk && (Pages->GetActiveWidget() == ChartPage || Pages->GetActiveWidget() == ForgePage ||
                     Pages->GetActiveWidget() == TutorPage || Pages->GetActiveWidget() == QuestPage ||
                     Pages->GetActiveWidget() == GuidePage))
    {
        PendingQuestOffer.Reset();
        Pages->SetActiveWidgetIndex(bLobby ? 3 : 0);
        OpenCampWalk();
        return;
    }
    if (Pages->GetActiveWidget() == CampConfirmationPage)
    {
        Pages->SetActiveWidget(CampExitPage);
        return;
    }
    if (Pages->GetActiveWidget() == ForgePage || Pages->GetActiveWidget() == TutorPage ||
        Pages->GetActiveWidget() == RecordPage || Pages->GetActiveWidget() == ChartPage || Pages->GetActiveWidget() == CampExitPage ||
        Pages->GetActiveWidget() == GuidePage || Pages->GetActiveWidget() == PreferencesPage ||
        Pages->GetActiveWidget() == QuestPage || Pages->GetActiveWidget() == CampSnapshotPage)
    {
        SnapshotCharacter.Invalidate();
        PendingQuestOffer.Reset();
        Pages->SetActiveWidgetIndex(bLobby ? 3 : 0);
        RefreshCampObjective();
        Refresh();
        return;
    }
    const int32 Index = Pages->GetActiveWidgetIndex();
    if (Index == 0 || Pages->GetActiveWidget() == ProfessionPage)
    {
        if (auto* HUD = Cast<ALoadScreenHUD>(GetOwningPlayer()->GetHUD()))
        {
            HUD->ShowSaveSelection();
        }
        else if (!bLobby && Rooms() && !Rooms()->IsBusy() && GetOwningPlayer()->IsA<ACampSanctuaryController>())
        {
            Rooms()->bReturnToMode = false;
            UGameplayStatics::OpenLevel(this, TEXT("/Game/levels/LoadMenu"), true);
        }
    }
    else
        Pages->SetActiveWidgetIndex(Index == 2 ? 1 : 0);
}
// 键盘从整备回到原位置。在岗位打开的多层页面使用相同的返回函数，保留取消报价等清理。
FReply URoomMenuWidget::NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event)
{
    if (Event.GetKey() == EKeys::Escape && !Event.IsRepeat() && Pages && Rooms() && !Rooms()->IsBusy() &&
        Rooms()->LastError.IsEmpty() && (!CampWalk || !CampWalk->IsVisible()))
    {
        if ((Pages->GetActiveWidgetIndex() == 0 && GetOwningPlayer()->IsA<ACampSanctuaryController>()) ||
            (bLobby && Pages->GetActiveWidgetIndex() == 3))
        {
            OpenCampWalk();
            return FReply::Handled();
        }
        if (CampWalk || bFromDeparture)
        {
            BackClicked();
            return FReply::Handled();
        }
    }
    return Super::NativeOnKeyDown(Geometry, Event);
}

void URoomMenuWidget::LeaveClicked()
{
    if (Rooms())
        Rooms()->LeaveRoom();
}
void URoomMenuWidget::ChangeClicked()
{
    if (auto* PC = Cast<ARoomLobbyController>(GetOwningPlayer()))
        PC->ServerChangePassword(NewPassword->GetText().ToString());
}
// 活动角色优先打开同一记录页，由原有恢复入口核对队员、票据、难度和房主身份。
void URoomMenuWidget::StartClicked()
{
    if (EntryStatus.Action != EExpeditionEntry::Free)
    {
        OpenRecordPage();
        return;
    }
    if (auto* PC = Cast<ARoomLobbyController>(GetOwningPlayer()))
    {
        PC->ServerStartGame();
    }
}

void URoomMenuWidget::ReadyClicked()
{
    auto* Controller = Cast<ARoomLobbyController>(GetOwningPlayer());
    const auto* Lobby = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (Controller && Lobby)
    {
        Controller->RequestExpeditionReady(!Lobby->IsMemberReady(Controller->PlayerState));
    }
}
void URoomMenuWidget::DismissClicked()
{
    if (Rooms())
        Rooms()->ClearError();
}
