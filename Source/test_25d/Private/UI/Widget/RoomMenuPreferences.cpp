// 调用链：营地按钮 → 显示本机当前偏好 → 单项保存 → 世界混音、引擎画质或本地灯光读取。
#include "UI/Widget/RoomMenuWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/InputKeySelector.h"
#include "Components/ComboBoxString.h"
#include "Components/ScrollBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/TextBlock.h"
#include "Components/WidgetSwitcher.h"
#include "Components/VerticalBox.h"
#include "Engine/World.h"
#include "Game/ExpeditionLocalSettings.h"
#include "GameFramework/GameUserSettings.h"
#include "InputMappingContext.h"
#include "InputAction.h"

namespace
{
    /** 与角色共享的正式输入资产。使用真实映射生成列表，已移除的动作不会出现在设置中。 */
    const UInputMappingContext* PublishedControls()
    {
        return LoadObject<UInputMappingContext>(nullptr,
                                                TEXT("/Game/BluePrints/Input/IMC_PlayerContext.IMC_PlayerContext"));
    }

    FString GameplayControlName(const FEnhancedActionKeyMapping& Mapping)
    {
        if (!Mapping.Action)
        {
            return {};
        }
        const FName Name = Mapping.Action->GetFName();
        if (Name == TEXT("IA_Move"))
        {
            static const TMap<FKey, FString> Directions = {{EKeys::W, TEXT("向前移动")},
                                                           {EKeys::S, TEXT("向后移动")},
                                                           {EKeys::A, TEXT("向左移动")},
                                                           {EKeys::D, TEXT("向右移动")}};
            return Directions.FindRef(Mapping.Key);
        }
        static const TMap<FName, FString> Actions = {
            {TEXT("IA_Input1"), TEXT("技能栏 1")}, {TEXT("IA_Input2"), TEXT("技能栏 2")},
            {TEXT("IA_Input3"), TEXT("技能栏 3")}, {TEXT("IA_Input4"), TEXT("技能栏 4")},
            {TEXT("IA_LMB"), TEXT("主手技能")},    {TEXT("IA_RMB"), TEXT("副手技能")},
            {TEXT("IA_Pickup"), TEXT("拾取物品")}, {TEXT("IA_Backpack"), TEXT("打开背包")},
            {TEXT("IA_Dodge"), TEXT("闪避")}};
        return Actions.FindRef(Name);
    }
} // namespace

void URoomMenuWidget::BuildPreferencesPage()
{
    PreferencesPage = AddPage(TEXT("本机设置"), TEXT("选择一项切换设置，立即生效并保存到本机。"));
    auto* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
    PreferencesPage->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Controls = WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Controls);
    VolumePreference = AddButton(Controls, TEXT("ExpeditionVolume"), TEXT(""));
    MusicPreference = AddButton(Controls, TEXT("ExpeditionMusicVolume"), TEXT(""));
    QualityPreference = AddButton(Controls, TEXT("ExpeditionQuality"), TEXT(""));
    FlashPreference = AddButton(Controls, TEXT("ExpeditionReduceFlashes"), TEXT(""));
    CameraShakePreference = AddButton(Controls, TEXT("ExpeditionCameraMotion"), TEXT(""));
    VolumePreference->OnClicked.AddDynamic(this, &ThisClass::CycleVolume);
    MusicPreference->OnClicked.AddDynamic(this, &ThisClass::CycleMusicVolume);
    QualityPreference->OnClicked.AddDynamic(this, &ThisClass::CycleQuality);
    FlashPreference->OnClicked.AddDynamic(this, &ThisClass::ToggleTorchFlashes);
    CameraShakePreference->OnClicked.AddDynamic(this, &ThisClass::ToggleCameraShakes);
    AddText(Controls, TEXT("房间交互键 · 宝箱、休整与救援"), 20);
    InteractionSelector = WidgetTree->ConstructWidget<UInputKeySelector>();
    InteractionSelector->SetAllowModifierKeys(false);
    InteractionSelector->SetAllowGamepadKeys(false);
    InteractionSelector->SetEscapeKeys({EKeys::Escape});
    InteractionSelector->SetKeySelectionText(FText::FromString(TEXT("按新的键盘按键，Esc 取消")));
    Controls->AddChildToVerticalBox(InteractionSelector)->SetPadding(FMargin(30, 4));
    InteractionSelector->OnKeySelected.AddDynamic(this, &ThisClass::CaptureInteractionKey);
    InteractionKeyFeedback = AddText(Controls, TEXT("点击当前按键可更改。"), 16);
    AddButton(Controls, TEXT("RestoreRoomInteractionKey"), TEXT("恢复默认交互键 F"))
        ->OnClicked.AddDynamic(this, &ThisClass::ResetInteractionKey);
    AddText(Controls, TEXT("角色操作"), 20);
    GameplayActionSelector = WidgetTree->ConstructWidget<UComboBoxString>();
    Controls->AddChildToVerticalBox(GameplayActionSelector)->SetPadding(FMargin(30, 4));
    if (const UInputMappingContext* Context = PublishedControls())
    {
        for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
        {
            const FString Label = GameplayControlName(Mapping);
            if (!Label.IsEmpty() && !GameplayDefaultKeys.Contains(Mapping.Key))
            {
                GameplayDefaultKeys.Add(Mapping.Key);
                GameplayActionSelector->AddOption(Label);
            }
        }
    }
    GameplayKeySelector = WidgetTree->ConstructWidget<UInputKeySelector>();
    GameplayKeySelector->SetAllowModifierKeys(false);
    GameplayKeySelector->SetAllowGamepadKeys(false);
    GameplayKeySelector->SetEscapeKeys({EKeys::Escape});
    GameplayKeySelector->SetKeySelectionText(FText::FromString(TEXT("按新的按键，Esc 取消")));
    Controls->AddChildToVerticalBox(GameplayKeySelector)->SetPadding(FMargin(30, 4));
    GameplayKeyFeedback = AddText(Controls, TEXT("选择动作，再按要使用的键。"), 16);
    GameplayKeySelector->OnKeySelected.AddDynamic(this, &ThisClass::CaptureGameplayKey);
    GameplayActionSelector->OnSelectionChanged.AddDynamic(this, &ThisClass::GameplayActionSelected);
    GameplayKeySelector->SetIsEnabled(!GameplayDefaultKeys.IsEmpty());
    if (!GameplayDefaultKeys.IsEmpty())
    {
        GameplayActionSelector->SetSelectedIndex(0);
    }
    AddButton(Controls, TEXT("RestoreGameplayKeys"), TEXT("恢复所有角色及交互按键"))
        ->OnClicked.AddDynamic(this, &ThisClass::ResetGameplayKeys);
    AddButton(PreferencesPage, TEXT("ReturnFromPreferences"), TEXT("返回营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

void URoomMenuWidget::PreferencesClicked()
{
    RefreshPreferences();
    Pages->SetActiveWidget(PreferencesPage);
}

void URoomMenuWidget::RefreshPreferences()
{
    const auto* Local = GetDefault<UExpeditionLocalSettings>();
    const auto* Settings = UGameUserSettings::GetGameUserSettings();
    const int32 Level = Settings ? Settings->GetOverallScalabilityLevel() : INDEX_NONE;
    static const TCHAR* Quality[] = {TEXT("低"), TEXT("中"), TEXT("高"), TEXT("极高"), TEXT("影视级")};
    const TCHAR* Name = Level >= 0 && Level < UE_ARRAY_COUNT(Quality) ? Quality[Level] : TEXT("自定义");
    CastChecked<UTextBlock>(VolumePreference->GetContent())
        ->SetText(FText::FromString(FString::Printf(TEXT("主音量　%d%%"), FMath::Clamp(Local->VolumePercent, 0, 100))));
    CastChecked<UTextBlock>(MusicPreference->GetContent())
        ->SetText(
            FText::FromString(FString::Printf(TEXT("音乐音量　%d%%"), FMath::Clamp(Local->MusicPercent, 0, 100))));
    TGuardValue<bool> UpdateGuard(bUpdatingInteractionSelector, true);
    InteractionSelector->SetSelectedKey(FInputChord(UExpeditionLocalSettings::GetInteractionKey()));
    GameplayActionSelected({}, ESelectInfo::Direct);
    CastChecked<UTextBlock>(QualityPreference->GetContent())
        ->SetText(FText::FromString(FString::Printf(TEXT("整体画质　%s"), Name)));
    QualityPreference->SetIsEnabled(Settings != nullptr);
    CastChecked<UTextBlock>(FlashPreference->GetContent())
        ->SetText(FText::FromString(Local->bReduceTorchFlashes ? TEXT("地牢火光减闪　开") : TEXT("地牢火光减闪　关")));
    CastChecked<UTextBlock>(CameraShakePreference->GetContent())
        ->SetText(FText::FromString(Local->bDisableCameraShakes ? TEXT("战斗镜头震动　关") : TEXT("战斗镜头震动　开")));
}

void URoomMenuWidget::CycleVolume()
{
    auto* Local = GetMutableDefault<UExpeditionLocalSettings>();
    const int32 Previous = FMath::Clamp(Local->VolumePercent, 0, 100);
    Local->VolumePercent = Previous == 0 ? 100 : FMath::Max(Previous - 25, 0);
    Local->SaveConfig();
    if (auto* Audio = GetWorld()->GetSubsystem<UExpeditionAudioPreferences>())
    {
        Audio->ApplyVolume();
    }
    RefreshPreferences();
}

void URoomMenuWidget::CycleMusicVolume()
{
    auto* Local = GetMutableDefault<UExpeditionLocalSettings>();
    const int32 Previous = FMath::Clamp(Local->MusicPercent, 0, 100);
    Local->MusicPercent = Previous == 0 ? 100 : FMath::Max(Previous - 20, 0);
    Local->SaveConfig();
    if (auto* Audio = GetWorld()->GetSubsystem<UExpeditionAudioPreferences>())
    {
        Audio->ApplyVolume();
    }
    RefreshPreferences();
}

void URoomMenuWidget::CaptureInteractionKey(FInputChord Chord)
{
    if (bUpdatingInteractionSelector)
    {
        return;
    }
    FText Feedback;
    GetMutableDefault<UExpeditionLocalSettings>()->AssignKey(
        PublishedControls(), EKeys::F, Chord.HasAnyModifierKeys() ? FKey() : Chord.Key, true, Feedback);
    InteractionKeyFeedback->SetText(Feedback);
    RefreshPreferences();
}

void URoomMenuWidget::GameplayActionSelected(FString, ESelectInfo::Type)
{
    const int32 Index = GameplayActionSelector->GetSelectedIndex();
    if (GameplayDefaultKeys.IsValidIndex(Index))
    {
        TGuardValue<bool> Guard(bUpdatingInteractionSelector, true);
        GameplayKeySelector->SetSelectedKey(
            FInputChord(UExpeditionLocalSettings::GetGameplayKey(GameplayDefaultKeys[Index])));
    }
}

void URoomMenuWidget::CaptureGameplayKey(FInputChord Chord)
{
    const int32 Index = GameplayActionSelector->GetSelectedIndex();
    if (bUpdatingInteractionSelector || !GameplayDefaultKeys.IsValidIndex(Index))
    {
        return;
    }
    FText Feedback;
    GetMutableDefault<UExpeditionLocalSettings>()->AssignKey(PublishedControls(), GameplayDefaultKeys[Index],
                                                             Chord.HasAnyModifierKeys() ? FKey() : Chord.Key, false,
                                                             Feedback);
    GameplayKeyFeedback->SetText(Feedback);
    RefreshPreferences();
}

void URoomMenuWidget::ResetGameplayKeys()
{
    auto* Settings = GetMutableDefault<UExpeditionLocalSettings>();
    Settings->GameplayKeys.Reset();
    Settings->InteractionKey = EKeys::F.GetFName();
    Settings->SaveConfig();
    const FText Result = FText::FromString(TEXT("已恢复角色操作与房间交互的默认按键。"));
    InteractionKeyFeedback->SetText(Result);
    GameplayKeyFeedback->SetText(Result);
    RefreshPreferences();
}

void URoomMenuWidget::ResetInteractionKey()
{
    CaptureInteractionKey(FInputChord(EKeys::F));
}

void URoomMenuWidget::CycleQuality()
{
    if (auto* Settings = UGameUserSettings::GetGameUserSettings())
    {
        Settings->SetOverallScalabilityLevel((Settings->GetOverallScalabilityLevel() + 1) % 5);
        Settings->ApplyNonResolutionSettings();
        Settings->SaveSettings();
    }
    RefreshPreferences();
}

void URoomMenuWidget::ToggleTorchFlashes()
{
    auto* Local = GetMutableDefault<UExpeditionLocalSettings>();
    Local->bReduceTorchFlashes = !Local->bReduceTorchFlashes;
    Local->SaveConfig();
    RefreshPreferences();
}

// 保存设备偏好，本机游戏相机在下一次更新时读取。
void URoomMenuWidget::ToggleCameraShakes()
{
    auto* Local = GetMutableDefault<UExpeditionLocalSettings>();
    Local->bDisableCameraShakes = !Local->bDisableCameraShakes;
    Local->SaveConfig();
    RefreshPreferences();
}
