// 调用链：清场回血的 GAS Cue → 在收到 Cue 的世界附着 Niagara → 0.85 秒内释放组件。
#include "AbilitySystem/DungeonWarmEchoCue.h"

#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "NiagaraComponent.h"
#include "NiagaraFunctionLibrary.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "TimerManager.h"

bool UDungeonWarmEchoCue::OnExecute_Implementation(AActor* Target, const FGameplayCueParameters&) const
{
    auto* Player = Cast<ADungeonPlayerCharacter>(Target);
    if (!IsValid(Player) || Player->GetNetMode() == NM_DedicatedServer || Player->IsDungeonDowned() || !EchoSystem)
    {
        return false;
    }
    auto* Capsule = Player->GetCapsuleComponent();
    auto* World = Player->GetWorld();
    if (!IsValid(Capsule) || !World || World->bIsTearingDown)
    {
        return false;
    }

    const FVector Offset(0.f, 0.f, -Capsule->GetUnscaledCapsuleHalfHeight() + 4.f);
    auto* Visual = UNiagaraFunctionLibrary::SpawnSystemAttached(
        EchoSystem, Capsule, NAME_None, Offset, FRotator::ZeroRotator, FVector(0.7f),
        EAttachLocation::KeepRelativeOffset, true, ENCPoolMethod::None, false);
    if (!IsValid(Visual))
    {
        return false;
    }

    // 只覆盖本次组件的用户参数。共用治疗模板仍保留其他技能自己的调色。
    Visual->SetVariableLinearColor(TEXT("User.Color_Smoke"), FLinearColor(.8f, .32f, .07f, .45f));
    Visual->SetVariableLinearColor(TEXT("User.Color_Sparks1"), FLinearColor(2.5f, 1.22f, .2f, 1.f));
    Visual->SetVariableLinearColor(TEXT("User.Color_Sparks2"), FLinearColor(2.0f, .67f, .11f, 1.f));
    Visual->SetVariableLinearColor(TEXT("User.Color_Spiral1"), FLinearColor(1.6f, .64f, .13f, 1.f));
    Visual->Activate(true);

    // 循环发射器也有确定上限。若角色先销毁或模板自行结束，弱委托自然失效。
    FTimerHandle Expiry;
    World->GetTimerManager().SetTimer(Expiry,
                                      FTimerDelegate::CreateWeakLambda(Visual,
                                                                       [Visual]()
                                                                       {
                                                                           Visual->DestroyComponent();
                                                                       }),
                                      .85f, false);
    return true;
}
