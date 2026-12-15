// 调用链：联机探针 → ADungeonRunDirector 生成队列 → Mass 实体与快照 → 所属端战报和客户端复制验证。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionMassCombatProbe.h"

#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystemComponent.h"
#include "Character/StanderPlayer.h"
#include "Components/CapsuleComponent.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MassEntitySubsystem.h"
#include "Player/MyPlayerState.h"
#include "PureMass/PureMassCrowd.h"
#include "PureMass/PureMassSubsystem.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunProfile.h"

namespace
{
    const TCHAR* TargetKeys[] = {TEXT("a"), TEXT("b"), TEXT("c")};
    TWeakObjectPtr<UWorld> WatchedWorld;
    TArray<int32> WatchedEntities;
    TOptional<float> HealthAtFirstWarning;
}

bool FExpeditionMassCombatProbe::Prepare(APlayerController& Host, FJsonObject& Result, FString& Error)
{
    auto* World = Host.GetWorld();
    auto* Director = ADungeonRunDirector::Find(World);
    auto* EntitySubsystem = World->GetSubsystem<UMassEntitySubsystem>();
    if (Host.GetNetMode() != NM_ListenServer || !Host.IsLocalController() || !Director || !EntitySubsystem ||
        !Director->Profile || !Director->Profile->bUseMassMelee || !Director->Profile->MonsterType ||
        !Director->Mass || !Director->bExpeditionPartyReady || Director->Phase != EDungeonRunPhase::Exploring ||
        Director->Model.ActiveRoom != INDEX_NONE || !Director->MassTargets.IsEmpty() || !Director->SpawnQueue.IsEmpty())
    {
        Error = TEXT("A fresh room with the published PureMass encounter profile is required");
        return false;
    }
    auto& Model = Director->Model;
    const int32 Index = Model.Rooms.IndexOfByPredicate([](const FDungeonRoomProgress& Room)
    {
        return Room.Role == EDungeonRoomRole::Combat && Room.Phase != EDungeonRoomPhase::Cleared;
    });
    if (Index == INDEX_NONE)
    {
        Error = TEXT("No generated normal encounter remains");
        return false;
    }
    const FName Room = Model.Rooms[Index].RoomId;
    const FVector Center = Director->GetRoomCenter(Index);
    const FVector MageOffset(-355.f, -410.f, 0.f);
    const FVector StanderOffset(-225.f, 230.f, 0.f);
    TArray<int32> PlayerRooms;
    TArray<bool> SafePlayers;
    for (auto It = World->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = Cast<ADungeonRunController>(It->Get());
        auto* Pawn = Member ? Cast<ACharacter>(Member->GetPawn()) : nullptr;
        if (!Pawn || !Member->GetExpeditionCharacterId().IsValid())
        {
            Error = TEXT("The formal party is not ready to enter the Mass room");
            return false;
        }
        const FVector Offset = Pawn->IsA<AStanderPlayer>() ? StanderOffset : MageOffset;
        const FVector Position = Center + Offset + FVector(0.f, 0.f, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5.f);
        Pawn->GetCharacterMovement()->StopMovementImmediately();
        Pawn->SetActorLocationAndRotation(Position, FRotator::ZeroRotator, false, nullptr, ETeleportType::TeleportPhysics);
        Member->ClientSetLocation(Position, FRotator::ZeroRotator);
        Pawn->ForceNetUpdate();
        Director->LastSafeLocations.Add(Pawn, Position);
        PlayerRooms.Add(Director->GetRoomIndex(Pawn->GetActorLocation()));
        SafePlayers.Add(true);
    }
    if (PlayerRooms.Num() != 2 || Model.Observe(PlayerRooms, SafePlayers) != Index || !Model.BeginEncounter(Index, 1) ||
        !Director->Mass->SetRoomBounds(Room, Center, FVector(1100.f, 1100.f, 500.f)) || !Model.Encounter.BeginWave() ||
        !Director->SpawnMassGroup(UE_ARRAY_COUNT(TargetKeys), true) || !Model.Encounter.EndWave(true))
    {
        Error = TEXT("The room model did not accept the reduced production Mass wave");
        return false;
    }
    Director->Phase = EDungeonRunPhase::Encounter;
    for (int32 Frame = 0; Frame < UE_ARRAY_COUNT(TargetKeys) && !Director->SpawnQueue.IsEmpty(); ++Frame)
    {
        Director->PumpSpawnQueue();
    }
    TArray<int32> Entities;
    Director->MassTargets.GetKeys(Entities);
    Entities.Sort();
    if (Entities.Num() != UE_ARRAY_COUNT(TargetKeys) || Director->Phase != EDungeonRunPhase::Encounter)
    {
        Error = TEXT("The director did not spawn all registered Mass entities");
        return false;
    }
    const auto* Type = Director->Profile->MonsterType.Get();
    const double Height = Type->HalfHeight + 2.f;
    const double Side = FMath::Max(36.f, Type->Radius + 2.f);
    const FVector Offsets[] = {
        MageOffset + FVector(460.f, 0.f, Height),
        StanderOffset + FVector(-Side, 142.f, Height),
        StanderOffset + FVector(Side, 142.f, Height),
    };
    auto& Manager = EntitySubsystem->GetMutableEntityManager();
    TArray<FString> Ids;
    for (int32 I = 0; I < Entities.Num(); ++I)
    {
        auto& Fragment = Manager.GetFragmentDataChecked<FPureMassFragment>(Director->Mass->GetEntity(Entities[I]));
        Fragment.Location = Center + Offsets[I];
        // 仅固定隔离夹具的站位和出手，保留正式类型、等级、抗性和击杀奖励。下一帧由原处理器发布快照。
        Fragment.RootRemaining = 90.f;
        Fragment.AttackRemaining = 90.f;
        if (I == 0)
        {
            // 发布配置的普通群怪只有 1 点生命。只提高这一个测试实例的生命，留出连续冰击的窗口。
            Fragment.Health = Fragment.MaxHealth = 30000.f;
        }
        Ids.Add(FString::FromInt(Entities[I]));
        Result.SetNumberField(TargetKeys[I], Entities[I]);
    }
    Director->SynchronizeState();
    Director->UpdatePlayerViews();
    Director->ForceNetUpdate();
    Result.SetStringField(TEXT("entities"), FString::Join(Ids, TEXT(",")));
    Result.SetStringField(TEXT("room"), Room.ToString());
    Result.SetStringField(TEXT("type"), Type->GetPathName());
    Result.SetStringField(TEXT("hammer_aim"), (Center + StanderOffset + FVector(0.f, 142.f, 3.f)).ToString());
    Result.SetNumberField(TEXT("xp_reward"), Type->XPReward);
    Result.SetNumberField(TEXT("type_health"), Type->Health);
    return true;
}

bool FExpeditionMassCombatProbe::SetAttackTrial(APlayerController& Host, bool bEnable, FString& Error)
{
    auto* World = Host.GetWorld();
    auto* Director = ADungeonRunDirector::Find(World);
    if (!Host.HasAuthority() || !Host.IsLocalController() || WatchedWorld.Get() != World ||
        WatchedEntities.IsEmpty() || !Director || !Director->Mass ||
        !Director->MassTargets.Contains(WatchedEntities[0]))
    {
        Error = TEXT("The authority must be observing the same living registered attacker");
        return false;
    }
    const APawn* Victim = nullptr;
    for (auto It = World->GetPlayerControllerIterator(); It; ++It)
    {
        const auto* Member = It->Get();
        if (Member && Member != &Host)
        {
            Victim = Member->GetPawn();
            break;
        }
    }
    auto* Subsystem = World->GetSubsystem<UMassEntitySubsystem>();
    const auto Handle = Director->Mass->GetEntity(WatchedEntities[0]);
    if (!Victim || !Subsystem || !Subsystem->GetEntityManager().IsEntityValid(Handle))
    {
        Error = TEXT("The same Mass attacker and its intended victim must still be in the encounter");
        return false;
    }
    auto& Fragment = Subsystem->GetMutableEntityManager().GetFragmentDataChecked<FPureMassFragment>(Handle);
    const auto* Type = Fragment.Type.Get();
    if (!Type || Type->AttackWindupSeconds <= 0.f || Director->GetRoomIndex(Victim->GetActorLocation()) != Director->ActiveRoom)
    {
        Error = TEXT("The attacker must use the published telegraphed melee type in the active room");
        return false;
    }
    const float Reach = bEnable ? Type->AttackRange * .8f : 460.f;
    const FVector VictimLocation = Victim->GetActorLocation();
    Fragment.Location.X = VictimLocation.X + Reach;
    Fragment.Location.Y = VictimLocation.Y;
    Fragment.RootRemaining = 90.f;
    Fragment.AttackRemaining = bEnable ? .35f : 90.f;
    // 只布置出手条件。真实预警、视线、接触判定和伤害仍由 Mass 逐帧更新。
    Fragment.AttackVisualRemaining = 0.f;
    Fragment.AttackWindupRemaining = 0.f;
    Fragment.PendingAttackTarget.Reset();
    return true;
}

bool FExpeditionMassCombatProbe::Watch(APlayerController& Local, const FString& Entities, FString& Error)
{
    TArray<FString> Fields;
    Entities.ParseIntoArray(Fields, TEXT(","));
    TArray<int32> Ids;
    for (const auto& Field : Fields)
    {
        int32 Id = INDEX_NONE;
        if (!LexTryParseString(Id, *Field) || Id <= 0 || Ids.Contains(Id))
        {
            Error = TEXT("Expected three distinct Mass entity IDs");
            return false;
        }
        Ids.Add(Id);
    }
    if (!Local.IsLocalController() || Ids.Num() != UE_ARRAY_COUNT(TargetKeys))
    {
        Error = TEXT("A local party member must observe exactly three Mass entities");
        return false;
    }
    WatchedEntities = MoveTemp(Ids);
    WatchedWorld = Local.GetWorld();
    HealthAtFirstWarning.Reset();
    return true;
}

void FExpeditionMassCombatProbe::WriteState(const APlayerController& Local, FJsonObject& State)
{
    if (WatchedWorld.Get() != Local.GetWorld() || WatchedEntities.IsEmpty())
    {
        return;
    }
    const auto* Mass = Local.GetWorld()->GetSubsystem<UPureMassSubsystem>();
    const auto* PS = Local.GetPlayerState<AMyPlayerState>();
    if (!Mass || !PS)
    {
        return;
    }
    auto View = MakeShared<FJsonObject>();
    View->SetNumberField(TEXT("xp"), PS->GetXP());
    View->SetNumberField(TEXT("world_kills"), PS->GetKillScore().WorldNormal);
    if (const auto* ASC = PS->GetAbilitySystemComponent())
    {
        const float Health = ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
        View->SetNumberField(TEXT("health"), Health);
        for (TActorIterator<APureMassCrowd> It(Local.GetWorld()); It; ++It)
        {
            if (const int32 Warnings = It->GetWarningCount(); Warnings > 0)
            {
                View->SetNumberField(TEXT("warnings"), Warnings);
                if (!HealthAtFirstWarning)
                {
                    HealthAtFirstWarning = Health;
                }
            }
        }
        if (HealthAtFirstWarning)
        {
            View->SetNumberField(TEXT("health_at_first_warning"), HealthAtFirstWarning.GetValue());
        }
    }
    if (Local.HasAuthority())
    {
        View->SetNumberField(TEXT("authority_deaths"), Mass->GetDeathCount());
    }
    for (int32 I = 0; I < WatchedEntities.Num(); ++I)
    {
        const int32 Id = WatchedEntities[I];
        FPureMassView Entity;
        auto Entry = MakeShared<FJsonObject>();
        const bool bAlive = Mass->Resolve(Id, Entity);
        Entry->SetBoolField(TEXT("alive"), bAlive);
        if (bAlive)
        {
            Entry->SetNumberField(TEXT("health"), Entity.Health);
            Entry->SetNumberField(TEXT("speed"), Entity.Velocity.Size2D());
            Entry->SetNumberField(TEXT("state"), Entity.State);
            Entry->SetStringField(TEXT("ice"), StaticEnum<EAbilityExposure>()->GetNameStringByValue(
                static_cast<int64>(Entity.IceExposure)));
        }
        View->SetObjectField(TargetKeys[I], Entry);
    }
    State.SetObjectField(TEXT("mass_combat"), View);
}
#endif
