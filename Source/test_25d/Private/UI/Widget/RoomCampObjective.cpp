// 调用链：整备页打开 → 读取所属角色的远征票据及居民登记 → 显示一个可执行的下一步目标。
#include "UI/Widget/RoomMenuWidget.h"

#include "Components/TextBlock.h"
#include "Components/PanelWidget.h"
#include "Game/ExpeditionCamp.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Game/MyGameInstance.h"
#include "Roguelike/ExpeditionGuideSettings.h"

namespace
{
    // 根据正式手册的发布顺序和前置条件挑选第一条可执行救援线索。
    FText DescribeCampObjective(const UMyGameInstance& Game, bool bCanLeadBounty)
    {
        FText Error;
        const auto* Camp = ExpeditionCamp::ReadServices(Game, Error);
        if (!Error.IsEmpty())
        {
            return Error;
        }

        const auto* Guide = GetDefault<UExpeditionGuideSettings>();
        for (const auto& Resident : Guide->Residents)
        {
            if (!Guide->FindPublishedResident(Resident.ResidentId) ||
                ExpeditionCamp::HasResident(Camp, Resident.ResidentId) ||
                (!Resident.RequiredResidentId.IsNone() &&
                 !ExpeditionCamp::HasResident(Camp, Resident.RequiredResidentId)))
            {
                continue;
            }
            return FText::Format(NSLOCTEXT("CampObjective", "NextResident", "找回{0}\n{1}"), Resident.Name,
                                 UExpeditionLocalSettings::FormatInteractionText(Resident.RescueHint));
        }

        return bCanLeadBounty
                   ? NSLOCTEXT("CampObjective", "Veteran", "向营地绘图师选择「悬赏勘测」，开启挑战远征。")
                   : NSLOCTEXT("CampObjective", "Guardian", "击败第二层守关者并从关底撤离，解锁绘图师的悬赏勘测。");
    }
} // namespace

// 只在进入或返回整备页时读档，周期性的大厅刷新保留已生成的正文。
void URoomMenuWidget::RefreshCampObjective()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || !Game->SelectedCharacterId.IsValid())
    {
        EntryStatus = {};
        CampObjectiveText->SetText(NSLOCTEXT("CampObjective", "SelectCharacter", "选择角色后查看当前远征目标。"));
        return;
    }
    EntryStatus = FExpeditionEntryStatus::ReadSelected(*Game);
    if (bLobby)
    {
        return;
    }
    const bool bFree = EntryStatus.Action == EExpeditionEntry::Free;
    CampObjectiveText->SetText(bFree ? DescribeCampObjective(*Game, EntryStatus.bCanLeadBounty)
                                     : FText::FromString(EntryStatus.Hint(false, false)));
    // 保留查看记录和联机重聚入口，不让活动票据上的新出征按钮诱导玩家进入必然失败的流程。
    for (const TCHAR* Name :
         {TEXT("SinglePlayerButton"), TEXT("ContinueCharacterButton"), TEXT("SwordShieldTrialButton")})
    {
        if (auto* Button = GetWidgetFromName(Name))
        {
            Button->GetParent()->SetVisibility(bFree ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
        }
    }
}
