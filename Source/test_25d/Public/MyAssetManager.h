// 调用链：引擎读取资产管理器配置 → 创建并持有实例 → 各个世界共享同一进程内的实例。

#pragma once

#include "CoreMinimal.h"
#include "Engine/AssetManager.h"
#include "MyAssetManager.generated.h"

/** 引擎持有资产管理器，实例不参与角色生命周期或网络复制。 */
UCLASS()
class TEST_25D_API UMyAssetManager : public UAssetManager
{
    GENERATED_BODY()
public:
    static UMyAssetManager& Get();
};
