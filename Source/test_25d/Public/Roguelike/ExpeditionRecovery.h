// 游戏中的终局或大厅补发 → 验证本机角色票据 → 导入背包与装备 → 关闭票据并确认送达。
#pragma once

#include "CoreMinimal.h"
#include "UObject/PrimaryAssetId.h"
#include "Roguelike/ExpeditionQuestEvents.h"

class UMyGameInstance;
struct FBackpackSnapshot;
struct FExpeditionCharacterBuild;
enum class EExpeditionOutcome : uint8;

struct TEST_25D_API FExpeditionRecovery
{
    /** 普通库存写回、原地图、试炼和删除共用预留检查；远征结算走独立的票据导入通路。 */
    static bool IsCharacterFree(const FGuid& Character, FText& Error);
    /** 开票与普通背包写回互斥，并核对从提交清单到房主允许加入期间的角色代次。 */
    static bool Reserve(const UMyGameInstance& Game, const FGuid& Expedition, bool bHost, int64 Generation,
                        const FExpeditionCharacterBuild& SubmittedBuild, FText& Error);
    /** 同一角色的同一终局可重复导入；明确放弃、角色不匹配及修订冲突均不会覆盖库存。 */
    static bool ImportDecision(const UMyGameInstance& Game, const FGuid& Run, const FGuid& Character,
                               EExpeditionOutcome Outcome, int64 Generation, const FBackpackSnapshot& Returned,
                               FText& Error, int32 ReturnedOrbs = INDEX_NONE,
                               const TArray<FPrimaryAssetId>& PendingTrophies = {}, bool bFinalGuardian = false,
                               uint8 QuestMask = 0, const FExpeditionEventReward& EventReward = {});
    /** 房主本机读取自己的决定。显式放弃须先把终局写入房主日志，让原客人日后可以找回结果。 */
    static bool ProcessHostRecord(const UMyGameInstance& Game, const FGuid& Run, bool bAbandon, FText& Error);
    /** 无法联系原房主时仅舍弃当前角色未确认收益，保存终止标记以拒绝迟到的结果。 */
    static bool ForfeitOffline(const UMyGameInstance& Game, const FGuid& Run, FText& Error);
    /** 客人已收到本局结果但关票失败时，可在营地离线补完。没有本局收据时绝不放弃或扣除资源。 */
    static bool FinishRecordedGuest(const UMyGameInstance& Game, const FGuid& Run, FText& Error);

private:
    /** 角色锁内复读票据和收据。只有玩家明确确认放弃的入口允许写入新的放弃结果。 */
    static bool CloseGuestTicket(const UMyGameInstance& Game, const FGuid& Run, bool bAllowForfeit, FText& Error);
};
