// 调用链：GameMode 注册大厅成员和职业 → 成员经所属 Controller 请求就绪 → GameState 复制名单给 UI。
#include "Online/RoomLobby.h"
#include "Camp/CampSanctuary.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "UI/Widget/RoomMenuWidget.h"
#include "GameFramework/PlayerState.h"
#include "Engine/GameInstance.h"
#include "Game/MyGameInstance.h"
#include "Player/MyPlayerState.h"
#include "Kismet/GameplayStatics.h"
#include "Net/UnrealNetwork.h"

bool ARoomLobbyGameState::CanManage(const APlayerController* Requester) const
{
    return !bStarting && Requester && RoomOwner && Requester->PlayerState == RoomOwner;
}

bool ARoomLobbyGameState::CanStartRoom(const APlayerController* Requester) const
{
    // 地牢就绪屏障只支持一至两人。正在复制或正在离开的成员不能被当作已确认。
    if (!CanManage(Requester) || !PlayerArray.Contains(RoomOwner) ||
        PlayerArray.Num() > FMath::Min(Capacity, ExpeditionDeparture::MaxPartySize))
    {
        return false;
    }
    for (const APlayerState* Member : PlayerArray)
    {
        const AMyPlayerState* State = Cast<AMyPlayerState>(Member);
        if (!IsValid(State) || State->Profession == EPlayerProfession::Unselected)
        {
            return false;
        }
        if (Member != RoomOwner && !IsMemberReady(Member))
        {
            return false;
        }
    }
    return true;
}

bool ARoomLobbyGameState::IsMemberReady(const APlayerState* Member) const
{
    return IsValid(Member) && ReadyGuests.Contains(Member);
}

void ARoomLobbyGameState::SelectBountyMode(const APlayerController* Requester, bool bVeteran)
{
    if (HasAuthority() && CanManage(Requester) && bVeteranBounty != bVeteran)
    {
        bVeteranBounty = bVeteran;
        ReadyGuests.Reset();
        ++ReadinessRevision;
        ForceNetUpdate();
    }
}

void ARoomLobbyGameState::SetMemberReady(const APlayerController* Requester, bool bReady)
{
    if (!HasAuthority() || bStarting || !IsValid(Requester))
    {
        return;
    }
    AMyPlayerState* Member = Requester->GetPlayerState<AMyPlayerState>();
    if (!IsValid(Member) || Member == RoomOwner || !PlayerArray.Contains(Member) ||
        Member->Profession == EPlayerProfession::Unselected || IsMemberReady(Member) == bReady)
    {
        return;
    }
    if (bReady)
    {
        ReadyGuests.Add(Member);
    }
    else
    {
        ReadyGuests.RemoveSingle(Member);
    }
    ++ReadinessRevision;
    ForceNetUpdate();
}

void ARoomLobbyGameState::AddPlayerState(APlayerState* Member)
{
    const int32 PreviousCount = PlayerArray.Num();
    Super::AddPlayerState(Member);
    if (HasAuthority() && PlayerArray.Num() != PreviousCount)
    {
        ++ReadinessRevision;
    }
}

void ARoomLobbyGameState::RemovePlayerState(APlayerState* Member)
{
    const int32 PreviousCount = PlayerArray.Num();
    Super::RemovePlayerState(Member);
    if (HasAuthority() && PlayerArray.Num() != PreviousCount)
    {
        ReadyGuests.RemoveSingle(Member);
        ++ReadinessRevision;
        ForceNetUpdate();
    }
}

void ARoomLobbyGameState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ARoomLobbyGameState, RoomPassword);
    DOREPLIFETIME(ARoomLobbyGameState, Capacity);
    DOREPLIFETIME(ARoomLobbyGameState, RoomOwner);
    DOREPLIFETIME(ARoomLobbyGameState, bStarting);
    DOREPLIFETIME(ARoomLobbyGameState, bVeteranBounty);
    DOREPLIFETIME(ARoomLobbyGameState, ReadyGuests);
}
ARoomLobbyGameMode::ARoomLobbyGameMode()
{
    GameStateClass = ARoomLobbyGameState::StaticClass();
    PlayerControllerClass = ARoomLobbyController::StaticClass();
    DefaultPawnClass = nullptr;
    PlayerStateClass = AMyPlayerState::StaticClass();
    bUseSeamlessTravel = true;
}
void ARoomLobbyGameMode::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId,
                                  FString& Error)
{
    Super::PreLogin(Options, Address, UniqueId, Error);
    if (Error.IsEmpty())
        if (auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>())
            Rooms->AuthorizeIncoming(Options, GetNumPlayers(), Error);
}
// A joining client supplies its local save profession once, during lobby login.
FString ARoomLobbyGameMode::InitNewPlayer(APlayerController* Controller, const FUniqueNetIdRepl& UniqueId,
                                         const FString& Options, const FString& Portal)
{
    const FString Error = Super::InitNewPlayer(Controller, UniqueId, Options, Portal);
    if (Error.IsEmpty())
    {
        if (auto* State = Controller->GetPlayerState<AMyPlayerState>())
        {
            State->Profession = UGameplayStatics::ParseOption(Options, TEXT("PlayerProfession")) == TEXT("Stander")
                                    ? EPlayerProfession::Stander
                                    : EPlayerProfession::Mage;
        }
    }
    return Error;
}

void ARoomLobbyGameMode::PostLogin(APlayerController* PC)
{
    if (PC->IsLocalController())
    {
        if (auto* State = PC->GetPlayerState<AMyPlayerState>())
        {
            if (const auto* GI = GetGameInstance<UMyGameInstance>())
            {
                State->Profession = GI->GetSelectedProfession();
            }
        }
    }
    Super::PostLogin(PC);
    auto* GS = GetGameState<ARoomLobbyGameState>();
    if (GS && PC->IsLocalController())
        GS->RoomOwner = PC->PlayerState;
    if (auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>())
        Rooms->NotifyLobbyReady();
}
// 大厅复用营地角色。每个连接只生成自己的 Pawn，选角来自原有服务器登录流程。
void ARoomLobbyGameMode::HandleStartingNewPlayer_Implementation(APlayerController* Player)
{
    if (Player && !ACampSanctuary::SpawnHero(*Player))
    {
        UE_LOG(LogTemp, Warning, TEXT("Unable to spawn the selected lobby character."));
    }
}
void ARoomLobbyController::BeginPlay()
{
    Super::BeginPlay();
    if (!IsLocalController())
        return;
    ACampSanctuary::EnsureScene(*GetWorld());
    auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>();
    ServerSetDisplayName(Rooms->SelectedPlayerName);
    Rooms->NotifyLobbyReady();
    RoomWidget = CreateWidget<URoomMenuWidget>(this, URoomMenuWidget::StaticClass());
    RoomWidget->AddToViewport(50);
    RoomWidget->ShowLobby();
    bShowMouseCursor = true;
    SetInputMode(FInputModeUIOnly().SetWidgetToFocus(RoomWidget->TakeWidget()));
}
void ARoomLobbyController::ServerSetDisplayName_Implementation(const FString& Name)
{
    FString Clean = Name.TrimStartAndEnd().Left(24);
    Clean.ReplaceInline(TEXT("\n"), TEXT(" "));
    Clean.ReplaceInline(TEXT("\r"), TEXT(" "));
    if (PlayerState)
        PlayerState->SetPlayerName(Clean.IsEmpty() ? TEXT("玩家") : Clean);
}
void ARoomLobbyController::ServerChangePassword_Implementation(const FString& Password)
{
    const auto* GS = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (GS && GS->CanManage(this))
        GetGameInstance()->GetSubsystem<URoomSubsystem>()->ChangeRoomPassword(Password);
}

void ARoomLobbyController::ServerSetReady_Implementation(bool bReady)
{
    if (auto* Lobby = GetWorld()->GetGameState<ARoomLobbyGameState>(); Lobby && (!bReady || !Lobby->bVeteranBounty))
    {
        Lobby->SetMemberReady(this, bReady);
    }
}

void ARoomLobbyController::ServerStartGame_Implementation()
{
    const auto* GS = GetWorld()->GetGameState<ARoomLobbyGameState>();
    if (GS && GS->CanStartRoom(this))
    {
        GetGameInstance()->GetSubsystem<URoomSubsystem>()->StartRoomGame();
    }
}
void ARoomLobbyController::PreClientTravel(const FString& URL, ETravelType Type, bool bSeamless)
{
    if (RoomWidget)
        RoomWidget->RemoveFromParent();
    if (IsLocalController())
    {
        SetInputMode(FInputModeGameOnly());
        bShowMouseCursor = false;
    }
    Super::PreClientTravel(URL, Type, bSeamless);
}
void ARoomLobbyController::EndPlay(const EEndPlayReason::Type Reason)
{
    if (RoomWidget)
        RoomWidget->RemoveFromParent();
    Super::EndPlay(Reason);
}
