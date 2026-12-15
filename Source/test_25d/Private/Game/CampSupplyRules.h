// 角色库存事务 → 本机整备规则 → 修改未提交的候选档；提交和失败回滚由外层库存事务负责。
#pragma once

#include "Game/CampSupplies.h"
#include "Game/PlayerProfession.h"

class ULoadScreenSaveGame;
class UExpeditionCampSave;

namespace CampSupplyRules
{
    /** 只有已登记的两个普通随机图样允许用印记购买。 */
    FPrimaryAssetId ClassPattern(EPlayerProfession Profession);
    /** 从同一角色档构造物品名称、空格数和四份个性化报价。 */
    bool Describe(const ULoadScreenSaveGame& Profile, const UExpeditionCampSave* Residents, FCampSuppliesView& View,
                  FText& Error);
    /** 已加锁的候选档按实例分拆和合并；失败时调用方丢弃整个候选。 */
    bool Transfer(ULoadScreenSaveGame& Profile, bool bFromVault, FGuid Instance, int32 Quantity, FText& Error);
    /** 重新计算居民、价格、物品定义与容量，仅在交付完整后扣除印记。 */
    bool Purchase(ULoadScreenSaveGame& Profile, const UExpeditionCampSave* Residents, const FCampSupplyOffer& Preview,
                  FText& Error);
} // namespace CampSupplyRules
