// 调用链：角色/背包/营地/远征保存 → JSON 编解码 → WriteJson → 暂存校验 → 对比旧字节 → 备份并原子发布。
// 原件和成员密钥走 Write 的 .sav 分支。游戏加载只认当前主档，诊断工具可单独只读上一版。

#include "Game/VerifiedLocalSave.h"

#include "Game/JsonSaveCodec.h"
#include "GameFramework/SaveGame.h"
#include "HAL/CriticalSection.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformFile.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "PlatformFeatures.h"
#include "Serialization/Archive.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Game/CampRestoreFiles.h"
#include "Tests/ExpeditionPublishProbe.h"
#endif

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

#define LOCTEXT_NAMESPACE "VerifiedLocalSave"

namespace VerifiedLocalSave
{
    /** 与 UE 默认文件型存档后端一致，UserIndex 不参与 Windows 文件名。禁止路径穿越或系统设备名。 */
    bool IsValidSlot(const FString& SlotName, int32 UserIndex)
    {
        return UserIndex >= 0 && !SlotName.IsEmpty() && SlotName != TEXT(".") && SlotName != TEXT("..") &&
               FPaths::MakeValidFileName(SlotName) == SlotName && FPaths::ValidatePath(SlotName);
    }

    /** 同槽所有后缀统一跟随 ProjectSavedDir，包括独立进程测试的 -UserDir 重定向。 */
    struct FSlotFiles
    {
        FString Legacy;
        FString Json;
        FString Backup;

        /** 只拼接已经通过校验的槽名，固定每个槽可操作的文件集合。 */
        explicit FSlotFiles(const FString& SlotName)
        {
            const FString Base = FPaths::ProjectSavedDir() / TEXT("SaveGames") / SlotName;
            Legacy = Base + TEXT(".sav");
            Json = Base + TEXT(".json");
            Backup = Json + TEXT(".bak");
        }

#if PLATFORM_WINDOWS
        /** 沿用旧版 .sav 的跨进程锁名，使升级、旧格式写入与删除也串行执行。 */
        FString LockName() const
        {
            const FString Key = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*Legacy).ToLower();
            return TEXT("Test25D_LocalSave_") + FSHA1::HashBuffer(*Key, Key.Len() * sizeof(TCHAR)).ToString();
        }
#endif
    };

    /** 仅明确不存在时才允许寻找旧版。访问被拒、文件被锁或同名目录均不能当成空槽。 */
    bool IsOccupied(const FString& Path)
    {
#if PLATFORM_WINDOWS
        const FString Physical = IFileManager::Get().ConvertToAbsolutePathForExternalAppForRead(*Path);
        if (::GetFileAttributesW(*Physical) != MAX_uint32)
        {
            return true;
        }
        const uint32 Error = ::GetLastError();
        return Error != ERROR_FILE_NOT_FOUND && Error != ERROR_PATH_NOT_FOUND;
#else
        return IFileManager::Get().FileExists(*Path) || IFileManager::Get().DirectoryExists(*Path);
#endif
    }

    /** 主档和上一版必须是 JSON 对象，禁止将改名后的 GVAS 当作可解码的 JSON 进入旧格式分支。 */
    bool HasJsonPrefix(const TArray<uint8>& Bytes)
    {
        int32 Index = Bytes.Num() >= 3 && Bytes[0] == 0xef && Bytes[1] == 0xbb && Bytes[2] == 0xbf ? 3 : 0;
        while (Bytes.IsValidIndex(Index))
        {
            const uint8 Byte = Bytes[Index++];
            if (Byte != ' ' && Byte != '\r' && Byte != '\n' && Byte != '\t')
            {
                return Byte == '{';
            }
        }
        return false;
    }

    /** 限制已打开文件的实际大小再分配，返回磁盘原字节供 CAS 使用，任何失败都不暴露半截内容。 */
    bool ReadBytes(const FString& Path, TArray<uint8>& OutBytes, bool bRequireJson)
    {
        OutBytes.Reset();
        TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path, FILEREAD_Silent));
        if (!Reader)
        {
            return false;
        }
        const int64 Size = Reader->TotalSize();
        if (Size <= 0 || Size > FJsonSaveCodec::MaxBytes)
        {
            return false;
        }
        OutBytes.SetNumUninitialized(static_cast<int32>(Size));
        Reader->Serialize(OutBytes.GetData(), Size);
        if (!Reader->Close() || Reader->IsError() || (bRequireJson && !HasJsonPrefix(OutBytes)))
        {
            OutBytes.Reset();
            return false;
        }
        return true;
    }

#if PLATFORM_WINDOWS
    /** 自定义云存储后端未必写入本机目录，不能绕过其提交和删除协议。 */
    bool UsesLocalFiles()
    {
        IPlatformFeaturesModule& Features = IPlatformFeaturesModule::Get();
        return Features.GetSaveGameSystem() == Features.IPlatformFeaturesModule::GetSaveGameSystem();
    }

    /** 临时文件落盘后才允许关闭并回读，在同槽互斥锁内可覆盖上次异常退出遗留的暂存文件。 */
    bool StageAndFlush(const FString& Path, const TArray<uint8>& Bytes)
    {
        TUniquePtr<IFileHandle> File(FPlatformFileManager::Get().GetPlatformFile().OpenWrite(*Path));
        return File && File->Write(Bytes.GetData(), Bytes.Num()) && File->Flush(true);
    }

    /** 每次只持有一个目标对应的 .pending 文件，退出临界区前清理未发布的暂存。 */
    struct FStagedFile
    {
        const FString& Target;
        const FString Pending;

        /** 目标路径由同一事务持有，临时文件和目标必须同卷。 */
        explicit FStagedFile(const FString& InTarget) : Target(InTarget), Pending(InTarget + TEXT(".pending"))
        {
        }

        /** 失败时只删除本槽暂存文件，绝不递归删除测试阻写目录或主档。 */
        ~FStagedFile()
        {
            IFileManager::Get().Delete(*Pending, false, false, true);
        }

        /** 先完整刷盘再核对字节，空间不足或暂存被占用时主档和备份都不动。 */
        bool Prepare(const TArray<uint8>& Bytes, FText& OutError) const
        {
            TArray<uint8> Verified;
            if (!IFileManager::Get().MakeDirectory(*FPaths::GetPath(Target), true) || !StageAndFlush(Pending, Bytes) ||
                !FFileHelper::LoadFileToArray(Verified, *Pending) || Verified != Bytes)
            {
                OutError = LOCTEXT("Staging", "无法完整写入暂存文件，请检查磁盘空间和写入权限后重试。");
                return false;
            }
            return true;
        }

        /** UE FileManager::Move(Replace=true) 先删除目的文件。单次同目录重命名保留原子可见性。 */
        bool Publish(bool bReplace, FText& OutError) const
        {
            IFileManager& Files = IFileManager::Get();
            const FString PhysicalPending = Files.ConvertToAbsolutePathForExternalAppForWrite(*Pending);
            const FString PhysicalTarget = Files.ConvertToAbsolutePathForExternalAppForWrite(*Target);
            const uint32 Flags = MOVEFILE_WRITE_THROUGH | (bReplace ? MOVEFILE_REPLACE_EXISTING : 0);
            if (!::MoveFileExW(*PhysicalPending, *PhysicalTarget, Flags))
            {
                OutError = LOCTEXT("Publish", "无法提交存档，请关闭占用该存档的程序并重试。");
                return false;
            }
            return true;
        }
    };
#endif

    /** 原始文件与 JSON 共用暂存和条件提交。解码在加锁前完成，锁内要求原件逐字节匹配。 */
    bool Commit(const FString& SlotName, int32 UserIndex, const TArray<uint8>& Data,
                const TArray<uint8>* ExpectedPreviousBytes, bool bJson, FText& OutError)
    {
        OutError = FText::GetEmpty();
        if (!IsValidSlot(SlotName, UserIndex) || Data.IsEmpty())
        {
            OutError = LOCTEXT("Invalid", "存档名称或待保存的数据无效。");
            return false;
        }

#if PLATFORM_WINDOWS
        if (!UsesLocalFiles())
        {
            OutError = LOCTEXT("Backend", "当前存档后端不支持本机原子保存。");
            return false;
        }

        if (bJson)
        {
            if (Data.Num() > FJsonSaveCodec::MaxBytes || !HasJsonPrefix(Data))
            {
                OutError = LOCTEXT("InvalidJson", "待保存的数据必须是有效的 JSON 存档。");
                return false;
            }
            const USaveGame* Candidate = FJsonSaveCodec::Decode(Data, OutError);
            if (!Candidate)
            {
                return false;
            }
            if (ExpectedPreviousBytes)
            {
                // 即使调用者提供了匹配的坏档字节，也不允许把坏档转成备份并覆盖当前文件。
                const USaveGame* Previous = FJsonSaveCodec::Decode(*ExpectedPreviousBytes, OutError);
                if (!Previous || Previous->GetClass() != Candidate->GetClass())
                {
                    OutError = LOCTEXT("InvalidPrevious", "原存档无法读取或类型不匹配，已保留原文件。");
                    return false;
                }
            }
        }

        const FSlotFiles Paths(SlotName);
        FSystemWideCriticalSection Lock(Paths.LockName());
        if (!Lock.IsValid())
        {
            OutError = LOCTEXT("Busy", "另一个进程正在保存此槽位，请稍后重试。");
            return false;
        }

        const FStagedFile Main(bJson ? Paths.Json : Paths.Legacy);
        if (!Main.Prepare(Data, OutError))
        {
            return false;
        }

        // .sav 迁移需要比较旧原件，但首次发布 .json 必须使用“仅创建”，禁止替换并发出现的新主档。
        const bool bReplacingJson = bJson && IsOccupied(Paths.Json);
        TArray<uint8> Verified;
        const auto ReadCurrent = [&]()
        {
            return bJson ? FVerifiedLocalSave::LoadDataFromSlot(Verified, SlotName, UserIndex)
                         : UGameplayStatics::LoadDataFromSlot(Verified, SlotName, UserIndex);
        };
        const bool bMatchesPrevious = ExpectedPreviousBytes
                                          ? ReadCurrent() && Verified == *ExpectedPreviousBytes
                                          : !(bJson ? FVerifiedLocalSave::DoesSaveGameExist(SlotName, UserIndex)
                                                    : UGameplayStatics::DoesSaveGameExist(SlotName, UserIndex));
        if (!bMatchesPrevious)
        {
            OutError = LOCTEXT("Changed", "存档已发生变化或无法读取，请返回选角界面重新读取。");
            return false;
        }

        if (bReplacingJson)
        {
            if (Verified == Data)
            {
                // 重复保存不挤掉上一份真正不同的主档。
                return true;
            }
            const FStagedFile Backup(Paths.Backup);
            if (!Backup.Prepare(Verified, OutError) || !Backup.Publish(true, OutError))
            {
                return false;
            }
#if WITH_DEV_AUTOMATION_TESTS
            // 上一版已落盘，候选仍仅存在于 .pending。隔离测试可在替换前核对这个边界。
            FExpeditionPublishProbe::AtPublish(SlotName, false);
#endif
        }

        if (!Main.Publish(bJson ? bReplacingJson : ExpectedPreviousBytes != nullptr, OutError))
        {
            return false;
        }
#if WITH_DEV_AUTOMATION_TESTS
        if (bReplacingJson)
        {
            // 已完成原子替换，但调用方尚未读回，也尚未向玩家确认。
            FExpeditionPublishProbe::AtPublish(SlotName, true);
        }
#endif
        Verified.Reset();
        if (!ReadCurrent() || Verified != Data)
        {
            OutError = LOCTEXT("Verify", "存档已经提交，但暂时无法核验。请重新选择角色并重试。");
            return false;
        }
        return true;
#else
        OutError = LOCTEXT("Platform", "当前平台尚不支持本机原子保存。");
        return false;
#endif
    }
} // namespace VerifiedLocalSave

// 原始备份和成员密钥无需反序列化，沿用既有 .sav 条件提交。
bool FVerifiedLocalSave::Write(const FString& SlotName, int32 UserIndex, const TArray<uint8>& Data,
                               const TArray<uint8>* ExpectedPreviousBytes, FText& OutError)
{
    return VerifiedLocalSave::Commit(SlotName, UserIndex, Data, ExpectedPreviousBytes, false, OutError);
}

// 持久层已生成候选 JSON，本入口统一执行格式和旧版校验。
bool FVerifiedLocalSave::WriteJson(const FString& SlotName, int32 UserIndex, const TArray<uint8>& Data,
                                   const TArray<uint8>* ExpectedPreviousBytes, FText& OutError)
{
    return VerifiedLocalSave::Commit(SlotName, UserIndex, Data, ExpectedPreviousBytes, true, OutError);
}

// 一旦存在 JSON 主档或只剩上一版，就不允许再从过期的 .sav 加载结算前状态。
bool FVerifiedLocalSave::LoadDataFromSlot(TArray<uint8>& OutSaveData, const FString& SlotName, int32 UserIndex)
{
    using namespace VerifiedLocalSave;
    OutSaveData.Reset();
    if (!IsValidSlot(SlotName, UserIndex))
    {
        return false;
    }
    const FSlotFiles Paths(SlotName);
    if (IsOccupied(Paths.Json))
    {
        return ReadBytes(Paths.Json, OutSaveData, true);
    }
    return !IsOccupied(Paths.Backup) && ReadBytes(Paths.Legacy, OutSaveData, false);
}

// 普通游戏入口只解码主档，读取旧档本身不会触发升级写入。
USaveGame* FVerifiedLocalSave::LoadGameFromSlot(const FString& SlotName, int32 UserIndex)
{
    TArray<uint8> Bytes;
    FText Error;
    return LoadDataFromSlot(Bytes, SlotName, UserIndex) ? FJsonSaveCodec::Decode(Bytes, Error) : nullptr;
}

// 便捷保存也要先读取旧字节，再走统一校验，禁止用默认角色静默覆盖不可读取的存档。
bool FVerifiedLocalSave::SaveGameToSlot(USaveGame* SaveGameObject, const FString& SlotName, int32 UserIndex)
{
    if (!IsValid(SaveGameObject) || !VerifiedLocalSave::IsValidSlot(SlotName, UserIndex))
    {
        return false;
    }
    const bool bExists = DoesSaveGameExist(SlotName, UserIndex);
    TArray<uint8> Previous;
    if (bExists && !LoadDataFromSlot(Previous, SlotName, UserIndex))
    {
        return false;
    }
    TArray<uint8> Candidate;
    FText Error;
    return FJsonSaveCodec::Encode(*SaveGameObject, Candidate, Error) &&
           WriteJson(SlotName, UserIndex, Candidate, bExists ? &Previous : nullptr, Error);
}

// 文件是否占槽与能否成功反序列化分开判断，让损坏槽仍可通过显式删除清理。
bool FVerifiedLocalSave::DoesSaveGameExist(const FString& SlotName, int32 UserIndex)
{
    using namespace VerifiedLocalSave;
    if (!IsValidSlot(SlotName, UserIndex))
    {
        return false;
    }
    const FSlotFiles Paths(SlotName);
    return IsOccupied(Paths.Json) || IsOccupied(Paths.Backup) || IsOccupied(Paths.Legacy);
}

// 主档、上一版与旧格式共用槽锁。即使上一个进程已经退出，残留暂存也不能当作空白来源。
bool FVerifiedLocalSave::HasPendingWrite(const FString& SlotName)
{
    using namespace VerifiedLocalSave;
    if (!IsValidSlot(SlotName, 0))
    {
        return true;
    }
    const FSlotFiles Paths(SlotName);
    return IsOccupied(Paths.Json + TEXT(".pending")) || IsOccupied(Paths.Backup + TEXT(".pending")) ||
           IsOccupied(Paths.Legacy + TEXT(".pending"));
}

// 营地整套快照共用单文件提交与删除的命名锁。读取期间其他游戏进程不能更新其中任一源槽。
bool FVerifiedLocalSave::WithLockedSources(const TArray<FString>& Slots, TFunctionRef<bool()> ReadAndPublish,
                                          FText& Error)
{
#if PLATFORM_WINDOWS
    using namespace VerifiedLocalSave;
    if (!UsesLocalFiles() || Slots.IsEmpty())
    {
        Error = LOCTEXT("SnapshotBackend", "当前存档后端无法锁定快照来源。");
        return false;
    }
    TArray<FString> Keys;
    for (const FString& Slot : Slots)
    {
        if (!IsValidSlot(Slot, 0))
        {
            Error = LOCTEXT("SnapshotSource", "快照来源无效。");
            return false;
        }
        Keys.AddUnique(FSlotFiles(Slot).LockName());
    }
    Keys.Sort();
    TArray<TUniquePtr<FSystemWideCriticalSection>> Locks;
    for (const FString& Key : Keys)
    {
        auto Lock = MakeUnique<FSystemWideCriticalSection>(Key);
        if (!Lock->IsValid())
        {
            Error = LOCTEXT("SnapshotBusy", "部分存档正在写入，请稍后重试。");
            return false;
        }
        Locks.Add(MoveTemp(Lock));
    }
    // 成功或提前返回时局部对象都释放锁。此处不持有跨帧回调或游戏对象。
    return ReadAndPublish();
#else
    Error = LOCTEXT("SnapshotPlatform", "当前平台不支持整套存档快照。");
    return false;
#endif
}

// 仅在明确删除时清除历史版本。先清旧格式，最后删除主档，避免半途失败后旧角色重新出现。
bool FVerifiedLocalSave::DeleteGameInSlot(const FString& SlotName, int32 UserIndex)
{
#if PLATFORM_WINDOWS
    using namespace VerifiedLocalSave;
    if (!IsValidSlot(SlotName, UserIndex) || !UsesLocalFiles())
    {
        return false;
    }
    const FSlotFiles Paths(SlotName);
    FSystemWideCriticalSection Lock(Paths.LockName());
    if (!Lock.IsValid() || !DoesSaveGameExist(SlotName, UserIndex))
    {
        return false;
    }
    // 异常退出可能跳过暂存析构。锁内只清理本槽的已知文件，不遍历同名前缀或删除目录。
    IFileManager& Files = IFileManager::Get();
    const FString* Targets[] = {&Paths.Legacy, &Paths.Backup, &Paths.Json};
    for (const FString* Target : Targets)
    {
        const FString Pending = *Target + TEXT(".pending");
        if (Files.FileExists(*Pending) && !Files.Delete(*Pending, true, false, true))
        {
            return false;
        }
    }
    for (const FString* Target : Targets)
    {
        if (IsOccupied(*Target) && !Files.Delete(**Target, true, false, true))
        {
            return false;
        }
    }
    return !DoesSaveGameExist(SlotName, UserIndex);
#else
    return false;
#endif
}

// 备份不回退到同名旧格式。先记录是否占用，读取失败时不把损坏或无访问权限的备份当成空槽。
static const USaveGame* DecodeBackup(const FString& SlotName, int32 UserIndex, TArray<uint8>& OutBytes, FText& OutError,
                                     bool& bExists)
{
    using namespace VerifiedLocalSave;
    OutBytes.Reset();
    OutError = FText::GetEmpty();
    bExists = IsValidSlot(SlotName, UserIndex) && IsOccupied(FSlotFiles(SlotName).Backup);
    if (!bExists || !ReadBytes(FSlotFiles(SlotName).Backup, OutBytes, true))
    {
        OutError = LOCTEXT("MissingBackup", "找不到可读取的上一版 JSON 存档。");
        return nullptr;
    }
    const USaveGame* Backup = FJsonSaveCodec::Decode(OutBytes, OutError);
    if (!Backup)
    {
        OutBytes.Reset();
    }
    return Backup;
}

// 字节核验沿用旧接口，只有整份能解码的 JSON 才交给调用者。
bool FVerifiedLocalSave::LoadJsonBackup(const FString& SlotName, int32 UserIndex, TArray<uint8>& OutBytes,
                                        FText& OutError)
{
    bool bExists = false;
    return DecodeBackup(SlotName, UserIndex, OutBytes, OutError, bExists) != nullptr;
}

// 只读核对直接使用本次解码的快照，不把大体积原始日志保存在 UI 中。
const USaveGame* FVerifiedLocalSave::InspectJsonBackup(const FString& SlotName, int32 UserIndex, bool& bExists)
{
    TArray<uint8> Bytes;
    FText Error;
    return DecodeBackup(SlotName, UserIndex, Bytes, Error, bExists);
}

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
namespace CampRestoreFiles
{
    /** 禁止通过预置链接把演练目录、工作文件或暂存文件指向其他目录。 */
    static bool IsRedirected(const FString& Path)
    {
        const FString Physical = IFileManager::Get().ConvertToAbsolutePathForExternalAppForWrite(*Path);
        const DWORD Attributes = ::GetFileAttributesW(*Physical);
        return Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    }

    /** 不使用随快照提供的目录、槽号或文件名。主文件和暂存文件始终位于同一个随机操作目录。 */
    static bool Resolve(FGuid Operation, const FString& Name, FString& Path)
    {
        static const TSet<FString> Allowed = {
            TEXT("Before.json"), TEXT("After.json"), TEXT("Prepared.seal"), TEXT("Completed.seal"),
            TEXT("LegacyClaim.bytes"), TEXT("HostJournal.bytes"), TEXT("Camp.bytes"), TEXT("Ticket.bytes"),
            TEXT("Profile.bytes")};
        if (!Operation.IsValid() || !Allowed.Contains(Name))
        {
            return false;
        }
        const FString Root = FPaths::ProjectSavedDir() / TEXT("CampRestoreRehearsals");
        const FString Folder = Root / Operation.ToString(EGuidFormats::Digits);
        Path = Folder / Name;
        return !IsRedirected(Root) && !IsRedirected(Folder) && !IsRedirected(Path);
    }

    // 不允许回退到备份。一个预演文件只有原版、目标版或冲突三种可能。
    bool Read(FGuid Operation, const FString& Name, TArray<uint8>& Data)
    {
        Data.Reset();
        FString Path;
        return Resolve(Operation, Name, Path) &&
               (!VerifiedLocalSave::IsOccupied(Path) || VerifiedLocalSave::ReadBytes(Path, Data, false));
    }

    // 操作锁由调用者持有。沿用正式保存的落盘原语，临时文件必须是本次新建，避免误写既有文件。
    bool Publish(FGuid Operation, const FString& Name, const TArray<uint8>& Expected, const TArray<uint8>& Data,
                 FText& Error)
    {
        FString Path;
        if (!Resolve(Operation, Name, Path) || Data.IsEmpty() || Data.Num() > FJsonSaveCodec::MaxBytes)
        {
            return false;
        }
        const FString Pending = Path + TEXT(".pending");
        if (IsRedirected(Pending))
        {
            return false;
        }
        // 上次进程可能停在刷盘与重命名之间。只移除自己独占目录中的普通暂存文件，再按原件重建。
        if (VerifiedLocalSave::IsOccupied(Pending) &&
            (IFileManager::Get().DirectoryExists(*Pending) || !IFileManager::Get().Delete(*Pending, true, false, true)))
        {
            return false;
        }
        const VerifiedLocalSave::FStagedFile Staged(Path);
        TArray<uint8> Current;
        return Staged.Prepare(Data, Error) && Read(Operation, Name, Current) && Current == Expected &&
               Staged.Publish(!Expected.IsEmpty(), Error) && Read(Operation, Name, Current) && Current == Data;
    }
} // namespace CampRestoreFiles
#endif

#undef LOCTEXT_NAMESPACE
