// 调用链：BeginPlay 创建存档 VM 和 Widget → 初始化视图并加载存档 → 依选择打开房间或职业界面。

#include "UI/HUD/LoadScreenHUD.h"
#include "Camp/CampSanctuary.h"
#include "Game/MyGameInstance.h"

#include "Blueprint/UserWidget.h"
#include "UI/ViewModel/MVVM_LoadScreen.h"
#include "UI/Widget/LoadScreenWidget.h"
#include "UI/Widget/RoomMenuWidget.h"
#include "Online/RoomSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "Engine/GameInstance.h"

void ALoadScreenHUD::BeginPlay()
{
    Super::BeginPlay();

    LoadScreenViewModel = NewObject<UMVVM_LoadScreen>(this, LoadScreenViewModelClass);
    LoadScreenViewModel->InitializeLoadSlots();

    LoadScreenWidget = CreateWidget<ULoadScreenWidget>(GetOwningPlayerController(), LoadScreenWidgetClass);
    LoadScreenWidget->AddToViewport();
    LoadScreenWidget->InitializeSaveScreen(LoadScreenViewModel);

    LoadScreenViewModel->LoadData();
    if (auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>();
        Rooms && Rooms->bReturnToMode && Rooms->HasSelection())
        ShowModeSelection();
}

// 进入营地或选择职业前关闭选档弹窗，避免切回时恢复旧的核对报告或删除确认。
bool ALoadScreenHUD::OpenRoomMenu()
{
    if (!RoomMenuWidget)
        RoomMenuWidget = CreateWidget<URoomMenuWidget>(
            GetOwningPlayerController(),
            RoomMenuWidgetClass ? RoomMenuWidgetClass : TSubclassOf<URoomMenuWidget>(URoomMenuWidget::StaticClass()));
    if (!RoomMenuWidget)
    {
        return false;
    }
    LoadScreenWidget->DismissSaveDialogs();
    LoadScreenWidget->SetVisibility(ESlateVisibility::Collapsed);
    if (!RoomMenuWidget->IsInViewport())
        RoomMenuWidget->AddToViewport(50);
    RoomMenuWidget->SetVisibility(ESlateVisibility::Visible);
    GetOwningPlayerController()->SetInputMode(FInputModeUIOnly().SetWidgetToFocus(RoomMenuWidget->TakeWidget()));
    GetOwningPlayerController()->bShowMouseCursor = true;
    return true;
}

void ALoadScreenHUD::ShowModeSelection()
{
    // 角色身份核验成功后进入可操控角色的真实关卡。旧安装缺图时仍能通过原菜单出征。
    auto* Game = GetGameInstance<UMyGameInstance>();
    if (Game && ACampSanctuary::Travel(*Game))
    {
        LoadScreenWidget->SetIsEnabled(false);
        if (RoomMenuWidget)
        {
            RoomMenuWidget->SetIsEnabled(false);
        }
        return;
    }
    if (OpenRoomMenu())
    {
        RoomMenuWidget->ShowModeSelection();
    }
}

void ALoadScreenHUD::ShowProfessionSelection()
{
    if (OpenRoomMenu())
    {
        RoomMenuWidget->ShowProfessionSelection();
    }
}
// 在营地可能已完成关票或更换档案。重新载入三个槽位，避免上一轮的远征提示留在界面上。
void ALoadScreenHUD::ShowSaveSelection()
{
    if (RoomMenuWidget)
        RoomMenuWidget->SetVisibility(ESlateVisibility::Collapsed);
    LoadScreenViewModel->LoadData();
    LoadScreenWidget->SetVisibility(ESlateVisibility::Visible);
    GetOwningPlayerController()->SetInputMode(FInputModeUIOnly());
    if (auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>())
        Rooms->bReturnToMode = false;
}
