// 调用链：角色、营地、远征或背包服务 → 本编解码器 → VerifiedLocalSave 条件提交。安全点也复用同一格式。
#pragma once

#include "CoreMinimal.h"

class USaveGame;

/** 在游戏线程处理本机持久数据。只允许项目登记的存档类型，不负责选择槽位或执行奖励事务。 */
struct TEST_25D_API FJsonSaveCodec
{
    static constexpr int32 MaxBytes = 64 * 1024 * 1024;

    /** 输出 UTF-8 JSON。遇到未支持的持久字段时整份失败，不能静默丢掉数据。 */
    static bool Encode(const USaveGame& Object, TArray<uint8>& Bytes, FText& Error);

    /** 读取完整 JSON，或由 UE 加载历史 GVAS。调用方仍须验证角色身份、业务版本与库存等约束。 */
    static USaveGame* Decode(const TArray<uint8>& Bytes, FText& Error);

    /** 用于已有专门错误文案的入口。 */
    static USaveGame* Decode(const TArray<uint8>& Bytes);
};
