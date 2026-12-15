// 调用链：地区配置 → 房主冻结本层或下一层配方 → 日志及复制清单 → 各端装配/服务器遭遇。
#pragma once

#include "CoreMinimal.h"
#include "Roguelike/ExpeditionQuestEvents.h"
#include "ExpeditionFloorContent.generated.h"

class UDungeonGenerationProfile;
class UDungeonRunProfile;
class AEnemyCharacter;
struct FDungeonLayout;

/** 名单使用遭遇 DA 中的普通怪 ID，顺序和重复次数决定本波席位的轮换；每个席位走原刷怪/池通路。 */
USTRUCT(BlueprintType)
struct TEST_25D_API FExpeditionFormation
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName RegionId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName Id;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText Name;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText Tactic;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FName> Opening;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FName> Reinforcements;
    /** 每个地区的一份悬赏编队用于可选支路。同房队员一次性获得额外局内金币。 */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (ClampMin = "0", ClampMax = "500"))
    int32 BountyCoins = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta = (ClampMin = "1", ClampMax = "3"))
    float NormalHealthScale = 1.f;
};

/** 所有字段均为值或稳定资产引用。配置变更只影响尚未选定的楼层。 */
USTRUCT(BlueprintType)
struct TEST_25D_API FExpeditionFloorContent
{
    GENERATED_BODY()

    /** 旧记录及直接进入地图时为 0，此时按地图原有布局及摘要恢复。 */
    UPROPERTY()
    int32 Version = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TSoftObjectPtr<UDungeonGenerationProfile> GenerationProfile;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TSoftObjectPtr<UDungeonRunProfile> EncounterProfile;
    /** 0 保留生成 DA 自身范围；固定数量只应用于世界私有副本。 */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0", ClampMax="12"))
    int32 MainRooms = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0", ClampMax="6"))
    int32 SideRooms = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0", ClampMax="3"))
    int32 Branches = 0;

    /** 主路线和悬赏支路使用已有 Theme.* 美术；关底仍保留守关专用主题。 */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName RouteTheme;
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName BountyTheme;
    /** 仅在已开放的绘图师悬赏勘测中为真，由首层冻结，转层和读档继续继承。 */
    UPROPERTY()
    bool bVeteranBounty = false;

    /** 选定楼层时将守关与普通房配置快照写入房主日志；局内各端随后使用同一清单。 */
    UPROPERTY()
    TSoftClassPtr<AEnemyCharacter> GuardianClass;
    UPROPERTY()
    float GuardianHealthScale = 1.f;
    UPROPERTY()
    int32 GuardCount = 0;
    UPROPERTY()
    TArray<FExpeditionFormation> Formations;

    /** 同一层重开使用日志里的目录。旧档为空时不改变房间、宝箱和摘要。 */
    UPROPERTY()
    TArray<FExpeditionEventReward> EventCatalog;

    /** 权威导演装载时复查每波引用及健康倍率，配置错误返回资源 ID。 */
    bool ValidateFormations(const UDungeonRunProfile& Profile, FString& Error) const;
    /** 依据已冻结的拓扑选可选精英房，缺少精英时选支路的战斗房。 */
    int32 FindBountyRoom(const FDungeonLayout& Layout) const;
    /** 相同楼层的导演和两端 HUD 按同一名单与房号选择编队，旧记录返回空。 */
    const FExpeditionFormation* FindFormation(const FDungeonLayout& Layout, int32 Room) const;
    /** 摘要加入会改变战斗或收益的字段，并保持第一版配方原有摘要。 */
    void AppendEncounterDigest(FString& Canonical) const;
};
