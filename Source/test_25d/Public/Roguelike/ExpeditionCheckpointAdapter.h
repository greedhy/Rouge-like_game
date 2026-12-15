// 房主导演在安全点采集本层，在相同布局的新世界恢复后才开放行动。
#pragma once

#include "CoreMinimal.h"
#include "UObject/PrimaryAssetId.h"

class ADungeonRunDirector;
struct FBackpackSnapshot;
struct FExpeditionFloorCheckpoint;
struct FExpeditionPersonalCheckpoint;
class UExpeditionJournal;

namespace ExpeditionCheckpoint
{
    /** 按带入槽位顺序扣除已用数量。战斗结算、离线保护和大厅核对必须使用同一扣减规则。 */
    TEST_25D_API FBackpackSnapshot MakeProtectedReturn(const FBackpackSnapshot& Original,
                                                      const TMap<FPrimaryAssetId, int32>& Consumed,
                                                      bool* bAllAccounted = nullptr);
    /** 菜单只核对快照内部与日志的一致性。不会创建地图、生成角色或实际恢复安全点。 */
    TEST_25D_API bool CheckSavedPoint(const UExpeditionJournal& Journal, const FExpeditionFloorCheckpoint& Point);
    /** 原房主核对已提交的安全点，按成员 GUID 重新验证带入物余量，绝不向客人发整队快照。 */
    TEST_25D_API bool ReadPersonalCheckpoint(const UExpeditionJournal& Journal, FGuid Character,
                                             FExpeditionPersonalCheckpoint& Out, FText& Error);
    /** 仅安全阶段可发布。任一领域无法完整采集时清空输出并返回诊断。 */
    TEST_25D_API bool Capture(ADungeonRunDirector& Director, FName SafeRoom, TArray<uint8>& Out, FText& Error);
    /** 仅用于刚初始化、玩家已绑定的世界。失败由调用方终止此次恢复，保留旧检查点。 */
    TEST_25D_API bool Restore(ADungeonRunDirector& Director, const TArray<uint8>& Data, FText& Error);
    /** 从刚完成的上一层继承成员投影；新层布局、实物和每房交互从入口独立开始。 */
    TEST_25D_API bool RestoreForNextFloor(ADungeonRunDirector& Director, const TArray<uint8>& PriorFloor, FText& Error);
} // namespace ExpeditionCheckpoint
