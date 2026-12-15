// 地区配置 → 种子事件清单 → 权威服务台与个人进度 → 安全点 → 版本化撤离收据。
#pragma once

#include "CoreMinimal.h"
#include "ExpeditionQuestEvents.generated.h"

struct FDungeonLayout;
struct FDungeonRoomProgress;
struct FDungeonEconomyAccount;
enum class EDungeonRoomRole : uint8;

/** 目录和终局共用稳定身份。面值随当前层冻结，收据重发时不访问最新目录。 */
USTRUCT(BlueprintType)
struct TEST_25D_API FExpeditionEventReward
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, SaveGame)
    FName Id;
    UPROPERTY(EditAnywhere, SaveGame)
    int32 Version = 0;
    UPROPERTY(EditAnywhere, SaveGame, meta = (ClampMin = "1", ClampMax = "5"))
    int32 Marks = 0;

    /** 只有三个字段全空才表示无事件或旧档。 */
    bool IsEmpty() const;
    /** 按已发布的协议解释身份与面值，空凭证合法。 */
    bool IsValid() const;
    /** 比较原始凭证，重放时不允许同一局号更换奖励。 */
    bool operator==(const FExpeditionEventReward& Other) const = default;
};

/** 同一事件房的每份委托都有独立且有序的目标，数组中的下标同时是当前地图的交互参数。 */
USTRUCT()
struct TEST_25D_API FExpeditionEventOffer
{
    GENERATED_BODY()

    UPROPERTY()
    FExpeditionEventReward Reward;
    UPROPERTY()
    TArray<FName> Targets;

    /** 校验目标数与稳定 ID 的对应关系，禁用重复目标。 */
    bool IsValid() const;
    /** 在 UI 刷新和服务端接取时均复查，宝箱仅核对该角色自己的剩余份数。 */
    bool IsAvailable(TConstArrayView<FDungeonRoomProgress> Rooms, int32 ChestRemaining) const;
    /** 组合目标房号、行动说明和印记数供按钮显示。 */
    FString Caption() const;
    /** 已处理的候选不再提供按钮，仍要说明撤下原因。 */
    FString UnavailableCaption() const;
    /** 比较目标顺序和版本化奖励。 */
    bool operator==(const FExpeditionEventOffer& Other) const = default;
};

/** 每层至多一个可选事件地点。没有合格支路或没有能完成的目标时保持空清单。 */
USTRUCT()
struct TEST_25D_API FExpeditionFloorEvent
{
    GENERATED_BODY()

    UPROPERTY()
    FName RoomId;
    UPROPERTY()
    TArray<FExpeditionEventOffer> Offers;

    /** 在 UE 生成的连通树上排除必经段和悬赏支路，按冻结目录分配事件与后续目标。 */
    static FExpeditionFloorEvent Build(const FDungeonLayout& Layout, int32 BountyRoom,
                                       TConstArrayView<FExpeditionEventReward> Catalog);
    /** 空目录对旧版布局摘要不追加任何字节。 */
    void AppendDigest(FString& Canonical) const;
    /** 验证两端复算结果及存档里的目标与生成清单一致。 */
    bool operator==(const FExpeditionFloorEvent& Other) const = default;
};

/** 一次远征每人任选一份支线。角色离开该层以后只保留已确认结果，不允许下一层同名目标补交。 */
USTRUCT()
struct TEST_25D_API FExpeditionEventProgress
{
    GENERATED_BODY()

    UPROPERTY()
    int32 Floor = 0;
    UPROPERTY()
    FName Source;
    UPROPERTY()
    FExpeditionEventOffer Contract;
    UPROPERTY()
    int32 Completed = 0;
    UPROPERTY()
    bool bMissed = false;
    /** 清空旧层开箱、战斗账本前确认的面值。跨层恢复需要与完成状态一致。 */
    UPROPERTY()
    FExpeditionEventReward PreviousFloorReward;

    /** 调用方确认世界、成员、距离与阶段后，从当前清单取出一份可完成的目标。 */
    bool Accept(int32 CurrentFloor, const FExpeditionFloorEvent& Plan, int32 Index,
                TConstArrayView<FDungeonRoomProgress> Rooms, int32 ChestRemaining);
    /** 只有已结算的服务或清场可以推进；错过不可重做的战斗时终止提示。 */
    void Record(int32 CurrentFloor, FName Room, EDungeonRoomRole Role, bool bParticipant);
    /** 换层前锁定已完成结果，尚未完成的委托永久错过，不影响仍未接取的角色。 */
    void FinalizeFloor(int32 DepartingFloor);
    /** 只有当层尚未完成的任务需要导航。 */
    FName NextTarget(int32 CurrentFloor) const;
    /** 输出目标或终态，部分开箱显示本人的待领份数。 */
    FString Describe(int32 CurrentFloor, int32 ChestRemaining) const;
    /** 安全点同时核对版本、目标清单、清场证明和个人开箱记录。 */
    bool MatchesCheckpoint(int32 SavedFloor, const FExpeditionFloorEvent& Plan,
                           TConstArrayView<FDungeonRoomProgress> Rooms, const FDungeonEconomyAccount& Economy) const;
    /** 只为已完成支线生成奖励。是否成功撤离由终局事务再检查。 */
    FExpeditionEventReward Reward() const;
};

namespace ExpeditionEvents
{
    /** 目录可为空。非空时稳定身份唯一且只能引用已注册的规则。 */
    TEST_25D_API bool ValidateCatalog(TConstArrayView<FExpeditionEventReward> Catalog);
} // namespace ExpeditionEvents
