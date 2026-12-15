// 房主会话和选档只读核对 → 同一套槽名及日志版本判定 → 本机 SaveGames。
#pragma once

#include "CoreMinimal.h"

class UExpeditionJournal;

namespace ExpeditionRecordFiles
{
    /** 房主日志按局号定位，跨角色共享同一决定。 */
    FString RunSlot(const FGuid& Id);
    /** 成员票据随角色走，下一场远征会替换已关票记录。 */
    FString TicketSlot(const FGuid& Id);
    /** 校验日志外层身份、内容协议与人数上限。各业务操作另查成员及安全点。 */
    bool IsCurrentFormat(const UExpeditionJournal* Data, const FGuid& Id);
} // namespace ExpeditionRecordFiles
