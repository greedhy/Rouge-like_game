// 调用链：清场或已确认击杀 → Lua 规则与原生效果 → 所属客户端收到刻印快照。
#pragma once

#include "Components/ActorComponent.h"
#include "Roguelike/DungeonAugmentTypes.h"
#include "DungeonAugmentComponent.generated.h"

class UAbilityRuntimeRecipeComponent;
class UDungeonRunEconomy;

UENUM()
enum class EDungeonAugmentEvent : uint8
{
    RoomClear,
    NormalKill,
    EliteKill,
    OnChoose,
};

UENUM()
enum class EDungeonAugmentAction : uint8
{
    Coins,
    HealPercent,
    ManaPercent,
    FireAfterglow,
    CommissionCoins,
};

/** 服务器冻结的卡定义。客户端只需要可见卡片和选择身份。 */
USTRUCT()
struct FDungeonAugmentRule
{
    GENERATED_BODY()
    UPROPERTY()
    FDungeonAugmentCard Card;
    UPROPERTY()
    EDungeonAugmentEvent Trigger = EDungeonAugmentEvent::RoomClear;
    UPROPERTY()
    EDungeonAugmentAction Action = EDungeonAugmentAction::Coins;
    UPROPERTY()
    int32 Every = 1;
    UPROPERTY()
    int32 Amount = 0;
    UPROPERTY()
    int32 KillsAtChoice = 0;
    UPROPERTY()
    int32 RoomGoal = 0;
    UPROPERTY()
    int32 CompletedAmount = 0;
    UPROPERTY()
    bool bWarmEcho = false;
};

UCLASS()
class UDungeonAugmentComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UDungeonAugmentComponent();
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

    /** 局 ID 变化时清空上一局状态。无效 ID 表示结束或旅行。 */
    void ObserveRun(FGuid RunId);
    /** 每个合格房间结算一次。返回和原金币一起提交的奖金。 */
    int32 HandleRoomClear(FGuid RunId, FName Room, int32 ClearedRooms);
    /** 校验被冻结的候选后领取。调用者已校验控制器所处阶段。 */
    bool TryChoose(FGuid RunId, int32 Serial, FName CardId);
    /** 生成完整替代候选后才扣费并换发。调用者已校验探索阶段。 */
    bool TryReroll(FGuid RunId, int32 Serial, UDungeonRunEconomy& Economy);
    /** 消费当前局的已确认个人击杀。 */
    void RecordKill(FName VictimRoom, bool bElite);
    /** 展示已经进入原金币事务的实际清场奖金。 */
    void ConfirmCoinBonus(int32 Coins);
    const FDungeonAugmentView& GetView() const
    {
        return View;
    }

private:
    friend struct FExpeditionCheckpointAdapter;
    // 初次读档可换房主连接编号；候选抽样仍延续旧局及原角色的种子。
    TOptional<uint32> RestoredChoiceSeed;
    void CreatePendingOffer(bool bReplaceWithoutFireAfterglow = false);
    bool BuildPendingRules(TArray<FDungeonAugmentRule>& NewRules, bool bReplaceWithoutFireAfterglow, bool bReroll);
    void PublishOffer(TArray<FDungeonAugmentRule>&& NewRules, int32 RerollCost);
    bool TryInstallFireAfterglow(FGuid RunId, int32 Serial, int32 Percent);
    void RemoveFireAfterglow();
    void UpdateCommission(FName Room);
    int32 ResolveEvent(EDungeonAugmentEvent Event);
    void MarkChanged();

    UPROPERTY(Transient, Replicated)
    FDungeonAugmentView View;

    TSet<FName> RoomReceipts;
    TSet<FName> CommissionRooms;
    TArray<FDungeonAugmentRule> PendingRules;
    TArray<FDungeonAugmentRule> OwnedRules;
    TWeakObjectPtr<UAbilityRuntimeRecipeComponent> FireAfterglowRecipes;
    FName FireAfterglowSource;
    int32 ClearedCount = 0;
    int32 PreviousFloorClears = 0;
    int32 NormalKills = 0;
    int32 EliteKills = 0;
    double NextOfferRetryAt = 0.0;
    uint64 LastWarmEchoFrame = MAX_uint64;
    bool bRetryWithoutFireAfterglow = false;
    bool bSuppressFireAfterglowForOffer = false;
    bool bResolvingEvent = false;
    bool bHasRerolled = false;
};
