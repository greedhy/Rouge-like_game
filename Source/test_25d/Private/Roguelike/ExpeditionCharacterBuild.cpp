// 入场握手传输个人永久成长；服务端先检查整份清单，再通过角色原有授予/属性流程应用一次。
#include "Roguelike/ExpeditionCharacterBuild.h"
#include "AbilitySystem/Ability/MyGameplayAbility.h"
#include "AbilitySystem/Data/AbilityInfo.h"
#include "AbilitySystem/Data/LevelUpInfo.h"
#include "AbilitySystem/MyAbilitySystemLibrary.h"
#include "Character/PlayerCharacter.h"
#include "Game/LoadScreenSaveGame.h"
#include "MyGameplayTags.h"
#include "Player/MyPlayerState.h"

namespace
{
    bool IsBuildAttribute(float Value)
    {
        return FMath::IsFinite(Value) && Value >= 0.f;
    }
}

FExpeditionCharacterBuild FExpeditionCharacterBuild::FromProfile(const ULoadScreenSaveGame& Profile)
{
    FExpeditionCharacterBuild Out;
    Out.Version = 1;
    Out.Profession = Profile.Profession == EPlayerProfession::Stander ? EPlayerProfession::Stander : EPlayerProfession::Mage;
    Out.bNewCharacter = Profile.bFirstTimeLoadIn;
    if (Out.bNewCharacter)
    {
        return Out;
    }
    Out.Level = Profile.PlayerLevel;
    Out.XP = Profile.XP;
    Out.AttributePoints = Profile.AttributePoints;
    Out.SpellPoints = Profile.SpellPoints;
    Out.Strength = Profile.Strength;
    Out.Intelligence = Profile.Intelligence;
    Out.Resilience = Profile.Resilience;
    Out.Vigor = Profile.Vigor;
    for (const auto& Skill : Profile.SavedAbilities)
    {
        // 旧存档也可能带有拾取/监听等基础能力的无目录占位行，由化身自己的初始化授予。
        if (!Skill.GameplayAbility || !Skill.AbilityTag.IsValid() || !Skill.AbilityType.IsValid())
        {
            continue;
        }
        const auto* Ability = Cast<UMyGameplayAbility>(Skill.GameplayAbility.GetDefaultObject());
        if (Ability && (Ability->IsEquipmentGrantedOnly() || Ability->IsIntrinsicAbility()))
        {
            continue;
        }
        auto& Known = Out.Skills.AddDefaulted_GetRef();
        Known.Ability = Skill.AbilityTag;
        Known.Slot = Skill.AbilitySlot;
        Known.Status = Skill.AbilityStatus;
        Known.Rank = Skill.AbilityLevel;
    }
    return Out;
}

ULoadScreenSaveGame* FExpeditionCharacterBuild::Resolve(APlayerCharacter& Pawn, FText& Error) const
{
    const auto* State = Pawn.GetPlayerState<AMyPlayerState>();
    const auto* Catalog = UMyAbilitySystemLibrary::GetAbilityInfo(&Pawn);
    if (Version != 1 || !State || !Catalog || (Profession != EPlayerProfession::Mage && Profession != EPlayerProfession::Stander) ||
        UAbilityInfo::ResolveProfession(&Pawn) != Profession || Level < 1 || XP < 0 || AttributePoints < 0 ||
        SpellPoints < 0 || !IsBuildAttribute(Strength) || !IsBuildAttribute(Intelligence) ||
        !IsBuildAttribute(Resilience) || !IsBuildAttribute(Vigor) || Skills.Num() > Catalog->AbilityInformation.Num() ||
        (State->LevelUpInfo && Level > FMath::Max(1, State->LevelUpInfo->LevelUpInformation.Num() - 1)))
    {
        Error = FText::FromString(TEXT("角色成长、职业或等级与房主当前版本的目录不兼容。"));
        return nullptr;
    }
    auto* Result = NewObject<ULoadScreenSaveGame>(&Pawn);
    Result->Profession = Profession;
    Result->bFirstTimeLoadIn = bNewCharacter;
    if (bNewCharacter)
    {
        return Result;
    }
    Result->PlayerLevel = Level;
    Result->XP = XP;
    Result->AttributePoints = AttributePoints;
    Result->SpellPoints = SpellPoints;
    Result->Strength = Strength;
    Result->Intelligence = Intelligence;
    Result->Resilience = Resilience;
    Result->Vigor = Vigor;
    const auto& Tags = FMyGameplayTags::Get();
    const TArray<FGameplayTag, TInlineAllocator<6>> ActiveSlots{
        Tags.InputTag_LMB, Tags.InputTag_RMB, Tags.InputTag_1, Tags.InputTag_2, Tags.InputTag_3, Tags.InputTag_4};
    TSet<FGameplayTag> Seen;
    TSet<FGameplayTag> Slots;
    for (const FExpeditionKnownSkill& Skill : Skills)
    {
        const auto Info = Catalog->FindAbilityInfoForTag(Skill.Ability);
        const auto* Ability = Info.Ability ? Cast<UMyGameplayAbility>(Info.Ability.GetDefaultObject()) : nullptr;
        const bool bLegalStatus = Skill.Status == Tags.Abilities_Status_Equipped || Skill.Status == Tags.Abilities_Status_Unlocked ||
                                  Skill.Status == Tags.Abilities_Status_Eligible;
        const bool bPassiveSlot = Skill.Slot == Tags.InputTag_Passive_1 || Skill.Slot == Tags.InputTag_Passive_2;
        // 老版本的开关技曾占用被动栏，原 ASC 恢复接口会释放该槽。背包、拾取、闪避和预览输入始终保留给系统。
        const bool bSlotTypeMatches = bPassiveSlot
            ? (Info.AbilityType == Tags.Abilities_Type_Passive || (Ability && Ability->IsInputToggleAbility()))
            : ActiveSlots.Contains(Skill.Slot) &&
                  (Info.AbilityType == Tags.Abilities_Type_Offensive || (Ability && Ability->IsInputToggleAbility()));
        const bool bBadSlot = Skill.Slot.IsValid() &&
            (Slots.Contains(Skill.Slot) || !bSlotTypeMatches || Skill.Status != Tags.Abilities_Status_Equipped);
        if (!Ability || Ability->IsIntrinsicAbility() || Ability->IsEquipmentGrantedOnly() || !Catalog->CanLearn(Skill.Ability, &Pawn) ||
            (Info.AbilityType != Tags.Abilities_Type_Offensive && Info.AbilityType != Tags.Abilities_Type_Passive) ||
            !bLegalStatus || bBadSlot || Skill.Rank < 1 || Seen.Contains(Skill.Ability))
        {
            Error = FText::Format(NSLOCTEXT("Expedition", "InvalidBuildSkill", "角色技能 {0} 已失效，或与职业、快捷栏不符。"),
                                  FText::FromName(Skill.Ability.GetTagName()));
            return nullptr;
        }
        Seen.Add(Skill.Ability);
        if (Skill.Slot.IsValid())
        {
            Slots.Add(Skill.Slot);
        }
        auto& Saved = Result->SavedAbilities.AddDefaulted_GetRef();
        Saved.GameplayAbility = Info.Ability;
        Saved.AbilityTag = Skill.Ability;
        Saved.AbilityType = Info.AbilityType;
        Saved.AbilityStatus = Skill.Status;
        Saved.AbilitySlot = Skill.Slot;
        Saved.AbilityLevel = Skill.Rank;
    }
    return Result;
}
