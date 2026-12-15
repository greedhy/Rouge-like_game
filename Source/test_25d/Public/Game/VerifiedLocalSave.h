// 调用链：角色/背包/营地/远征持久层 → 加载实际槽位字节 → JSON 编解码 → 核对旧版本并在同目录原子发布。

#pragma once

#include "CoreMinimal.h"

class USaveGame;

/** Windows 文件型 SaveGame 的条件提交。由本机存档拥有者在游戏线程同步调用。 */
struct TEST_25D_API FVerifiedLocalSave
{
    /** 仅用于原件备份和成员密钥等原始字节槽，保留 UE 的 .sav 路径及字节格式。 */
    static bool Write(const FString& SlotName, int32 UserIndex, const TArray<uint8>& Data,
                      const TArray<uint8>* ExpectedPreviousBytes, FText& OutError);

    /** 空预期表示仅创建。更新提供实际读到的完整旧字节，首次从 .sav 升级时保留原件。 */
    static bool WriteJson(const FString& SlotName, int32 UserIndex, const TArray<uint8>& Data,
                          const TArray<uint8>* ExpectedPreviousBytes, FText& OutError);

    /** 读取当前主档的原始字节供条件提交使用。只有尚无 JSON 主档和备份的槽才尝试 .sav。 */
    static bool LoadDataFromSlot(TArray<uint8>& OutSaveData, const FString& SlotName, int32 UserIndex);

    /** 根据槽位格式解码，损坏或版本不兼容时返回空，不会自动回滚到旧收据。 */
    static USaveGame* LoadGameFromSlot(const FString& SlotName, int32 UserIndex);

    /** 便捷入口使用本次保存开始时的槽位字节做条件提交。跨操作的读改写事务应直接用 WriteJson。 */
    static bool SaveGameToSlot(USaveGame* SaveGameObject, const FString& SlotName, int32 UserIndex);

    /** 损坏或仅剩备份的槽仍算占用，避免选角流程误创建或覆盖。 */
    static bool DoesSaveGameExist(const FString& SlotName, int32 UserIndex);

    /** 整套预检只报告未发布或无法确认的暂存记录，禁止据此清除暂存或自动恢复。 */
    static bool HasPendingWrite(const FString& SlotName);

    /** 依固定次序锁定一组源槽。回调可读取这些槽并向独立的目标槽发布，禁止在回调内重写源槽。 */
    static bool WithLockedSources(const TArray<FString>& Slots, TFunctionRef<bool()> ReadAndPublish, FText& Error);

    /** 显式删除同一槽的主档、旧格式原件和上一版，不扫描其他槽位。 */
    static bool DeleteGameInSlot(const FString& SlotName, int32 UserIndex);

    /** 仅读取并校验 .json.bak，不替换主档、恢复角色或重放历史结算。 */
    static bool LoadJsonBackup(const FString& SlotName, int32 UserIndex, TArray<uint8>& OutBytes, FText& OutError);

    /** 核对界面区分不存在和损坏的上一版。只解码一次，不会向正常读档通路提供回退数据。 */
    static const USaveGame* InspectJsonBackup(const FString& SlotName, int32 UserIndex, bool& bExists);
};
