// 隔离恢复 Step → 固定演练目录与受限文件名 → VerifiedLocalSave 的暂存、刷盘和原子替换。
// 此适配器没有正式槽名参数，仅供开发版在独占操作锁期间使用。
#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
namespace CampRestoreFiles
{
    /** 返回空字节表示确定不存在。无权限、目录占位、截断或重定向均失败。 */
    bool Read(FGuid Operation, const FString& Name, TArray<uint8>& Data);

    /** 空 Expected 只允许新建，更新要求实际字节仍等于初读版本。 */
    bool Publish(FGuid Operation, const FString& Name, const TArray<uint8>& Expected, const TArray<uint8>& Data,
                 FText& Error);
} // namespace CampRestoreFiles
#endif
