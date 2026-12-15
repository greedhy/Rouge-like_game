// 调用链：次级属性 GE 应用或智力变化 → GAS 聚合器 → 最大法力计算。

#include "AbilitySystem/MMC/MMC_MaxMana.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "SecondaryAttributeLevel.h"

// 持续捕获目标属性，增益移除时仍按实时数值计算。
UMMC_MaxMana::UMMC_MaxMana()
{
    IntelligenceDef.AttributeToCapture = UMyAttributeSet::GetIntelligenceAttribute();
    IntelligenceDef.AttributeSource = EGameplayEffectAttributeCaptureSource::Target;
    IntelligenceDef.bSnapshot = false;
    RelevantAttributesToCapture.Add(IntelligenceDef);
}

// 解析捕获值和来源等级，允许换图期间原角色已退出世界。
float UMMC_MaxMana::CalculateBaseMagnitude_Implementation(const FGameplayEffectSpec& Spec) const
{
    //gather tag from source and target
    const FGameplayTagContainer* SourceTags = Spec.CapturedSourceTags.GetAggregatedTags();
    const FGameplayTagContainer* TargetTags = Spec.CapturedTargetTags.GetAggregatedTags();
    FAggregatorEvaluateParameters EvaluationParameters;
    EvaluationParameters.SourceTags = SourceTags;
    EvaluationParameters.TargetTags = TargetTags;

    float Intelligence = 0.f;
    GetCapturedAttributeMagnitude(IntelligenceDef, Spec, EvaluationParameters, Intelligence);
    Intelligence = FMath::Max(Intelligence, 0.f);

    const int32 PlayerLevel = SecondaryAttributeLevel::Resolve(Spec.GetContext());

    return 50 + Intelligence * 10 + PlayerLevel * 10.f;
}
