// 调用链：选档打开营地 → 确认本地玩家的旧登录身份 → 预览联合快照 → 明确认领到当前角色档。
#include "UI/Widget/RoomMenuWidget.h"

#include "Components/Button.h"
#include "Components/PanelWidget.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/WidgetSwitcher.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/MyGameInstance.h"
#include "Game/MyGameModeBase.h"
#include "Online/RoomSubsystem.h"

#define LOCTEXT_NAMESPACE "RoomMenuLegacyInventory"

namespace
{
    /** 复用 LocalPlayer::SpawnPlayActor 和旧 GameMode 的登录参数，只查当前本机玩家对应的档案。 */
    bool ResolveLocalAccount(const URoomMenuWidget& Menu, FString& Account)
    {
        const auto* Player = Menu.GetOwningLocalPlayer();
        const auto* World = Menu.GetWorld();
        if (!Player || !World || World->GetNetMode() != NM_Standalone)
        {
            return false;
        }
        FURL LoginUrl = World->URL;
        const FString Options = Player->GetGameLoginOptions();
        if (!Options.IsEmpty())
        {
            LoginUrl.AddOption(*Options);
        }
        return AMyGameModeBase::ResolveStablePlayerIdForLogin(LoginUrl.ToString(), Player->GetPreferredUniqueNetId(),
                                                             Account);
    }

    /** 提示以物品总数量、占用的背包格数和已穿戴的装备件数区分堆叠物品与穿戴记录。 */
    FText DescribeContents(const FBackpackSnapshot& Inventory)
    {
        int64 ItemCount = 0;
        int32 FilledSlots = 0;
        for (const FBackpackSnapshotSlot& Slot : Inventory.Slots)
        {
            if (!Slot.IsEmpty())
            {
                ItemCount += Slot.Quantity;
                ++FilledSlots;
            }
        }
        int32 Equipped = 0;
        for (const FEquipmentSlot& Slot : Inventory.Equipment)
        {
            if (Slot.ItemDefinitionId.IsValid())
            {
                ++Equipped;
            }
        }
        return FText::Format(LOCTEXT("Contents", "背包物品 {0} 件，占用 {1} 格。已穿戴装备 {2} 件。"),
                             FText::AsNumber(ItemCount), FText::AsNumber(FilledSlots), FText::AsNumber(Equipped));
    }
}

void URoomMenuWidget::BuildLegacyInventoryPage()
{
    LegacyInventoryPage = AddPage(TEXT("旧背包归属"), TEXT("同一份旧背包和身上的装备只能归入一个角色。"));
    LegacyInventoryMessage = AddText(LegacyInventoryPage, TEXT(""), 21);
    LegacyInventoryConfirm = AddButton(LegacyInventoryPage, TEXT("ConfirmLegacyInventory"), TEXT("确认归入此角色"));
    LegacyInventoryConfirm->OnClicked.AddDynamic(this, &ThisClass::ConfirmLegacyInventory);
    AddButton(LegacyInventoryPage, TEXT("ReloadLegacyInventory"), TEXT("重新查看"))
        ->OnClicked.AddDynamic(this, &ThisClass::PreviewLegacyInventory);
    AddButton(LegacyInventoryPage, TEXT("LeaveLegacyInventory"), TEXT("返回营地"))
        ->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

// 仅在进入营地时检查是否有旧档。无旧档的角色沿用普通出征流程，读取错误则保留查看原因的入口。
void URoomMenuWidget::RefreshLegacyInventoryEntry()
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FString Account;
    bool bShowEntry = false;
    if (Game && Game->SelectedCharacterId.IsValid() && ResolveLocalAccount(*this, Account))
    {
        ECharacterInventoryClaimState State = ECharacterInventoryClaimState::None;
        FText Error;
        const bool bReadable = FCharacterInventoryStore::InspectLegacy(*Game, Account, State, Error);
        bShowEntry = !bReadable || State != ECharacterInventoryClaimState::None;
    }
    LegacyInventoryEntry->GetParent()->SetVisibility(bShowEntry ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
}

// 进入或重新打开预览只读磁盘。更换角色、重新选账号或发生并发写入后，请玩家阅读新的预览。
void URoomMenuWidget::PreviewLegacyInventory()
{
    PreviewCharacter.Invalidate();
    PreviewAccount.Reset();
    PreviewInventoryDigest.Reset();
    LegacyInventoryConfirm->GetParent()->SetVisibility(ESlateVisibility::Collapsed);
    Pages->SetActiveWidget(LegacyInventoryPage);

    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    const auto* Service = Rooms();
    FString Account;
    if (!Game || !Service || bLobby || !Game->SelectedCharacterId.IsValid() || !ResolveLocalAccount(*this, Account))
    {
        LegacyInventoryMessage->SetText(LOCTEXT("NoLocalAccount", "请使用原来的本机账号，在营地重新选择角色。"));
        return;
    }

    ECharacterInventoryClaimState State = ECharacterInventoryClaimState::None;
    FBackpackSnapshot Inventory;
    FString Digest;
    FText Error;
    if (!FCharacterInventoryStore::InspectLegacy(*Game, Account, State, Error, &Inventory, &Digest))
    {
        LegacyInventoryMessage->SetText(Error);
        return;
    }
    const FText Character = FText::Format(LOCTEXT("Character", "{0}（角色槽 {1}）"),
                                          FText::FromString(Service->SelectedPlayerName),
                                          FText::AsNumber(Game->LoadSlotIndex + 1));
    switch (State)
    {
    case ECharacterInventoryClaimState::PendingForCharacter:
    case ECharacterInventoryClaimState::Available:
        PreviewCharacter = Game->SelectedCharacterId;
        PreviewAccount = MoveTemp(Account);
        PreviewInventoryDigest = MoveTemp(Digest);
        LegacyInventoryConfirm->GetParent()->SetVisibility(ESlateVisibility::Visible);
        LegacyInventoryMessage->SetText(FText::Format(
            State == ECharacterInventoryClaimState::PendingForCharacter
                ? LOCTEXT("Pending", "上次已为 {0} 保留此背包。\n{1}\n确认后继续上一次转入。")
                : LOCTEXT("Preview", "将归入 {0}。\n{1}\n若要交给其他角色，请返回营地重新选档。"),
            Character, DescribeContents(Inventory)));
        return;
    case ECharacterInventoryClaimState::ClaimedByCharacter:
        LegacyInventoryMessage->SetText(FText::Format(LOCTEXT("AlreadyMine", "旧背包与装备已归入 {0}。"), Character));
        return;
    case ECharacterInventoryClaimState::ClaimedByOther:
        LegacyInventoryMessage->SetText(LOCTEXT("AlreadyClaimed", "这份旧背包已由另一个角色认领。"));
        return;
    case ECharacterInventoryClaimState::DestinationOccupied:
        LegacyInventoryMessage->SetText(FText::Format(
            LOCTEXT("Occupied", "{0} 已有自己的背包。请返回选角，选择可以接收旧背包的角色。"), Character));
        return;
    case ECharacterInventoryClaimState::None:
        LegacyInventoryMessage->SetText(LOCTEXT("NoLegacy", "当前本机账号没有可认领的旧背包。"));
        return;
    }
}

// 二次确认提交预览摘要给存储层；写入失败仅展示原因，重新查看后才可再次确认。
void URoomMenuWidget::ConfirmLegacyInventory()
{
    if (Pages->GetActiveWidget() != LegacyInventoryPage || bLobby || !PreviewCharacter.IsValid())
    {
        return;
    }
    LegacyInventoryConfirm->GetParent()->SetVisibility(ESlateVisibility::Collapsed);
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FString Account;
    FText Result;
    if (!Game || Game->SelectedCharacterId != PreviewCharacter || !ResolveLocalAccount(*this, Account) ||
        Account != PreviewAccount || PreviewInventoryDigest.IsEmpty())
    {
        Result = LOCTEXT("Changed", "当前账号、角色或旧背包已变化，请重新查看。");
    }
    else if (FCharacterInventoryStore::ClaimLegacy(*Game, Account, Result, PreviewInventoryDigest))
    {
        Result = LOCTEXT("Imported", "旧背包和装备已保存到当前角色。");
    }
    PreviewCharacter.Invalidate();
    PreviewAccount.Reset();
    PreviewInventoryDigest.Reset();
    LegacyInventoryMessage->SetText(Result);
}

#undef LOCTEXT_NAMESPACE
