// 营地或 LAN 大厅 → UMG 读取按键 → 本机受控角色 AddMovementInput → 距离复核 → 居民服务与出征。
#include "UI/Widget/ExpeditionCampWalkWidget.h"

#include "Animation/AnimSequence.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Camp/CampAppearance.h"
#include "Camp/CampSanctuary.h"
#include "Components/Border.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/TextBlock.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Game/ExpeditionCamp.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Game/MyGameInstance.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Styling/CoreStyle.h"

namespace
{
    struct FCampStation
    {
        FName Id;
        const TCHAR* Mesh;
        const TCHAR* Idle;
        float Height;
    };

    const FCampStation Stations[] = {{TEXT("Cartographer"), TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_RPGHeroPolyart"),
                                      TEXT("/Game/RPGHeroSquad/Animation/RPGHero/Anim_Idle_RPGHero"), 168},
                                     {TEXT("Smith"), TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_TinyHeroPolyart"),
                                      TEXT("/Game/RPGHeroSquad/Animation/TinyHero/Anim_Idle_Normal_TinyHero"), 165},
                                     {TEXT("RuneTutor"),
                                      TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_TinyHeroGirlPolyart"),
                                      TEXT("/Game/RPGHeroSquad/Animation/TinyHero/Anim_Idle_Normal_TinyHero"), 161},
                                     {TEXT("Courier"), TEXT("/Game/RPGHeroSquad/Mesh/Character/SK_DogPolyart"),
                                      TEXT("/Game/RPGHeroSquad/Animation/AnimalHero/Anim_Idle_Battle_AnimalHero"), 98},
                                     {TEXT("Departure"), nullptr, nullptr, 180}};

    /** 每个本机世界呈现自己的居民，挂在关卡锚点上。实体阻挡由服务器与客户端共同的岗位负责。 */
    void PlaceResident(ACampSanctuary& Host, const FCampStation& Spot)
    {
        const FName Mark(*FString::Printf(TEXT("Resident_%s"), *Spot.Id.ToString()));
        if (!Spot.Mesh || Host.ActorHasTag(Mark))
        {
            return;
        }
        auto* Mesh = LoadObject<USkeletalMesh>(nullptr, Spot.Mesh);
        if (!Mesh)
        {
            return;
        }
        auto* Body = NewObject<USkeletalMeshComponent>(&Host, NAME_None, RF_Transient);
        Host.AddInstanceComponent(Body);
        Body->SetupAttachment(Host.GetRootComponent());
        Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Body->SetCanEverAffectNavigation(false);
        Body->SetSkeletalMesh(Mesh);
        const float Height = Mesh->GetBounds().BoxExtent.Z * 2.f;
        Body->SetRelativeScale3D(FVector(Height > 0.f ? Spot.Height / Height : 1.f));
        const FVector At = ACampSanctuary::StationLocation(Spot.Id);
        const double Yaw = (FVector(-300., 0., 0.) - At).Rotation().Yaw - 90.;
        Body->SetRelativeLocationAndRotation(At, FRotator(0, Yaw, 0));
        Body->RegisterComponent();
        auto* Idle = LoadObject<UAnimSequence>(nullptr, Spot.Idle);
        if (Idle && Idle->GetSkeleton() == Mesh->GetSkeleton())
        {
            Body->PlayAnimation(Idle, true);
        }
        Host.Tags.Add(Mark);
    }

    /** 界面仅显示交互帮助、岗位名称及当前可执行的操作。 */
    UTextBlock* MakeLabel(UWidgetTree& Tree, const FText& Caption, int32 Size, FName Name = NAME_None)
    {
        auto* Label = Tree.ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
        Label->SetText(Caption);
        Label->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), Size));
        Label->SetColorAndOpacity(FLinearColor(.99f, .94f, .83f));
        Label->SetShadowOffset(FVector2D(1, 2));
        Label->SetShadowColorAndOpacity(FLinearColor::Black);
        return Label;
    }

    /** 营地保存逻辑方向；每次按键时用本机战斗移动设置解析实际物理键。 */
    FKey GetDirection(FKey Key)
    {
        for (const FKey& Direction : {EKeys::W, EKeys::A, EKeys::S, EKeys::D})
        {
            if (Key == UExpeditionLocalSettings::GetGameplayKey(Direction))
            {
                return Direction;
            }
        }
        return EKeys::Invalid;
    }
} // namespace

// UI 层只显示标签和实际按键提示，背景完全由当前游戏相机渲染。
TSharedRef<SWidget> UExpeditionCampWalkWidget::RebuildWidget()
{
    if (!Labels)
    {
        SetIsFocusable(true);
        Labels = WidgetTree->ConstructWidget<UCanvasPanel>();
        WidgetTree->RootWidget = Labels;
        auto* Bar = WidgetTree->ConstructWidget<UBorder>();
        Bar->SetBrushColor(FLinearColor(.009f, .015f, .025f, .90f));
        Bar->SetPadding(FMargin(18, 10));
        Hint = MakeLabel(*WidgetTree, FText::GetEmpty(), 16, TEXT("CampWalkHint"));
        Hint->SetJustification(ETextJustify::Center);
        Hint->SetAutoWrapText(true);
        Bar->AddChild(Hint);
        auto* BarSlot = Labels->AddChildToCanvas(Bar);
        BarSlot->SetAnchors(FAnchors(.05f, 1.f, .95f, 1.f));
        BarSlot->SetAlignment(FVector2D(0, 1));
        BarSlot->SetOffsets(FMargin(0, -16, 0, 58));
        BarSlot->SetZOrder(2);
    }
    return Super::RebuildWidget();
}

// 岗位只代表档案里的居民。玩家由服务器通过 Possess 接管，HUD 不加载任何玩家网格。
void UExpeditionCampWalkWidget::NativeConstruct()
{
    Super::NativeConstruct();
    BuildStations();
    ResumeWalk();
}

// 在同一角色离开整备页面后复用原居民。不同角色始终回选档并进入新的世界。
void UExpeditionCampWalkWidget::BuildStations()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || !StationLabels.IsEmpty())
    {
        return;
    }
    Character = Game->SelectedCharacterId;
    FText Error;
    const auto* Camp = ExpeditionCamp::ReadServices(*Game, Error);
    for (const auto& Spot : Stations)
    {
        const bool bDial = Spot.Id == TEXT("Departure");
        const bool bCourier = Spot.Id == TEXT("Courier");
        const bool bHere = bCourier || bDial || (Error.IsEmpty() && ExpeditionCamp::HasResident(Camp, Spot.Id));
        if (bHere)
        {
            Present.Add(Spot.Id);
            for (TActorIterator<ACampSanctuary> It(GetWorld()); It; ++It)
            {
                PlaceResident(**It, Spot);
                break;
            }
        }
        const auto* Guide = GetDefault<UExpeditionGuideSettings>()->FindPublishedResident(Spot.Id);
        FString Title = Guide ? Guide->Name.ToString() : Spot.Id.ToString();
        if (bDial)
        {
            Title = bLobbyVisit ? TEXT("房间大厅") : TEXT("出征星盘");
        }
        else if (bCourier)
        {
            Title = bLobbyVisit ? TEXT("信使犬 · 手册") : TEXT("信使犬 · 委托");
        }
        else if (!bHere)
        {
            Title += TEXT("\n救援线索");
        }
        auto* Label = MakeLabel(*WidgetTree, FText::FromString(Title), bDial ? 17 : 15,
                                FName(*FString::Printf(TEXT("%sStation"), *Spot.Id.ToString())));
        Label->SetJustification(ETextJustify::Center);
        Label->SetColorAndOpacity(bDial ? FLinearColor(.50f, .94f, 1.f)
                                        : (bHere ? FLinearColor(1.f, .83f, .47f) : FLinearColor(.81f, .84f, .91f)));
        StationLabels.Add(Label);
        auto* SlotWidget = Labels->AddChildToCanvas(Label);
        SlotWidget->SetAutoSize(true);
        SlotWidget->SetAlignment(FVector2D(.5, 1));
    }
}

// 暂停期间角色没有被替换。窗口重获焦点时重新读取改键结果。
void UExpeditionCampWalkWidget::ResumeWalk()
{
    Directions.Reset();
    bSuspended = false;
    SetVisibility(ESlateVisibility::Visible);
    SetUserFocus(GetOwningPlayer());
    RefreshHint();
}

// 相机随真实 Pawn 移动，标签超出可见范围时隐藏，避免盖住底部操作提示。
void UExpeditionCampWalkWidget::PositionLabels()
{
    const FVector2D Size = Labels->GetCachedGeometry().GetLocalSize();
    for (int32 I = 0; I < StationLabels.Num(); ++I)
    {
        const auto& Spot = Stations[I];
        FVector2D Point;
        const double Height = Present.Contains(Spot.Id) ? Spot.Height + 32. : 74.;
        const FVector At = ACampSanctuary::StationLocation(Spot.Id) + FVector(0, 0, Height);
        const bool bVisible =
            UWidgetLayoutLibrary::ProjectWorldLocationToWidgetPosition(GetOwningPlayer(), At, Point, true) &&
            Point.X >= 70 && Point.X <= Size.X - 70 && Point.Y > 0 && Point.Y < Size.Y - 76;
        auto* Label = StationLabels[I].Get();
        Label->SetVisibility(bVisible ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
        if (bVisible)
        {
            // 获救后双行线索变为单行姓名。按真实文本高度留白，避免放大 UI 后隐藏远端锻造师。
            Point.Y = FMath::Max(Point.Y, Label->GetDesiredSize().Y + 6.);
            CastChecked<UCanvasPanelSlot>(Label->Slot)->SetPosition(Point);
        }
    }
}

// 送入原生移动组件。走路、加速、转向、碰撞、动画以及联机纠偏均由实际角色执行。
void UExpeditionCampWalkWidget::NativeTick(const FGeometry& Geometry, float Delta)
{
    Super::NativeTick(Geometry, Delta);
    if (bSuspended)
    {
        return;
    }
    const auto* Game = GetGameInstance<UMyGameInstance>();
    if (!Game || Game->SelectedCharacterId != Character)
    {
        Leave();
        return;
    }
    auto* PC = GetOwningPlayer();
    auto* Hero = PC ? PC->GetPawn<ADungeonPlayerCharacter>() : nullptr;
    const auto* State = PC ? PC->GetPlayerState<AMyPlayerState>() : nullptr;
    if (!Hero || !Hero->IsLocallyControlled() || !Hero->HasActorBegunPlay() || !State ||
        Hero->GetPlayerState() != State || State->Profession == EPlayerProfession::Unselected)
    {
        return;
    }
    if (FramedPawn.Get() != Hero)
    {
        ACampSanctuary::ConfigureHero(*Hero);
        CampAppearance::ApplyLocal(*PC);
        PC->SetViewTarget(Hero);
        FramedPawn = Hero;
    }
    const FVector Direction(Directions.Contains(EKeys::W) - Directions.Contains(EKeys::S),
                            Directions.Contains(EKeys::D) - Directions.Contains(EKeys::A), 0);
    if (!Direction.IsNearlyZero())
    {
        Hero->AddMovementInput(Direction.GetSafeNormal2D());
    }
    ACampSanctuary::FrameHero(*Hero);
    PositionLabels();
    const FName Station = ACampSanctuary::NearestStation(Hero->GetActorLocation());
    if (Station != Nearest)
    {
        Nearest = Station;
        RefreshHint();
    }
}

// 入口根据离线、已组队和未找回状态给出当前可执行的动作。
void UExpeditionCampWalkWidget::RefreshHint()
{
    if (Nearest.IsNone())
    {
        Hint->SetText(
            FText::Format(NSLOCTEXT("CampWalk", "Arrival", "{0} / {1} / {2} / {3} 移动　靠近中央星盘{4}　Esc · {5}"),
                          UExpeditionLocalSettings::GetGameplayKey(EKeys::W).GetDisplayName(),
                          UExpeditionLocalSettings::GetGameplayKey(EKeys::A).GetDisplayName(),
                          UExpeditionLocalSettings::GetGameplayKey(EKeys::S).GetDisplayName(),
                          UExpeditionLocalSettings::GetGameplayKey(EKeys::D).GetDisplayName(),
                          FText::FromString(bLobbyVisit ? TEXT("查看队伍") : TEXT("出征或组队")),
                          FText::FromString(bLobbyVisit ? TEXT("大厅") : TEXT("整备"))));
        return;
    }
    const TCHAR* Text =
        Present.Contains(Nearest) ? TEXT("按 {Interact} 与居民交谈。") : TEXT("按 {Interact} 查看救援线索。");
    if (Nearest == TEXT("Departure"))
    {
        Text = bLobbyVisit ? TEXT("按 {Interact} 返回房间大厅，查看队伍与准备状态。")
                           : TEXT("按 {Interact} 启动星盘　单人远征 · 创建房间 · 加入房间");
    }
    else if (Nearest == TEXT("Courier"))
    {
        Text = bLobbyVisit ? TEXT("按 {Interact} 请信使犬送来远征手册。整备请在组队前完成。")
                           : TEXT("按 {Interact} 查看委托、兑换印记或整理仓库。");
    }
    Hint->SetText(UExpeditionLocalSettings::FormatInteractionText(FText::FromString(Text)));
}

// 焦点丢失、Pawn 复制未就绪或刚离开岗位均不沿用上一帧的可交互对象。
void UExpeditionCampWalkWidget::Interact()
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    const auto* Hero = GetOwningPlayerPawn();
    if (!Game || Game->SelectedCharacterId != Character || bSuspended || !Hero || FramedPawn.Get() != Hero ||
        !Hero->IsLocallyControlled())
    {
        return;
    }
    const FName Id = ACampSanctuary::NearestStation(Hero->GetActorLocation());
    if (!Id.IsNone())
    {
        bSuspended = true;
        Directions.Reset();
        OnDestination.ExecuteIfBound(Id);
    }
}

// 通知营地菜单回到原整备流程。
void UExpeditionCampWalkWidget::Leave()
{
    Directions.Reset();
    OnDestination.ExecuteIfBound(NAME_None);
}

// 单次按键打开岗位；自动重复只维持移动方向。
FReply UExpeditionCampWalkWidget::NativeOnKeyDown(const FGeometry& Geometry, const FKeyEvent& Event)
{
    const FKey Key = Event.GetKey();
    const FKey Direction = GetDirection(Key);
    if (Direction.IsValid())
    {
        Directions.Add(Direction);
        return FReply::Handled();
    }
    if (Key == EKeys::Escape || Key == UExpeditionLocalSettings::GetInteractionKey())
    {
        if (!Event.IsRepeat())
        {
            if (Key == EKeys::Escape)
            {
                Leave();
            }
            else
            {
                Interact();
            }
        }
        return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry, Event);
}

// 独立释放一个方向，保留同时按住的其他方向。
FReply UExpeditionCampWalkWidget::NativeOnKeyUp(const FGeometry& Geometry, const FKeyEvent& Event)
{
    const FKey Direction = GetDirection(Event.GetKey());
    if (Direction.IsValid())
    {
        Directions.Remove(Direction);
        return FReply::Handled();
    }
    return Super::NativeOnKeyUp(Geometry, Event);
}

// 窗口或菜单切换可能吞掉松键事件，离开焦点时清空按键。
void UExpeditionCampWalkWidget::NativeOnFocusLost(const FFocusEvent& Event)
{
    Directions.Reset();
    Super::NativeOnFocusLost(Event);
}

// 点击营地只恢复键盘焦点，位移始终来自键盘。
FReply UExpeditionCampWalkWidget::NativeOnMouseButtonDown(const FGeometry&, const FPointerEvent&)
{
    SetUserFocus(GetOwningPlayer());
    return FReply::Handled();
}

// 移除图层不影响实际玩家、居民和关卡碰撞。
void UExpeditionCampWalkWidget::NativeDestruct()
{
    Directions.Reset();
    FramedPawn.Reset();
    Super::NativeDestruct();
}
