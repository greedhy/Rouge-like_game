// 调用链：存档页面确认本机角色 → GameInstance 跨地图保留本次选择 → 营地与游戏模式查询角色。

#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "Game/PlayerProfession.h"
#include "MyGameInstance.generated.h"

/**
 * 
 */
UCLASS()
class TEST_25D_API UMyGameInstance : public UGameInstance
{
    GENERATED_BODY()
public:
    // Referenced by the configured GameInstance Blueprint so the lobby map is included when cooking.
    UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Rooms")
    TSoftObjectPtr<UWorld> RoomLobbyMap;

    UPROPERTY()
    FName PlayerStartTag = FName();

    UPROPERTY()
    FString LoadSlotName = FString();

    UPROPERTY()
    int32 LoadSlotIndex = 0;

    /** 本机确认选角后由角色存档赋值，跨地图保留；重新选择失败时失效。 */
    UPROPERTY(Transient)
    FGuid SelectedCharacterId;

    // Read the selected save rather than retaining a separate mutable profession choice.
    EPlayerProfession GetSelectedProfession() const;
};
