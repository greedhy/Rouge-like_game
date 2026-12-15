// 营地整备 → 读取当前角色的委托账户 → 在副本上试算 → 确认后由角色库存事务核验、扣款并回读。
#include "UI/Widget/RoomMenuWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WidgetSwitcher.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/MyGameInstance.h"
#include "Online/RoomSubsystem.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Styling/CoreStyle.h"

// 商品与确认分开摆放。连续点击同一商品只能更新预览，不能直接扣除印记。
void URoomMenuWidget::BuildQuestPage()
{
    QuestPage = AddPage(TEXT("委托与兑换"), TEXT("完成委托并成功撤离，印记存入当前角色。"));
    QuestBalance = AddText(QuestPage, FString(), 22, TEXT("QuestBalance"));
    QuestBalance->SetColorAndOpacity(FLinearColor(1.f, .84f, .5f));
    QuestProgress = AddText(QuestPage, FString(), 17, TEXT("QuestProgress"));

    // 任务说明可以滚动。余额、预览和操作始终留在固定区域。
    auto* Scroll = WidgetTree->ConstructWidget<UScrollBox>();
    QuestPage->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    auto* Guide = WidgetTree->ConstructWidget<UVerticalBox>();
    Scroll->AddChild(Guide);
    auto* Help = AddText(Guide,
                         TEXT("每局各限一次，前三项自动接取\n"
                              "+1　清剿道路　参与清理两个不同的普通房\n"
                              "+1　遗物回收　领完一个宝箱房的个人宝箱\n"
                              "+2　精英猎手　参与清理一个精英房\n"
                              "+2　守关誓约　在休整房中央接取，参与击败本层首领"),
                         17, TEXT("QuestGuide"));
    Help->SetJustification(ETextJustify::Left);

    auto* Offers = WidgetTree->ConstructWidget<UHorizontalBox>();
    QuestPage->AddChildToVerticalBox(Offers);
    QuestOfferButtons.Reset();
    const auto AddOffer = [this, Offers](FName Id, const TCHAR* Label, EExpeditionQuestOffer Offer)
    {
        auto* Column = WidgetTree->ConstructWidget<UVerticalBox>();
        Offers->AddChildToHorizontalBox(Column)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        const FString Caption = FString::Printf(TEXT("%s\n%d 枚印记"), Label, ExpeditionQuests::Price(Offer));
        auto* Button = AddButton(Column, Id, Caption);
        QuestOfferButtons.Add(Button);
        // 两行名称与价格都放在按钮内框，给上下边饰各留出空间。
        auto* Size = CastChecked<USizeBox>(Button->GetParent());
        Size->SetHeightOverride(76.f);
        CastChecked<UVerticalBoxSlot>(Size->Slot)->SetPadding(FMargin(5.f, 8.f));
        CastChecked<UTextBlock>(Button->GetContent())->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 16));
        return Button;
    };
    AddOffer(TEXT("QuestOrb"), TEXT("元素球 × 1"), EExpeditionQuestOffer::Orb)
        ->OnClicked.AddDynamic(this, &ThisClass::ChooseQuestOrb);
    AddOffer(TEXT("QuestPermit"), TEXT("双份补给许可"), EExpeditionQuestOffer::Permit)
        ->OnClicked.AddDynamic(this, &ThisClass::ChooseQuestPermit);
    AddOffer(TEXT("QuestBundle"), TEXT("元素球 × 2 · 需许可"), EExpeditionQuestOffer::Bundle)
        ->OnClicked.AddDynamic(this, &ThisClass::ChooseQuestBundle);

    QuestFeedback = AddText(QuestPage, FString(), 17, TEXT("QuestFeedback"));
    QuestConfirm = AddButton(QuestPage, TEXT("QuestConfirm"), TEXT("确认兑换"));
    QuestConfirm->OnClicked.AddDynamic(this, &ThisClass::ConfirmQuestOffer);
    // 与返回并排，仍保留上方任务说明和三个基础商品的首屏空间。
    auto* Links = WidgetTree->ConstructWidget<UHorizontalBox>();
    QuestPage->AddChildToVerticalBox(Links);
    const auto Link = [this, Links](FName Id, const TCHAR* Label)
    {
        auto* Column = WidgetTree->ConstructWidget<UVerticalBox>();
        Links->AddChildToHorizontalBox(Column)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        auto* Button = AddButton(Column, Id, Label);
        CastChecked<UVerticalBoxSlot>(Button->GetParent()->Slot)->SetPadding(FMargin(5.f, 8.f));
        CastChecked<UTextBlock>(Button->GetContent())->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 20));
        return Button;
    };
    Link(TEXT("CampSuppliesButton"), TEXT("整备与居民商品"))->OnClicked.AddDynamic(this, &ThisClass::OpenSupplies);
    Link(TEXT("QuestBack"), TEXT("返回营地"))->OnClicked.AddDynamic(this, &ThisClass::BackClicked);
}

// 只读已到账的本机数据。未结束的远征可以查看说明，但不能用当前角色继续交易。
void URoomMenuWidget::OpenQuestPage()
{
    const auto* Service = Rooms();
    if (bLobby || !Service || Service->State != ERoomFlowState::Idle || !Service->LastError.IsEmpty())
    {
        return;
    }
    PendingQuestOffer.Reset();
    QuestCharacter.Invalidate();
    QuestGeneration = INDEX_NONE;
    Pages->SetActiveWidget(QuestPage);
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    int64 Generation = INDEX_NONE;
    if (!Game || !Game->SelectedCharacterId.IsValid() ||
        !FCharacterInventoryStore::ReadQuestShop(*Game, DisplayedQuestAccount, Generation, DisplayedQuestOrbs, Error))
    {
        QuestBalance->SetText(FText::FromString(TEXT("当前角色的委托账户不可用")));
        QuestProgress->SetText(FText::GetEmpty());
        QuestFeedback->SetText(Error.IsEmpty() ? FText::FromString(TEXT("请返回选档重新选择角色。")) : Error);
        Refresh();
        return;
    }
    QuestCharacter = Game->SelectedCharacterId;
    QuestBalance->SetText(FText::FromString(
        FString::Printf(TEXT("印记 %lld · 元素球 %d · 双份补给%s"), DisplayedQuestAccount.Marks, DisplayedQuestOrbs,
                        DisplayedQuestAccount.bSupplyPermit ? TEXT("已解锁") : TEXT("未解锁"))));
    const int32 Runs = DisplayedQuestAccount.SuccessfulRuns;
    QuestProgress->SetText(FText::FromString(FString::Printf(
        TEXT("营地常客 %d/3 · %s"), Runs,
        Runs == 3 ? TEXT("已完成，额外 3 枚印记已到账。") : TEXT("带回印记的远征累计三次，额外奖励 3 枚印记。"))));
    if (FExpeditionRecovery::IsCharacterFree(QuestCharacter, Error))
    {
        QuestGeneration = Generation;
        QuestFeedback->SetText(FText::FromString(TEXT("选择商品预览。兑换的元素球会在下次出征时自动带入。")));
    }
    else
    {
        QuestFeedback->SetText(Error);
    }
    Refresh();
}

// 在预览副本上复用账户的余额、解锁与库存容量检查。拒绝时清除先前可确认的选择。
void URoomMenuWidget::PreviewQuestOffer(EExpeditionQuestOffer Offer)
{
    if (Pages->GetActiveWidget() != QuestPage || bLobby || QuestGeneration < 0)
    {
        return;
    }
    PendingQuestOffer.Reset();
    FExpeditionQuestAccount Candidate = DisplayedQuestAccount;
    int32 Orbs = DisplayedQuestOrbs;
    FText Error;
    if (Candidate.Redeem(Offer, Orbs, Error))
    {
        PendingQuestOffer = Offer;
        const FString Result = Offer == EExpeditionQuestOffer::Permit
                                   ? TEXT("永久解锁双份补给，本次不发元素球")
                                   : FString::Printf(TEXT("获得 %d 枚元素球"), Orbs - DisplayedQuestOrbs);
        QuestFeedback->SetText(
            FText::FromString(FString::Printf(TEXT("花费 %d 枚印记，%s。兑换后剩余 %lld 枚印记。"),
                                              ExpeditionQuests::Price(Offer), *Result, Candidate.Marks)));
    }
    else
    {
        QuestFeedback->SetText(Error);
    }
    Refresh();
}

// 预览个人单份补给。
void URoomMenuWidget::ChooseQuestOrb()
{
    PreviewQuestOffer(EExpeditionQuestOffer::Orb);
}

// 预览永久许可，不在此处解锁。
void URoomMenuWidget::ChooseQuestPermit()
{
    PreviewQuestOffer(EExpeditionQuestOffer::Permit);
}

// 预览已解锁的双份补给，缺少许可时由账户说明条件。
void URoomMenuWidget::ChooseQuestBundle()
{
    PreviewQuestOffer(EExpeditionQuestOffer::Bundle);
}

// 先取走预览再写盘，连续确认只能受理一次。库存接口还会在锁内重读代次、预留和实际价格。
void URoomMenuWidget::ConfirmQuestOffer()
{
    const auto* Service = Rooms();
    if (Pages->GetActiveWidget() != QuestPage || bLobby || !PendingQuestOffer.IsSet() || !Service ||
        Service->State != ERoomFlowState::Idle || !Service->LastError.IsEmpty())
    {
        return;
    }
    const EExpeditionQuestOffer Offer = PendingQuestOffer.GetValue();
    PendingQuestOffer.Reset();
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || Game->SelectedCharacterId != QuestCharacter || !QuestCharacter.IsValid() || QuestGeneration < 0)
    {
        OpenQuestPage();
        QuestFeedback->SetText(FText::FromString(TEXT("所选角色已变，请重新核对并选择商品。")));
        return;
    }
    FText Error;
    const bool bCommitted = FCharacterInventoryStore::RedeemQuestOffer(*Game, Offer, QuestGeneration, Error);
    OpenQuestPage();
    if (!bCommitted)
    {
        QuestFeedback->SetText(Error);
    }
    else if (QuestGeneration >= 0)
    {
        QuestFeedback->SetText(FText::FromString(Offer == EExpeditionQuestOffer::Permit
                                                     ? TEXT("兑换成功。已永久解锁双份补给，可以选择元素球 × 2。")
                                                     : TEXT("兑换成功。元素球已存入当前角色，下次出征自动带入。")));
    }
}
