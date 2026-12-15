// 主要调用链：生成布局 → 本地装配与导航检查 → 控制器上报 → 屏障确认 → 放行移动；失败关闭门禁。
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonGenerationProfile.h"
#include "Roguelike/DungeonGenerationController.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Roguelike/ExpeditionSession.h"
#include "Game/ExpeditionCamp.h"
#include "Game/MyGameInstance.h"
#include "Roguelike/DungeonLayoutLibrary.h"
#include "Roguelike/DungeonThemeComponent.h"
#include "Roguelike/DungeonRoomLightingRig.h"
#include "Components/TextRenderComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Level.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/NetConnection.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "NavigationSystem.h"
#include "NavigationPath.h"
#include "NavigationData.h"
#include "Net/UnrealNetwork.h"
#include "Misc/PackageName.h"
#include "Misc/SecureHash.h"
#include "HAL/IConsoleManager.h"
#include "Serialization/JsonSerializer.h"

namespace
{
    TAutoConsoleVariable<bool> CVarDungeonThemes(
        TEXT("Dungeon.Theme.Enabled"), true, TEXT("Apply dungeon room art themes when the floor becomes ready."));

    // 仅替换流式实例里的原模板地标。主题关闭时也应隐藏 TREASURE，其他楼层和原资产保持不变。
    void PrepareEventLevel(ULevel& Level)
    {
        for (AActor* Actor : Level.Actors)
        {
            if (!IsValid(Actor))
            {
                continue;
            }
            if (auto* Rig = Cast<ADungeonRoomLightingRig>(Actor))
            {
                Rig->UseEventLighting();
            }
            if (auto* Label = Actor->FindComponentByClass<UTextRenderComponent>())
            {
                if (Label->Text.ToString().Equals(TEXT("TREASURE"), ESearchCase::IgnoreCase))
                {
                    Label->SetVisibility(false);
                }
            }
        }
    }
}

// 建立复制宿主及低频装配检查周期。
ADungeonGenerationRuntime::ADungeonGenerationRuntime()
{
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = .1f;
    bReplicates = true;
    bAlwaysRelevant = true;
}

// 登记需要同步给客户端的运行状态字段。
void ADungeonGenerationRuntime::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ADungeonGenerationRuntime, Manifest);
    DOREPLIFETIME(ADungeonGenerationRuntime, Phase);
    DOREPLIFETIME(ADungeonGenerationRuntime, FailureReason);
    DOREPLIFETIME(ADungeonGenerationRuntime, ReadyPlayers);
}

// 验证原点和人数，由服务器生成布局摘要并重置就绪屏障后开始装配。
void ADungeonGenerationRuntime::BeginPlay()
{
    Super::BeginPlay();
    StartedAt = FPlatformTime::Seconds();
    if (!GetActorLocation().IsNearlyZero() || !GetActorRotation().IsNearlyZero() ||
        !GetActorScale3D().Equals(FVector::OneVector))
    {
        Fail(TEXT("GeneratorMustBeAtPersistentEntranceOrigin"));
        return;
    }
    if (!HasAuthority())
    {
        return;
    }
    if (!ExpeditionDeparture::ReadOptions(GetWorld()->URL, Seed, ExpectedPlayers))
    {
        Fail(TEXT("InvalidExpeditionDeparture"));
        return;
    }
    if (ExpectedPlayers < 1 || ExpectedPlayers > 2)
    {
        Fail(TEXT("SupportsOneOrTwoPlayers"));
        return;
    }
    FString Error;
    if (!SelectFloorContent(Error) || !ResolveFloorContent(Error))
    {
        Fail(Error);
        return;
    }
    const double GenerationStart = FPlatformTime::Seconds();
    const bool Generated = Profile && Profile->bGenerateFullFloor
                               ? UDungeonLayoutLibrary::BuildFloor(Profile, Seed, Manifest.Layout, Error)
                               : UDungeonLayoutLibrary::BuildAssemblyProbe(Profile, Seed, Manifest.Layout, Error);
    GenerationMilliseconds = (FPlatformTime::Seconds() - GenerationStart) * 1000;
    if (!Generated)
    {
        Fail(Error);
        return;
    }
    // 在已验证的连通布局上挑选事件。旧存档无目录，生成结果和装配摘要仍保持不变。
    Manifest.FloorEvent = FExpeditionFloorEvent::Build(
        Manifest.Layout, Manifest.Content.FindBountyRoom(Manifest.Layout), Manifest.Content.EventCatalog);
    Manifest.GenerationId = FGuid::NewGuid();
    Manifest.RoomSpacing = Profile->RoomSpacing;
    Manifest.ExpectedPlayers = ExpectedPlayers;
    Manifest.Digest = ComputeLayoutDigest();
    Barrier.Reset(Manifest.GenerationId, Manifest.Digest, Manifest.ExpectedPlayers);
    Phase = EDungeonGenerationPhase::Loading;
    StartLocalAssembly();
    ForceNetUpdate();
}

bool ADungeonGenerationRuntime::SelectFloorContent(FString& Error)
{
    const FGuid Expedition = ExpeditionDeparture::GetExpeditionId(GetWorld());
    if (!Expedition.IsValid())
    {
        return true;
    }
    const FString FloorText = GetWorld()->URL.GetOption(TEXT("ExpeditionFloor="), TEXT("1"));
    const int32 Floor = FCString::Atoi(*FloorText);
    if (Floor < 1 || LexToString(Floor) != FloorText)
    {
        Error = TEXT("InvalidExpeditionFloor");
        return false;
    }
    Manifest.ExpeditionFloor = Floor;
    if (const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Expedition))
    {
        if (Journal->DestinationFloor == Floor && Journal->DestinationSeed == Seed)
        {
            Manifest.Content = Journal->DestinationContent;
            return true;
        }
        if (Journal->DestinationFloor == 0 && Journal->Floor.Number == Floor && Journal->Floor.Seed == Seed)
        {
            Manifest.Content = Journal->Floor.Content;
            return true;
        }
        Error = TEXT("ExpeditionFloorJournalMismatch");
        return false;
    }
    const bool bVeteran = GetWorld()->URL.HasOption(TEXT("VeteranBounty"));
    if (bVeteran)
    {
        // 只在新局受理旅行选择。读已有日志时由恢复路径固定难度和奖励。
        const auto* Game = GetGameInstance<UMyGameInstance>();
        FText Reason;
        int32 ChartSeed = 0;
        const auto* Ticket = Game ? UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Reason) : nullptr;
        if (Floor != 1 || !Ticket || !Ticket->bClosed || !Ticket->CanLeadBounty() ||
            !ExpeditionCamp::FindChart(*Game, ChartSeed, Reason) || ChartSeed != Seed)
        {
            Error = TEXT("VeteranChartUnavailable");
            return false;
        }
    }
    if (!GetDefault<UExpeditionGuideSettings>()->CaptureFloorContent(Floor, Manifest.Content, bVeteran))
    {
        Error = TEXT("MissingExpeditionFloorContent");
        return false;
    }
    return true;
}

bool ADungeonGenerationRuntime::ResolveFloorContent(FString& Error)
{
    const auto& Content = Manifest.Content;
    if (!ExpeditionEvents::ValidateCatalog(Content.EventCatalog))
    {
        Error = TEXT("InvalidExpeditionEventCatalog");
        return false;
    }
    if (bResolvedContent || Content.Version == 0)
    {
        return true;
    }
    if ((Content.Version != 1 && Content.Version != 2) || Manifest.ExpeditionFloor < 1)
    {
        Error = TEXT("InvalidExpeditionFloorContentVersion");
        return false;
    }
    auto* Source = Content.GenerationProfile.IsNull() ? Profile.Get() : Content.GenerationProfile.LoadSynchronous();
    if (!Source || !Source->bGenerateFullFloor)
    {
        Error = TEXT("ExpeditionGenerationProfileUnavailable");
        return false;
    }
    if (!Content.EncounterProfile.IsNull())
    {
        EncounterOverride = Content.EncounterProfile.LoadSynchronous();
        if (!EncounterOverride)
        {
            Error = TEXT("ExpeditionEncounterProfileUnavailable");
            return false;
        }
    }
    // 使用私有运行时副本。资产和其他 PIE 世界保持自己的原始范围。
    auto* Local = DuplicateObject(Source, this);
    Local->ClearFlags(RF_Public | RF_Standalone);
    Local->SetFlags(RF_Transient);
    auto& Settings = Local->FloorSettings;
    if (Content.MainRooms != 0)
    {
        Settings.MainRoomsMin = Content.MainRooms;
        Settings.MainRoomsMax = Content.MainRooms;
    }
    if (Content.SideRooms != 0)
    {
        Settings.SideRoomsMin = Content.SideRooms;
        Settings.SideRoomsMax = Content.SideRooms;
    }
    if (Content.Branches != 0)
    {
        Settings.BranchesMin = Content.Branches;
        Settings.BranchesMax = Content.Branches;
    }
    Profile = Local;
    bResolvedContent = true;
    return true;
}

FString ADungeonGenerationRuntime::ComputeLayoutDigest() const
{
    FString Canonical = UDungeonLayoutLibrary::CanonicalLayout(Manifest.Layout) +
                        FString::Printf(TEXT("|spacing=%.9g"), Manifest.RoomSpacing);
    const auto& Content = Manifest.Content;
    if (Content.Version >= 1)
    {
        Canonical += FString::Printf(TEXT("|region-v1=%d|gen=%s|enc=%s|main=%d|side=%d|branches=%d"),
            Manifest.ExpeditionFloor, *Content.GenerationProfile.ToSoftObjectPath().ToString(),
            *Content.EncounterProfile.ToSoftObjectPath().ToString(), Content.MainRooms, Content.SideRooms, Content.Branches);
    }
    Content.AppendEncounterDigest(Canonical);
    Manifest.FloorEvent.AppendDigest(Canonical);
    return FMD5::HashAnsiString(*Canonical);
}

// 清单复制到客户端后尝试启动本地装配。
void ADungeonGenerationRuntime::OnRep_Manifest()
{
    StartLocalAssembly();
}

// 验证布局与摘要，创建门禁并请求房间流式加载；生成编号阻止重复装配。
void ADungeonGenerationRuntime::StartLocalAssembly()
{
    if (!HasActorBegunPlay() || !Manifest.GenerationId.IsValid() || Manifest.GenerationId == AssembledGeneration)
        return;
    if (AssembledGeneration.IsValid())
    {
        Fail(TEXT("RegenerationRequiresANewWorld"));
        return;
    }
    FString Error;
    if (!ResolveFloorContent(Error))
    {
        Fail(Error);
        return;
    }
    const bool Valid = Profile && Profile->bGenerateFullFloor
                           ? UDungeonLayoutLibrary::ValidateFloor(Profile, Manifest.Layout, Error)
                           : UDungeonLayoutLibrary::ValidateLayout(Profile, Manifest.Layout, Error);
    if (!Valid)
    {
        Fail(TEXT("ManifestInvalid:") + Error);
        return;
    }
    if (!FMath::IsNearlyEqual(Manifest.RoomSpacing, Profile->RoomSpacing))
    {
        Fail(TEXT("ProfileSpacingMismatch"));
        return;
    }
    // 各端仅从冻结目录复算一次。客户端本地的新报价不能覆盖房主已保存的旧价格。
    const auto ExpectedEvent = FExpeditionFloorEvent::Build(
        Manifest.Layout, Manifest.Content.FindBountyRoom(Manifest.Layout), Manifest.Content.EventCatalog);
    if (Manifest.FloorEvent != ExpectedEvent || ComputeLayoutDigest() != Manifest.Digest)
    {
        Fail(TEXT("ManifestDigestMismatch"));
        return;
    }
    AssembledGeneration = Manifest.GenerationId;
    for (const auto& Room : Manifest.Layout.Rooms)
        if (!Room.bPersistent && !FPackageName::DoesPackageExist(Room.Level.ToSoftObjectPath().GetLongPackageName()))
        {
            Fail(TEXT("TemplatePackageMissing:") + Room.TemplateId.ToString());
            return;
        }
    CreateDoorBarriers();
    if (!LocalFailure.IsEmpty())
        return;
    for (int32 I = 0; I < Manifest.Layout.Rooms.Num(); ++I)
    {
        const auto& Room = Manifest.Layout.Rooms[I];
        if (Room.bPersistent)
            continue;
        bool Success = false;
        const FString Name =
            TEXT("DG_") + Manifest.GenerationId.ToString(EGuidFormats::Digits) + TEXT("_") + Room.RoomId.ToString();
        auto* Level = ULevelStreamingDynamic::LoadLevelInstanceBySoftObjectPtr(
            GetWorld(), Room.Level, RoomCenter(I), FRotator(0, Room.QuarterTurns * 90.f, 0), Success, Name);
        if (!Success || !Level)
        {
            Fail(TEXT("TemplateLoadRequestFailed:") + Room.RoomId.ToString());
            return;
        }
        StreamingRooms.Add(Level);
    }
}

// 按清单格坐标和房间间距计算世界中心。
FVector ADungeonGenerationRuntime::RoomCenter(int32 Index) const
{
    const auto Cell = Manifest.Layout.Rooms[Index].Cell;
    return FVector(Cell.X * Manifest.RoomSpacing, Cell.Y * Manifest.RoomSpacing, 0);
}

// 封闭未连接出口，并在入口连接处建立等待全员就绪的安全门。
void ADungeonGenerationRuntime::CreateDoorBarriers()
{
    auto* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (!Cube)
    {
        Fail(TEXT("DoorBarrierMeshMissing"));
        return;
    }
    auto Make = [&](int32 Room, int32 Direction, bool Safety)
    {
        auto* Mesh = NewObject<UStaticMeshComponent>(this);
        Mesh->SetupAttachment(RootComponent);
        Mesh->SetStaticMesh(Cube);
        Mesh->SetCollisionProfileName(TEXT("BlockAll"));
        Mesh->SetCanEverAffectNavigation(!Safety);
        const FIntPoint D = UDungeonLayoutLibrary::Direction(Direction);
        Mesh->SetRelativeLocation(RoomCenter(Room) + FVector(D.X, D.Y, 0) * (Manifest.RoomSpacing * .5f) +
                                  FVector(0, 0, 140));
        Mesh->SetRelativeScale3D(Direction % 2 == 0 ? FVector(1, 8, 2.8f) : FVector(8, 1, 2.8f));
        Mesh->RegisterComponent();
        DoorBarriers.Add(Mesh);
        if (Safety)
            SafetyGate = Mesh;
    };
    for (int32 I = 0; I < Manifest.Layout.Rooms.Num(); ++I)
    {
        int32 Used = 0;
        for (const auto& Edge : Manifest.Layout.Connections)
        {
            const int32 Other = Edge.From == I ? Edge.To : Edge.To == I ? Edge.From : INDEX_NONE;
            if (Other != INDEX_NONE)
                Used |= 1 << UDungeonLayoutLibrary::DirectionIndex(Manifest.Layout.Rooms[Other].Cell -
                                                                   Manifest.Layout.Rooms[I].Cell);
        }
        for (int32 D = 0; D < 4; ++D)
        {
            if (!(Used & (1 << D)))
                Make(I, D, false);
            else if (I == 0)
                Make(I, D, true);
        }
    }
}

// 检查动态导航、房间地面、连接路径及实际门洞胶囊通行条件。
bool ADungeonGenerationRuntime::CheckNavigation(FString& Reason) const
{
    auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav)
    {
        Reason = TEXT("NavigationSystemMissing");
        return false;
    }
    const auto* Data = Nav->GetDefaultNavDataInstance(FNavigationSystem::DontCreate);
    if (!Data)
    {
        Reason = TEXT("NavigationDataMissing");
        return false;
    }
    if (Data->GetRuntimeGenerationMode() != ERuntimeGenerationType::Dynamic)
    {
        Reason = TEXT("DynamicNavigationRequired");
        return false;
    }
    if (UNavigationSystemV1::IsNavigationBeingBuiltOrLocked(GetWorld()))
    {
        Reason = TEXT("NavigationBuilding");
        return false;
    }
    TArray<FVector> Points;
    for (int32 I = 0; I < Manifest.Layout.Rooms.Num(); ++I)
    {
        FNavLocation Position;
        if (!Nav->ProjectPointToNavigation(RoomCenter(I) + FVector(0, 0, 80), Position, FVector(100, 100, 250), Data))
        {
            Reason = TEXT("RoomNotOnNavigation:") + Manifest.Layout.Rooms[I].RoomId.ToString();
            return false;
        }
        FHitResult Floor;
        FCollisionQueryParams Params(SCENE_QUERY_STAT(DungeonFloor), false, this);
        if (!GetWorld()->LineTraceSingleByChannel(Floor, RoomCenter(I) + FVector(200, 200, 500),
                                                  RoomCenter(I) + FVector(200, 200, -500), ECC_Visibility, Params) ||
            FMath::Abs(Floor.ImpactPoint.Z) > 30.f)
        {
            Reason = TEXT("RoomFloorCollisionMissing:") + Manifest.Layout.Rooms[I].RoomId.ToString();
            return false;
        }
        Points.Add(Position.Location);
    }
    for (const auto& Edge : Manifest.Layout.Connections)
    {
        const auto* Path =
            UNavigationSystemV1::FindPathToLocationSynchronously(GetWorld(), Points[Edge.From], Points[Edge.To]);
        if (!Path || !Path->IsValid() || Path->IsPartial())
        {
            Reason = TEXT("RoomConnectionNotNavigable:") + Manifest.Layout.Rooms[Edge.From].RoomId.ToString() +
                     TEXT("->") + Manifest.Layout.Rooms[Edge.To].RoomId.ToString();
            return false;
        }
    }
    // Navigation can omit Pawn-only/invisible blockers. Validate the physical
    // doorway separately, excluding the deliberate readiness gate and players.
    FCollisionQueryParams DoorParams(SCENE_QUERY_STAT(DungeonDoorway), false);
    if (SafetyGate)
        DoorParams.AddIgnoredComponent(SafetyGate.Get());
    float Radius = 42.f, HalfHeight = 96.f;
    for (TActorIterator<APawn> It(GetWorld()); It; ++It)
    {
        DoorParams.AddIgnoredActor(*It);
        if (const auto* Capsule = It->FindComponentByClass<UCapsuleComponent>())
        {
            Radius = FMath::Max(Radius, Capsule->GetScaledCapsuleRadius());
            HalfHeight = FMath::Max(HalfHeight, Capsule->GetScaledCapsuleHalfHeight());
        }
    }
    for (const auto& Edge : Manifest.Layout.Connections)
    {
        const FVector A = RoomCenter(Edge.From), B = RoomCenter(Edge.To);
        const FVector Direction = (B - A).GetSafeNormal();
        const FVector Seam = (A + B) * .5f;
        const FVector Center = Seam + FVector(0, 0, HalfHeight + 4.f);
        const FString EdgeId = Manifest.Layout.Rooms[Edge.From].RoomId.ToString() + TEXT("->") +
                               Manifest.Layout.Rooms[Edge.To].RoomId.ToString();
        FHitResult Hit;
        if (GetWorld()->SweepSingleByChannel(Hit, Center - Direction * 200.f, Center + Direction * 200.f,
                                             FQuat::Identity, ECC_Pawn,
                                             FCollisionShape::MakeCapsule(Radius, HalfHeight), DoorParams))
        {
            Reason = TEXT("DoorwayCollisionBlocked:") + EdgeId;
            return false;
        }
        for (float Offset : {-150.f, 0.f, 150.f})
        {
            const FVector FloorPoint = Seam + Direction * Offset;
            if (!GetWorld()->LineTraceSingleByChannel(Hit, FloorPoint + FVector(0, 0, 100),
                                                      FloorPoint - FVector(0, 0, 100), ECC_Pawn, DoorParams) ||
                FMath::Abs(Hit.ImpactPoint.Z) > 30.f)
            {
                Reason = TEXT("DoorwayFloorMissing:") + EdgeId;
                return false;
            }
        }
    }
    Reason.Reset();
    return true;
}

// 轮询装配及导航验证，等待全员确认后开门，超时则转入失败。
void ADungeonGenerationRuntime::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!HasActorBegunPlay())
        return;
    if (Phase == EDungeonGenerationPhase::Failed || !LocalFailure.IsEmpty())
    {
        if (SafetyGate)
        {
            SafetyGate->SetVisibility(true);
            SafetyGate->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        }
        return;
    }
    if (!AssembledGeneration.IsValid() && Manifest.GenerationId.IsValid())
        StartLocalAssembly();
    if (!bLocalReady && AssembledGeneration.IsValid() && LocalFailure.IsEmpty())
    {
        const bool Loaded = StreamingRooms.Num() == Manifest.Layout.Rooms.Num() - 1 &&
                            !StreamingRooms.ContainsByPredicate(
                                [](const auto& Level)
                                {
                                    return !Level || !Level->IsLevelLoaded() || !Level->IsLevelVisible();
                                });
        PendingReason = TEXT("WaitingForStreaming");
        if (Loaded && CheckNavigation(PendingReason))
        {
            if (!Manifest.FloorEvent.RoomId.IsNone() && GetNetMode() != NM_DedicatedServer)
            {
                const int32 Index = Manifest.Layout.Rooms.IndexOfByPredicate([this](const auto& Room)
                {
                    return Room.RoomId == Manifest.FloorEvent.RoomId;
                });
                // 入口是唯一常驻房，后续房间按清单顺序装载。
                if (StreamingRooms.IsValidIndex(Index - 1))
                {
                    PrepareEventLevel(*StreamingRooms[Index - 1]->GetLoadedLevel());
                }
            }
            bLocalReady = true;
            if (HasAuthority())
                Phase = EDungeonGenerationPhase::WaitingForPlayers;
        }
    }
    if (HasAuthority() && Phase != EDungeonGenerationPhase::Ready && ReadyPlayers > 0)
    {
        // 上报、掉线和本地导航完成可能发生在不同帧。开门前按本次连接再次核对。
        RefreshReadyMembers();
    }
    if (HasAuthority() && bLocalReady && Barrier.IsReady() && Phase != EDungeonGenerationPhase::Ready)
    {
        Phase = EDungeonGenerationPhase::Ready;
        ForceNetUpdate();
        UE_LOG(LogTemp, Display, TEXT("DungeonGeneration Ready seed=%d digest=%s players=%d"), Manifest.Layout.Seed,
               *Manifest.Digest, ReadyPlayers);
    }
    if (SafetyGate)
    {
        const bool Open = CanLocalPlayerMove();
        SafetyGate->SetCollisionEnabled(Open ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics);
        SafetyGate->SetVisibility(!Open);
    }
    if (CanLocalPlayerMove() && !Themes && GetNetMode() != NM_DedicatedServer && CVarDungeonThemes.GetValueOnGameThread())
    {
        InitializeThemes();
    }
    const double Timeout = Profile ? Profile->ReadyTimeout : 30.f;
    if ((!bLocalReady || Phase != EDungeonGenerationPhase::Ready) && FPlatformTime::Seconds() - StartedAt > Timeout)
        Fail(TEXT("ReadyTimeout:") + (bLocalReady ? TEXT("WaitingForPlayers") : PendingReason));
}

// 地牢就绪后交付本地视觉组件，保留清单索引和流式实例的对应关系。
void ADungeonGenerationRuntime::InitializeThemes()
{
    TArray<ULevel*> Levels;
    int32 StreamingIndex = 0;
    for (const FDungeonRoomPlacement& Room : Manifest.Layout.Rooms)
    {
        Levels.Add(Room.bPersistent ? GetLevel() : StreamingRooms[StreamingIndex++]->GetLoadedLevel());
    }

    const TSoftClassPtr<UDungeonThemeComponent> Blueprint(FSoftObjectPath(
        TEXT("/Game/ThemeSystem/BP_ThemeApplyComponent.BP_ThemeApplyComponent_C")));
    UClass* ThemeClass = Blueprint.LoadSynchronous();
    Themes = NewObject<UDungeonThemeComponent>(this, ThemeClass ? ThemeClass : UDungeonThemeComponent::StaticClass());
    AddInstanceComponent(Themes);
    Themes->RegisterComponent();
    Themes->InitializeFloor(Manifest.Layout, Manifest.RoomSpacing, Levels, &Manifest.Content);
}

// 确认上报者仍属于当前服务器世界的玩家列表。
bool ADungeonGenerationRuntime::IsCurrentController(const ADungeonGenerationController* Controller) const
{
    if (!HasAuthority() || !IsValid(Controller) || Controller->IsActorBeingDestroyed() ||
        Controller->GetWorld() != GetWorld() || !IsValid(Controller->PlayerState) ||
        Controller->PlayerState->IsInactive() || Controller->PlayerState->GetPlayerId() < 0)
    {
        return false;
    }
    // 正在关闭的远端连接可能尚未从 World 控制器迭代器移除。单机和房主本地无需 NetConnection。
    if (GetNetMode() != NM_Standalone && !Controller->IsLocalController())
    {
        const UNetConnection* Connection = Controller->GetNetConnection();
        if (!IsValid(Connection) || Connection->IsClosingOrClosed())
        {
            return false;
        }
    }
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (It->Get() == Controller)
        {
            return true;
        }
    }
    return false;
}

void ADungeonGenerationRuntime::RefreshReadyMembers()
{
    const int32 CurrentCount = Barrier.RetainCurrentMembers([this](FObjectKey Key)
    {
        return IsCurrentController(Cast<ADungeonGenerationController>(Key.ResolveObjectPtr()));
    });
    if (ReadyPlayers != CurrentCount)
    {
        ReadyPlayers = CurrentCount;
        ForceNetUpdate();
    }
}

// 校验当前控制器后提交就绪屏障，成功时同步就绪人数。
void ADungeonGenerationRuntime::ReportReady(ADungeonGenerationController* Controller, FGuid Generation,
                                            const FString& Digest)
{
    if (Phase == EDungeonGenerationPhase::Ready || Phase == EDungeonGenerationPhase::Failed ||
        !IsCurrentController(Controller))
    {
        return;
    }
    if (Barrier.Acknowledge(FObjectKey(Controller), Generation, Digest))
    {
        RefreshReadyMembers();
    }
}

// 仅接收当前玩家对本次生成的失败报告。
void ADungeonGenerationRuntime::ReportFailure(ADungeonGenerationController* Controller, FGuid Generation,
                                              const FString& Reason)
{
    if (IsCurrentController(Controller) && Manifest.GenerationId == Generation &&
        Phase != EDungeonGenerationPhase::Failed)
        Fail(FString::Printf(TEXT("Client%d:%s"), Controller->PlayerState->GetPlayerId(), *Reason.Left(200)));
}

// 记录本地失败并关闭安全门，服务器同时复制失败阶段。
void ADungeonGenerationRuntime::Fail(const FString& Reason)
{
    LocalFailure = Reason;
    if (HasAuthority())
    {
        FailureReason = Reason;
        Phase = EDungeonGenerationPhase::Failed;
        ForceNetUpdate();
    }
    if (SafetyGate)
    {
        SafetyGate->SetVisibility(true);
        SafetyGate->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    }
    UE_LOG(LogTemp, Warning, TEXT("DungeonGeneration Failed: %s"), *Reason);
}

// 序列化布局、连接、加载进度和门禁状态用于诊断。
FString ADungeonGenerationRuntime::GetGenerationReport() const
{
    auto Report = MakeShared<FJsonObject>();
    Report->SetStringField(TEXT("world"), GetWorld() ? GetWorld()->GetMapName() : TEXT("none"));
    Report->SetBoolField(TEXT("authority"), HasAuthority());
    Report->SetStringField(TEXT("generation_id"), Manifest.GenerationId.ToString());
    Report->SetStringField(TEXT("digest"), Manifest.Digest);
    Report->SetStringField(TEXT("phase"), UEnum::GetValueAsString(Phase));
    Report->SetStringField(TEXT("error"), LocalFailure.IsEmpty() ? FailureReason : LocalFailure);
    Report->SetStringField(TEXT("pending"), PendingReason);
    Report->SetNumberField(TEXT("seed"), Manifest.Layout.Seed);
    Report->SetNumberField(TEXT("layout_version"), Manifest.Layout.Version);
    Report->SetNumberField(TEXT("expedition_floor"), Manifest.ExpeditionFloor);
    Report->SetStringField(TEXT("generation_override"), Manifest.Content.GenerationProfile.ToString());
    Report->SetStringField(TEXT("encounter_override"), Manifest.Content.EncounterProfile.ToString());
    Report->SetNumberField(TEXT("main_path_length"), Manifest.Layout.MainPathLength);
    Report->SetBoolField(TEXT("used_fallback"), Manifest.Layout.bUsedFallback);
    Report->SetBoolField(TEXT("diversity_relaxed"), Manifest.Layout.bDiversityRelaxed);
    Report->SetNumberField(TEXT("placement_attempts"), Manifest.Layout.PlacementAttempts);
    Report->SetNumberField(TEXT("search_steps"), Manifest.Layout.SearchSteps);
    Report->SetNumberField(TEXT("generation_ms"), GenerationMilliseconds);
    Report->SetNumberField(TEXT("expected_players"), Manifest.ExpectedPlayers);
    Report->SetNumberField(TEXT("ready_players"), ReadyPlayers);
    Report->SetNumberField(TEXT("streamed_rooms"), StreamingRooms.Num());
    int32 Loaded = 0;
    for (const auto& Level : StreamingRooms)
        if (Level && Level->IsLevelLoaded() && Level->IsLevelVisible())
            ++Loaded;
    Report->SetNumberField(TEXT("loaded_rooms"), Loaded);
    Report->SetBoolField(TEXT("local_ready"), bLocalReady);
    Report->SetBoolField(TEXT("gate_closed"),
                         SafetyGate && SafetyGate->GetCollisionEnabled() != ECollisionEnabled::NoCollision);
    Report->SetNumberField(TEXT("door_barriers"), DoorBarriers.Num());
    Report->SetNumberField(TEXT("elapsed_seconds"), StartedAt > 0 ? FPlatformTime::Seconds() - StartedAt : 0);
    TArray<TSharedPtr<FJsonValue>> Rooms;
    for (int32 I = 0; I < Manifest.Layout.Rooms.Num(); ++I)
    {
        const auto& Room = Manifest.Layout.Rooms[I];
        auto Item = MakeShared<FJsonObject>();
        Item->SetStringField(TEXT("id"), Room.RoomId.ToString());
        Item->SetStringField(TEXT("template"), Room.TemplateId.ToString());
        Item->SetStringField(TEXT("role"), UEnum::GetValueAsString(Room.Role));
        Item->SetNumberField(TEXT("main_index"), Room.MainPathIndex);
        Item->SetNumberField(TEXT("branch_id"), Room.BranchId);
        Item->SetNumberField(TEXT("cell_x"), Room.Cell.X);
        Item->SetNumberField(TEXT("cell_y"), Room.Cell.Y);
        Item->SetStringField(TEXT("level"), Room.Level.ToSoftObjectPath().ToString());
        Item->SetBoolField(TEXT("persistent"), Room.bPersistent);
        const FVector Center = RoomCenter(I);
        Item->SetNumberField(TEXT("x"), Center.X);
        Item->SetNumberField(TEXT("y"), Center.Y);
        Item->SetNumberField(TEXT("yaw"), Room.QuarterTurns * 90);
        Rooms.Add(MakeShared<FJsonValueObject>(Item));
    }
    Report->SetArrayField(TEXT("rooms"), Rooms);
    TArray<TSharedPtr<FJsonValue>> Connections;
    for (const auto& Edge : Manifest.Layout.Connections)
    {
        auto Item = MakeShared<FJsonObject>();
        Item->SetNumberField(TEXT("from"), Edge.From);
        Item->SetNumberField(TEXT("to"), Edge.To);
        Connections.Add(MakeShared<FJsonValueObject>(Item));
    }
    Report->SetArrayField(TEXT("connections"), Connections);
    if (Themes)
    {
        Report->SetStringField(TEXT("theme"), Themes->GetThemeReport());
    }
    FString Json;
    FJsonSerializer::Serialize(Report, TJsonWriterFactory<>::Create(&Json));
    return Json;
}

// 退出时释放本对象持有的资源与状态，并调用父类结束生命周期。
void ADungeonGenerationRuntime::EndPlay(EEndPlayReason::Type Reason)
{
    if (Themes)
    {
        Themes->DestroyComponent();
        Themes = nullptr;
    }
    for (const auto& Level : StreamingRooms)
        if (IsValid(Level))
        {
            Level->SetShouldBeVisible(false);
            Level->SetShouldBeLoaded(false);
            Level->SetIsRequestingUnloadAndRemoval(true);
        }
    StreamingRooms.Reset();
    for (const auto& Mesh : DoorBarriers)
        if (IsValid(Mesh))
            Mesh->DestroyComponent();
    DoorBarriers.Reset();
    SafetyGate = nullptr;
    Super::EndPlay(Reason);
}
