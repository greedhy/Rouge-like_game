// 营地面板 → 从本机角色槽生成整备清单 → 按角色与代次提交存取或兑换 → 下一局只带随身快照。
#pragma once

#include "CoreMinimal.h"

class UMyGameInstance;

/** 界面保留实例身份，不能靠下拉序号定位物品。 */
struct FCampSupplyItem
{
    FGuid Instance;
    FString Name;
    int32 Quantity = 0;
};

/** 价格、资格和实际交付均在确认时重算。 */
struct FCampSupplyOffer
{
    FName Id;
    FString Label;
    FString Preview;
    FString LockedReason;
    int32 Cost = 0;
};

/** 每次打开或提交后重读，远征预留期间可看不可改。 */
struct FCampSuppliesView
{
    FGuid Character;
    int64 Generation = INDEX_NONE;
    int64 Marks = 0;
    int32 Orbs = 0;
    int32 BagFree = 0;
    int32 BagCapacity = 0;
    int32 VaultFree = 0;
    int32 VaultCapacity = 0;
    FString Equipped;
    FString ReadOnlyReason;
    TArray<FCampSupplyItem> Bag;
    TArray<FCampSupplyItem> Vault;
    TArray<FCampSupplyOffer> Offers;
};

namespace CampSupplies
{
    constexpr int32 VaultCapacity = 24;
    constexpr int32 BranchSeed = 2;

    /** 读取个人仓库、随身物资与居民商品，不初始化新角色的出生背包。 */
    TEST_25D_API bool Read(const UMyGameInstance& Game, FCampSuppliesView& Out, FText& Error);
    /** 按实例在两个容器间一次移动指定数量，整批放不下时维持原档。 */
    TEST_25D_API bool Move(const UMyGameInstance& Game, const FCampSuppliesView& View, bool bFromVault, FGuid Instance,
                           int32 Quantity, FText& Error);
    /** 复查已选角色、报价、居民与容量，在同一个角色槽中提交支付及交付。 */
    TEST_25D_API bool Buy(const UMyGameInstance& Game, const FCampSuppliesView& View, FName Offer, FText& Error);
    /** 只允许已救回绘图师并获许可的本机角色选择支路图。 */
    TEST_25D_API bool HasBranchChart(const UMyGameInstance& Game);
} // namespace CampSupplies
