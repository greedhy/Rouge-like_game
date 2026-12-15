// 调用链：接触事件 → Release → 服务器扫掠或独立持续场地 → 原怪物伤害服务。客户端不推进战斗逻辑。
#include "Boss/BossPatternField.h"
#include "Boss/BossRoarFeedback.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/GameStateBase.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

// 多方向弹幕共用一份复制状态，禁止每个方向、每一帧单独发送位置。
ABossPatternField::ABossPatternField()
{
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("FieldOrigin")));
    PrimaryActorTick.bCanEverTick = true;
    bReplicates = true;
    bNetUseOwnerRelevancy = true;
    SetReplicateMovement(false);
}

// 使用同一服务器世界时间。晚加入只重建当前进度。
double ABossPatternField::ServerTime() const
{
    const auto* Game = GetWorld()->GetGameState();
    return Game ? Game->GetServerWorldTimeSeconds() : GetWorld()->GetTimeSeconds();
}

// 租约验证区分同一 Actor 的不同生命；Boss 脱手后允许它继续出招。
bool ABossPatternField::Current() const
{
    AActor* Avatar = nullptr;
    if (bEnded || IsActorBeingDestroyed() || !AbilityExecutionIdentity::ResolveSource(Attack.SourceToken, Avatar))
    {
        return false;
    }
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    return Director ? Director->GetRoomIndex(Avatar->GetActorLocation()) == Room : Room == INDEX_NONE;
}

// 多方向走廊内的扫掠以经过时间计算，跨越折返点时分两段，既不漏帧也不按帧率叠伤。
void ABossPatternField::Strike(float From, float To)
{
    TArray<AActor*> Batch;
    const bool Moving = State.Kind == EBossPattern::Barrage || State.Kind == EBossPattern::SpinningAxe;
    for (int32 Index = 0; Index < State.Lanes.Num(); ++Index)
    {
        const auto& Lane = State.Lanes[Index];
        const auto& Surface = Surfaces[Index];
        TArray<AActor*> Targets;
        AbilityCharacterActions::GatherTelegraphedTargets(Attack.SourceToken, Lane.Shape(State), Lane.Start, Lane.Yaw,
                                                          Surface.Vertices, Surface.Indices, nullptr, Targets);
        for (auto* Target : Targets)
        {
            if (const auto* Time = LastHit.Find(Target);
                Time && (State.Kind != EBossPattern::SpinningAxe || To - *Time < Settings.HitInterval))
            {
                continue;
            }
            if (Moving)
            {
                FVector P = Target->GetActorLocation();
                P.Z = Lane.Start.Z;
                const auto HitSegment = [&](float A, float B)
                {
                    const FVector Start = Lane.Position(State, A);
                    const FVector End = Lane.Position(State, B);
                    // 长帧只覆盖扫过的区间。已经在上一帧受击并且正在离开圆盘的目标不应被旧端点再打一次。
                    if (LastHit.Contains(Target) && FVector::Dist(P, Start) <= Lane.Radius &&
                        FVector::Dist(P, End) > Lane.Radius)
                    {
                        return false;
                    }
                    return FMath::PointDistToSegment(P, Start, End) <= Lane.Radius;
                };
                const float Turn = State.Duration * .5f;
                const bool Crossed = State.Kind == EBossPattern::SpinningAxe && From < Turn && To > Turn;
                if (!(Crossed ? (HitSegment(From, Turn) || HitSegment(Turn, To)) : HitSegment(From, To)))
                {
                    continue;
                }
            }
            LastHit.Add(Target, To);
            Batch.AddUnique(Target);
        }
    }
    if (Batch.IsEmpty())
    {
        return;
    }
    auto Shape = State.Lanes[0].Shape(State);
    Shape.KnockbackSpeed = Settings.PushSpeed;
    Shape.KnockbackUpSpeed = Settings.PushSpeed > 0 ? 155.f : 0.f;
    FAbilityCharacterActionCallbacks Callbacks;
    Callbacks.IsCurrent = [this]()
    {
        return Current();
    };
    Callbacks.AfterDamage =
        [this](const FAbilityTargetToken& Target, const FVector&, const FAbilityDamageResult& Result)
    {
        if (Current() && State.Kind == EBossPattern::PhaseRoar && Result.bAttempted && !Result.bKilled)
        {
            BossRoarFeedback::Apply(Attack.SourceToken, Target, Settings.Duration);
        }
        return Current();
    };
    AbilityCharacterActions::ApplyTelegraphedTargets(Attack.SourceToken, Attack.DamageParams, Shape, Batch, Callbacks,
                                                     ContactId);
}

// 只改变冲锋的参数和选招，实际位移、阻挡停止、路径去重由已有 Grux 动作负责。
bool ABossPatternField::StartCharge()
{
    auto* Config = NewObject<UAbilityEnemySpecialNodeConfig>(this);
    Config->Kind = EAbilityEnemySpecialKind::Charge;
    Config->Duration = State.Duration;
    Config->Shape = State.Lanes[0].Shape(State);
    Config->LockedSurface = Surfaces[0].Vertices;
    Config->LockedTriangles = Surfaces[0].Indices;
    Charge = MakeShared<FAbilityEnemyAreaAction>();
    FAbilityCharacterActionCallbacks Callbacks;
    Callbacks.IsCurrent = [this]()
    {
        return Current();
    };
    FString Error;
    return Charge->Start(Attack, *Config, MoveTemp(Callbacks), 0, Error);
}

// 单次提交。只在实际落地帧移除被占用的柱位，不另找未预告的位置。
bool ABossPatternField::Release()
{
    if (State.bActive || !HasAuthority() || !Current())
    {
        return false;
    }
    if (State.Kind == EBossPattern::Pillars)
    {
        State.Lanes.RemoveAll(
            [this](const auto& Lane)
            {
                return !Vacant(Lane.Start);
            });
        if (State.Lanes.IsEmpty())
        {
            Destroy();
            return true;
        }
    }
    State.StartedAt = ServerTime();
    State.bActive = true;
    if (State.Kind == EBossPattern::Charge && !StartCharge())
    {
        Destroy();
        return false;
    }
    OnRep_State();
    ForceNetUpdate();
    if (!Charge && State.Kind != EBossPattern::Pillars)
    {
        Strike(0, 0);
    }
    if (!IsDetached() && !Charge && !IsActorBeingDestroyed())
    {
        Destroy();
    }
    return true;
}

// 一次性冲击无需保留，冲刺必须随施法者中断。其余三类出手后独立存在。
bool ABossPatternField::IsDetached() const
{
    return State.bActive && (State.Kind == EBossPattern::Pillars || State.Kind == EBossPattern::Barrage ||
                             State.Kind == EBossPattern::SpinningAxe);
}

// 不修改导航网格。柱体可阻挡角色和弹道，使用原地形查询可识别的通道，销毁即恢复通行。
void ABossPatternField::SpawnBarriers()
{
    for (const auto& Lane : State.Lanes)
    {
        auto* Body = NewObject<UCapsuleComponent>(this);
        Body->SetCanEverAffectNavigation(false);
        Body->InitCapsuleSize(Lane.Radius, State.Height * .5f);
        Body->SetGenerateOverlapEvents(false);
        Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        Body->SetCollisionObjectType(ECC_WorldStatic);
        Body->SetCollisionResponseToAllChannels(ECR_Block);
        Body->SetCollisionResponseToChannel(ECC_Camera, ECR_Ignore);
        Body->SetWorldLocation(Lane.Start + FVector::UpVector * State.Height * .5f);
        Body->RegisterComponent();
        Barriers.Add(Body);
    }
}

// 表现重建与业务结算分离。阻挡位置来自服务器，客户端不能自行重选或删除柱位。
void ABossPatternField::OnRep_State()
{
    for (UCapsuleComponent* Body : Barriers)
    {
        Body->DestroyComponent();
    }
    Barriers.Reset();
    if (IsDetached() && ServerTime() - State.StartedAt >= State.Duration)
    {
        Visuals.Reset();
        return;
    }
    if (State.bActive && State.Kind == EBossPattern::Pillars)
    {
        SpawnBarriers();
    }
    if (GetNetMode() != NM_DedicatedServer)
    {
        Visuals.Build(*this, State, State.bActive, FMath::Max(0.f, float(ServerTime() - State.StartedAt)));
    }
}

// 仅权威端决定结束时刻。超时保护只处理宿主没有正常结束的预警。
void ABossPatternField::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    const float Elapsed = FMath::Max(0.f, float(ServerTime() - State.StartedAt));
    if (HasAuthority() && (!Current() || (!State.bActive && Elapsed > 20.f)))
    {
        Destroy();
        return;
    }
    if (!State.bActive)
    {
        return;
    }
    if (GetNetMode() != NM_DedicatedServer)
    {
        Visuals.Move(State, Elapsed);
    }
    if (!HasAuthority())
    {
        return;
    }
    if (const auto Running = Charge)
    {
        if (Running->Advance(Elapsed) != EAbilityEnemyActionState::Running && !bEnded)
        {
            Destroy();
        }
        return;
    }
    if (State.Kind != EBossPattern::Pillars)
    {
        Strike(Previous, FMath::Min(Elapsed, State.Duration));
        Previous = Elapsed;
    }
    if (!bEnded && Elapsed >= State.Duration)
    {
        Destroy();
    }
}

// 先关闭所有回调，再释放表现和碰撞，避免伤害同步触发死亡后的重入。
void ABossPatternField::EndPlay(EEndPlayReason::Type Reason)
{
    bEnded = true;
    if (Charge)
    {
        Charge->Stop();
        Charge.Reset();
    }
    for (UCapsuleComponent* Body : Barriers)
    {
        Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    }
    Visuals.Reset();
    Super::EndPlay(Reason);
}

// Tick 不复制每一帧位置。
void ABossPatternField::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ABossPatternField, State);
}
