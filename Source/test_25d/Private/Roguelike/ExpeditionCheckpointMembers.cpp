// 成员按角色 GUID 绑定；保存本机权威 ASC/装备的值，恢复后才允许重新生成的世界开始游戏。
#include "Roguelike/ExpeditionCheckpointInternal.h"

#include "AbilitySystem/Ability/MyGameplayAbility.h"
#include "AbilitySystem/Data/AbilityInfo.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/MyAbilitySystemLibrary.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeComponent.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeDeveloperComponent.h"
#include "Backpack/BackpackComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/World.h"
#include "Game/JsonSaveCodec.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyGameplayTags.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/ExpeditionSession.h"

namespace
{
    bool RejectMember(FText& Error, const TCHAR* Reason)
    {
        Error = FText::FromString(Reason);
        return false;
    }

    // 存档恢复接口只接受目录内的本职业主动/被动技能；基础拾取等由角色本身授予。
    bool IsCatalogSkill(const FGameplayAbilitySpec& Spec, const UAbilityInfo& Catalog, const APlayerCharacter& Pawn)
    {
        const auto* Ability = Cast<UMyGameplayAbility>(Spec.Ability);
        if (!Ability || Ability->IsEquipmentGrantedOnly() || Ability->IsIntrinsicAbility())
        {
            return false;
        }
        const FGameplayTag Tag = UMyAbilitySystemComponent::GetAbilityTagFromSpec(Spec);
        return Catalog.CanLearn(Tag, &Pawn) && Catalog.FindAbilityInfoForTag(Tag).Ability != nullptr;
    }
} // namespace

bool FExpeditionCheckpointAdapter::GetMembers(ADungeonRunDirector& Director, FMembers& Out, FText& Error)
{
    TSet<int32> AccountIds;
    for (auto It = Director.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* PC = Cast<ADungeonRunController>(It->Get());
        auto* Pawn = PC ? Cast<APlayerCharacter>(PC->GetPawn()) : nullptr;
        auto* State = PC ? PC->GetPlayerState<AMyPlayerState>() : nullptr;
        const auto* DungeonPawn = Cast<ADungeonPlayerCharacter>(Pawn);
        if (!PC || !Pawn || !State || !PC->GetExpeditionCharacterId().IsValid() ||
            Out.Contains(PC->GetExpeditionCharacterId()) || State->GetPlayerId() < 0 ||
            AccountIds.Contains(State->GetPlayerId()) || Pawn->GetPlayerState() != State ||
            !Cast<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent()) ||
            State->GetAbilitySystemComponent()->GetAvatarActor() != Pawn || !State->GetEquipmentComponent() ||
            !State->GetBackpackComponent() || !State->GetBackpackComponent()->ItemDefinitions ||
            !PC->FindComponentByClass<UDungeonAugmentComponent>() || (DungeonPawn && DungeonPawn->IsDungeonDowned()))
        {
            return RejectMember(Error, TEXT("安全点需要全员完成身份绑定、角色初始化和复活。"));
        }
        AccountIds.Add(State->GetPlayerId());
        Out.Add(PC->GetExpeditionCharacterId(), {PC, Pawn, State});
    }
    if (Out.Num() != Director.Generation->Manifest.ExpectedPlayers || Out.IsEmpty())
    {
        return RejectMember(Error, TEXT("安全点的原队伍成员尚未全部到齐。"));
    }
    for (const auto& Pair : Director.Economy->Accounts)
    {
        if (!AccountIds.Contains(Pair.Key))
        {
            return RejectMember(Error, TEXT("仍有未绑定到当前角色的经济账户。"));
        }
    }
    return true;
}

bool FExpeditionCheckpointAdapter::CaptureMember(ADungeonRunDirector& Director, const FCheckpointLiveMember& Live,
                                                 FCheckpointMember& Out, FName SafeRoom, FText& Error)
{
    auto* Equipment = Live.State->GetEquipmentComponent();
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(Live.State->GetAbilitySystemComponent());
    auto* Catalog = UMyAbilitySystemLibrary::GetAbilityInfo(Live.Pawn);
    auto* Augments = Live.Controller->FindComponentByClass<UDungeonAugmentComponent>();
    const auto* Developer = Live.State->FindComponentByClass<UAbilityRuntimeRecipeDeveloperComponent>();
    if (!Catalog || Equipment->bMutating || (Developer && Developer->GetDeveloperState().bPreviewActive))
    {
        return RejectMember(Error, TEXT("请先结束技能预览或装备事务，再创建安全点。"));
    }
    Out.Character = Live.Controller->GetExpeditionCharacterId();
    Out.LastDown = Live.Controller->RunView.LastDown;
    Out.AvatarClass = Live.Pawn->GetClass()->GetPathName();
    Out.Inventory = Live.State->ExportBackpackSnapshot();
    Out.Consumptions = Live.Controller->GetExpeditionConsumptions();
    Out.Economy = Director.Economy->Accounts.FindRef(Live.State->GetPlayerId());
    Out.Health = ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
    Out.Mana = ASC->GetNumericAttribute(UMyAttributeSet::GetManaAttribute());
    Out.Runes = Live.Controller->GetRuneState();
    Out.Quests = Live.Controller->ExpeditionQuests;
    if (!Out.Quests.MatchesCheckpoint(Director.ExpeditionFloor, Director.Model.Rooms) ||
        !Out.Quests.Event.MatchesCheckpoint(Director.ExpeditionFloor, Director.Generation->Manifest.FloorEvent,
                                           Director.Model.Rooms, Out.Economy))
    {
        return RejectMember(Error, TEXT("个人委托进度无效，保留原安全点。"));
    }
    if (!Live.State->CaptureKillCheckpoint(Out.Kills))
    {
        return RejectMember(Error, TEXT("个人击杀统计未就绪，无法建立完整安全点。"));
    }
    Out.Spawn = Live.Pawn->GetActorTransform();
    if (!Out.Runes.IsValidForSave() || !FMath::IsFinite(Out.Health) || Out.Health <= 0 || !FMath::IsFinite(Out.Mana) ||
        Out.Mana < 0 || !Out.Spawn.IsValid())
    {
        return RejectMember(Error, TEXT("成员当前位置、生命、法力或元素球无法保存。"));
    }
    TSet<FName> Expected;
    if (!Augments->FireAfterglowSource.IsNone())
    {
        Expected.Add(Augments->FireAfterglowSource);
    }
    if (Out.Runes.HasBoltRecipe())
    {
        Expected.Add(FName(*FString::Printf(TEXT("Expedition.FireBoltChain.%s"), *Director.RunId.ToString())));
    }
    if (const auto* Recipes = Live.State->RuntimeRecipeComponent.Get())
    {
        for (const auto& Pair : Recipes->Entries)
        {
            for (const auto& Contribution : Pair.Value.Contributions)
            {
                if (Pair.Key != FMyGameplayTags::Get().Abilities_Fire_FireBolt ||
                    !Expected.Remove(Contribution.SourceId))
                {
                    return RejectMember(Error, TEXT("存在尚无安全点适配的动态技能来源。"));
                }
            }
        }
    }
    if (!Expected.IsEmpty())
    {
        return RejectMember(Error, TEXT("刻印或元素球的记录与实际技能图不一致。"));
    }
    TMap<FGameplayTag, const UGameplayAbility*> CapturedAbilities;
    for (const auto& Spec : ASC->GetActivatableAbilities())
    {
        const bool bWeapon = Equipment->IsWeaponAbility(Spec.Handle);
        if (!bWeapon && !IsCatalogSkill(Spec, *Catalog, *Live.Pawn))
        {
            continue;
        }
        const FGameplayTag Tag = ASC->GetAbilityTagFromSpec(Spec);
        if (!Tag.IsValid() || Out.ActualSlots.Contains(Tag))
        {
            const UGameplayAbility* Earlier = CapturedAbilities.FindRef(Tag);
            UE_LOG(LogTemp, Warning, TEXT("Checkpoint skill identity conflict: tag=%s, first=%s, next=%s"),
                   *Tag.ToString(), *GetPathNameSafe(Earlier), *GetPathNameSafe(Spec.Ability));
            return RejectMember(Error, TEXT("现有技能存在缺失或重复的稳定标识。"));
        }
        CapturedAbilities.Add(Tag, Spec.Ability);
        Out.ActualSlots.Add(Tag, ASC->GetInputTagFromSpec(Spec));
        if (bWeapon)
        {
            Out.WeaponStatuses.Add(Tag, ASC->GetStatusFromSpec(Spec));
        }
    }
    auto* Progress = NewObject<ULoadScreenSaveGame>();
    Live.Pawn->WriteProgressToSaveData(Progress, SafeRoom);
    Progress->CharacterId = Out.Character;
    // 与原角色容器一致，基础设施 GA 不经过职业目录授予，恢复时由 Pawn 保留。
    Progress->SavedAbilities.RemoveAll(
        [&](const FSavedAbility& Skill)
        {
            return !Out.ActualSlots.Contains(Skill.AbilityTag) || Out.WeaponStatuses.Contains(Skill.AbilityTag);
        });
    for (auto& Skill : Progress->SavedAbilities)
    {
        const auto* Spec = ASC->GetSpecFromAbilityTag(Skill.AbilityTag);
        if (!Spec)
        {
            return RejectMember(Error, TEXT("采集过程中角色的技能集合发生变化。"));
        }
        // 旅行数据保存将来卸下武器时的槽位；保留当前真正的装备/解锁状态，供重建时投影。
        Skill.AbilityStatus = ASC->GetStatusFromSpec(*Spec);
    }
    if (Out.ActualSlots.Num() != Out.WeaponStatuses.Num() + Progress->SavedAbilities.Num())
    {
        return RejectMember(Error, TEXT("存在尚未适配个人安全点的职业技能。"));
    }
    // 成员进度作为安全点的内嵌 JSON 交由房主保存。这里不会改写任何成员本机的角色档。
    if (!FJsonSaveCodec::Encode(*Progress, Out.Progress, Error))
    {
        return false;
    }
    return CaptureAugments(*Augments, Live.State->GetPlayerId(), Director.RunId, Out.Augments, Error);
}

// 在新角色上撤销已初始化的职业/武器技能，按原目录恢复技能，再通过联合背包重建装备 GE 与武器。
// 不重新应用角色已经拥有的无限期次级属性 GE。基础属性通过现有 ASC 更新，资源最后回写。
bool FExpeditionCheckpointAdapter::RestoreMember(ADungeonRunDirector& Director, const FCheckpointLiveMember& Live,
                                                 const FCheckpointMember& Saved, ULoadScreenSaveGame& Progress,
                                                 FText& Error)
{
    auto* ASC = CastChecked<UMyAbilitySystemComponent>(Live.State->GetAbilitySystemComponent());
    auto* Catalog = UMyAbilitySystemLibrary::GetAbilityInfo(Live.Pawn);
    auto* Equipment = Live.State->GetEquipmentComponent();
    if (!Catalog || !Equipment->ValidateRecords(Saved.Inventory.Equipment) || Equipment->bMutating)
    {
        return RejectMember(Error, TEXT("不能以当前目录和装备配置恢复成员。"));
    }
    TMap<FGameplayTag, FGameplayTag> FinalStatuses = Saved.WeaponStatuses;
    for (const auto& Skill : Progress.SavedAbilities)
    {
        const auto Info = Catalog->FindAbilityInfoForTag(Skill.AbilityTag);
        if (!Skill.GameplayAbility || Info.Ability != Skill.GameplayAbility || Info.AbilityType != Skill.AbilityType ||
            !Catalog->CanLearn(Skill.AbilityTag, Live.Pawn) || Skill.AbilityLevel < 1 ||
            !Saved.ActualSlots.Contains(Skill.AbilityTag) || FinalStatuses.Contains(Skill.AbilityTag))
        {
            return RejectMember(Error, TEXT("存档中的职业技能已缺失或与目录不兼容。"));
        }
        FinalStatuses.Add(Skill.AbilityTag, Skill.AbilityStatus);
    }
    Equipment->CommitWeaponSet({}, {}, false);
    TArray<FGameplayAbilitySpecHandle> Learned;
    for (const auto& Spec : ASC->GetActivatableAbilities())
    {
        if (IsCatalogSkill(Spec, *Catalog, *Live.Pawn))
        {
            Learned.Add(Spec.Handle);
        }
    }
    for (const auto Handle : Learned)
    {
        ASC->CancelAbilityHandle(Handle);
        ASC->ClearAbility(Handle);
    }
    Live.State->SetLevel(Progress.PlayerLevel);
    Live.State->SetXP(Progress.XP);
    Live.State->SetAttributePoints(Progress.AttributePoints);
    Live.State->SetSpellPoints(Progress.SpellPoints);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetStrengthAttribute(), Progress.Strength);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetIntelligenceAttribute(), Progress.Intelligence);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetResilienceAttribute(), Progress.Resilience);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetVigorAttribute(), Progress.Vigor);
    ASC->AddCharacterAbilitiesFromSaveData(&Progress);
    ASC->UpdateAbilityStatuses(Progress.PlayerLevel);
    if (!Live.State->ImportBackpackSnapshot(Saved.Inventory) || !Equipment->ReconcileEffects())
    {
        return RejectMember(Error, TEXT("无法恢复工作背包、装备效果或武器技能。"));
    }
    // 记录让位技能的原槽，换下武器时仍可还原。同时把运行时真实槽复位，保留玩家自己的排布。
    Equipment->DisplacedSlots.Reset();
    for (const auto& Skill : Progress.SavedAbilities)
    {
        const auto* Slot = Saved.ActualSlots.Find(Skill.AbilityTag);
        auto* Spec = ASC->GetSpecFromAbilityTag(Skill.AbilityTag);
        if (!Spec || !Slot)
        {
            return RejectMember(Error, TEXT("角色技能的快捷栏记录不完整。"));
        }
        if (Skill.AbilitySlot.IsValid() && !Slot->IsValid())
        {
            Equipment->DisplacedSlots.Add(Spec->Handle, Skill.AbilitySlot);
        }
    }
    for (const auto& Pair : Saved.ActualSlots)
    {
        auto* Spec = ASC->GetSpecFromAbilityTag(Pair.Key);
        if (!Spec || Equipment->IsWeaponAbility(Spec->Handle) != Saved.WeaponStatuses.Contains(Pair.Key))
        {
            return RejectMember(Error, TEXT("恢复后的技能与原武器或职业不匹配。"));
        }
        const FGameplayTag PreviousSlot = ASC->GetInputTagFromSpec(*Spec);
        ASC->ClearSlot(Spec);
        if (Pair.Value.IsValid())
        {
            ASC->AssignSlotToAbility(*Spec, Pair.Value);
        }
        const auto* Status = FinalStatuses.Find(Pair.Key);
        if (!Status)
        {
            return RejectMember(Error, TEXT("缺少当前技能栏的能力状态。"));
        }
        Spec->GetDynamicSpecSourceTags().RemoveTag(ASC->GetStatusFromSpec(*Spec));
        Spec->GetDynamicSpecSourceTags().AddTag(*Status);
        ASC->MarkAbilitySpecDirty(*Spec);
        ASC->ClientEquipAbility(Pair.Key, *Status, Pair.Value, PreviousSlot);
    }
    Live.Controller->RestoreExpeditionConsumptions(Saved.Consumptions);
    Live.Controller->ExpeditionQuests = Saved.Quests;
    Live.Controller->RunView.LastDown = Saved.LastDown;
    if (!Live.State->RestoreKillCheckpoint(Saved.Kills, NAME_None))
    {
        return RejectMember(Error, TEXT("个人击杀统计恢复失败。"));
    }
    Director.Economy->Accounts.Add(Live.State->GetPlayerId(), Saved.Economy);
    auto* Augments = Live.Controller->FindComponentByClass<UDungeonAugmentComponent>();
    if (!RestoreAugments(*Augments, Director.RunId, Saved.Augments, Error) ||
        !Live.Controller->RestoreRuneState(Director.RunId, Saved.Runes, Error))
    {
        return false;
    }
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), Saved.Health);
    ASC->SetNumericAttributeBase(UMyAttributeSet::GetManaAttribute(), Saved.Mana);
    Live.Pawn->GetCharacterMovement()->StopMovementImmediately();
    return true;
}
