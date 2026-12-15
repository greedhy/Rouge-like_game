// 离线营地的存档页面 → 创建、核对或预检本角色快照 → 对照槽位、归属和终局收据 → 返回本机提示。
#pragma once

#include "CoreMinimal.h"

class UMyGameInstance;

/** 仅备份已提交的个人存档。没有从快照写回游戏存档、补发奖励或修改联机状态的接口。 */
struct TEST_25D_API FExpeditionCampSnapshot
{
    /** 首次创建或更新同一角色的快照，相同内容不轮换上一版。 */
    static bool Create(const UMyGameInstance& Game, FText& OutMessage);

    /** 校验快照本身及其与当前档的关系。只有完整且与当前进度一致时才返回成功。 */
    static bool Verify(const UMyGameInstance& Game, FText& OutMessage);

    /** 检查当前三个角色槽与本人快照能否保持进度和物品归属。仅报告当次结果，不写盘、不签发恢复许可。 */
    static bool Preflight(const UMyGameInstance& Game, FText& OutMessage);
};
