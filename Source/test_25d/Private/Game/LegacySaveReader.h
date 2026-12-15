// 调用链：JsonSaveCodec 识别旧 GVAS → 预检版本表与类名 → UE 恢复版本 → 兼容读取带标签的文本。
#pragma once

#include "CoreMinimal.h"

class USaveGame;

namespace LegacySaveReader
{
    /** 只在内存中加载名单内的旧存档。通过回调复用 JSON 的类型白名单，不直接实例化文件指定的任意类。 */
    USaveGame* Read(const TArray<uint8>& Bytes, TFunctionRef<UClass*(const FString&)> ResolveClass);
} // namespace LegacySaveReader
