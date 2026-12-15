// 生成器校验几何 → 从已连通的侧路选择委托服务房 → 冻结可达目标和奖励 → 客户端复算摘要。
#include "Roguelike/ExpeditionQuestEvents.h"
#include "Roguelike/DungeonGenerationTypes.h"

namespace
{
    using EPlacementRole = EDungeonRoomRole;

    // 原图是一棵树。按真实连接建立父链，避免房间数组重新排序后把必经的已清场房列为目标。
    bool TraceEventRoutes(const FDungeonLayout& Layout, TArray<int32>& Parents)
    {
        const int32 Count = Layout.Rooms.Num();
        if (Count < 3 || Count > 64 || Layout.Connections.Num() != Count - 1 ||
            Layout.Rooms[0].Role != EPlacementRole::Entrance)
        {
            return false;
        }
        TArray<TArray<int32>> Edges;
        Edges.SetNum(Count);
        for (const auto& Edge : Layout.Connections)
        {
            if (!Edges.IsValidIndex(Edge.From) || !Edges.IsValidIndex(Edge.To) || Edge.From == Edge.To)
            {
                return false;
            }
            Edges[Edge.From].Add(Edge.To);
            Edges[Edge.To].Add(Edge.From);
        }
        Parents.Init(INDEX_NONE, Count);
        Parents[0] = 0;
        TArray<int32> Queue{0};
        for (int32 Index = 0; Index < Queue.Num(); ++Index)
        {
            const int32 From = Queue[Index];
            for (int32 Next : Edges[From])
            {
                if (Parents[Next] == INDEX_NONE)
                {
                    Parents[Next] = From;
                    Queue.Add(Next);
                }
            }
        }
        return Queue.Num() == Count;
    }

    // 进房前必经的战斗已经结束；宝箱仍可被略过，所以个人领取资格在现场重新判定。
    FExpeditionFloorEvent PlanForRoom(const FDungeonLayout& Layout, int32 EventIndex, int32 BountyIndex,
                                      TConstArrayView<int32> Parents, TConstArrayView<FExpeditionEventReward> Catalog)
    {
        TSet<int32> Required;
        for (int32 Step = EventIndex; Step > 0; Step = Parents[Step])
        {
            Required.Add(Step);
        }
        FName Chest;
        FName Elite;
        TArray<FName> Passage;
        for (int32 Index = 1; Index < Layout.Rooms.Num(); ++Index)
        {
            if (Index == EventIndex || Index == BountyIndex)
            {
                continue;
            }
            const auto& Room = Layout.Rooms[Index];
            if (Room.Role == EPlacementRole::Treasure && (Chest.IsNone() || !Required.Contains(Index)))
            {
                Chest = Room.RoomId;
            }
            if (Required.Contains(Index))
            {
                continue;
            }
            if (Room.Role == EPlacementRole::Elite)
            {
                Elite = Room.RoomId;
            }
            // 仅选择其他支路的相邻普通战斗房，不占用悬赏本身，也不拿主线房凑数。
            const int32 Parent = Parents[Index];
            const auto& Before = Layout.Rooms[Parent];
            if (Room.BranchId >= 0 && Before.BranchId == Room.BranchId && Parent != BountyIndex &&
                !Required.Contains(Parent) && Room.Role == EPlacementRole::Combat &&
                Before.Role == EPlacementRole::Combat)
            {
                Passage = {Before.RoomId, Room.RoomId};
            }
        }
        FExpeditionFloorEvent Plan;
        for (const auto& Reward : Catalog)
        {
            FExpeditionEventOffer Offer;
            Offer.Reward = Reward;
            if (Reward.Id == TEXT("LostManifest") && !Chest.IsNone())
            {
                Offer.Targets.Add(Chest);
            }
            else if (Reward.Id == TEXT("GuardChallenge") && !Elite.IsNone())
            {
                Offer.Targets.Add(Elite);
            }
            else if (Reward.Id == TEXT("BrokenPassage"))
            {
                Offer.Targets = Passage;
            }
            if (Offer.IsValid())
            {
                Plan.Offers.Add(MoveTemp(Offer));
            }
        }
        if (!Plan.Offers.IsEmpty())
        {
            Plan.RoomId = Layout.Rooms[EventIndex].RoomId;
        }
        return Plan;
    }
} // namespace

// 选择能提供更多有效委托的侧路尽头。候选相同采用布局原序，避免额外随机流影响遭遇和物资。
FExpeditionFloorEvent FExpeditionFloorEvent::Build(const FDungeonLayout& Layout, int32 BountyRoom,
                                                   TConstArrayView<FExpeditionEventReward> Catalog)
{
    FExpeditionFloorEvent Best;
    TArray<int32> Parents;
    if (Catalog.IsEmpty() || !ExpeditionEvents::ValidateCatalog(Catalog) || !TraceEventRoutes(Layout, Parents))
    {
        return Best;
    }
    const int32 BountyBranch = Layout.Rooms.IsValidIndex(BountyRoom) ? Layout.Rooms[BountyRoom].BranchId : INDEX_NONE;
    for (int32 Index = 1; Index < Layout.Rooms.Num(); ++Index)
    {
        const auto& Room = Layout.Rooms[Index];
        if (Room.MainPathIndex >= 0 || Room.BranchId < 0 || Room.BranchId == BountyBranch ||
            Room.Role != EPlacementRole::Treasure || Parents.Contains(Index))
        {
            continue;
        }
        auto Candidate = PlanForRoom(Layout, Index, BountyRoom, Parents, Catalog);
        if (Candidate.Offers.Num() > Best.Offers.Num())
        {
            Best = MoveTemp(Candidate);
        }
    }
    return Best;
}

// 规则版本、选择顺序、房间和印记都影响玩家收益；旧档没有任何事件时保持原摘要。
void FExpeditionFloorEvent::AppendDigest(FString& Canonical) const
{
    if (RoomId.IsNone() && Offers.IsEmpty())
    {
        return;
    }
    Canonical += TEXT("|events-v1=") + RoomId.ToString().ToLower();
    for (const auto& Offer : Offers)
    {
        Canonical += FString::Printf(TEXT("|rule=%s,%d,%d"), *Offer.Reward.Id.ToString().ToLower(),
                                     Offer.Reward.Version, Offer.Reward.Marks);
        for (FName Target : Offer.Targets)
        {
            Canonical += TEXT(":") + Target.ToString().ToLower();
        }
    }
}
