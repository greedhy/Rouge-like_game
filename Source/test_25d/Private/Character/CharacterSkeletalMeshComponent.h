// 调用链：角色组件注册或更新附件 → 查询骨骼挂点 → UE 将变换转换到调用方要求的坐标空间。
#pragma once

#include "Components/SkeletalMeshComponent.h"
#include "CharacterSkeletalMeshComponent.generated.h"

/** 角色与武器共用的网格组件。挂接关系由 UE 管理，骨骼资产可随角色配置或换装更新。 */
UCLASS()
class UCharacterSkeletalMeshComponent : public USkeletalMeshComponent
{
    GENERATED_BODY()

public:
    // 当前无骨骼时使用组件变换。资源就绪后由引擎解析原挂点，支持骨骼和 Socket。
    virtual FTransform GetSocketTransform(FName InSocketName, ERelativeTransformSpace TransformSpace) const override;
};
