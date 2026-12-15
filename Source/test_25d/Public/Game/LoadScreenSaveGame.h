// 调用链：选角菜单 → GameMode 创建/读取角色槽。远征收据与营地兑换由 CharacterInventoryStore 同档提交。

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "GameplayTagContainer.h"
#include "Backpack/BackpackPersistence.h"

#include "Game/PlayerProfession.h"
#include "Roguelike/ExpeditionOutcome.h"
#include "Roguelike/ExpeditionQuests.h"
#include "Roguelike/ExpeditionQuestEvents.h"
#include "LoadScreenSaveGame.generated.h"

/**
 * 
 */
class UGameplayAbility;
UENUM(BlueprintType)
enum ESaveSlotStatus
{
    Vacant,
    EnterName,
    Taken
};

USTRUCT()
struct FSavedActor
{
    GENERATED_BODY()

    UPROPERTY()
    FName ActorName = FName();

    UPROPERTY()
    FTransform Transform = FTransform();

    // Serialized variables from the Actor - only those marked with SaveGame specifier
    UPROPERTY()
    TArray<uint8> Bytes;
};

inline bool operator==(const FSavedActor& Left, const FSavedActor& Right)
{
    return Left.ActorName == Right.ActorName;
}

USTRUCT()
struct FSavedMap
{
    GENERATED_BODY()

    UPROPERTY()
    FString MapAssetName = FString();

    UPROPERTY()
    TArray<FSavedActor> SavedActors;
};

USTRUCT(BlueprintType)
struct FSavedAbility
{
    GENERATED_BODY()

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "ClassDefaults")
    TSubclassOf<UGameplayAbility> GameplayAbility;

    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite)
    FGameplayTag AbilityTag = FGameplayTag();

    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite)
    FGameplayTag AbilityStatus = FGameplayTag();

    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite)
    FGameplayTag AbilitySlot = FGameplayTag();

    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite)
    FGameplayTag AbilityType = FGameplayTag();

    UPROPERTY(EditDefaultsOnly, BlueprintReadWrite)
    int32 AbilityLevel = 1;
};

inline bool operator==(const FSavedAbility& Left, const FSavedAbility& Right)
{
    return Left.AbilityTag.MatchesTagExact(Right.AbilityTag);
}

/** 一次远征终局已向本角色交付的内容，供房主重发时核对而不再发放。 */
USTRUCT()
struct FCharacterInventoryReceipt
{
    GENERATED_BODY()

    UPROPERTY(SaveGame)
    int64 BaselineGeneration = 0;

    /** 旧收据缺少此字段，读取默认值 Active 时按旧回执字段核对。新提交必须记录具体终局。 */
    UPROPERTY(SaveGame)
    EExpeditionOutcome Outcome = EExpeditionOutcome::Active;

    UPROPERTY(SaveGame)
    FString SnapshotDigest;
    /** -1 对应早期不处理元素球的回执；重送须与首次决定一致。 */
    UPROPERTY(SaveGame)
    int32 ReturnedOrbs = INDEX_NONE;
    /** 本次撤离的原始委托完成集合，旧收据为空。商店消费只改变账户，不能改写这份重送依据。 */
    UPROPERTY(SaveGame)
    uint8 QuestMask = 0;
    /** 原始事件凭证与角色余额分开。补发必须逐项相同，旧角色档缺省为空。 */
    UPROPERTY(SaveGame)
    FExpeditionEventReward EventReward;
    /** 原始待领清单不可改，以便核对重发收据。领取只更新位掩码，不再授予相同序号。 */
    UPROPERTY(SaveGame)
    TArray<FPrimaryAssetId> PendingTrophies;
    UPROPERTY(SaveGame)
    uint8 ClaimedTrophyMask = 0;

    /** 客人离线放弃时应用最近已确认的带入物消耗；崩溃重进后仍按放弃关闭票据。 */
    UPROPERTY(SaveGame)
    bool bOfflineForfeit = false;
    /** -1 是旧收据，0 是其他结局，1 为最终守关撤离。导入后、关票前断电可凭本字段补回资格。 */
    UPROPERTY(SaveGame)
    int8 FinalGuardianState = -1;
};

UCLASS()
class TEST_25D_API ULoadScreenSaveGame : public USaveGame
{
    GENERATED_BODY()
public:
    // 新建角色时随槽首次写盘；旧槽只在本机玩家确认选角时备份并补上身份。
    UPROPERTY(SaveGame)
    FGuid CharacterId;

    // 0 表示历史档或新角色尚未保存联合快照，保留职业的初始背包容量。
    UPROPERTY(SaveGame)
    int64 InventoryGeneration = 0;
    /** 与联合库存共享一次写入和代次，旧角色默认为零。 */
    UPROPERTY(SaveGame)
    int32 ElementOrbs = 0;

    /** 本角色的印记、跨局进度与补给许可。与元素球和已交付收据共用库存代次。 */
    UPROPERTY(SaveGame)
    FExpeditionQuestAccount QuestAccount;

    UPROPERTY(SaveGame)
    FBackpackSnapshot Inventory;

    /** 本机营地的紧凑仓库，与随身库存共用代次。远征带入与服务器工作快照不包含这些物品。 */
    UPROPERTY(SaveGame)
    TArray<FBackpackSnapshotSlot> CampVault;

    // 认领旧背包时与快照同次提交；往后即使背包再次清空亦不能重复领取。
    UPROPERTY(SaveGame)
    FString ClaimedLegacyInventory;

    UPROPERTY(SaveGame)
    TMap<FGuid, FCharacterInventoryReceipt> InventoryExtractionReceipts;

    UPROPERTY()
    FString SlotName = FString();

    UPROPERTY()
    int32 SlotIndex = 0;

    UPROPERTY()
    FString PlayerName = FString("Default Name");

    UPROPERTY()
    EPlayerProfession Profession = EPlayerProfession::Mage;

    UPROPERTY()
    FString MapName = FString("Default Map Name");

    UPROPERTY()
    FString MapAssetName = FString("Default Map Asset Name");

    UPROPERTY()
    FName PlayerStartTag;

    UPROPERTY()
    TEnumAsByte<ESaveSlotStatus> SaveSlotStatus = Vacant;

    UPROPERTY()
    bool bFirstTimeLoadIn = true;

    /* Player */

    UPROPERTY()
    int32 PlayerLevel = 1;

    UPROPERTY()
    int32 XP = 0;

    UPROPERTY()
    int32 SpellPoints = 0;

    UPROPERTY()
    int32 AttributePoints = 0;

    UPROPERTY()
    float Strength = 0;

    UPROPERTY()
    float Intelligence = 0;

    UPROPERTY()
    float Resilience = 0;

    UPROPERTY()
    float Vigor = 0;

    /* Abilities */

    UPROPERTY()
    TArray<FSavedAbility> SavedAbilities;

    UPROPERTY()
    TArray<FSavedMap> SavedMaps;

    FSavedMap GetSavedMapWithMapName(const FString& InMapName);
    bool HasMap(const FString& InMapName);
};
