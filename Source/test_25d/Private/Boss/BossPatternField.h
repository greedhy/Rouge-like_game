// 调用链：动画前端或图节点 Warn → Release → 权威 Tick/EndPlay，RepNotify 只重建表现与预测碰撞。
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AbilitySystem/Unified/Nodes/AbilityEnemySpecialNodeExecutions.h"
#include "Boss/BossPatternTypes.h"
#include "Boss/BossPatternVisuals.h"
#include "BossPatternField.generated.h"

class UCapsuleComponent;
struct FBossLockedSurface
{
    TArray<FVector> Vertices;
    TArray<int32> Indices;
};

/** 服务器复制一份锁定几何，客户端按服务器时间重建，不复制受击者清单。 */
UCLASS(NotBlueprintable)
class ABossPatternField final : public AActor
{
    GENERATED_BODY()
public:
    /** 非池化短寿命实体，跟随施法者的网络相关性。 */
    ABossPatternField();
    /** 两种入口共用。校验源、投影、遮挡与房间，规划失败不产生预警。 */
    static ABossPatternField* Warn(const FAbilityNodeInput& Input, const FBossPatternTuning& Row,
                                   const FStoneGolemAttackTuning& Animation, FVector Aim, FGuid AttackId,
                                   FString& Error);
    /** 唯一从预警进入危险阶段的入口，第二次调用无效。 */
    bool Release();
    /** 已确认的脱手动作由世界管理；前摇与冲锋仍由 GA 或图持有。 */
    bool IsDetached() const;
    /** 提供只读观察，便于验证服务器与客户端几何一致。 */
    const FBossPatternState& GetPatternState() const
    {
        return State;
    }
    /** 来源失效、离开房间或超时主动回收。 */
    virtual void Tick(float DeltaSeconds) override;
    /** 清除本次建造的阻挡体、表现和位移动作。 */
    virtual void EndPlay(EEndPlayReason::Type Reason) override;
    /** 整组状态作为一个复制属性发送。 */
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Out) const override;

private:
    /** 核对游戏世界、房间、单位当前生命和 ASC 绑定。 */
    bool Current() const;
    /** 提交前规划随机落点、弹道、阻挡体或冲锋。 */
    bool Plan(FVector Aim);
    /** 同时冻结服务器表面与双端共享的轨迹。 */
    bool AddLane(FVector Point, float Yaw, float Length);
    /** 确保地形生成时没有重叠角色或既有障碍。 */
    bool Vacant(const FVector& Point) const;
    /** 准备并启动复用的冲锋动作。 */
    bool StartCharge();
    /** 每次扫掠先合并全部轨迹，再通过原怪物伤害服务结算。 */
    void Strike(float From, float To);
    /** 同一世界时钟下采样移动危险源。 */
    double ServerTime() const;
    /** 更新两端预警、投射体与石柱阻挡体，不由客户端挑选落点。 */
    UFUNCTION()
    void OnRep_State();
    /** 成功进入危险阶段后，在有效落点创建限时阻挡。 */
    void SpawnBarriers();
    UPROPERTY(ReplicatedUsing = OnRep_State)
    FBossPatternState State;
    UPROPERTY(Transient)
    TArray<TObjectPtr<UCapsuleComponent>> Barriers;
    FBossPatternTuning Settings;
    FAbilityNodeInput Attack;
    FBossPatternVisuals Visuals;
    TArray<FBossLockedSurface> Surfaces;
    TMap<TWeakObjectPtr<AActor>, float> LastHit;
    TSharedPtr<FAbilityEnemyAreaAction> Charge;
    int32 Room = INDEX_NONE;
    FGuid ContactId;
    float Previous = 0;
    bool bEnded = false;
};
