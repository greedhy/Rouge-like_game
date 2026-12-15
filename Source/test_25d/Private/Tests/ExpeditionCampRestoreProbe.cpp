// 独立 Development 进程 → CampRestoreStep → 只读本次 UserDir 的快照、角色和密钥 → 推进一个隔离步骤。
// 关闭进程后只保留文件证据，不加载玩家角色、不做地图旅行，不提供任何正式槽的写入途径。
#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Game/JsonSaveCodec.h"
#include "Game/VerifiedLocalSave.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Roguelike/ExpeditionCampRestore.h"

namespace CampRestoreProbe
{
    using ExpeditionCampRestore::EResult;
    using ExpeditionCampRestore::FInput;

    /** 只接受启动时显式指定且 UE 实际采用的隔离用户目录。操作号必须从固定目录名独立解析。 */
    bool Identify(FInput& Input)
    {
        const TCHAR* Args = FCommandLine::Get();
        FString User;
        FString Selection;
        if (GIsEditor || !FParse::Param(Args, TEXT("CampRestoreProbe")) ||
            !FParse::Param(Args, TEXT("SaveToUserDir")) || !FParse::Value(Args, TEXT("UserDir="), User) ||
            FPaths::IsRelative(User) || !FParse::Value(Args, TEXT("RestoreCharacter="), Selection))
        {
            return false;
        }
        // UE 在用户目录和 Saved 目录末尾保留斜杠。IsSamePath 不消除末尾斜杠，比较前统一目录格式。
        FString ActualUser = FPaths::ProjectUserDir();
        FString ActualSaved = FPaths::ProjectSavedDir();
        FPaths::NormalizeDirectoryName(User);
        FPaths::NormalizeDirectoryName(ActualUser);
        FPaths::NormalizeDirectoryName(ActualSaved);
        FString Name = FPaths::GetCleanFilename(User);
        return FPaths::IsSamePath(User, ActualUser) && FPaths::IsSamePath(User / TEXT("Saved"), ActualSaved) &&
               Name.RemoveFromStart(TEXT("CampRestoreQA_"), ESearchCase::CaseSensitive) &&
               FGuid::ParseExact(Name, EGuidFormats::Digits, Input.Operation) &&
               FGuid::ParseExact(Selection, EGuidFormats::Digits, Input.Character);
    }

    /** 读取时限制实际大小，不允许输入包含目录名或调用任意文件。 */
    bool ReadFixture(const TCHAR* Name, TArray<uint8>& Bytes)
    {
        const FString Path = FPaths::ProjectSavedDir() / TEXT("RestoreInput") / Name;
        TUniquePtr<FArchive> File(IFileManager::Get().CreateFileReader(*Path, FILEREAD_Silent));
        if (!File || File->TotalSize() <= 0 || File->TotalSize() > FJsonSaveCodec::MaxBytes)
        {
            return false;
        }
        Bytes.SetNumUninitialized(static_cast<int32>(File->TotalSize()));
        File->Serialize(Bytes.GetData(), Bytes.Num());
        return File->Close() && !File->IsError();
    }

    /** 选中档由 Before 提供，不能在测试目录同时存在另一个主档。其余两个槽参与物品排他核对。 */
    bool ReadOwners(FInput& Input)
    {
        // 本轮原件及其依赖必须全部来自 Before。其他记录可能是独立的活动票据、
        // 未登记到角色的旧账本或同局较新的回执，不能推断它们可以被覆盖。
        const TSet<FString> Allowed = {TEXT("ExpeditionCharacterKey_") +
                                           Input.Character.ToString(EGuidFormats::Digits) + TEXT(".sav"),
                                       TEXT("LoadSlot_1.json"), TEXT("LoadSlot_2.json")};
        const FString Folder = FPaths::ProjectSavedDir() / TEXT("SaveGames");
        TArray<FString> Names;
        IFileManager::Get().FindFiles(Names, *(Folder / TEXT("*")), true, true);
        if (!IFileManager::Get().DirectoryExists(*Folder) || Names.ContainsByPredicate(
                                                                 [&Allowed](const FString& Name)
                                                                 {
                                                                     return !Allowed.Contains(Name);
                                                                 }))
        {
            return false;
        }
        for (const FString& Name : {FString(TEXT("LoadSlot_1")), FString(TEXT("LoadSlot_2"))})
        {
            if (FVerifiedLocalSave::DoesSaveGameExist(Name, 0) &&
                !FVerifiedLocalSave::LoadDataFromSlot(Input.OtherProfiles.AddDefaulted_GetRef(), Name, 0))
            {
                return false;
            }
        }
        return true;
    }

    /** 只输出状态和无路径的诊断，不记录快照、个人凭据或角色数据。 */
    void Run()
    {
        FInput Input;
        if (!Identify(Input) || !ReadFixture(TEXT("Before.json"), Input.Before) ||
            !ReadFixture(TEXT("After.json"), Input.After))
        {
            UE_LOG(LogTemp, Display, TEXT("CampRestoreProbe Result=InvalidFixture"));
            return;
        }
        if (!ReadOwners(Input))
        {
            UE_LOG(LogTemp, Display, TEXT("CampRestoreProbe Result=Rejected UnexpectedIndependentRecord"));
            return;
        }
        FText Error;
        const EResult Result = ExpeditionCampRestore::Step(Input, Error);
        static const TCHAR* Labels[] = {TEXT("Rejected"), TEXT("Prepared"), TEXT("Advanced"), TEXT("Completed"),
                                        TEXT("AlreadyApplied")};
        UE_LOG(LogTemp, Display, TEXT("CampRestoreProbe Result=%s %s"), Labels[static_cast<int32>(Result)],
               *Error.ToString());
    }

    // 注册随模块加载，命令只在显式选择独立目录且未运行编辑器时有效。
    static FAutoConsoleCommand Command(TEXT("CampRestoreStep"), TEXT("Advance one isolated camp restore rehearsal."),
                                       FConsoleCommandDelegate::CreateStatic(&Run));
} // namespace CampRestoreProbe
#endif
