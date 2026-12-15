/** 主要调用链：RoomSubsystem开发探针调用 -> 读取显式RoomProbe启动参数 -> 消费递增编号的命令JSON -> UI委托/旅行 -> 输出联机状态。 */
// Explicit opt-in development-only harness for testing actual UI delegates in separate LAN processes.
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionCombatPerformanceProbe.h"
#include "ExpeditionDodgeProbe.h"
#include "ExpeditionEconomyProbe.h"
#include "ExpeditionFireBoltProbe.h"
#include "ExpeditionGuardianProbe.h"
#include "ExpeditionMassCombatProbe.h"
#include "ExpeditionPublishProbe.h"
#include "ExpeditionRouteProbe.h"
#include "ExpeditionStanderCombatProbe.h"
#include "Online/RoomSubsystem.h"
#include "Online/RoomLobby.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "Roguelike/DungeonRunWidget.h"
#include "Roguelike/ExpeditionDeparture.h"
#include "Roguelike/ExpeditionSession.h"
#include "UI/Widget/RoomMenuWidget.h"
#include "UI/Widget/ExpeditionCampWalkWidget.h"
#include "Camp/CampSanctuary.h"
#include "Components/Viewport.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Widgets/SWidget.h"
#include "UI/Widget/CharacterMenuWidget.h"
#include "UI/HUD/LoadScreenHUD.h"
#include "UI/Widget/LoadScreenWidget.h"
#include "UI/HUD/MyHUD.h"
#include "UI/ViewModel/MVVM_LoadScreen.h"
#include "UI/ViewModel/MVVM_LoadSlot.h"
#include "Game/MyGameModeBase.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/CampWorkshop.h"
#include "Backpack/BackpackComponent.h"
#include "Backpack/ItemDefinition.h"
#include "Player/MyPlayerController.h"
#include "Player/MyPlayerState.h"
#include "Character/StanderPlayer.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "AbilitySystem/MyAbilitySystemComponent.h"
#include "AbilitySystem/Ability/MyFireBolt.h"
#include "AbilitySystem/Unified/AbilityGraphDefinition.h"
#include "AbilitySystem/Unified/AbilityRuntimeModifierTemplates.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeComponent.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeDeveloperComponent.h"
#include "AbilitySystem/Unified/Nodes/AbilityInputDamageNode.h"
#include "AbilitySystem/Unified/Nodes/AbilityNativeProjectileParameterNodes.h"
#include "AbilitySystem/Unified/Nodes/AbilityPropagationNodes.h"
#include "MyGameplayTags.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "EngineUtils.h"
#include "Blueprint/WidgetTree.h"
#include "Blueprint/WidgetLayoutLibrary.h"
#include "Blueprint/SlateBlueprintLibrary.h"
#include "Containers/Ticker.h"
#include "Components/WidgetSwitcher.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/PanelWidget.h"
#include "Components/ScrollBox.h"
#include "Components/Button.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/TextBlock.h"
#include "GameFramework/PlayerState.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/GameUserSettings.h"
#include "Game/VerifiedLocalSave.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/GameViewportClient.h"
#include "Engine/NetDriver.h"
#include "Engine/UserInterfaceSettings.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "Scalability.h"
#include "Misc/SecureHash.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMemory.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/UObjectArray.h"
#include "UObject/UObjectIterator.h"

namespace
{
    // 只供显式启动的隔离网络用例使用。在引擎真正开始无缝换层时验证已落盘意图并退出测试房主。
    bool ArmNetworkTravelExit(APlayerController& Local, const FString& Folder, const FString& Role, FString& Error)
    {
        auto* World = Local.GetWorld();
        const auto* Run = ADungeonRunDirector::Find(World);
        if (!Local.IsLocalController() || Local.GetNetMode() != NM_ListenServer || !Run ||
            Run->ExpeditionFloor != 1 || !Run->ExpeditionId.IsValid())
        {
            Error = TEXT("Expected the isolated LAN host on the expedition's first floor");
            return false;
        }

        static FDelegateHandle Hook;
        if (Hook.IsValid())
        {
            FWorldDelegates::OnSeamlessTravelStart.Remove(Hook);
        }
        const FGuid Expedition = Run->ExpeditionId;
        const FString Marker = FPaths::Combine(Folder, Role + TEXT("-travel-interruption.json"));
        Hook = FWorldDelegates::OnSeamlessTravelStart.AddWeakLambda(&Local,
            [Source = TWeakObjectPtr<UWorld>(World), Expedition, Marker](UWorld* TravelingWorld, const FString& Map)
            {
                if (Source.Get() != TravelingWorld || Map != ExpeditionDeparture::MapPackage)
                {
                    return;
                }
                const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Expedition);
                if (!Journal || Journal->DestinationFloor != 2 || Journal->Outcome != EExpeditionOutcome::Active)
                {
                    UE_LOG(LogTemp, Warning, TEXT("Network probe did not find the committed floor at travel start"));
                    return;
                }
                const auto Travel = MakeShared<FJsonObject>();
                Travel->SetStringField(TEXT("expedition"), Expedition.ToString());
                Travel->SetStringField(TEXT("source_room"), Journal->Floor.SafeRoom.ToString());
                Travel->SetNumberField(TEXT("source_revision"), Journal->Floor.Revision);
                Travel->SetNumberField(TEXT("destination_floor"), Journal->DestinationFloor);
                Travel->SetNumberField(TEXT("destination_seed"), Journal->DestinationSeed);
                FString Json;
                if (FJsonSerializer::Serialize(Travel, TJsonWriterFactory<>::Create(&Json)) &&
                    FFileHelper::SaveStringToFile(Json, *Marker, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
                {
                    FPlatformMisc::RequestExitWithStatus(true, 86, TEXT("RoomProbeSeamlessTravelStart"));
                }
                FWorldDelegates::OnSeamlessTravelStart.Remove(Hook);
                Hook.Reset();
            });
        return true;
    }

#if DO_ENABLE_NET_TEST
    // 从实际游戏 NetDriver 读取生效的包配置。玩家 Ping 是独立观测值，包含帧调度等开销。
    void WriteNetworkReadback(const APlayerController& Player, FJsonObject& State)
    {
        const auto* Driver = Player.GetWorld()->GetNetDriver();
        if (!Driver)
        {
            return;
        }
        const FPacketSimulationSettings& Profile = Driver->PacketSimulationSettings;
        const auto Network = MakeShared<FJsonObject>();
        Network->SetNumberField(TEXT("outgoing_lag_ms"), Profile.PktLag);
        Network->SetNumberField(TEXT("outgoing_lag_variance_ms"), Profile.PktLagVariance);
        Network->SetNumberField(TEXT("outgoing_loss_percent"), Profile.PktLoss);
        Network->SetNumberField(TEXT("incoming_lag_min_ms"), Profile.PktIncomingLagMin);
        Network->SetNumberField(TEXT("incoming_lag_max_ms"), Profile.PktIncomingLagMax);
        Network->SetNumberField(TEXT("incoming_loss_percent"), Profile.PktIncomingLoss);
        if (const auto* PlayerState = Player.GetPlayerState<APlayerState>())
        {
            Network->SetNumberField(TEXT("local_player_ping_ms"), PlayerState->GetPingInMilliseconds());
        }
        State.SetObjectField(TEXT("network_emulation"), Network);
    }
#endif

    // 只在显式采样时统计当前世界和进程。弱引用可识别已采样的旧地下城世界，不阻止自然回收。
    void SampleTransitionMemory(UWorld& World, FJsonObject& Result)
    {
        static TSet<TWeakObjectPtr<UWorld>> SampledDungeonWorlds;
        for (auto It = SampledDungeonWorlds.CreateIterator(); It; ++It)
        {
            if (!It->IsValid())
            {
                It.RemoveCurrent();
            }
        }
        if (World.GetMapName() == TEXT("L_RoguelikeRun"))
        {
            SampledDungeonWorlds.Add(&World);
        }

        int32 ActorCount = 0;
        for (TActorIterator<AActor> It(&World); It; ++It)
        {
            ++ActorCount;
        }
        const FPlatformMemoryStats Stats = FPlatformMemory::GetStats();
        Result.SetNumberField(TEXT("physical_bytes"), Stats.UsedPhysical);
        Result.SetNumberField(TEXT("peak_physical_bytes"), Stats.PeakUsedPhysical);
        Result.SetNumberField(TEXT("virtual_bytes"), Stats.UsedVirtual);
        Result.SetNumberField(TEXT("uobject_slots_in_use"), GUObjectArray.GetObjectArrayNumMinusAvailable());
        Result.SetNumberField(TEXT("world_actors"), ActorCount);
        Result.SetNumberField(TEXT("dungeon_worlds"), SampledDungeonWorlds.Num());
    }

#if CSV_PROFILER
    /** 只给隔离的开发包启动采样，原始逐帧列和落盘由 UE CSV Profiler 管理。 */
    struct FRoomPerformanceCapture
    {
        TWeakObjectPtr<UWorld> World;
        TSharedFuture<FString> File;
        TSharedPtr<FJsonObject> Settings;
        double StopAt = 0;
        bool bWorldChanged = false;

        bool Configure(const APlayerController& Player)
        {
            auto* UserSettings = UGameUserSettings::GetGameUserSettings();
            const FVector2D Viewport = UWidgetLayoutLibrary::GetViewportSize(&Player);
            if (!UserSettings || Viewport != FVector2D(1920, 1080))
            {
                return false;
            }
            UserSettings->SetOverallScalabilityLevel(2);
            UserSettings->SetResolutionScaleValueEx(100.f);
            UserSettings->SetDynamicResolutionEnabled(false);
            UserSettings->SetVSyncEnabled(false);
            UserSettings->SetFrameRateLimit(0.f);
            UserSettings->ApplyNonResolutionSettings();

            // UE 的整档读取兼查预设渲染比例。先覆写期望比例，再校验实际各项档位。
            Scalability::FQualityLevels ExpectedQuality;
            ExpectedQuality.SetFromSingleQualityLevel(2);
            ExpectedQuality.ResolutionQuality = 100.f;
            const Scalability::FQualityLevels ActualQuality = Scalability::GetQualityLevels();
            Settings = MakeShared<FJsonObject>();
            Settings->SetNumberField(TEXT("width"), Viewport.X);
            Settings->SetNumberField(TEXT("height"), Viewport.Y);
            Settings->SetNumberField(TEXT("quality"), ActualQuality == ExpectedQuality ? 2 : INDEX_NONE);
            Settings->SetNumberField(TEXT("resolution_scale"), ActualQuality.ResolutionQuality);
            Settings->SetNumberField(TEXT("fps_cap"), UserSettings->GetFrameRateLimit());
            Settings->SetBoolField(TEXT("vsync"), UserSettings->IsVSyncEnabled());
            return true;
        }

        bool Start(UWorld& CurrentWorld, const FString& Folder, const FString& Role)
        {
            if (!Settings || StopAt > 0 || File.IsValid() || FCsvProfiler::IsCapturing())
            {
                return false;
            }
            World = &CurrentWorld;
            // 给 CSV 起止各留余量，最终仍根据实测帧时合计校验 60 秒门槛。
            StopAt = FPlatformTime::Seconds() + 64;
            FCsvProfiler::Get()->BeginCapture(-1, Folder, Role + TEXT("-raw.csv"));
            return true;
        }

        void Write(UWorld& CurrentWorld, FJsonObject& State)
        {
            if (StopAt > 0 && (World.Get() != &CurrentWorld || FPlatformTime::Seconds() >= StopAt))
            {
                bWorldChanged = World.Get() != &CurrentWorld;
                StopAt = 0;
                File = FCsvProfiler::Get()->EndCapture();
            }
            if (Settings)
            {
                State.SetObjectField(TEXT("perf_settings"), Settings);
            }
            if (File.IsValid() && File.IsReady())
            {
                const FString& Path = File.Get();
                if (bWorldChanged || Path.IsEmpty())
                {
                    State.SetStringField(TEXT("perf_error"), TEXT("Capture world changed or CSV export failed"));
                }
                else
                {
                    State.SetStringField(TEXT("perf_csv"), Path);
                }
            }
        }
    };
#endif

    // 只接受隔离运行目录中的角色档。在打包程序中报告仍留在本次测试目录。
    FString ColdStartReportFolder(const FString& Run, bool bRecovery)
    {
        FString UserDir;
        if (!FParse::Param(FCommandLine::Get(), TEXT("SaveToUserDir")) ||
            !FParse::Value(FCommandLine::Get(), TEXT("UserDir="), UserDir) || FPaths::IsRelative(UserDir))
        {
            return {};
        }
        FPaths::NormalizeDirectoryName(UserDir);
        FString ProjectUserDir = FPaths::ProjectUserDir();
        FPaths::NormalizeDirectoryName(ProjectUserDir);
        const FString Folder = FPaths::GetPath(UserDir);
        const FString UserName = FPaths::GetCleanFilename(UserDir);
        const bool bIsolated = bRecovery ? (UserName == TEXT("User-host") || UserName == TEXT("User-guest"))
                                        : UserName == TEXT("User-solo");
        if (!bIsolated || FPaths::GetCleanFilename(Folder) != Run ||
            !FPaths::IsSamePath(UserDir, ProjectUserDir))
        {
            return {};
        }
        return Folder;
    }

    // 调用普通新建或重新选档的入口。已存在的档只读，防止续局测试意外重建角色。
    bool OpenColdStartCharacter(APlayerController& Controller, bool bCreate, const FString& Name, const FString& Profession)
    {
        auto* HUD = Cast<ALoadScreenHUD>(Controller.GetHUD());
        auto* Model = HUD ? HUD->LoadScreenViewModel.Get() : nullptr;
        if (!Model)
        {
            return false;
        }

        const auto* Slot = Model->GetLoadSlotViewModelByIndex(0);
        const bool bExists = FVerifiedLocalSave::DoesSaveGameExist(Slot->GetLoadSlotName(), Slot->SlotIndex);
        if (bCreate)
        {
            if (bExists || (Profession != TEXT("Mage") && Profession != TEXT("Stander")))
            {
                return false;
            }
            Model->NewSlotButtonPressed(0, Name);
            return Model->ConfirmNewSlotProfession(
                Profession == TEXT("Stander") ? EPlayerProfession::Stander : EPlayerProfession::Mage);
        }
        if (!bExists || Slot->SlotStatus != Taken)
        {
            return false;
        }
        Model->SelectSlotButtonPressed(0);
        Model->PlayButtonPressed();
        return true;
    }

    // 判定按钮和所有布局父容器都可见，避免测试绕过折叠的继续或确认按钮。
    bool IsColdStartButtonAvailable(const UButton* Button)
    {
        if (!Button || !Button->GetIsEnabled())
        {
            return false;
        }
        for (const UWidget* Entry = Button; Entry; Entry = Entry->GetParent())
        {
            if (!Entry->IsVisible())
            {
                return false;
            }
        }
        return true;
    }

    // 仅检查当前控制器的透明交互层，排除切换到居民页面后暂时隐藏的控件。
    UExpeditionCampWalkWidget* VisibleCampWalk(URoomMenuWidget* Menu, const APlayerController& Controller)
    {
        const auto* Panel = Menu && Menu->GetOwningPlayer() == &Controller ? Cast<UPanelWidget>(Menu->GetRootWidget())
                                                                          : nullptr;
        if (Panel)
        {
            for (int32 Index = 0; Index < Panel->GetChildrenCount(); ++Index)
            {
                auto* Walk = Cast<UExpeditionCampWalkWidget>(Panel->GetChildAt(Index));
                if (Walk && Walk->IsVisible() && Walk->GetIsEnabled() && Walk->GetOwningPlayer() == &Controller)
                {
                    return Walk;
                }
            }
        }
        return nullptr;
    }

    // 在真实世界检查占有、职业、移动和独立玩家数量。禁止把菜单模型当作移动中的角色。
    void ReadSanctuary(APlayerController& PC, URoomMenuWidget* Menu, FJsonObject& Out)
    {
        if (!PC.IsA<ACampSanctuaryController>() && !PC.IsA<ARoomLobbyController>())
        {
            return;
        }
        auto Result = MakeShared<FJsonObject>();
        const auto* Walk = VisibleCampWalk(Menu, PC);
        auto* Hero = PC.GetPawn<ADungeonPlayerCharacter>();
        auto* PS = PC.GetPlayerState<AMyPlayerState>();
        int32 Count = 0;
        for (TActorIterator<ADungeonPlayerCharacter> It(PC.GetWorld()); It; ++It)
        {
            ++Count;
            // 大厅上限为两人。由另一端的世界取样验证远端移动，不能只看本机预测位置。
            if (*It != Hero)
            {
                const FVector Peer = It->GetActorLocation();
                Result->SetNumberField(TEXT("peer_x"), Peer.X);
                Result->SetNumberField(TEXT("peer_y"), Peer.Y);
                Result->SetStringField(TEXT("peer_pawn"), It->GetClass()->GetPathName());
            }
        }
        bool bPreview = false;
        for (TObjectIterator<UViewport> It; It; ++It)
        {
            if (It->GetWorld() == PC.GetWorld() && It->IsVisible())
            {
                bPreview = true;
                break;
            }
        }
        Result->SetBoolField(TEXT("walking"), Walk != nullptr);
        Result->SetBoolField(TEXT("focused"), Walk && Walk->HasUserFocus(&PC));
        Result->SetBoolField(TEXT("legacy_preview"), bPreview);
        // 仅在居民网格实际创建后才会标记，避免把空工位的线索当成已回营的居民。
        TArray<TSharedPtr<FJsonValue>> Residents;
        for (TActorIterator<ACampSanctuary> Stage(PC.GetWorld()); Stage; ++Stage)
        {
            for (const FName Tag : Stage->Tags)
            {
                FString Resident = Tag.ToString();
                if (Resident.RemoveFromStart(TEXT("Resident_")))
                {
                    Residents.Add(MakeShared<FJsonValueString>(Resident));
                }
            }
        }
        Result->SetArrayField(TEXT("residents"), Residents);
        Result->SetNumberField(TEXT("players"), Count);
        Result->SetBoolField(TEXT("owned"), Hero && Hero->IsLocallyControlled() && Hero->GetController() == &PC && PS &&
                                                Hero->GetPlayerState() == PS &&
                                                Hero->GetClass() == ACampSanctuary::ResolveHero(PS->Profession));
        if (Hero)
        {
            const FVector At = Hero->GetActorLocation();
            Result->SetStringField(TEXT("pawn"), Hero->GetClass()->GetPathName());
            Result->SetNumberField(TEXT("pawn_id"), Hero->GetUniqueID());
            Result->SetNumberField(TEXT("x"), At.X);
            Result->SetNumberField(TEXT("y"), At.Y);
            Result->SetNumberField(TEXT("z"), At.Z);
            Result->SetBoolField(TEXT("moving"), Hero->GetVelocity().SizeSquared2D() > 1.);
            Result->SetStringField(TEXT("station"), ACampSanctuary::NearestStation(At).ToString());
        }
        Out.SetObjectField(TEXT("sanctuary"), Result);
    }

    // 按控件键位送入有限按键，由实际 Pawn 与世界碰撞决定是否能到达交互范围。
    bool SendCampWalkKey(UExpeditionCampWalkWidget* Walk, const FString& Action)
    {
        const auto Slate = Walk ? Walk->GetCachedWidget() : nullptr;
        if (!Slate.IsValid())
        {
            return false;
        }
        FKey Key;
        if (Action == TEXT("forward_down") || Action == TEXT("forward_up"))
        {
            Key = UExpeditionLocalSettings::GetGameplayKey(EKeys::W);
        }
        else if (Action == TEXT("back_down") || Action == TEXT("back_up"))
        {
            Key = UExpeditionLocalSettings::GetGameplayKey(EKeys::S);
        }
        else if (Action == TEXT("right_down") || Action == TEXT("right_up"))
        {
            Key = UExpeditionLocalSettings::GetGameplayKey(EKeys::D);
        }
        else if (Action == TEXT("left_down") || Action == TEXT("left_up"))
        {
            Key = UExpeditionLocalSettings::GetGameplayKey(EKeys::A);
        }
        else if (Action == TEXT("interact"))
        {
            Key = UExpeditionLocalSettings::GetInteractionKey();
        }
        else if (Action == TEXT("leave"))
        {
            Key = EKeys::Escape;
        }
        else
        {
            return false;
        }
        const FKeyEvent Event(Key, FModifierKeysState(), 0u, false, 0, 0);
        const FGeometry Geometry = Walk->GetCachedGeometry();
        return Action.EndsWith(TEXT("_up")) ? Slate->OnKeyUp(Geometry, Event).IsEventHandled()
                                            : Slate->OnKeyDown(Geometry, Event).IsEventHandled();
    }

    /** 只从所属玩家当前可操作的 HUD 中取真实按钮。 */
    UDungeonRunWidget* FindLocalRunWidget(const APlayerController& Controller)
    {
        for (TObjectIterator<UDungeonRunWidget> It; It; ++It)
        {
            if (It->GetOwningPlayer() == &Controller && It->IsInViewport() && It->IsVisible())
            {
                return *It;
            }
        }
        return nullptr;
    }

    UButton* FindColdStartRunButton(const APlayerController& Controller, const FString& Name)
    {
        const auto* Widget = FindLocalRunWidget(Controller);
        auto* Button = Widget ? Cast<UButton>(Widget->GetWidgetFromName(FName(*Name))) : nullptr;
        return IsColdStartButtonAvailable(Button) ? Button : nullptr;
    }

    // 在隔离测试进程里设置实际游戏 UI 的 DPI 值，不写入用户或项目配置。
    void SetLayoutProbeScale(const APlayerController& Controller, float TargetScale)
    {
        const FVector2D Size = UWidgetLayoutLibrary::GetViewportSize(&Controller);
        if (Size.X <= 0 || Size.Y <= 0)
        {
            return;
        }
        auto* Settings = GetMutableDefault<UUserInterfaceSettings>();
        const FIntPoint Pixels(FMath::RoundToInt(Size.X), FMath::RoundToInt(Size.Y));
        const float CurrentScale = Settings->GetDPIScaleBasedOnSize(Pixels);
        Settings->ApplicationScale *= TargetScale / CurrentScale;
    }

    // 使用 Slate 的视口像素坐标，包含 DPI 和 ScaleBox，避免把本地逻辑尺寸当作屏幕尺寸。
    FBox2D LayoutBounds(const UWidget& Widget)
    {
        const FGeometry& Geometry = Widget.GetCachedGeometry();
        FVector2D TopLeft, BottomRight, ViewportPosition;
        USlateBlueprintLibrary::LocalToViewport(&Widget, Geometry, FVector2D::ZeroVector, TopLeft, ViewportPosition);
        USlateBlueprintLibrary::LocalToViewport(&Widget, Geometry, Geometry.GetLocalSize(), BottomRight, ViewportPosition);
        return FBox2D(TopLeft, BottomRight);
    }

    // 额外与实际滚动视口求交，已滚出视口的按钮即使 Visibility 为 Visible 也判为不可见。
    TSharedRef<FJsonObject> DescribeLayout(const UWidget& Widget)
    {
        auto Result = MakeShared<FJsonObject>();
        const FBox2D Box = LayoutBounds(Widget);
        FBox2D Clip(FVector2D::ZeroVector, UWidgetLayoutLibrary::GetViewportSize(&Widget));
        bool bShown = Widget.IsVisible() && Box.GetSize().GetMin() > 1.0;
        for (const UWidget* Ancestor = Widget.GetParent(), *Child = &Widget; Ancestor;
             Child = Ancestor, Ancestor = Ancestor->GetParent())
        {
            bShown &= Ancestor->IsVisible();
            if (const auto* Switcher = Cast<UWidgetSwitcher>(Ancestor))
            {
                bShown &= Switcher->GetActiveWidget() == Child;
            }
            if (Ancestor->IsA<UScrollBox>() || Ancestor->GetClipping() == EWidgetClipping::ClipToBounds)
            {
                const FBox2D Bounds = LayoutBounds(*Ancestor);
                Clip.Min = FVector2D(FMath::Max(Clip.Min.X, Bounds.Min.X), FMath::Max(Clip.Min.Y, Bounds.Min.Y));
                Clip.Max = FVector2D(FMath::Min(Clip.Max.X, Bounds.Max.X), FMath::Min(Clip.Max.Y, Bounds.Max.Y));
            }
        }
        constexpr double PixelTolerance = 1.0;
        const bool bFits = bShown && Box.Min.X >= Clip.Min.X - PixelTolerance && Box.Min.Y >= Clip.Min.Y - PixelTolerance &&
            Box.Max.X <= Clip.Max.X + PixelTolerance && Box.Max.Y <= Clip.Max.Y + PixelTolerance;
        Result->SetBoolField(TEXT("fits"), bFits);
        Result->SetArrayField(TEXT("pixels"), {
            MakeShared<FJsonValueNumber>(Box.Min.X), MakeShared<FJsonValueNumber>(Box.Min.Y),
            MakeShared<FJsonValueNumber>(Box.Max.X), MakeShared<FJsonValueNumber>(Box.Max.Y)});
        if (const auto* Text = Cast<UTextBlock>(&Widget))
        {
            Result->SetStringField(TEXT("text"), Text->GetText().ToString());
        }
        if (const auto* Slot = Cast<UCanvasPanelSlot>(Widget.Slot))
        {
            const FAnchors Anchors = Slot->GetAnchors();
            const FVector2D Alignment = Slot->GetAlignment();
            const FMargin Offsets = Slot->GetOffsets();
            Result->SetArrayField(TEXT("canvas_slot"), {
                MakeShared<FJsonValueNumber>(Anchors.Minimum.X), MakeShared<FJsonValueNumber>(Anchors.Minimum.Y),
                MakeShared<FJsonValueNumber>(Anchors.Maximum.X), MakeShared<FJsonValueNumber>(Anchors.Maximum.Y),
                MakeShared<FJsonValueNumber>(Alignment.X), MakeShared<FJsonValueNumber>(Alignment.Y),
                MakeShared<FJsonValueNumber>(Offsets.Left), MakeShared<FJsonValueNumber>(Offsets.Top),
                MakeShared<FJsonValueNumber>(Offsets.Right), MakeShared<FJsonValueNumber>(Offsets.Bottom)});
        }
        return Result;
    }

    // 隔离冷启动 → 选档页可见的只读入口 → 实际 UMG 委托。禁止通过此操作点击删除或进入角色。
    bool ClickSaveInspectionButton(const APlayerController& Controller, const FString& Name)
    {
        if (Name != TEXT("SaveInspectionButton") && Name != TEXT("InspectSaveSlot0") &&
            Name != TEXT("InspectSaveSlot1") && Name != TEXT("InspectSaveSlot2") && Name != TEXT("CloseSaveInspection"))
        {
            return false;
        }
        const auto* HUD = Cast<ALoadScreenHUD>(Controller.GetHUD());
        const auto* Screen = HUD ? HUD->LoadScreenWidget.Get() : nullptr;
        if (!Screen || !Screen->IsInViewport() || !Screen->IsVisible())
        {
            return false;
        }
        auto* Button = Cast<UButton>(Screen->GetWidgetFromName(FName(*Name)));
        if (!IsColdStartButtonAvailable(Button) || !DescribeLayout(*Button)->GetBoolField(TEXT("fits")))
        {
            return false;
        }
        Button->OnClicked.Broadcast();
        return true;
    }

    // 隔离经济探针 → 读取当前工房清单 → 按两件实例和图样选择真实下拉框。制作仍由确认按钮触发。
    bool SelectForgeInputs(URoomMenuWidget* Menu, const FString& Value, FJsonObject& Result)
    {
        const auto* Game = Menu ? Menu->GetGameInstance<UMyGameInstance>() : nullptr;
        TArray<FString> Keys;
        Value.ParseIntoArray(Keys, TEXT(","), false);
        FGuid First;
        FGuid Second;
        FCampForgeView Forge;
        FText Failure;
        if (!Game || Keys.Num() != 3 || !FGuid::Parse(Keys[0], First) || !FGuid::Parse(Keys[1], Second) ||
            First == Second || !CampWorkshop::ReadForge(*Game, Forge, Failure))
        {
            return false;
        }
        const auto Select = [Menu, &Result](const TCHAR* Name, const FString& Label)
        {
            auto* Box = Cast<UComboBoxString>(Menu->GetWidgetFromName(FName(Name)));
            if (!Box || !Box->GetIsEnabled() || !DescribeLayout(*Box)->GetBoolField(TEXT("fits")) ||
                Box->FindOptionIndex(Label) == INDEX_NONE)
            {
                return false;
            }
            Box->SetSelectedOption(Label);
            Result.SetStringField(Name, Box->GetSelectedOption());
            return Box->GetSelectedOption() == Label;
        };
        const auto SelectSample = [&Forge, &Select](const TCHAR* Name, FGuid Id)
        {
            const auto* Material = Forge.Materials.FindByPredicate(
                [Id](const FCampForgeItem& Item)
                {
                    return Item.Instance == Id;
                });
            return Material && Select(Name, Material->Name);
        };
        const int32 Index = Forge.Patterns.IndexOfByKey(FPrimaryAssetId(TEXT("BackpackItem"), FName(*Keys[2])));
        return Forge.PatternNames.IsValidIndex(Index) && SelectSample(TEXT("FirstMaterial"), First) &&
               SelectSample(TEXT("SecondMaterial"), Second) && Select(TEXT("ForgePattern"), Forge.PatternNames[Index]);
    }

    // 底部入口是独立的 UUserWidget。支持按“入口/子控件”读取真实按钮或标签。
    UWidget* FindOverlayLayoutWidget(const AMyHUD& HUD, const FString& Name)
    {
        if (!HUD.OverlayWidget)
        {
            return nullptr;
        }
        FString Container, Child;
        if (Name.Split(TEXT("/"), &Container, &Child))
        {
            const auto* Nested = Cast<UUserWidget>(HUD.OverlayWidget->GetWidgetFromName(FName(*Container)));
            return Nested ? Nested->GetWidgetFromName(FName(*Child)) : nullptr;
        }
        return HUD.OverlayWidget->GetWidgetFromName(FName(*Name));
    }

    // 首领预警可能短于网络探针的轮询周期，测试在同一世界逐帧寻找一次实际可见的提示。
    struct FLayoutWarningTrace
    {
        TWeakObjectPtr<UWorld> World;
        TSharedPtr<FJsonObject> Observed;
        FString Screenshot;

        void Sample(const APlayerController& Player)
        {
            if (World.Get() != Player.GetWorld() || Observed.IsValid())
            {
                return;
            }
            const auto* Run = FindLocalRunWidget(Player);
            const auto* Alert = Run ? Cast<UTextBlock>(Run->GetWidgetFromName(TEXT("RunCombatAlert"))) : nullptr;
            if (Alert && Alert->IsVisible() && !Alert->GetText().IsEmpty())
            {
                const auto Layout = DescribeLayout(*Alert);
                if (Layout->GetBoolField(TEXT("fits")))
                {
                    Observed = Layout;
                    FScreenshotRequest::RequestScreenshot(Screenshot, true, false);
                }
            }
        }
    };

    /** 把探针点击限制在当前测试流程开放的按钮，随后广播和实际点击相同的委托。 */
    bool ClickColdStartRunButton(const APlayerController& Controller, const FString& Name,
                                 bool bFloorTravel, bool bExpeditionBuild, bool bEconomy)
    {
        const bool bGuardianService = Name == TEXT("ExtractExpedition") || Name == TEXT("DescendExpedition") ||
                                      Name == TEXT("ClaimRegionalTrophy") || Name == TEXT("PreviewExtraction");
        const bool bBuild = Name == TEXT("SafeRoomRune") || Name == TEXT("FirstProfessionBuild") ||
                            Name == TEXT("SecondProfessionBuild") || Name == TEXT("ConfirmProfessionBuild") ||
                            Name == TEXT("CancelProfessionBuild");
        const bool bEconomyService = Name == TEXT("RegionalOffer0") || Name == TEXT("RegionalOffer1") ||
                                     Name == TEXT("ResidentQuest") || Name == TEXT("AcceptGuardianQuest") ||
                                     Name == TEXT("AcceptRoomEvent0") || Name == TEXT("AcceptRoomEvent1") ||
                                     Name == TEXT("AcceptRoomEvent2") || Name == TEXT("RetryExpeditionSave");
        const bool bLeave = Name == TEXT("AskToLeaveExpedition") || Name == TEXT("ConfirmLeaveExpedition") ||
                            Name == TEXT("CancelLeaveExpedition");
        if (bLeave ||
            (bFloorTravel && bGuardianService) || (bExpeditionBuild && bBuild) || (bEconomy && bEconomyService))
        {
            if (auto* Button = FindColdStartRunButton(Controller, Name))
            {
                Button->OnClicked.Broadcast();
                return true;
            }
        }
        return false;
    }

    const FPrimaryAssetId RecoveryWeapon(TEXT("BackpackItem"), TEXT("StanderWeaponHammer"));
    const FPrimaryAssetId BuildProbeShield(TEXT("BackpackItem"), TEXT("StanderWeaponSwordShield"));

    // 只读本机角色正式库存和回执。局内另取已复制的工作背包，核对奖品留在所属玩家的存档。
    bool ObserveRegionalTrophy(APlayerController& Controller, const FString& ItemName, FJsonObject& Result,
                               FString& Error)
    {
        const auto* Game = Controller.GetGameInstance<UMyGameInstance>();
        FBackpackSnapshot Saved;
        int64 Generation = 0;
        FText Failure;
        TArray<FPrimaryAssetId> Pending;
        if (!Game || !FCharacterInventoryStore::Load(*Game, Saved, Generation, Failure, nullptr, &Pending))
        {
            Error = Failure.IsEmpty() ? TEXT("Select the isolated character before reading trophies") : Failure.ToString();
            return false;
        }

        const FPrimaryAssetId Item(TEXT("BackpackItem"), FName(*ItemName));
        const auto ReportSlots = [&Result, &Item](const TCHAR* Field, const FBackpackSnapshot& Snapshot)
        {
            TArray<TSharedPtr<FJsonValue>> Instances;
            for (const auto& Slot : Snapshot.Slots)
            {
                if (!Slot.IsEmpty() && Slot.ItemDefinitionId == Item)
                {
                    for (int32 Index = 0; Index < Slot.Quantity; ++Index)
                    {
                        Instances.Add(MakeShared<FJsonValueString>(Slot.ItemInstanceId.ToString()));
                    }
                }
            }
            Result.SetArrayField(Field, Instances);
        };
        ReportSlots(TEXT("saved"), Saved);
        if (const auto* Run = Cast<ADungeonRunController>(&Controller))
        {
            if (const auto* State = Run->GetPlayerState<AMyPlayerState>())
            {
                ReportSlots(TEXT("working"), State->ExportBackpackSnapshot());
            }
        }

        const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Failure);
        if (!Failure.IsEmpty())
        {
            Error = Failure.ToString();
            return false;
        }
        Result.SetNumberField(TEXT("generation"), Generation);
        Result.SetBoolField(TEXT("pending"), Pending.Contains(Item));
        Result.SetBoolField(TEXT("veteran"), Ticket && Ticket->CanLeadBounty());
        return true;
    }

    // 隔离房主的 stage_payout → 读取两名玩家的工作库存 → Decide，只落盘而不发客户端 RPC。
    // Quest 场景另取实际委托和元素球，复现休整房撤离决定已写入、发放前断线的边界。
    bool StageRecoveryPayout(APlayerController& Host, bool bIncludeQuests, FJsonObject& Result, FString& Error)
    {
        const auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
        auto* Session = Host.GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
        const auto* Journal = Session ? Session->Current() : nullptr;
        if (Host.GetNetMode() != NM_ListenServer || !Host.IsLocalController() || !Director ||
            !Director->bExpeditionPartyReady || Director->Phase != EDungeonRunPhase::Exploring ||
            !Journal || Journal->Expedition != Director->ExpeditionId || Journal->Outcome != EExpeditionOutcome::Active ||
            Journal->Members.Num() != 2)
        {
            Error = TEXT("Expected a live two-player expedition on the isolated listen server");
            return false;
        }

        TMap<FGuid, AMyPlayerState*> Members;
        TMap<FGuid, FExpeditionReturnRewards> Rewards;
        FGuid GuestCharacter;
        for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Controller = Cast<ADungeonRunController>(It->Get());
            auto* State = Controller ? Controller->GetPlayerState<AMyPlayerState>() : nullptr;
            if (State && Session->FindMember(Controller->GetExpeditionCharacterId()))
            {
                Members.Add(Controller->GetExpeditionCharacterId(), State);
                if (bIncludeQuests)
                {
                    // 仅使用当前权威进度，命令不能指定奖励数量。该用例不涉及首领待领物。
                    auto& Reward = Rewards.Add(Controller->GetExpeditionCharacterId());
                    Reward.QuestMask = Controller->ExpeditionQuests.Mask();
                    Reward.EventReward = Controller->ExpeditionQuests.Event.Reward();
                    Reward.Orbs = Controller->GetRuneState().AvailableOrbs();
                }
                if (!Controller->IsLocalController())
                {
                    GuestCharacter = Controller->GetExpeditionCharacterId();
                }
            }
        }
        const auto* Game = Host.GetGameInstance<UMyGameInstance>();
        auto* Guest = Members.FindRef(GuestCharacter);
        if (Members.Num() != 2 || !Game || !Members.Contains(Game->SelectedCharacterId) || !Guest ||
            Guest->Profession != EPlayerProfession::Stander)
        {
            Error = TEXT("The original host and Stander guest must both be prepared");
            return false;
        }
        auto* Backpack = Guest->GetBackpackComponent();
        if (!Backpack || Backpack->TryAddItem(RecoveryWeapon, 1).AcceptedQuantity != 1)
        {
            Error = TEXT("Could not place the real war hammer in the guest working backpack");
            return false;
        }
        TMap<FGuid, FBackpackSnapshot> Returned;
        for (const auto& Member : Members)
        {
            Returned.Add(Member.Key, Member.Value->ExportBackpackSnapshot());
        }
        const auto* Weapon = Returned.FindChecked(GuestCharacter).Slots.FindByPredicate([](const FBackpackSnapshotSlot& Slot)
        {
            return Slot.ItemDefinitionId == RecoveryWeapon && Slot.ItemInstanceId.IsValid() && Slot.Quantity == 1;
        });
        FText Failure;
        if (!Weapon || !Session->Decide(EExpeditionOutcome::Extracted, Returned, Failure, nullptr,
                                        bIncludeQuests ? &Rewards : nullptr))
        {
            Error = Failure.IsEmpty() ? TEXT("Could not identify the committed war hammer") : Failure.ToString();
            return false;
        }
        Result.SetStringField(TEXT("instance"), Weapon->ItemInstanceId.ToString());
        Result.SetStringField(TEXT("expedition"), Director->ExpeditionId.ToString());
        Result.SetStringField(TEXT("guest"), GuestCharacter.ToString());
        return true;
    }

    // 从当前角色的实际磁盘库存取证。局内另外读工作库存，核对冷启动装配是否使用同一实例。
    void ReportRecoveryWeapon(const FBackpackSnapshot& Snapshot, const FString& Prefix, FJsonObject& Result)
    {
        const auto* Bag = Snapshot.Slots.FindByPredicate([](const FBackpackSnapshotSlot& Slot)
        {
            return Slot.ItemDefinitionId == RecoveryWeapon && Slot.Quantity > 0;
        });
        const auto* Equipped = Snapshot.Equipment.FindByPredicate([](const FEquipmentSlot& Slot)
        {
            return Slot.ItemDefinitionId == RecoveryWeapon;
        });
        int32 Count = 0;
        for (const auto& Slot : Snapshot.Slots)
        {
            Count += Slot.ItemDefinitionId == RecoveryWeapon ? Slot.Quantity : 0;
        }
        for (const auto& Slot : Snapshot.Equipment)
        {
            Count += Slot.ItemDefinitionId == RecoveryWeapon ? 1 : 0;
        }
        Result.SetNumberField(Prefix + TEXT("_count"), Count);
        Result.SetBoolField(Prefix + TEXT("_equipped"), Equipped != nullptr);
        if (Equipped || Bag)
        {
            Result.SetStringField(Prefix + TEXT("_instance"),
                                  (Equipped ? Equipped->ItemInstanceId : Bag->ItemInstanceId).ToString());
        }
    }

    bool ObserveRecovery(APlayerController& Controller, const FString& Expedition, const FString& Member,
                         FJsonObject& Result, FString& Error)
    {
        const auto* Game = Controller.GetGameInstance<UMyGameInstance>();
        FBackpackSnapshot Saved;
        int64 Generation = 0;
        FText Failure;
        if (!Game || !FCharacterInventoryStore::Load(*Game, Saved, Generation, Failure))
        {
            Error = Failure.IsEmpty() ? TEXT("Select the isolated role first") : Failure.ToString();
            return false;
        }
        ReportRecoveryWeapon(Saved, TEXT("saved"), Result);
        Result.SetNumberField(TEXT("inventory_generation"), Generation);
        const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Failure);
        Result.SetBoolField(TEXT("ticket_closed"), Ticket && Ticket->bClosed);
        if (const auto* State = Controller.GetPlayerState<AMyPlayerState>())
        {
            ReportRecoveryWeapon(State->ExportBackpackSnapshot(), TEXT("working"), Result);
        }

        FGuid Run;
        FGuid Character;
        if (Controller.HasAuthority() && FGuid::Parse(Expedition, Run) && FGuid::Parse(Member, Character))
        {
            const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Run);
            const auto* Row = Journal ? Journal->Members.FindByPredicate([Character](const FExpeditionMemberRecord& Entry)
            {
                return Entry.Character == Character;
            }) : nullptr;
            Result.SetBoolField(TEXT("acknowledged"), Row && Row->bAcknowledged);
        }
        return true;
    }

    // 经现有装备请求选择工作背包中的测试武器，由装备组件完成双版本校验和技能授予。
    bool EquipProbeWeapon(APlayerController& Controller, const FPrimaryAssetId& Weapon)
    {
        auto* State = Controller.GetPlayerState<AMyPlayerState>();
        auto* Equipment = State ? State->GetEquipmentComponent() : nullptr;
        const auto* Bag = State ? State->GetBackpackComponent() : nullptr;
        const auto* Def = Bag && Bag->ItemDefinitions ? Bag->ItemDefinitions->FindDefinition(Weapon) : nullptr;
        if (!Equipment || !Def || Def->AllowedEquipmentSlots.Num() != 1)
        {
            return false;
        }
        const auto Snapshot = State->ExportBackpackSnapshot();
        const int32 Index = Snapshot.Slots.IndexOfByPredicate([&Weapon](const FBackpackSnapshotSlot& Slot)
        {
            return Slot.ItemDefinitionId == Weapon && Slot.Quantity == 1;
        });
        if (Index == INDEX_NONE)
        {
            return false;
        }
        Equipment->RequestEquip(Index, Def->AllowedEquipmentSlots.First());
        return true;
    }

    // 从正式远征记录页读取反馈，确认本轮查询得到写入错误或实际 ACK。
    FString ReadReceiptFeedback(const URoomMenuWidget* Widget)
    {
        const auto* Feedback = Widget
            ? Cast<UTextBlock>(Widget->GetWidgetFromName(TEXT("ExpeditionRecordFeedback"))) : nullptr;
        return Feedback ? Feedback->GetText().ToString() : FString();
    }
}

// 双进程测试只构造已清关的房间和局内收益。按钮、位置校验、表决与旅行均走正式流程。
struct FExpeditionFloorProbe
{
    static bool PrepareExit(APlayerController& Host, FJsonObject& Result, FString& Error)
    {
        auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
        if (!Host.IsLocalController() || Host.GetNetMode() != NM_ListenServer || !Director ||
            !Director->bExpeditionPartyReady || Director->ExpeditionFloor != 1 ||
            Director->Phase != EDungeonRunPhase::Exploring || !Director->Economy ||
            Director->Model.ActiveRoom != INDEX_NONE || Director->Model.GatheringRoom != INDEX_NONE)
        {
            Error = TEXT("Expected a ready floor-one expedition with no encounter on the isolated listen server");
            return false;
        }
        const int32 Boss = Director->Model.Rooms.IndexOfByPredicate([](const FDungeonRoomProgress& Room)
        {
            return Room.Role == EDungeonRoomRole::Boss;
        });
        if (Boss == INDEX_NONE)
        {
            Error = TEXT("Missing floor-one guardian room");
            return false;
        }
        auto& Room = Director->Model.Rooms[Boss];
        const FVector Center = Director->GetRoomCenter(Boss);
        int32 Count = 0;
        for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Member = Cast<ADungeonRunController>(It->Get());
            auto* Pawn = Member ? Cast<ACharacter>(Member->GetPawn()) : nullptr;
            auto* State = Member ? Member->GetPlayerState<AMyPlayerState>() : nullptr;
            if (!Member || !Member->GetExpeditionCharacterId().IsValid() || !Pawn || !State)
            {
                Error = TEXT("The original party is not ready");
                return false;
            }
            const bool bHost = Member == &Host;
            const FVector Destination =
                Center + FVector(bHost ? -95.0 : 95.0, 0, Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5);
            Pawn->GetCharacterMovement()->StopMovementImmediately();
            if (!Pawn->SetActorLocation(Destination, false, nullptr, ETeleportType::TeleportPhysics) ||
                !Director->Economy->CreditClear(State->GetPlayerId(), Room.RoomId, bHost ? 31 : 47))
            {
                Error = TEXT("Could not position the party and credit the isolated floor fixture");
                return false;
            }
            // 测试跳过了走路和清关，更新导演的安全位置与所属端位置，避免正常边界逻辑回退到入口。
            Director->LastSafeLocations.Add(Pawn, Destination);
            Member->ClientSetLocation(Destination, Pawn->GetActorRotation());
            Pawn->ForceNetUpdate();
            ++Count;
        }
        if (Count != 2)
        {
            Error = TEXT("The floor fixture requires two actual controllers");
            return false;
        }
        Room.bVisited = true;
        Room.Phase = EDungeonRoomPhase::Cleared;
        Director->Phase = EDungeonRunPhase::Victory;
        Director->SynchronizeState();
        Director->UpdatePlayerViews();
        Director->ForceNetUpdate();
        Result.SetStringField(TEXT("exit_room"), Room.RoomId.ToString());
        return true;
    }

    // 把客人移出出口服务半径，保留在同一房间中。导演的下一帧负责撤回旧表决。
    static bool MoveGuest(APlayerController& Host, bool bNear)
    {
        auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
        if (Host.GetNetMode() != NM_ListenServer || !Director || Director->Phase != EDungeonRunPhase::Victory)
        {
            return false;
        }
        for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Guest = Cast<ADungeonRunController>(It->Get());
            auto* Pawn = Guest && !Guest->IsLocalController() ? Cast<ACharacter>(Guest->GetPawn()) : nullptr;
            if (Pawn)
            {
                const int32 Room = Director->GetRoomIndex(Pawn->GetActorLocation());
                if (!Director->Rooms.IsValidIndex(Room) || Director->Rooms[Room].Role != EDungeonRoomRole::Boss)
                {
                    return false;
                }
                const FVector Center = Director->GetRoomCenter(Room);
                Pawn->GetCharacterMovement()->StopMovementImmediately();
                const FVector Destination(Center.X + (bNear ? 95.0 : 550.0), Center.Y, Pawn->GetActorLocation().Z);
                if (!Pawn->SetActorLocation(Destination, false, nullptr, ETeleportType::TeleportPhysics))
                {
                    return false;
                }
                Director->LastSafeLocations.Add(Pawn, Destination);
                Guest->ClientSetLocation(Destination, Pawn->GetActorRotation());
                Pawn->ForceNetUpdate();
                return true;
            }
        }
        return false;
    }

    // 用正式会话提交楼层交接，主动停在发出旅行前，供冷启动分支恢复该决定。
    static bool StageHandoff(APlayerController& Host, FJsonObject& Result, FString& Error)
    {
        auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
        if (Host.GetNetMode() != NM_ListenServer || !Director || Director->Phase != EDungeonRunPhase::Victory ||
            !Director->bExpeditionPartyReady || Director->ExpeditionFloor != 1)
        {
            Error = TEXT("Expected the isolated party at a cleared first-floor exit");
            return false;
        }
        const auto* Room = Director->Rooms.FindByPredicate([](const FDungeonRoomProgress& Entry)
        {
            return Entry.Role == EDungeonRoomRole::Boss && Entry.Phase == EDungeonRoomPhase::Cleared;
        });
        auto* Session = Host.GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
        constexpr int32 TestSeed = 42420;
        FText Failure;
        if (!Room || !Session || !Director->SaveExpeditionAt(Room->RoomId, Failure) ||
            !Session->StartNextFloor(TestSeed, Failure))
        {
            Error = Failure.IsEmpty() ? TEXT("Could not persist the interrupted handoff fixture") : Failure.ToString();
            return false;
        }
        const auto* Saved = UExpeditionSessionSubsystem::ReadJournal(Director->ExpeditionId);
        if (!Saved || Saved->DestinationFloor != 2 || Saved->DestinationSeed != TestSeed)
        {
            Error = TEXT("Pending destination did not survive a disk read");
            return false;
        }
        Result.SetNumberField(TEXT("destination_seed"), Saved->DestinationSeed);
        Result.SetNumberField(TEXT("source_revision"), Saved->Floor.Revision);
        Result.SetStringField(TEXT("source_room"), Saved->Floor.SafeRoom.ToString());
        return true;
    }
};

/** 跳过清怪与走路，为隔离的正式远征准备休整房和精英收据。 */
struct FExpeditionBuildProbe
{
    /** 从权威端选定已有成员，测试命令只能通过隔离的监听服务器布置。 */
    static ADungeonRunController* FindMember(APlayerController& Host, bool bGuest)
    {
        if (!Host.IsLocalController() || Host.GetNetMode() != NM_ListenServer)
        {
            return nullptr;
        }
        for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Member = Cast<ADungeonRunController>(It->Get());
            if (IsValid(Member) && (Member != &Host) == bGuest && Member->GetExpeditionCharacterId().IsValid())
            {
                return Member;
            }
        }
        return nullptr;
    }

    /** 从可复制的库存与装备记录读取实例，供客户端确认换装和扣球是否在同一笔提交。 */
    static TSharedRef<FJsonObject> BuildBagView(const ADungeonRunController& Member)
    {
        auto View = MakeShared<FJsonObject>();
        const auto* State = Member.GetPlayerState<AMyPlayerState>();
        const auto* Bag = State ? State->GetBackpackComponent() : nullptr;
        const auto* Equipment = State ? State->GetEquipmentComponent() : nullptr;
        int32 Free = 0;
        int32 HammerCount = 0;
        FGuid Hammer;
        FGuid FirstShield;
        FGuid EquippedShield;
        if (Bag)
        {
            for (const auto& Slot : Bag->GetReplicatedSlots().Items)
            {
                if (Slot.IsEmpty())
                {
                    ++Free;
                }
                else if (Slot.ItemDefinitionId == BuildProbeShield && !FirstShield.IsValid())
                {
                    FirstShield = Slot.ItemInstanceId;
                }
                else if (Slot.ItemDefinitionId == RecoveryWeapon)
                {
                    Hammer = Slot.ItemInstanceId;
                    HammerCount += Slot.Quantity;
                }
            }
        }
        if (Equipment)
        {
            const auto* Slot = Equipment->Slots.FindByPredicate([](const FEquipmentSlot& Entry)
            {
                return Entry.ItemDefinitionId == BuildProbeShield;
            });
            EquippedShield = Slot ? Slot->ItemInstanceId : FGuid{};
        }
        View->SetNumberField(TEXT("free"), Free);
        View->SetNumberField(TEXT("revision"), Bag ? Bag->GetRevision() : INDEX_NONE);
        View->SetNumberField(TEXT("hammers"), HammerCount);
        View->SetStringField(TEXT("first_shield"), FirstShield.IsValid() ? FirstShield.ToString() : FString());
        View->SetStringField(TEXT("equipped_shield"), EquippedShield.IsValid() ? EquippedShield.ToString() : FString());
        View->SetStringField(TEXT("hammer"), Hammer.IsValid() ? Hammer.ToString() : FString());
        return View;
    }

    /** 在委托实际广播的当帧读取配方、余额与库存。观察者替换后，旧弱绑定不再接收消息。 */
    struct FCommitObservation
    {
        TWeakObjectPtr<ADungeonRunController> Member;
        TArray<TSharedPtr<FJsonValue>> Events;

        void Capture(int32 Revision)
        {
            const auto* Controller = Member.Get();
            if (!Controller)
            {
                return;
            }
            const auto& Runes = Controller->GetRuneState();
            auto Event = MakeShared<FJsonObject>();
            Event->SetNumberField(TEXT("recipe_revision"), Revision);
            Event->SetNumberField(TEXT("rune_revision"), Controller->GetRuneRevision());
            Event->SetNumberField(TEXT("orbs"), Runes.AvailableOrbs());
            Event->SetNumberField(TEXT("spent"), Runes.SpentOrbs);
            Event->SetBoolField(TEXT("chain"), Runes.bChainInstalled);
            Event->SetBoolField(TEXT("hammer_claimed"), Runes.bHammerClaimed);
            Event->SetObjectField(TEXT("bag"), BuildBagView(*Controller));
            Events.Add(MakeShared<FJsonValueObject>(Event));
        }

        void RecipeChanged(FGameplayTag Tag, int32 Revision)
        {
            if (Tag == FMyGameplayTags::Get().Abilities_Fire_FireBolt)
            {
                Capture(Revision);
            }
        }

        void InventoryChanged(const TArray<FInventorySlot>&)
        {
            Capture(INDEX_NONE);
        }
    };

    inline static TSharedPtr<FCommitObservation> CommitObservation;

    /** 只在明确启用的场景中观察自己选定的配方或背包提交。 */
    static bool WatchCommit(APlayerController& Host, bool bInventory)
    {
        auto* Member = FindMember(Host, bInventory);
        auto* State = Member ? Member->GetPlayerState<AMyPlayerState>() : nullptr;
        if (!State)
        {
            return false;
        }
        auto Observation = MakeShared<FCommitObservation>();
        Observation->Member = Member;
        if (bInventory)
        {
            auto* Bag = State->GetBackpackComponent();
            if (!Bag || !Bag->InventoryModel)
            {
                return false;
            }
            Bag->InventoryModel->OnInventoryUpdated.AddSP(Observation, &FCommitObservation::InventoryChanged);
        }
        else
        {
            if (!State->RuntimeRecipeComponent)
            {
                return false;
            }
            State->RuntimeRecipeComponent->OnRecipeChanged.AddSP(Observation, &FCommitObservation::RecipeChanged);
        }
        CommitObservation = MoveTemp(Observation);
        return true;
    }

    /** 用真实剑盾实例占满客人的测试背包，后续穿戴其中一件可腾出恰好一个空格。 */
    static bool FillGuestBag(APlayerController& Host)
    {
        auto* Member = FindMember(Host, true);
        auto* State = Member ? Member->GetPlayerState<AMyPlayerState>() : nullptr;
        auto* Bag = State ? State->GetBackpackComponent() : nullptr;
        if (!Bag || State->Profession != EPlayerProfession::Stander || !Member->RunView.bCanInteract)
        {
            return false;
        }
        const int32 Free = BuildBagView(*Member)->GetIntegerField(TEXT("free"));
        return Free > 0 && Bag->TryAddItem(BuildProbeShield, Free).AcceptedQuantity == Free;
    }

    /** 在房主的正式火球主弹道注入现有独立来源，复现同一节点被两条改装替换时的编译拒绝。 */
    static bool SetDeliveryConflict(APlayerController& Host, bool bAdd, FString& Error)
    {
        const auto* Member = FindMember(Host, false);
        const auto* State = Member ? Member->GetPlayerState<AMyPlayerState>() : nullptr;
        auto* Recipes = State ? State->RuntimeRecipeComponent.Get() : nullptr;
        auto* ASC = State ? Cast<UMyAbilitySystemComponent>(State->GetAbilitySystemComponent()) : nullptr;
        const auto Tag = FMyGameplayTags::Get().Abilities_Fire_FireBolt;
        const FName Source(TEXT("Probe.FireBoltDeliveryConflict"));
        if (!Recipes || !ASC)
        {
            Error = TEXT("Missing the host's real Mage recipe and ability components");
            return false;
        }
        if (!bAdd)
        {
            return Recipes->RemoveContribution(Tag, Source, Error);
        }
        const auto* Spec = ASC->GetSpecFromAbilityTag(Tag);
        const auto* FireBolt = Spec ? Cast<UMyFireBolt>(Spec->Ability) : nullptr;
        const auto* Native = FireBolt ? FireBolt->BuildRuntimeBaseGraph(Recipes, Error) : nullptr;
        if (!Native)
        {
            Error = TEXT("Could not resolve the host's formal FireBolt definition");
            return false;
        }
        if (!Recipes->RegisterBase(Tag, Native, Error))
        {
            return false;
        }
        const auto* Target = Native->Nodes.FindByPredicate([](const FAbilityGraphNode& Node)
        {
            return Node.NodeId == AbilityNativeProjectileParameters::PrimaryDeliveryNodeId;
        });
        if (!Target)
        {
            Error = TEXT("The host's actual FireBolt has no primary delivery node");
            return false;
        }
        FAbilityRuntimeRecipeContribution Contribution;
        Contribution.SourceId = Source;
        FAbilityRuntimeDeveloperEdit Edit;
        Edit.ModifierId = TEXT("Propagation.Forked");
        Edit.Count = 3;
        Edit.Interval = .15f;
        Edit.Radius = 500.f;
        return AbilityRuntimeModifierTemplates::BuildPatch(Recipes, *Target, Edit,
                   Contribution.Patches.AddDefaulted_GetRef(), Error, Native) &&
               Recipes->SetContribution(Tag, Contribution, Error);
    }

    /** 从权威进程读取正式施法会用的图快照，验证恢复后的实际节点与参数。 */
    static bool ObserveRecipe(APlayerController& Host, bool bGuest, FJsonObject& Result, FString& Error)
    {
        if (!Host.IsLocalController() || !Host.HasAuthority())
        {
            Error = TEXT("Recipe snapshots must be inspected by the isolated authority");
            return false;
        }
        for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            const auto* Member = Cast<ADungeonRunController>(It->Get());
            if (!Member || (Member != &Host) != bGuest)
            {
                continue;
            }
            const auto* State = Member->GetPlayerState<AMyPlayerState>();
            const auto* Recipes = State ? State->RuntimeRecipeComponent.Get() : nullptr;
            FAbilityRuntimeRecipeSnapshot Snapshot;
            if (!Recipes || !Recipes->CreateCastSnapshot(FMyGameplayTags::Get().Abilities_Fire_FireBolt,
                                                          Host.GetWorld(), Snapshot, Error))
            {
                if (Error.IsEmpty())
                {
                    Error = TEXT("No runtime recipe component on the requested participant");
                }
                return false;
            }
            const auto FindNode = [&](const FGuid& Id)
            {
                return Snapshot.Graph->Nodes.FindByPredicate([&](const FAbilityGraphNode& Node)
                {
                    return Node.NodeId == Id;
                });
            };
            const auto* Delivery = FindNode(AbilityNativeProjectileParameters::PrimaryDeliveryNodeId);
            const auto* Damage = FindNode(AbilityNativeProjectileParameters::PrimaryDamageNodeId);
            const auto* Chain = Delivery ? Cast<UAbilityPropagationNodeConfig>(Delivery->Config) : nullptr;
            const auto* Payload = Damage ? Cast<UAbilityInputDamageNodeConfig>(Damage->Config) : nullptr;
            if (!Delivery || !Payload)
            {
                Error = TEXT("Missing native firebolt delivery or damage node in the compiled graph");
                return false;
            }
            Result.SetStringField(TEXT("delivery"), Delivery->TypeId.ToString());
            Result.SetStringField(TEXT("element"), StaticEnum<EAbilityElement>()->GetNameStringByValue(
                static_cast<int64>(Payload->ElementOverride)));
            Result.SetStringField(TEXT("hash"), Snapshot.ContentHash);
            if (Chain)
            {
                Result.SetNumberField(TEXT("max_targets"), Chain->MaxTargets);
                Result.SetNumberField(TEXT("jump_delay"), Chain->JumpDelay);
                Result.SetNumberField(TEXT("jump_radius"), Chain->JumpRadius);
            }
            return true;
        }
        Error = TEXT("Missing requested expedition participant");
        return false;
    }

    static bool PrepareRest(APlayerController& Host, bool bStageReceipt, FJsonObject& Result, FString& Error)
    {
        auto* Director = ADungeonRunDirector::Find(Host.GetWorld());
        if (!Host.IsLocalController() || !Host.HasAuthority() || !Director ||
            !Director->bExpeditionPartyReady || Director->Phase != EDungeonRunPhase::Exploring ||
            Director->Model.ActiveRoom != INDEX_NONE || Director->Model.GatheringRoom != INDEX_NONE)
        {
            Error = TEXT("Expected an isolated expedition with no active encounter");
            return false;
        }
        const int32 Rest = Director->Model.Rooms.IndexOfByPredicate([](const FDungeonRoomProgress& Room)
        {
            return Room.Role == EDungeonRoomRole::Rest;
        });
        const auto* Elite = Director->Model.Rooms.FindByPredicate([](const FDungeonRoomProgress& Room)
        {
            return Room.Role == EDungeonRoomRole::Elite;
        });
        if (Rest == INDEX_NONE || !Elite)
        {
            Error = TEXT("The current layout needs a rest room and an elite room");
            return false;
        }
        const FVector Center = Director->GetRoomCenter(Rest);
        for (auto It = Host.GetWorld()->GetPlayerControllerIterator(); It; ++It)
        {
            auto* Member = Cast<ADungeonRunController>(It->Get());
            auto* Pawn = Member ? Cast<ACharacter>(Member->GetPawn()) : nullptr;
            if (!Pawn || !Member->GetExpeditionCharacterId().IsValid())
            {
                Error = TEXT("The original party is not ready");
                return false;
            }
            const FVector Destination = Center + FVector(Member == &Host ? -95.0 : 95.0, 0.0,
                                                          Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5);
            Pawn->GetCharacterMovement()->StopMovementImmediately();
            if (!Pawn->SetActorLocation(Destination, false, nullptr, ETeleportType::TeleportPhysics))
            {
                Error = TEXT("Could not position a party member at the rest service point");
                return false;
            }
            Director->LastSafeLocations.Add(Pawn, Destination);
            Member->ClientSetLocation(Destination, Pawn->GetActorRotation());
            Pawn->ForceNetUpdate();

            if (bStageReceipt)
            {
                // 两次发放同一份收据，验证不会因清房通知重试而重复增加个人元素球。
                Member->AwardEliteOrb(Director->RunId, Elite->RoomId);
                Member->AwardEliteOrb(Director->RunId, Elite->RoomId);
            }
        }
        auto& Room = Director->Model.Rooms[Rest];
        Room.bVisited = true;
        Room.Phase = EDungeonRoomPhase::Cleared;
        Director->SynchronizeState();
        Director->UpdatePlayerViews();
        Director->ForceNetUpdate();
        Result.SetStringField(TEXT("rest_room"), Room.RoomId.ToString());
        return true;
    }
};

// 仅在显式启用的开发联机进程中消费命令，并把真实UI与房间状态写回报告。
void TickRoomNetworkProbe(URoomSubsystem* Rooms)
{
    static FString Role, Run, Folder, LastCommandError, TestSlot;
    static bool bParsed = false, bEnabled = false;
    static bool bColdStart = false;
    static bool bRecovery = false;
    static bool bFloorTravel = false;
    static bool bExpeditionBuild = false;
    static bool bEconomy = false;
    static bool bNetwork = false;
#if CSV_PROFILER
    static bool bPerformance = false;
    static FRoomPerformanceCapture Performance;
#endif
    static float LayoutScale = 0.f;
    static FLayoutWarningTrace LayoutWarning;
    static TSharedPtr<FJsonObject> RecoveryResult;
    static int32 LastId = -1;
    static FGuid ObservedCheckpointRun;
    static FName ObservedSafeRoom;
    static int64 ObservedCheckpointRevision = 0;
    static TSet<FString> SeenStanderMontages;
    // 启动参数只解析一次，限制报告目录标识，默认不启用探针。
    if (!bParsed)
    {
        bParsed = true;
        FParse::Value(FCommandLine::Get(), TEXT("RoomProbe="), Role);
        FParse::Value(FCommandLine::Get(), TEXT("RoomProbeRun="), Run);
        auto Safe = [](const FString& S)
        {
            if (S.IsEmpty() || S.Len() > 64)
                return false;
            for (TCHAR C : S)
                if (!FChar::IsAlnum(C) && C != '_')
                    return false;
            return true;
        };
        bEnabled = Safe(Role) && Safe(Run) && !IsRunningCommandlet();
        // 同机的房主、客人与单人进程各用独立 UserDir 保存角色档，只有本次测试命令和报告共享。
        Folder = FPaths::Combine(FPaths::ProjectDir(), TEXT("Saved/Rooms/Network"), Run);
        bColdStart = FParse::Param(FCommandLine::Get(), TEXT("RoomProbeColdStart"));
        bRecovery = bColdStart && FParse::Param(FCommandLine::Get(), TEXT("RoomProbeRecovery"));
        bFloorTravel = bRecovery && FParse::Param(FCommandLine::Get(), TEXT("RoomProbeFloorTravel"));
        bExpeditionBuild = bRecovery && FParse::Param(FCommandLine::Get(), TEXT("RoomProbeExpeditionBuild"));
        bEconomy = bFloorTravel && bExpeditionBuild && FParse::Param(FCommandLine::Get(), TEXT("RoomProbeEconomy"));
        bNetwork = bRecovery && FParse::Param(FCommandLine::Get(), TEXT("RoomProbeNetwork"));
        if (bColdStart && bEnabled)
        {
            Folder = ColdStartReportFolder(Run, bRecovery);
            bEnabled = !Folder.IsEmpty();
        }
#if CSV_PROFILER
        bPerformance = bEnabled && bColdStart && FParse::Param(FCommandLine::Get(), TEXT("RoomProbePerformance"));
#endif
        if (bRecovery && bEnabled)
        {
            FParse::Value(FCommandLine::Get(), TEXT("RoomProbeUIScale="), LayoutScale);
            LayoutScale = LayoutScale >= 1.f && LayoutScale <= 2.f ? LayoutScale : 0.f;
        }
        if (bEnabled)
        {
            IFileManager::Get().MakeDirectory(*Folder, true);
            // The room status poll runs every 250 ms; fast melee montages can finish in that interval.
            const TWeakObjectPtr<URoomSubsystem> WeakRooms(Rooms);
            FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda(
                [WeakRooms](float)
                {
                    if (!WeakRooms.IsValid())
                    {
                        return false;
                    }
                    if (auto* World = WeakRooms->GetWorld(); World && World->HasBegunPlay())
                    {
                        if (LayoutScale > 0.f)
                        {
                            if (const auto* Player = WeakRooms->GetGameInstance()->GetFirstLocalPlayerController())
                            {
                                SetLayoutProbeScale(*Player, LayoutScale);
                                LayoutWarning.Sample(*Player);
                            }
                        }
                        for (TActorIterator<AStanderPlayer> It(World); It; ++It)
                        {
                            const auto* Anim = It->GetMesh()->GetAnimInstance();
                            const auto* Montage = Anim ? Anim->GetCurrentActiveMontage() : nullptr;
                            if (Montage)
                            {
                                const FString View = It->IsLocallyControlled() ? TEXT("owner:") : TEXT("remote:");
                                // 武器目录会复用 AM_Attack1 等名字。冷重连测试使用路径确认实际武器资源。
                                SeenStanderMontages.Add(View + (bRecovery ? Montage->GetPathName() : Montage->GetName()));
                            }
                        }
                    }
                    return true;
                }));
        }
    }
    if (!bEnabled || !Rooms->GetWorld() || !Rooms->GetWorld()->HasBegunPlay())
        return;
    UWorld* World = Rooms->GetWorld();
    auto* PC = Rooms->GetGameInstance()->GetFirstLocalPlayerController();
    if (!PC)
        return;
    auto FindWidget = [World]()
    {
        for (TObjectIterator<URoomMenuWidget> It; It; ++It)
            if (It->GetWorld() == World && It->IsInViewport() && It->IsVisible())
                return *It;
        return (URoomMenuWidget*)nullptr;
    };
    auto* Widget = FindWidget();
    FString Input;
    TSharedPtr<FJsonObject> Command;
    if (FFileHelper::LoadFileToString(Input, *FPaths::Combine(Folder, Role + TEXT("-command.json"))) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Input), Command) && Command.IsValid())
    {
        int32 Id = Command->GetIntegerField(TEXT("id"));
        // 仅处理新编号，防止每帧重复执行旅行或按钮事件。
        if (Id > LastId)
        {
            LastId = Id;
            LastCommandError.Reset();
            const FString Op = Command->GetStringField(TEXT("op"));
            FString Value;
            Command->TryGetStringField(TEXT("value"), Value);
            RecoveryResult.Reset();
#if CSV_PROFILER
            if (bPerformance && Op == TEXT("perf_configure"))
            {
                if (!Performance.Configure(*PC))
                {
                    LastCommandError = TEXT("The packaged performance probe requires a 1920x1080 game viewport");
                }
            }
            else if (bPerformance && Op == TEXT("perf_capture"))
            {
                const auto* Director = ADungeonRunDirector::Find(World);
                if (!Director || !Director->bExpeditionPartyReady || !Performance.Start(*World, Folder, Role))
                {
                    LastCommandError = TEXT("The ready expedition could not start a performance capture");
                }
            }
            else if (bPerformance && bRecovery && Op == TEXT("perf_prepare_party"))
            {
                FExpeditionCombatPerformanceProbe::PrepareParty(*PC, LastCommandError);
            }
            else if (bPerformance && bRecovery && Op == TEXT("perf_arm_wave"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionCombatPerformanceProbe::ArmWave(*PC, Value, *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bPerformance && bRecovery && Op == TEXT("perf_pulse_attack"))
            {
                FExpeditionCombatPerformanceProbe::Pulse(*PC, LastCommandError);
            }
            else
#endif
            if (bNetwork && Op == TEXT("arm_network_travel_exit"))
            {
                ArmNetworkTravelExit(*PC, Folder, Role, LastCommandError);
            }
            else if (bEconomy && Op == TEXT("transition_memory_sample"))
            {
                RecoveryResult = MakeShared<FJsonObject>();
                SampleTransitionMemory(*World, *RecoveryResult);
            }
            else if (bEconomy && LayoutScale > 0.f && Op == TEXT("camp_keys"))
            {
                if (Rooms->IsBusy() || !Rooms->LastError.IsEmpty() ||
                    !SendCampWalkKey(VisibleCampWalk(Widget, *PC), Value))
                {
                    LastCommandError = TEXT("Camp walk unavailable or key rejected: ") + Value;
                }
            }
            else if (LayoutScale > 0.f && Op == TEXT("layout_widgets"))
            {
                const auto* Root = Widget ? static_cast<const UUserWidget*>(Widget) : FindLocalRunWidget(*PC);
                const auto* HUD = Cast<AMyHUD>(PC->GetHUD());
                const auto* CombatOverlay = HUD ? HUD->GetCombatOverlay() : nullptr;
                auto Result = MakeShared<FJsonObject>();
                const FVector2D Size = UWidgetLayoutLibrary::GetViewportSize(PC);
                Result->SetNumberField(TEXT("width"), Size.X);
                Result->SetNumberField(TEXT("height"), Size.Y);
                Result->SetNumberField(TEXT("scale"), UWidgetLayoutLibrary::GetViewportScale(PC));
                TArray<FString> Names;
                Value.ParseIntoArray(Names, TEXT(","), true);
                for (const FString& Name : Names)
                {
                    const FName WidgetName(*Name);
                    const auto* Entry = Root ? Root->GetWidgetFromName(WidgetName) : nullptr;
                    // 只读隔离冷启动夹具首槽的实际蓝图控件。保留原 VM 地图键，验证选档提示确实呈现。
                    if (bEconomy && (Name == TEXT("CampWalkHint") || Name == TEXT("CourierStation") ||
                                     Name == TEXT("SmithStation") || Name == TEXT("RuneTutorStation") ||
                                     Name == TEXT("CartographerStation") || Name == TEXT("DepartureStation")))
                    {
                        const auto* Walk = VisibleCampWalk(Widget, *PC);
                        Entry = Walk ? Walk->GetWidgetFromName(WidgetName) : nullptr;
                    }
                    else if (bColdStart && Name.StartsWith(TEXT("LoadScreen/")))
                    {
                        const auto* Load = Cast<ALoadScreenHUD>(PC->GetHUD());
                        const auto* Screen = Load ? Load->LoadScreenWidget.Get() : nullptr;
                        Entry = Screen && Screen->IsVisible() ? Screen->GetWidgetFromName(FName(*Name.RightChop(11)))
                                                              : nullptr;
                    }
                    else if (bColdStart && Name == TEXT("LoadSlot0Status"))
                    {
                        const auto* Load = Cast<ALoadScreenHUD>(PC->GetHUD());
                        const auto* Screen = Load ? Load->LoadScreenWidget.Get() : nullptr;
                        const auto* Switcher = Screen && Screen->IsVisible()
                                                   ? Cast<UUserWidget>(Screen->GetWidgetFromName(TEXT("Switcher_0")))
                                                   : nullptr;
                        const auto* TakenSlot =
                            Switcher ? Cast<UUserWidget>(Switcher->GetWidgetFromName(TEXT("WBP_LoadSlot_Taken")))
                                     : nullptr;
                        Entry = TakenSlot ? TakenSlot->GetWidgetFromName(TEXT("Text_Map_Value")) : nullptr;
                    }
                    if (!Entry && CombatOverlay)
                    {
                        Entry = CombatOverlay->GetWidgetFromName(WidgetName);
                    }
                    if (!Entry && HUD)
                    {
                        Entry = FindOverlayLayoutWidget(*HUD, Name);
                    }
                    if (Entry)
                    {
                        Result->SetObjectField(Name, DescribeLayout(*Entry));
                    }
                }
                RecoveryResult = Result;
            }
            else if (LayoutScale > 0.f && Op == TEXT("layout_open_overlay_menu"))
            {
                const auto* HUD = Cast<AMyHUD>(PC->GetHUD());
                const bool bBackpack = Value == TEXT("Button_Backpack");
                if (HUD && (Value == TEXT("AttributeMenuButton") || Value == TEXT("SpellMenuButton") || bBackpack))
                {
                    auto* Button = Cast<UButton>(FindOverlayLayoutWidget(*HUD, Value + TEXT("/Button")));
                    if (IsColdStartButtonAvailable(Button))
                    {
                        Button->OnClicked.Broadcast();
                        if (bBackpack)
                        {
                            if (auto* Player = Cast<AMyPlayerController>(PC); Player && Player->IsBackpackUIOpen())
                            {
                                RecoveryResult = MakeShared<FJsonObject>();
                                RecoveryResult->SetBoolField(TEXT("backpack"), true);
                                Player->CloseBackpackUI();
                            }
                        }
                        else if (auto* Menu = HUD->GetCharacterMenu(); Menu && Menu->IsVisible() && Menu->IsInViewport())
                        {
                            RecoveryResult = MakeShared<FJsonObject>();
                            RecoveryResult->SetNumberField(TEXT("page"), Menu->GetActivePage());
                            Menu->RequestCloseMenu();
                        }
                    }
                }
                if (!RecoveryResult.IsValid())
                {
                    LastCommandError = TEXT("The HUD entry did not open its menu");
                }
            }
            else if (LayoutScale > 0.f && Op == TEXT("layout_scroll_end"))
            {
                const auto* RunWidget = FindLocalRunWidget(*PC);
                auto* Entry = RunWidget ? RunWidget->GetWidgetFromName(FName(*Value)) : nullptr;
                UScrollBox* Scroll = nullptr;
                for (UWidget* Parent = Entry; Parent && !Scroll; Parent = Parent->GetParent())
                {
                    Scroll = Cast<UScrollBox>(Parent);
                }
                if (Scroll)
                {
                    Scroll->ScrollToEnd();
                }
                else
                {
                    LastCommandError = TEXT("The requested detail widget has no scroll area");
                }
            }
            else if (LayoutScale > 0.f && Op == TEXT("layout_watch_warning"))
            {
                LayoutWarning = {};
                LayoutWarning.World = World;
                const auto* Director = ADungeonRunDirector::Find(World);
                LayoutWarning.Screenshot = FPaths::Combine(Folder,
                    FString::Printf(TEXT("%s-floor-%d-warning.png"), *Role, Director ? Director->ExpeditionFloor : 0));
            }
            else if (bExpeditionBuild && Op == TEXT("prepare_build_rest"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionBuildProbe::PrepareRest(*PC, Value != TEXT("earned"), *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bExpeditionBuild && Op == TEXT("prepare_dodge_arena"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionDodgeProbe::PrepareArena(*PC, *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bExpeditionBuild && Op == TEXT("arm_dodge_trial"))
            {
                FString Timing;
                Command->TryGetStringField(TEXT("field"), Timing);
                FExpeditionDodgeProbe::Arm(*PC, Value == TEXT("guest"), Timing, LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("press_fixed_dodge"))
            {
                FExpeditionDodgeProbe::Press(*PC, LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("read_dodge_hud"))
            {
                if (!Cast<ADungeonRunController>(PC))
                {
                    LastCommandError = TEXT("The local player is not in an expedition");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("prepare_firebolt_encounter"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionFireBoltProbe::PrepareEncounter(*PC, Value == TEXT("elite"), *Result, LastCommandError,
                                                               true, Value == TEXT("elemental")))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bExpeditionBuild && Op == TEXT("watch_firebolt_elements"))
            {
                FString Second;
                Command->TryGetStringField(TEXT("field"), Second);
                FExpeditionFireBoltProbe::WatchElementalTargets(*PC, Value, Second, LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("prepare_mass_combat"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionMassCombatProbe::Prepare(*PC, *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bExpeditionBuild && Op == TEXT("watch_mass_combat"))
            {
                FExpeditionMassCombatProbe::Watch(*PC, Value, LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("mass_attack_trial"))
            {
                FExpeditionMassCombatProbe::SetAttackTrial(*PC, Value == TEXT("enable"), LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("cast_firebolt_at_mass"))
            {
                int32 Entity = INDEX_NONE;
                if (LexTryParseString(Entity, *Value))
                {
                    FExpeditionFireBoltProbe::CastAtMass(*PC, Entity, LastCommandError);
                }
                else
                {
                    LastCommandError = TEXT("Expected a Mass entity ID");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("prepare_stander_combat"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionStanderCombatProbe::Prepare(*PC, Value == TEXT("guard"), *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bExpeditionBuild && Op == TEXT("stander_aimed_input"))
            {
                FString Mode;
                Command->TryGetStringField(TEXT("field"), Mode);
                FExpeditionStanderCombatProbe::Act(*PC, Value, Mode == TEXT("guard"), LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("cast_firebolt_at"))
            {
                FExpeditionFireBoltProbe::CastAt(*PC, Value, LastCommandError);
            }
            else if (bFloorTravel && (Op == TEXT("enter_guardian") || Op == TEXT("stage_guardian_duel") ||
                                      Op == TEXT("try_grux_combo") || Op == TEXT("boss_pattern") ||
                                      Op == TEXT("prepare_guardian_finisher")))
            {
                auto Result = MakeShared<FJsonObject>();
                bool bSuccess = false;
                if (Op == TEXT("enter_guardian"))
                {
                    bSuccess = FExpeditionGuardianProbe::Enter(*PC, *Result, LastCommandError);
                }
                else if (Op == TEXT("stage_guardian_duel"))
                {
                    bSuccess = FExpeditionGuardianProbe::StageDuel(*PC, *Result, LastCommandError);
                }
                else if (Op == TEXT("boss_pattern"))
                {
                    bSuccess = FExpeditionGuardianProbe::TestPattern(*PC, Value, *Result, LastCommandError);
                }
                else if (Op == TEXT("try_grux_combo"))
                {
                    bSuccess = FExpeditionGuardianProbe::TryGruxCombo(*PC, *Result, LastCommandError);
                }
                else
                {
                    bSuccess = FExpeditionGuardianProbe::PrepareFinisher(*PC, *Result, LastCommandError);
                }
                if (bSuccess)
                {
                    RecoveryResult = Result;
                }
            }
            else if (bFloorTravel && Op == TEXT("watch_guardian"))
            {
                FExpeditionGuardianProbe::Watch(*PC, LastCommandError);
            }
            else if (bFloorTravel && Op == TEXT("gather_guardian_exit"))
            {
                FExpeditionGuardianProbe::GatherAtExit(*PC, LastCommandError);
            }
            else if (bFloorTravel && Op == TEXT("read_guardian_settlement"))
            {
                FGuid Expedition;
                const auto* Journal = FGuid::Parse(Value, Expedition)
                                          ? UExpeditionSessionSubsystem::ReadJournal(Expedition)
                                          : nullptr;
                if (Journal)
                {
                    RecoveryResult = MakeShared<FJsonObject>();
                    RecoveryResult->SetBoolField(TEXT("extracted"), Journal->Outcome == EExpeditionOutcome::Extracted);
                    RecoveryResult->SetNumberField(TEXT("floor"), Journal->Floor.Number);
                    RecoveryResult->SetStringField(TEXT("safe_room"), Journal->Floor.SafeRoom.ToString());
                }
                else
                {
                    LastCommandError = TEXT("The authority has no persisted decision for this expedition");
                }
            }
            else if (bEconomy && Op == TEXT("forge_select"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (SelectForgeInputs(Widget, Value, *Result))
                {
                    RecoveryResult = Result;
                }
                else
                {
                    LastCommandError = TEXT("Forge materials, pattern or visible selectors unavailable");
                }
            }
            else if (bEconomy && Op.StartsWith(TEXT("route_")))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionRouteProbe::Execute(*PC, Op, Value, *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bEconomy && Op.StartsWith(TEXT("economy_")))
            {
                using FOperation = bool (*)(APlayerController&, const FString&, FJsonObject&, FString&);
                static const TMap<FString, FOperation> Operations = {
                    { TEXT("economy_chart"), &FExpeditionEconomyProbe::SetChart },
                    { TEXT("economy_route"), &FExpeditionEconomyProbe::ReadRoute },
                    { TEXT("economy_move"), &FExpeditionEconomyProbe::MoveParty },
                    { TEXT("economy_wave"), &FExpeditionEconomyProbe::ClearWave },
                    { TEXT("economy_player"), &FExpeditionEconomyProbe::ReadPlayer },
                    { TEXT("economy_potion"), &FExpeditionEconomyProbe::UsePotion },
                };
                auto Result = MakeShared<FJsonObject>();
                if (const auto Operation = Operations.FindRef(Op))
                {
                    if (Operation(*PC, Value, *Result, LastCommandError))
                    {
                        RecoveryResult = Result;
                    }
                }
                else
                {
                    LastCommandError = TEXT("Unknown expedition economy observation");
                }
            }
            else if (bFloorTravel && Op == TEXT("observe_trophy"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (ObserveRegionalTrophy(*PC, Value, *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bFloorTravel && Op == TEXT("repeat_trophy_claim"))
            {
                // 绕过按钮禁用，验证重复提交也会在服务器被拒绝。
                if (auto* Controller = Cast<ADungeonRunController>(PC))
                {
                    const auto& View = Controller->RunView;
                    Controller->ServerRoomInteraction(View.RunId, View.CurrentRoom,
                                                      EDungeonInteraction::ClaimBossTrophy, 0);
                }
                else
                {
                    LastCommandError = TEXT("Expected the player's expedition controller");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("observe_build_recipe"))
            {
                auto Result = MakeShared<FJsonObject>();
                if (FExpeditionBuildProbe::ObserveRecipe(*PC, Value == TEXT("guest"), *Result, LastCommandError))
                {
                    RecoveryResult = Result;
                }
            }
            else if (bExpeditionBuild && Op == TEXT("watch_build_commit"))
            {
                if (!FExpeditionBuildProbe::WatchCommit(*PC, Value == TEXT("inventory")))
                {
                    LastCommandError = TEXT("Could not observe the selected build transaction");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("read_build_commit"))
            {
                const auto& Observation = FExpeditionBuildProbe::CommitObservation;
                if (Observation && Observation->Member.IsValid() && Observation->Member->GetWorld() == World &&
                    PC->GetNetMode() == NM_ListenServer)
                {
                    RecoveryResult = MakeShared<FJsonObject>();
                    RecoveryResult->SetArrayField(TEXT("events"), Observation->Events);
                }
                else
                {
                    LastCommandError = TEXT("No build transaction observation in the current authoritative world");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("fill_build_bag"))
            {
                if (!FExpeditionBuildProbe::FillGuestBag(*PC))
                {
                    LastCommandError = TEXT("Could not fill the isolated Stander backpack with sword-and-shield items");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("build_delivery_conflict"))
            {
                FExpeditionBuildProbe::SetDeliveryConflict(*PC, Value == TEXT("add"), LastCommandError);
            }
            else if (bExpeditionBuild && Op == TEXT("equip_build_shield"))
            {
                if (!EquipProbeWeapon(*PC, BuildProbeShield))
                {
                    LastCommandError = TEXT("Could not request legitimate sword-and-shield equipment");
                }
            }
            else if (bExpeditionBuild && Op == TEXT("old_build_confirmation"))
            {
                if (auto* Controller = Cast<ADungeonRunController>(PC); Controller && Value.IsNumeric())
                {
                    const auto& View = Controller->RunView;
                    FString Reward;
                    Command->TryGetStringField(TEXT("field"), Reward);
                    const auto Action = Reward == TEXT("hammer") ? EDungeonInteraction::ClaimHammer
                                                                 : EDungeonInteraction::InstallFireBoltChain;
                    Controller->ServerRoomInteraction(View.RunId, View.CurrentRoom, Action, FCString::Atoi(*Value));
                }
                else
                {
                    LastCommandError = TEXT("Expected the revision of an earlier rest-room preview");
                }
            }
            else if (bFloorTravel && (Op == TEXT("prepare_floor_exit") || Op == TEXT("stage_floor_handoff")))
            {
                auto Result = MakeShared<FJsonObject>();
                const bool bSuccess = Op == TEXT("prepare_floor_exit")
                    ? FExpeditionFloorProbe::PrepareExit(*PC, *Result, LastCommandError)
                    : FExpeditionFloorProbe::StageHandoff(*PC, *Result, LastCommandError);
                if (bSuccess)
                {
                    RecoveryResult = Result;
                }
            }
            else if (bFloorTravel && Op == TEXT("move_exit_guest"))
            {
                if (!FExpeditionFloorProbe::MoveGuest(*PC, Value == TEXT("near")))
                {
                    LastCommandError = TEXT("Could not adjust the guest's distance to the exit");
                }
            }
            else if (bFloorTravel && Op == TEXT("old_exit_vote"))
            {
                if (auto* Controller = Cast<ADungeonRunController>(PC); Controller && Value.IsNumeric())
                {
                    Controller->ServerRoomInteraction(Controller->RunView.RunId, Controller->RunView.CurrentRoom,
                                                      EDungeonInteraction::Descend, FCString::Atoi(*Value));
                }
                else
                {
                    LastCommandError = TEXT("Expected an old round number in the current room");
                }
            }
            else if (bRecovery && (Op == TEXT("stage_payout") || Op == TEXT("observe_recovery")))
            {
                auto Result = MakeShared<FJsonObject>();
                FString Member;
                Command->TryGetStringField(TEXT("field"), Member);
                const bool bSuccess = Op == TEXT("stage_payout")
                    ? StageRecoveryPayout(*PC, Value == TEXT("Quest"), *Result, LastCommandError)
                    : ObserveRecovery(*PC, Value, Member, *Result, LastCommandError);
                if (bSuccess)
                {
                    RecoveryResult = Result;
                }
            }
            else if (bRecovery && Op == TEXT("equip_recovery_weapon"))
            {
                if (!EquipProbeWeapon(*PC, RecoveryWeapon))
                {
                    LastCommandError = TEXT("The returned war hammer is not equippable in the current backpack");
                }
            }
            else if (bRecovery && LayoutScale > 0.f && Op == TEXT("inspection_click"))
            {
                if (!ClickSaveInspectionButton(*PC, Value))
                {
                    LastCommandError = TEXT("Save inspection button unavailable: ") + Value;
                }
            }
            else if (bColdStart && (Op == TEXT("create_character") || Op == TEXT("open_character")))
            {
                FString Profession;
                Command->TryGetStringField(TEXT("field"), Profession);
                if (!OpenColdStartCharacter(*PC, Op == TEXT("create_character"), Value, Profession))
                {
                    LastCommandError = TEXT("Could not open the isolated character slot");
                }
            }
            else if (bEconomy && Op == TEXT("arm_checkpoint"))
            {
                // bEconomy 仅在隔离冷启动恢复目录中成立。不得挂起联机队伍或编辑器中的存档。
                const auto* Director = ADungeonRunDirector::Find(World);
                if (World->GetNetMode() != NM_Standalone || !Director ||
                    !FExpeditionPublishProbe::Arm(Director->ExpeditionId, Value))
                {
                    LastCommandError = TEXT("Cannot arm this checkpoint interruption");
                }
            }
            else if (bColdStart && bEconomy && Op == TEXT("interact_room"))
            {
                // 测试经由正式交互键入口领取宝箱或休整，保留服务端位置和个人收据校验。
                auto* Dungeon = Cast<ADungeonRunController>(PC);
                if (Dungeon && Dungeon->RunView.bCanInteract)
                {
                    Dungeon->InteractNearest();
                }
                else
                {
                    LastCommandError = TEXT("Current room interaction is unavailable");
                }
            }
            else if (bColdStart && Op == TEXT("run_click"))
            {
                if (!ClickColdStartRunButton(*PC, Value, bFloorTravel, bExpeditionBuild, bEconomy))
                {
                    LastCommandError = TEXT("Run button missing, hidden or disabled: ") + Value;
                }
            }
            else if (!bColdStart && Op == TEXT("select"))
            {
                auto* HUD = Cast<ALoadScreenHUD>(PC->GetHUD());
                auto* GM = World->GetAuthGameMode<AMyGameModeBase>();
                if (HUD && GM && HUD->LoadScreenViewModel)
                {
                    auto* Slot = HUD->LoadScreenViewModel->GetLoadSlotViewModelByIndex(0);
                    TestSlot = TEXT("RoomQA_") + Run + TEXT("_") + Role;
                    Slot->SetLoadSlotName(TestSlot);
                    Slot->SetPlayerName(Value);
                    Slot->SlotStatus = Taken;
                    Slot->SetMapName(GM->DefaultMapName);
                    Slot->MapAssetName = GM->DefaultMap.ToSoftObjectPath().GetAssetName();
                    Slot->PlayerStartTag = GM->DefaultPlayerStartTag;
                    FString Profession;
                    Command->TryGetStringField(TEXT("field"), Profession);
                    const bool bStander = Profession == TEXT("Stander");
                    GM->SaveSlotData(Slot, 0, bStander ? EPlayerProfession::Stander : EPlayerProfession::Mage);
                    HUD->LoadScreenViewModel->SelectSlotButtonPressed(0);
                    HUD->LoadScreenViewModel->PlayButtonPressed();
                }
                else
                    LastCommandError = TEXT("Load screen not ready");
            }
            else if (Op == TEXT("click"))
            {
                auto* Button = Widget ? Cast<UButton>(Widget->GetWidgetFromName(FName(*Value))) : nullptr;
                if (bColdStart ? IsColdStartButtonAvailable(Button) : Button && Button->GetIsEnabled())
                    Button->OnClicked.Broadcast();
                else
                    LastCommandError = TEXT("Button missing or disabled: ") + Value;
            }
            else if (Op == TEXT("input"))
            {
                const FString Field = Command->GetStringField(TEXT("field"));
                auto* Text = Widget ? Cast<UEditableTextBox>(Widget->GetWidgetFromName(FName(*Field))) : nullptr;
                if (Text)
                    Text->SetText(FText::FromString(Value));
                else
                    LastCommandError = TEXT("Input missing");
            }
            else if (Op == TEXT("ability_input"))
            {
                auto* Pawn = Cast<AStanderPlayer>(PC->GetPawn());
                auto* ASC = Pawn ? Cast<UMyAbilitySystemComponent>(Pawn->GetAbilitySystemComponent()) : nullptr;
                const auto InputTag = FGameplayTag::RequestGameplayTag(FName(*Value), false);
                if (ASC && InputTag.IsValid())
                {
                    ASC->AbilityInputTagHeld(InputTag);
                }
                else
                {
                    LastCommandError = TEXT("Standard ASC or input tag missing");
                }
            }
            else if (Op == TEXT("screenshot"))
                FScreenshotRequest::RequestScreenshot(FPaths::Combine(Folder, Role + TEXT("-ui.png")), true, false);
            else if (Op == TEXT("direct_join"))
                PC->ClientTravel(Value, TRAVEL_Absolute);
            else if (Op == TEXT("quit"))
            {
                if (!TestSlot.IsEmpty())
                    FVerifiedLocalSave::DeleteGameInSlot(TestSlot, 0);
                FPlatformMisc::RequestExit(false);
            }
            else
            {
                LastCommandError = TEXT("Unsupported probe operation: ") + Op;
            }
        }
    }
    // 操作可能切换界面；重新查找后再采集状态。
    Widget = FindWidget();
    TSharedRef<FJsonObject> State = MakeShared<FJsonObject>();
    State->SetStringField(TEXT("role"), Role);
    State->SetStringField(TEXT("run"), Run);
    State->SetNumberField(TEXT("last_id"), LastId);
    State->SetStringField(TEXT("command_error"), LastCommandError);
    State->SetStringField(TEXT("world"), World->GetMapName());
    State->SetNumberField(TEXT("net_mode"), World->GetNetMode());
    State->SetStringField(TEXT("flow"), StaticEnum<ERoomFlowState>()->GetNameStringByValue((int64)Rooms->State));
    State->SetStringField(TEXT("error"), Rooms->LastError.ToString());
    State->SetBoolField(TEXT("busy"), Rooms->IsBusy());
    State->SetBoolField(TEXT("widget"), Widget != nullptr);
    State->SetBoolField(TEXT("has_pawn"), PC->GetPawn() != nullptr);
    if (bEconomy)
    {
        ReadSanctuary(*PC, Widget, *State);
    }
#if DO_ENABLE_NET_TEST
    if (bNetwork)
    {
        WriteNetworkReadback(*PC, *State);
    }
#endif
#if CSV_PROFILER
    if (bPerformance)
    {
        Performance.Write(*World, *State);
        FExpeditionCombatPerformanceProbe::WriteState(*PC, *State);
    }
#endif
    if (LayoutWarning.World.Get() == World && LayoutWarning.Observed)
    {
        State->SetObjectField(TEXT("visible_guardian_warning"), LayoutWarning.Observed);
    }
    if (bEconomy)
    {
        // 读取玩家看到的控件文字，测试不复制营地和救援的目标选择规则。
        if (const auto* Objective = Widget ? Cast<UTextBlock>(Widget->GetWidgetFromName(TEXT("CampObjective"))) : nullptr)
        {
            State->SetStringField(TEXT("camp_objective"), Objective->GetText().ToString());
        }
        if (const auto* Action = FindColdStartRunButton(*PC, TEXT("ResidentQuest")))
        {
            if (const auto* Label = Cast<UTextBlock>(Action->GetContent()))
            {
                State->SetStringField(TEXT("resident_action"), Label->GetText().ToString());
            }
        }
    }
    if (bRecovery)
    {
        const FString Feedback = ReadReceiptFeedback(Widget);
        State->SetStringField(TEXT("receipt_feedback"), Feedback);
        State->SetBoolField(TEXT("receipt_confirmed"), Feedback.Contains(TEXT("房主已确认收到")));
        const FString Identity = UExpeditionSessionSubsystem::GetMemberNetworkIdentity(*PC);
        if (!Identity.IsEmpty())
        {
            State->SetStringField(TEXT("network_identity_digest"),
                                  FSHA1::HashBuffer(*Identity, Identity.Len() * sizeof(TCHAR)).ToString());
        }
        if (RecoveryResult)
        {
            State->SetObjectField(TEXT("recovery"), RecoveryResult);
        }
    }
    if (bColdStart)
    {
        const auto* Game = Cast<UMyGameInstance>(Rooms->GetGameInstance());
        if (Game && Game->SelectedCharacterId.IsValid())
        {
            State->SetStringField(TEXT("character"), Game->SelectedCharacterId.ToString());
        }
    }
    if (const auto* PS = PC->GetPlayerState<AMyPlayerState>())
        State->SetStringField(TEXT("backpack_identity"), PS->GetBackpackPersistencePlayerId());
    State->SetNumberField(
        TEXT("page"),
        Widget ? CastChecked<UWidgetSwitcher>(Widget->GetWidgetFromName(TEXT("RoomPages")))->GetActiveWidgetIndex()
               : -1);
    State->SetStringField(TEXT("password"), TEXT(""));
    TArray<TSharedPtr<FJsonValue>> Players;
    if (auto* GS = World->GetGameState<ARoomLobbyGameState>())
    {
        State->SetStringField(TEXT("password"), GS->RoomPassword);
        State->SetBoolField(TEXT("is_owner"), GS->RoomOwner && GS->RoomOwner == PC->PlayerState);
        State->SetBoolField(TEXT("local_ready"), GS->IsMemberReady(PC->PlayerState));
        if (bEconomy)
        {
            State->SetBoolField(TEXT("lobby_veteran"), GS->bVeteranBounty);
        }
        const auto* Start = Widget ? Cast<UButton>(Widget->GetWidgetFromName(TEXT("StartRoomButton"))) : nullptr;
        State->SetBoolField(TEXT("start_button_enabled"), Start && Start->GetIsEnabled());
        for (const auto& P : GS->PlayerArray)
            if (P)
                Players.Add(MakeShared<FJsonValueString>(P->GetPlayerName()));
    }
    else if (auto* GameState = World->GetGameState())
        for (const auto& P : GameState->PlayerArray)
            if (P)
                Players.Add(MakeShared<FJsonValueString>(P->GetPlayerName()));
    State->SetArrayField(TEXT("players"), Players);
    for (TActorIterator<ADungeonGenerationRuntime> It(World); It; ++It)
    {
        State->SetStringField(TEXT("generation_digest"), It->Manifest.Digest);
        // Seed 是服务器生成前的输入。客户端已装配的种子随布局清单一起复制。
        State->SetNumberField(TEXT("seed"), It->Manifest.Layout.Seed);
        State->SetNumberField(TEXT("generation_participants"), It->Manifest.ExpectedPlayers);
        State->SetBoolField(TEXT("generation_ready"), It->CanLocalPlayerMove());
        break;
    }
    if (const auto* Director = ADungeonRunDirector::Find(World))
    {
        State->SetBoolField(TEXT("run_exploring"), Director->Phase == EDungeonRunPhase::Exploring &&
                            Director->bExpeditionPartyReady);
        State->SetStringField(TEXT("run_failure"), Director->FailureReason);
        if (bColdStart && Director->ExpeditionId.IsValid())
        {
            State->SetStringField(TEXT("expedition"), Director->ExpeditionId.ToString());
            State->SetStringField(TEXT("world_run"), Director->RunId.ToString());
            State->SetNumberField(TEXT("floor"), Director->ExpeditionFloor);
            if (const auto* Controller = Cast<ADungeonRunController>(PC))
            {
                State->SetStringField(TEXT("current_room"), Controller->RunView.CurrentRoom.ToString());
                State->SetStringField(TEXT("quest_summary"), Controller->RunView.QuestSummary);
                State->SetBoolField(TEXT("can_accept_quest"), Controller->RunView.bCanAcceptQuest);
                State->SetNumberField(TEXT("chest_remaining"), Controller->RunView.ChestRemaining);
                State->SetStringField(TEXT("run_message"), Controller->RunView.Message);
                if (bEconomy)
                {
                    // 只读取此客户端自己的复制视图。保留空项，避免接取时误把隐藏的按钮索引前移。
                    const auto& View = Controller->RunView;
                    State->SetBoolField(TEXT("rested"), View.bRested);
                    const auto* LocalGame = PC->GetGameInstance<UMyGameInstance>();
                    const auto* Session = LocalGame ? LocalGame->GetSubsystem<UExpeditionSessionSubsystem>() : nullptr;
                    const int64 Pending = Session ? Session->PendingPersonalRevision(LocalGame->SelectedCharacterId,
                                                                                     Director->ExpeditionId)
                                                  : INDEX_NONE;
                    State->SetBoolField(TEXT("pending_personal_save"), Pending != INDEX_NONE);
                    State->SetNumberField(TEXT("pending_personal_revision"), Pending);
                    State->SetStringField(TEXT("event_room"), View.EventRoom.ToString());
                    State->SetStringField(TEXT("event_target"), View.EventTarget.ToString());
                    State->SetStringField(TEXT("event_hint"), View.EventHint);
                    TArray<TSharedPtr<FJsonValue>> Offers;
                    for (const FString& Label : View.EventOffers)
                    {
                        Offers.Add(MakeShared<FJsonValueString>(Label));
                    }
                    State->SetArrayField(TEXT("event_offers"), Offers);
                }
                if (bExpeditionBuild)
                {
                    const auto& View = Controller->RunView;
                    State->SetBoolField(TEXT("can_interact"), View.bCanInteract);
                    State->SetNumberField(TEXT("orbs"), View.ElementOrbs);
                    State->SetNumberField(TEXT("spent_orbs"), View.SpentElementOrbs);
                    State->SetNumberField(TEXT("rune_revision"), View.RuneRevision);
                    State->SetBoolField(TEXT("firebolt_chain"), View.bFireBoltChain);
                    State->SetStringField(TEXT("bolt_element"), StaticEnum<EExpeditionBoltElement>()->GetNameStringByValue(
                        static_cast<int64>(View.BoltElement)));
                    State->SetBoolField(TEXT("can_modify_firebolt"), View.bCanModifyFireBolt);
                    State->SetBoolField(TEXT("hammer_claimed"), View.bHammerClaimed);
                    State->SetObjectField(TEXT("build_bag"), FExpeditionBuildProbe::BuildBagView(*Controller));
                    auto* Confirm = FindColdStartRunButton(*PC, TEXT("ConfirmProfessionBuild"));
                    State->SetBoolField(TEXT("build_preview"), Confirm != nullptr);
                    // 只读本次实际显示的玩家预览，不通过实现函数生成一份替代文字。
                    if (const auto* Preview = Confirm ? Cast<UTextBlock>(Confirm->GetParent()->GetChildAt(0)) : nullptr)
                    {
                        State->SetStringField(TEXT("build_preview_text"), Preview->GetText().ToString());
                    }
                    FExpeditionFireBoltProbe::WriteState(*PC, *State);
                    FExpeditionMassCombatProbe::WriteState(*PC, *State);
                    FExpeditionDodgeProbe::WriteState(*PC, *State);
                    FExpeditionStanderCombatProbe::WriteState(*PC, *State);
                }
                if (bFloorTravel)
                {
                    State->SetBoolField(TEXT("can_interact"), Controller->RunView.bCanInteract);
                    State->SetBoolField(TEXT("trophy_taken"), Controller->RunView.bTrophyTaken);
                    State->SetBoolField(TEXT("trophy_deferred"), Controller->RunView.bTrophyDeferred);
                    State->SetStringField(TEXT("trophy_name"), Controller->RunView.BossTrophyName.ToString());
                    State->SetStringField(TEXT("run_message"), Controller->RunView.Message);
                    State->SetNumberField(TEXT("coins"), Controller->RunView.Coins);
                    State->SetNumberField(TEXT("vote_round"), Director->ExitVoteRevision);
                    State->SetStringField(TEXT("exit_votes"), Director->ExitVoteStatus);
                    FExpeditionGuardianProbe::WriteState(*PC, *State);
                }
            }
            if (Director->bExpeditionPartyReady && Director->RunId != ObservedCheckpointRun)
            {
                // 每个加载后的世界读取一次已落盘的点位，避免把内存里的探索阶段当作保存成功。
                if (const auto* Journal = UExpeditionSessionSubsystem::ReadJournal(Director->ExpeditionId))
                {
                    ObservedCheckpointRun = Director->RunId;
                    ObservedSafeRoom = Journal->Floor.SafeRoom;
                    ObservedCheckpointRevision = Journal->Floor.Revision;
                }
            }
            if (ObservedCheckpointRun.IsValid() && ObservedCheckpointRun == Director->RunId)
            {
                State->SetStringField(TEXT("safe_room"), ObservedSafeRoom.ToString());
                State->SetNumberField(TEXT("checkpoint_revision"), ObservedCheckpointRevision);
            }
        }
    }
    State->SetBoolField(TEXT("local_stander"), Cast<AStanderPlayer>(PC->GetPawn()) != nullptr);
    TArray<TSharedPtr<FJsonValue>> Montages;
    for (const FString& Montage : SeenStanderMontages)
    {
        Montages.Add(MakeShared<FJsonValueString>(Montage));
    }
    State->SetArrayField(TEXT("stander_montages"), Montages);
    FString Output;
    FJsonSerializer::Serialize(State, TJsonWriterFactory<>::Create(&Output));
    FFileHelper::SaveStringToFile(Output, *FPaths::Combine(Folder, Role + TEXT("-state.json")),
                                  FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}
#endif
