// 本机所选角色 → 可传输的永久成长值 → 房主按职业目录重建技能 → 本局安全点接管后续状态。
#pragma once
#include "CoreMinimal.h"
#include "Game/PlayerProfession.h"
#include "GameplayTagContainer.h"
#include "ExpeditionCharacterBuild.generated.h"

class UMyGameInstance;
class APlayerCharacter;
class ULoadScreenSaveGame;

/** 技能只传稳定目录键、等级和槽位。可授予的类及能力类型由房主自己的职业目录解析。 */
USTRUCT()
struct FExpeditionKnownSkill
{
    GENERATED_BODY()
    UPROPERTY()
    FGameplayTag Ability;
    UPROPERTY()
    FGameplayTag Slot;
    UPROPERTY()
    FGameplayTag Status;
    UPROPERTY()
    int32 Rank = 1;
};

USTRUCT()
struct FExpeditionCharacterBuild
{
    GENERATED_BODY()
    // 0 标识旧权威日志没有此字段，新出征写 1。未玩过的角色按职业原生默认值初始化。
    UPROPERTY()
    int32 Version = 0;
    UPROPERTY()
    EPlayerProfession Profession = EPlayerProfession::Unselected;
    UPROPERTY()
    bool bNewCharacter = true;
    UPROPERTY()
    int32 Level = 1;
    UPROPERTY()
    int32 XP = 0;
    UPROPERTY()
    int32 AttributePoints = 0;
    UPROPERTY()
    int32 SpellPoints = 0;
    UPROPERTY()
    float Strength = 0.f;
    UPROPERTY()
    float Intelligence = 0.f;
    UPROPERTY()
    float Resilience = 0.f;
    UPROPERTY()
    float Vigor = 0.f;
    UPROPERTY()
    TArray<FExpeditionKnownSkill> Skills;

    /** 只从当前角色的永久槽取值，不读取本局 ASC 的临时装备、刻印或药水加成。 */
    static FExpeditionCharacterBuild FromProfile(const ULoadScreenSaveGame& Profile);
    /** 在权威服务器核对角色职业和每个技能的目录资格，生成原角色初始化接口接受的临时存档。 */
    ULoadScreenSaveGame* Resolve(APlayerCharacter& Pawn, FText& Error) const;
};
