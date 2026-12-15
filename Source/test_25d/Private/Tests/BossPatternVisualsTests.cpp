// 自动化入口：构建真实组件 → 切换预警和释放阶段 → 迟到、位移与折返采样 → 清理。画面可读性另由实机验证。
#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Boss/BossPatternTypes.h"
#include "Boss/BossPatternVisuals.h"
#include "Components/BoxComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "ProceduralMeshComponent.h"
#include "UObject/Script.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBossPatternVisualsTest, "test_25d.BossPatterns.Presentation.RebuildAndRelease",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 以真实地板和红色材质验证每一条路径，避免只检查数组里的配置而漏掉组件的二次变换或泄漏。
bool FBossPatternVisualsTest::RunTest(const FString&)
{
    FEditorScriptExecutionGuard Guard;
    auto* World = UWorld::CreateWorld(EWorldType::Game, false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    auto* Room = World->SpawnActor<AActor>();
    auto* Floor = NewObject<UBoxComponent>(Room);
    Room->SetRootComponent(Floor);
    Floor->SetBoxExtent(FVector(2500, 2500, 10));
    Floor->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Floor->SetCollisionObjectType(ECC_WorldStatic);
    Floor->SetCollisionResponseToAllChannels(ECR_Block);
    Floor->RegisterComponent();
    Room->SetActorLocation(FVector(0, 0, -10));

    auto* Host = World->SpawnActor<AActor>();
    auto* Root = NewObject<USceneComponent>(Host);
    Host->SetRootComponent(Root);
    Root->RegisterComponent();
    Host->SetActorLocationAndRotation(FVector(300, 400, 50), FRotator(0, 60, 0));

    FBossPatternVisuals Visuals;
    FBossPatternState State;
    State.WarningMaterial = LoadObject<UMaterialInterface>(
        nullptr, TEXT("/Game/BluePrints/Characters/StoneGolem/M_SG_Warning.M_SG_Warning"));
    TestNotNull(TEXT("Ground warning material"), State.WarningMaterial.Get());
    State.Duration = 4;
    State.Kind = EBossPattern::Barrage;
    for (float Yaw : {0.f, 90.f})
    {
        auto& Lane = State.Lanes.AddDefaulted_GetRef();
        Lane.Start = FVector(100, 120, 0);
        Lane.Yaw = Yaw;
        Lane.Length = 900;
        Lane.Radius = 75;
    }

    Visuals.Build(*Host, State, false);
    TArray<UProceduralMeshComponent*> Meshes;
    Host->GetComponents(Meshes);
    TestEqual(TEXT("Each lane is warned"), Meshes.Num(), 2);
    for (auto* Mesh : Meshes)
    {
        const auto* Section = Mesh->GetProcMeshSection(0);
        TestTrue(TEXT("Projected surface and material"),
                 Section && !Section->ProcIndexBuffer.IsEmpty() && Mesh->GetMaterial(0) == State.WarningMaterial.Get());
        TestTrue(TEXT("World placement is independent of caster transform"),
                 Mesh->GetComponentLocation().Equals(FVector(100, 120, 2), .01));
    }

    Visuals.Build(*Host, State, true, 1.f);
    Host->GetComponents(Meshes);
    TestEqual(TEXT("Moving discs and bolts replace both corridors"), Meshes.Num(), 4);
    for (auto* Mesh : Meshes)
    {
        TestFalse(TEXT("Visuals cannot block pawns"), Mesh->IsCollisionEnabled());
        TestFalse(TEXT("Visuals cannot change navigation"), Mesh->CanEverAffectNavigation());
        TestTrue(TEXT("Late join samples the current point"),
                 State.Lanes.ContainsByPredicate(
                     [&](const FBossPatternLane& Lane)
                     {
                         return FVector::Dist2D(Mesh->GetComponentLocation(), Lane.Position(State, 1.f)) < .01;
                     }));
    }

    State.Lanes.SetNum(1);
    State.Kind = EBossPattern::SpinningAxe;
    Visuals.Build(*Host, State, true);
    Host->GetComponents(Meshes);
    TestEqual(TEXT("One axe and one disc"), Meshes.Num(), 2);
    Visuals.Move(State, 3.f);
    for (auto* Mesh : Meshes)
    {
        TestTrue(TEXT("Returning axe and disc remain aligned"),
                 FVector::Dist2D(Mesh->GetComponentLocation(), State.Lanes[0].Position(State, 3.f)) < .01);
        if (Mesh->GetNumSections() == 2)
        {
            TestTrue(TEXT("Spinning body"), Mesh->GetForwardVector().X < -.99);
        }
    }

    State.Kind = EBossPattern::Pillars;
    State.Height = 245.f;
    State.Lanes[0].Length = 0;
    Visuals.Build(*Host, State, true);
    Host->GetComponents(Meshes);
    TestEqual(TEXT("Pillar replaces axe and disc"), Meshes.Num(), 1);
    for (auto* Mesh : Meshes)
    {
        const auto Box = Mesh->Bounds.GetBox();
        TestTrue(TEXT("Stone spans the full wall from the floor"),
                 FMath::Abs(Box.Min.Z) < .01 && FMath::Abs(Box.Max.Z - State.Height) < .01);
        TestTrue(TEXT("Stone matches the warning radius"), FMath::Abs(Box.GetExtent().X - State.Lanes[0].Radius) < .01);
    }
    Visuals.Build(*Host, State, true, State.Duration);
    TestNull(TEXT("An expired update cannot show a pillar"), Host->FindComponentByClass<UProceduralMeshComponent>());
    Visuals.Build(*Host, State, false);
    TestNotNull(TEXT("Circular ground warning is rendered"), Host->FindComponentByClass<UProceduralMeshComponent>());
    Visuals.Reset();
    Visuals.Reset();
    TestNull(TEXT("Repeated cleanup leaves no component"), Host->FindComponentByClass<UProceduralMeshComponent>());
    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}
#endif
