// 调用链：HUD 初始化存档界面 → 连接 WidgetTree 和 VM → 按钮转发选档操作。核对页只读磁盘，不变更 VM。

#include "UI/Widget/LoadScreenWidget.h"

#include "Blueprint/WidgetLayoutLibrary.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableText.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "MVVMSubsystem.h"
#include "Styling/CoreStyle.h"
#include "UI/ViewModel/MVVM_LoadScreen.h"
#include "UI/ViewModel/MVVM_LoadSlot.h"
#include "View/MVVMView.h"

namespace
{
    // 宽按钮蓝图提供样式和实际接收点击的原生 Button。
    UButton* GetWideButton(UUserWidget* Widget)
    {
        return Widget ? Cast<UButton>(Widget->GetWidgetFromName(TEXT("Button"))) : nullptr;
    }
}

void ULoadScreenDeleteConfirmation::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (UButton* Button = GetWideButton(Button_Delete))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::Confirm);
    }
    if (UButton* Button = GetWideButton(Button_Cancel))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::Cancel);
    }
}

float ULoadScreenDeleteConfirmation::GetFrameWidth() const
{
    return SIzeBox_Root ? SIzeBox_Root->GetWidthOverride() : 0.0f;
}

void ULoadScreenDeleteConfirmation::Confirm()
{
    OnConfirmed.ExecuteIfBound();
}

void ULoadScreenDeleteConfirmation::Cancel()
{
    OnCancelled.ExecuteIfBound();
}

// 设计器控件随实例初始化一次，避免重建 Slate 时重复注册按钮回调。
void ULoadScreenWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    // 通过设计器名称解析共享父类的各类控件，保留 UMG 生成的原有蓝图属性类型。
    PlayButtonWidget = Cast<UUserWidget>(GetWidgetFromName(TEXT("Button_Play")));
    DeleteButtonWidget = Cast<UUserWidget>(GetWidgetFromName(TEXT("Button_Delet")));
    ReturnButtonWidget = Cast<UUserWidget>(GetWidgetFromName(TEXT("Button_Quit")));
    FirstSwitcher = Cast<ULoadScreenWidget>(GetWidgetFromName(TEXT("Switcher_0")));
    SecondSwitcher = Cast<ULoadScreenWidget>(GetWidgetFromName(TEXT("Switcher_1")));
    ThirdSwitcher = Cast<ULoadScreenWidget>(GetWidgetFromName(TEXT("Switcher_2")));
    SlotSwitcher = Cast<UWidgetSwitcher>(GetWidgetFromName(TEXT("WidgetSwitcher_33")));
    VacantPage = Cast<ULoadScreenWidget>(GetWidgetFromName(TEXT("WBP_LoadSlot_Vacant")));
    EnterNamePage = Cast<ULoadScreenWidget>(GetWidgetFromName(TEXT("WBP_LoadSlot_EnterName")));
    TakenPage = Cast<ULoadScreenWidget>(GetWidgetFromName(TEXT("WBP_LoadSlot_Taken")));
    NewGameButton = Cast<UButton>(GetWidgetFromName(TEXT("Button_NewGame")));
    NewSlotButtonWidget = Cast<UUserWidget>(GetWidgetFromName(TEXT("Button_NewSlot")));
    SelectSlotButtonWidget = Cast<UUserWidget>(GetWidgetFromName(TEXT("Button_SelectSlot")));
    NameEntry = Cast<UEditableText>(GetWidgetFromName(TEXT("Text_EnterName")));
    // 使用内置中文回退字体并保留描边。窄卡片限制字号，给全宽字形留出位置。
    if (NameEntry)
    {
        const FSlateFontInfo OriginalFont = NameEntry->GetFont();
        NameEntry->SetFont(
            FCoreStyle::GetDefaultFontStyle("Regular", FMath::Min(OriginalFont.Size, 18.f), OriginalFont.OutlineSettings));
    }
    if (auto* NameDisplay = Cast<UTextBlock>(GetWidgetFromName(TEXT("Text_PlayerName"))))
    {
        const FSlateFontInfo OriginalFont = NameDisplay->GetFont();
        NameDisplay->SetFont(FCoreStyle::GetDefaultFontStyle("Regular", FMath::Min(OriginalFont.Size, 18.f),
                                                             OriginalFont.OutlineSettings));
        NameDisplay->SetTextOverflowPolicy(ETextOverflowPolicy::Ellipsis);
    }
    // 三个槽位子页把文件名绑定在 TextBlock_560，姓名和输入框有各自的控件。
    // 只收起调试字段，保留 MVVM 绑定，不能按文字内容隐藏玩家自己输入的同名角色。
    if (NewGameButton || NameEntry || SelectSlotButtonWidget)
    {
        if (auto* InternalSlot = Cast<UTextBlock>(GetWidgetFromName(TEXT("TextBlock_560"))))
        {
            InternalSlot->SetVisibility(ESlateVisibility::Collapsed);
        }
    }
    // 已有角色页的地图和远征状态都可能含中文，原装饰字体没有这些字形。
    if (SelectSlotButtonWidget)
    {
        for (const auto* Field : {TEXT("Text_Map"), TEXT("Text_Map_Value")})
        {
            if (auto* Status = Cast<UTextBlock>(GetWidgetFromName(Field)))
            {
                const FSlateFontInfo Original = Status->GetFont();
                Status->SetFont(FCoreStyle::GetDefaultFontStyle("Regular", FMath::Min(Original.Size, 16.f),
                                                                Original.OutlineSettings));
            }
        }
    }

    if (UButton* Button = GetWideButton(PlayButtonWidget))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::PlaySelectedSlot);
    }
    if (UButton* Button = GetWideButton(DeleteButtonWidget))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::AskToDelete);
    }
    if (UButton* Button = GetWideButton(ReturnButtonWidget))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::ReturnToMainMenu);
    }
    if (NewGameButton)
    {
        NewGameButton->OnClicked.AddUniqueDynamic(this, &ThisClass::StartNewSlot);
    }
    if (UButton* Button = GetWideButton(NewSlotButtonWidget))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::SubmitName);
    }
    if (UButton* Button = GetWideButton(SelectSlotButtonWidget))
    {
        Button->OnClicked.AddUniqueDynamic(this, &ThisClass::SelectSlot);
    }
    if (FirstSwitcher && SecondSwitcher && ThirdSwitcher)
    {
        // 主画布左上角的数字绑定到 NumLoadSlots。保留数据源，只隐藏调试计数。
        if (auto* Count = Cast<UTextBlock>(GetWidgetFromName(TEXT("TextBlock_76"))))
        {
            Count->SetVisibility(ESlateVisibility::Collapsed);
        }
        BuildInspectionPanel();
    }
    UpdateScreenButtons();
}

// 主蓝图把三张卡片和底栏固定在画布上。把每个子控件换算回未缩放的画布坐标，
// 从中心等比收进视口，避免高 DPI 下首尾卡片被裁掉。嵌套槽位页面不做第二次缩放。
void ULoadScreenWidget::NativeTick(const FGeometry& Geometry, float DeltaTime)
{
    Super::NativeTick(Geometry, DeltaTime);
    if (!FirstSwitcher || !ThirdSwitcher)
    {
        return;
    }
    auto* Canvas = Cast<UCanvasPanel>(GetRootWidget());
    if (!Canvas)
    {
        return;
    }
    const auto& Frame = Canvas->GetCachedGeometry();
    const FVector2D Half = Frame.GetLocalSize() * 0.5;
    if (Half.GetMin() <= 1.0)
    {
        return;
    }
    // 原底栏距下沿 250，窗口变矮时会盖住卡片内的选择按钮。卡片从中心向下 150，
    // 保证下方再留 28 间距和按钮半高 32。宽屏依旧使用蓝图原位置。
    const double FooterY = FMath::Max(-250.0, 210.0 - Half.Y);
    for (UUserWidget* Action : {PlayButtonWidget.Get(), DeleteButtonWidget.Get(), ReturnButtonWidget.Get()})
    {
        auto* Layout = Action ? Cast<UCanvasPanelSlot>(Action->Slot) : nullptr;
        if (Layout && Layout->GetAnchors().Minimum.Y == 1.0 && !FMath::IsNearlyEqual(Layout->GetPosition().Y, FooterY))
        {
            Layout->SetPosition(FVector2D(Layout->GetPosition().X, FooterY));
        }
    }
    FVector2D Extent = Half;
    for (int32 Index = 0; Index < Canvas->GetChildrenCount(); ++Index)
    {
        const auto* Child = Canvas->GetChildAt(Index);
        if (!Child || !Child->IsVisible())
        {
            continue;
        }
        const auto& Box = Child->GetCachedGeometry();
        const auto Min = Frame.AbsoluteToLocal(Box.LocalToAbsolute(FVector2D::ZeroVector));
        const auto Max = Frame.AbsoluteToLocal(Box.LocalToAbsolute(Box.GetLocalSize()));
        Extent = Extent.ComponentMax((FVector2D(Min) - Half).GetAbs()).ComponentMax((FVector2D(Max) - Half).GetAbs());
    }
    const double Fit = FMath::Min(Half.X / Extent.X, Half.Y / Extent.Y);
    const FVector2D Scale(Fit < 0.999 ? Fit * 0.98 : 1.0);
    if (!Canvas->GetRenderTransform().Scale.Equals(Scale, 0.0001))
    {
        Canvas->SetRenderTransformPivot(FVector2D(0.5, 0.5));
        Canvas->SetRenderScale(Scale);
    }
}

void ULoadScreenWidget::NativeConstruct()
{
    Super::NativeConstruct();
    BindModelDelegates();
}

void ULoadScreenWidget::NativeDestruct()
{
    DismissSaveDialogs();
    UnbindModelDelegates();
    Super::NativeDestruct();
}

// 切换到其他菜单后不保留旧报告或待确认的删除动作。再次显示时只有当前卡片的选择状态有效。
void ULoadScreenWidget::DismissSaveDialogs()
{
    ResetInspection();
    CloseConfirmation();
    UpdateScreenButtons();
}

// 先连接视图，再由 HUD 加载数据并触发槽位状态和 FieldNotify。
void ULoadScreenWidget::InitializeSaveScreen(UMVVM_LoadScreen* InScreenModel)
{
    UnbindModelDelegates();
    ScreenModel = InScreenModel;
    bHasSelection = false;
    BindModelDelegates();
    UpdateScreenButtons();

    ULoadScreenWidget* Switchers[] = {FirstSwitcher, SecondSwitcher, ThirdSwitcher};
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Switchers); ++Index)
    {
        if (Switchers[Index] && ScreenModel && Index < ScreenModel->GetNumLoadSlots())
        {
            Switchers[Index]->InitializeSlot(ScreenModel, ScreenModel->GetLoadSlotViewModelByIndex(Index));
        }
    }
    if (APlayerController* Player = GetOwningPlayer())
    {
        Player->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(TakeWidget()));
        Player->bShowMouseCursor = true;
    }
}

// 切换器和三种页面共享槽位 VM。页面保留原有声明式绑定和转换。
void ULoadScreenWidget::InitializeSlot(UMVVM_LoadScreen* InScreenModel, UMVVM_LoadSlot* InSlotModel)
{
    UnbindModelDelegates();
    ScreenModel = InScreenModel;
    SlotModel = InSlotModel;
    if (UMVVMView* View = UMVVMSubsystem::GetViewFromUserWidget(this); View && SlotModel)
    {
        View->SetViewModel(TEXT("BP_LoadSlotViewModel"), SlotModel);
    }
    BindModelDelegates();

    ULoadScreenWidget* Pages[] = {VacantPage, EnterNamePage, TakenPage};
    for (ULoadScreenWidget* Page : Pages)
    {
        if (Page)
        {
            Page->InitializeSlot(InScreenModel, InSlotModel);
        }
    }
}

void ULoadScreenWidget::BindModelDelegates()
{
    if (ScreenModel && !SlotModel && PlayButtonWidget)
    {
        ScreenModel->SlotSelected.AddUniqueDynamic(this, &ThisClass::OnSlotSelected);
    }
    if (SlotModel && SlotSwitcher)
    {
        SlotModel->SetWidgetSwitcherIndex.AddUniqueDynamic(this, &ThisClass::SetSlotPage);
    }
    if (SlotModel && SelectSlotButtonWidget)
    {
        SlotModel->EnableSelectSlotButton.AddUniqueDynamic(this, &ThisClass::SetSelectButtonEnabled);
    }
}

void ULoadScreenWidget::UnbindModelDelegates()
{
    if (ScreenModel)
    {
        ScreenModel->SlotSelected.RemoveDynamic(this, &ThisClass::OnSlotSelected);
    }
    if (SlotModel)
    {
        SlotModel->SetWidgetSwitcherIndex.RemoveDynamic(this, &ThisClass::SetSlotPage);
        SlotModel->EnableSelectSlotButton.RemoveDynamic(this, &ThisClass::SetSelectButtonEnabled);
    }
}

void ULoadScreenWidget::UpdateScreenButtons()
{
    const bool bCanChoose = !Confirmation && HiddenForInspection.IsEmpty();
    if (InspectionButton)
    {
        InspectionButton->SetIsEnabled(bCanChoose);
    }
    const bool bEnabled = bHasSelection && bCanChoose;
    if (UButton* Button = GetWideButton(PlayButtonWidget))
    {
        Button->SetIsEnabled(bEnabled);
    }
    if (UButton* Button = GetWideButton(DeleteButtonWidget))
    {
        Button->SetIsEnabled(bEnabled);
    }
}

void ULoadScreenWidget::OnSlotSelected()
{
    bHasSelection = true;
    UpdateScreenButtons();
}

// 只替换已占用槽位的可见文字，不改地图键。关闭远征后重新载入应恢复该角色的真实地图名。
void ULoadScreenWidget::SetSlotPage(int32 Index)
{
    SlotSwitcher->SetActiveWidgetIndex(Index);
    if (SlotModel && TakenPage && SlotSwitcher->GetActiveWidget() == TakenPage)
    {
        auto* Label = Cast<UTextBlock>(TakenPage->GetWidgetFromName(TEXT("Text_Map")));
        auto* Value = Cast<UTextBlock>(TakenPage->GetWidgetFromName(TEXT("Text_Map_Value")));
        if (Label && Value)
        {
            const bool bMap = SlotModel->ExpeditionLabel.IsEmpty();
            Label->SetText(FText::FromString(bMap ? TEXT("地图  ") : TEXT("状态  ")));
            Value->SetText(FText::FromString(bMap ? SlotModel->GetMapName() : SlotModel->ExpeditionLabel));
        }
    }
}

void ULoadScreenWidget::SetSelectButtonEnabled(bool bEnabled)
{
    if (UButton* Button = GetWideButton(SelectSlotButtonWidget))
    {
        Button->SetIsEnabled(bEnabled);
    }
}

void ULoadScreenWidget::StartNewSlot()
{
    if (ScreenModel && SlotModel)
    {
        ScreenModel->NewGameButtonPressed(SlotModel->SlotIndex);
    }
}

void ULoadScreenWidget::SubmitName()
{
    if (ScreenModel && SlotModel && NameEntry)
    {
        ScreenModel->NewSlotButtonPressed(SlotModel->SlotIndex, NameEntry->GetText().ToString());
        NameEntry->SetText(FText::GetEmpty());
    }
}

void ULoadScreenWidget::SelectSlot()
{
    if (ScreenModel && SlotModel)
    {
        ScreenModel->SelectSlotButtonPressed(SlotModel->SlotIndex);
    }
}

void ULoadScreenWidget::PlaySelectedSlot()
{
    if (ScreenModel && bHasSelection && !Confirmation && HiddenForInspection.IsEmpty())
    {
        ScreenModel->PlayButtonPressed();
    }
}

// 保持原有弹窗位置，并在弹窗显示时禁用主界面的读取和删除按钮。
void ULoadScreenWidget::AskToDelete()
{
    if (!ScreenModel || !bHasSelection || Confirmation || !HiddenForInspection.IsEmpty() || !DeleteConfirmationClass)
    {
        return;
    }
    Confirmation = CreateWidget<ULoadScreenDeleteConfirmation>(GetOwningPlayer(), DeleteConfirmationClass);
    if (!Confirmation)
    {
        return;
    }
    Confirmation->OnConfirmed.BindUObject(this, &ThisClass::ConfirmDelete);
    Confirmation->OnCancelled.BindUObject(this, &ThisClass::CancelDelete);
    UpdateScreenButtons();
    Confirmation->AddToViewport();
    const float ViewportWidth = UWidgetLayoutLibrary::GetViewportSize(this).X;
    Confirmation->SetPositionInViewport(FVector2D((ViewportWidth - Confirmation->GetFrameWidth()) * 0.5f, 100.0f));
}

// 解除确认框回调后再移除视图，避免已切换页面的旧按钮提交删除操作。
void ULoadScreenWidget::CloseConfirmation()
{
    if (Confirmation)
    {
        Confirmation->OnConfirmed.Unbind();
        Confirmation->OnCancelled.Unbind();
        Confirmation->RemoveFromParent();
        Confirmation = nullptr;
    }
}

void ULoadScreenWidget::ConfirmDelete()
{
    CloseConfirmation();
    ScreenModel->DeleteButtonPressed();
    bHasSelection = false;
    UpdateScreenButtons();
}

void ULoadScreenWidget::CancelDelete()
{
    CloseConfirmation();
    UpdateScreenButtons();
}

void ULoadScreenWidget::ReturnToMainMenu()
{
    if (HiddenForInspection.IsEmpty() && !ReturnMenuLevel.IsNull())
    {
        UGameplayStatics::OpenLevelBySoftObjectPtr(this, ReturnMenuLevel, false);
    }
}
