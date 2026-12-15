// 导演确认房间事件 → 每个成员的安全点 → 撤离凭证 → 角色委托账户与营地兑换。
#pragma once

#include "CoreMinimal.h"
#include "Roguelike/ExpeditionQuestEvents.h"
#include "ExpeditionQuests.generated.h"

enum class EDungeonRoomRole : uint8;
struct FDungeonRoomProgress;

enum class EExpeditionQuestOffer : uint8
{
    Orb,
    Permit,
    Bundle
};

namespace ExpeditionQuests
{
    /** 旧版凭证以 0 表示未参加。只接受定义过的任务位。 */
    TEST_25D_API bool IsValidMask(uint8 Mask);
    /** 首版凭证按完成集合计价，重送不重新评估房间。 */
    TEST_25D_API int32 Reward(uint8 Mask);
    /** 营地显示及实际扣除使用同一份报价。 */
    TEST_25D_API int32 Price(EExpeditionQuestOffer Offer);
} // namespace ExpeditionQuests

/** 只由房主写入当前成员的进度。远征和角色身份来自外层安全点，最多保存两间普通房。 */
USTRUCT()
struct TEST_25D_API FExpeditionQuestProgress
{
    GENERATED_BODY()

    UPROPERTY()
    TArray<FName> Roads;
    UPROPERTY()
    bool bChest = false;
    UPROPERTY()
    bool bElite = false;
    UPROPERTY()
    int32 SignedFloor = 0;
    UPROPERTY()
    bool bGuardian = false;
    UPROPERTY()
    FExpeditionEventProgress Event;

    /** 统计同房参与者，倒地复起或重复清场不能重复计数。 */
    void RecordClear(int32 Floor, FName Room, EDungeonRoomRole Role, bool bParticipant);
    /** 个人领取到最后一件时才完成。 */
    void RecordChest(int32 Delivered, int32 Remaining);
    /** 仅由通过了休整点校验的所属控制器接取。 */
    bool Accept(int32 Floor);
    /** 安全点装载时验证大小、楼层和进度组合。 */
    bool IsValid(int32 Floor) const;
    /** 安全点只含来源楼层的房间。上一层的任务保留原有证明，不与下一层的同名房间比较。 */
    bool MatchesCheckpoint(int32 Floor, TConstArrayView<FDungeonRoomProgress> Rooms) const;
    /** 稳定的终局凭证，与 UI 的显示顺序无关。 */
    uint8 Mask() const;
    /** 组装所属玩家的任务摘要和撤离预期。 */
    FString Describe() const;
};

/** 常驻余额、跨局进度和解锁与角色库存同一次写入。 */
USTRUCT()
struct TEST_25D_API FExpeditionQuestAccount
{
    GENERATED_BODY()

    UPROPERTY(SaveGame)
    int64 Marks = 0;
    UPROPERTY(SaveGame)
    int32 SuccessfulRuns = 0;
    UPROPERTY(SaveGame)
    bool bSupplyPermit = false;
    /** 营地永久权益只在本机角色槽使用，不向队友发放。 */
    UPROPERTY(SaveGame)
    bool bBranchChart = false;
    UPROPERTY(SaveGame)
    FPrimaryAssetId ForgePattern;

    /** 旧档缺少许可与图样时默认未解锁。拒绝损坏的余额或进度。 */
    bool IsValid() const;
    /** 只在首次导入这场远征的成功决定时调用。 */
    bool Credit(uint8 QuestMask, const FExpeditionEventReward& EventReward = {});
    /** 同时修改候选角色档的余额和球数。写入由调用者统一提交。 */
    bool Redeem(EExpeditionQuestOffer Offer, int32& InOutOrbs, FText& Error);
};
