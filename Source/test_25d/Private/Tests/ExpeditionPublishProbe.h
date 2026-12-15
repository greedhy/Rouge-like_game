// 调用链：隔离房间探针选定当前远征 → VerifiedLocalSave 提交主档前后 → 测试进程核对标记并中断子进程。
#pragma once

#if WITH_DEV_AUTOMATION_TESTS
#include "CoreMinimal.h"

/** 仅在独立测试目录中同步一次主档提交。探针不替换存档字节，也不负责结束进程。 */
class FExpeditionPublishProbe
{
public:
    /** 房间探针已验证隔离目录，只允许当前单人远征的下一次更新。 */
    static bool Arm(const FGuid& Expedition, const FString& Stage);

    /** 仅在匹配的阶段短暂停留。无外部驱动时超时放行原事务。 */
    static void AtPublish(const FString& Slot, bool bPublished);
};
#endif
