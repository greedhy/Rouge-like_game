// 清场事件已提交 → 复制冻结规则、已领取卡和去重收据 → 恢复时重建火焰余辉图贡献。
#include "Roguelike/ExpeditionCheckpointInternal.h"
#include "Engine/World.h"

namespace
{
    bool ValidAugments(const FCheckpointAugments& Saved)
    {
        if (Saved.OwnedRules.Num() > 2 || Saved.PendingRules.Num() > 3 ||
            Saved.View.Choices.Num() != Saved.PendingRules.Num() ||
            Saved.View.OwnedTitles.Num() != Saved.OwnedRules.Num() || Saved.View.OfferSerial < 0 ||
            Saved.View.RerollCost < 0 || Saved.ClearedCount < 0 || Saved.NormalKills < 0 || Saved.EliteKills < 0 ||
            Saved.ClearedCount > 100000 || Saved.PreviousFloorClears < 0 ||
            Saved.PreviousFloorClears > Saved.ClearedCount || !FMath::IsFinite(Saved.OfferRetrySeconds))
        {
            return false;
        }
        TSet<FName> Names;
        auto CheckRule = [&Names](const FDungeonAugmentRule& Rule)
        {
            if (Rule.Card.Id.IsNone() || Names.Contains(Rule.Card.Id) || Rule.Every < 1 || Rule.Amount < 1 ||
                Rule.Amount > 50 || Rule.KillsAtChoice < 0 || Rule.Action > EDungeonAugmentAction::CommissionCoins ||
                Rule.Trigger > EDungeonAugmentEvent::OnChoose)
            {
                return false;
            }
            Names.Add(Rule.Card.Id);
            return true;
        };
        for (int32 Index = 0; Index < Saved.OwnedRules.Num(); ++Index)
        {
            if (!CheckRule(Saved.OwnedRules[Index]) ||
                Saved.View.OwnedTitles[Index] != Saved.OwnedRules[Index].Card.Title)
            {
                return false;
            }
        }
        for (int32 Index = 0; Index < Saved.PendingRules.Num(); ++Index)
        {
            if (!CheckRule(Saved.PendingRules[Index]) ||
                Saved.View.Choices[Index].Id != Saved.PendingRules[Index].Card.Id)
            {
                return false;
            }
        }
        return true;
    }
} // namespace

// 记录当前候选及随机流的原始盐。重连改变控制器的临时编号不会重抽下一次卡片。
bool FExpeditionCheckpointAdapter::CaptureAugments(UDungeonAugmentComponent& Augments, int32 PlayerId, FGuid Run,
                                                   FCheckpointAugments& Out, FText& Error)
{
    if (Augments.bResolvingEvent || Augments.View.RunId != Run)
    {
        Error = FText::FromString(TEXT("个人刻印仍在结算或尚未绑定本层。"));
        return false;
    }
    Out.View = Augments.View;
    Out.RoomReceipts = Augments.RoomReceipts;
    Out.CommissionRooms = Augments.CommissionRooms;
    Out.PendingRules = Augments.PendingRules;
    Out.OwnedRules = Augments.OwnedRules;
    Out.ClearedCount = Augments.ClearedCount;
    Out.PreviousFloorClears = Augments.PreviousFloorClears;
    Out.NormalKills = Augments.NormalKills;
    Out.EliteKills = Augments.EliteKills;
    Out.ChoiceSeed = Augments.RestoredChoiceSeed.Get(HashCombineFast(GetTypeHash(Run), GetTypeHash(PlayerId)));
    Out.OfferRetrySeconds =
        Augments.NextOfferRetryAt > 0.0
            ? FMath::Max(0.f, float(Augments.NextOfferRetryAt - Augments.GetWorld()->GetTimeSeconds()))
            : -1.f;
    Out.bRetryWithoutFireAfterglow = Augments.bRetryWithoutFireAfterglow;
    Out.bSuppressFireAfterglowForOffer = Augments.bSuppressFireAfterglowForOffer;
    Out.bHasRerolled = Augments.bHasRerolled;
    if (!ValidAugments(Out))
    {
        Error = FText::FromString(TEXT("刻印账本与玩家可见候选不一致。"));
        return false;
    }
    return true;
}

// 先安装快照，再从权威技能目录重建火焰余辉。不会重复执行领取时的奖励。
bool FExpeditionCheckpointAdapter::RestoreAugments(UDungeonAugmentComponent& Augments, FGuid Run,
                                                   const FCheckpointAugments& Saved, FText& Error)
{
    if (!ValidAugments(Saved) || Augments.bResolvingEvent)
    {
        Error = FText::FromString(TEXT("存档中的刻印规则无法重建。"));
        return false;
    }
    Augments.ObserveRun({});
    Augments.ObserveRun(Run);
    Augments.View = Saved.View;
    Augments.View.RunId = Run;
    Augments.RoomReceipts = Saved.RoomReceipts;
    Augments.CommissionRooms = Saved.CommissionRooms;
    Augments.PendingRules = Saved.PendingRules;
    Augments.OwnedRules = Saved.OwnedRules;
    Augments.ClearedCount = Saved.ClearedCount;
    Augments.PreviousFloorClears = Saved.PreviousFloorClears;
    Augments.NormalKills = Saved.NormalKills;
    Augments.EliteKills = Saved.EliteKills;
    Augments.RestoredChoiceSeed = Saved.ChoiceSeed;
    Augments.NextOfferRetryAt = Saved.OfferRetrySeconds >= 0.f
                                    ? Augments.GetWorld()->GetTimeSeconds() + FMath::Max(.001f, Saved.OfferRetrySeconds)
                                    : 0.0;
    Augments.bRetryWithoutFireAfterglow = Saved.bRetryWithoutFireAfterglow;
    Augments.bSuppressFireAfterglowForOffer = Saved.bSuppressFireAfterglowForOffer;
    Augments.bHasRerolled = Saved.bHasRerolled;
    for (const auto& Rule : Saved.OwnedRules)
    {
        if (Rule.Action == EDungeonAugmentAction::FireAfterglow &&
            !Augments.TryInstallFireAfterglow(Run, Saved.View.OfferSerial, Rule.Amount))
        {
            Error = FText::FromString(TEXT("已领取的火焰余辉与恢复后的技能不匹配。"));
            return false;
        }
    }
    Augments.MarkChanged();
    return true;
}
