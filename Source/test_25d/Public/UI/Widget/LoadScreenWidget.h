// 调用链：LoadScreenHUD 注入存档 VM → 三个槽位更新选档卡。主画布的核对按钮独立调用只读检查服务。

#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "UI/Widget/MyUserWidget.h"
#include "LoadScreenWidget.generated.h"

class UButton;
class UEditableText;
class UScrollBox;
class USizeBox;
class UTextBlock;
class UWidgetSwitcher;
class UMVVM_LoadScreen;
class UMVVM_LoadSlot;

/** 接收确认框按钮并广播结果，布局来自现有 Widget Blueprint。 */
UCLASS()
class TEST_25D_API ULoadScreenDeleteConfirmation : public UMyUserWidget
{
    GENERATED_BODY()

public:
    FSimpleDelegate OnConfirmed;
    FSimpleDelegate OnCancelled;

    float GetFrameWidth() const;

protected:
    virtual void NativeOnInitialized() override;

private:
    UPROPERTY(meta = (BindWidget))
    TObjectPtr<UUserWidget> Button_Delete;

    UPROPERTY(meta = (BindWidget))
    TObjectPtr<UUserWidget> Button_Cancel;

    UPROPERTY(meta = (BindWidget))
    TObjectPtr<USizeBox> SIzeBox_Root;

    UFUNCTION()
    void Confirm();

    UFUNCTION()
    void Cancel();
};

/** 现有蓝图共享同一父类，设计器控件决定该实例承担主视图、切换器或槽位页的角色。 */
UCLASS()
class TEST_25D_API ULoadScreenWidget : public UUserWidget
{
    GENERATED_BODY()

public:
    /** 在 HUD 添加主视图后、加载存档数据前连接所有视图。 */
    void InitializeSaveScreen(UMVVM_LoadScreen* InScreenModel);

    /** 转到营地或职业选择前撤销弹窗，保留原先的选档与输入内容。 */
    void DismissSaveDialogs();

protected:
    /** 只在选档主画布可见时按实际子控件边界适配窗口和 DPI。 */
    virtual void NativeTick(const FGeometry& Geometry, float DeltaTime) override;
    virtual void NativeOnInitialized() override;
    virtual void NativeConstruct() override;
    virtual void NativeDestruct() override;
    /** 只在核对面板中处理取消键，不改变原选档键盘行为。 */
    virtual FReply NativeOnPreviewKeyDown(const FGeometry& InGeometry, const FKeyEvent& InKeyEvent) override;

private:
    /** 在主画布创建核对入口。共用父类的卡片和输入页不创建重复按钮。 */
    void BuildInspectionPanel();
    /** 打开后暂时隐藏原控件，防止焦点穿透到删除、选档或建角按钮。 */
    UFUNCTION()
    void OpenInspection();
    /** 从头显示本次重新读取的报告，核对目标与当前选中角色互相独立。 */
    void InspectSlot(int32 Index);
    /** 三个 UButton 的 OnClicked 无参数，各自固定映射到画布从左到右的物理槽位。 */
    UFUNCTION()
    void InspectLeftSlot();
    UFUNCTION()
    void InspectMiddleSlot();
    UFUNCTION()
    void InspectRightSlot();
    /** 用户返回选档，恢复被核对界面暂时隐藏的控件和入口焦点。 */
    UFUNCTION()
    void CloseInspection();
    /** 切页和析构共用清理，避免把焦点移回即将隐藏的画布。 */
    void ResetInspection();

    void InitializeSlot(UMVVM_LoadScreen* InScreenModel, UMVVM_LoadSlot* InSlotModel);
    void BindModelDelegates();
    void UnbindModelDelegates();
    void UpdateScreenButtons();
    void CloseConfirmation();
    void ConfirmDelete();
    void CancelDelete();

    UFUNCTION()
    void OnSlotSelected();

    UFUNCTION()
    void SetSlotPage(int32 Index);

    UFUNCTION()
    void SetSelectButtonEnabled(bool bEnabled);

    UFUNCTION()
    void StartNewSlot();

    UFUNCTION()
    void SubmitName();

    UFUNCTION()
    void SelectSlot();

    UFUNCTION()
    void PlaySelectedSlot();

    UFUNCTION()
    void AskToDelete();

    UFUNCTION()
    void ReturnToMainMenu();

    UPROPERTY(EditDefaultsOnly, Category = "Save Screen")
    TSubclassOf<ULoadScreenDeleteConfirmation> DeleteConfirmationClass;

    UPROPERTY(EditDefaultsOnly, Category = "Save Screen")
    TSoftObjectPtr<UWorld> ReturnMenuLevel;

    UPROPERTY(Transient)
    TObjectPtr<UMVVM_LoadScreen> ScreenModel;

    UPROPERTY(Transient)
    TObjectPtr<UMVVM_LoadSlot> SlotModel;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenDeleteConfirmation> Confirmation;

    UPROPERTY(Transient)
    TObjectPtr<UButton> InspectionButton;

    UPROPERTY(Transient)
    TObjectPtr<UWidget> InspectionPanel;

    UPROPERTY(Transient)
    TObjectPtr<UScrollBox> InspectionScroll;

    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> InspectionReport;

    UPROPERTY(Transient)
    TArray<TObjectPtr<UButton>> InspectionSlots;

    // 控件由当前 WidgetTree 持有。仅在核对页开启期间记住原可见性，不持有任何存档对象。
    TMap<TWeakObjectPtr<UWidget>, ESlateVisibility> HiddenForInspection;

    bool bHasSelection = false;

    UPROPERTY(Transient)
    TObjectPtr<UUserWidget> PlayButtonWidget;

    UPROPERTY(Transient)
    TObjectPtr<UUserWidget> DeleteButtonWidget;

    UPROPERTY(Transient)
    TObjectPtr<UUserWidget> ReturnButtonWidget;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenWidget> FirstSwitcher;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenWidget> SecondSwitcher;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenWidget> ThirdSwitcher;

    UPROPERTY(Transient)
    TObjectPtr<UWidgetSwitcher> SlotSwitcher;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenWidget> VacantPage;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenWidget> EnterNamePage;

    UPROPERTY(Transient)
    TObjectPtr<ULoadScreenWidget> TakenPage;

    UPROPERTY(Transient)
    TObjectPtr<UButton> NewGameButton;

    UPROPERTY(Transient)
    TObjectPtr<UUserWidget> NewSlotButtonWidget;

    UPROPERTY(Transient)
    TObjectPtr<UUserWidget> SelectSlotButtonWidget;

    UPROPERTY(Transient)
    TObjectPtr<UEditableText> NameEntry;
};
