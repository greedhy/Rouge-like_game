// 营地认领、委托商店或远征收据投递 → 核对角色、结局与库存代次 → 原子提交库存和委托账户。
#include "Game/CharacterInventoryStore.h"
#include "Game/CampSupplyRules.h"
#include "Game/ExpeditionCamp.h"

#include "Backpack/BackpackPersistence.h"
#include "Backpack/InventorySaveLock.h"
#include "Backpack/ItemDefinition.h"
#include "Camp/CampSanctuary.h"
#include "Engine/World.h"
#include "Equipment/EquipmentGenerator.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "GameFramework/PlayerController.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionCharacterBuild.h"
#include "Roguelike/ExpeditionQuests.h"
#include "Roguelike/ExpeditionRuneState.h"
#include "UI/HUD/LoadScreenHUD.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

#define LOCTEXT_NAMESPACE "CharacterInventoryStore"

namespace
{
    /** 恢复时还需 PlayerState 用实际职业目录验证装备与能力。此处只接受内部一致的持久数据。 */
    bool IsSnapshotValid(const FBackpackSnapshot& Snapshot, bool bAllowLegacyMissingId = false,
                         TConstArrayView<FBackpackSnapshotSlot> Vault = {})
    {
        if (Snapshot.Capacity < 0 || Snapshot.Capacity != Snapshot.Slots.Num() ||
            Snapshot.Revision < 0 || Snapshot.EquipmentRevision < 0)
        {
            return false;
        }
        TSet<FGuid> Instances;
        TSet<FGameplayTag> Occupied;
        // 所有入口（包括客人结算、旧档认领和工房）都核对三处的实例身份。
        if (Vault.Num() > CampSupplies::VaultCapacity)
        {
            return false;
        }
        for (const auto& Slot : Vault)
        {
            if (Slot.IsEmpty() || !Slot.ItemInstanceId.IsValid() || Instances.Contains(Slot.ItemInstanceId) ||
                !FEquipmentGenerator::ValidateRoll(Slot.RollData))
            {
                return false;
            }
            Instances.Add(Slot.ItemInstanceId);
        }
        for (const FEquipmentSlot& Slot : Snapshot.Equipment)
        {
            if (!Slot.SlotTag.IsValid() || Occupied.Contains(Slot.SlotTag) || !Slot.ItemDefinitionId.IsValid() ||
                !Slot.ItemInstanceId.IsValid() || Instances.Contains(Slot.ItemInstanceId) ||
                !FEquipmentGenerator::ValidateRoll(Slot.RollData))
            {
                return false;
            }
            Instances.Add(Slot.ItemInstanceId);
            Occupied.Add(Slot.SlotTag);
        }
        for (const FBackpackSnapshotSlot& Slot : Snapshot.Slots)
        {
            if (Slot.Quantity < 0 || Slot.ItemDefinitionId.IsValid() != (Slot.Quantity > 0) ||
                !FEquipmentGenerator::ValidateRoll(Slot.RollData))
            {
                return false;
            }
            if (Slot.Quantity == 0)
            {
                if (Slot.ItemInstanceId.IsValid() || Slot.RollData.GenerationVersion != 0)
                {
                    return false;
                }
                continue;
            }
            if ((!Slot.ItemInstanceId.IsValid() && !bAllowLegacyMissingId) ||
                (Slot.ItemInstanceId.IsValid() && Instances.Contains(Slot.ItemInstanceId)))
            {
                return false;
            }
            Instances.Add(Slot.ItemInstanceId);
        }
        return true;
    }

    /** 空格数量和默认容量不构成待转移财物。 */
    bool HasItems(const FBackpackSnapshot& Snapshot)
    {
        return !Snapshot.Equipment.IsEmpty() || Snapshot.Slots.ContainsByPredicate(
            [](const FBackpackSnapshotSlot& Slot) { return !Slot.IsEmpty(); });
    }

    /** 只有成功撤离的收据可携带委托奖励。旧档没有委托字段，按零贡献读取。 */
    bool IsQuestPayoutValid(EExpeditionOutcome Outcome, uint8 QuestMask, const FExpeditionEventReward& EventReward)
    {
        return ExpeditionQuests::IsValidMask(QuestMask) && EventReward.IsValid() &&
               (Outcome == EExpeditionOutcome::Extracted || (QuestMask == 0 && EventReward.IsEmpty()));
    }

    // 选档核对和正式读档共用完整校验，调用方单独确定角色来自哪个槽位。
    bool CheckProfileData(const ULoadScreenSaveGame* Profile, FGuid ExpectedCharacter, FText& Error)
    {
        if (!Profile || Profile->SaveSlotStatus != Taken || Profile->CharacterId != ExpectedCharacter ||
            Profile->InventoryGeneration < 0 || Profile->ElementOrbs < 0 ||
            Profile->ElementOrbs > FExpeditionRuneState::MaxBalance ||
            !IsSnapshotValid(Profile->Inventory, false, Profile->CampVault) ||
            (Profile->InventoryGeneration > 0 && Profile->Inventory.Capacity == 0) ||
            (Profile->InventoryGeneration == 0 &&
             (Profile->ElementOrbs != 0 || Profile->Inventory.Capacity != 0 || HasItems(Profile->Inventory) ||
              !Profile->CampVault.IsEmpty() || !Profile->ClaimedLegacyInventory.IsEmpty() ||
              !Profile->InventoryExtractionReceipts.IsEmpty())))
        {
            Error = LOCTEXT("CorruptProfile", "角色身份或装备档案不一致，原存档已保留。");
            return false;
        }
        const auto& Account = Profile->QuestAccount;
        if (!Account.IsValid() ||
            (Account.ForgePattern != FPrimaryAssetId() &&
             Account.ForgePattern != CampSupplyRules::ClassPattern(Profile->Profession)) ||
            (Profile->InventoryGeneration == 0 &&
             (Account.Marks != 0 || Account.SuccessfulRuns != 0 || Account.bSupplyPermit || Account.bBranchChart ||
              Account.ForgePattern.IsValid())))
        {
            Error = LOCTEXT("CorruptQuestAccount", "角色委托账户与库存记录不一致，原存档已保留。");
            return false;
        }
        for (const auto& Pair : Profile->InventoryExtractionReceipts)
        {
            const auto& Receipt = Pair.Value;
            if (!IsQuestPayoutValid(Receipt.Outcome, Receipt.QuestMask, Receipt.EventReward))
            {
                Error = LOCTEXT("CorruptQuestReceipt", "角色委托奖励与远征结局不一致，原存档已保留。");
                return false;
            }
            const bool bKnownOutcome = Receipt.Outcome != EExpeditionOutcome::Active;
            const bool bWrongOutcome =
                bKnownOutcome && (!IsTerminalExpeditionOutcome(Receipt.Outcome) ||
                                  (Receipt.bOfflineForfeit && Receipt.Outcome != EExpeditionOutcome::Abandoned) ||
                                  (Receipt.Outcome != EExpeditionOutcome::Extracted &&
                                   (Receipt.FinalGuardianState == 1 || !Receipt.PendingTrophies.IsEmpty())));
            if (Receipt.FinalGuardianState < -1 || Receipt.FinalGuardianState > 1 || bWrongOutcome ||
                (Receipt.bOfflineForfeit && Receipt.FinalGuardianState == 1) || Receipt.PendingTrophies.Num() > 2 ||
                Receipt.ClaimedTrophyMask >= (1u << Receipt.PendingTrophies.Num()) ||
                Receipt.PendingTrophies.ContainsByPredicate(
                    [](const FPrimaryAssetId& Id)
                    {
                        return !Id.IsValid();
                    }))
            {
                Error = LOCTEXT("BadPending", "角色待领赏格与原有回执不一致。");
                return false;
            }
        }
        return true;
    }

    /** 保留本次实际读取的完整档案字节，最终提交以它为前提，避免覆盖另一角色或检查点。 */
    ULoadScreenSaveGame* ReadProfile(const UMyGameInstance& Game, TArray<uint8>& Bytes, FText& Error)
    {
        if (!Game.SelectedCharacterId.IsValid() || Game.LoadSlotName.IsEmpty() ||
            !FVerifiedLocalSave::LoadDataFromSlot(Bytes, Game.LoadSlotName, Game.LoadSlotIndex))
        {
            Error = LOCTEXT("SelectAgain", "无法读取已选角色，请返回存档页重新选择。");
            return nullptr;
        }
        auto* Profile = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Bytes));
        return CheckProfileData(Profile, Game.SelectedCharacterId, Error) ? Profile : nullptr;
    }

    /** 只更新在刚读取角色上修改的字段，并保留存档蓝图子类及全部其他进度。 */
    bool Commit(const UMyGameInstance& Game, ULoadScreenSaveGame& Profile, const TArray<uint8>& Original,
                const FBackpackSnapshot& Snapshot, FText& Error)
    {
        if (Profile.InventoryGeneration == MAX_int64 || !IsSnapshotValid(Snapshot, false, Profile.CampVault) ||
            Snapshot.Capacity == 0)
        {
            Error = LOCTEXT("InvalidSnapshot", "背包容量、槽位、物品实例或装备词条无效，无法提交。");
            return false;
        }
        Profile.Inventory = Snapshot;
        ++Profile.InventoryGeneration;
        TArray<uint8> Bytes;
        if (!FJsonSaveCodec::Encode(Profile, Bytes, Error))
        {
            Error = LOCTEXT("Serialization", "无法序列化角色的背包与装备。");
            return false;
        }
        return FVerifiedLocalSave::WriteJson(Game.LoadSlotName, Game.LoadSlotIndex, Bytes, &Original, Error);
    }

    /** 跨进程只锁当前档的库存事务；读取世界检查点等其他写入仍由角色槽的字节比较处理。 */
    FString ProfileMutex(const UMyGameInstance& Game)
    {
        return InventorySaveLock::CharacterInventory(Game.SelectedCharacterId);
    }

    bool ReportBusy(FText& Error)
    {
        Error = LOCTEXT("Busy", "背包正在另一个进程中处理，请稍后重试。");
        return false;
    }

    /** 保留旧收据的二进制序列化顺序。仅包含背包与装备，不包含角色等级或世界状态。 */
    FString RawSnapshotDigest(const FBackpackSnapshot& Snapshot)
    {
        TArray<uint8> Bytes;
        FMemoryWriter Buffer(Bytes);
        FObjectAndNameAsStringProxyArchive Writer(Buffer, false);
        Writer.ArNoDelta = true;
        Writer.ArIsSaveGame = true;
        FBackpackSnapshot::StaticStruct()->SerializeItem(Writer, const_cast<FBackpackSnapshot*>(&Snapshot), nullptr);
        return FSHA1::HashBuffer(Bytes.GetData(), Bytes.Num()).ToString();
    }

    // 与 JSON 存档使用同一文本导出规则。默认空文本读回后可能带有不同的 UE 历史标记。
    // 编辑器导出普通字面量，独立游戏读回后会附加 INVTEXT。只统一这两种字面量，保留本地化键。
    void NormalizeReceiptText(FText& Value)
    {
        FString Buffer;
        FTextStringHelper::WriteToBuffer(Buffer, Value, true);
        if (Value.IsCultureInvariant() || Buffer.StartsWith(TEXT("\"")))
        {
            Value = Value.IsEmpty() ? FText::GetEmpty() : FText::AsCultureInvariant(Value.ToString());
            return;
        }
        FText Parsed;
        const TCHAR* End = FTextStringHelper::ReadFromBuffer(*Buffer, Parsed, nullptr, nullptr, true);
        if (End && !*End)
        {
            Value = MoveTemp(Parsed);
        }
    }

    // 在副本上规范化，避免改变实际发放物品的显示。空槽和药水也会序列化默认的稀有度文本。
    FString SnapshotDigest(FBackpackSnapshot Snapshot)
    {
        const auto NormalizeRoll = [](FEquipmentRollData& Roll)
        {
            NormalizeReceiptText(Roll.RarityName);
            for (auto& Affix : Roll.Affixes)
            {
                NormalizeReceiptText(Affix.DisplayName);
            }
        };
        for (auto& Slot : Snapshot.Slots)
        {
            NormalizeRoll(Slot.RollData);
        }
        for (auto& Slot : Snapshot.Equipment)
        {
            NormalizeRoll(Slot.RollData);
        }
        return RawSnapshotDigest(Snapshot);
    }

    // 历史角色可能已经用未规范化的 JSON 读回值签收。兼容时也必须匹配完整快照摘要。
    bool MatchesSnapshot(const FString& Digest, const FBackpackSnapshot& Snapshot)
    {
        return Digest == SnapshotDigest(Snapshot) || Digest == RawSnapshotDigest(Snapshot);
    }

    struct FLegacySource
    {
        ECharacterInventoryClaimState State = ECharacterInventoryClaimState::None;
        TArray<uint8> Bytes;
        FBackpackSnapshot Snapshot;
        FString Digest;
    };

    /** 账本存在时一律使用冻结的版本；旧文件损坏或不存在均不能将同一次认领重新分给他人。 */
    bool ReadSource(const ULoadScreenSaveGame& Profile, const FString& Id, FLegacySource& Source, FText& Error)
    {
        if (!FServerLocalBackpackPersistenceProvider::IsValidPlayerId(Id))
        {
            Error = LOCTEXT("InvalidAccount", "无法确定旧背包所属的本机玩家。");
            return false;
        }
        const FString ClaimSlot = FCharacterInventoryStore::LegacyClaimSlotName(Id);
        const bool bReserved = FVerifiedLocalSave::DoesSaveGameExist(ClaimSlot, 0);
        if (bReserved)
        {
            const auto* Claim =
                Cast<UCharacterLegacyInventoryClaim>(FVerifiedLocalSave::LoadGameFromSlot(ClaimSlot, 0));
            if (!Claim || !Claim->CharacterId.IsValid() || Claim->LegacyPlayerId != Id || Claim->LegacyBytes.IsEmpty())
            {
                Error = LOCTEXT("BrokenClaim", "旧背包归属记录无法核验，请保留存档以便恢复。");
                return false;
            }
            if (Claim->CharacterId != Profile.CharacterId)
            {
                Source.State = ECharacterInventoryClaimState::ClaimedByOther;
                return true;
            }
            if (Profile.ClaimedLegacyInventory == Id)
            {
                Source.State = ECharacterInventoryClaimState::ClaimedByCharacter;
                return true;
            }
            Source.Bytes = Claim->LegacyBytes;
        }
        else
        {
            const FString OldSlot = FServerLocalBackpackPersistenceProvider::MakeSaveSlotName(Id);
            if (Profile.ClaimedLegacyInventory == Id)
            {
                Error = LOCTEXT("MissingClaim", "角色的领取记录与本机旧背包归属不一致。");
                return false;
            }
            if (!FVerifiedLocalSave::DoesSaveGameExist(OldSlot, 0))
            {
                return true;
            }
            if (!FVerifiedLocalSave::LoadDataFromSlot(Source.Bytes, OldSlot, 0))
            {
                Error = LOCTEXT("OldRead", "旧背包无法读取，请保留文件并重试。");
                return false;
            }
        }
        const auto* Old = Cast<UBackpackPersistenceSaveGame>(FJsonSaveCodec::Decode(Source.Bytes));
        if (!Old || Old->PlayerId != Id || !IsSnapshotValid(Old->Snapshot, true) ||
            (Old->Snapshot.Capacity == 0 && HasItems(Old->Snapshot)))
        {
            Error = LOCTEXT("OldInvalid", "旧背包的持有人、槽位或物品无效，无法转入角色。");
            return false;
        }
        if (!HasItems(Old->Snapshot))
        {
            return true;
        }
        if (!Profile.ClaimedLegacyInventory.IsEmpty() || HasItems(Profile.Inventory) || !Profile.CampVault.IsEmpty())
        {
            Source.State = ECharacterInventoryClaimState::DestinationOccupied;
            return true;
        }
        Source.Snapshot = Old->Snapshot;
        Source.Digest = FSHA1::HashBuffer(Source.Bytes.GetData(), Source.Bytes.Num()).ToString();
        Source.State = bReserved ? ECharacterInventoryClaimState::PendingForCharacter
                                 : ECharacterInventoryClaimState::Available;
        return true;
    }
}

// 仅校验本次读到的镜像，选档不会通过角色认领或选角流程改写旧档。
bool FCharacterInventoryStore::CheckSavedProfile(const ULoadScreenSaveGame& Profile, FText& Error)
{
    Error = FText::GetEmpty();
    return Profile.CharacterId.IsValid() && CheckProfileData(&Profile, Profile.CharacterId, Error);
}

// 大厅补送时复用结算的库存约束，避免先保存一份在离线放弃时才发现无法入账的清单。
bool FCharacterInventoryStore::IsValidPersonalReturn(const FBackpackSnapshot& Returned,
                                                     TConstArrayView<FBackpackSnapshotSlot> Vault)
{
    return Returned.Capacity > 0 && IsSnapshotValid(Returned, false, Vault);
}

// 扣完一格时 Clear 构造默认空文本，独立游戏读回同一 JSON 字面量时会附加文化标记。
// 复用收据摘要，避免把这种差异当作换装，实例、数量、词条和修订号仍逐字段参与序列化。
bool FCharacterInventoryStore::SamePersonalItems(const FBackpackSnapshot& A, const FBackpackSnapshot& B)
{
    return SnapshotDigest(A) == SnapshotDigest(B);
}

// 不写盘，不跨调用保留内存副本。复用物品、仓库、账户与奖励的完整读取校验。
const ULoadScreenSaveGame* FCharacterInventoryStore::ReadVerifiedProfile(const UMyGameInstance& Game, FText& Error)
{
    TArray<uint8> Bytes;
    Error = FText::GetEmpty();
    return ReadProfile(Game, Bytes, Error);
}

// 只在个人结果已写入但票据尚未关闭时比对。未收到安全点的旧票据没有可比较的出发代次。
bool FCharacterInventoryStore::MatchesOpenReceipt(const ULoadScreenSaveGame& Profile, FGuid Run,
                                                  int64 FallbackGeneration)
{
    const auto* Receipt = Profile.InventoryExtractionReceipts.Find(Run);
    return Receipt && Profile.InventoryGeneration > 0 &&
           Receipt->BaselineGeneration == Profile.InventoryGeneration - 1 &&
           (FallbackGeneration == INDEX_NONE || FallbackGeneration == Receipt->BaselineGeneration) &&
           IsQuestPayoutValid(Receipt->Outcome, Receipt->QuestMask, Receipt->EventReward) &&
           (Receipt->ReturnedOrbs == INDEX_NONE || Receipt->ReturnedOrbs == Profile.ElementOrbs) &&
           MatchesSnapshot(Receipt->SnapshotDigest, Profile.Inventory);
}

bool FCharacterInventoryStore::Load(const UMyGameInstance& Game, FBackpackSnapshot& OutSnapshot, int64& OutGeneration,
                                    FText& OutError, int32* OutOrbs, TArray<FPrimaryAssetId>* OutPending,
                                    FExpeditionCharacterBuild* OutBuild, FPrimaryAssetId* OutPaidPattern)
{
    if (OutPaidPattern)
    {
        *OutPaidPattern = {};
    }
    OutSnapshot = {};
    OutGeneration = 0;
    if (OutBuild)
    {
        *OutBuild = {};
    }
    if (OutPending)
    {
        OutPending->Reset();
    }
    if (OutOrbs)
    {
        *OutOrbs = 0;
    }
    OutError = FText::GetEmpty();
    TArray<uint8> Bytes;
    const auto* Profile = ReadProfile(Game, Bytes, OutError);
    if (!Profile)
    {
        return false;
    }
    OutSnapshot = Profile->Inventory;
    if (OutPaidPattern)
    {
        *OutPaidPattern = Profile->QuestAccount.ForgePattern;
    }
    if (OutBuild)
    {
        *OutBuild = FExpeditionCharacterBuild::FromProfile(*Profile);
    }
    if (OutPending)
    {
        for (const auto& Pair : Profile->InventoryExtractionReceipts)
        {
            for (int32 Index = 0; Index < Pair.Value.PendingTrophies.Num(); ++Index)
            {
                if ((Pair.Value.ClaimedTrophyMask & (1u << Index)) == 0)
                {
                    OutPending->Add(Pair.Value.PendingTrophies[Index]);
                }
            }
        }
    }
    OutGeneration = Profile->InventoryGeneration;
    if (OutOrbs)
    {
        *OutOrbs = Profile->ElementOrbs;
    }
    return true;
}

bool FCharacterInventoryStore::Save(const UMyGameInstance& Game, const FBackpackSnapshot& Snapshot,
                                    int64 ExpectedGeneration, int64& OutGeneration, FText& OutError)
{
    OutGeneration = ExpectedGeneration;
    OutError = FText::GetEmpty();
    FSystemWideCriticalSection Guard(ProfileMutex(Game));
    if (!Guard.IsValid())
    {
        return ReportBusy(OutError);
    }
    if (!FExpeditionRecovery::IsCharacterFree(Game.SelectedCharacterId, OutError))
    {
        return false;
    }
    TArray<uint8> Bytes;
    auto* Profile = ReadProfile(Game, Bytes, OutError);
    if (!Profile)
    {
        return false;
    }
    if (Profile->InventoryGeneration != ExpectedGeneration)
    {
        OutError = LOCTEXT("StaleGeneration", "角色的背包已被更新，请重新载入后再保存。");
        return false;
    }
    if (!Commit(Game, *Profile, Bytes, Snapshot, OutError))
    {
        return false;
    }
    OutGeneration = Profile->InventoryGeneration;
    return true;
}

namespace
{
    /** 原始投递与核对共用入账前置条件，不计算增量或发放奖励。 */
    bool ValidDelivery(FGuid ExpeditionId, EExpeditionOutcome Outcome, const FBackpackSnapshot& Snapshot,
                       int64 ExpectedGeneration, bool bOfflineForfeit, int32 ReturnedOrbs,
                       const TArray<FPrimaryAssetId>& PendingTrophies, bool bFinalGuardian, uint8 QuestMask,
                       const FExpeditionEventReward& EventReward)
    {
        if (!ExpeditionId.IsValid() || !IsTerminalExpeditionOutcome(Outcome) || ExpectedGeneration < 0 ||
            (bOfflineForfeit && Outcome != EExpeditionOutcome::Abandoned) ||
            !IsQuestPayoutValid(Outcome, QuestMask, EventReward) ||
            (Outcome != EExpeditionOutcome::Extracted && (bFinalGuardian || !PendingTrophies.IsEmpty())))
        {
            return false;
        }
        return IsSnapshotValid(Snapshot) && Snapshot.Capacity > 0 && ReturnedOrbs >= INDEX_NONE &&
               ReturnedOrbs <= FExpeditionRuneState::MaxBalance && PendingTrophies.Num() <= 2 &&
               !PendingTrophies.ContainsByPredicate(
                   [](const FPrimaryAssetId& Item)
                   {
                       return !Item.IsValid();
                   });
    }

    /** 只比较首次交付时的事实，领取赏格位掩码及后续营地消费不参与重复投递校验。 */
    bool SameDelivery(const FCharacterInventoryReceipt& Prior, EExpeditionOutcome Outcome,
                      const FBackpackSnapshot& Snapshot, int64 ExpectedGeneration, bool bOfflineForfeit,
                      int32 ReturnedOrbs, const TArray<FPrimaryAssetId>& PendingTrophies, bool bFinalGuardian,
                      uint8 QuestMask, const FExpeditionEventReward& EventReward)
    {
        return (Prior.Outcome == EExpeditionOutcome::Active || Prior.Outcome == Outcome) &&
               Prior.BaselineGeneration == ExpectedGeneration && MatchesSnapshot(Prior.SnapshotDigest, Snapshot) &&
               Prior.bOfflineForfeit == bOfflineForfeit && Prior.ReturnedOrbs == ReturnedOrbs &&
               Prior.PendingTrophies == PendingTrophies && Prior.QuestMask == QuestMask &&
               Prior.EventReward == EventReward &&
               (Prior.FinalGuardianState < 0 || Prior.FinalGuardianState == int8(bFinalGuardian));
    }
} // namespace

// 核对房主已冻结的返还清单与角色收据，不走入账和关票流程。
bool FCharacterInventoryStore::CheckHostReturn(FGuid Run, EExpeditionOutcome Outcome,
                                               const FExpeditionMemberRecord& Member,
                                               const FCharacterInventoryReceipt* Receipt)
{
    const auto Extras = Member.BuildSettlementExtras();
    return ValidDelivery(Run, Outcome, Member.Returned, Member.InventoryGeneration, false, Extras.ReturnedOrbs,
                         Extras.PendingTrophies, Extras.bFinalGuardian, Extras.QuestMask, Extras.EventReward) &&
           (!Receipt ||
            SameDelivery(*Receipt, Outcome, Member.Returned, Member.InventoryGeneration, false, Extras.ReturnedOrbs,
                         Extras.PendingTrophies, Extras.bFinalGuardian, Extras.QuestMask, Extras.EventReward));
}

// 房主发来的终局和客人离线放弃都写入同一角色代次。重复投递在关闭票据前可安全到达此处。
bool FCharacterInventoryStore::ApplyExpeditionDecision(const UMyGameInstance& Game, const FGuid& ExpeditionId,
                                                       EExpeditionOutcome Outcome, const FBackpackSnapshot& Snapshot,
                                                       int64 ExpectedGeneration, FText& OutError, bool bOfflineForfeit,
                                                       int32 ReturnedOrbs,
                                                       const TArray<FPrimaryAssetId>& PendingTrophies,
                                                       bool bFinalGuardian, uint8 QuestMask,
                                                       const FExpeditionEventReward& EventReward)
{
    OutError = FText::GetEmpty();
    if (!ValidDelivery(ExpeditionId, Outcome, Snapshot, ExpectedGeneration, bOfflineForfeit, ReturnedOrbs,
                       PendingTrophies, bFinalGuardian, QuestMask, EventReward))
    {
        OutError = LOCTEXT("InvalidReceipt", "撤离收据的身份、代次或物品无效。");
        return false;
    }
    FSystemWideCriticalSection Guard(ProfileMutex(Game));
    if (!Guard.IsValid())
    {
        return ReportBusy(OutError);
    }
    TArray<uint8> Bytes;
    auto* Profile = ReadProfile(Game, Bytes, OutError);
    if (!Profile)
    {
        return false;
    }
    if (const auto* Prior = Profile->InventoryExtractionReceipts.Find(ExpeditionId))
    {
        // 先核对原始收据，再考虑当前库存代次。重发时即使已消费印记，也只补确认，不改余额。
        if (SameDelivery(*Prior, Outcome, Snapshot, ExpectedGeneration, bOfflineForfeit, ReturnedOrbs, PendingTrophies,
                         bFinalGuardian, QuestMask, EventReward))
        {
            return true;
        }
        OutError = LOCTEXT("ReceiptConflict", "同次远征已记录不同的结算结果，未更改角色档。");
        return false;
    }
    if (Profile->InventoryGeneration != ExpectedGeneration)
    {
        OutError = LOCTEXT("BaselineConflict", "角色库存已偏离出发时的代次，无法导入该收据。");
        return false;
    }
    // 两类奖励在同一次角色写入中只推进一局长期进度。写盘失败时不单独发布余额或收据。
    if ((QuestMask != 0 || !EventReward.IsEmpty()) && !Profile->QuestAccount.Credit(QuestMask, EventReward))
    {
        OutError = LOCTEXT("QuestCreditFailed", "无法登记本次委托奖励，请检查角色档案后重试结算。");
        return false;
    }
    auto& Record = Profile->InventoryExtractionReceipts.Add(ExpeditionId);
    Record.BaselineGeneration = ExpectedGeneration;
    Record.Outcome = Outcome;
    Record.SnapshotDigest = SnapshotDigest(Snapshot);
    Record.bOfflineForfeit = bOfflineForfeit;
    Record.FinalGuardianState = int8(bFinalGuardian);
    Record.ReturnedOrbs = ReturnedOrbs;
    Record.QuestMask = QuestMask;
    Record.EventReward = EventReward;
    Record.PendingTrophies = PendingTrophies;
    if (ReturnedOrbs >= 0)
    {
        Profile->ElementOrbs = ReturnedOrbs;
    }
    return Commit(Game, *Profile, Bytes, Snapshot, OutError);
}

// 预览不占用角色。读取同一份已提交快照，避免把旧余额和新的库存代次拼在一起。
bool FCharacterInventoryStore::ReadQuestShop(const UMyGameInstance& Game, FExpeditionQuestAccount& Out,
                                             int64& OutGeneration, int32& OutOrbs, FText& Error)
{
    Out = {};
    OutGeneration = INDEX_NONE;
    OutOrbs = 0;
    Error = FText::GetEmpty();
    TArray<uint8> Bytes;
    const auto* Profile = ReadProfile(Game, Bytes, Error);
    if (!Profile)
    {
        return false;
    }
    Out = Profile->QuestAccount;
    OutGeneration = Profile->InventoryGeneration;
    OutOrbs = Profile->ElementOrbs;
    return true;
}

// 两个商店和整备共用角色锁与远征预留。候选来自磁盘独立副本，变更失败后直接丢弃，绝不提交一半。
static bool UpdateCampInventory(const UMyGameInstance& Game, FGuid ExpectedCharacter, int64 ExpectedGeneration,
                                FText& Error, TFunctionRef<bool(ULoadScreenSaveGame&)> Change)
{
    Error = FText::GetEmpty();
    if (!ExpectedCharacter.IsValid() || ExpectedCharacter != Game.SelectedCharacterId)
    {
        Error = LOCTEXT("CampCharacterChanged", "已切换角色，请重新打开整备页面。");
        return false;
    }
    if (const auto* World = Game.GetWorld())
    {
        const auto* Rooms = Game.GetSubsystem<URoomSubsystem>();
        const auto* LocalPlayer = Game.GetFirstLocalPlayerController();
        // 新营地独立加载并拥有自己的控制器。旧安装的选档 HUD 仍可整备，大厅和战斗世界均不能成交。
        const bool bSanctuary = LocalPlayer && LocalPlayer->IsA<ACampSanctuaryController>() &&
                                World->GetAuthGameMode<ACampSanctuaryGameMode>();
        const bool bLegacyMenu = LocalPlayer && Cast<ALoadScreenHUD>(LocalPlayer->GetHUD());
        if (World->GetNetMode() != NM_Standalone || !Rooms || Rooms->State != ERoomFlowState::Idle ||
            (!bSanctuary && !bLegacyMenu))
        {
            Error = LOCTEXT("QuestShopCampOnly", "请回到自己的营地后再兑换委托补给。");
            return false;
        }
    }

    // 与出发预留使用同一把角色锁，防止检查后又被别的进程带着旧余额出发。
    FSystemWideCriticalSection Guard(ProfileMutex(Game));
    if (!Guard.IsValid())
    {
        return ReportBusy(Error);
    }
    if (!FExpeditionRecovery::IsCharacterFree(Game.SelectedCharacterId, Error))
    {
        return false;
    }
    TArray<uint8> Original;
    auto* Profile = ReadProfile(Game, Original, Error);
    if (!Profile)
    {
        return false;
    }
    if (Profile->InventoryGeneration != ExpectedGeneration)
    {
        Error = LOCTEXT("QuestShopChanged", "角色库存已更新，请刷新委托商店后重新选择。");
        return false;
    }
    if (!Change(*Profile))
    {
        return false;
    }
    // 每次成交都推进库存代次，包含只解锁许可、不增加元素球的购买。
    return Commit(Game, *Profile, Original, Profile->Inventory, Error);
}

// 普通补给保留既有价格、许可和球数规则。
bool FCharacterInventoryStore::RedeemQuestOffer(const UMyGameInstance& Game, EExpeditionQuestOffer Offer,
                                                int64 ExpectedGeneration, FText& Error)
{
    return UpdateCampInventory(Game, Game.SelectedCharacterId, ExpectedGeneration, Error,
                               [&](ULoadScreenSaveGame& Profile)
                               {
                                   return Profile.QuestAccount.Redeem(Offer, Profile.ElementOrbs, Error);
                               });
}

// 预留时显示的是上次实际提交的随身库存；在途战利品与待撤离印记不在这个页面结算。
bool CampSupplies::Read(const UMyGameInstance& Game, FCampSuppliesView& Out, FText& Error)
{
    Out = {};
    Error = FText::GetEmpty();
    TArray<uint8> Bytes;
    const auto* Profile = ReadProfile(Game, Bytes, Error);
    if (!Profile)
    {
        return false;
    }
    const auto* Camp = ExpeditionCamp::ReadServices(Game, Error);
    if (!Error.IsEmpty() || !CampSupplyRules::Describe(*Profile, Camp, Out, Error))
    {
        return false;
    }
    FText Reason;
    if (!FExpeditionRecovery::IsCharacterFree(Profile->CharacterId, Reason))
    {
        Out.ReadOnlyReason = Reason.IsEmpty() ? TEXT("远征尚未结算，暂时只能查看。") : Reason.ToString();
    }
    else if (Profile->InventoryGeneration == 0)
    {
        Out.ReadOnlyReason = TEXT("首次出发使用职业初始背包。完成首次结算后可整理物资。");
    }
    return true;
}

// 存取只改变背包与仓库，不触碰已装备栏和运行期效果。
bool CampSupplies::Move(const UMyGameInstance& Game, const FCampSuppliesView& View, bool bFromVault,
                         FGuid Instance, int32 Quantity, FText& Error)
{
    return UpdateCampInventory(Game, View.Character, View.Generation, Error,
                               [&](ULoadScreenSaveGame& Profile)
                               {
                                   return CampSupplyRules::Transfer(Profile, bFromVault, Instance, Quantity, Error);
                               });
}

// 在角色锁内重新读取救援记录，并用原始报价核对新结果。居民档不参与扣款，避免跨档写入中断。
bool CampSupplies::Buy(const UMyGameInstance& Game, const FCampSuppliesView& View, FName Offer, FText& Error)
{
    const auto* Preview = View.Offers.FindByPredicate(
        [Offer](const FCampSupplyOffer& Row)
        {
            return Row.Id == Offer;
        });
    if (!Preview)
    {
        Error = LOCTEXT("UnknownSupply", "请先选择居民商品。");
        return false;
    }
    return UpdateCampInventory(Game, View.Character, View.Generation, Error,
                               [&](ULoadScreenSaveGame& Profile)
                               {
                                   const auto* Camp = ExpeditionCamp::ReadServices(Game, Error);
                                   return Error.IsEmpty() && CampSupplyRules::Purchase(Profile, Camp, *Preview, Error);
                               });
}

// 只读已提交的许可和原图。出发、续局、拒绝已占用角色仍由现有房间子系统处理。
bool CampSupplies::HasBranchChart(const UMyGameInstance& Game)
{
    FText Error;
    int32 Seed = 0;
    TArray<uint8> Bytes;
    const auto* Profile = ReadProfile(Game, Bytes, Error);
    return Profile && Profile->QuestAccount.bBranchChart && ExpeditionCamp::FindChart(Game, Seed, Error);
}

bool FCharacterInventoryStore::ClaimPendingTrophies(const UMyGameInstance& Game, int32& OutCount, FText& Error)
{
    OutCount = 0;
    Error = FText::GetEmpty();
    FSystemWideCriticalSection Guard(ProfileMutex(Game));
    if (!Guard.IsValid())
    {
        return ReportBusy(Error);
    }
    if (!FExpeditionRecovery::IsCharacterFree(Game.SelectedCharacterId, Error))
    {
        return false;
    }
    TArray<uint8> Original;
    auto* Profile = ReadProfile(Game, Original, Error);
    if (!Profile)
    {
        return false;
    }
    const auto* Catalog = LoadObject<UBackpackItemDefinitions>(
        nullptr, TEXT("/Game/BluePrints/DA/DA_BackpackItemDefinitions.DA_BackpackItemDefinitions"));
    if (!Catalog || Profile->Inventory.Revision == MAX_int32)
    {
        Error = LOCTEXT("NoCatalog", "无法读取物品目录或提交背包修订。");
        return false;
    }
    FBackpackSnapshot Bag = Profile->Inventory;
    int32 Inserted = 0;
    for (auto& Pair : Profile->InventoryExtractionReceipts)
    {
        auto& Receipt = Pair.Value;
        for (int32 Index = 0; Index < Receipt.PendingTrophies.Num(); ++Index)
        {
            const uint8 Bit = static_cast<uint8>(1u << Index);
            if ((Receipt.ClaimedTrophyMask & Bit) != 0)
            {
                continue;
            }
            const auto& Id = Receipt.PendingTrophies[Index];
            const auto* Def = Catalog->FindDefinition(Id);
            if (!Def || Def->bRandomizedEquipment ||
                (Def->bEquippable && (Def->bStackable || Def->MaxStack != 1)))
            {
                // 发行后的配置可能暂时缺失；保留这笔权益并继续尝试其它已能解析的奖励。
                continue;
            }
            auto* Slot = Bag.Slots.FindByPredicate([&](const FBackpackSnapshotSlot& Existing)
            {
                return Def->bStackable && Existing.ItemDefinitionId == Id && Existing.Quantity < Def->MaxStack;
            });
            if (!Slot)
            {
                Slot = Bag.Slots.FindByPredicate([](const FBackpackSnapshotSlot& Existing) { return Existing.IsEmpty(); });
                if (!Slot)
                {
                    continue;
                }
                Slot->Clear();
                Slot->ItemDefinitionId = Id;
                Slot->ItemInstanceId = FGuid::NewGuid();
            }
            ++Slot->Quantity;
            Receipt.ClaimedTrophyMask |= Bit;
            ++Inserted;
        }
    }
    if (Inserted == 0)
    {
        Error = LOCTEXT("NoRoom", "暂无能放入背包的待领赏格。请腾出一格后再来领取。");
        return false;
    }
    ++Bag.Revision;
    if (!Commit(Game, *Profile, Original, Bag, Error))
    {
        return false;
    }
    OutCount = Inserted;
    return true;
}

FString FCharacterInventoryStore::LegacyClaimSlotName(const FString& Id)
{
    return TEXT("ExpeditionInventoryClaim_") + FSHA1::HashBuffer(*Id, Id.Len() * sizeof(TCHAR)).ToString();
}

bool FCharacterInventoryStore::InspectLegacy(const UMyGameInstance& Game, const FString& Id,
                                             ECharacterInventoryClaimState& OutState, FText& OutError,
                                             FBackpackSnapshot* OutPreview, FString* OutSourceDigest)
{
    OutError = FText::GetEmpty();
    TArray<uint8> Bytes;
    const auto* Profile = ReadProfile(Game, Bytes, OutError);
    FLegacySource Source;
    const bool bRead = Profile && ReadSource(*Profile, Id, Source, OutError);
    OutState = Source.State;
    if (OutPreview)
    {
        *OutPreview = MoveTemp(Source.Snapshot);
    }
    if (OutSourceDigest)
    {
        *OutSourceDigest = MoveTemp(Source.Digest);
    }
    return bRead;
}

bool FCharacterInventoryStore::ClaimLegacy(const UMyGameInstance& Game, const FString& Id, FText& OutError,
                                           const FString& ExpectedSourceDigest)
{
    OutError = FText::GetEmpty();
    FSystemWideCriticalSection AccountGuard(InventorySaveLock::Name(TEXT("Test25D_OldBag_"), Id));
    FSystemWideCriticalSection CharacterGuard(ProfileMutex(Game));
    if (!AccountGuard.IsValid() || !CharacterGuard.IsValid())
    {
        return ReportBusy(OutError);
    }
    TArray<uint8> Bytes;
    auto* Profile = ReadProfile(Game, Bytes, OutError);
    FLegacySource Source;
    if (!Profile || !ReadSource(*Profile, Id, Source, OutError))
    {
        return false;
    }
    if (Source.State == ECharacterInventoryClaimState::ClaimedByCharacter)
    {
        return true;
    }
    if (!FExpeditionRecovery::IsCharacterFree(Game.SelectedCharacterId, OutError))
    {
        return false;
    }
    if (Source.State != ECharacterInventoryClaimState::Available &&
        Source.State != ECharacterInventoryClaimState::PendingForCharacter)
    {
        OutError = LOCTEXT("NotClaimable", "当前角色无法认领此旧背包，请重新查看归属和现有装备。");
        return false;
    }
    if (!ExpectedSourceDigest.IsEmpty() && Source.Digest != ExpectedSourceDigest)
    {
        OutError = LOCTEXT("SourceChanged", "旧背包自预览后发生了变化，请重新查看内容再确认。");
        return false;
    }
    if (Source.State == ECharacterInventoryClaimState::Available)
    {
        auto* Claim = NewObject<UCharacterLegacyInventoryClaim>();
        Claim->CharacterId = Profile->CharacterId;
        Claim->LegacyPlayerId = Id;
        // 预览摘要和中断后的重放依赖同一批字节。即使来源是 GVAS，也按原样冻结在 JSON 账本中。
        Claim->LegacyBytes = MoveTemp(Source.Bytes);
        TArray<uint8> ClaimBytes;
        if (!FJsonSaveCodec::Encode(*Claim, ClaimBytes, OutError))
        {
            OutError = LOCTEXT("ClaimSerialize", "无法记录旧背包归属，请稍后重试。");
            return false;
        }
        if (!FVerifiedLocalSave::WriteJson(LegacyClaimSlotName(Id), 0, ClaimBytes, nullptr, OutError))
        {
            return false;
        }
    }
    // 若此处中断，冻结的账本允许原角色再次进入；老版本缺少的格子实例身份只在首次提交时补齐。
    for (auto& Slot : Source.Snapshot.Slots)
    {
        if (!Slot.IsEmpty() && !Slot.ItemInstanceId.IsValid())
        {
            Slot.ItemInstanceId = FGuid::NewGuid();
        }
    }
    Profile->ClaimedLegacyInventory = Id;
    return Commit(Game, *Profile, Bytes, Source.Snapshot, OutError);
}

#undef LOCTEXT_NAMESPACE
