// 调用链：控制器快照 → HUD 委托、事件导航、刻印和休整房预览 → 本机确认 → 所属控制器 → 权威导演。
#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "DungeonRunWidget.generated.h"

class UTextBlock;
class UCanvasPanel;
class UVerticalBox;
class USizeBox;
class UScrollBox;
class ADungeonRunController;
class ADungeonRunDirector;
struct FDungeonPlayerRunView;
enum class EDungeonInteraction : uint8;

/** 一个按钮固定对应一次已渲染的候选，换候选时由面板换新按钮。 */
UCLASS()
class UDungeonAugmentChoiceButton : public UButton
{
    GENERATED_BODY()

public:
    /** 将按钮绑定到生成它的那次候选，避免抬起鼠标时选择后续候选。 */
    void BindOffer(ADungeonRunController& InController, FGuid InRunId, int32 InOfferSerial, FName InCardId);
    /** 重抽按钮同样使用创建它时的候选身份。 */
    void BindReroll(ADungeonRunController& InController, FGuid InRunId, int32 InOfferSerial);

private:
    UFUNCTION()
    void SelectOffer();

    TWeakObjectPtr<ADungeonRunController> Controller;
    FGuid RunId;
    int32 OfferSerial = 0;
    FName CardId;
};

/** 事件候选固定使用服务器下发的序号。每次按下只对应当时屏幕上的那一项。 */
UCLASS()
class UDungeonRoomEventButton : public UButton
{
    GENERATED_BODY()

public:
    /** 建立本机点击委托，WidgetTree 销毁时一并释放。 */
    void BindEventSlot(int32 InIndex);
    /** 仅在当前角色可接取时展示。其他候选失效不会改变本按钮的索引。 */
    void PresentEvent(ADungeonRunController& InController, bool bAtBoard);

private:
    /** 保存按下时的候选版本，防止长按期间候选被替换。 */
    UFUNCTION()
    void RememberEventPress();
    /** 复核当前复制快照和显示内容，再把交互意向交给权威导演。 */
    UFUNCTION()
    void SelectEvent();

    TWeakObjectPtr<ADungeonRunController> Controller;
    FGuid RunId;
    FName RoomId;
    int32 OfferIndex = INDEX_NONE;
    uint32 DisplayRevision = 0;
    TOptional<uint32> PressedRevision;
};

/** 共享探索只绘制已访问的几何与连线。个人事件可额外显示一枚目的地标记。 */
UCLASS()
class TEST_25D_API UDungeonRunWidget : public UUserWidget
{
    GENERATED_BODY()
protected:
    virtual TSharedRef<SWidget> RebuildWidget() override;
    virtual void NativeConstruct() override;
    virtual void NativeTick(const FGeometry& MyGeometry, float InDeltaTime) override;

private:
    /** 根据本机战斗 HUD 已经排列的控件位置更新侧栏高度。 */
    void UpdatePanelHeight(const FGeometry& Geometry);
    void Refresh();
    /** 按共享访问记录和所属玩家的单个事件目的地刷新小地图。 */
    void RefreshMap(const ADungeonRunDirector* Director, FName CurrentRoom, FName Destination, bool bTrackingTarget);
    /** 用所属玩家快照更新卡片与反馈，只有探索期间可以操作。 */
    void RefreshAugments(ADungeonRunController& Controller, const ADungeonRunDirector* Director);
    UFUNCTION()
    void BuyFirst();
    UFUNCTION()
    void BuySecond();
    UFUNCTION()
    void BuyThird();
    /** 预览当前显示的逐跳安装或拆除操作。 */
    UFUNCTION()
    void ChangeRune();
    /** 两个职业选项复用休整房本机预览。 */
    UFUNCTION()
    void SelectFirstBuild();
    UFUNCTION()
    void SelectSecondBuild();
    /** 暂存预览身份。只有确认后才发出服务器请求。 */
    void PreviewBuild(EDungeonInteraction Action);
    /** 位置或改装版本更新后丢弃过期预览。 */
    void RefreshBuildPreview(const FDungeonPlayerRunView& View, bool bAtDesk);
    UFUNCTION()
    void ConfirmBuild();
    UFUNCTION()
    void CancelBuild();

    struct FBuildPreview
    {
        FGuid Run;
        FName Room;
        EDungeonInteraction Action{};
        int32 Revision = 0;

        /** 校验本机最新复制的快照，服务器还会检查同一版本和实时位置。 */
        bool Matches(const FDungeonPlayerRunView& View) const;
    };

    TOptional<FBuildPreview> PendingBuild;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> BuildPreviewPanel;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> BuildPreviewText;
    UPROPERTY(Transient)
    TObjectPtr<UButton> FirstBuildButton;
    UPROPERTY(Transient)
    TObjectPtr<UButton> SecondBuildButton;
    EDungeonInteraction FirstBuildAction{};
    EDungeonInteraction SecondBuildAction{};
    /** 领取本层关底按正式职业配置的一件个人赏格。 */
    UFUNCTION()
    void ClaimTrophy();
    UPROPERTY(Transient)
    TObjectPtr<UButton> TrophyButton;
    /** 在兼容职业共用的机关上向服务器执行当前屏幕展示的救援步骤。 */
    UFUNCTION()
    void AdvanceResidentQuest();
    UPROPERTY(Transient)
    TObjectPtr<UButton> ResidentQuestButton;
    EDungeonInteraction DisplayedResidentAction{};
    /** 仅在可操作的休整房提交屏幕所示的本层守关誓约。 */
    UFUNCTION()
    void AcceptGuardianQuest();
    UPROPERTY(Transient)
    TObjectPtr<UButton> GuardianQuestButton;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> QuestSummaryText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> EventHintText;
    UPROPERTY(Transient)
    TArray<TObjectPtr<UDungeonRoomEventButton>> RoomEventButtons;
    UPROPERTY(Transient)
    TObjectPtr<UButton> RuneButton;
    FGuid DisplayedServiceRun;
    FName DisplayedServiceRoom;
    int32 DisplayedRuneRevision = 0;
    bool bDisplayedRuneInstalled = false;
    UFUNCTION()
    void LeaveRun();
    UFUNCTION()
    void VoteExtract();
    UFUNCTION()
    void PreviewExtraction();
    UPROPERTY(Transient)
    TObjectPtr<UButton> ManifestButton;
    UPROPERTY(Transient)
    TObjectPtr<USizeBox> PanelSize;
    UPROPERTY(Transient)
    TObjectPtr<UScrollBox> DetailsScroll;
    UFUNCTION()
    void VoteDescend();
    UPROPERTY(Transient)
    TObjectPtr<UButton> ExtractButton;
    UPROPERTY(Transient)
    TObjectPtr<UButton> DescendButton;
    /** 只提交当前局的重试请求，不直接补做房间操作。 */
    UFUNCTION()
    void RetryAutosave();
    /** 在本局打开中途退场确认，记录玩家看到的是普通回营还是放弃未保存进度。 */
    UFUNCTION()
    void AskToLeave();
    /** 核对提示所属局后，通知本地控制器退场。 */
    UFUNCTION()
    void ConfirmLeave();
    /** 收起提示并继续本局。 */
    UFUNCTION()
    void CancelLeave();
    void Purchase(int32 Index);
    UFUNCTION()
    FEventReply ConsumePanelPointer(FGeometry Geometry, const FPointerEvent& MouseEvent);
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> StatusText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> CombatAlertText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> MapText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> HintText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> MessageText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> PerfectDodgeNotice;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> AugmentChoicePanel;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> AugmentCardList;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> AugmentRerollSlot;
    UPROPERTY(Transient)
    TObjectPtr<UDungeonAugmentChoiceButton> AugmentRerollButton;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> OwnedAugmentText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> AugmentCommissionText;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> AugmentTriggerText;
    UPROPERTY(Transient)
    TArray<TObjectPtr<UButton>> OfferButtons;
    UPROPERTY(Transient)
    TArray<TObjectPtr<UTextBlock>> OfferLabels;
    UPROPERTY(Transient)
    TObjectPtr<UButton> ReturnButton;
    UPROPERTY(Transient)
    TObjectPtr<UButton> CampButton;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> AutosaveNotice;
    UPROPERTY(Transient)
    TObjectPtr<UButton> RetrySaveButton;
    UPROPERTY(Transient)
    TObjectPtr<UButton> ConfirmLeaveButton;
    UPROPERTY(Transient)
    TObjectPtr<UVerticalBox> CampConfirmation;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> CampWarning;
    UPROPERTY(Transient)
    TObjectPtr<UCanvasPanel> MapCanvas;
    FGuid DisplayedAugmentRun;
    TOptional<FGuid> PendingLeaveRun;
    bool bLeaveWhileBlocked = false;
    /** 仅在本次回营确认期间有效，取消、成功离开或换局后丢弃。 */
    FText LeaveSaveFailure;
    int32 DisplayedAugmentSerial = 0;
    FString MapSignature;
    float RefreshRemaining = 0.f;
};
