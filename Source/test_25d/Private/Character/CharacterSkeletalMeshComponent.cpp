// 调用链：附件变换更新／技能挂点查询 → 看当前 Skeletal Mesh → 交给 UE 求取挂点或组件变换。
#include "CharacterSkeletalMeshComponent.h"

// 延迟装载和卸下武器都可能短暂没有骨骼。保留附件记录，跳过无资源时必定失败的骨骼查询。
FTransform UCharacterSkeletalMeshComponent::GetSocketTransform(
    FName InSocketName, ERelativeTransformSpace TransformSpace) const
{
    return Super::GetSocketTransform(GetSkinnedAsset() ? InSocketName : NAME_None, TransformSpace);
}
