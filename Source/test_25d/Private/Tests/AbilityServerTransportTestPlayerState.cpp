// 调用链：GAS 出站 ClientTryActivateAbility → 测试 PlayerState 判定调用空间 → 测试脚本送入有预测键的服务器请求。
#include "AbilityServerTransportTestPlayerState.h"

#include "AbilitySystemComponent.h"
#include "UObject/Class.h"
#include "UObject/Script.h"

// Standalone 世界会在本地执行 Client RPC。这个夹具只有远程持有者的服务器半边，因此不能在本机回环。
int32 AAbilityServerTransportTestPlayerState::GetFunctionCallspace(UFunction* Function, FFrame* Stack)
{
    static const FName ClientActivation(TEXT("ClientTryActivateAbility"));
    if (Function->GetFName() == ClientActivation &&
        Function->GetOwnerClass() == UAbilitySystemComponent::StaticClass() &&
        GetNetMode() == NM_Standalone)
    {
        const auto* ASC = GetAbilitySystemComponent();
        if (ASC && ASC->AbilityActorInfo.IsValid() && !ASC->AbilityActorInfo->IsLocallyControlled())
        {
            return FunctionCallspace::Absorbed;
        }
    }
    return Super::GetFunctionCallspace(Function, Stack);
}
