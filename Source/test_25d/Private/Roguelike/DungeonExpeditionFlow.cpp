// 正式出征：本机提交角色清单 → 房主登记 → 本机持久票据 → 入口/清房安全点 → 房主终局与个人导入。
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunController.h"
#include "Character/PlayerCharacter.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/ExpeditionCamp.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/ExpeditionCheckpointAdapter.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/MyGameInstance.h"
#include "Player/MyPlayerState.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "Backpack/BackpackComponent.h"
#include "Backpack/ItemDefinition.h"
#include "Roguelike/DungeonGenerationProfile.h"

namespace
{
    /** 本机库存失败在远征 HUD 保留实际原因。拥有者可经营地重入或处理票据。 */
    void ShowError(ADungeonRunController& PC, const FText& Error)
    {
        PC.RunView.Message = Error.ToString();
        PC.ForceNetUpdate();
        UE_LOG(LogTemp, Warning, TEXT("Expedition: %s"), *PC.RunView.Message);
    }

    /** 带入消耗品允许混堆，按定义核对剩余总量，不依赖整理后的槽号。 */
    int32 CountStacks(const FBackpackSnapshot& Items, const FPrimaryAssetId& Definition)
    {
        int64 Count = 0;
        for (const auto& Slot : Items.Slots)
        {
            if (Slot.ItemDefinitionId == Definition)
            {
                Count += Slot.Quantity;
            }
        }
        return static_cast<int32>(FMath::Min<int64>(Count, MAX_int32));
    }
} // namespace

// 用旅行参数打开本机权威日志。续局要求读取原记录，并与生成的楼层清单匹配。
bool ADungeonRunDirector::OpenExpedition()
{
    ExpeditionId = ExpeditionDeparture::GetExpeditionId(GetWorld());
    if (!ExpeditionId.IsValid())
    {
        return true;
    }
    const auto& Manifest = Generation->Manifest;
    ExpeditionAdmissionDeadline = GetWorld()->GetRealTimeSeconds() +
                                  FMath::Max(30.f, Generation->Profile ? Generation->Profile->ReadyTimeout : 30.f);
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    FText Error;
    ExpeditionFloor = Manifest.ExpeditionFloor;
    if (!Session->Open(ExpeditionId, Manifest.ExpectedPlayers, Manifest.Layout.Seed, Manifest.Digest, Error,
                       ExpeditionFloor, GetWorld()->URL.HasOption(TEXT("ResumeExpedition")), &Manifest.Content))
    {
        FailRun(Error.ToString());
        return false;
    }
    // 发布成员握手前先持久化房主入口。房客刚收到登记答复时房主崩溃，也能从营地找回已有的日志。
    const auto* Host = GetGameInstance<UMyGameInstance>();
    const bool bResume = GetWorld()->URL.HasOption(TEXT("ResumeExpedition")) ||
                         !Session->Current()->Members.IsEmpty() || Session->Current()->Floor.Revision > 0;
    if (!Host || !Host->SelectedCharacterId.IsValid() ||
        (bResume && (!ExpeditionMemberIdentity::HasLocalHostTicket(*Host, Host->SelectedCharacterId, ExpeditionId) ||
                     !ExpeditionMemberIdentity::CheckLocalHost(*Host, *Session->Current(), Error))) ||
        !UExpeditionSessionSubsystem::SetTicket(Host->SelectedCharacterId, ExpeditionId, true, false, Error))
    {
        FailRun(Error.IsEmpty() ? TEXT("无法确认原房主的远征票据。") : Error.ToString());
        return false;
    }
    return true;
}

// 本机每个地图实例只提交一次角色申请；已被另一场远征预留的角色留在准备阶段。
void ADungeonRunController::ObserveExpeditionMembership(FGuid WorldRun, FGuid Expedition)
{
    if (!IsLocalController() || !WorldRun.IsValid() || !Expedition.IsValid() || RequestedRun == WorldRun)
    {
        return;
    }
    const auto* LocalState = GetPlayerState<AMyPlayerState>();
    const auto* LocalASC = LocalState ? LocalState->GetAbilitySystemComponent() : nullptr;
    if (!GetPawn() || !LocalASC || LocalASC->GetAvatarActor() != GetPawn())
    {
        // 客端可能先收到 RunView、后收到 Pawn 或所属 PlayerState；本地下一帧继续准备。
        return;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || !Game->SelectedCharacterId.IsValid())
    {
        return;
    }
    RequestedRun = WorldRun;
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Error);
    if (!Error.IsEmpty() || (Ticket && !Ticket->bClosed && Ticket->Expedition != Expedition))
    {
        ShowError(*this, Error.IsEmpty() ? FText::FromString(TEXT("请先在营地处理该角色原有的远征。")) : Error);
        return;
    }
    int64 Generation = 0;
    int32 BroughtOrbs = 0;
    FBackpackSnapshot Inventory;
    if (!FCharacterInventoryStore::Load(*Game, Inventory, Generation, Error, &BroughtOrbs, nullptr, &RequestedBuild))
    {
        ShowError(*this, Error);
        return;
    }
    FString Proof;
    // 在服务器写成员行之前落个人票据。任一端此后中断，营地仍知道应该向哪次远征提交凭据。
    if (!ExpeditionMemberIdentity::MakeProof(*Game, Expedition, Proof, Error) ||
        !FExpeditionRecovery::Reserve(*Game, Expedition, GetNetMode() != NM_Client, Generation, RequestedBuild, Error))
    {
        ShowError(*this, Error);
        return;
    }
    ServerPrepareExpedition(WorldRun, Expedition, Game->SelectedCharacterId, Generation, Inventory, BroughtOrbs,
                            RequestedBuild, Proof);
}

// 房主核对所属连接、原名单及持久修订，投影角色和装备后才向客户端请求确认票据。
void ADungeonRunController::ServerPrepareExpedition_Implementation(FGuid WorldRun, FGuid Expedition, FGuid CharacterId,
                                                                   int64 Generation, const FBackpackSnapshot& Inventory,
                                                                   int32 BroughtOrbs,
                                                                   const FExpeditionCharacterBuild& Build,
                                                                   const FString& MemberProof)
{
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    auto* PS = GetPlayerState<AMyPlayerState>();
    if (!Director || !WorldRun.IsValid() || Director->RunId != WorldRun || Director->ExpeditionId != Expedition ||
        !Expedition.IsValid() || !CharacterId.IsValid() || !ExpeditionMemberIdentity::IsProof(MemberProof) ||
        !PS || Generation < 0 || Inventory.Slots.Num() > 1024 ||
        Inventory.Capacity != Inventory.Slots.Num() || Inventory.Equipment.Num() > 64 || BroughtOrbs < 0 ||
        BroughtOrbs > FExpeditionRuneState::MaxBalance || (Generation == 0 && BroughtOrbs != 0) ||
        PreparedCharacter.IsValid() || (AdmittedCharacter.IsValid() && AdmittedCharacter != CharacterId))
    {
        return;
    }
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        const auto* Other = Cast<ADungeonRunController>(It->Get());
        if (Other && Other != this && Other->AdmittedCharacter == CharacterId)
        {
            ShowError(*this, FText::FromString(TEXT("该角色已经由另一名队员使用。")));
            return;
        }
    }
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Journal = Session ? Session->Current() : nullptr;
    if (!Journal || Journal->Expedition != Expedition || Journal->Outcome != EExpeditionOutcome::Active ||
        (BoundProfileRun == WorldRun && BoundProfileCharacter != CharacterId))
    {
        ShowError(*this, FText::FromString(TEXT("准备请求与当前远征或该连接的角色身份不符。")));
        return;
    }
    const FString Identity = UExpeditionSessionSubsystem::GetMemberNetworkIdentity(*this);
    const auto* Existing = Session->FindMember(CharacterId);
    const auto* LocalGame = IsLocalController() ? GetGameInstance<UMyGameInstance>() : nullptr;
    const bool bVerifiedLegacyHost = LocalGame &&
        ExpeditionMemberIdentity::HasLocalHostTicket(*LocalGame, CharacterId, Expedition);
    FText Error;
    if (!Identity.IsEmpty() && Journal->Members.ContainsByPredicate(
                                   [&](const FExpeditionMemberRecord& Member)
                                   {
                                       return Member.Character != CharacterId && Member.MemberProof.IsEmpty() &&
                                              Member.NetworkIdentity == Identity;
                                   }))
    {
        ShowError(*this, FText::FromString(TEXT("此连接已绑定本局其他角色。")));
        return;
    }
    if (!Existing && (Journal->Members.Num() >= Journal->PartySize || Journal->Floor.Revision > 0))
    {
        ShowError(*this, FText::FromString(TEXT("只有已登记的原队员可以继续这次远征。")));
        return;
    }
    if (Existing && (Existing->InventoryGeneration != Generation ||
                     !ExpeditionMemberIdentity::Matches(*Existing, MemberProof, Identity, bVerifiedLegacyHost) ||
                     Existing->BroughtOrbs != BroughtOrbs))
    {
        ShowError(*this, FText::FromString(TEXT("角色身份、背包代次或装备与本次远征不符。")));
        return;
    }
    // 旧日志无类型化基线时由成员自己的永久档提供初始化。已有安全点仍将在解除门禁前覆盖局内投影。
    const auto& BaselineBuild = Existing && Existing->CharacterBuild.Version != 0 ? Existing->CharacterBuild : Build;
    auto* Avatar = Cast<APlayerCharacter>(GetPawn());
    auto* Progress = Avatar ? BaselineBuild.Resolve(*Avatar, Error) : nullptr;
    if (!Progress || !Avatar->ApplyExpeditionBuild(*Progress, CharacterId))
    {
        ShowError(*this, Error.IsEmpty() ? FText::FromString(TEXT("角色能力初始化失败，远征尚未开放。")) : Error);
        return;
    }
    const FBackpackSnapshot Baseline =
        Existing ? Existing->Brought : (Generation == 0 ? PS->ExportBackpackSnapshot() : Inventory);
    if (!PS->ImportBackpackSnapshot(Baseline))
    {
        ShowError(*this, FText::FromString(TEXT("角色装备与本次远征目录不符。")));
        return;
    }
    if (!Session->Admit(CharacterId, Identity, Generation, PS->ExportBackpackSnapshot(), Error, BroughtOrbs,
                        &BaselineBuild, MemberProof, bVerifiedLegacyHost))
    {
        ShowError(*this, Error);
        return;
    }
    AdmittedCharacter = CharacterId;
    ClientReserveExpedition(WorldRun, Expedition, CharacterId, Generation);
}

// 所属客户端核对仍选择同一角色，持久化出征预留，再回报房主。
void ADungeonRunController::ClientReserveExpedition_Implementation(FGuid WorldRun, FGuid Expedition, FGuid CharacterId,
                                                                   int64 Generation)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || WorldRun != RequestedRun || CharacterId != Game->SelectedCharacterId)
    {
        return;
    }
    FText Error;
    if (!FExpeditionRecovery::Reserve(*Game, Expedition, GetNetMode() != NM_Client, Generation, RequestedBuild, Error))
    {
        ShowError(*this, Error);
        return;
    }
    ServerConfirmExpeditionTicket(WorldRun, Expedition, CharacterId);
}

// 锁定当前成员。首层首次入场把带入的元素球交给局内构筑，恢复场沿用安全点。
void ADungeonRunController::ServerConfirmExpeditionTicket_Implementation(FGuid WorldRun, FGuid Expedition,
                                                                         FGuid CharacterId)
{
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (Director && Director->RunId == WorldRun && Director->ExpeditionId == Expedition &&
        AdmittedCharacter == CharacterId)
    {
        auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
        const auto* Record = Session->Current();
        const auto* Member = Session->FindMember(CharacterId);
        if (!Member || !Record || PreparedCharacter.IsValid())
        {
            return;
        }
        PreparedCharacter = CharacterId;
        if (Record->Floor.Revision == 0)
        {
            ExpeditionQuests = {};
            FExpeditionRuneState Initial;
            Initial.BroughtOrbs = Member->BroughtOrbs;
            FText Error;
            if (!RestoreRuneState(WorldRun, Initial, Error))
            {
                PreparedCharacter.Invalidate();
                ShowError(*this, Error);
            }
        }
    }
}

// 等待所有成员和 ASC 就绪，初次出发建立安全点，续局按已提交的楼层意向恢复。
bool ADungeonRunDirector::PrepareExpeditionParty()
{
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Record = Session->Current();
    if (!Record || Record->Members.Num() != Record->PartySize)
    {
        if (GetWorld()->GetRealTimeSeconds() >= ExpeditionAdmissionDeadline)
        {
            FailRun(TEXT("尚未收齐原队员的角色记录。请回到营地检查角色、票据及本机存档后重试。"));
        }
        return false;
    }
    int32 Present = 0;
    bool bAllAvatarsInitialized = true;
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* PC = Cast<ADungeonRunController>(It->Get());
        if (!PC || !PC->GetPawn() || !Session->FindMember(PC->GetExpeditionCharacterId()))
        {
            if (GetWorld()->GetRealTimeSeconds() >= ExpeditionAdmissionDeadline)
            {
                FailRun(TEXT("有成员尚未确认本机远征票据。请在营地恢复本次远征。"));
            }
            return false;
        }
        ++Present;
        auto* State = PC->GetPlayerState<AMyPlayerState>();
        auto* ASC = State ? Cast<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent()) : nullptr;
        const auto* Bag = State ? State->GetBackpackComponent() : nullptr;
        const auto* Equipment = State ? State->GetEquipmentComponent() : nullptr;
        if (!ASC || ASC->GetOwnerActor() != State || ASC->GetAvatarActor() != PC->GetPawn() ||
            !ASC->bStartupAbilityGiven || ASC->GetActivatableAbilities().IsEmpty() || !ASC->GetSet<UMyAttributeSet>() ||
            !Bag || !Bag->ItemDefinitions || !Bag->GetInventoryModel() || !Equipment ||
            !Equipment->IsReadyForCurrentAvatar())
        {
            bAllAvatarsInitialized = false;
        }
        else
        {
            // 较晚加入的控制器可能错过导演初始化时的首次视图广播。
            PC->ObserveAugmentRun(RunId);
            State->SetKillScoreRoom(NAME_None);
        }
    }
    if (Present != Record->PartySize)
    {
        return false;
    }
    if (!bAllAvatarsInitialized)
    {
        const double Now = GetWorld()->GetRealTimeSeconds();
        if (ExpeditionAvatarDeadline <= 0.0)
        {
            const float Timeout = Generation->Profile ? Generation->Profile->ReadyTimeout : 30.f;
            ExpeditionAvatarDeadline = Now + FMath::Max(1.f, Timeout);
        }
        else if (Now >= ExpeditionAvatarDeadline)
        {
            FailRun(TEXT("队员角色的能力、背包或装备在准备时限内未初始化，已保留原安全点。"));
        }
        return false;
    }
    FText Error;
    const auto* Entrance = Model.Rooms.FindByPredicate(
        [](const FDungeonRoomProgress& Room)
        {
            return Room.Role == EDungeonRoomRole::Entrance;
        });
    bool bReady = Entrance != nullptr;
    if (bReady && Record->DestinationFloor)
    {
        bReady = ExpeditionCheckpoint::RestoreForNextFloor(*this, Record->Floor.RuntimeState, Error) &&
                 SaveExpeditionAt(Entrance->RoomId, Error);
    }
    else if (bReady)
    {
        if (Record->Floor.Revision > 0)
        {
            bReady = ExpeditionCheckpoint::Restore(*this, Record->Floor.RuntimeState, Error);
            if (bReady)
            {
                SendSafePointToOwners();
            }
        }
        else
        {
            bReady = SaveExpeditionAt(Entrance->RoomId, Error);
        }
    }
    if (!bReady)
    {
        Session->NoteRestoreFailure();
        FailRun(Error.IsEmpty() ? TEXT("找不到远征入口安全点。") : Error.ToString());
        return false;
    }
    bExpeditionPartyReady = true;
    SynchronizeState();
    UpdatePlayerViews();
    ForceNetUpdate();
    return true;
}

// 同一游戏线程先固定房间与代次，再采集工作状态和失败返还清单。写盘失败绝不能回放业务操作。
bool ADungeonRunDirector::SaveExpeditionAt(FName RoomId, FText& Error, EExpeditionAutosave Source)
{
    if (!ExpeditionId.IsValid())
    {
        return true;
    }
    if (!HasAuthority() || IsHostReturningToCamp() || BlockedAutosave != EExpeditionAutosave::None)
    {
        Error = FText::FromString(TEXT("当前不能发起另一份安全点提交。"));
        return false;
    }
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Record = Session->Current();
    if (!Record || Record->Expedition != ExpeditionId || Record->Floor.Revision == MAX_int64)
    {
        Error = FText::FromString(TEXT("当前房主缺少匹配的远征记录。"));
        return false;
    }
    FExpeditionFloorCheckpoint Point;
    Point.Number = ExpeditionFloor;
    Point.Content = Generation->Manifest.Content;
    Point.Seed = Generation->Manifest.Layout.Seed;
    Point.LayoutDigest = Generation->Manifest.Digest;
    Point.SafeRoom = RoomId;
    Point.Revision = Record->Floor.Revision + 1;
    if (CaptureExpeditionPoint(Point, Error) && Session->SaveCheckpoint(Point, Error))
    {
        SendSafePointToOwners();
        return true;
    }
    if (Source != EExpeditionAutosave::None)
    {
        // 只保留这一份候选。清房、购买和任务进度已改变，重试时不得再次执行这些动作。
        PendingCheckpoint = MakeShared<FExpeditionFloorCheckpoint>(MoveTemp(Point));
        AutosaveError = Error;
        BlockedAutosave = Source;
        SynchronizeState();
        UpdatePlayerViews();
        ForceNetUpdate();
    }
    return false;
}

// 只在尚未成功采集时调用。局部失败不留下可被误提交的半份运行时数据。
bool ADungeonRunDirector::CaptureExpeditionPoint(FExpeditionFloorCheckpoint& Point, FText& Error)
{
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Record = Session->Current();
    Point.RuntimeState.Reset();
    Point.AbandonReturns.Reset();
    Point.AbandonOrbBalances.Reset();
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (const auto* PC = Cast<ADungeonRunController>(It->Get()))
        {
            const auto* Member = Session->FindMember(PC->GetExpeditionCharacterId());
            if (Member)
            {
                Point.AbandonReturns.Add(Member->Character, PC->MakeDefeatReturn(Member->Brought));
                Point.AbandonOrbBalances.Add(Member->Character, PC->GetRuneState().ProtectedOrbs());
            }
        }
    }
    if (Point.AbandonReturns.Num() != Record->PartySize)
    {
        Error = FText::FromString(TEXT("队伍不完整，保留上一个安全点；请召集原队员继续。"));
        return false;
    }
    TArray<uint8> State;
    if (!ExpeditionCheckpoint::Capture(*this, Point.SafeRoom, State, Error))
    {
        return false;
    }
    Point.RuntimeState = MoveTemp(State);
    return true;
}

// 只收本机权威控制器的点击。连续点击合并为一次，执行点固定在下一次队伍完整性检查之后。
void ADungeonRunDirector::RequestAutosaveRetry(const ADungeonRunController& Controller, FGuid DisplayedRun)
{
    if (HasAuthority() && Controller.IsLocalController() && Controller.GetWorld() == GetWorld() &&
        DisplayedRun.IsValid() && DisplayedRun == RunId && PendingCheckpoint && !IsHostReturningToCamp())
    {
        bAutosaveRetryRequested = true;
    }
}

// 会话的 SaveCheckpoint 仍负责代次、成员与原始字节校验。旧世界的候选不能覆盖已推进的日志。
bool ADungeonRunDirector::RetryBlockedAutosave()
{
    if (!HasAuthority() || !PendingCheckpoint || !bAutosaveRetryRequested)
    {
        return false;
    }
    bAutosaveRetryRequested = false;
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Record = Session->Current();
    auto& Point = *PendingCheckpoint;
    if (!Record || Record->Expedition != ExpeditionId || Record->Outcome != EExpeditionOutcome::Active ||
        Record->DestinationFloor != 0 || Record->Floor.Revision != Point.Revision - 1 ||
        Point.Number != ExpeditionFloor || Record->Floor.Number != ExpeditionFloor)
    {
        AutosaveError = FText::FromString(TEXT("当前远征记录已变化，不能覆盖。请回营核对。"));
        return false;
    }
    // 采集成功后即冻结。重试拒写时沿用相同的物品实例、金币、任务进度和安全房间。
    if ((Point.RuntimeState.IsEmpty() && !CaptureExpeditionPoint(Point, AutosaveError)) ||
        !Session->SaveCheckpoint(Point, AutosaveError, true))
    {
        return false;
    }
    ResetBlockedAutosave();
    SendSafePointToOwners();
    UpdatePlayerViews();
    ForceNetUpdate();
    return true;
}

// 成功、队伍解散和世界销毁共用此清理。未提交的内容不会带到其他局或下一层。
void ADungeonRunDirector::ResetBlockedAutosave()
{
    PendingCheckpoint.Reset();
    BlockedAutosave = EExpeditionAutosave::None;
    bAutosaveRetryRequested = false;
    AutosaveError = FText::GetEmpty();
}

// 向每位成员发送自己的离线放弃投影。成功恢复旧内容时也发布新代次。
void ADungeonRunDirector::SendSafePointToOwners()
{
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto& Point = Session->Current()->Floor;
    // HUD 只同步这层最后成功提交的房号。客人不读取房主磁盘，也不接收其他队员的背包和快照。
    if (Point.Revision > 0 && Point.Number == ExpeditionFloor && CommittedSafeRoom != Point.SafeRoom)
    {
        CommittedSafeRoom = Point.SafeRoom;
        ForceNetUpdate();
    }
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (auto* PC = Cast<ADungeonRunController>(It->Get()))
        {
            if (const auto* Member = Session->FindMember(PC->GetExpeditionCharacterId()))
            {
                if (const auto* Protected = Point.AbandonReturns.Find(Member->Character))
                {
                    PC->ClientSaveExpeditionFallback(ExpeditionId, Member->Character, Member->InventoryGeneration,
                                                     *Protected, Point.Revision,
                                                     Point.AbandonOrbBalances.FindRef(Member->Character));
                }
            }
        }
    }
}

// 在所属角色票据上记录最新已知的保护清单，供无法联系房主时主动放弃。
void ADungeonRunController::ClientSaveExpeditionFallback_Implementation(FGuid Expedition, FGuid CharacterId,
                                                                        int64 Generation,
                                                                        const FBackpackSnapshot& Returned,
                                                                        int64 Revision, int32 ProtectedOrbs)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    if (Game && Game->SelectedCharacterId == CharacterId)
    {
        // 个人票据失败不撤销房主日志。临时错误在本机 HUD 显示至补写成功，不污染队伍的复制消息。
        auto* Session = Game->GetSubsystem<UExpeditionSessionSubsystem>();
        if (!Session->ReceivePersonalCheckpoint(CharacterId, Expedition, Generation, Returned, Error, Revision,
                                                ProtectedOrbs) &&
            Session->PendingPersonalRevision(CharacterId, Expedition) == INDEX_NONE)
        {
            ShowError(*this, Error);
        }
    }
}

// 一次提交全队终局、个人战报和奖励清单，随后逐人送达，可在原房主大厅重送。
bool ADungeonRunDirector::SettleExpedition(EExpeditionOutcome Outcome, FText& Error)
{
    if (BlockedAutosave != EExpeditionAutosave::None)
    {
        Error = FText::FromString(TEXT("安全点尚未写入，暂时无法结算。"));
        return false;
    }
    if (!ExpeditionId.IsValid())
    {
        return true;
    }
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    TMap<FGuid, FBackpackSnapshot> Returned;
    TMap<FGuid, FExpeditionReturnRewards> Rewards;
    TMap<FGuid, FExpeditionDebrief> Reports;
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        const auto* PC = Cast<ADungeonRunController>(It->Get());
        const auto* PS = PC ? PC->GetPlayerState<AMyPlayerState>() : nullptr;
        const auto* Member = PC ? Session->FindMember(PC->GetExpeditionCharacterId()) : nullptr;
        if (PS && Member)
        {
            const auto Carried = PS->ExportBackpackSnapshot();
            const auto Protected = PC->MakeDefeatReturn(Member->Brought);
            const auto& Delivered = Outcome == EExpeditionOutcome::Extracted ? Carried : Protected;
            const int32 RoomIndex = PC->GetPawn() ? GetRoomIndex(PC->GetPawn()->GetActorLocation()) : INDEX_NONE;
            const bool bFinal = Outcome == EExpeditionOutcome::Extracted && ExpeditionFloor == 2 &&
                                Rooms.IsValidIndex(RoomIndex) && Rooms[RoomIndex].Role == EDungeonRoomRole::Boss;
            auto Report =
                FExpeditionDebrief::Build(ExpeditionFloor, PC->RunView.CurrentRoom, bFinal, Member->Brought, Carried,
                                          Delivered, Protected, PS->GetBackpackComponent()->ItemDefinitions);
            Report.bDefeated = Outcome == EExpeditionOutcome::Defeated;
            Report.LastDown = PC->RunView.LastDown;
            // 委托和支线都只在撤离时签发。面值随事件进度冻结，战报不含个人档首次入账时的跨局奖励。
            auto& Payout = Rewards.Add(Member->Character);
            if (Outcome == EExpeditionOutcome::Extracted)
            {
                Payout.QuestMask = PC->ExpeditionQuests.Mask();
                Payout.EventReward = PC->ExpeditionQuests.Event.Reward();
                if (!Payout.EventReward.IsValid())
                {
                    Error = FText::FromString(TEXT("个人事件奖励无效，已保留原远征记录。"));
                    return false;
                }
                Report.QuestMarks = ExpeditionQuests::Reward(Payout.QuestMask) + Payout.EventReward.Marks;
            }
            Reports.Add(Member->Character, MoveTemp(Report));
            Returned.Add(Member->Character, Delivered);
            Payout.Orbs = Outcome == EExpeditionOutcome::Extracted ? PC->GetRuneState().AvailableOrbs()
                                                                   : PC->GetRuneState().ProtectedOrbs();
            if (Outcome == EExpeditionOutcome::Extracted && Economy)
            {
                Payout.PendingTrophies = Economy->GetDeferredTrophies(PS->GetPlayerId());
            }
        }
    }
    if (!Session->Decide(Outcome, Returned, Error, &Reports, &Rewards))
    {
        return false;
    }
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (auto* PC = Cast<ADungeonRunController>(It->Get()))
        {
            if (const auto* Member = Session->FindMember(PC->GetExpeditionCharacterId()))
            {
                PC->ClientExpeditionDebrief(ExpeditionId, Member->Character, Member->Debrief);
                PC->ClientReceiveExpeditionResult(ExpeditionId, Member->Character, Outcome, Member->InventoryGeneration,
                                                  Member->Returned, Member->BuildSettlementExtras());
            }
        }
    }
    return true;
}

// 所属角色先落盘居民和个人结算，成功后才确认，从而支持断线重领。
void ADungeonRunController::ClientReceiveExpeditionResult_Implementation(FGuid Expedition, FGuid CharacterId,
                                                                         EExpeditionOutcome Outcome, int64 Generation,
                                                                         const FBackpackSnapshot& Returned,
                                                                         const FExpeditionSettlementExtras& Extras)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    if (Game &&
        ExpeditionCamp::DeliverResidents(*Game, Expedition, CharacterId, Extras.SurveySeed, Extras.RescuedResidents,
                                         Error) &&
        FExpeditionRecovery::ImportDecision(*Game, Expedition, CharacterId, Outcome, Generation, Returned, Error,
                                            Extras.ReturnedOrbs, Extras.PendingTrophies, Extras.bFinalGuardian,
                                            Extras.QuestMask, Extras.EventReward))
    {
        SettlementRetryNotice = FText::GetEmpty();
        ServerAcceptExpeditionReceipt(Expedition, CharacterId);
    }
    else
    {
        const FText Cause = Error.IsEmpty()
            ? NSLOCTEXT("DungeonRun", "SettlementImportUnavailable", "无法打开当前角色的本机档案。") : Error;
        const FText Retry = GetNetMode() == NM_Client
            ? NSLOCTEXT("DungeonRun", "GuestSettlementRetry", "请加入原房主大厅，从「远征记录」重试个人结算。")
            : NSLOCTEXT("DungeonRun", "HostSettlementRetry", "请在营地打开「远征记录」重试个人结算。");
        SettlementRetryNotice = FText::Format(
            NSLOCTEXT("DungeonRun", "SettlementImportFailure", "个人结算尚未完成。{0}\n{1}"), Cause, Retry);
        ShowError(*this, SettlementRetryNotice);
    }
}

// 房主仅接受当前连接对本人已提交决定的确认。
void ADungeonRunController::ServerAcceptExpeditionReceipt_Implementation(FGuid Expedition, FGuid CharacterId)
{
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    FText Error;
    if (Session->Current() && Session->Current()->Expedition == Expedition && PreparedCharacter == CharacterId &&
        !Session->Acknowledge(CharacterId, Error))
    {
        ShowError(*this, Error);
    }
}

// 从出发快照扣去已消费的带入物，装备和随机词条保持原实例。
FBackpackSnapshot ADungeonRunController::MakeDefeatReturn(const FBackpackSnapshot& Original) const
{
    return ExpeditionCheckpoint::MakeProtectedReturn(Original, ProtectedUsed);
}

// 把战报保存在当前角色的本机票据上，供回营后查看。
void ADungeonRunController::ClientExpeditionDebrief_Implementation(FGuid Expedition, FGuid CharacterId,
                                                                   const FExpeditionDebrief& Report)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    if (Game && Game->SelectedCharacterId == CharacterId &&
        !UExpeditionSessionSubsystem::StoreDebrief(CharacterId, Expedition, Report, Error))
    {
        ShowError(*this, Error);
    }
}

// 恢复最近安全点的已用带入消耗品数量，供下一次保护投影使用。
void ADungeonRunController::RestoreExpeditionConsumptions(const TMap<FPrimaryAssetId, int32>& Used)
{
    ProtectedUsed = Used;
}

// 对装备按实例校验，对可混堆物资校验丢弃后的剩余数量。
bool ADungeonRunController::MayDropExpeditionStack(const FPrimaryAssetId& Definition, FGuid Instance,
                                                   int32 Quantity) const
{
    if (!ExpeditionDeparture::GetExpeditionId(GetWorld()).IsValid())
    {
        return true;
    }
    const auto* Member = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>()->FindMember(PreparedCharacter);
    const auto* PS = GetPlayerState<AMyPlayerState>();
    const auto* Bag = PS ? PS->GetBackpackComponent() : nullptr;
    const auto* Def = Bag && Bag->ItemDefinitions ? Bag->ItemDefinitions->FindDefinition(Definition) : nullptr;
    if (!Member || !Def || Quantity <= 0)
    {
        return false;
    }
    if (Def->bEquippable)
    {
        // 原装备可在身上和背包之间移动。不同 GUID 的同款战利品始终按自己的身份处理。
        auto IsOriginal = [Instance](const auto& Item)
        {
            return Item.ItemInstanceId == Instance;
        };
        return Quantity == 1 && Instance.IsValid() && !Member->Brought.Equipment.ContainsByPredicate(IsOriginal) &&
               !Member->Brought.Slots.ContainsByPredicate(IsOriginal);
    }
    // 可堆叠物在原堆和新堆之间整理后，按整组丢出后的总量保留带入份额。
    const int32 Protected = FMath::Max(0, CountStacks(Member->Brought, Definition) - ProtectedUsed.FindRef(Definition));
    return CountStacks(PS->ExportBackpackSnapshot(), Definition) - Quantity >= Protected;
}

// 用药事务真正扣除后，分辨本局所得与带入物，累计实际消耗。
void ADungeonRunController::RecordExpeditionConsumption(const FPrimaryAssetId& Definition, int32 Remaining)
{
    const auto* Member = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>()->FindMember(PreparedCharacter);
    if (Member)
    {
        // 先消耗本局捡到的同类物品；重新捡到药水也不能退回之前已花掉的带入药水。
        const int32 Spent = CountStacks(Member->Brought, Definition) - Remaining;
        if (Spent > ProtectedUsed.FindRef(Definition))
        {
            ProtectedUsed.Add(Definition, Spent);
        }
    }
}
