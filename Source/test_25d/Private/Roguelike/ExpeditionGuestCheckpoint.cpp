// 原房主大厅回复 → 所属客户端校验活动票据与角色 → 复用个人安全点写入和重试 → 离线放弃仍走原结算。
#include "Roguelike/ExpeditionSession.h"
#include "Backpack/ItemDefinition.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"

namespace
{
    // 新角色首局由服务器创建初始背包。没有本地基线时仅能确认空包，绝不凭活动记录导入装备。
    bool MatchesCarriedItems(const ULoadScreenSaveGame& Profile, const UExpeditionMemberTicket& Ticket,
                             const FBackpackSnapshot& Returned)
    {
        if (!FCharacterInventoryStore::IsValidPersonalReturn(Returned, Profile.CampVault) || Returned.Capacity > 1024 ||
            Returned.Equipment.Num() > 64)
        {
            return false;
        }
        if (Profile.InventoryGeneration == 0 && Ticket.FallbackGeneration == INDEX_NONE)
        {
            return Returned.Equipment.IsEmpty() && !Returned.Slots.ContainsByPredicate(
                                                       [](const FBackpackSnapshotSlot& Slot)
                                                       {
                                                           return !Slot.IsEmpty();
                                                       });
        }

        // 只允许已带入的消耗品数量减少。按原格构造期望值再全量比较，覆盖装备、实例、词条与修订号。
        auto Expected = Profile.InventoryGeneration == 0 ? Ticket.FallbackInventory : Profile.Inventory;
        if (Expected.Slots.Num() != Returned.Slots.Num())
        {
            return false;
        }
        const UBackpackItemDefinitions* Catalog = nullptr;
        for (int32 Index = 0; Index < Expected.Slots.Num(); ++Index)
        {
            auto& Slot = Expected.Slots[Index];
            const int32 Left = Returned.Slots[Index].Quantity;
            if (Left >= Slot.Quantity)
            {
                continue;
            }
            if (!Catalog)
            {
                Catalog = LoadObject<UBackpackItemDefinitions>(
                    nullptr, TEXT("/Game/BluePrints/DA/DA_BackpackItemDefinitions.DA_BackpackItemDefinitions"));
            }
            const auto* Definition = Catalog ? Catalog->FindDefinition(Slot.ItemDefinitionId) : nullptr;
            if (!Definition || !Definition->bUsable || Definition->bEquippable)
            {
                return false;
            }
            Slot.Quantity = Left;
            if (Left == 0)
            {
                Slot.Clear();
            }
        }
        return FCharacterInventoryStore::SamePersonalItems(Expected, Returned);
    }

    // 同版必须逐项相符。重复查询允许成功，但不能轮换 JSON 备份或覆盖新版。
    bool MatchesPersonalPoint(const UExpeditionMemberTicket& Ticket, const FExpeditionPersonalCheckpoint& Point)
    {
        return Ticket.FallbackGeneration == Point.Generation && Ticket.FallbackRevision == Point.Revision &&
               Ticket.FallbackOrbs == Point.ProtectedOrbs &&
               FCharacterInventoryStore::SamePersonalItems(Ticket.FallbackInventory, Point.Snapshot);
    }
} // namespace

// 只更新本人仍开放的客人票据。角色入账和关票之间即使进程退出，下一次也只能完成确认。
bool UExpeditionSessionSubsystem::ReconcileGuestCheckpoint(FGuid Character, FGuid Run,
                                                           const FExpeditionPersonalCheckpoint& Point, FText& Error)
{
    const auto* Game = Cast<UMyGameInstance>(GetGameInstance());
    if (!Game || !Character.IsValid() || Game->SelectedCharacterId != Character || !Run.IsValid() ||
        Point.Generation < 0 || Point.Revision <= 0 || Point.ProtectedOrbs < 0)
    {
        Error = FText::FromString(TEXT("当前角色或安全点信息不完整，未修改个人票据。"));
        return false;
    }
    const auto* Ticket = ReadTicket(Character, Error);
    if (!Ticket || Ticket->Expedition != Run || Ticket->bClosed || Ticket->bForfeited || Ticket->bHost)
    {
        Error = FText::FromString(TEXT("该远征与当前活动客人票据不符。"));
        return false;
    }
    const auto* Profile = FCharacterInventoryStore::ReadVerifiedProfile(*Game, Error);
    if (!Profile)
    {
        return false;
    }
    if (Profile->InventoryExtractionReceipts.Contains(Run))
    {
        Error = FText::FromString(TEXT("本局已入账。请回营地完成个人确认。"));
        return false;
    }
    if (Profile->InventoryGeneration != Point.Generation || Point.ProtectedOrbs > Profile->ElementOrbs ||
        (Ticket->FallbackGeneration != INDEX_NONE && Ticket->FallbackGeneration != Point.Generation) ||
        !MatchesCarriedItems(*Profile, *Ticket, Point.Snapshot))
    {
        Error = FText::FromString(TEXT("安全点与本机带入物资不符，已保留原票据。"));
        return false;
    }
    const int64 Pending = PendingPersonalRevision(Character, Run);
    if (Ticket->FallbackRevision > Point.Revision || Pending > Point.Revision)
    {
        Error = FText::FromString(TEXT("本机已有更新的个人消耗记录，未应用旧清单。"));
        return false;
    }
    if (Ticket->FallbackRevision == Point.Revision)
    {
        if (MatchesPersonalPoint(*Ticket, Point))
        {
            return true;
        }
        Error = FText::FromString(TEXT("同一安全点的个人消耗记录不一致，已保留原票据。"));
        return false;
    }
    if (!ReceivePersonalCheckpoint(Character, Run, Point.Generation, Point.Snapshot, Error, Point.Revision,
                                   Point.ProtectedOrbs))
    {
        if (PendingPersonalRevision(Character, Run) == Point.Revision)
        {
            Error = FText::FromString(TEXT("个人消耗记录尚未写入，正在自动重试。请稍后再次核对。"));
        }
        return false;
    }

    // 局内接收函数会把已过期的 RPC 当作无操作。重新读取，避免把并发关票或更新误报成核对成功。
    const auto* Saved = ReadTicket(Character, Error);
    if (!Saved || Saved->Expedition != Run || Saved->bClosed || Saved->bForfeited || Saved->bHost ||
        !MatchesPersonalPoint(*Saved, Point))
    {
        Error = FText::FromString(TEXT("本机票据已变化，请重新核对最新安全点。"));
        return false;
    }
    return true;
}
