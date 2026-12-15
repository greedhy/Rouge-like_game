// 所选角色 → 营地居民服务 → 冻结当前图样与材料选项 → 工房事务写盘后重读真实库存。
// 已救援的居民 → CampSupplies::Read → 展示当前材料及印记缺口 → 原整备页预览对应商品。
#include "UI/Widget/RoomMenuWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/PanelWidget.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Game/ExpeditionCamp.h"
#include "Game/MyGameInstance.h"
#include "Styling/CoreStyle.h"

namespace
{
    // 控件与商品 ID 是固定映射。价格、锁定原因和余额全部由当前角色的整备清单提供。
    struct FResidentLink
    {
        FName Offer;
        FName Readiness;
        FName Button;
        const TCHAR* Caption;
    };

    // 只有已经提供服务的三个岗位可以请求预览，不能将文本或下拉索引当作商品身份。
    const FResidentLink* FindResidentLink(FName OfferId)
    {
        static const FResidentLink Links[] = {
            {TEXT("BranchChart"), TEXT("ChartReadiness"), TEXT("ChartOffers"), TEXT("查看支路图")},
            {TEXT("ForgeKit"), TEXT("SmithReadiness"), TEXT("SmithOffers"), TEXT("样品与图样")},
            {TEXT("TutorKit"), TEXT("TutorReadiness"), TEXT("TutorOffers"), TEXT("查看导师补给")}};
        for (const FResidentLink& Link : Links)
        {
            if (Link.Offer == OfferId)
            {
                return &Link;
            }
        }
        return nullptr;
    }

    // 展示真正可用的随身材料。仓库里的样品不能直接投入工房，已带入远征的余额也不能在这里消费。
    FString ResidentPreparation(const FCampSupplyOffer& Offer, const FCampSuppliesView& Supplies,
                                const FCampForgeView& Forge)
    {
        if (Offer.Id == TEXT("ForgeKit"))
        {
            const int32 Count = Forge.Materials.Num();
            const FString Step = Count < 2 ? FString::Printf(TEXT("缺 %d 件，可兑换后从仓库取回。"), 2 - Count)
                                           : (Forge.Patterns.IsEmpty() ? TEXT("先登记一件样品的图样。")
                                                                       : TEXT("可选两件不同样品重铸。"));
            return FString::Printf(TEXT("随身样品 %d 件 · 图样 %d 种　%s"), Count, Forge.Patterns.Num(), *Step);
        }
        if (Offer.Id == TEXT("TutorKit"))
        {
            return FString::Printf(TEXT("元素球 %d 枚 · %s"), Supplies.Orbs,
                                   Supplies.Orbs > 0 ? TEXT("下次出征可在休整房购买一条路线。")
                                                     : TEXT("还缺 1 枚，可参与精英房清场获得。"));
        }
        return TEXT("首层可先去委托房选支线。");
    }
} // namespace

// 状态和按钮放在同一行，未获救的居民不占据服务区空间。
void URoomMenuWidget::BuildResidentOffer(UVerticalBox* Parent, FName OfferId)
{
    const auto* Link = FindResidentLink(OfferId);
    if (!Link)
    {
        return;
    }
    auto* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
    Parent->AddChildToVerticalBox(Row)->SetPadding(FMargin(8.f, 4.f));
    auto* Info = WidgetTree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Link->Readiness);
    Info->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 16));
    Info->SetAutoWrapText(true);
    Info->SetColorAndOpacity(FLinearColor(.57f, .96f, .84f));
    auto* Cell = Row->AddChildToHorizontalBox(Info);
    Cell->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Cell->SetVerticalAlignment(VAlign_Center);
    auto* Actions = WidgetTree->ConstructWidget<UVerticalBox>();
    Row->AddChildToHorizontalBox(Actions)->SetVerticalAlignment(VAlign_Center);
    auto* Button = AddButton(Actions, Link->Button, Link->Caption);
    auto* Frame = CastChecked<USizeBox>(Button->GetParent());
    Frame->SetWidthOverride(182.f);
    Frame->SetHeightOverride(54.f);
    CastChecked<UVerticalBoxSlot>(Frame->Slot)->SetPadding(FMargin(8.f, 0.f));
    CastChecked<UTextBlock>(Button->GetContent())->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 17));
    Button->OnClicked.AddDynamic(this, &ThisClass::BrowseResidentOffer);
    Row->SetVisibility(ESlateVisibility::Collapsed);
}

// 每次进入先作废上次角色和报价。状态只是指引，进入整备时按商品 ID 重新报价。
void URoomMenuWidget::ReadResidentOffer(FName OfferId, bool bHasService, bool bAlreadyUnlocked)
{
    DisplayedResidentOffer = NAME_None;
    const auto* Link = FindResidentLink(OfferId);
    if (!Link)
    {
        return;
    }
    auto* Info = CastChecked<UTextBlock>(GetWidgetFromName(Link->Readiness));
    auto* Button = CastChecked<UButton>(GetWidgetFromName(Link->Button));
    Info->SetText(FText::GetEmpty());
    Info->GetParent()->SetVisibility(bHasService ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    Button->GetParent()->SetVisibility(ESlateVisibility::Collapsed);
    if (!bHasService)
    {
        return;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FCampSuppliesView View;
    FText Error;
    if (!Game || !CampSupplies::Read(*Game, View, Error) || View.Character != Game->SelectedCharacterId)
    {
        Info->SetText(Error.IsEmpty() ? FText::FromString(TEXT("请重新选择角色后查看整备清单。")) : Error);
        return;
    }
    const auto* Offer = View.Offers.FindByPredicate(
        [OfferId](const FCampSupplyOffer& Candidate)
        {
            return Candidate.Id == OfferId;
        });
    if (!Offer)
    {
        Info->SetText(FText::FromString(TEXT("当前没有对应的居民商品。")));
        return;
    }
    if (!View.ReadOnlyReason.IsEmpty())
    {
        Info->SetText(FText::FromString(View.ReadOnlyReason));
        return;
    }

    FString Detail = ResidentPreparation(*Offer, View, ForgeOffer);
    // 已购支路图或原图恰好包含该支路时，不能再提示玩家补齐印记。
    if (bAlreadyUnlocked)
    {
        Detail += FString::Printf(TEXT("\n%s · 无需再次兑换，现有 %lld 枚印记。"), *Offer->Label, View.Marks);
    }
    else
    {
        Detail += FString::Printf(TEXT("\n%s · 需 %d 枚印记，已有 %lld 枚"), *Offer->Label, Offer->Cost, View.Marks);
        if (View.Marks < Offer->Cost)
        {
            Detail += FString::Printf(TEXT("，差 %lld 枚"), Offer->Cost - View.Marks);
        }
    }
    if (!Offer->LockedReason.IsEmpty())
    {
        Detail += TEXT("\n") + Offer->LockedReason;
    }
    if (bLobby)
    {
        Detail += TEXT("\n整备和兑换请在组队前完成。");
    }
    else
    {
        ServiceCharacter = View.Character;
        DisplayedResidentOffer = OfferId;
        Button->GetParent()->SetVisibility(ESlateVisibility::Visible);
    }
    Info->SetText(FText::FromString(Detail));
}

// 只把当前访问的岗位交给整备页，不保留价格或客户端库存副本。
void URoomMenuWidget::BrowseResidentOffer()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (Game && Game->SelectedCharacterId == ServiceCharacter && !DisplayedResidentOffer.IsNone())
    {
        EnterSupplies(DisplayedResidentOffer);
    }
}

// 工房的两件材料和图样使用稳定控件名。选中项只有在提交时通过库存校验才会生效。
void URoomMenuWidget::BuildResidentPages()
{
    ForgePage = AddPage(TEXT("锻造师的工房"), TEXT("登记带回的普通随机装备样式，可以定向重铸同种装备。"));
    BuildResidentOffer(ForgePage, TEXT("ForgeKit"));
    auto* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
    ForgePage->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Body = WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Body);
    ForgeFeedback = AddText(Body, TEXT(""), 18);
    ForgeControls = WidgetTree->ConstructWidget<UVerticalBox>();
    Body->AddChildToVerticalBox(ForgeControls);
    const auto Selector = [&](FName Id, const TCHAR* Caption)
    {
        AddText(ForgeControls, Caption, 18);
        auto* Box = WidgetTree->ConstructWidget<UComboBoxString>(UComboBoxString::StaticClass(), Id);
        ForgeControls->AddChildToVerticalBox(Box)->SetPadding(FMargin(45, 3));
        return Box;
    };
    FirstMaterial = Selector(TEXT("FirstMaterial"), TEXT("样品 / 第一件材料"));
    AddButton(ForgeControls, TEXT("LearnSmithPattern"), TEXT("登记此样品的图样（保留样品）"))
        ->OnClicked.AddDynamic(this, &ThisClass::LearnForgePattern);
    ForgePattern = Selector(TEXT("ForgePattern"), TEXT("要制作的装备"));
    SecondMaterial = Selector(TEXT("SecondMaterial"), TEXT("第二件材料"));
    AddText(ForgeControls, TEXT("重铸会消耗两件选定材料。成品取较低的材料等级并重新生成词条。"), 17);
    AddButton(ForgeControls, TEXT("ConfirmSmithCraft"), TEXT("消耗选定的两件装备并重铸"))
        ->OnClicked.AddDynamic(this, &ThisClass::CraftSelectedPattern);
    AddButton(ForgePage, TEXT("BackFromForge"), TEXT("返回"))->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
    TutorPage = AddPage(TEXT("符文导师"), TEXT("选择一条本职业路线，出征后可查看获取和使用方法。"));
    BuildResidentOffer(TutorPage, TEXT("TutorKit"));
    TutorBuilds = WidgetTree->ConstructWidget<UComboBoxString>();
    TutorPage->AddChildToVerticalBox(TutorBuilds)->SetPadding(FMargin(45, 3));
    TutorBuilds->OnSelectionChanged.AddDynamic(this, &ThisClass::PreviewTutorBuild);
    TutorFeedback = AddText(TutorPage, TEXT(""), 20);
    TrackRuneButton = AddButton(TutorPage, TEXT("TrackRuneRecipe"), TEXT("追踪这条路线"));
    TrackRuneButton->OnClicked.AddDynamic(this, &ThisClass::ToggleRuneTracking);
    AddButton(TutorPage, TEXT("BackFromTutor"), TEXT("返回"))->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

// 从整备页返回时重新读取手中样品和图样，不能复用离开前的库存代次。
void URoomMenuWidget::OpenForge()
{
    Pages->SetActiveWidget(ForgePage);
    const auto* Game = GetGameInstance<UMyGameInstance>();
    ServiceCharacter = Game ? Game->SelectedCharacterId : FGuid{};
    FText Error;
    const bool bCanForge = Game && CampWorkshop::ReadForge(*Game, ForgeOffer, Error);
    ReadResidentOffer(TEXT("ForgeKit"), bCanForge);
    Refresh();
    if (!bCanForge)
    {
        ForgeControls->SetVisibility(ESlateVisibility::Collapsed);
        ForgeFeedback->SetText(Error.IsEmpty() ? FText::FromString(TEXT("从存档选择角色后进入工房。")) : Error);
        return;
    }
    ForgeControls->SetVisibility(ESlateVisibility::Visible);
    FirstMaterial->ClearOptions();
    SecondMaterial->ClearOptions();
    ForgePattern->ClearOptions();
    for (const auto& Material : ForgeOffer.Materials)
    {
        FirstMaterial->AddOption(Material.Name);
        SecondMaterial->AddOption(Material.Name);
    }
    for (const FString& Pattern : ForgeOffer.PatternNames)
    {
        ForgePattern->AddOption(Pattern);
    }
    ForgeFeedback->SetText(FText::FromString(ForgeOffer.Materials.IsEmpty()
        ? TEXT("请携带未装备的普通随机装备样品回到营地。") : TEXT("先选择样品登记，再选择图样和两件可消耗的材料。")));
}

void URoomMenuWidget::LearnForgePattern()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const int32 Index = FirstMaterial->GetSelectedIndex();
    if (!Game || Game->SelectedCharacterId != ServiceCharacter || !ForgeOffer.Materials.IsValidIndex(Index))
    {
        ForgeFeedback->SetText(FText::FromString(TEXT("请在当前角色的工房中先选一件样品。")));
        return;
    }
    FText Error;
    const bool bSaved = CampWorkshop::LearnPattern(*Game, ForgeOffer.Materials[Index].Instance, ForgeOffer.Generation, Error);
    OpenForge();
    ForgeFeedback->SetText(bSaved ? FText::FromString(TEXT("锻造师已登记该图样，样品已保留。")) : Error);
}

void URoomMenuWidget::CraftSelectedPattern()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const int32 A = FirstMaterial->GetSelectedIndex();
    const int32 B = SecondMaterial->GetSelectedIndex();
    const int32 Output = ForgePattern->GetSelectedIndex();
    if (!Game || Game->SelectedCharacterId != ServiceCharacter || A == B || !ForgeOffer.Materials.IsValidIndex(A) ||
        !ForgeOffer.Materials.IsValidIndex(B) || !ForgeOffer.Patterns.IsValidIndex(Output))
    {
        ForgeFeedback->SetText(FText::FromString(TEXT("请选择已登记图样，以及两件不同的材料。")));
        return;
    }
    FText Error;
    const bool bSaved = CampWorkshop::Craft(*Game, ForgeOffer.Patterns[Output], ForgeOffer.Materials[A].Instance,
                                            ForgeOffer.Materials[B].Instance, ForgeOffer.Generation, Error);
    OpenForge();
    ForgeFeedback->SetText(bSaved ? FText::FromString(TEXT("重铸完成。成品已放入第一件材料原来的格子。")) : Error);
}

// 导师依照本角色的救援登记显示追踪路线和可用元素球，查看补给不会改变追踪选择。
void URoomMenuWidget::OpenTutor()
{
    Pages->SetActiveWidget(TutorPage);
    const auto* Game = GetGameInstance<UMyGameInstance>();
    ServiceCharacter = Game ? Game->SelectedCharacterId : FGuid{};
    FText Error;
    const auto* Camp = Game ? ExpeditionCamp::ReadServices(*Game, Error) : nullptr;
    const bool bReturned = Camp && Camp->RescueOrigins.Contains(TEXT("RuneTutor"));
    TutorProfession = Game ? Game->GetSelectedProfession() : EPlayerProfession::Unselected;
    DisplayedTrackedBuild = CampWorkshop::ReadTrackedBuild(Camp, TutorProfession);
    TutorBuildIds.Reset();
    TutorBuilds->ClearOptions();
    const bool bAvailable = bReturned && TutorProfession != EPlayerProfession::Unselected;
    ReadResidentOffer(TEXT("TutorKit"), bAvailable);
    Refresh();
    const auto RouteVisibility = bAvailable ? ESlateVisibility::Visible : ESlateVisibility::Collapsed;
    TutorBuilds->SetVisibility(RouteVisibility);
    TrackRuneButton->GetParent()->SetVisibility(RouteVisibility);
    if (!bReturned)
    {
        TutorFeedback->SetText(Error.IsEmpty() ? FText::FromString(TEXT("先找回锻造师，下一场远征进入休整房，以水和寒气解除机关。")) : Error);
        return;
    }
    for (const auto& Build : CampWorkshop::BuildGuides())
    {
        if (Build.Profession == TutorProfession)
        {
            TutorBuildIds.Add(Build.Id);
            TutorBuilds->AddOption(Build.Name);
        }
    }
    if (TutorBuildIds.IsEmpty())
    {
        TutorFeedback->SetText(FText::FromString(TEXT("请先选择可用职业的角色。")));
        return;
    }
    TutorBuilds->SetSelectedIndex(FMath::Max(0, TutorBuildIds.IndexOfByKey(DisplayedTrackedBuild)));
    // 同一职业再次打开时，Slate 可以保留原选中项并略过选择事件。
    PreviewTutorBuild(TutorBuilds->GetSelectedOption(), ESelectInfo::Direct);
}

void URoomMenuWidget::PreviewTutorBuild(FString Selection, ESelectInfo::Type Reason)
{
    // UComboBoxString 在广播期间更新选中项，以事件中的显示名查索引。
    const int32 Index = TutorBuilds->FindOptionIndex(Selection);
    const auto* Build = TutorBuildIds.IsValidIndex(Index) ? CampWorkshop::FindBuild(TutorProfession, TutorBuildIds[Index]) : nullptr;
    if (!Build)
    {
        return;
    }
    const bool bTracked = Build->Id == DisplayedTrackedBuild;
    CastChecked<UTextBlock>(TrackRuneButton->GetContent())->SetText(
        FText::FromString(bTracked ? TEXT("取消追踪") : TEXT("追踪这条路线")));
    TutorFeedback->SetText(FText::FromString(FString::Printf(
        TEXT("%s%s\n参与精英房清场可获得 1 枚个人元素球。前往休整房中央，用 1 枚元素球购买。\n%s"),
        bTracked ? TEXT("已追踪 · ") : TEXT(""), Build->Name, Build->Usage)));
}

void URoomMenuWidget::ToggleRuneTracking()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const int32 Index = TutorBuilds->GetSelectedIndex();
    if (!Game || Game->SelectedCharacterId != ServiceCharacter || !TutorBuildIds.IsValidIndex(Index))
    {
        OpenTutor();
        return;
    }
    const FName Selected = TutorBuildIds[Index];
    const FName Desired = Selected == DisplayedTrackedBuild ? NAME_None : Selected;
    FText Error;
    if (!CampWorkshop::TrackBuild(*Game, DisplayedTrackedBuild, Desired, Error))
    {
        TutorFeedback->SetText(Error);
        return;
    }
    OpenTutor();
}
