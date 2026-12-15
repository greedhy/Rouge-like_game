// 调用链：Lua 玩法卡定义 → 服务端冻结候选 → 所属玩家 HUD 读取只读快照。
#pragma once

#include "CoreMinimal.h"
#include "DungeonAugmentTypes.generated.h"

UENUM()
enum class EDungeonAugmentRarity : uint8
{
    Common,
    Rare,
};

USTRUCT()
struct FDungeonAugmentCard
{
    GENERATED_BODY()

    UPROPERTY()
    FName Id;
    UPROPERTY()
    FString Title;
    UPROPERTY()
    FString Description;
    UPROPERTY()
    EDungeonAugmentRarity Rarity = EDungeonAugmentRarity::Common;
};

USTRUCT()
struct FDungeonAugmentCommissionView
{
    GENERATED_BODY()

    UPROPERTY()
    FString Title;
    UPROPERTY()
    int32 Progress = 0;
    UPROPERTY()
    int32 Goal = 0;
};

USTRUCT()
struct FDungeonAugmentView
{
    GENERATED_BODY()

    UPROPERTY()
    FGuid RunId;
    UPROPERTY()
    int32 OfferSerial = 0;
    UPROPERTY()
    int32 RerollCost = 0;
    UPROPERTY()
    TArray<FDungeonAugmentCard> Choices;
    UPROPERTY()
    TArray<FString> OwnedTitles;
    UPROPERTY()
    FString LastTrigger;
    UPROPERTY()
    FDungeonAugmentCommissionView Commission;
};
