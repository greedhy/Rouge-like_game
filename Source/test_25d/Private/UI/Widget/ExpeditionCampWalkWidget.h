// 真实营地关卡 → 已占有的角色响应键盘 → 根据脚底位置显示交互提示 → 打开居民服务或出征星盘。
#pragma once

#include "Blueprint/UserWidget.h"
#include "ExpeditionCampWalkWidget.generated.h"

class UTextBlock;
class UCanvasPanel;

/** 透明 HUD，不创建关卡、预览世界、玩家模型或替身 Pawn。 */
UCLASS()
class UExpeditionCampWalkWidget : public UUserWidget
{
    GENERATED_BODY()

public:
    /** 空名称回整备，Departure 打开星盘，其余标识对应当前角色的居民服务。 */
    DECLARE_DELEGATE_OneParam(FDestination, FName);
    FDestination OnDestination;
    bool bLobbyVisit = false;

    /** 清空旧方向，复用原控制器和世界位置。 */
    void ResumeWalk();

protected:
    /** 首次创建交互图层，按实际窗口尺寸布局。 */
    virtual TSharedRef<SWidget> RebuildWidget() override;
    /** 读取当前角色的居民状态，绑定本地控制器。 */
    virtual void NativeConstruct() override;
    /** 页面卸载只解除输入，不影响 Pawn。 */
    virtual void NativeDestruct() override;
    /** 添加归一化移动输入，根据实际角色位置更新提示。 */
    virtual void NativeTick(const FGeometry& Geometry, float Delta) override;
    /** 按照本地改键捕获移动和一次性交互。 */
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event) override;
    /** 单独释放一个逻辑方向。 */
    virtual FReply NativeOnKeyUp(const FGeometry& Geometry, const FKeyEvent& Event) override;
    /** 切出窗口时停止按住的方向。 */
    virtual void NativeOnFocusLost(const FFocusEvent& Event) override;
    /** 点击只恢复焦点，移动由键盘控制。 */
    virtual FReply NativeOnMouseButtonDown(const FGeometry& Geometry, const FPointerEvent& Event) override;

private:
    /** 每个本地世界只生成一组已救援的居民，岗位始终保留线索。 */
    void BuildStations();
    /** 按本地玩家相机和界面缩放投影标签。 */
    void PositionLabels();
    /** 提示文字与当前键位、联机状态及救援结果一致。 */
    void RefreshHint();
    /** 按下交互时重新检查真实位置和所选角色身份。 */
    void Interact();
    /** 清掉持续按键并返回菜单。 */
    void Leave();

    UPROPERTY(Transient)
    TObjectPtr<UCanvasPanel> Labels;
    UPROPERTY(Transient)
    TArray<TObjectPtr<UTextBlock>> StationLabels;
    UPROPERTY(Transient)
    TObjectPtr<UTextBlock> Hint;

    TWeakObjectPtr<APawn> FramedPawn;
    FGuid Character;
    TSet<FKey> Directions;
    TSet<FName> Present;
    FName Nearest;
    bool bSuspended = false;
};
