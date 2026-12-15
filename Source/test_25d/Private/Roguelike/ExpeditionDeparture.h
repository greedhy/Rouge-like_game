// 调用链：单人出征/服务器大厅 → 地图旅行参数 → 新世界权威生成器 → 复制的楼层清单和就绪屏障。
#pragma once

#include "CoreMinimal.h"

struct FURL;

namespace ExpeditionDeparture
{
    inline constexpr TCHAR MapPackage[] = TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun");
    inline constexpr int32 MaxPartySize = 2;

    /** 勘测图复用角色保存的布局种子；普通出征在此生成新种子，两者都创建新的远征。 */
    FString MakeOptions(int32 PartySize, TOptional<int32> ChartSeed = {}, FGuid ExpeditionId = {}, int32 Floor = 1,
                        bool bResume = false, bool bVeteranBounty = false);

    /** 正式入口生成的持久远征号独立于当前 World 的装配代号。直接打开作者地图时返回无效 GUID。 */
    FGuid GetExpeditionId(const UWorld* World);

    /** 读取正式入口成对写入的参数。直接开地图保留作者配置，参数不全或越界时不部分修改输出。 */
    bool ReadOptions(const FURL& URL, int32& Seed, int32& ExpectedPlayers);
} // namespace ExpeditionDeparture
