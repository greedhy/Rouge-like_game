// 调用链：正式出征 URL → 导演登记成员与楼层 → 清房保存或出口结算 → 各角色本机导入自己的收据。
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Backpack/BackpackPersistence.h"
#include "Roguelike/ExpeditionDebrief.h"
#include "Roguelike/ExpeditionCharacterBuild.h"
#include "Roguelike/ExpeditionFloorContent.h"
#include "Roguelike/ExpeditionOutcome.h"
#include "Roguelike/ExpeditionQuestEvents.h"
#include "GameFramework/SaveGame.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "ExpeditionSession.generated.h"

class UMyGameInstance;

/** 同一份个人终局在局内与大厅补发时附带的持久领域奖励。调用方只发送当前连接所属成员。 */
USTRUCT()
struct FExpeditionReturnRewards
{
    GENERATED_BODY()
    /** 只允许成功撤离提交本局已完成的委托集合。 */
    UPROPERTY()
    uint8 QuestMask = 0;
    /** 支线独立记录冻结的版本和面值，不改动首版四项委托的编码。 */
    UPROPERTY()
    FExpeditionEventReward EventReward;
    UPROPERTY()
    int32 Orbs = 0;
    UPROPERTY()
    TArray<FPrimaryAssetId> PendingTrophies;
};

USTRUCT()
struct FExpeditionSettlementExtras
{
    GENERATED_BODY()
    UPROPERTY()
    uint8 QuestMask = 0;
    UPROPERTY()
    FExpeditionEventReward EventReward;
    /** 房主已提交的第二层关底撤离决定；随个人导入成功后才永久解锁。 */
    UPROPERTY()
    bool bFinalGuardian = false;
    // 历史回执未统计局外元素球，使用 INDEX_NONE 保留角色已有的余额。
    UPROPERTY()
    int32 ReturnedOrbs = INDEX_NONE;
    UPROPERTY()
    TArray<FPrimaryAssetId> PendingTrophies;
    UPROPERTY()
    int32 SurveySeed = 0;
    UPROPERTY()
    TArray<FName> RescuedResidents;
};

/** 本机以角色 GUID 认领结果。运行时的 PlayerId 和可复用的 Controller 均不写入记录。 */
USTRUCT()
struct FExpeditionMemberRecord
{
    GENERATED_BODY()
    UPROPERTY()
    FGuid Character;
    UPROPERTY()
    FString NetworkIdentity;
    /** 仅绑定本次远征。空值专指升级前的旧日志，不能用于首次登记。 */
    UPROPERTY()
    FString MemberProof;
    /** 出发时冻结职业、基础数值、点数与可学习技能，服务器恢复或转层时继续使用这一份基线。 */
    UPROPERTY()
    FExpeditionCharacterBuild CharacterBuild;
    UPROPERTY()
    int64 InventoryGeneration = 0;
    UPROPERTY()
    FBackpackSnapshot Brought;
    UPROPERTY()
    int32 BroughtOrbs = 0;
    UPROPERTY()
    int32 ReturnedOrbs = INDEX_NONE;
    UPROPERTY()
    FBackpackSnapshot Returned;
    UPROPERTY()
    TArray<FPrimaryAssetId> PendingTrophies;
    UPROPERTY()
    FExpeditionDebrief Debrief;
    /** 与个人返还清单同次决定，补领时不从界面战报推导。 */
    UPROPERTY()
    uint8 QuestMask = 0;
    UPROPERTY()
    FExpeditionEventReward EventReward;
    UPROPERTY()
    bool bAcknowledged = false;
    // 个人永久资格在通知客人前先写入权威日志，机关进度也按个人保存。
    UPROPERTY()
    TArray<FName> RescuedResidents;
    UPROPERTY()
    int32 SurveySeed = 0;
    UPROPERTY()
    int32 RunePuzzleStep = 0;

    /** 首次发送和大厅补领都读房主已提交的奖励，热更新后的任务价格不能改变旧收据。 */
    FExpeditionSettlementExtras BuildSettlementExtras() const
    {
        FExpeditionSettlementExtras Extras;
        Extras.QuestMask = QuestMask;
        Extras.EventReward = EventReward;
        Extras.bFinalGuardian = Debrief.Floor == 2 && Debrief.bFinalGuardian && !Debrief.bDefeated;
        Extras.ReturnedOrbs = ReturnedOrbs;
        Extras.PendingTrophies = PendingTrophies;
        Extras.SurveySeed = SurveySeed;
        Extras.RescuedResidents = RescuedResidents;
        return Extras;
    }
};

/** 楼层的逻辑身份跨重启稳定。每次加载创建新的 GenerationId，丢弃上一 World 的在途 RPC。 */
USTRUCT()
struct FExpeditionFloorCheckpoint
{
    GENERATED_BODY()
    UPROPERTY()
    int32 Number = 1;
    UPROPERTY()
    FExpeditionFloorContent Content;
    UPROPERTY()
    int32 Seed = 0;
    UPROPERTY()
    FName SafeRoom;
    UPROPERTY()
    FString LayoutDigest;
    UPROPERTY()
    int64 Revision = 0;
    // 由具体模块按稳定名称、版本写入值数据；不携带运行时 Actor、GE 句柄或池对象。
    UPROPERTY()
    TArray<uint8> RuntimeState;
    // 同代次的失败清单仅保留带入装备和未消耗数量。房主在营地放弃时无需生成楼层即可结清。
    UPROPERTY()
    TMap<FGuid, FBackpackSnapshot> AbandonReturns;
    UPROPERTY()
    TMap<FGuid, int32> AbandonOrbBalances;
};

/** 原房主大厅按角色返回的安全点消耗清单。只包含可离线放弃的带入余量，不含局内战利品和其他成员。 */
USTRUCT()
struct FExpeditionPersonalCheckpoint
{
    GENERATED_BODY()

    UPROPERTY()
    int64 Generation = INDEX_NONE;
    UPROPERTY()
    int64 Revision = 0;
    UPROPERTY()
    int32 ProtectedOrbs = INDEX_NONE;
    UPROPERTY()
    FBackpackSnapshot Snapshot;
};

/** 房主保存的权威单局记录。终局和各成员清单一次提交，随后才允许向所属客户端送达。 */
UCLASS()
class TEST_25D_API UExpeditionJournal : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY()
    int32 Version = 1;
    UPROPERTY()
    int32 ContentVersion = 0;
    UPROPERTY()
    FGuid Expedition;
    UPROPERTY()
    int32 PartySize = 0;
    UPROPERTY()
    EExpeditionOutcome Outcome = EExpeditionOutcome::Active;
    UPROPERTY()
    FExpeditionFloorCheckpoint Floor;
    /** 同一层保存上一份完整快照。只有当前记录恢复失败时，房主才可明确选择这一份。 */
    UPROPERTY()
    FExpeditionFloorCheckpoint PreviousSafePoint;
    UPROPERTY()
    bool bRestoreFailed = false;
    /** 已同意深入但新入口尚未落盘。保留来源楼层全量安全点，旅行中断可重放。 */
    UPROPERTY()
    int32 DestinationFloor = 0;
    UPROPERTY()
    int32 DestinationSeed = 0;
    /** 投票成功时冻结目的地。中途退出后重试旅行不会重抽地区配置。 */
    UPROPERTY()
    FExpeditionFloorContent DestinationContent;
    UPROPERTY()
    TArray<FExpeditionMemberRecord> Members;
};

/** 当前角色本机保存的远征指针。终局导入成功或明确放弃后关闭；换角色用不同槽位。 */
UCLASS()
class TEST_25D_API UExpeditionMemberTicket : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY()
    FGuid Character;
    UPROPERTY()
    FGuid Expedition;
    UPROPERTY()
    bool bHost = false;
    UPROPERTY()
    bool bClosed = false;
    // 本机明确舍弃未确认收益后，晚到的成功收据也不能恢复这张票据。
    UPROPERTY()
    bool bForfeited = false;
    /** 角色终局里程碑随下一场票据继承，即使新局失败也保留。 */
    UPROPERTY()
    bool bVeteranBounty = false;
    bool CanLeadBounty() const
    {
        // 旧票据已成功关闭且带有最终撤离的个人战报时，同样识别该次通关。
        return bVeteranBounty || (bClosed && !bForfeited && Debrief.Floor == 2 && Debrief.bFinalGuardian && !Debrief.bDefeated);
    }
    // 客人最近一次确认的安全点损失清单，离线放弃时也结清带入药品的已知消耗。
    UPROPERTY()
    int64 FallbackGeneration = INDEX_NONE;
    UPROPERTY()
    int64 FallbackRevision = 0;
    UPROPERTY()
    FBackpackSnapshot FallbackInventory;
    UPROPERTY()
    int32 FallbackOrbs = INDEX_NONE;
    UPROPERTY()
    FExpeditionDebrief Debrief;
};

UCLASS()
class TEST_25D_API UExpeditionSessionSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    /** 装配成功后读取同一局，或为新布局生成只创建的权威记录。 */
    bool Open(const FGuid& Expedition, int32 PartySize, int32 Seed, const FString& Digest, FText& Error,
              int32 Floor = 1, bool bRequireRecord = false, const FExpeditionFloorContent* Content = nullptr);
    bool StartNextFloor(int32 NextSeed, FText& Error);
    void NoteRestoreFailure();
    /** 二次确认后重读选中角色、票据、日志和上一安全点。拒绝对已经变化的日志重放旧确认。 */
    static bool UsePreviousCheckpoint(const UMyGameInstance& Game, FGuid Run, int64 FailedRevision,
                                      const FString& ReviewedDigest, FText& Error);
    /** 验证角色重复登记与原库存代次，初次登记将带入清单写入房主磁盘。 */
    bool Admit(const FGuid& Character, const FString& NetworkIdentity, int64 Generation,
               const FBackpackSnapshot& Inventory, FText& Error, int32 BroughtOrbs,
               const FExpeditionCharacterBuild* Build, const FString& Proof, bool bVerifiedLegacyHost);
    /** 首次提交严格比较上代字节。重试允许核验已替换但未完成回读的同一份候选。 */
    bool SaveCheckpoint(const FExpeditionFloorCheckpoint& Checkpoint, FText& Error, bool bRetry = false);
    /** 终局不可逆。按角色取各自返回清单；已提交的同一决定可重发。 */
    bool Decide(EExpeditionOutcome Outcome, const TMap<FGuid, FBackpackSnapshot>& Returned, FText& Error,
                const TMap<FGuid, FExpeditionDebrief>* Reports = nullptr,
                const TMap<FGuid, FExpeditionReturnRewards>* Rewards = nullptr);
    static bool StoreDebrief(FGuid CharacterId, FGuid ExpeditionId, const FExpeditionDebrief& Report, FText& Error);
    bool Acknowledge(const FGuid& Character, FText& Error);
    /** 房间导演通过地点和角色资格检查后，提交个人救援或下一步机关状态。 */
    bool AdvanceCampQuest(const FGuid& Character, FName Resident, int32 NextPuzzleStep, FText& Error);
    const UExpeditionJournal* Current() const
    {
        return Journal;
    }
    const FExpeditionMemberRecord* FindMember(const FGuid& Character) const;
    static const UExpeditionJournal* ReadJournal(const FGuid& Expedition, FString* OutDigest = nullptr);
    /** 打开/关闭本机活动票据均校验角色和旧字节，禁止无意抹去另一场已预留的远征。 */
    static const UExpeditionMemberTicket* ReadTicket(const FGuid& Character, FText& Error);
    static bool SetTicket(const FGuid& Character, const FGuid& Expedition, bool bHost, bool bClose, FText& Error,
                          bool bForfeit = false, bool bFinalGuardian = false);
    /** 所属客户端仅接受本角色、同一活动票据的安全点清单；早于已接收代次的通知直接忽略。 */
    static bool SetTicketFallback(const FGuid& Character, const FGuid& Expedition, int64 InventoryGeneration,
                                  const FBackpackSnapshot& Snapshot, FText& Error, int64 CheckpointRevision = 0,
                                  int32 ProtectedOrbs = INDEX_NONE);
    /** 所属端收到房主已提交的清单。临时写入失败时由本机跨地图重试，不要求房主重新保存。 */
    bool ReceivePersonalCheckpoint(const FGuid& Character, const FGuid& Run, int64 Generation,
                                   const FBackpackSnapshot& Snapshot, FText& Error, int64 Revision, int32 ProtectedOrbs);
    /** 大厅客人核对当前选档和未结票据，只补写从原房主取回的最新消耗，不发放奖励或关票。 */
    bool ReconcileGuestCheckpoint(FGuid Character, FGuid Run, const FExpeditionPersonalCheckpoint& Point, FText& Error);
    /** HUD 与离线放弃只关注当前角色、当前远征尚未写入的消耗。无待写项时返回 INDEX_NONE。 */
    int64 PendingPersonalRevision(const FGuid& Character, const FGuid& Run) const;
    /** 在发起离线放弃或正常退出前再尝试一次。成功和已关闭的票据不再保留候选。 */
    void FlushPersonalCheckpoints();
    /** 取当前服务器为此连接分配的稳定身份。持久日志与大厅补发使用相同格式。 */
    static FString GetMemberNetworkIdentity(const APlayerController& Controller);
    /** 营地使用磁盘原始代次提交房主放弃或个人 ACK；并发的已提交终局具有优先权。 */
    static bool AbandonAtCamp(const FGuid& Expedition, const FGuid& HostCharacter, FText& Error);
    static bool AcknowledgeAtCamp(const FGuid& Expedition, const FGuid& Character, FText& Error);
    virtual void Deinitialize() override;

private:
    /** 一个角色在一局中最多保留一份最新清单。仅持有值快照，不引用已销毁的关卡和控制器。 */
    struct FPersonalCheckpoint
    {
        int64 Generation;
        int64 Revision;
        int32 ProtectedOrbs;
        FBackpackSnapshot Snapshot;
    };
    TMap<TPair<FGuid, FGuid>, FPersonalCheckpoint> PendingPersonalSaves;
    FTSTicker::FDelegateHandle PersonalSaveTicker;
    /** 只在存在未提交清单时运行，队列清空后向核心计时器注销。 */
    bool RetryPersonalSaves(float DeltaTime);
    /** 同一把角色决策锁内区分暂时不可写与票据已关闭、代次错误等永久拒绝。 */
    static bool WritePersonalCheckpoint(const FGuid& Character, const FGuid& Run, int64 Generation,
                                        const FBackpackSnapshot& Snapshot, FText& Error, int64 Revision,
                                        int32 ProtectedOrbs, bool& bRetry);

    // 只有重试安全点时才允许接纳磁盘上的完全相同版本。终局和其他写入仍要求原代次匹配。
    bool Publish(UExpeditionJournal* Next, FText& Error, bool bVerifyCheckpoint = false);
    UPROPERTY(Transient)
    TObjectPtr<UExpeditionJournal> Journal;
    TArray<uint8> Original;
};
