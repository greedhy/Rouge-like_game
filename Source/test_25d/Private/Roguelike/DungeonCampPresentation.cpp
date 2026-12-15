// 所属控制器的任务视图 → 本机休整房居民模型。服务器同步任务阶段，客户端复用单个展示组件。
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunController.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"

void ADungeonRunDirector::UpdateResidentVisual()
{
    if (GetNetMode() == NM_DedicatedServer)
    {
        return;
    }
    const auto* PC = Cast<ADungeonRunController>(GetWorld()->GetFirstPlayerController());
    const APawn* Pawn = PC ? PC->GetPawn() : nullptr;
    const int32 RoomIndex = Pawn ? GetRoomIndex(Pawn->GetActorLocation()) : INDEX_NONE;
    const auto Stage = PC ? PC->RunView.CampQuest : ECampQuestStage::None;
    USkeletalMesh* Desired = nullptr;
    if (PC && PC->RunView.RunId == RunId && Rooms.IsValidIndex(RoomIndex) &&
        Rooms[RoomIndex].Role == EDungeonRoomRole::Rest && PC->RunView.CurrentRoom == Rooms[RoomIndex].RoomId &&
        Phase == EDungeonRunPhase::Exploring && Stage != ECampQuestStage::None)
    {
        Desired = Stage == ECampQuestStage::FindKey || Stage == ECampQuestStage::UnlockSmith
                      ? SmithMesh.Get() : TutorMesh.Get();
    }
    if (!Desired)
    {
        if (ResidentVisual && ResidentVisual->IsVisible())
        {
            ResidentVisual->SetVisibility(false);
            ResidentVisual->SetComponentTickEnabled(false);
        }
        return;
    }
    if (!ResidentVisual)
    {
        ResidentVisual = NewObject<USkeletalMeshComponent>(this);
        ResidentVisual->SetupAttachment(RootComponent);
        ResidentVisual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        ResidentVisual->SetCanEverAffectNavigation(false);
        ResidentVisual->RegisterComponent();
    }
    if (ResidentVisual->GetSkeletalMeshAsset() != Desired)
    {
        ResidentVisual->SetSkeletalMesh(Desired);
        if (ResidentIdle)
        {
            ResidentVisual->PlayAnimation(ResidentIdle, true);
        }
    }
    const FVector Position = GetRoomCenter(RoomIndex) + FVector(95, 0, 0);
    if (!ResidentVisual->GetComponentLocation().Equals(Position, 1.0))
    {
        ResidentVisual->SetWorldLocation(Position);
    }
    if (!ResidentVisual->IsVisible())
    {
        ResidentVisual->SetVisibility(true);
        ResidentVisual->SetComponentTickEnabled(true);
    }
}
