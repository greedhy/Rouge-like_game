// 主要调用链：逐帧等待地图就绪 → 初始化本局 → 开始遭遇 → 分帧生成 → 死亡结算 → 清场或失败 → 退出清理。
#include "Roguelike/DungeonRunDirector.h"
#include "MyAbilityTypes.h"
#include "Roguelike/DungeonDownCause.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Roguelike/ExpeditionSession.h"
#include "StoneGolem/StoneGolemCharacter.h"
#include "Algo/Count.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunProfile.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Defense/PerfectDodgeComponent.h"
#include "AbilitySystem/Prototypes/PrototypeRuntime.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "AbilitySystemComponent.h"
#include "Actor/MyProjectile.h"
#include "Backpack/BackpackComponent.h"
#include "Backpack/ItemDefinition.h"
#include "Boss/BossPatternDirectorComponent.h"
#include "Character/EnemyCharacter.h"
#include "Character/GruxEnemyCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "NavigationSystem.h"
#include "Net/UnrealNetwork.h"
#include "Player/MyPlayerState.h"
#include "PureMass/PureMassIncomingDamageEffect.h"
#include "PureMass/PureMassRuntime.h"
#include "PureMass/PureMassCrowd.h"
#include "PureMass/PureMassSubsystem.h"
#include "TimerManager.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"

namespace
{
    // 检查对象有效性及战斗接口死亡状态。
    bool Living(const AActor* Actor)
    {
        return IsValid(Actor) && (!Actor->Implements<UCombatInterface>() || !ICombatInterface::Execute_IsDead(Actor));
    }

    struct FGuardianSpawn
    {
        TSoftClassPtr<AEnemyCharacter> Class;
        float HealthScale = 1.f;
        int32 Guards = 2;
    };

    /** 新远征直接读取冻结的首领。旧存档和直接打开地图仍使用建立它们时的配置入口。 */
    FGuardianSpawn SelectGuardian(const FDungeonGenerationManifest& Manifest, const UDungeonRunProfile& Profile)
    {
        if (Manifest.Content.Version >= 2)
        {
            return {Manifest.Content.GuardianClass, Manifest.Content.GuardianHealthScale, Manifest.Content.GuardCount};
        }
        if (Manifest.ExpeditionFloor > 0)
        {
            const auto* Region = GetDefault<UExpeditionGuideSettings>()->FindFloor(Manifest.ExpeditionFloor);
            if (!Region)
            {
                return {};
            }
            return {Region->GuardianClass, Region->GuardianHealthScale, Region->GuardCount};
        }
        return {Profile.BossClass, 1.f, 2};
    }
} // namespace
// 建立复制宿主和逐帧调度，等待地图就绪后初始化本局。
ADungeonRunDirector::ADungeonRunDirector()
{
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
    static ConstructorHelpers::FObjectFinder<USkeletalMesh> Mesh(
        TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_RPGHeroPolyart.SK_RPGHeroPolyart"));
    static ConstructorHelpers::FObjectFinder<UAnimSequence> Idle(
        TEXT("/Game/RPGHeroSquad/Animation/RPGHero/Anim_Idle_RPGHero.Anim_Idle_RPGHero"));
    CartographerMesh = Mesh.Object;
    CartographerIdle = Idle.Object;
    static ConstructorHelpers::FObjectFinder<USkeletalMesh> Smith(
        TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_TinyHeroPolyart.SK_TinyHeroPolyart"));
    static ConstructorHelpers::FObjectFinder<USkeletalMesh> Tutor(
        TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_TinyHeroGirlPolyart.SK_TinyHeroGirlPolyart"));
    static ConstructorHelpers::FObjectFinder<UAnimSequence> TinyIdle(
        TEXT("/Game/RPGHeroSquad/Animation/TinyHero/Anim_Idle_Normal_TinyHero.Anim_Idle_Normal_TinyHero"));
    SmithMesh = Smith.Object;
    TutorMesh = Tutor.Object;
    ResidentIdle = TinyIdle.Object;
    bReplicates = true;
    bAlwaysRelevant = true;
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.TickInterval = 0.f;
}
// 登记需要同步给客户端的运行状态字段。
void ADungeonRunDirector::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ADungeonRunDirector, RunId);
    DOREPLIFETIME(ADungeonRunDirector, ExpeditionId);
    DOREPLIFETIME(ADungeonRunDirector, ExpeditionFloor);
    DOREPLIFETIME(ADungeonRunDirector, CommittedSafeRoom);
    DOREPLIFETIME(ADungeonRunDirector, BlockedAutosave);
    DOREPLIFETIME(ADungeonRunDirector, ExitVoteStatus);
    DOREPLIFETIME(ADungeonRunDirector, ExitVoteRevision);
    DOREPLIFETIME(ADungeonRunDirector, bExpeditionPartyReady);
    DOREPLIFETIME(ADungeonRunDirector, Phase);
    DOREPLIFETIME(ADungeonRunDirector, Rooms);
    DOREPLIFETIME(ADungeonRunDirector, CartographerRoom);
    DOREPLIFETIME(ADungeonRunDirector, OpenDoors);
    DOREPLIFETIME(ADungeonRunDirector, FailureReason);
    DOREPLIFETIME(ADungeonRunDirector, ActiveRoom);
    DOREPLIFETIME(ADungeonRunDirector, Boss);
    DOREPLIFETIME(ADungeonRunDirector, PulseCenter);
    DOREPLIFETIME(ADungeonRunDirector, bPulseWarning);
}
// 在指定世界查找局内导演供战斗和交互入口使用。
ADungeonRunDirector* ADungeonRunDirector::Find(const UWorld* World)
{
    if (World)
        for (TActorIterator<ADungeonRunDirector> It(World); It; ++It)
            return *It;
    return nullptr;
}

// 距离和成员身份以本次伤害为准，留在场上的尸体不会继续提供减伤。
float ADungeonRunDirector::GetEliteProtectionMultiplier(AEnemyCharacter* Target) const
{
    constexpr float Radius = 600.f;
    constexpr float DamageMultiplier = 0.75f;
    const auto* Elite = ProtectiveElite.Get();
    if (!Elite || !IsValid(Target) || Elite == Target || !HasAuthority() || Phase != EDungeonRunPhase::Encounter ||
        bCleaningUp || Elite->IsDead_Implementation() || Elite->GetDungeonEliteAffix() != EDungeonEliteAffix::Protective ||
        Target->IsDead_Implementation() || Target->IsDungeonPoolSleeping() || !ActorTargets.Contains(Target) ||
        Elite->MonsterRoomId.IsNone() || Elite->MonsterRoomId != Target->MonsterRoomId)
    {
        return 1.f;
    }
    return FVector::DistSquared(Elite->GetActorLocation(), Target->GetActorLocation()) <= FMath::Square(Radius)
               ? DamageMultiplier
               : 1.f;
}
// 优先返回缓存的生成宿主，否则遍历当前世界查找。
ADungeonGenerationRuntime* ADungeonRunDirector::GetGeneration() const
{
    if (Generation)
        return Generation;
    if (GetWorld())
        for (TActorIterator<ADungeonGenerationRuntime> It(GetWorld()); It; ++It)
            return *It;
    return nullptr;
}
// 将有效房间格坐标换算为世界中心。
FVector ADungeonRunDirector::GetRoomCenter(int32 Index) const
{
    const auto* G = GetGeneration();
    if (!G || !G->Manifest.Layout.Rooms.IsValidIndex(Index))
        return FVector::ZeroVector;
    const auto Cell = G->Manifest.Layout.Rooms[Index].Cell;
    return FVector(Cell.X * G->Manifest.RoomSpacing, Cell.Y * G->Manifest.RoomSpacing, 0);
}
// 校验坐标范围后量化网格并查找对应房间。
int32 ADungeonRunDirector::GetRoomIndex(const FVector& P) const
{
    const auto* G = GetGeneration();
    if (!G || P.ContainsNaN() || FMath::Abs(P.Z) > 1000 || G->Manifest.RoomSpacing < 1 ||
        FMath::Abs(P.X / G->Manifest.RoomSpacing) > 32769 || FMath::Abs(P.Y / G->Manifest.RoomSpacing) > 32769)
        return INDEX_NONE;
    FIntPoint Cell(FMath::FloorToInt(P.X / G->Manifest.RoomSpacing + .5),
                   FMath::FloorToInt(P.Y / G->Manifest.RoomSpacing + .5));
    return G->Manifest.Layout.Rooms.IndexOfByPredicate(
        [&](const FDungeonRoomPlacement& R)
        {
            return R.Cell == Cell;
        });
}
// 依据遭遇标志识别受本局管理的敌人。
bool ADungeonRunDirector::IsManagedEnemy(const AActor* Actor)
{
    if (!IsValid(Actor))
        return false;
    const auto* Enemy = Cast<AEnemyCharacter>(Actor);
    return (Enemy && Enemy->bDungeonEncounter) ||
           (Actor->HasAuthority() && Actor->ActorHasTag(TEXT("DungeonEncounter")));
}
// 检查存活、世界、阶段和房间，仅放行当前遭遇的玩家与敌人交战。
bool ADungeonRunDirector::AllowsCombat(const AActor* Source, const AActor* Target)
{
    const UWorld* World = Target ? Target->GetWorld() : Source ? Source->GetWorld() : nullptr;
    const auto* Run = Find(World);
    if (!Run)
        return true;
    if (!Living(Source) || !Living(Target) || Source->GetWorld() != World ||
        Run->Phase != EDungeonRunPhase::Encounter || Run->ActiveRoom == INDEX_NONE)
        return false;
    if (!(Source->IsA<ADungeonPlayerCharacter>() && IsManagedEnemy(Target)) &&
        !(Target->IsA<ADungeonPlayerCharacter>() && IsManagedEnemy(Source)))
        return false;
    return Run->GetRoomIndex(Source->GetActorLocation()) == Run->ActiveRoom &&
           Run->GetRoomIndex(Target->GetActorLocation()) == Run->ActiveRoom;
}
// 服务端按请求查询当前世界，不缓存跨地图的导演指针。房主通知队友返回后也不再受理迟到的操作。
bool ADungeonRunDirector::AreExpeditionActionsPaused(const UWorld* World)
{
    const auto* Director = Find(World);
    return Director && (Director->BlockedAutosave != EExpeditionAutosave::None || Director->IsHostReturningToCamp());
}

// 结合玩家身份、存活状态和地图就绪阶段判断操作资格。
bool ADungeonRunDirector::CanPlayerAct(const ADungeonRunController* PC) const
{
    auto* G = GetGeneration();
    // 拒写期间阻止拾取、整理、换装、房间交互和技能输入改动已经固定的安全点。
    return BlockedAutosave == EExpeditionAutosave::None && !IsHostReturningToCamp() &&
           (!ExpeditionId.IsValid() || bExpeditionPartyReady) && PC && PC->GetWorld() == GetWorld() &&
           PC->PlayerState && Living(PC->GetPawn()) && PC->GetPawn()->IsA<ADungeonPlayerCharacter>() && G &&
           G->CanLocalPlayerMove() &&
           (Phase == EDungeonRunPhase::Exploring || Phase == EDungeonRunPhase::Encounter ||
            Phase == EDungeonRunPhase::Victory);
}

bool ADungeonRunDirector::CanChangeInventory(const AActor* InventoryOwner)
{
    if (!IsValid(InventoryOwner) || !InventoryOwner->HasAuthority() || !InventoryOwner->GetWorld())
    {
        return false;
    }
    const UWorld* World = InventoryOwner->GetWorld();
    const FGuid Expedition = ExpeditionDeparture::GetExpeditionId(World);
    if (!Expedition.IsValid())
    {
        return true;
    }
    // URL 在导演构建前就可读取。恢复与真实终局之间的允许期，还必须对应同一世界、同一角色的活动账本。
    const auto* Director = Find(World);
    const auto* State = Cast<AMyPlayerState>(InventoryOwner);
    const auto* PC = State ? Cast<ADungeonRunController>(State->GetPlayerController()) : nullptr;
    if (!Director || Director->ExpeditionId != Expedition || !Director->bExpeditionPartyReady ||
        !PC || PC->GetPlayerState<AMyPlayerState>() != State || !Director->CanPlayerAct(PC))
    {
        return false;
    }
    const auto* Game = Director->GetGameInstance();
    const auto* Session = Game ? Game->GetSubsystem<UExpeditionSessionSubsystem>() : nullptr;
    const auto* Journal = Session ? Session->Current() : nullptr;
    return Journal && Journal->Expedition == Expedition && Journal->Outcome == EExpeditionOutcome::Active &&
           !Journal->DestinationFloor && Session->FindMember(PC->GetExpeditionCharacterId());
}
// 推进服务器逻辑并采样性能，本地生成就绪后才创建和更新遭遇表现。
void ADungeonRunDirector::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!Generation)
        Generation = GetGeneration();
    if (Generation && Generation->EncounterOverride)
    {
        Profile = Generation->EncounterOverride;
    }
    if (HasAuthority())
    {
        DrainPoolReturns();
        TickAuthority();
    }
    SamplePerformance(DeltaSeconds);
    // Creating gameplay doors before these checks would invalidate the generation nav probe.
    // A late client can receive server Ready before its own streaming/navigation
    // probe completes. Closed encounter doors would invalidate that local probe.
    if (Generation && Generation->CanLocalPlayerMove() && !Rooms.IsEmpty())
    {
        if (!bLocalBuilt)
            BuildLocalPresentation();
        ApplyDoorPresentation();
    }
}

// 验证怪物名单并异步加载类资源，轮询完成状态及超时。
bool ADungeonRunDirector::PrepareEnemyAssets()
{
    if (!Profile)
    {
        FailRun(TEXT("MissingGameplayProfile"));
        return false;
    }
    FString RosterError;
    if (!Profile->ValidateNormalRoster(RosterError))
    {
        FailRun(RosterError);
        return false;
    }
    if (!bEnemyLoadRequested)
    {
        TArray<FSoftObjectPath> Paths;
        Paths.AddUnique(Profile->EliteClass.ToSoftObjectPath());
        Paths.AddUnique(Profile->BossClass.ToSoftObjectPath());
        if (Generation->Manifest.ExpeditionFloor > 0)
        {
            const auto Guardian = SelectGuardian(Generation->Manifest, *Profile);
            if (Guardian.Class.IsNull() || !FMath::IsFinite(Guardian.HealthScale) || Guardian.HealthScale <= 0 ||
                Guardian.Guards < 0 || Guardian.Guards > 6)
            {
                FailRun(TEXT("本层缺少可用的守关遭遇配置。"));
                return false;
            }
            if (!Generation->Manifest.Content.ValidateFormations(*Profile, RosterError))
            {
                FailRun(RosterError);
                return false;
            }
            Paths.AddUnique(Guardian.Class.ToSoftObjectPath());
        }
        if (!Profile->NormalClass.IsNull())
            Paths.AddUnique(Profile->NormalClass.ToSoftObjectPath());
        for (const auto& Entry : Profile->NormalRoster)
            Paths.AddUnique(Entry.EnemyClass.ToSoftObjectPath());
        for (const auto& Path : Paths)
            if (!Path.IsValid())
            {
                FailRun(TEXT("InvalidEnemyAssetPath"));
                return false;
            }
        bEnemyLoadRequested = true;
        EnemyLoadStarted = FPlatformTime::Seconds();
        EnemyLoadHandle = UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
        if (!EnemyLoadHandle.IsValid())
        {
            FailRun(TEXT("EnemyAssetLoadRequestFailed"));
            return false;
        }
    }
    if (!EnemyLoadHandle->HasLoadCompleted())
    {
        if (FPlatformTime::Seconds() - EnemyLoadStarted > Profile->EnemyLoadTimeout)
            FailRun(TEXT("EnemyAssetLoadTimeout"));
        return false;
    }
    if (!Profile->EliteClass.Get() || !Profile->BossClass.Get() ||
        (!Profile->NormalClass.IsNull() && !Profile->NormalClass.Get()))
    {
        FailRun(TEXT("EnemyAssetLoadFailed"));
        return false;
    }
    if (Generation->Manifest.ExpeditionFloor > 0)
    {
        UClass* Guardian = SelectGuardian(Generation->Manifest, *Profile).Class.Get();
        if (!Guardian || Guardian->HasAnyClassFlags(CLASS_Abstract) || !Guardian->IsChildOf(AEnemyCharacter::StaticClass()))
        {
            FailRun(TEXT("本层守关敌人加载失败，无法开始远征。"));
            return false;
        }
    }
    for (const auto& Entry : Profile->NormalRoster)
        if (!Entry.EnemyClass.Get() || Entry.EnemyClass->HasAnyClassFlags(CLASS_Abstract) ||
            !Entry.EnemyClass->IsChildOf(AEnemyCharacter::StaticClass()))
        {
            FailRun(FString::Printf(TEXT("NormalRosterLoadFailed:%s"), *Entry.Id.ToString()));
            return false;
        }
    return true;
}
// 校验配置，初始化模型与经济服务，绑定实体移除及效果生成监听后进入探索。
bool ADungeonRunDirector::InitializeRun()
{
    if (!Profile || !FMath::IsFinite(Profile->NormalHealth) || Profile->NormalHealth <= 0 ||
        !Profile->ItemDefinitions || Profile->ChestItems.IsEmpty() || Profile->Offers.Num() != 3 ||
        !Profile->EliteClass.Get() || !Profile->BossClass.Get() || Profile->CombatCoins < 1 ||
        Profile->EliteCoins < 1 || Profile->BossCoins < 1 || !FMath::IsFinite(Profile->EliteHealth) ||
        Profile->EliteHealth <= 0 || !FMath::IsFinite(Profile->BossHealth) || Profile->BossHealth <= 0 ||
        !FMath::IsFinite(Profile->BossPulseDamage) || Profile->BossPulseDamage <= 0 ||
        !FMath::IsFinite(Profile->BossPulseRadius) || Profile->BossPulseRadius <= 0 ||
        Profile->BossPulseRadius > 1000 || !FMath::IsFinite(Profile->ReviveFraction) || Profile->ReviveFraction <= 0 ||
        Profile->ReviveFraction > 1)
    {
        FailRun(TEXT("InvalidGameplayProfile"));
        return false;
    }
    FString EliteError;
    if (!Profile->ValidateEliteAffixes(EliteError))
    {
        FailRun(EliteError);
        return false;
    }
    for (const auto& Item : Profile->ChestItems)
        if (!Profile->ItemDefinitions->FindDefinition(Item))
        {
            FailRun(TEXT("UnknownChestItem"));
            return false;
        }
    for (const auto& Offer : Profile->Offers)
        if (Offer.Price <= 0 || !Profile->ItemDefinitions->FindDefinition(Offer.ItemId))
        {
            FailRun(TEXT("InvalidShopOffer"));
            return false;
        }
    if (!Profile->NormalClass.IsNull() && !Profile->NormalClass.Get())
    {
        FailRun(TEXT("InvalidNormalEnemyClass"));
        return false;
    }
    if (!Model.Initialize(Generation->Manifest.Layout))
    {
        FailRun(Model.Error);
        return false;
    }
    // 复用支路模板的几何和门，只替换服务角色。后续宝箱清单、可见标识和安全点都以此模型为准。
    const auto& FloorEvent = Generation->Manifest.FloorEvent;
    if (!FloorEvent.RoomId.IsNone())
    {
        auto* Board = Model.Rooms.FindByPredicate([&FloorEvent](const FDungeonRoomProgress& Room)
        {
            return Room.RoomId == FloorEvent.RoomId;
        });
        if (!Board || Board->Role != EDungeonRoomRole::Treasure)
        {
            FailRun(TEXT("InvalidEventRoomPlacement"));
            return false;
        }
        Board->Role = EDungeonRoomRole::Event;
    }
    RunId = Generation->Manifest.GenerationId;
    if (!OpenExpedition())
    {
        return false;
    }
    Economy = NewObject<UDungeonRunEconomy>(this);
    Mass = GetWorld()->GetSubsystem<UPureMassSubsystem>();
    if (!Mass || !Economy->Initialize(RunId))
    {
        FailRun(TEXT("RunServicesUnavailable"));
        return false;
    }
    if (Profile->bUseMassMelee)
    {
        if (!Profile->MonsterType)
        {
            FailRun(TEXT("MissingMassMeleeType"));
            return false;
        }
        bool HasCrowd = false;
        for (TActorIterator<APureMassCrowd> It(GetWorld()); It; ++It)
        {
            HasCrowd = true;
            break;
        }
        if (!HasCrowd && !GetWorld()->SpawnActor<APureMassCrowd>())
        {
            FailRun(TEXT("MassCrowdSpawnFailed"));
            return false;
        }
    }
    Mass->Enable();
    MassRemovedHandle = Mass->OnMonsterRemoved.AddUObject(this, &ADungeonRunDirector::OnMassRemoved);
    EffectSpawnHandle = GetWorld()->AddOnActorSpawnedHandler(
        FOnActorSpawned::FDelegate::CreateUObject(this, &ADungeonRunDirector::TrackEffect));
    for (int32 I = 0; I < Model.Rooms.Num(); ++I)
        if (Model.Rooms[I].Role == EDungeonRoomRole::Treasure)
        {
            FRandomStream Stream(HashCombineFast(uint32(Generation->Seed), HashCombineFast(0x43484553u, uint32(I))));
            ChestItems.Add(I, Profile->ChestItems[Stream.RandRange(0, Profile->ChestItems.Num() - 1)]);
            ChestQuantities.Add(I, Stream.RandRange(1, 2));
        }
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        if (auto* PC = Cast<ADungeonRunController>(It->Get()))
            if (auto* PS = PC->GetPlayerState<AMyPlayerState>())
                if (auto* Bag = PS->GetBackpackComponent())
                    Bag->SetItemDefinitions(Profile->ItemDefinitions);
    Phase = EDungeonRunPhase::Exploring;
    SynchronizeState();
    UpdatePlayerViews();
    return true;
}
// 等待资源和地图就绪，检查团灭与边界，推进波次并安排帧内出怪。
void ADungeonRunDirector::TickAuthority()
{
    // 客人先离开，房主随后旅行。这段时间的连接名单不能用于团灭、清场或安全点提交。
    if (Phase == EDungeonRunPhase::Failed || Phase == EDungeonRunPhase::Finished || !Generation ||
        IsHostReturningToCamp())
    {
        return;
    }
    if (Generation->Phase == EDungeonGenerationPhase::Failed)
    {
        FailRun(Generation->FailureReason);
        return;
    }
    if (Phase == EDungeonRunPhase::Loading && !Generation->Manifest.GenerationId.IsValid())
    {
        return;
    }
    if (Phase == EDungeonRunPhase::Loading && !PrepareEnemyAssets())
        return;
    if (Phase == EDungeonRunPhase::Loading && (Generation->Phase != EDungeonGenerationPhase::Ready || !InitializeRun()))
        return;
    if (ExpeditionId.IsValid() && !bExpeditionPartyReady && !PrepareExpeditionParty())
    {
        return;
    }
    EnforceBoundaries();
    UpdateExitVotes();
    if (Phase == EDungeonRunPhase::Failed)
    {
        return;
    }
    // 掉线检测和过期表决仍在运行。只有房主明确请求时才写盘，不能在每帧重试。
    const int32 SavedEncounter =
        BlockedAutosave == EExpeditionAutosave::BeforeEncounter ? Model.GatheringRoom : INDEX_NONE;
    if (BlockedAutosave != EExpeditionAutosave::None && !RetryBlockedAutosave())
    {
        return;
    }
    TArray<int32> PlayerRooms;
    TArray<bool> Safe;
    int32 Players = 0;
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        if (auto* PC = Cast<ADungeonRunController>(It->Get()))
            if (auto* Pawn = Cast<ADungeonPlayerCharacter>(PC->GetPawn()))
            {
                ++Players;
                if (!Living(Pawn))
                    continue;
                const int32 Room = GetRoomIndex(Pawn->GetActorLocation());
                PlayerRooms.Add(Room);
                const FVector D = Pawn->GetActorLocation() - GetRoomCenter(Room);
                Safe.Add(Room != INDEX_NONE && FMath::Abs(D.X) < 900 && FMath::Abs(D.Y) < 900);
            }
    if (Players > 0 && PlayerRooms.IsEmpty())
    {
        FailRun(TEXT("AllPlayersDown"));
        return;
    }
    if (!Model.Encounter.Error.IsEmpty())
    {
        FailRun(Model.Encounter.Error);
        return;
    }
    if (Model.ActiveRoom == INDEX_NONE)
    {
        const int32 Ready = Model.Observe(PlayerRooms, Safe);
        if (Ready != INDEX_NONE)
        {
            // 重新判断所有玩家都在同一安全区域。仅本帧、本房间可以复用刚补交的开战前存档。
            StartEncounter(Ready, Ready == SavedEncounter);
        }
    }
    else
    {
        UpdateBoss();
        if (!Model.Encounter.Error.IsEmpty())
        {
            FailRun(Model.Encounter.Error);
            return;
        }
        if (Model.Encounter.CanSpawnNextWave() && !SpawnWave())
        {
            FailRun(TEXT("WaveSpawnFailed"));
            return;
        }
        if (Model.Encounter.IsClear())
            CompleteEncounter();
    }
    if (Phase == EDungeonRunPhase::Failed)
    {
        return;
    }
    if (SpawnQueue.IsEmpty())
    {
        LastSpawnCount = 0;
        LastSpawnMs = 0;
    }
    else if (!SpawnPumpTimer.IsValid())
    {
        // 服务器普通 Actor Tick 与 Mass 处理可能并行。世界定时器在 PostPhysics 完成后、
        // Mass 的 FrameEnd 阶段开始前运行，允许同步创建实体，同时保留原有顺序和每帧预算。
        SpawnPumpTimer = GetWorldTimerManager().SetTimerForNextTick(this, &ThisClass::PumpSpawnQueue);
    }
    SynchronizeState();
    if (GetWorld()->GetTimeSeconds() >= NextViewsAt)
    {
        UpdatePlayerViews();
        NextViewsAt = GetWorld()->GetTimeSeconds() + .2;
    }
}
// 将模型的房间进度、剩余目标与门状态写入复制快照。
void ADungeonRunDirector::SynchronizeState()
{
    ActiveRoom = Model.ActiveRoom;
    if (Model.Rooms.IsValidIndex(ActiveRoom))
    {
        auto& R = Model.Rooms[ActiveRoom];
        R.Wave = Model.Encounter.Wave;
        R.PendingWaves = Model.Encounter.PendingWaves;
        R.RemainingRequired = Model.Encounter.NumRequired();
    }
    Rooms = Model.Rooms;
    OpenDoors.Reset();
    if (Generation)
        for (const auto& Edge : Generation->Manifest.Layout.Connections)
            OpenDoors.Add(Model.CanCross(Edge.From, Edge.To));
}

// 结合导航投影、房间边界、玩家间距和胶囊碰撞寻找出生位置。
bool ADungeonRunDirector::FindSpawnPosition(float Radius, float HalfHeight, FVector& OutPosition, int32 RoomOverride)
{
    auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(GetWorld());
    if (!Nav)
        return false;
    const int32 Room = RoomOverride == INDEX_NONE ? Model.ActiveRoom : RoomOverride;
    const int32 Grid = Profile && Profile->bUseMassMelee ? 11 : 7;
    const float Spacing = Grid == 11 ? 170.f : 230.f;
    for (int32 Attempt = 0; Attempt < Grid * Grid; ++Attempt)
    {
        const int32 Slot = SpawnSequence++ % (Grid * Grid);
        FVector Desired =
            GetRoomCenter(Room) + FVector((Slot % Grid - Grid / 2) * Spacing, (Slot / Grid - Grid / 2) * Spacing, 80);
        FNavLocation P;
        if (!Nav->ProjectPointToNavigation(Desired, P, FVector(80, 80, 200)))
            continue;
        const FVector D = P.Location - GetRoomCenter(Room);
        if (FMath::Abs(D.X) + Radius > 1050 || FMath::Abs(D.Y) + Radius > 1050)
            continue;
        FVector Candidate = P.Location + FVector(0, 0, HalfHeight + 3);
        bool Occupied = false;
        for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
            if (const APawn* Pawn = It->Get()->GetPawn())
                Occupied |= FVector::DistSquared2D(Pawn->GetActorLocation(), Candidate) < FMath::Square(Radius + 150);
        if (Mass)
            for (const auto& V : Mass->GetSnapshots())
                Occupied |= FVector::DistSquared2D(V.Location, Candidate) <
                            FMath::Square(Radius + (V.Type ? V.Type->Radius : 40) + 20);
        if (Occupied || GetWorld()->OverlapBlockingTestByChannel(
                            Candidate, FQuat::Identity, ECC_Pawn, FCollisionShape::MakeCapsule(Radius, HalfHeight),
                            FCollisionQueryParams(SCENE_QUERY_STAT(DungeonSpawn), false, this)))
            continue;
        OutPosition = Candidate;
        return true;
    }
    return false;
}
// 初始化房间遭遇和随机数量，设置边界、关闭通道并提交首波。
void ADungeonRunDirector::StartEncounter(int32 Room, bool bAlreadySaved)
{
    // 房间已就绪但尚未锁门、生成敌人。把成员最近的拾取、整理、换装与资源变化一起提交。
    FText Error;
    if (!bAlreadySaved && !SaveBeforeCamp(Error, EExpeditionAutosave::BeforeEncounter))
    {
        if (BlockedAutosave == EExpeditionAutosave::None)
        {
            FailRun(Error.ToString());
        }
        return;
    }
    if (!Model.BeginEncounter(Room, Model.Rooms[Room].Role == EDungeonRoomRole::Combat ? 2 : 1))
    {
        FailRun(TEXT("EncounterStartRejected"));
        return;
    }
    Phase = EDungeonRunPhase::Encounter;
    bBossDead = bBossSummoned = false;
    SpawnSequence = 0;
    NormalGroupSequence = 0;
    FRandomStream Stream(HashCombineFast(uint32(Generation->Seed), HashCombineFast(0x57415645u, uint32(Room))));
    TotalNormalCount = Stream.RandRange(8, 16);
    if (!Mass->SetRoomBounds(Model.Rooms[Room].RoomId, GetRoomCenter(Room), FVector(1100, 1100, 500)))
    {
        FailRun(TEXT("InvalidEncounterBounds"));
        return;
    }
    SynchronizeState();
    ApplyDoorPresentation();
    ForceNetUpdate();
    if (!SpawnWave())
        FailRun(TEXT("WaveSpawnFailed"));
}
// 按房间类型提交本波角色和实体目标，并向遭遇模型反馈提交结果。
bool ADungeonRunDirector::SpawnWave()
{
    if (!Model.Encounter.BeginWave())
    {
        return false;
    }
    const auto RoomRole = Model.Rooms[Model.ActiveRoom].Role;
    const int32 Wave = Model.Encounter.Wave;
    // 新配方按永久远征号抽词缀，安全点读回后重打同一批怪；旧地图沿用本次装配编号。
    const FGuid& AffixRun = Generation->Manifest.Content.Version >= 2 ? ExpeditionId : RunId;
    const int32 EliteSeed = static_cast<int32>(HashCombineFast(uint32(Generation->Seed), GetTypeHash(AffixRun)));
    const auto Affix = Profile->RollEliteAffix(EliteSeed, Model.ActiveRoom, RoomRole, Wave);
    bool Success = false;
    if (RoomRole == EDungeonRoomRole::Combat)
    {
        const bool bSpawnElite = Affix != EDungeonEliteAffix::None;
        const int32 ActorCount = Wave == 1 ? TotalNormalCount / 2 : TotalNormalCount - TotalNormalCount / 2;
        // 保持每波既有预算，精英占用一个普通 Actor 的名额。
        Success = (!bSpawnElite ||
                   QueueActorTarget(Profile->EliteClass.Get(), Profile->CombatEliteHealth, true, false, false, Affix)) &&
                  SpawnActorGroup(ActorCount - int32(bSpawnElite), true);
    }
    else if (RoomRole == EDungeonRoomRole::Elite)
    {
        Success = QueueActorTarget(Profile->EliteClass.Get(), Profile->EliteHealth, true, false, false, Affix) &&
                  SpawnActorGroup(4, true);
    }
    else if (RoomRole == EDungeonRoomRole::Boss)
    {
        const auto Guardian = SelectGuardian(Generation->Manifest, *Profile);
        Success = QueueActorTarget(Guardian.Class.Get(), Profile->BossHealth * Guardian.HealthScale, true, true) &&
                  (Guardian.Guards == 0 || SpawnActorGroup(Guardian.Guards, true)) && SpawnActorGroup(2, false);
    }
    if (Success)
    {
        Success = SpawnMassGroup(Profile->MassCountForWave(RoomRole == EDungeonRoomRole::Combat, Wave), true);
    }
    return Model.Encounter.EndWave(Success);
}
// 预登记实体目标再放入待生成队列，使等待生成的目标也参与清场判断。
bool ADungeonRunDirector::SpawnMassGroup(int32 Count, bool bRequired)
{
    if (Count == 0)
        return true;
    if (!Mass || !Profile->MonsterType ||
        MassTargets.Num() + ActorTargets.Num() + SpawnQueue.Num() + Count > Profile->EncounterCapacity())
        return false;
    for (int32 I = 0; I < Count; ++I)
    {
        const FName Key(*FString::Printf(TEXT("MQueued%d"), ++ActorSequence));
        if (!Model.Encounter.RegisterTarget(Key, bRequired))
            return false;
        SpawnQueue.Add({nullptr, 0.f, bRequired, false, Key, RunId, Model.ActiveRoom, false, true});
    }
    return true;
}
// 按确定性普通怪组合逐个提交角色生成请求。
bool ADungeonRunDirector::SpawnActorGroup(int32 Count, bool bRequired)
{
    if (Count < 1 || ActorTargets.Num() + MassTargets.Num() + SpawnQueue.Num() + Count > Profile->EncounterCapacity())
        return false;
    if (Profile->NormalRoster.IsEmpty())
    {
        const auto Class = Profile->NormalClass.IsNull() ? Profile->EliteClass.Get() : Profile->NormalClass.Get();
        for (int32 I = 0; I < Count; ++I)
            if (!QueueActorTarget(Class, Profile->NormalHealth, bRequired, false, true))
                return false;
        return true;
    }
    const auto& Manifest = Generation->Manifest;
    const auto* Formation = Manifest.Content.FindFormation(Manifest.Layout, Model.ActiveRoom);
    TArray<int32> Composition;
    if (Formation)
    {
        // 名单只决定本波使用哪条原有配置；池资格、属性基线、AI 和预警仍由该普通怪条目负责。
        const auto& Slots = Model.Encounter.Wave == 1 ? Formation->Opening : Formation->Reinforcements;
        for (int32 Index = 0; Index < Count; ++Index)
        {
            const FName Id = Slots[Index % Slots.Num()];
            const int32 RosterIndex = Profile->NormalRoster.IndexOfByPredicate([Id](const FDungeonNormalEnemy& Entry)
            {
                return Entry.Id == Id;
            });
            if (RosterIndex == INDEX_NONE)
            {
                return false;
            }
            Composition.Add(RosterIndex);
        }
    }
    else
    {
        Composition = Profile->BuildNormalComposition(Generation->Seed, Model.ActiveRoom, NormalGroupSequence++, Count);
    }
    if (Composition.Num() != Count)
        return false;
    for (int32 Index : Composition)
    {
        const auto& Entry = Profile->NormalRoster[Index];
        const float Health = Entry.Health * (Formation ? Formation->NormalHealthScale : 1.f);
        if (!QueueActorTarget(Entry.EnemyClass.Get(), Health, bRequired, false, Entry.bPoolEligible))
            return false;
    }
    return true;
}
// 检查容量并预留目标编号，保存本局与房间身份以防旧请求生效。
bool ADungeonRunDirector::QueueActorTarget(TSubclassOf<AEnemyCharacter> Class, float Health, bool bRequired,
                                          bool bIsBoss, bool bPoolEligible, EDungeonEliteAffix EliteAffix)
{
    if (!Class || ActorTargets.Num() + MassTargets.Num() + SpawnQueue.Num() >= Profile->EncounterCapacity())
        return false;
    const FName Id(*FString::Printf(TEXT("A%d"), ++ActorSequence));
    if (!Model.Encounter.RegisterTarget(Id, bRequired))
        return false;
    SpawnQueue.Add({Class, Health, bRequired, bIsBoss, Id, RunId, Model.ActiveRoom, bPoolEligible, false, EliteAffix});
    return true;
}
// 定时器每次只消费一帧的预算。拒绝旧局请求并跳过首领死亡后的可选目标。
void ADungeonRunDirector::PumpSpawnQueue()
{
    SpawnPumpTimer.Invalidate();
    // 确认回营前安排的定时器可能仍会触发。剩余请求由旧世界的 EndPlay 清理。
    if (!HasAuthority() || Phase != EDungeonRunPhase::Encounter || IsHostReturningToCamp())
    {
        return;
    }
    LastSpawnCount = 0;
    LastSpawnMs = 0;
    const double Start = FPlatformTime::Seconds();
    while (!SpawnQueue.IsEmpty() && LastSpawnCount < FMath::Clamp(Profile->SpawnsPerFrame, 1, 8))
    {
        const auto Job = SpawnQueue[0];
        SpawnQueue.RemoveAt(0);
        if (Job.Run != RunId || Job.Room != Model.ActiveRoom)
        {
            FailRun(TEXT("StaleEnemySpawnRequest"));
            return;
        }
        if (!Job.Required && bBossDead)
        {
            Model.Encounter.ResolveTarget(Job.Id, EDungeonTargetResolution::Recycled);
            continue;
        }
        bool Spawned = false;
        if (Job.IsMass)
        {
            FVector P;
            if (FindSpawnPosition(Profile->MonsterType->Radius, Profile->MonsterType->HalfHeight, P))
            {
                const int32 Id = Mass->SpawnMonster(Profile->MonsterType, P, Model.Rooms[Job.Room].RoomId,
                                                  Model.Rooms[Job.Room].RoomLevel);
                Spawned = Id != INDEX_NONE;
                if (Spawned)
                {
                    MassTargets.Add(Id, Job.Id);
                    if (!Job.Required)
                        OptionalMass.Add(Id);
                }
            }
        }
        else
        {
            Spawned = SpawnActorTarget(Job.Class, Job.Health, Job.Required, Job.IsBoss, Job.Id, Job.PoolEligible,
                                       Job.EliteAffix);
        }
        if (!Spawned)
        {
            const UObject* SpawnType = Job.IsMass
                ? static_cast<const UObject*>(Profile->MonsterType.Get())
                : Job.Class.Get();
            UE_LOG(LogTemp, Warning,
                   TEXT("Dungeon spawn failed for %s in %s. Seed=%d type=%s actors=%d mass=%d queued=%d."),
                   *Job.Id.ToString(), *Model.Rooms[Job.Room].RoomId.ToString(), Generation->Seed,
                   *GetPathNameSafe(SpawnType), ActorTargets.Num(), MassTargets.Num(), SpawnQueue.Num());
            FailRun(TEXT("EnemySpawnFailed"));
            return;
        }
        ++LastSpawnCount;
        LastSpawnMs = (FPlatformTime::Seconds() - Start) * 1000;
        if (LastSpawnMs >= FMath::Max(.1f, Profile->SpawnBudgetMs))
            break;
    }
}
// 查找出生点后借用跨房间闲置对象或延迟生成新对象，绑定结算并设置生命属性。
bool ADungeonRunDirector::SpawnActorTarget(TSubclassOf<AEnemyCharacter> Class, float Health, bool bRequired,
                                          bool bIsBoss, FName ReservedId, bool bPoolEligible,
                                          EDungeonEliteAffix EliteAffix)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(DungeonEnemyPool_AcquireOrCreate);
    if (!Class || ActorTargets.Num() + MassTargets.Num() >= Profile->EncounterCapacity())
        return false;
    const auto* CDO = Class->GetDefaultObject<AEnemyCharacter>();
    const auto* LootRules = GetDefault<USharedLootSettings>();
    const bool bHasEliteAffix = EliteAffix != EDungeonEliteAffix::None;
    const bool bElite = bHasEliteAffix || Class.Get() == Profile->EliteClass.Get();
    const auto RequestedRank = bIsBoss ? EEnemyLootRank::Boss : (bElite ? EEnemyLootRank::Elite : CDO->LootRank);
    const EEnemyLootRank Rank = LootRules->ResolveRank(Class, RequestedRank);
    const int32 EnemyLevel = LootRules->MonsterLevel(Model.Rooms[Model.ActiveRoom].RoomLevel, Rank);
    FVector P;
    if (!FindSpawnPosition(CDO->GetCapsuleComponent()->GetScaledCapsuleRadius(),
                           CDO->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), P))
        return false;
    const FTransform Transform(FRotator::ZeroRotator, P);
    const double Started = FPlatformTime::Seconds();
    const FName RoomId = Model.Rooms[Model.ActiveRoom].RoomId;
    const bool PoolEnabled = bPoolEligible && !bIsBoss && !bHasEliteAffix && Profile->NormalPoolCapacity > 0;
    auto* Enemy = PoolEnabled ? EnemyPool.Acquire(Class, RoomId) : nullptr;
    const bool Reused = Enemy != nullptr;
    if (PoolEnabled)
    {
        if (Reused)
            ++PoolHits;
        else
            ++PoolMisses;
    }
    // 唤醒会按 Level 重建 GAS 默认属性，必须先更新本次生命的等级与身份。
    if (Reused)
    {
        Enemy->SetLevel(EnemyLevel);
        Enemy->LootRank = Rank;
    }
    if (Reused && !Enemy->WakeFromDungeonPool(Transform, RoomId))
    {
        Enemy->Destroy();
        return false;
    }
    if (!Enemy)
        Enemy = GetWorld()->SpawnActorDeferred<AEnemyCharacter>(Class, Transform, this, nullptr,
                                                                ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
    if (!Enemy)
        return false;
    Enemy->bDungeonEncounter = true;
    Enemy->SetLevel(EnemyLevel);
    Enemy->LootRank = Rank;
    Enemy->Tags.AddUnique(TEXT("DungeonEncounter"));
    Enemy->MonsterRoomId = Model.Rooms[Model.ActiveRoom].RoomId;
    const FName Key = ReservedId.IsNone() ? FName(*FString::Printf(TEXT("A%d"), ++ActorSequence)) : ReservedId;
    ActorTargets.Add(Enemy, Key);
    Enemy->FOnDeath.AddUniqueDynamic(this, &ADungeonRunDirector::OnActorDied);
    Enemy->OnDestroyed.AddUniqueDynamic(this, &ADungeonRunDirector::OnActorDestroyed);
    if (!bRequired)
        OptionalActors.Add(Enemy);
    if (ReservedId.IsNone() && !Model.Encounter.RegisterTarget(Key, bRequired))
    {
        Enemy->Destroy();
        return false;
    }
    if (!Reused)
        Enemy->FinishSpawning(Transform);
    if (PoolEnabled && !Reused)
    {
        if (EnemyPool.CountClass(Class) < Profile->NormalPoolQuota(Class) &&
            EnemyPool.Adopt(Enemy, RoomId, Profile->NormalPoolCapacity))
            Enemy->EnableDungeonPooling(Profile->NormalCorpseSeconds);
        else
            ++PoolOverflow;
        PoolPeak = FMath::Max(PoolPeak, EnemyPool.Entries.Num());
    }
    auto* ASC = Enemy->GetAbilitySystemComponent();
    if (!ASC || !ASC->GetSet<UMyAttributeSet>())
        return false;
    // 默认 GAS 属性在 FinishSpawning 或池唤醒中建立，词缀必须在此之后应用。
    if (bHasEliteAffix)
    {
        if (!Enemy->ApplyDungeonEliteAffix(EliteAffix, Health))
        {
            return false;
        }
        if (EliteAffix == EDungeonEliteAffix::Protective)
        {
            ProtectiveElite = Enemy;
        }
    }
    else
    {
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxHealthAttribute(), Health);
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), Health);
    }
    (Reused ? ReuseTiming : CreateTiming).Add((FPlatformTime::Seconds() - Started) * 1000.0);
    LastSafeLocations.Add(Enemy, Enemy->GetActorLocation());
    if (bIsBoss)
    {
        Boss = Enemy;
        // 先完成原授予、生命倍率和遭遇登记。普通精英即使使用同一蓝图，也不获得关底轮换。
        if (ExpeditionId.IsValid() && (Enemy->IsA<AStoneGolemCharacter>() || Enemy->IsA<AGruxEnemyCharacter>()) &&
            !UBossPatternDirectorComponent::Install(*this))
        {
            return false;
        }
        NextBossPulse = GetWorld()->GetTimeSeconds() + 4;
    }
    return true;
}
// 校验来源和房间，将召唤物登记为占用遭遇容量的非必杀目标。
AEnemyCharacter* ADungeonRunDirector::SpawnSummonedEnemy(AEnemyCharacter* Summoner, TSubclassOf<AEnemyCharacter> Class,
                                                         const FTransform& Transform)
{
    if (!HasAuthority() || Phase != EDungeonRunPhase::Encounter || !IsValid(Summoner) ||
        Summoner->IsDead_Implementation() || !ActorTargets.Contains(Summoner) || !Class ||
        ActorTargets.Num() + MassTargets.Num() + SpawnQueue.Num() >= Profile->EncounterCapacity() ||
        GetRoomIndex(Transform.GetLocation()) != ActiveRoom || GetRoomIndex(Summoner->GetActorLocation()) != ActiveRoom)
        return nullptr;
    auto* Minion = GetWorld()->SpawnActorDeferred<AEnemyCharacter>(
        Class, Transform, Summoner, nullptr,
        ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButDontSpawnIfColliding);
    if (!Minion)
        return nullptr;
    Minion->bDungeonEncounter = true;
    Minion->Tags.AddUnique(TEXT("DungeonEncounter"));
    Minion->Tags.AddUnique(TEXT("SourceOwnedSummon"));
    Minion->MonsterRoomId = Summoner->MonsterRoomId;
    Minion->SummoningSource = Summoner;
    Minion->SetLevel(Summoner->Level);
    // FinishSpawning 会执行构造、组件初始化与出生碰撞检查，也可能同步销毁对象。
    // 此时尚未成为遭遇目标，失败不能触发 OnActorDestroyed -> Unexpected。
    // 成员身份在 BeginPlay 前设置；只有成功完成生成的服务端对象才提交账本与监听。
    Minion->FinishSpawning(Transform);
    if (!IsValid(Minion) || Minion->IsActorBeingDestroyed())
    {
        return nullptr;
    }
    if (!IsValid(Summoner) || Summoner->IsDead_Implementation() || !ActorTargets.Contains(Summoner) ||
        Phase != EDungeonRunPhase::Encounter || Minion->IsDead_Implementation() ||
        GetRoomIndex(Minion->GetActorLocation()) != ActiveRoom)
    {
        Minion->Destroy();
        return nullptr;
    }
    const FName Key(*FString::Printf(TEXT("A%d"), ++ActorSequence));
    if (!Model.Encounter.RegisterTarget(Key, false))
    {
        Minion->Destroy();
        return nullptr;
    }
    ActorTargets.Add(Minion, Key);
    OptionalActors.Add(Minion);
    Minion->FOnDeath.AddUniqueDynamic(this, &ADungeonRunDirector::OnActorDied);
    Minion->OnDestroyed.AddUniqueDynamic(this, &ADungeonRunDirector::OnActorDestroyed);
    LastSafeLocations.Add(Minion, Minion->GetActorLocation());
    return Minion;
}
// 验证召唤归属，移除遭遇计数与安全位置后销毁召唤物。
void ADungeonRunDirector::RetireSummonedEnemy(AEnemyCharacter* Summoner, AEnemyCharacter* Minion)
{
    if (!HasAuthority() || !IsValid(Summoner) || !IsValid(Minion) || Minion->SummoningSource.Get() != Summoner ||
        !Minion->ActorHasTag(TEXT("SourceOwnedSummon")))
        return;
    FName Key;
    if (ActorTargets.RemoveAndCopyValue(Minion, Key) && !bCleaningUp)
        Model.Encounter.ResolveTarget(Key, EDungeonTargetResolution::Recycled);
    OptionalActors.Remove(Minion);
    LastSafeLocations.Remove(Minion);
    Minion->Destroy();
}
// 移除实体映射并把击杀、回收或异常原因交给遭遇模型。
void ADungeonRunDirector::OnMassRemoved(int32 Id, FName Room, EPureMassRemovalReason Reason)
{
    FName Key;
    if (!MassTargets.RemoveAndCopyValue(Id, Key))
        return;
    OptionalMass.Remove(Id);
    if (!bCleaningUp)
        Model.Encounter.ResolveTarget(Key, Reason == EPureMassRemovalReason::Killed ? EDungeonTargetResolution::Killed
                                           : Reason == EPureMassRemovalReason::Recycled
                                               ? EDungeonTargetResolution::Recycled
                                               : EDungeonTargetResolution::Unexpected);
}
// 先移除目标确保单次击杀结算，再将池化尸体加入延迟归还队列。
void ADungeonRunDirector::OnActorDied(AActor* Actor)
{
    FName Key;
    if (!ActorTargets.RemoveAndCopyValue(Actor, Key))
        return;
    OptionalActors.Remove(Actor);
    if (!bCleaningUp)
        Model.Encounter.ResolveTarget(Key, EDungeonTargetResolution::Killed);
    LastSafeLocations.Remove(Actor);
    if (auto* Enemy = Cast<AEnemyCharacter>(Actor); Enemy && Enemy->ActorHasTag(TEXT("DungeonPoolManaged")))
        PendingPoolReturns.AddUnique(Enemy);
    if (Actor == Boss)
    {
        bBossDead = true;
        bPulseWarning = false;
    }
}
// 将仍在目标表中的销毁判为异常；已死亡结算的对象不会重复计数。
void ADungeonRunDirector::OnActorDestroyed(AActor* Actor)
{
    FName Key;
    if (!ActorTargets.RemoveAndCopyValue(Actor, Key))
        return;
    OptionalActors.Remove(Actor);
    if (!bCleaningUp)
    {
        UE_LOG(LogTemp, Warning, TEXT("Dungeon target removed unexpectedly: Id=%s Actor=%s Class=%s Room=%d"),
               *Key.ToString(), *GetNameSafe(Actor), *GetNameSafe(Actor->GetClass()), ActiveRoom);
        Model.Encounter.ResolveTarget(Key, EDungeonTargetResolution::Unexpected);
    }
}
// 先回收首领死亡后的可选目标，再推进正式关底的 GA 轮换或旧版召唤与脉冲。
void ADungeonRunDirector::UpdateBoss()
{
    if (!Boss)
        return;
    if (bBossDead)
    {
        for (int32 Id : OptionalMass.Array())
            Mass->RemoveMonster(Id, EPureMassRemovalReason::Recycled);
        for (auto Weak : OptionalActors.Array())
            if (auto* Actor = Weak.Get())
            {
                FName Key;
                if (ActorTargets.RemoveAndCopyValue(Actor, Key))
                    Model.Encounter.ResolveTarget(Key, EDungeonTargetResolution::Recycled);
                OptionalActors.Remove(Actor);
                ReturnEnemyToPool(Cast<AEnemyCharacter>(Actor));
            }
        return;
    }
    // 正式守关者的远距离选招与近战行为树共用同一组件。不能叠加旧版脉冲和半血召唤。
    if (ExpeditionId.IsValid() && (Boss->IsA<AGruxEnemyCharacter>() || Boss->IsA<AStoneGolemCharacter>()))
    {
        UBossPatternDirectorComponent::TrySelect(*CastChecked<ATelegraphedEnemyCharacter>(Boss));
        return;
    }
    if (Boss->IsA<AGruxEnemyCharacter>())
    {
        return;
    }
    auto* ASC = Boss->GetAbilitySystemComponent();
    if (!ASC)
        return;
    const double Now = GetWorld()->GetTimeSeconds();
    if (Boss->IsCombatReactionBlocking() || Boss->bIsStunned)
    {
        // 旧版导演驱动的王怪脉冲也必须撤回正在预警的攻击；退出控制后重新预警。
        if (bPulseWarning)
        {
            bPulseWarning = false;
            ForceNetUpdate();
        }
        NextBossPulse = FMath::Max(NextBossPulse, Now + .5);
        return;
    }
    if (!bBossSummoned && ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute()) <= Profile->BossHealth * .5f)
    {
        bBossSummoned = true;
        if (!SpawnActorGroup(2, true))
        {
            Model.Encounter.Error = TEXT("BossSummonFailed");
            return;
        }
    }
    if (bPulseWarning && Now >= PulseImpactAt)
    {
        bPulseWarning = false;
        NextBossPulse = Now + 4;
        FAbilitySourceToken PulseSource;
        FString CaptureError;
        const bool bHasSource = AbilityExecutionIdentity::CaptureSource(Boss, PulseSource, CaptureError);
        const FGuid PulseId = FGuid::NewGuid();
        const double RadiusSquared = FMath::Square(Profile->BossPulseRadius);
        if (bHasSource)
        {
            // 实际生效帧才检查翻滚的起始见证点。采用下方原伤害的平面圆，不把红圈显示当作命中。
            UPerfectDodgeComponent::ObserveActorAttack(PulseSource, PulseId, Boss->GetActorLocation(),
                [this, RadiusSquared](const FVector& Center, float, float)
                {
                    return FVector::DistSquared2D(Center, PulseCenter) <= RadiusSquared;
                });
        }
        for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
            if (APawn* Pawn = It->Get()->GetPawn();
                AllowsCombat(Boss, Pawn) && FVector::DistSquared2D(Pawn->GetActorLocation(), PulseCenter) <=
                                                RadiusSquared &&
                (!bHasSource || !UPerfectDodgeComponent::TryDodgeActorHit(Pawn, PulseSource, PulseId)))
                if (auto* TargetASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Pawn))
                {
                    auto Context = ASC->MakeEffectContext();
                    Context.AddSourceObject(Boss);
                    if (auto* HitContext = FMyGameplayEffectContext::GetMutable(Context))
                    {
                        HitContext->bExpeditionGuardianPulse = true;
                    }
                    auto Spec = ASC->MakeOutgoingSpec(UPureMassIncomingDamageEffect::StaticClass(), 1, Context);
                    if (Spec.IsValid())
                    {
                        Spec.Data->SetSetByCallerMagnitude(UPureMassIncomingDamageEffect::GetDamageTag(),
                                                           Profile->BossPulseDamage);
                        ASC->ApplyGameplayEffectSpecToTarget(*Spec.Data, TargetASC);
                    }
                }
    }
    else if (!bPulseWarning && Now >= NextBossPulse)
    {
        PulseCenter = Boss->GetActorLocation();
        PulseCenter.Z = 0;
        bPulseWarning = true;
        PulseImpactAt = Now + 1.25;
        ForceNetUpdate();
    }
}

// 结算金币、复活倒地玩家并清理遭遇，转入探索或胜利。
void ADungeonRunDirector::CompleteEncounter()
{
    const int32 Room = Model.FinishEncounter();
    if (Room == INDEX_NONE)
        return;
    const auto RoomRole = Model.Rooms[Room].Role;
    const bool bAugmentRoom = RoomRole == EDungeonRoomRole::Combat || RoomRole == EDungeonRoomRole::Elite;
    const auto IsClearedCombatRoom = [](const FDungeonRoomProgress& Progress)
    {
        return Progress.Phase == EDungeonRoomPhase::Cleared &&
               (Progress.Role == EDungeonRoomRole::Combat || Progress.Role == EDungeonRoomRole::Elite);
    };
    const int32 ClearedCombatRooms = bAugmentRoom ? static_cast<int32>(Algo::CountIf(Model.Rooms, IsClearedCombatRoom)) : 0;
    // FinishEncounter 只成功一次，子系统另以 RunId/RoomId 去重；共享地面物品不按玩家重复发放。
    if (auto* Loot = GetWorld()->GetSubsystem<USharedLootSubsystem>())
    {
        Loot->QueueRoomLoot(RunId, Model.Rooms[Room].RoomId, Model.Rooms[Room].RoomLevel, GetRoomCenter(Room));
    }
    const int32 Coins = RoomRole == EDungeonRoomRole::Boss    ? Profile->BossCoins
                        : RoomRole == EDungeonRoomRole::Elite ? Profile->EliteCoins
                                                              : Profile->CombatCoins;
    const auto& Manifest = Generation->Manifest;
    const auto* Formation = Manifest.Content.FindFormation(Manifest.Layout, Room);
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        if (auto* PC = Cast<ADungeonRunController>(It->Get()))
        {
            if (auto* PS = PC->GetPlayerState<AMyPlayerState>())
            {
                const FName RoomId = Model.Rooms[Room].RoomId;
                // 同房的倒地队友也参加了这次战斗；旁观者和不在房内的角色不获得个人收据。
                const APawn* Participant = PC->GetPawn();
                const bool bInEncounter = !PS->IsOnlyASpectator() && IsValid(Participant) &&
                                          Participant->GetController() == PC && GetRoomIndex(Participant->GetActorLocation()) == Room;
                // 与精英球使用相同的同房资格，先登记再保存全队安全点。金币是否封顶不影响委托。
                if (ExpeditionId.IsValid() && PC->GetExpeditionCharacterId().IsValid())
                {
                    PC->ExpeditionQuests.RecordClear(ExpeditionFloor, RoomId, RoomRole, bInEncounter);
                }
                if (RoomRole == EDungeonRoomRole::Elite && bInEncounter)
                {
                    PC->AwardEliteOrb(RunId, RoomId);
                }
                const int32 Bonus = bAugmentRoom ? PC->HandleAugmentRoomClear(RunId, RoomId, ClearedCombatRooms) : 0;
                // 奖金和原金币共用一张房间收据，避免重试时分开结算。
                const int32 Bounty = Formation && bInEncounter ? Formation->BountyCoins : 0;
                const int32 ClearCoins = FMath::Min<int64>(static_cast<int64>(Coins) + Bounty, MAX_int32);
                const int32 AwardedBonus = ClearCoins <= MAX_int32 - Bonus ? Bonus : 0;
                if (Economy->CreditClear(PS->GetPlayerId(), RoomId, ClearCoins + AwardedBonus))
                {
                    PC->ConfirmAugmentCoins(AwardedBonus);
                }
            }
            if (auto* Pawn = Cast<ADungeonPlayerCharacter>(PC->GetPawn()); Pawn && Pawn->IsDungeonDowned())
            {
                FVector P;
                if (FindSpawnPosition(Pawn->GetCapsuleComponent()->GetScaledCapsuleRadius(),
                                      Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight(), P, Room) &&
                    Pawn->ReviveForDungeon(P, Profile->ReviveFraction))
                    LastSafeLocations.Add(Pawn, P);
                else
                {
                    FailRun(TEXT("PlayerRevivalFailed"));
                    return;
                }
            }
        }
    CleanupEncounter();
    Mass->ClearRoomBounds(Model.Rooms[Room].RoomId);
    const bool Won = Model.Rooms.ContainsByPredicate(
        [](const FDungeonRoomProgress& R)
        {
            return R.Role == EDungeonRoomRole::Boss && R.Phase == EDungeonRoomPhase::Cleared;
        });
    Phase = Won ? EDungeonRunPhase::Victory : EDungeonRunPhase::Exploring;
    if (CartographerRoom == INDEX_NONE && RoomRole == EDungeonRoomRole::Combat)
    {
        CartographerRoom = Room;
    }
    FText SaveError;
    if (!SaveExpeditionAt(Model.Rooms[Room].RoomId, SaveError, EExpeditionAutosave::RoomCleared))
    {
        if (BlockedAutosave == EExpeditionAutosave::None)
        {
            FailRun(SaveError.ToString());
        }
        return;
    }
    SynchronizeState();
    UpdatePlayerViews();
    ForceNetUpdate();
}
// 清空待生成请求并抑制清理回调结算，回收敌人及销毁旧遭遇效果。
void ADungeonRunDirector::CleanupEncounter()
{
    GetWorldTimerManager().ClearTimer(SpawnPumpTimer);
    ProtectiveElite.Reset();
    SpawnQueue.Reset();
    TGuardValue<bool> Guard(bCleaningUp, true);
    TArray<int32> Ids;
    MassTargets.GetKeys(Ids);
    if (Mass)
        for (int32 Id : Ids)
            Mass->RemoveMonster(Id, EPureMassRemovalReason::Recycled);
    TArray<TWeakObjectPtr<AActor>> Actors;
    ActorTargets.GetKeys(Actors);
    for (auto Weak : Actors)
        if (auto* Actor = Weak.Get())
            ReturnEnemyToPool(Cast<AEnemyCharacter>(Actor));
    DrainPoolReturns();
    // No effect from a finished encounter may retain a previous lease.
    for (auto It = EffectRooms.CreateIterator(); It; ++It)
        if (auto* Effect = It.Key().Get())
        {
            Effect->Destroy();
            It.RemoveCurrent();
        }
    MassTargets.Reset();
    OptionalMass.Reset();
    OptionalActors.Reset();
    ActorTargets.Reset();
    Boss = nullptr;
    bPulseWarning = false;
}
// 服务器置为失败，解除边界并统一清理和同步错误状态。
void ADungeonRunDirector::FailRun(const FString& Reason)
{
    if (!HasAuthority() || Phase == EDungeonRunPhase::Failed)
        return;
    FailureReason = Reason.IsEmpty() ? TEXT("RunFailed") : Reason;
    ResetBlockedAutosave();
    FText SettlementError;
    if (Reason == TEXT("AllPlayersDown") && !SettleExpedition(EExpeditionOutcome::Defeated, SettlementError))
    {
        FailureReason = SettlementError.ToString();
    }
    Model.Fail(FailureReason);
    Phase = EDungeonRunPhase::Failed;
    if (Mass && Model.Rooms.IsValidIndex(Model.ActiveRoom))
        Mass->ClearRoomBounds(Model.Rooms[Model.ActiveRoom].RoomId);
    CleanupEncounter();
    SynchronizeState();
    UpdatePlayerViews();
    ForceNetUpdate();
    UE_LOG(LogTemp, Warning, TEXT("DungeonRun Failed: %s"), *FailureReason);
}
// 死亡回调仅催促视图刷新，实际遭遇推进留在逐帧循环。
void ADungeonRunDirector::NotifyPlayerDown(ADungeonPlayerCharacter* Player)
{
    // Death delegates may execute during Mass/GAS processing: progression stays in Tick.
    if (HasAuthority() && Player && Player->GetWorld() == GetWorld())
    {
        if (auto* Controller = Cast<ADungeonRunController>(Player->GetController()))
        {
            // 同一个 Pawn 可能在本帧清场后复活，先撤回旧生命的提示。
            Controller->RunView.PerfectDodgeNoticeUntil = 0.0;
        }
        DungeonDownCause::Record(*this, *Player, TEXT("此次倒地没有可识别的致命命中"));
        NextViewsAt = 0;
    }
}
// 记录技能实体出生房间，供越界检测与清场销毁。
void ADungeonRunDirector::TrackEffect(AActor* Actor)
{
    if (Actor && (Actor->IsA<AMyProjectile>() || Actor->IsA<APrototypeRuntime>() || Actor->IsA<APureMassRuntime>()))
        EffectRooms.Add(Actor, GetRoomIndex(Actor->GetActorLocation()));
}
// 回退越界角色到安全位置，并销毁离开出生房间的技能实体。
void ADungeonRunDirector::EnforceBoundaries()
{
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        if (auto* Pawn = Cast<ADungeonPlayerCharacter>(It->Get()->GetPawn()); Living(Pawn))
        {
            FVector* Last = LastSafeLocations.Find(Pawn);
            if (!Last)
            {
                FVector Entrance =
                    GetRoomCenter(0) + FVector(0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5);
                LastSafeLocations.Add(Pawn, GetRoomIndex(Pawn->GetActorLocation()) == 0 ? Pawn->GetActorLocation()
                                                                                        : Entrance);
                Last = LastSafeLocations.Find(Pawn);
            }
            if (!Model.CanMove(*Last, Pawn->GetActorLocation(), Generation->Manifest.RoomSpacing))
            {
                Pawn->SetActorLocation(*Last, false, nullptr, ETeleportType::TeleportPhysics);
                Pawn->GetCharacterMovement()->StopMovementImmediately();
            }
            else
                *Last = Pawn->GetActorLocation();
        }
    for (const auto& Pair : ActorTargets)
        if (auto* Enemy = Cast<AEnemyCharacter>(Pair.Key.Get()))
        {
            FVector D = Enemy->GetActorLocation() - GetRoomCenter(Model.ActiveRoom);
            if (D.ContainsNaN() || FMath::Abs(D.X) > 1050 || FMath::Abs(D.Y) > 1050 || FMath::Abs(D.Z) > 500)
            {
                Enemy->SetActorLocation(LastSafeLocations.FindRef(Enemy), false, nullptr,
                                        ETeleportType::TeleportPhysics);
                Enemy->GetCharacterMovement()->StopMovementImmediately();
            }
            else
                LastSafeLocations.Add(Enemy, Enemy->GetActorLocation());
        }
    for (auto It = EffectRooms.CreateIterator(); It; ++It)
    {
        auto* Effect = It.Key().Get();
        if (!Effect)
        {
            It.RemoveCurrent();
            continue;
        }
        if (It.Value() == INDEX_NONE || GetRoomIndex(Effect->GetActorLocation()) != It.Value())
        {
            Effect->Destroy();
            It.RemoveCurrent();
        }
    }
}
// 退出时释放本对象持有的资源与状态，并调用父类结束生命周期。
void ADungeonRunDirector::EndPlay(EEndPlayReason::Type Reason)
{
    ResetBlockedAutosave();
    ExportPerformanceReport();
    if (EnemyLoadHandle.IsValid())
    {
        EnemyLoadHandle->CancelHandle();
        EnemyLoadHandle.Reset();
    }
    GetWorldTimerManager().ClearTimer(ReturnTimer);
    if (EffectSpawnHandle.IsValid())
        GetWorld()->RemoveOnActorSpawnedHandler(EffectSpawnHandle);
    if (Mass)
    {
        Mass->OnMonsterRemoved.Remove(MassRemovedHandle);
        CleanupEncounter();
        for (const auto& R : Rooms)
            Mass->ClearRoomBounds(R.RoomId);
    }
    for (const auto& Entry : EnemyPool.Entries)
        if (auto* Enemy = Entry.Actor.Get())
        {
            auto* Controller = Enemy->GetController();
            Enemy->Destroy();
            if (Controller)
                Controller->Destroy();
        }
    EnemyPool.Entries.Reset();
    PendingPoolReturns.Reset();
    for (const auto& C : GameplayDoors)
        if (IsValid(C))
            C->DestroyComponent();
    GameplayDoors.Reset();
    for (const auto& C : Markers)
        if (IsValid(C))
            C->DestroyComponent();
    Markers.Reset();
    if (CartographerVisual)
    {
        CartographerVisual->DestroyComponent();
        CartographerVisual = nullptr;
    }
    if (ResidentVisual)
    {
        ResidentVisual->DestroyComponent();
        ResidentVisual = nullptr;
    }
    if (PulseMesh)
        PulseMesh->DestroyComponent();
    PulseMesh = nullptr;
    EffectRooms.Reset();
    LastSafeLocations.Reset();
    Super::EndPlay(Reason);
}
