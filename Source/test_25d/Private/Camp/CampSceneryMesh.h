// 调用链：CampSanctuaryScenery::Build → 圆厅、门拱和星盘配方 → 按材质合并截面 → 一次提交显示网格。
#pragma once

#include "CoreMinimal.h"
#include "ProceduralMeshComponent.h"

namespace CampSanctuaryScenery
{
    /** 极坐标使用度，和关卡中 X 向前、Y 向右的 Yaw 一致。 */
    inline FVector Polar(double Radius, double Degrees, double Height = 0)
    {
        const double Angle = FMath::DegreesToRadians(Degrees);
        return FVector(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, Height);
    }

    /** 以材质为批次保存本次建造的面片。所有点位于宿主局部空间，缓冲在提交后即可销毁。 */
    struct FStonework
    {
        TArray<FVector> Points;
        TArray<int32> Triangles;
        TArray<FVector> Normals;
        TArray<FVector2D> UV;
        TArray<FProcMeshTangent> Tangents;

        /** 一个面独享四个顶点，转角不共用法线。顶面和竖面按引擎正面绕序绘制。 */
        void Face(FVector A, FVector B, FVector C, FVector D, double Left = 0, double Right = 1)
        {
            const int32 First = Points.Num();
            const FVector Tangent = (B - A).GetSafeNormal();
            const FVector Normal = FVector::CrossProduct(Tangent, D - A).GetSafeNormal();
            Points.Append({A, B, C, D});
            Triangles.Append({First, First + 2, First + 1, First, First + 3, First + 2});
            UV.Append({{Left, 0.008}, {Right, 0.008}, {Right, .325}, {Left, .325}});
            for (int32 Index = 0; Index < 4; ++Index)
            {
                Normals.Add(Normal);
                Tangents.Emplace(Tangent, false);
            }
        }

        /** 将截面绕局部 Z 轴扫出一段弧，供楼板、倒角、拱券与星环共用。半径由外到内时顶面朝上。 */
        void Lathe(const FTransform& Frame, FVector2D From, FVector2D To, int32 Count = 64, double Start = 0,
                   double Span = 360, bool StoneUV = false)
        {
            const auto At = [&](FVector2D Section, double Angle)
            {
                return Frame.TransformPosition(Polar(Section.X, Angle, Section.Y));
            };
            for (int32 Index = 0; Index < Count; ++Index)
            {
                const double A = Start + Span * Index / Count;
                const double B = Start + Span * (Index + 1) / Count;
                // 石面使用 3 × 3 图集，每块轮换一列，避免将完整贴图拉伸到每个扇区。
                const double Offset = StoneUV ? (Index % 3) / 3. : 0.;
                Face(At(From, A), At(From, B), At(To, B), At(To, A), Offset + .008, Offset + .325);
            }
        }

        /** 生成带内外侧壁和背面的环。倾斜或旋转后从下方也能看到完整轮廓。 */
        void Hoop(const FTransform& Frame, double Radius, double Width, double Height, double Start = 0,
                  double Span = 360, int32 Count = 64)
        {
            const FVector2D A(Radius, -.5 * Height);
            const FVector2D B(Radius, .5 * Height);
            const FVector2D C(Radius - Width, .5 * Height);
            const FVector2D D(Radius - Width, -.5 * Height);
            Lathe(Frame, A, B, Count, Start, Span);
            Lathe(Frame, B, C, Count, Start, Span);
            Lathe(Frame, C, D, Count, Start, Span);
            Lathe(Frame, D, A, Count, Start, Span);
        }

        /** 平面嵌线用同一局部坐标生成，避免为每个刻度创建额外场景组件。 */
        void Inlay(double Radius, double Width, double Height, double Start = 0, double Span = 360, int32 Count = 96)
        {
            Lathe(FTransform::Identity, {Radius, Height}, {Radius - Width, Height}, Count, Start, Span);
        }

        /** 按钟面方向构造梭形星芒或地板箭头。 */
        void Needle(double Inner, double Outer, double HalfWidth, double Angle, double Height)
        {
            const FVector Shoulder = Polar(FMath::Lerp(Inner, Outer, .35), Angle, Height);
            const FVector Side = Polar(HalfWidth, Angle + 90);
            Face(Polar(Inner, Angle, Height), Shoulder - Side, Polar(Outer, Angle, Height), Shoulder + Side);
        }

        /** 每批仅上传一个无碰撞的网格段。玩家可行走性完全由稳定的简单形状控制。 */
        void Submit(UProceduralMeshComponent& Mesh, UMaterialInterface* Material) const
        {
            if (Points.IsEmpty() || !Material)
            {
                return;
            }
            const int32 Section = Mesh.GetNumSections();
            Mesh.CreateMeshSection_LinearColor(Section, Points, Triangles, Normals, UV, {}, Tangents, false);
            Mesh.SetMaterial(Section, Material);
        }
    };
} // namespace CampSanctuaryScenery
