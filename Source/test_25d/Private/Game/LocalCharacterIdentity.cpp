// 调用链：LoadScreen 确认角色 → 原始字节备份 → 仅设置 CharacterId → 原子提交并以同一身份进入游戏。

#include "Game/LocalCharacterIdentity.h"

#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/VerifiedLocalSave.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/SecureHash.h"

#define LOCTEXT_NAMESPACE "LocalCharacterIdentity"

// 只在确认进入游戏且档案缺少身份时迁移。菜单预览和已分配身份的角色都不因读取而写盘。
ULoadScreenSaveGame* FLocalCharacterIdentity::ResolveForPlay(const FString& SlotName, int32 UserIndex, FText& OutError)
{
    OutError = FText::GetEmpty();
    TArray<uint8> Original;
    if (!FVerifiedLocalSave::LoadDataFromSlot(Original, SlotName, UserIndex))
    {
        OutError = LOCTEXT("Read", "无法读取所选角色存档，请返回选角界面重试。");
        return nullptr;
    }
    ULoadScreenSaveGame* Character = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Original));
    if (!Character || Character->SaveSlotStatus != Taken)
    {
        OutError = LOCTEXT("Invalid", "所选槽位没有可读取的角色。");
        return nullptr;
    }
    if (Character->CharacterId.IsValid())
    {
        return Character;
    }

    // 备份是迁移前的原始数据，包含蓝图子类与地图进度。哈希用于定位，再用完整字节比对。
    // 它从不作为槽位读取的备用来源，因此同名空槽或后来新建的角色不会继承旧身份。
    const FString BackupSlot = FString::Printf(TEXT("LegacyIdentity_%s_%d_%s"), *SlotName, UserIndex,
                                               *FSHA1::HashBuffer(Original.GetData(), Original.Num()).ToString());
    if (UGameplayStatics::DoesSaveGameExist(BackupSlot, UserIndex))
    {
        TArray<uint8> ExistingBackup;
        if (!UGameplayStatics::LoadDataFromSlot(ExistingBackup, BackupSlot, UserIndex) || ExistingBackup != Original)
        {
            OutError = LOCTEXT("Backup", "旧角色备份无法核验。请检查备份文件与磁盘，修复后重新选择角色。");
            return nullptr;
        }
    }
    else if (!FVerifiedLocalSave::Write(BackupSlot, UserIndex, Original, nullptr, OutError))
    {
        return nullptr;
    }

    Character->CharacterId = FGuid::NewGuid();
    TArray<uint8> Candidate;
    if (!FJsonSaveCodec::Encode(*Character, Candidate, OutError))
    {
        OutError = LOCTEXT("Serialize", "无法保存角色身份，旧角色已保留。请重新选择角色后重试。");
        return nullptr;
    }
    // 先将待提交 JSON 重新解码并核对蓝图子类和身份。发布时仍以原档字节为比较基线。
    auto* VerifiedCharacter = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Candidate));
    if (!VerifiedCharacter || VerifiedCharacter->GetClass() != Character->GetClass() ||
        VerifiedCharacter->SaveSlotStatus != Taken || VerifiedCharacter->CharacterId != Character->CharacterId)
    {
        OutError = LOCTEXT("Identity", "角色身份校验失败，旧角色已保留。请重新选择角色后重试。");
        return nullptr;
    }
    if (!FVerifiedLocalSave::WriteJson(SlotName, UserIndex, Candidate, &Original, OutError))
    {
        return nullptr;
    }
    return VerifiedCharacter;
}

#undef LOCTEXT_NAMESPACE
