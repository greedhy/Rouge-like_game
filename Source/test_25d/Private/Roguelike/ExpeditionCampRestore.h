// 调用链：独立测试进程或 Automation → Step → 校验两份营地快照及其他占用角色 → 单步发布隔离副本。
#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
namespace ExpeditionCampRestore
{
    /** 每次进入重新提供同一组原始字节，禁止从待恢复文件中提取输出路径或选择角色。 */
    struct FInput
    {
        FGuid Operation;
        FGuid Character;
        TArray<uint8> Before;
        TArray<uint8> After;
        TArray<TArray<uint8>> OtherProfiles;
    };

    /** Prepared 已持久化原件，Advanced 仅发布一个文件，Completed 经过最终整组核对。 */
    enum class EResult : uint8
    {
        Rejected,
        Prepared,
        Advanced,
        Completed,
        AlreadyApplied
    };

    /** 在游戏线程重读磁盘，检查是否可续做。失败保留现场，绝不写回任何玩家槽。 */
    EResult Step(const FInput& Input, FText& Error);
} // namespace ExpeditionCampRestore
#endif
