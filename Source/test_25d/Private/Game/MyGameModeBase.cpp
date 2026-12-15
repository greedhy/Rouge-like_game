// 主要调用链：菜单通过 GameMode 创建/读取角色槽；登录、检查点和地图旅行经 GameMode 恢复或保存玩家进度。

#include "Game/MyGameModeBase.h"

#include "GameplayEffectTypes.h"
#include "AbilitySystem/Data/CharacterClassInfo.h"
#include "Kismet/GameplayStatics.h"

#include "EngineUtils.h"
#include "test_25d/MyLogChannels.h"
#include "Game/MyGameInstance.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/VerifiedLocalSave.h"
#include "Game/CharacterInventoryStore.h"
#include "Player/MyPlayerController.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Backpack/InventorySaveLock.h"
#include "Interface/PlayerInterface.h"
#include "GameFramework/PlayerStart.h"
#include "Interface/SaveInterface.h"
#include "Kismet/GameplayStatics.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "UI/ViewModel/MVVM_LoadSlot.h"
#include "GameFramework/Character.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "Interface/SaveInterface.h"
#include "Backpack/BackpackComponent.h"
#include "Player/MyPlayerState.h"
#include "Character/PlayerCharacter.h"
#include "CheckPoint/TravelPlayerStart.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "Engine/Level.h"
#include "Misc/PackageName.h"
#include "Online/RoomSubsystem.h"
#include "Character/SwordShieldPlayer.h"

AMyGameModeBase::AMyGameModeBase() : BackpackPersistenceProvider(MakeUnique<FServerLocalBackpackPersistenceProvider>())
{
}

namespace
{
    /** 正式选档在读取时绑定代次和角色。直接 PIE 或旧开发地图仍使用其原有存储入口。 */
    bool CommitLocalProgress(const UMyGameInstance& Game, ULoadScreenSaveGame& Progress,
                             const TArray<uint8>& PreviousBytes)
    {
        if (!Game.SelectedCharacterId.IsValid())
        {
            return FVerifiedLocalSave::SaveGameToSlot(&Progress, Game.LoadSlotName, Game.LoadSlotIndex);
        }
        if (PreviousBytes.IsEmpty() || Progress.CharacterId != Game.SelectedCharacterId)
        {
            return false;
        }
        TArray<uint8> NewBytes;
        FText Error;
        FSystemWideCriticalSection Guard(InventorySaveLock::CharacterInventory(Game.SelectedCharacterId));
        if (!Guard.IsValid() || !FExpeditionRecovery::IsCharacterFree(Game.SelectedCharacterId, Error))
        {
            return false;
        }
        if (!FJsonSaveCodec::Encode(Progress, NewBytes, Error))
        {
            return false;
        }
        if (!FVerifiedLocalSave::WriteJson(Game.LoadSlotName, Game.LoadSlotIndex, NewBytes, &PreviousBytes, Error))
        {
            UE_LOG(LogMyChannel, Warning, TEXT("Character checkpoint: %s"), *Error.ToString());
            return false;
        }
        return true;
    }

    // Existing character presets supply pawn, HUD and ability catalog independently of world rules.
    const AMyGameModeBase* GetProfessionPreset(const AMyPlayerState* State, const UClass* ModePawn)
    {
        if (!State)
        {
            return nullptr;
        }
        const TCHAR* Preset = nullptr;
        if (State->Profession == EPlayerProfession::Stander)
        {
            Preset = TEXT("/Game/BluePrints/Characters/Stander/BP_StanderGameMode.BP_StanderGameMode_C");
        }
        else if (State->Profession == EPlayerProfession::Mage && ModePawn &&
                 ModePawn->IsChildOf(ASwordShieldPlayer::StaticClass()))
        {
            Preset = TEXT("/Game/RoguelikeGeneration/Gameplay/BP_DungeonRunGameMode.BP_DungeonRunGameMode_C");
        }
        const auto* Class = Preset ? LoadClass<AMyGameModeBase>(nullptr, Preset) : nullptr;
        return Class ? Class->GetDefaultObject<AMyGameModeBase>() : nullptr;
    }
}

// Choose per controller so different professions can share the same GameMode.
UClass* AMyGameModeBase::GetDefaultPawnClassForController_Implementation(AController* Controller)
{
    const auto* Preset = GetProfessionPreset(Controller ? Controller->GetPlayerState<AMyPlayerState>() : nullptr,
                                             DefaultPawnClass);
    return Preset ? Preset->DefaultPawnClass.Get() : Super::GetDefaultPawnClassForController_Implementation(Controller);
}

void AMyGameModeBase::InitializeHUDForPlayer_Implementation(APlayerController* Controller)
{
    const auto* Preset = GetProfessionPreset(Controller->GetPlayerState<AMyPlayerState>(), DefaultPawnClass);
    if (Preset)
    {
        Controller->ClientSetHUD(Preset->HUDClass);
        return;
    }
    Super::InitializeHUDForPlayer_Implementation(Controller);
}

UAbilityInfo* AMyGameModeBase::GetAbilityInfoForActor(const AActor* Actor) const
{
    const auto* Pawn = Cast<APawn>(Actor);
    const auto* State = Pawn ? Pawn->GetPlayerState<AMyPlayerState>() : Cast<AMyPlayerState>(Actor);
    const auto* Preset = GetProfessionPreset(State, DefaultPawnClass);
    return Preset ? Preset->AbilityInfo.Get() : AbilityInfo.Get();
}

bool AMyGameModeBase::UsesCharacterInventory(APlayerController* Controller) const
{
    if (ExpeditionDeparture::GetExpeditionId(GetWorld()).IsValid())
    {
        return true;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    return Controller && Controller->IsLocalPlayerController() && Game && Game->SelectedCharacterId.IsValid() &&
           Controller->IsA<AMyPlayerController>();
}

void AMyGameModeBase::AttachLocalInventory(APlayerController* Controller)
{
    if (!Controller || !Controller->IsLocalPlayerController() || ExpeditionDeparture::GetExpeditionId(GetWorld()).IsValid())
    {
        return;
    }
    auto* State = Controller->GetPlayerState<AMyPlayerState>();
    auto* Game = GetGameInstance<UMyGameInstance>();
    if (!State || !Game || LocalInventoryOwner.Get() == State)
    {
        return;
    }
    ReleaseLocalInventory();
    FBackpackSnapshot Snapshot;
    int64 Generation = 0;
    FText Error;
    if (!FCharacterInventoryStore::Load(*Game, Snapshot, Generation, Error) ||
        (Generation > 0 && !State->ImportBackpackSnapshot(Snapshot)))
    {
        // 尚未成功恢复时不绑定写入委托，避免退出或拾取一次物品就用空背包覆盖原档。
        const FString Message = Error.IsEmpty() ? TEXT("角色背包装备与当前物品配置不兼容。") : Error.ToString();
        Controller->ClientMessage(Message);
        UE_LOG(LogMyChannel, Warning, TEXT("Character inventory: %s"), *Message);
        return;
    }
    LocalInventoryOwner = State;
    LocalInventoryCharacter = Game->SelectedCharacterId;
    LocalInventoryGeneration = Generation;
    LocalInventoryChanged = State->GetBackpackComponent()->OnBackpackStateChanged.AddUObject(
        this, &ThisClass::OnLocalInventoryChanged);
}

void AMyGameModeBase::OnLocalInventoryChanged()
{
    auto* State = LocalInventoryOwner.Get();
    auto* Game = GetGameInstance<UMyGameInstance>();
    if (!State || !Game || LocalInventoryCharacter != Game->SelectedCharacterId)
    {
        return;
    }
    bLocalInventoryDirty = true;
    FText Error;
    int64 NextGeneration = 0;
    if (FCharacterInventoryStore::Save(*Game, State->ExportBackpackSnapshot(), LocalInventoryGeneration, NextGeneration, Error))
    {
        LocalInventoryGeneration = NextGeneration;
        bLocalInventoryDirty = false;
        return;
    }
    UE_LOG(LogMyChannel, Warning, TEXT("Character inventory: %s"), *Error.ToString());
    if (auto* Controller = State->GetPlayerController())
    {
        Controller->ClientMessage(Error.ToString());
    }
}

void AMyGameModeBase::ReleaseLocalInventory()
{
    if (auto* State = LocalInventoryOwner.Get())
    {
        State->GetBackpackComponent()->OnBackpackStateChanged.Remove(LocalInventoryChanged);
        if (bLocalInventoryDirty)
        {
            OnLocalInventoryChanged();
        }
    }
    LocalInventoryOwner.Reset();
    LocalInventoryChanged.Reset();
    LocalInventoryCharacter.Invalidate();
    bLocalInventoryDirty = false;
}

void AMyGameModeBase::EndPlay(EEndPlayReason::Type Reason)
{
    ReleaseLocalInventory();
    Super::EndPlay(Reason);
}

void AMyGameModeBase::PostLogin(APlayerController* NewPlayer)
{
    if (NewPlayer && NewPlayer->IsLocalController())
    {
        auto* State = NewPlayer->GetPlayerState<AMyPlayerState>();
        const auto* GI = GetGameInstance<UMyGameInstance>();
        if (State && GI)
        {
            State->Profession = GI->GetSelectedProfession();
        }
    }
    if (UsesCharacterInventory(NewPlayer))
    {
        AttachLocalInventory(NewPlayer);
        Super::PostLogin(NewPlayer);
        return;
    }
    FString PlayerId;
    if (!NewPlayer || !PendingLoginPlayerIds.RemoveAndCopyValue(NewPlayer, PlayerId))
    {
        Super::PostLogin(NewPlayer);
        return;
    }

    CompleteBackpackLogin(NewPlayer->GetPlayerState<AMyPlayerState>(), PlayerId);
    Super::PostLogin(NewPlayer);
}

void AMyGameModeBase::PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId,
                               FString& ErrorMessage)
{
    Super::PreLogin(Options, Address, UniqueId, ErrorMessage);
    if (!ErrorMessage.IsEmpty())
        return;
    if (auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>();
        Rooms && !Rooms->AuthorizeIncoming(Options, GetNumPlayers(), ErrorMessage))
        return;

    if (ExpeditionDeparture::GetExpeditionId(GetWorld()).IsValid())
    {
        return;
    }
    FString PlayerId;
    if (!ResolveStablePlayerIdForLogin(Options, UniqueId, PlayerId))
    {
        return;
    }

    BeginBackpackLogin(PlayerId, ErrorMessage);
}

APlayerController* AMyGameModeBase::Login(UPlayer* NewPlayer, ENetRole InRemoteRole, const FString& Portal,
                                          const FString& Options, const FUniqueNetIdRepl& UniqueId,
                                          FString& ErrorMessage)
{
    APlayerController* PlayerController =
        Super::Login(NewPlayer, InRemoteRole, Portal, Options, UniqueId, ErrorMessage);
    FString PlayerId;
    if (!ResolveStablePlayerIdForLogin(Options, UniqueId, PlayerId) || !PendingSessionLocks.Contains(PlayerId))
    {
        return PlayerController;
    }

    if (!IsValid(PlayerController) || !ErrorMessage.IsEmpty())
    {
        BackpackPersistenceProvider->ReleaseSessionLock(PlayerId);
        PendingSessionLocks.Remove(PlayerId);
        return PlayerController;
    }

    PendingLoginPlayerIds.Add(PlayerController, PlayerId);
    return PlayerController;
}

void AMyGameModeBase::Logout(AController* Exiting)
{
    AMyPlayerState* PlayerState = Exiting ? Exiting->GetPlayerState<AMyPlayerState>() : nullptr;
    if (PlayerState && LocalInventoryOwner.Get() == PlayerState)
    {
        ReleaseLocalInventory();
    }
    FString PlayerId;
    if (TryGetStablePlayerId(PlayerState, PlayerId))
    {
        const FActiveBackpackSession* Session = ActiveBackpackSessions.Find(PlayerId);
        if (Session && Session->PlayerState.Get() == PlayerState)
        {
            PersistBackpack(PlayerId);
            ReleaseBackpackSession(PlayerId);
        }
    }
    Super::Logout(Exiting);
}

void AMyGameModeBase::ProcessServerTravel(const FString& URL, bool bAbsolute)
{
    HandleBackpackTravelPersistence(bUseSeamlessTravel);
    Super::ProcessServerTravel(URL, bAbsolute);
}

void AMyGameModeBase::PostSeamlessTravel()
{
    Super::PostSeamlessTravel();
    if (!HasAuthority() || !GameState)
        return;

    TArray<AMyPlayerState*> PlayerStates;
    for (APlayerState* CurrentPlayerState : GameState->PlayerArray)
    {
        if (AMyPlayerState* PlayerState = Cast<AMyPlayerState>(CurrentPlayerState))
            PlayerStates.Add(PlayerState);
    }
    RestoreSeamlessBackpackSessions(PlayerStates);
}

void AMyGameModeBase::HandleSeamlessTravelPlayer(AController*& C)
{
    Super::HandleSeamlessTravelPlayer(C);
    // Remote clients may finish loading after PostSeamlessTravel has returned.
    if (C)
    {
        if (auto* PC = Cast<APlayerController>(C); UsesCharacterInventory(PC))
        {
            AttachLocalInventory(PC);
            return;
        }
        AMyPlayerState* State = C->GetPlayerState<AMyPlayerState>();
        FString PlayerId;
        if (TryGetStablePlayerId(State, PlayerId))
            RegisterBackpackSession(State, PlayerId, false);
        else if (State && ResolveStablePlayerIdForLogin(FString(), State->GetUniqueId(), PlayerId))
        {
            // The UI-only lobby has no backpack session. Its first seamless entry skips Login,
            // so initialize the new gameplay state's normal server-owned persistence session here.
            FString Error;
            if (BeginBackpackLogin(PlayerId, Error))
                CompleteBackpackLogin(State, PlayerId);
        }
    }
}

bool AMyGameModeBase::ResolveStablePlayerIdForLogin(const FString& Options, const FUniqueNetIdRepl& UniqueId,
                                                    FString& OutPlayerId)
{
    OutPlayerId.Reset();
    if (UniqueId.IsValid())
    {
        OutPlayerId = FString::Printf(TEXT("Online.%s"), *UniqueId.ToString());
    }
#if WITH_EDITOR || UE_BUILD_DEVELOPMENT
    else if (const FString LocalDevelopmentId = UGameplayStatics::ParseOption(Options, TEXT("BackpackPlayerId"));
             !LocalDevelopmentId.IsEmpty())
    {
        OutPlayerId = FString::Printf(TEXT("LocalDev.%s"), *LocalDevelopmentId);
    }
#endif
    return FServerLocalBackpackPersistenceProvider::IsValidPlayerId(OutPlayerId);
}

bool AMyGameModeBase::TryGetStablePlayerId(const AMyPlayerState* PlayerState, FString& OutPlayerId) const
{
    OutPlayerId.Reset();
    if (!IsValid(PlayerState))
        return false;
    OutPlayerId = PlayerState->GetBackpackPersistencePlayerId();
    return FServerLocalBackpackPersistenceProvider::IsValidPlayerId(OutPlayerId);
}

bool AMyGameModeBase::BeginBackpackLogin(const FString& PlayerId, FString& OutError)
{
    OutError.Reset();
    if (!BackpackPersistenceProvider || !FServerLocalBackpackPersistenceProvider::IsValidPlayerId(PlayerId))
    {
        OutError = TEXT("backpack_invalid_identity");
        return false;
    }
    if (!BackpackPersistenceProvider->AcquireSessionLock(PlayerId))
    {
        OutError = TEXT("backpack_duplicate_session");
        return false;
    }
    PendingSessionLocks.Add(PlayerId);
    return true;
}

bool AMyGameModeBase::CompleteBackpackLogin(AMyPlayerState* PlayerState, const FString& PlayerId)
{
    if (!PendingSessionLocks.Contains(PlayerId))
    {
        return false;
    }
    if (!IsValid(PlayerState))
    {
        BackpackPersistenceProvider->ReleaseSessionLock(PlayerId);
        PendingSessionLocks.Remove(PlayerId);
        return false;
    }
    PlayerState->SetBackpackPersistencePlayerId(PlayerId);
    RegisterBackpackSession(PlayerState, PlayerId, true);
    PendingSessionLocks.Remove(PlayerId);
    return true;
}

bool AMyGameModeBase::LoadPersistedBackpackSnapshot(const FString& PlayerId, FBackpackSnapshot& OutSnapshot) const
{
    return BackpackPersistenceProvider && BackpackPersistenceProvider->Load(PlayerId, OutSnapshot);
}

void AMyGameModeBase::HandleBackpackTravelPersistence(bool bSeamlessTravel)
{
    for (const TPair<FString, FActiveBackpackSession>& Session : ActiveBackpackSessions)
        PersistBackpack(Session.Key);
    if (!bSeamlessTravel)
    {
        TArray<FString> PlayerIds;
        ActiveBackpackSessions.GetKeys(PlayerIds);
        for (const FString& PlayerId : PlayerIds)
            ReleaseBackpackSession(PlayerId);
    }
}

void AMyGameModeBase::RestoreSeamlessBackpackSessions(const TArray<AMyPlayerState*>& PlayerStates)
{
    for (AMyPlayerState* PlayerState : PlayerStates)
    {
        if (PlayerState && UsesCharacterInventory(PlayerState->GetPlayerController()))
        {
            AttachLocalInventory(PlayerState->GetPlayerController());
            continue;
        }
        FString PlayerId;
        if (TryGetStablePlayerId(PlayerState, PlayerId))
            RegisterBackpackSession(PlayerState, PlayerId, false);
    }
}

void AMyGameModeBase::RegisterBackpackSession(AMyPlayerState* PlayerState, const FString& PlayerId, bool bLoadSnapshot)
{
    if (!IsValid(PlayerState) || ActiveBackpackSessions.Contains(PlayerId))
        return;
    if (bLoadSnapshot)
    {
        FBackpackSnapshot Snapshot;
        if (LoadPersistedBackpackSnapshot(PlayerId, Snapshot))
            PlayerState->ImportBackpackSnapshot(Snapshot);
    }

    FActiveBackpackSession Session;
    Session.PlayerState = PlayerState;
    TWeakObjectPtr<AMyGameModeBase> WeakGameMode(this);
    Session.MutationHandle = PlayerState->GetBackpackComponent()->OnBackpackStateChanged.AddLambda(
        [WeakGameMode, PlayerId]()
        {
            if (AMyGameModeBase* GameMode = WeakGameMode.Get())
                GameMode->PersistBackpack(PlayerId);
        });
    ActiveBackpackSessions.Add(PlayerId, MoveTemp(Session));
}

void AMyGameModeBase::PersistBackpack(const FString& PlayerId)
{
    const FActiveBackpackSession* Session = ActiveBackpackSessions.Find(PlayerId);
    if (BackpackPersistenceProvider && Session && Session->PlayerState.IsValid())
    {
        BackpackPersistenceProvider->Save(PlayerId, Session->PlayerState->ExportBackpackSnapshot());
    }
}

void AMyGameModeBase::ReleaseBackpackSession(const FString& PlayerId)
{
    if (FActiveBackpackSession* Session = ActiveBackpackSessions.Find(PlayerId))
    {
        if (Session->PlayerState.IsValid())
            Session->PlayerState->GetBackpackComponent()->OnBackpackStateChanged.Remove(Session->MutationHandle);
        ActiveBackpackSessions.Remove(PlayerId);
    }
    if (BackpackPersistenceProvider)
        BackpackPersistenceProvider->ReleaseSessionLock(PlayerId);
}

// 选角确认后仅向空槽写入新角色。身份和职业随同一份存档提交，重复创建保留原角色。
bool AMyGameModeBase::SaveSlotData(UMVVM_LoadSlot* LoadSlot, int32 SlotIndex, EPlayerProfession Profession)
{
    if (!LoadSlot || FVerifiedLocalSave::DoesSaveGameExist(LoadSlot->GetLoadSlotName(), SlotIndex))
    {
        return false;
    }
    const auto SaveClass =
        LoadScreenSaveGameClass ? LoadScreenSaveGameClass.Get() : ULoadScreenSaveGame::StaticClass();
    USaveGame* SaveGameObject = UGameplayStatics::CreateSaveGameObject(SaveClass);
    ULoadScreenSaveGame* LoadScreenSaveGame = Cast<ULoadScreenSaveGame>(SaveGameObject);
    if (!LoadScreenSaveGame)
    {
        return false;
    }
    // 只在创建角色时分配 ID。读取空槽预览或缺少该字段的历史角色不会创建身份。
    LoadScreenSaveGame->CharacterId = FGuid::NewGuid();
    LoadScreenSaveGame->Profession = Profession;
    LoadScreenSaveGame->PlayerName = LoadSlot->GetPlayerName();
    LoadScreenSaveGame->SaveSlotStatus = Taken;
    LoadScreenSaveGame->MapName = LoadSlot->GetMapName();
    LoadScreenSaveGame->MapAssetName = LoadSlot->MapAssetName;
    LoadScreenSaveGame->PlayerStartTag = LoadSlot->PlayerStartTag;

#if PLATFORM_WINDOWS
    // 新建也使用只创建语义，避免另一游戏进程在检查空槽之后先建档被覆盖。
    TArray<uint8> Bytes;
    FText Error;
    return FJsonSaveCodec::Encode(*LoadScreenSaveGame, Bytes, Error) &&
           FVerifiedLocalSave::WriteJson(LoadSlot->GetLoadSlotName(), SlotIndex, Bytes, nullptr, Error);
#else
    return FVerifiedLocalSave::SaveGameToSlot(LoadScreenSaveGame, LoadSlot->GetLoadSlotName(), SlotIndex);
#endif
}

// 只有确实不存在的槽才构造空白预览。已占用槽解码失败返回空指针，让选角页显示“存档无法读取”。
ULoadScreenSaveGame* AMyGameModeBase::GetSaveSlotData(const FString& SlotName, int32 SlotIndex) const
{
    USaveGame* SaveGameObject = nullptr;
    if (FVerifiedLocalSave::DoesSaveGameExist(SlotName, SlotIndex))
    {
        SaveGameObject = FVerifiedLocalSave::LoadGameFromSlot(SlotName, SlotIndex);
    }
    else
    {
        const auto SaveClass =
            LoadScreenSaveGameClass ? LoadScreenSaveGameClass.Get() : ULoadScreenSaveGame::StaticClass();
        SaveGameObject = UGameplayStatics::CreateSaveGameObject(SaveClass);
    }
    ULoadScreenSaveGame* LoadScreenSaveGame = Cast<ULoadScreenSaveGame>(SaveGameObject);
    return LoadScreenSaveGame;
}

// 显式删档时一并清理同名旧档与备份，以免下次打开菜单又读回旧角色。
void AMyGameModeBase::DeleteSlot(const FString& SlotName, int32 SlotIndex)
{
    if (FVerifiedLocalSave::DoesSaveGameExist(SlotName, SlotIndex))
    {
        const auto* Profile = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(SlotName, SlotIndex));
        FText Error;
        if (Profile && Profile->CharacterId.IsValid())
        {
            FSystemWideCriticalSection Guard(InventorySaveLock::CharacterInventory(Profile->CharacterId));
            const auto* Current =
                Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(SlotName, SlotIndex));
            if (Guard.IsValid() && Current && Current->CharacterId == Profile->CharacterId &&
                FExpeditionRecovery::IsCharacterFree(Profile->CharacterId, Error))
            {
                FVerifiedLocalSave::DeleteGameInSlot(SlotName, SlotIndex);
            }
            else
            {
                UE_LOG(LogTemp, Warning, TEXT("Character slot deletion refused: %s"), *Error.ToString());
            }
            return;
        }
        FVerifiedLocalSave::DeleteGameInSlot(SlotName, SlotIndex);
    }
}

bool AMyGameModeBase::CanUseLocalCharacterSlot(const APawn* Character) const
{
    if (!IsValid(Character) || Character->GetWorld() != GetWorld())
    {
        return false;
    }
    if (GetNetMode() == NM_Standalone)
    {
        return true;
    }
    const auto* Controller = Cast<APlayerController>(Character->GetController());
    return GetNetMode() == NM_ListenServer && Controller && Controller->IsLocalPlayerController() &&
           GetGameInstance() && GetGameInstance()->GetFirstLocalPlayerController() == Controller;
}

// 世界和角色在同一检查点共用暂存对象。正式选角保留实际加载的 JSON 或 GVAS 字节供提交时比较。
ULoadScreenSaveGame* AMyGameModeBase::RetrieveInGameSaveData(TArray<uint8>* OutPreviousBytes) const
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    if (OutPreviousBytes)
    {
        OutPreviousBytes->Reset();
    }
    if (PendingCheckpoint)
    {
        return PendingCheckpoint;
    }
    if (!Game)
    {
        return nullptr;
    }
    if (!Game->SelectedCharacterId.IsValid())
    {
        return GetSaveSlotData(Game->LoadSlotName, Game->LoadSlotIndex);
    }
    TArray<uint8> Bytes;
    if (!FVerifiedLocalSave::LoadDataFromSlot(Bytes, Game->LoadSlotName, Game->LoadSlotIndex))
    {
        return nullptr;
    }
    auto* Save = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Bytes));
    if (!Save || Save->SaveSlotStatus != Taken || Save->CharacterId != Game->SelectedCharacterId)
    {
        return nullptr;
    }
    if (OutPreviousBytes)
    {
        *OutPreviousBytes = MoveTemp(Bytes);
    }
    return Save;
}

void AMyGameModeBase::SaveInGameProgressData(ULoadScreenSaveGame* SaveObject, const TArray<uint8>& PreviousBytes)
{
    if (ExpeditionDeparture::GetExpeditionId(GetWorld()).IsValid())
    {
        return;
    }
    if (PendingCheckpoint)
    {
        // 原生或蓝图角色已更新本次暂存对象，由外层一并发布；不另写一次旧世界快照。
        return;
    }
    UMyGameInstance* MyGameInstance = Cast<UMyGameInstance>(GetGameInstance());
    if (!MyGameInstance || !SaveObject || MyGameInstance->LoadSlotName.IsEmpty())
    {
        return;
    }
    if (CommitLocalProgress(*MyGameInstance, *SaveObject, PreviousBytes))
    {
        MyGameInstance->PlayerStartTag = SaveObject->PlayerStartTag;
    }
    else
    {
        UE_LOG(LogMyChannel, Warning, TEXT("Could not persist checkpoint for %s."), *MyGameInstance->LoadSlotName);
    }
}

bool AMyGameModeBase::SaveWorldState(UWorld* World, const FString& DestinationMapAssetName,
                                     APawn* CheckpointOwner, FName CheckpointTag)
{
    auto* MyGI = Cast<UMyGameInstance>(GetGameInstance());
    if (!World || ExpeditionDeparture::GetExpeditionId(World).IsValid() || !MyGI || MyGI->LoadSlotName.IsEmpty() || PendingCheckpoint ||
        (CheckpointOwner && !CanUseLocalCharacterSlot(CheckpointOwner)))
    {
        return false;
    }
    FString WorldName = World->GetMapName();
    WorldName.RemoveFromStart(World->StreamingLevelsPrefix);
    TArray<uint8> PreviousBytes;
    if (ULoadScreenSaveGame* SaveGame = RetrieveInGameSaveData(&PreviousBytes))
    {
        if (DestinationMapAssetName != FString(""))
        {
            SaveGame->MapAssetName = DestinationMapAssetName;
            SaveGame->MapName = GetMapNameFromMapAssetName(DestinationMapAssetName);
        }

        if (!SaveGame->HasMap(WorldName))
        {
            FSavedMap NewSavedMap;
            NewSavedMap.MapAssetName = WorldName;
            SaveGame->SavedMaps.Add(NewSavedMap);
        }

        FSavedMap SavedMap = SaveGame->GetSavedMapWithMapName(WorldName);
        SavedMap.SavedActors.Empty();

        for (FActorIterator It(World); It; ++It)
        {
            AActor* Actor = *It;

            if (!IsValid(Actor) || !Actor->Implements<USaveInterface>())
                continue;

            FSavedActor SavedActor;
            SavedActor.ActorName = Actor->GetFName();
            SavedActor.Transform = Actor->GetTransform();

            FMemoryWriter MemoryWriter(SavedActor.Bytes);

            FObjectAndNameAsStringProxyArchive Archive(MemoryWriter, true);
            Archive.ArIsSaveGame = true;

            Actor->Serialize(Archive);

            SavedMap.SavedActors.AddUnique(SavedActor);
        }

        for (FSavedMap& MapToReplace : SaveGame->SavedMaps)
        {
            if (MapToReplace.MapAssetName == WorldName)
            {
                MapToReplace = SavedMap;
            }
        }
        if (CheckpointOwner)
        {
            TGuardValue<TObjectPtr<ULoadScreenSaveGame>> Capture(PendingCheckpoint,
                                                                 TObjectPtr<ULoadScreenSaveGame>(SaveGame));
            IPlayerInterface::Execute_SaveProgress(CheckpointOwner, CheckpointTag);
        }
        if (!CommitLocalProgress(*MyGI, *SaveGame, PreviousBytes))
        {
            UE_LOG(LogMyChannel, Warning, TEXT("Could not persist world checkpoint for %s."), *MyGI->LoadSlotName);
            return false;
        }
        if (CheckpointOwner)
        {
            MyGI->PlayerStartTag = SaveGame->PlayerStartTag;
        }
        return true;
    }
    return false;
}

// 先解码角色档，再按地图名和 Actor 名恢复各自的 UE SaveGame 属性归档。
void AMyGameModeBase::LoadWorldState(UWorld* World) const
{
    FString WorldName = World->GetMapName();
    WorldName.RemoveFromStart(World->StreamingLevelsPrefix);

    UMyGameInstance* MyGI = Cast<UMyGameInstance>(GetGameInstance());
    check(MyGI);

    if (FVerifiedLocalSave::DoesSaveGameExist(MyGI->LoadSlotName, MyGI->LoadSlotIndex))
    {

        ULoadScreenSaveGame* SaveGame = Cast<ULoadScreenSaveGame>(
            FVerifiedLocalSave::LoadGameFromSlot(MyGI->LoadSlotName, MyGI->LoadSlotIndex));
        if (SaveGame == nullptr)
        {
            UE_LOG(LogMyChannel, Error, TEXT("Failed to load slot"));
            return;
        }

        for (FActorIterator It(World); It; ++It)
        {
            AActor* Actor = *It;

            if (!Actor->Implements<USaveInterface>())
                continue;

            for (FSavedActor SavedActor : SaveGame->GetSavedMapWithMapName(WorldName).SavedActors)
            {
                if (SavedActor.ActorName == Actor->GetFName())
                {
                    if (ISaveInterface::Execute_ShouldLoadTransform(Actor))
                    {
                        Actor->SetActorTransform(SavedActor.Transform);
                    }

                    FMemoryReader MemoryReader(SavedActor.Bytes);

                    FObjectAndNameAsStringProxyArchive Archive(MemoryReader, true);
                    Archive.ArIsSaveGame = true;
                    Actor->Serialize(Archive);

                    ISaveInterface::Execute_LoadActor(Actor);
                }
            }
        }
    }
}

void AMyGameModeBase::TravelToMap(UMVVM_LoadSlot* Slot)
{
    const FString SlotName = Slot->GetLoadSlotName();
    const int32 SlotIndex = Slot->SlotIndex;

    UGameplayStatics::OpenLevelBySoftObjectPtr(Slot, Maps.FindChecked(Slot->GetMapName()));
}

FString AMyGameModeBase::GetMapNameFromMapAssetName(const FString& MapAssetName) const
{
    for (auto& Map : Maps)
    {
        if (Map.Value.ToSoftObjectPath().GetAssetName() == MapAssetName)
        {
            return Map.Key;
        }
    }
    return FString();
}

AActor* AMyGameModeBase::ChoosePlayerStart_Implementation(AController* Player)
{
    // Menu/spectator worlds can use the native PlayerState and have no party slots.
    if (!Player || !Player->GetPlayerState<AMyPlayerState>())
        return Super::ChoosePlayerStart_Implementation(Player);
    return FindArrivalStart(Player);
}

AActor* AMyGameModeBase::FindPlayerStart_Implementation(AController* Player, const FString& IncomingName)
{
    if (!Player || !Player->GetPlayerState<AMyPlayerState>())
        return Super::FindPlayerStart_Implementation(Player, IncomingName);
    // Never reuse a StartSpot from the old world or silently fall back to world origin.
    return FindArrivalStart(Player, FName(*IncomingName));
}

int32 AMyGameModeBase::AssignTravelSlot(AController* Player)
{
    AMyPlayerState* State = Player ? Player->GetPlayerState<AMyPlayerState>() : nullptr;
    if (!State)
        return INDEX_NONE;
    if (State->GetTravelPlayerSlot() != INDEX_NONE)
        return State->GetTravelPlayerSlot();
    TSet<int32> Used;
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (const AMyPlayerState* Other = It->Get()->GetPlayerState<AMyPlayerState>())
            if (Other != State && Other->GetTravelPlayerSlot() >= 0)
                Used.Add(Other->GetTravelPlayerSlot());
    }
    int32 Slot = 0;
    while (Used.Contains(Slot))
        ++Slot;
    State->SetTravelPlayerSlot(Slot);
    return Slot;
}

AActor* AMyGameModeBase::FindArrivalStart(AController* Player, FName OverrideGroup)
{
    const int32 Slot = AssignTravelSlot(Player);
    FName Group = OverrideGroup;
    if (Group.IsNone())
        Group = FName(*UGameplayStatics::ParseOption(OptionsString, TEXT("ArrivalGroup")));
    TArray<APlayerStart*> Starts;
    FName MapDefault;
    for (TActorIterator<APlayerStart> It(GetWorld()); It; ++It)
    {
        Starts.Add(*It);
        if (const auto* Start = Cast<ATravelPlayerStart>(*It); Start && Start->bDefaultEntryGroup)
        {
            if (!MapDefault.IsNone() && MapDefault != Start->PlayerStartTag)
            {
                UE_LOG(LogTemp, Error, TEXT("[PortalTravel] More than one default arrival group in %s"),
                       *GetWorld()->GetName());
                return nullptr;
            }
            MapDefault = Start->PlayerStartTag;
        }
    }
    if (Group.IsNone() && GetNetMode() == NM_Standalone)
    {
        if (const auto* GI = Cast<UMyGameInstance>(GetGameInstance()))
            Group = GI->PlayerStartTag;
    }
    if (Group.IsNone())
        Group = MapDefault.IsNone() ? DefaultPlayerStartTag : MapDefault;
    FString Error;
    APlayerStart* Start = ATravelPlayerStart::FindForSlot(Starts, Group, Slot, Error);
    if (!Start)
    {
        UE_LOG(LogTemp, Warning, TEXT("[PortalTravel] %s: %s"), *GetWorld()->GetName(), *Error);
    }
    else
    {
        UE_LOG(LogTemp, Log, TEXT("[PortalTravel] Player slot %d -> %s at %s"), Slot, *Start->GetName(),
               *Start->GetActorLocation().ToString());
    }
    return Start;
}

bool AMyGameModeBase::TravelPartyThroughPortal(const TSoftObjectPtr<UWorld>& Destination, FName ArrivalGroup,
                                               FString& OutError)
{
    OutError.Reset();
    if (!HasAuthority() || bPartyTravelRequested)
    {
        OutError = TEXT("A party transfer is already in progress.");
        return false;
    }
    const FString DestinationAssetPath = UWorld::RemovePIEPrefix(Destination.ToSoftObjectPath().ToString());
    const FString MapPackage = FSoftObjectPath(DestinationAssetPath).GetLongPackageName();
    if (ArrivalGroup.IsNone() || ArrivalGroup.ToString().Contains(TEXT("?")) ||
        ArrivalGroup.ToString().Contains(TEXT("#")) || !FPackageName::IsValidLongPackageName(MapPackage) ||
        !FPackageName::DoesPackageExist(MapPackage))
    {
        OutError = TEXT("Configure a saved destination map and a valid arrival group.");
        return false;
    }
    // Validate authored starts, not a live (or already destroyed) PIE duplicate.
    // SoftObjectPtr::LoadSynchronous remaps visited maps to the current PIE instance.
    UWorld* TargetWorld = LoadObject<UWorld>(nullptr, *DestinationAssetPath);
    if (!TargetWorld || !TargetWorld->PersistentLevel)
    {
        OutError = TEXT("Could not load destination map for spawn validation.");
        return false;
    }
    TArray<APlayerStart*> Starts;
    for (AActor* Actor : TargetWorld->PersistentLevel->Actors)
        if (auto* Start = Cast<APlayerStart>(Actor))
            Starts.Add(Start);
    TArray<APlayerCharacter*> Party;
    for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        APlayerController* PC = It->Get();
        if (!IsValid(PC) || !IsValid(PC->PlayerState) || PC->PlayerState->IsOnlyASpectator())
            continue;
        APlayerCharacter* Character = Cast<APlayerCharacter>(PC->GetPawn());
        if (!Character || !PC->GetPlayerState<AMyPlayerState>())
        {
            OutError = TEXT("A player is not ready to travel.");
            return false;
        }
        if (!ATravelPlayerStart::FindForSlot(Starts, ArrivalGroup, AssignTravelSlot(PC), OutError))
            return false;
        Party.Add(Character);
    }
    if (Party.IsEmpty())
    {
        OutError = TEXT("No players to transfer.");
        return false;
    }
    // Each player's snapshot travels with their own PlayerState. Never load everyone
    // from the triggering player's single-player save slot.
    for (APlayerCharacter* Character : Party)
    {
        auto* Progress = NewObject<ULoadScreenSaveGame>();
        Character->WriteProgressToSaveData(Progress, ArrivalGroup);
        const UMyAttributeSet* Attributes = CastChecked<UMyAttributeSet>(Character->GetAttributeSet());
        Character->GetPlayerState<AMyPlayerState>()->SetTravelProgress(Progress, Attributes->GetHealth(),
                                                                       Attributes->GetMana());
    }
    if (const auto* GI = Cast<UMyGameInstance>(GetGameInstance()); GI && !GI->LoadSlotName.IsEmpty())
    {
        APawn* LocalTraveler = GetNetMode() == NM_Standalone ? Party[0] : nullptr;
        if (!SaveWorldState(GetWorld(), Destination.ToSoftObjectPath().GetAssetName(), LocalTraveler, ArrivalGroup))
        {
            for (APlayerCharacter* Character : Party)
            {
                Character->GetPlayerState<AMyPlayerState>()->ClearTravelProgress();
            }
            OutError = TEXT("未能保存当前检查点，请确认存档可写后重新进入传送点。");
            return false;
        }
    }
    bUseSeamlessTravel = true;
    bPartyTravelRequested = true;
    const FString URL = MapPackage + TEXT("?ArrivalGroup=") + ArrivalGroup.ToString();
    UE_LOG(LogTemp, Log, TEXT("[PortalTravel] Sending %d players to %s"), Party.Num(), *URL);
    if (!GetWorld()->ServerTravel(URL, true))
    {
        bPartyTravelRequested = false;
        for (APlayerCharacter* Character : Party)
            Character->GetPlayerState<AMyPlayerState>()->ClearTravelProgress();
        OutError = TEXT("Server rejected map travel.");
        return false;
    }
    return true;
}

void AMyGameModeBase::PlayerDied(ACharacter* DeadCharacter)
{
    if (IsValid(DeadCharacter))
    {
        if (AMyPlayerState* PlayerState = DeadCharacter->GetPlayerState<AMyPlayerState>())
        {
            FString PlayerId;
            if (TryGetStablePlayerId(PlayerState, PlayerId))
                PersistBackpack(PlayerId);
        }
    }

    ULoadScreenSaveGame* SaveGame = RetrieveInGameSaveData();
    if (!IsValid(SaveGame))
        return;

    UGameplayStatics::OpenLevel(DeadCharacter, FName(SaveGame->MapAssetName));
}

void AMyGameModeBase::BeginPlay()
{
    Super::BeginPlay();
    Maps.Add(DefaultMapName, DefaultMap);
}
