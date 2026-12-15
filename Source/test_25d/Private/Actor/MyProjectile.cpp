// 调用链：共享动作捕获来源生命 -> Sphere接触弹反/闪避裁决 -> 转移返程或原伤害 -> 命中/生命终结清理。

#include "Actor/MyProjectile.h"

#include "AbilitySystemBlueprintLibrary.h"
#include "NiagaraFunctionLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "test_25d/test_25d.h"
#include "AbilitySystemComponent.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "NiagaraSystem.h"
#include "Misc/App.h"
#include "AbilitySystem/MyAbilitySystemLibrary.h"
#include "AbilitySystem/Defense/PerfectDodgeComponent.h"
#include "Interface/CombatInterface.h"
#include "AbilitySystem/Defense/GuardParryComponent.h"
#include "Roguelike/DungeonRunDirector.h"
#include "GameFramework/Pawn.h"
#include "AbilitySystem/Unified/AbilityProjectileMotion.h"
#include "Net/UnrealNetwork.h"

namespace
{
    /** 两种远征转换复用已制作的涟漪、霜刃与冰击。所有客户端从同一个小枚举解析本机资源。 */
    FSoftObjectPath BoltSystem(EAbilityElement Element, bool bImpact)
    {
        if (Element == EAbilityElement::Water)
        {
            return FSoftObjectPath(TEXT("/Game/Art/CompositionEffects/NS_Ripple_Ring.NS_Ripple_Ring"));
        }
        return FSoftObjectPath(bImpact ? TEXT("/Game/Art/CompositionEffects/NS_Frost_Impact.NS_Frost_Impact") :
                                        TEXT("/Game/Art/CompositionEffects/NS_FrostFan_Projectile.NS_FrostFan_Projectile"));
    }
}

AMyProjectile::AMyProjectile()
{
    PrimaryActorTick.bCanEverTick = true;
    //初始化碰撞体
    bReplicates = true;

    Sphere = CreateDefaultSubobject<USphereComponent>("Sphere");
    SetRootComponent(Sphere);                                             //设置其为根节点，
    Sphere->SetCollisionObjectType(ECC_Projectile);                       //设置其碰撞类型为Projectile
    Sphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);            //设置其只用作查询使用
    Sphere->SetCollisionResponseToChannels(ECR_Ignore);                   //设置其忽略所有碰撞检测
    Sphere->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Overlap); //设置其与世界动态物体产生重叠事件
    Sphere->SetCollisionResponseToChannel(ECC_WorldStatic, ECR_Overlap);  //设置其与世界静态物体产生重叠事件
    Sphere->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);         //设置其与Pawn类型物体产生重叠事件

    //创建发射组件
    ProjectileMovement = CreateDefaultSubobject<UProjectileMovementComponent>("ProjectileMovement");
    ProjectileMovement->InitialSpeed = 550.f;         //设置初始速度
    ProjectileMovement->MaxSpeed = 550.f;             //设置最大速度
    ProjectileMovement->ProjectileGravityScale = 0.f; //设置重力影响因子，0为不受影响
}
void AMyProjectile::BeginPlay()
{
    Super::BeginPlay();
    PreviousDodgeLocation = GetActorLocation();
    if (!DodgeAttackId.IsValid())
    {
        DodgeAttackId = FGuid::NewGuid();
    }
    SetLifeSpan(LifeSpan);
    SetReplicateMovement(true);
    Sphere->OnComponentBeginOverlap.AddDynamic(this, &AMyProjectile::OnSphereOverlap);
    LoopingSoundComponent = UGameplayStatics::SpawnSoundAttached(LoopingSound, GetRootComponent());
    if (BoltVisual != EAbilityElement::Original)
    {
        RefreshBoltFlightVisual();
    }
    if (!HasAuthority() && (bGraphDeliveryManaged || GraphDeliveryCollisionRadius > 0.f))
    {
        OnRep_GraphDeliveryManaged();
    }
}

void AMyProjectile::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(AMyProjectile, bGraphDeliveryManaged);
    DOREPLIFETIME(AMyProjectile, GraphDeliveryCollisionRadius);
    DOREPLIFETIME(AMyProjectile, BoltVisual);
}

void AMyProjectile::SetBoltVisual(EAbilityElement Element)
{
    // 创建托管弹体后、第一次复制和 BeginPlay 之前写入。
    if (HasAuthority() && (Element == EAbilityElement::Water || Element == EAbilityElement::Ice))
    {
        BoltVisual = Element;
    }
}

void AMyProjectile::RefreshBoltFlightVisual()
{
    if (GetNetMode() == NM_DedicatedServer || !FApp::CanEverRender())
    {
        return;
    }
    TInlineComponentArray<UNiagaraComponent*> Systems(this);
    for (auto* Component : Systems)
    {
        const auto* Template = Cast<UNiagaraComponent>(Component->GetArchetype());
        auto* DefaultSystem = Template ? Template->GetAsset() : nullptr;
        if (!DefaultSystem || !DefaultSystem->GetOutermost()->GetName().StartsWith(TEXT("/Game/Assets/Effects/Projectiles/FireBolt/")))
        {
            continue;
        }
        auto* Visual = BoltVisual == EAbilityElement::Original ? DefaultSystem :
                       Cast<UNiagaraSystem>(BoltSystem(BoltVisual, false).TryLoad());
        if (Visual && Visual != Component->GetAsset())
        {
            // 同一个组件跟随真实轨迹。初始复制通知和 BeginPlay 都可调用，已替换的组件自动跳过。
            Component->SetAsset(Visual);
            Component->Activate(true);
        }
    }
}

void AMyProjectile::OnRep_GraphDeliveryManaged()
{
    if (!HasAuthority())
    {
        ProjectileMovement->bSimulationEnabled = !bGraphDeliveryManaged;
        ProjectileMovement->SetComponentTickEnabled(!bGraphDeliveryManaged);
        ApplyGraphDeliveryCollisionRadius();
    }
}

bool AMyProjectile::ApplyGraphDeliveryCollisionRadius()
{
    if (GraphDeliveryCollisionRadius == 0.f)
    {
        return true; // 未选择override的旧弹体保留自身构造半径。
    }
    const float Scale = Sphere ? Sphere->GetShapeScale() : 0.f;
    if (!FMath::IsFinite(GraphDeliveryCollisionRadius) || GraphDeliveryCollisionRadius <= 0.f ||
        GraphDeliveryCollisionRadius > 200.f || !FMath::IsFinite(Scale) || Scale <= UE_SMALL_NUMBER)
    {
        return false;
    }
    Sphere->SetSphereRadius(GraphDeliveryCollisionRadius / Scale, false);
    return true;
}

bool AMyProjectile::SetGraphDeliveryCollisionRadius(float WorldRadius)
{
    if (!HasAuthority() || !bGraphDeliveryManaged || !FMath::IsFinite(WorldRadius) || WorldRadius <= 0.f ||
        WorldRadius > 200.f)
    {
        return false;
    }
    const float Previous = GraphDeliveryCollisionRadius;
    GraphDeliveryCollisionRadius = WorldRadius;
    if (!ApplyGraphDeliveryCollisionRadius())
    {
        GraphDeliveryCollisionRadius = Previous;
        return false;
    }
    ForceNetUpdate();
    return true;
}

void AMyProjectile::OnHit()
{
    UGameplayStatics::PlaySoundAtLocation(this, ImpactSound, GetActorLocation(),
                                          FRotator::ZeroRotator);                           //在当前Actor位置播放声音
    if (BoltVisual == EAbilityElement::Original)
    {
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, ImpactEffect, GetActorLocation());
    }
    if (LoopingSoundComponent)
    {
        LoopingSoundComponent->Stop();             //停止循环声音
        LoopingSoundComponent->DestroyComponent(); //销毁声音组件
    }
    bHit = true;
}

void AMyProjectile::Destroyed()
{
    // 图实例先收到实际弹体终结；MoveTemp使同步取消/销毁不能再次通知同一步。
    auto Retired = MoveTemp(GraphDeliveryRetired);
    GraphDeliveryContact = {};
    GraphDeliveryBlockingContact = {};
    bGraphDeliveryManaged = false;
    if (Retired)
    {
        Retired(false);
    }
    if (ExecutionSource.IsSet())
    {
        if (auto* Combat = Cast<ICombatInterface>(ExecutionSource->Avatar.Get()))
        {
            Combat->GetOnDeathDelegate().RemoveDynamic(this, &ThisClass::DodgeSourceDied);
        }
    }
    if (!bHit && !HasAuthority() && ShouldPlayImpactOnDestroy())
    {
        OnHit();
    }
    if (LoopingSoundComponent)
    {
        LoopingSoundComponent->Stop();             //停止循环声音
        LoopingSoundComponent->DestroyComponent(); //销毁声音组件
    }
    Super::Destroyed();
}

void AMyProjectile::OnSphereOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
                                    UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep,
                                    const FHitResult& SweepResult)
{
    if (bGraphDeliveryManaged && !HasAuthority())
    {
        // 受管弹体的逐次接触由权威端确认并复制；代理重叠不得抢先设置原首击bHit终结门。
        return;
    }
    if (bFromSweep && InvalidatedParrySweep.IsSet() && SweepResult.TraceStart.Equals(InvalidatedParrySweep->Key) &&
        SweepResult.TraceEnd.Equals(InvalidatedParrySweep->Value))
    {
        // 引擎可能已排队本次Sweep后方的墙/目标；它们属于弹反前的旧方向，不能结算返程命中。
        return;
    }
    if (IsActorBeingDestroyed() || bHit || !IsValidOverlap(OtherActor))
    {
        return;
    }
    // 必须在终结表现和伤害之前转移；OnHit会锁定bHit并停止飞行音效，不能事后撤销。
    if (HasAuthority() && ExecutionSource.IsSet() &&
        UGuardParryComponent::CanParryProjectile(OtherActor, ExecutionSource.GetValue()))
    {
        const FAbilitySourceToken OriginalSource = ExecutionSource.GetValue();
        const FGuid OriginalAttack = DodgeAttackId;
        FAbilitySourceToken Defender;
        FString Error;
        if (AbilityExecutionIdentity::CaptureSource(OtherActor, Defender, Error) && TryReflectFrom(Defender))
        {
            if (bFromSweep && !SweepResult.Location.ContainsNaN())
            {
                if (!SweepResult.TraceStart.Equals(SweepResult.TraceEnd))
                {
                    InvalidatedParrySweep = TPair<FVector, FVector>(SweepResult.TraceStart, SweepResult.TraceEnd);
                }
                // MoveComponent可能已到本帧终点；回到实际接触点，不在原方向的墙后开始返程。
                SetActorLocation(SweepResult.Location, false, nullptr, ETeleportType::TeleportPhysics);
                PreviousDodgeLocation = GetActorLocation();
            }
            UGuardParryComponent::NotifyProjectileParried(OtherActor, OriginalSource, OriginalAttack);
            return;
        }
    }
    if (HasAuthority() && bGraphDeliveryManaged)
    {
        const FVector Position =
            bFromSweep && !SweepResult.Location.ContainsNaN() ? FVector(SweepResult.Location) : GetActorLocation();
        ObserveDodgeSweep(PreviousDodgeLocation, Position);
        if (UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(OtherActor))
        {
            if (ExecutionSource.IsSet() &&
                UPerfectDodgeComponent::TryDodgeActorHit(OtherActor, ExecutionSource.GetValue(), DodgeAttackId))
            {
                Destroy();
                return;
            }
            FAbilityTargetToken Target;
            FString Error;
            if (ExecutionSource.IsSet() &&
                AbilityExecutionIdentity::CaptureTarget(ExecutionSource.GetValue(),
                                                        FPureMassCombatTarget::FromActor(OtherActor), Target, Error))
            {
                const FVector Direction = ProjectileMovement->Velocity.IsNearlyZero()
                                              ? GetActorForwardVector()
                                              : ProjectileMovement->Velocity.GetSafeNormal();
                DispatchGraphDeliveryContact(Target, Position, Direction);
            }
        }
        else if (GraphDeliveryBlockingContact)
        {
            // 原native在非ASC身体/墙接触同样终结；回调可同步销毁，局部副本隔离成员清理。
            auto Blocked = GraphDeliveryBlockingContact;
            Blocked(GetActorLocation());
        }
        return; // 外部策略决定Continue/Terminate，绝不回落到原内部伤害或首击销毁。
    }
    if (HasAuthority())
    {
        ObserveDodgeSweep(PreviousDodgeLocation, GetActorLocation());
    }
    if (!bHit)
    {
        OnHit();
    }

    if (HasAuthority())
    {
        if (UAbilitySystemComponent* TargetAsc = UAbilitySystemBlueprintLibrary::GetAbilitySystemComponent(OtherActor))
        {
            if (ExecutionSource.IsSet() &&
                UPerfectDodgeComponent::TryDodgeActorHit(OtherActor, ExecutionSource.GetValue(), DodgeAttackId))
            {
                // 当前身体接触仍终结原弹体；见证查询自身永远不消费弹体，也不发布伤害结果。
                Destroy();
                return;
            }
            DamageEffectParams.TargetAbilitySystemComponent = TargetAsc;
            //对目标ASC应用伤害效果

            const FVector DeathImpulse = GetActorForwardVector() * DamageEffectParams.DeathImpulseMagnitude;
            DamageEffectParams.DeathImpulse = DeathImpulse;
            const bool bKnockback = FMath::RandRange(0, 100) < DamageEffectParams.KnockbackChance;
            if (bKnockback)
            {
                FRotator Rotation = GetActorRotation();
                Rotation.Pitch = 45.f;

                const FVector KnockbackDirection = Rotation.Vector();
                const FVector KnockbackForce = KnockbackDirection * DamageEffectParams.KnockbackForceMagnitude;
                DamageEffectParams.KnockbackForce = KnockbackForce;
            }
            UMyAbilitySystemLibrary::ApplyDamageEffect(DamageEffectParams);
            DamageApplied.Broadcast(OtherActor);
        }
        Destroy(); //销毁当前Actor
    }
    else
    {
        bHit = true; //如果没有权限，设置bHit为true，等待服务器销毁
    }
}

void AMyProjectile::SetGraphDeliveryHandlers(
    TFunction<EAbilityProjectileContactDisposition(const FAbilityTargetToken&, FVector, FVector)> Contact,
    TFunction<void(bool)> Retired, const TArray<FAbilityTargetToken>& IgnoredTargets)
{
    GraphDeliveryContact = MoveTemp(Contact);
    GraphDeliveryRetired = MoveTemp(Retired);
    GraphDeliveryIgnoredTargets = IgnoredTargets;
    bGraphDeliveryManaged = true;
    bGraphDeliveryContactClaimed = false;
}

void AMyProjectile::ClearGraphDeliveryHandlers()
{
    const bool bWasManaged = bGraphDeliveryManaged;
    GraphDeliveryContact = {};
    GraphDeliveryRetired = {};
    GraphDeliveryBlockingContact = {};
    SetGraphDeliveryIgnoredTargets({});
    bGraphDeliveryManaged = false;
    if (bWasManaged && HasAuthority())
    {
        // 手动分段只在受管期间禁用PM模拟；释放后原模式和反射都继续使用原移动组件。
        ProjectileMovement->bSimulationEnabled = true;
        ProjectileMovement->SetComponentTickEnabled(true);
    }
}

void AMyProjectile::SetGraphDeliveryBlockingContactHandler(TFunction<void(FVector)> Handler)
{
    GraphDeliveryBlockingContact = MoveTemp(Handler);
}

bool AMyProjectile::SupportsGraphDelivery() const
{
    for (const UClass* Type = GetClass(); Type; Type = Type->GetSuperClass())
    {
        if (Type->HasAnyClassFlags(CLASS_Native))
        {
            return Type == AMyProjectile::StaticClass();
        }
    }
    return false;
}

EAbilityProjectileContactDisposition AMyProjectile::DispatchGraphDeliveryContact(const FAbilityTargetToken& Target,
                                                                                 FVector Location, FVector Direction)
{
    if (!HasAuthority() || IsActorBeingDestroyed() || !bGraphDeliveryManaged || bGraphDeliveryContactClaimed ||
        !GraphDeliveryContact)
    {
        return EAbilityProjectileContactDisposition::Ignore;
    }
    bGraphDeliveryContactClaimed = true;
    // 回调可同步取消并清空成员，使用局部副本完成已认领的唯一通知。
    auto Contact = GraphDeliveryContact;
    const auto Decision = Contact(Target, Location, Direction);
    bGraphDeliveryContactClaimed = false;
    return Decision;
}

void AMyProjectile::ShowGraphDeliveryImpact()
{
    if (!bHit)
    {
        OnHit();
    }
}

void AMyProjectile::PlayGraphDeliveryImpactAt(FVector Location, bool bTerminal)
{
    if (BoltVisual != EAbilityElement::Original && HasAuthority() && ExecutionSource.IsSet())
    {
        // 只有权威投递确认接触或阻挡才广播位置。复用长期存在的来源 ASC，近距离弹体即发即灭也能看见。
        if (auto* ASC = Cast<UMyAbilitySystemComponent>(ExecutionSource->ASC.Get()))
        {
            ASC->MulticastPlayElementPulse(BoltSystem(BoltVisual, true), Location, 110.f);
        }
    }
    if (bTerminal)
    {
        Sphere->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
        ShowGraphDeliveryImpact();
    }
    else
    {
        MulticastGraphDeliveryImpact(Location);
    }
}

void AMyProjectile::MulticastGraphDeliveryImpact_Implementation(FVector Location)
{
    UGameplayStatics::PlaySoundAtLocation(this, ImpactSound, Location, FRotator::ZeroRotator);
    if (BoltVisual == EAbilityElement::Original)
    {
        UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, ImpactEffect, Location);
    }
}

void AMyProjectile::SetGraphDeliveryIgnoredTargets(const TArray<FAbilityTargetToken>& Targets)
{
    for (const auto& Previous : GraphDeliveryIgnoredTargets)
    {
        if (auto* Actor = Previous.Target.Actor.Get())
        {
            Sphere->IgnoreActorWhenMoving(Actor, false);
        }
    }
    GraphDeliveryIgnoredTargets = Targets;
    for (const auto& Target : Targets)
    {
        FVector Position;
        if (auto* Actor = Target.Target.Actor.Get();
            Actor && ExecutionSource.IsSet() &&
            AbilityExecutionIdentity::ResolveTarget(ExecutionSource.GetValue(), Target, Position))
        {
            Sphere->IgnoreActorWhenMoving(Actor, true);
        }
    }
}

void AMyProjectile::SetExecutionSourceToken(const FAbilitySourceToken& Source)
{
    if (ExecutionSource.IsSet())
    {
        if (auto* Previous = Cast<ICombatInterface>(ExecutionSource->Avatar.Get()))
        {
            Previous->GetOnDeathDelegate().RemoveDynamic(this, &ThisClass::DodgeSourceDied);
        }
    }
    ExecutionSource = Source;
    DodgeAttackId = FGuid::NewGuid();
    PreviousDodgeLocation = GetActorLocation();
    if (auto* Time = GetWorld()->GetSubsystem<UAbilityWorldTimeSubsystem>())
    {
        PreviousDodgeSampleTime = Time->GetGameplayRealTime();
    }
    if (auto* Combat = Cast<ICombatInterface>(Source.Avatar.Get()))
    {
        Combat->GetOnDeathDelegate().AddUniqueDynamic(this, &ThisClass::DodgeSourceDied);
    }
}

bool AMyProjectile::ResolveExecutionSource(AActor*& Source) const
{
    Source = nullptr;
    return ExecutionSource.IsSet() && AbilityExecutionIdentity::ResolveSource(ExecutionSource.GetValue(), Source);
}

bool AMyProjectile::TryReflectFrom(const FAbilitySourceToken& Defender)
{
    AActor* PreviousSource = nullptr;
    AActor* NewSource = nullptr;
    if (!HasAuthority() || bHit || bParryReflected || IsActorBeingDestroyed() || !SupportsParryReflection() ||
        !Sphere || !ProjectileMovement || ProjectileMovement->Velocity.ContainsNaN() ||
        ProjectileMovement->Velocity.IsNearlyZero() || !ResolveExecutionSource(PreviousSource) ||
        !AbilityExecutionIdentity::ResolveSource(Defender, NewSource) || Defender.World != GetWorld() ||
        !UMyAbilitySystemLibrary::IsNotFriend(PreviousSource, NewSource) ||
        !ADungeonRunDirector::AllowsCombat(PreviousSource, NewSource) ||
        DamageEffectParams.SourceAbilitySystemComponent != ExecutionSource->ASC.Get())
    {
        return false;
    }
    FAbilityTargetToken OriginalTarget;
    FString Error;
    if (!AbilityExecutionIdentity::CaptureTarget(Defender, FPureMassCombatTarget::FromActor(PreviousSource),
                                                 OriginalTarget, Error))
    {
        return false;
    }
    const FVector ReturnVelocity = -ProjectileMovement->Velocity;
    // 先锁定一次转移并切断原施法回调，再改变归属；旧GA不能把返程伤害当成自己的命中。
    bParryReflected = true;
    ReflectedOriginalTarget = OriginalTarget;
    const bool bWasManaged = bGraphDeliveryManaged;
    auto Retired = MoveTemp(GraphDeliveryRetired);
    GraphDeliveryContact = {};
    bGraphDeliveryManaged = false;
    if (Retired)
    {
        Retired(true);
    }
    if (bWasManaged)
    {
        // 先取消旧图，再恢复原生飞行；旧实例不得继续驱动已经转移归属的手动弹道。
        ProjectileMovement->bSimulationEnabled = true;
        ProjectileMovement->SetComponentTickEnabled(true);
    }
    DamageApplied.Clear();
    if (BoltVisual != EAbilityElement::Original)
    {
        // 弹反切断原图，返程沿用弹体原生伤害；同步回到同一蓝图配置的原始外观。
        BoltVisual = EAbilityElement::Original;
        RefreshBoltFlightVisual();
    }
    OnParrySourceTransferred(PreviousSource);
    SetExecutionSourceToken(Defender);
    DamageEffectParams.WorldContextObject = NewSource;
    DamageEffectParams.SourceAbilitySystemComponent = Defender.ASC.Get();
    DamageEffectParams.TargetAbilitySystemComponent = nullptr;
    DamageEffectParams.DeathImpulse = FVector::ZeroVector;
    DamageEffectParams.KnockbackForce = FVector::ZeroVector;
    SetOwner(NewSource);
    SetInstigator(Cast<APawn>(NewSource));
    Sphere->IgnoreActorWhenMoving(PreviousSource, false);
    Sphere->IgnoreActorWhenMoving(NewSource, true);
    ProjectileMovement->HomingTargetComponent = nullptr;
    ProjectileMovement->bIsHomingProjectile = false;
    HomingTargetSceneComponent = nullptr;
    ProjectileMovement->Velocity = ReturnVelocity;
    SetActorRotation(ReturnVelocity.Rotation());
    // 已存在弹体不会再经过OnActorSpawned；立即登记新归属的可选慢速补偿。
    if (auto* Time = GetWorld()->GetSubsystem<UAbilityWorldTimeSubsystem>())
    {
        Time->RegisterCompensatedActor(this, NewSource);
    }
    ForceNetUpdate();
    return true;
}

void AMyProjectile::OnParrySourceTransferred(AActor*)
{
    // 普通弹道没有额外施法寿命；专属子类在此解除旧生命的独立委托。
}

void AMyProjectile::DodgeSourceDied(AActor*)
{
    if (HasAuthority())
    {
        Destroy();
    }
}

void AMyProjectile::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    ObserveTraveledDodgeSegment();
}

void AMyProjectile::ObserveTraveledDodgeSegment()
{
    if (HasAuthority() && !bHit)
    {
        ObserveDodgeSweep(PreviousDodgeLocation, GetActorLocation());
        PreviousDodgeLocation = GetActorLocation();
        if (auto* Time = GetWorld()->GetSubsystem<UAbilityWorldTimeSubsystem>())
        {
            PreviousDodgeSampleTime = Time->GetGameplayRealTime();
        }
    }
}

void AMyProjectile::ObserveDodgeSweep(const FVector& Start, const FVector& End)
{
    if (!ExecutionSource.IsSet() || !DodgeAttackId.IsValid() || !Sphere)
    {
        return;
    }
    const float ProjectileRadius = Sphere->GetScaledSphereRadius();
    UPerfectDodgeComponent::ObserveActorAttack(
        ExecutionSource.GetValue(), DodgeAttackId, Start,
        [&](const FVector& Center, float Radius, float HalfHeight)
        {
            const float Axis = FMath::Max(0.f, HalfHeight - Radius);
            FVector OnShot;
            FVector OnCapsule;
            FMath::SegmentDistToSegmentSafe(Start, End, Center - FVector(0, 0, Axis), Center + FVector(0, 0, Axis),
                                            OnShot, OnCapsule);
            return FVector::DistSquared(OnShot, OnCapsule) <= FMath::Square(ProjectileRadius + Radius);
        },
        nullptr, PreviousDodgeSampleTime);
}

bool AMyProjectile::IsValidOverlap(AActor* OtherActor)
{
    AActor* CapturedAvatar = nullptr;
    if (HasAuthority() && ExecutionSource.IsSet() &&
        !AbilityExecutionIdentity::ResolveSource(ExecutionSource.GetValue(), CapturedAvatar))
    {
        return false;
    }
    if (DamageEffectParams.SourceAbilitySystemComponent == nullptr)
    {
        return false;
    }
    AActor* SourceAvatarActor = DamageEffectParams.SourceAbilitySystemComponent->GetAvatarActor();
    if (!IsValid(SourceAvatarActor) || !IsValid(OtherActor))
    {
        return false;
    }
    if (SourceAvatarActor == OtherActor)
    {
        return false;
    }
    if (bGraphDeliveryManaged && ExecutionSource.IsSet())
    {
        for (const auto& Ignored : GraphDeliveryIgnoredTargets)
        {
            FVector Position;
            if (Ignored.Target.Actor.Get() == OtherActor &&
                AbilityExecutionIdentity::ResolveTarget(ExecutionSource.GetValue(), Ignored, Position))
            {
                return false;
            }
        }
    }
    if (!UMyAbilitySystemLibrary::IsNotFriend(SourceAvatarActor, OtherActor))
    {
        return false;
    }
    if (bParryReflected && OtherActor->Implements<UCombatInterface>())
    {
        if (ICombatInterface::Execute_IsDead(OtherActor) ||
            !ADungeonRunDirector::AllowsCombat(SourceAvatarActor, OtherActor))
        {
            return false;
        }
        if (ReflectedOriginalTarget.IsSet() && ReflectedOriginalTarget->Target.Actor.Get() == OtherActor)
        {
            FVector Location;
            if (!AbilityExecutionIdentity::ResolveTarget(ExecutionSource.GetValue(), ReflectedOriginalTarget.GetValue(),
                                                         Location))
            {
                return false;
            }
        }
    }

    return true;
}
