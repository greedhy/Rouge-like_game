// 安全房或关底的所属控制器 → 房主核对位置、队伍与表决代次 → 提交终局或下一层旅行。
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"

// 在探索或通关等待期提交最近操作；战斗中离开直接使用最近已完成的点。
bool ADungeonRunDirector::SaveBeforeCamp(FText& Error, EExpeditionAutosave Source)
{
    if (BlockedAutosave != EExpeditionAutosave::None)
    {
        Error = FText::FromString(TEXT("本次进度尚未写入，请先重试保存。"));
        return false;
    }
    if (!ExpeditionId.IsValid() || !bExpeditionPartyReady ||
        (Phase != EDungeonRunPhase::Exploring && Phase != EDungeonRunPhase::Victory))
    {
        return true;
    }
    const auto* Record = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>()->Current();
    // 新楼层已提交或已决定撤离时只执行返回；保存不能逆转已作出的决定。
    if (!Record || Record->DestinationFloor || Record->Outcome != EExpeditionOutcome::Active)
    {
        return true;
    }
    return SaveExpeditionAt(Record->Floor.SafeRoom, Error, Source);
}

// 房主只在确认回营后设置标记，且先设置再通知客人离开当前世界。
bool ADungeonRunDirector::IsHostReturningToCamp() const
{
    const UGameInstance* Game = GetGameInstance();
    const auto* Host = Game ? Cast<ADungeonRunController>(Game->GetFirstLocalPlayerController(GetWorld())) : nullptr;
    return Host && Host->IsReturningPartyToCamp();
}

// 检查队伍仍完整、投票人仍在同一出口，过期票或撤走的意向不能触发旅行。
void ADungeonRunDirector::UpdateExitVotes()
{
    if (!ExpeditionId.IsValid() || !bExpeditionPartyReady)
    {
        return;
    }
    const auto* Record = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>()->Current();
    if (!Record || Record->Outcome != EExpeditionOutcome::Active || Record->DestinationFloor)
    {
        return;
    }
    int32 Connected = 0;
    bool bLeftVoteRoom = false;
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        const auto* PC = Cast<ADungeonRunController>(It->Get());
        if (PC && PC->GetExpeditionCharacterId().IsValid())
        {
            ++Connected;
            if (ExitVotes.Contains(PC->GetExpeditionCharacterId()))
            {
                const int32 Index = PC->GetPawn() ? GetRoomIndex(PC->GetPawn()->GetActorLocation()) : INDEX_NONE;
                bLeftVoteRoom |= !Rooms.IsValidIndex(Index) || Rooms[Index].RoomId != VoteRoom || !CanPlayerAct(PC) ||
                                 FVector::DistSquared(PC->GetPawn()->GetActorLocation(), GetRoomCenter(Index)) >
                                     FMath::Square(300.f);
            }
        }
    }
    const bool bPartyIncomplete = Connected != Record->PartySize;
    if (!ExitVotes.IsEmpty() && (bPartyIncomplete || bLeftVoteRoom || GetWorld()->GetTimeSeconds() >= VoteDeadline))
    {
        // 掉线也结束当前轮次。旧按钮请求按代次拒绝，并将清除后的表决与失败状态一起同步。
        ExitVotes.Reset();
        VoteRoom = NAME_None;
        ++ExitVoteRevision;
        ExitVoteStatus = bPartyIncomplete ? TEXT("队伍已变化，原表决已作废。")
                                          : TEXT("上次表决已结束。全队可在同一出口重新选择。");
        ForceNetUpdate();
    }
    if (bPartyIncomplete)
    {
        FailRun(TEXT("原队员已离开。最近安全点已保留，请返回营地，与原队员重新组队后继续。"));
    }
}

// 服务点已核对位置后受理个人选择，所有成员一致才能提交撤离或下一楼层。
bool ADungeonRunDirector::VoteAtExit(ADungeonRunController& Controller, FName RoomId, bool bDescend, FText& Error)
{
    if (BlockedAutosave != EExpeditionAutosave::None)
    {
        Error = FText::FromString(TEXT("请等房主保存成功后再投票。"));
        return false;
    }
    if (IsHostReturningToCamp())
    {
        Error = NSLOCTEXT("DungeonRun", "ExitVoteWhileReturningToCamp", "房主已确认返回营地。");
        return false;
    }
    const auto* Room = Model.Rooms.FindByPredicate(
        [RoomId](const FDungeonRoomProgress& Entry)
        {
            return Entry.RoomId == RoomId;
        });
    const bool bClearedBoss = Room && Room->Role == EDungeonRoomRole::Boss &&
                              Room->Phase == EDungeonRoomPhase::Cleared && Phase == EDungeonRunPhase::Victory;
    const bool bRest = Room && Room->Role == EDungeonRoomRole::Rest && Phase == EDungeonRunPhase::Exploring;
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Record = Session->Current();
    if ((!bClearedBoss && !bRest) || (bDescend && (!bClearedBoss || ExpeditionFloor != 1)) || !Record ||
        Record->Outcome != EExpeditionOutcome::Active || Record->DestinationFloor ||
        !Session->FindMember(Controller.GetExpeditionCharacterId()) || (!VoteRoom.IsNone() && VoteRoom != RoomId))
    {
        Error = FText::FromString(TEXT("请在同一个休整点撤离，或在首层守关者的出口决定是否深入。"));
        return false;
    }
    if (ExitVotes.IsEmpty())
    {
        VoteDeadline = GetWorld()->GetTimeSeconds() + 30.0;
        VoteRoom = RoomId;
    }
    ExitVotes.Add(Controller.GetExpeditionCharacterId(), bDescend);
    int32 DescendVotes = 0;
    for (const auto& Vote : ExitVotes)
    {
        DescendVotes += Vote.Value ? 1 : 0;
    }
    ExitVoteStatus = FString::Printf(TEXT("深入 %d · 撤离 %d · 队伍 %d 人，可重新选择"), DescendVotes,
                                     ExitVotes.Num() - DescendVotes, Record->PartySize);
    UpdateExitVotes();
    ForceNetUpdate();
    if (Phase == EDungeonRunPhase::Failed || ExitVotes.Num() != Record->PartySize ||
        (DescendVotes != 0 && DescendVotes != Record->PartySize))
    {
        return true;
    }
    ExitVotes.Reset();
    VoteRoom = NAME_None;
    ++ExitVoteRevision;
    if (!bDescend)
    {
        if (!SettleExpedition(EExpeditionOutcome::Extracted, Error))
        {
            ExitVoteStatus = Error.ToString();
            return false;
        }
        ReturnPartyToMenu();
        return true;
    }
    const int32 PartySize = Record->PartySize;
    FRandomStream Stream(Record->Floor.Seed);
    const int32 NextSeed = Stream.RandHelper(MAX_int32);
    if (!SaveExpeditionAt(RoomId, Error) || !Session->StartNextFloor(NextSeed, Error))
    {
        ExitVoteStatus = Error.ToString();
        return false;
    }
    Phase = EDungeonRunPhase::Finished;
    const FString URL = FString(ExpeditionDeparture::MapPackage) + TEXT("?") +
                        ExpeditionDeparture::MakeOptions(PartySize, NextSeed, ExpeditionId, ExpeditionFloor + 1);
    if (auto* GameMode = GetWorld()->GetAuthGameMode(); GameMode && GetNetMode() == NM_ListenServer)
    {
        // 已出发的大厅拒绝新登录。换层保留原连接，目的世界再以新的运行标识完成安全点握手。
        GameMode->bUseSeamlessTravel = true;
    }
    if (!GetWorld()->ServerTravel(URL, true))
    {
        FailRun(TEXT("前往下一层失败。旅行决定已保存，可从营地继续。"));
        return false;
    }
    return true;
}
