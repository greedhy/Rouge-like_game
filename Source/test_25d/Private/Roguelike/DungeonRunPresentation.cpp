// 房间复制快照驱动本地门、绘图师和预警；房间交互在服务器复核资格后通知各自控制器。
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunProfile.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystemComponent.h"
#include "Backpack/BackpackComponent.h"
#include "Backpack/ItemDefinition.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Character/EnemyCharacter.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "Components/TextRenderComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Interface/CombatInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Online/RoomSubsystem.h"
#include "Player/MyPlayerState.h"
#include "PureMass/PureMassSubsystem.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "TimerManager.h"

namespace
{
    // 物品目录暂缺或没有显示名时保留配置 ID，避免预留赏格在清单中消失。
    FText TrophyDisplayName(FPrimaryAssetId ItemId, const FBackpackItemDefEntry* Definition)
    {
        return Definition && !Definition->DisplayName.IsEmpty()
            ? Definition->DisplayName : FText::FromName(ItemId.PrimaryAssetName);
    }

    // 服务端按正式职业和楼层在当前角色的背包目录中解析关底装备。
    const FBackpackItemDefEntry* BossTrophyFor(const AMyPlayerState& State, int32 Floor)
    {
        const auto* Bag = State.GetBackpackComponent();
        const auto* Rule = GetDefault<UExpeditionGuideSettings>()->FindTrophy(Floor, State.Profession);
        if (!Rule || !Bag || !Bag->ItemDefinitions)
        {
            return nullptr;
        }
        const auto Id = FPrimaryAssetId(TEXT("BackpackItem"), Rule->Equipment);
        if (const auto* Item = Bag->ItemDefinitions->FindDefinition(Id); Item && Item->bEquippable)
        {
            return Item;
        }
        return Bag->ItemDefinitions->FindDefinition(FPrimaryAssetId(TEXT("BackpackItem"), Rule->Fallback));
    }
    bool IsLiving(const AActor* Actor)
    {
        return IsValid(Actor) && (!Actor->Implements<UCombatInterface>() || !ICombatInterface::Execute_IsDead(Actor));
    }
    FName ShopReceipt(FName RoomId, int32 Index)
    {
        return FName(*FString::Printf(TEXT("%s_Offer_%d"), *RoomId.ToString(), Index));
    }
    // 读取本人的开箱记录，首次交付前才使用该房间的初始数量。
    int32 EventStock(const UDungeonRunEconomy& Economy, int32 PlayerId, FName Target,
                     const TArray<FDungeonRoomProgress>& Rooms, const TMap<int32, int32>& Quantities)
    {
        if (Target.IsNone())
        {
            return 0;
        }
        if (Economy.HasChestRecord(PlayerId, Target))
        {
            return Economy.GetChestRemaining(PlayerId, Target);
        }
        const int32 Index = Rooms.IndexOfByPredicate([Target](const auto& Room)
        {
            return Room.RoomId == Target;
        });
        return Quantities.FindRef(Index);
    }

    // 事件房与既有服务使用相同的距离、阶段和所属控制器门槛。
    bool IsService(EDungeonRoomRole Role, EDungeonRunPhase Phase)
    {
        return Role == EDungeonRoomRole::Treasure || Role == EDungeonRoomRole::Merchant || Role == EDungeonRoomRole::Event ||
               Role == EDungeonRoomRole::Rest || (Role == EDungeonRoomRole::Boss && Phase == EDungeonRunPhase::Victory);
    }
    TSharedRef<FJsonObject> PositionJson(const FVector& Position)
    {
        auto Result = MakeShared<FJsonObject>();
        Result->SetNumberField(TEXT("x"), Position.X);
        Result->SetNumberField(TEXT("y"), Position.Y);
        Result->SetNumberField(TEXT("z"), Position.Z);
        return Result;
    }
    void SetCoordinates(const TSharedRef<FJsonObject>& Object, const FVector& Position)
    {
        Object->SetNumberField(TEXT("x"), Position.X);
        Object->SetNumberField(TEXT("y"), Position.Y);
        Object->SetNumberField(TEXT("z"), Position.Z);
    }
} // namespace

void ADungeonRunDirector::BuildLocalPresentation()
{
    const auto* G = GetGeneration();
    if (bLocalBuilt || !G || G->Phase != EDungeonGenerationPhase::Ready)
        return;
    auto* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    if (!Cube)
        return;
    for (const auto& Edge : G->Manifest.Layout.Connections)
    {
        const FVector From = GetRoomCenter(Edge.From), To = GetRoomCenter(Edge.To);
        auto* Door = NewObject<UStaticMeshComponent>(this);
        Door->SetupAttachment(RootComponent);
        Door->SetMobility(EComponentMobility::Movable);
        Door->SetStaticMesh(Cube);
        Door->SetCollisionProfileName(TEXT("BlockAll"));
        Door->SetCanEverAffectNavigation(true);
        Door->SetRelativeLocation((From + To) * .5f + FVector(0, 0, 140));
        Door->SetRelativeScale3D(FMath::Abs(To.X - From.X) > FMath::Abs(To.Y - From.Y) ? FVector(1, 8, 2.8f)
                                                                                       : FVector(8, 1, 2.8f));
        Door->RegisterComponent();
        GameplayDoors.Add(Door);
    }
    Markers.SetNum(Rooms.Num());
    const FString Key = UExpeditionLocalSettings::GetInteractionKey().GetDisplayName(false).ToString();
    for (int32 Index = 0; Index < Rooms.Num(); ++Index)
    {
        FString Label;
        FColor Color = FColor::White;
        switch (Rooms[Index].Role)
        {
        case EDungeonRoomRole::Event:
            Label = TEXT("QUEST");
            Color = FColor(80, 255, 190);
            break;
        case EDungeonRoomRole::Treasure:
            Label = FString::Printf(TEXT("CHEST [%s]"), *Key);
            Color = FColor(255, 215, 70);
            break;
        case EDungeonRoomRole::Merchant:
            Label = TEXT("MERCHANT");
            Color = FColor(80, 210, 255);
            break;
        case EDungeonRoomRole::Rest:
            Label = FString::Printf(TEXT("REST [%s]"), *Key);
            Color = FColor(100, 255, 150);
            break;
        case EDungeonRoomRole::Boss:
            Label = FString::Printf(TEXT("EXIT [%s]"), *Key);
            Color = FColor(220, 130, 255);
            break;
        default:
            continue;
        }
        auto* Marker = NewObject<UTextRenderComponent>(this);
        Marker->SetupAttachment(RootComponent);
        // 接取时两名角色常站在中央，委托地标贴地侧移，避免文字被角色遮住。
        const bool bEvent = Rooms[Index].Role == EDungeonRoomRole::Event;
        Marker->SetRelativeLocation(GetRoomCenter(Index) + (bEvent ? FVector(320, 0, 6) : FVector(0, 0, 160)));
        Marker->SetRelativeRotation(bEvent ? FRotator(90, 180, 0) : FRotator(60, 0, 0));
        Marker->SetHorizontalAlignment(EHTA_Center);
        Marker->SetVerticalAlignment(EVRTA_TextCenter);
        Marker->SetWorldSize(bEvent ? 90.f : 58.f);
        Marker->SetText(FText::FromString(Label));
        Marker->SetTextRenderColor(Color);
        Marker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Marker->SetCanEverAffectNavigation(false);
        Marker->SetVisibility(false);
        Marker->RegisterComponent();
        Markers[Index] = Marker;
    }
    if (auto* Cylinder = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cylinder.Cylinder")))
    {
        PulseMesh = NewObject<UStaticMeshComponent>(this);
        PulseMesh->SetupAttachment(RootComponent);
        PulseMesh->SetMobility(EComponentMobility::Movable);
        PulseMesh->SetStaticMesh(Cylinder);
        PulseMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        PulseMesh->SetCanEverAffectNavigation(false);
        PulseMesh->SetCastShadow(false);
        PulseMesh->SetVisibility(false);
        PulseMesh->RegisterComponent();
        if (auto* Material = PulseMesh->CreateDynamicMaterialInstance(0))
            Material->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.f, .08f, .02f));
    }
    if (GetNetMode() != NM_DedicatedServer && CartographerMesh)
    {
        CartographerVisual = NewObject<USkeletalMeshComponent>(this);
        CartographerVisual->SetupAttachment(RootComponent);
        CartographerVisual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        CartographerVisual->SetCanEverAffectNavigation(false);
        CartographerVisual->SetVisibility(false);
        CartographerVisual->SetSkeletalMesh(CartographerMesh);
        CartographerVisual->RegisterComponent();
        CartographerVisual->SetComponentTickEnabled(false);
    }
    bLocalBuilt = true;
    ApplyDoorPresentation();
}

void ADungeonRunDirector::ApplyDoorPresentation()
{
    UpdateResidentVisual();
    for (int32 Index = 0; Index < GameplayDoors.Num(); ++Index)
    {
        auto* Door = GameplayDoors[Index].Get();
        if (!IsValid(Door))
            continue;
        const bool bClosed = !OpenDoors.IsValidIndex(Index) || !OpenDoors[Index];
        const auto Collision = bClosed ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision;
        if (Door->GetCollisionEnabled() != Collision)
            Door->SetCollisionEnabled(Collision);
        if (Door->IsVisible() != bClosed)
            Door->SetVisibility(bClosed);
    }
    for (int32 Index = 0; Index < Markers.Num(); ++Index)
        if (auto* Marker = Markers[Index].Get())
        {
            const bool bVisible = Rooms.IsValidIndex(Index) && Rooms[Index].bVisited &&
                                  (Rooms[Index].Role != EDungeonRoomRole::Boss || Phase == EDungeonRunPhase::Victory);
            if (Marker->IsVisible() != bVisible)
                Marker->SetVisibility(bVisible);
        }
    if (CartographerVisual)
    {
        const bool bVisible = IsCartographerAvailable(CartographerRoom);
        if (CartographerVisual->IsVisible() != bVisible)
        {
            if (bVisible)
            {
                CartographerVisual->SetWorldLocation(GetRoomCenter(CartographerRoom));
                if (CartographerIdle)
                {
                    CartographerVisual->PlayAnimation(CartographerIdle, true);
                }
            }
            CartographerVisual->SetComponentTickEnabled(bVisible);
            CartographerVisual->SetVisibility(bVisible);
        }
    }
    if (PulseMesh)
    {
        const bool bVisible = bPulseWarning && Phase == EDungeonRunPhase::Encounter;
        PulseMesh->SetVisibility(bVisible);
        if (bVisible)
        {
            const float Radius = Profile ? Profile->BossPulseRadius : 550.f;
            PulseMesh->SetWorldLocation(PulseCenter + FVector(0, 0, 4));
            PulseMesh->SetWorldScale3D(FVector(Radius / 50.f, Radius / 50.f, .04f));
        }
    }
}

// 清场后开放绘图师。状态随导演/房间复制，不依赖哪一位玩家曾经找到过他。
bool ADungeonRunDirector::IsCartographerAvailable(int32 RoomIndex) const
{
    return RoomIndex == CartographerRoom && Rooms.IsValidIndex(RoomIndex) &&
           Rooms[RoomIndex].Phase == EDungeonRoomPhase::Cleared &&
           (Phase == EDungeonRunPhase::Exploring || Phase == EDungeonRunPhase::Victory);
}

// 自动保存等待只共享原因。详细的本机错误可能含系统路径，不发送给另一台机器。
FText ADungeonRunDirector::GetAutosaveNotice() const
{
    FString Stage;
    switch (BlockedAutosave)
    {
    case EExpeditionAutosave::BeforeEncounter:
        Stage = TEXT("开战前");
        break;
    case EExpeditionAutosave::RoomCleared:
        Stage = TEXT("清房后");
        break;
    case EExpeditionAutosave::RoomService:
        Stage = TEXT("房间操作后");
        break;
    default:
        return FText::GetEmpty();
    }
    const FString Reason = HasAuthority() ? AutosaveError.ToString() + TEXT("\n请检查存档后重试。")
                                          : FString(TEXT("请等待房主重试，队伍进度已暂停。"));
    return FText::FromString(Stage + TEXT("保存失败\n") + Reason);
}

// 房间状态与保存门禁同时反映到每个玩家自己的可交互视图。
void ADungeonRunDirector::UpdatePlayerViews()
{
    if (!HasAuthority() || !GetWorld())
        return;
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* PC = Cast<ADungeonRunController>(It->Get());
        if (!PC)
            continue;
        auto* State = PC->GetPlayerState<AMyPlayerState>();
        if (!State)
            continue;
        FDungeonPlayerRunView View;
        View.RunId = RunId;
        View.CampQuest = PC->GetCampQuestStage();
        const bool bTracking = ExpeditionId.IsValid() && PC->GetExpeditionCharacterId().IsValid() &&
                               Phase != EDungeonRunPhase::Failed && Phase != EDungeonRunPhase::Finished;
        if (bTracking)
        {
            View.QuestSummary = PC->ExpeditionQuests.Describe();
        }
        View.Message = PC->RunView.Message;
        if (PC->RunView.RunId == RunId)
        {
            View.LastDown = PC->RunView.LastDown;
        }
        const int32 PlayerId = State->GetPlayerId();
        View.Coins = Economy ? Economy->GetBalance(PlayerId) : 0;
        const int32 Index = PC->GetPawn() ? GetRoomIndex(PC->GetPawn()->GetActorLocation()) : INDEX_NONE;
        View.Purchased.Init(false, 3);
        if (Rooms.IsValidIndex(Index))
        {
            const auto& Room = Rooms[Index];
            View.CurrentRoom = Room.RoomId;
            if (PC->RunView.RunId == RunId && PC->RunView.CurrentRoom == Room.RoomId &&
                IsLiving(PC->GetPawn()) && (Phase == EDungeonRunPhase::Encounter || Phase == EDungeonRunPhase::Exploring))
            {
                // 定时刷新不延长显示时间。换房、换局和退场不沿用上一次战斗反馈。
                View.PerfectDodgeNoticeUntil = PC->RunView.PerfectDodgeNoticeUntil;
            }
            View.bCanInteract =
                CanPlayerAct(PC) && Phase != EDungeonRunPhase::Encounter && Room.bVisited &&
                (IsService(Room.Role, Phase) || IsCartographerAvailable(Index)) &&
                FVector::DistSquared(PC->GetPawn()->GetActorLocation(), GetRoomCenter(Index)) <= FMath::Square(300.f);
            View.bCanAcceptQuest = bTracking && View.bCanInteract && Room.Role == EDungeonRoomRole::Rest &&
                                   Phase == EDungeonRunPhase::Exploring && PC->ExpeditionQuests.SignedFloor == 0;
            if (Economy)
            {
                if (Room.Role == EDungeonRoomRole::Treasure)
                    View.ChestRemaining = Economy->HasChestRecord(PlayerId, Room.RoomId)
                                              ? Economy->GetChestRemaining(PlayerId, Room.RoomId)
                                              : ChestQuantities.FindRef(Index);
                View.bRested = Room.Role == EDungeonRoomRole::Rest && Economy->HasRested(PlayerId, Room.RoomId);
                if (ExpeditionId.IsValid() && Room.Role == EDungeonRoomRole::Boss &&
                    Room.Phase == EDungeonRoomPhase::Cleared && Phase == EDungeonRunPhase::Victory)
                {
                    View.bTrophyTaken = Economy->HasBossTrophy(PlayerId, ExpeditionFloor);
                    View.bTrophyDeferred = Economy->IsBossTrophyDeferred(PlayerId, ExpeditionFloor);
                    if (const auto* Reward = BossTrophyFor(*State, ExpeditionFloor))
                    {
                        View.BossTrophyName = TrophyDisplayName(Reward->ItemDefinitionId, Reward);
                    }
                }
                if (Room.Role == EDungeonRoomRole::Merchant)
                    for (int32 Offer = 0; Offer < 3; ++Offer)
                        View.Purchased[Offer] = Economy->IsPurchased(PlayerId, ShopReceipt(Room.RoomId, Offer));
            }
        }
        // 各自独立过滤。失效项保留原下标，旧按钮不会落到另一份报价上。
        if (bTracking && bExpeditionPartyReady && Economy && Generation)
        {
            const auto& Plan = Generation->Manifest.FloorEvent;
            const auto& Progress = PC->ExpeditionQuests.Event;
            if (Progress.Floor != 0)
            {
                View.EventTarget = Progress.NextTarget(ExpeditionFloor);
                View.EventHint = Progress.Describe(ExpeditionFloor,
                    EventStock(*Economy, PlayerId, View.EventTarget, Rooms, ChestQuantities));
            }
            else if (!Plan.RoomId.IsNone() && Phase == EDungeonRunPhase::Exploring)
            {
                const bool bAtBoard = View.CurrentRoom == Plan.RoomId && View.bCanInteract;
                FString Unavailable;
                if (bAtBoard)
                {
                    View.EventOffers.SetNum(Plan.Offers.Num());
                }
                for (int32 Slot = 0; Slot < Plan.Offers.Num(); ++Slot)
                {
                    const auto& Offer = Plan.Offers[Slot];
                    const int32 Quantity = EventStock(*Economy, PlayerId, Offer.Targets[0], Rooms, ChestQuantities);
                    if (Offer.IsAvailable(Rooms, Quantity))
                    {
                        View.EventRoom = Plan.RoomId;
                        if (bAtBoard)
                        {
                            View.EventOffers[Slot] = Offer.Caption();
                        }
                    }
                    else if (bAtBoard)
                    {
                        Unavailable += TEXT("\n") + Offer.UnavailableCaption();
                    }
                }
                if (!View.EventRoom.IsNone())
                {
                    View.EventHint = bAtBoard ? TEXT("支路委托 · 本次远征限选一份，可直接离开。")
                                              : FString::Printf(TEXT("可选支线 · 前往 %s 委托房中央"), *Plan.RoomId.ToString());
                }
                else if (View.CurrentRoom == Plan.RoomId)
                {
                    View.EventHint = TEXT("支线目标已处理，本层没有可接取的委托。");
                }
                View.EventHint += Unavailable;
            }
        }
        State->SetKillScoreRoom(View.CurrentRoom);
        // 失败或离开时终止本局刻印。胜利阶段保留已选摘要，供玩家离场前查看。
        PC->ObserveAugmentRun(Phase == EDungeonRunPhase::Failed || Phase == EDungeonRunPhase::Finished ? FGuid{} : RunId);
        const auto& Runes = PC->GetRuneState();
        View.ElementOrbs = Runes.AvailableOrbs();
        View.SpentElementOrbs = Runes.SpentOrbs;
        View.RuneRevision = PC->GetRuneRevision();
        View.bFireBoltChain = Runes.bChainInstalled;
        View.BoltElement = Runes.BoltElement;
        View.bSwordShieldClaimed = Runes.bSwordShieldClaimed;
        View.bHammerClaimed = Runes.bHammerClaimed;
        View.bCanModifyFireBolt = View.bCanInteract && Rooms.IsValidIndex(Index) &&
                                  Rooms[Index].Role == EDungeonRoomRole::Rest && PC->CanModifyFireBolt();
        PC->RunView = MoveTemp(View);
        PC->ForceNetUpdate();
    }
}

void ADungeonRunDirector::HandleAugmentReroll(ADungeonRunController* Controller, FGuid OfferRun, int32 OfferSerial)
{
    if (HasAuthority() && Economy && OfferRun == RunId && Phase == EDungeonRunPhase::Exploring &&
        CanPlayerAct(Controller) && Controller->TryRerollAugments(OfferRun, OfferSerial, *Economy))
    {
        UpdatePlayerViews();
    }
}

void ADungeonRunDirector::HandleInteraction(ADungeonRunController* Controller, FGuid RequestRun, FName RoomId,
                                            EDungeonInteraction Action, int32 OfferIndex)
{
    if (!HasAuthority() || !IsValid(Controller) || Controller->GetWorld() != GetWorld())
        return;
    auto* State = Controller->GetPlayerState<AMyPlayerState>();
    APawn* Pawn = Controller->GetPawn();
    const auto Respond = [this, Controller](const FString& Message)
    {
        Controller->RunView.Message = Message;
        UpdatePlayerViews();
        Controller->ForceNetUpdate();
    };
    if (!IsValid(State) || State->GetPlayerController() != Controller || !IsValid(Pawn) ||
        Pawn->GetController() != Controller || Pawn->GetPlayerState<AMyPlayerState>() != State || !IsLiving(Pawn))
    {
        Respond(TEXT("玩家当前无法交互。"));
        return;
    }
    if (!RequestRun.IsValid() || RequestRun != RunId || !CanPlayerAct(Controller) ||
        Phase == EDungeonRunPhase::Encounter || !Economy || !Profile)
    {
        Respond(TEXT("当前无法进行房间交互。"));
        return;
    }
    const int32 Index = GetRoomIndex(Pawn->GetActorLocation());
    if (!Rooms.IsValidIndex(Index) || Rooms[Index].RoomId != RoomId || !Rooms[Index].bVisited ||
        Controller->RunView.CurrentRoom != RoomId ||
        FVector::DistSquared(Pawn->GetActorLocation(), GetRoomCenter(Index)) > FMath::Square(300.f))
    {
        Respond(TEXT("请靠近当前房间中央的服务点。"));
        return;
    }
    const auto& Room = Rooms[Index];
    const int32 PlayerId = State->GetPlayerId();
    FDungeonTransactionResult Result;
    const auto ConfirmService = [&](const FString& Message)
    {
        FText Error;
        // 服务已经执行完毕。拒写时保留操作结果，由 HUD 单独说明尚未保存，不能再次购买或发奖。
        if (!SaveExpeditionAt(RoomId, Error, EExpeditionAutosave::RoomService) &&
            BlockedAutosave == EExpeditionAutosave::None)
        {
            FailRun(Error.ToString());
            return;
        }
        Respond(Message);
    };
    switch (Action)
    {
    case EDungeonInteraction::AcceptRoomEvent:
    {
        // 只接受本层服务点的下标。实际任务、面值和目标全部从已冻结的权威清单取得。
        if (!Generation || !ExpeditionId.IsValid() || !bExpeditionPartyReady ||
            !Controller->GetExpeditionCharacterId().IsValid() || Phase != EDungeonRunPhase::Exploring ||
            Room.Role != EDungeonRoomRole::Event || RoomId != Generation->Manifest.FloorEvent.RoomId)
        {
            Respond(TEXT("请在当前远征的委托房中央选择支线。"));
            return;
        }
        const auto& Plan = Generation->Manifest.FloorEvent;
        if (!Plan.Offers.IsValidIndex(OfferIndex) || !Plan.Offers[OfferIndex].IsValid())
        {
            Respond(TEXT("委托已失效，请重新查看。"));
            return;
        }
        auto& Progress = Controller->ExpeditionQuests.Event;
        const int32 Remaining = EventStock(*Economy, PlayerId, Plan.Offers[OfferIndex].Targets[0], Rooms, ChestQuantities);
        if (!Progress.Accept(ExpeditionFloor, Plan, OfferIndex, Rooms, Remaining))
        {
            Respond(TEXT("已接取支线或目标已处理，不能重复接取。"));
            return;
        }
        ConfirmService(TEXT("已接取支线。按委托方向前进，完成后成功撤离可带回印记。"));
        return;
    }
    case EDungeonInteraction::AcceptGuardianQuest:
    {
        // 个人选择不会消耗休整次数。胜利后不能补签，重复点击也不产生额外安全点。
        if (!ExpeditionId.IsValid() || !bExpeditionPartyReady || !Controller->GetExpeditionCharacterId().IsValid() ||
            Phase != EDungeonRunPhase::Exploring || Room.Role != EDungeonRoomRole::Rest ||
            !Controller->ExpeditionQuests.Accept(ExpeditionFloor))
        {
            Respond(TEXT("守关誓约已接取或当前无法签署。"));
            return;
        }
        ConfirmService(TEXT("已接取守关誓约。参与本层守关清场，成功撤离可多得 2 枚印记。"));
        return;
    }
    case EDungeonInteraction::PreviewExtraction:
    {
        if (!ExpeditionId.IsValid() || (Room.Role != EDungeonRoomRole::Rest && Room.Role != EDungeonRoomRole::Boss))
        {
            break;
        }
        const auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
        if (const auto* Member = Session->FindMember(Controller->GetExpeditionCharacterId()))
        {
            const auto Items = State->ExportBackpackSnapshot();
            const auto Protected = Controller->MakeDefeatReturn(Member->Brought);
            const auto Report = FExpeditionDebrief::Build(ExpeditionFloor, RoomId, false, Member->Brought,
                Items, Items, Protected, Profile->ItemDefinitions);
            FString Message = TEXT("若现在撤离\n") + Report.Describe() +
                FString::Printf(TEXT("\n元素球可带回 %d 枚。"), Controller->GetRuneState().AvailableOrbs());
            Message += TEXT("\n") + Controller->ExpeditionQuests.Describe();

            // 与正式结算读取同一份个人账本。预留赏格尚无物品实例，背包差异清单无法列出它们。
            const auto Deferred = Economy->GetDeferredTrophies(PlayerId);
            if (!Deferred.IsEmpty())
            {
                const auto* Bag = State->GetBackpackComponent();
                const auto* Catalog = Bag ? Bag->ItemDefinitions.Get() : nullptr;
                TArray<FText> Names;
                for (const FPrimaryAssetId& Item : Deferred)
                {
                    Names.Add(TrophyDisplayName(Item, Catalog ? Catalog->FindDefinition(Item) : nullptr));
                }
                Message += FText::Format(
                    NSLOCTEXT("ExpeditionGuide", "ExtractionReservedTrophies",
                              "\n待领取的首领赏格 · {0}\n成功撤离后可在营地的远征手册领取。"),
                    FText::Join(FText::FromString(TEXT("、")), Names)).ToString();
            }
            if (!Controller->RunView.BossTrophyName.IsEmpty() && !Economy->HasBossTrophy(PlayerId, ExpeditionFloor))
            {
                Message += FText::Format(
                    NSLOCTEXT("ExpeditionGuide", "ExtractionUnclaimedTrophy",
                              "\n尚未领取本层赏格 · {0}。请在离开前到房间中央领取。"),
                    Controller->RunView.BossTrophyName).ToString();
            }
            Respond(Message);
        }
        return;
    }
    case EDungeonInteraction::ClaimBossTrophy:
    {
        if (!ExpeditionId.IsValid() || Room.Role != EDungeonRoomRole::Boss ||
            Room.Phase != EDungeonRoomPhase::Cleared || Phase != EDungeonRunPhase::Victory)
        {
            break;
        }
        if (Economy->HasBossTrophy(PlayerId, ExpeditionFloor))
        {
            Respond(TEXT("本层的个人首领赏格已经领取。"));
            return;
        }
        const auto* Reward = BossTrophyFor(*State, ExpeditionFloor);
        if (!Reward)
        {
            Respond(TEXT("当前职业的首领奖励尚未配置。"));
            return;
        }
        if (Economy->ClaimBossTrophy(PlayerId, ExpeditionFloor, State->GetBackpackComponent(), Reward->ItemDefinitionId))
        {
            ConfirmService(Economy->IsBossTrophyDeferred(PlayerId, ExpeditionFloor)
                ? TEXT("背包已满，赏格已预留。成功撤离后在营地的远征手册领取。")
                : TEXT("个人首领赏格已放入背包，成功撤离后可带回营地。"));
        }
        else
        {
            Respond(TEXT("物品未能放入背包，请整理后再次领取。"));
        }
        return;
    }
    case EDungeonInteraction::UnlockSmith:
    case EDungeonInteraction::WetRuneWard:
    case EDungeonInteraction::FreezeRuneWard:
    case EDungeonInteraction::FreeRuneTutor:
    {
        if (Phase != EDungeonRunPhase::Exploring || Room.Role != EDungeonRoomRole::Rest || !ExpeditionId.IsValid())
        {
            break;
        }
        FText Report;
        Controller->AdvanceCampQuest(Action, Report);
        Respond(Report.ToString());
        return;
    }
    case EDungeonInteraction::InstallFireBoltChain:
    case EDungeonInteraction::RemoveFireBoltChain:
    case EDungeonInteraction::InstallWaterBolt:
    case EDungeonInteraction::RemoveWaterBolt:
    case EDungeonInteraction::InstallIceBolt:
    case EDungeonInteraction::RemoveIceBolt:
    case EDungeonInteraction::ClaimSwordShield:
    case EDungeonInteraction::ClaimHammer:
    {
        const bool bLegacyChain = Action == EDungeonInteraction::InstallFireBoltChain ||
                                  Action == EDungeonInteraction::RemoveFireBoltChain;
        if (Phase != EDungeonRunPhase::Exploring || Room.Role != EDungeonRoomRole::Rest ||
            (!bLegacyChain && !ExpeditionId.IsValid()))
        {
            break;
        }
        // 拆除不会扣球，但会改变另一项预览的组合结果，同样需要重新确认。
        if (OfferIndex != Controller->GetRuneRevision())
        {
            Respond(TEXT("改装已发生变化，请重新选择。"));
            return;
        }
        FText Feedback;
        if (Controller->ChangeProfessionReward(RunId, Action, Feedback))
        {
            ConfirmService(Feedback.ToString());
        }
        else
        {
            Respond(Feedback.ToString());
        }
        return;
    }
    case EDungeonInteraction::RescueCartographer:
    {
        const auto* Runtime = GetGeneration();
        if (!IsCartographerAvailable(Index) || !Runtime || Runtime->Manifest.GenerationId != RunId)
        {
            Respond(TEXT("绘图师尚未在这个房间出现。"));
            return;
        }
        // 发起者已通过中央服务点 300cm 校验。队友只需在同一房内、存活并拥有可行动角色。
        // 以后回到该房可再次交互；只有所属客户端成功持久化后才会显示永久找回。
        for (auto It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Member = Cast<ADungeonRunController>(It->Get());
            if (CanPlayerAct(Member) && Member->GetPawn()->GetController() == Member &&
                GetRoomIndex(Member->GetPawn()->GetActorLocation()) == Index)
            {
                Member->AuthorizeCartographerRescue(RunId, Runtime->Manifest.Layout.Seed);
            }
        }
        return;
    }
    case EDungeonInteraction::ClaimTreasure:
        if (Room.Role != EDungeonRoomRole::Treasure || !ChestItems.Contains(Index) || !ChestQuantities.Contains(Index))
            break;
        Result = Economy->ClaimChest(PlayerId, RoomId, State->GetBackpackComponent(), ChestItems[Index],
                                     ChestQuantities[Index]);
        if (Result.bSucceeded)
        {
            if (ExpeditionId.IsValid() && Controller->GetExpeditionCharacterId().IsValid())
            {
                Controller->ExpeditionQuests.RecordChest(Result.Delivered, Result.Remaining);
                if (Result.Delivered > 0 && Result.Remaining == 0)
                {
                    Controller->ExpeditionQuests.Event.Record(ExpeditionFloor, RoomId, Room.Role, true);
                }
            }
            ConfirmService(FString::Printf(TEXT("领取 %d 件物品；待领取 %d 件。"), Result.Delivered, Result.Remaining));
            return;
        }
        break;
    case EDungeonInteraction::Purchase:
        if (Room.Role != EDungeonRoomRole::Merchant || OfferIndex < 0 || OfferIndex >= 3 ||
            !Profile->Offers.IsValidIndex(OfferIndex))
            break;
        Result = Economy->Purchase(PlayerId, ShopReceipt(RoomId, OfferIndex), State->GetBackpackComponent(),
                                   Profile->Offers[OfferIndex].ItemId, Profile->Offers[OfferIndex].Price);
        if (Result.bSucceeded)
        {
            ConfirmService(TEXT("购买成功，物品已放入背包。"));
            return;
        }
        break;
    case EDungeonInteraction::Rest:
        if (Room.Role != EDungeonRoomRole::Rest)
            break;
        Result = Economy->Rest(PlayerId, RoomId, State->GetAbilitySystemComponent());
        if (Result.bSucceeded)
        {
            ConfirmService(TEXT("休整完成，生命和法力已恢复。"));
            return;
        }
        break;
    case EDungeonInteraction::Exit:
    case EDungeonInteraction::Descend:
        if (ExpeditionId.IsValid())
        {
            if (OfferIndex != ExitVoteRevision)
            {
                Respond(TEXT("旧表决已结束，请重新选择。"));
                return;
            }
            FText Error;
            if (!VoteAtExit(*Controller, RoomId, Action == EDungeonInteraction::Descend, Error))
            {
                Respond(Error.ToString());
            }
            return;
        }
        if (Room.Role == EDungeonRoomRole::Boss && Phase == EDungeonRunPhase::Victory &&
            Room.Phase == EDungeonRoomPhase::Cleared)
        {
            FText Error;
            if (!SettleExpedition(EExpeditionOutcome::Extracted, Error))
            {
                Respond(Error.ToString());
                return;
            }
            Respond(TEXT("队伍已撤离，正在返回营地。"));
            ReturnPartyToMenu();
            return;
        }
        break;
    default:
        break;
    }
    FString Message = TEXT("该房间不支持此操作。");
    if (Result.Error == TEXT("InventoryFull"))
        Message = TEXT("背包已满，请整理后重试。未扣款，宝箱奖励保留。");
    else if (Result.Error == TEXT("InsufficientFunds"))
        Message = TEXT("局内金币不足。");
    else if (Result.Error == TEXT("AlreadyPurchased"))
        Message = TEXT("这项商品本局已购买。");
    else if (Result.Error == TEXT("AlreadyClaimed"))
        Message = TEXT("该宝箱奖励已领取。");
    else if (Result.Error == TEXT("AlreadyRested"))
        Message = TEXT("本局已使用此处的休整机会。");
    else if (Result.Error == TEXT("AlreadyFull"))
        Message = TEXT("生命和法力已满，休整机会仍保留。");
    else if (!Result.Error.IsEmpty())
        Message = TEXT("交互未完成，请稍后重试。");
    Respond(Message);
}

// 先通知远端队员，再经本机控制器回营，让每端携带自己的结算反馈。
void ADungeonRunDirector::ReturnPartyToMenu()
{
    if (!HasAuthority() || Phase == EDungeonRunPhase::Finished || GetWorldTimerManager().IsTimerActive(ReturnTimer))
        return;
    Phase = EDungeonRunPhase::Finished;
    for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
        if (auto* PC = Cast<ADungeonRunController>(It->Get()))
        {
            PC->RunView.Message = TEXT("本层完成，正在返回菜单。");
            if (!PC->IsLocalController())
                PC->ClientReturnFromDungeon();
        }
    UpdatePlayerViews();
    ForceNetUpdate();
    GetWorldTimerManager().SetTimer(
        ReturnTimer,
        FTimerDelegate::CreateWeakLambda(this,
                                         [this]()
                                         {
                                             auto* Instance = GetGameInstance();
                                             if (!Instance)
                                             {
                                                 return;
                                             }
                                             if (auto* Local = Cast<ADungeonRunController>(
                                                     Instance->GetFirstLocalPlayerController(GetWorld())))
                                             {
                                                 Local->ClientReturnFromDungeon();
                                             }
                                             else if (auto* RoomService = Instance->GetSubsystem<URoomSubsystem>())
                                             {
                                                 RoomService->LeaveRoom();
                                             }
                                         }),
        .35f, false);
}

FString ADungeonRunDirector::GetRunReport() const
{
    auto Root = MakeShared<FJsonObject>();
    Root->SetBoolField(TEXT("authority"), HasAuthority());
    Root->SetStringField(TEXT("run_id"), RunId.ToString(EGuidFormats::DigitsWithHyphens));
    Root->SetStringField(TEXT("phase"), StaticEnum<EDungeonRunPhase>()->GetNameStringByValue(int64(Phase)));
    Root->SetStringField(TEXT("error"), FailureReason);
    Root->SetNumberField(TEXT("pending_enemy_spawns"), SpawnQueue.Num());
    Root->SetNumberField(TEXT("last_spawn_ms"), LastSpawnMs);
    Root->SetNumberField(TEXT("last_spawn_count"), LastSpawnCount);
    Root->SetObjectField(TEXT("performance"), MakePerformanceReport());
    Root->SetNumberField(TEXT("active_room"), ActiveRoom);
    Root->SetBoolField(TEXT("boss_pulse_warning"), bPulseWarning);
    Root->SetBoolField(TEXT("boss_summoned"), bBossSummoned);
    int32 Gathering = INDEX_NONE;
    for (int32 Index = 0; Index < Rooms.Num(); ++Index)
        if (Rooms[Index].Phase == EDungeonRoomPhase::Gathering)
            Gathering = Index;
    Root->SetNumberField(TEXT("gathering_room"), Gathering);
    TArray<TSharedPtr<FJsonValue>> RoomValues, Connections, Players, Targets;
    const auto* G = GetGeneration();
    for (int32 Index = 0; Index < Rooms.Num(); ++Index)
    {
        const auto& Room = Rooms[Index];
        auto Object = MakeShared<FJsonObject>();
        Object->SetNumberField(TEXT("index"), Index);
        Object->SetStringField(TEXT("id"), Room.RoomId.ToString());
        Object->SetStringField(TEXT("role"), StaticEnum<EDungeonRoomRole>()->GetNameStringByValue(int64(Room.Role)));
        Object->SetStringField(TEXT("phase"), StaticEnum<EDungeonRoomPhase>()->GetNameStringByValue(int64(Room.Phase)));
        Object->SetBoolField(TEXT("visited"), Room.bVisited);
        Object->SetNumberField(TEXT("wave"), Room.Wave);
        Object->SetNumberField(TEXT("pending_waves"), Room.PendingWaves);
        Object->SetNumberField(TEXT("remaining_required"), Room.RemainingRequired);
        SetCoordinates(Object, GetRoomCenter(Index));
        RoomValues.Add(MakeShared<FJsonValueObject>(Object));
    }
    if (G)
        for (int32 Index = 0; Index < G->Manifest.Layout.Connections.Num(); ++Index)
        {
            const auto& Edge = G->Manifest.Layout.Connections[Index];
            auto Object = MakeShared<FJsonObject>();
            Object->SetNumberField(TEXT("from"), Edge.From);
            Object->SetNumberField(TEXT("to"), Edge.To);
            Object->SetBoolField(TEXT("open"), OpenDoors.IsValidIndex(Index) && OpenDoors[Index]);
            Connections.Add(MakeShared<FJsonValueObject>(Object));
        }
    TArray<ADungeonRunController*> Controllers;
    if (GetWorld())
        for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
            if (auto* PC = Cast<ADungeonRunController>(It->Get()); PC && PC->PlayerState)
                Controllers.Add(PC);
    Controllers.Sort(
        [](const ADungeonRunController& A, const ADungeonRunController& B)
        {
            return A.PlayerState->GetPlayerId() < B.PlayerState->GetPlayerId();
        });
    for (const auto* PC : Controllers)
    {
        const auto* State = PC->GetPlayerState<AMyPlayerState>();
        if (!State)
            continue;
        const auto& View = PC->RunView;
        auto Object = MakeShared<FJsonObject>();
        Object->SetNumberField(TEXT("id"), State->GetPlayerId());
        Object->SetStringField(TEXT("controller"), PC->GetPathName());
        Object->SetBoolField(TEXT("local"), PC->IsLocalController());
        Object->SetBoolField(TEXT("alive"), IsLiving(PC->GetPawn()));
        Object->SetObjectField(TEXT("pos"),
                               PositionJson(PC->GetPawn() ? PC->GetPawn()->GetActorLocation() : FVector::ZeroVector));
        Object->SetStringField(TEXT("room_id"), View.CurrentRoom.ToString());
        Object->SetNumberField(TEXT("room_index"),
                               PC->GetPawn() ? GetRoomIndex(PC->GetPawn()->GetActorLocation()) : INDEX_NONE);
        Object->SetNumberField(TEXT("coins"), View.Coins);
        Object->SetStringField(TEXT("message"), View.Message);
        Object->SetNumberField(TEXT("chest_remaining"), View.ChestRemaining);
        Object->SetBoolField(TEXT("rested"), View.bRested);
        Object->SetBoolField(TEXT("can_interact"), View.bCanInteract);
        TArray<TSharedPtr<FJsonValue>> Purchased;
        for (bool bPurchased : View.Purchased)
            Purchased.Add(MakeShared<FJsonValueBoolean>(bPurchased));
        Object->SetArrayField(TEXT("purchased"), Purchased);
        if (const auto* ASC = State->GetAbilitySystemComponent())
        {
            Object->SetNumberField(TEXT("health"), ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute()));
            Object->SetNumberField(TEXT("max_health"),
                                   ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
            Object->SetNumberField(TEXT("mana"), ASC->GetNumericAttribute(UMyAttributeSet::GetManaAttribute()));
            Object->SetNumberField(TEXT("max_mana"), ASC->GetNumericAttribute(UMyAttributeSet::GetMaxManaAttribute()));
        }
        if (const auto* Bag = State->GetBackpackComponent())
        {
            auto Backpack = MakeShared<FJsonObject>();
            auto Counts = MakeShared<FJsonObject>();
            Backpack->SetNumberField(TEXT("capacity"), Bag->GetCapacity());
            Backpack->SetNumberField(TEXT("revision"), Bag->GetRevision());
            TArray<TSharedPtr<FJsonValue>> Slots;
            TMap<FString, int32> Totals;
            const auto& Items = Bag->GetReplicatedSlots().Items;
            for (int32 Index = 0; Index < Items.Num(); ++Index)
            {
                const auto& Item = Items[Index];
                if (Item.IsEmpty())
                    continue;
                auto Slot = MakeShared<FJsonObject>();
                const FString Id = Item.ItemDefinitionId.ToString();
                Slot->SetNumberField(TEXT("index"), Index);
                Slot->SetStringField(TEXT("item_id"), Id);
                Slot->SetNumberField(TEXT("quantity"), Item.Quantity);
                Slots.Add(MakeShared<FJsonValueObject>(Slot));
                Totals.FindOrAdd(Id) += Item.Quantity;
            }
            TArray<FString> Keys;
            Totals.GetKeys(Keys);
            Keys.Sort();
            for (const auto& Id : Keys)
                Counts->SetNumberField(Id, Totals[Id]);
            Backpack->SetObjectField(TEXT("counts"), Counts);
            Backpack->SetArrayField(TEXT("slots"), Slots);
            Object->SetObjectField(TEXT("backpack"), Backpack);
        }
        Players.Add(MakeShared<FJsonValueObject>(Object));
    }
    if (Mass)
    {
        TArray<int32> Ids;
        MassTargets.GetKeys(Ids);
        Ids.Sort();
        for (int32 Id : Ids)
        {
            FPureMassView View;
            if (!Mass->Resolve(Id, View))
                continue;
            auto Object = MakeShared<FJsonObject>();
            Object->SetStringField(TEXT("kind"), TEXT("mass"));
            Object->SetNumberField(TEXT("id"), Id);
            Object->SetStringField(TEXT("path"), FString::Printf(TEXT("Mass:%d"), Id));
            Object->SetStringField(TEXT("encounter_id"), MassTargets.FindRef(Id).ToString());
            Object->SetNumberField(TEXT("health"), View.Health);
            Object->SetNumberField(TEXT("max_health"), View.MaxHealth);
            Object->SetBoolField(TEXT("required"), Model.Encounter.Living.FindRef(MassTargets.FindRef(Id)));
            SetCoordinates(Object, View.Location);
            Targets.Add(MakeShared<FJsonValueObject>(Object));
        }
    }
    TArray<AActor*> Actors;
    for (const auto& Pair : ActorTargets)
        if (auto* Actor = Pair.Key.Get())
            Actors.Add(Actor);
    Actors.Sort(
        [](const AActor& A, const AActor& B)
        {
            return A.GetPathName() < B.GetPathName();
        });
    for (auto* Actor : Actors)
    {
        const auto* Enemy = Cast<AEnemyCharacter>(Actor);
        if (!Enemy)
            continue;
        const FName TargetId = ActorTargets.FindRef(Actor);
        auto Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("kind"), TEXT("actor"));
        Object->SetStringField(TEXT("id"), TargetId.ToString());
        Object->SetStringField(TEXT("class"), Enemy->GetClass()->GetPathName());
        FName Archetype = NAME_None;
        if (Profile && Actor != Boss)
            for (const auto& Entry : Profile->NormalRoster)
                if (Entry.EnemyClass.Get() == Enemy->GetClass())
                {
                    Archetype = Entry.Id;
                    break;
                }
        Object->SetStringField(TEXT("archetype"), Archetype.ToString());
        Object->SetNumberField(TEXT("pool_lease"), Enemy->GetDungeonPoolLease());
        Object->SetStringField(TEXT("path"), Actor->GetPathName());
        Object->SetBoolField(TEXT("required"), Model.Encounter.Living.FindRef(TargetId));
        if (const auto* ASC = Enemy->GetAbilitySystemComponent())
        {
            Object->SetNumberField(TEXT("health"), ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute()));
            Object->SetNumberField(TEXT("max_health"),
                                   ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
        }
        SetCoordinates(Object, Actor->GetActorLocation());
        Targets.Add(MakeShared<FJsonValueObject>(Object));
    }
    Root->SetArrayField(TEXT("rooms"), RoomValues);
    Root->SetArrayField(TEXT("connections"), Connections);
    Root->SetArrayField(TEXT("players"), Players);
    Root->SetArrayField(TEXT("targets"), Targets);
    FString Result;
    auto Writer = TJsonWriterFactory<>::Create(&Result);
    FJsonSerializer::Serialize(Root, Writer);
    return Result;
}
