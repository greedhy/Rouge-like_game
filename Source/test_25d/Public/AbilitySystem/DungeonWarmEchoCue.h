// 调用链：GAS 瞬时 Cue → 客户端生成角色身上的暖色 Niagara → 到期回收。
#pragma once

#include "GameplayCueNotify_Static.h"
#include "DungeonWarmEchoCue.generated.h"

class UNiagaraSystem;

/** 守炉火种的瞬时表现，由项目 Cue 资产指定 Niagara 模板。 */
UCLASS()
class UDungeonWarmEchoCue : public UGameplayCueNotify_Static
{
    GENERATED_BODY()

protected:
    /** 在有效本地角色脚下播放一次，专用服务器跳过渲染。 */
    virtual bool OnExecute_Implementation(AActor* Target, const FGameplayCueParameters& Parameters) const override;

    UPROPERTY(EditDefaultsOnly, Category = "Warm Echo")
    TObjectPtr<UNiagaraSystem> EchoSystem;
};
