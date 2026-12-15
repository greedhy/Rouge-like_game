// 调用链：营地对话、手册或地牢 HUD → 按稳定身份查找 UE Game 配置中的已发布条目。
#include "Roguelike/ExpeditionGuideSettings.h"

const FExpeditionBossTrophy* UExpeditionGuideSettings::FindTrophy(int32 Floor, EPlayerProfession Profession) const
{
    return BossTrophies.FindByPredicate([Floor, Profession](const FExpeditionBossTrophy& Trophy)
    {
        return Trophy.Floor == Floor && Trophy.Profession == Profession && !Trophy.Equipment.IsNone();
    });
}

const FExpeditionRoomNote* UExpeditionGuideSettings::FindRoomNote(EDungeonRoomRole Role) const
{
    return RoomNotes.FindByPredicate([Role](const FExpeditionRoomNote& Note) { return Note.Role == Role; });
}

const FExpeditionRegionGuide* UExpeditionGuideSettings::FindPublishedRegion(FName RegionId) const
{
    if (RegionId.IsNone())
    {
        return nullptr;
    }
    return Regions.FindByPredicate([RegionId](const FExpeditionRegionGuide& Region)
    {
        return Region.bPublished && Region.RegionId == RegionId;
    });
}

const FExpeditionRegionGuide* UExpeditionGuideSettings::FindFloor(int32 Number) const
{
    return Regions.FindByPredicate([Number](const FExpeditionRegionGuide& Region)
    {
        return Number > 0 && Region.bPublished && Region.FloorNumber == Number;
    });
}

bool UExpeditionGuideSettings::CaptureFloorContent(int32 Number, FExpeditionFloorContent& Out, bool bVeteranBounty) const
{
    const auto* Region = FindFloor(Number);
    if (!Region)
    {
        return false;
    }
    Out = Region->Content;
    // 只在创建楼层时读策划目录；续局和跨地图加载使用日志中的值。
    if (!ExpeditionEvents::ValidateCatalog(EventCatalog))
    {
        return false;
    }
    Out.EventCatalog = EventCatalog;
    Out.Version = 2;
    Out.bVeteranBounty = bVeteranBounty;
    Out.GuardianClass = Region->GuardianClass;
    Out.GuardianHealthScale = Region->GuardianHealthScale;
    Out.GuardCount = Region->GuardCount;
    Out.Formations = Encounters.FilterByPredicate([Region](const FExpeditionFormation& Formation)
    {
        return Formation.RegionId == Region->RegionId;
    });
    if (bVeteranBounty)
    {
        auto* Bounty = Out.Formations.FindByPredicate([](const FExpeditionFormation& Formation)
        {
            return Formation.BountyCoins > 0;
        });
        // 新局只变换这份副本。达到上限时拒绝无效变体，不改动已发布的普通难度或旧安全点。
        if (!Bounty || Bounty->BountyCoins > 250 || Bounty->NormalHealthScale > 2.4f)
        {
            return false;
        }
        Bounty->BountyCoins *= 2;
        Bounty->NormalHealthScale *= 1.25f;
    }
    return true;
}

const FExpeditionResidentGuide* UExpeditionGuideSettings::FindPublishedResident(FName ResidentId) const
{
    return Residents.FindByPredicate([this, ResidentId](const FExpeditionResidentGuide& Resident)
    {
        return !ResidentId.IsNone() && Resident.bPublished && Resident.ResidentId == ResidentId &&
               FindPublishedRegion(Resident.RegionId) != nullptr;
    });
}
