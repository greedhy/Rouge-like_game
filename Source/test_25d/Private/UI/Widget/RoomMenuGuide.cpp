// 调用链：已选档玩家打开营地手册 → 读取该角色的营地登记 → 从共用配置列出已发布的地区、任务和房型。
#include "UI/Widget/RoomMenuWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/ScrollBox.h"
#include "Components/Button.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Game/ExpeditionCamp.h"
#include "Game/CampWorkshop.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Game/CharacterInventoryStore.h"
#include "Backpack/BackpackPersistence.h"
#include "Backpack/ItemDefinition.h"
#include "Game/MyGameInstance.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Styling/CoreStyle.h"

#define LOCTEXT_NAMESPACE "ExpeditionGuide"

// 通过信使进入大厅手册时，仍显示本人已带出的待整理物品，领取留给离线营地。
void URoomMenuWidget::GuideClicked()
{
    const auto* Definitions = GetDefault<UExpeditionGuideSettings>();
    const auto* Game = GetGameInstance<UMyGameInstance>();
    GuideClaimFeedback->SetText(FText::GetEmpty());
    GuideClaimFeedback->SetVisibility(ESlateVisibility::Collapsed);
    CollectGuideButton->GetParent()->SetVisibility(ESlateVisibility::Collapsed);
    GuideEntries->ClearChildren();
    const auto AddLine = [this](const FText& Text, bool bHeading = false)
    {
        if (Text.IsEmpty())
        {
            return;
        }
        auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetText(Text);
        Label->SetAutoWrapText(true);
        Label->SetFont(FCoreStyle::GetDefaultFontStyle(bHeading ? TEXT("Bold") : TEXT("Regular"),
                                                       bHeading ? 24 : 19));
        Label->SetColorAndOpacity(bHeading ? FLinearColor(.99f, .84f, .54f) : FLinearColor(.94f, .93f, .88f));
        GuideEntries->AddChildToVerticalBox(Label)->SetPadding(FMargin(22, bHeading ? 14 : 4, 22, 4));
    };

    for (const FExpeditionRegionGuide& Region : Definitions->Regions)
    {
        if (!Region.bPublished || Region.RegionId.IsNone())
        {
            continue;
        }
        AddLine(Region.Title, true);
        AddLine(Region.Objective);
        AddLine(Region.Guardian);
        if (const auto* Next = Definitions->FindPublishedRegion(Region.NextRegionId))
        {
            AddLine(FText::Format(LOCTEXT("NextRegion", "下一地区 · {0}"), Next->Title));
        }

        for (const FExpeditionResidentGuide& Resident : Definitions->Residents)
        {
            if (!Resident.bPublished || Resident.RegionId != Region.RegionId || Resident.ResidentId.IsNone())
            {
                continue;
            }
            FText ReadError;
            const bool bReturned = Game && ExpeditionCamp::HasResident(*Game, Resident.ResidentId, ReadError);
            if (!Game)
            {
                ReadError = LOCTEXT("MissingGame", "当前角色的营地记录不可用。");
            }
            if (!ReadError.IsEmpty())
            {
                AddLine(Resident.Name, true);
                AddLine(ReadError);
                continue;
            }
            if (const auto* Prerequisite = Definitions->FindPublishedResident(Resident.RequiredResidentId))
            {
                AddLine(FText::Format(LOCTEXT("ResidentPrerequisite", "前置任务 · 找回{0}"), Prerequisite->Name));
            }
            AddLine(FText::Format(bReturned ? LOCTEXT("Returned", "已回营 · {0}") : LOCTEXT("Lead", "营地线索 · {0}"),
                                  Resident.Name), true);
            AddLine(UExpeditionLocalSettings::FormatInteractionText(bReturned ? Resident.ServiceHint : Resident.RescueHint));
        }

        if (!Region.RoomRoles.IsEmpty())
        {
            AddLine(LOCTEXT("RoomChoices", "房间与补给"), true);
        }
        for (const EDungeonRoomRole Role : Region.RoomRoles)
        {
            if (const auto* Note = Definitions->FindRoomNote(Role))
            {
                AddLine(FText::Format(LOCTEXT("RoomAdvice", "{0} · {1}"), Note->Label,
                                      UExpeditionLocalSettings::FormatInteractionText(Note->Advice)));
            }
        }
    }
    if (!GuideEntries->HasAnyChildren())
    {
        AddLine(LOCTEXT("NoRegion", "暂无已公开的地区情报。"));
    }
    if (Game)
    {
        const auto Profession = Game->GetSelectedProfession();
        FBackpackSnapshot Inventory;
        int64 Generation = 0;
        int32 Orbs = 0;
        FText BankError;
        TArray<FPrimaryAssetId> Pending;
        AddLine(LOCTEXT("OrbReserve", "角色元素球"), true);
        if (FCharacterInventoryStore::Load(*Game, Inventory, Generation, BankError, &Orbs, &Pending))
        {
            AddLine(FText::Format(LOCTEXT("OrbReserveBalance", "已存入 {0} 枚，下次出征自动带入。"), Orbs));
            AddLine(LOCTEXT("OrbRules", "改装优先花本局新球。成功撤离可带回全部未用球，战败只保留未消耗的带入球。"));
            if (!Pending.IsEmpty())
            {
                AddLine(LOCTEXT("OverflowTitle", "待整理的首领赏格"), true);
                const auto* Catalog = LoadObject<UBackpackItemDefinitions>(nullptr,
                    TEXT("/Game/BluePrints/DA/DA_BackpackItemDefinitions.DA_BackpackItemDefinitions"));
                TMap<FPrimaryAssetId, int32> Counts;
                for (const auto& Item : Pending)
                {
                    ++Counts.FindOrAdd(Item);
                }
                for (const auto& Pair : Counts)
                {
                    const auto* Def = Catalog ? Catalog->FindDefinition(Pair.Key) : nullptr;
                    const FText Name = Def && !Def->DisplayName.IsEmpty() ? Def->DisplayName :
                        FText::FromName(Pair.Key.PrimaryAssetName);
                    AddLine(FText::Format(LOCTEXT("PendingCount", "{0} × {1}"), Name, Pair.Value));
                }
                if (bLobby)
                {
                    AddLine(LOCTEXT("CollectOffline", "返回离线营地，在远征手册中领取待整理的赏格。"));
                }
                else
                {
                    CollectGuideButton->GetParent()->SetVisibility(ESlateVisibility::Visible);
                }
            }
        }
        else
        {
            AddLine(BankError);
        }
        for (const auto& Advice : Definitions->ProfessionAdvice)
        {
            if (Advice.Profession == Profession)
            {
                AddLine(LOCTEXT("YourLoadout", "你的职业与组队建议"), true);
                AddLine(Advice.Combat);
                AddLine(Advice.Party);
                break;
            }
        }
        FText CampError;
        const auto* Camp = ExpeditionCamp::ReadServices(*Game, CampError);
        const FName Tracked = CampWorkshop::ReadTrackedBuild(Camp, Profession);
        if (Profession == EPlayerProfession::Mage || Profession == EPlayerProfession::Stander)
        {
            AddLine(LOCTEXT("BuildRoutes", "本职业的休整房构筑"), true);
            AddLine(LOCTEXT("BuildSource", "参与精英房清场可获得 1 枚个人元素球。每条路线在休整房中央购买，消耗 1 枚元素球。找回符文导师后，可以选一条路线追踪。"));
            for (const auto& Build : CampWorkshop::BuildGuides())
            {
                if (Build.Profession == Profession)
                {
                    AddLine(FText::FromString(FString::Printf(TEXT("%s%s · %s"),
                        Build.Id == Tracked ? TEXT("已追踪 · ") : TEXT(""), Build.Name, Build.Usage)));
                }
            }
        }
        for (const auto& Trophy : Definitions->BossTrophies)
        {
            if (Trophy.Profession == Profession)
            {
                AddLine(Trophy.RouteHint);
            }
        }
    }
    Pages->SetActiveWidget(GuidePage);
    if (auto* Scroll = Cast<UScrollBox>(GuideEntries->GetParent()))
    {
        Scroll->ScrollToStart();
    }
    Refresh();
}

// 拦截大厅只读手册和离开页面后到达的旧领取请求。
void URoomMenuWidget::CollectGuideTrophies()
{
    if (bLobby || Pages->GetActiveWidget() != GuidePage)
    {
        return;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    int32 Count = 0;
    FText Message;
    if (Game && FCharacterInventoryStore::ClaimPendingTrophies(*Game, Count, Message))
    {
        Message = FText::Format(LOCTEXT("Collected", "已将 {0} 件赏格放入当前角色的背包。"), Count);
    }
    GuideClicked();
    GuideClaimFeedback->SetText(Message);
    GuideClaimFeedback->SetVisibility(ESlateVisibility::HitTestInvisible);
}

#undef LOCTEXT_NAMESPACE
