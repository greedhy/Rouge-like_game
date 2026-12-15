// 选档 VM、营地和大厅 → 本机票据与个人入账凭证 → 只读引导。HUD 仅复用地点格式，不读取存档。
#include "Roguelike/ExpeditionEntryStatus.h"

#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/CharacterInventoryStore.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Roguelike/ExpeditionSession.h"

// 菜单可能跨多个角色复用。加载的档案必须仍对应当前选角，临时 UObject 不保留在界面缓存中。
FExpeditionEntryStatus FExpeditionEntryStatus::ReadSelected(const UMyGameInstance& Game)
{
    FText Error;
    const auto* Profile = FCharacterInventoryStore::ReadVerifiedProfile(Game, Error);
    if (!Profile)
    {
        return {EExpeditionEntry::CheckSave, false, {}};
    }
    return Read(*Profile);
}

// 浏览未分配身份的历史角色不触发迁移。损坏的活动票据和不存在的票据必须区分。
FExpeditionEntryStatus FExpeditionEntryStatus::Read(const ULoadScreenSaveGame& Profile)
{
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Profile.CharacterId, Error);
    if (!Error.IsEmpty())
    {
        return {EExpeditionEntry::CheckSave, false, {}};
    }
    const auto* Journal =
        Ticket && Ticket->bHost ? UExpeditionSessionSubsystem::ReadJournal(Ticket->Expedition) : nullptr;
    return Resolve(Profile, Ticket, Journal);
}

// 个人导入、关票和房主确认分阶段写入。一张已入账、尚未关票的客人票据只需要补完关闭步骤。
FExpeditionEntryStatus FExpeditionEntryStatus::Resolve(const ULoadScreenSaveGame& Profile,
                                                       const UExpeditionMemberTicket* Ticket,
                                                       const UExpeditionJournal* Journal)
{
    FExpeditionEntryStatus Status;
    if (!Ticket)
    {
        return Status;
    }
    if (Ticket->Character != Profile.CharacterId || !Ticket->Expedition.IsValid())
    {
        Status.Action = EExpeditionEntry::CheckSave;
        return Status;
    }
    Status.bCanLeadBounty = Ticket->CanLeadBounty();
    if (!Ticket->bClosed && Profile.InventoryExtractionReceipts.Contains(Ticket->Expedition) &&
        !FCharacterInventoryStore::MatchesOpenReceipt(Profile, Ticket->Expedition, Ticket->FallbackGeneration))
    {
        Status.Action = EExpeditionEntry::CheckSave;
        return Status;
    }
    if (!Ticket->bHost)
    {
        if (!Ticket->bClosed)
        {
            Status.Action = Profile.InventoryExtractionReceipts.Contains(Ticket->Expedition)
                                ? EExpeditionEntry::FinishGuest
                                : EExpeditionEntry::Guest;
        }
        return Status;
    }
    if (!Journal || Journal->Expedition != Ticket->Expedition)
    {
        // 旧局已关票的角色不依赖永久保留所有历史日志。
        Status.Action = Ticket->bClosed ? EExpeditionEntry::Free : EExpeditionEntry::CheckSave;
        return Status;
    }
    if (Journal->Outcome != EExpeditionOutcome::Active)
    {
        const auto* Member = Journal->Members.FindByPredicate(
            [&Profile](const auto& Row)
            {
                return Row.Character == Profile.CharacterId;
            });
        if (!Ticket->bClosed || (Member && !Member->bAcknowledged))
        {
            Status.Action = EExpeditionEntry::Settlement;
        }
        return Status;
    }
    if (Ticket->bClosed || Profile.InventoryExtractionReceipts.Contains(Journal->Expedition))
    {
        Status.Action = EExpeditionEntry::CheckSave;
        return Status;
    }
    Status.Action = Journal->PartySize > 1 ? EExpeditionEntry::Host : EExpeditionEntry::Solo;
    if (Journal->DestinationFloor > 0)
    {
        Status.Location = TEXT("已决定深入 · ") + DescribeLocation(Journal->DestinationFloor, NAME_None);
    }
    else if (Journal->Floor.Revision > 0 && !Journal->Floor.SafeRoom.IsNone())
    {
        Status.Location = TEXT("最近安全点 · ") + DescribeLocation(Journal->Floor.Number, Journal->Floor.SafeRoom);
    }
    else
    {
        Status.Location = TEXT("尚未建立安全点，将重新进入本层。");
    }
    return Status;
}

// 区域名称由同一份手册配置提供。入口尚未生成时不编造房间号。
FString FExpeditionEntryStatus::DescribeLocation(int32 Floor, FName Room)
{
    const auto* Region = GetDefault<UExpeditionGuideSettings>()->FindFloor(Floor);
    const FString Area = Region ? Region->Title.ToString() : FString::Printf(TEXT("第 %d 层"), Floor);
    return Area + TEXT(" · ") + (Room.IsNone() ? FString(TEXT("楼层入口")) : Room.ToString());
}

// 短标签保留选档页的原有尺寸，详细的处理路径在选中的角色营地中显示。
FString FExpeditionEntryStatus::SlotLabel() const
{
    switch (Action)
    {
    case EExpeditionEntry::Solo:
        return TEXT("继续远征");
    case EExpeditionEntry::Host:
        return TEXT("召回队友");
    case EExpeditionEntry::Guest:
        return TEXT("联系房主");
    case EExpeditionEntry::Settlement:
    case EExpeditionEntry::FinishGuest:
        return TEXT("待确认结算");
    case EExpeditionEntry::CheckSave:
        return TEXT("存档待核对");
    default:
        return {};
    }
}

// 同一角色在不同页面的下一步不同。未查到房主决定前，客人不能被告知已经撤离或已经战败。
FString FExpeditionEntryStatus::Hint(bool bInLobby, bool bHosting) const
{
    switch (Action)
    {
    case EExpeditionEntry::Solo:
        return Location + (bInLobby ? TEXT("\n离开大厅，从营地的「远征记录」继续单人远征。")
                                    : TEXT("\n从「远征记录」继续本次远征。"));
    case EExpeditionEntry::Host:
        if (bInLobby && bHosting)
        {
            return Location + TEXT("\n等原队友准备后，从「远征记录」继续。");
        }
        return Location + TEXT("\n创建大厅，请原队友用同一角色加入，再从「远征记录」继续。");
    case EExpeditionEntry::Guest:
        if (bInLobby && !bHosting)
        {
            return TEXT("在原房主大厅准备续局，或从「远征记录」核对消耗与结算。");
        }
        return TEXT("加入原房主大厅，在「远征记录」继续或补领。\n房主暂时不在时可以等待，离线放弃将失去未确认收益。");
    case EExpeditionEntry::Settlement:
        return bInLobby && !bHosting ? TEXT("请先离开大厅，在营地「远征记录」确认个人结算。")
                                     : TEXT("打开「远征记录」，先确认本次个人结算。重复确认不会重复领取。");
    case EExpeditionEntry::FinishGuest:
        return bInLobby ? TEXT("角色已记录本局结果。回到营地的「远征记录」完成个人确认。")
                        : TEXT("角色已记录本局结果。请从「远征记录」完成个人确认，无需等待原房主。");
    case EExpeditionEntry::CheckSave:
        return TEXT("存档待核对。请保留原档，在「远征记录」查看详情，勿删除角色。");
    default:
        return {};
    }
}
