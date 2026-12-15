// 调用链：SpawnActorTarget → Install → UpdateBoss / TryChooseAttack → TryActivateAbility → 战吼冲击确认。
#include "Boss/BossPatternDirectorComponent.h"

#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "Boss/BossPatternAbility.h"
#include "BrainComponent.h"
#include "Character/GruxEnemyCharacter.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunDirector.h"
#include "StoneGolem/StoneGolemCharacter.h"

namespace
{
    // 战吼属于一次性阶段事件，绝不进入普通轮换。石魔从落点开始，Grux 从飞斧开始。
    constexpr EBossPattern GuardianSequence[] = {EBossPattern::DelayedCircles, EBossPattern::Pillars,
                                                 EBossPattern::Charge,         EBossPattern::Nova,
                                                 EBossPattern::Barrage,        EBossPattern::SpinningAxe};
    constexpr int32 RotationCount = UE_ARRAY_COUNT(GuardianSequence);
    constexpr double FirstPhaseInterval = 5.;
    constexpr double SecondPhaseInterval = 3.5;

    // 近战行为树未进入攻击分支时可能还没有 CombatTarget。只补选同房间合法的最近玩家，
    // 不将其他房间、已倒地角色或服务器上不属于本次遭遇的 Pawn 写入 AI。
    AActor* FindPatternTarget(ATelegraphedEnemyCharacter& Caster)
    {
        AActor* Current = Caster.CombatTarget;
        if (IsValid(Current) && Current->IsA<ADungeonPlayerCharacter>() &&
            ADungeonRunDirector::AllowsCombat(&Caster, Current))
        {
            return Current;
        }

        AActor* Nearest = nullptr;
        for (auto It = Caster.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* PC = It->Get();
            auto* Pawn = PC ? Cast<ADungeonPlayerCharacter>(PC->GetPawn()) : nullptr;
            if (IsValid(Pawn) && ADungeonRunDirector::AllowsCombat(&Caster, Pawn) &&
                (!Nearest || Caster.GetDistanceTo(Pawn) < Caster.GetDistanceTo(Nearest)))
            {
                Nearest = Pawn;
            }
        }
        return Nearest;
    }
} // namespace

// 出生时原技能已由 GrantEnemyAbilities 授予。追加的 Spec 跟随同一个 ASC，不修改共用怪物 DA。
bool UBossPatternDirectorComponent::Install(ADungeonRunDirector& Run)
{
    auto* Caster = Cast<ATelegraphedEnemyCharacter>(Run.Boss);
    if (!Run.HasAuthority() || !Run.ExpeditionId.IsValid() || !IsValid(Caster) || !Caster->HasAuthority() ||
        Caster->GetWorld() != Run.GetWorld() || Caster->IsDead_Implementation() || Caster->GetDungeonPoolLease() != 0 ||
        !Caster->bDungeonEncounter || (!Caster->IsA<AStoneGolemCharacter>() && !Caster->IsA<AGruxEnemyCharacter>()))
    {
        return false;
    }
    if (auto* Existing = Caster->FindComponentByClass<UBossPatternDirectorComponent>())
    {
        return Existing->Director.Get() == &Run;
    }

    auto* ASC = Caster->GetAbilitySystemComponent();
    if (!ASC || ASC->GetAvatarActor() != Caster || !ASC->GetSet<UMyAttributeSet>())
    {
        return false;
    }

    // 若注册异常，撤销本次新增的句柄。保留原技能及其他系统已经授予的 Spec。
    TArray<FGameplayAbilitySpecHandle> Added;
    for (int32 Index = 0; Index <= RotationCount; ++Index)
    {
        const auto Kind = Index == RotationCount ? EBossPattern::PhaseRoar : GuardianSequence[Index];
        const auto Class = UBossPatternAbility::ForPattern(Kind);
        if (Class && ASC->FindAbilitySpecFromClass(Class))
        {
            continue;
        }
        const auto Handle =
            Class ? ASC->GiveAbility(FGameplayAbilitySpec(Class, Caster->Level)) : FGameplayAbilitySpecHandle();
        if (!Handle.IsValid())
        {
            for (auto Spec : Added)
            {
                ASC->ClearAbility(Spec);
            }
            return false;
        }
        Added.Add(Handle);
    }

    auto* Selection = NewObject<UBossPatternDirectorComponent>(Caster);
    Selection->Director = &Run;
    Selection->Cursor = Caster->IsA<AGruxEnemyCharacter>() ? RotationCount - 1 : 0;
    Selection->NextSpecial = Run.GetWorld()->GetTimeSeconds() + FirstPhaseInterval;
    Selection->RegisterComponent();
    return true;
}

// 该扩展不参与普通怪池。即使有人将守关者改成池对象，也不能把上一条生命的阶段带到下一次。
bool UBossPatternDirectorComponent::IsCurrent(const ATelegraphedEnemyCharacter& Caster) const
{
    const auto* Run = Director.Get();
    return Caster.HasAuthority() && Run && Run->Boss.Get() == &Caster && Run->ExpeditionId.IsValid() &&
           Run->Phase == EDungeonRunPhase::Encounter && Caster.GetDungeonPoolLease() == 0 &&
           !Caster.IsDead_Implementation();
}

// 按实际属性而非默认 BossHealth 判阶段，兼容不同层、难度和队伍血量倍率。
void UBossPatternDirectorComponent::ObserveHealth(float Health, float MaxHealth)
{
    if (!bSecondPhase && Health > 0.f && MaxHealth > 0.f && Health <= MaxHealth * .5f)
    {
        bRoarPending = true;
    }
}

// 距离只做廉价的候选过滤。战吼冷却中、缺少可用落点等情况不应使 Boss 停止其他攻击。
void UBossPatternDirectorComponent::BuildCandidates(double Now, float Distance, TArray<EBossPattern>& Out) const
{
    Out.Reset();
    if (bRoarPending && Distance <= UBossPatternAbility::GetTuning(EBossPattern::PhaseRoar).ActivationRange)
    {
        Out.Add(EBossPattern::PhaseRoar);
    }
    if (Now < NextSpecial)
    {
        return;
    }
    for (int32 Offset = 0; Offset < RotationCount; ++Offset)
    {
        const auto Kind = GuardianSequence[(Cursor + Offset) % RotationCount];
        if (Distance <= UBossPatternAbility::GetTuning(Kind).ActivationRange)
        {
            Out.Add(Kind);
        }
    }
}

// 仅正常轮换招式推进游标。战吼有自己的冷却，转阶段完成后再以较短的间隔恢复轮换。
void UBossPatternDirectorComponent::RecordStart(EBossPattern Kind, double Now)
{
    if (Kind != EBossPattern::PhaseRoar)
    {
        for (int32 Index = 0; Index < RotationCount; ++Index)
        {
            if (GuardianSequence[Index] == Kind)
            {
                Cursor = (Index + 1) % RotationCount;
                break;
            }
        }
    }
    NextSpecial = Now + (bSecondPhase ? SecondPhaseInterval : FirstPhaseInterval);
}

// 两个入口共用同一调度状态，避免 BT 和远距离追击检查在同一帧重复激活。实际互斥覆盖原 GA 全部后摇。
bool UBossPatternDirectorComponent::TrySelect(ATelegraphedEnemyCharacter& Caster)
{
    auto* Selection = Caster.FindComponentByClass<UBossPatternDirectorComponent>();
    if (!Selection || !Selection->IsCurrent(Caster))
    {
        return false;
    }

    auto* ASC = Caster.GetAbilitySystemComponent();
    const double Now = Caster.GetWorld()->GetTimeSeconds();
    if (!ASC || Now < Selection->NextCheck)
    {
        return false;
    }
    const float Health = ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
    if (!FMath::IsFinite(Health) || Health <= 0.f)
    {
        return false;
    }
    if (!Selection->bRoarPending && !Selection->bSecondPhase)
    {
        Selection->ObserveHealth(Health, ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
    }
    if ((!Selection->bRoarPending && Now < Selection->NextSpecial) || Caster.IsAttacking() || Caster.bIsStunned ||
        Caster.IsIceFrozen() || Caster.IsCombatReactionBlocking() || Caster.bHitReacting)
    {
        return false;
    }

    // 导演只补上原近战 BT 无法触发的远距离机会。AI 被暂停、停止或正在回营时不自行唤醒。
    Selection->NextCheck = Now + .2;
    const auto* AI = Cast<AAIController>(Caster.GetController());
    const auto* Brain = AI ? AI->GetBrainComponent() : nullptr;
    if (!Brain || !Brain->IsRunning() || Brain->IsPaused() ||
        ADungeonRunDirector::AreExpeditionActionsPaused(Caster.GetWorld()))
    {
        return false;
    }
    AActor* Target = FindPatternTarget(Caster);
    if (!Target)
    {
        return false;
    }
    TArray<EBossPattern> Candidates;
    Selection->BuildCandidates(Now, Caster.GetDistanceTo(Target), Candidates);
    if (Candidates.IsEmpty())
    {
        return false;
    }
    Caster.SetCombatTarget_Implementation(Target);
    for (const auto Kind : Candidates)
    {
        // 按实际授予的句柄调用 GAS，冷却与资源只在 GA 内提交。返回成功仍需核实前摇没有同步失败。
        const auto* Spec = ASC->FindAbilitySpecFromClass(UBossPatternAbility::ForPattern(Kind));
        const auto* Ability = Spec ? Cast<UBossPatternAbility>(Spec->Ability) : nullptr;
        if (!Ability || !Ability->CheckCooldown(Spec->Handle, ASC->AbilityActorInfo.Get()))
        {
            continue;
        }
        // GAS 调用包括失败通知也可能同步取消、击晕或移除当前生命。不能沿用调用前的 Spec 指针。
        const bool bStarted = ASC->TryActivateAbility(Spec->Handle, false);
        if (!IsValid(&Caster) || !IsValid(ASC) || !IsValid(Selection) || !Selection->IsCurrent(Caster) ||
            Caster.bIsStunned || Caster.IsIceFrozen() || Caster.IsCombatReactionBlocking() || Caster.bHitReacting)
        {
            return true;
        }
        if (Caster.IsAttacking())
        {
            if (bStarted)
            {
                Selection->RecordStart(Kind, Now);
            }
            return true;
        }
    }
    return false;
}

// 实际冲击通知幂等。即使没有玩家站在范围内，只要冲击已释放就已转阶段。
void UBossPatternDirectorComponent::NotifyRoarImpact(ATelegraphedEnemyCharacter& Caster)
{
    auto* Selection = Caster.FindComponentByClass<UBossPatternDirectorComponent>();
    if (Selection && Selection->IsCurrent(Caster) && Selection->bRoarPending)
    {
        Selection->bRoarPending = false;
        Selection->bSecondPhase = true;
        Selection->NextSpecial = Caster.GetWorld()->GetTimeSeconds() + SecondPhaseInterval;
    }
}
