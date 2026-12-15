// 本层数据的领域适配。导演给世界门禁、经济和房间账本授权；刻印与背包由各自现有组件执行。
#pragma once
#include "Roguelike/ExpeditionCheckpointSave.h"

class ADungeonRunDirector;
class ADungeonRunController;
class APlayerCharacter;
class AMyPlayerState;
struct FCheckpointLiveMember
{
    ADungeonRunController* Controller = nullptr;
    APlayerCharacter* Pawn = nullptr;
    AMyPlayerState* State = nullptr;
};

struct FExpeditionCheckpointAdapter
{
    using FMembers = TMap<FGuid, FCheckpointLiveMember>;
    static bool GetMembers(ADungeonRunDirector& Director, FMembers& Out, FText& Error);
    static bool Capture(ADungeonRunDirector& Director, FName SafeRoom, UExpeditionCheckpointSave& Out, FText& Error);
    static bool Restore(ADungeonRunDirector& Director, const UExpeditionCheckpointSave& Saved, bool bNextFloor,
                        FText& Error);
    static bool CaptureMember(ADungeonRunDirector& Director, const FCheckpointLiveMember& Live, FCheckpointMember& Out,
                              FName SafeRoom, FText& Error);
    static bool RestoreMember(ADungeonRunDirector& Director, const FCheckpointLiveMember& Live,
                              const FCheckpointMember& Saved, ULoadScreenSaveGame& Progress, FText& Error);
    static bool CaptureAugments(UDungeonAugmentComponent& Augments, int32 PlayerId, FGuid Run, FCheckpointAugments& Out,
                                FText& Error);
    static bool RestoreAugments(UDungeonAugmentComponent& Augments, FGuid Run, const FCheckpointAugments& Saved,
                                FText& Error);
};
