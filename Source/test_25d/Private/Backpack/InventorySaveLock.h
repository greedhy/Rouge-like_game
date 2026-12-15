// 旧提供者读写或迁移认领 → 取得同一旧账号短锁；角色快照另按角色身份短锁。
#pragma once

#include "HAL/CriticalSection.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"

namespace InventorySaveLock
{
    /** 以进程实际采用的存档目录区分两套 UserDir，以域区分旧来源与角色目的。 */
    inline FString Name(const TCHAR* Domain, const FString& Identity)
    {
        const FString Key = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir()).ToLower() / Identity;
        return FString(Domain) + FSHA1::HashBuffer(*Key, Key.Len() * sizeof(TCHAR)).ToString();
    }

    /** 角色背包写回、营地锻造、远征预留与角色删除共用同一把短锁。 */
    inline FString CharacterInventory(const FGuid& CharacterId)
    {
        return Name(TEXT("Test25D_CharacterBag_"), CharacterId.ToString());
    }
}
