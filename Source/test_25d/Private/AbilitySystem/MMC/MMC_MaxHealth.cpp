// 调用链：次级属性 GE 应用或体力变化 → GAS 聚合器 → 最大生命计算。

#include "AbilitySystem/MMC/MMC_MaxHealth.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "SecondaryAttributeLevel.h"

// 持续捕获目标属性，增益移除时仍按实时数值计算。
UMMC_MaxHealth::UMMC_MaxHealth()
{
    VigorDef.AttributeToCapture = UMyAttributeSet::GetVigorAttribute();
    VigorDef.AttributeSource = EGameplayEffectAttributeCaptureSource::Target;
    VigorDef.bSnapshot = false;
    RelevantAttributesToCapture.Add(VigorDef);
}

// 解析捕获值和来源等级，允许换图期间原角色已退出世界。
float UMMC_MaxHealth::CalculateBaseMagnitude_Implementation(const FGameplayEffectSpec& Spec) const
{
    //gather tag from source and target
    const FGameplayTagContainer* SourceTags = Spec.CapturedSourceTags.GetAggregatedTags();
    const FGameplayTagContainer* TargetTags = Spec.CapturedTargetTags.GetAggregatedTags();
    FAggregatorEvaluateParameters EvaluationParameters;
    EvaluationParameters.SourceTags = SourceTags;
    EvaluationParameters.TargetTags = TargetTags;

    float Vigor = 0.f;
    GetCapturedAttributeMagnitude(VigorDef, Spec, EvaluationParameters, Vigor);
    Vigor = FMath::Max(Vigor, 0.f);

    const int32 PlayerLevel = SecondaryAttributeLevel::Resolve(Spec.GetContext());

    return 80.f + Vigor * 2.5f + PlayerLevel * 10.f;
}
