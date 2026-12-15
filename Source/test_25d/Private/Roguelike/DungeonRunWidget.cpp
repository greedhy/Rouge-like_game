// 调用链：本地控制器创建 HUD → 快照刷新委托、事件导航和职业选项 → 本机预览及确认 → 服务器房间交互。
#include "Roguelike/DungeonRunWidget.h"
#include "Roguelike/DungeonAugmentTypes.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Roguelike/ExpeditionEntryStatus.h"
#include "Roguelike/ExpeditionSession.h"
#include "Game/MyGameInstance.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Game/CampWorkshop.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonMapProjection.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "Camera/PlayerCameraManager.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ScrollBox.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "UI/HUD/MyHUD.h"
#include "UI/Widget/PlayerKillScoreWidget.h"

namespace
{
    constexpr float RunPanelWidth = 330.f;
    constexpr float RunPanelInset = 18.f;
    constexpr float RunPanelPadding = 12.f;
    constexpr float RunPanelGap = 8.f;
    constexpr float AugmentTextWidth = RunPanelWidth - 40.f;

    /** 显示该选项对正式技能或装备的影响及确认时的费用。 */
    FText DescribeBuildPreview(EDungeonInteraction Action)
    {
        switch (Action)
        {
        case EDungeonInteraction::InstallFireBoltChain:
            return NSLOCTEXT("DungeonRun", "PreviewChain", "逐跳火球 · 1 枚元素球\n正式火球术命中后，向命中点附近的下一名敌人发射同元素弹体，包含第一枚最多 3 枚。可与一种元素改装共存。");
        case EDungeonInteraction::RemoveFireBoltChain:
            return NSLOCTEXT("DungeonRun", "PreviewRemoveChain", "拆除逐跳火球 · 不返还元素球\n正式火球术恢复单枚弹体，保留当前元素。");
        case EDungeonInteraction::InstallWaterBolt:
            return NSLOCTEXT("DungeonRun", "PreviewWater",
                             "潮汐弹 · 1 枚元素球\n用原火球键发射水弹，命中施加潮湿。冰击追击潮湿敌人，或水弹命中冻僵敌人，都可触发冻结。\n每人可装一种元素，可与逐跳共存。");
        case EDungeonInteraction::InstallIceBolt:
            return NSLOCTEXT("DungeonRun", "PreviewIce",
                             "凝霜弹 · 1 枚元素球\n用原火球键发射冰弹，命中施加冻僵，减慢敌人的移动和攻击。命中冻僵或潮湿敌人可将其冻结，使其短暂停止行动。\n每人可装一种元素，可与逐跳共存。");
        case EDungeonInteraction::RemoveWaterBolt:
        case EDungeonInteraction::RemoveIceBolt:
            return NSLOCTEXT("DungeonRun", "PreviewRemoveElement", "拆除当前元素 · 不返还元素球\n正式火球术恢复原始火元素，保留逐跳改装。");
        case EDungeonInteraction::ClaimSwordShield:
            return NSLOCTEXT("DungeonRun", "PreviewSwordShield", "剑盾 · 1 枚元素球 · 本局可兑换一次\n武器将放入背包。装备后可使用剑盾招式、格挡与弹反，成功撤离可带回。");
        case EDungeonInteraction::ClaimHammer:
            return NSLOCTEXT("DungeonRun", "PreviewHammer", "战锤 · 1 枚元素球 · 本局可兑换一次\n武器将放入背包。装备后可使用战锤的范围打击招式，成功撤离可带回。");
        default:
            return FText::GetEmpty();
        }
    }

    FString RoomLabel(EDungeonRoomRole RoomRole)
    {
        if (const auto* Note = GetDefault<UExpeditionGuideSettings>()->FindRoomNote(RoomRole))
        {
            return Note->Label.ToString();
        }
        if (RoomRole == EDungeonRoomRole::Event)
        {
            return TEXT("委托");
        }
        return NSLOCTEXT("ExpeditionGuide", "UnknownRoom", "房间").ToString();
    }
    // 只认当前世界房主公布的安全点。重连、换层加载和终局期间不复用上个世界的房间号。
    FString DescribeCommittedRoom(const ADungeonRunDirector& Director, const FGuid& Run)
    {
        if (!Director.ExpeditionId.IsValid() || Director.RunId != Run || !Director.bExpeditionPartyReady ||
            Director.Phase == EDungeonRunPhase::Finished || Director.Phase == EDungeonRunPhase::Failed ||
            Director.CommittedSafeRoom.IsNone())
        {
            return {};
        }
        FString Location =
            FExpeditionEntryStatus::DescribeLocation(Director.ExpeditionFloor, Director.CommittedSafeRoom);
        const auto* Safe = Director.Rooms.FindByPredicate(
            [&Director](const auto& Room)
            {
                return Room.RoomId == Director.CommittedSafeRoom;
            });
        if (Safe)
        {
            Location += TEXT(" ") + RoomLabel(Safe->Role);
        }
        return Location;
    }

    // 打开确认框不会暂停队伍。战斗、探索和客人暂离的保存规则不同，按最新阶段重新生成提示。
    FString LeaveNotice(const ADungeonRunDirector* Director, const FString& Location, ENetMode Mode,
                        const FText& SaveFailure)
    {
        FString Notice;
        if (!SaveFailure.IsEmpty())
        {
            Notice = TEXT("保存失败，仍在本局。") + SaveFailure.ToString() + TEXT("\n请重试或取消返回。\n");
        }
        if (!Director || !Director->ExpeditionId.IsValid())
        {
            Notice += TEXT("离开不会保存当前位置。");
        }
        else if (Director->BlockedAutosave != EExpeditionAutosave::None)
        {
            Notice += TEXT("上次已保存 · ") + Location + TEXT("\n");
            Notice += Mode == NM_Client ? TEXT("暂离将中断队伍重试，未保存的变更可能丢失。")
                                        : TEXT("本次不再保存。未写入的奖励、交易和进度将丢失。");
            Notice += TEXT("重新读档后按实际记录继续。");
        }
        else if (Location.IsEmpty())
        {
            Notice += TEXT("尚未确认安全点，请等候队伍完成保存。");
        }
        else
        {
            Notice += TEXT("已保存 · ") + Location + TEXT("\n");
            if (Director->Phase == EDungeonRunPhase::Encounter)
            {
                Notice += TEXT("战斗从安全点重来，本场战利品不保留。");
            }
            else if (Mode == NM_Client)
            {
                Notice += TEXT("暂离不会另存进度，未保存的变化会丢失。");
            }
            else
            {
                Notice += TEXT("返回前将保存进度。战利品须成功撤离才能带出。");
            }
            Notice += TEXT("已救居民保留。");
        }
        if (Mode == NM_ListenServer)
        {
            Notice += TEXT("\n你是房主，返回将关闭大厅，全队回营。");
        }
        else if (Mode == NM_Client)
        {
            Notice += TEXT("\n你将暂离队伍，需与原房主重聚才能继续。");
        }
        return Notice;
    }

    FString PhaseLabel(EDungeonRunPhase RunPhase)
    {
        switch (RunPhase)
        {
        case EDungeonRunPhase::Loading:
            return TEXT("正在装配");
        case EDungeonRunPhase::Exploring:
            return TEXT("探索中");
        case EDungeonRunPhase::Encounter:
            return TEXT("战斗中");
        case EDungeonRunPhase::Victory:
            return TEXT("首领已击败 · 出口已开启");
        case EDungeonRunPhase::Finished:
            return TEXT("本局完成");
        case EDungeonRunPhase::Failed:
            return TEXT("本局结束");
        default:
            return TEXT("");
        }
    }
    UTextBlock* MakeRunText(UWidgetTree* Tree, UVerticalBox* Column, FName Name, int32 Size, FLinearColor Color)
    {
        auto* Text = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
        auto Font = Text->GetFont();
        Font.Size = Size;
        Text->SetFont(Font);
        Text->SetColorAndOpacity(FSlateColor(Color));
        Text->SetAutoWrapText(true);
        Text->SetVisibility(ESlateVisibility::HitTestInvisible);
        Column->AddChildToVerticalBox(Text)->SetPadding(FMargin(0, 0, 0, 5));
        return Text;
    }
    // 营地按钮使用相同的字号与点击区域。按钮由创建它的 HUD WidgetTree 持有。
    UButton* MakeCampButton(UWidgetTree* Tree, FName Name, const FText& Text)
    {
        auto* Button = Tree->ConstructWidget<UButton>(UButton::StaticClass(), Name);
        auto* Label = Tree->ConstructWidget<UTextBlock>();
        auto Font = Label->GetFont();
        Font.Size = 14;
        Label->SetFont(Font);
        Label->SetText(Text);
        Button->SetContent(Label);
        return Button;
    }
    // 从目的地反查当前房间的第一道门。地图是树，返程和去程都使用实际连接，不能按房号推测方向。
    int32 FindEventDoor(const FDungeonLayout& Layout, int32 Current, FName Destination)
    {
        if (Destination.IsNone() || Layout.Rooms[Current].RoomId == Destination)
        {
            return INDEX_NONE;
        }
        const int32 Goal = Layout.Rooms.IndexOfByPredicate(
            [Destination](const FDungeonRoomPlacement& Room)
            {
                return Room.RoomId == Destination;
            });
        if (Goal == INDEX_NONE)
        {
            return INDEX_NONE;
        }
        TArray<int32, TInlineAllocator<24>> Frontier;
        Frontier.Add(Goal);
        for (int32 Step = 0; Step < Frontier.Num(); ++Step)
        {
            const int32 Room = Frontier[Step];
            for (const auto& Link : Layout.Connections)
            {
                const int32 Other = Link.From == Room ? Link.To : Link.To == Room ? Link.From : INDEX_NONE;
                if (Other == Current)
                {
                    return Room;
                }
                if (Layout.Rooms.IsValidIndex(Other))
                {
                    Frontier.AddUnique(Other);
                }
            }
        }
        return INDEX_NONE;
    }

    // 复用普通房间的开门状态。个人导航只提示下一扇门，不假设未清场时可以通行。
    FString DoorHints(const ADungeonRunDirector* Director, FName CurrentRoom, FName Destination, FString& EventStep)
    {
        const auto* Generation = Director ? Director->GetGeneration() : nullptr;
        if (!Generation)
            return FString();
        const auto& Layout = Generation->Manifest.Layout;
        const int32 Current = Layout.Rooms.IndexOfByPredicate(
            [CurrentRoom](const auto& Entry)
            {
                return Entry.RoomId == CurrentRoom;
            });
        if (!Layout.Rooms.IsValidIndex(Current))
            return FString();
        const int32 EventDoor = FindEventDoor(Layout, Current, Destination);
        const auto& Content = Generation->Manifest.Content;
        const int32 Bounty = Content.FindBountyRoom(Layout);
        const auto* Contract = Content.FindFormation(Layout, Bounty);
        const bool bActiveContract = Contract && Director->Rooms.IsValidIndex(Bounty) &&
                                     Director->Rooms[Bounty].Phase != EDungeonRoomPhase::Cleared;
        TArray<FString> Hints;
        for (int32 Index = 0; Index < Layout.Connections.Num(); ++Index)
        {
            const auto& Link = Layout.Connections[Index];
            const int32 Other = Link.From == Current ? Link.To : Link.To == Current ? Link.From : INDEX_NONE;
            if (!Layout.Rooms.IsValidIndex(Other))
                continue;
            const auto Offset = Layout.Rooms[Other].Cell - Layout.Rooms[Current].Cell;
            const TCHAR* Direction = Offset.X > 0   ? TEXT("东")
                                     : Offset.X < 0 ? TEXT("西")
                                     : Offset.Y > 0 ? TEXT("北")
                                                    : TEXT("南");
            const bool bOpen = Director->OpenDoors.IsValidIndex(Index) && Director->OpenDoors[Index];
            // 事件房借用宝箱几何，房间交互和标签都以导演复制的运行时角色为准。
            const auto Role =
                Director->Rooms.IsValidIndex(Other) ? Director->Rooms[Other].Role : Layout.Rooms[Other].Role;
            FString Label = RoomLabel(Role);
            if (Other == EventDoor)
            {
                Label += TEXT("〔委托方向〕");
                EventStep = FString::Printf(TEXT(" · %s门%s"), Direction, bOpen ? TEXT("") : TEXT("已锁"));
            }
            // 在朝向支路目标的入口一侧提前标示。清场后撤去悬赏提示，避免折返时误以为还能领奖。
            if (bActiveContract && Layout.Rooms[Other].BranchId == Layout.Rooms[Bounty].BranchId &&
                (Layout.Rooms[Current].BranchId < 0 || (Other > Current && Other <= Bounty) || Other == Bounty))
            {
                Label += FString::Printf(TEXT("〔高危支路 · %s · 清剿额外 %d 金〕"), *Contract->Name.ToString(),
                                         Contract->BountyCoins);
            }
            Hints.Add(FString::Printf(TEXT("%s:%s%s"), Direction, *Label, bOpen ? TEXT("") : TEXT("[锁]")));
        }
        return FString::Join(Hints, TEXT("  "));
    }
} // namespace

// 索引随控件创建，不因其他槽位隐藏而重排。
void UDungeonRoomEventButton::BindEventSlot(int32 InIndex)
{
    OfferIndex = InIndex;
    SetVisibility(ESlateVisibility::Collapsed);
    OnPressed.AddUniqueDynamic(this, &ThisClass::RememberEventPress);
    OnClicked.AddUniqueDynamic(this, &ThisClass::SelectEvent);
}

// 只保留本次展示的身份，离开事件中心就作废。再次进入同一房间也需重新按下。
void UDungeonRoomEventButton::PresentEvent(ADungeonRunController& InController, bool bAtBoard)
{
    const auto& View = InController.RunView;
    if (!bAtBoard || !View.EventOffers.IsValidIndex(OfferIndex) || View.EventOffers[OfferIndex].IsEmpty())
    {
        if (RunId.IsValid())
        {
            ++DisplayRevision;
            RunId.Invalidate();
            Controller.Reset();
            SetVisibility(ESlateVisibility::Collapsed);
        }
        return;
    }
    auto* Label = CastChecked<UTextBlock>(GetContent());
    if (Controller.Get() != &InController || RunId != View.RunId || RoomId != View.CurrentRoom ||
        Label->GetText().ToString() != View.EventOffers[OfferIndex])
    {
        ++DisplayRevision;
        Controller = &InController;
        RunId = View.RunId;
        RoomId = View.CurrentRoom;
        Label->SetText(FText::FromString(View.EventOffers[OfferIndex]));
        SetVisibility(ESlateVisibility::Visible);
    }
}

// 按下后撤回候选，再按原位置松开鼠标不能接取新内容。
void UDungeonRoomEventButton::RememberEventPress()
{
    PressedRevision = DisplayRevision;
}

// 本地快照可能早于下一轮 HUD 刷新收到。提交之前核对实际按钮文字，最终由房主校验位置与目标。
void UDungeonRoomEventButton::SelectEvent()
{
    const bool bChanged = PressedRevision.IsSet() && PressedRevision.GetValue() != DisplayRevision;
    PressedRevision.Reset();
    auto* OwnerPC = Controller.Get();
    if (bChanged || !OwnerPC || !IsVisible() || !GetIsEnabled())
    {
        return;
    }
    const auto& View = OwnerPC->RunView;
    if (View.RunId == RunId && View.CurrentRoom == RoomId && View.EventRoom == RoomId && View.bCanInteract &&
        View.EventOffers.IsValidIndex(OfferIndex) && !View.EventOffers[OfferIndex].IsEmpty() &&
        CastChecked<UTextBlock>(GetContent())->GetText().ToString() == View.EventOffers[OfferIndex])
    {
        OwnerPC->ServerRoomInteraction(RunId, RoomId, EDungeonInteraction::AcceptRoomEvent, OfferIndex);
    }
}

void UDungeonAugmentChoiceButton::BindOffer(ADungeonRunController& InController, FGuid InRunId, int32 InOfferSerial,
                                           FName InCardId)
{
    Controller = &InController;
    RunId = InRunId;
    OfferSerial = InOfferSerial;
    CardId = InCardId;
    OnClicked.AddUniqueDynamic(this, &ThisClass::SelectOffer);
}

void UDungeonAugmentChoiceButton::BindReroll(ADungeonRunController& InController, FGuid InRunId, int32 InOfferSerial)
{
    BindOffer(InController, InRunId, InOfferSerial, NAME_None);
}

// 提交按钮自己的候选身份；重抽按钮没有对应的卡片 ID。
void UDungeonAugmentChoiceButton::SelectOffer()
{
    if (auto* OwningController = Controller.Get())
    {
        if (CardId.IsNone())
        {
            OwningController->RequestAugmentReroll(RunId, OfferSerial);
        }
        else
        {
            OwningController->RequestAugmentChoice(RunId, OfferSerial, CardId);
        }
    }
}

TSharedRef<SWidget> UDungeonRunWidget::RebuildWidget()
{
    // NativeConstruct runs after Slate caches the root, so install the native tree first.
    if (!WidgetTree)
        WidgetTree = NewObject<UWidgetTree>(this, TEXT("RunWidgetTree"));
    if (!WidgetTree->RootWidget)
    {
        auto* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RunRoot"));
        Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        WidgetTree->RootWidget = Root;
        auto* Border = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("RunPanelFrame"));
        Border->SetBrushColor(FLinearColor(.025f, .035f, .055f, .9f));
        Border->SetPadding(FMargin(RunPanelPadding));
        Border->SetClipping(EWidgetClipping::ClipToBounds);
        Border->SetVisibility(ESlateVisibility::Visible);
        // Disabled offers cannot handle pointer events. Consume their bubble at
        // the panel so clicking sold-out stock cannot start a world move/attack.
        Border->OnMouseButtonDownEvent.BindDynamic(this, &ThisClass::ConsumePanelPointer);
        Border->OnMouseButtonUpEvent.BindDynamic(this, &ThisClass::ConsumePanelPointer);
        Border->OnMouseDoubleClickEvent.BindDynamic(this, &ThisClass::ConsumePanelPointer);
        auto* PanelSlot = Root->AddChildToCanvas(Border);
        PanelSlot->SetAnchors(FAnchors(1.f, 0.f));
        PanelSlot->SetAlignment(FVector2D(1.f, 0.f));
        PanelSlot->SetPosition(FVector2D(-RunPanelInset, RunPanelInset));
        PanelSlot->SetAutoSize(true);
        auto* Width = WidgetTree->ConstructWidget<USizeBox>();
        PanelSize = Width;
        Width->SetWidthOverride(RunPanelWidth);
        Border->SetContent(Width);
        // 状态、危险提示与确认操作留在上方。长清单和装备等资料使用独立的滚动区域。
        auto* Panel = WidgetTree->ConstructWidget<UVerticalBox>();
        Width->SetContent(Panel);
        auto* Header = WidgetTree->ConstructWidget<UVerticalBox>();
        Panel->AddChildToVerticalBox(Header);
        auto* Column = WidgetTree->ConstructWidget<UVerticalBox>();
        DetailsScroll = WidgetTree->ConstructWidget<UScrollBox>();
        Panel->AddChildToVerticalBox(DetailsScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        DetailsScroll->AddChild(Column);
        Column->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        // 事件候选在可滚动区域顶部；战斗预警和退出确认始终使用独立的固定区域。
        RoomEventButtons.Reset();
        for (int32 Index = 0; Index < 3; ++Index)
        {
            const FName Name(*FString::Printf(TEXT("AcceptRoomEvent%d"), Index));
            auto* Button =
                WidgetTree->ConstructWidget<UDungeonRoomEventButton>(UDungeonRoomEventButton::StaticClass(), Name);
            Button->BindEventSlot(Index);
            Button->SetBackgroundColor(FLinearColor(.12f, .34f, .32f));
            auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
            auto Font = Label->GetFont();
            Font.Size = 12;
            Label->SetFont(Font);
            Label->SetAutoWrapText(true);
            Label->SetJustification(ETextJustify::Center);
            Button->SetContent(Label);
            Column->AddChildToVerticalBox(Button)->SetPadding(FMargin(0.f, 0.f, 0.f, 5.f));
            RoomEventButtons.Add(Button);
        }
        // 委托随个人状态滚动，保留固定区域用于战斗预警、撤离和改装确认。
        GuardianQuestButton = MakeCampButton(WidgetTree, TEXT("AcceptGuardianQuest"),
                                             NSLOCTEXT("DungeonRun", "GuardianOath", "接受守关誓约 · +2 印记"));
        GuardianQuestButton->SetVisibility(ESlateVisibility::Collapsed);
        GuardianQuestButton->OnClicked.AddDynamic(this, &ThisClass::AcceptGuardianQuest);
        Column->AddChildToVerticalBox(GuardianQuestButton)->SetPadding(FMargin(0.f, 0.f, 0.f, 5.f));
        QuestSummaryText = MakeRunText(WidgetTree, Column, TEXT("RunCommission"), 12, FLinearColor(.95f, .86f, .6f));
        QuestSummaryText->SetVisibility(ESlateVisibility::Collapsed);
        EventHintText = MakeRunText(WidgetTree, Column, TEXT("RunEventHint"), 12, FLinearColor(.44f, 1.f, .85f));
        EventHintText->SetVisibility(ESlateVisibility::Collapsed);
        if (auto* KillScoreboard = CreateWidget<UPlayerKillScoreWidget>(this))
        {
            Column->AddChildToVerticalBox(KillScoreboard)->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));
        }
        StatusText = MakeRunText(WidgetTree, Header, TEXT("RunStatus"), 15, FLinearColor(.95f, .85f, .55f));
        CombatAlertText = MakeRunText(WidgetTree, Header, TEXT("RunCombatAlert"), 15, FLinearColor(1.f, .82f, .60f));
        CombatAlertText->SetVisibility(ESlateVisibility::Collapsed);
        // 使用固定区，拒写时不必滚动到任务、商店或地图下方才能重试。
        AutosaveNotice = MakeRunText(WidgetTree, Header, TEXT("AutosaveNotice"), 14, FLinearColor(1.f, .68f, .32f));
        AutosaveNotice->SetVisibility(ESlateVisibility::Collapsed);
        RetrySaveButton = MakeCampButton(WidgetTree, TEXT("RetryExpeditionSave"),
                                         NSLOCTEXT("DungeonRun", "RetryAutosave", "重试保存"));
        RetrySaveButton->SetVisibility(ESlateVisibility::Collapsed);
        RetrySaveButton->OnClicked.AddDynamic(this, &ThisClass::RetryAutosave);
        Header->AddChildToVerticalBox(RetrySaveButton)->SetPadding(FMargin(0.f, 2.f, 0.f, 5.f));
        CampButton = MakeCampButton(WidgetTree, TEXT("AskToLeaveExpedition"),
                                    NSLOCTEXT("DungeonRun", "BackToCamp", "返回营地"));
        CampButton->OnClicked.AddDynamic(this, &ThisClass::AskToLeave);
        ExtractButton = MakeCampButton(WidgetTree, TEXT("ExtractExpedition"), FText::FromString(TEXT("撤离 · 带回已拾取物品")));
        DescendButton = MakeCampButton(WidgetTree, TEXT("DescendExpedition"), FText::FromString(TEXT("继续深入 · 保留本局构筑")));
        ExtractButton->OnClicked.AddDynamic(this, &ThisClass::VoteExtract);
        ManifestButton = MakeCampButton(WidgetTree, TEXT("PreviewExtraction"), FText::FromString(TEXT("查看本次携带清单")));
        ManifestButton->OnClicked.AddDynamic(this, &ThisClass::PreviewExtraction);
        DescendButton->OnClicked.AddDynamic(this, &ThisClass::VoteDescend);
        Header->AddChildToVerticalBox(ExtractButton);
        Header->AddChildToVerticalBox(DescendButton);
        auto* ReturnActions = WidgetTree->ConstructWidget<UHorizontalBox>();
        Header->AddChildToVerticalBox(ReturnActions)->SetPadding(FMargin(0.f, 2.f, 0.f, 5.f));
        ReturnActions->AddChildToHorizontalBox(ManifestButton)->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
        ReturnActions->AddChildToHorizontalBox(CampButton)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        CampConfirmation = WidgetTree->ConstructWidget<UVerticalBox>();
        CampConfirmation->SetVisibility(ESlateVisibility::Collapsed);
        Header->AddChildToVerticalBox(CampConfirmation)->SetPadding(FMargin(0.f, 2.f, 0.f, 5.f));
        CampWarning = MakeRunText(WidgetTree, CampConfirmation, TEXT("LeaveExpeditionWarning"), 14,
                                  FLinearColor(1.f, .83f, .55f));
        auto* CampActions = WidgetTree->ConstructWidget<UHorizontalBox>();
        CampConfirmation->AddChildToVerticalBox(CampActions);
        auto* Cancel = MakeCampButton(WidgetTree, TEXT("CancelLeaveExpedition"),
                                      NSLOCTEXT("DungeonRun", "KeepPlaying", "继续远征"));
        ConfirmLeaveButton = MakeCampButton(WidgetTree, TEXT("ConfirmLeaveExpedition"),
                                            NSLOCTEXT("DungeonRun", "ConfirmLeave", "确认返回"));
        CampActions->AddChildToHorizontalBox(Cancel)->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
        CampActions->AddChildToHorizontalBox(ConfirmLeaveButton);
        Cancel->OnClicked.AddDynamic(this, &ThisClass::CancelLeave);
        ConfirmLeaveButton->OnClicked.AddDynamic(this, &ThisClass::ConfirmLeave);
        MapText = MakeRunText(WidgetTree, Column, TEXT("RunMapLabel"), 11, FLinearColor(.65f, .78f, .85f));
        auto* MapSize = WidgetTree->ConstructWidget<USizeBox>();
        MapSize->SetHeightOverride(150);
        Column->AddChildToVerticalBox(MapSize)->SetPadding(FMargin(0, 2, 0, 6));
        MapCanvas = WidgetTree->ConstructWidget<UCanvasPanel>();
        MapCanvas->SetVisibility(ESlateVisibility::HitTestInvisible);
        MapSize->SetContent(MapCanvas);
        HintText = MakeRunText(WidgetTree, Column, TEXT("RunHint"), 12, FLinearColor(.85f, .9f, .95f));
        MessageText = MakeRunText(WidgetTree, Column, TEXT("RunFeedback"), 12, FLinearColor(.6f, .95f, .72f));
        PerfectDodgeNotice = MakeRunText(WidgetTree, Column, TEXT("PerfectDodgeNotice"), 13,
                                        FLinearColor(.65f, .91f, 1.f));
        PerfectDodgeNotice->SetText(NSLOCTEXT("DungeonRun", "PerfectDodgeNotice", "完美闪避"));
        PerfectDodgeNotice->SetVisibility(ESlateVisibility::Collapsed);
        RuneButton = MakeCampButton(WidgetTree, TEXT("SafeRoomRune"), FText::GetEmpty());
        RuneButton->SetVisibility(ESlateVisibility::Collapsed);
        RuneButton->OnClicked.AddDynamic(this, &ThisClass::ChangeRune);
        Column->AddChildToVerticalBox(RuneButton)->SetPadding(FMargin(0.f, 2.f, 0.f, 5.f));
        FirstBuildButton = MakeCampButton(WidgetTree, TEXT("FirstProfessionBuild"), FText::GetEmpty());
        SecondBuildButton = MakeCampButton(WidgetTree, TEXT("SecondProfessionBuild"), FText::GetEmpty());
        FirstBuildButton->OnClicked.AddDynamic(this, &ThisClass::SelectFirstBuild);
        SecondBuildButton->OnClicked.AddDynamic(this, &ThisClass::SelectSecondBuild);
        for (auto* Button : {FirstBuildButton.Get(), SecondBuildButton.Get()})
        {
            Button->SetVisibility(ESlateVisibility::Collapsed);
            Column->AddChildToVerticalBox(Button)->SetPadding(FMargin(0.f, 2.f, 0.f, 5.f));
        }
        BuildPreviewPanel = WidgetTree->ConstructWidget<UVerticalBox>();
        BuildPreviewPanel->SetVisibility(ESlateVisibility::Collapsed);
        Header->AddChildToVerticalBox(BuildPreviewPanel)->SetPadding(FMargin(0.f, 4.f, 0.f, 8.f));
        BuildPreviewText = MakeRunText(WidgetTree, BuildPreviewPanel, TEXT("ProfessionBuildPreview"), 12,
                                       FLinearColor(.72f, .92f, 1.f));
        auto* BuildActions = WidgetTree->ConstructWidget<UHorizontalBox>();
        BuildPreviewPanel->AddChildToVerticalBox(BuildActions);
        auto* ConfirmBuildButton = MakeCampButton(WidgetTree, TEXT("ConfirmProfessionBuild"),
                                                  NSLOCTEXT("DungeonRun", "ConfirmProfessionBuild", "确认"));
        ConfirmBuildButton->OnClicked.AddDynamic(this, &ThisClass::ConfirmBuild);
        auto* ConfirmBuildSlot = BuildActions->AddChildToHorizontalBox(ConfirmBuildButton);
        ConfirmBuildSlot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        ConfirmBuildSlot->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
        auto* CancelBuildButton = MakeCampButton(WidgetTree, TEXT("CancelProfessionBuild"),
                                                 NSLOCTEXT("DungeonRun", "CancelProfessionBuild", "取消"));
        CancelBuildButton->OnClicked.AddDynamic(this, &ThisClass::CancelBuild);
        BuildActions->AddChildToHorizontalBox(CancelBuildButton)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        TrophyButton = MakeCampButton(WidgetTree, TEXT("ClaimRegionalTrophy"), FText::GetEmpty());
        TrophyButton->SetVisibility(ESlateVisibility::Collapsed);
        TrophyButton->OnClicked.AddDynamic(this, &ThisClass::ClaimTrophy);
        Header->AddChildToVerticalBox(TrophyButton)->SetPadding(FMargin(0.f, 2.f, 0.f, 5.f));
        ResidentQuestButton = MakeCampButton(WidgetTree, TEXT("ResidentQuest"), FText::GetEmpty());
        ResidentQuestButton->SetVisibility(ESlateVisibility::Collapsed);
        ResidentQuestButton->OnClicked.AddDynamic(this, &ThisClass::AdvanceResidentQuest);
        Header->AddChildToVerticalBox(ResidentQuestButton);
        OwnedAugmentText = MakeRunText(WidgetTree, Column, TEXT("OwnedAugments"), 12, FLinearColor(.95f, .83f, .58f));
        OwnedAugmentText->SetVisibility(ESlateVisibility::Collapsed);
        AugmentCommissionText =
            MakeRunText(WidgetTree, Column, TEXT("AugmentCommission"), 12, FLinearColor(.8f, .92f, .72f));
        AugmentCommissionText->SetVisibility(ESlateVisibility::Collapsed);
        AugmentTriggerText = MakeRunText(WidgetTree, Column, TEXT("AugmentTrigger"), 11, FLinearColor(.69f, .9f, .76f));
        AugmentTriggerText->SetVisibility(ESlateVisibility::Collapsed);
        AugmentChoicePanel = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("AugmentChoices"));
        AugmentChoicePanel->SetVisibility(ESlateVisibility::Collapsed);
        Column->AddChildToVerticalBox(AugmentChoicePanel)->SetPadding(FMargin(0.f, 3.f, 0.f, 5.f));
        auto* ChoiceTitle =
            MakeRunText(WidgetTree, AugmentChoicePanel, TEXT("AugmentChoiceTitle"), 14, FLinearColor(1.f, .85f, .57f));
        ChoiceTitle->SetText(NSLOCTEXT("DungeonRun", "AugmentChoiceTitle", "选择一项本局刻印"));
        AugmentCardList = WidgetTree->ConstructWidget<UVerticalBox>();
        AugmentChoicePanel->AddChildToVerticalBox(AugmentCardList);
        AugmentRerollSlot = WidgetTree->ConstructWidget<UVerticalBox>();
        AugmentChoicePanel->AddChildToVerticalBox(AugmentRerollSlot);
        OfferButtons.Reset();
        OfferLabels.Reset();
        for (int32 Index = 0; Index < 3; ++Index)
        {
            const FName OfferName(*FString::Printf(TEXT("RegionalOffer%d"), Index));
            auto* Button = WidgetTree->ConstructWidget<UButton>(UButton::StaticClass(), OfferName);
            Button->SetBackgroundColor(FLinearColor(.12f, .22f, .3f));
            Column->AddChildToVerticalBox(Button)->SetPadding(FMargin(0, 3));
            auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
            auto Font = Label->GetFont();
            Font.Size = 12;
            Label->SetFont(Font);
            Label->SetAutoWrapText(true);
            Button->SetContent(Label);
            OfferButtons.Add(Button);
            OfferLabels.Add(Label);
        }
        OfferButtons[0]->OnClicked.AddDynamic(this, &ThisClass::BuyFirst);
        OfferButtons[1]->OnClicked.AddDynamic(this, &ThisClass::BuySecond);
        OfferButtons[2]->OnClicked.AddDynamic(this, &ThisClass::BuyThird);
        ReturnButton = WidgetTree->ConstructWidget<UButton>();
        auto* ReturnLabel = WidgetTree->ConstructWidget<UTextBlock>();
        ReturnLabel->SetText(FText::FromString(TEXT("返回菜单")));
        ReturnButton->SetContent(ReturnLabel);
        Header->AddChildToVerticalBox(ReturnButton)->SetPadding(FMargin(0, 6, 0, 0));
        ReturnButton->OnClicked.AddDynamic(this, &ThisClass::LeaveRun);
    }
    return Super::RebuildWidget();
}

void UDungeonRunWidget::NativeConstruct()
{
    Super::NativeConstruct();
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Refresh();
}

FEventReply UDungeonRunWidget::ConsumePanelPointer(FGeometry Geometry, const FPointerEvent& MouseEvent)
{
    return UWidgetBlueprintLibrary::Handled();
}

void UDungeonRunWidget::NativeTick(const FGeometry& MyGeometry, float InDeltaTime)
{
    Super::NativeTick(MyGeometry, InDeltaTime);
    RefreshRemaining -= InDeltaTime;
    if (RefreshRemaining <= 0.f)
    {
        RefreshRemaining = .15f;
        UpdatePanelHeight(MyGeometry);
        Refresh();
    }
}

void UDungeonRunWidget::UpdatePanelHeight(const FGeometry& Geometry)
{
    if (!PanelSize)
    {
        return;
    }
    const FVector2D ViewSize = Geometry.GetLocalSize();
    double Bottom = ViewSize.Y;
    const auto* Controller = GetOwningPlayer();
    const auto* HUD = Controller ? Cast<AMyHUD>(Controller->GetHUD()) : nullptr;
    const auto* CombatOverlay = HUD ? HUD->GetCombatOverlay() : nullptr;
    if (CombatOverlay && CombatOverlay->IsVisible())
    {
        const double Right = ViewSize.X - RunPanelInset;
        const double Left = Right - RunPanelWidth - 2.f * RunPanelPadding;
        for (const FName Name : {FName(TEXT("ManaBOx")), FName(TEXT("SpellGlobeBox"))})
        {
            const auto* Widget = CombatOverlay->GetWidgetFromName(Name);
            if (!Widget || !Widget->IsVisible() || Widget->GetCachedGeometry().GetLocalSize().GetMin() <= 1.f)
            {
                continue;
            }
            // 两个 UMG 树各自经过 DPI 和缩放。先转到绝对位置，再比较侧栏本地坐标。
            const FGeometry& Reserved = Widget->GetCachedGeometry();
            const FVector2D Min = Geometry.AbsoluteToLocal(Reserved.GetAbsolutePosition());
            const FVector2D Max = Geometry.AbsoluteToLocal(Reserved.LocalToAbsolute(Reserved.GetLocalSize()));
            if (Max.X > Left && Min.X < Right && Min.Y > RunPanelInset)
            {
                Bottom = FMath::Min(Bottom, Min.Y);
            }
        }
    }
    const double ContentHeight = Bottom - RunPanelInset - 2.f * RunPanelPadding - RunPanelGap;
    PanelSize->SetMaxDesiredHeight(FMath::Max(0.f, static_cast<float>(ContentHeight)));
}

void UDungeonRunWidget::Refresh()
{
    auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer());
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (!Controller || !StatusText)
        return;
    const auto& View = Controller->RunView;
    const auto* Room = Director ? Director->Rooms.FindByPredicate(
                                      [&View](const auto& Entry)
                                      {
                                          return Entry.RoomId == View.CurrentRoom;
                                      })
                                : nullptr;
    const auto* Pawn = Cast<ADungeonPlayerCharacter>(Controller->GetPawn());
    const bool bDowned = Pawn && Pawn->IsDungeonDowned();
    FString Status =
        FString::Printf(TEXT("%s  |  金币 %d\n%s  %s"), Director ? *PhaseLabel(Director->Phase) : TEXT("正在装配"),
                        View.Coins, *View.CurrentRoom.ToString(), Room ? *RoomLabel(Room->Role) : TEXT(""));
    if (View.ElementOrbs > 0 || View.bFireBoltChain || View.BoltElement != EExpeditionBoltElement::Original)
    {
        Status += FString::Printf(TEXT(" · 元素球 %d%s"), View.ElementOrbs,
                                  View.bFireBoltChain ? TEXT(" · 逐跳火球") : TEXT(""));
        if (View.BoltElement != EExpeditionBoltElement::Original)
        {
            Status += View.BoltElement == EExpeditionBoltElement::Water ? TEXT(" · 潮汐弹") : TEXT(" · 凝霜弹");
        }
    }
    if (Room)
    {
        Status += FString::Printf(TEXT(" · 房间等级 %d"), Room->RoomLevel);
    }
    if (Room && Room->Phase == EDungeonRoomPhase::Active)
        Status += FString::Printf(TEXT("\n第 %d 波 · 待出现 %d 波 · 剩余目标 %d"), Room->Wave, Room->PendingWaves,
                                  Room->RemainingRequired);
    else if (Room && Room->Phase == EDungeonRoomPhase::Gathering)
        Status += TEXT("\n等待存活队员进入安全区域");
    if (bDowned)
    {
        Status += TEXT("\n已倒地 · 队伍清房后复活");
        if (!View.LastDown.IsEmpty())
        {
            Status += TEXT("\n") + View.LastDown;
        }
    }
    if (Director && Director->GetGeneration() && Director->GetGeneration()->Manifest.Content.bVeteranBounty)
    {
        Status += TEXT("\n悬赏勘测 · 支路护卫强化，悬赏翻倍");
    }
    if (Room && Director && Room->Phase != EDungeonRoomPhase::Cleared)
    {
        if (const auto* Generation = Director->GetGeneration())
        {
            const auto& Layout = Generation->Manifest.Layout;
            const int32 Index = Layout.Rooms.IndexOfByPredicate([Room](const FDungeonRoomPlacement& Cell)
            {
                return Cell.RoomId == Room->RoomId;
            });
            if (const auto* Formation = Generation->Manifest.Content.FindFormation(Layout, Index))
            {
                Status += FString::Printf(TEXT("\n%s · %s"), *Formation->Name.ToString(), *Formation->Tactic.ToString());
                if (Formation->BountyCoins > 0)
                {
                    Status += FString::Printf(TEXT("\n高危悬赏 · 同房清剿额外 %d 金"), Formation->BountyCoins);
                }
            }
        }
    }
    const bool bFormal = Director && Director->ExpeditionId.IsValid();
    const bool bBlocked =
        bFormal && Director->RunId == View.RunId && Director->BlockedAutosave != EExpeditionAutosave::None;
    const bool bCanRetry = bBlocked && Controller->HasAuthority();
    const FString Committed = bFormal ? DescribeCommittedRoom(*Director, View.RunId) : FString();
    const bool bGuardCleared =
        Room && Room->Role == EDungeonRoomRole::Boss && Director->Phase == EDungeonRunPhase::Victory;
    const bool bAtExit =
        bFormal && !bBlocked && Room && View.bCanInteract && (Room->Role == EDungeonRoomRole::Rest || bGuardCleared);
    const bool bShowTrophy = bAtExit && bGuardCleared && !View.BossTrophyName.IsEmpty();
    TrophyButton->SetVisibility(bShowTrophy ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    if (bShowTrophy)
    {
        TrophyButton->SetIsEnabled(!View.bTrophyTaken);
        CastChecked<UTextBlock>(TrophyButton->GetContent())->SetText(FText::Format(
            View.bTrophyDeferred ? NSLOCTEXT("DungeonRun", "TrophyReserved", "已预留 · {0}") :
            View.bTrophyTaken ? NSLOCTEXT("DungeonRun", "TrophyTaken", "已领取 · {0}") :
                                NSLOCTEXT("DungeonRun", "ClaimTrophy", "领取个人赏格 · {0}"), View.BossTrophyName));
    }
    ExtractButton->SetVisibility(bAtExit ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    ManifestButton->SetVisibility(bAtExit ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    DescendButton->SetVisibility(bAtExit && bGuardCleared && Director->ExpeditionFloor == 1 ?
                                 ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    if (bFormal)
    {
        Status = FString::Printf(TEXT("第 %d 层 · %s"), Director->ExpeditionFloor, *Status);
        if (!Committed.IsEmpty())
        {
            Status += TEXT("\n已保存 · ") + Committed;
        }
        if (!Director->ExitVoteStatus.IsEmpty())
        {
            Status += TEXT("\n") + Director->ExitVoteStatus;
        }
    }
    StatusText->SetText(FText::FromString(Status));
    FString Hint;
    if (!bDowned && Room)
    {
        const FString Key = UExpeditionLocalSettings::GetInteractionKey().GetDisplayName(false).ToString();
        switch (Room->Role)
        {
        case EDungeonRoomRole::Treasure:
            Hint = View.ChestRemaining == 0 ? TEXT("宝箱已领取")
                   : View.bCanInteract      ? Key + TEXT(" 领取个人宝箱")
                                            : TEXT("靠近房间中央领取宝箱");
            if (View.ChestRemaining > 0)
                Hint += FString::Printf(TEXT(" · 待领 %d"), View.ChestRemaining);
            break;
        case EDungeonRoomRole::Merchant:
            Hint = View.bCanInteract ? TEXT("个人商店 · 每项限购一次") : TEXT("靠近房间中央查看商品");
            break;
        case EDungeonRoomRole::Rest:
            Hint = View.bRested        ? TEXT("本房休整已使用")
                   : View.bCanInteract ? Key + TEXT(" 休整 · 恢复 30% 生命与法力")
                                       : TEXT("靠近房间中央休整");
            break;
        case EDungeonRoomRole::Boss:
            if (Director->Phase == EDungeonRunPhase::Victory)
                Hint = bFormal ? TEXT("在中央选择去向。联机时须全队同意。") : Key + TEXT(" 使用中央出口，或返回菜单");
            if (bShowTrophy && !View.bTrophyTaken)
            {
                Hint += TEXT("\n离开前领取个人赏格。背包放不下时会预留，成功撤离后可在营地领取。");
            }
            break;
        default:
            break;
        }
    }
    // 同一间房可重复探访。绘图师提示按所属角色的实际存档结果显示，队友不会互相覆盖。
    const bool bAtCartographer = !bDowned && Room && Director->IsCartographerAvailable(Director->CartographerRoom) &&
        Director->Rooms[Director->CartographerRoom].RoomId == Room->RoomId;
    if (bAtCartographer)
    {
        Hint = Controller->GetCartographerHint(View.bCanInteract).ToString();
    }
    const bool bRuneDesk = Room && Room->Role == EDungeonRoomRole::Rest && View.bCanInteract &&
                           !bDowned && Director->Phase == EDungeonRunPhase::Exploring;
    // 正式任务只读取当前地图的个人复制视图。换层等待新视图时不显示上层的签约入口。
    const bool bCurrentRun = bFormal && View.RunId.IsValid() && Director->RunId == View.RunId;
    const bool bShowQuests = bCurrentRun && !View.QuestSummary.IsEmpty();
    QuestSummaryText->SetVisibility(bShowQuests ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
    if (bShowQuests)
    {
        QuestSummaryText->SetText(FText::FromString(View.QuestSummary));
    }
    const bool bCanAccept = bCurrentRun && bRuneDesk && View.bCanAcceptQuest && !PendingLeaveRun.IsSet();
    GuardianQuestButton->SetVisibility(bCanAccept ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    if (bCanAccept)
    {
        Hint += TEXT("\n可选委托 · 签约后参与本层守关战。签约不消耗休整次数，撤离后结算。");
    }
    const auto* State = Controller->GetPlayerState<AMyPlayerState>();
    const bool bStander = State && State->Profession == EPlayerProfession::Stander;
    // 追踪来自本机角色档，当前进度只读取服务器给此玩家的远征视图。
    const auto* Tracked = bFormal && State ? CampWorkshop::FindBuild(State->Profession, Controller->GetTrackedCampBuild()) : nullptr;
    if (Tracked && !bDowned && Room && (bRuneDesk || Room->Role == EDungeonRoomRole::Entrance || Room->Role == EDungeonRoomRole::Elite))
    {
        const bool bObtained =
            (Tracked->Id == TEXT("FireBoltChain") && View.bFireBoltChain) ||
            (Tracked->Id == TEXT("WaterBolt") && View.BoltElement == EExpeditionBoltElement::Water) ||
            (Tracked->Id == TEXT("IceBolt") && View.BoltElement == EExpeditionBoltElement::Ice) ||
            (Tracked->Id == TEXT("SwordShield") && View.bSwordShieldClaimed) ||
            (Tracked->Id == TEXT("Hammer") && View.bHammerClaimed);
        const TCHAR* Next = bObtained ? TEXT("本局已获取") :
                            View.ElementOrbs > 0 ? TEXT("已有元素球，可在休整房中央购买") : TEXT("先参与精英房清场获得元素球");
        Hint += FString::Printf(TEXT("\n导师追踪 · %s · %s"), Tracked->Name, Next);
        if (bRuneDesk)
        {
            Hint += FString::Printf(TEXT("\n%s"), Tracked->Usage);
        }
    }
    RuneButton->SetVisibility(bRuneDesk && !bStander ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    const auto BuildVisibility = bRuneDesk && bFormal && State ? ESlateVisibility::Visible : ESlateVisibility::Collapsed;
    FirstBuildButton->SetVisibility(BuildVisibility);
    SecondBuildButton->SetVisibility(BuildVisibility);
    ResidentQuestButton->SetVisibility(ESlateVisibility::Collapsed);
    const bool bCanTalkToCartographer = bFormal && bAtCartographer && View.bCanInteract;
    if (bCanTalkToCartographer || bRuneDesk)
    {
        // 交互沿用这次绘制的局和房间，换房后的旧点击仍由服务器拒绝。
        DisplayedServiceRun = View.RunId;
        DisplayedServiceRoom = View.CurrentRoom;
    }
    if (bCanTalkToCartographer)
    {
        DisplayedResidentAction = EDungeonInteraction::RescueCartographer;
        CastChecked<UTextBlock>(ResidentQuestButton->GetContent())->SetText(Controller->HasLocalCartographer()
            ? NSLOCTEXT("DungeonRun", "HelpCartographer", "帮助在场队友找回绘图师")
            : NSLOCTEXT("DungeonRun", "RescueCartographerButton", "找回绘图师"));
        ResidentQuestButton->SetVisibility(ESlateVisibility::Visible);
    }
    if (bRuneDesk)
    {
        DisplayedRuneRevision = View.RuneRevision;
        const TCHAR* QuestLabel = nullptr;
        switch (View.CampQuest)
        {
        case ECampQuestStage::FindKey:
            Hint += TEXT("\n工房上锁。参与清完精英房可取得钥匙。");
            break;
        case ECampQuestStage::UnlockSmith:
            QuestLabel = TEXT("用工房钥匙找回锻造师");
            DisplayedResidentAction = EDungeonInteraction::UnlockSmith;
            break;
        case ECampQuestStage::WetWard:
            QuestLabel = TEXT("向元素机关注水");
            DisplayedResidentAction = EDungeonInteraction::WetRuneWard;
            break;
        case ECampQuestStage::FreezeWard:
            QuestLabel = TEXT("施加寒气，冻结潮湿机关");
            DisplayedResidentAction = EDungeonInteraction::FreezeRuneWard;
            break;
        case ECampQuestStage::FreeTutor:
            QuestLabel = TEXT("解开封印，与符文导师交谈");
            DisplayedResidentAction = EDungeonInteraction::FreeRuneTutor;
            break;
        default:
            break;
        }
        if (QuestLabel)
        {
            CastChecked<UTextBlock>(ResidentQuestButton->GetContent())->SetText(FText::FromString(QuestLabel));
            ResidentQuestButton->SetVisibility(ESlateVisibility::Visible);
        }
        bDisplayedRuneInstalled = View.bFireBoltChain;
        const bool bCanInstall = View.ElementOrbs > 0 && View.bCanModifyFireBolt;
        RuneButton->SetIsEnabled(View.bFireBoltChain || bCanInstall);
        CastChecked<UTextBlock>(RuneButton->GetContent())->SetText(
            View.bFireBoltChain ? NSLOCTEXT("DungeonRun", "RemoveChain", "拆除逐跳火球 · 不返还元素球")
                                : NSLOCTEXT("DungeonRun", "BuyChain", "安装逐跳火球 · 1 枚元素球"));
        if (!bStander && !View.bFireBoltChain)
        {
            Hint += !View.bCanModifyFireBolt ? TEXT("\n改装需要已学会的正式火球术。")
                    : View.ElementOrbs == 0 ? TEXT("\n清完精英房获得元素球。")
                                            : TEXT("\n命中后向附近敌人发射下一枚火球，每条弹道合计最多 3 枚。");
        }
        if (BuildVisibility == ESlateVisibility::Visible)
        {
            const bool bHasOrb = View.ElementOrbs > 0;
            const auto SetChoice = [](UButton* Button, bool bEnabled, const TCHAR* Label)
            {
                Button->SetIsEnabled(bEnabled);
                CastChecked<UTextBlock>(Button->GetContent())->SetText(FText::FromString(Label));
            };
            if (bStander)
            {
                FirstBuildAction = EDungeonInteraction::ClaimSwordShield;
                SecondBuildAction = EDungeonInteraction::ClaimHammer;
                SetChoice(FirstBuildButton, bHasOrb && !View.bSwordShieldClaimed,
                          View.bSwordShieldClaimed ? TEXT("剑盾 · 本局已兑换") : TEXT("兑换剑盾 · 1 枚元素球"));
                SetChoice(SecondBuildButton, bHasOrb && !View.bHammerClaimed,
                          View.bHammerClaimed ? TEXT("战锤 · 本局已兑换") : TEXT("兑换战锤 · 1 枚元素球"));
                Hint += TEXT("\n参与精英房清场可得元素球。剑盾擅长格挡反击，战锤擅长范围打击。兑换后从背包装备即可更换招式，成功撤离可带回。");
            }
            else
            {
                const bool bWater = View.BoltElement == EExpeditionBoltElement::Water;
                const bool bIce = View.BoltElement == EExpeditionBoltElement::Ice;
                FirstBuildAction = bWater ? EDungeonInteraction::RemoveWaterBolt : EDungeonInteraction::InstallWaterBolt;
                SecondBuildAction = bIce ? EDungeonInteraction::RemoveIceBolt : EDungeonInteraction::InstallIceBolt;
                SetChoice(FirstBuildButton, bWater || (!bIce && bCanInstall),
                          bWater ? TEXT("拆除潮汐弹 · 不返还") : TEXT("火球转潮汐弹 · 1 枚元素球"));
                SetChoice(SecondBuildButton, bIce || (!bWater && bCanInstall),
                          bIce ? TEXT("拆除凝霜弹 · 不返还") : TEXT("火球转凝霜弹 · 1 枚元素球"));
                Hint += TEXT("\n水冰先后命中或连续冰击可以冻结敌人。两种元素任选一种，均可配合逐跳。");
            }
        }
    }
    RefreshBuildPreview(View, bRuneDesk);
    // 个人候选随复制快照撤下。只在新选项首次出现时滚到顶部，后续刷新不抢夺玩家正在看的内容。
    const bool bAtBoard = bCurrentRun && Room && Room->Role == EDungeonRoomRole::Event &&
                          Director->Phase == EDungeonRunPhase::Exploring && View.bCanInteract &&
                          View.EventRoom == View.CurrentRoom && !bDowned && !PendingLeaveRun.IsSet();
    bool bNewChoice = false;
    for (const auto& Button : RoomEventButtons)
    {
        const bool bWasVisible = Button->IsVisible();
        Button->PresentEvent(*Controller, bAtBoard);
        bNewChoice |= !bWasVisible && Button->IsVisible();
    }
    if (bNewChoice)
    {
        DetailsScroll->ScrollToStart();
    }
    // 接取前追踪事件房，接取后追踪下一目标。完成、失效或换层期间均不沿用原目的地。
    const bool bTrackingTarget = bCurrentRun && !View.EventTarget.IsNone();
    const FName Destination = !bCurrentRun ? NAME_None : bTrackingTarget ? View.EventTarget : View.EventRoom;
    FString EventStep;
    const FString Doors = DoorHints(Director, View.CurrentRoom, Destination, EventStep);
    const bool bShowEvent = bCurrentRun && !View.EventHint.IsEmpty();
    EventHintText->SetVisibility(bShowEvent ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
    if (bShowEvent)
    {
        if (Room && Room->Role == EDungeonRoomRole::Event && View.CurrentRoom == View.EventRoom && !View.bCanInteract &&
            !bDowned && Director->Phase == EDungeonRunPhase::Exploring)
        {
            EventStep = TEXT(" · 靠近中央接取");
        }
        EventHintText->SetText(FText::FromString(View.EventHint + EventStep));
    }
    FText Alert;
    if (Room && Room->Role == EDungeonRoomRole::Boss && Director->Phase == EDungeonRunPhase::Encounter &&
        Pawn && !bDowned)
    {
        const auto* Boss = Cast<ATelegraphedEnemyCharacter>(Director->Boss);
        if (Boss && Boss->HasActiveAttackWarning())
        {
            Alert = NSLOCTEXT("DungeonRun", "GuardianAttackAlert", "！首领攻击预警 · 留意地面危险区或头顶标记");
        }
        else if (Director->bPulseWarning)
        {
            // 旧脉冲的提示与伤害仍使用同一个服务器圆心和半径。
            const float Radius = Director->Profile ? Director->Profile->BossPulseRadius : 550.f;
            const bool bInCircle =
                FVector::DistSquared2D(Pawn->GetActorLocation(), Director->PulseCenter) <= FMath::Square(Radius);
            Alert = bInCircle
                ? NSLOCTEXT("DungeonRun", "PulseInside", "！首领冲击 · 你在范围内，立即离开圆形区域")
                : NSLOCTEXT("DungeonRun", "PulseOutside", "！首领冲击 · 请留在圆形区域外");
        }
    }
    CombatAlertText->SetText(Alert);
    CombatAlertText->SetVisibility(Alert.IsEmpty() ? ESlateVisibility::Collapsed : ESlateVisibility::HitTestInvisible);
    if (!Doors.IsEmpty())
    {
        if (!Hint.IsEmpty())
            Hint += TEXT("\n");
        Hint += Doors;
    }
    HintText->SetText(FText::FromString(Hint));
    MessageText->SetText(FText::FromString(
        Director && Director->Phase == EDungeonRunPhase::Failed ? Director->FailureReason : View.Message));
    PerfectDodgeNotice->SetVisibility(Controller->HasRecentPerfectDodge() ? ESlateVisibility::HitTestInvisible
                                                                         : ESlateVisibility::Collapsed);
    const bool bShowShop = Room && Room->Role == EDungeonRoomRole::Merchant && View.bCanInteract && !bDowned;
    for (int32 Index = 0; Index < OfferButtons.Num(); ++Index)
    {
        const auto* Profile = Director ? Director->Profile.Get() : nullptr;
        const bool bOfferExists = Profile && Profile->Offers.IsValidIndex(Index);
        const bool bSold = View.Purchased.IsValidIndex(Index) && View.Purchased[Index];
        OfferButtons[Index]->SetVisibility(bShowShop ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
        OfferButtons[Index]->SetIsEnabled(bShowShop && bOfferExists && !bSold &&
                                          View.Coins >= Profile->Offers[Index].Price);
        if (bOfferExists)
        {
            const auto& Offer = Profile->Offers[Index];
            const FString ItemName =
                Offer.Name.IsEmpty() ? Offer.ItemId.PrimaryAssetName.ToString() : Offer.Name.ToString();
            OfferLabels[Index]->SetText(
                FText::FromString(FString::Printf(TEXT("%s · %d 金币%s"), *ItemName, Offer.Price,
                                                  bSold                      ? TEXT(" · 售罄")
                                                  : View.Coins < Offer.Price ? TEXT(" · 金币不足")
                                                                             : TEXT(" · 购买"))));
        }
        else
            OfferLabels[Index]->SetText(FText::FromString(TEXT("商品不可用")));
    }
    const bool bTerminal =
        Director && ((!bFormal && Director->Phase == EDungeonRunPhase::Victory) || Director->Phase == EDungeonRunPhase::Finished ||
                     Director->Phase == EDungeonRunPhase::Failed);
    ReturnButton->SetVisibility(bTerminal ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    // 玩家打开普通回营提示后，别的队员仍可能触发交易拒写。原确认不能变成放弃未保存奖励。
    if (bTerminal ||
        (PendingLeaveRun.IsSet() && (PendingLeaveRun.GetValue() != View.RunId || bLeaveWhileBlocked != bBlocked)))
    {
        PendingLeaveRun.Reset();
        LeaveSaveFailure = FText::GetEmpty();
    }
    // 队伍暂停提示优先。个人票据只影响本机离线放弃，不向其他成员复制，也不开放房主的重试按钮。
    const auto* LocalGame = bFormal ? GetGameInstance<UMyGameInstance>() : nullptr;
    const auto* LocalSession = LocalGame ? LocalGame->GetSubsystem<UExpeditionSessionSubsystem>() : nullptr;
    const bool bPersonalPending =
        LocalSession &&
        LocalSession->PendingPersonalRevision(LocalGame->SelectedCharacterId, Director->ExpeditionId) != INDEX_NONE;
    AutosaveNotice->SetVisibility((bBlocked || bPersonalPending) && !PendingLeaveRun.IsSet()
                                      ? ESlateVisibility::HitTestInvisible
                                      : ESlateVisibility::Collapsed);
    RetrySaveButton->SetVisibility(bCanRetry && !PendingLeaveRun.IsSet() ? ESlateVisibility::Visible
                                                                         : ESlateVisibility::Collapsed);
    if (bBlocked)
    {
        AutosaveNotice->SetText(Director->GetAutosaveNotice());
        HintText->SetText(FText::GetEmpty());
    }
    else if (bPersonalPending)
    {
        AutosaveNotice->SetText(NSLOCTEXT("DungeonRun", "PendingPersonalSave",
                                          "个人消耗记录未写入，正在自动重试。请检查本机磁盘，暂不要退出游戏。"));
    }
    CastChecked<UTextBlock>(CampButton->GetContent())
        ->SetText(bCanRetry ? NSLOCTEXT("DungeonRun", "LeaveUnsaved", "不保存并回营…")
                            : NSLOCTEXT("DungeonRun", "BackToCamp", "返回营地"));
    if (PendingLeaveRun.IsSet())
    {
        CastChecked<UTextBlock>(ConfirmLeaveButton->GetContent())
            ->SetText(bCanRetry ? NSLOCTEXT("DungeonRun", "ConfirmDiscard", "确认不保存")
                                : NSLOCTEXT("DungeonRun", "ConfirmLeave", "确认返回"));
        CampWarning->SetText(
            FText::FromString(LeaveNotice(Director, Committed, Controller->GetNetMode(), LeaveSaveFailure)));
    }
    const bool bShowCampButton = !bTerminal && !PendingLeaveRun.IsSet();
    CampButton->SetVisibility(bShowCampButton ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    CampConfirmation->SetVisibility(PendingLeaveRun.IsSet() ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    RefreshAugments(*Controller, Director);
    RefreshMap(Director, View.CurrentRoom, Destination, bTrackingTarget);
}

void UDungeonRunWidget::AdvanceResidentQuest()
{
    if (auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer()))
    {
        Controller->ServerRoomInteraction(DisplayedServiceRun, DisplayedServiceRoom, DisplayedResidentAction, INDEX_NONE);
    }
}

// 不在客户端预记签约或加奖励。仅提交当前屏幕的身份，房主负责复核参与者、位置和重复接取。
void UDungeonRunWidget::AcceptGuardianQuest()
{
    auto* Controller = GetOwningPlayer<ADungeonRunController>();
    if (!Controller || !GuardianQuestButton->IsVisible() || PendingLeaveRun.IsSet())
    {
        return;
    }
    const auto& View = Controller->RunView;
    if (View.bCanInteract && View.bCanAcceptQuest && View.RunId == DisplayedServiceRun &&
        View.CurrentRoom == DisplayedServiceRoom)
    {
        Controller->ServerRoomInteraction(DisplayedServiceRun, DisplayedServiceRoom,
                                          EDungeonInteraction::AcceptGuardianQuest, INDEX_NONE);
    }
}

void UDungeonRunWidget::ChangeRune()
{
    PreviewBuild(bDisplayedRuneInstalled ? EDungeonInteraction::RemoveFireBoltChain
                                         : EDungeonInteraction::InstallFireBoltChain);
}

bool UDungeonRunWidget::FBuildPreview::Matches(const FDungeonPlayerRunView& View) const
{
    return View.bCanInteract && View.RunId == Run && View.CurrentRoom == Room && View.RuneRevision == Revision;
}

void UDungeonRunWidget::PreviewBuild(EDungeonInteraction Action)
{
    const auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer());
    const FBuildPreview Offer{DisplayedServiceRun, DisplayedServiceRoom, Action, DisplayedRuneRevision};
    const FText Preview = DescribeBuildPreview(Action);
    if (Controller && Offer.Matches(Controller->RunView) && !Preview.IsEmpty())
    {
        if (PendingLeaveRun.IsSet())
        {
            CancelLeave();
        }
        PendingBuild = Offer;
        BuildPreviewText->SetText(Preview);
        BuildPreviewPanel->SetVisibility(ESlateVisibility::Visible);
    }
}

void UDungeonRunWidget::RefreshBuildPreview(const FDungeonPlayerRunView& View, bool bAtDesk)
{
    if (PendingBuild.IsSet() && (!bAtDesk || !PendingBuild->Matches(View)))
    {
        CancelBuild();
    }
}

void UDungeonRunWidget::ConfirmBuild()
{
    const TOptional<FBuildPreview> Offer = PendingBuild;
    CancelBuild();
    auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer());
    if (Offer.IsSet() && Controller && Offer->Matches(Controller->RunView))
    {
        Controller->ServerRoomInteraction(Offer->Run, Offer->Room, Offer->Action, Offer->Revision);
    }
}

void UDungeonRunWidget::CancelBuild()
{
    PendingBuild.Reset();
    BuildPreviewPanel->SetVisibility(ESlateVisibility::Collapsed);
}

void UDungeonRunWidget::SelectFirstBuild()
{
    PreviewBuild(FirstBuildAction);
}

void UDungeonRunWidget::SelectSecondBuild()
{
    PreviewBuild(SecondBuildAction);
}

void UDungeonRunWidget::ClaimTrophy()
{
    if (auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer()))
    {
        Controller->RequestRoomInteraction(Controller->RunView.CurrentRoom, EDungeonInteraction::ClaimBossTrophy);
    }
}

void UDungeonRunWidget::RefreshAugments(ADungeonRunController& Controller, const ADungeonRunDirector* Director)
{
    const auto& View = Controller.GetAugmentView();
    const bool bCurrentRun = Director && View.RunId.IsValid() && View.RunId == Director->RunId;
    const bool bShowOwned = bCurrentRun && !View.OwnedTitles.IsEmpty();
    OwnedAugmentText->SetVisibility(bShowOwned ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
    if (bShowOwned)
    {
        OwnedAugmentText->SetText(FText::Format(NSLOCTEXT("DungeonRun", "OwnedAugments", "已选刻印 · {0}"),
                                              FText::FromString(FString::Join(View.OwnedTitles, TEXT("、")))));
    }

    const auto& Commission = View.Commission;
    const bool bShowCommission = bCurrentRun && Commission.Goal > 0;
    AugmentCommissionText->SetVisibility(bShowCommission ? ESlateVisibility::HitTestInvisible
                                                         : ESlateVisibility::Collapsed);
    if (bShowCommission)
    {
        const FText Format = Commission.Progress == Commission.Goal
                                 ? NSLOCTEXT("DungeonRun", "AugmentCommissionCompleted", "{0} · 已完成 {1}/{2}")
                                 : NSLOCTEXT("DungeonRun", "AugmentCommissionProgress", "{0} · 精英击杀房间 {1}/{2}");
        AugmentCommissionText->SetText(
            FText::Format(Format, FText::FromString(Commission.Title), Commission.Progress, Commission.Goal));
    }

    const bool bShowTrigger = bCurrentRun && !View.LastTrigger.IsEmpty();
    AugmentTriggerText->SetVisibility(bShowTrigger ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
    if (bShowTrigger)
    {
        AugmentTriggerText->SetText(FText::FromString(View.LastTrigger));
    }

    const bool bShowChoices = bCurrentRun && Director->Phase == EDungeonRunPhase::Exploring &&
                              Director->CanPlayerAct(&Controller) && View.OfferSerial > 0 && !View.Choices.IsEmpty();
    AugmentChoicePanel->SetVisibility(bShowChoices ? ESlateVisibility::SelfHitTestInvisible
                                                    : ESlateVisibility::Collapsed);
    if (!bShowChoices)
    {
        return;
    }
    const bool bCanPay = Controller.RunView.RunId == View.RunId && Controller.RunView.Coins >= View.RerollCost;
    if (DisplayedAugmentRun == View.RunId && DisplayedAugmentSerial == View.OfferSerial)
    {
        if (AugmentRerollButton)
        {
            AugmentRerollButton->SetIsEnabled(bCanPay);
        }
        return;
    }

    // 服务器冻结一次候选的数据。用新按钮替换旧按钮，旧鼠标事件仍带旧序号和卡 ID。
    DisplayedAugmentRun = View.RunId;
    DisplayedAugmentSerial = View.OfferSerial;
    AugmentCardList->ClearChildren();
    AugmentRerollSlot->ClearChildren();
    AugmentRerollButton = nullptr;
    for (const auto& Card : View.Choices)
    {
        auto* Choice = WidgetTree->ConstructWidget<UDungeonAugmentChoiceButton>();
        const bool bRare = Card.Rarity == EDungeonAugmentRarity::Rare;
        Choice->SetBackgroundColor(bRare ? FLinearColor(.36f, .25f, .08f) : FLinearColor(.27f, .19f, .1f));
        Choice->BindOffer(Controller, View.RunId, View.OfferSerial, Card.Id);
        AugmentCardList->AddChildToVerticalBox(Choice)->SetPadding(FMargin(0.f, 2.f));

        auto* Details = WidgetTree->ConstructWidget<UVerticalBox>();
        Choice->SetContent(Details);
        auto* Title = MakeRunText(WidgetTree, Details, NAME_None, 13,
                                  bRare ? FLinearColor(1.f, .86f, .41f) : FLinearColor(1.f, .9f, .76f));
        const FText TitleFormat = bRare ? NSLOCTEXT("DungeonRun", "RareAugmentTitle", "{0} · 稀有")
                                        : NSLOCTEXT("DungeonRun", "CommonAugmentTitle", "{0} · 普通");
        Title->SetText(FText::Format(TitleFormat, FText::FromString(Card.Title)));
        auto* Description = MakeRunText(WidgetTree, Details, NAME_None, 11, FLinearColor(.93f, .91f, .86f));
        // 布局预计算时就按面板内宽换行，让按钮一次得到完整的多行高度。
        Title->SetWrapTextAt(AugmentTextWidth);
        Description->SetWrapTextAt(AugmentTextWidth);
        Description->SetText(FText::FromString(Card.Description));
    }
    if (View.RerollCost > 0)
    {
        AugmentRerollButton = WidgetTree->ConstructWidget<UDungeonAugmentChoiceButton>();
        AugmentRerollButton->SetBackgroundColor(FLinearColor(.22f, .34f, .48f));
        AugmentRerollButton->BindReroll(Controller, View.RunId, View.OfferSerial);
        AugmentRerollButton->SetIsEnabled(bCanPay);
        AugmentRerollSlot->AddChildToVerticalBox(AugmentRerollButton)->SetPadding(FMargin(0.f, 3.f, 0.f, 0.f));
        auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
        auto Font = Label->GetFont();
        Font.Size = 13;
        Label->SetFont(Font);
        Label->SetColorAndOpacity(FSlateColor(FLinearColor(.84f, .93f, 1.f)));
        Label->SetText(
            FText::Format(NSLOCTEXT("DungeonRun", "AugmentRerollPrice", "重抽 · {0} 金币"), View.RerollCost));
        Label->SetVisibility(ESlateVisibility::HitTestInvisible);
        AugmentRerollButton->SetContent(Label);
    }
}

// 委托目的地与共享探索分开。只有已访问房间参与连线和计数，私人目标在探索前仅显示标记。
void UDungeonRunWidget::RefreshMap(const ADungeonRunDirector* Director, FName CurrentRoom, FName Destination,
                                   bool bTrackingTarget)
{
    const auto* Generation = Director ? Director->GetGeneration() : nullptr;
    if (!Generation || !MapCanvas)
        return;
    const auto& Layout = Generation->Manifest.Layout;
    const auto* Controller = GetOwningPlayer();
    const double CameraYaw =
        Controller && Controller->PlayerCameraManager
            ? FMath::RoundToDouble(Controller->PlayerCameraManager->GetCameraRotation().Yaw * 10.) / 10.
            : 0.;
    auto ProjectCell = [&](const FIntPoint& Cell)
    {
        return DungeonMapProjection::Project(FVector2D(Cell.X, Cell.Y), CameraYaw);
    };
    FString Signature =
        Director->RunId.ToString() + CurrentRoom.ToString() + FString::Printf(TEXT("|yaw=%.1f|"), CameraYaw);
    Signature += FString::Printf(TEXT("event=%s,%d|"), *Destination.ToString(), int32(bTrackingTarget));
    TArray<int32> Visited;
    TArray<int32> Markers;
    FVector2D MinCell(DBL_MAX, DBL_MAX), MaxCell(-DBL_MAX, -DBL_MAX);
    for (int32 Index = 0; Index < Layout.Rooms.Num(); ++Index)
    {
        const auto& Placement = Layout.Rooms[Index];
        const auto* Progress = Director->Rooms.FindByPredicate(
            [&Placement](const auto& Entry)
            {
                return Entry.RoomId == Placement.RoomId;
            });
        if (!Progress || (!Progress->bVisited && Placement.RoomId != Destination))
        {
            continue;
        }
        Markers.Add(Index);
        if (Progress->bVisited)
        {
            Visited.Add(Index);
        }
        Signature += FString::Printf(TEXT("%s,%d,%d,%d|"), *Placement.RoomId.ToString(), int32(Progress->Phase),
                                     int32(Progress->Role), int32(Progress->bVisited));
        const auto Projected = ProjectCell(Placement.Cell);
        MinCell.X = FMath::Min(MinCell.X, Projected.X);
        MinCell.Y = FMath::Min(MinCell.Y, Projected.Y);
        MaxCell.X = FMath::Max(MaxCell.X, Projected.X);
        MaxCell.Y = FMath::Max(MaxCell.Y, Projected.Y);
    }
    for (bool bOpen : Director->OpenDoors)
        Signature += bOpen ? TEXT("1") : TEXT("0");
    if (Signature == MapSignature)
        return;
    MapSignature = Signature;
    MapCanvas->ClearChildren();
    FString Legend = FString::Printf(TEXT("共享探索 · 已访问 %d 房 · 金色为当前位置"), Visited.Num());
    if (!Destination.IsNone())
    {
        Legend += FString::Printf(TEXT("\n%s %s"), bTrackingTarget ? TEXT("标 · 委托目标") : TEXT("委 · 委托房"),
                                  *Destination.ToString());
    }
    MapText->SetText(FText::FromString(Legend));
    if (Visited.IsEmpty())
        return;
    const double Step =
        FMath::Min(40., FMath::Min(320. / (MaxCell.X - MinCell.X + 1), 146. / (MaxCell.Y - MinCell.Y + 1)));
    auto Position = [&](int32 Index)
    {
        return (ProjectCell(Layout.Rooms[Index].Cell) - MinCell) * Step + FVector2D(Step * .5);
    };
    // 地图上孤立的目标标记不能暴露尚未探索的通路。
    for (int32 Index = 0; Index < Layout.Connections.Num(); ++Index)
    {
        const auto& Link = Layout.Connections[Index];
        if (!Visited.Contains(Link.From) || !Visited.Contains(Link.To))
            continue;
        const auto A = Position(Link.From), B = Position(Link.To);
        auto* Line = WidgetTree->ConstructWidget<UBorder>();
        const bool bOpen = Director->OpenDoors.IsValidIndex(Index) && Director->OpenDoors[Index];
        Line->SetBrushColor(bOpen ? FLinearColor(.25f, .6f, .5f) : FLinearColor(.75f, .25f, .2f));
        auto* LinkSlot = MapCanvas->AddChildToCanvas(Line);
        const auto Delta = B - A;
        LinkSlot->SetPosition(A - FVector2D(0, 1));
        LinkSlot->SetSize(FVector2D(FMath::Max(2., Delta.Size()), 2));
        Line->SetRenderTransformPivot(FVector2D(0, .5));
        Line->SetRenderTransformAngle(FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X)));
    }
    for (int32 Index : Markers)
    {
        const auto& Placement = Layout.Rooms[Index];
        auto* Cell = WidgetTree->ConstructWidget<UBorder>();
        Cell->SetPadding(FMargin(0));
        const bool bDestination = Placement.RoomId == Destination;
        const auto Role = Director->Rooms.IsValidIndex(Index) ? Director->Rooms[Index].Role : Placement.Role;
        const FLinearColor Tint = bDestination ? FLinearColor(.04f, .52f, .4f) : FLinearColor(.13f, .3f, .4f);
        Cell->SetBrushColor(Placement.RoomId == CurrentRoom ? FLinearColor(.8f, .6f, .18f) : Tint);
        auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetText(FText::FromString(bDestination && bTrackingTarget ? TEXT("标") : RoomLabel(Role).Left(1)));
        auto Font = Label->GetFont();
        Font.Size = FMath::Clamp(FMath::RoundToInt(Step * .36f), 7, 12);
        Label->SetFont(Font);
        Label->SetJustification(ETextJustify::Center);
        Cell->SetContent(Label);
        auto* CellSlot = MapCanvas->AddChildToCanvas(Cell);
        CellSlot->SetPosition(Position(Index) - FVector2D(Step * .34f));
        CellSlot->SetSize(FVector2D(Step * .68f));
    }
}
void UDungeonRunWidget::BuyFirst()
{
    Purchase(0);
}
void UDungeonRunWidget::BuySecond()
{
    Purchase(1);
}
void UDungeonRunWidget::BuyThird()
{
    Purchase(2);
}
void UDungeonRunWidget::LeaveRun()
{
    if (auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer()))
        Controller->ReturnToMenu();
}

void UDungeonRunWidget::PreviewExtraction()
{
    if (auto* PC = GetOwningPlayer<ADungeonRunController>())
    {
        PC->RequestRoomInteraction(PC->RunView.CurrentRoom, EDungeonInteraction::PreviewExtraction);
        DetailsScroll->ScrollWidgetIntoView(MessageText, false, EDescendantScrollDestination::TopOrLeft);
    }
}

void UDungeonRunWidget::VoteExtract()
{
    if (auto* PC = GetOwningPlayer<ADungeonRunController>())
    {
        PC->RequestRoomInteraction(PC->RunView.CurrentRoom, EDungeonInteraction::Exit);
    }
}

void UDungeonRunWidget::VoteDescend()
{
    if (auto* PC = GetOwningPlayer<ADungeonRunController>())
    {
        PC->RequestRoomInteraction(PC->RunView.CurrentRoom, EDungeonInteraction::Descend);
    }
}

// 不在按钮回调中修改存档。提交局号后由房主下一帧检查队伍和安全点。
void UDungeonRunWidget::RetryAutosave()
{
    auto* Controller = GetOwningPlayer<ADungeonRunController>();
    auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (Controller && Director && !PendingLeaveRun.IsSet())
    {
        Director->RequestAutosaveRetry(*Controller, Controller->RunView.RunId);
    }
}

// 提示只存在于所属玩家 HUD，确认期间服务端和其他玩家继续游戏。
void UDungeonRunWidget::AskToLeave()
{
    const auto* Controller = GetOwningPlayer<ADungeonRunController>();
    if (!Controller)
    {
        return;
    }
    // 同一侧栏只显示一个确认流程。关闭改装预览不会修改已装备的能力或消耗资源。
    CancelBuild();
    PendingLeaveRun = Controller->RunView.RunId;
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    bLeaveWhileBlocked = Director && Director->BlockedAutosave != EExpeditionAutosave::None;
    LeaveSaveFailure = FText::GetEmpty();
    Refresh();
}

// 拒绝跨局滞留的确认。由控制器根据当前网络角色决定退房范围。
void UDungeonRunWidget::ConfirmLeave()
{
    auto* Controller = GetOwningPlayer<ADungeonRunController>();
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    const bool bBlocked = Director && Director->BlockedAutosave != EExpeditionAutosave::None;
    if (Controller && PendingLeaveRun.IsSet() && Controller->RunView.RunId == PendingLeaveRun.GetValue() &&
        bLeaveWhileBlocked == bBlocked)
    {
        // 保存失败时不收起确认区。下次点击重新向权威端请求，不能在客户端假定已保存。
        LeaveSaveFailure = FText::GetEmpty();
        Controller->ConfirmReturnToCamp(&LeaveSaveFailure, bBlocked && Controller->HasAuthority());
        if (!LeaveSaveFailure.IsEmpty())
        {
            Refresh();
            return;
        }
        PendingLeaveRun.Reset();
    }
    else
    {
        CancelLeave();
    }
}

// 取消无需发送 RPC，收起本地提示即可继续操作。
void UDungeonRunWidget::CancelLeave()
{
    PendingLeaveRun.Reset();
    LeaveSaveFailure = FText::GetEmpty();
    Refresh();
}
void UDungeonRunWidget::Purchase(int32 Index)
{
    if (auto* Controller = Cast<ADungeonRunController>(GetOwningPlayer()))
        Controller->RequestRoomInteraction(Controller->RunView.CurrentRoom, EDungeonInteraction::Purchase, Index);
}
