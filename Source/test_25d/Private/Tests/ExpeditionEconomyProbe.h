// 调用链：隔离 LAN 测试命令 → 读取正式经济状态或触发原有房间、伤害和背包入口。
#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS
class APlayerController;
class FJsonObject;

/** 由 RoomNetworkProbe 按显式参数调用。夹具不直接修改战斗收据、金币或药水数量。 */
struct FExpeditionEconomyProbe
{
    static bool SetChart(APlayerController& Local, const FString& SeedText, FJsonObject& Result, FString& Error);
    static bool ReadRoute(APlayerController& Local, const FString& Value, FJsonObject& Result, FString& Error);
    static bool MoveParty(APlayerController& Local, const FString& RoomName, FJsonObject& Result, FString& Error);
    static bool ClearWave(APlayerController& Local, const FString& RoomName, FJsonObject& Result, FString& Error);
    static bool ReadPlayer(APlayerController& Local, const FString& Value, FJsonObject& Result, FString& Error);
    static bool UsePotion(APlayerController& Local, const FString& ItemName, FJsonObject& Result, FString& Error);
};
#endif
