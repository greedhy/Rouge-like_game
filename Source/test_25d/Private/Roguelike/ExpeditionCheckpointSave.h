// 安全点在服务器冻结纯值；本层重新生成后按房间 ID、角色 GUID 和物品实例 ID 还原。
#pragma once

#include "CoreMinimal.h"
#include "Equipment/SharedLootSubsystem.h"
#include "Game/LoadScreenSaveGame.h"
#include "Player/PlayerKillScore.h"
#include "Roguelike/DungeonAugmentComponent.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunTypes.h"
#include "Roguelike/ExpeditionRuneState.h"
#include "Roguelike/ExpeditionQuests.h"
#include "ExpeditionCheckpointSave.generated.h"

USTRUCT()
struct FCheckpointAugments
{
    GENERATED_BODY()
    UPROPERTY()
    FDungeonAugmentView View;
    UPROPERTY()
    TSet<FName> RoomReceipts;
    UPROPERTY()
    TSet<FName> CommissionRooms;
    UPROPERTY()
    TArray<FDungeonAugmentRule> PendingRules;
    UPROPERTY()
    TArray<FDungeonAugmentRule> OwnedRules;
    UPROPERTY()
    int32 ClearedCount = 0;
    UPROPERTY()
    int32 PreviousFloorClears = 0;
    UPROPERTY()
    int32 NormalKills = 0;
    UPROPERTY()
    int32 EliteKills = 0;
    UPROPERTY()
    float OfferRetrySeconds = -1.f;
    UPROPERTY()
    uint32 ChoiceSeed = 0;
    UPROPERTY()
    bool bRetryWithoutFireAfterglow = false;
    UPROPERTY()
    bool bSuppressFireAfterglowForOffer = false;
    UPROPERTY()
    bool bHasRerolled = false;
};

USTRUCT()
struct FCheckpointMember
{
    GENERATED_BODY()
    UPROPERTY()
    FGuid Character;
    UPROPERTY()
    FString LastDown;
    UPROPERTY()
    FString AvatarClass;
    UPROPERTY()
    FTransform Spawn;
    UPROPERTY()
    float Health = 0.f;
    UPROPERTY()
    float Mana = 0.f;
    UPROPERTY()
    TArray<uint8> Progress;
    // 快捷栏按实际能力身份恢复，包括换装时临时让出槽位的角色技能。
    UPROPERTY()
    TMap<FGameplayTag, FGameplayTag> ActualSlots;
    UPROPERTY()
    TMap<FGameplayTag, FGameplayTag> WeaponStatuses;
    UPROPERTY()
    FBackpackSnapshot Inventory;
    UPROPERTY()
    TMap<FPrimaryAssetId, int32> Consumptions;
    UPROPERTY()
    FDungeonEconomyAccount Economy;
    UPROPERTY()
    FPlayerKillCheckpoint Kills;
    UPROPERTY()
    FCheckpointAugments Augments;
    UPROPERTY()
    FExpeditionRuneState Runes;
    UPROPERTY()
    FExpeditionQuestProgress Quests;
};

USTRUCT()
struct FCheckpointPickup
{
    GENERATED_BODY()
    UPROPERTY()
    FPrimaryAssetId Item;
    UPROPERTY()
    int32 Quantity = 0;
    UPROPERTY()
    FGuid Instance;
    UPROPERTY()
    FEquipmentRollData Roll;
    UPROPERTY()
    FTransform Transform;
    UPROPERTY()
    bool bForceInteract = false;
    UPROPERTY()
    bool bSoul = false;
};

USTRUCT()
struct FCheckpointGround
{
    GENERATED_BODY()
    UPROPERTY()
    TArray<FPendingSharedLoot> Pending;
    UPROPERTY()
    TArray<FCheckpointPickup> Pickups;
    UPROPERTY()
    TSet<FName> RewardedRooms;
    UPROPERTY()
    TMap<FName, int32> EntranceSamples;
    UPROPERTY()
    int32 NextPending = 0;
    UPROPERTY()
    float RetrySeconds = 0.f;
};

UCLASS()
class UExpeditionCheckpointSave : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY()
    int32 Format = 0;
    UPROPERTY()
    FGuid Expedition;
    UPROPERTY()
    int32 Floor = 0;
    UPROPERTY()
    TArray<FPrimaryAssetId> OfferItems;
    UPROPERTY()
    TArray<int32> OfferPrices;
    UPROPERTY()
    FString LayoutDigest;
    // 换层时仍从来源层核对报价，不能用下一层的新委托解释同名房间。
    UPROPERTY()
    FExpeditionFloorEvent FloorEvent;
    UPROPERTY()
    FString ProfilePath;
    UPROPERTY()
    int32 Seed = 0;
    UPROPERTY()
    FName SafeRoom;
    UPROPERTY()
    FName CartographerRoom;
    UPROPERTY()
    EDungeonRunPhase Phase = EDungeonRunPhase::Loading;
    UPROPERTY()
    TArray<FDungeonRoomProgress> Rooms;
    UPROPERTY()
    TMap<FName, FDungeonChestReceipt> Treasure;
    UPROPERTY()
    TArray<FCheckpointMember> Members;
    UPROPERTY()
    FCheckpointGround Ground;
    UPROPERTY()
    int32 ActorSequence = 0;
    UPROPERTY()
    int32 SpawnSequence = 0;
    UPROPERTY()
    int32 NormalGroupSequence = 0;
    UPROPERTY()
    int32 TotalNormalCount = 0;
};
