// 调用链：InitOverlay 创建界面 → 注入控制器并发布初值 → 配置底部战斗栏和菜单入口 → 加入视口。
// Fill out your copyright notice in the Description page of Project Settings.

#include "UI/HUD/MyHUD.h"

#include "GameFramework/HUD.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/ScaleBox.h"
#include "Components/ScaleBoxSlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Styling/CoreStyle.h"
#include "UI/Widget/CharacterMenuWidget.h"
#include "UI/Widget/PlayerKillScoreWidget.h"
#include "UI/WidgetController/SpellMenuWidgetController.h"
#include "Roguelike/DungeonRunController.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
    const FName CombatOverlayName(TEXT("WBP_HealthManaSpell_1"));
    constexpr float CombatOverlaySideMargin = 12.f;

    /** 在原蓝图按钮上设置本地化标签，并把入口放到技能栏下方的独立一行。 */
    UButton* ConfigureOverlayMenu(UUserWidget& Overlay, FName Name, const FText& Label, float CenterOffset)
    {
        auto* Menu = Cast<UUserWidget>(Overlay.GetWidgetFromName(Name));
        if (!Menu)
        {
            return nullptr;
        }
        if (auto* Slot = Cast<UCanvasPanelSlot>(Menu->Slot))
        {
            Slot->SetAnchors(FAnchors(.5f, 1.f));
            Slot->SetAlignment(FVector2D(.5f, 1.f));
            Slot->SetAutoSize(false);
            Slot->SetSize(FVector2D(112.f, 36.f));
            Slot->SetPosition(FVector2D(CenterOffset, -26.f));
            Slot->SetZOrder(FMath::Max(1, Slot->GetZOrder()));
        }
        if (auto* Text = Cast<UTextBlock>(Menu->GetWidgetFromName(TEXT("Text_Button"))))
        {
            Text->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 16));
            Text->SetText(Label);
        }
        return Cast<UButton>(Menu->GetWidgetFromName(TEXT("Button")));
    }
}

// 持有两个现有设计器资产的类引用，使打包时保留人物窗口的子页。
AMyHUD::AMyHUD()
{
    static const ConstructorHelpers::FClassFinder<UUserWidget> Attributes(
        TEXT("/Game/BluePrints/UI/AttributeMenu/WBP_AttributeMune"));
    static const ConstructorHelpers::FClassFinder<UUserWidget> Skills(
        TEXT("/Game/BluePrints/UI/SpellMenu/WBP_SpellMune"));
    AttributePageClass = Attributes.Class;
    SkillPageClass = Skills.Class;
}

// 首次请求时创建主界面控制器并绑定依赖，后续返回缓存对象。
UOverlayWidgetController* AMyHUD::GetOverlayWidgetController(const FWidgetControllerParams& WCParams)
{
    if (OverlayWidgetController == nullptr)
    {
        OverlayWidgetController = NewObject<UOverlayWidgetController>(this, OverlayWidgetControllerClass);
        OverlayWidgetController->SetWidgetControllerParams(WCParams);
        OverlayWidgetController->BindCallbacksToDependencies();
    }

    return OverlayWidgetController;
}

// 首次请求时创建属性菜单控制器并注入玩家/GAS 依赖。
UAttributeMenuWidgetController* AMyHUD::GetAttributeMenuWidgetController(const FWidgetControllerParams& WCParams)
{
    if (AttributeMenuWidgetController == nullptr)
    {
        AttributeMenuWidgetController =
            NewObject<UAttributeMenuWidgetController>(this, AttributeMenuWidgetControllerClass);
        AttributeMenuWidgetController->SetWidgetControllerParams(WCParams);
        AttributeMenuWidgetController->BindCallbacksToDependencies();
    }

    return AttributeMenuWidgetController;
}

// 首次请求时创建技能菜单控制器并绑定技能状态回调。
USpellMenuWidgetController* AMyHUD::GetSpellMenuWidgetController(const FWidgetControllerParams& WCParams)
{
    if (SpellMenuWidgetController == nullptr)
    {
        SpellMenuWidgetController = NewObject<USpellMenuWidgetController>(this, SpellMenuWidgetControllerClass);
        SpellMenuWidgetController->SetWidgetControllerParams(WCParams);
        SpellMenuWidgetController->BindCallbacksToDependencies();
    }

    return SpellMenuWidgetController;
}

// 验证蓝图配置后创建 Overlay，注入控制器并发布首帧数据，然后显示到视口。
void AMyHUD::InitOverlay(APlayerController* PC, APlayerState* PS, UAbilitySystemComponent* ASC, UAttributeSet* AS)
{
    checkf(OverlayWidgetClass, TEXT("OverlayWidgetClass没有在蓝图中初始化"));
    checkf(OverlayWidgetControllerClass, TEXT("OverlayWidgetControllerClass没有在蓝图中初始化"));
    if (OverlayWidget)
    {
        OverlayWidget->RemoveFromParent();
    }
    OverlayWidget = CreateWidget<UMyUserWidget>(PC, OverlayWidgetClass);
    if (!OverlayWidget)
    {
        return;
    }
    const FWidgetControllerParams WidgetControllerParams(PC, PS, ASC, AS);
    auto* WidgetController = GetOverlayWidgetController(WidgetControllerParams);
    OverlayWidget->SetWidgetController(WidgetController);
    WidgetController->BroadcastInitialValues();

    FitCombatOverlayToViewport();
    OverlayWidget->AddToViewport();
    // 加入视口后，使用正式标签覆盖蓝图 PreConstruct 的示例文字。
    if (auto* Attributes = ConfigureOverlayMenu(*OverlayWidget, TEXT("AttributeMenuButton"),
        NSLOCTEXT("CombatHUD", "Attributes", "属性"), -124.f))
    {
        Attributes->OnClicked.AddUniqueDynamic(this, &ThisClass::ShowAttributes);
    }
    ConfigureOverlayMenu(*OverlayWidget, TEXT("Button_Backpack"), NSLOCTEXT("CombatHUD", "Backpack", "背包"), 0.f);
    if (auto* Skills = ConfigureOverlayMenu(*OverlayWidget, TEXT("SpellMenuButton"),
        NSLOCTEXT("CombatHUD", "Skills", "技能"), 124.f))
    {
        Skills->OnClicked.AddUniqueDynamic(this, &ThisClass::ShowSkills);
    }
    InitKillScoreboard(PC);
}

void AMyHUD::FitCombatOverlayToViewport()
{
    auto* Combat = OverlayWidget->GetWidgetFromName(CombatOverlayName);
    auto* OverlayCanvas = Combat ? Cast<UCanvasPanel>(Combat->GetParent()) : nullptr;
    const auto* OriginalSlot = Combat ? Cast<UCanvasPanelSlot>(Combat->Slot) : nullptr;
    if (!OverlayCanvas || !OriginalSlot)
    {
        return;
    }

    const FVector2D Size = OriginalSlot->GetSize();
    if (Size.GetMin() <= 0.f)
    {
        return;
    }
    const float Top = OriginalSlot->GetPosition().Y - Size.Y * OriginalSlot->GetAlignment().Y;
    const int32 ZOrder = OriginalSlot->GetZOrder();

    // 保留蓝图的排列尺寸与底部边距。UMG 在视口或 DPI 改变后重新布局，无需逐帧调整控件。
    auto* Scale = OverlayWidget->WidgetTree->ConstructWidget<UScaleBox>();
    Scale->SetStretch(EStretch::ScaleToFit);
    Scale->SetStretchDirection(EStretchDirection::DownOnly);
    Scale->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    auto* AuthoredSize = OverlayWidget->WidgetTree->ConstructWidget<USizeBox>();
    AuthoredSize->SetWidthOverride(Size.X);
    AuthoredSize->SetHeightOverride(Size.Y);
    AuthoredSize->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Combat->RemoveFromParent();
    AuthoredSize->SetContent(Combat);
    auto* ContentSlot = CastChecked<UScaleBoxSlot>(Scale->AddChild(AuthoredSize));
    ContentSlot->SetHorizontalAlignment(HAlign_Center);
    ContentSlot->SetVerticalAlignment(VAlign_Bottom);
    auto* CanvasSlot = OverlayCanvas->AddChildToCanvas(Scale);
    CanvasSlot->SetAnchors(FAnchors(0.f, 1.f, 1.f, 1.f));
    CanvasSlot->SetOffsets(FMargin(CombatOverlaySideMargin, Top, CombatOverlaySideMargin, Size.Y));
    CanvasSlot->SetZOrder(ZOrder);
}

const UUserWidget* AMyHUD::GetCombatOverlay() const
{
    // WBP_Overlay 持有这一底部栏实例。远征侧栏借用其实际布局坐标，无须改变蓝图层级。
    return OverlayWidget ? Cast<UUserWidget>(OverlayWidget->GetWidgetFromName(CombatOverlayName)) : nullptr;
}

// 保持右上角 DPI 锚定，并复用同 HUD 已创建的组件。
void AMyHUD::InitKillScoreboard(APlayerController* PC)
{
    if (!PC || !PC->IsLocalController() || PC->IsA<ADungeonRunController>() || IsValid(KillScoreboard))
    {
        return;
    }
    KillScoreboard = CreateWidget<UPlayerKillScoreWidget>(PC);
    if (KillScoreboard && KillScoreboard->AddToPlayerScreen(5))
    {
        KillScoreboard->SetAnchorsInViewport(FAnchors(1.f, 0.f));
        KillScoreboard->SetAlignmentInViewport(FVector2D(1.f, 0.f));
        KillScoreboard->SetPositionInViewport(FVector2D(-18.f, 18.f), false);
        KillScoreboard->SetDesiredSizeInViewport(FVector2D(284.f, 77.f));
    }
}

void AMyHUD::ShowAttributes()
{
    ShowCharacterMenu(0);
}

void AMyHUD::ShowSkills()
{
    ShowCharacterMenu(2);
}

// 窗口由当前 HUD 持有，切换页签或关闭背包都不会创建第二份页面实例。
void AMyHUD::ShowCharacterMenu(int32 PageIndex)
{
    if (!CharacterMenu)
    {
        APlayerController* Controller = GetOwningPlayerController();
        if (!Controller || !Controller->IsLocalController() || !AttributePageClass || !SkillPageClass)
        {
            return;
        }
        CharacterMenu = CreateWidget<UCharacterMenuWidget>(Controller);
        if (!CharacterMenu)
        {
            return;
        }
        CharacterMenu->InitializePages(AttributePageClass, SkillPageClass);
        CharacterMenu->SetPositionInViewport(FVector2D(22.f, 30.f), false);
        CharacterMenu->AddToViewport(20);
    }
    CharacterMenu->ShowPage(PageIndex);
}

// 切换 HUD 或结束世界时，移除它持有的窗口并释放输入注册。
void AMyHUD::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    if (OverlayWidget)
    {
        OverlayWidget->RemoveFromParent();
    }
    if (KillScoreboard)
    {
        KillScoreboard->RemoveFromParent();
    }
    if (CharacterMenu)
    {
        CharacterMenu->SetVisibility(ESlateVisibility::Collapsed);
        CharacterMenu->RemoveFromParent();
    }
    Super::EndPlay(EndPlayReason);
}
