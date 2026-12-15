// 数据链：RunModel 维护房间等级与阶段 → Director 复制快照 → HUD 展示。
#pragma once
#include "CoreMinimal.h"
#include "Roguelike/DungeonGenerationTypes.h"
#include "Roguelike/ExpeditionRuneState.h"
#include "DungeonRunTypes.generated.h"

UENUM(BlueprintType)
enum class EDungeonRoomPhase : uint8
{
    Hidden,
    Discovered,
    Gathering,
    Active,
    Cleared,
    Failed
};
UENUM(BlueprintType)
enum class EDungeonRunPhase : uint8
{
    Loading,
    Exploring,
    Encounter,
    Victory,
    Finished,
    Failed
};
UENUM(BlueprintType)
enum class EDungeonInteraction : uint8
{
    ClaimTreasure,
    Purchase,
    Rest,
    Exit,
    RescueCartographer,
    InstallFireBoltChain,
    RemoveFireBoltChain,
    Descend,
    UnlockSmith,
    WetRuneWard,
    FreezeRuneWard,
    FreeRuneTutor,
    ClaimBossTrophy,
    PreviewExtraction,
    InstallWaterBolt,
    InstallIceBolt,
    RemoveWaterBolt,
    RemoveIceBolt,
    ClaimSwordShield,
    ClaimHammer,
    AcceptGuardianQuest,
    AcceptRoomEvent
};

/** 同一休整房内队员可以根据各自的永久前置，进行不同任务。 */
UENUM()
enum class ECampQuestStage : uint8
{
    None, FindKey, UnlockSmith, WetWard, FreezeWard, FreeTutor
};

USTRUCT(BlueprintType)
struct TEST_25D_API FDungeonRoomProgress
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly)
    FName RoomId;
    UPROPERTY(BlueprintReadOnly)
    int32 RoomLevel = 1;
    UPROPERTY(BlueprintReadOnly)
    EDungeonRoomRole Role = EDungeonRoomRole::Entrance;
    UPROPERTY(BlueprintReadOnly)
    EDungeonRoomPhase Phase = EDungeonRoomPhase::Hidden;
    UPROPERTY(BlueprintReadOnly)
    bool bVisited = false;
    UPROPERTY(BlueprintReadOnly)
    int32 Wave = 0;
    UPROPERTY(BlueprintReadOnly)
    int32 PendingWaves = 0;
    UPROPERTY(BlueprintReadOnly)
    int32 RemainingRequired = 0;
};

USTRUCT(BlueprintType)
struct TEST_25D_API FDungeonPlayerRunView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly)
    FGuid RunId;
    UPROPERTY(BlueprintReadOnly)
    int32 Coins = 0;
    UPROPERTY(BlueprintReadOnly)
    int32 ElementOrbs = 0;
    UPROPERTY(BlueprintReadOnly)
    int32 SpentElementOrbs = 0;
    /** 只复制给所属玩家，用于作废余额或已安装改装发生变化前的确认。 */
    UPROPERTY()
    int32 RuneRevision = 0;
    UPROPERTY(BlueprintReadOnly)
    bool bFireBoltChain = false;
    UPROPERTY(BlueprintReadOnly)
    bool bCanModifyFireBolt = false;
    UPROPERTY(BlueprintReadOnly)
    EExpeditionBoltElement BoltElement = EExpeditionBoltElement::Original;
    UPROPERTY(BlueprintReadOnly)
    bool bSwordShieldClaimed = false;
    UPROPERTY(BlueprintReadOnly)
    bool bHammerClaimed = false;
    UPROPERTY(BlueprintReadOnly)
    FText BossTrophyName;
    UPROPERTY(BlueprintReadOnly)
    bool bTrophyTaken = false;
    UPROPERTY(BlueprintReadOnly)
    bool bTrophyDeferred = false;
    UPROPERTY(BlueprintReadOnly)
    FName CurrentRoom;
    UPROPERTY(BlueprintReadOnly)
    bool bCanInteract = false;
    UPROPERTY(BlueprintReadOnly)
    int32 ChestRemaining = -1;
    UPROPERTY(BlueprintReadOnly)
    bool bRested = false;
    UPROPERTY(BlueprintReadOnly)
    TArray<bool> Purchased;
    UPROPERTY(BlueprintReadOnly)
    FString Message;
    /** 所属玩家的战斗提示截止于服务器世界时间，随房间视图复制，不进入存档。 */
    UPROPERTY()
    double PerfectDodgeNoticeUntil = 0.0;
    /** 最近一次真实倒地的说明，仅向成员自己的控制器复制。 */
    UPROPERTY(BlueprintReadOnly)
    FString LastDown;
    UPROPERTY()
    ECampQuestStage CampQuest = ECampQuestStage::None;
    /** 服务器根据本人已提交的房间事件生成。其他队员不接收这份视图。 */
    UPROPERTY()
    FString QuestSummary;
    UPROPERTY()
    bool bCanAcceptQuest = false;
    /** 仅所属玩家收到可接取的位置或已签约的下一步。空字符串保留原始报价下标。 */
    UPROPERTY()
    FName EventRoom;
    UPROPERTY()
    FName EventTarget;
    UPROPERTY()
    FString EventHint;
    UPROPERTY()
    TArray<FString> EventOffers;
};
