// 选档 → Travel → 营地 GameMode / 房间大厅登录 → SpawnHero → 本地角色控制与营地服务。
#include "Camp/CampSanctuary.h"

#include "Camp/CampSanctuaryScenery.h"
#include "Camera/CameraComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Game/MyGameInstance.h"
#include "Game/MyGameModeBase.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/SpringArmComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/PackageName.h"
#include "Online/RoomSubsystem.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "UI/Widget/RoomMenuWidget.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
    constexpr TCHAR SanctuaryMap[] = TEXT("/Game/levels/L_Sanctuary");

    struct FStation
    {
        FName Id;
        FVector At;
        double Range;
    };

    const FStation SanctuaryStations[] = {
        {TEXT("Departure"), FVector::ZeroVector, 220.}, {TEXT("Cartographer"), {365., -475., 0.}, 235.},
        {TEXT("Smith"), {570., 0., 0.}, 235.},          {TEXT("RuneTutor"), {365., 475., 0.}, 235.},
        {TEXT("Courier"), {-280., -500., 0.}, 235.},
    };
} // namespace

// 本地关卡和大厅各有一份场景锚点，布景不产生逐件网络复制。
ACampSanctuary::ACampSanctuary()
{
    SetRootComponent(CreateDefaultSubobject<USceneComponent>(TEXT("SanctuaryOrigin")));
    RootComponent->SetMobility(EComponentMobility::Static);
}

// 从原有选档、断线和结算入口复用选角身份。保留 LastError 以便旅行后报告联机失败。
bool ACampSanctuary::Travel(UMyGameInstance& Game)
{
    auto* Rooms = Game.GetSubsystem<URoomSubsystem>();
    if (!Rooms || !Rooms->HasSelection() || !Game.SelectedCharacterId.IsValid() ||
        Game.GetSelectedProfession() == EPlayerProfession::Unselected || !FPackageName::DoesPackageExist(SanctuaryMap))
    {
        return false;
    }
    Rooms->bReturnToMode = false;
    UGameplayStatics::OpenLevel(&Game, FName(SanctuaryMap), true);
    return true;
}

// 关卡保存了锚点。旧的 LAN 地图由服务器登录和本机控制器初始化时补建同样的场景。
void ACampSanctuary::EnsureScene(UWorld& World)
{
    for (TActorIterator<ACampSanctuary> It(&World); It; ++It)
    {
        It->Build();
        return;
    }
    // Character 的 BasedMovement 会引用脚下地板。两端以同一路径命名大厅环境，避免复制整套布景。
    FActorSpawnParameters Params;
    Params.Name = TEXT("RoomSanctuary");
    if (auto* Stage = World.SpawnActor<ACampSanctuary>(Params))
    {
        Stage->SetNetAddressable();
        Stage->Build();
    }
}

// 即使两名成员救回的居民不同，岗位占地也一致。空工位仍然可以调查线索。
void ACampSanctuary::Build()
{
    if (bBuilt)
    {
        return;
    }
    bBuilt = true;
    CampSanctuaryScenery::Build(*this);
    for (const auto& Spot : SanctuaryStations)
    {
        if (Spot.Id == TEXT("Departure"))
        {
            continue;
        }
        auto* Body = NewObject<UCapsuleComponent>(this);
        Body->SetupAttachment(RootComponent);
        Body->InitCapsuleSize(38, 84);
        Body->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
        Body->SetCollisionResponseToAllChannels(ECR_Ignore);
        Body->SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
        Body->SetGenerateOverlapEvents(false);
        Body->SetCanEverAffectNavigation(false);
        Body->SetRelativeLocation(Spot.At + FVector(0, 0, 84));
        Body->RegisterComponent();
    }
}

// 布景、HUD 和交互判定只引用这一套岗位坐标。
FVector ACampSanctuary::StationLocation(FName Name)
{
    for (const auto& Spot : SanctuaryStations)
    {
        if (Spot.Id == Name)
        {
            return Spot.At;
        }
    }
    return FVector::ZeroVector;
}

// 使用人物的实际位置，无法从移动前的缓存标签隔空打开窗口。
FName ACampSanctuary::NearestStation(const FVector& Location)
{
    FName Result;
    double Best = TNumericLimits<double>::Max();
    for (const auto& Spot : SanctuaryStations)
    {
        const double Distance = FVector::DistSquared2D(Location, Spot.At);
        if (Distance <= FMath::Square(Spot.Range) && Distance < Best)
        {
            Best = Distance;
            Result = Spot.Id;
        }
    }
    return Result;
}

// 使用与地牢相同的 GameMode CDO，避免复制职业蓝图、动画类和武器配置。
UClass* ACampSanctuary::ResolveHero(EPlayerProfession Profession)
{
    const TCHAR* Path = nullptr;
    if (Profession == EPlayerProfession::Mage)
    {
        Path = TEXT("/Game/RoguelikeGeneration/Gameplay/BP_DungeonRunGameMode.BP_DungeonRunGameMode_C");
    }
    else if (Profession == EPlayerProfession::Stander)
    {
        Path = TEXT("/Game/BluePrints/Characters/Stander/BP_StanderGameMode.BP_StanderGameMode_C");
    }
    const UClass* Mode = Path ? LoadClass<AMyGameModeBase>(nullptr, Path) : nullptr;
    UClass* Hero = Mode ? Mode->GetDefaultObject<AMyGameModeBase>()->DefaultPawnClass.Get() : nullptr;
    return Hero && Hero->IsChildOf(ADungeonPlayerCharacter::StaticClass()) ? Hero : nullptr;
}

// 出生点错开，后加入成员由引擎按现有角色碰撞微调。仅服务器可接管或创建 Pawn。
bool ACampSanctuary::SpawnHero(APlayerController& Player)
{
    const auto* State = Player.GetPlayerState<AMyPlayerState>();
    UWorld* World = Player.GetWorld();
    if (!World || !Player.HasAuthority() || !State)
    {
        return false;
    }
    auto* Class = ResolveHero(State->Profession);
    if (!Class || Player.GetPawn())
    {
        return Class && Player.GetPawn() && Player.GetPawn()->IsA(Class);
    }
    EnsureScene(*World);
    FActorSpawnParameters Params;
    Params.Owner = &Player;
    Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
    // 独立地图以关卡里的出生点为准。房间使用固定的两处入口，避免抢占同一位置。
    FVector Start(-460., Player.IsLocalController() ? 0. : 155., 115.);
    FRotator Facing = FRotator::ZeroRotator;
    if (Player.IsA<ACampSanctuaryController>())
    {
        TActorIterator<APlayerStart> Arrival(World);
        if (Arrival)
        {
            Start = Arrival->GetActorLocation();
            Facing = Arrival->GetActorRotation();
        }
    }
    auto* Pawn = World->SpawnActor<ADungeonPlayerCharacter>(Class, Start, Facing, Params);
    if (!Pawn)
    {
        return false;
    }
    Player.Possess(Pawn);
    if (Player.GetPawn() != Pawn)
    {
        Pawn->Destroy();
        return false;
    }
    ConfigureHero(*Pawn);
    return true;
}

// 服务器和自治代理采用相同移动速度，保留原职业的动画蓝图与 CharacterMovement 网络预测。
void ACampSanctuary::ConfigureHero(APawn& Pawn)
{
    if (auto* Move = Pawn.FindComponentByClass<UCharacterMovementComponent>())
    {
        Move->MaxWalkSpeed = 360;
        Move->bOrientRotationToMovement = true;
        Move->RotationRate.Yaw = 720;
    }
    if (auto* Arm = Pawn.FindComponentByClass<USpringArmComponent>())
    {
        Arm->SetUsingAbsoluteRotation(true);
        Arm->SetWorldRotation(FRotator(-53, 0, 0));
        Arm->TargetArmLength = 1780;
        Arm->bDoCollisionTest = false;
        Arm->bUsePawnControlRotation = false;
        Arm->SocketOffset = FVector::ZeroVector;
    }
    if (auto* Camera = Pawn.FindComponentByClass<UCameraComponent>())
    {
        Camera->SetFieldOfView(62);
        Camera->bOverrideAspectRatioAxisConstraint = true;
        Camera->AspectRatioAxisConstraint = EAspectRatioAxisConstraint::AspectRatio_MaintainYFOV;
        Camera->SetRelativeRotation(FRotator::ZeroRotator);
    }
    FrameHero(Pawn);
}

// 使用原角色相机，在人物与星盘之间取景。避免接近居民后人物被推到屏幕边缘。
void ACampSanctuary::FrameHero(APawn& Pawn)
{
    if (auto* Arm = Pawn.FindComponentByClass<USpringArmComponent>())
    {
        const auto Position = Pawn.GetActorLocation();
        // 入场时尽量看全四个工位。在外圈限制偏移，保证近端的玩家脚下仍在提示栏上方。
        Arm->TargetOffset =
            FVector(FMath::Clamp(-Position.X * .82, -445., 392.), FMath::Clamp(-Position.Y * .65, -520., 520.), -33);
    }
}

// 安全区不加载战斗 HUD，不挂载地牢导演，不订阅自动背包持久化。
ACampSanctuaryGameMode::ACampSanctuaryGameMode()
{
    PlayerControllerClass = ACampSanctuaryController::StaticClass();
    PlayerStateClass = AMyPlayerState::StaticClass();
    static ConstructorHelpers::FClassFinder<AMyPlayerState> PlayerStateBP(
        TEXT("/Game/BluePrints/Player/BP_MyPlayerState"));
    if (PlayerStateBP.Succeeded())
    {
        PlayerStateClass = PlayerStateBP.Class;
    }
    DefaultPawnClass = nullptr;
}

// 存档身份未就绪或角色配置缺失时返回选档。直接 PIE 打开地图也不会替玩家新建或覆盖存档。
void ACampSanctuaryGameMode::HandleStartingNewPlayer_Implementation(APlayerController* Player)
{
    auto* Game = GetGameInstance<UMyGameInstance>();
    auto* State = Player ? Player->GetPlayerState<AMyPlayerState>() : nullptr;
    if (Game && State && Game->SelectedCharacterId.IsValid() && Player->IsLocalController())
    {
        State->Profession = Game->GetSelectedProfession();
        if (ACampSanctuary::SpawnHero(*Player))
        {
            return;
        }
    }
    if (Game)
    {
        Game->GetSubsystem<URoomSubsystem>()->bReturnToMode = false;
        UGameplayStatics::OpenLevel(Game, TEXT("/Game/levels/LoadMenu"), true);
    }
}

// 默认直接步行。离线档案异常或入房失败时优先呈现菜单中的原错误弹窗。
void ACampSanctuaryController::BeginPlay()
{
    Super::BeginPlay();
    if (!IsLocalController())
    {
        return;
    }
    Menu = CreateWidget<URoomMenuWidget>(this, URoomMenuWidget::StaticClass());
    Menu->AddToViewport(50);
    bShowMouseCursor = true;
    SetInputMode(FInputModeUIOnly().SetWidgetToFocus(Menu->TakeWidget()));
    Menu->ShowModeSelection();
    const auto* Rooms = GetGameInstance()->GetSubsystem<URoomSubsystem>();
    if (!Rooms || !Rooms->LastError.IsEmpty() || !Rooms->HasSelection())
    {
        return;
    }
#if !UE_BUILD_SHIPPING
    // 旧的菜单专项测试从整备菜单开始，仍加载同一关卡和真实角色。
    if (FParse::Param(FCommandLine::Get(), TEXT("RoomProbeCampMenu")))
    {
        return;
    }
#endif
    Menu->OpenCampWalk();
}

// 随本世界移除菜单和键盘焦点，不能把上一场景的输入发送到远征角色。
void ACampSanctuaryController::EndPlay(const EEndPlayReason::Type Reason)
{
    if (Menu)
    {
        Menu->RemoveFromParent();
        Menu = nullptr;
    }
    Super::EndPlay(Reason);
}
