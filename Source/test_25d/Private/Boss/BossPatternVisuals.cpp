// 调用链：关底范围 Actor 发布或复制阶段 → 本地构造地面预警与实体 → 按 Lane.Position 更新 → Reset。
#include "Boss/BossPatternVisuals.h"
#include "Boss/BossPatternTypes.h"
#include "GameFramework/Actor.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "ProceduralMeshComponent.h"

namespace BossPatternVisuals
{
    // 轨迹使用锁定时的世界坐标。后续转身、冲锋或补发状态都不应将网格再次变换到怪物的局部空间。
    static UProceduralMeshComponent* MakeMesh(AActor& Host)
    {
        auto* Mesh = NewObject<UProceduralMeshComponent>(&Host, NAME_None, RF_Transient);
        Mesh->SetupAttachment(Host.GetRootComponent());
        Mesh->SetAbsolute(true, true, true);
        Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Mesh->SetGenerateOverlapEvents(false);
        Mesh->SetCanEverAffectNavigation(false);
        Mesh->SetCastShadow(false);
        return Mesh;
    }

    // 预警沿用现有怪物的贴地、视线和三角形裁剪规则。脚下移动圈只在释放后生成一次，避免逐帧重建整条走廊。
    static UProceduralMeshComponent* MakeMarker(AActor& Host, const FBossPatternState& State,
                                                const FBossPatternLane& Lane, bool bMoving)
    {
        TArray<FVector> Points;
        TArray<int32> Indices;
        if (bMoving)
        {
            constexpr int32 Sides = 48;
            Points.Add(FVector::ZeroVector);
            for (int32 Index = 0; Index < Sides; ++Index)
            {
                Points.Add(FRotator(0, 360.f * Index / Sides, 0).Vector() * Lane.Radius);
                Indices.Append({0, Index + 1, (Index + 1) % Sides + 1});
            }
        }
        else
        {
            StoneGolemGeometry::BuildSurface(Host.GetWorld(), Host.GetOwner(), Lane.Shape(State), Lane.Start, Lane.Yaw,
                                             Points, Indices);
            if (Indices.IsEmpty())
            {
                return nullptr;
            }
            for (FVector& Point : Points)
            {
                Point -= Lane.Start;
            }
        }
        TArray<FLinearColor> Colors;
        Colors.Init(FLinearColor::Red, Points.Num());
        auto* Marker = MakeMesh(Host);
        Marker->CreateMeshSection_LinearColor(0, Points, Indices, {}, {}, Colors, {}, false);
        Marker->SetMaterial(0, State.WarningMaterial);
        Marker->SetWorldLocation(Lane.Start + FVector(0, 0, 2));
        Marker->RegisterComponent();
        return Marker;
    }

    // 以局部 X 为轴连接两圈椭圆截面。坐标依次为轴向位置、两个半径，均以危险区半径为单位。
    // 将面法线分开保存，使远景镜头下的晶体、双刃和岩柱在转动时仍有清晰棱线。
    struct FFacetMesh
    {
        TArray<FVector> Points;
        TArray<FVector> Normals;
        TArray<int32> Indices;

        // 半径为零的端面生成尖端或封盖。侧面按 UE 正面绕序排列，不依赖材质双面显示。
        void Band(const FVector& From, const FVector& To, const FTransform& Frame, int32 Sides)
        {
            const auto Point = [&](const FVector& Profile, int32 Index)
            {
                const double Angle = 2.0 * UE_DOUBLE_PI * Index / Sides;
                return Frame.TransformPosition(
                    FVector(Profile.X, Profile.Y * FMath::Cos(Angle), Profile.Z * FMath::Sin(Angle)));
            };
            for (int32 I = 0; I < Sides; ++I)
            {
                const FVector A = Point(From, I);
                const FVector B = Point(From, I + 1);
                const FVector C = Point(To, I + 1);
                const FVector D = Point(To, I);
                const FVector Normal = FVector::CrossProduct(C - A, D - B).GetSafeNormal();
                const int32 Base = Points.Num();
                Points.Append({A, B, C, D});
                Normals.Append({Normal, Normal, Normal, Normal});
                if (From.Y > 0)
                {
                    Indices.Append({Base, Base + 2, Base + 1});
                }
                if (To.Y > 0)
                {
                    Indices.Append({Base, Base + 3, Base + 2});
                }
            }
        }

        // 每个配色只提交一个网格段，所有通道共享外观材质，碰撞始终由场地 Actor 单独管理。
        void Apply(UProceduralMeshComponent& Mesh, int32 Index, UMaterialInterface* Material) const
        {
            Mesh.CreateMeshSection_LinearColor(Index, Points, Indices, Normals, {}, {}, {}, false);
            Mesh.SetMaterial(Index, Material);
        }
    };

    // 仅在本机按形状生成几何，保持身长和旋转包络位于同一危险圈内，无需复制或同步载入模型。
    static void MakeBody(UProceduralMeshComponent& Mesh, EBossPattern Kind, UMaterialInterface* Main,
                         UMaterialInterface* Edge)
    {
        FFacetMesh Core;
        FFacetMesh Trim;
        if (Kind == EBossPattern::Pillars)
        {
            // 石柱以底部为局部原点。两处窄金色箍环也标出柱顶和柱脚，方便识别实际阻挡边界。
            const FTransform Up(FQuat::FindBetweenNormals(FVector::ForwardVector, FVector::UpVector));
            Trim.Band({0, 1, 1}, {.08, 1, 1}, Up, 20);
            Core.Band({.08, 1, 1}, {.89, .96, .96}, Up, 20);
            Trim.Band({.89, .96, .96}, {.94, .96, .96}, Up, 20);
            Core.Band({.94, .96, .96}, {1, .78, .78}, Up, 20);
            Core.Band({1, .78, .78}, {1, 0, 0}, Up, 20);
        }
        else if (Kind == EBossPattern::SpinningAxe)
        {
            Core.Band({-.91, .06, .06}, {.72, .06, .06}, FTransform::Identity, 8);
            Trim.Band({-.98, 0, 0}, {-.88, .1, .1}, FTransform::Identity, 8);
            Trim.Band({-.88, .1, .1}, {-.81, .06, .06}, FTransform::Identity, 8);
            Trim.Band({.32, .115, .115}, {.71, .115, .115}, FTransform::Identity, 8);
            Trim.Band({.71, .115, .115}, {.89, 0, 0}, FTransform::Identity, 8);
            for (float Sign : {-1.f, 1.f})
            {
                const FTransform Wing(FRotator(0, 90 * Sign, 0), FVector(.45, 0, 0));
                Core.Band({0, .13, .105}, {.43, .32, .065}, Wing, 12);
                Trim.Band({.43, .32, .065}, {.52, .375, .012}, Wing, 12);
                Trim.Band({.52, .375, .012}, {.63, 0, 0}, Wing, 12);
            }
        }
        else
        {
            // 尖端始终朝向发射方向，后半部沿前进轴旋转。
            Core.Band({-.93, 0, 0}, {.14, .52, .52}, FTransform::Identity, 6);
            Trim.Band({.14, .52, .52}, {.93, 0, 0}, FTransform::Identity, 6);
        }
        Core.Apply(Mesh, 0, Main);
        Trim.Apply(Mesh, 1, Edge);
    }

    // BasicShapeMaterial 已由项目中的基础网格引用。实例挂在本次场地 Actor 上，清场后随网格回收。
    static UMaterialInterface* Paint(AActor& Host, UMaterialInterface* Base, const FLinearColor& Color)
    {
        if (!Base)
        {
            return UMaterial::GetDefaultMaterial(MD_Surface);
        }
        auto* PaintInstance = UMaterialInstanceDynamic::Create(Base, &Host);
        PaintInstance->SetVectorParameterValue(TEXT("Color"), Color);
        return PaintInstance;
    }
} // namespace BossPatternVisuals

// 切换到释放阶段时销毁整段预警。战吼、延迟爆发、冲锋和新星的命中表现由原怪物负责。
void FBossPatternVisuals::Build(AActor& Host, const FBossPatternState& State, bool bActive, float Seconds)
{
    using namespace BossPatternVisuals;
    Reset();
    const bool bPillar = State.Kind == EBossPattern::Pillars;
    const bool bMoving = State.Kind == EBossPattern::Barrage || State.Kind == EBossPattern::SpinningAxe;
    if (Host.GetNetMode() == NM_DedicatedServer || State.Lanes.IsEmpty() ||
        (bActive && ((!bPillar && !bMoving) || Seconds >= State.Duration)))
    {
        return;
    }

    Views.SetNum(State.Lanes.Num());
    if (!bActive)
    {
        for (int32 I = 0; I < Views.Num(); ++I)
        {
            Views[I].Marker = MakeMarker(Host, State, State.Lanes[I], false);
        }
        return;
    }

    auto* Base =
        LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
    const auto CoreColor =
        State.Kind == EBossPattern::Barrage ? FLinearColor(1.f, .04f, .012f) : FLinearColor(.19f, .22f, .28f);
    auto* Main = Paint(Host, Base, CoreColor);
    auto* Edge = Paint(Host, Base, FLinearColor(1.f, .6f, .11f));
    for (int32 I = 0; I < Views.Num(); ++I)
    {
        const FBossPatternLane& Lane = State.Lanes[I];
        auto* Body = MakeMesh(Host);
        MakeBody(*Body, State.Kind, Main, Edge);
        Body->SetWorldScale3D(FVector(Lane.Radius, Lane.Radius, bPillar ? State.Height : Lane.Radius));
        Body->SetWorldLocation(Lane.Start);
        Body->RegisterComponent();
        Views[I].Body = Body;
        if (bMoving)
        {
            Views[I].Marker = MakeMarker(Host, State, Lane, true);
        }
    }
    Move(State, Seconds);
}

// 每帧只根据服务器时钟采样一次位置。地面检测只用于修正本机显示高度，不参与命中判定。
void FBossPatternVisuals::Move(const FBossPatternState& State, float Seconds)
{
    const bool bAxe = State.Kind == EBossPattern::SpinningAxe;
    if ((!bAxe && State.Kind != EBossPattern::Barrage) || State.Lanes.Num() != Views.Num())
    {
        return;
    }
    for (int32 I = 0; I < Views.Num(); ++I)
    {
        auto* Body = Views[I].Body.Get();
        auto* Marker = Views[I].Marker.Get();
        if (!Body || !Marker)
        {
            continue;
        }
        const FBossPatternLane& Lane = State.Lanes[I];
        const FVector Position = Lane.Position(State, Seconds);
        FVector Floor = Position;
        StoneGolemGeometry::Project(Body->GetWorld(), Body->GetOwner(), Position, State.HeightTolerance, Floor);
        Marker->SetWorldLocation(Floor + FVector(0, 0, 2));
        const FRotator Rotation =
            bAxe ? FRotator(0, Lane.Yaw + 540.f * Seconds, 0) : FRotator(0, Lane.Yaw, 360.f * Seconds);
        Body->SetWorldLocationAndRotation(Floor + FVector(0, 0, 65), Rotation);
    }
}

// 生命周期结束时不依赖 Actor 稍后的 GC。清空弱引用允许同一帧重复收到清理通知。
void FBossPatternVisuals::Reset()
{
    for (const FLaneView& View : Views)
    {
        if (auto* Marker = View.Marker.Get())
        {
            Marker->DestroyComponent();
        }
        if (auto* Body = View.Body.Get())
        {
            Body->DestroyComponent();
        }
    }
    Views.Reset();
}
