// 调用链：本机确认选角 → 读取已占用的角色槽 → 备份并迁移旧角色 → 模式选择。

#pragma once

#include "CoreMinimal.h"

class ULoadScreenSaveGame;

struct TEST_25D_API FLocalCharacterIdentity
{
    /** 返回可进入游戏的持久角色。预览不调用本函数，失败时 OutError 给出可显示的原因。 */
    static ULoadScreenSaveGame* ResolveForPlay(const FString& SlotName, int32 UserIndex, FText& OutError);
};
