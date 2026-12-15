// 调用链：权威精英房结算 → 个人元素球收据 → 安全房改装 → 安全点保存值并在新一局实例中重建配方。
#pragma once

#include "CoreMinimal.h"
#include "ExpeditionRuneState.generated.h"

/** 仅记录玩家选择。旧安全点未写入元素时沿用火球原有伤害。 */
UENUM(BlueprintType)
enum class EExpeditionBoltElement : uint8
{
    Original,
    Water,
    Ice
};

/** 房间回执使用楼层和逻辑房号，跨地图重建时依然去重。仅持久化值，不保存 ASC、图节点或 Actor。 */
USTRUCT()
struct TEST_25D_API FExpeditionRuneState
{
    GENERATED_BODY()

    UPROPERTY()
    TArray<FName> ClaimedEliteRooms;
    /** 出发时与库存代次一同冻结；新获球优先使用，带入消耗另记以供失败结算。 */
    UPROPERTY()
    int32 BroughtOrbs = 0;
    UPROPERTY()
    int32 SpentBroughtOrbs = 0;

    UPROPERTY()
    int32 SpentOrbs = 0;

    UPROPERTY()
    bool bChainInstalled = false;

    UPROPERTY()
    EExpeditionBoltElement BoltElement = EExpeditionBoltElement::Original;

    /** 每种武器每局限领一次。武器本体走联合背包快照，回放收据不能再造实例。 */
    UPROPERTY()
    bool bSwordShieldClaimed = false;
    UPROPERTY()
    bool bHammerClaimed = false;

    /** 已花费来源固定在付款时。后续捡到的球不能抵消此前花掉的带入球。 */
    void SpendOne();

    bool HasBoltRecipe() const
    {
        return bChainInstalled || BoltElement != EExpeditionBoltElement::Original;
    }

    /** 每间已结算精英房奖励一枚。拆除只改变安装状态，花费的球不返还。 */
    int32 AvailableOrbs() const
    {
        return BroughtOrbs + ClaimedEliteRooms.Num() - SpentOrbs;
    }

    int32 ProtectedOrbs() const
    {
        return BroughtOrbs - SpentBroughtOrbs;
    }
    static constexpr int32 MaxBalance = 1000000000;

    /** 恢复前拒绝重复奖励、超支和未付费的改装。 */
    bool IsValidForSave() const;
};
