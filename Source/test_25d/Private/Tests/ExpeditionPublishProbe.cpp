// 调用链：RoomNetworkProbe 的 arm_checkpoint 命令 → Arm → VerifiedLocalSave::Commit → AtPublish。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionPublishProbe.h"

#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Roguelike/ExpeditionRecordFiles.h"

namespace ExpeditionPublishProbe
{
    // 只在游戏线程读写。匹配一次即清空，无需跨关卡保持控制器或世界引用。
    FString ArmedSlot;
    bool bAfterPublish = false;

    /** 标记与存档目录分离，绝不使用外部命令提供的路径。 */
    FString Marker()
    {
        return FPaths::ProjectSavedDir() / TEXT("CheckpointPublish.ready");
    }
} // namespace ExpeditionPublishProbe

// 除了冷启动探针已校验的 UserDir，还要求本进程显式选择中断测试，避免影响日常开发。
bool FExpeditionPublishProbe::Arm(const FGuid& Expedition, const FString& Stage)
{
    using namespace ExpeditionPublishProbe;
    if (!IsInGameThread() || GIsEditor || !Expedition.IsValid() || !ArmedSlot.IsEmpty() ||
        (Stage != TEXT("before") && Stage != TEXT("after")) ||
        !FParse::Param(FCommandLine::Get(), TEXT("RoomProbeCheckpointInterrupt")) ||
        IFileManager::Get().FileExists(*Marker()))
    {
        return false;
    }
    ArmedSlot = ExpeditionRecordFiles::RunSlot(Expedition);
    bAfterPublish = Stage == TEXT("after");
    return true;
}

// 此时仍持有同槽锁。仅报告阶段与槽名，不调用可能重入存档的 UI 或其他游戏逻辑。
void FExpeditionPublishProbe::AtPublish(const FString& Slot, bool bPublished)
{
    using namespace ExpeditionPublishProbe;
    if (!IsInGameThread() || ArmedSlot.IsEmpty() || Slot != ArmedSlot || bPublished != bAfterPublish)
    {
        return;
    }
    ArmedSlot.Reset();
    const FString Path = Marker();
    const FString Message = (bPublished ? TEXT("after ") : TEXT("before ")) + Slot;
    if (!FFileHelper::SaveStringToFile(Message, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
    {
        return;
    }

    // 驱动器可删除标记提前放行。即使驱动器意外退出也不会无限期占用文件锁。
    const double Deadline = FPlatformTime::Seconds() + 15.0;
    while (FPlatformTime::Seconds() < Deadline && IFileManager::Get().FileExists(*Path))
    {
        FPlatformProcess::Sleep(0.02f);
    }
}
#endif
