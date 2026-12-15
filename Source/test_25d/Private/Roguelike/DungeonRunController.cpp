// 主要链路：地下城控制器读取导演状态以控制输入和界面，本机阶段与角色血量驱动音乐混合。
// 房间交互携带局标识交给服务器导演校验，退出通过房间子系统执行。
#include "Roguelike/DungeonRunController.h"
#include "Game/CampWorkshop.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Roguelike/DungeonAugmentComponent.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunWidget.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "Engine/GameInstance.h"
#include "Game/MyGameInstance.h"
#include "Game/ExpeditionCamp.h"
#include "GameFramework/GameStateBase.h"
#include "Engine/LocalPlayer.h"
#include "Online/RoomSubsystem.h"
#include "MyGameplayTags.h"
#include "InputCoreTypes.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

namespace
{
    // 读取当前角色共享的玩家属性。倒地或复制尚未就绪时退出低血量配乐，避免把初始零值当成濒危。
    float DungeonMusicHealthFraction(const ADungeonPlayerCharacter* Player)
    {
        if (!IsValid(Player) || Player->IsDungeonDowned())
        {
            return 1.f;
        }
        const auto* Attributes = Cast<UMyAttributeSet>(Player->GetAttributeSet());
        if (!IsValid(Attributes))
        {
            return 1.f;
        }
        const float Health = Attributes->GetHealth();
        const float MaxHealth = Attributes->GetMaxHealth();
        if (!FMath::IsFinite(Health) || !FMath::IsFinite(MaxHealth) || Health <= 0.f || MaxHealth <= 0.f)
        {
            return 1.f;
        }
        return Health < MaxHealth ? Health / MaxHealth : 1.f;
    }

    // 构造局流程封锁玩家输入时使用的标签集合。
    FGameplayTagContainer DungeonRunInputTags()
    {
        const auto& Tags = FMyGameplayTags::Get();
        FGameplayTagContainer Result;
        Result.AddTag(Tags.Player_Block_InputPressed);
        Result.AddTag(Tags.Player_Block_InputHeld);
        Result.AddTag(Tags.Player_Block_InputReleased);
        Result.AddTag(Tags.Player_Block_CursorTrace);
        return Result;
    }
    // 经本地玩家的房间子系统退出当前房间；房主退场的消息由客人的 GameInstance 携带至营地。
    void LeaveLocalDungeon(ADungeonRunController* Controller, const FText& Notice = FText::GetEmpty())
    {
        if (!Controller || !Controller->IsLocalController())
        {
            return;
        }
        ULocalPlayer* LocalPlayer = Controller->GetLocalPlayer();
        UGameInstance* Instance = LocalPlayer ? LocalPlayer->GetGameInstance() : nullptr;
        if (auto* Rooms = Instance ? Instance->GetSubsystem<URoomSubsystem>() : nullptr)
        {
            Rooms->LeaveRoomWithNotice(Notice);
        }
    }
} // namespace

void ADungeonRunController::NotifyPerfectDodge()
{
    const auto* World = GetWorld();
    const auto* Director = ADungeonRunDirector::Find(World);
    const auto* State = World ? World->GetGameState() : nullptr;
    if (!HasAuthority() || !State || !Director || !RunView.RunId.IsValid() || RunView.RunId != Director->RunId)
    {
        return;
    }
    // 联机闪避使用个人短收招。提示与房间服务消息分别保留，客人只收到自己的视图。
    constexpr double NoticeSeconds = 1.5;
    RunView.PerfectDodgeNoticeUntil = State->GetServerWorldTimeSeconds() + NoticeSeconds;
    ForceNetUpdate();
}

bool ADungeonRunController::HasRecentPerfectDodge() const
{
    const auto* World = GetWorld();
    const auto* Director = ADungeonRunDirector::Find(World);
    const auto* State = World ? World->GetGameState() : nullptr;
    const auto* Avatar = Cast<ADungeonPlayerCharacter>(GetPawn());
    return State && Director && Avatar && !Avatar->IsDungeonDowned() && RunView.RunId.IsValid() &&
           RunView.RunId == Director->RunId && RunView.PerfectDodgeNoticeUntil > State->GetServerWorldTimeSeconds();
}

// 选择和进度随控制器保留，角色倒地和重新生成无需补装效果。
ADungeonRunController::ADungeonRunController()
{
    Augments = CreateDefaultSubobject<UDungeonAugmentComponent>(TEXT("DungeonAugments"));
}

// 旅行时清理局内状态，目的地导演将发布新的局身份。
void ADungeonRunController::PostSeamlessTravel()
{
    Super::PostSeamlessTravel();
    PreparedCharacter.Invalidate();
    AdmittedCharacter.Invalidate();
    ProtectedUsed.Reset();
    // 无缝旅行复用控制器。清空来源世界临时值，下一层入场时从同一代安全点恢复。
    ExpeditionQuests = {};
    ObserveAugmentRun({});
}

// 选档身份以进入本局时的本机档案为准。只复制稳定标识，本机永久档不交给房主。
void ADungeonRunController::ObserveLocalCartographerProfile(FGuid RunId)
{
    if (!IsLocalController() || !RunId.IsValid() || LocalProfileRun == RunId)
    {
        return;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || !Game->SelectedCharacterId.IsValid())
    {
        return;
    }
    LocalProfileRun = RunId;
    LocalProfileCharacter = Game->SelectedCharacterId;
    CartographerError = FText::GetEmpty();
    int32 SavedSeed = 0;
    bLocalCartographerRescued = ExpeditionCamp::FindChart(*Game, SavedSeed, CartographerError);
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    const FGuid Expedition = Director ? Director->ExpeditionId : FGuid{};
    FText Error;
    const bool bEarlierChart = ExpeditionCamp::HasResident(*Game, TEXT("Cartographer"), Error, Expedition);
    const bool bEarlierSmith = ExpeditionCamp::HasResident(*Game, TEXT("Smith"), Error, Expedition);
    const auto* Camp = ExpeditionCamp::ReadServices(*Game, Error);
    TrackedCampBuild = CampWorkshop::ReadTrackedBuild(Camp, Game->GetSelectedProfession());
    ServerBindCartographerProfile(RunId, LocalProfileCharacter, bEarlierChart, bEarlierSmith,
                                  Camp && Camp->RescueOrigins.Contains(TEXT("RuneTutor")));
}

// 同一连接每局只能绑定一个角色。即使 RPC 晚于队友交互，也可补发先前在场时取得的授权。
void ADungeonRunController::ServerBindCartographerProfile_Implementation(FGuid RunId, FGuid CharacterId,
                                                                         bool bEarlierChart, bool bEarlierSmith,
                                                                         bool bTutor)
{
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (!Director || !RunId.IsValid() || Director->RunId != RunId || !CharacterId.IsValid() ||
        BoundProfileRun == RunId || (AdmittedCharacter.IsValid() && AdmittedCharacter != CharacterId))
    {
        return;
    }
    BoundProfileRun = RunId;
    BoundProfileCharacter = CharacterId;
    bQuestChart = bEarlierChart;
    bQuestSmith = bEarlierSmith;
    bQuestTutor = bTutor;
    if (AuthorizedRescueRun == RunId)
    {
        ClientConfirmCartographerRescue(RunId, CharacterId, AuthorizedRescueSeed);
    }
}

// 服务端记录的是到场并获准的事实。实际落盘只能由这位成员的本机完成，失败允许手动重试。
void ADungeonRunController::AuthorizeCartographerRescue(FGuid RunId, int32 LayoutSeed)
{
    if (!HasAuthority() || !RunId.IsValid())
    {
        return;
    }
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (Director && Director->ExpeditionId.IsValid())
    {
        auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
        FText Error;
        if (!Session || !Session->AdvanceCampQuest(PreparedCharacter, TEXT("Cartographer"), 0, Error))
        {
            RunView.Message = Error.ToString();
            return;
        }
    }
    AuthorizedRescueRun = RunId;
    AuthorizedRescueSeed = LayoutSeed;
    if (BoundProfileRun == RunId)
    {
        ClientConfirmCartographerRescue(RunId, BoundProfileCharacter, LayoutSeed);
    }
}

// 延迟到达的资格必须仍属于原局、原档。成功后只显示本机持久化结果；重复 F 不重复写盘。
void ADungeonRunController::ClientConfirmCartographerRescue_Implementation(FGuid RunId, FGuid CharacterId,
                                                                           int32 LayoutSeed)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (!IsLocalController() || !Game || !Director || !RunId.IsValid() || Director->RunId != RunId ||
        RunView.RunId != RunId || LocalProfileRun != RunId || LocalProfileCharacter != CharacterId ||
        Game->SelectedCharacterId != CharacterId || bLocalCartographerRescued)
    {
        return;
    }
    CartographerError = FText::GetEmpty();
    bLocalCartographerRescued =
        ExpeditionCamp::RecordCartographerRescue(*Game, LayoutSeed, CartographerError, Director->ExpeditionId);
}

// 该提示来自当前角色的真实读写结果。已登记的角色仍可帮助在场队友。
FText ADungeonRunController::GetCartographerHint(bool bNearby) const
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || !LocalProfileCharacter.IsValid() || Game->SelectedCharacterId != LocalProfileCharacter ||
        LocalProfileRun != RunView.RunId)
    {
        return NSLOCTEXT("DungeonRun", "CartographerNeedsSlot", "绘图师 · 从角色存档出征可永久找回");
    }
    if (bLocalCartographerRescued)
    {
        return bNearby ? UExpeditionLocalSettings::FormatInteractionText(NSLOCTEXT(
                             "DungeonRun", "CartographerFoundNear", "绘图师已在营地登记 · {Interact} 帮助在场队友"))
                       : NSLOCTEXT("DungeonRun", "CartographerFound", "绘图师已在营地登记");
    }
    if (!CartographerError.IsEmpty())
    {
        return FText::Format(NSLOCTEXT("DungeonRun", "CartographerRetry", "绘图师 · {0} · 靠近后按 {1} 重试"),
                             CartographerError, UExpeditionLocalSettings::GetInteractionKey().GetDisplayName(false));
    }
    return UExpeditionLocalSettings::FormatInteractionText(
        bNearby ? NSLOCTEXT("DungeonRun", "CartographerRescue", "{Interact} 找回绘图师 · 在场队友也可永久登记")
                : NSLOCTEXT("DungeonRun", "CartographerApproach", "绘图师在房间中央等候 · 靠近后按 {Interact}"));
}

void ADungeonRunController::ObserveAugmentRun(FGuid RunId)
{
    ObserveRuneRun(RunId);
    Augments->ObserveRun(RunId);
}

int32 ADungeonRunController::HandleAugmentRoomClear(FGuid RunId, FName Room, int32 ClearedRooms)
{
    return Augments->HandleRoomClear(RunId, Room, ClearedRooms);
}

void ADungeonRunController::ConfirmAugmentCoins(int32 Coins)
{
    Augments->ConfirmCoinBonus(Coins);
}

void ADungeonRunController::NotifyAugmentKill(FName VictimRoom, bool bElite)
{
    Augments->RecordKill(VictimRoom, bElite);
}

const FDungeonAugmentView& ADungeonRunController::GetAugmentView() const
{
    return Augments->GetView();
}

// UI 提交它实际展示的候选身份，避免复制晚到时领取同槽位的另一张卡。
void ADungeonRunController::RequestAugmentChoice(FGuid OfferRun, int32 OfferSerial, FName CardId)
{
    ServerChooseAugment(OfferRun, OfferSerial, CardId);
}

// 与当前导演核对局和安全阶段，再由组件校验冻结的卡片。
void ADungeonRunController::ServerChooseAugment_Implementation(FGuid OfferRun, int32 OfferSerial, FName CardId)
{
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (Director && Director->RunId == OfferRun && Director->Phase == EDungeonRunPhase::Exploring &&
        Director->CanPlayerAct(this))
    {
        Augments->TryChoose(OfferRun, OfferSerial, CardId);
    }
}

void ADungeonRunController::RequestAugmentReroll(FGuid OfferRun, int32 OfferSerial)
{
    ServerRerollAugments(OfferRun, OfferSerial);
}

void ADungeonRunController::ServerRerollAugments_Implementation(FGuid OfferRun, int32 OfferSerial)
{
    if (auto* Director = ADungeonRunDirector::Find(GetWorld()))
    {
        Director->HandleAugmentReroll(this, OfferRun, OfferSerial);
    }
}

bool ADungeonRunController::TryRerollAugments(FGuid OfferRun, int32 OfferSerial, UDungeonRunEconomy& Economy)
{
    return Augments->TryReroll(OfferRun, OfferSerial, Economy);
}

// 刷新交互映射与局流程行动门禁，用本机角色血量和导演阶段更新音乐，并确保局内界面可见。
void ADungeonRunController::PlayerTick(float DeltaTime)
{
    // The local player may attach after SetupInputComponent (notably on a joining client).
    UpdateInteractionMapping();
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (Director && Director->RunId == RunView.RunId)
    {
        if (IsLocalController())
        {
            EExpeditionMusicStage Stage = EExpeditionMusicStage::Silence;
            switch (Director->Phase)
            {
            case EDungeonRunPhase::Exploring:
                Stage = EExpeditionMusicStage::Exploration;
                break;
            case EDungeonRunPhase::Encounter:
                Stage = Director->Rooms.IsValidIndex(Director->ActiveRoom) &&
                                Director->Rooms[Director->ActiveRoom].Role == EDungeonRoomRole::Boss
                            ? EExpeditionMusicStage::Guardian
                            : EExpeditionMusicStage::Encounter;
                break;
            case EDungeonRunPhase::Victory:
            case EDungeonRunPhase::Failed:
            case EDungeonRunPhase::Finished:
                Stage = EExpeditionMusicStage::Settlement;
                break;
            default:
                break;
            }
            if (auto* Audio = GetWorld()->GetSubsystem<UExpeditionAudioPreferences>())
            {
                const int32 Floor = Director->ExpeditionId.IsValid() ? Director->ExpeditionFloor : 0;
                Audio->SetMusicStage(Stage, Floor, DungeonMusicHealthFraction(GetPawn<ADungeonPlayerCharacter>()));
            }
        }
        ObserveLocalCartographerProfile(RunView.RunId);
        ObserveExpeditionMembership(RunView.RunId, Director->ExpeditionId);
    }
    const bool bHold = !Director || !Director->CanPlayerAct(this);
    if (IsLocalController() && bHold != bHoldingRunMovement)
    {
        // GenerationController owns a separate counter contribution.
        SetIgnoreMoveInput(bHold);
        bHoldingRunMovement = bHold;
    }
    UpdateActionBlock(bHold);
    Super::PlayerTick(DeltaTime);
    if (IsLocalController() && GetLocalPlayer() && GetNetMode() != NM_DedicatedServer)
    {
        if (!IsValid(RunWidget))
            RunWidget = CreateWidget<UDungeonRunWidget>(this, UDungeonRunWidget::StaticClass());
        if (RunWidget && !RunWidget->IsInViewport())
            RunWidget->AddToPlayerScreen(100);
    }
}

// 回收交互绑定、映射、界面和本控制器贡献的移动及能力门禁。
void ADungeonRunController::EndPlay(EEndPlayReason::Type Reason)
{
    ObserveRuneRun({});
    GetWorldTimerManager().ClearTimer(HostLeaveTimer);
    if (auto* Input = InteractionInput.Get())
        Input->RemoveBindingByHandle(InteractionBindingHandle);
    InteractionInput.Reset();
    if (auto* Subsystem = InteractionSubsystem.Get(); Subsystem && InteractionContext)
        Subsystem->RemoveMappingContext(InteractionContext);
    InteractionSubsystem.Reset();
    if (RunWidget)
    {
        RunWidget->RemoveFromParent();
        RunWidget = nullptr;
    }
    if (bHoldingRunMovement)
    {
        SetIgnoreMoveInput(false);
        bHoldingRunMovement = false;
    }
    UpdateActionBlock(false);
    Super::EndPlay(Reason);
}

// 保留父类输入绑定，为交互键创建动作、映射和可回收绑定。
void ADungeonRunController::SetupInputComponent()
{
    if (auto* Previous = InteractionInput.Get())
        Previous->RemoveBindingByHandle(InteractionBindingHandle);
    InteractionInput.Reset();
    Super::SetupInputComponent();
    auto* Input = Cast<UEnhancedInputComponent>(InputComponent);
    if (!Input)
        return;
    if (!InteractionAction)
    {
        InteractionAction = NewObject<UInputAction>(this, TEXT("DungeonInteractionAction"));
        InteractionAction->ValueType = EInputActionValueType::Boolean;
        InteractionAction->bConsumeInput = false;
    }
    if (!InteractionContext)
    {
        InteractionContext = NewObject<UInputMappingContext>(this, TEXT("DungeonInteractionContext"));
    }
    InteractionBindingHandle =
        Input->BindAction(InteractionAction, ETriggerEvent::Started, this, &ThisClass::InteractNearest).GetHandle();
    InteractionInput = Input;
    UpdateInteractionMapping();
}

// 本地玩家就绪或变化时迁移交互映射，以高于基础映射的优先级注册。
void ADungeonRunController::UpdateInteractionMapping()
{
    if (!InteractionContext)
        return;
    auto* Desired = IsLocalController() && GetLocalPlayer()
                        ? ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer())
                        : nullptr;
    if (InteractionSubsystem.Get() != Desired)
    {
        if (auto* Previous = InteractionSubsystem.Get())
            Previous->RemoveMappingContext(InteractionContext);
        InteractionSubsystem = Desired;
    }
    if (Desired)
    {
        const FKey Key = UExpeditionLocalSettings::GetInteractionKey();
        if (Key != BoundInteractionKey)
        {
            Desired->RemoveMappingContext(InteractionContext);
            InteractionContext->UnmapAllKeysFromAction(InteractionAction);
            InteractionContext->MapKey(InteractionAction, Key);
            BoundInteractionKey = Key;
        }
    }
    // 基础角色映射优先级为零，此上下文只负责本地交互键。
    if (Desired && !Desired->HasMappingContext(InteractionContext))
        Desired->AddMappingContext(InteractionContext, 1);
}
// 注册本类需要复制的状态，同时保留父类复制字段。
void ADungeonRunController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ADungeonRunController, RunView);
}
// 为房间交互附带当前局标识并发送服务器请求。
void ADungeonRunController::RequestRoomInteraction(FName RoomId, EDungeonInteraction Action, int32 OfferIndex)
{
    if (IsLocalController() || HasAuthority())
    {
        if (Action == EDungeonInteraction::Exit || Action == EDungeonInteraction::Descend)
        {
            if (const auto* Director = ADungeonRunDirector::Find(GetWorld()))
            {
                OfferIndex = Director->ExitVoteRevision;
            }
        }
        ServerRoomInteraction(RunView.RunId, RoomId, Action, OfferIndex);
    }
}

// 将交互交给局内导演进行权威校验与执行。
void ADungeonRunController::ServerRoomInteraction_Implementation(FGuid RequestRunId, FName RoomId,
                                                                 EDungeonInteraction Action, int32 OfferIndex)
{
    if (auto* Director = ADungeonRunDirector::Find(GetWorld()))
        Director->HandleInteraction(this, RequestRunId, RoomId, Action, OfferIndex);
}

// 退房时把个人收据的本机错误交给房间子系统，由目的地的营地界面显示。
void ADungeonRunController::ClientReturnFromDungeon_Implementation()
{
    LeaveLocalDungeon(this, SettlementRetryNotice);
}

// 根据当前房间角色发送宝箱、休息或胜利出口交互。
void ADungeonRunController::InteractNearest()
{
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (!Director || !RunView.bCanInteract || !Director->CanPlayerAct(this))
        return;
    const auto* Room = Director->Rooms.FindByPredicate(
        [this](const FDungeonRoomProgress& Entry)
        {
            return Entry.RoomId == RunView.CurrentRoom;
        });
    if (!Room)
        return;
    if (Director->Rooms.IsValidIndex(Director->CartographerRoom) &&
        Director->Rooms[Director->CartographerRoom].RoomId == Room->RoomId &&
        Director->IsCartographerAvailable(Director->CartographerRoom))
    {
        RequestRoomInteraction(Room->RoomId, EDungeonInteraction::RescueCartographer);
        return;
    }
    switch (Room->Role)
    {
    case EDungeonRoomRole::Treasure:
        RequestRoomInteraction(Room->RoomId, EDungeonInteraction::ClaimTreasure);
        break;
    case EDungeonRoomRole::Rest:
        RequestRoomInteraction(Room->RoomId, EDungeonInteraction::Rest);
        break;
    case EDungeonRoomRole::Boss:
        if (Director->Phase == EDungeonRunPhase::Victory)
            RequestRoomInteraction(Room->RoomId, EDungeonInteraction::Exit);
        break;
    default:
        break; // Nearby merchant stock is shown as three explicit purchase buttons.
    }
}

// 仅在胜利、结束或失败阶段允许本地离开房间。
void ADungeonRunController::ReturnToMenu()
{
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (Director && (Director->Phase == EDungeonRunPhase::Victory || Director->Phase == EDungeonRunPhase::Finished ||
                     Director->Phase == EDungeonRunPhase::Failed))
    {
        ConfirmReturnToCamp();
    }
}

// 中途退场只结束本机参与。监听房主是会话所有者，先经各队员自己的控制器发送通知再关闭会话。
void ADungeonRunController::ConfirmReturnToCamp(FText* SaveFailure, bool bDiscardUncommitted)
{
    if (!IsLocalController() || bReturningPartyToCamp)
    {
        return;
    }
    bool bNotifiedGuest = false;
    auto* Director = ADungeonRunDirector::Find(GetWorld());
    // 旧确认不能跨越保存状态变化。只离开当前世界，不放弃票据，也不触发撤离或战败结算。
    if (bDiscardUncommitted && (!HasAuthority() || !Director || Director->BlockedAutosave == EExpeditionAutosave::None))
    {
        return;
    }
    if (HasAuthority() && Director)
    {
        FText Error;
        if (!bDiscardUncommitted && !Director->SaveBeforeCamp(Error))
        {
            RunView.Message = Error.ToString();
            // 未开始旅行，也没有向客人发退房通知。保留 HUD 的确认区，让房主可重试或取消。
            if (SaveFailure)
            {
                *SaveFailure = Error.IsEmpty() ? FText::FromString(TEXT("无法提交安全点。")) : Error;
            }
            return;
        }
    }
    // 单机的 OpenLevel 同样要等到帧末。先挡住这一帧排队的重试，防止“不保存”之后仍写入。
    bReturningPartyToCamp = HasAuthority();
    if (GetNetMode() == NM_ListenServer)
    {
        // 只按房主已确认的记录判断能否续局。明确不保存时仍指向原来的安全点。
        const auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
        const auto* Record = Session ? Session->Current() : nullptr;
        const bool bSavedForResume = Director && Record && Record->Expedition == Director->ExpeditionId &&
                                     Record->Outcome == EExpeditionOutcome::Active && Record->Floor.Revision > 0;
        // 客人会在房主的旅行定时器触发前离开。
        for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Guest = Cast<ADungeonRunController>(It->Get());
            if (Guest && !Guest->IsLocalController())
            {
                Guest->ClientHostLeftExpedition(bSavedForResume);
                bNotifiedGuest = true;
            }
        }
    }
    if (!bNotifiedGuest)
    {
        LeaveLocalDungeon(this, SettlementRetryNotice);
        return;
    }
    GetWorldTimerManager().SetTimer(HostLeaveTimer,
                                    FTimerDelegate::CreateWeakLambda(this,
                                                                     [this]()
                                                                     {
                                                                         LeaveLocalDungeon(this, SettlementRetryNotice);
                                                                     }),
                                    1.f, false);
}

// 客人立即按正常退房流程离开。网络先行中断时，房间子系统仍会给出断开连接的反馈。
void ADungeonRunController::ClientHostLeftExpedition_Implementation(bool bSavedForResume)
{
    if (!SettlementRetryNotice.IsEmpty())
    {
        LeaveLocalDungeon(this, SettlementRetryNotice);
        return;
    }
    LeaveLocalDungeon(
        this, bSavedForResume ? NSLOCTEXT("DungeonRun", "HostSavedCampNotice",
                                          "房主已返回营地，最近的安全点已保留。加入原房主的大厅可继续远征。")
                              : NSLOCTEXT("DungeonRun", "HostLeftCampNotice", "房主已返回营地，本次联机远征已结束。"));
}

// 迁移局流程持有的输入标签贡献，解除时只回收自身添加的计数。
void ADungeonRunController::UpdateActionBlock(bool bBlocked)
{
    auto* Desired = bBlocked ? UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(GetPawn()) : nullptr;
    if (BlockedASC.Get() == Desired)
        return;
    if (auto* Previous = BlockedASC.Get())
        Previous->RemoveLooseGameplayTags(DungeonRunInputTags());
    BlockedASC = Desired;
    if (Desired)
        Desired->AddLooseGameplayTags(DungeonRunInputTags());
}
