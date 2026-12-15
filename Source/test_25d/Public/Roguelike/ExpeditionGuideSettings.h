// 调用链：项目设置读取 Game 配置 → 营地按开放地区展示目标和居民 → 地牢 HUD 按房型取同一套名称。
#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Game/PlayerProfession.h"
#include "Roguelike/DungeonGenerationTypes.h"
#include "Roguelike/ExpeditionFloorContent.h"
#include "ExpeditionGuideSettings.generated.h"

class AEnemyCharacter;

/** 以生成器已有的房型为键。标签供小地图使用，说明供出征前做路线选择。 */
USTRUCT(BlueprintType)
struct FExpeditionRoomNote
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EDungeonRoomRole Role = EDungeonRoomRole::Combat;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText Label;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (MultiLine = true))
    FText Advice;
};

/** 职业提示只针对已选职业展示，部署建议和组队建议共用同一条可编辑资料。 */
USTRUCT(BlueprintType)
struct FExpeditionProfessionAdvice
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EPlayerProfession Profession = EPlayerProfession::Unselected;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (MultiLine = true))
    FText Combat;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (MultiLine = true))
    FText Party;
};

/** 按职业与楼层从真实物品目录选择关底赏格，备用补给在装备定义缺失时使用。 */
USTRUCT(BlueprintType)
struct FExpeditionBossTrophy
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (ClampMin = "1", ClampMax = "2"))
    int32 Floor = 1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EPlayerProfession Profession = EPlayerProfession::Unselected;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName Equipment;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName Fallback;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText RouteHint;
};

/** 手册中的地区与守关目标。开放标记控制线索发布，实际旅行和首领生成仍由权威关卡流程决定。 */
USTRUCT(BlueprintType)
struct FExpeditionRegionGuide
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName RegionId;

    /** 0 是通用指南；正式远征按真实楼层选择守关遭遇。 */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 FloorNumber = 0;
    /** 选填生成与遭遇 DA；两者为空时采用地图上的既有资产。 */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FExpeditionFloorContent Content;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TSoftClassPtr<AEnemyCharacter> GuardianClass;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin=".1"))
    float GuardianHealthScale = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0", ClampMax="6"))
    int32 GuardCount = 2;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText Title;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bPublished = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (MultiLine = true))
    FText Objective;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText Guardian;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<EDungeonRoomRole> RoomRoles;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName NextRegionId;
};

/** 居民的首次任务与回营服务共用一个定义。归属和解锁从当前角色的存档读取。 */
USTRUCT(BlueprintType)
struct FExpeditionResidentGuide
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName ResidentId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName RegionId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName RequiredResidentId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EDungeonRoomRole RescueRoom = EDungeonRoomRole::Combat;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bPublished = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText Name;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (MultiLine = true))
    FText RescueHint;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (MultiLine = true))
    FText ServiceHint;
};

/** 常驻只读定义由引擎的配置默认对象持有；不在此存放个人任务进度或复制玩家数据。 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "远征地区与营地手册"))
class TEST_25D_API UExpeditionGuideSettings : public UDeveloperSettings
{
    GENERATED_BODY()

public:
    UPROPERTY(Config, EditAnywhere, Category = "地区", meta = (TitleProperty = "RegionId"))
    TArray<FExpeditionRegionGuide> Regions;

    UPROPERTY(Config, EditAnywhere, Category = "地区遭遇", meta = (TitleProperty = "Name"))
    TArray<FExpeditionFormation> Encounters;

    /** 可用行及其顺序决定支路事件的选项。改动只作用于之后新建的楼层。 */
    UPROPERTY(Config, EditAnywhere, Category = "支路委托", meta = (TitleProperty = "Id"))
    TArray<FExpeditionEventReward> EventCatalog;

    UPROPERTY(Config, EditAnywhere, Category = "营地居民", meta = (TitleProperty = "ResidentId"))
    TArray<FExpeditionResidentGuide> Residents;

    UPROPERTY(Config, EditAnywhere, Category = "房型", meta = (TitleProperty = "Label"))
    TArray<FExpeditionRoomNote> RoomNotes;

    UPROPERTY(Config, EditAnywhere, Category = "出征指南", meta = (TitleProperty = "Profession"))
    TArray<FExpeditionProfessionAdvice> ProfessionAdvice;

    UPROPERTY(Config, EditAnywhere, Category = "关底奖励", meta = (TitleProperty = "Equipment"))
    TArray<FExpeditionBossTrophy> BossTrophies;

    /** 倒地战报按实际敌人 Blueprint 类或 Mass 类型 DA 的完整路径查表，不加载该资产。 */
    UPROPERTY(Config, EditAnywhere, Category = "战报")
    TMap<FName, FString> DamageSourceNames;

    /** 营地寻宝线索和服务端奖励共用同一份发布规则。 */
    const FExpeditionBossTrophy* FindTrophy(int32 Floor, EPlayerProfession Profession) const;

    /** 按生成清单或地区定义中的房型匹配；缺少定义时由调用者给出通用名称。 */
    const FExpeditionRoomNote* FindRoomNote(EDungeonRoomRole Role) const;

    /** 返回已开放的地区，用于在手册中展示相邻路线。 */
    const FExpeditionRegionGuide* FindPublishedRegion(FName RegionId) const;
    const FExpeditionRegionGuide* FindFloor(int32 Number) const;
    /** 首次进入或投票深入时，冻结已发布地区的配方与结构版本。 */
    bool CaptureFloorContent(int32 Number, FExpeditionFloorContent& Out, bool bVeteranBounty = false) const;

    /** 服务界面按稳定居民 ID 读取其策划说明，未发布时不开放新线索。 */
    const FExpeditionResidentGuide* FindPublishedResident(FName ResidentId) const;
};
