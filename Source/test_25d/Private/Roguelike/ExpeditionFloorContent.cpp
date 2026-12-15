// 调用链：地区发布配方 → 生成清单与安全点 → 导演选择波次和赏金；HUD 读取相同的房间编队。
#include "Roguelike/ExpeditionFloorContent.h"
#include "Roguelike/DungeonGenerationTypes.h"
#include "Roguelike/DungeonRunProfile.h"

bool FExpeditionFloorContent::ValidateFormations(const UDungeonRunProfile& Profile, FString& Error) const
{
    if (Version < 2 || Formations.IsEmpty())
    {
        return true;
    }
    TSet<FName> Seen;
    int32 Bounties = 0;
    for (const FExpeditionFormation& Formation : Formations)
    {
        if (Formation.Id.IsNone() || Seen.Contains(Formation.Id) || Formation.Name.IsEmpty() || Formation.Tactic.IsEmpty() ||
            Formation.BountyCoins < 0 || Formation.BountyCoins > 500 || !FMath::IsFinite(Formation.NormalHealthScale) ||
            Formation.NormalHealthScale < 1.f || Formation.NormalHealthScale > 3.f)
        {
            Error = FString::Printf(TEXT("InvalidExpeditionFormation:%s"), *Formation.Id.ToString());
            return false;
        }
        Seen.Add(Formation.Id);
        Bounties += Formation.BountyCoins > 0 ? 1 : 0;
        for (const TArray<FName>* Wave : {&Formation.Opening, &Formation.Reinforcements})
        {
            if (Wave->IsEmpty() || Wave->Num() > 16)
            {
                Error = FString::Printf(TEXT("InvalidExpeditionFormationWave:%s"), *Formation.Id.ToString());
                return false;
            }
            for (FName Id : *Wave)
            {
                if (!Profile.NormalRoster.ContainsByPredicate([Id](const FDungeonNormalEnemy& Entry)
                {
                    return Entry.Id == Id;
                }))
                {
                    Error = FString::Printf(TEXT("MissingExpeditionRosterEntry:%s/%s"), *Formation.Id.ToString(),
                                            *Id.ToString());
                    return false;
                }
            }
        }
    }
    if (Bounties != 1 || Formations.Num() <= Bounties || Formations.Num() > 16)
    {
        Error = TEXT("InvalidExpeditionBountyRoster");
        return false;
    }
    return true;
}

int32 FExpeditionFloorContent::FindBountyRoom(const FDungeonLayout& Layout) const
{
    if (Version < 2 || Formations.IsEmpty())
    {
        return INDEX_NONE;
    }
    int32 Candidate = INDEX_NONE;
    // 支路末端可能全是宝箱；至少四个支房分为两条支路时，路线中途仍有可选战斗。
    for (int32 Index = Layout.MainPathLength; Index < Layout.Rooms.Num(); ++Index)
    {
        const auto& Room = Layout.Rooms[Index];
        if (Room.BranchId < 0)
        {
            continue;
        }
        if (Room.Role == EDungeonRoomRole::Elite)
        {
            return Index;
        }
        if (Room.Role == EDungeonRoomRole::Combat)
        {
            Candidate = Index;
        }
    }
    return Candidate;
}

const FExpeditionFormation* FExpeditionFloorContent::FindFormation(const FDungeonLayout& Layout, int32 Room) const
{
    if (Version < 2 || Formations.Num() < 2 || !Layout.Rooms.IsValidIndex(Room))
    {
        return nullptr;
    }
    if (Room == FindBountyRoom(Layout))
    {
        return Formations.FindByPredicate([](const FExpeditionFormation& Row) { return Row.BountyCoins > 0; });
    }
    if (Layout.Rooms[Room].Role != EDungeonRoomRole::Combat && Layout.Rooms[Room].Role != EDungeonRoomRole::Elite)
    {
        return nullptr;
    }
    // 只按战斗节点推进。相邻商店/休整房不会挤掉某一类编队，重开或从支路折返也不换名单。
    uint32 Sequence = static_cast<uint32>(Layout.Seed);
    for (int32 Index = 0; Index < Room; ++Index)
    {
        if (Layout.Rooms[Index].Role == EDungeonRoomRole::Combat || Layout.Rooms[Index].Role == EDungeonRoomRole::Elite)
        {
            ++Sequence;
        }
    }
    int32 Selection = static_cast<int32>(Sequence % static_cast<uint32>(Formations.Num() - 1));
    for (const auto& Formation : Formations)
    {
        if (Formation.BountyCoins == 0 && Selection-- == 0)
        {
            return &Formation;
        }
    }
    return nullptr;
}

void FExpeditionFloorContent::AppendEncounterDigest(FString& Canonical) const
{
    if (Version < 2)
    {
        return;
    }
    if (bVeteranBounty)
    {
        Canonical += TEXT("|veteran-bounty");
    }
    for (const auto& Row : EventCatalog)
    {
        Canonical += FString::Printf(TEXT("|event-catalog=%s,%d,%d"), *Row.Id.ToString().ToLower(), Row.Version,
                                     Row.Marks);
    }
    Canonical += FString::Printf(TEXT("|encounters-v2=%s,%.9g,%d|themes=%s,%s"), *GuardianClass.ToString(),
                                 GuardianHealthScale, GuardCount, *RouteTheme.ToString().ToLower(), *BountyTheme.ToString().ToLower());
    for (const auto& Formation : Formations)
    {
        Canonical += FString::Printf(TEXT("|formation=%s,%d,%.9g"), *Formation.Id.ToString().ToLower(),
                                     Formation.BountyCoins, Formation.NormalHealthScale);
        // 名单的顺序和重复项决定实际席位。界面译文随语言变化，不参与网络摘要。
        for (const TArray<FName>* Wave : {&Formation.Opening, &Formation.Reinforcements})
        {
            Canonical += TEXT("|wave");
            for (FName Id : *Wave)
            {
                Canonical += TEXT(":") + Id.ToString().ToLower();
            }
        }
    }
}
