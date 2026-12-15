// 选档 HUD → ApplySaveData → 原始地图字段与只读远征提示 → 已有槽位控件。

#pragma once

#include "CoreMinimal.h"
#include "MVVMViewModelBase.h"
#include "Game/LoadScreenSaveGame.h"
#include "MVVM_LoadSlot.generated.h"

/**
 * 
 */
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FSetWidgetSwitcherIndex, int32, WidgetSwitcherIndex);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FEnableSelectSlotButton, bool, bEnable);
UCLASS()
class TEST_25D_API UMVVM_LoadSlot : public UMVVMViewModelBase
{
    GENERATED_BODY()
public:
    UPROPERTY(BlueprintAssignable)
    FSetWidgetSwitcherIndex SetWidgetSwitcherIndex;

    UPROPERTY(BlueprintAssignable)
    FEnableSelectSlotButton EnableSelectSlotButton;

    void InitializeSlot();
    // 用读档结果刷新槽位。无法读取的文件仍可被选中后删除。
    void ApplySaveData(const ULoadScreenSaveGame* Save);
    bool bUnreadable = false;
    /** 仅供当前槽位显示，不能写到地图名。 */
    FString ExpeditionLabel;

    UPROPERTY()
    int32 SlotIndex;

    UPROPERTY()
    TEnumAsByte<ESaveSlotStatus> SlotStatus;

    UPROPERTY()
    FName PlayerStartTag;

    UPROPERTY()
    FString MapAssetName;

    /** Field Notifies */

    void SetPlayerName(FString InPlayerName);
    void SetMapName(FString InMapName);
    void SetPlayerLevel(int32 InLevel);
    void SetLoadSlotName(FString InLoadSlotName);

    FString GetPlayerName() const
    {
        return PlayerName;
    }
    FString GetMapName() const
    {
        return MapName;
    }
    int32 GetPlayerLevel() const
    {
        return PlayerLevel;
    }
    FString GetLoadSlotName() const
    {
        return LoadSlotName;
    }

private:
    UPROPERTY(EditAnywhere, BlueprintReadWrite, FieldNotify, Setter, Getter, meta = (AllowPrivateAccess = "true"));
    FString PlayerName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, FieldNotify, Setter, Getter, meta = (AllowPrivateAccess = "true"));
    FString MapName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, FieldNotify, Setter, Getter, meta = (AllowPrivateAccess = "true"));
    int32 PlayerLevel;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, FieldNotify, Setter, Getter, meta = (AllowPrivateAccess = "true"));
    FString LoadSlotName;
};
