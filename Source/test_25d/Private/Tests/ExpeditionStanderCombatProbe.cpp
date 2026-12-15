// 调用链：正式生成房的静止 Actor → 所属客户端读取鼠标并按已有槽 → 共享近战/防御 → 服务端记录。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionStanderCombatProbe.h"

#include "AbilitySystem/Ability/StanderWeaponActionAbility.h"
#include "AbilitySystem/Ability/SwordShieldAbility.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/Nodes/AbilityCharacterNodeExecutions.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Character/EnemyCharacter.h"
#include "Character/StanderPlayer.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "ExpeditionFireBoltProbe.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyAbilityTypes.h"
#include "MyGameplayTags.h"
#include "PerfectDodgeTestTypes.h"
#include "Player/StanderCombatConfig.h"
#include "Roguelike/DungeonRunController.h"

namespace
{
    /** 观察只覆盖一次真实战斗流程，切换测试或世界时旧绑定自动失效。 */
    struct FStanderTrace
    {
        TWeakObjectPtr<AStanderPlayer> Player;
        TWeakObjectPtr<UMyAbilitySystemComponent> PlayerASC;
        TWeakObjectPtr<AEnemyCharacter> Targets[2];
        FString ExpectedMontage;
        FString Error;
        float ForwardY = 0.f;
        bool bGuard = false;
        bool bEnded = false;
        bool bMontageSeen = false;
        bool bParried = false;
        bool bGuardClosed = false;
        bool bHasContact = false;
        float GuardHealthLoss = 0.f;
        int32 Activations = 0;
        int32 Hits[2] = {};

        bool Matches(const UGameplayAbility* Ability) const
        {
            const auto* Action = Cast<UStanderWeaponActionAbility>(Ability);
            if (!Action || !Action->ActionConfig)
            {
                return false;
            }
            return Action->ActionConfig->WeaponFamily == (bGuard ? TEXT("Sword_Shield") : TEXT("Hammer"));
        }

        void Start(UGameplayAbility* Ability)
        {
            if (Matches(Ability))
            {
                ++Activations;
            }
        }

        void End(UGameplayAbility* Ability)
        {
            if (Matches(Ability))
            {
                bEnded = true;
                bGuardClosed = !PlayerASC->HasMatchingGameplayTag(USwordGuardEffect::StateTag());
            }
        }

        void Hit(const FOnAttributeChangeData& Change, int32 Index)
        {
            if (Change.NewValue < Change.OldValue)
            {
                ++Hits[Index];
            }
        }

        /** 在正式 Guard GE 打开后提交固定敌方接触，原防御与伤害逻辑负责裁决。 */
        void GuardContact()
        {
            FAbilitySourceToken Source;
            if (!AbilityExecutionIdentity::CaptureSource(Targets[0].Get(), Source, Error))
            {
                return;
            }
            auto* ASC = PlayerASC.Get();
            const auto Health = UMyAttributeSet::GetHealthAttribute();
            const float Before = ASC->GetNumericAttribute(Health);
            FDamageEffectParams Damage;
            Damage.SourceAbilitySystemComponent = Source.ASC.Get();
            Damage.DamageGameplayEffectClass = UPerfectDodgeHitTestEffect::StaticClass();
            Damage.DamageType = FMyGameplayTags::Get().Damage_Physics;
            Damage.BaseDamage = 10.f;
            AbilityCharacterActions::ApplyTelegraphedTargets(Source, Damage, {}, {Player.Get()}, {}, FGuid::NewGuid());
            GuardHealthLoss = Before - ASC->GetNumericAttribute(Health);
            bParried = Source.ASC->HasMatchingGameplayTag(FMyGameplayTags::Get().Debuff_Stun);
        }

        bool Tick()
        {
            auto* Pawn = Player.Get();
            auto* ASC = PlayerASC.Get();
            if (!Pawn || !ASC || bEnded || !Error.IsEmpty())
            {
                return false;
            }
            if (Activations > 0)
            {
                ForwardY = Pawn->GetActorForwardVector().Y;
                const auto* Anim = Pawn->GetMesh()->GetAnimInstance();
                const auto* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
                bMontageSeen |= Montage && Montage->GetPathName() == ExpectedMontage;
                if (bGuard && !bHasContact && ASC->HasMatchingGameplayTag(USwordGuardEffect::StateTag()))
                {
                    bHasContact = true;
                    GuardContact();
                }
            }
            return true;
        }
    };

    TSharedPtr<FStanderTrace> Trace;
}

bool FExpeditionStanderCombatProbe::Prepare(APlayerController& Host, bool bGuard, FJsonObject& Result, FString& Error)
{
    if (!FExpeditionFireBoltProbe::PrepareEncounter(Host, false, Result, Error, false))
    {
        return false;
    }
    auto Observation = MakeShared<FStanderTrace>();
    Observation->bGuard = bGuard;
    for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = It->Get();
        if (Member != &Host)
        {
            Observation->Player = Cast<AStanderPlayer>(Member->GetPawn());
        }
    }
    auto* Pawn = Observation->Player.Get();
    auto* ASC = Pawn ? Cast<UMyAbilitySystemComponent>(Pawn->GetAbilitySystemComponent()) : nullptr;
    const auto& Tags = FMyGameplayTags::Get();
    const auto* Spec = ASC ? ASC->GetSpecWithSlot(bGuard ? Tags.InputTag_RMB : Tags.InputTag_LMB) : nullptr;
    const auto* Sword = Pawn ? Cast<UStanderCombatConfig>(Pawn->SwordConfig) : nullptr;
    const auto* Weapon = Spec ? Cast<UStanderWeaponActionAbility>(Spec->Ability) : nullptr;
    const UAnimMontage* Expected = bGuard ? (Sword ? Sword->Counter.Montage.Get() : nullptr)
        : (Weapon && Weapon->ActionConfig ? Weapon->ActionConfig->Montage.Get() : nullptr);
    if (!Spec || !Observation->Matches(Spec->Ability) || !Expected)
    {
        Error = TEXT("The remote Stander lacks the expected hammer or Sword_Shield guard action");
        return false;
    }
    Pawn->SetActorRotation(FRotator::ZeroRotator, ETeleportType::TeleportPhysics);
    Pawn->GetController<APlayerController>()->ClientSetLocation(Pawn->GetActorLocation(), FRotator::ZeroRotator);
    Pawn->ForceNetUpdate();
    Observation->PlayerASC = ASC;
    Observation->ExpectedMontage = Expected->GetPathName();
    ASC->AbilityActivatedCallbacks.AddSP(Observation, &FStanderTrace::Start);
    ASC->AbilityEndedCallbacks.AddSP(Observation, &FStanderTrace::End);
    const FVector Start = Pawn->GetActorLocation();
    const float Reach = bGuard ? 105.f : 140.f;
    for (int32 Index = 0; Index < 2; ++Index)
    {
        FVector Original;
        Original.InitFromString(Result.GetStringField(Index == 0 ? TEXT("target_a") : TEXT("target_b")));
        for (TActorIterator<AEnemyCharacter> It(Host.GetWorld()); It; ++It)
        {
            auto* Enemy = *It;
            if (!Enemy->bDungeonEncounter ||
                FVector::DistSquared2D(Enemy->GetActorLocation(), Original) > FMath::Square(30.))
            {
                continue;
            }
            const FVector Destination(Start.X + (Index == 0 ? -34.f : 34.f), Start.Y + Reach, Original.Z);
            if (Enemy->SetActorLocation(Destination, false, nullptr, ETeleportType::TeleportPhysics))
            {
                Enemy->ForceNetUpdate();
                Enemy->GetAbilitySystemComponent()->GetGameplayAttributeValueChangeDelegate(UMyAttributeSet::GetHealthAttribute())
                    .AddSP(Observation, &FStanderTrace::Hit, Index);
                Observation->Targets[Index] = Enemy;
            }
            break;
        }
        if (!Observation->Targets[Index].IsValid())
        {
            Error = TEXT("Could not position both registered encounter enemies");
            return false;
        }
    }
    Trace = Observation;
    const TWeakPtr<FStanderTrace> Weak = Trace;
    FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak](float)
    {
        const auto Current = Weak.Pin();
        return Current && Current->Tick();
    }));
    Result.SetStringField(TEXT("aim"), (Start + FVector(0.f, Reach, -25.f)).ToString());
    Result.SetStringField(TEXT("montage"), Observation->ExpectedMontage);
    return true;
}

bool FExpeditionStanderCombatProbe::Act(APlayerController& Local, const FString& Location, bool bGuard, FString& Error)
{
    const auto* Pawn = Cast<AStanderPlayer>(Local.GetPawn());
    auto* ASC = Pawn ? Cast<UMyAbilitySystemComponent>(Pawn->GetAbilitySystemComponent()) : nullptr;
    FVector Aim;
    FVector2D Screen;
    if (!Local.IsLocalController() || !ASC || !Aim.InitFromString(Location) ||
        !Local.ProjectWorldLocationToScreen(Aim, Screen))
    {
        Error = TEXT("The guest's Stander or projected cursor point is not ready");
        return false;
    }
    Local.SetMouseLocation(FMath::RoundToInt(Screen.X), FMath::RoundToInt(Screen.Y));
    FHitResult Hit;
    if (!Local.GetHitResultUnderCursor(ECC_Visibility, false, Hit) ||
        (Hit.ImpactPoint - Pawn->GetActorLocation()).GetSafeNormal2D().Y < .88)
    {
        Error = TEXT("The actual local cursor is not pointing sideways into the enemy group");
        return false;
    }
    const auto& Tags = FMyGameplayTags::Get();
    const auto Input = bGuard ? Tags.InputTag_RMB : Tags.InputTag_LMB;
    ASC->AbilityInputTagPressed(Input);
    ASC->AbilityInputTagHeld(Input);
    ASC->AbilityInputTagReleased(Input);
    return true;
}

void FExpeditionStanderCombatProbe::WriteState(const APlayerController& Local, FJsonObject& State)
{
    if (!Trace || !Trace->Player.IsValid() || Trace->Player->GetWorld() != Local.GetWorld())
    {
        return;
    }
    auto View = MakeShared<FJsonObject>();
    View->SetBoolField(TEXT("ended"), Trace->bEnded);
    View->SetBoolField(TEXT("correct_montage"), Trace->bMontageSeen);
    View->SetBoolField(TEXT("guard_closed"), Trace->bGuardClosed);
    View->SetBoolField(TEXT("parried"), Trace->bParried);
    View->SetNumberField(TEXT("guard_loss"), Trace->GuardHealthLoss);
    View->SetNumberField(TEXT("activations"), Trace->Activations);
    View->SetNumberField(TEXT("forward_y"), Trace->ForwardY);
    View->SetNumberField(TEXT("a_hits"), Trace->Hits[0]);
    View->SetNumberField(TEXT("b_hits"), Trace->Hits[1]);
    View->SetStringField(TEXT("error"), Trace->Error);
    State.SetObjectField(TEXT("stander_combat"), View);
}
#endif
