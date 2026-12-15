// 选档界面 → 本机只读核对 → 角色、营地、成员票据及房主记录 → 不含密钥的文字报告。
#pragma once

#include "CoreMinimal.h"

class UMyGameInstance;
class UExpeditionMemberTicket;
class UExpeditionJournal;

/** 在游戏线程按次读取。报告仅供玩家核对，不能作为结算、选角或恢复授权。 */
struct FExpeditionSaveInspection
{
    /** 只接受选档页的三个槽号，不从界面接收路径。 */
    static FString Inspect(int32 SlotIndex);

    /** 营地显示与二次确认均须复查传入的日志、票据和当前角色。只处理日志内的上一安全点。 */
    static bool CanReviewPrevious(const UMyGameInstance& Game, const UExpeditionMemberTicket& Ticket,
                                  const UExpeditionJournal& Journal);

#if WITH_DEV_AUTOMATION_TESTS
    /** 自动化仅使用自行创建的随机槽，不读取开发者正在使用的角色。 */
    static FString InspectTestSlot(const FString& Slot);
#endif
};
