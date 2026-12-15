// 调用链：旧会话服务器 → 核对账号与认领记录 → 读取 JSON 或旧背包 → 按原始字节条件提交联合快照。
#include "Backpack/BackpackPersistence.h"
#include "Backpack/InventorySaveLock.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/JsonSaveCodec.h"
#include "Game/VerifiedLocalSave.h"

#include "Kismet/GameplayStatics.h"
#include "Misc/ScopeLock.h"

FCriticalSection FServerLocalBackpackPersistenceProvider::SessionLockGuard;
TSet<FString> FServerLocalBackpackPersistenceProvider::ActiveSessionLocks;

namespace
{
    /** 同时校验读取与覆盖前的旧快照，避免把其他账号或无法恢复的存档当作空背包重建。 */
    bool IsReadableBackpack(const UBackpackPersistenceSaveGame* Save, const FString& PlayerId)
    {
        return IsValid(Save) && Save->PlayerId == PlayerId && Save->Snapshot.Capacity >= 0 &&
               Save->Snapshot.Slots.Num() == Save->Snapshot.Capacity;
    }
}

// 读取玩家专属存档，失败时输出保持空快照，避免调用方复用上次数据。
bool FServerLocalBackpackPersistenceProvider::Load(const FString& PlayerId, FBackpackSnapshot& OutSnapshot) const
{
    OutSnapshot = FBackpackSnapshot();
    if (!IsValidPlayerId(PlayerId))
    {
        return false;
    }
    FSystemWideCriticalSection Guard(InventorySaveLock::Name(TEXT("Test25D_OldBag_"), PlayerId));
    if (!Guard.IsValid() ||
        FVerifiedLocalSave::DoesSaveGameExist(FCharacterInventoryStore::LegacyClaimSlotName(PlayerId), 0))
    {
        return false;
    }
    const UBackpackPersistenceSaveGame* SaveGame =
        Cast<UBackpackPersistenceSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(MakeSaveSlotName(PlayerId), 0));
    if (!IsReadableBackpack(SaveGame, PlayerId))
    {
        return false;
    }
    OutSnapshot = SaveGame->Snapshot;
    return true;
}

// 校验快照容量后创建独立 SaveGame，并将玩家身份随快照一并写入。
bool FServerLocalBackpackPersistenceProvider::Save(const FString& PlayerId, const FBackpackSnapshot& Snapshot)
{
    if (!IsValidPlayerId(PlayerId) || Snapshot.Capacity < 0 || Snapshot.Slots.Num() != Snapshot.Capacity)
    {
        return false;
    }
    // 同账号正在迁移时不改来源；认领后原件永久保留为备份，旧会话不再从此处恢复或提交物品。
    FSystemWideCriticalSection Guard(InventorySaveLock::Name(TEXT("Test25D_OldBag_"), PlayerId));
    if (!Guard.IsValid() ||
        FVerifiedLocalSave::DoesSaveGameExist(FCharacterInventoryStore::LegacyClaimSlotName(PlayerId), 0))
    {
        return false;
    }
    const FString Slot = MakeSaveSlotName(PlayerId);
    TArray<uint8> Original;
    if (FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
    {
        // 首次迁移时 Original 可能是 GVAS。必须比较磁盘上实际读出的内容，重新编码会改变字节序列。
        if (!FVerifiedLocalSave::LoadDataFromSlot(Original, Slot, 0) ||
            !IsReadableBackpack(Cast<UBackpackPersistenceSaveGame>(FJsonSaveCodec::Decode(Original)), PlayerId))
        {
            return false;
        }
    }
    UBackpackPersistenceSaveGame* SaveGame = Cast<UBackpackPersistenceSaveGame>(
        UGameplayStatics::CreateSaveGameObject(UBackpackPersistenceSaveGame::StaticClass()));
    if (!IsValid(SaveGame))
    {
        return false;
    }
    SaveGame->PlayerId = PlayerId;
    SaveGame->Snapshot = Snapshot;
    FText Error;
    TArray<uint8> Bytes;
    return FJsonSaveCodec::Encode(*SaveGame, Bytes, Error) &&
           FVerifiedLocalSave::WriteJson(Slot, 0, Bytes, Original.IsEmpty() ? nullptr : &Original, Error);
}

// 在临界区内登记玩家会话；同一玩家已有持锁会话时拒绝重复获取。
// 获取当前服务器进程内的玩家会话互斥登记。
bool FServerLocalBackpackPersistenceProvider::AcquireSessionLock(const FString& PlayerId)
{
    if (!IsValidPlayerId(PlayerId))
        return false;
    FScopeLock Lock(&SessionLockGuard);
    if (ActiveSessionLocks.Contains(PlayerId))
        return false;
    ActiveSessionLocks.Add(PlayerId);
    return true;
}

// 在临界区内移除玩家登记，允许后续会话重新获取。
// 释放玩家会话登记，允许后续会话接管。
void FServerLocalBackpackPersistenceProvider::ReleaseSessionLock(const FString& PlayerId)
{
    if (!IsValidPlayerId(PlayerId))
        return;
    FScopeLock Lock(&SessionLockGuard);
    ActiveSessionLocks.Remove(PlayerId);
}

// 拒绝空、过长及含控制字符的身份字符串。
// 拒绝空、过长或包含控制字符的玩家身份。
bool FServerLocalBackpackPersistenceProvider::IsValidPlayerId(const FString& PlayerId)
{
    if (PlayerId.IsEmpty() || PlayerId.Len() > 128)
        return false;
    for (const TCHAR Character : PlayerId)
    {
        if (Character < 0x20 || Character == 0x7f)
            return false;
    }
    return true;
}

// 将身份逐字符编码为十六进制，生成不包含原始路径字符的存档槽名。
// 将玩家身份编码为十六进制存档槽名，避免原始路径字符。
FString FServerLocalBackpackPersistenceProvider::MakeSaveSlotName(const FString& PlayerId)
{
    FString SaveSlotName(TEXT("Backpack_"));
    for (const TCHAR Character : PlayerId)
        SaveSlotName += FString::Printf(TEXT("%04X"), static_cast<uint32>(Character));
    return SaveSlotName;
}
