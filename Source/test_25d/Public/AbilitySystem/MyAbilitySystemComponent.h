/**
 * 调用链：控制器输入 -> AbilityInputTagPressed/Held/Released -> GAS激活/输入事件；技能菜单 -> ServerEquipAbility/ServerSpendSpellPoint -> 修改Spec -> 标记复制并向所属客户端发UI通知。
 * 同步：技能Spec由GAS管理复制，ClientEquipAbility/ClientUpdateAbilityStatus是UI事件通知，不能替代Spec复制；OnRep_ActivateAbilities等待能力类引用可用后广播就绪。ServerOnly能力不能用客户端Spec.IsActive来决定服务端是否执行切换。
 * 生命周期：组件属于PlayerState，InitAbilityActorInfo把当前Pawn绑定为Avatar。永久学习、装备临时授予、持续激活是不同生命周期；装备能力只按其授予句柄回收，旅行存档不应永久记录装备专属Spec。回调绑定与ActorInfo重建必须由角色初始化入口协调，避免重生重复订阅。
 */
// 主要调用链：玩家控制器输入/技能菜单RPC/角色初始化 → ASC授予、激活、换槽与恢复 → GAS能力执行及UI委托；装备专属能力由EquipmentComponent管理。
// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "AbilitySystemComponent.h"
#include "Engine/NetSerialization.h"
#include "PureMass/PureMassCombatTarget.h"
#include "MyAbilitySystemComponent.generated.h"

class ULoadScreenSaveGame;
class UAbilityTagRelationshipMapping;
class UMyAbilitySystemComponent;
DECLARE_MULTICAST_DELEGATE_OneParam(FEffectAssectTags, const FGameplayTagContainer);
DECLARE_MULTICAST_DELEGATE(FAbilitiesGiven);
DECLARE_DELEGATE_OneParam(FForEachAbility, const FGameplayAbilitySpec&);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FAbilityStatusChanged, const FGameplayTag& /*AbilityTag*/,
                                       const FGameplayTag& /*StatusTag*/, int32 /*AbilityLevel*/);
DECLARE_MULTICAST_DELEGATE_FourParams(FAbilityEquipped, const FGameplayTag& /*AbilityTag*/,
                                      const FGameplayTag& /*Status*/, const FGameplayTag& /*Slot*/,
                                      const FGameplayTag& /*PrevSlot*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FDeactivatePassiveAbility, const FGameplayTag& /*AbilityTag*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FActivatePassiveEffect, const FGameplayTag& /*AbilityTag*/, bool /*bActivate*/);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOffensiveAttackTargeted, UGameplayAbility*, AActor*);
DECLARE_MULTICAST_DELEGATE_TwoParams(FPrototypeMixedCommittedAttack, UGameplayAbility*, FPureMassCombatTarget);
DECLARE_MULTICAST_DELEGATE_TwoParams(FAbilityAvatarBindingChanged, AActor*, AActor*);

// Presentation snapshot for the owning client of a server-only Standard montage.
USTRUCT()
struct FStanderOwnerMontageState
{
    GENERATED_BODY()

    UPROPERTY()
    TObjectPtr<AActor> Avatar;
    UPROPERTY()
    TObjectPtr<UAnimMontage> Montage;
    UPROPERTY()
    float Rate = 1.f;
    UPROPERTY()
    float Position = 0.f;
    UPROPERTY()
    float BlendTime = .08f;
    UPROPERTY()
    uint8 PlayInstanceId = 0;
    UPROPERTY()
    bool bStopped = true;
};

UCLASS()
class TEST_25D_API UMyAbilitySystemComponent : public UAbilitySystemComponent
{
    GENERATED_BODY()
public:
    /** 玩家与 Actor 敌人共用同一份规则，允许派生默认值替换。 */
    UMyAbilitySystemComponent();

    /** 使用原 GA 身份、当前活动 Spec 和角色状态预检，不在查询过程中打断技能。 */
    bool CanStartAction(const FGameplayTagContainer& Action, FGameplayAbilitySpecHandle Handle = {},
                        FGameplayTagContainer* FailureTags = nullptr) const;
    /** 控制器只在非零移动意图时调用，成功才向 Pawn 写入输入。 */
    bool RequestOrdinaryMovement();
    /** 判断取消旧动作能否归还移动，仅供翻滚预检。 */
    bool CanRecoverMovementFromCancel(const FGameplayTagContainer& Action) const;
    /** 普通角色死亡时执行状态取消。倒地和池化生命仍有各自的最终清理。 */
    void HandleCombatDeath();

    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Combat")
    TObjectPtr<UAbilityTagRelationshipMapping> TagRelationshipMapping;

    virtual void ApplyAbilityBlockAndCancelTags(const FGameplayTagContainer& AbilityTags,
                                                UGameplayAbility* RequestingAbility, bool bEnableBlockTags,
                                                const FGameplayTagContainer& BlockTags, bool bExecuteCancelTags,
                                                const FGameplayTagContainer& CancelTags) override;
    virtual void NotifyAbilityEnded(FGameplayAbilitySpecHandle Handle, UGameplayAbility* Ability,
                                    bool bWasCancelled) override;

private:
    /** GE、LooseTag 首次进入时处理状态类规则。 */
    virtual void OnTagUpdated(const FGameplayTag& Tag, bool TagExists) override;
    void CancelRelatedActions(const FGameplayTagContainer& Source, bool bState, UGameplayAbility* Ignore = nullptr);
    TSet<FGameplayTag> InterruptedInputs;

    /** ServerOnly 冲锋的活动 Spec 在持有客户端不可见。 */
    UPROPERTY(Replicated)
    bool bServerBlocksMoveInput = false;

public:
    /** 所有 Avatar 绑定共用引擎入口；生命周期订阅者只接收本地实际绑定变化，不代替网络复制。 */
    virtual void InitAbilityActorInfo(AActor* InOwnerActor, AActor* InAvatarActor) override;
    FAbilityAvatarBindingChanged OnAvatarBindingChanged;
    // 绑定自身效果应用委托，交给客户端回调提取资产标签。
    void AbilityActorInfoSet();
    virtual void PreReplication(IRepChangedPropertyTracker& ChangedPropertyTracker) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

    // Replay the latest owner snapshot after a weapon or avatar refreshes its AnimInstance.
    void RefreshStanderOwnerMontage();
    /** 原事件执行之后才调整仍属于该施法的同一个蒙太奇实例。 */
    virtual int32 HandleGameplayEvent(FGameplayTag EventTag, const FGameplayEventData* Payload) override;

    FEffectAssectTags EffectAssectTags;
    FAbilitiesGiven AbilitiesGiven;
    FAbilityStatusChanged AbilityStatusChanged;
    FAbilityEquipped AbilityEquipped;
    FDeactivatePassiveAbility DeactivatePassiveAbility;
    FActivatePassiveEffect ActivatePassiveEffect;
    // Server-local accepted attack signal. Cosmetic/projectile damage must not emit it.
    FOffensiveAttackTargeted OffensiveAttackTargeted;
    /** 服务器本地Mixed提交信号；原NotifyCommittedAttack权限门通过后才发，订阅随具体图调用解绑。 */
    FPrototypeMixedCommittedAttack PrototypeMixedCommittedAttack;
    // 校验服务器权限、攻击提交及敌对存活目标，广播有效攻击事件。
    void NotifyOffensiveAttack(UGameplayAbility* SourceAbility, AActor* Target);

    bool bStartupAbilityGiven = false;

    // 授予初始主动技能，写入输入与装备标签，最后广播就绪。
    void AddCharacterAbilities(const TArray<TSubclassOf<UGameplayAbility>>& StartupAbilities);
    /** 新档/旧档/Avatar初始化统一补齐固定基础能力；按类与身份去重，不重置现有冷却。 */
    void EnsureIntrinsicStartupAbilities(const TArray<TSubclassOf<UGameplayAbility>>& StartupAbilities);
    // 授予初始被动技能并立即尝试激活。
    void AddCharacterPassiveAbilities(const TArray<TSubclassOf<UGameplayAbility>>& StartupPassiveAbilities);

    // 跳过开关技能，对匹配输入标签的普通技能尝试激活。
    void AbilityInputTagHeld(const FGameplayTag& InputTag);
    // 跳过开关技能，为普通活动技能转发松开事件。
    void AbilityInputTagReleased(const FGameplayTag& InputTag);
    // 锁定技能列表并执行外部遍历委托。
    void ForEachAbility(const FForEachAbility& Delegate);
    static FGameplayTag GetAbilityTagFromSpec(const FGameplayAbilitySpec& AbilitySpec);
    static FGameplayTag GetInputTagFromSpec(const FGameplayAbilitySpec& AbilitySpec);
    static FGameplayTag GetStatusFromSpec(const FGameplayAbilitySpec& AbilitySpec);

    void UpgradeAttribute(const FGameplayTag& AttributeTag);
    void UpdateAbilityStatuses(int32 Level);
    FGameplayAbilitySpec* GetSpecFromAbilityTag(const FGameplayTag& AbilityTag);

    UFUNCTION(Server, Reliable)
    void ServerUpgradeAttribute(const FGameplayTag& AttributeTag);

    // 恢复存档等级槽位，兼容旧开关技能并恢复已装备被动。
    void AddCharacterAbilitiesFromSaveData(ULoadScreenSaveGame* SaveData);

    // 开关技能提交服务器切换，普通活动技能转发输入事件。
    void AbilityInputTagPressed(const FGameplayTag& InputTag);
    /** 客户端上报输入、当前 Avatar 与地面瞄准方向。按住触发的动作同时绑定原槽的 Spec。 */
    UFUNCTION(Server, Reliable)
    void ServerStanderActionInput(AActor* ExpectedAvatar, FGameplayTag InputTag, FVector_NetQuantizeNormal Aim,
                                  FGameplayAbilitySpecHandle HeldSpec);
    /** 只在当前客户端采集光标方向，缺少有效地面命中时返回零向量。 */
    FVector ReadLocalStanderAim() const;
    /** 权威端把输入方向限定到本次同步激活的 Spec，退出调用时恢复原上下文。 */
    bool TryActivateStanderAction(FGameplayAbilitySpecHandle Spec, const FVector& Aim);
    /** 动画前端锁定方向。直接激活和本地控制角色仍可用原光标/面向回退。 */
    FVector ResolveStanderActionForward(FGameplayAbilitySpecHandle Spec) const;
    UFUNCTION(Server, Reliable)
    // 服务器校验输入槽及技能类型，再取消或激活开关技能。
    void ServerToggleAbility(FGameplayAbilitySpecHandle AbilityHandle, FGameplayTag InputTag);

    FGameplayTag GetStatusFromAbilityTag(const FGameplayTag& AbilityTag);
    UFUNCTION(BlueprintPure, Category = "Abilities|Input")
    FGameplayTag GetSlotFromAbilityTag(const FGameplayTag& AbilityTag);
    bool SlotIsEmpty(const FGameplayTag& Slot);
    static bool AbilityHasAnySlot(const FGameplayAbilitySpec& Spec);
    FGameplayAbilitySpec* GetSpecWithSlot(const FGameplayTag& Slot);
    bool IsPassiveAbility(const FGameplayAbilitySpec& Spec) const;
    static void AssignSlotToAbility(FGameplayAbilitySpec& Spec, const FGameplayTag& Slot);

    UFUNCTION(NetMulticast, Unreliable)
    void MulticastActivatePassiveEffect(const FGameplayTag& AbilityTag, bool bActivate);
    /** 服务器发出短暂区域表现。收到事件的一端使用本地素材，伤害已由图单独结算。 */
    UFUNCTION(NetMulticast, Unreliable)
    void MulticastPlayElementPulse(const FSoftObjectPath& SystemPath, FVector Location, float Radius);

    UFUNCTION(Server, Reliable)
    // 排除装备专属技能，消耗点数解锁或升级并同步等级状态。
    void ServerSpendSpellPoint(const FGameplayTag& AbilityTag);

    UFUNCTION(Server, Reliable)
    // 校验槽位资格，处理原占用技能与被动激活后同步装备结果。
    void ServerEquipAbility(const FGameplayTag& AbilityTag, const FGameplayTag& Slot);

    UFUNCTION(Client, Reliable)
    void ClientEquipAbility(const FGameplayTag& AbilityTag, const FGameplayTag& Status, const FGameplayTag& Slot,
                            const FGameplayTag& PreviousSlot);

    bool GetDescriptionsByAbilityTag(const FGameplayTag& AbilityTag, FString& OutDescription,
                                     FString& OutNextLevelDescription);

    static void ClearSlot(FGameplayAbilitySpec* Spec);
    void ClearAbilitiesOfSlot(const FGameplayTag& Slot);
    static bool AbilityHasSlot(const FGameplayAbilitySpec& Spec, const FGameplayTag& Slot);
    static bool AbilityHasSlot(FGameplayAbilitySpec* Spec, const FGameplayTag& Slot);

protected:
    virtual void OnRep_ActivateAbilities() override;

    UFUNCTION(Client, Reliable)
    // 提取效果资产标签并广播给订阅者。
    void ClientEffectApplied(UAbilitySystemComponent* AbilitySystemComponent, const FGameplayEffectSpec& EffectSpec,
                             FActiveGameplayEffectHandle ActiveEffectHandle);

    UFUNCTION(Client, Reliable)
    void ClientUpdateAbilityStatus(const FGameplayTag& AbilityTag, const FGameplayTag& StatusTag, int32 AbilityLevel);

private:
    FGameplayAbilitySpecHandle StanderAimSpec;
    FVector StanderInputAim = FVector::ZeroVector;
    UPROPERTY(ReplicatedUsing = OnRep_StanderOwnerMontage)
    FStanderOwnerMontageState StanderOwnerMontage;

    UFUNCTION()
    void OnRep_StanderOwnerMontage();

    TWeakObjectPtr<UAnimInstance> OwnerPlaybackAnim;
    TWeakObjectPtr<UAnimMontage> OwnerPlaybackMontage;
    int32 OwnerPlaybackInstance = INDEX_NONE;
    uint8 OwnerPlaybackId = 0;
};
