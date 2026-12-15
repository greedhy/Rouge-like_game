// 调用链：主选档画布 → 核对存档 → 选择左中右槽位 → 本机只读诊断 → 关闭并回到原来的选档状态。

#include "UI/Widget/LoadScreenWidget.h"
#include "Roguelike/ExpeditionSaveInspection.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScaleBox.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Styling/CoreStyle.h"

namespace
{
    // 统一选档页中文字体。正文单独允许换行，按钮文案保留单行。
    UTextBlock* InspectionText(UWidgetTree& Tree, const FString& Caption, int32 FontSize, FName Name = NAME_None)
    {
        auto* Text = Tree.ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
        Text->SetText(FText::FromString(Caption));
        Text->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), FontSize));
        Text->SetColorAndOpacity(FLinearColor(.96f, .91f, .79f));
        return Text;
    }

    // 冷色底用于普通按钮，暖色标记正在查看的档位。悬停时仍保留选中状态与文字对比。
    void SetInspectionStyle(UButton& Button, bool bCurrent)
    {
        FButtonStyle Style = Button.GetStyle();
        Style.Normal.TintColor = bCurrent ? FLinearColor(.29f, .076f, .012f) : FLinearColor(.042f, .085f, .126f);
        Style.Hovered.TintColor = bCurrent ? FLinearColor(.37f, .105f, .022f) : FLinearColor(.083f, .157f, .217f);
        Style.Pressed.TintColor = bCurrent ? FLinearColor(.19f, .046f, .009f) : FLinearColor(.023f, .052f, .086f);
        Style.NormalPadding = FMargin(16, 10);
        Style.PressedPadding = FMargin(16, 11, 16, 9);
        Button.SetStyle(Style);
    }

    // 使用原生可聚焦按钮，核对入口和三个槽位都不依赖存档是否可读或已被选中。
    UButton* InspectionAction(UWidgetTree& Tree, FName Name, const FString& Caption)
    {
        auto* Button = Tree.ConstructWidget<UButton>(UButton::StaticClass(), Name);
        SetInspectionStyle(*Button, false);
        Button->AddChild(InspectionText(Tree, Caption, 18));
        return Button;
    }
} // namespace

// 核对页与原选档使用同一棵控件树，主画布继续负责卡片适配，独立面板按可用视口等比缩放。
void ULoadScreenWidget::BuildInspectionPanel()
{
    auto* Canvas = Cast<UCanvasPanel>(GetRootWidget());
    if (!Canvas || InspectionButton)
    {
        return;
    }
    InspectionButton = InspectionAction(*WidgetTree, TEXT("SaveInspectionButton"), TEXT("核对存档"));
    InspectionButton->OnClicked.AddDynamic(this, &ThisClass::OpenInspection);
    auto* Entry = Canvas->AddChildToCanvas(InspectionButton);
    // 与右侧卡片使用相同的中心锚点，避开卡片内部的选择和建角区域。
    Entry->SetAnchors(FAnchors(.5f, .5f));
    Entry->SetAlignment(FVector2D(.5f, .5f));
    Entry->SetPosition(FVector2D(500, -212));
    Entry->SetSize(FVector2D(180, 56));

    auto* Backdrop = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("SaveInspectionPanel"));
    InspectionPanel = Backdrop;
    Backdrop->SetVisibility(ESlateVisibility::Collapsed);
    Backdrop->SetBrushColor(FLinearColor(.012f, .018f, .026f, .97f));
    Backdrop->SetPadding(FMargin(16));
    auto* Bounds = Canvas->AddChildToCanvas(Backdrop);
    Bounds->SetAnchors(FAnchors(0, 0, 1, 1));
    Bounds->SetOffsets(FMargin(0));
    Bounds->SetZOrder(10);

    auto* Scale = WidgetTree->ConstructWidget<UScaleBox>();
    Scale->SetStretch(EStretch::ScaleToFit);
    Backdrop->AddChild(Scale);
    auto* Frame = WidgetTree->ConstructWidget<USizeBox>();
    Frame->SetWidthOverride(1040);
    Frame->SetHeightOverride(660);
    Scale->AddChild(Frame);
    auto* Card = WidgetTree->ConstructWidget<UBorder>();
    Card->SetBrushColor(FLinearColor(.038f, .05f, .065f));
    Card->SetPadding(FMargin(32, 24));
    Frame->AddChild(Card);
    auto* Column = WidgetTree->ConstructWidget<UVerticalBox>();
    Card->AddChild(Column);

    auto* Heading = WidgetTree->ConstructWidget<UHorizontalBox>();
    Column->AddChildToVerticalBox(Heading);
    auto* Title = Heading->AddChildToHorizontalBox(InspectionText(*WidgetTree, TEXT("核对存档"), 27));
    Title->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Title->SetVerticalAlignment(VAlign_Center);
    auto* Close = InspectionAction(*WidgetTree, TEXT("CloseSaveInspection"), TEXT("返回选档"));
    Close->OnClicked.AddDynamic(this, &ThisClass::CloseInspection);
    Heading->AddChildToHorizontalBox(Close);
    auto* Hint =
        InspectionText(*WidgetTree, TEXT("仅检查本机文件。核对不会修改存档，重复点击同一位置可刷新结果。"), 16);
    Hint->SetColorAndOpacity(FLinearColor(.68f, .8f, .9f));
    Column->AddChildToVerticalBox(Hint)->SetPadding(FMargin(0, 8, 0, 18));

    auto* Row = WidgetTree->ConstructWidget<UHorizontalBox>();
    Column->AddChildToVerticalBox(Row)->SetPadding(FMargin(0, 0, 0, 18));
    InspectionSlots.Add(InspectionAction(*WidgetTree, TEXT("InspectSaveSlot0"), TEXT("左侧 · 存档 1")));
    InspectionSlots.Add(InspectionAction(*WidgetTree, TEXT("InspectSaveSlot1"), TEXT("中间 · 存档 2")));
    InspectionSlots.Add(InspectionAction(*WidgetTree, TEXT("InspectSaveSlot2"), TEXT("右侧 · 存档 3")));
    InspectionSlots[0]->OnClicked.AddDynamic(this, &ThisClass::InspectLeftSlot);
    InspectionSlots[1]->OnClicked.AddDynamic(this, &ThisClass::InspectMiddleSlot);
    InspectionSlots[2]->OnClicked.AddDynamic(this, &ThisClass::InspectRightSlot);
    for (UButton* Button : InspectionSlots)
    {
        auto* Cell = Row->AddChildToHorizontalBox(Button);
        Cell->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        Cell->SetPadding(FMargin(0, 0, Button == InspectionSlots.Last() ? 0.f : 12.f, 0));
    }

    // 长报告只滚动正文，不会挤走上方的切换和返回按钮。
    auto* Body = WidgetTree->ConstructWidget<UBorder>();
    Body->SetBrushColor(FLinearColor(.013f, .018f, .026f));
    Body->SetPadding(FMargin(22, 18));
    Column->AddChildToVerticalBox(Body)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    InspectionScroll = WidgetTree->ConstructWidget<UScrollBox>();
    Body->AddChild(InspectionScroll);
    InspectionReport = InspectionText(*WidgetTree, TEXT(""), 18, TEXT("SaveInspectionReport"));
    InspectionReport->SetAutoWrapText(true);
    InspectionScroll->AddChild(InspectionReport);
}

// 打开时不读取任何槽位，也不改变已选角色或清空未提交的角色名。
void ULoadScreenWidget::OpenInspection()
{
    auto* Canvas = Cast<UCanvasPanel>(GetRootWidget());
    if (!Canvas || !ScreenModel || !InspectionPanel || !IsVisible() || Confirmation || !HiddenForInspection.IsEmpty())
    {
        return;
    }
    for (UWidget* Child : Canvas->GetAllChildren())
    {
        if (Child && Child != InspectionPanel)
        {
            HiddenForInspection.Add(Child, Child->GetVisibility());
            Child->SetVisibility(ESlateVisibility::Hidden);
        }
    }
    UpdateScreenButtons();
    InspectionReport->SetText(FText::FromString(TEXT("选择要核对的存档位")));
    InspectionScroll->ScrollToStart();
    InspectionPanel->SetVisibility(ESlateVisibility::Visible);
    if (auto* Controller = GetOwningPlayer())
    {
        InspectionSlots[0]->SetUserFocus(Controller);
    }
}

// 只读取明确选择的槽位，不调用选中、建角或开始游戏流程，避免检查触发旧档升级。
void ULoadScreenWidget::InspectSlot(int32 Index)
{
    if (!IsVisible() || HiddenForInspection.IsEmpty() || !InspectionSlots.IsValidIndex(Index))
    {
        return;
    }
    for (int32 I = 0; I < InspectionSlots.Num(); ++I)
    {
        SetInspectionStyle(*InspectionSlots[I], I == Index);
    }
    InspectionReport->SetText(FText::FromString(FExpeditionSaveInspection::Inspect(Index)));
    InspectionScroll->ScrollToStart();
}

// 左侧卡片对应 LoadSlot_0。
void ULoadScreenWidget::InspectLeftSlot()
{
    InspectSlot(0);
}

// 中间卡片对应 LoadSlot_1。
void ULoadScreenWidget::InspectMiddleSlot()
{
    InspectSlot(1);
}

// 右侧卡片对应 LoadSlot_2。
void ULoadScreenWidget::InspectRightSlot()
{
    InspectSlot(2);
}

// 只恢复进入前的显示状态，不通过重新加载存档来重置界面。
void ULoadScreenWidget::ResetInspection()
{
    if (HiddenForInspection.IsEmpty())
    {
        return;
    }
    InspectionPanel->SetVisibility(ESlateVisibility::Collapsed);
    InspectionReport->SetText(FText::GetEmpty());
    for (UButton* Button : InspectionSlots)
    {
        SetInspectionStyle(*Button, false);
    }
    for (const auto& Item : HiddenForInspection)
    {
        if (UWidget* Original = Item.Key.Get())
        {
            Original->SetVisibility(Item.Value);
        }
    }
    HiddenForInspection.Reset();
}

// 用户主动关闭时保留焦点在入口，避免继续按确认键时误操作其他按钮。
void ULoadScreenWidget::CloseInspection()
{
    if (HiddenForInspection.IsEmpty())
    {
        return;
    }
    ResetInspection();
    UpdateScreenButtons();
    if (auto* Controller = GetOwningPlayer())
    {
        InspectionButton->SetUserFocus(Controller);
    }
}

// 核对页的返回键只关闭本页，不能让同一次按键退出选档界面。
FReply ULoadScreenWidget::NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent)
{
    const FKey Key = InKeyEvent.GetKey();
    if (!HiddenForInspection.IsEmpty() && (Key == EKeys::Escape || Key == EKeys::Gamepad_FaceButton_Right))
    {
        CloseInspection();
        return FReply::Handled();
    }
    return Super::NativeOnPreviewKeyDown(InGeometry, InKeyEvent);
}
