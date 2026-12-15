// 调用链：存档界面操作 → ViewModel → GameMode 存档或 RoomSubsystem 模式选择。

#include "UI/ViewModel/MVVM_LoadScreen.h"
#include "UI/ViewModel/MVVM_LoadSlot.h"

#include "Game/MyGameInstance.h"
#include "Game/LocalCharacterIdentity.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Game/VerifiedLocalSave.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameModeBase.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/MessageDialog.h"
#include "Online/RoomSubsystem.h"
#include "UI/HUD/LoadScreenHUD.h"
#include "GameFramework/PlayerController.h"
void UMVVM_LoadScreen::InitializeLoadSlots()
{
    LoadSlot_0 = NewObject<UMVVM_LoadSlot>(this, LoadSlotViewModelClass);
    LoadSlot_0->SetLoadSlotName(FString("LoadSlot_0"));
    LoadSlot_0->SlotIndex = 0;
    LoadSlots.Add(0, LoadSlot_0);

    LoadSlot_1 = NewObject<UMVVM_LoadSlot>(this, LoadSlotViewModelClass);
    LoadSlots.Add(1, LoadSlot_1);
    LoadSlot_1->SlotIndex = 1;
    LoadSlot_1->SetLoadSlotName(FString("LoadSlot_1"));

    LoadSlot_2 = NewObject<UMVVM_LoadSlot>(this, LoadSlotViewModelClass);
    LoadSlots.Add(2, LoadSlot_2);
    LoadSlot_2->SetLoadSlotName(FString("LoadSlot_2"));
    LoadSlot_2->SlotIndex = 2;

    SetNumLoadSlots(LoadSlots.Num());
}

void UMVVM_LoadScreen::SetNumLoadSlots(int32 InNumLoadSlots)
{
    UE_MVVM_SET_PROPERTY_VALUE(NumLoadSlots, InNumLoadSlots);
}
UMVVM_LoadSlot* UMVVM_LoadScreen::GetLoadSlotViewModelByIndex(int32 Index) const
{
    return LoadSlots.FindChecked(Index);
}

void UMVVM_LoadScreen::NewSlotButtonPressed(int32 Slot, const FString& EnteredName)
{
    auto* PC = UGameplayStatics::GetPlayerController(this, 0);
    auto* HUD = PC ? Cast<ALoadScreenHUD>(PC->GetHUD()) : nullptr;
    if (!HUD || !LoadSlots.Contains(Slot) || LoadSlots[Slot]->SlotStatus == Taken ||
        EnteredName.TrimStartAndEnd().IsEmpty())
    {
        return;
    }
    PendingNewSlot = Slot;
    PendingPlayerName = EnteredName.TrimStartAndEnd();
    HUD->ShowProfessionSelection();
}

// Commit the name and profession together so backing out leaves the slot vacant.
bool UMVVM_LoadScreen::ConfirmNewSlotProfession(EPlayerProfession Profession)
{
    const int32 Slot = PendingNewSlot;
    auto* MyGameMode = Cast<AMyGameModeBase>(UGameplayStatics::GetGameMode(this));
    if (!MyGameMode || !LoadSlots.Contains(Slot) ||
        (Profession != EPlayerProfession::Mage && Profession != EPlayerProfession::Stander))
    {
        return false;
    }
    LoadSlots[Slot]->SetMapName(MyGameMode->DefaultMapName);
    LoadSlots[Slot]->SetPlayerName(PendingPlayerName);
    LoadSlots[Slot]->SetPlayerLevel(1);
    LoadSlots[Slot]->PlayerStartTag = MyGameMode->DefaultPlayerStartTag;
    LoadSlots[Slot]->MapAssetName = MyGameMode->DefaultMap.ToSoftObjectPath().GetAssetName();

    if (!MyGameMode->SaveSlotData(LoadSlots[Slot], Slot, Profession))
    {
        return false;
    }
    PendingNewSlot = INDEX_NONE;
    PendingPlayerName.Reset();
    // 同一槽位刚删除过角色时，不能把旧的待处理提示带给新建职业。
    LoadSlots[Slot]->ExpeditionLabel.Reset();
    LoadSlots[Slot]->SlotStatus = Taken;
    LoadSlots[Slot]->InitializeSlot();
    SelectSlotButtonPressed(Slot);
    PlayButtonPressed();
    return true;
}

void UMVVM_LoadScreen::NewGameButtonPressed(int32 Slot)
{
    LoadSlots[Slot]->SetWidgetSwitcherIndex.Broadcast(1);
}

void UMVVM_LoadScreen::SelectSlotButtonPressed(int32 Slot)
{
    SlotSelected.Broadcast();
    GEngine->AddOnScreenDebugMessage(-1, 10.f, FColor::White, FString::Printf(TEXT("%d"), Slot));

    for (const TTuple<int32, UMVVM_LoadSlot*> LoadSlot : LoadSlots)
    {
        if (LoadSlot.Key == Slot)
        {
            LoadSlot.Value->EnableSelectSlotButton.Broadcast(false);
        }
        else
        {
            LoadSlot.Value->EnableSelectSlotButton.Broadcast(true);
        }
    }
    SelectedSlot = LoadSlots[Slot];
}

// 删除前检查活动中的远征，删除后确认该槽的 JSON、备份和旧格式原档都已清除才重置界面。
void UMVVM_LoadScreen::DeleteButtonPressed()
{
    if (IsValid(SelectedSlot))
    {
        const auto* Profile = Cast<ULoadScreenSaveGame>(
            FVerifiedLocalSave::LoadGameFromSlot(SelectedSlot->GetLoadSlotName(), SelectedSlot->SlotIndex));
        FText Failure;
        if (Profile && !FExpeditionRecovery::IsCharacterFree(Profile->CharacterId, Failure))
        {
            FMessageDialog::Open(EAppMsgType::Ok, Failure, NSLOCTEXT("LoadScreen", "ActiveExpedition", "角色仍有远征记录"));
            return;
        }
        AMyGameModeBase::DeleteSlot(SelectedSlot->GetLoadSlotName(), SelectedSlot->SlotIndex);
        if (!FVerifiedLocalSave::DoesSaveGameExist(SelectedSlot->GetLoadSlotName(), SelectedSlot->SlotIndex))
        {
            SelectedSlot->bUnreadable = false;
            SelectedSlot->SlotStatus = Vacant;
            SelectedSlot->InitializeSlot();
            SelectedSlot->EnableSelectSlotButton.Broadcast(true);
        }
    }
}

// 打开模式选择前，以已持久化的角色身份作为本机营地归属；查看或者选中列表项不会写盘。
void UMVVM_LoadScreen::PlayButtonPressed()
{
    auto* MyGameInstance = Cast<UMyGameInstance>(UGameplayStatics::GetGameInstance(this));
    if (!MyGameInstance)
    {
        return;
    }
    MyGameInstance->SelectedCharacterId.Invalidate();
    MyGameInstance->LoadSlotName.Reset();
    MyGameInstance->LoadSlotIndex = 0;
    auto* MyGameMode = Cast<AMyGameModeBase>(UGameplayStatics::GetGameMode(this));
    if (!MyGameMode || !IsValid(SelectedSlot) || SelectedSlot->SlotStatus != Taken)
    {
        return;
    }
    FText Failure;
    const ULoadScreenSaveGame* Character =
        FLocalCharacterIdentity::ResolveForPlay(SelectedSlot->GetLoadSlotName(), SelectedSlot->SlotIndex, Failure);
    if (!Character)
    {
        FMessageDialog::Open(EAppMsgType::Ok, Failure, NSLOCTEXT("LoadScreen", "SlotReadFailed", "暂时无法进入游戏"));
        return;
    }
    MyGameInstance->SelectedCharacterId = Character->CharacterId;
    MyGameInstance->PlayerStartTag = MyGameMode->DefaultPlayerStartTag;
    MyGameInstance->LoadSlotName = SelectedSlot->GetLoadSlotName();
    MyGameInstance->LoadSlotIndex = SelectedSlot->SlotIndex;

    if (auto* Rooms = MyGameInstance->GetSubsystem<URoomSubsystem>())
    {
        Rooms->ConfigureSelection(Character->PlayerName, MyGameMode->DefaultMap);
        if (auto* PC = MyGameInstance->GetFirstLocalPlayerController())
        {
            if (auto* HUD = Cast<ALoadScreenHUD>(PC->GetHUD()))
            {
                HUD->ShowModeSelection();
            }
        }
    }
}

// 新建预览允许空槽状态。磁盘已有文件但角色状态异常时仍显示占用，供玩家显式处理故障存档。
void UMVVM_LoadScreen::LoadData()
{
    AMyGameModeBase* MyGameMode = Cast<AMyGameModeBase>(UGameplayStatics::GetGameMode(this));
    if (!IsValid(MyGameMode))
    {
        return;
    }
    for (const TTuple<int32, UMVVM_LoadSlot*> LoadSlot : LoadSlots)
    {
        const FString& SlotName = LoadSlot.Value->GetLoadSlotName();
        const ULoadScreenSaveGame* SaveObject = MyGameMode->GetSaveSlotData(SlotName, LoadSlot.Key);
        if (SaveObject && SaveObject->SaveSlotStatus != Taken &&
            FVerifiedLocalSave::DoesSaveGameExist(SlotName, LoadSlot.Key))
        {
            SaveObject = nullptr;
        }
        LoadSlot.Value->ApplySaveData(SaveObject);
    }
}
