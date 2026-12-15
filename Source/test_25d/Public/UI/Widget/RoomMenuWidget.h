// 调用链：选档或大厅创建菜单 → 远征由 RoomSubsystem 管理，委托兑换和整备按所选角色读写本机库存。
// 离线营地 → 营地存档页 → FExpeditionCampSnapshot 创建、核对或预检快照 → 本页显示结果。
// 步行信使 → 委托或手册。已获救的居民 → 本人材料缺口 → 整备预览 → 确认后回读原岗位。
#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/ComboBoxString.h"
#include "Game/PlayerProfession.h"
#include "Game/CampWorkshop.h"
#include "Game/CampSupplies.h"
#include "Roguelike/ExpeditionQuests.h"
#include "Roguelike/ExpeditionEntryStatus.h"
#include "Framework/Commands/InputChord.h"
#include "RoomMenuWidget.generated.h"
class UButton;
class UImage;
class UScaleBox;
class UScrollBox;
class UInputKeySelector;
class UTextBlock;
class UEditableTextBox;
class UWidgetSwitcher;
class UVerticalBox;
class UBorder;
class UTexture2D;
class URoomSubsystem;
class UExpeditionCampWalkWidget;

/** Native widget tree also usable as a Widget Blueprint parent. */
UCLASS()
class TEST_25D_API URoomMenuWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    URoomMenuWidget(const FObjectInitializer& ObjectInitializer);
    UFUNCTION(BlueprintCallable)
    void ShowModeSelection();
    /** 独立营地在选档后直接接管输入，房间大厅也可由按钮恢复步行。 */
    UFUNCTION()
    void OpenCampWalk();
    UFUNCTION(BlueprintCallable)
    void ShowProfessionSelection();
    UFUNCTION(BlueprintCallable)
    void ShowLobby();
    /** 大厅所属控制器收到补发或确认后，更新正在查看的同一角色页面。 */
    void ShowExpeditionReply(FGuid Run, FGuid Character, const FText& Message);

protected:
    virtual TSharedRef<SWidget> RebuildWidget() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry, float Delta) override;
    /** 机关和步行界面允许 Esc 原路返回，文字输入、确认页等仍由原控件负责。 */
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override;

private:
    /** 机关与居民按当前站位分流到同一套房间和整备事务。 */
    void VisitCampStation(FName Station);
    /** 关闭提示、还原菜单，角色仍由原控制器持有。 */
    void CloseCampWalk();
    /** 机关入场和返回共用同一页，未结远征引导到已有的恢复流程。 */
    void ShowDeparture();
    UFUNCTION()
    void DepartSolo();
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> DeparturePage;
    UPROPERTY(Transient)
    TObjectPtr<UImage> Backdrop;
    UPROPERTY(Transient)
    TObjectPtr<UScaleBox> MenuFrame;
    bool bFromDeparture = false;
    UPROPERTY(Transient)
    TObjectPtr<UExpeditionCampWalkWidget> CampWalk;
    void BuildResidentPages();
    /** 在岗位上创建库存提示和整备入口。未救援前两项都隐藏。 */
    void BuildResidentOffer(UVerticalBox* Parent, FName OfferId);
    /** 仅在打开居民页时根据当前角色的快照计算一次余额和缺口。 */
    void ReadResidentOffer(FName OfferId, bool bHasService, bool bAlreadyUnlocked = false);
    /** 从当前居民页进入整备预览，交付仍须单独确认。 */
    UFUNCTION()
    void BrowseResidentOffer();
    FName DisplayedResidentOffer;
    UFUNCTION()
    void OpenForge();
    UFUNCTION()
    void OpenTutor();
    UFUNCTION()
    void LearnForgePattern();
    UFUNCTION()
    void CraftSelectedPattern();
    UFUNCTION()
    void ToggleRuneTracking();
    /** 预览当前职业选中的路线及其正式获取方式。 */
    UFUNCTION()
    void PreviewTutorBuild(FString Selection, ESelectInfo::Type Reason);
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> ForgePage;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> ForgeControls;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> TutorPage;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> ForgeFeedback;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> TutorFeedback;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> FirstMaterial;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> SecondMaterial;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> ForgePattern;
    UPROPERTY(Transient)
    TObjectPtr<UButton> TrackRuneButton;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> TutorBuilds;
    FGuid ServiceCharacter;
    FCampForgeView ForgeOffer;
    FName DisplayedTrackedBuild;
    TArray<FName> TutorBuildIds;
    EPlayerProfession TutorProfession = EPlayerProfession::Unselected;
    UPROPERTY()
    TObjectPtr<UVerticalBox> RecordPage;
    UPROPERTY()
    TObjectPtr<UTextBlock> RecordSummary;
    UPROPERTY()
    TObjectPtr<UTextBlock> RecordFeedback;
    UPROPERTY()
    TObjectPtr<UButton> ResumeRecordButton;
    UPROPERTY()
    TObjectPtr<UButton> ReconcileRecordButton;
    UPROPERTY()
    TObjectPtr<UButton> AbandonRecordButton;
    UPROPERTY()
    TObjectPtr<UButton> ConfirmAbandonButton;
    UPROPERTY(Transient)
    TObjectPtr<UButton> PreviousPointButton;
    UFUNCTION()
    void RestorePreviousRecord();
    int64 DisplayedFailedRevision = 0;
    /** 与当前记录页绑定，切换或刷新时清除，不写入角色档。 */
    FString DisplayedJournalDigest;
    bool bConfirmPrevious = false;
    FGuid DisplayedRun;
    FGuid DisplayedCharacter;
    void BuildRecordPage();
    UFUNCTION()
    void OpenRecordPage();
    UFUNCTION()
    void ResumeRecord();
    UFUNCTION()
    void ReconcileRecord();
    UFUNCTION()
    void AskAbandonRecord();
    UFUNCTION()
    void ConfirmAbandonRecord();
    UPROPERTY()
    TObjectPtr<UTexture2D> ButtonNormal;
    UPROPERTY()
    TObjectPtr<UTexture2D> ButtonHover;
    UPROPERTY()
    TObjectPtr<UWidgetSwitcher> Pages;
    UPROPERTY()
    TObjectPtr<UTextBlock> StatusText;
    UPROPERTY()
    TObjectPtr<UTextBlock> PasswordText;
    UPROPERTY()
    TObjectPtr<UTextBlock> MembersText;
    UPROPERTY()
    TObjectPtr<UTextBlock> ModalText;
    UPROPERTY()
    TObjectPtr<UTextBlock> LobbyHint;
    UPROPERTY()
    TObjectPtr<UEditableTextBox> JoinPassword;
    UPROPERTY()
    TObjectPtr<UEditableTextBox> NewPassword;
    UPROPERTY()
    TObjectPtr<UBorder> Modal;
    UPROPERTY()
    TObjectPtr<UButton> ChangeButton;
    UPROPERTY()
    TObjectPtr<UButton> StartButton;
    UPROPERTY()
    TObjectPtr<UButton> ReadyButton;
    UPROPERTY()
    TObjectPtr<UButton> LobbyChartButton;
    UPROPERTY()
    TObjectPtr<UButton> ChartStartButton;
    UPROPERTY(Transient)
    TObjectPtr<UButton> BranchChartButton;
    UPROPERTY()
    TObjectPtr<UButton> VeteranChartButton;
    UPROPERTY()
    TObjectPtr<UTextBlock> ChartMessage;
    UPROPERTY()
    TObjectPtr<UTextBlock> CampConfirmation;
    UPROPERTY()
    TObjectPtr<UVerticalBox> ChartPage;
    UPROPERTY()
    TObjectPtr<UVerticalBox> CampExitPage;
    UPROPERTY()
    TObjectPtr<UVerticalBox> CampConfirmationPage;
    UPROPERTY()
    TObjectPtr<UVerticalBox> GuidePage;
    UPROPERTY()
    TObjectPtr<UVerticalBox> GuideEntries;
    UPROPERTY()
    TArray<TObjectPtr<UButton>> ActionButtons;
    FDelegateHandle ChangeHandle;
    float RefreshElapsed = 0;
    bool bLobby = false;
    bool bHasChart = false;
    bool bHasBranchChart = false;
    bool bCanLeadBounty = false;
    bool bConfirmQuit = false;
    URoomSubsystem* Rooms() const;
    void BuildTree();
    void Refresh();
    UTextBlock* AddText(UVerticalBox* Parent, const FString& Text, int32 Size = 22, FName Name = NAME_None);
    /** 进入整备页时读取当前角色的远征票据和营地登记。 */
    void RefreshCampObjective();
    /** 只在选角、打开菜单与收据更新时读取磁盘。刷新按钮时不持有存档对象。 */
    FExpeditionEntryStatus EntryStatus;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> CampObjectiveText;
    UButton* AddButton(UVerticalBox* Parent, FName Name, const FString& Text);
    UEditableTextBox* AddPassword(UVerticalBox* Parent, FName Name);
    UVerticalBox* AddPage(const FString& Title, const FString& Subtitle);
    /** 创建独立存档页。页面和反馈区域随菜单的 WidgetTree 一起释放。 */
    void BuildCampSnapshotPage();
    /** 仅在离线营地打开存档页，记录本次选中的角色。 */
    UFUNCTION()
    void OpenCampSnapshotPage();
    /** 页面和房间状态发生变化时同步按钮，不在菜单轮询中读盘。 */
    void RefreshCampSnapshotControls();
    /** 检查本机营地和所选角色，拦截切换页面或进入大厅后到达的旧点击。 */
    bool CanUseCampSnapshots() const;
    /** 请求为当前角色建立同期备份。 */
    UFUNCTION()
    void CreateLocalCampSnapshot();
    /** 只读核对已有备份。 */
    UFUNCTION()
    void VerifyLocalCampSnapshot();
    /** 仅核对当前快照与三槽持有者、独立记录的关系，不恢复存档。 */
    UFUNCTION()
    void PreflightLocalCampSnapshot();
    enum class ECampSnapshotAction : uint8
    {
        Verify,
        Preflight,
        Create
    };
    /** 操作前重新校验角色归属，显示持久层返回的原因。 */
    void RunCampSnapshotAction(ECampSnapshotAction Action);
    FGuid SnapshotCharacter;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> CampSnapshotPage;
    UPROPERTY(Transient)
    TObjectPtr<UButton> CampSnapshotEntry;
    UPROPERTY(Transient)
    TObjectPtr<UButton> CampSnapshotCreate;
    UPROPERTY(Transient)
    TObjectPtr<UButton> CampSnapshotVerify;
    UPROPERTY(Transient)
    TObjectPtr<UButton> CampSnapshotPreflight;
    UPROPERTY(Transient)
    TObjectPtr<UScrollBox> CampSnapshotScroll;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> CampSnapshotFeedback;
    /** 创建独立委托页。页面和按钮都由本菜单的 WidgetTree 持有。 */
    void BuildQuestPage();
    /** 进入营地委托页或交易结束时载入角色余额，不在周期刷新中读盘。 */
    UFUNCTION()
    void OpenQuestPage();
    /** 仅预览价格与用途。旧页面的角色身份和库存代次必须保留到最终确认。 */
    void PreviewQuestOffer(EExpeditionQuestOffer Offer);
    /** 选择单份元素球补给。 */
    UFUNCTION()
    void ChooseQuestOrb();
    /** 选择永久的双份补给许可。 */
    UFUNCTION()
    void ChooseQuestPermit();
    /** 选择需许可的双份元素球补给。 */
    UFUNCTION()
    void ChooseQuestBundle();
    /** 仅提交一次当前预览，消费后重读同一角色的已提交余额。 */
    UFUNCTION()
    void ConfirmQuestOffer();
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> QuestPage;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> QuestBalance;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> QuestProgress;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> QuestFeedback;
    /** 账户只读时，按钮仍展示各自的价格，避免玩家在预留期间误以为可以购买。 */
    UPROPERTY(Transient)
    TArray<TObjectPtr<UButton>> QuestOfferButtons;
    UPROPERTY(Transient)
    TObjectPtr<UButton> QuestConfirm;
    FGuid QuestCharacter;
    int64 QuestGeneration = INDEX_NONE;
    FExpeditionQuestAccount DisplayedQuestAccount;
    int32 DisplayedQuestOrbs = 0;
    TOptional<EExpeditionQuestOffer> PendingQuestOffer;
    /** 整备页只建一次，控制器、下拉框和交易按钮随菜单的 WidgetTree 回收。 */
    void BuildSuppliesPage();
    /** 进入前清除旧商品预览，读取本机选中角色的整备信息。 */
    UFUNCTION()
    void OpenSupplies();
    /** 从委托或已解锁的指定岗位进入整备，记录本次返回页。 */
    void EnterSupplies(FName OfferId);
    /** 先丢弃旧报价，再打开并重新读取对应服务。 */
    void LeaveSupplies();
    UPROPERTY(Transient)
    TObjectPtr<UWidget> SupplyReturnPage;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SupplyBack;
    /** 仅进页和操作后重读角色档；更新两边实物列表、空位和可选商品。 */
    void ReloadSupplies(const FText& Result);
    /** 仅更新可交互状态，周期刷新时不访问角色档。 */
    void RefreshSupplyControls(bool bAvailable);
    /** 单行显示物品名、数量和序号，长名称可悬停查看全文。 */
    UFUNCTION()
    UWidget* MakeSupplyOption(FString Option);
    /** 选取背包中的一件物品留在营地。 */
    UFUNCTION()
    void StoreSupplyOne();
    /** 整组存入仓库，不移动已装备的物品。 */
    UFUNCTION()
    void StoreSupplyAll();
    /** 从仓库取一件到随身背包。 */
    UFUNCTION()
    void TakeSupplyOne();
    /** 从仓库取回当前整组。 */
    UFUNCTION()
    void TakeSupplyAll();
    /** 只提交所选实例与数量，库存模块在角色锁内核对代次。 */
    void MoveSupply(bool bFromVault, bool bAll);
    /** 分别预览四个居民商品，只有确认按钮可以扣款。 */
    UFUNCTION()
    void PreviewForgeKit();
    UFUNCTION()
    void PreviewClassPattern();
    UFUNCTION()
    void PreviewBranchChart();
    UFUNCTION()
    void PreviewTutorKit();
    /** 锁定项目仍能查看条件，但不会生成可提交的购买选择。 */
    void PreviewSupply(int32 OfferIndex);
    /** 取走预览，交给库存模块重新校验和提交，随后重读角色档。 */
    UFUNCTION()
    void ConfirmSupply();
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> SuppliesPage;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> SuppliesBalance;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> SuppliesEquipped;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> SuppliesFeedback;
    UPROPERTY(Transient)
    TObjectPtr<UScrollBox> SuppliesFeedbackScroll;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> SuppliesBag;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> SuppliesVault;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SupplyStoreOne;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SupplyStoreAll;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SupplyTakeOne;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SupplyTakeAll;
    UPROPERTY(Transient)
    TArray<TObjectPtr<UButton>> SupplyOffers;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SupplyConfirm;
    FCampSuppliesView SupplyView;
    FName PendingSupply;
    /** 打开手册时读取当前角色的已获救记录，并按已开放的地区刷新线索。 */
    UFUNCTION()
    void GuideClicked();
    /** 把已成功撤离的待整理赏格领取到当前角色背包。 */
    UFUNCTION()
    void CollectGuideTrophies();
    UPROPERTY(Transient)
    TObjectPtr<UButton> CollectGuideButton;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> GuideClaimFeedback;
    /** 营地的本机偏好页。进入读取真实状态，每个按钮立即应用并保存所选项。 */
    void BuildPreferencesPage();
    void RefreshPreferences();
    UFUNCTION()
    void PreferencesClicked();
    UFUNCTION()
    void CycleVolume();
    /** 单独调整音乐，角色和预警音效沿用主音量。 */
    UFUNCTION()
    void CycleMusicVolume();
    /** 只保存独立的键盘按键，重叠的角色操作保留给原输入。 */
    UFUNCTION()
    void CaptureInteractionKey(FInputChord Chord);
    /** 选择一条角色动作后显示其设备绑定；用户按键时持久化并恢复选择器焦点。 */
    UFUNCTION()
    void GameplayActionSelected(FString Selection, ESelectInfo::Type SelectionType);
    UFUNCTION()
    void CaptureGameplayKey(FInputChord Chord);
    UFUNCTION()
    void ResetGameplayKeys();
    /** 恢复交互动作的项目默认键。 */
    UFUNCTION()
    void ResetInteractionKey();
    UFUNCTION()
    void CycleQuality();
    UFUNCTION()
    void ToggleTorchFlashes();
    UFUNCTION()
    void ToggleCameraShakes();
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> PreferencesPage;
    UPROPERTY(Transient)
    TObjectPtr<UButton> VolumePreference;
    UPROPERTY(Transient)
    TObjectPtr<UButton> MusicPreference;
    UPROPERTY(Transient)
    TObjectPtr<UInputKeySelector> InteractionSelector;
    UPROPERTY(Transient)
    TObjectPtr<UComboBoxString> GameplayActionSelector;
    UPROPERTY(Transient)
    TObjectPtr<UInputKeySelector> GameplayKeySelector;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> GameplayKeyFeedback;
    TArray<FKey> GameplayDefaultKeys;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> InteractionKeyFeedback;
    bool bUpdatingInteractionSelector = false;
    /** 仅在页面或模态框切换后分配键盘焦点；输入密码和捕获按键期间保留现有焦点。 */
    void FocusActivePage();
    TWeakObjectPtr<UWidget> LastFocusPage;
    UPROPERTY(Transient)
    TObjectPtr<UButton> QualityPreference;
    UPROPERTY(Transient)
    TObjectPtr<UButton> FlashPreference;
    UPROPERTY(Transient)
    TObjectPtr<UButton> CameraShakePreference;
    UFUNCTION()
    void SingleClicked();
    /** 进入绘图师对话时读取当前角色的救援消息，区别展示线索、归来或读取错误。 */
    UFUNCTION()
    void ChartClicked();
    /** 把已选的勘测图交给单人或房主的出征入口重新核验。 */
    UFUNCTION()
    void ChartStartClicked();
    /** 启动当前角色解锁的支路勘测图，单人和 LAN 房主均由房间子系统再次校验。 */
    UFUNCTION()
    void BranchChartClicked();
    UFUNCTION()
    void VeteranChartClicked();
    /** 营地离开菜单，同时保留返回标题与平台退出两个目的地。 */
    UFUNCTION()
    void CampExitClicked();
    /** 显示返回标题的确认，可取消回到离开菜单。 */
    UFUNCTION()
    void TitleClicked();
    /** 显示退出进程的确认，可取消回到离开菜单。 */
    UFUNCTION()
    void QuitClicked();
    /** 仅在确认页执行当前目的地，统一交给房间子系统清理会话。 */
    UFUNCTION()
    void ConfirmExitClicked();
    /** 按所选角色原有地图进入游戏，保留旧存档入口。 */
    UFUNCTION()
    void ContinueClicked();
    UFUNCTION()
    void SwordTrialClicked();
    UFUNCTION()
    void MageProfessionClicked();
    UFUNCTION()
    void StanderProfessionClicked();
    void ConfirmProfession(EPlayerProfession Profession);
    UPROPERTY()
    TObjectPtr<UTextBlock> ProfessionError;
    UPROPERTY()
    TObjectPtr<UVerticalBox> ProfessionPage;
    UFUNCTION()
    void MultiplayerClicked();
    UFUNCTION()
    void CreateClicked();
    UFUNCTION()
    void JoinPageClicked();
    UFUNCTION()
    void JoinClicked();
    UFUNCTION()
    void BackClicked();
    UFUNCTION()
    void LeaveClicked();
    UFUNCTION()
    void ChangeClicked();
    UFUNCTION()
    void StartClicked();
    /** 用当前复制的状态选择准备或取消，交给服务器检查来人身份。 */
    UFUNCTION()
    void ReadyClicked();
    UFUNCTION()
    void DismissClicked();

    /** 旧账号背包仅可在本机选档后的营地预览并明确归属。 */
    void BuildLegacyInventoryPage();
    void RefreshLegacyInventoryEntry();
    UFUNCTION()
    void PreviewLegacyInventory();
    UFUNCTION()
    void ConfirmLegacyInventory();

    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> LegacyInventoryPage;
    UPROPERTY(Transient)
    TObjectPtr<UButton> LegacyInventoryEntry;
    UPROPERTY(Transient)
    TObjectPtr<UButton> LegacyInventoryConfirm;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> LegacyInventoryMessage;

    // 预览绑定到账号、角色和原始快照；确认时逐一核对，避免按钮提交过期选择。
    FGuid PreviewCharacter;
    FString PreviewAccount;
    FString PreviewInventoryDigest;
};
