// 调用链：检查点权威碰撞 → 核对角色档所有者 → 保存世界和角色 → 复制已到达状态并显示。

#include "CheckPoint/CheckPoint.h"

#include "Components/SphereComponent.h"
#include "Game/MyGameModeBase.h"
#include "GameFramework/Pawn.h"
#include "Interface/PlayerInterface.h"
#include "Kismet/GameplayStatics.h"
#include "Net/UnrealNetwork.h"

ACheckPoint::ACheckPoint(const FObjectInitializer& ObjectInitializer) : Super(ObjectInitializer)
{
    PrimaryActorTick.bCanEverTick = false;
    bReplicates = true;

    CheckpointMesh = CreateDefaultSubobject<UStaticMeshComponent>("CheckpointMesh");
    CheckpointMesh->SetupAttachment(GetRootComponent());
    CheckpointMesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    CheckpointMesh->SetCollisionResponseToAllChannels(ECR_Block);

    CheckpointMesh->SetCustomDepthStencilValue(CustomDepthStencilOverride);
    CheckpointMesh->MarkRenderStateDirty();

    Sphere = CreateDefaultSubobject<USphereComponent>("Sphere");
    Sphere->SetupAttachment(CheckpointMesh);
    Sphere->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Sphere->SetCollisionResponseToAllChannels(ECR_Ignore);
    Sphere->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);

    MoveToComponent = CreateDefaultSubobject<USceneComponent>("MoveToComponent");
    MoveToComponent->SetupAttachment(GetRootComponent());
}

void ACheckPoint::LoadActor_Implementation()
{
    if (bReached)
    {
        HandleGlowEffects();
    }
}

void ACheckPoint::OnSphereOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor,
                                  UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep,
                                  const FHitResult& SweepResult)
{
    if (bReached || GetNetMode() == NM_Client || !IsValid(OtherActor) || !OtherActor->Implements<UPlayerInterface>())
    {
        return;
    }
    auto* GameMode = Cast<AMyGameModeBase>(UGameplayStatics::GetGameMode(this));
    if (!GameMode || !GameMode->CanUseLocalCharacterSlot(Cast<APawn>(OtherActor)))
    {
        return;
    }
    bReached = true;
    UWorld* World = GetWorld();
    FString MapName = World->GetMapName();
    MapName.RemoveFromStart(World->StreamingLevelsPrefix);
    if (!GameMode->SaveWorldState(World, MapName, CastChecked<APawn>(OtherActor), PlayerStartTag))
    {
        // 只有成功提交的世界才包含激活标记；写盘失败保留再次碰触的机会。
        bReached = false;
        return;
    }
    HandleGlowEffects();
    ForceNetUpdate();
}

void ACheckPoint::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME(ACheckPoint, bReached);
}

void ACheckPoint::OnRep_Reached()
{
    if (bReached)
    {
        HandleGlowEffects();
    }
}

void ACheckPoint::BeginPlay()
{
    Super::BeginPlay();

    if (bBindOverlapCallback)
    {
        Sphere->OnComponentBeginOverlap.AddDynamic(this, &ACheckPoint::OnSphereOverlap);
    }
}

void ACheckPoint::SetMoveToLocation_Implementation(FVector& OutDestination)
{
    OutDestination = MoveToComponent->GetComponentLocation();
}

void ACheckPoint::HighLightActor_Implementation()
{
    if (!bReached)
    {
        CheckpointMesh->SetRenderCustomDepth(true);
    }
}

void ACheckPoint::UnHighLightActor_Implementation()
{
    CheckpointMesh->SetRenderCustomDepth(false);
}

void ACheckPoint::HandleGlowEffects()
{
    Sphere->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    UMaterialInstanceDynamic* DynamicMaterialInstace =
        UMaterialInstanceDynamic::Create(CheckpointMesh->GetMaterial(0), this);
    CheckpointMesh->SetMaterial(0, DynamicMaterialInstace);
    CheckpointReached(DynamicMaterialInstace);
}
