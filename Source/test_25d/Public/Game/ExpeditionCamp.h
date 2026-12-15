// 营地对话读取所选角色的勘测图；权威救援经所属客户端确认后，在该角色的本机档案登记。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "ExpeditionCamp.generated.h"

class UMyGameInstance;

/** 营地成长的独立记录。旧角色槽及背包的检查点写入不会覆盖已找回的人物。 */
UCLASS()
class TEST_25D_API UExpeditionCampSave : public USaveGame
{
    GENERATED_BODY()

public:
    UPROPERTY(SaveGame)
    int32 FormatVersion = 1;

    UPROPERTY(SaveGame)
    FGuid CharacterId;

    // 初版在绘图师首次获救时建立档案。勘测图仅记录布局种子，敌人和战利品仍按本局生成。
    UPROPERTY(SaveGame)
    int32 CartographerLayoutSeed = 0;
    // 旧格式只包含勘测图，等价于已找回绘图师。首次救援所在远征用于区分同一局和下一局。
    UPROPERTY(SaveGame)
    TMap<FName, FGuid> RescueOrigins;
    UPROPERTY(SaveGame)
    TArray<FPrimaryAssetId> SmithPatterns;
    UPROPERTY(SaveGame)
    bool bTrackFireBoltChain = false;
    /** 导师手册中的一个稳定条目，仅影响本人提示。旧法师档的布尔收藏在读取时映射为逐跳。 */
    UPROPERTY(SaveGame)
    FName TrackedBuild;
};

namespace ExpeditionCamp
{
    /** 读取当前角色已勘测的地形。尚未获救返回 false 和空错误，读取失败给出可展示的信息。 */
    TEST_25D_API bool FindChart(const UMyGameInstance& Game, int32& OutSeed, FText& OutError);

    /** 仅由所属本机处理救援结果。首次写入决定勘测图，重复送达返回成功并保留首次地形。 */
    TEST_25D_API bool RecordCartographerRescue(const UMyGameInstance& Game, int32 LayoutSeed, FText& OutError,
                                               FGuid Expedition = {});
    /** 读取所属角色岗位；可选排除同一远征刚完成的前置，以免一局跳过初期任务。 */
    TEST_25D_API bool HasResident(const UMyGameInstance& Game, FName Resident, FText& Error, FGuid BeforeRun = {});
    /** 使用已经读出的营地快照判断岗位，兼容只保存勘测图的旧档。 */
    TEST_25D_API bool HasResident(const UExpeditionCampSave* Record, FName Resident, FGuid BeforeRun = {});
    /** 从房主授权的任务回执登记归来；已有解锁可安全重放，前置必须来自较早的远征。 */
    TEST_25D_API bool RecordRescue(const UMyGameInstance& Game, FName Resident, FGuid Expedition, FText& Error);
    /** 读取并按预期旧字节修改现有营地档。调用者的变更函数返回 false 表示拒绝整个事务。 */
    TEST_25D_API bool UpdateResidentServices(const UMyGameInstance& Game,
        TFunctionRef<bool(UExpeditionCampSave&, FText&)> Change, FText& Error);
    TEST_25D_API const UExpeditionCampSave* ReadServices(const UMyGameInstance& Game, FText& Error);
    /** 营地重连、终局交付均先补送该成员已获的永久资格。与输赢和物品弃领奖励各自独立。 */
    TEST_25D_API bool DeliverResidents(const UMyGameInstance& Game, FGuid Expedition, FGuid CharacterId,
                                       int32 SurveySeed, const TArray<FName>& Residents, FText& Error);
}
