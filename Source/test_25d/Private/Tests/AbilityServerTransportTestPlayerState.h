// 调用链：服务器技能测试 → 原 ASC 输入 → 将出站客户端激活与测试送入的预测请求隔开。
#pragma once

#include "Player/MyPlayerState.h"
#include "AbilityServerTransportTestPlayerState.generated.h"

/** 用于只有服务器半边的技能测试。继续使用 PlayerState 创建的正式 ASC、属性和配方组件。 */
UCLASS(NotPlaceable, Transient)
class AAbilityServerTransportTestPlayerState : public AMyPlayerState
{
    GENERATED_BODY()

public:
    // 测试持有者为远程控制器时，客户端激活 RPC 等待测试显式送入响应；其他调用按引擎规则分发。
    virtual int32 GetFunctionCallspace(UFunction* Function, FFrame* Stack) override;
};
