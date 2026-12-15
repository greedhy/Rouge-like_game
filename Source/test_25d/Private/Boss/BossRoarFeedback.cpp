// 调用链：场地 Strike → 统一伤害回调 → 眩晕和输入锁定 → 所属玩家相机短脉冲。
#include "Boss/BossRoarFeedback.h"
#include "AbilitySystem/Ability/TelegraphedEnemyAbility.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystemBlueprintLibrary.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "MyGameplayTags.h"

namespace
{
    constexpr float ShakeSeconds = .32f;
}

// 镜头管理器按时长回收。
void UBossRoarShakePattern::GetShakePatternInfoImpl(FCameraShakeInfo& Out) const
{
    Out.Duration = FCameraShakeDuration(ShakeSeconds);
}

// 重放时不继承上一次的衰减值。
void UBossRoarShakePattern::StartShakePatternImpl(const FCameraShakePatternStartParams&)
{
    Elapsed = 0.f;
}

// 对本地相机施加逐渐衰减的平移，保持瞄准朝向。
void UBossRoarShakePattern::UpdateShakePatternImpl(const FCameraShakePatternUpdateParams& Params,
                                                   FCameraShakePatternUpdateResult& Out)
{
    Elapsed += Params.DeltaTime;
    const float Weight = FMath::Max(0.f, 1.f - Elapsed / ShakeSeconds);
    Out.Location = FVector(0, 4 * FMath::Sin(Elapsed * 82), 7 * FMath::Sin(Elapsed * 113)) * Weight;
}

// 无需额外计时器。
bool UBossRoarShakePattern::IsFinishedImpl() const
{
    return Elapsed >= ShakeSeconds;
}

// 关闭震屏时立即归零。
void UBossRoarShakePattern::StopShakePatternImpl(const FCameraShakePatternStopParams&)
{
    Elapsed = ShakeSeconds;
}

// 不叠加多份镜头实例。
UBossRoarShake::UBossRoarShake(const FObjectInitializer& Init) : Super(Init)
{
    bSingleInstance = true;
    SetRootShakePattern(CreateDefaultSubobject<UBossRoarShakePattern>(TEXT("Pulse")));
}

// 先施加阻断标签，再取消已有输入技能。只取消玩家手动技能，不移除被动、装备和外部效果。
void BossRoarFeedback::Apply(const FAbilitySourceToken& Source, const FAbilityTargetToken& Target, float Duration)
{
    FVector Location;
    if (!AbilityExecutionIdentity::ResolveTarget(Source, Target, Location))
    {
        return;
    }
    auto* Pawn = Cast<APawn>(Target.Target.Actor.Get());
    auto* ASC = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(Pawn);
    if (!Pawn || !ASC || !Pawn->HasAuthority())
    {
        return;
    }
    auto Spec =
        Source.ASC->MakeOutgoingSpec(UStoneGolemCooldownEffect::StaticClass(), 1, Source.ASC->MakeEffectContext());
    if (!Spec.IsValid())
    {
        return;
    }
    const auto& Tags = FMyGameplayTags::Get();
    Spec.Data->SetDuration(Duration, true);
    for (const auto& Tag : {Tags.Debuff_Stun, Tags.Player_Block_CursorTrace, Tags.Player_Block_InputHeld,
                            Tags.Player_Block_InputPressed, Tags.Player_Block_InputReleased})
    {
        Spec.Data->DynamicGrantedTags.AddTag(Tag);
    }
    if (!Source.ASC->ApplyGameplayEffectSpecToTarget(*Spec.Data.Get(), ASC).IsValid() ||
        !AbilityExecutionIdentity::ResolveTarget(Source, Target, Location))
    {
        return;
    }
    TArray<FGameplayAbilitySpecHandle> Cancel;
    for (const auto& Active : ASC->GetActivatableAbilities())
    {
        if (Active.IsActive() && UMyAbilitySystemComponent::GetInputTagFromSpec(Active).IsValid())
        {
            Cancel.Add(Active.Handle);
        }
    }
    for (const auto Handle : Cancel)
    {
        if (!AbilityExecutionIdentity::ResolveTarget(Source, Target, Location))
        {
            return;
        }
        ASC->CancelAbilityHandle(Handle);
    }
    if (AbilityExecutionIdentity::ResolveTarget(Source, Target, Location))
    {
        if (auto* PC = Cast<APlayerController>(Pawn->GetController()))
        {
            PC->ClientStartCameraShake(UBossRoarShake::StaticClass());
        }
    }
}
