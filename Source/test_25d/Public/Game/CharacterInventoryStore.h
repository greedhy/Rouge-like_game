// 调用链：营地认领、委托兑换或本机接收权威终局 → 核对角色与代次 → 条件更新当前角色槽。
#pragma once

#include "CoreMinimal.h"
#include "UObject/PrimaryAssetId.h"
#include "GameFramework/SaveGame.h"
#include "Roguelike/ExpeditionQuestEvents.h"
#include "CharacterInventoryStore.generated.h"

class UMyGameInstance;
class ULoadScreenSaveGame;
struct FBackpackSnapshot;
struct FBackpackSnapshotSlot;
struct FExpeditionCharacterBuild;
struct FExpeditionMemberRecord;
struct FCharacterInventoryReceipt;
struct FExpeditionQuestAccount;
enum class EExpeditionOutcome : uint8;
enum class EExpeditionQuestOffer : uint8;

enum class ECharacterInventoryClaimState : uint8
{
    None,
    Available,
    PendingForCharacter,
    ClaimedByCharacter,
    ClaimedByOther,
    DestinationOccupied
};

/** 首次选择归属时只创建一次。即使随后断电，也可按原字节继续向相同角色交付。 */
UCLASS()
class TEST_25D_API UCharacterLegacyInventoryClaim : public USaveGame
{
    GENERATED_BODY()

public:
    UPROPERTY(SaveGame)
    FGuid CharacterId;
    UPROPERTY(SaveGame)
    FString LegacyPlayerId;
    UPROPERTY(SaveGame)
    TArray<uint8> LegacyBytes;
};

struct TEST_25D_API FCharacterInventoryStore
{
    /** 菜单和补确认共用库存读取校验。只供本次同步操作访问，不缓存返回的临时角色对象。 */
    static const ULoadScreenSaveGame* ReadVerifiedProfile(const UMyGameInstance& Game, FText& Error);
    /** 选档页校验已解码的角色或备份，不要求当前游戏实例选中该角色。 */
    static bool CheckSavedProfile(const ULoadScreenSaveGame& Profile, FText& Error);
    /** 校验个人放弃清单的物品、装备与仓库实例唯一性。可接受初始角色首次从服务器取得的背包容量。 */
    static bool IsValidPersonalReturn(const FBackpackSnapshot& Returned,
                                      TConstArrayView<FBackpackSnapshotSlot> Vault = {});
    /** 与结算收据使用相同的文本规范化规则，比较完整背包和装备快照。 */
    static bool SamePersonalItems(const FBackpackSnapshot& A, const FBackpackSnapshot& B);
    /** 用实际投递规则核对已决定的返还清单。已入账时比较原始收据，不使用交易后的现有库存。 */
    static bool CheckHostReturn(FGuid Run, EExpeditionOutcome Outcome, const FExpeditionMemberRecord& Member,
                                const FCharacterInventoryReceipt* Receipt);
    /** 仅用于仍在预留中的角色。关票前库存必须恰好是本次结算的结果，已关票后的正常消耗不走此检查。 */
    static bool MatchesOpenReceipt(const ULoadScreenSaveGame& Profile, FGuid Run, int64 FallbackGeneration);
    /** 从本机所选角色读取联合快照；成功且代次为 0 时应沿用新角色初始容量。 */
    static bool Load(const UMyGameInstance& Game, FBackpackSnapshot& OutSnapshot, int64& OutGeneration,
                     FText& OutError, int32* OutOrbs = nullptr, TArray<FPrimaryAssetId>* OutPending = nullptr,
                     FExpeditionCharacterBuild* OutBuild = nullptr, FPrimaryAssetId* OutPaidPattern = nullptr);
    /** 仅更新调用者载入的库存代次，人物属性和世界进度均沿用重新读取的角色档。 */
    static bool Save(const UMyGameInstance& Game, const FBackpackSnapshot& Snapshot, int64 ExpectedGeneration,
                     int64& OutGeneration, FText& OutError);
    /** 本机原子提交终局、返还库存与个人委托。重复投递必须与原结局、代次和奖励一致。 */
    static bool ApplyExpeditionDecision(const UMyGameInstance& Game, const FGuid& ExpeditionId,
                                        EExpeditionOutcome Outcome, const FBackpackSnapshot& Snapshot,
                                        int64 ExpectedGeneration, FText& OutError, bool bOfflineForfeit = false,
                                        int32 ReturnedOrbs = INDEX_NONE,
                                        const TArray<FPrimaryAssetId>& PendingTrophies = {},
                                        bool bFinalGuardian = false, uint8 QuestMask = 0,
                                        const FExpeditionEventReward& EventReward = {});
    /** 从同一次角色档读取已入账印记、许可、库存代次和元素球，不预支进行中的委托。 */
    static bool ReadQuestShop(const UMyGameInstance& Game, FExpeditionQuestAccount& Out, int64& OutGeneration,
                              int32& OutOrbs, FText& Error);
    /** 本机营地按当前目录复核价格和资格，扣款、授权与发球在同一次角色档提交中生效。 */
    static bool RedeemQuestOffer(const UMyGameInstance& Game, EExpeditionQuestOffer Offer, int64 ExpectedGeneration,
                                 FText& Error);
    /** 在本机营地将可放入的待领赏格转入背包，库存和已领标志同档提交。 */
    static bool ClaimPendingTrophies(const UMyGameInstance& Game, int32& OutCount, FText& Error);
    /** 只读查看旧档；可选预览与摘要供玩家核实，再次确认时可拒绝已改动的来源。 */
    static bool InspectLegacy(const UMyGameInstance& Game, const FString& LegacyPlayerId,
                              ECharacterInventoryClaimState& OutState, FText& OutError,
                              FBackpackSnapshot* OutPreview = nullptr, FString* OutSourceDigest = nullptr);
    /** 显式认领，冻结该旧档的唯一主人与原始内容，支持在角色持久化之前中断后重试。 */
    static bool ClaimLegacy(const UMyGameInstance& Game, const FString& LegacyPlayerId, FText& OutError,
                            const FString& ExpectedSourceDigest = FString());
    /** 认领账本以旧账号身份命名，与可变槽号、角色名字无关。 */
    static FString LegacyClaimSlotName(const FString& LegacyPlayerId);
};
