// 调用链：隔离 LAN 探针 → 正式固定槽激活 → 共享防御与伤害入口 → 服务端属性/时钟和本地 HUD。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionDodgeProbe.h"

#include "AbilitySystem/Ability/PerfectDodgeAbility.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/Nodes/AbilityCharacterNodeExecutions.h"
#include "Character/EnemyCharacter.h"
#include "Components/TextBlock.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "EngineUtils.h"
#include "ExpeditionFireBoltProbe.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/WorldSettings.h"
#include "MyAbilityTypes.h"
#include "MyGameplayTags.h"
#include "PerfectDodgeTestTypes.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunWidget.h"
#include "UObject/UObjectIterator.h"

namespace
{
    constexpr auto RoomMessage = TEXT("测试保留的房间消息");

    UMyAbilitySystemComponent* GetASC(const APlayerController& Player)
    {
        const auto* State = Player.GetPlayerState<AMyPlayerState>();
        return State ? Cast<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent()) : nullptr;
    }

    const FGameplayAbilitySpec* FindFixedDodge(UMyAbilitySystemComponent& ASC)
    {
        const auto* Spec = ASC.GetSpecWithSlot(FMyGameplayTags::Get().InputTag_Dodge);
        return Spec && Cast<UPerfectDodgeAbility>(Spec->Ability) ? Spec : nullptr;
    }

    double ActionTime(const UWorld& World)
    {
        return World.GetSubsystem<UAbilityWorldTimeSubsystem>()->GetGameplayRealTime();
    }

    struct FArena
    {
        TWeakObjectPtr<UWorld> World;
        TWeakObjectPtr<AEnemyCharacter> Attacker;
        TWeakObjectPtr<ADungeonRunController> Players[2];
        FVector StartPositions[2];
    };

    FArena Arena;

    /** 记录本次正式技能的权威开始及结束；测试攻击也沿用项目的实际命中/GE入口。 */
    struct FTrial
    {
        TWeakObjectPtr<UWorld> World;
        TWeakObjectPtr<ADungeonRunController> Dodger;
        TWeakObjectPtr<ADungeonRunController> Partner;
        TWeakObjectPtr<AEnemyCharacter> Attacker;
        FString Error;
        double Offset = -1.;
        double ActivatedAt = -1.;
        double ImpactAt = -1.;
        double EndedAt = -1.;
        float MoveDuration = 0.f;
        float Recovery = 0.f;
        float PerfectWindow = 0.f;
        float Invulnerability = 0.f;
        float TargetLoss = 0.f;
        float PartnerLoss = 0.f;
        int32 TargetDebuffs = 0;
        int32 PartnerDebuffs = 0;
        int32 Activations = 0;
        bool bTimeChanged = false;

        void OnStart(UGameplayAbility* Ability)
        {
            const auto* Dodge = Cast<UPerfectDodgeAbility>(Ability);
            if (!Dodge || !World.IsValid())
            {
                return;
            }
            ++Activations;
            if (ActivatedAt < 0.)
            {
                ActivatedAt = ActionTime(*World.Get());
                MoveDuration = Dodge->DodgeSettings.MoveDuration;
                Recovery = Dodge->DodgeSettings.Recovery;
                PerfectWindow = Dodge->DodgeSettings.PerfectWindow;
                Invulnerability = Dodge->DodgeSettings.Invulnerability;
                if (Offset > 0.)
                {
                    Offset = (PerfectWindow + Invulnerability) / 2.;
                }
            }
        }

        void OnEnd(UGameplayAbility* Ability)
        {
            if (Cast<UPerfectDodgeAbility>(Ability) && World.IsValid())
            {
                EndedAt = ActionTime(*World.Get());
            }
        }

        void Impact()
        {
            auto* Source = Attacker.Get();
            auto* Owner = Dodger.Get();
            auto* Other = Partner.Get();
            auto* OwnerASC = Owner ? GetASC(*Owner) : nullptr;
            auto* OtherASC = Other ? GetASC(*Other) : nullptr;
            FAbilitySourceToken Token;
            if (!OwnerASC || !OtherASC || !AbilityExecutionIdentity::CaptureSource(Source, Token, Error))
            {
                if (Error.IsEmpty())
                {
                    Error = TEXT("The test lost its authoritative source or participant");
                }
                return;
            }
            const auto Health = UMyAttributeSet::GetHealthAttribute();
            const auto Tag = FGameplayTag::RequestGameplayTag(TEXT("Test.PerfectDodge.HitDebuff"));
            const float OwnerBefore = OwnerASC->GetNumericAttribute(Health);
            const float OtherBefore = OtherASC->GetNumericAttribute(Health);
            const int32 OwnerTags = OwnerASC->GetTagCount(Tag);
            const int32 OtherTags = OtherASC->GetTagCount(Tag);
            FDamageEffectParams Damage;
            Damage.SourceAbilitySystemComponent = Token.ASC.Get();
            Damage.DamageGameplayEffectClass = UPerfectDodgeHitTestEffect::StaticClass();
            Damage.DamageType = FMyGameplayTags::Get().Damage_Physics;
            Damage.BaseDamage = 10.f;
            // 测试固定命中批次和触发时刻。移除免伤会使原 GAS 入口立即扣血并施加测试标签。
            AbilityCharacterActions::ApplyTelegraphedTargets(Token, Damage, {},
                {Owner->GetPawn(), Other->GetPawn()}, {}, FGuid::NewGuid());
            TargetLoss = OwnerBefore - OwnerASC->GetNumericAttribute(Health);
            PartnerLoss = OtherBefore - OtherASC->GetNumericAttribute(Health);
            TargetDebuffs = OwnerASC->GetTagCount(Tag) - OwnerTags;
            PartnerDebuffs = OtherASC->GetTagCount(Tag) - OtherTags;
        }

        bool Tick()
        {
            auto* ActiveWorld = World.Get();
            const auto* Other = Partner.Get();
            if (!ActiveWorld || !Other || !Other->GetPawn() || EndedAt >= 0. || !Error.IsEmpty())
            {
                return false;
            }
            if (ActivatedAt >= 0.)
            {
                bTimeChanged |= !FMath::IsNearlyEqual(ActiveWorld->GetWorldSettings()->GetEffectiveTimeDilation(), 1.f) ||
                                !FMath::IsNearlyEqual(Other->GetPawn()->CustomTimeDilation, 1.f);
                const double Now = ActionTime(*ActiveWorld);
                if (Offset >= 0. && ImpactAt < 0. && Now - ActivatedAt >= Offset)
                {
                    ImpactAt = Now;
                    Impact();
                }
            }
            return true;
        }
    };

    TSharedPtr<FTrial> CurrentTrial;
}

bool FExpeditionDodgeProbe::PrepareArena(APlayerController& Host, FJsonObject& Result, FString& Error)
{
    if (!FExpeditionFireBoltProbe::PrepareEncounter(Host, false, Result, Error))
    {
        return false;
    }
    Arena = {};
    Arena.World = Host.GetWorld();
    FVector Position;
    Position.InitFromString(Result.GetStringField(TEXT("target_a")));
    for (TActorIterator<AEnemyCharacter> It(Host.GetWorld()); It; ++It)
    {
        if (It->bDungeonEncounter && FVector::DistSquared2D(It->GetActorLocation(), Position) < FMath::Square(30.))
        {
            Arena.Attacker = *It;
            break;
        }
    }
    for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = Cast<ADungeonRunController>(It->Get());
        if (Member && Member->GetPawn())
        {
            const int32 Index = Member == &Host ? 0 : 1;
            Arena.Players[Index] = Member;
            Arena.StartPositions[Index] = Member->GetPawn()->GetActorLocation();
            Member->RunView.Message = RoomMessage;
            Member->ForceNetUpdate();
        }
    }
    if (!Arena.Attacker.IsValid() || !Arena.Players[0].IsValid() || !Arena.Players[1].IsValid())
    {
        Error = TEXT("Could not stage a real stationary attacker and two expedition participants");
        return false;
    }
    Result.SetStringField(TEXT("room_message"), RoomMessage);
    return true;
}

bool FExpeditionDodgeProbe::Arm(APlayerController& Host, bool bGuest, const FString& Timing, FString& Error)
{
    if (!Host.HasAuthority() || Arena.World.Get() != Host.GetWorld() || Arena.Players[0].Get() != &Host ||
        !Arena.Attacker.IsValid())
    {
        Error = TEXT("Expected the authoritative match that prepared the dodge arena");
        return false;
    }
    for (int32 Index = 0; Index < 2; ++Index)
    {
        auto* Player = Arena.Players[Index].Get();
        auto* Pawn = Player ? Cast<ACharacter>(Player->GetPawn()) : nullptr;
        if (!Pawn || !Pawn->SetActorLocationAndRotation(Arena.StartPositions[Index], FRotator::ZeroRotator, false,
                                                        nullptr, ETeleportType::TeleportPhysics))
        {
            Error = TEXT("A participant could not be placed at their original test position");
            return false;
        }
        Pawn->GetCharacterMovement()->StopMovementImmediately();
        Player->ClientSetLocation(Pawn->GetActorLocation(), Pawn->GetActorRotation());
        Pawn->ForceNetUpdate();
    }
    auto* Dodger = Arena.Players[bGuest ? 1 : 0].Get();
    auto* ASC = GetASC(*Dodger);
    if (!ASC || !FindFixedDodge(*ASC))
    {
        Error = TEXT("The actual selected profession has no fixed dodge spec");
        return false;
    }
    CurrentTrial = MakeShared<FTrial>();
    CurrentTrial->World = Host.GetWorld();
    CurrentTrial->Dodger = Dodger;
    CurrentTrial->Partner = Arena.Players[bGuest ? 0 : 1];
    CurrentTrial->Attacker = Arena.Attacker;
    CurrentTrial->Offset = Timing == TEXT("perfect") ? 0. : (Timing == TEXT("late") ? 1. : -1.);
    ASC->AbilityActivatedCallbacks.AddSP(CurrentTrial.ToSharedRef(), &FTrial::OnStart);
    ASC->AbilityEndedCallbacks.AddSP(CurrentTrial.ToSharedRef(), &FTrial::OnEnd);
    const TWeakPtr<FTrial> WeakTrial = CurrentTrial;
    FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakTrial](float)
    {
        const auto Trial = WeakTrial.Pin();
        return Trial && Trial->Tick();
    }));
    return true;
}

bool FExpeditionDodgeProbe::Press(APlayerController& Local, FString& Error)
{
    auto* ASC = GetASC(Local);
    if (!Local.IsLocalController() || !ASC || !FindFixedDodge(*ASC))
    {
        Error = TEXT("The local role does not own a valid fixed dodge slot");
        return false;
    }
    const auto Slot = FMyGameplayTags::Get().InputTag_Dodge;
    ASC->AbilityInputTagPressed(Slot);
    ASC->AbilityInputTagReleased(Slot);
    return true;
}

void FExpeditionDodgeProbe::WriteState(const APlayerController& Local, FJsonObject& State)
{
    auto* ASC = GetASC(Local);
    const auto Cooldown = FGameplayTag::RequestGameplayTag(TEXT("Cooldown.Common.PerfectDodge"));
    State.SetBoolField(TEXT("dodge_ready"), ASC && FindFixedDodge(*ASC) && !ASC->HasMatchingGameplayTag(Cooldown));
    bool bNotice = false;
    for (TObjectIterator<UDungeonRunWidget> It; It; ++It)
    {
        if (It->GetOwningPlayer() == &Local && It->IsInViewport())
        {
            const auto* Text = Cast<UTextBlock>(It->GetWidgetFromName(TEXT("PerfectDodgeNotice")));
            bNotice = Text && Text->IsVisible();
        }
    }
    State.SetBoolField(TEXT("dodge_notice"), bNotice);
    if (CurrentTrial && CurrentTrial->World.Get() == Local.GetWorld())
    {
        const auto& Trial = *CurrentTrial;
        auto Trace = MakeShared<FJsonObject>();
        Trace->SetStringField(TEXT("error"), Trial.Error);
        Trace->SetBoolField(TEXT("ended"), Trial.EndedAt >= 0.);
        Trace->SetBoolField(TEXT("time_changed"), Trial.bTimeChanged);
        Trace->SetNumberField(TEXT("activations"), Trial.Activations);
        Trace->SetNumberField(TEXT("duration"), Trial.EndedAt - Trial.ActivatedAt);
        Trace->SetNumberField(TEXT("move_duration"), Trial.MoveDuration);
        Trace->SetNumberField(TEXT("recovery"), Trial.Recovery);
        Trace->SetNumberField(TEXT("perfect_window"), Trial.PerfectWindow);
        Trace->SetNumberField(TEXT("invulnerability"), Trial.Invulnerability);
        Trace->SetNumberField(TEXT("hit_age"), Trial.ImpactAt - Trial.ActivatedAt);
        Trace->SetNumberField(TEXT("target_loss"), Trial.TargetLoss);
        Trace->SetNumberField(TEXT("partner_loss"), Trial.PartnerLoss);
        Trace->SetNumberField(TEXT("target_debuffs"), Trial.TargetDebuffs);
        Trace->SetNumberField(TEXT("partner_debuffs"), Trial.PartnerDebuffs);
        const auto* Dodger = Trial.Dodger.Get();
        Trace->SetStringField(TEXT("owner_message"), Dodger ? Dodger->RunView.Message : FString());
        State.SetObjectField(TEXT("dodge_trace"), Trace);
    }
}
#endif
