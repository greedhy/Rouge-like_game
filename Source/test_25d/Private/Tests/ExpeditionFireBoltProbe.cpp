// 调用链：远征联机验收 → 导演/槽位输入 → 正式 GA 与碰撞结算 → 权威属性委托、蒙太奇采样 → JSON。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionFireBoltProbe.h"

#include "AbilitySystem/Ability/MyFireBolt.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "Actor/MyProjectile.h"
#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "BrainComponent.h"
#include "Character/EnemyCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyGameplayTags.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "Player/MyPlayerState.h"
#include "PureMass/PureMassCombatTarget.h"
#include "PureMass/PureMassSubsystem.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunProfile.h"
#include "test_25d/test_25d.h"

namespace
{
    /** 客人触发正式 FireBolt，只有带有效槽位的既有 Spec 可用。 */
    UMyAbilitySystemComponent* FindFireBoltSlot(const APlayerController& Player, FGameplayTag& Slot, bool& bReady)
    {
        const auto* State = Player.GetPlayerState<AMyPlayerState>();
        auto* ASC = State ? Cast<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent()) : nullptr;
        if (!ASC || !Player.GetPawn() || ASC->GetAvatarActor() != Player.GetPawn())
        {
            return nullptr;
        }
        const auto& Tags = FMyGameplayTags::Get();
        for (const auto& Spec : ASC->GetActivatableAbilities())
        {
            if (!Cast<UMyFireBolt>(Spec.Ability) || !Spec.Ability->GetAssetTags().HasTagExact(Tags.Abilities_Fire_FireBolt))
            {
                continue;
            }
            Slot = ASC->GetInputTagFromSpec(Spec);
            const auto* Ability = Spec.GetPrimaryInstance() ? Spec.GetPrimaryInstance() : Spec.Ability.Get();
            bReady = Slot.IsValid() && !Spec.IsActive() &&
                     Ability->CanActivateAbility(Spec.Handle, ASC->AbilityActorInfo.Get());
            return Slot.IsValid() ? ASC : nullptr;
        }
        return nullptr;
    }

    /** 只记录当前波次的实际变化。ASC 委托和逐帧采样均用弱引用，换波或离开世界后不延续。 */
    struct FCastTrace : TSharedFromThis<FCastTrace>
    {
        TWeakObjectPtr<UWorld> World;
        TWeakObjectPtr<ACharacter> Caster;
        TSet<int32> MontageInstances;
        int32 Activations = 0;
        int32 ManaDebits = 0;
        float ManaPaid = 0.f;
        int32 Hits[2] = {};
        double FirstHitAt[2] = {};

        void RecordActivation(UGameplayAbility* Ability)
        {
            if (Cast<UMyFireBolt>(Ability))
            {
                ++Activations;
            }
        }

        void RecordMana(const FOnAttributeChangeData& Change)
        {
            if (Change.NewValue < Change.OldValue - KINDA_SMALL_NUMBER)
            {
                ++ManaDebits;
                ManaPaid += Change.OldValue - Change.NewValue;
            }
        }

        void RecordHit(const FOnAttributeChangeData& Change, int32 Target)
        {
            if (!World.IsValid() || Change.NewValue >= Change.OldValue)
            {
                return;
            }
            ++Hits[Target];
            if (Hits[Target] == 1)
            {
                FirstHitAt[Target] = World->GetTimeSeconds();
            }
        }

        void CaptureMontage()
        {
            const auto* Pawn = Caster.Get();
            const auto* Anim = Pawn && Pawn->GetMesh() ? Pawn->GetMesh()->GetAnimInstance() : nullptr;
            if (const auto* Montage = Anim ? Anim->GetActiveMontageInstance() : nullptr)
            {
                MontageInstances.Add(Montage->GetInstanceID());
            }
        }

        void Write(FJsonObject& State) const
        {
            auto Trace = MakeShared<FJsonObject>();
            Trace->SetNumberField(TEXT("activations"), Activations);
            Trace->SetNumberField(TEXT("montages"), MontageInstances.Num());
            Trace->SetNumberField(TEXT("mana_debits"), ManaDebits);
            Trace->SetNumberField(TEXT("mana_paid"), ManaPaid);
            Trace->SetNumberField(TEXT("a_hits"), Hits[0]);
            Trace->SetNumberField(TEXT("b_hits"), Hits[1]);
            Trace->SetNumberField(TEXT("a_at"), FirstHitAt[0]);
            Trace->SetNumberField(TEXT("b_at"), FirstHitAt[1]);
            Trace->SetNumberField(TEXT("seconds_since_a"), Hits[0] && World.IsValid() ?
                World->GetTimeSeconds() - FirstHitAt[0] : 0.0);
            State.SetObjectField(TEXT("firebolt_trace"), Trace);
        }
    };

    TSharedPtr<FCastTrace> CurrentTrace;

    /** 只在隔离联机进程中读取生产组件。元素槽只在服务器可读，冰霜状态和表现由目标复制。 */
    struct FElementalTrace
    {
        TWeakObjectPtr<UWorld> World;
        FVector Positions[2];
        TWeakObjectPtr<AEnemyCharacter> Targets[2];
        TSet<FString> FlightSystems;

        void Write(FJsonObject& State)
        {
            auto Result = MakeShared<FJsonObject>();
            for (int32 Index = 0; Index < 2; ++Index)
            {
                if (!Targets[Index].IsValid())
                {
                    for (TActorIterator<AEnemyCharacter> It(World.Get()); It; ++It)
                    {
                        if (It->bDungeonEncounter && FVector::DistSquared2D(It->GetActorLocation(), Positions[Index]) <
                                                        FMath::Square(75.f))
                        {
                            Targets[Index] = *It;
                            break;
                        }
                    }
                }
                if (const auto* Enemy = Targets[Index].Get())
                {
                    auto Target = MakeShared<FJsonObject>();
                    const auto* ASC = Enemy->GetAbilitySystemComponent();
                    const auto* Attributes = ASC ? ASC->GetSet<UMyAttributeSet>() : nullptr;
                    if (Attributes)
                    {
                        Target->SetNumberField(TEXT("health"), Attributes->GetHealth());
                        if (Enemy->HasAuthority())
                        {
                            Target->SetStringField(TEXT("exposure"), StaticEnum<EAbilityExposure>()->GetNameStringByValue(
                                static_cast<int64>(Attributes->GetElementalExposure())));
                        }
                    }
                    const auto* Movement = Enemy->GetCharacterMovement();
                    Target->SetBoolField(TEXT("frozen"), Enemy->IsIceFrozen());
                    Target->SetBoolField(TEXT("movement_disabled"), Movement->MovementMode == MOVE_None);
                    Target->SetNumberField(TEXT("move_rate"), Enemy->GetIceMovementRate());
                    Target->SetNumberField(TEXT("attack_rate"), Enemy->GetIceAttackRate());
                    Target->SetNumberField(TEXT("max_walk_speed"), Movement->MaxWalkSpeed);
                    Target->SetNumberField(TEXT("animation_rate"), Enemy->GetMesh()->GlobalAnimRateScale);
                    bool bFrostVisible = false;
                    TInlineComponentArray<UNiagaraComponent*> Effects(Enemy);
                    for (const auto* Effect : Effects)
                    {
                        bFrostVisible |= Effect->GetAsset() && Effect->GetAsset() == AbilityElements::GetFrostVisual() &&
                                         Effect->IsActive();
                    }
                    Target->SetBoolField(TEXT("frost_visible"), bFrostVisible);
                    Result->SetObjectField(Index == 0 ? TEXT("a") : TEXT("b"), Target);
                }
            }
            // 读取飞行弹体上已经运行的 Niagara 资源，记录曾经观察到的表现以免瞬时样本漏报。
            for (TActorIterator<AMyProjectile> It(World.Get()); It; ++It)
            {
                TInlineComponentArray<UNiagaraComponent*> Effects(*It);
                for (const auto* Effect : Effects)
                {
                    if (const auto* System = Effect->GetAsset(); System && Effect->IsActive())
                    {
                        FlightSystems.Add(System->GetPathName());
                    }
                }
            }
            TArray<TSharedPtr<FJsonValue>> Observed;
            for (const auto& Name : FlightSystems)
            {
                Observed.Add(MakeShared<FJsonValueString>(Name));
            }
            Result->SetArrayField(TEXT("flight_systems"), Observed);
            State.SetObjectField(TEXT("firebolt_elements"), Result);
        }
    };

    FElementalTrace ElementalTrace;

    /** 测试双方直接定位到真实房间，沿用角色移动组件和所属端位置同步。 */
    bool PlacePlayer(ADungeonRunController& Member, ACharacter& Pawn, FVector Position)
    {
        Position.Z += Pawn.GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5.f;
        Pawn.GetCharacterMovement()->StopMovementImmediately();
        if (!Pawn.SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics))
        {
            return false;
        }
        Member.ClientSetLocation(Position, Pawn.GetActorRotation());
        Pawn.ForceNetUpdate();
        return true;
    }
}

bool FExpeditionFireBoltProbe::PrepareEncounter(APlayerController& Host, bool bElite, FJsonObject& Result,
                                               FString& Error, bool bWatchFireBolt, bool bElementalTrial)
{
    auto* World = Host.GetWorld();
    auto* Director = ADungeonRunDirector::Find(World);
    const bool bSolo = Host.GetNetMode() == NM_Standalone;
    if ((!bSolo && Host.GetNetMode() != NM_ListenServer) || !Host.IsLocalController() || !Director ||
        !Director->ExpeditionId.IsValid() || !Director->bExpeditionPartyReady || !Director->Profile ||
        Director->Phase != EDungeonRunPhase::Exploring || Director->Model.ActiveRoom != INDEX_NONE)
    {
        Error = TEXT("The isolated expedition must be ready with no active encounter");
        return false;
    }
    const auto Role = bElite ? EDungeonRoomRole::Elite : EDungeonRoomRole::Combat;
    const int32 Index = Director->Model.Rooms.IndexOfByPredicate([Role](const FDungeonRoomProgress& Room)
    {
        return Room.Role == Role && Room.Phase != EDungeonRoomPhase::Cleared;
    });
    if (Index == INDEX_NONE)
    {
        Error = TEXT("No remaining generated encounter of the requested role");
        return false;
    }
    const auto& Profile = *Director->Profile;
    // 正式导演初始化已经加载名单。旧配置无名单时使用其普通类或精英回退。
    const auto* RosterEntry = Profile.NormalRoster.IsEmpty() ? nullptr : &Profile.NormalRoster[0];
    UClass* Normal = RosterEntry ? RosterEntry->EnemyClass.Get() : Profile.NormalClass.Get();
    if (!Normal && !RosterEntry)
    {
        Normal = Profile.EliteClass.Get();
    }
    UClass* First = bElite ? Profile.EliteClass.Get() : Normal;
    if (!First || !Normal)
    {
        Error = TEXT("Could not load the adventure's configured enemy classes");
        return false;
    }
    const FVector Center = Director->GetRoomCenter(Index);
    TArray<int32> PlayerRooms;
    TArray<bool> SafePlayers;
    ACharacter* Caster = nullptr;
    UMyAbilitySystemComponent* CasterASC = nullptr;
    for (auto It = World->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = Cast<ADungeonRunController>(It->Get());
        auto* Pawn = Member ? Cast<ACharacter>(Member->GetPawn()) : nullptr;
        const bool bCaster = bSolo || Member != &Host;
        if (!Pawn || !Member->GetExpeditionCharacterId().IsValid() ||
            !PlacePlayer(*Member, *Pawn, Center + FVector(-275, bCaster ? -110 : -390, 0)))
        {
            Error = TEXT("Could not place a party member at the test encounter");
            return false;
        }
        Director->LastSafeLocations.Add(Pawn, Pawn->GetActorLocation());
        PlayerRooms.Add(Director->GetRoomIndex(Pawn->GetActorLocation()));
        SafePlayers.Add(true);
        if (bWatchFireBolt && bCaster)
        {
            FGameplayTag Slot;
            bool bReady = false;
            Caster = Pawn;
            CasterASC = FindFireBoltSlot(*Member, Slot, bReady);
        }
    }
    if (PlayerRooms.Num() != (bSolo ? 1 : 2) || (bWatchFireBolt && (!Caster || !CasterASC)))
    {
        Error = TEXT("The test needs its full party and a learned FireBolt when tracing that skill");
        return false;
    }

    // 缩减测试波次到两只真实敌人，保留注册、死亡、清场、奖励与配方的生产入口。
    auto& Model = Director->Model;
    if (Model.Observe(PlayerRooms, SafePlayers) != Index ||
        !Model.BeginEncounter(Index, 1) || !Model.Encounter.BeginWave())
    {
        Error = TEXT("The dungeon model refused to start a test encounter");
        return false;
    }
    Director->Phase = EDungeonRunPhase::Encounter;
    Director->SynchronizeState();
    TSharedPtr<FCastTrace> Trace;
    if (bWatchFireBolt)
    {
        Trace = MakeShared<FCastTrace>();
        Trace->World = World;
        Trace->Caster = Caster;
        CasterASC->AbilityActivatedCallbacks.AddSP(Trace.ToSharedRef(), &FCastTrace::RecordActivation);
        CasterASC->GetGameplayAttributeValueChangeDelegate(UMyAttributeSet::GetManaAttribute())
            .AddSP(Trace.ToSharedRef(), &FCastTrace::RecordMana);
    }
    for (int32 Target = 0; Target < 2; ++Target)
    {
        const FName Key = FName(*FString::Printf(TEXT("FireBoltProbe%d"), Target));
        const float Health = bElementalTrial ? 100000.f : 1.f;
        if (!Model.Encounter.RegisterTarget(Key, true) ||
            !Director->SpawnActorTarget(Target == 0 ? First : Normal, Health, true, false, Key))
        {
            Error = TEXT("The dungeon director could not spawn an encounter target");
            return false;
        }
        const auto* Entry = Director->ActorTargets.FindKey(Key);
        auto* Enemy = Entry ? Cast<AEnemyCharacter>(Entry->Get()) : nullptr;
        auto* ASC = Enemy ? Enemy->GetAbilitySystemComponent() : nullptr;
        if (!Enemy || !ASC)
        {
            Error = TEXT("The generated target was missing its real enemy ASC");
            return false;
        }
        if (auto* AI = Cast<AAIController>(Enemy->GetController()))
        {
            AI->StopMovement();
            if (auto* Brain = AI->GetBrainComponent())
            {
                Brain->StopLogic(TEXT("Stationary encounter probe"));
            }
        }
        const FVector Position = Center + FVector(200, Target == 0 ? -110 : 215,
            Enemy->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5.f);
        Enemy->GetCharacterMovement()->StopMovementImmediately();
        if (!Enemy->SetActorLocation(Position, false, nullptr, ETeleportType::TeleportPhysics))
        {
            Error = TEXT("Could not position a stationary test enemy");
            return false;
        }
        Director->LastSafeLocations.Add(Enemy, Position);
        Enemy->ForceNetUpdate();
        if (Trace)
        {
            ASC->GetGameplayAttributeValueChangeDelegate(UMyAttributeSet::GetHealthAttribute())
                .AddSP(Trace.ToSharedRef(), &FCastTrace::RecordHit, Target);
        }
        Result.SetStringField(Target == 0 ? TEXT("target_a") : TEXT("target_b"), Position.ToString());
    }
    if (!Model.Encounter.EndWave(true))
    {
        Error = TEXT("The dungeon model rejected the encounter's two targets");
        return false;
    }
    CurrentTrace = Trace;
    if (Trace)
    {
        const TWeakPtr<FCastTrace> WeakTrace = Trace;
        FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakTrace](float)
        {
            if (const auto Active = WeakTrace.Pin(); Active && Active->World.IsValid())
            {
                Active->CaptureMontage();
                return true;
            }
            return false;
        }));
    }
    Director->SynchronizeState();
    Director->UpdatePlayerViews();
    Director->ForceNetUpdate();
    Result.SetStringField(TEXT("room"), Model.Rooms[Index].RoomId.ToString());
    return true;
}

bool FExpeditionFireBoltProbe::WatchElementalTargets(APlayerController& Local, const FString& First,
                                                    const FString& Second, FString& Error)
{
    FElementalTrace Trace;
    if (!Local.IsLocalController() || !Local.GetWorld() ||
        !Trace.Positions[0].InitFromString(First) || !Trace.Positions[1].InitFromString(Second) ||
        Trace.Positions[0].ContainsNaN() || Trace.Positions[1].ContainsNaN())
    {
        Error = TEXT("Expected a local controller and two elemental encounter positions");
        return false;
    }
    Trace.World = Local.GetWorld();
    ElementalTrace = MoveTemp(Trace);
    return true;
}

bool FExpeditionFireBoltProbe::CastAt(APlayerController& Owner, const FString& TargetLocation, FString& Error)
{
    FGameplayTag Slot;
    bool bReady = false;
    auto* ASC = FindFireBoltSlot(Owner, Slot, bReady);
    if (!ASC || !bReady || !Owner.IsLocalController())
    {
        Error = TEXT("FireBolt is not ready in the local Mage's assigned slot");
        return false;
    }
    FVector Target;
    FVector2D Screen;
    if (!Target.InitFromString(TargetLocation) || !Owner.ProjectWorldLocationToScreen(Target, Screen))
    {
        Error = TEXT("The generated target is not in the Mage's viewport");
        return false;
    }
    Owner.SetMouseLocation(FMath::RoundToInt(Screen.X), FMath::RoundToInt(Screen.Y));
    FHitResult Hit;
    if (!Owner.GetHitResultUnderCursor(ECC_Target, false, Hit) ||
        !Cast<AEnemyCharacter>(Hit.GetActor()) ||
        FVector::DistSquared2D(Hit.GetActor()->GetActorLocation(), Target) > FMath::Square(90.0))
    {
        Error = FString::Printf(TEXT("The live cursor did not hit the expected enemy at %s, hit %s at %s"),
                                *TargetLocation, *GetNameSafe(Hit.GetActor()), *Hit.ImpactPoint.ToString());
        return false;
    }
    ASC->AbilityInputTagHeld(Slot);
    ASC->AbilityInputTagReleased(Slot);
    return true;
}

bool FExpeditionFireBoltProbe::CastAtMass(APlayerController& Owner, int32 Entity, FString& Error)
{
    FGameplayTag Slot;
    bool bReady = false;
    auto* ASC = FindFireBoltSlot(Owner, Slot, bReady);
    auto* Mass = Owner.GetWorld()->GetSubsystem<UPureMassSubsystem>();
    FPureMassView View;
    FVector2D Screen;
    if (!Owner.IsLocalController() || !ASC || !bReady || !Mass || !Mass->Resolve(Entity, View) ||
        !Owner.ProjectWorldLocationToScreen(View.Location, Screen))
    {
        Error = TEXT("The original FireBolt slot or the aimed Mass entity is not visible yet");
        return false;
    }
    Owner.SetMouseLocation(FMath::RoundToInt(Screen.X), FMath::RoundToInt(Screen.Y));
    FVector Start, Direction;
    if (!Owner.DeprojectMousePositionToWorld(Start, Direction))
    {
        Error = TEXT("The actual mouse position has no world ray");
        return false;
    }
    float Time = 1.f;
    FHitResult Wall;
    const auto Target = PureMassCombat::Sweep(Owner.GetWorld(), Owner.GetPawn(), Start,
                                               Start + Direction * 10000.f, 0.f, Time, Wall);
    if (Target.EntityId != Entity)
    {
        Error = TEXT("The actual cursor ray did not select the expected Mass capsule");
        return false;
    }
    ASC->AbilityInputTagHeld(Slot);
    ASC->AbilityInputTagReleased(Slot);
    return true;
}

void FExpeditionFireBoltProbe::WriteState(const APlayerController& LocalPlayer, FJsonObject& State)
{
    FGameplayTag Slot;
    bool bReady = false;
    FindFireBoltSlot(LocalPlayer, Slot, bReady);
    State.SetBoolField(TEXT("firebolt_ready"), bReady);
    State.SetStringField(TEXT("firebolt_slot"), Slot.ToString());
    if (CurrentTrace && CurrentTrace->World.Get() == LocalPlayer.GetWorld())
    {
        CurrentTrace->Write(State);
    }
    if (ElementalTrace.World.IsValid() && ElementalTrace.World.Get() == LocalPlayer.GetWorld())
    {
        ElementalTrace.Write(State);
    }
}
#endif
