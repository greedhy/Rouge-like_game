// 委托或居民页 → 本机角色整备快照 → 实例存取或居民商品预览 → 校验并提交 → 重新载入余额和原服务。
#include "UI/Widget/RoomMenuWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Brushes/SlateColorBrush.h"
#include "Components/Button.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Game/MyGameInstance.h"
#include "Online/RoomSubsystem.h"
#include "Styling/CoreStyle.h"

namespace
{
    // 物品序号区分同名的两件装备，点击后仍以快照中的实例身份执行移动。
    void PopulateSupplies(UComboBoxString& Selector, const TArray<FCampSupplyItem>& Items)
    {
        Selector.ClearOptions();
        for (int32 Index = 0; Index < Items.Num(); ++Index)
        {
            const auto& Item = Items[Index];
            Selector.AddOption(FString::Printf(TEXT("%d · ×%d  %s"), Index + 1, Item.Quantity, *Item.Name));
        }
        if (Items.IsEmpty())
        {
            Selector.AddOption(TEXT("暂无物品"));
        }
        Selector.SetSelectedIndex(0);
    }

    // 用相同的行色和字号显示展开项和已选物品，避免下拉使用过暗的引擎默认样式。
    void StyleSupplySelector(UComboBoxString& Selector)
    {
        const FSlateColorBrush Base(FLinearColor(.10f, .15f, .19f));
        const FSlateColorBrush Hover(FLinearColor(.17f, .32f, .35f));
        const FSlateColorBrush Selected(FLinearColor(.09f, .26f, .27f));
        auto Style = Selector.GetWidgetStyle();
        Style.ComboButtonStyle.ButtonStyle.SetNormal(Base).SetHovered(Hover).SetPressed(Selected);
        Style.ComboButtonStyle.SetMenuBorderBrush(Base).SetMenuBorderPadding(FMargin(2.f));
        Selector.SetWidgetStyle(Style);
        auto Rows = Selector.GetItemStyle();
        Rows.SetEvenRowBackgroundBrush(Base)
            .SetOddRowBackgroundBrush(FSlateColorBrush(FLinearColor(.12f, .18f, .22f)))
            .SetEvenRowBackgroundHoveredBrush(Hover)
            .SetOddRowBackgroundHoveredBrush(Hover)
            .SetActiveBrush(Selected)
            .SetInactiveBrush(Selected)
            .SetActiveHoveredBrush(Hover)
            .SetInactiveHoveredBrush(Hover);
        Selector.SetItemStyle(Rows);
        Selector.SetMaxListHeight(300.f);
        Selector.SetContentPadding(FMargin(8.f, 2.f));
    }
} // namespace

// 物品名靠左，长词条只占一行，完整名称可通过悬停阅读。
UWidget* URoomMenuWidget::MakeSupplyOption(FString Option)
{
    auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
    Label->SetText(FText::FromString(Option));
    Label->SetToolTipText(Label->GetText());
    Label->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 16));
    Label->SetColorAndOpacity(FLinearColor(.96f, .96f, .90f));
    Label->SetMargin(FMargin(5.f, 5.f));
    Label->SetTextOverflowPolicy(ETextOverflowPolicy::Ellipsis);
    return Label;
}

// 同屏展示两个库存及居民服务。只有装备明细和交易说明可以滚动，避免长名称顶走操作按钮。
void URoomMenuWidget::BuildSuppliesPage()
{
    SuppliesPage = AddPage(TEXT("整备与居民商品"), TEXT("背包、已装备物品和元素球随身带入，仓库物品留在营地。"));
    const auto Heading = [this](UVerticalBox* Parent, FName Id, const TCHAR* Text, int32 FontSize)
    {
        auto* HeadingText = AddText(Parent, Text, FontSize, Id);
        CastChecked<UVerticalBoxSlot>(HeadingText->Slot)->SetPadding(FMargin(6.f, 5.f));
        return HeadingText;
    };
    SuppliesBalance = Heading(SuppliesPage, TEXT("SuppliesBalance"), TEXT(""), 20);
    SuppliesBalance->SetColorAndOpacity(FLinearColor(1.f, .84f, .5f));
    auto* EquippedHeight = WidgetTree->ConstructWidget<USizeBox>();
    EquippedHeight->SetHeightOverride(60.f);
    SuppliesPage->AddChildToVerticalBox(EquippedHeight);
    auto* EquippedScroll = WidgetTree->ConstructWidget<UScrollBox>();
    EquippedHeight->AddChild(EquippedScroll);
    auto* EquippedList = WidgetTree->ConstructWidget<UVerticalBox>();
    EquippedScroll->AddChild(EquippedList);
    SuppliesEquipped = Heading(EquippedList, TEXT("SuppliesEquipped"), TEXT(""), 16);
    Heading(SuppliesPage, TEXT("SuppliesUsage"),
            TEXT("战败保留带入装备，已用药水和元素球不退。战利品需成功撤离才能带回。"), 16);

    // 四类商品和两组物品操作共用等宽列，控件名稳定，刷新时仅替换文字和交互状态。
    const auto Row = [this](UVerticalBox* Parent)
    {
        auto* Line = WidgetTree->ConstructWidget<UHorizontalBox>();
        Parent->AddChildToVerticalBox(Line);
        return Line;
    };
    const auto Column = [this](UHorizontalBox* Line)
    {
        auto* Box = WidgetTree->ConstructWidget<UVerticalBox>();
        Line->AddChildToHorizontalBox(Box)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        return Box;
    };
    const auto Action = [this, &Column](UHorizontalBox* Line, FName Id, const TCHAR* Caption)
    {
        auto* Button = AddButton(Column(Line), Id, Caption);
        auto* Height = CastChecked<USizeBox>(Button->GetParent());
        Height->SetHeightOverride(48.f);
        CastChecked<UVerticalBoxSlot>(Height->Slot)->SetPadding(FMargin(6.f, 4.f));
        CastChecked<UTextBlock>(Button->GetContent())->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 17));
        return Button;
    };
    const auto Selector = [this, &Heading](UVerticalBox* Parent, FName Id, const TCHAR* Title)
    {
        Heading(Parent, NAME_None, Title, 17)->SetColorAndOpacity(FLinearColor(.52f, .94f, .84f));
        auto* Box = WidgetTree->ConstructWidget<UComboBoxString>(UComboBoxString::StaticClass(), Id);
        StyleSupplySelector(*Box);
        Box->OnGenerateWidgetEvent.BindDynamic(this, &ThisClass::MakeSupplyOption);
        Parent->AddChildToVerticalBox(Box)->SetPadding(FMargin(6.f, 4.f));
        return Box;
    };
    auto* Inventory = Row(SuppliesPage);
    auto* Bag = Column(Inventory);
    auto* Vault = Column(Inventory);
    SuppliesBag = Selector(Bag, TEXT("SuppliesBag"), TEXT("随身背包"));
    SuppliesVault = Selector(Vault, TEXT("SuppliesVault"), TEXT("个人仓库"));
    auto* Store = Row(Bag);
    auto* Take = Row(Vault);
    SupplyStoreOne = Action(Store, TEXT("SuppliesStoreOne"), TEXT("存入一件"));
    SupplyStoreAll = Action(Store, TEXT("SuppliesStoreAll"), TEXT("存入整组"));
    SupplyTakeOne = Action(Take, TEXT("SuppliesTakeOne"), TEXT("取回一件"));
    SupplyTakeAll = Action(Take, TEXT("SuppliesTakeAll"), TEXT("取回整组"));
    SupplyStoreOne->OnClicked.AddDynamic(this, &ThisClass::StoreSupplyOne);
    SupplyStoreAll->OnClicked.AddDynamic(this, &ThisClass::StoreSupplyAll);
    SupplyTakeOne->OnClicked.AddDynamic(this, &ThisClass::TakeSupplyOne);
    SupplyTakeAll->OnClicked.AddDynamic(this, &ThisClass::TakeSupplyAll);

    Heading(SuppliesPage, NAME_None, TEXT("居民商品 · 选择后查看用途与条件，确认时扣除印记"), 17)
        ->SetColorAndOpacity(FLinearColor(.52f, .94f, .84f));
    auto* Smith = Row(SuppliesPage);
    auto* Residents = Row(SuppliesPage);
    SupplyOffers.Reset();
    SupplyOffers.Add(Action(Smith, TEXT("SuppliesForgeKit"), TEXT("锻造样品")));
    SupplyOffers.Add(Action(Smith, TEXT("SuppliesClassPattern"), TEXT("职业图样")));
    SupplyOffers.Add(Action(Residents, TEXT("SuppliesBranchChart"), TEXT("支路勘测图")));
    SupplyOffers.Add(Action(Residents, TEXT("SuppliesTutorKit"), TEXT("导师补给")));
    SupplyOffers[0]->OnClicked.AddDynamic(this, &ThisClass::PreviewForgeKit);
    SupplyOffers[1]->OnClicked.AddDynamic(this, &ThisClass::PreviewClassPattern);
    SupplyOffers[2]->OnClicked.AddDynamic(this, &ThisClass::PreviewBranchChart);
    SupplyOffers[3]->OnClicked.AddDynamic(this, &ThisClass::PreviewTutorKit);

    SuppliesFeedbackScroll = WidgetTree->ConstructWidget<UScrollBox>();
    SuppliesPage->AddChildToVerticalBox(SuppliesFeedbackScroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Preview = WidgetTree->ConstructWidget<UVerticalBox>();
    SuppliesFeedbackScroll->AddChild(Preview);
    SuppliesFeedback = Heading(Preview, TEXT("SuppliesFeedback"), TEXT(""), 17);
    auto* Footer = Row(SuppliesPage);
    SupplyConfirm = Action(Footer, TEXT("SuppliesConfirm"), TEXT("确认兑换"));
    SupplyConfirm->OnClicked.AddDynamic(this, &ThisClass::ConfirmSupply);
    SupplyBack = Action(Footer, TEXT("SuppliesBack"), TEXT("返回委托"));
    SupplyBack->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

// 委托页沿用空白整备入口，保留玩家手动挑选商品的方式。
void URoomMenuWidget::OpenSupplies()
{
    EnterSupplies(NAME_None);
}

// 仅允许从当前服务对应的入口进入。加入大厅后不可整备，传入商品 ID 只用于选中预览。
void URoomMenuWidget::EnterSupplies(FName OfferId)
{
    const auto* Service = Rooms();
    if (bLobby || !Service || Service->State != ERoomFlowState::Idle || Service->IsBusy() ||
        !Service->LastError.IsEmpty())
    {
        return;
    }
    UWidget* Origin = Pages->GetActiveWidget();
    const TCHAR* Back = nullptr;
    if (Origin == QuestPage && OfferId.IsNone())
    {
        Back = TEXT("返回委托");
    }
    else if (Origin == ChartPage && OfferId == TEXT("BranchChart"))
    {
        Back = TEXT("返回绘图师");
    }
    else if (Origin == ForgePage && OfferId == TEXT("ForgeKit"))
    {
        Back = TEXT("返回锻造师");
    }
    else if (Origin == TutorPage && OfferId == TEXT("TutorKit"))
    {
        Back = TEXT("返回导师");
    }
    if (!Back)
    {
        return;
    }
    PendingQuestOffer.Reset();
    DisplayedResidentOffer = NAME_None;
    SupplyReturnPage = Origin;
    CastChecked<UTextBlock>(SupplyBack->GetContent())->SetText(FText::FromString(Back));
    Pages->SetActiveWidget(SuppliesPage);
    ReloadSupplies(FText::GetEmpty());
    if (!OfferId.IsNone() && SupplyView.Character == ServiceCharacter && SupplyView.ReadOnlyReason.IsEmpty())
    {
        // 不依赖货架顺序。价格、库存容量与已学图样均使用刚读回的报价。
        const int32 Selected = SupplyView.Offers.IndexOfByPredicate(
            [OfferId](const FCampSupplyOffer& Offer)
            {
                return Offer.Id == OfferId;
            });
        PreviewSupply(Selected);
    }
}

// 先丢弃待确认商品，再让原页面重新加载余额、图样、材料和已取得的许可。
void URoomMenuWidget::LeaveSupplies()
{
    UWidget* Origin = SupplyReturnPage.Get();
    SupplyReturnPage = nullptr;
    PendingSupply = NAME_None;
    if (Origin == ChartPage)
    {
        ChartClicked();
    }
    else if (Origin == ForgePage)
    {
        OpenForge();
    }
    else if (Origin == TutorPage)
    {
        OpenTutor();
    }
    else
    {
        OpenQuestPage();
    }
}

// 读盘失败时清空上个角色的装备、库存和价格，操作成功后也以重新读取的数据为准。
void URoomMenuWidget::ReloadSupplies(const FText& Result)
{
    PendingSupply = NAME_None;
    SupplyView = {};
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    FText Message = Result;
    if (!Game || !CampSupplies::Read(*Game, SupplyView, Error))
    {
        SupplyView = {};
        SuppliesBalance->SetText(FText::FromString(TEXT("无法读取整备清单")));
        SuppliesEquipped->SetText(FText::GetEmpty());
        Message = Error.IsEmpty() ? FText::FromString(TEXT("请重新选择存档角色。")) : Error;
    }
    else
    {
        // 首局之前背包由职业出生配置决定，角色档还没有容量和装备快照。
        const bool bFirstDeparture = SupplyView.Generation == 0;
        const FString BagSummary =
            bFirstDeparture ? TEXT("背包 · 首次出发时初始化")
                            : FString::Printf(TEXT("背包空位 %d/%d"), SupplyView.BagFree, SupplyView.BagCapacity);
        SuppliesBalance->SetText(FText::FromString(FString::Printf(TEXT("印记 %lld · 元素球 %d · %s · 仓库空位 %d/%d"),
                                                                   SupplyView.Marks, SupplyView.Orbs, *BagSummary,
                                                                   SupplyView.VaultFree, SupplyView.VaultCapacity)));
        SuppliesEquipped->SetText(FText::FromString(bFirstDeparture ? TEXT("装备 · 使用职业初始配置")
                                                                    : TEXT("已装备 · ") + SupplyView.Equipped));
        if (!SupplyView.ReadOnlyReason.IsEmpty())
        {
            Message = FText::FromString(SupplyView.ReadOnlyReason);
        }
        else if (Message.IsEmpty())
        {
            Message = FText::FromString(TEXT("存取立即保存。制作装备前，请先将两件样品从仓库取回背包。"));
        }
    }

    PopulateSupplies(*SuppliesBag, SupplyView.Bag);
    PopulateSupplies(*SuppliesVault, SupplyView.Vault);
    for (int32 Index = 0; Index < SupplyOffers.Num(); ++Index)
    {
        auto* Label = CastChecked<UTextBlock>(SupplyOffers[Index]->GetContent());
        if (SupplyView.Offers.IsValidIndex(Index))
        {
            const auto& Offer = SupplyView.Offers[Index];
            Label->SetText(FText::FromString(FString::Printf(TEXT("%s · %d 枚印记"), *Offer.Label, Offer.Cost)));
            Label->SetColorAndOpacity(Offer.LockedReason.IsEmpty() ? FLinearColor(1.f, .94f, .8f)
                                                                   : FLinearColor(.73f, .74f, .77f));
        }
        else
        {
            Label->SetText(FText::FromString(TEXT("暂无商品")));
        }
    }
    SuppliesFeedback->SetText(Message);
    SuppliesFeedbackScroll->ScrollToStart();
    Refresh();
}

// 重用营地整体的忙碌和错误状态。任一前提失效时撤销旧预览，恢复后不能直接重复扣款。
void URoomMenuWidget::RefreshSupplyControls(bool bAvailable)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const bool bReadable =
        bAvailable && Game && SupplyView.Character.IsValid() && Game->SelectedCharacterId == SupplyView.Character;
    const bool bWritable = bReadable && SupplyView.ReadOnlyReason.IsEmpty();
    if (!bWritable)
    {
        PendingSupply = NAME_None;
    }
    SuppliesBag->SetIsEnabled(bReadable && !SupplyView.Bag.IsEmpty());
    SuppliesVault->SetIsEnabled(bReadable && !SupplyView.Vault.IsEmpty());
    SupplyStoreOne->SetIsEnabled(bWritable && !SupplyView.Bag.IsEmpty());
    SupplyStoreAll->SetIsEnabled(bWritable && !SupplyView.Bag.IsEmpty());
    SupplyTakeOne->SetIsEnabled(bWritable && !SupplyView.Vault.IsEmpty());
    SupplyTakeAll->SetIsEnabled(bWritable && !SupplyView.Vault.IsEmpty());
    for (int32 Index = 0; Index < SupplyOffers.Num(); ++Index)
    {
        SupplyOffers[Index]->SetIsEnabled(bWritable && SupplyView.Offers.IsValidIndex(Index));
    }
    SupplyConfirm->SetIsEnabled(bWritable && !PendingSupply.IsNone());
}

// 移动后原背包和仓库索引均可能变化，必须放弃上一次报价，按新视图选择下一次操作。
void URoomMenuWidget::MoveSupply(bool bFromVault, bool bAll)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const auto* Service = Rooms();
    if (Pages->GetActiveWidget() != SuppliesPage || bLobby || !Service || Service->State != ERoomFlowState::Idle ||
        !Service->LastError.IsEmpty() || !SupplyView.ReadOnlyReason.IsEmpty())
    {
        return;
    }
    PendingSupply = NAME_None;
    const auto& Items = bFromVault ? SupplyView.Vault : SupplyView.Bag;
    const int32 Index = (bFromVault ? SuppliesVault : SuppliesBag)->GetSelectedIndex();
    if (!Game || Game->SelectedCharacterId != SupplyView.Character || !Items.IsValidIndex(Index))
    {
        ReloadSupplies(FText::FromString(TEXT("当前角色或物品已改变，请重新选择。")));
        return;
    }
    const auto& Item = Items[Index];
    const int32 Quantity = bAll ? Item.Quantity : 1;
    FText Error;
    if (!CampSupplies::Move(*Game, SupplyView, bFromVault, Item.Instance, Quantity, Error))
    {
        ReloadSupplies(Error);
        return;
    }
    const TCHAR* Success = bFromVault ? TEXT("取回成功，已放入随身背包") : TEXT("存入成功，已留在营地仓库");
    const FGuid Remainder = Quantity < Item.Quantity ? Item.Instance : FGuid{};
    ReloadSupplies(FText::FromString(FString::Printf(TEXT("%s · %s × %d"), Success, *Item.Name, Quantity)));
    // 拆堆时仍选中原实例。连续按“取回一件”不能意外切到列表第一件。
    if (Remainder.IsValid())
    {
        const auto& Source = bFromVault ? SupplyView.Vault : SupplyView.Bag;
        const int32 RemainingIndex = Source.IndexOfByPredicate(
            [Remainder](const FCampSupplyItem& Row)
            {
                return Row.Instance == Remainder;
            });
        if (RemainingIndex != INDEX_NONE)
        {
            (bFromVault ? SuppliesVault : SuppliesBag)->SetSelectedIndex(RemainingIndex);
        }
    }
}

// 存一件，允许将一组消耗品拆开。
void URoomMenuWidget::StoreSupplyOne()
{
    MoveSupply(false, false);
}

// 将选定的整组留在营地。
void URoomMenuWidget::StoreSupplyAll()
{
    MoveSupply(false, true);
}

// 只从选定的仓库格取一件随身携带。
void URoomMenuWidget::TakeSupplyOne()
{
    MoveSupply(true, false);
}

// 将整个仓库格的物品取到背包。
void URoomMenuWidget::TakeSupplyAll()
{
    MoveSupply(true, true);
}

// 按钮顺序与居民目录相同。预览只读冻结报价，确认时提交稳定 ID，不提交价格或发放内容。
void URoomMenuWidget::PreviewSupply(int32 OfferIndex)
{
    if (Pages->GetActiveWidget() != SuppliesPage || !SupplyView.Offers.IsValidIndex(OfferIndex) ||
        !SupplyOffers.IsValidIndex(OfferIndex) || !SupplyOffers[OfferIndex]->GetIsEnabled())
    {
        return;
    }
    PendingSupply = NAME_None;
    const auto& Offer = SupplyView.Offers[OfferIndex];
    FString Detail = FString::Printf(TEXT("%s · %d 枚印记\n%s"), *Offer.Label, Offer.Cost, *Offer.Preview);
    if (!Offer.LockedReason.IsEmpty())
    {
        Detail += TEXT("\n") + Offer.LockedReason;
    }
    else if (SupplyView.Marks < Offer.Cost)
    {
        Detail += FString::Printf(TEXT("\n还需 %lld 枚印记。"), Offer.Cost - SupplyView.Marks);
    }
    else
    {
        PendingSupply = Offer.Id;
        Detail += FString::Printf(TEXT("\n兑换后剩余 %lld 枚印记。"), SupplyView.Marks - Offer.Cost);
    }
    SuppliesFeedback->SetText(FText::FromString(Detail));
    SuppliesFeedbackScroll->ScrollToStart();
    Refresh();
}

// 预览锻造师材料。
void URoomMenuWidget::PreviewForgeKit()
{
    PreviewSupply(0);
}

// 预览当前职业可以登记的图样。
void URoomMenuWidget::PreviewClassPattern()
{
    PreviewSupply(1);
}

// 预览绘图师支路勘测图许可。
void URoomMenuWidget::PreviewBranchChart()
{
    PreviewSupply(2);
}

// 预览导师提供的职业补给。
void URoomMenuWidget::PreviewTutorKit()
{
    PreviewSupply(3);
}

// 确认仅处理当前角色的一份报价。先取走预览，防止重复点击或写盘回调再度提交。
void URoomMenuWidget::ConfirmSupply()
{
    const auto* Service = Rooms();
    if (Pages->GetActiveWidget() != SuppliesPage || PendingSupply.IsNone() || bLobby || !Service ||
        Service->State != ERoomFlowState::Idle || !Service->LastError.IsEmpty())
    {
        return;
    }
    const FName OfferId = PendingSupply;
    PendingSupply = NAME_None;
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const auto* Offer = SupplyView.Offers.FindByPredicate(
        [OfferId](const FCampSupplyOffer& Row)
        {
            return Row.Id == OfferId;
        });
    if (!Game || Game->SelectedCharacterId != SupplyView.Character || !Offer)
    {
        ReloadSupplies(FText::FromString(TEXT("当前角色或商品已改变，请重新选择。")));
        return;
    }
    FText Error;
    if (!CampSupplies::Buy(*Game, SupplyView, OfferId, Error))
    {
        ReloadSupplies(Error);
        return;
    }
    ReloadSupplies(FText::FromString(FString::Printf(TEXT("兑换成功 · %s\n%s"), *Offer->Label, *Offer->Preview)));
}
