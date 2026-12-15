// 客人重新加入房主大厅 → 核对个人身份 → 活动局只同步救援和消耗；终局写入角色、关闭票据后回执。
#include "Online/RoomLobby.h"
#include "Game/MyGameInstance.h"
#include "Game/ExpeditionCamp.h"
#include "Roguelike/ExpeditionCheckpointAdapter.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "UI/Widget/RoomMenuWidget.h"

namespace
{
    /** 房主只发送通过局级凭据核验的个人行。旧行才比较连接上原有的在线身份。 */
    const FExpeditionMemberRecord* OwnedRecord(const ARoomLobbyController& Controller, const UExpeditionJournal* Journal,
                                               const FGuid& CharacterId, const FString& Proof)
    {
        const FString Identity = UExpeditionSessionSubsystem::GetMemberNetworkIdentity(Controller);
        if (!Journal || !CharacterId.IsValid() || !Controller.PlayerState)
        {
            return nullptr;
        }
        return Journal->Members.FindByPredicate([&](const FExpeditionMemberRecord& Member)
        {
            return Member.Character == CharacterId && ExpeditionMemberIdentity::Matches(Member, Proof, Identity);
        });
    }
}

void ARoomLobbyController::ClientExpeditionDebrief_Implementation(FGuid Run, FGuid CharacterId, const FExpeditionDebrief& Report)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    if (Game && Game->SelectedCharacterId == CharacterId && !UExpeditionSessionSubsystem::StoreDebrief(CharacterId, Run, Report, Error) && RoomWidget)
    {
        RoomWidget->ShowExpeditionReply(Run, CharacterId, Error);
    }
}

void ARoomLobbyController::RequestExpeditionReady(bool bReady)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    const auto* Ticket = Game ? UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Error) : nullptr;
    if (!Game || !Game->SelectedCharacterId.IsValid() || !Error.IsEmpty())
    {
        ClientMessage(Error.IsEmpty() ? TEXT("请先选择要出征的角色。") : Error.ToString());
        return;
    }
    const FGuid ReservedRun = Ticket && !Ticket->bClosed ? Ticket->Expedition : FGuid{};
    FString Proof;
    if (bReady && ReservedRun.IsValid() && !ExpeditionMemberIdentity::MakeProof(*Game, ReservedRun, Proof, Error))
    {
        ClientMessage(Error.ToString());
        return;
    }
    if (const auto* Lobby = GetWorld()->GetGameState<ARoomLobbyGameState>())
    {
        ServerReadyExpedition(bReady, Game->SelectedCharacterId, ReservedRun, Proof, Lobby->bVeteranBounty);
    }
}

void ARoomLobbyController::ServerReadyExpedition_Implementation(bool bReady, FGuid CharacterId, FGuid ReservedRun,
                                                               const FString& Proof, bool bVeteran)
{
    auto* Lobby = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (!Lobby || !CharacterId.IsValid() || Lobby->bStarting || (bReady && bVeteran != Lobby->bVeteranBounty) ||
        (!Proof.IsEmpty() && !ExpeditionMemberIdentity::IsProof(Proof)))
    {
        return;
    }
    if (ReadyCharacter != CharacterId || ReadyReservation != ReservedRun || ReadyProof != Proof)
    {
        // 先撤销旧授权，让正在关闭招募的房主能识别同一连接上的角色/票据变更。
        Lobby->SetMemberReady(this, false);
    }
    ReadyCharacter = CharacterId;
    ReadyReservation = ReservedRun;
    ReadyProof = Proof;
    Lobby->SetMemberReady(this, bReady);
}

bool ARoomLobbyController::MatchesExpeditionRoster(FGuid Run, const UExpeditionJournal* Journal) const
{
    if (!ReadyCharacter.IsValid() || (ReadyReservation.IsValid() && ReadyReservation != Run))
    {
        return false;
    }
    if (!Journal)
    {
        return !ReadyReservation.IsValid();
    }
    const FString Identity = UExpeditionSessionSubsystem::GetMemberNetworkIdentity(*this);
    const auto* Member = Journal->Members.FindByPredicate([&](const FExpeditionMemberRecord& Row)
    {
        return Row.Character == ReadyCharacter;
    });
    // 首次握手中断时名单可能未收齐；已发布安全点以后必须按原票据恢复。
    if (Member)
    {
        const bool bLegacyBeforeTicket = Member->MemberProof.IsEmpty() && !ReadyReservation.IsValid() &&
                                         Journal->Floor.Revision == 0;
        return (ReadyReservation == Run || bLegacyBeforeTicket) &&
               ExpeditionMemberIdentity::Matches(*Member, ReadyProof, Identity);
    }
    // 本机已开票而初次 RPC 未到达时，允许以该票据重新填入尚未登记的席位。
    return Journal->Floor.Revision == 0 && Journal->Members.Num() < Journal->PartySize &&
           (!ReadyReservation.IsValid() || (ReadyReservation == Run && ExpeditionMemberIdentity::IsProof(ReadyProof)));
}

// 查询不补造遗失的角色密钥。旧局没有局级凭据时仍由房主按原连接身份判断。
void ARoomLobbyController::RequestPersonalExpeditionRecord(FGuid Run, FGuid CharacterId)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    FString Proof;
    if (Game && Game->SelectedCharacterId == CharacterId &&
        ExpeditionMemberIdentity::MakeProof(*Game, Run, Proof, Error,
                                            ExpeditionMemberIdentity::EProofAccess::ExistingOrLegacy))
    {
        ServerQueryExpedition(Run, CharacterId, Proof);
    }
    else if (RoomWidget)
    {
        RoomWidget->ShowExpeditionReply(Run, CharacterId, Error);
    }
}

// 从已提交的日志派生个人回复，查询活动局不加载地图、不修改房主日志或准备状态。
void ARoomLobbyController::ServerQueryExpedition_Implementation(FGuid Run, FGuid CharacterId, const FString& Proof)
{
    const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Run);
    const auto* Member = OwnedRecord(*this, Journal, CharacterId, Proof);
    if (!Member)
    {
        ClientExpeditionRecordStatus(Run, CharacterId,
                                     FText::FromString(TEXT("此房间找不到属于当前连接的远征记录，请连接原房主。")));
        return;
    }
    if (Journal->Outcome == EExpeditionOutcome::Active)
    {
        // 本机可能有多名角色的旧记录。只有持有该局活动票据和原凭据的房主可以提供安全点。
        const auto* Game = GetGameInstance<UMyGameInstance>();
        const auto* Host = Journal->Members.FindByPredicate(
            [Game](const FExpeditionMemberRecord& Row)
            {
                return Game && Row.Character == Game->SelectedCharacterId;
            });
        if (!Host || Host == Member || !ExpeditionMemberIdentity::HasLocalHostTicket(*Game, Host->Character, Run) ||
            (!Host->MemberProof.IsEmpty() &&
             ExpeditionMemberIdentity::InspectCredential(Host->Character, Run, Host->MemberProof) !=
                 ExpeditionMemberIdentity::ECredentialCheck::Match))
        {
            ClientExpeditionRecordStatus(Run, CharacterId, FText::FromString(TEXT("请由原房主使用本局角色创建大厅。")));
            return;
        }
        FExpeditionPersonalCheckpoint Point;
        FText PointError;
        ExpeditionCheckpoint::ReadPersonalCheckpoint(*Journal, CharacterId, Point, PointError);
        ClientActiveExpeditionRecord(Run, CharacterId, Member->SurveySeed, Member->RescuedResidents, Point, PointError);
        return;
    }
    ClientExpeditionDebrief(Run, CharacterId, Member->Debrief);
    ClientExpeditionReceipt(Run, CharacterId, Journal->Outcome, Member->InventoryGeneration, Member->Returned,
                            Member->BuildSettlementExtras());
}

void ARoomLobbyController::ClientExpeditionReceipt_Implementation(FGuid Run, FGuid CharacterId,
                                                                 EExpeditionOutcome Outcome, int64 Generation,
                                                                 const FBackpackSnapshot& Returned, const FExpeditionSettlementExtras& Extras)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || Game->SelectedCharacterId != CharacterId)
    {
        return;
    }
    FText Error;
    FString Proof;
    if (ExpeditionMemberIdentity::MakeProof(*Game, Run, Proof, Error,
                                            ExpeditionMemberIdentity::EProofAccess::ExistingOrLegacy) &&
        ExpeditionCamp::DeliverResidents(*Game, Run, CharacterId, Extras.SurveySeed, Extras.RescuedResidents, Error) &&
        FExpeditionRecovery::ImportDecision(*Game, Run, CharacterId, Outcome, Generation, Returned, Error,
                                            Extras.ReturnedOrbs, Extras.PendingTrophies, Extras.bFinalGuardian,
                                            Extras.QuestMask, Extras.EventReward))
    {
        ServerAcknowledgeExpedition(Run, CharacterId, Proof);
    }
    else if (RoomWidget)
    {
        RoomWidget->ShowExpeditionReply(Run, CharacterId, Error);
    }
}

// 客人已在本机完成结算。原局的准备状态只对该局有效，收到确认后由房主撤销，防止沿用旧局名单。
void ARoomLobbyController::ServerAcknowledgeExpedition_Implementation(FGuid Run, FGuid CharacterId, const FString& Proof)
{
    const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Run);
    if (!OwnedRecord(*this, Journal, CharacterId, Proof))
    {
        return;
    }
    if (ReadyCharacter == CharacterId && ReadyReservation == Run && Journal->Outcome != EExpeditionOutcome::Active)
    {
        if (auto* Lobby = GetWorld()->GetGameState<ARoomLobbyGameState>())
        {
            Lobby->SetMemberReady(this, false);
        }
        ReadyCharacter.Invalidate();
        ReadyReservation.Invalidate();
        ReadyProof.Reset();
    }
    FText Error;
    if (UExpeditionSessionSubsystem::AcknowledgeAtCamp(Run, CharacterId, Error))
    {
        ClientExpeditionRecordStatus(Run, CharacterId, FText::FromString(TEXT("个人结算已保存到本机角色，房主已确认收到。")));
    }
    else
    {
        ClientExpeditionRecordStatus(Run, CharacterId, Error);
    }
}

// 回复可能晚于页面关闭。核对选角和票据后独立处理两笔进度，UI 只负责显示，活动局无需终局 ACK。
void ARoomLobbyController::ClientActiveExpeditionRecord_Implementation(FGuid Run, FGuid CharacterId, int32 SurveySeed,
                                                                       const TArray<FName>& Residents,
                                                                       const FExpeditionPersonalCheckpoint& Point,
                                                                       const FText& PointError)
{
    auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || Game->SelectedCharacterId != CharacterId)
    {
        return;
    }
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(CharacterId, Error);
    if (!Ticket || Ticket->Expedition != Run || Ticket->bClosed || Ticket->bHost || Ticket->bForfeited)
    {
        if (RoomWidget)
        {
            RoomWidget->ShowExpeditionReply(Run, CharacterId,
                                            FText::FromString(TEXT("本机票据已变化，请重新打开远征记录。")));
        }
        return;
    }

    // 营地救援即时生效，即使尚未到达安全点也照常补送。
    FText ResidentError;
    const bool bResidentsSaved =
        ExpeditionCamp::DeliverResidents(*Game, Run, CharacterId, SurveySeed, Residents, ResidentError);
    Error = PointError;
    if (Error.IsEmpty())
    {
        auto* Session = Game->GetSubsystem<UExpeditionSessionSubsystem>();
        if (!Session)
        {
            Error = FText::FromString(TEXT("个人远征服务暂不可用，请稍后再次核对。"));
        }
        else if (Session->ReconcileGuestCheckpoint(CharacterId, Run, Point, Error))
        {
            Error = FText::FromString(
                FString::Printf(TEXT("本局仍在进行。已核对个人消耗，安全点第 %lld 版，带入元素球剩余 %d 枚。"),
                                Point.Revision, Point.ProtectedOrbs));
        }
    }
    if (RoomWidget)
    {
        const FText Message =
            bResidentsSaved ? Error
                            : FText::Format(NSLOCTEXT("Room", "ResidentRecordIncomplete", "{0}\n营地救援尚未同步。{1}"),
                                            Error, ResidentError);
        RoomWidget->ShowExpeditionReply(Run, CharacterId, Message);
    }
}

void ARoomLobbyController::ClientExpeditionRecordStatus_Implementation(FGuid Run, FGuid CharacterId, const FText& Message)
{
    if (RoomWidget)
    {
        RoomWidget->ShowExpeditionReply(Run, CharacterId, Message);
    }
}
