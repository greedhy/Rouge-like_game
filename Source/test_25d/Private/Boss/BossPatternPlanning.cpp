// 调用链：原动画前端 / 图动作 → Warn → Plan → AddLane。客户端只接收裁剪后的轨迹与地面参数。
#include "Boss/BossPatternField.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Components/CapsuleComponent.h"
#include "Engine/OverlapResult.h"
#include "Engine/World.h"

// 取当前源的实际楼层与房间，拒绝客户端、自定义远程起点及悬空投影。
ABossPatternField* ABossPatternField::Warn(const FAbilityNodeInput& Input, const FBossPatternTuning& Row,
                                           const FStoneGolemAttackTuning& Animation, FVector Aim, FGuid AttackId,
                                           FString& Error)
{
    AActor* Avatar = nullptr;
    if (!Row.Validate(Error) || !AbilityExecutionIdentity::ResolveSource(Input.SourceToken, Avatar) ||
        !Avatar->HasAuthority() || Aim.ContainsNaN() || Input.Direction.ContainsNaN() ||
        Input.Direction.IsNearlyZero() || !Animation.WarningMaterial || !AttackId.IsValid())
    {
        Error = TEXT("Boss warning needs current enemy, direction, warning material and finite tuning.");
        return nullptr;
    }
    auto* Enemy = Cast<ATelegraphedEnemyCharacter>(Avatar);
    if (!Enemy || Enemy->bIsStunned || Enemy->IsIceFrozen() || Enemy->IsCombatReactionBlocking())
    {
        Error = TEXT("Boss is unable to start a warning.");
        return nullptr;
    }
    auto* World = Avatar->GetWorld();
    FVector Origin;
    const FVector Feet =
        Avatar->GetActorLocation() - FVector::UpVector * Enemy->GetCapsuleComponent()->GetScaledCapsuleHalfHeight();
    if (!StoneGolemGeometry::Project(World, Avatar, Feet, Animation.HeightTolerance, Origin))
    {
        Error = TEXT("Boss has no valid ground.");
        return nullptr;
    }
    const FTransform Transform(Origin);
    auto* Field = World->SpawnActorDeferred<ABossPatternField>(StaticClass(), Transform, Avatar, Enemy,
                                                               ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
    if (!Field)
    {
        Error = TEXT("Cannot spawn boss field.");
        return nullptr;
    }
    Field->Attack = Input;
    Field->Attack.Origin = Origin;
    Field->ContactId = AttackId;
    Field->Settings = Row;
    Field->State.Kind = Row.Kind;
    Field->State.Duration = Row.Duration;
    Field->State.Height = Row.PillarHeight;
    Field->State.HeightTolerance = Animation.HeightTolerance;
    Field->State.WarningMaterial = Animation.WarningMaterial;
    Field->State.Lease = Enemy->GetDungeonPoolLease();
    Field->State.StartedAt = Field->ServerTime();
    if (const auto* Director = ADungeonRunDirector::Find(World))
    {
        Field->Room = Director->GetRoomIndex(Avatar->GetActorLocation());
    }
    if (!Field->Plan(Aim))
    {
        Field->Destroy();
        Error = TEXT("No valid, visible boss pattern in this room.");
        return nullptr;
    }
    Field->FinishSpawning(Transform);
    Field->OnRep_State();
    return Field;
}

// 生成前与落地帧都检查一次，玩家站上预警可阻止这一根柱体生成，不能被压入墙内。
bool ABossPatternField::Vacant(const FVector& Point) const
{
    FCollisionObjectQueryParams ObjectTypes(ECC_Pawn);
    ObjectTypes.AddObjectTypesToQuery(ECC_WorldStatic);
    ObjectTypes.AddObjectTypesToQuery(ECC_WorldDynamic);
    FCollisionQueryParams Query(SCENE_QUERY_STAT(BossPillarPlacement), false, this);
    const float Half = Settings.PillarHeight * .5f;
    TArray<FOverlapResult> Hits;
    GetWorld()->OverlapMultiByObjectType(Hits, Point + FVector::UpVector * (Half + 3), FQuat::Identity, ObjectTypes,
                                        FCollisionShape::MakeCapsule(Settings.Radius + 3, Half), Query);
    // 角色周围的感知球和触发体不能吞掉相邻柱位。角色本体即使暂时忽略 Pawn 也应让位。
    for (const FOverlapResult& Hit : Hits)
    {
        const auto* Component = Hit.GetComponent();
        const auto* Character = Cast<ACharacter>(Hit.GetActor());
        if (Component && (Character ? Component == Character->GetCapsuleComponent()
                                    : Component->GetCollisionResponseToChannel(ECC_Pawn) == ECR_Block))
        {
            return false;
        }
    }
    return true;
}

// 每个成功投影的落点只有一份几何。伤害用同一三角网格筛选，不能跨墙或跨层。
bool ABossPatternField::AddLane(FVector Point, float Yaw, float Length)
{
    AActor* Avatar = Attack.SourceToken.Avatar.Get();
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    FVector Ground;
    if ((Director && Director->GetRoomIndex(Point) != Room) ||
        !StoneGolemGeometry::Project(GetWorld(), Avatar, Point, State.HeightTolerance, Ground) ||
        !StoneGolemGeometry::Visible(GetWorld(), Avatar, Attack.Origin, Ground) ||
        (State.Kind == EBossPattern::Pillars && !Vacant(Ground)))
    {
        return false;
    }
    FBossPatternLane Lane;
    Lane.Start = Ground;
    Lane.Yaw = Yaw;
    Lane.Length = Length;
    Lane.Radius = Settings.Radius;
    FBossLockedSurface Surface;
    StoneGolemGeometry::BuildSurface(GetWorld(), Avatar, Lane.Shape(State), Ground, Yaw, Surface.Vertices,
                                     Surface.Indices);
    if (Surface.Indices.IsEmpty())
    {
        return false;
    }
    State.Lanes.Add(Lane);
    Surfaces.Add(MoveTemp(Surface));
    return true;
}

// 每个落点只随机一次并随整组状态复制。走廊复用现有静态碰撞扫掠和逐段地面/房间裁剪。
bool ABossPatternField::Plan(FVector Aim)
{
    const float Yaw = Attack.Direction.Rotation().Yaw;
    Aim.Z = Attack.Origin.Z;
    switch (State.Kind)
    {
    case EBossPattern::PhaseRoar:
    case EBossPattern::Nova:
        return AddLane(Attack.Origin, Yaw, 0);
    case EBossPattern::DelayedCircles:
    {
        FRandomStream Random(GetTypeHash(ContactId));
        // 首个圆在锁定点附近，后续圆在外围散布，限制重叠与重试次数。
        for (int32 Attempt = 0; Attempt < Settings.Count * 12 && State.Lanes.Num() < Settings.Count; ++Attempt)
        {
            const float Radius = Attempt == 0 ? Settings.Radius * .4f : Settings.Distance * FMath::Sqrt(Random.FRand());
            const FVector Point = Aim + FRotator(0, Random.FRandRange(-180.f, 180.f), 0).Vector() * Radius;
            if (!State.Lanes.ContainsByPredicate(
                    [&](const FBossPatternLane& Existing)
                    {
                        return FVector::DistSquared2D(Existing.Start, Point) < FMath::Square(1.4f * Settings.Radius);
                    }))
            {
                AddLane(Point, Yaw, 0);
            }
        }
        break;
    }
    case EBossPattern::Pillars:
    {
        // 开放两端并保留足以让玩家穿过的间隙，不封闭整圈或持久更改关卡。
        const FVector Right = FRotator(0, Yaw + 90, 0).Vector();
        for (int32 Index = 0; Index < Settings.Count; ++Index)
        {
            AddLane(Aim + Right * ((Index - .5f * (Settings.Count - 1)) * Settings.Distance), Yaw, 0);
        }
        break;
    }
    default:
        for (int32 Index = 0; Index < Settings.Count; ++Index)
        {
            const float Angle = Yaw + Index * 360.f / Settings.Count;
            FStoneGolemAttackTuning Path;
            Path.Length = Settings.Distance;
            Path.HeightTolerance = State.HeightTolerance;
            if (AbilityEnemySpecialActions::PlanCharge(Attack.SourceToken, Attack.Origin, Angle, Path) &&
                Path.Length > 2 * Settings.Radius)
            {
                AddLane(Attack.Origin, Angle, Path.Length);
            }
        }
        break;
    }
    return State.Lanes.Num() >= FMath::Min(2, Settings.Count);
}
