// 导演 → 成员委托进度 → 终局凭证 → 本机角色奖励及商店。
#include "Roguelike/ExpeditionQuests.h"
#include "Roguelike/DungeonGenerationTypes.h"
#include "Roguelike/DungeonRunTypes.h"
#include "Roguelike/ExpeditionRuneState.h"

namespace
{
    // 这些位是首版持久化协议。后续新增规则需保留旧收据的原始含义和面值。
    constexpr uint8 RoadsBit = 1;
    constexpr uint8 ChestBit = 2;
    constexpr uint8 EliteBit = 4;
    constexpr uint8 OathBit = 8;
    constexpr uint8 AllBits = RoadsBit | ChestBit | EliteBit | OathBit;
    constexpr int32 CareerGoal = 3;

    // 楼层身份使用逻辑层号，旅行或关游戏重新生成世界不会改变这一部分。
    bool IsPublishedFloor(int32 Floor)
    {
        return Floor == 1 || Floor == 2;
    }
} // namespace

// 拒绝当前版本不认识的奖励，避免把损坏或更高版本的回执当作空奖励确认。
bool ExpeditionQuests::IsValidMask(uint8 Mask)
{
    return (Mask & ~AllBits) == 0;
}

// 只根据完成集合算一次收益，未签约的守关者不会额外给印记。
int32 ExpeditionQuests::Reward(uint8 Mask)
{
    if (!IsValidMask(Mask))
    {
        return 0;
    }
    return ((Mask & RoadsBit) ? 1 : 0) + ((Mask & ChestBit) ? 1 : 0) + ((Mask & EliteBit) ? 2 : 0) +
           ((Mask & OathBit) ? 2 : 0);
}

// 兑换请求仅指定商品，客户端界面传入的价格不参与计算。
int32 ExpeditionQuests::Price(EExpeditionQuestOffer Offer)
{
    switch (Offer)
    {
    case EExpeditionQuestOffer::Orb:
        return 2;
    case EExpeditionQuestOffer::Permit:
    case EExpeditionQuestOffer::Bundle:
        return 3;
    default:
        return INDEX_NONE;
    }
}

// 清场按房间而非击杀次数计数，只有普通房需要记录多个不同目标。
void FExpeditionQuestProgress::RecordClear(int32 Floor, FName Room, EDungeonRoomRole Role, bool bParticipant)
{
    // 支线需要知道玩家是否错过唯一的清场机会，基础委托只给在场成员计数。
    if (Role == EDungeonRoomRole::Combat || Role == EDungeonRoomRole::Elite)
    {
        Event.Record(Floor, Room, Role, bParticipant);
    }
    if (!bParticipant || Room.IsNone() || !IsPublishedFloor(Floor))
    {
        return;
    }
    switch (Role)
    {
    case EDungeonRoomRole::Combat:
        if (Roads.Num() < 2)
        {
            Roads.AddUnique(FName(*FString::Printf(TEXT("%d:%s"), Floor, *Room.ToString())));
        }
        break;
    case EDungeonRoomRole::Elite:
        bElite = true;
        break;
    case EDungeonRoomRole::Boss:
        if (SignedFloor == Floor)
        {
            bGuardian = true;
        }
        break;
    default:
        break;
    }
}

// 领取事务支持满包后分次取物。打开宝箱或重复点击空箱都不推进任务。
void FExpeditionQuestProgress::RecordChest(int32 Delivered, int32 Remaining)
{
    bChest |= Delivered > 0 && Remaining == 0;
}

// 誓约与签约时的楼层绑定。首次签署后只接受清场事件。
bool FExpeditionQuestProgress::Accept(int32 Floor)
{
    if (SignedFloor != 0 || !IsPublishedFloor(Floor))
    {
        return false;
    }
    SignedFloor = Floor;
    return true;
}

// 读取安全点时限制目标数量和楼层。旧版本缺少字段时空进度仍然有效。
bool FExpeditionQuestProgress::IsValid(int32 Floor) const
{
    if (!IsPublishedFloor(Floor) || SignedFloor < 0 || SignedFloor > Floor || (bGuardian && !SignedFloor) ||
        Roads.Num() > 2 || (Roads.Num() == 2 && Roads[0] == Roads[1]))
    {
        return false;
    }
    for (FName Road : Roads)
    {
        const FString Key = Road.ToString();
        if (Key.Len() <= 2 || (!Key.StartsWith(TEXT("1:")) && !(Floor == 2 && Key.StartsWith(TEXT("2:")))))
        {
            return false;
        }
    }
    return true;
}

// 先校验进度格式，再对照保存时的来源层。第二层的房号可能和上一层重复，不能混用。
bool FExpeditionQuestProgress::MatchesCheckpoint(int32 Floor, TConstArrayView<FDungeonRoomProgress> Rooms) const
{
    if (!IsValid(Floor))
    {
        return false;
    }
    const FString Prefix = FString::Printf(TEXT("%d:"), Floor);
    for (FName Road : Roads)
    {
        const FString Key = Road.ToString();
        if (!Key.StartsWith(Prefix))
        {
            continue;
        }
        const FName RoomId(*Key.RightChop(Prefix.Len()), FNAME_Find);
        if (RoomId.IsNone() || !Rooms.ContainsByPredicate(
                                   [RoomId](const FDungeonRoomProgress& Room)
                                   {
                                       return Room.RoomId == RoomId && Room.Role == EDungeonRoomRole::Combat &&
                                              Room.Phase == EDungeonRoomPhase::Cleared;
                                   }))
        {
            return false;
        }
    }
    // 签约本身不要求首领已倒下，只有已完成的本层誓约才需要清场证明。
    return !bGuardian || SignedFloor != Floor ||
           Rooms.ContainsByPredicate(
               [](const FDungeonRoomProgress& Room)
               {
                   return Room.Role == EDungeonRoomRole::Boss && Room.Phase == EDungeonRoomPhase::Cleared;
               });
}

// 每个任务的首次完成只贡献一个位，后续同类房间不会重复发奖。
uint8 FExpeditionQuestProgress::Mask() const
{
    return (Roads.Num() == 2 ? RoadsBit : 0) | (bChest ? ChestBit : 0) | (bElite ? EliteBit : 0) |
           (bGuardian ? OathBit : 0);
}

// 明确这还只是撤离预期，不能在本局消费。
FString FExpeditionQuestProgress::Describe() const
{
    const TCHAR* Oath = bGuardian ? TEXT("已完成") : SignedFloor ? TEXT("已接取") : TEXT("未接取");
    return FString::Printf(TEXT("清剿道路 %d/2 · 遗物回收 %d/1 · 精英猎手 %d/1\n守关誓约 %s · 撤离可得 %d 枚印记"),
                           Roads.Num(), int32(bChest), int32(bElite), Oath,
                           ExpeditionQuests::Reward(Mask()) + Event.Reward().Marks);
}

// 只记录第一次里程碑所需的三局，之后仍可正常获得委托印记。
bool FExpeditionQuestAccount::IsValid() const
{
    return Marks >= 0 && SuccessfulRuns >= 0 && SuccessfulRuns <= CareerGoal;
}

// 调用者已按远征号去重。第三场有贡献的成功远征只结算一次额外奖励。
bool FExpeditionQuestAccount::Credit(uint8 QuestMask, const FExpeditionEventReward& EventReward)
{
    if (!IsValid() || !ExpeditionQuests::IsValidMask(QuestMask) || !EventReward.IsValid())
    {
        return false;
    }
    if (!QuestMask && EventReward.IsEmpty())
    {
        return true;
    }
    // 同局多个常规委托和支线合为一次交割，长期目标仍只增加一次。
    const int32 Amount =
        ExpeditionQuests::Reward(QuestMask) + EventReward.Marks + (SuccessfulRuns == CareerGoal - 1 ? 3 : 0);
    if (Marks > MAX_int64 - Amount)
    {
        return false;
    }
    Marks += Amount;
    SuccessfulRuns = FMath::Min(SuccessfulRuns + 1, CareerGoal);
    return true;
}

// 预览在副本上试算，成交时对刚从磁盘读取的角色再执行一次。所有失败都在扣款前返回。
bool FExpeditionQuestAccount::Redeem(EExpeditionQuestOffer Offer, int32& InOutOrbs, FText& Error)
{
    Error = FText::GetEmpty();
    const int32 Cost = ExpeditionQuests::Price(Offer);
    if (!IsValid() || Cost <= 0 || InOutOrbs < 0 || InOutOrbs > FExpeditionRuneState::MaxBalance)
    {
        Error = FText::FromString(TEXT("商品或角色余额无效，请重新打开委托商店。"));
        return false;
    }
    if (Offer == EExpeditionQuestOffer::Permit && bSupplyPermit)
    {
        Error = FText::FromString(TEXT("当前角色已永久解锁双份补给。"));
        return false;
    }
    if (Offer == EExpeditionQuestOffer::Bundle && !bSupplyPermit)
    {
        Error = FText::FromString(TEXT("请先解锁双份补给许可。"));
        return false;
    }
    if (Marks < Cost)
    {
        Error = FText::FromString(TEXT("印记不足。完成委托并成功撤离后再来兑换。"));
        return false;
    }
    const int32 Count = Offer == EExpeditionQuestOffer::Permit ? 0 : Offer == EExpeditionQuestOffer::Bundle ? 2 : 1;
    if (InOutOrbs > FExpeditionRuneState::MaxBalance - Count)
    {
        Error = FText::FromString(TEXT("元素球库存无法放下整份补给，未扣除印记。"));
        return false;
    }
    Marks -= Cost;
    bSupplyPermit |= Offer == EExpeditionQuestOffer::Permit;
    InOutOrbs += Count;
    return true;
}
