// 调用链：RoomNetworkProbe → 生成房间实际入场 → 导演生成/AI 攻击 → 观察双方预警 → 原清场与安全点。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionGuardianProbe.h"

#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/AbilityDamageService.h"
#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "BrainComponent.h"
#include "Boss/BossPatternAbility.h"
#include "Boss/BossPatternDirectorComponent.h"
#include "Boss/BossPatternField.h"
#include "Character/GruxEnemyCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Components/TextRenderComponent.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyGameplayTags.h"
#include "ProceduralMeshComponent.h"
#include "PureMass/PureMassSubsystem.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Roguelike/ExpeditionSession.h"
#include "StoneGolem/StoneGolemCharacter.h"

namespace
{
    /** 测试严格寻找本层正式原生守关者，兼容原蓝图派生类。 */
    ATelegraphedEnemyCharacter* FindGuardian(UWorld& World, const ADungeonRunDirector& Director)
    {
        for (TActorIterator<ATelegraphedEnemyCharacter> It(&World); It; ++It)
        {
            if ((Director.ExpeditionFloor == 1 && It->IsA<AStoneGolemCharacter>()) ||
                (Director.ExpeditionFloor == 2 && It->IsA<AGruxEnemyCharacter>()))
            {
                const int32 Room = Director.GetRoomIndex(It->GetActorLocation());
                if (Director.Rooms.IsValidIndex(Room) && Director.Rooms[Room].Role == EDungeonRoomRole::Boss)
                {
                    return *It;
                }
            }
        }
        return nullptr;
    }

    /** 两个进程各采样真实组件，每次切换世界后停止旧采样。 */
    struct FGuardianTrace
    {
        TWeakObjectPtr<UWorld> World;
        TWeakObjectPtr<ATelegraphedEnemyCharacter> Guardian;
        FString ClassPath;
        TSet<FString> Montages;
        bool bFootprint = false;
        bool bExclamation = false;
        bool bLegacyPulse = false;
        TMap<FString, FString> Warnings;
        TMap<FString, int32> Released;
        bool bConcurrent = false;

        /** 有真实可见网格才记录警告，不以收到状态代替已经绘制。 */
        void SampleFields(UWorld& Scene)
        {
            bool bAxe = false;
            bool bOther = false;
            for (TActorIterator<ABossPatternField> It(&Scene); It; ++It)
            {
                const auto& Pattern = It->GetPatternState();
                if (It->GetOwner() != Guardian.Get() || Pattern.Lanes.IsEmpty())
                {
                    continue;
                }
                TInlineComponentArray<UProceduralMeshComponent*> Meshes(*It);
                int32 Visible = 0;
                for (auto* Mesh : Meshes)
                {
                    const auto* Part = Mesh->GetNumSections() > 0 ? Mesh->GetProcMeshSection(0) : nullptr;
                    if (Mesh->IsVisible() && Part && Part->ProcIndexBuffer.Num() > 0)
                    {
                        ++Visible;
                    }
                }
                if (Visible < Pattern.Lanes.Num())
                {
                    continue;
                }
                const auto Key = StaticEnum<EBossPattern>()->GetNameStringByValue(int64(Pattern.Kind));
                if (!Pattern.bActive)
                {
                    FString Plan;
                    for (const auto& Lane : Pattern.Lanes)
                    {
                        Plan += FString::Printf(TEXT("%.0f,%.0f,%.0f,%.0f,%.0f;"), Lane.Start.X, Lane.Start.Y, Lane.Yaw,
                                                Lane.Length, Lane.Radius);
                    }
                    Warnings.Add(Key, Plan);
                    bOther |= Pattern.Kind == EBossPattern::Nova;
                }
                else
                {
                    TInlineComponentArray<UCapsuleComponent*> Pillars(*It);
                    if (Pattern.Kind != EBossPattern::Pillars || Pillars.Num() == Pattern.Lanes.Num())
                    {
                        Released.Add(Key, Pattern.Lanes.Num());
                    }
                    bAxe |= Pattern.Kind == EBossPattern::SpinningAxe;
                }
            }
            bConcurrent |= bAxe && bOther;
        }

        bool Sample()
        {
            auto* CurrentWorld = World.Get();
            const auto* Director = ADungeonRunDirector::Find(CurrentWorld);
            if (!CurrentWorld || !Director)
            {
                return false;
            }
            bLegacyPulse |= Director->bPulseWarning;
            if (!Guardian.IsValid() && ClassPath.IsEmpty())
            {
                Guardian = FindGuardian(*CurrentWorld, *Director);
                if (Guardian.IsValid())
                {
                    ClassPath = Guardian->GetClass()->GetPathName();
                }
            }
            if (const auto* Boss = Guardian.Get())
            {
                SampleFields(*CurrentWorld);
                auto* Footprint = Boss->FindComponentByClass<UProceduralMeshComponent>();
                const auto* Exclamation = Boss->FindComponentByClass<UTextRenderComponent>();
                const auto* Anim = Boss->GetMesh()->GetAnimInstance();
                const auto* Section = Footprint && Footprint->GetNumSections() > 0
                                          ? Footprint->GetProcMeshSection(0)
                                          : nullptr;
                bFootprint |= Section && Section->ProcIndexBuffer.Num() > 0 && Footprint->IsVisible();
                bExclamation |= Exclamation && Exclamation->IsVisible();
                if (const auto* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr)
                {
                    Montages.Add(Montage->GetName());
                }
            }
            return true;
        }
    };

    TSharedPtr<FGuardianTrace> GuardianProbeTrace;

    /** 放置测试角色或守关者后沿用服务端移动和所属客户端位置复制。 */
    bool Place(ACharacter& Character, FVector Ground)
    {
        Ground.Z += Character.GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5.f;
        Character.GetCharacterMovement()->StopMovementImmediately();
        if (!Character.SetActorLocation(Ground, false, nullptr, ETeleportType::TeleportPhysics))
        {
            return false;
        }
        if (auto* Controller = Cast<APlayerController>(Character.GetController()))
        {
            Controller->ClientSetLocation(Ground, Character.GetActorRotation());
        }
        Character.ForceNetUpdate();
        return true;
    }

    /** 用于隔离守关步骤。守关者本身只有进入补刀阶段后才会停下 AI。 */
    void HoldEnemy(AEnemyCharacter& Enemy)
    {
        if (auto* AI = Cast<AAIController>(Enemy.GetController()))
        {
            AI->StopMovement();
            if (auto* Brain = AI->GetBrainComponent())
            {
                Brain->StopLogic(TEXT("Guardian verification fixture"));
            }
        }
        Enemy.GetAbilitySystemComponent()->CancelAllAbilities();
    }
}

bool FExpeditionGuardianProbe::Enter(APlayerController& Host, FJsonObject& Result, FString& Error)
{
    auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
    if (!Host.HasAuthority() || !Host.IsLocalController() || !Director || !Director->bExpeditionPartyReady ||
        Director->Phase != EDungeonRunPhase::Exploring || Director->ActiveRoom != INDEX_NONE)
    {
        Error = TEXT("The ready expedition must be exploring with no active encounter");
        return false;
    }
    const int32 Index = Director->Rooms.IndexOfByPredicate([](const FDungeonRoomProgress& Room)
    {
        return Room.Role == EDungeonRoomRole::Boss && Room.Phase != EDungeonRoomPhase::Cleared;
    });
    if (Index == INDEX_NONE)
    {
        Error = TEXT("The generated floor did not have an unvisited guardian room");
        return false;
    }
    const FVector Center = Director->GetRoomCenter(Index);
    for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = It->Get();
        auto* Pawn = Member ? Cast<ACharacter>(Member->GetPawn()) : nullptr;
        if (!Pawn || !Place(*Pawn, Center + FVector(-720.f, Member == &Host ? -210.f : 210.f, 0.f)))
        {
            Error = TEXT("Could not place the expedition members at the guardian room entrance");
            return false;
        }
        Director->LastSafeLocations.Add(Pawn, Pawn->GetActorLocation());
    }
    Result.SetStringField(TEXT("room"), Director->Rooms[Index].RoomId.ToString());
    return true;
}

bool FExpeditionGuardianProbe::Watch(APlayerController& Local, FString& Error)
{
    if (!Local.IsLocalController() || !ADungeonRunDirector::Find(Local.GetWorld()))
    {
        Error = TEXT("Guardian observations require the actual local expedition controller");
        return false;
    }
    GuardianProbeTrace = MakeShared<FGuardianTrace>();
    GuardianProbeTrace->World = Local.GetWorld();
    const TWeakPtr<FGuardianTrace> Weak = GuardianProbeTrace;
    FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float)
    {
        const auto Current = Weak.Pin();
        return Current && Current->Sample();
    }));
    return true;
}

bool FExpeditionGuardianProbe::StageDuel(APlayerController& Host, FJsonObject& Result, FString& Error)
{
    auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
    auto* Boss = Director && Host.HasAuthority() ? Cast<ATelegraphedEnemyCharacter>(Director->Boss) : nullptr;
    auto* AI = Boss ? Cast<AAIController>(Boss->GetController()) : nullptr;
    auto* Brain = AI ? AI->GetBrainComponent() : nullptr;
    if (!Boss || !Brain || !Brain->IsRunning() || !Director->SpawnQueue.IsEmpty() ||
        !Director->Rooms.IsValidIndex(Director->ActiveRoom) || !Director->Profile || !Director->Generation)
    {
        Error = TEXT("The production guardian and its running behavior tree must be ready after the wave spawns");
        return false;
    }
    const FVector Center = Director->GetRoomCenter(Director->ActiveRoom);
    auto* HostPawn = Cast<ADungeonPlayerCharacter>(Host.GetPawn());
    if (!HostPawn || !Place(*HostPawn, Center + FVector(-820.f, -390.f, 0.f)) || !Place(*Boss, Center))
    {
        Error = TEXT("Could not place the guardian and the outside observer");
        return false;
    }
    for (const auto& It : Director->ActorTargets)
    {
        if (auto* Enemy = Cast<AEnemyCharacter>(It.Key.Get()); Enemy && Enemy != Boss)
        {
            HoldEnemy(*Enemy);
        }
    }
    for (const auto& It : Director->MassTargets)
    {
        Director->Mass->ApplyStun(It.Key, Director->Mass->GetEntity(It.Key), 120.f, HostPawn);
    }
    Boss->GetAbilitySystemComponent()->CancelAllAbilities();
    ADungeonPlayerCharacter* Victim = nullptr;
    for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (auto* Member = It->Get(); Member && Member != &Host)
        {
            Victim = Cast<ADungeonPlayerCharacter>(Member->GetPawn());
            break;
        }
    }
    if (!Victim || !Place(*Victim, Center + FVector(125.f, 0.f, 0.f)))
    {
        Error = TEXT("The controlled target must be a real second participant in the room");
        return false;
    }
    // 只预置可观测的生命阈值。实际 GA 的命中触发倒地和来源记录。
    Victim->GetAbilitySystemComponent()->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 1.f);
    if (Boss->IsA<AGruxEnemyCharacter>())
    {
        // 固定第二层连斧方向，避免冲锋把两名观察对象带离预设的内外站位。
        Brain->PauseLogic(TEXT("Observe one authored combo at a fixed target"));
        AI->StopMovement();
        Boss->SetCombatTarget_Implementation(Victim);
    }
    Director->LastSafeLocations.Add(HostPawn, HostPawn->GetActorLocation());
    Director->LastSafeLocations.Add(Victim, Victim->GetActorLocation());
    const auto& Content = Director->Generation->Manifest.Content;
    Result.SetNumberField(TEXT("actor_targets"), Director->ActorTargets.Num());
    Result.SetNumberField(TEXT("mass_targets"), Director->MassTargets.Num());
    Result.SetNumberField(TEXT("guards"), Content.GuardCount);
    Result.SetNumberField(TEXT("boss_max_health"), Boss->GetAbilitySystemComponent()->GetNumericAttribute(
                                                       UMyAttributeSet::GetMaxHealthAttribute()));
    Result.SetNumberField(TEXT("expected_boss_health"), Director->Profile->BossHealth * Content.GuardianHealthScale);
    Result.SetNumberField(TEXT("outside_health"), HostPawn->GetAbilitySystemComponent()->GetNumericAttribute(
                                                      UMyAttributeSet::GetHealthAttribute()));
    Result.SetStringField(TEXT("boss_class"), Boss->GetClass()->GetPathName());
    return true;
}

// 只调试实际关底。测试不补授予、不清冷却、不调用场地结算，也不把客户端请求作为施法授权。
bool FExpeditionGuardianProbe::TestPattern(APlayerController& Host, const FString& Name, FJsonObject& Result,
                                           FString& Error)
{
    auto* Run = ADungeonRunDirector::Find(Host.GetWorld());
    auto* Boss = Run && Host.HasAuthority() ? Cast<ATelegraphedEnemyCharacter>(Run->Boss) : nullptr;
    auto* AI = Boss ? Cast<AAIController>(Boss->GetController()) : nullptr;
    auto* Brain = AI ? AI->GetBrainComponent() : nullptr;
    ADungeonPlayerCharacter* Guest = nullptr;
    for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        if (auto* PC = It->Get(); PC && PC != &Host)
        {
            Guest = Cast<ADungeonPlayerCharacter>(PC->GetPawn());
        }
    }
    if (!GuardianProbeTrace || !Brain || !Guest || !Boss->FindComponentByClass<UBossPatternDirectorComponent>() ||
        Run->Phase != EDungeonRunPhase::Encounter || !Run->Rooms.IsValidIndex(Run->ActiveRoom))
    {
        Error = TEXT("Missing live expedition boss, pattern director, observer or guest");
        return false;
    }
    if (Name == TEXT("Stage"))
    {
        if (!StageDuel(Host, Result, Error))
        {
            return false;
        }
        if (!Brain->IsPaused())
        {
            Brain->PauseLogic(TEXT("Observe installed guardian patterns"));
        }
        AI->StopMovement();
        auto* Participant = Guest->GetAbilitySystemComponent();
        Participant->SetNumericAttributeBase(
            UMyAttributeSet::GetHealthAttribute(),
            Participant->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
        return true;
    }
    const int64 Index = StaticEnum<EBossPattern>()->GetValueByNameString(Name);
    if (Index < 0 || Index > int64(EBossPattern::SpinningAxe) || !Brain->IsPaused() || Boss->IsAttacking())
    {
        Error = TEXT("Expected staged idle guardian and valid pattern");
        return false;
    }
    const auto Kind = EBossPattern(Index);
    auto* ASC = Boss->GetAbilitySystemComponent();
    const auto* Spec = ASC->FindAbilitySpecFromClass(UBossPatternAbility::ForPattern(Kind));
    const FVector Center = Run->GetRoomCenter(Run->ActiveRoom);
    if (!Spec || !Place(*Boss, Center) || !Place(*Guest, Center + FVector(310, 0, 0)))
    {
        Error = TEXT("Guardian pattern spec or room positions unavailable");
        return false;
    }
    Boss->SetCombatTarget_Implementation(Guest);
    const auto Health = UMyAttributeSet::GetHealthAttribute();
    // 每个用例从原有职业上限开始。角色最大生命由现有 GE 计算，不能通过写入基础值来绕过。
    auto* VictimASC = Guest->GetAbilitySystemComponent();
    VictimASC->SetNumericAttributeBase(Health,
                                       VictimASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
    Result.SetNumberField(TEXT("before"), Guest->GetAbilitySystemComponent()->GetNumericAttribute(Health));
    if (Kind == EBossPattern::PhaseRoar)
    {
        // 降到半血后让实际调度选择转阶段技能，验证其优先级。
        ASC->SetNumericAttributeBase(Health, .49f * ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
        Brain->ResumeLogic(TEXT("Exercise half-health phase transition"));
        UBossPatternDirectorComponent::TrySelect(*Boss);
        Brain->PauseLogic(TEXT("Observe phase roar"));
    }
    else
    {
        ASC->TryActivateAbility(Spec->Handle, false);
    }
    Result.SetBoolField(TEXT("activated"), Boss->IsAttacking());
    return true;
}

bool FExpeditionGuardianProbe::TryGruxCombo(APlayerController& Host, FJsonObject& Result, FString& Error)
{
    const auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
    auto* Boss = Director && Host.HasAuthority() ? Cast<AGruxEnemyCharacter>(Director->Boss) : nullptr;
    const auto* AI = Boss ? Cast<AAIController>(Boss->GetController()) : nullptr;
    const auto* Brain = AI ? AI->GetBrainComponent() : nullptr;
    if (!Brain || !Brain->IsPaused() || !Boss->GetCombatTarget_Implementation())
    {
        Error = TEXT("Grux must be in the staged combo position with its combat target set");
        return false;
    }
    Result.SetBoolField(TEXT("activated"), Boss->TryAttackIndex(0));
    return true;
}

bool FExpeditionGuardianProbe::PrepareFinisher(APlayerController& Host, FJsonObject& Result, FString& Error)
{
    auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
    auto* Boss = Director && Host.HasAuthority() ? Cast<ATelegraphedEnemyCharacter>(Director->Boss) : nullptr;
    auto* Pawn = Cast<ACharacter>(Host.GetPawn());
    FAbilitySourceToken Source;
    if (!Boss || Boss->IsDead_Implementation() || !Pawn || !AbilityExecutionIdentity::CaptureSource(Pawn, Source, Error))
    {
        if (Error.IsEmpty())
        {
            Error = TEXT("The guardian and the finishing player must still be alive");
        }
        return false;
    }
    HoldEnemy(*Boss);
    const auto* Config = Boss->GetCombatConfig();
    FDamageEffectParams Damage;
    Damage.DamageGameplayEffectClass = Config ? Config->DamageEffect : nullptr;
    Damage.DamageType = FMyGameplayTags::Get().Damage_Physics;
    Damage.BaseDamage = 1.e6f;
    // 先快照身份。真正击杀会同步从 Actor/Mass 遭遇表移除条目。
    TArray<FPureMassCombatTarget> RequiredAdds;
    for (const auto& It : Director->ActorTargets)
    {
        if (auto* Enemy = It.Key.Get(); Enemy && Enemy != Boss && !Director->OptionalActors.Contains(Enemy))
        {
            RequiredAdds.Add(FPureMassCombatTarget::FromActor(Enemy));
        }
    }
    for (const auto& It : Director->MassTargets)
    {
        if (!Director->OptionalMass.Contains(It.Key))
        {
            RequiredAdds.Emplace(It.Key);
        }
    }
    for (const auto& Target : RequiredAdds)
    {
        FAbilityTargetToken TargetToken;
        if (!AbilityExecutionIdentity::CaptureTarget(Source, Target, TargetToken, Error) ||
            !AbilityDamageService::Apply(Source, TargetToken, Damage).bKilled)
        {
            Error = TEXT("A required add did not complete its normal lethal damage path");
            return false;
        }
    }
    if (!Director->Rooms.IsValidIndex(Director->ActiveRoom) ||
        !Place(*Pawn, Director->GetRoomCenter(Director->ActiveRoom) + FVector(-380.f, 0.f, 0.f)))
    {
        Error = TEXT("Could not place the player for the finishing FireBolt");
        return false;
    }
    Director->LastSafeLocations.Add(Pawn, Pawn->GetActorLocation());
    Boss->GetAbilitySystemComponent()->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 1.f);
    Result.SetStringField(TEXT("point"), Boss->GetActorLocation().ToString());
    Result.SetNumberField(TEXT("required_adds_killed"), RequiredAdds.Num());
    return true;
}

bool FExpeditionGuardianProbe::GatherAtExit(APlayerController& Host, FString& Error)
{
    const auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
    if (!Director || !Host.HasAuthority() || Director->Phase != EDungeonRunPhase::Victory)
    {
        Error = TEXT("The exit is only available after the real guardian encounter is complete");
        return false;
    }
    const int32 Index = Director->Rooms.IndexOfByPredicate([](const FDungeonRoomProgress& Room)
    {
        return Room.Role == EDungeonRoomRole::Boss && Room.Phase == EDungeonRoomPhase::Cleared;
    });
    if (Index == INDEX_NONE)
    {
        Error = TEXT("No cleared guardian exit is present in the actual floor");
        return false;
    }
    for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = It->Get();
        auto* Pawn = Member ? Cast<ADungeonPlayerCharacter>(Member->GetPawn()) : nullptr;
        if (!Pawn || Pawn->IsDungeonDowned() ||
            !Place(*Pawn, Director->GetRoomCenter(Index) + FVector(Member == &Host ? -105.f : 105.f, 0.f, 0.f)))
        {
            Error = TEXT("Both party members must be alive and able to reach the actual exit");
            return false;
        }
    }
    return true;
}

void FExpeditionGuardianProbe::WriteState(const APlayerController& Local, FJsonObject& State)
{
    const auto* Director = ADungeonRunDirector::Find(Local.GetWorld());
    const auto* Pawn = Cast<ADungeonPlayerCharacter>(Local.GetPawn());
    if (!GuardianProbeTrace || GuardianProbeTrace->World.Get() != Local.GetWorld() || !Director || !Pawn)
    {
        return;
    }
    auto View = MakeShared<FJsonObject>();
    View->SetStringField(TEXT("class"), GuardianProbeTrace->ClassPath);
    View->SetBoolField(TEXT("footprint"), GuardianProbeTrace->bFootprint);
    View->SetBoolField(TEXT("exclamation"), GuardianProbeTrace->bExclamation);
    View->SetBoolField(TEXT("legacy_pulse"), GuardianProbeTrace->bLegacyPulse);
    auto Warnings = MakeShared<FJsonObject>();
    auto Released = MakeShared<FJsonObject>();
    for (const auto& Pair : GuardianProbeTrace->Warnings)
    {
        Warnings->SetStringField(Pair.Key, Pair.Value);
    }
    for (const auto& Pair : GuardianProbeTrace->Released)
    {
        Released->SetNumberField(Pair.Key, Pair.Value);
    }
    View->SetObjectField(TEXT("patterns"), Warnings);
    View->SetObjectField(TEXT("released"), Released);
    View->SetBoolField(TEXT("axe_during_nova"), GuardianProbeTrace->bConcurrent);
    View->SetBoolField(TEXT("attacking"), GuardianProbeTrace->Guardian.IsValid() && GuardianProbeTrace->Guardian->IsAttacking());
    View->SetBoolField(TEXT("downed"), Pawn->IsDungeonDowned());
    View->SetBoolField(TEXT("victory"), Director->Phase == EDungeonRunPhase::Victory);
    View->SetNumberField(TEXT("health"), Pawn->GetAbilitySystemComponent()->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute()));
    View->SetBoolField(TEXT("wave_ready"), Local.HasAuthority() && Director->Boss && Director->SpawnQueue.IsEmpty());
    View->SetBoolField(TEXT("encounter_retired"), Local.HasAuthority() && Director->ActiveRoom == INDEX_NONE &&
                       Director->ActorTargets.IsEmpty() && Director->MassTargets.IsEmpty());
    if (const auto* Controller = Cast<ADungeonRunController>(&Local))
    {
        View->SetStringField(TEXT("down_cause"), Controller->RunView.LastDown);
    }
    if (Local.HasAuthority() && Director->Phase == EDungeonRunPhase::Victory)
    {
        if (const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Director->ExpeditionId))
        {
            View->SetStringField(TEXT("saved_room"), Journal->Floor.SafeRoom.ToString());
            View->SetNumberField(TEXT("saved_revision"), Journal->Floor.Revision);
        }
    }
    TArray<TSharedPtr<FJsonValue>> Montages;
    for (const auto& Name : GuardianProbeTrace->Montages)
    {
        Montages.Add(MakeShared<FJsonValueString>(Name));
    }
    View->SetArrayField(TEXT("montages"), Montages);
    State.SetObjectField(TEXT("guardian_probe"), View);
}
#endif
