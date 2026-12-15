/**
 * 调用链、网络与生命周期契约（2026-11-06）
 * 作用域：UGameInstanceSubsystem，由引擎随每个GameInstance创建/销毁；同一进程多个PIE实例各有一份，不是跨进程单例，普通地图旅行期间仍存活。
 * 主链路：模式/房间UI -> CreateRoom或JoinRoom -> OnlineSession异步完成委托 -> ServerTravel/ClientTravel -> LoadedMap更新本地房间流程状态。
 * 同步边界：子系统自身不复制。会话发现与连接走OnlineSubsystem；State/LastError及OnChanged是本地流程状态，不能当作服务端复制的大厅业务状态。
 * 生命周期：Initialize绑定引擎网络失败、旅行失败、地图加载及0.25秒Ticker；各会话操作保存委托句柄，完成/失败/超时移除。Deinitialize清除会话委托、发起会话销毁、解绑引擎事件和Ticker，防止旅行或退出后旧回调继续使用对象。
 */
#include "Online/RoomSubsystem.h"
#include "Online/RoomLobby.h"
#include "Camp/CampSanctuary.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Game/ExpeditionCamp.h"
#include "Game/CampSupplies.h"
#include "Game/MyGameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Kismet/KismetSystemLibrary.h"
#include "OnlineSubsystemUtils.h"
#include "Misc/SecureHash.h"
#include "Misc/PackageName.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/PendingNetGame.h"
#include "Containers/Ticker.h"
#include "UObject/UObjectGlobals.h"

#define LOCTEXT_NAMESPACE "LanRooms"
#if WITH_DEV_AUTOMATION_TESTS
void TickRoomNetworkProbe(URoomSubsystem* Rooms);
#endif
const FName URoomSubsystem::ProtocolKey(TEXT("ROOM_PROTOCOL"));
const FName URoomSubsystem::ContentVersionKey(TEXT("ROOM_CONTENT_VERSION"));
// 参与票据、安全点与终局回执改变了双方的 RPC 契约，两端必须使用同一协议。
// 个人远征视图和终局 RPC 增加委托字段。旧版本不能混连，磁盘存档仍按原内容版本读取。
// 大厅回复新增个人安全点清单。只升级联机协议，角色与远征日志的内容版本保持不变。
// 大厅开始复制真实角色及其地面引用。只拒绝旧联机端，继续读取原来的内容版本和安全点。
const FString URoomSubsystem::CurrentProtocol(TEXT("test25d-lan-v9"));
const FName URoomSubsystem::PasswordKey(TEXT("ROOM_PASSWORD_HASH"));
const FName URoomSubsystem::OpenKey(TEXT("ROOM_OPEN"));

// GameInstance初始化时绑定跨地图事件与核心Ticker；这些订阅的生命周期长于单个World，必须在Deinitialize按句柄解除。
void URoomSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    NetworkHandle = GEngine->OnNetworkFailure().AddUObject(this, &ThisClass::NetworkFailure);
    TravelHandle = GEngine->OnTravelFailure().AddUObject(this, &ThisClass::TravelFailure);
    MapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &ThisClass::LoadedMap);
    TickerHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &ThisClass::Tick), .25f);
}
// 先断开会话回调，再发起已有会话销毁；不等待销毁异步结果来维持本对象。随后移除全局引擎/地图委托和Ticker。
void URoomSubsystem::Deinitialize()
{
    ClearSessionDelegates();
    if (Sessions.IsValid() && Sessions->GetNamedSession(NAME_GameSession))
        Sessions->DestroySession(NAME_GameSession);
    if (GEngine)
    {
        GEngine->OnNetworkFailure().Remove(NetworkHandle);
        GEngine->OnTravelFailure().Remove(TravelHandle);
    }
    FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(MapHandle);
    FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
    Super::Deinitialize();
}
bool URoomSubsystem::IsValidPassword(const FString& P)
{
    if (P.Len() < 6 || P.Len() > 12)
        return false;
    for (TCHAR C : P)
        if (!((C >= '0' && C <= '9') || (C >= 'A' && C <= 'Z') || (C >= 'a' && C <= 'z')))
            return false;
    return true;
}
FString URoomSubsystem::PasswordFingerprint(const FString& P)
{
    // Discovery identifier, not an internet authentication scheme. Admission is checked again by the server.
    // 保持密码指纹算法稳定，发现旧版同密码房间时才能解释版本不相容。
    FTCHARToUTF8 Bytes(*(TEXT("test25d-lan-v1:") + P));
    return FSHA1::HashBuffer(Bytes.Get(), Bytes.Length()).ToString();
}
FString URoomSubsystem::GeneratePassword()
{
    return FString::Printf(TEXT("%06u"), GetTypeHash(FGuid::NewGuid()) % 1000000);
}
int32 URoomSubsystem::GetContentVersion()
{
    return GetDefault<URoomSubsystem>()->ExpeditionContentVersion;
}

FString URoomSubsystem::GetJoinVersionOptions()
{
    return FString::Printf(TEXT("?RoomProtocol=%s?RoomContentVersion=%d"), *CurrentProtocol, GetContentVersion());
}

bool URoomSubsystem::HasCompatibleJoinVersion(const FString& Options)
{
    // 对原始十进制文本做精确比较，拒绝空缺、前后缀和转换为零的无效输入。
    return GetContentVersion() > 0 &&
           UGameplayStatics::ParseOption(Options, TEXT("RoomProtocol")) == CurrentProtocol &&
           UGameplayStatics::ParseOption(Options, TEXT("RoomContentVersion")) == FString::FromInt(GetContentVersion());
}

TArray<int32> URoomSubsystem::MatchingRoomIndices(const TArray<FOnlineSessionSearchResult>& Results,
                                                  const FString& Password, bool* bOutVersionMismatch)
{
    TArray<int32> Matches;
    const FString Fingerprint = PasswordFingerprint(Password);
    bool bVersionMismatch = false;
    for (int32 I = 0; I < Results.Num(); ++I)
    {
        const auto& R = Results[I];
        FString Protocol, Hash;
        bool Open = false;
        R.Session.SessionSettings.Get(PasswordKey, Hash);
        R.Session.SessionSettings.Get(OpenKey, Open);
        if (Hash != Fingerprint || !Open || R.Session.NumOpenPublicConnections <= 0)
        {
            continue;
        }
        int32 Version = 0;
        R.Session.SessionSettings.Get(ProtocolKey, Protocol);
        R.Session.SessionSettings.Get(ContentVersionKey, Version);
        if (Protocol == CurrentProtocol && Version > 0 && Version == GetContentVersion())
        {
            Matches.Add(I);
        }
        else
        {
            bVersionMismatch = true;
        }
    }
    if (bOutVersionMismatch)
    {
        *bOutVersionMismatch = bVersionMismatch;
    }
    return Matches;
}
bool URoomSubsystem::HasSelection() const
{
    const auto* GI = Cast<UMyGameInstance>(GetGameInstance());
    return GI && !GI->LoadSlotName.IsEmpty() && !SelectedPlayerName.IsEmpty() && !DefaultMap.IsNull();
}
void URoomSubsystem::ConfigureSelection(const FString& PlayerName, const TSoftObjectPtr<UWorld>& Map)
{
    SelectedPlayerName = PlayerName.Left(24);
    DefaultMap = Map;
    bReturnToMode = false;
    ClearError();
}
FString URoomSubsystem::GetDefaultMapPackage() const
{
    return FSoftObjectPath(UWorld::RemovePIEPrefix(DefaultMap.ToSoftObjectPath().ToString())).GetLongPackageName();
}
bool URoomSubsystem::IsBusy() const
{
    return State != ERoomFlowState::Idle && State != ERoomFlowState::InLobby;
}
// 记录本地状态及墙钟截止时间，并广播OnChanged供本地UI刷新；此广播不跨网络。
void URoomSubsystem::SetState(ERoomFlowState NewState, double Timeout)
{
    State = NewState;
    Deadline = Timeout > 0 ? FPlatformTime::Seconds() + Timeout : 0;
    OnChanged.Broadcast();
}
void URoomSubsystem::ClearError()
{
    LastError = FText::GetEmpty();
    OnChanged.Broadcast();
}
void URoomSubsystem::Fail(const FText& Message, bool bKeepLobby)
{
    LastError = Message;
    SetState(bKeepLobby ? ERoomFlowState::InLobby : ERoomFlowState::Idle);
}
bool URoomSubsystem::EnsureSessions()
{
    if (!Sessions.IsValid() && GetWorld())
        Sessions = Online::GetSessionInterface(GetWorld(), FName(TEXT("NULL")));
    if (!Sessions.IsValid())
    {
        Fail(LOCTEXT("Unavailable", "局域网联机服务不可用，请重新启动游戏。"));
        return false;
    }
    return true;
}
// 集中解除已登记的OnlineSession委托；切换操作、失败和退出都调用，避免旧操作完成后误推进新流程。
void URoomSubsystem::ClearSessionDelegates()
{
    if (!Sessions.IsValid())
        return;
    Sessions->ClearOnCreateSessionCompleteDelegate_Handle(CreateHandle);
    Sessions->ClearOnFindSessionsCompleteDelegate_Handle(FindHandle);
    Sessions->ClearOnJoinSessionCompleteDelegate_Handle(JoinHandle);
    Sessions->ClearOnUpdateSessionCompleteDelegate_Handle(UpdateHandle);
    Sessions->ClearOnDestroySessionCompleteDelegate_Handle(DestroyHandle);
    CreateHandle.Reset();
    FindHandle.Reset();
    JoinHandle.Reset();
    UpdateHandle.Reset();
    DestroyHandle.Reset();
}
bool URoomSubsystem::CanUseLegacyCharacter()
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    if (Game && !FExpeditionRecovery::IsCharacterFree(Game->SelectedCharacterId, Error))
    {
        Fail(Error);
        return false;
    }
    return true;
}

void URoomSubsystem::StartSinglePlayer()
{
    if (IsBusy())
        return;
    if (!HasSelection())
    {
        Fail(LOCTEXT("SelectSave", "请先选择一个有效存档。"));
        return;
    }
    if (!CanUseLegacyCharacter())
    {
        return;
    }
    bSwordShieldTrial = false;
    bStanderTrial = false;
    ClearError();
    DestroyThen(EAfterDestroy::Single);
}
void URoomSubsystem::StartSingleExpedition()
{
    BeginSingleExpedition({});
}

bool URoomSubsystem::PrepareDeparture(FGuid ResumeId, int32 Floor, bool bInLobby)
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    const auto* Ticket = Game ? UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Error) : nullptr;
    if (!Game || !Game->SelectedCharacterId.IsValid() || !Error.IsEmpty() ||
        (Ticket && !Ticket->bClosed && Ticket->Expedition != ResumeId))
    {
        Fail(Error.IsEmpty() ? LOCTEXT("ResolveTicket", "请先选择角色，或在远征记录中处理该角色已有的远征。") : Error, bInLobby);
        return false;
    }
    PendingExpeditionId = ResumeId.IsValid() ? ResumeId : FGuid::NewGuid();
    const auto* Journal = ResumeId.IsValid() ? UExpeditionSessionSubsystem::ReadJournal(ResumeId) : nullptr;
    if (ResumeId.IsValid() && (!Journal || !ExpeditionMemberIdentity::CheckLocalHost(*Game, *Journal, Error)))
    {
        Fail(Error.IsEmpty() ? LOCTEXT("MissingExpeditionJournal", "无法读取原房主日志。") : Error, bInLobby);
        return false;
    }
    if (bInLobby)
    {
        for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            const auto* Guest = Cast<ARoomLobbyController>(It->Get());
            if (Guest && !Guest->IsLocalController() && !Guest->MatchesExpeditionRoster(PendingExpeditionId, Journal))
            {
                Fail(LOCTEXT("WrongReadyCharacter", "队员的角色或活动远征不匹配。请先处理原远征记录，再用正确的角色准备。"), true);
                return false;
            }
        }
    }
    PendingExpeditionFloor = Floor;
    bResumeExpedition = ResumeId.IsValid();
    return true;
}

void URoomSubsystem::ResumeExpedition()
{
    if (IsBusy() || !GetWorld() || GetWorld()->GetNetMode() == NM_Client)
    {
        return;
    }
    const bool bLobby = State == ERoomFlowState::InLobby;
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    const auto* Ticket = Game ? UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Error) : nullptr;
    const auto* Journal = Ticket && Ticket->bHost && !Ticket->bClosed
                              ? UExpeditionSessionSubsystem::ReadJournal(Ticket->Expedition) : nullptr;
    auto* Lobby = bLobby ? GetWorld()->GetGameState<ARoomLobbyGameState>() : nullptr;
    if (!Journal || Journal->Outcome != EExpeditionOutcome::Active ||
        Journal->PartySize != (Lobby ? Lobby->PlayerArray.Num() : 1))
    {
        Fail(Error.IsEmpty() ? LOCTEXT("ResumeParty", "请使用原房主角色，并召齐原远征队员后继续。") : Error, bLobby);
        return;
    }
    const int32 Floor = Journal->DestinationFloor ? Journal->DestinationFloor : Journal->Floor.Number;
    const int32 Seed = Journal->DestinationFloor ? Journal->DestinationSeed : Journal->Floor.Seed;
    if (bLobby)
    {
        // 续局难度由原日志固定。恢复原选择后等待队友重新确认。
        if (Lobby && Lobby->bVeteranBounty != Journal->Floor.Content.bVeteranBounty)
        {
            Lobby->SelectBountyMode(Game->GetFirstLocalPlayerController(), Journal->Floor.Content.bVeteranBounty);
            Fail(LOCTEXT("ResumeBountyMode", "已恢复原远征的难度，请队员重新准备后继续。"), true);
            return;
        }
        BeginRoomExpedition(Seed, Journal->Expedition, Floor);
    }
    else
    {
        BeginSingleExpedition(Seed, Journal->Expedition, Floor);
    }
}

void URoomSubsystem::BeginSingleExpedition(TOptional<int32> ChartSeed, FGuid ResumeId, int32 Floor, bool bVeteran)
{
    if (IsBusy() || State == ERoomFlowState::InLobby)
    {
        return;
    }
    if (!HasSelection())
    {
        Fail(LOCTEXT("SelectExpeditionSave", "请先选择出征的角色。"));
        return;
    }
    if (!FPackageName::DoesPackageExist(ExpeditionDeparture::MapPackage))
    {
        Fail(LOCTEXT("MissingExpeditionMap", "缺少远征地图，请检查游戏资源。"));
        return;
    }
    if (!PrepareDeparture(ResumeId, Floor, false))
    {
        return;
    }
    PendingChartSeed = ChartSeed;
    bPendingVeteran = bVeteran;
    ClearError();
    DestroyThen(EAfterDestroy::SingleExpedition);
}

void URoomSubsystem::StartChartExpedition()
{
    if (IsBusy() || !GetWorld() || GetWorld()->GetNetMode() == NM_Client)
    {
        return;
    }
    const bool bInLobby = State == ERoomFlowState::InLobby;
    if (bInLobby && !bHosting)
    {
        return;
    }
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    FText Error;
    int32 Seed = 0;
    // 按钮显示的是进入对话时的快照。提交时从当前所选角色再读一次，避免跨角色使用旧图。
    if (!Game || !ExpeditionCamp::FindChart(*Game, Seed, Error))
    {
        Fail(Error.IsEmpty() ? LOCTEXT("NoChart", "请先在远征中找回绘图师。") : Error, bInLobby);
        return;
    }
    if (bInLobby)
    {
        BeginRoomExpedition(Seed);
    }
    else if (GetWorld()->GetNetMode() == NM_Standalone)
    {
        BeginSingleExpedition(Seed);
    }
}

// 固定支路图只复用普通远征的种子入口。大厅难度不能在其他成员准备后被悄悄改变。
void URoomSubsystem::StartBranchExpedition()
{
    if (IsBusy() || !GetWorld() || GetWorld()->GetNetMode() == NM_Client)
    {
        return;
    }
    const bool bInLobby = State == ERoomFlowState::InLobby;
    auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    const auto* Lobby = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (!Game || (bInLobby && (!bHosting || !Lobby || !Lobby->CanManage(Game->GetFirstLocalPlayerController()))) ||
        (!bInLobby && (State != ERoomFlowState::Idle || GetWorld()->GetNetMode() != NM_Standalone)))
    {
        return;
    }
    if (bInLobby && Lobby->bVeteranBounty)
    {
        Fail(LOCTEXT("BranchNormalOnly", "请先取消悬赏勘测，再选择支路图。"), true);
        return;
    }
    if (!CampSupplies::HasBranchChart(*Game))
    {
        Fail(LOCTEXT("BranchNotOwned", "请先找回绘图师，在整备与居民商品中兑换支路图。"), bInLobby);
        return;
    }
    if (bInLobby)
    {
        BeginRoomExpedition(CampSupplies::BranchSeed);
    }
    else
    {
        BeginSingleExpedition(CampSupplies::BranchSeed);
    }
}

void URoomSubsystem::ChooseVeteranChart()
{
    if (IsBusy() || !GetWorld() || GetWorld()->GetNetMode() == NM_Client)
    {
        return;
    }
    auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    const bool bLobby = State == ERoomFlowState::InLobby;
    auto* Lobby = bLobby ? GetWorld()->GetGameState<ARoomLobbyGameState>() : nullptr;
    if (bLobby && (!bHosting || !Lobby || !Game || !Lobby->CanManage(Game->GetFirstLocalPlayerController())))
    {
        return;
    }
    if (Lobby && Lobby->bVeteranBounty)
    {
        Lobby->SelectBountyMode(Game->GetFirstLocalPlayerController(), false);
        return;
    }
    FText Error;
    int32 Seed = 0;
    const auto* Ticket = Game ? UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Error) : nullptr;
    if (!Ticket || !Ticket->bClosed || !Ticket->CanLeadBounty() || !ExpeditionCamp::FindChart(*Game, Seed, Error))
    {
        Fail(Error.IsEmpty() ? LOCTEXT("VeteranLocked", "请先找回绘图师，完成第二层守关撤离并结算当前远征。") : Error, bLobby);
        return;
    }
    if (Lobby)
    {
        Lobby->SelectBountyMode(Game->GetFirstLocalPlayerController(), true);
    }
    else
    {
        BeginSingleExpedition(Seed, {}, 1, true);
    }
}

void URoomSubsystem::LeaveCamp(bool bQuitGame)
{
    if (State != ERoomFlowState::Idle || !GetWorld() || GetWorld()->GetNetMode() != NM_Standalone)
    {
        return;
    }
    if (!bQuitGame && !FPackageName::DoesPackageExist(TEXT("/Game/levels/MainMenu")))
    {
        Fail(LOCTEXT("TitleMissing", "无法找到标题地图，请检查游戏资源。"));
        return;
    }
    ClearError();
    DestroyThen(bQuitGame ? EAfterDestroy::Quit : EAfterDestroy::Title);
}
void URoomSubsystem::StartSwordShieldTrial()
{
    if (IsBusy() || State == ERoomFlowState::InLobby)
        return;
    if (!HasSelection())
    {
        Fail(LOCTEXT("SelectSwordSave", "请先选择一个有效存档。"));
        return;
    }
    if (!CanUseLegacyCharacter())
    {
        return;
    }
    bSwordShieldTrial = true;
    bStanderTrial = false;
    ClearError();
    DestroyThen(EAfterDestroy::Single);
}
#if WITH_DEV_AUTOMATION_TESTS
void URoomSubsystem::StartStanderTrial()
{
    if (IsBusy() || State == ERoomFlowState::InLobby)
        return;
    if (!HasSelection())
    {
        Fail(LOCTEXT("SelectStanderSave", "请先选择一个有效存档。"));
        return;
    }
    if (!CanUseLegacyCharacter())
    {
        return;
    }
    bSwordShieldTrial = false;
    bStanderTrial = true;
    ClearError();
    DestroyThen(EAfterDestroy::Single);
}
#endif
void URoomSubsystem::CreateRoom()
{
    if (IsBusy() || State == ERoomFlowState::InLobby)
        return;
    if (!HasSelection())
    {
        Fail(LOCTEXT("SelectSave", "请先选择一个有效存档。"));
        return;
    }
    if (!EnsureSessions())
        return;
    ClearError();
    PendingPassword = GeneratePassword();
    DestroyThen(EAfterDestroy::Create);
}
void URoomSubsystem::JoinRoom(const FString& Password)
{
    if (IsBusy() || State == ERoomFlowState::InLobby)
        return;
    if (!IsValidPassword(Password))
    {
        Fail(LOCTEXT("PasswordFormat", "房间密码需要 6–12 位字母或数字，区分大小写。"));
        return;
    }
    if (!HasSelection())
    {
        Fail(LOCTEXT("SelectSave", "请先选择一个有效存档。"));
        return;
    }
    if (!EnsureSessions())
        return;
    ClearError();
    PendingPassword = Password;
    DestroyThen(EAfterDestroy::Search);
}
void URoomSubsystem::DestroyThen(EAfterDestroy Next)
{
    AfterDestroy = Next;
    ClearSessionDelegates();
    if (Sessions.IsValid() && Sessions->GetNamedSession(NAME_GameSession))
    {
        SetState(ERoomFlowState::Leaving, 12);
        DestroyHandle = Sessions->AddOnDestroySessionCompleteDelegate_Handle(
            FOnDestroySessionCompleteDelegate::CreateUObject(this, &ThisClass::Destroyed));
        if (!Sessions->DestroySession(NAME_GameSession))
            Destroyed(NAME_GameSession, false);
    }
    else
        ContinueAfterDestroy();
}
void URoomSubsystem::Destroyed(FName Name, bool bSuccess)
{
    if (Name != NAME_GameSession)
        return;
    Sessions->ClearOnDestroySessionCompleteDelegate_Handle(DestroyHandle);
    DestroyHandle.Reset();
    if (!bSuccess && AfterDestroy != EAfterDestroy::Return)
    {
        AfterDestroy = EAfterDestroy::None;
        Fail(LOCTEXT("CloseFailed", "旧房间尚未关闭，请稍后重试。"));
        return;
    }
    ContinueAfterDestroy();
}
void URoomSubsystem::ContinueAfterDestroy()
{
    const EAfterDestroy Next = AfterDestroy;
    AfterDestroy = EAfterDestroy::None;
    bHosting = false;
    bAcceptingPlayers = false;
    HostPassword.Reset();
    switch (Next)
    {
    case EAfterDestroy::Create:
        BeginCreate();
        break;
    case EAfterDestroy::Search:
        BeginSearch();
        break;
    case EAfterDestroy::Single:
        OpenSinglePlayer();
        break;
    case EAfterDestroy::SingleExpedition:
        bReturnToMode = false;
        SetState(ERoomFlowState::Starting, 30);
        UGameplayStatics::OpenLevel(this, FName(ExpeditionDeparture::MapPackage), true,
                                    ExpeditionDeparture::MakeOptions(1, PendingChartSeed, PendingExpeditionId, PendingExpeditionFloor, bResumeExpedition, bPendingVeteran));
        PendingChartSeed.Reset();
        break;
    case EAfterDestroy::Title:
        bReturnToMode = false;
        SetState(ERoomFlowState::Idle);
        UGameplayStatics::OpenLevel(this, TEXT("/Game/levels/MainMenu"), true);
        break;
    case EAfterDestroy::Quit:
        bReturnToMode = false;
        SetState(ERoomFlowState::Idle);
        UKismetSystemLibrary::QuitGame(this, GetGameInstance()->GetFirstLocalPlayerController(), EQuitPreference::Quit,
                                       false);
        break;
    case EAfterDestroy::Return:
        OpenLoadMenu();
        break;
    default:
        SetState(ERoomFlowState::Idle);
    }
}
void URoomSubsystem::BeginCreate()
{
    if (GetContentVersion() <= 0)
    {
        Fail(LOCTEXT("InvalidContentVersion", "本机远征内容版本无效，请核对游戏配置。"));
        return;
    }
    FOnlineSessionSettings S;
    S.bIsLANMatch = true;
    S.NumPublicConnections = FMath::Clamp(MaxPlayers, 1, ExpeditionDeparture::MaxPartySize);
    S.bShouldAdvertise = true;
    S.bAllowJoinInProgress = true;
    S.bUsesPresence = false;
    S.bUseLobbiesIfAvailable = false;
    S.Set(ProtocolKey, CurrentProtocol, EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    S.Set(ContentVersionKey, GetContentVersion(), EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    S.Set(PasswordKey, PasswordFingerprint(PendingPassword), EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    S.Set(OpenKey, true, EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    SetState(ERoomFlowState::Creating, 20);
    CreateHandle = Sessions->AddOnCreateSessionCompleteDelegate_Handle(
        FOnCreateSessionCompleteDelegate::CreateUObject(this, &ThisClass::Created));
    if (!Sessions->CreateSession(0, NAME_GameSession, S))
        Created(NAME_GameSession, false);
}
void URoomSubsystem::Created(FName Name, bool bSuccess)
{
    if (Name != NAME_GameSession || State != ERoomFlowState::Creating)
        return;
    Sessions->ClearOnCreateSessionCompleteDelegate_Handle(CreateHandle);
    CreateHandle.Reset();
    if (!bSuccess)
    {
        Fail(LOCTEXT("CreateFailed", "创建房间失败，请检查网络后重试。"));
        return;
    }
    const auto* GI = Cast<UMyGameInstance>(GetGameInstance());
    if (!GI || GI->RoomLobbyMap.IsNull())
    {
        Fail(LOCTEXT("MissingLobby", "房间地图尚未配置，请检查 GameInstance 的 RoomLobbyMap。"));
        return;
    }
    HostPassword = PendingPassword;
    bHosting = true;
    bAcceptingPlayers = true;
    UGameplayStatics::OpenLevelBySoftObjectPtr(this, GI->RoomLobbyMap, true, TEXT("listen"));
}
void URoomSubsystem::BeginSearch()
{
    Search = MakeShared<FOnlineSessionSearch>();
    Search->bIsLanQuery = true;
    Search->MaxSearchResults = 100;
    Search->TimeoutInSeconds = 6;
    SetState(ERoomFlowState::Searching, 12);
    FindHandle = Sessions->AddOnFindSessionsCompleteDelegate_Handle(
        FOnFindSessionsCompleteDelegate::CreateUObject(this, &ThisClass::Found));
    if (!Sessions->FindSessions(0, Search.ToSharedRef()))
        Found(false);
}
void URoomSubsystem::Found(bool bSuccess)
{
    if (State != ERoomFlowState::Searching)
        return;
    Sessions->ClearOnFindSessionsCompleteDelegate_Handle(FindHandle);
    FindHandle.Reset();
    if (!bSuccess)
    {
        Fail(LOCTEXT("SearchFailed", "搜索房间失败，请确认已连接同一局域网。"));
        return;
    }
    bool bVersionMismatch = false;
    const TArray<int32> Matches = MatchingRoomIndices(Search->SearchResults, PendingPassword, &bVersionMismatch);
    if (Matches.Num() == 0)
    {
        if (bVersionMismatch)
        {
            Fail(LOCTEXT("VersionMismatch", "游戏或远征内容版本不同，请与房主使用同一版本后重试。"));
        }
        else
        {
            Fail(LOCTEXT("NotFound", "未找到可加入的房间。请检查密码，确认房间未满且尚未开始游戏。"));
        }
        return;
    }
    if (Matches.Num() > 1)
    {
        Fail(LOCTEXT("Ambiguous", "发现多个相同密码的房间，请让房主修改密码后重试。"));
        return;
    }
    SetState(ERoomFlowState::Joining, 25);
    JoinHandle = Sessions->AddOnJoinSessionCompleteDelegate_Handle(
        FOnJoinSessionCompleteDelegate::CreateUObject(this, &ThisClass::Joined));
    if (!Sessions->JoinSession(0, NAME_GameSession, Search->SearchResults[Matches[0]]))
        Joined(NAME_GameSession, EOnJoinSessionCompleteResult::UnknownError);
}
void URoomSubsystem::Joined(FName Name, EOnJoinSessionCompleteResult::Type Result)
{
    if (Name != NAME_GameSession || State != ERoomFlowState::Joining)
        return;
    Sessions->ClearOnJoinSessionCompleteDelegate_Handle(JoinHandle);
    JoinHandle.Reset();
    FString Address;
    APlayerController* PC = GetGameInstance()->GetFirstLocalPlayerController();
    if (Result != EOnJoinSessionCompleteResult::Success || !PC || !Sessions->GetResolvedConnectString(Name, Address))
    {
        Fail(LOCTEXT("JoinFailed", "加入房间失败，房间可能已满或已经关闭。"));
        return;
    }
    const auto* GI = Cast<UMyGameInstance>(GetGameInstance());
    const bool bStander = GI && GI->GetSelectedProfession() == EPlayerProfession::Stander;
    const FString ProfessionOption = bStander ? TEXT("?PlayerProfession=Stander") : TEXT("?PlayerProfession=Mage");
    PC->ClientTravel(Address + TEXT("?RoomPassword=") + PendingPassword + ProfessionOption + GetJoinVersionOptions(),
                     TRAVEL_Absolute);
}
bool URoomSubsystem::AuthorizeIncoming(const FString& Options, int32 PlayerCount, FString& Error) const
{
    if (!bHosting)
        return true;
    if (!bAcceptingPlayers || State == ERoomFlowState::Starting)
    {
        Error = TEXT("room_started");
        return false;
    }
    if (PlayerCount >= FMath::Clamp(MaxPlayers, 1, ExpeditionDeparture::MaxPartySize))
    {
        Error = TEXT("room_full");
        return false;
    }
    if (UGameplayStatics::ParseOption(Options, TEXT("RoomPassword")) != HostPassword)
    {
        Error = TEXT("room_password_invalid");
        return false;
    }
    if (!HasCompatibleJoinVersion(Options))
    {
        Error = TEXT("room_version_mismatch");
        return false;
    }
    return true;
}
void URoomSubsystem::NotifyLobbyReady()
{
    // A new member logging in must not cancel a host's pending password update/start operation.
    if (State == ERoomFlowState::Idle || State == ERoomFlowState::Creating || State == ERoomFlowState::Joining)
        SetState(ERoomFlowState::InLobby);
    PublishLobby();
}
void URoomSubsystem::PublishLobby()
{
    if (bHosting && GetWorld())
        if (auto* GS = GetWorld()->GetGameState<ARoomLobbyGameState>())
        {
            GS->RoomPassword = HostPassword;
            GS->Capacity = FMath::Clamp(MaxPlayers, 1, ExpeditionDeparture::MaxPartySize);
            GS->ForceNetUpdate();
        }
    OnChanged.Broadcast();
}
void URoomSubsystem::ChangeRoomPassword(const FString& Password)
{
    if (IsBusy() || !bHosting || !GetWorld())
        return;
    auto* GS = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (!GS || !GS->CanManage(GetGameInstance()->GetFirstLocalPlayerController()))
        return;
    if (!IsValidPassword(Password))
    {
        Fail(LOCTEXT("PasswordFormat", "房间密码需要 6–12 位字母或数字，区分大小写。"), true);
        return;
    }
    if (!EnsureSessions())
        return;
    const auto* Existing = Sessions->GetSessionSettings(NAME_GameSession);
    if (!Existing)
    {
        Fail(LOCTEXT("RoomMissing", "房间会话已经关闭，请重新创建。"), true);
        return;
    }
    FOnlineSessionSettings Settings = *Existing;
    PendingPassword = Password;
    Settings.Set(PasswordKey, PasswordFingerprint(Password), EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    ClearError();
    SetState(ERoomFlowState::Updating, 12);
    UpdateHandle = Sessions->AddOnUpdateSessionCompleteDelegate_Handle(
        FOnUpdateSessionCompleteDelegate::CreateUObject(this, &ThisClass::Updated));
    if (!Sessions->UpdateSession(NAME_GameSession, Settings, true))
        Updated(NAME_GameSession, false);
}
void URoomSubsystem::StartRoomGame()
{
    const auto* Lobby = GetWorld() ? GetWorld()->GetGameState<ARoomLobbyGameState>() : nullptr;
    if (Lobby && Lobby->bVeteranBounty)
    {
        StartChartExpedition();
    }
    else
    {
        BeginRoomExpedition({});
    }
}

void URoomSubsystem::BeginRoomExpedition(TOptional<int32> ChartSeed, FGuid ResumeId, int32 Floor)
{
    if (IsBusy() || !bHosting || !GetWorld())
    {
        return;
    }
    auto* GS = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (!GS || !GS->CanStartRoom(GetGameInstance()->GetFirstLocalPlayerController()))
    {
        Fail(LOCTEXT("PartyNotReady", "请等待所有队员准备后再出征。"), true);
        return;
    }
    if (!FPackageName::DoesPackageExist(ExpeditionDeparture::MapPackage))
    {
        Fail(LOCTEXT("MissingExpeditionMap", "缺少远征地图，请检查游戏资源。"), true);
        return;
    }
    if (!EnsureSessions())
    {
        return;
    }
    const auto* Existing = Sessions->GetSessionSettings(NAME_GameSession);
    if (!Existing)
        return;
    FOnlineSessionSettings Settings = *Existing;
    Settings.bShouldAdvertise = false;
    Settings.bAllowJoinInProgress = false;
    Settings.Set(OpenKey, false, EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    StartingRosterRevision = GS->GetReadinessRevision();
    if (!PrepareDeparture(ResumeId, Floor, true))
    {
        return;
    }
    PendingChartSeed = ChartSeed;
    ClearError();
    SetState(ERoomFlowState::Starting, 30);
    UpdateHandle = Sessions->AddOnUpdateSessionCompleteDelegate_Handle(
        FOnUpdateSessionCompleteDelegate::CreateUObject(this, &ThisClass::Updated));
    if (!Sessions->UpdateSession(NAME_GameSession, Settings, true))
        Updated(NAME_GameSession, false);
}
void URoomSubsystem::Updated(FName Name, bool bSuccess)
{
    if (Name != NAME_GameSession ||
        (State != ERoomFlowState::Updating && State != ERoomFlowState::Starting && State != ERoomFlowState::Reopening))
    {
        return;
    }
    Sessions->ClearOnUpdateSessionCompleteDelegate_Handle(UpdateHandle);
    UpdateHandle.Reset();
    if (State == ERoomFlowState::Reopening)
    {
        bAcceptingPlayers = bSuccess;
        if (!bSuccess)
        {
            Fail(LOCTEXT("ReopenFailed", "无法恢复房间公告，请离开后重新创建房间。"), true);
            return;
        }
        SetState(ERoomFlowState::InLobby);
        PublishLobby();
        return;
    }
    if (!bSuccess)
    {
        Fail(LOCTEXT("UpdateFailed", "房间更新失败，请重试。"), true);
        return;
    }
    if (State == ERoomFlowState::Updating)
    {
        HostPassword = PendingPassword;
        SetState(ERoomFlowState::InLobby);
        PublishLobby();
        return;
    }
    // 会话公告是异步写入的。这段时间可能有玩家撤销准备或离开，旧确认不能放行旅行。
    auto* GS = GetWorld() ? GetWorld()->GetGameState<ARoomLobbyGameState>() : nullptr;
    if (!GS || !GS->CanStartRoom(GetGameInstance()->GetFirstLocalPlayerController()) ||
        StartingRosterRevision != GS->GetReadinessRevision())
    {
        ReopenLobby(LOCTEXT("PartyChanged", "队伍或准备状态已变化，请确认后重新出征。"));
        return;
    }
    bAcceptingPlayers = false;
    GS->bStarting = true;
    GS->ForceNetUpdate();
    const FString TravelURL = FString(ExpeditionDeparture::MapPackage) + TEXT("?") +
                              ExpeditionDeparture::MakeOptions(GS->PlayerArray.Num(), PendingChartSeed, PendingExpeditionId,
                                                               PendingExpeditionFloor, bResumeExpedition, GS->bVeteranBounty);
    PendingChartSeed.Reset();
    if (!GetWorld()->ServerTravel(TravelURL, true))
    {
        GS->bStarting = false;
        GS->ForceNetUpdate();
        ReopenLobby(LOCTEXT("StartFailed", "进入远征地图失败，请重试。"));
    }
}

void URoomSubsystem::ReopenLobby(const FText& Reason)
{
    bAcceptingPlayers = false;
    const FOnlineSessionSettings* Existing = Sessions->GetSessionSettings(NAME_GameSession);
    if (!Existing)
    {
        Fail(LOCTEXT("ReopenFailed", "无法恢复房间公告，请离开后重新创建房间。"), true);
        return;
    }
    FOnlineSessionSettings Settings = *Existing;
    Settings.bShouldAdvertise = true;
    Settings.bAllowJoinInProgress = true;
    Settings.Set(OpenKey, true, EOnlineDataAdvertisementType::ViaOnlineServiceAndPing);
    LastError = Reason;
    SetState(ERoomFlowState::Reopening, 12);
    UpdateHandle = Sessions->AddOnUpdateSessionCompleteDelegate_Handle(
        FOnUpdateSessionCompleteDelegate::CreateUObject(this, &ThisClass::Updated));
    if (!Sessions->UpdateSession(NAME_GameSession, Settings, true))
    {
        Updated(NAME_GameSession, false);
    }
}
void URoomSubsystem::LeaveRoom()
{
    LeaveRoomWithNotice(FText::GetEmpty());
}

// 通知保存在本机 GameInstance；目的地的营地界面负责显示和关闭它。
void URoomSubsystem::LeaveRoomWithNotice(const FText& Notice)
{
    if (State == ERoomFlowState::Leaving)
    {
        return;
    }
    bReturnToMode = true;
    bReturnScheduled = false;
    LastError = Notice;
    DestroyThen(EAfterDestroy::Return);
}
void URoomSubsystem::OpenSinglePlayer()
{
    const FString Package = (bSwordShieldTrial || bStanderTrial) ? TEXT("/Game/RoguelikeGeneration/Maps/L_RoguelikeRun")
                                                                 : GetDefaultMapPackage();
    if (!FPackageName::DoesPackageExist(Package))
    {
        Fail(LOCTEXT("MissingMap", "默认游戏地图不存在，请检查地图配置。"));
        return;
    }
    bReturnToMode = false;
    SetState(ERoomFlowState::Starting, 30);
    // The menu seeds GI->PlayerStartTag from the selected save's original map.
    // This trial always enters the generated map; its explicit arrival option must
    // win over that legacy tag without modifying the selected save's spawn state.
    const FString Options =
        bStanderTrial
            ? TEXT(
                  "game=/Game/BluePrints/Characters/Stander/BP_StanderGameMode.BP_StanderGameMode_C?ArrivalGroup=RG_Entrance")
        : bSwordShieldTrial
            ? TEXT(
                  "game=/Game/BluePrints/Characters/SwordShield/BP_SwordShieldGameMode.BP_SwordShieldGameMode_C?ArrivalGroup=RG_Entrance")
            : TEXT("");
    bSwordShieldTrial = false;
    bStanderTrial = false;
    UGameplayStatics::OpenLevel(this, FName(*Package), true, Options);
}
void URoomSubsystem::OpenLoadMenu()
{
    bHosting = bAcceptingPlayers = false;
    bReturnToMode = false;
    SetState(ERoomFlowState::Idle);
    // 回营保留原选档和断线信息。只有角色失效或未安装营地图时才回到选档页。
    auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    if (Game && ACampSanctuary::Travel(*Game))
    {
        return;
    }
    UGameplayStatics::OpenLevel(this, TEXT("/Game/levels/LoadMenu"), true);
}
// 全局地图加载委托入口；只处理属于本GameInstance的World，避免多个PIE实例互相更新流程状态。
void URoomSubsystem::LoadedMap(UWorld* World)
{
    if (!World || World->GetGameInstance() != GetGameInstance())
        return;
    if (World->GetAuthGameMode<ARoomLobbyGameMode>() || World->GetGameState<ARoomLobbyGameState>())
        NotifyLobbyReady();
    else if (State == ERoomFlowState::Starting)
        SetState(ERoomFlowState::Idle);
}
void URoomSubsystem::NetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type Failure, const FString& Error)
{
    bool bOurConnection = World && World->GetGameInstance() == GetGameInstance();
    // PreLogin rejection comes from a PendingNetGame with a null World. Match its context,
    // rather than ignoring the rejection or broadcasting it into unrelated PIE instances.
    if (!World && Driver && GEngine)
        for (const FWorldContext& Context : GEngine->GetWorldContexts())
            if (Context.OwningGameInstance == GetGameInstance() && Context.PendingNetGame &&
                Context.PendingNetGame->NetDriver == Driver)
                bOurConnection = true;
    if (!bOurConnection || State == ERoomFlowState::Leaving || bReturnScheduled)
        return;
    // UE 对单个 UNetConnection 的超时也会广播。监听服的游戏驱动只接受来客，
    // 客人离线应走服务端 Logout，房主自己的会话和营地流程继续运行。
    if (World && Driver && World->GetNetMode() == NM_ListenServer && Driver == World->GetNetDriver() &&
        (Failure == ENetworkFailure::ConnectionTimeout || Failure == ENetworkFailure::ConnectionLost))
    {
        return;
    }
    const bool bVersionMismatch = Failure == ENetworkFailure::OutdatedClient || Failure == ENetworkFailure::OutdatedServer ||
                                  Error.Contains(TEXT("room_version_mismatch"));
    const FText Message =
        bVersionMismatch ? LOCTEXT("VersionMismatch", "游戏或远征内容版本不同，请与房主使用同一版本后重试。") :
        Error.Contains(TEXT("room_password_invalid"))
            ? LOCTEXT("PasswordChanged", "密码错误或已被房主修改，请重新输入。")
        : Error.Contains(TEXT("room_full")) ? LOCTEXT("Full", "房间已满，请稍后重试。")
        : Error.Contains(TEXT("room_started"))
            ? LOCTEXT("Started", "房间已开始游戏，暂时无法加入。")
            : LOCTEXT("Disconnected", "连接失败或房主已离开，已返回模式选择。请检查局域网连接后重试。");
    ClearSessionDelegates();
    LastError = Message;
    bReturnToMode = true;
    bReturnScheduled = true;
    ReturnAt = FPlatformTime::Seconds() + .25;
    Deadline = 0;
}
void URoomSubsystem::TravelFailure(UWorld* World, ETravelFailure::Type, const FString& Error)
{
    NetworkFailure(World, nullptr, ENetworkFailure::FailureReceived, Error);
}
bool URoomSubsystem::Tick(float)
{
#if WITH_DEV_AUTOMATION_TESTS
    TickRoomNetworkProbe(this);
#endif
    // PostLoadMapWithWorld is not emitted for every seamless destination.
    if ((State == ERoomFlowState::Starting || State == ERoomFlowState::InLobby) && GetWorld() &&
        GetWorld()->HasBegunPlay())
    {
        const FString Package = UWorld::RemovePIEPrefix(GetWorld()->GetOutermost()->GetName());
        if (Package == ExpeditionDeparture::MapPackage || Package == GetDefaultMapPackage())
        {
            SetState(ERoomFlowState::Idle);
        }
    }
    const double Now = FPlatformTime::Seconds();
    if (bReturnScheduled && Now >= ReturnAt)
    {
        bReturnScheduled = false;
        DestroyThen(EAfterDestroy::Return);
    }
    if (Deadline > 0 && Now >= Deadline)
    {
        const ERoomFlowState Previous = State;
        if (Previous == ERoomFlowState::Reopening)
        {
            // 未收到公告恢复确认，沿用更新失败的处理：拒绝新连接，并提示房主离开后重建。
            Updated(NAME_GameSession, false);
            return true;
        }
        ClearSessionDelegates();
        if (Sessions.IsValid() && Previous == ERoomFlowState::Searching)
            Sessions->CancelFindSessions();
        if (Previous == ERoomFlowState::Leaving && AfterDestroy == EAfterDestroy::Return)
        {
            OpenLoadMenu();
            return true;
        }
        Fail(LOCTEXT("Timeout", "操作超时，请检查网络后重试。"), Previous == ERoomFlowState::Updating);
        if (Previous == ERoomFlowState::Joining || Previous == ERoomFlowState::Starting ||
            Previous == ERoomFlowState::Creating)
        {
            bReturnToMode = true;
            DestroyThen(EAfterDestroy::Return);
        }
    }
    return true;
}
#undef LOCTEXT_NAMESPACE
