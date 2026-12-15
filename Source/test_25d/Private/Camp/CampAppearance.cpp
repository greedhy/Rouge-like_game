// 调用链：营地或大厅的本机控制器 → ReadVerifiedProfile → 物品目录 → Stander 原有武器与动画组件。
#include "Camp/CampAppearance.h"

#include "Backpack/ItemDefinition.h"
#include "Character/StanderPlayer.h"
#include "Equipment/WeaponSetConfig.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Player/MyPlayerState.h"

// 只读本机选档。房主不能把自己的武器套到房客身上，房客也不向服务器提交任何库存或外观数据。
void CampAppearance::ApplyLocal(APlayerController& Controller)
{
    const auto* Game = Controller.GetGameInstance<UMyGameInstance>();
    auto* Hero = Controller.GetPawn<AStanderPlayer>();
    const auto* State = Controller.GetPlayerState<AMyPlayerState>();
    if (!Controller.IsLocalController() || !Game || Game->GetFirstLocalPlayerController() != &Controller ||
        !IsValid(Hero) || !IsValid(State) || Hero->GetPlayerState() != State ||
        State->Profession != EPlayerProfession::Stander)
    {
        return;
    }

    // 角色 ID、库存代次和物品实例唯一性由同一次读档校验。只查已穿戴槽，不从仓库或背包猜测。
    FText Error;
    const auto* Profile = FCharacterInventoryStore::ReadVerifiedProfile(*Game, Error);
    if (!Profile || Profile->Profession != EPlayerProfession::Stander || Profile->InventoryGeneration == 0)
    {
        return;
    }
    const auto WeaponSlot = FGameplayTag::RequestGameplayTag(TEXT("Equipment.Slot.Weapon"));
    const auto* Weapon = Profile->Inventory.Equipment.FindByPredicate(
        [WeaponSlot](const FEquipmentSlot& Slot)
        {
            return Slot.SlotTag == WeaponSlot;
        });
    if (!Weapon)
    {
        return;
    }

    // 大厅的原生 PlayerState 可以没有蓝图目录，回退到营地工房的同一份已发布目录。
    const auto* Catalog = State->BackpackItemDefinitions.Get();
    if (!Catalog)
    {
        Catalog = LoadObject<UBackpackItemDefinitions>(
            nullptr, TEXT("/Game/BluePrints/DA/DA_BackpackItemDefinitions.DA_BackpackItemDefinitions"));
    }
    const auto* Item = Catalog ? Catalog->FindDefinition(Weapon->ItemDefinitionId) : nullptr;
    if (!Item || !Item->bEquippable || !Item->AllowedEquipmentSlots.HasTagExact(WeaponSlot) || !Item->WeaponSet ||
        !Item->WeaponSet->Validate())
    {
        return;
    }

    // 仅复用此 Pawn 的挂点、网格和动画类。离开营地时随 Pawn 回收，远征仍按原握手恢复装备。
    Hero->ApplyWeaponSetVisuals(Item->WeaponSet.Get());
}
