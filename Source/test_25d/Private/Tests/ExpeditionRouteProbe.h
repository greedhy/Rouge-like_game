// 联机测试命令 → 本地移动和 GA 输入、服务端拾取请求 → 读取权威房间与客户端表现。
#pragma once

#include "CoreMinimal.h"

class APlayerController;
class FJsonObject;

struct FExpeditionRouteProbe
{
    // 只用于显式启动的隔离双端 Development 探针。
    static bool Execute(APlayerController& Local, const FString& Operation, const FString& Value,
                        FJsonObject& Result, FString& Error);
};
