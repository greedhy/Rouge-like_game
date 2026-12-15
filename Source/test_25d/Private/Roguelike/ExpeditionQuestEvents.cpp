// 冻结目录 → 事件目标校验 → 同房清场或个人交付 → 安全点与个人奖励凭证。
#include "Roguelike/ExpeditionQuestEvents.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunTypes.h"

namespace
{
    using ERole = EDungeonRoomRole;

    // 每个已发布版本固定目标类型和数量，不能让本机配置重新解释旧回执。
    struct FEventObjective
    {
        FName Id;
        ERole Role;
        int32 Count;
        const TCHAR* Name;
        const TCHAR* Action;
    };

    // 三种事件共享接取、有效性校验、存档和结算，新增事件不能复用既有身份。
    const FEventObjective* Objective(FName Id)
    {
        static const FEventObjective Rules[] = {
            {TEXT("LostManifest"), ERole::Treasure, 1, TEXT("遗失的货单"), TEXT("领完宝箱")},
            {TEXT("GuardChallenge"), ERole::Elite, 1, TEXT("护卫的挑战"), TEXT("清理精英")},
            {TEXT("BrokenPassage"), ERole::Combat, 2, TEXT("失守的通道"), TEXT("依次清场")}};
        return MakeArrayView(Rules).FindByPredicate(
            [Id](const FEventObjective& Rule)
            {
                return Rule.Id == Id;
            });
    }

    // 只在正在检查的那一层按稳定房名查找，不跨地图持有指针。
    const FDungeonRoomProgress* FindEventRoom(TConstArrayView<FDungeonRoomProgress> Rooms, FName Id)
    {
        return Rooms.FindByPredicate(
            [Id](const FDungeonRoomProgress& Room)
            {
                return Room.RoomId == Id;
            });
    }
} // namespace

// 默认值专供未参加支线和旧存档，半空的奖励不能作为空凭证导入。
bool FExpeditionEventReward::IsEmpty() const
{
    return Id.IsNone() && Version == 0 && Marks == 0;
}

// 禁止未知版本、负数和越界面值。日后改价不影响已冻结的决定。
bool FExpeditionEventReward::IsValid() const
{
    return IsEmpty() || (Version == 1 && Objective(Id) && Marks >= 1 && Marks <= 5);
}

// 面板提供三个有序槽位，拒绝重复身份，避免同一目标以不同价格重复发布。
bool ExpeditionEvents::ValidateCatalog(TConstArrayView<FExpeditionEventReward> Catalog)
{
    if (Catalog.Num() > 3)
    {
        return false;
    }
    TSet<FName> Used;
    for (const auto& Row : Catalog)
    {
        if (Row.IsEmpty() || !Row.IsValid() || Used.Contains(Row.Id))
        {
            return false;
        }
        Used.Add(Row.Id);
    }
    return true;
}

// 每份目标列表必须与已登记的动作一致。空目标、同一普通房重复两次均无效。
bool FExpeditionEventOffer::IsValid() const
{
    const FEventObjective* Rule = Objective(Reward.Id);
    return Rule && Reward.IsValid() && Targets.Num() == Rule->Count && !Targets.Contains(NAME_None) &&
           (Targets.Num() == 1 || Targets[0] != Targets[1]);
}

// 宝箱房在进入时已经属于安全房，必须核对个人剩余量。战斗房按全队的清场状态判断。
bool FExpeditionEventOffer::IsAvailable(TConstArrayView<FDungeonRoomProgress> Rooms, int32 ChestRemaining) const
{
    if (!IsValid())
    {
        return false;
    }
    const auto Role = Objective(Reward.Id)->Role;
    for (const FName Id : Targets)
    {
        const auto* Room = FindEventRoom(Rooms, Id);
        if (!Room || Room->Role != Role ||
            (Role == ERole::Treasure
                 ? ChestRemaining <= 0
                 : Room->Phase == EDungeonRoomPhase::Cleared || Room->Phase == EDungeonRoomPhase::Failed))
        {
            return false;
        }
    }
    return true;
}

// 在确认之前让玩家看见具体动作、房号与印记，拒绝显示未知规则。
FString FExpeditionEventOffer::Caption() const
{
    if (!IsValid())
    {
        return {};
    }
    const auto& Rule = *Objective(Reward.Id);
    FString Target = Targets[0].ToString();
    if (Targets.Num() > 1)
    {
        Target += TEXT("→") + Targets[1].ToString();
    }
    return FString::Printf(TEXT("%s · +%d 印记\n%s %s"), Rule.Name, Reward.Marks, Rule.Action, *Target);
}

// 只有导演已经判定失效才调用。个人领取与团队战斗用不同文案，避免误导另一名玩家。
FString FExpeditionEventOffer::UnavailableCaption() const
{
    if (!IsValid())
    {
        return {};
    }
    const auto& Rule = *Objective(Reward.Id);
    const TCHAR* Reason = Rule.Role == ERole::Treasure ? TEXT("本人已领完宝箱") : TEXT("目标战斗已结束");
    return FString::Printf(TEXT("%s已撤下 · %s"), Rule.Name, Reason);
}

// 位置和玩家身份已由导演核实，再检查原始下标、房间和个人状态。接取后不允许切换。
bool FExpeditionEventProgress::Accept(int32 CurrentFloor, const FExpeditionFloorEvent& Plan, int32 Index,
                                      TConstArrayView<FDungeonRoomProgress> Rooms, int32 ChestRemaining)
{
    const auto* Board = FindEventRoom(Rooms, Plan.RoomId);
    if (Floor != 0 || CurrentFloor < 1 || CurrentFloor > 2 || !Board || Board->Role != ERole::Event ||
        !Board->bVisited || Board->Phase != EDungeonRoomPhase::Cleared || !Plan.Offers.IsValidIndex(Index) ||
        !Plan.Offers[Index].IsAvailable(Rooms, ChestRemaining))
    {
        return false;
    }
    Floor = CurrentFloor;
    Source = Plan.RoomId;
    Contract = Plan.Offers[Index];
    return true;
}

// 只接收本层已结算的事件。已记账的目标重放无效，房外错过不可逆的清场不能日后再补。
void FExpeditionEventProgress::Record(int32 CurrentFloor, FName Room, ERole Role, bool bParticipant)
{
    if (NextTarget(CurrentFloor).IsNone() || Objective(Contract.Reward.Id)->Role != Role)
    {
        return;
    }
    const int32 Step = Contract.Targets.IndexOfByKey(Room);
    if (Step < Completed)
    {
        return;
    }
    if (Step != Completed || !bParticipant)
    {
        bMissed = true;
        return;
    }
    ++Completed;
}

// 只在旧层清场和交付证明都验证通过后调用。在换层副本上结转，不修改原安全点。
void FExpeditionEventProgress::FinalizeFloor(int32 DepartingFloor)
{
    if (Floor > 0 && Floor == DepartingFloor)
    {
        PreviousFloorReward = Reward();
        bMissed = PreviousFloorReward.IsEmpty();
    }
}

// 确认接取、未过期且尚有剩余目标时才导航。
FName FExpeditionEventProgress::NextTarget(int32 CurrentFloor) const
{
    if (Floor != CurrentFloor || bMissed || !Contract.IsValid() || !Contract.Targets.IsValidIndex(Completed))
    {
        return NAME_None;
    }
    return Contract.Targets[Completed];
}

// HUD 只看到本人当前目标，宝箱分批交付时同时显示还剩多少物品。
FString FExpeditionEventProgress::Describe(int32 CurrentFloor, int32 ChestRemaining) const
{
    if (!Contract.IsValid())
    {
        return {};
    }
    const auto& Rule = *Objective(Contract.Reward.Id);
    if (!Reward().IsEmpty())
    {
        return FString::Printf(TEXT("%s · 已完成，撤离 +%d 印记"), Rule.Name, Contract.Reward.Marks);
    }
    const FName Target = NextTarget(CurrentFloor);
    if (Target.IsNone())
    {
        return FString::Printf(TEXT("%s · 已错过，本局不再发放"), Rule.Name);
    }
    FString Action =
        FString::Printf(TEXT("%s · %d/%d · %s %s"), Rule.Name, Completed, Rule.Count, Rule.Action, *Target.ToString());
    if (Rule.Role == ERole::Treasure && ChestRemaining > 0)
    {
        Action += FString::Printf(TEXT("（待领 %d 件）"), ChestRemaining);
    }
    return Action;
}

// 重开同层时将接取的报价与布局以及个人开箱记录同时核对。换层不再使用新图核对旧房号。
bool FExpeditionEventProgress::MatchesCheckpoint(int32 SavedFloor, const FExpeditionFloorEvent& Plan,
                                                 TConstArrayView<FDungeonRoomProgress> Rooms,
                                                 const FDungeonEconomyAccount& Economy) const
{
    if (Floor == 0)
    {
        return Source.IsNone() && Contract.Reward.IsEmpty() && Contract.Targets.IsEmpty() && !Completed && !bMissed &&
               PreviousFloorReward.IsEmpty();
    }
    if (Floor < 1 || Floor > SavedFloor || SavedFloor > 2 || Source.IsNone() || !Contract.IsValid() ||
        Contract.Targets.Contains(Source) || Completed < 0 || Completed > Contract.Targets.Num() ||
        (bMissed && Completed == Contract.Targets.Num()))
    {
        return false;
    }
    if (Floor < SavedFloor)
    {
        // 新层可复用同名房号，不能拿新层的进度为旧任务补发印记。
        return (bMissed || Completed == Contract.Targets.Num()) && PreviousFloorReward == Reward();
    }
    const auto* Board = FindEventRoom(Rooms, Source);
    if (!PreviousFloorReward.IsEmpty() || Source != Plan.RoomId || !Plan.Offers.Contains(Contract) || !Board ||
        Board->Role != ERole::Event || !Board->bVisited || Board->Phase != EDungeonRoomPhase::Cleared)
    {
        return false;
    }
    const auto Role = Objective(Contract.Reward.Id)->Role;
    bool bSkippedClear = false;
    for (int32 Step = 0; Step < Contract.Targets.Num(); ++Step)
    {
        const auto* Room = FindEventRoom(Rooms, Contract.Targets[Step]);
        if (!Room || Room->Role != Role)
        {
            return false;
        }
        const bool bCleared = Room->Phase == EDungeonRoomPhase::Cleared;
        if (Role == ERole::Treasure)
        {
            const auto* Receipt = Economy.Chests.Find(Room->RoomId);
            const bool bClaimed = Receipt && Receipt->Quantity > 0 && Receipt->Remaining == 0;
            return !bMissed && bClaimed == (Completed == 1) && (!bClaimed || bCleared);
        }
        if (Step < Completed && !bCleared)
        {
            return false;
        }
        bSkippedClear |= Step >= Completed && bCleared;
    }
    return bSkippedClear == bMissed;
}

// 只有完整的目标序列生成独立凭证。最终是否发放仍由远征结局控制。
FExpeditionEventReward FExpeditionEventProgress::Reward() const
{
    if (Floor > 0 && !bMissed && Contract.IsValid() && Completed == Contract.Targets.Num())
    {
        return Contract.Reward;
    }
    return {};
}
