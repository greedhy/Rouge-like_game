// 权威导演 → 检查地图/队伍/领域状态 → 完整快照 → 同布局恢复或跨层继承。磁盘提交由远征会话负责。
#include "Roguelike/ExpeditionCheckpointAdapter.h"
#include "Roguelike/ExpeditionSession.h"
#include "Roguelike/ExpeditionCheckpointInternal.h"
#include "Roguelike/ExpeditionCheckpointGround.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Backpack/ItemDefinition.h"
#include "Character/PlayerCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Game/JsonSaveCodec.h"
#include "Game/CharacterInventoryStore.h"

namespace
{
    constexpr int32 CurrentFormat = 1;
    // 日志还保存上一份安全点与成员收据。单份状态沿用原上限，避免嵌套快照挤占整份日志的空间。
    constexpr int32 MaxPayload = 16 * 1024 * 1024;
    static_assert(2 * MaxPayload < FJsonSaveCodec::MaxBytes);

    bool RejectCheckpoint(FText& Error, const TCHAR* Detail)
    {
        Error = FText::FromString(Detail);
        return false;
    }

    int32 FindRoom(const TArray<FDungeonRoomProgress>& Rooms, FName Id)
    {
        return Rooms.IndexOfByPredicate(
            [Id](const FDungeonRoomProgress& Room)
            {
                return Room.RoomId == Id;
            });
    }

    bool IsSafePhase(EDungeonRunPhase Phase)
    {
        return Phase == EDungeonRunPhase::Exploring || Phase == EDungeonRunPhase::Victory;
    }

    // 所有实例跨背包、装备、地面共同去重。重复物品绝不能进入可公布检查点。
    bool ValidateItemsAndLedger(const UExpeditionCheckpointSave& Saved, FText& Error)
    {
        TSet<FGuid> Seen;
        auto Register = [&Seen](FGuid Id)
        {
            if (!Id.IsValid() || Seen.Contains(Id))
            {
                return false;
            }
            Seen.Add(Id);
            return true;
        };
        for (const auto& Member : Saved.Members)
        {
            if (!Member.Character.IsValid() || Member.Inventory.Capacity < 0 ||
                Member.Inventory.Capacity != Member.Inventory.Slots.Num() || !Member.Runes.IsValidForSave() ||
                !Member.Spawn.IsValid() || !FMath::IsFinite(Member.Health) || Member.Health <= 0 ||
                !FMath::IsFinite(Member.Mana) || Member.Mana < 0 || Member.Progress.IsEmpty() ||
                Member.Progress.Num() > MaxPayload ||
                Member.Economy.Balance < 0 || Member.Economy.bAugmentRerolled != Member.Augments.bHasRerolled)
            {
                return RejectCheckpoint(Error, TEXT("安全点成员资源或账本不一致。"));
            }
            for (const auto& Slot : Member.Inventory.Slots)
            {
                if (!Slot.IsEmpty() && !Register(Slot.ItemInstanceId))
                {
                    return RejectCheckpoint(Error, TEXT("背包物品实例缺失或与其他成员重复。"));
                }
            }
            for (const auto& Slot : Member.Inventory.Equipment)
            {
                if (Slot.ItemDefinitionId.IsValid() && !Register(Slot.ItemInstanceId))
                {
                    return RejectCheckpoint(Error, TEXT("已装备物品实例缺失或重复。"));
                }
            }
            for (const auto& Pair : Member.Economy.Chests)
            {
                const auto* Reward = Saved.Treasure.Find(Pair.Key);
                if (!Reward || Reward->ItemId != Pair.Value.ItemId || Reward->Quantity != Pair.Value.Quantity ||
                    Pair.Value.Remaining < 0 || Pair.Value.Remaining > Reward->Quantity)
                {
                    return RejectCheckpoint(Error, TEXT("宝箱领取收据与原奖励不符。"));
                }
            }
            for (const auto& Pair : Member.Consumptions)
            {
                if (!Pair.Key.IsValid() || Pair.Value <= 0)
                {
                    return RejectCheckpoint(Error, TEXT("带入物品的消耗记录无效。"));
                }
            }
            if (Member.Economy.BossTrophies.Num() > 2)
            {
                return RejectCheckpoint(Error, TEXT("首领奖励的楼层回执数量无效。"));
            }
            for (const auto& Pair : Member.Economy.BossTrophies)
            {
                if ((Pair.Key != TEXT("Floor1") && Pair.Key != TEXT("Floor2")) || !Pair.Value.IsValid())
                {
                    return RejectCheckpoint(Error, TEXT("首领奖励的楼层或物品标识无效。"));
                }
            }
            for (FName Floor : Member.Economy.DeferredTrophyFloors)
            {
                if (!Member.Economy.BossTrophies.Contains(Floor))
                {
                    return RejectCheckpoint(Error, TEXT("待整理奖励缺少对应楼层的首领收据。"));
                }
            }
        }
        for (const auto& Item : Saved.Ground.Pickups)
        {
            if (Item.Instance.IsValid() && !Register(Item.Instance))
            {
                return RejectCheckpoint(Error, TEXT("同一物品实例同时出现在地面和其他位置。"));
            }
        }
        return true;
    }

    // 已同步的地图、ASC 与输入门禁由调用者负责；此层从不对持久旧世界执行原地覆盖。
    bool Deserialize(ADungeonRunDirector& Director, const TArray<uint8>& Data, bool bNextFloor, FText& Error)
    {
        Error = FText::GetEmpty();
        if (!Director.HasAuthority() || Data.IsEmpty() || Data.Num() > MaxPayload)
        {
            return RejectCheckpoint(Error, TEXT("安全点数据缺失、过大或缺少服务器权限。"));
        }
        auto* State = Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Data, Error));
        if (!State || State->Format != CurrentFormat || State->Expedition != Director.ExpeditionId ||
            !IsSafePhase(State->Phase) || !ValidateItemsAndLedger(*State, Error))
        {
            if (Error.IsEmpty())
            {
                return RejectCheckpoint(Error, TEXT("安全点版本、远征身份或阶段与本次恢复不符。"));
            }
            return false;
        }
        return FExpeditionCheckpointAdapter::Restore(Director, *State, bNextFloor, Error);
    }
} // namespace

// 选档核对与大厅补送共用完整校验。只返回本次同步调用中的临时对象，避免补送重复解码整层。
static const UExpeditionCheckpointSave* ReadCheckedPoint(const UExpeditionJournal& Journal,
                                                         const FExpeditionFloorCheckpoint& Point)
{
    if (Point.Revision <= 0 || Point.RuntimeState.IsEmpty() || Point.RuntimeState.Num() > MaxPayload ||
        Journal.Members.Num() != Journal.PartySize || Point.SafeRoom.IsNone())
    {
        return nullptr;
    }
    FText Error;
    const auto* State = Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Point.RuntimeState, Error));
    if (!State || State->Format != CurrentFormat || State->Expedition != Journal.Expedition ||
        State->Floor != Point.Number || State->Seed != Point.Seed || State->LayoutDigest != Point.LayoutDigest ||
        State->SafeRoom != Point.SafeRoom || !IsSafePhase(State->Phase) || State->Members.Num() != Journal.PartySize ||
        !ValidateItemsAndLedger(*State, Error))
    {
        return nullptr;
    }
    const int32 Room = FindRoom(State->Rooms, Point.SafeRoom);
    if (Room == INDEX_NONE || State->Rooms[Room].Phase != EDungeonRoomPhase::Cleared)
    {
        return nullptr;
    }
    // 集合相等且不重复，避免两个成员共用同一份进度，或将上局成员的库存误认成本局投影。
    TSet<FGuid> Remaining;
    for (const auto& Member : Journal.Members)
    {
        // 回退时同步恢复失败退回清单。缺少成员或余额超出带入量时不能覆盖当前版本。
        const int32* Balance = Point.AbandonOrbBalances.Find(Member.Character);
        if (!Point.AbandonReturns.Contains(Member.Character) ||
            (Balance && (*Balance < 0 || *Balance > Member.BroughtOrbs)) ||
            (!Balance && (Member.BroughtOrbs > 0 || !Point.AbandonOrbBalances.IsEmpty())))
        {
            return nullptr;
        }
        Remaining.Add(Member.Character);
    }
    for (const auto& Member : State->Members)
    {
        const auto* Progress = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Member.Progress));
        if (!Remaining.Remove(Member.Character) || !Progress || Progress->CharacterId != Member.Character ||
            !Member.Quests.MatchesCheckpoint(State->Floor, State->Rooms) ||
            !Member.Quests.Event.MatchesCheckpoint(State->Floor, State->FloorEvent, State->Rooms, Member.Economy))
        {
            return nullptr;
        }
    }
    if (!Remaining.IsEmpty() || Point.AbandonReturns.Num() != Journal.Members.Num() ||
        Point.AbandonOrbBalances.Num() > Journal.Members.Num())
    {
        return nullptr;
    }
    return State;
}

// 选档页不生成地图或角色，只核对磁盘上的安全点。
bool ExpeditionCheckpoint::CheckSavedPoint(const UExpeditionJournal& Journal, const FExpeditionFloorCheckpoint& Point)
{
    return ReadCheckedPoint(Journal, Point) != nullptr;
}

// 局内结算和大厅核对共用从原背包扣除消耗的顺序，原本已装备的实例与词条始终不变。
FBackpackSnapshot ExpeditionCheckpoint::MakeProtectedReturn(const FBackpackSnapshot& Original,
                                                            const TMap<FPrimaryAssetId, int32>& Consumed,
                                                            bool* bAllAccounted)
{
    auto Result = Original;
    auto Remaining = Consumed;
    for (auto& Slot : Result.Slots)
    {
        if (auto* Used = Remaining.Find(Slot.ItemDefinitionId))
        {
            if (*Used <= 0)
            {
                continue;
            }
            const int32 Spent = FMath::Min(*Used, Slot.Quantity);
            Slot.Quantity -= Spent;
            *Used -= Spent;
            if (Slot.Quantity == 0)
            {
                Slot.Clear();
            }
        }
    }
    if (bAllAccounted)
    {
        *bAllAccounted = true;
        for (const auto& Pair : Remaining)
        {
            if (!Pair.Key.IsValid() || Pair.Value != 0)
            {
                *bAllAccounted = false;
                break;
            }
        }
    }
    return Result;
}

// 传送途中目的层还没提交，Floor 仍代表最近安全点。按角色查清单，绝不依赖队伍顺序或读取上一版。
bool ExpeditionCheckpoint::ReadPersonalCheckpoint(const UExpeditionJournal& Journal, FGuid Character,
                                                  FExpeditionPersonalCheckpoint& Out, FText& Error)
{
    Out = {};
    Error = FText::GetEmpty();
    const auto& Point = Journal.Floor;
    if (!Character.IsValid() || !Journal.Expedition.IsValid() || Journal.Outcome != EExpeditionOutcome::Active ||
        Journal.PartySize != 2 || Journal.bRestoreFailed)
    {
        return RejectCheckpoint(Error, TEXT("原房主的远征记录暂时无法核对，请先处理原局。"));
    }
    if (Point.Revision == 0)
    {
        return RejectCheckpoint(Error, TEXT("本局仍在进行，尚未建立安全点。请与原队友继续远征。"));
    }
    const auto* State = ReadCheckedPoint(Journal, Point);
    if (!State)
    {
        return RejectCheckpoint(Error, TEXT("原房主的安全点不完整，未更改个人消耗记录。"));
    }
    const auto* Row = Journal.Members.FindByPredicate(
        [Character](const FExpeditionMemberRecord& Member)
        {
            return Member.Character == Character;
        });
    const auto* Saved = State->Members.FindByPredicate(
        [Character](const FCheckpointMember& Member)
        {
            return Member.Character == Character;
        });
    const auto* Protected = Point.AbandonReturns.Find(Character);
    // 早期零余额安全点没有元素球表。ReadCheckedPoint 已排除非零带入或部分成员余额缺失。
    const int32 Balance = Point.AbandonOrbBalances.FindRef(Character);
    if (!Row || !Saved || !Protected || Row->InventoryGeneration < 0 || Row->bAcknowledged ||
        !FCharacterInventoryStore::IsValidPersonalReturn(Row->Brought) ||
        Saved->Runes.BroughtOrbs != Row->BroughtOrbs || Balance != Saved->Runes.ProtectedOrbs())
    {
        return RejectCheckpoint(Error, TEXT("安全点与本人的出发记录或元素球消耗不符。"));
    }
    bool bAllAccounted = false;
    auto Expected = MakeProtectedReturn(Row->Brought, Saved->Consumptions, &bAllAccounted);
    if (!bAllAccounted || !FCharacterInventoryStore::SamePersonalItems(Expected, *Protected))
    {
        return RejectCheckpoint(Error, TEXT("带入物品与安全点消耗记录不符，已保留原票据。"));
    }
    Out.Generation = Row->InventoryGeneration;
    Out.Revision = Point.Revision;
    Out.ProtectedOrbs = Balance;
    Out.Snapshot = MoveTemp(Expected);
    return true;
}

// 权威侧把成员、房间与地面物品合成同一个 JSON 快照，再交由上层决定是否提交至房主日志。
bool ExpeditionCheckpoint::Capture(ADungeonRunDirector& Director, FName SafeRoom, TArray<uint8>& Out, FText& Error)
{
    Out.Reset();
    Error = FText::GetEmpty();
    if (!Director.HasAuthority())
    {
        return RejectCheckpoint(Error, TEXT("只有权威服务器能采集安全点。"));
    }
    auto* Saved = NewObject<UExpeditionCheckpointSave>();
    if (!FExpeditionCheckpointAdapter::Capture(Director, SafeRoom, *Saved, Error) ||
        !ValidateItemsAndLedger(*Saved, Error))
    {
        return false;
    }
    TArray<uint8> Bytes;
    if (!FJsonSaveCodec::Encode(*Saved, Bytes, Error))
    {
        return false;
    }
    if (Bytes.IsEmpty() || Bytes.Num() > MaxPayload)
    {
        return RejectCheckpoint(Error, TEXT("安全点数据缺失或超过单份容量限制，保留上一个安全点。"));
    }
    Out = MoveTemp(Bytes);
    return true;
}

bool ExpeditionCheckpoint::Restore(ADungeonRunDirector& Director, const TArray<uint8>& Data, FText& Error)
{
    return Deserialize(Director, Data, false, Error);
}

bool ExpeditionCheckpoint::RestoreForNextFloor(ADungeonRunDirector& Director, const TArray<uint8>& Data, FText& Error)
{
    return Deserialize(Director, Data, true, Error);
}

bool FExpeditionCheckpointAdapter::Capture(ADungeonRunDirector& Director, FName SafeRoom,
                                           UExpeditionCheckpointSave& Out, FText& Error)
{
    const int32 Safe = FindRoom(Director.Model.Rooms, SafeRoom);
    if (!IsSafePhase(Director.Phase) || !Director.Generation || !Director.Economy || !Director.Economy->CanMutate() ||
        !Director.Profile || !Director.Profile->ItemDefinitions || Safe == INDEX_NONE ||
        Director.Model.Rooms[Safe].Phase != EDungeonRoomPhase::Cleared || !Director.Model.Error.IsEmpty() ||
        Director.Model.ActiveRoom != INDEX_NONE ||
        !Director.SpawnQueue.IsEmpty() || !Director.ActorTargets.IsEmpty() || !Director.MassTargets.IsEmpty() ||
        Director.bCleaningUp || !Director.ExpeditionId.IsValid())
    {
        return RejectCheckpoint(Error, TEXT("当前未处于已结算的安全房间，保留上一个安全点。"));
    }
    FMembers Members;
    if (!GetMembers(Director, Members, Error))
    {
        return false;
    }
    Out.Format = CurrentFormat;
    Out.Expedition = Director.ExpeditionId;
    Out.Floor = Director.ExpeditionFloor;
    Out.Seed = Director.Generation->Seed;
    Out.LayoutDigest = Director.Generation->Manifest.Digest;
    Out.FloorEvent = Director.Generation->Manifest.FloorEvent;
    Out.ProfilePath = Director.Profile->GetPathName();
    Out.SafeRoom = SafeRoom;
    Out.Phase = Director.Phase;
    Out.Rooms = Director.Model.Rooms;
    // 一名队友先到未开战的下一房，另一人仍可在安全房交易。快照回退集合意图，全队从安全房复起。
    if (Director.Model.GatheringRoom != INDEX_NONE)
    {
        if (!Out.Rooms.IsValidIndex(Director.Model.GatheringRoom) ||
            Out.Rooms[Director.Model.GatheringRoom].Phase != EDungeonRoomPhase::Gathering)
        {
            return RejectCheckpoint(Error, TEXT("房间集合状态与服务器模型不一致。"));
        }
        Out.Rooms[Director.Model.GatheringRoom].Phase = EDungeonRoomPhase::Discovered;
    }
    Out.CartographerRoom =
        Out.Rooms.IsValidIndex(Director.CartographerRoom) ? Out.Rooms[Director.CartographerRoom].RoomId : NAME_None;
    Out.ActorSequence = Director.ActorSequence;
    Out.SpawnSequence = Director.SpawnSequence;
    Out.NormalGroupSequence = Director.NormalGroupSequence;
    Out.TotalNormalCount = Director.TotalNormalCount;
    for (const auto& Pair : Director.ChestItems)
    {
        auto& Reward = Out.Treasure.Add(Out.Rooms[Pair.Key].RoomId);
        Reward.ItemId = Pair.Value;
        Reward.Quantity = Director.ChestQuantities.FindRef(Pair.Key);
        if (!Reward.ItemId.IsValid() || Reward.Quantity < 1)
        {
            return RejectCheckpoint(Error, TEXT("宝箱配置尚未完整生成。"));
        }
    }
    for (const auto& Offer : Director.Profile->Offers)
    {
        Out.OfferItems.Add(Offer.ItemId);
        Out.OfferPrices.Add(Offer.Price);
    }
    for (const auto& Pair : Members)
    {
        auto& Member = Out.Members.AddDefaulted_GetRef();
        if (!CaptureMember(Director, Pair.Value, Member, SafeRoom, Error))
        {
            return false;
        }
        // 队友不在同一安全房时，保存的是全队复起的确定位置，不会把人放进下一间战斗房。
        if (Director.GetRoomIndex(Member.Spawn.GetLocation()) != Safe)
        {
            const double Height = Pair.Value.Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5;
            Member.Spawn.SetLocation(Director.GetRoomCenter(Safe) + FVector(120.0 * Out.Members.Num(), 0, Height));
        }
    }
    return FExpeditionCheckpointGround::Capture(Director, Out.Ground, Error);
}

bool FExpeditionCheckpointAdapter::Restore(ADungeonRunDirector& Director, const UExpeditionCheckpointSave& Saved,
                                           bool bNextFloor, FText& Error)
{
    if (!Director.Generation || !Director.Profile || !Director.Profile->ItemDefinitions || !Director.Economy ||
        !Director.Economy->CanMutate() || Director.Phase != EDungeonRunPhase::Exploring ||
        Director.Model.Rooms.IsEmpty() || !Director.Economy->Accounts.IsEmpty() ||
        Director.Model.ActiveRoom != INDEX_NONE || Director.Model.GatheringRoom != INDEX_NONE ||
        Director.ExpeditionFloor != Saved.Floor + (bNextFloor ? 1 : 0) ||
        (!bNextFloor &&
         (Saved.LayoutDigest != Director.Generation->Manifest.Digest ||
          Saved.FloorEvent != Director.Generation->Manifest.FloorEvent || Saved.Seed != Director.Generation->Seed ||
          Saved.ProfilePath != Director.Profile->GetPathName())))
    {
        return RejectCheckpoint(Error, TEXT("安全点与刚生成的远征楼层、布局或内容不匹配。"));
    }
    for (int32 Index = 1; Index < Director.Model.Rooms.Num(); ++Index)
    {
        if (Director.Model.Rooms[Index].bVisited)
        {
            return RejectCheckpoint(Error, TEXT("已游玩的世界不能直接覆盖恢复。"));
        }
    }
    FMembers Members;
    if (!GetMembers(Director, Members, Error))
    {
        return false;
    }
    if (Members.Num() != Saved.Members.Num() || Saved.Floor < 1 || Saved.Rooms.IsEmpty())
    {
        return RejectCheckpoint(Error, TEXT("恢复队伍或楼层身份不匹配。"));
    }
    const int32 Safe = bNextFloor ? 0 : FindRoom(Director.Model.Rooms, Saved.SafeRoom);
    TArray<FDungeonRoomProgress> RestoredRooms = Director.Model.Rooms;
    if (!bNextFloor)
    {
        if (Safe == INDEX_NONE || RestoredRooms.Num() != Saved.Rooms.Num() ||
            Director.Profile->Offers.Num() != Saved.OfferItems.Num() ||
            Saved.OfferItems.Num() != Saved.OfferPrices.Num() || Director.ChestItems.Num() != Saved.Treasure.Num())
        {
            return RejectCheckpoint(Error, TEXT("安全点的房间或商店配置不完整。"));
        }
        TSet<FName> Indexed;
        for (const auto& Room : Saved.Rooms)
        {
            const int32 Index = FindRoom(RestoredRooms, Room.RoomId);
            if (Index == INDEX_NONE || Indexed.Contains(Room.RoomId) || RestoredRooms[Index].Role != Room.Role ||
                RestoredRooms[Index].RoomLevel != Room.RoomLevel || Room.PendingWaves || Room.RemainingRequired ||
                (Room.Phase != EDungeonRoomPhase::Hidden && Room.Phase != EDungeonRoomPhase::Discovered &&
                 Room.Phase != EDungeonRoomPhase::Cleared))
            {
                return RejectCheckpoint(Error, TEXT("存档中存在未结清或无法映射的房间。"));
            }
            Indexed.Add(Room.RoomId);
            RestoredRooms[Index] = Room;
        }
        if (RestoredRooms[Safe].Phase != EDungeonRoomPhase::Cleared ||
            (!Saved.CartographerRoom.IsNone() && FindRoom(RestoredRooms, Saved.CartographerRoom) == INDEX_NONE))
        {
            return RejectCheckpoint(Error, TEXT("安全房或绘图师所在房已经失效。"));
        }
        for (int32 Index = 0; Index < Saved.OfferItems.Num(); ++Index)
        {
            const auto& Offer = Director.Profile->Offers[Index];
            if (Offer.ItemId != Saved.OfferItems[Index] || Offer.Price != Saved.OfferPrices[Index])
            {
                return RejectCheckpoint(Error, TEXT("商店报价与原安全点的内容版本不符。"));
            }
        }
        for (const auto& Pair : Director.ChestItems)
        {
            const auto* Reward = Saved.Treasure.Find(RestoredRooms[Pair.Key].RoomId);
            if (!Reward || !Director.Profile->ItemDefinitions->FindDefinition(Reward->ItemId) || Reward->Quantity < 1)
            {
                return RejectCheckpoint(Error, TEXT("原宝箱奖励已无法恢复。"));
            }
        }
        for (FName Receipt : Saved.Ground.RewardedRooms)
        {
            const int32 Index = FindRoom(RestoredRooms, Receipt);
            if (Index == INDEX_NONE || RestoredRooms[Index].Phase != EDungeonRoomPhase::Cleared)
            {
                return RejectCheckpoint(Error, TEXT("地面奖励回执未对应已清房间。"));
            }
        }
        if (!FExpeditionCheckpointGround::Validate(Director, Saved.Ground, Error))
        {
            return false;
        }
    }
    TMap<FGuid, ULoadScreenSaveGame*> ProgressByCharacter;
    for (const auto& Member : Saved.Members)
    {
        const auto* Live = Members.Find(Member.Character);
        // 成员进度来自本次安全点。不能从营地重新取档，否则恢复前后技能与装备可能属于不同代次。
        auto* Progress = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Member.Progress));
        if (!Member.Quests.MatchesCheckpoint(Saved.Floor, Saved.Rooms) ||
            !Member.Quests.Event.MatchesCheckpoint(Saved.Floor, Saved.FloorEvent, Saved.Rooms, Member.Economy))
        {
            return RejectCheckpoint(Error, TEXT("委托记录与已清理的房间不一致，保留原安全点。"));
        }
        if (!Live || ProgressByCharacter.Contains(Member.Character) || !Progress ||
            Progress->CharacterId != Member.Character || Progress->bFirstTimeLoadIn || Progress->PlayerLevel < 1 ||
            Progress->XP < 0 || Progress->SpellPoints < 0 || Progress->AttributePoints < 0 ||
            !FMath::IsFinite(Progress->Strength) || !FMath::IsFinite(Progress->Intelligence) ||
            !FMath::IsFinite(Progress->Resilience) || !FMath::IsFinite(Progress->Vigor) ||
            Live->Pawn->GetClass()->GetPathName() != Member.AvatarClass ||
            (!bNextFloor && Director.GetRoomIndex(Member.Spawn.GetLocation()) != Safe))
        {
            return RejectCheckpoint(Error, TEXT("成员职业、成长数据或出生点不属于本次恢复。"));
        }
        ProgressByCharacter.Add(Member.Character, Progress);
    }
    // 在所有身份和位置通过后才开始改动新世界；应用失败由导演关闭门禁并放弃本次新实例。
    int32 PartyIndex = 0;
    for (const auto& Member : Saved.Members)
    {
        const auto& Live = Members.FindChecked(Member.Character);
        FCheckpointMember Projected = Member;
        if (bNextFloor)
        {
            Projected.Quests.Event.FinalizeFloor(Saved.Floor);
            Projected.Economy.ClearedRooms.Reset();
            Projected.Economy.PurchasedOffers.Reset();
            Projected.Economy.RestedRooms.Reset();
            Projected.Economy.Chests.Reset();
            Projected.Kills.Rooms.Reset();
            Projected.Augments.PreviousFloorClears = Member.Augments.ClearedCount;
            Projected.Augments.RoomReceipts.Reset();
            Projected.Augments.CommissionRooms.Reset();
            const double Height = Live.Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5;
            Projected.Spawn.SetLocation(Director.GetRoomCenter(Safe) + FVector(120.0 * PartyIndex, 0, Height));
        }
        ++PartyIndex;
        if (!RestoreMember(Director, Live, Projected, *ProgressByCharacter.FindChecked(Member.Character), Error))
        {
            return false;
        }
        if (!Live.Pawn->TeleportTo(Projected.Spawn.GetLocation(), Projected.Spawn.Rotator()) ||
            Director.GetRoomIndex(Live.Pawn->GetActorLocation()) != Safe)
        {
            return RejectCheckpoint(Error, TEXT("无法将成员放回指定安全房。"));
        }
        Director.LastSafeLocations.Add(Live.Pawn, Live.Pawn->GetActorLocation());
        Live.Controller->ClientSetRotation(Projected.Spawn.Rotator(), true);
    }
    if (!bNextFloor)
    {
        Director.Model.Rooms = MoveTemp(RestoredRooms);
        Director.CartographerRoom = FindRoom(Director.Model.Rooms, Saved.CartographerRoom);
        Director.Phase = Saved.Phase;
        Director.ActorSequence = Saved.ActorSequence;
        Director.SpawnSequence = Saved.SpawnSequence;
        Director.NormalGroupSequence = Saved.NormalGroupSequence;
        Director.TotalNormalCount = Saved.TotalNormalCount;
        for (const auto& Pair : Saved.Treasure)
        {
            const int32 Index = FindRoom(Director.Model.Rooms, Pair.Key);
            Director.ChestItems.Add(Index, Pair.Value.ItemId);
            Director.ChestQuantities.Add(Index, Pair.Value.Quantity);
        }
        if (!FExpeditionCheckpointGround::Restore(Director, Saved.Ground, Error))
        {
            return false;
        }
    }
    Director.SynchronizeState();
    Director.UpdatePlayerViews();
    Director.ForceNetUpdate();
    return true;
}
