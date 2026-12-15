// 终局工作清单和带入物保护投影 → 按物品种类统计 → 在营地记录中列出保留、带出与遗失。
#include "Roguelike/ExpeditionDebrief.h"
#include "Backpack/ItemDefinition.h"

namespace
{
    /** 装备中的实例也计入总数，换武器或整理背包不产生虚假的收益。 */
    TMap<FPrimaryAssetId, int32> Totals(const FBackpackSnapshot& Snapshot)
    {
        TMap<FPrimaryAssetId, int32> Result;
        for (const auto& Slot : Snapshot.Slots)
        {
            if (!Slot.IsEmpty())
            {
                auto& Amount = Result.FindOrAdd(Slot.ItemDefinitionId);
                Amount = static_cast<int32>(FMath::Min<int64>(MAX_int32, int64(Amount) + Slot.Quantity));
            }
        }
        for (const auto& Slot : Snapshot.Equipment)
        {
            if (Slot.ItemDefinitionId.IsValid())
            {
                auto& Amount = Result.FindOrAdd(Slot.ItemDefinitionId);
                Amount += Amount < MAX_int32 ? 1 : 0;
            }
        }
        return Result;
    }
} // namespace

// 按带入、实际持有、保护投影与终局清单计算各类数量，显示名随战报保存。
FExpeditionDebrief FExpeditionDebrief::Build(int32 FloorNumber, FName RoomId, bool bFinal,
                                             const FBackpackSnapshot& Baseline, const FBackpackSnapshot& Working,
                                             const FBackpackSnapshot& Returned, const FBackpackSnapshot& Protected,
                                             const UBackpackItemDefinitions* Catalog)
{
    FExpeditionDebrief Report;
    Report.Floor = FloorNumber;
    Report.Room = RoomId;
    Report.bFinalGuardian = bFinal;
    const auto Initial = Totals(Baseline);
    const auto Carried = Totals(Working);
    const auto Result = Totals(Returned);
    const auto Kept = Totals(Protected);
    TSet<FPrimaryAssetId> ItemsToDescribe;
    for (const auto& Map : {&Initial, &Carried, &Result})
    {
        for (const auto& Entry : *Map)
        {
            ItemsToDescribe.Add(Entry.Key);
        }
    }
    for (const auto& Id : ItemsToDescribe)
    {
        auto& Line = Report.Items.AddDefaulted_GetRef();
        Line.Item = Id;
        if (const auto* Definition = Catalog ? Catalog->FindDefinition(Id) : nullptr)
        {
            Line.Label = Definition->DisplayName.ToString();
        }
        Line.Retained = FMath::Min(Kept.FindRef(Id), Result.FindRef(Id));
        Line.Gained = FMath::Max(0, Result.FindRef(Id) - Line.Retained);
        Line.Lost = FMath::Max(0, Carried.FindRef(Id) - Result.FindRef(Id));
        Line.Spent = FMath::Max(0, Initial.FindRef(Id) - Kept.FindRef(Id));
    }
    Report.Items.Sort(
        [](const FExpeditionDebriefLine& A, const FExpeditionDebriefLine& B)
        {
            return A.Item.ToString() < B.Item.ToString();
        });
    return Report;
}

// 给营地或出口的玩家展示物品中文名与本次变动数量。
FString FExpeditionDebrief::Describe() const
{
    if (Floor <= 0)
    {
        return {};
    }
    FString Text = FString::Printf(TEXT("第 %d 层 · %s%s"), Floor, *Room.ToString(),
                                   bFinalGuardian ? TEXT(" · 已击败终局守卫并撤离")
                                   : bDefeated    ? TEXT(" · 全队战败")
                                                  : TEXT(""));
    if (QuestMarks > 0)
    {
        Text += FString::Printf(TEXT("\n本局委托 · %d 枚印记，个人结算后可在营地兑换。"), QuestMarks);
    }
    if (!LastDown.IsEmpty())
    {
        Text += TEXT("\n最近一次倒地 · ") + LastDown;
    }
    if (Items.IsEmpty())
    {
        return Text + TEXT("\n本次没有携带物品。");
    }
    for (const auto& Line : Items)
    {
        Text += TEXT("\n") + (Line.Label.IsEmpty() ? Line.Item.PrimaryAssetName.ToString() : Line.Label);
        const auto Add = [&](const TCHAR* Action, int32 Count)
        {
            if (Count > 0)
            {
                Text += FString::Printf(TEXT(" · %s %d"), Action, Count);
            }
        };
        Add(TEXT("保留"), Line.Retained);
        Add(TEXT("带出"), Line.Gained);
        Add(TEXT("遗失"), Line.Lost);
        Add(TEXT("已用"), Line.Spent);
    }
    return Text;
}
