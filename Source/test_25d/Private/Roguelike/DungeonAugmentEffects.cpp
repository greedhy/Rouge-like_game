// 调用链：已验证的刻印触发 → 资源恢复/Cue，或正式 FireBolt Spec → 配方编译 → 下次施法快照。
#include "Roguelike/DungeonAugmentEffects.h"

#include "AbilitySystem/Ability/MyFireBolt.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/AbilityExecutionIdentity.h"
#include "AbilitySystem/Unified/AbilityGraphDefinition.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeDeveloperComponent.h"
#include "AbilitySystem/Unified/Nodes/AbilityCombatNodeExecutions.h"
#include "AbilitySystem/Unified/Nodes/AbilityGameplayRuleNodes.h"
#include "AbilitySystem/Unified/Nodes/AbilityInputDamageNode.h"
#include "AbilitySystem/Unified/Nodes/AbilityNativeProjectileParameterNodes.h"
#include "AbilitySystemComponent.h"
#include "Engine/World.h"
#include "MyGameplayTags.h"
#include "NativeGameplayTags.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunController.h"

UE_DEFINE_GAMEPLAY_TAG_STATIC(TAG_Dungeon_WarmEcho, "GameplayCue.Dungeon.WarmEcho");
DEFINE_LOG_CATEGORY_STATIC(LogDungeonAugmentEffects, Log, All);

bool DungeonAugmentEffects::Restore(ADungeonRunController& Controller, bool bMana, int32 Percent)
{
    if (!Controller.HasAuthority() || Percent < 1 || Percent > 100)
    {
        return false;
    }

    auto* Pawn = Cast<ADungeonPlayerCharacter>(Controller.GetPawn());
    auto* State = Controller.GetPlayerState<AMyPlayerState>();
    if (!IsValid(Pawn) || !IsValid(State) || Pawn->IsDungeonDowned() || Pawn->GetController() != &Controller ||
        Pawn->GetPlayerState<AMyPlayerState>() != State || State->GetPlayerController() != &Controller)
    {
        return false;
    }

    // 捕获同一条服务端生命，避免换角色、倒地或世界结束后的事件写入旧 ASC。
    FAbilitySourceToken Source;
    FString Error;
    if (!AbilityExecutionIdentity::CaptureSource(Pawn, Source, Error))
    {
        return false;
    }
    auto* ASC = Source.ASC.Get();
    if (ASC != State->GetAbilitySystemComponent() || ASC->GetOwnerActor() != State || !ASC->GetSet<UMyAttributeSet>())
    {
        return false;
    }

    const FGameplayAttribute Health = UMyAttributeSet::GetHealthAttribute();
    const FGameplayAttribute Current = bMana ? UMyAttributeSet::GetManaAttribute() : Health;
    const FGameplayAttribute Maximum =
        bMana ? UMyAttributeSet::GetMaxManaAttribute() : UMyAttributeSet::GetMaxHealthAttribute();
    const float HealthValue = ASC->GetNumericAttribute(Health);
    const float Before = ASC->GetNumericAttribute(Current);
    const float Cap = ASC->GetNumericAttribute(Maximum);
    if (!FMath::IsFinite(HealthValue) || HealthValue <= 0.f || !FMath::IsFinite(Before) || Before < 0.f ||
        !FMath::IsFinite(Cap) || Cap <= Before)
    {
        return false;
    }

    // 共享动作处理资源上限和 GAS 的变化通知。属性监听可能换掉当前生命，随后重新校验并读取实际收益。
    AActor* Avatar = nullptr;
    const float Amount = Cap * (static_cast<float>(Percent) / 100.f);
    return AbilityGameplayRuleNodes::RestoreResource(Source, bMana, Amount) &&
           AbilityExecutionIdentity::ResolveSource(Source, Avatar) && ASC->GetNumericAttribute(Current) > Before;
}

void DungeonAugmentEffects::ExecuteWarmEcho(APawn& Target)
{
    auto* Player = Cast<ADungeonPlayerCharacter>(&Target);
    auto* ASC = Player ? Player->GetAbilitySystemComponent() : nullptr;
    if (!IsValid(ASC) || !Player->HasAuthority() || Player->IsDungeonDowned() || ASC->GetAvatarActor() != Player)
    {
        return;
    }
    FGameplayCueParameters Parameters;
    Parameters.Instigator = Player;
    Parameters.EffectCauser = Player;
    ASC->ExecuteGameplayCue(TAG_Dungeon_WarmEcho, Parameters);
}

const UMyFireBolt* DungeonAugmentEffects::FindLearnedFireBolt(const ADungeonRunController& Controller)
{
    const auto* State = Controller.GetPlayerState<AMyPlayerState>();
    const auto* ASC = State ? State->GetAbilitySystemComponent() : nullptr;
    if (!Controller.HasAuthority() || !IsValid(ASC) || !IsValid(State->RuntimeRecipeComponent) ||
        State->GetPlayerController() != &Controller || ASC->GetOwnerActor() != State)
    {
        return nullptr;
    }

    const auto& Tags = FMyGameplayTags::Get();
    const UMyFireBolt* Learned = nullptr;
    const UClass* FormalClass = nullptr;
    for (const auto& Spec : ASC->GetActivatableAbilities())
    {
        if (!Spec.Ability || !Spec.Ability->GetAssetTags().HasTagExact(Tags.Abilities_Fire_FireBolt) ||
            Spec.PendingRemove || Spec.RemoveAfterActivation ||
            Cast<UAbilityRuntimeRecipeDeveloperComponent>(Spec.SourceObject.Get()))
        {
            continue;
        }
        const auto* FireBolt = Cast<UMyFireBolt>(Spec.Ability.Get());
        if (!FireBolt || (FormalClass && FormalClass != FireBolt->GetClass()))
        {
            return nullptr;
        }
        FormalClass = FireBolt->GetClass();
        const auto Status = UMyAbilitySystemComponent::GetStatusFromSpec(Spec);
        if (Status == Tags.Abilities_Status_Unlocked || Status == Tags.Abilities_Status_Equipped)
        {
            Learned = FireBolt;
        }
    }
    return Learned;
}

bool DungeonAugmentEffects::InstallFireAfterglow(UAbilityRuntimeRecipeComponent& Recipes, FName SourceId, int32 Percent,
                                                 FString& Error)
{
    if (Percent < 1 || Percent > 50)
    {
        Error = TEXT("Fire Afterglow damage percent must be between 1 and 50.");
        return false;
    }

    auto* Branch = NewObject<UAbilityGraphDefinition>(&Recipes);
    Branch->SchemaVersion = 2;
    Branch->CompatibilityProfile = TEXT("UnifiedV2");
    const FGuid LimitId(1, 0, 0, 0);
    const FGuid ResolveId(2, 0, 0, 0);
    const FGuid DamageId(3, 0, 0, 0);
    auto* Limit = NewObject<UAbilityCombatRuleConfig>(Branch);
    Limit->Rule = EAbilityCombatRule::DamageTriggerLimit;
    Limit->Value = 1.f;
    auto* Target = NewObject<UAbilityResolveImpactNodeConfig>(Branch);
    auto* Damage = NewObject<UAbilityInputDamageNodeConfig>(Branch);
    Damage->DamageMultiplier = static_cast<float>(Percent) / 100.f;
    Damage->ElementOverride = EAbilityElement::Fire;
    Damage->bDirectDamageOnly = true;

    // 主伤害结果已经记录原目标生命。限频消费第一个正伤害结果，随后复核同一个生命仍可受击。
    Branch->EntryNodeId = LimitId;
    Branch->Nodes = {{LimitId, TEXT("Control.DamageTriggerLimit"), Limit},
                     {ResolveId, TEXT("Target.ResolveDamageTarget"), Target},
                     {DamageId, TEXT("Effect.InputDamage"), Damage}};
    Branch->Edges = {{LimitId, ResolveId, TEXT("Passed")}, {ResolveId, DamageId, TEXT("TargetFound")}};

    FAbilityRuntimeRecipeContribution Contribution;
    Contribution.SourceId = SourceId;
    Contribution.bTerminalOverlay = true;
    auto& Patch = Contribution.Patches.AddDefaulted_GetRef();
    Patch.Operation = EAbilityRecipePatchOperation::AppendBranch;
    Patch.TargetNodeId = AbilityNativeProjectileParameters::PrimaryDamageNodeId;
    Patch.TargetTypeId = TEXT("Effect.InputDamage");
    Patch.OutputPort = TEXT("DamageResolved");
    Patch.BranchGraph = Branch;
    return Recipes.SetContribution(FMyGameplayTags::Get().Abilities_Fire_FireBolt, Contribution, Error);
}

void DungeonAugmentEffects::RemoveFireAfterglow(UAbilityRuntimeRecipeComponent& Recipes, FName SourceId)
{
    const auto Tag = FMyGameplayTags::Get().Abilities_Fire_FireBolt;
    // PlayerState 先结束时由配方组件清空全部来源。离局、旅行或控制器销毁时只回收当前刻印。
    if (!Recipes.GetWorld() || Recipes.GetWorld()->bIsTearingDown || Recipes.GetRevision(Tag) == 0)
    {
        return;
    }
    FString Error;
    if (!Recipes.RemoveContribution(Tag, SourceId, Error))
    {
        UE_LOG(LogDungeonAugmentEffects, Error, TEXT("Could not retire Fire Afterglow: %s"), *Error);
    }
}
