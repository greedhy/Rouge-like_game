// 服务器在同一帧保存奖励队列、领取后的剩余实物及投放回执；恢复从新世界开始。
#include "Roguelike/ExpeditionCheckpointGround.h"
#include "Roguelike/ExpeditionCheckpointSave.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Equipment/EquipmentGenerator.h"
#include "Equipment/EquipmentSoulPickup.h"
#include "Backpack/WorldPickupComponent.h"
#include "EngineUtils.h"

namespace
{
    bool RejectGround(FText& Error, const TCHAR* Reason)
    {
        Error = FText::FromString(Reason);
        return false;
    }
} // namespace

// 活动的拾取事务在自身回调内仍可能继续扣数量，必须留到事务结束后采样。
bool FExpeditionCheckpointGround::Capture(ADungeonRunDirector& Director, FCheckpointGround& Out, FText& Error)
{
    UWorld* World = Director.GetWorld();
    const auto* Loot = World->GetSubsystem<USharedLootSubsystem>();
    if (!Loot)
    {
        return RejectGround(Error, TEXT("地面掉落子系统尚未就绪。"));
    }
    Out.Pending = Loot->Pending;
    Out.NextPending = Loot->NextPendingIndex;
    Out.RetrySeconds = FMath::Max(0.f, Loot->RetryDelay);
    const FString Prefix = Director.RunId.ToString() + TEXT(":");
    for (const FString& Receipt : Loot->RewardedRooms)
    {
        if (!Receipt.StartsWith(Prefix))
        {
            return RejectGround(Error, TEXT("发现不属于本层的奖励回执。"));
        }
        Out.RewardedRooms.Add(FName(*Receipt.RightChop(Prefix.Len())));
    }
    for (TActorIterator<AEquipmentEntranceSamples> It(World); It; ++It)
    {
        // -1 表示入口示例尚未执行。已执行但生成数为 0 也要保留，以免重复发放。
        if (Out.EntranceSamples.Contains(It->GetFName()))
        {
            return RejectGround(Error, TEXT("入口掉落生成器名称重复。"));
        }
        Out.EntranceSamples.Add(It->GetFName(), It->bBaseSamplesSpawned ? It->SpawnedCount : -1);
    }
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        TInlineComponentArray<UWorldPickupComponent*> Components(*It);
        if (Components.IsEmpty())
        {
            continue;
        }
        if (Components.Num() != 1 || Components[0]->bPickupInProgress || It->IsActorBeingDestroyed())
        {
            return RejectGround(Error, TEXT("物品正在领取或使用了不支持的多重拾取组件。"));
        }
        const auto* Pickup = Components[0];
        const auto* Def = Director.Profile->ItemDefinitions->FindDefinition(Pickup->ItemDefinitionId);
        const bool bSoul = It->GetClass() == AEquipmentSoulPickup::StaticClass();
        if (!Def || (!bSoul && It->GetClass() != Def->PickupActorClass.Get()))
        {
            return RejectGround(Error, TEXT("地面物的定义或拾取类型与正式目录不一致。"));
        }
        auto& Record = Out.Pickups.AddDefaulted_GetRef();
        Record.bSoul = bSoul;
        Record.Item = Pickup->ItemDefinitionId;
        Record.Quantity = Pickup->Quantity;
        Record.Instance = Pickup->ItemInstanceId;
        Record.Roll = Pickup->RollData;
        Record.bForceInteract = Pickup->bForceInteract;
        Record.Transform = It->GetActorTransform();
    }
    return Validate(Director, Out, Error);
}

// 还原时只允许目录指定的类或项目装备光球，存档不能选择任意类型生成。
bool FExpeditionCheckpointGround::Validate(ADungeonRunDirector& Director, const FCheckpointGround& Saved, FText& Error)
{
    auto* Catalog = Director.Profile->ItemDefinitions.Get();
    if (!Catalog || Saved.NextPending < 0 || !FMath::IsFinite(Saved.RetrySeconds) || Saved.RetrySeconds < 0.f ||
        Saved.Pending.Num() > 8192 || Saved.Pickups.Num() > 8192)
    {
        return RejectGround(Error, TEXT("掉落队列或数量超出可恢复范围。"));
    }
    TSet<FGuid> Seen;
    for (const auto& Item : Saved.Pickups)
    {
        const auto* Def = Catalog->FindDefinition(Item.Item);
        if (!Def || !Item.Transform.IsValid() || Item.Quantity <= 0 ||
            (Def->bEquippable && (Item.Quantity != 1 || !Item.Instance.IsValid())) ||
            (!Item.bSoul && !Def->PickupActorClass) || !FEquipmentGenerator::ValidateForDefinition(Def, Item.Roll) ||
            (Item.Instance.IsValid() && Seen.Contains(Item.Instance)))
        {
            return RejectGround(Error, TEXT("地面物品的数量、实例、位置或随机词条无法恢复。"));
        }
        if (Item.Instance.IsValid())
        {
            Seen.Add(Item.Instance);
        }
    }
    for (const auto& Item : Saved.Pending)
    {
        const auto* Def = Item.ItemId.IsValid() ? Catalog->FindDefinition(Item.ItemId) : nullptr;
        // 随机装备可以尚未抽取定义和词条。保留固定的请求种子，交由原队列继续完成。
        if (Item.Location.ContainsNaN() || Item.ItemLevel <= 0 || (!Item.bEquipment && !Def) ||
            (Item.ItemId.IsValid() && !Def) ||
            (Item.Roll.GenerationVersion && !FEquipmentGenerator::ValidateForDefinition(Def, Item.Roll)))
        {
            return RejectGround(Error, TEXT("待投放物品的定义、位置或种子结果无效。"));
        }
    }
    int32 Producers = 0;
    for (TActorIterator<AEquipmentEntranceSamples> It(Director.GetWorld()); It; ++It)
    {
        const int32* Count = Saved.EntranceSamples.Find(It->GetFName());
        if (!Count || *Count < -1)
        {
            return RejectGround(Error, TEXT("入口掉落生成器与当前楼层版本不符。"));
        }
        ++Producers;
    }
    return Producers == Saved.EntranceSamples.Num() || RejectGround(Error, TEXT("缺少原存档中的入口掉落生成器。"));
}

// 分阶段建立实物。全部配置完才移除新世界的初始物品，最后恢复碰撞，防止默认蓝图物误入背包。
bool FExpeditionCheckpointGround::Restore(ADungeonRunDirector& Director, const FCheckpointGround& Saved, FText& Error)
{
    UWorld* World = Director.GetWorld();
    auto* Loot = World->GetSubsystem<USharedLootSubsystem>();
    if (!Loot || !Validate(Director, Saved, Error))
    {
        return false;
    }
    TArray<AActor*> Replaced;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        if (It->FindComponentByClass<UWorldPickupComponent>())
        {
            Replaced.Add(*It);
        }
    }
    TArray<AActor*> Staged;
    for (const auto& Item : Saved.Pickups)
    {
        auto* Catalog = Director.Profile->ItemDefinitions.Get();
        const auto* Def = Catalog->FindDefinition(Item.Item);
        UClass* Class = Item.bSoul ? AEquipmentSoulPickup::StaticClass() : Def->PickupActorClass.Get();
        auto* Actor = World->SpawnActorDeferred<AActor>(Class, Item.Transform, nullptr, nullptr,
                                                        ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
        if (Actor)
        {
            Staged.Add(Actor);
            Actor->SetActorEnableCollision(false);
            Actor->FinishSpawning(Item.Transform);
        }
        auto* Pickup = IsValid(Actor) ? Actor->FindComponentByClass<UWorldPickupComponent>() : nullptr;
        if (!Pickup)
        {
            for (AActor* NewActor : Staged)
            {
                if (IsValid(NewActor))
                {
                    NewActor->Destroy();
                }
            }
            return RejectGround(Error, TEXT("无法重建地面拾取物。"));
        }
        Pickup->ItemDefinitions = Catalog;
        Pickup->ConfigurePickup(Item.Item, Item.Quantity, Item.bForceInteract, &Item.Roll);
        Pickup->ItemInstanceId = Item.Instance;
        UWorldPickupComponent::ConfigureOwnerForNetworkedPickup(Actor);
    }
    for (auto* Actor : Replaced)
    {
        Actor->SetActorEnableCollision(false);
        Actor->Destroy();
    }
    for (TActorIterator<AEquipmentEntranceSamples> It(World); It; ++It)
    {
        const int32 Count = Saved.EntranceSamples.FindChecked(It->GetFName());
        It->bBaseSamplesSpawned = Count >= 0;
        It->SpawnedCount = FMath::Max(Count, 0);
        It->SetActorTickEnabled(!It->bBaseSamplesSpawned);
    }
    Loot->Pending = Saved.Pending;
    Loot->NextPendingIndex = Saved.NextPending;
    Loot->RetryDelay = Saved.RetrySeconds;
    Loot->RewardedRooms.Reset();
    for (FName Room : Saved.RewardedRooms)
    {
        Loot->RewardedRooms.Add(Director.RunId.ToString() + TEXT(":") + Room.ToString());
    }
    for (auto* Actor : Staged)
    {
        Actor->SetActorEnableCollision(true);
    }
    return true;
}
