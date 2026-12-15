// 调用链：RoomNetworkProbe → 已生成的普通房/首领房 → 可持续的真实战斗 → CSV 与权威负载快照。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionCombatPerformanceProbe.h"

#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "Character/EnemyCharacter.h"
#include "Character/StanderPlayer.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "MassEntityManager.h"
#include "MassEntitySubsystem.h"
#include "MyGameplayTags.h"
#include "NavigationSystem.h"
#include "PureMass/PureMassSubsystem.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunProfile.h"

namespace
{
    constexpr float SampleHealth = 1000000.f;
    constexpr int32 StressMassCount = 200;

    /** 仅记录两个测试玩家左键技能实际在服务器上的激活。ASC 销毁后委托自动失效。 */
    struct FPlayerCastTrace
    {
        TWeakObjectPtr<UMyAbilitySystemComponent> ASC;
        TSubclassOf<UGameplayAbility> AbilityClass;
        FDelegateHandle Handle;
        int32 Casts = 0;
        float InitialHealth = 0.f;

        ~FPlayerCastTrace()
        {
            if (auto* LiveASC = ASC.Get())
            {
                LiveASC->AbilityActivatedCallbacks.Remove(Handle);
            }
        }

        void Record(UGameplayAbility* Ability)
        {
            if (Ability && Ability->GetClass() == AbilityClass)
            {
                ++Casts;
            }
        }
    };

    struct FCombatTrace
    {
        TWeakObjectPtr<UWorld> World;
        TSharedPtr<FPlayerCastTrace> Mage;
        TSharedPtr<FPlayerCastTrace> Stander;
        FString Scene;
        FName Room;
        int32 Wave = 0;
        double InitialEnemyHealth = 0;
    };

    TUniquePtr<FCombatTrace> CombatPerformanceTrace;

    /** 只放行本次隔离局的监听房主，保留真实客户端与权威端的分工。 */
    ADungeonRunDirector* GetAuthorityRun(const APlayerController& Host)
    {
        auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
        return Host.GetNetMode() == NM_ListenServer && Host.IsLocalController() && Director &&
            Director->bExpeditionPartyReady ? Director : nullptr;
    }

    void SetHealth(UAbilitySystemComponent& ASC)
    {
        ASC.SetNumericAttributeBase(UMyAttributeSet::GetMaxHealthAttribute(), SampleHealth);
        ASC.SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), SampleHealth);
    }

    /** 通过职业当前的持续 GE 重算生存属性，避免直接改 MaxHealth 基值后仍被 GE 覆盖。 */
    bool SetPartyEndurance(FPlayerCastTrace& Player)
    {
        auto* ASC = Player.ASC.Get();
        if (!ASC)
        {
            return false;
        }
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetVigorAttribute(), 8000.f);
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetIntelligenceAttribute(), 1000.f);
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(),
                                     ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
        ASC->SetNumericAttributeBase(UMyAttributeSet::GetManaAttribute(),
                                     ASC->GetNumericAttribute(UMyAttributeSet::GetMaxManaAttribute()));
        Player.InitialHealth = ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
        return Player.InitialHealth >= 15000.f && ASC->GetNumericAttribute(UMyAttributeSet::GetManaAttribute()) >= 1000.f;
    }

    /** 使用同一正式 Mass 类型、导航落点与房间边界，额外实体只用于压测。 */
    bool FillMassStress(ADungeonRunDirector& Director, UPureMassSubsystem& Mass,
                        UPureMassMonsterType& Type, const FDungeonRoomProgress& Room)
    {
        const auto* Nav = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Director.GetWorld());
        if (!Nav)
        {
            return false;
        }
        const FVector Center = Director.GetRoomCenter(Director.ActiveRoom);
        TArray<FPureMassView> Positions = Mass.GetSnapshots();
        const FCollisionShape Capsule = FCollisionShape::MakeCapsule(Type.Radius, Type.HalfHeight);
        const FCollisionQueryParams Query(SCENE_QUERY_STAT(ExpeditionMassStress), false, &Director);
        const double SeparationSq = FMath::Square(Type.Radius * 2.f + 10.f);
        constexpr int32 Grid = 21;
        constexpr float Spacing = 94.f;
        for (int32 Slot = 0; Slot < Grid * Grid && Positions.Num() < StressMassCount; ++Slot)
        {
            const FVector Sample =
                Center + FVector((Slot % Grid - Grid / 2) * Spacing, (Slot / Grid - Grid / 2) * Spacing, 80.f);
            FNavLocation Floor;
            if (!Nav->ProjectPointToNavigation(Sample, Floor, FVector(35.f, 35.f, 240.f)))
            {
                continue;
            }
            const FVector Location = Floor.Location + FVector(0.f, 0.f, Type.HalfHeight + 3.f);
            if (Positions.ContainsByPredicate([&Location, SeparationSq](const FPureMassView& Other)
                {
                    return FVector::DistSquared2D(Location, Other.Location) < SeparationSq;
                }) || Director.GetWorld()->OverlapBlockingTestByChannel(Location, FQuat::Identity, ECC_Pawn, Capsule, Query))
            {
                continue;
            }
            const int32 Id = Mass.SpawnMonster(&Type, Location, Room.RoomId, Room.RoomLevel);
            FPureMassView View;
            if (Mass.Resolve(Id, View))
            {
                Positions.Add(View);
            }
        }
        return Positions.Num() == StressMassCount;
    }

    /** 在本机复制世界里选当前房间的活目标，优先瞄准离玩家最近的一只。 */
    bool FindAim(const APlayerController& Local, const ADungeonRunDirector& Director, FVector& Aim)
    {
        const APawn* Pawn = Local.GetPawn();
        const FVector Origin = Pawn->GetActorLocation();
        double BestDistSq = FMath::Square(1250.);
        bool bFound = false;
        const auto Consider = [&](FVector Location)
        {
            const double DistanceSq = FVector::DistSquared2D(Location, Origin);
            if (DistanceSq < BestDistSq && Director.GetRoomIndex(Location) == Director.GetRoomIndex(Origin))
            {
                Aim = Location;
                BestDistSq = DistanceSq;
                bFound = true;
            }
        };
        if (const auto* Mass = Local.GetWorld()->GetSubsystem<UPureMassSubsystem>())
        {
            for (const FPureMassView& View : Mass->GetSnapshots())
            {
                Consider(View.Location);
            }
        }
        for (TActorIterator<AEnemyCharacter> It(Local.GetWorld()); It; ++It)
        {
            if (!It->IsDead_Implementation())
            {
                Consider(It->GetActorLocation());
            }
        }
        return bFound;
    }
}

bool FExpeditionCombatPerformanceProbe::PrepareParty(APlayerController& Host, FString& Error)
{
    const auto* Director = GetAuthorityRun(Host);
    if (!Director || Director->Phase != EDungeonRunPhase::Exploring)
    {
        Error = TEXT("The isolated party must be exploring before the combat load begins");
        return false;
    }
    auto Next = MakeUnique<FCombatTrace>();
    Next->World = Host.GetWorld();
    for (FConstPlayerControllerIterator It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Pawn = It->IsValid() ? Cast<ADungeonPlayerCharacter>(It->Get()->GetPawn()) : nullptr;
        auto* ASC = Pawn ? Cast<UMyAbilitySystemComponent>(Pawn->GetAbilitySystemComponent()) : nullptr;
        const auto* Spec = ASC ? ASC->GetSpecWithSlot(FMyGameplayTags::Get().InputTag_LMB) : nullptr;
        if (!Spec || !Spec->Ability || Pawn->IsDungeonDowned())
        {
            Error = TEXT("Both live professions must have their default left-click slot ready");
            return false;
        }
        auto& Player = Pawn->IsA<AStanderPlayer>() ? Next->Stander : Next->Mage;
        Player = MakeShared<FPlayerCastTrace>();
        Player->ASC = ASC;
        Player->AbilityClass = Spec->Ability->GetClass();
        Player->Handle = ASC->AbilityActivatedCallbacks.AddSP(Player.ToSharedRef(), &FPlayerCastTrace::Record);
    }
    if (!Next->Mage || !Next->Stander)
    {
        Error = TEXT("The test requires one Mage and one Stander");
        return false;
    }
    CombatPerformanceTrace = MoveTemp(Next);
    return true;
}

bool FExpeditionCombatPerformanceProbe::ArmWave(APlayerController& Host, const FString& Scene, FJsonObject& Result,
                                              FString& Error)
{
    auto* Director = GetAuthorityRun(Host);
    const bool bPeak = Scene == TEXT("peak");
    const bool bStress = Scene == TEXT("mass200");
    const bool bRoute = Scene == TEXT("route");
    if (!Director || !CombatPerformanceTrace || CombatPerformanceTrace->World.Get() != Host.GetWorld() || !CombatPerformanceTrace->Scene.IsEmpty() ||
        (!bPeak && !bStress && !bRoute && Scene != TEXT("normal")))
    {
        Error = TEXT("The named combat sample must belong to the prepared authority world");
        return false;
    }
    Result.SetBoolField(TEXT("ready"), false);
    if (Director->Phase != EDungeonRunPhase::Encounter || !Director->Rooms.IsValidIndex(Director->ActiveRoom) ||
        !Director->SpawnQueue.IsEmpty())
    {
        return true;
    }
    const auto& Room = Director->Rooms[Director->ActiveRoom];
    if (Room.Role != (bPeak ? EDungeonRoomRole::Boss : EDungeonRoomRole::Combat) || !Director->Profile ||
        !Director->Profile->MonsterType || !Director->Mass)
    {
        Error = TEXT("The published encounter does not match the requested scenario");
        return false;
    }
    auto* Entities = Host.GetWorld()->GetSubsystem<UMassEntitySubsystem>();
    auto& Manager = Entities->GetMutableEntityManager();
    if (Manager.IsProcessing())
    {
        return true;
    }
    // 进入战斗时的正式安全点已经提交，临时活力与智力只用于当前工作副本。
    if (!SetPartyEndurance(*CombatPerformanceTrace->Mage) || !SetPartyEndurance(*CombatPerformanceTrace->Stander))
    {
        Error = TEXT("The active professions did not receive the expected test health and mana reserves");
        return false;
    }
    auto& Mass = *Director->Mass;
    if (bStress && !FillMassStress(*Director, Mass, *Director->Profile->MonsterType, Room))
    {
        Error = TEXT("The stress fixture could not place 200 distinct Mass capsules in the selected room");
        return false;
    }
    double StartHealth = 0.0;
    for (const auto& Entry : Director->ActorTargets)
    {
        if (auto* Enemy = Cast<AEnemyCharacter>(Entry.Key.Get()))
        {
            auto* ASC = Enemy->GetAbilitySystemComponent();
            if (!bRoute)
            {
                SetHealth(*ASC);
            }
            StartHealth += ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
        }
    }
    const auto Snapshots = Mass.GetSnapshots();
    for (const FPureMassView& View : Snapshots)
    {
        // 跑图采样需要清完两波并产生掉落，保留原生敌人血量。固定波次仍使用压测血量。
        if (bRoute)
        {
            StartHealth += View.Health;
            continue;
        }
        const auto Handle = Mass.GetEntity(View.Id);
        auto& Fragment = Manager.GetFragmentDataChecked<FPureMassFragment>(Handle);
        Fragment.Health = SampleHealth;
        Fragment.MaxHealth = SampleHealth;
    }
    CombatPerformanceTrace->InitialEnemyHealth = bRoute ? StartHealth : double(Director->ActorTargets.Num() + Snapshots.Num()) * SampleHealth;
    CombatPerformanceTrace->Scene = Scene;
    CombatPerformanceTrace->Room = Room.RoomId;
    CombatPerformanceTrace->Wave = Room.Wave;
    Result.SetBoolField(TEXT("ready"), true);
    Result.SetNumberField(TEXT("actor_targets"), Director->ActorTargets.Num());
    Result.SetNumberField(TEXT("mass_targets"), Snapshots.Num());
    Result.SetNumberField(TEXT("official_mass_targets"), Director->MassTargets.Num());
    Result.SetNumberField(TEXT("mage_start_health"), CombatPerformanceTrace->Mage->InitialHealth);
    Result.SetNumberField(TEXT("stander_start_health"), CombatPerformanceTrace->Stander->InitialHealth);
    Result.SetStringField(TEXT("boss"), GetPathNameSafe(Director->Boss ? Director->Boss->GetClass() : nullptr));
    return true;
}

bool FExpeditionCombatPerformanceProbe::Pulse(APlayerController& Local, FString& Error)
{
    auto* Pawn = Cast<ADungeonPlayerCharacter>(Local.GetPawn());
    auto* ASC = Pawn ? Cast<UMyAbilitySystemComponent>(Pawn->GetAbilitySystemComponent()) : nullptr;
    const auto* Director = ADungeonRunDirector::Find(Local.GetWorld());
    FVector Aim;
    FVector2D Screen;
    if (!Local.IsLocalController() || !ASC || !Director || Pawn->IsDungeonDowned() ||
        !FindAim(Local, *Director, Aim) || !Local.ProjectWorldLocationToScreen(Aim, Screen))
    {
        Error = TEXT("No visible hostile target was available for the local input pulse");
        return false;
    }
    Local.SetMouseLocation(FMath::RoundToInt(Screen.X), FMath::RoundToInt(Screen.Y));
    const auto Slot = FMyGameplayTags::Get().InputTag_LMB;
    ASC->AbilityInputTagPressed(Slot);
    ASC->AbilityInputTagHeld(Slot);
    ASC->AbilityInputTagReleased(Slot);
    return true;
}

void FExpeditionCombatPerformanceProbe::WriteState(const APlayerController& Local, FJsonObject& State)
{
    const auto* Director = GetAuthorityRun(Local);
    if (!Director || !CombatPerformanceTrace || CombatPerformanceTrace->World.Get() != Local.GetWorld() || CombatPerformanceTrace->Scene.IsEmpty())
    {
        return;
    }
    const int32 Index = Director->ActiveRoom;
    const bool bInWave = Director->Phase == EDungeonRunPhase::Encounter && Director->Rooms.IsValidIndex(Index) &&
        Director->Rooms[Index].RoomId == CombatPerformanceTrace->Room && Director->Rooms[Index].Wave == CombatPerformanceTrace->Wave;
    const auto Views = Director->Mass->GetSnapshots();
    double EnemyHealth = 0;
    for (const FPureMassView& View : Views)
    {
        EnemyHealth += View.Health;
    }
    for (const auto& Entry : Director->ActorTargets)
    {
        if (const auto* Enemy = Cast<AEnemyCharacter>(Entry.Key.Get()))
        {
            EnemyHealth += Enemy->GetAbilitySystemComponent()->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
        }
    }
    const auto HealthLoss = [](const FPlayerCastTrace& Player)
    {
        const auto* ASC = Player.ASC.Get();
        return ASC ? Player.InitialHealth - ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute()) : 0.f;
    };
    auto Sample = MakeShared<FJsonObject>();
    Sample->SetBoolField(TEXT("in_wave"), bInWave);
    Sample->SetNumberField(TEXT("actors"), Director->ActorTargets.Num());
    Sample->SetNumberField(TEXT("mass"), Views.Num());
    Sample->SetNumberField(TEXT("mage_casts"), CombatPerformanceTrace->Mage->Casts);
    Sample->SetNumberField(TEXT("stander_casts"), CombatPerformanceTrace->Stander->Casts);
    Sample->SetNumberField(TEXT("enemy_health_loss"), CombatPerformanceTrace->InitialEnemyHealth - EnemyHealth);
    Sample->SetNumberField(TEXT("party_health_loss"), HealthLoss(*CombatPerformanceTrace->Mage) + HealthLoss(*CombatPerformanceTrace->Stander));
    State.SetObjectField(TEXT("perf_combat"), Sample);
}
#endif
