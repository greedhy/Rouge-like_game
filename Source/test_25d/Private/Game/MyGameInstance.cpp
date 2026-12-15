// 调用链：本机选角 → 大厅或出征查询所选角色 → 从该角色槽读取固定职业。

#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "Game/LoadScreenSaveGame.h"

// The old save schema defaults to Mage when the profession field is absent.
EPlayerProfession UMyGameInstance::GetSelectedProfession() const
{
    if (LoadSlotName.IsEmpty())
    {
        return EPlayerProfession::Unselected;
    }
    const auto* Save = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(LoadSlotName, LoadSlotIndex));
    if (!Save || Save->SaveSlotStatus != Taken ||
        (SelectedCharacterId.IsValid() && Save->CharacterId != SelectedCharacterId))
    {
        return EPlayerProfession::Unselected;
    }
    return Save->Profession == EPlayerProfession::Stander ? EPlayerProfession::Stander : EPlayerProfession::Mage;
}
