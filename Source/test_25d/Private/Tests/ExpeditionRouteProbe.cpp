// 测试路径：房主计算导航路径 → 两端注入正常移动动作 → 现有 ASC 铺设地表 → 拾取 RPC → 撤离存档读回。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionRouteProbe.h"

#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/Unified/WorkshopWaterShallowsAbility.h"
#include "Backpack/BackpackPersistence.h"
#include "Backpack/WorldPickupComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Engine/LocalPlayer.h"
#include "EngineUtils.h"
#include "EnhancedInputSubsystems.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/MyGameInstance.h"
#include "InputAction.h"
#include "MyGameplayTags.h"
#include "NavigationPath.h"
#include "NavigationSystem.h"
#include "Player/MyPlayerState.h"
#include "PureMass/PureMassSubsystem.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Terrain/TerrainSurface.h"

namespace
{
    // 逐帧走导航航点。持有弱引用，角色切换、超时或到达后停止注入输入。
    struct FRouteWalk
    {
        TWeakObjectPtr<APlayerController> Controller;
        TWeakObjectPtr<APawn> Pawn;
        TWeakObjectPtr<UInputAction> Action;
        TArray<FVector> Points;
        FVector PreviousLocation;
        int32 NextPoint = 0;
        double StopAt = 0.0;
        double Distance = 0.0;
        FString State = TEXT("moving");

        bool Tick()
        {
            const auto* Player = Controller.Get();
            const auto* Avatar = Pawn.Get();
            auto* Input = Player
                ? ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(Player->GetLocalPlayer()) : nullptr;
            if (!Input || !Avatar || Player->GetPawn<APawn>() != Avatar || !Action.IsValid() ||
                FPlatformTime::Seconds() > StopAt)
            {
                State = TEXT("interrupted");
                return false;
            }
            const FVector Position = Avatar->GetActorLocation();
            Distance += FVector::Dist2D(Position, PreviousLocation);
            PreviousLocation = Position;
            while (Points.IsValidIndex(NextPoint) &&
                   FVector::DistSquared2D(Position, Points[NextPoint]) <= FMath::Square(37.0))
            {
                ++NextPoint;
            }
            if (!Points.IsValidIndex(NextPoint))
            {
                State = TEXT("arrived");
                return false;
            }
            const FVector Offset = Points[NextPoint] - Position;
            const auto Direction = Offset.GetSafeNormal2D();
            const FRotationMatrix View(FRotator(0.f, Player->GetControlRotation().Yaw, 0.f));
            const FVector2D Axes(FVector::DotProduct(Direction, View.GetUnitAxis(EAxis::Y)),
                                 FVector::DotProduct(Direction, View.GetUnitAxis(EAxis::X)));
            const double Scale = FMath::Clamp(Offset.Size2D() / 140.0, .35, 1.0);
            Input->InjectInputForAction(Action.Get(), FInputActionValue(Axes * Scale), {}, {});
            return true;
        }
    };

    TSharedPtr<FRouteWalk> ActiveWalk;

    // 房主从正式导航网格读取各成员的路径。两端随后分别经自己的移动组件行走。
    bool Plan(APlayerController& Host, const FString& Value, FJsonObject& Result, FString& Error)
    {
        auto* World = Host.GetWorld();
        const auto* Director = ADungeonRunDirector::Find(World);
        if (!Director || !Host.IsLocalController() || Host.GetNetMode() != NM_ListenServer)
        {
            Error = TEXT("Route planning requires the isolated expedition's listen server");
            return false;
        }
        FVector Goal;
        const bool bExplicitPoint = Goal.InitFromString(Value) && !Goal.ContainsNaN();
        if (!bExplicitPoint)
        {
            const FName RoomName(*Value);
            const int32 Index = Director->Rooms.IndexOfByPredicate([RoomName](const FDungeonRoomProgress& Room)
            {
                return Room.RoomId == RoomName;
            });
            if (Index == INDEX_NONE)
            {
                Error = TEXT("Expected a generated room ID or world point");
                return false;
            }
            Goal = Director->GetRoomCenter(Index);
        }
        for (auto It = World->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Member = It->Get();
            auto* Avatar = Member ? Member->GetPawn<APawn>() : nullptr;
            const auto* State = Member ? Member->GetPlayerState<AMyPlayerState>() : nullptr;
            if (!Avatar || !State)
            {
                Error = TEXT("Both members need a live avatar for the route fixture");
                return false;
            }
            const FVector Target = bExplicitPoint ? Goal : Goal + FVector(Member == &Host ? -120.f : 120.f, 0.f, 0.f);
            if (FVector::DistSquared2D(Avatar->GetActorLocation(), Target) <= FMath::Square(37.0))
            {
                Result.SetStringField(State->GetPlayerName(), Target.ToString());
                continue;
            }
            const auto* Path = UNavigationSystemV1::FindPathToLocationSynchronously(World, Avatar->GetActorLocation(),
                                                                                   Target, Avatar);
            if (!Path || !Path->IsValid() || Path->IsPartial())
            {
                Error = FString::Printf(TEXT("No complete navigation path for %s to %s"),
                                        *State->GetPlayerName(), *Target.ToString());
                return false;
            }
            TArray<FString> Waypoints;
            for (const FVector& Point : Path->PathPoints)
            {
                Waypoints.Add(Point.ToString());
            }
            Result.SetStringField(State->GetPlayerName(), FString::Join(Waypoints, TEXT("|")));
        }
        return true;
    }

    // 使用玩家蓝图已经绑定的 IA_Move，保留输入封锁、碰撞、客户端预测与位置复制。
    bool Walk(APlayerController& Local, const FString& Value, FString& Error)
    {
        auto* Avatar = Local.GetPawn<APawn>();
        auto* Action = LoadObject<UInputAction>(nullptr, TEXT("/Game/BluePrints/Input/InputActions/IA_Move.IA_Move"));
        if (!Local.IsLocalController() || !Avatar || !Action || !ADungeonRunDirector::Find(Local.GetWorld()))
        {
            Error = TEXT("Walking requires a local dungeon character and the shared move action");
            return false;
        }
        auto Request = MakeShared<FRouteWalk>();
        TArray<FString> Paths;
        Value.ParseIntoArray(Paths, TEXT("|"), true);
        if (Paths.IsEmpty() || Paths.Num() > 64)
        {
            Error = TEXT("The navigation path must contain between one and 64 points");
            return false;
        }
        for (const FString& Text : Paths)
        {
            FVector Target;
            if (!Target.InitFromString(Text) || Target.ContainsNaN())
            {
                Error = TEXT("The route contains an invalid way point");
                return false;
            }
            Request->Points.Add(Target);
        }
        Request->Controller = &Local;
        Request->Pawn = Avatar;
        Request->Action = Action;
        Request->PreviousLocation = Avatar->GetActorLocation();
        Request->StopAt = FPlatformTime::Seconds() + 17.0;
        ActiveWalk = Request;
        FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Weak = TWeakPtr<FRouteWalk>(Request)](float)
        {
            const auto Current = Weak.Pin();
            return Current && Current->Tick();
        }));
        return true;
    }

    UMyAbilitySystemComponent* FindAbilitySystem(const APlayerController& Player)
    {
        const auto* State = Player.GetPlayerState<AMyPlayerState>();
        return State ? Cast<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent()) : nullptr;
    }

    // 隔离试验解锁正式技能。通过现有换槽事务使用数字槽 4，保留用于对照的左键攻击。
    bool GrantWater(APlayerController& Local, FString& Error)
    {
        auto* ASC = FindAbilitySystem(Local);
        if (!ASC || !Local.IsLocalController() || Local.GetNetMode() != NM_ListenServer ||
            !ADungeonRunDirector::Find(Local.GetWorld()))
        {
            Error = TEXT("The fixture needs a fresh authority Mage in a LAN expedition");
            return false;
        }
        const auto& Tags = FMyGameplayTags::Get();
        auto* Existing = ASC->FindAbilitySpecFromClass(UWorkshopWaterShallows::StaticClass());
        if (!Existing)
        {
            const auto Handle = ASC->GiveAbility(FGameplayAbilitySpec(UWorkshopWaterShallows::StaticClass(), 1));
            Existing = ASC->FindAbilitySpecFromHandle(Handle);
        }
        if (!Existing)
        {
            Error = TEXT("The fixture could not resolve the water spell's ability spec");
            return false;
        }
        const FGameplayTag Identity = ASC->GetAbilityTagFromSpec(*Existing);
        auto& SpecTags = Existing->GetDynamicSpecSourceTags();
        SpecTags.RemoveTag(ASC->GetStatusFromSpec(*Existing));
        SpecTags.AddTag(Tags.Abilities_Status_Unlocked);
        ASC->ServerEquipAbility(Identity, Tags.InputTag_4);
        const auto* Equipped = ASC->GetSpecWithSlot(Tags.InputTag_4);
        if (Equipped && ASC->GetAbilityTagFromSpec(*Equipped) == Identity)
        {
            return true;
        }
        Error = TEXT("The official equip transaction did not place the water spell into slot four");
        return false;
    }

    // 从现存 Mass 实体里选择近处敌人，之后由正式的鼠标目标任务和服务器负责复核。
    bool CastWater(APlayerController& Local, FString& Error)
    {
        auto* ASC = FindAbilitySystem(Local);
        auto* Spec = ASC ? ASC->FindAbilitySpecFromClass(UWorkshopWaterShallows::StaticClass()) : nullptr;
        const auto* Avatar = Local.GetPawn<APawn>();
        const auto* Director = ADungeonRunDirector::Find(Local.GetWorld());
        const auto* Mass = Local.GetWorld()->GetSubsystem<UPureMassSubsystem>();
        if (!Local.IsLocalController() || !Spec || !Avatar || !Director || !Mass)
        {
            Error = TEXT("The host's water spell is not available in an active dungeon");
            return false;
        }
        const auto Slot = ASC->GetInputTagFromSpec(*Spec);
        const FVector Origin = Avatar->GetActorLocation();
        // 仍要求找到可投影的目标后才发送输入。显式初始化，避免优化构建无法跟踪距离哨兵时误报 C4701。
        FVector2D Aim = FVector2D::ZeroVector;
        double BestDistance = FMath::Square(850.0);
        for (const auto& Enemy : Mass->GetSnapshots())
        {
            const double Distance = FVector::DistSquared2D(Origin, Enemy.Location);
            FVector2D Screen;
            if (Distance < BestDistance && Director->GetRoomIndex(Enemy.Location) == Director->ActiveRoom &&
                Local.ProjectWorldLocationToScreen(Enemy.Location, Screen))
            {
                BestDistance = Distance;
                Aim = Screen;
            }
        }
        if (!Slot.IsValid() || BestDistance == FMath::Square(850.0))
        {
            Error = TEXT("No hostile Mass target within the local water spell's aiming range");
            return false;
        }
        Local.SetMouseLocation(FMath::RoundToInt(Aim.X), FMath::RoundToInt(Aim.Y));
        ASC->AbilityInputTagPressed(Slot);
        ASC->AbilityInputTagHeld(Slot);
        ASC->AbilityInputTagReleased(Slot);
        return true;
    }

    // 统一地面、背包和冷启动观察的装备实例字段，以便逐件比对。
    TSharedRef<FJsonObject> ItemRow(const FPrimaryAssetId& Definition, const FGuid& Instance,
                                   const FEquipmentRollData& Roll, int32 Quantity)
    {
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("definition"), Definition.ToString());
        Row->SetStringField(TEXT("instance"), Instance.ToString());
        Row->SetNumberField(TEXT("quantity"), Quantity);
        Row->SetNumberField(TEXT("roll_seed"), Roll.RandomSeed);
        Row->SetNumberField(TEXT("item_level"), Roll.ItemLevel);
        Row->SetStringField(TEXT("rarity"), Roll.RarityId.ToString());
        return Row;
    }

    // 正式背包快照仅用于读回，隔离脚本不会替背包写入装备。
    void WriteBag(FJsonObject& Result, const FBackpackSnapshot& Snapshot)
    {
        TArray<TSharedPtr<FJsonValue>> Bag;
        for (const auto& Slot : Snapshot.Slots)
        {
            if (!Slot.IsEmpty() && Slot.ItemInstanceId.IsValid())
            {
                Bag.Add(MakeShared<FJsonValueObject>(ItemRow(Slot.ItemDefinitionId, Slot.ItemInstanceId,
                                                            Slot.RollData, Slot.Quantity)));
            }
        }
        Result.SetArrayField(TEXT("bag"), MoveTemp(Bag));
    }

    // 房主报告正式潮湿状态，客人独立观察复制地表和装备，无需读取权威子系统状态。
    bool Read(APlayerController& Local, FJsonObject& Result, FString& Error)
    {
        const auto* Avatar = Local.GetPawn<APawn>();
        const auto* State = Local.GetPlayerState<AMyPlayerState>();
        auto* World = Local.GetWorld();
        if (!Avatar || !State || !ADungeonRunDirector::Find(World))
        {
            Error = TEXT("A playing expedition character is required for route observations");
            return false;
        }
        const bool bWalk = ActiveWalk && ActiveWalk->Pawn.Get() == Avatar;
        Result.SetStringField(TEXT("walk"), bWalk ? ActiveWalk->State : TEXT("idle"));
        Result.SetNumberField(TEXT("walk_distance"), bWalk ? ActiveWalk->Distance : 0.0);
        Result.SetNumberField(TEXT("next_waypoint"), bWalk ? ActiveWalk->NextPoint : INDEX_NONE);
        auto PartyPositions = MakeShared<FJsonObject>();
        for (auto It = World->GetPlayerControllerIterator(); It; ++It)
        {
            const auto* Member = It->Get();
            const auto* Pawn = Member ? Member->GetPawn<APawn>() : nullptr;
            const auto* Player = Member ? Member->PlayerState.Get() : nullptr;
            if (Pawn && Player)
            {
                PartyPositions->SetStringField(Player->GetPlayerName(), Pawn->GetActorLocation().ToString());
            }
        }
        Result.SetObjectField(TEXT("party_positions"), PartyPositions);
        TArray<TSharedPtr<FJsonValue>> Surfaces;
        for (TActorIterator<ATerrainSurface> It(World); It; ++It)
        {
            const auto* Surface = *It;
            if (Surface->Config && Surface->Config->SurfaceType == ETerrainSurfaceType::Water && Surface->Ground &&
                Surface->Ground->GetStaticMesh() && Surface->Ground->GetMaterial(0) && Surface->GetIsReplicated())
            {
                const auto Point = FIntVector(Surface->GetActorLocation() / 10.0);
                Surfaces.Add(MakeShared<FJsonValueString>(Point.ToString()));
            }
        }
        int32 Wet = 0;
        if (const auto* Mass = Local.HasAuthority() ? World->GetSubsystem<UPureMassSubsystem>() : nullptr)
        {
            for (const auto& Enemy : Mass->GetSnapshots())
            {
                Wet += Mass->GetElementalExposure(Enemy.Id) == EAbilityExposure::Wet;
            }
        }
        Result.SetArrayField(TEXT("water"), MoveTemp(Surfaces));
        Result.SetNumberField(TEXT("wet_mass"), Wet);
        TArray<TSharedPtr<FJsonValue>> Drops;
        for (TActorIterator<AActor> It(World); It; ++It)
        {
            const auto* Pickup = It->FindComponentByClass<UWorldPickupComponent>();
            if (Pickup && Pickup->ItemInstanceId.IsValid() && Pickup->RollData.GenerationVersion > 0)
            {
                auto Row = ItemRow(Pickup->ItemDefinitionId, Pickup->ItemInstanceId, Pickup->RollData, Pickup->Quantity);
                Row->SetStringField(TEXT("point"), It->GetActorLocation().ToString());
                Row->SetNumberField(TEXT("distance"), FVector::Dist2D(Avatar->GetActorLocation(), It->GetActorLocation()));
                Drops.Add(MakeShared<FJsonValueObject>(Row));
            }
        }
        Result.SetArrayField(TEXT("drops"), MoveTemp(Drops));
        WriteBag(Result, State->ExportBackpackSnapshot());
        return true;
    }
}

bool FExpeditionRouteProbe::Execute(APlayerController& Local, const FString& Operation, const FString& Value,
                                    FJsonObject& Result, FString& Error)
{
    if (Operation == TEXT("route_read"))
    {
        return Read(Local, Result, Error);
    }
    if (Operation == TEXT("route_plan"))
    {
        return Plan(Local, Value, Result, Error);
    }
    if (Operation == TEXT("route_walk"))
    {
        return Walk(Local, Value, Error);
    }
    if (Operation == TEXT("route_grant_water"))
    {
        return GrantWater(Local, Error);
    }
    if (Operation == TEXT("route_cast_water"))
    {
        return CastWater(Local, Error);
    }
    if (Operation == TEXT("route_pickup"))
    {
        auto* Player = Cast<ADungeonRunController>(&Local);
        if (Player && Player->IsLocalController())
        {
            Player->ServerRequestPickup();
            return true;
        }
    }
    else if (Operation == TEXT("route_saved"))
    {
        const auto* Game = Local.GetGameInstance<UMyGameInstance>();
        FBackpackSnapshot Snapshot;
        int64 Generation = 0;
        FText Failure;
        if (Game && FCharacterInventoryStore::Load(*Game, Snapshot, Generation, Failure))
        {
            WriteBag(Result, Snapshot);
            return true;
        }
        Error = Failure.ToString();
    }
    if (Error.IsEmpty())
    {
        Error = TEXT("Invalid operation for the current route test phase");
    }
    return false;
}
#endif
