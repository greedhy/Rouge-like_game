// 个人整备或居民商品 → 目录与解锁校验 → 在临时角色档中移动/发放 → 外层库存事务一次落盘。
#include "Game/CampSupplyRules.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/CampWorkshop.h"
#include "Backpack/ItemDefinition.h"
#include "Equipment/EquipmentGenerator.h"
#include "Roguelike/ExpeditionRuneState.h"

namespace
{
    // 物品与工房共用已发布的背包目录，只有定义 ID 进入存档。
    FPrimaryAssetId SupplyId(FName Name)
    {
        return FPrimaryAssetId(FPrimaryAssetType(TEXT("BackpackItem")), Name);
    }

    // 调用者在同一游戏线程内完成查询与提交，不在库存或 UI 中持有目录裸指针。
    const UBackpackItemDefinitions* SupplyCatalog()
    {
        return LoadObject<UBackpackItemDefinitions>(
            nullptr, TEXT("/Game/BluePrints/DA/DA_BackpackItemDefinitions.DA_BackpackItemDefinitions"));
    }

    // 规则失败统一留下可展示原因；上层不会对拒绝的候选调用 Commit。
    bool RefuseSupply(FText& Error, const TCHAR* Reason)
    {
        Error = FText::FromString(Reason);
        return false;
    }

    // 装备保留稀有度名称，目录暂缺时仍展示原定义，避免误以为旧物品被删除。
    FString SupplyName(const UBackpackItemDefinitions& Catalog, const FPrimaryAssetId& Id,
                       const FEquipmentRollData& Roll)
    {
        const auto* Def = Catalog.FindDefinition(Id);
        if (!Def)
        {
            return Id.ToString();
        }
        if (Id == SupplyId(TEXT("HealthPotion")))
        {
            return TEXT("生命药水");
        }
        if (Id == SupplyId(TEXT("ManaPotion")))
        {
            return TEXT("法力药水");
        }
        return FEquipmentGenerator::MakeDisplayName(Def->DisplayName, Roll).ToString();
    }

    // 仅普通可堆叠物品允许合并。装备和随机词条物品始终按独立实例移动。
    int32 StackLimit(const FBackpackItemDefEntry& Def)
    {
        return Def.bStackable && !Def.bEquippable && !Def.bRandomizedEquipment ? Def.MaxStack : 1;
    }

    // 背包保留固定格号，仓库紧凑排列。先填原堆；若部分合并后仍放不下，整个候选作废。
    bool PlaceSupply(TArray<FBackpackSnapshotSlot>& Slots, bool bVault, FBackpackSnapshotSlot Item,
                     const FBackpackItemDefEntry& Def, FText& Error)
    {
        const int32 Limit = StackLimit(Def);
        if (Limit < 1 || Item.Quantity < 1 || Item.Quantity > Limit ||
            !FEquipmentGenerator::ValidateForDefinition(&Def, Item.RollData))
        {
            return RefuseSupply(Error, TEXT("物品数量或词条与目录不符。"));
        }
        if (Limit > 1)
        {
            for (auto& Slot : Slots)
            {
                if (Slot.ItemDefinitionId != Item.ItemDefinitionId || Slot.Quantity >= Limit ||
                    !FEquipmentGenerator::ValidateForDefinition(&Def, Slot.RollData))
                {
                    continue;
                }
                const int32 Accepted = FMath::Min(Limit - Slot.Quantity, Item.Quantity);
                Slot.Quantity += Accepted;
                Item.Quantity -= Accepted;
                if (!Item.Quantity)
                {
                    return true;
                }
            }
        }
        if (bVault && Slots.Num() < CampSupplies::VaultCapacity)
        {
            Slots.Add(MoveTemp(Item));
            return true;
        }
        if (!bVault)
        {
            if (auto* Empty = Slots.FindByPredicate(
                    [](const auto& Slot)
                    {
                        return Slot.IsEmpty();
                    }))
            {
                *Empty = MoveTemp(Item);
                return true;
            }
        }
        return RefuseSupply(Error, bVault ? TEXT("个人仓库空间不足。") : TEXT("随身背包空间不足。"));
    }

    // 每条交易只执行一次。材料和图样共用锻造师对普通随机装备的准入条件。
    struct FResidentProduct
    {
        FName Id;
        FName Resident;
        int32 Cost;
        const TCHAR* Missing;
    };

    // 顺序即营地的两行货架；稳定 ID 用于确认，不能由客户端指定任意定义或数量。
    TConstArrayView<FResidentProduct> ResidentProducts()
    {
        static const FResidentProduct Products[] = {
            {TEXT("ForgeKit"), TEXT("Smith"), 2, TEXT("先在休整房救回锻造师。")},
            {TEXT("ClassPattern"), TEXT("Smith"), 3, TEXT("先在休整房救回锻造师。")},
            {TEXT("BranchChart"), TEXT("Cartographer"), 3, TEXT("先在普通战斗房救回绘图师。")},
            {TEXT("TutorKit"), TEXT("RuneTutor"), 3, TEXT("先在休整房救回符文导师。")}};
        return MakeArrayView(Products);
    }

    // 两件样品不能共用实例。预览只检查定义和容量，不抽取随机词条。
    TConstArrayView<FName> SampleNames()
    {
        static const FName Names[] = {TEXT("NoviceIronBoots"), TEXT("NoviceJadeRing")};
        return MakeArrayView(Names);
    }

    // 按职业固定随球发放的补给，实际数量和堆叠仍受背包目录约束。
    FPrimaryAssetId TutorPotion(EPlayerProfession Profession)
    {
        return SupplyId(Profession == EPlayerProfession::Mage ? TEXT("ManaPotion") : TEXT("HealthPotion"));
    }

    // 预览和确认走同一份条件判定。已学习的工房图样不能再通过印记重复购买。
    FCampSupplyOffer Quote(const FResidentProduct& Product, const ULoadScreenSaveGame& Profile,
                           const UExpeditionCampSave* Camp, const UBackpackItemDefinitions& Catalog)
    {
        FCampSupplyOffer Offer;
        Offer.Id = Product.Id;
        Offer.Cost = Product.Cost;
        const bool bMage = Profile.Profession == EPlayerProfession::Mage;
        if (Product.Id == TEXT("ForgeKit"))
        {
            Offer.Label = TEXT("锻造样品 × 2");
            Offer.Preview = TEXT("铁卫长靴和翡翠戒指各一件，存入个人仓库。取回后可在工房重铸。");
            if (Profile.CampVault.Num() + SampleNames().Num() > CampSupplies::VaultCapacity)
            {
                Offer.LockedReason = TEXT("个人仓库至少需要两个空格。");
            }
            for (FName Name : SampleNames())
            {
                if (!CampWorkshop::IsForgeDefinition(Catalog.FindDefinition(SupplyId(Name))))
                {
                    Offer.LockedReason = TEXT("锻造样品暂不可用。");
                }
            }
        }
        else if (Product.Id == TEXT("ClassPattern"))
        {
            const auto Pattern = CampSupplyRules::ClassPattern(Profile.Profession);
            const auto* Def = Catalog.FindDefinition(Pattern);
            Offer.Label = bMage ? TEXT("学者法袍图样") : TEXT("铁卫锁甲图样");
            Offer.Preview = TEXT("永久登记本职业的胸甲图样。带两件普通随机装备到锻造师处制作。");
            if (!CampWorkshop::IsForgeDefinition(Def))
            {
                Offer.LockedReason = TEXT("职业图样暂不可用。");
            }
            else if (Profile.QuestAccount.ForgePattern.IsValid() || (Camp && Camp->SmithPatterns.Contains(Pattern)))
            {
                Offer.LockedReason = TEXT("已经学会此图样，请直接前往工房。");
            }
        }
        else if (Product.Id == TEXT("BranchChart"))
        {
            Offer.Label = TEXT("支路勘测图");
            Offer.Preview = TEXT("永久解锁绘图师的支路图。单人或作为房主可选，保留原勘测图。");
            if (Profile.QuestAccount.bBranchChart)
            {
                Offer.LockedReason = TEXT("已解锁，请前往绘图师处出征。");
            }
            else if (Camp && Camp->CartographerLayoutSeed == CampSupplies::BranchSeed)
            {
                // 客人可能在房主的支路图里救出绘图师，原图已经覆盖相同的路线。
                Offer.LockedReason = TEXT("你的原勘测图已包含这条支路，直接找绘图师即可出征。");
            }
        }
        else if (Product.Id == TEXT("TutorKit"))
        {
            Offer.Label = bMage ? TEXT("导师补给 · 法力") : TEXT("导师补给 · 生命");
            Offer.Preview = bMage ? TEXT("下次出征自动带入 1 个元素球。另有 2 瓶法力药水存入仓库。")
                                  : TEXT("下次出征自动带入 1 个元素球。另有 2 瓶生命药水存入仓库。");
            const auto* Def = Catalog.FindDefinition(TutorPotion(Profile.Profession));
            if (!Def || StackLimit(*Def) < 2 || !Def->bUsable)
            {
                Offer.LockedReason = TEXT("职业药水暂不可用。");
            }
            else if (Profile.ElementOrbs >= FExpeditionRuneState::MaxBalance)
            {
                Offer.LockedReason = TEXT("元素球已达上限。");
            }
            else if (Profile.CampVault.Num() == CampSupplies::VaultCapacity)
            {
                int32 Need = 2;
                for (const auto& Slot : Profile.CampVault)
                {
                    if (Slot.ItemDefinitionId == Def->ItemDefinitionId)
                    {
                        Need -= FMath::Max(0, StackLimit(*Def) - Slot.Quantity);
                        if (Need <= 0)
                        {
                            break;
                        }
                    }
                }
                if (Need > 0)
                {
                    Offer.LockedReason = TEXT("个人仓库放不下两瓶药水。");
                }
            }
        }
        if (!ExpeditionCamp::HasResident(Camp, Product.Resident))
        {
            Offer.LockedReason = Product.Missing;
        }
        else if (Profile.Profession != EPlayerProfession::Mage && Profile.Profession != EPlayerProfession::Stander)
        {
            Offer.LockedReason = TEXT("当前职业没有对应的居民商品。");
        }
        else if (Offer.LockedReason.IsEmpty() && Profile.QuestAccount.Marks < Offer.Cost)
        {
            Offer.LockedReason = TEXT("印记不足，请完成委托并成功撤离。");
        }
        return Offer;
    }
} // namespace

// 图样身份存入角色档，与救援档中的免费学习图样在读取工房时合并。
FPrimaryAssetId CampSupplyRules::ClassPattern(EPlayerProfession Profession)
{
    if (Profession == EPlayerProfession::Mage)
    {
        return SupplyId(TEXT("NoviceScholarRobe"));
    }
    return Profession == EPlayerProfession::Stander ? SupplyId(TEXT("NoviceIronMail")) : FPrimaryAssetId();
}

// 展示实际随身与留存内容；装备只能查看，仍须通过权威装备组件卸下。
bool CampSupplyRules::Describe(const ULoadScreenSaveGame& Profile, const UExpeditionCampSave* Residents,
                               FCampSuppliesView& View, FText& Error)
{
    const auto* Catalog = SupplyCatalog();
    if (!Catalog)
    {
        return RefuseSupply(Error, TEXT("无法读取整备物品目录。"));
    }
    View.Character = Profile.CharacterId;
    View.Generation = Profile.InventoryGeneration;
    View.Marks = Profile.QuestAccount.Marks;
    View.Orbs = Profile.ElementOrbs;
    View.BagCapacity = Profile.Inventory.Capacity;
    View.VaultCapacity = CampSupplies::VaultCapacity;
    const auto Append = [&](const auto& Slots, TArray<FCampSupplyItem>& Items)
    {
        for (const auto& Slot : Slots)
        {
            if (!Slot.IsEmpty())
            {
                Items.Add(
                    {Slot.ItemInstanceId, SupplyName(*Catalog, Slot.ItemDefinitionId, Slot.RollData), Slot.Quantity});
            }
        }
    };
    Append(Profile.Inventory.Slots, View.Bag);
    Append(Profile.CampVault, View.Vault);
    View.BagFree = View.BagCapacity - View.Bag.Num();
    View.VaultFree = View.VaultCapacity - View.Vault.Num();
    TArray<FString> Names;
    for (const auto& Equipped : Profile.Inventory.Equipment)
    {
        Names.Add(SupplyName(*Catalog, Equipped.ItemDefinitionId, Equipped.RollData));
    }
    View.Equipped = Names.IsEmpty() ? TEXT("无") : FString::Join(Names, TEXT(" · "));
    for (const auto& Product : ResidentProducts())
    {
        View.Offers.Add(Quote(Product, Profile, Residents, *Catalog));
    }
    return true;
}

// 源实例只在全部放入后扣减。整组沿用 GUID，分堆新建 GUID，合堆保留目标堆的 GUID。
bool CampSupplyRules::Transfer(ULoadScreenSaveGame& Profile, bool bFromVault, FGuid Instance, int32 Quantity,
                               FText& Error)
{
    auto& Bag = Profile.Inventory;
    auto& Source = bFromVault ? Profile.CampVault : Bag.Slots;
    auto& Target = bFromVault ? Bag.Slots : Profile.CampVault;
    const int32 Index = Source.IndexOfByPredicate(
        [Instance](const auto& Slot)
        {
            return Slot.ItemInstanceId == Instance;
        });
    if (!Instance.IsValid() || !Source.IsValidIndex(Index) || Quantity < 1 || Quantity > Source[Index].Quantity ||
        Bag.Revision == MAX_int32)
    {
        return RefuseSupply(Error, TEXT("数量或物品已变，请重新查看整备清单。"));
    }
    auto& Original = Source[Index];
    const auto* Catalog = SupplyCatalog();
    const auto* Def = Catalog ? Catalog->FindDefinition(Original.ItemDefinitionId) : nullptr;
    if (!Def || Original.Quantity > StackLimit(*Def))
    {
        return RefuseSupply(Error, TEXT("无法核对原物品，已保留在原位。"));
    }
    auto Item = Original;
    if (Quantity < Original.Quantity)
    {
        Item.ItemInstanceId = FGuid::NewGuid();
        Item.Quantity = Quantity;
    }
    if (!PlaceSupply(Target, !bFromVault, MoveTemp(Item), *Def, Error))
    {
        return false;
    }
    Original.Quantity -= Quantity;
    if (!Original.Quantity)
    {
        if (bFromVault)
        {
            Source.RemoveAt(Index);
        }
        else
        {
            Original.Clear();
        }
    }
    ++Bag.Revision;
    return true;
}

// 角色档是独立加载的候选副本。两件样品、药水和元素球必须整笔交付，不支持部分购买。
bool CampSupplyRules::Purchase(ULoadScreenSaveGame& Profile, const UExpeditionCampSave* Residents,
                               const FCampSupplyOffer& Preview, FText& Error)
{
    const auto* Catalog = SupplyCatalog();
    const auto* Product = ResidentProducts().FindByPredicate(
        [&](const auto& Row)
        {
            return Row.Id == Preview.Id;
        });
    if (!Catalog || !Product)
    {
        return RefuseSupply(Error, TEXT("未知商品，请重新选择。"));
    }
    const auto Current = Quote(*Product, Profile, Residents, *Catalog);
    if (!Current.LockedReason.IsEmpty())
    {
        Error = FText::FromString(Current.LockedReason);
        return false;
    }
    if (Current.Cost != Preview.Cost || Current.Label != Preview.Label || !Preview.LockedReason.IsEmpty())
    {
        return RefuseSupply(Error, TEXT("商品条件已变化，请重新预览。"));
    }
    if (Current.Id == TEXT("ForgeKit"))
    {
        for (FName Name : SampleNames())
        {
            FBackpackSnapshotSlot Sample;
            Sample.ItemDefinitionId = SupplyId(Name);
            Sample.ItemInstanceId = FGuid::NewGuid();
            Sample.Quantity = 1;
            const auto* Def = Catalog->FindDefinition(Sample.ItemDefinitionId);
            FString Diagnostic;
            if (!Def ||
                !FEquipmentGenerator::Generate(*Catalog, *Def, 1, GetTypeHash(Sample.ItemInstanceId), Sample.RollData,
                                               Diagnostic) ||
                !PlaceSupply(Profile.CampVault, true, MoveTemp(Sample), *Def, Error))
            {
                return RefuseSupply(Error, TEXT("样品生成失败，未扣除印记。"));
            }
        }
    }
    else if (Current.Id == TEXT("ClassPattern"))
    {
        Profile.QuestAccount.ForgePattern = ClassPattern(Profile.Profession);
    }
    else if (Current.Id == TEXT("BranchChart"))
    {
        Profile.QuestAccount.bBranchChart = true;
    }
    else if (Current.Id == TEXT("TutorKit"))
    {
        FBackpackSnapshotSlot Potion;
        Potion.ItemDefinitionId = TutorPotion(Profile.Profession);
        Potion.ItemInstanceId = FGuid::NewGuid();
        Potion.Quantity = 2;
        const auto* Def = Catalog->FindDefinition(Potion.ItemDefinitionId);
        if (!Def || !PlaceSupply(Profile.CampVault, true, MoveTemp(Potion), *Def, Error))
        {
            return false;
        }
        ++Profile.ElementOrbs;
    }
    else
    {
        return RefuseSupply(Error, TEXT("该商品尚未开放。"));
    }
    Profile.QuestAccount.Marks -= Current.Cost;
    return true;
}
