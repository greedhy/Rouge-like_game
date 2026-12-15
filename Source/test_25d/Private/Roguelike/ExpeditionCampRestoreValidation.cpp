// 调用链：营地只读预检与隔离预演 → 验证原件与候选 → 检查个人永久进度、其他角色和已登记物品 → 返回核对结果。
// 只读已提供的快照、其他角色与本机凭据。不会创建密钥、实例、装备效果或发放远征奖励。
#include "Roguelike/ExpeditionCampRestore.h"

#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Roguelike/ExpeditionCampSnapshotInternal.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"
#include "Roguelike/ExpeditionSession.h"
#include "UObject/UnrealType.h"

namespace ExpeditionCampSnapshot
{

    /** 库存代次不覆盖独立存盘的等级、已学技能、地图及蓝图扩展。无跨版本证据时不推测它们的先后。 */
    static bool SameIndependentProgress(const ULoadScreenSaveGame& Old, const ULoadScreenSaveGame& Next)
    {
        if (Old.GetClass() != Next.GetClass())
        {
            return false;
        }
        static const TSet<FName> InventoryFields = {
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, InventoryGeneration),
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, ElementOrbs),
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, QuestAccount),
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, Inventory),
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, CampVault),
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, ClaimedLegacyInventory),
            GET_MEMBER_NAME_CHECKED(ULoadScreenSaveGame, InventoryExtractionReceipts)};
        for (TFieldIterator<FProperty> Field(Old.GetClass()); Field; ++Field)
        {
            if (!InventoryFields.Contains(Field->GetFName()) && !Field->Identical_InContainer(&Old, &Next))
            {
                return false;
            }
        }
        return true;
    }

    /** 旧票据可能携带已通关资格。不同远征只有新增的结算收据能证明先后，不能靠文件时间排序。 */
    static bool PreservesTicket(const FRecords& Old, const FRecords& Next, const UExpeditionCampSnapshotSave& Before,
                                const UExpeditionCampSnapshotSave& After)
    {
        // 最新票据可能相同，但中间新增的任意一笔历史收据也必须属于原档之后。
        // 提交收据会推进库存代次，早于原档代次的陌生收据只能来自另一条进度。
        for (const auto& Pair : Next.Character->InventoryExtractionReceipts)
        {
            if (!Old.Character->InventoryExtractionReceipts.Contains(Pair.Key) &&
                Pair.Value.BaselineGeneration < Old.Character->InventoryGeneration)
            {
                return false;
            }
        }
        if (!Old.Participation)
        {
            return true;
        }
        if (!Next.Participation || (Old.Participation->CanLeadBounty() && !Next.Participation->CanLeadBounty()))
        {
            return false;
        }
        const FGuid Run = Next.Participation->Expedition;
        if (Old.Participation->Expedition == Run)
        {
            // 同局不改个人关票决定或队友回执。即使安全点代次相同，队友可能刚刚收到结算。
            return Before.Files[Ticket].Bytes == After.Files[Ticket].Bytes &&
                   Before.Files[HostJournal].Bytes == After.Files[HostJournal].Bytes;
        }
        const auto* Receipt = Next.Character->InventoryExtractionReceipts.Find(Run);
        return Receipt && Receipt->BaselineGeneration >= Old.Character->InventoryGeneration &&
               !Old.Character->InventoryExtractionReceipts.Contains(Run);
    }

    /** 只看当前持有的位置。历史返还、带入基线和旧账本中的同一件装备不算额外的实时所有者。 */
    template <typename Visitor> static bool VisitInventory(const ULoadScreenSaveGame& Player, Visitor Visit)
    {
        for (const auto& Slot : Player.Inventory.Slots)
        {
            if (!Slot.IsEmpty() && !Visit(Slot.ItemInstanceId, Slot.ItemDefinitionId, Slot.RollData))
            {
                return false;
            }
        }
        for (const auto& Slot : Player.Inventory.Equipment)
        {
            if (!Visit(Slot.ItemInstanceId, Slot.ItemDefinitionId, Slot.RollData))
            {
                return false;
            }
        }
        for (const auto& Slot : Player.CampVault)
        {
            if (!Visit(Slot.ItemInstanceId, Slot.ItemDefinitionId, Slot.RollData))
            {
                return false;
            }
        }
        return true;
    }

    /** 同一实例可以移动位置和改变堆叠数量，但不能变更物品定义或随机词条，也不能被另一角色同时持有。 */
    static bool CheckOwners(const TArray<TArray<uint8>>& OtherProfiles, const ULoadScreenSaveGame& Old,
                            const ULoadScreenSaveGame& Next, FText& Error)
    {
        struct FIdentity
        {
            FPrimaryAssetId Definition;
            const FEquipmentRollData* Roll;
        };
        TMap<FGuid, FIdentity> Items;
        const auto AddSelected = [&Items](FGuid Id, const FPrimaryAssetId& Definition, const FEquipmentRollData& Roll)
        {
            if (const auto* Known = Items.Find(Id))
            {
                return Known->Definition == Definition && *Known->Roll == Roll;
            }
            Items.Add(Id, FIdentity{Definition, &Roll});
            return true;
        };
        if (!VisitInventory(Old, AddSelected) || !VisitInventory(Next, AddSelected))
        {
            return false;
        }
        TSet<FGuid> Seen = {Old.CharacterId};
        TSet<FString> Claims;
        if (!Next.ClaimedLegacyInventory.IsEmpty())
        {
            Claims.Add(Next.ClaimedLegacyInventory.ToLower());
        }
        for (const auto& Bytes : OtherProfiles)
        {
            const auto* Player = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Bytes));
            if (!Player || Seen.Contains(Player->CharacterId) ||
                !FCharacterInventoryStore::CheckSavedProfile(*Player, Error))
            {
                return false;
            }
            Seen.Add(Player->CharacterId);
            if (!Player->ClaimedLegacyInventory.IsEmpty())
            {
                const FString Claim = Player->ClaimedLegacyInventory.ToLower();
                if (Claims.Contains(Claim))
                {
                    return false;
                }
                Claims.Add(Claim);
            }
            if (!VisitInventory(*Player,
                                [&Items](FGuid Id, const FPrimaryAssetId& Definition, const FEquipmentRollData& Roll)
                                {
                                    if (Items.Contains(Id))
                                    {
                                        return false;
                                    }
                                    Items.Add(Id, FIdentity{Definition, &Roll});
                                    return true;
                                }))
            {
                return false;
            }
        }
        return true;
    }

    // 正式目录只读预检和测试副本预演共用相同的前进规则。任何删除需求都需要单独处理。
    bool CheckForward(const UExpeditionCampSnapshotSave& Before, const UExpeditionCampSnapshotSave& After,
                      const FRecords& Old, const FRecords& Next, const TArray<TArray<uint8>>& OtherProfiles,
                      FText& Error)
    {
        for (int32 Index = 0; Index < Count; ++Index)
        {
            if (Before.Files[Index].bPresent && !After.Files[Index].bPresent)
            {
                Error = FText::FromString(TEXT("快照缺少现有的日志或关联记录，不能省略原件。"));
                return false;
            }
        }
        if (!SameIndependentProgress(*Old.Character, *Next.Character) ||
            (Before.InventoryGeneration == After.InventoryGeneration &&
             Before.Files[Profile].Bytes != After.Files[Profile].Bytes))
        {
            Error = FText::FromString(TEXT("角色独立进度不一致，或同一库存代次存在不同内容。"));
            return false;
        }
        if (!PreservesHistory(Old, Next) || !PreservesTicket(Old, Next, Before, After) ||
            (Old.Residents && Next.Residents &&
             (Old.Residents->TrackedBuild != Next.Residents->TrackedBuild ||
              Old.Residents->bTrackFireBoltChain != Next.Residents->bTrackFireBoltChain)))
        {
            Error = FText::FromString(TEXT("候选档案与现有收据、营地进度或终局记录冲突。"));
            return false;
        }
        if (!CheckOwners(OtherProfiles, *Old.Character, *Next.Character, Error))
        {
            Error = FText::FromString(TEXT("其他角色不可核实，或角色、物品与旧背包归属存在冲突。"));
            return false;
        }
        return true;
    }
} // namespace ExpeditionCampSnapshot

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
namespace ExpeditionCampRestore
{
    using namespace ExpeditionCampSnapshot;

    // 每次重启都从输入原文重建对象。返回对象仅在同步 Step 内使用，不跨帧持有。
    bool Inspect(const FInput& Input, const UExpeditionCampSnapshotSave*& Before,
                 const UExpeditionCampSnapshotSave*& After, FText& Error)
    {
        Before = Cast<UExpeditionCampSnapshotSave>(FJsonSaveCodec::Decode(Input.Before));
        After = Cast<UExpeditionCampSnapshotSave>(FJsonSaveCodec::Decode(Input.After));
        FRecords Old;
        FRecords Next;
        if (!Before || !After || !Validate(*Before, Input.Character, Old, Error) ||
            !Validate(*After, Input.Character, Next, Error) || !CheckCredential(Old, Error) ||
            !CheckCredential(Next, Error))
        {
            if (Error.IsEmpty())
            {
                Error = FText::FromString(TEXT("原件或候选快照无法读取。"));
            }
            return false;
        }
        return CheckForward(*Before, *After, Old, Next, Input.OtherProfiles, Error);
    }
} // namespace ExpeditionCampRestore
#endif
