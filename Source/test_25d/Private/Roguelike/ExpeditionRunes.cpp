// 调用链：精英房清场 → 休整点个人付款 → 火球传播/元素图，或 Stander 武器入包 → 正常施法或换装。
// 控制器保存个人收据，PlayerState 持有正式图和工作库存；安全点重建后恢复本角色的来源和武器实例。
#include "Roguelike/DungeonRunController.h"
#include "AbilitySystem/Ability/MyFireBolt.h"
#include "AbilitySystem/Unified/AbilityGraphDefinition.h"
#include "AbilitySystem/Unified/AbilityRuntimeModifierTemplates.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeComponent.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeDeveloperComponent.h"
#include "AbilitySystem/Unified/Nodes/AbilityNativeProjectileParameterNodes.h"
#include "AbilitySystem/Unified/AbilityElementalExposure.h"
#include "Backpack/BackpackComponent.h"
#include "Backpack/ItemDefinition.h"
#include "DungeonAugmentEffects.h"
#include "Engine/GameInstance.h"
#include "Equipment/WeaponSetConfig.h"
#include "MyGameplayTags.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/ExpeditionSession.h"

#define LOCTEXT_NAMESPACE "ExpeditionRunes"

// 在权威支付事务内更新工作余额和受保护余额；武器未能投递时调用方将两项恢复为原值。
void FExpeditionRuneState::SpendOne()
{
    check(AvailableOrbs() > 0);
    if (AvailableOrbs() == ProtectedOrbs())
    {
        ++SpentBroughtOrbs;
    }
    ++SpentOrbs;
}

bool FExpeditionRuneState::IsValidForSave() const
{
    const int32 PurchasesHeld = static_cast<int32>(bChainInstalled) +
                                static_cast<int32>(BoltElement != EExpeditionBoltElement::Original) +
                                static_cast<int32>(bSwordShieldClaimed) + static_cast<int32>(bHammerClaimed);
    if (ClaimedEliteRooms.Num() > 4096 || BroughtOrbs < 0 || BroughtOrbs > MaxBalance ||
        SpentBroughtOrbs < 0 || SpentBroughtOrbs > BroughtOrbs || SpentOrbs < SpentBroughtOrbs ||
        SpentOrbs - SpentBroughtOrbs > ClaimedEliteRooms.Num() || AvailableOrbs() > MaxBalance ||
        BoltElement > EExpeditionBoltElement::Ice || PurchasesHeld > SpentOrbs)
    {
        return false;
    }
    TSet<FName> Seen;
    for (const FName Room : ClaimedEliteRooms)
    {
        if (Room.IsNone() || Seen.Contains(Room))
        {
            return false;
        }
        Seen.Add(Room);
    }
    return true;
}

const FExpeditionRuneState& ADungeonRunController::GetRuneState() const
{
    return RuneState;
}

bool ADungeonRunController::CanModifyFireBolt() const
{
    return DungeonAugmentEffects::FindLearnedFireBolt(*this) != nullptr;
}

void ADungeonRunController::AwardEliteOrb(FGuid RunId, FName Room)
{
    if (!HasAuthority() || !RunId.IsValid() || RunId != RuneRunId || Room.IsNone() ||
        RuneState.ClaimedEliteRooms.Num() >= 4096 || RuneState.AvailableOrbs() >= FExpeditionRuneState::MaxBalance)
    {
        return;
    }
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    const int32 Floor = Director ? Director->ExpeditionFloor : 1;
    const FName Receipt(*FString::Printf(TEXT("%d.%s"), Floor, *Room.ToString()));
    if (!RuneState.ClaimedEliteRooms.Contains(Receipt))
    {
        RuneState.ClaimedEliteRooms.Add(Receipt);
        ++RuneRevision;
        RunView.Message = LOCTEXT("EliteProfessionOrb", "精英房奖励 · 获得 1 枚个人元素球，可在休整房改装法术或兑换本职业武器。").ToString();
    }
}

bool ADungeonRunController::SetBoltContribution(FGuid RunId, const FExpeditionRuneState& Desired, FText& Error)
{
    if (RunId != RuneRunId)
    {
        Error = LOCTEXT("Changed", "角色或远征已切换，请重新操作。");
        return false;
    }
    if (!Desired.HasBoltRecipe())
    {
        return RemoveBoltContribution([this, &Desired]
        {
            CommitRuneState(Desired);
        }, Error);
    }
    auto* State = GetPlayerState<AMyPlayerState>();
    auto* Recipes = IsValid(State) ? State->RuntimeRecipeComponent.Get() : nullptr;
    if (!IsValid(Recipes))
    {
        Error = LOCTEXT("MissingRecipes", "当前角色的技能改装组件尚未就绪。");
        return false;
    }
    const auto* Ability = DungeonAugmentEffects::FindLearnedFireBolt(*this);
    if (!Ability)
    {
        Error = LOCTEXT("LearnFirst", "需要先学会正式火球术。");
        return false;
    }
    FString Diagnostic;
    const auto Tag = FMyGameplayTags::Get().Abilities_Fire_FireBolt;
    const auto* Native = Ability->BuildRuntimeBaseGraph(Recipes, Diagnostic);
    if (!Native)
    {
        Error = LOCTEXT("NoBase", "火球基础配方尚未就绪。");
        return false;
    }
    FAbilityRuntimeRecipeContribution Contribution;
    // 延用首版来源名称，旧安全点及其他来源与火球改装的排序保持一致。
    Contribution.SourceId = FName(*FString::Printf(TEXT("Expedition.FireBoltChain.%s"), *RunId.ToString()));
    Contribution.Priority = MAX_int32;
    const auto Append = [&](const FGuid& Id, FName Type, const FAbilityRuntimeDeveloperEdit& Edit)
    {
        const auto* Target = Native->Nodes.FindByPredicate([&](const FAbilityGraphNode& Node)
        {
            return Node.NodeId == Id && Node.TypeId == Type;
        });
        return Target && AbilityRuntimeModifierTemplates::BuildPatch(Recipes, *Target, Edit,
            Contribution.Patches.AddDefaulted_GetRef(), Diagnostic, Native);
    };
    if (Desired.bChainInstalled)
    {
        FAbilityRuntimeDeveloperEdit Edit;
        Edit.ModifierId = TEXT("Propagation.Sequential");
        Edit.Count = 3;
        Edit.Interval = .15f;
        Edit.Radius = 500.f;
        if (!Append(AbilityNativeProjectileParameters::PrimaryDeliveryNodeId, TEXT("Delivery.ProjectileAwait"), Edit))
        {
            Error = LOCTEXT("NoDelivery", "火球缺少可改装的主弹道。");
            return false;
        }
    }
    if (Desired.BoltElement != EExpeditionBoltElement::Original)
    {
        FAbilityRuntimeDeveloperEdit Edit;
        Edit.ModifierId = TEXT("Set.ElementConversion");
        Edit.Value = static_cast<float>(Desired.BoltElement == EExpeditionBoltElement::Ice ?
                                        EAbilityElement::Ice : EAbilityElement::Water);
        if (!Append(AbilityNativeProjectileParameters::PrimaryDamageNodeId, TEXT("Effect.InputDamage"), Edit))
        {
            Error = LOCTEXT("NoDamage", "火球缺少可转换元素的主伤害节点。");
            return false;
        }
    }
    // 先编译完整配方。广播可能同步退场，发布前必须写好来源、付款和预览版本。
    const auto Commit = [this, Recipes, Source = Contribution.SourceId, &Desired]
    {
        RuneRecipes = Recipes;
        RuneSource = Source;
        CommitRuneState(Desired);
    };
    if (!Recipes->SetContributionAndCommit(Tag, Contribution, Native, Commit, Diagnostic))
    {
        UE_LOG(LogTemp, Verbose, TEXT("Expedition firebolt recipe rejected: %s"), *Diagnostic);
        Error = LOCTEXT("ConflictRecipe", "当前火球配方与这项改装冲突，元素球仍在。");
        return false;
    }
    return true;
}

void ADungeonRunController::CommitRuneState(const FExpeditionRuneState& Desired)
{
    RuneState = Desired;
    ++RuneRevision;
}

bool ADungeonRunController::RemoveBoltContribution(TFunctionRef<void()> CommitOwnerState, FText& Error)
{
    const FName Source = RuneSource;
    auto* Recipes = RuneRecipes.Get();
    const auto Commit = [this, &CommitOwnerState]
    {
        RuneRecipes.Reset();
        RuneSource = NAME_None;
        CommitOwnerState();
    };
    if (!Recipes || Source.IsNone())
    {
        Commit();
        return true;
    }
    FString Diagnostic;
    if (Recipes->RemoveContributionAndCommit(FMyGameplayTags::Get().Abilities_Fire_FireBolt, Source, Commit,
                                             Diagnostic))
    {
        return true;
    }
    UE_LOG(LogTemp, Verbose, TEXT("Expedition firebolt recipe withdrawal rejected: %s"), *Diagnostic);
    Error = LOCTEXT("WithdrawRune", "暂时无法拆除火球改装，请先关闭有冲突的改装预览。");
    return false;
}

void ADungeonRunController::ObserveRuneRun(FGuid RunId)
{
    if (!HasAuthority() || RuneRunId == RunId)
    {
        return;
    }
    FText Error;
    RemoveBoltContribution([this, RunId]
    {
        RuneState = {};
        RuneRunId = RunId;
        RuneRevision = 0;
    }, Error);
}

bool ADungeonRunController::ClaimExpeditionWeapon(bool bHammer, FText& Result)
{
    const auto* State = GetPlayerState<AMyPlayerState>();
    bool& Claimed = bHammer ? RuneState.bHammerClaimed : RuneState.bSwordShieldClaimed;
    if (!State || State->Profession != EPlayerProfession::Stander || Claimed || RuneState.AvailableOrbs() <= 0)
    {
        Result = LOCTEXT("WeaponUnavailable", "当前角色的兑换资格或元素球余额已变化。");
        return false;
    }
    auto* Bag = State->GetBackpackComponent();
    const FPrimaryAssetId Item(TEXT("BackpackItem"), bHammer ? TEXT("StanderWeaponHammer") : TEXT("StanderWeaponSwordShield"));
    const auto* Definition = Bag && Bag->ItemDefinitions ? Bag->ItemDefinitions->FindDefinition(Item) : nullptr;
    if (!Definition || !Definition->bEquippable || Definition->bStackable || Definition->MaxStack != 1 ||
        Definition->bRandomizedEquipment || !Definition->WeaponSet ||
        !Definition->WeaponSet->Validate())
    {
        Result = LOCTEXT("WeaponCatalog", "当前角色的武器目录缺少对应的武器或招式配置。");
        return false;
    }
    // 固定武器走实例入包，先同步复制槽位再广播库存。暂存付款和版本供监听者读取。
    const FGuid OriginalRun = RuneRunId;
    const int32 BeforeSpent = RuneState.SpentOrbs;
    const int32 BeforeProtectedSpent = RuneState.SpentBroughtOrbs;
    const int32 BeforeRevision = RuneRevision;
    Claimed = true;
    RuneState.SpendOne();
    ++RuneRevision;
    if (!Bag->TryAddExistingItem(Item, FGuid::NewGuid()))
    {
        if (RuneRunId == OriginalRun)
        {
            Claimed = false;
            RuneState.SpentOrbs = BeforeSpent;
            RuneState.SpentBroughtOrbs = BeforeProtectedSpent;
            RuneRevision = BeforeRevision;
        }
        Result = LOCTEXT("WeaponNoSpace", "无法放入背包，请腾出一格后再兑换。元素球仍在。");
        return false;
    }
    if (RuneRunId != OriginalRun || GetPlayerState<AMyPlayerState>() != State)
    {
        Result = LOCTEXT("Changed", "角色或远征已切换，请重新操作。");
        return false;
    }
    Result = bHammer ? LOCTEXT("GainedHammer", "战锤已放入背包。装备后可用横扫招式对付成群敌人，撤离可带回。") :
                       LOCTEXT("GainedShield", "剑盾已放入背包。装备后可以格挡和弹反，撤离可带回。");
    return true;
}

bool ADungeonRunController::ChangeProfessionReward(FGuid RunId, EDungeonInteraction Action, FText& Result)
{
    if (!HasAuthority() || !RunId.IsValid() || RunId != RuneRunId || bChangingRune)
    {
        Result = LOCTEXT("Changed", "角色或远征已切换，请重新操作。");
        return false;
    }
    TGuardValue<bool> Guard(bChangingRune, true);
    if (Action == EDungeonInteraction::ClaimHammer || Action == EDungeonInteraction::ClaimSwordShield)
    {
        return ClaimExpeditionWeapon(Action == EDungeonInteraction::ClaimHammer, Result);
    }
    const auto* State = GetPlayerState<AMyPlayerState>();
    if (!State || State->Profession == EPlayerProfession::Stander)
    {
        Result = LOCTEXT("MageOnly", "该职业无法改装火球。");
        return false;
    }
    bool bPurchase = false;
    // 暂存两条轴的期望值。任何一条补丁编译失败时都保留之前的技能和球余额。
    FExpeditionRuneState Desired = RuneState;
    switch (Action)
    {
    case EDungeonInteraction::InstallFireBoltChain:
        bPurchase = !Desired.bChainInstalled;
        Desired.bChainInstalled = true;
        break;
    case EDungeonInteraction::RemoveFireBoltChain:
        Desired.bChainInstalled = false;
        break;
    case EDungeonInteraction::InstallWaterBolt:
    case EDungeonInteraction::InstallIceBolt:
        if (Desired.BoltElement != EExpeditionBoltElement::Original)
        {
            Result = LOCTEXT("ElementTaken", "请先拆除现有元素改装。");
            return false;
        }
        Desired.BoltElement = Action == EDungeonInteraction::InstallIceBolt ? EExpeditionBoltElement::Ice : EExpeditionBoltElement::Water;
        bPurchase = true;
        break;
    case EDungeonInteraction::RemoveWaterBolt:
    case EDungeonInteraction::RemoveIceBolt:
        if ((Desired.BoltElement == EExpeditionBoltElement::Water && Action == EDungeonInteraction::RemoveWaterBolt) ||
            (Desired.BoltElement == EExpeditionBoltElement::Ice && Action == EDungeonInteraction::RemoveIceBolt))
        {
            Desired.BoltElement = EExpeditionBoltElement::Original;
        }
        break;
    default:
        Result = LOCTEXT("UnknownRune", "无法识别此改装。");
        return false;
    }
    if ((Desired.bChainInstalled == RuneState.bChainInstalled && Desired.BoltElement == RuneState.BoltElement) ||
        (bPurchase && RuneState.AvailableOrbs() <= 0))
    {
        Result = LOCTEXT("AlreadyChanged", "元素球余额或当前改装已变化。");
        return false;
    }
    if (bPurchase)
    {
        Desired.SpendOne();
    }
    if (!SetBoltContribution(RunId, Desired, Result))
    {
        return false;
    }
    if (RunId != RuneRunId || GetPlayerState<AMyPlayerState>() != State)
    {
        Result = LOCTEXT("Changed", "角色或远征已切换，请重新操作。");
        return false;
    }
    Result = bPurchase ? LOCTEXT("Installed", "已花费 1 枚元素球；下次从原有技能键释放火球时生效。") :
                         LOCTEXT("Removed", "已拆除选中的改装，消耗的元素球不返还。");
    return true;
}

bool ADungeonRunController::RestoreRuneState(FGuid RunId, const FExpeditionRuneState& Saved, FText& Error)
{
    if (!HasAuthority() || !RunId.IsValid() || !Saved.IsValidForSave() || bChangingRune)
    {
        Error = LOCTEXT("BadSave", "安全点的元素球记录无法恢复。");
        return false;
    }
    TGuardValue<bool> Guard(bChangingRune, true);
    const auto* Instance = GetGameInstance();
    if (auto* Session = Instance ? Instance->GetSubsystem<UExpeditionSessionSubsystem>() : nullptr)
    {
        if (const auto* Member = Session->FindMember(GetExpeditionCharacterId());
            Member && Member->BroughtOrbs != Saved.BroughtOrbs)
        {
            Error = LOCTEXT("WrongCapital", "安全点的元素球余额与出征登记不符。");
            return false;
        }
    }
    ObserveRuneRun(RunId);
    if (RuneRunId != RunId)
    {
        Error = LOCTEXT("OldRune", "上一局的火球改装尚未清理。");
        return false;
    }
    auto* State = GetPlayerState<AMyPlayerState>();
    if (Saved.HasBoltRecipe())
    {
        if (!State || !State->RuntimeRecipeComponent || !CanModifyFireBolt())
        {
            Error = LOCTEXT("LearnFirst", "需要先学会正式火球术。");
            return false;
        }
        const bool bSameComponent = RuneRecipes.Get() == State->RuntimeRecipeComponent.Get();
        if (bSameComponent && !RuneSource.IsNone() && RuneState.bChainInstalled == Saved.bChainInstalled &&
            RuneState.BoltElement == Saved.BoltElement)
        {
            CommitRuneState(Saved);
            return true;
        }
        if (!bSameComponent && !RemoveBoltContribution([] {}, Error))
        {
            return false;
        }
    }
    if (GetPlayerState<AMyPlayerState>() != State)
    {
        Error = LOCTEXT("Changed", "角色或远征已切换，请重新操作。");
        return false;
    }
    if (!SetBoltContribution(RunId, Saved, Error))
    {
        return false;
    }
    if (RunId != RuneRunId || GetPlayerState<AMyPlayerState>() != State)
    {
        Error = LOCTEXT("Changed", "角色或远征已切换，请重新操作。");
        return false;
    }
    return true;
}

#undef LOCTEXT_NAMESPACE
