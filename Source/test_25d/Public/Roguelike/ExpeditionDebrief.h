// 导演决定终局时对照三张清单，随房主决定保存；所属角色在营地查看当次变动。
#pragma once
#include "CoreMinimal.h"
#include "Backpack/BackpackPersistence.h"
#include "ExpeditionDebrief.generated.h"

class UBackpackItemDefinitions;

USTRUCT()
struct FExpeditionDebriefLine
{
    GENERATED_BODY()
    UPROPERTY()
    FPrimaryAssetId Item;
    UPROPERTY()
    FString Label;
    UPROPERTY()
    int32 Retained = 0;
    UPROPERTY()
    int32 Gained = 0;
    UPROPERTY()
    int32 Lost = 0;
    UPROPERTY()
    int32 Spent = 0;
};

/** 战报只用于显示。物品交付仍对完整实例、词条及背包装备快照校验并去重。 */
USTRUCT()
struct TEST_25D_API FExpeditionDebrief
{
    GENERATED_BODY()
    UPROPERTY()
    int32 Floor = 0;
    UPROPERTY()
    FName Room;
    UPROPERTY()
    bool bFinalGuardian = false;
    UPROPERTY()
    bool bDefeated = false;
    /** 只展示该局基础奖励，不能凭战报领取。 */
    UPROPERTY()
    int32 QuestMarks = 0;
    /** 已知最近一次倒地，旧战报或全程未倒地时为空。 */
    UPROPERTY()
    FString LastDown;
    UPROPERTY()
    TArray<FExpeditionDebriefLine> Items;
    static FExpeditionDebrief Build(int32 Floor, FName Room, bool bFinalGuardian, const FBackpackSnapshot& Baseline,
                                    const FBackpackSnapshot& Working, const FBackpackSnapshot& Returned,
                                    const FBackpackSnapshot& Protected, const UBackpackItemDefinitions* Catalog);
    FString Describe() const;
};
