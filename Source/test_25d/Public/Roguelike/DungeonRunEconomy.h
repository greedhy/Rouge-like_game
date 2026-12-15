// 调用链：导演提交局内事务 → 服务器金币账本 → 所属玩家余额快照。
#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "DungeonRunEconomy.generated.h"

class UBackpackComponent;
class UAbilitySystemComponent;
class AMyPlayerState;

// 以本局连接号读写，归档时由适配器将账户挂在稳定的角色 GUID 下。
USTRUCT()
struct FDungeonChestReceipt
{
    GENERATED_BODY()
    UPROPERTY()
    FPrimaryAssetId ItemId;
    UPROPERTY()
    int32 Quantity = 0;
    UPROPERTY()
    int32 Remaining = 0;
};

USTRUCT()
struct FDungeonEconomyAccount
{
    GENERATED_BODY()
    UPROPERTY()
    int32 Balance = 0;
    UPROPERTY()
    bool bAugmentRerolled = false;
    UPROPERTY()
    TSet<FName> ClearedRooms;
    UPROPERTY()
    TSet<FName> PurchasedOffers;
    UPROPERTY()
    TSet<FName> RestedRooms;
    UPROPERTY()
    TMap<FName, FDungeonChestReceipt> Chests;
    // 两层各一张个人收据。房主/客人用各自的角色账户，不消耗普通宝箱次数。
    UPROPERTY()
    TMap<FName, FPrimaryAssetId> BossTrophies;
    UPROPERTY()
    TSet<FName> DeferredTrophyFloors;
};

USTRUCT(BlueprintType)
struct TEST_25D_API FDungeonTransactionResult
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly)
    bool bSucceeded = false;
    UPROPERTY(BlueprintReadOnly)
    int32 Delivered = 0;
    UPROPERTY(BlueprintReadOnly)
    int32 Remaining = 0;
    UPROPERTY(BlueprintReadOnly)
    FString Error;
};

/** Server-only run ledger. The director validates room state and interaction distance. */
UCLASS()
class TEST_25D_API UDungeonRunEconomy : public UObject
{
    GENERATED_BODY()
public:
    virtual UWorld* GetWorld() const override;
    bool Initialize(FGuid RunId);
    bool CreditClear(int32 PlayerId, FName RoomId, int32 Amount);
    int32 GetBalance(int32 PlayerId) const;
    /** 同一局的玩家账本至多记录一笔重抽扣费。 */
    bool SpendAugmentReroll(FGuid RunId, const AMyPlayerState& State, int32 Price);
    FDungeonTransactionResult ClaimChest(int32 PlayerId, FName RewardId, UBackpackComponent* Backpack,
                                         FPrimaryAssetId ItemId, int32 Quantity);
    FDungeonTransactionResult Purchase(int32 PlayerId, FName OfferId, UBackpackComponent* Backpack,
                                       FPrimaryAssetId ItemId, int32 Price);
    FDungeonTransactionResult Rest(int32 PlayerId, FName RoomId, UAbilitySystemComponent* AbilitySystem);
    bool IsPurchased(int32 PlayerId, FName OfferId) const;
    bool HasChestRecord(int32 PlayerId, FName RewardId) const;
    int32 GetChestRemaining(int32 PlayerId, FName RewardId) const;
    bool HasRested(int32 PlayerId, FName RoomId) const;
    /** 导演验证首领、楼层和队员身份后发放一件真实物品，背包已满时可重试。 */
    bool ClaimBossTrophy(int32 PlayerId, int32 Floor, UBackpackComponent* Backpack, FPrimaryAssetId Item);
    bool HasBossTrophy(int32 PlayerId, int32 Floor) const;
    bool IsBossTrophyDeferred(int32 PlayerId, int32 Floor) const;
    /** 成功撤离取两层已预留且未入包的装备，按楼层排序以产生可重放的收据。 */
    TArray<FPrimaryAssetId> GetDeferredTrophies(int32 PlayerId) const;

private:
    friend struct FExpeditionCheckpointAdapter;
    using FChest = FDungeonChestReceipt;
    using FAccount = FDungeonEconomyAccount;
    bool HasAuthority() const;
    bool CanMutate() const;
    bool IsPlayerOwner(int32 PlayerId, const AMyPlayerState* State) const;
    bool IsBackpackOwner(int32 PlayerId, const UBackpackComponent* Backpack) const;
    FGuid CurrentRunId;
    TMap<int32, FAccount> Accounts;
    // Inventory and GAS delegates are synchronous; block nested writes across all accounts.
    bool bBusy = false;
};
