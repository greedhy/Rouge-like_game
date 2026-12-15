// 调用链：权威翻滚/完美判定 → 现有复制 Pawn 的短时广播 → 各客户端在该 Pawn 身上播放特效。
#include "Character/PlayerCharacter.h"
#include "Engine/World.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraSystem.h"
#include "TimerManager.h"

void APlayerCharacter::MulticastDodgeFeedback_Implementation(UNiagaraSystem* Effect, float Seconds)
{
    if (!Effect || GetNetMode() == NM_DedicatedServer || !GetRootComponent())
    {
        return;
    }
    auto* Visual = UNiagaraFunctionLibrary::SpawnSystemAttached(
        Effect, GetRootComponent(), NAME_None, FVector::ZeroVector, FRotator::ZeroRotator,
        EAttachLocation::KeepRelativeOffset, true);
    if (Visual)
    {
        // 动作配置可以使用循环系统。到时销毁自己的组件，演员提前销毁时弱回调自动失效。
        FTimerHandle Timer;
        GetWorldTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(Visual, [Visual]()
        {
            Visual->DestroyComponent();
        }), FMath::Clamp(Seconds, .05f, 2.f), false);
    }
}
