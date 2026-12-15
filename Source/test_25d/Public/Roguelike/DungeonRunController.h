// 主要链路：地下城控制器读取局内导演状态以控制输入和界面；房间交互携带局标识交给服务器导演校验，退出通过房间子系统执行。
#pragma once
#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "Roguelike/DungeonGenerationController.h"
#include "Roguelike/DungeonRunTypes.h"
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionRuneState.h"
#include "Roguelike/ExpeditionQuests.h"
#include "DungeonRunController.generated.h"

class UDungeonAugmentComponent;
class UAbilityRuntimeRecipeComponent;
class UDungeonRunEconomy;
class UDungeonRunWidget;
class UAbilitySystemComponent;
class UInputAction;
class UInputMappingContext;
class UEnhancedInputComponent;
class UEnhancedInputLocalPlayerSubsystem;
struct FDungeonAugmentView;

UCLASS()
class TEST_25D_API ADungeonRunController : public ADungeonGenerationController
{
    GENERATED_BODY()
public:
    ADungeonRunController();
    // 刷新交互映射与局流程行动门禁，并为本地玩家确保局内界面可见。
    virtual void PlayerTick(float DeltaTime) override;
    // 回收交互绑定、映射、界面和本控制器贡献的移动及能力门禁。
    virtual void EndPlay(EEndPlayReason::Type Reason) override;
    virtual void PostSeamlessTravel() override;
    // 注册本类需要复制的状态，同时保留父类复制字段。
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& Out) const override;
    UPROPERTY(Replicated, BlueprintReadOnly)
    FDungeonPlayerRunView RunView;
    /** 由权威防御组件确认完美闪避后发布短时个人提示。 */
    void NotifyPerfectDodge();
    /** HUD 按同步的服务器世界时间自动隐藏过期提示。 */
    bool HasRecentPerfectDodge() const;
    // 为房间交互附带当前局标识并发送服务器请求。
    UFUNCTION(BlueprintCallable)
    void RequestRoomInteraction(FName RoomId, EDungeonInteraction Action, int32 OfferIndex = -1);
    // 将交互交给局内导演进行权威校验与执行。
    UFUNCTION(Server, Reliable)
    void ServerRoomInteraction(FGuid RunId, FName RoomId, EDungeonInteraction Action, int32 OfferIndex);
    // 通知所属客户端退出地下城房间。
    UFUNCTION(Client, Reliable)
    void ClientReturnFromDungeon();
    // 根据当前房间角色发送宝箱、休息或胜利出口交互。
    UFUNCTION(BlueprintCallable)
    void InteractNearest();
    // 仅在胜利、结束或失败阶段允许本地离开房间。
    UFUNCTION(BlueprintCallable)
    void ReturnToMenu();
    /** 客人只退出自己的连接。只有明确确认放弃未写入进度的本机房主可以跳过受阻的自动保存。 */
    void ConfirmReturnToCamp(FText* SaveFailure = nullptr, bool bDiscardUncommitted = false);
    /** 房主已保存并开始主动关闭队伍，随后收到的断开属于正常回营。 */
    bool IsReturningPartyToCamp() const
    {
        return bReturningPartyToCamp;
    }
    /** 权威控制器在当前地图验证本机角色与持久票据后才公布成员身份。 */
    FGuid GetExpeditionCharacterId() const
    {
        return PreparedCharacter;
    }

    /** 安全点记录本角色已用掉的带入消耗品，败退计算据此恢复剩余数量。 */
    const TMap<FPrimaryAssetId, int32>& GetExpeditionConsumptions() const
    {
        return ProtectedUsed;
    }
    void RestoreExpeditionConsumptions(const TMap<FPrimaryAssetId, int32>& Used);
    /** 只在权威端使用，随成员安全点保存。客户端使用 RunView 摘要，不复制内部收据。 */
    FExpeditionQuestProgress ExpeditionQuests;
    /** 失败投影从出征清单扣除已使用的带入消耗品。 */
    FBackpackSnapshot MakeDefeatReturn(const FBackpackSnapshot& Original) const;
    bool MayDropExpeditionStack(const FPrimaryAssetId& Definition, FGuid Instance, int32 Quantity) const;
    void RecordExpeditionConsumption(const FPrimaryAssetId& Definition, int32 Remaining);
    UFUNCTION(Client, Reliable)
    void ClientExpeditionDebrief(FGuid Expedition, FGuid CharacterId, const FExpeditionDebrief& Report);
    UFUNCTION(Client, Reliable)
    void ClientReceiveExpeditionResult(FGuid Expedition, FGuid CharacterId, EExpeditionOutcome Outcome, int64 Generation,
                                       const FBackpackSnapshot& Returned, const FExpeditionSettlementExtras& Extras);
    UFUNCTION(Client, Reliable)
    void ClientSaveExpeditionFallback(FGuid Expedition, FGuid CharacterId, int64 Generation,
                                      const FBackpackSnapshot& Returned, int64 Revision, int32 ProtectedOrbs);

    /** 地下城导演发布局身份时清理上一局状态。 */
    void ObserveAugmentRun(FGuid RunId);
    /** 安全点捕获/恢复个人元素球与已安装的正式图贡献；恢复失败时调用方保留门禁。 */
    const FExpeditionRuneState& GetRuneState() const;
    /** 休整房确认使用的权威版本。与远征局号一起校验，不写入安全点存档。 */
    int32 GetRuneRevision() const
    {
        return RuneRevision;
    }
    bool RestoreRuneState(FGuid RunId, const FExpeditionRuneState& Saved, FText& Error);
    /** 导演只在该成员参与的精英房清场后调用。重复通知沿用同一房间收据。 */
    void AwardEliteOrb(FGuid RunId, FName Room);
    /** 只有该玩家真正学过的火球术支持逐跳改装。 */
    bool CanModifyFireBolt() const;
    /** 安全房导演验证操作者、距离和阶段后提交。安装成功才扣球。 */
    bool ChangeProfessionReward(FGuid RunId, EDungeonInteraction Action, FText& Result);
    /** 清场回调返回本次奖励事务应带的额外金币。 */
    int32 HandleAugmentRoomClear(FGuid RunId, FName Room, int32 ClearedRooms);
    /** 原金币事务确认提交后发布刻印反馈。 */
    void ConfirmAugmentCoins(int32 Coins);
    /** 已确认个人击杀通过控制器进入本局刻印。 */
    void NotifyAugmentKill(FName VictimRoom, bool bElite);
    const FDungeonAugmentView& GetAugmentView() const;
    void RequestAugmentChoice(FGuid OfferRun, int32 OfferSerial, FName CardId);
    /** 提交当前按钮对应的局号和候选序号。价格由服务端冻结。 */
    void RequestAugmentReroll(FGuid OfferRun, int32 OfferSerial);
    /** 导演校验探索阶段后提交候选替换和经济事务。 */
    bool TryRerollAugments(FGuid OfferRun, int32 OfferSerial, UDungeonRunEconomy& Economy);
    // 房内权威校验通过后保留这名成员的授权，等待同连接绑定本次出征的本机角色。
    void AuthorizeCartographerRescue(FGuid RunId, int32 LayoutSeed);
    // HUD 在绘图师房显示本机永久解锁、写入错误或可交互提示。
    FText GetCartographerHint(bool bNearby) const;
    /** 本机角色已经保存勘测图。已登记者在房内仍可帮助队友。 */
    bool HasLocalCartographer() const
    {
        return bLocalCartographerRescued;
    }
    /** 将永久前置与本人的精英房收据、机关步骤组合成当前可执行的任务。 */
    ECampQuestStage GetCampQuestStage() const;
    bool AdvanceCampQuest(EDungeonInteraction Action, FText& Result);
    /** 只供本机 HUD 显示，不参与购买授权。 */
    FName GetTrackedCampBuild() const
    {
        return TrackedCampBuild;
    }

protected:
    // 保留父类输入绑定，为交互键创建动作、映射和可回收绑定。
    virtual void SetupInputComponent() override;

private:
    void ObserveRuneRun(FGuid RunId);
    /** 把元素轴、传播轴和球收据作为一次提交，编译不通过时保留上一个版本。 */
    bool SetBoltContribution(FGuid RunId, const FExpeditionRuneState& Desired, FText& Error);
    /** 撤销当前来源后更新所属状态，再通知配方观察者。 */
    bool RemoveBoltContribution(TFunctionRef<void()> CommitOwnerState, FText& Error);
    /** 赋值整个已经校验的个人改装状态，推进本局预览版本。 */
    void CommitRuneState(const FExpeditionRuneState& Desired);
    /** 用服务器固定物品定义兑换真实武器，背包拒收时回滚个人付款和收据。 */
    bool ClaimExpeditionWeapon(bool bHammer, FText& Result);
    UPROPERTY(Transient)
    FExpeditionRuneState RuneState;
    FGuid RuneRunId;
    int32 RuneRevision = 0;
    bool bChangingRune = false;
    TWeakObjectPtr<UAbilityRuntimeRecipeComponent> RuneRecipes;
    FName RuneSource;
    /** 所属客人离开当前会话后，按房主已保存的远征状态显示通知。 */
    UFUNCTION(Client, Reliable)
    void ClientHostLeftExpedition(bool bSavedForResume);
    // 给可靠通知留出发送时间。定时器随本控制器退出世界回收。
    FTimerHandle HostLeaveTimer;
    // 仅监听房主使用。从保存成功到当前控制器销毁，覆盖队友先断开及房主开始旅行的间隔。
    bool bReturningPartyToCamp = false;
    // 个人收据导入失败的本机提示保留到回营，独立于服务器复制的房间视图。
    FText SettlementRetryNotice;
    // 所属客户端每局读取一次人物记录并向服务器绑定该局身份，禁止旧回调写进其他角色。
    void ObserveLocalCartographerProfile(FGuid RunId);
    UFUNCTION(Server, Reliable)
    void ServerBindCartographerProfile(FGuid RunId, FGuid CharacterId, bool bEarlierChart, bool bEarlierSmith, bool bTutor);
    UFUNCTION(Client, Reliable)
    void ClientCampResident(FGuid Expedition, FGuid CharacterId, FName Resident);
    UFUNCTION(Client, Reliable)
    void ClientConfirmCartographerRescue(FGuid RunId, FGuid CharacterId, int32 LayoutSeed);

    FGuid LocalProfileRun;
    void ObserveExpeditionMembership(FGuid WorldRun, FGuid Expedition);
    UFUNCTION(Server, Reliable)
    void ServerPrepareExpedition(FGuid WorldRun, FGuid Expedition, FGuid CharacterId, int64 Generation,
                                 const FBackpackSnapshot& Snapshot, int32 BroughtOrbs, const FExpeditionCharacterBuild& Build,
                                 const FString& MemberProof);
    UFUNCTION(Client, Reliable)
    void ClientReserveExpedition(FGuid WorldRun, FGuid Expedition, FGuid CharacterId, int64 Generation);
    UFUNCTION(Server, Reliable)
    void ServerConfirmExpeditionTicket(FGuid WorldRun, FGuid Expedition, FGuid CharacterId);
    UFUNCTION(Server, Reliable)
    void ServerAcceptExpeditionReceipt(FGuid Expedition, FGuid CharacterId);
    FGuid RequestedRun;
    // 纯值，无 UObject 引用。实际开票前与磁盘重读比对，防止认领过程中职业或永久点数发生变化。
    FExpeditionCharacterBuild RequestedBuild;
    FGuid AdmittedCharacter;
    FGuid PreparedCharacter;
    TMap<FPrimaryAssetId, int32> ProtectedUsed;
    FGuid LocalProfileCharacter;
    FText CartographerError;
    bool bLocalCartographerRescued = false;
    bool bQuestChart = false;
    bool bQuestSmith = false;
    bool bQuestTutor = false;
    FName TrackedCampBuild;
    FGuid BoundProfileRun;
    FGuid BoundProfileCharacter;
    FGuid AuthorizedRescueRun;
    int32 AuthorizedRescueSeed = 0;

    UFUNCTION(Server, Reliable)
    void ServerChooseAugment(FGuid OfferRun, int32 OfferSerial, FName CardId);
    UFUNCTION(Server, Reliable)
    void ServerRerollAugments(FGuid OfferRun, int32 OfferSerial);

    UPROPERTY(VisibleAnywhere)
    TObjectPtr<UDungeonAugmentComponent> Augments;

    UPROPERTY(Transient)
    TObjectPtr<UDungeonRunWidget> RunWidget;
    UPROPERTY(Transient)
    TObjectPtr<UInputAction> InteractionAction;
    UPROPERTY(Transient)
    TObjectPtr<UInputMappingContext> InteractionContext;
    FKey BoundInteractionKey;
    TWeakObjectPtr<UEnhancedInputComponent> InteractionInput;
    TWeakObjectPtr<UEnhancedInputLocalPlayerSubsystem> InteractionSubsystem;
    uint32 InteractionBindingHandle = 0;
    TWeakObjectPtr<UAbilitySystemComponent> BlockedASC;
    bool bHoldingRunMovement = false;
    // 迁移局流程持有的输入标签贡献，解除时只回收自身添加的计数。
    void UpdateActionBlock(bool bBlocked);
    // 本地玩家就绪或变化时迁移交互映射，以高于基础映射的优先级注册。
    void UpdateInteractionMapping();
};
