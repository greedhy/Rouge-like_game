// 调用链：引擎按配置创建资产管理器 → Get 返回当前进程中由 GEngine 持有的实例。

#include "MyAssetManager.h"
UMyAssetManager& UMyAssetManager::Get()
{
    check(GEngine);
    return *CastChecked<UMyAssetManager>(GEngine->AssetManager);
}
