// 调用链：RoomNetworkProbe → 隔离角色的正式出征 → 读取支路事件、清房与购买 → 核对个人库存、金币及技能状态。
#if WITH_DEV_AUTOMATION_TESTS
#include "ExpeditionEconomyProbe.h"

#include "AbilitySystem/MyAttributeSet.h"
#include "AbilitySystem/Unified/AbilityDamageService.h"
#include "AbilitySystemComponent.h"
#include "AIController.h"
#include "Backpack/BackpackComponent.h"
#include "BrainComponent.h"
#include "Character/EnemyCharacter.h"
#include "Components/CapsuleComponent.h"
#include "Dom/JsonObject.h"
#include "GameplayEffect.h"
#include "Game/ExpeditionCamp.h"
#include "Game/MyGameInstance.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "MyGameplayTags.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonAugmentTypes.h"
#include "Roguelike/DungeonGenerationRuntime.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Roguelike/ExpeditionSession.h"

namespace
{
    /** 只在测试房主操纵已确认的远征时允许调整站位和击杀夹具。 */
    ADungeonRunDirector* FindReadyRun(APlayerController& Local)
    {
        auto* Director = ADungeonRunDirector::Find(Local.GetWorld());
        return Local.IsLocalController() && Local.HasAuthority() && Director && Director->bExpeditionPartyReady
            ? Director : nullptr;
    }

    /** 物品定义身份与正式商店、背包目录一致。 */
    const FPrimaryAssetId HealthPotion(TEXT("BackpackItem"), TEXT("HealthPotion"));
    const FPrimaryAssetId ManaPotion(TEXT("BackpackItem"), TEXT("ManaPotion"));
}

// 给隔离的新档准备同一张勘测图和已完成的守关票据，两个模式都走营地和大厅的真实授权。
bool FExpeditionEconomyProbe::SetChart(APlayerController& Local, const FString& SeedText, FJsonObject& Result,
                                       FString& Error)
{
    const auto* Game = Local.GetGameInstance<UMyGameInstance>();
    int32 Seed = 0;
    FText Failure;
    if (Local.GetNetMode() != NM_Standalone || ADungeonRunDirector::Find(Local.GetWorld()) || !Game ||
        !Game->SelectedCharacterId.IsValid() || !LexTryParseString(Seed, *SeedText) || Seed < 0 ||
        UExpeditionSessionSubsystem::ReadTicket(Game->SelectedCharacterId, Failure) || !Failure.IsEmpty())
    {
        Error = TEXT("Select a fresh isolated character before preparing the calibration chart");
        return false;
    }
    const FGuid FixtureRun = FGuid::NewGuid();
    const FGuid Character = Game->SelectedCharacterId;
    if (!ExpeditionCamp::RecordCartographerRescue(*Game, Seed, Failure, FixtureRun) ||
        !UExpeditionSessionSubsystem::SetTicket(Character, FixtureRun, true, false, Failure) ||
        !UExpeditionSessionSubsystem::SetTicket(Character, FixtureRun, true, true, Failure, false, true))
    {
        Error = Failure.ToString();
        return false;
    }
    Result.SetNumberField(TEXT("seed"), Seed);
    return true;
}

// 保留经济测试的原路线，单独记录可选支房及其冻结的任务目标。实际接取仍通过所属玩家的 HUD。
bool FExpeditionEconomyProbe::ReadRoute(APlayerController& Local, const FString&, FJsonObject& Result,
                                        FString& Error)
{
    const auto* Director = FindReadyRun(Local);
    const auto* Generation = Director ? Director->GetGeneration() : nullptr;
    const auto* Profile = Director ? Director->Profile.Get() : nullptr;
    if (!Generation || !Profile)
    {
        Error = TEXT("The authoritative floor and its economy settings are not ready");
        return false;
    }
    const auto& Manifest = Generation->Manifest;
    if (Director->Rooms.Num() != Manifest.Layout.Rooms.Num())
    {
        Error = TEXT("The run has not published all generated room roles");
        return false;
    }
    const int32 Bounty = Manifest.Content.FindBountyRoom(Manifest.Layout);
    TArray<TSharedPtr<FJsonValue>> Route;
    TArray<TSharedPtr<FJsonValue>> EventRooms;
    for (int32 Index = 1; Index < Manifest.Layout.Rooms.Num(); ++Index)
    {
        const auto& Room = Manifest.Layout.Rooms[Index];
        auto Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("id"), Room.RoomId.ToString());
        // 事件房复用支路几何，几何模板仍是宝箱。服务类型必须采用导演的实际角色。
        const auto Role = Director->Rooms[Index].Role;
        Entry->SetStringField(TEXT("role"), StaticEnum<EDungeonRoomRole>()->GetNameStringByValue(int64(Role)));
        Entry->SetBoolField(TEXT("bounty"), Index == Bounty);
        Entry->SetNumberField(TEXT("x"), Room.Cell.X);
        Entry->SetNumberField(TEXT("y"), Room.Cell.Y);
        if (const auto* Formation = Manifest.Content.FindFormation(Manifest.Layout, Index))
        {
            Entry->SetStringField(TEXT("formation"), Formation->Id.ToString());
            Entry->SetNumberField(TEXT("bonus"), Formation->BountyCoins);
            Entry->SetNumberField(TEXT("health_scale"), Formation->NormalHealthScale);
        }
        if (Index >= Manifest.Layout.MainPathLength && Index != Bounty)
        {
            EventRooms.Add(MakeShared<FJsonValueObject>(Entry));
        }
        else
        {
            Route.Add(MakeShared<FJsonValueObject>(Entry));
        }
    }
    TArray<TSharedPtr<FJsonValue>> EventOffers;
    for (const auto& Offer : Manifest.FloorEvent.Offers)
    {
        auto Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("id"), Offer.Reward.Id.ToString());
        Entry->SetNumberField(TEXT("version"), Offer.Reward.Version);
        Entry->SetNumberField(TEXT("marks"), Offer.Reward.Marks);
        TArray<TSharedPtr<FJsonValue>> Targets;
        for (const FName Target : Offer.Targets)
        {
            Targets.Add(MakeShared<FJsonValueString>(Target.ToString()));
        }
        Entry->SetArrayField(TEXT("targets"), Targets);
        EventOffers.Add(MakeShared<FJsonValueObject>(Entry));
    }
    TArray<TSharedPtr<FJsonValue>> Offers;
    for (const auto& Offer : Profile->Offers)
    {
        auto Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("item"), Offer.ItemId.PrimaryAssetName.ToString());
        Entry->SetNumberField(TEXT("price"), Offer.Price);
        Offers.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Result.SetNumberField(TEXT("seed"), Manifest.Layout.Seed);
    Result.SetBoolField(TEXT("veteran"), Manifest.Content.bVeteranBounty);
    Result.SetArrayField(TEXT("route"), Route);
    Result.SetArrayField(TEXT("event_rooms"), EventRooms);
    Result.SetArrayField(TEXT("event_offers"), EventOffers);
    Result.SetArrayField(TEXT("offers"), Offers);
    Result.SetNumberField(TEXT("combat_coins"), Profile->CombatCoins);
    Result.SetNumberField(TEXT("elite_coins"), Profile->EliteCoins);
    Result.SetNumberField(TEXT("boss_coins"), Profile->BossCoins);
    return true;
}

// 只放置测试队员。访问、入场、生成、门锁和安全点仍由导演的正常逐帧流程建立。
bool FExpeditionEconomyProbe::MoveParty(APlayerController& Local, const FString& RoomName, FJsonObject&,
                                        FString& Error)
{
    auto* Director = FindReadyRun(Local);
    const FName TargetRoom(*RoomName);
    const int32 Index = Director ? Director->Rooms.IndexOfByPredicate([TargetRoom](const FDungeonRoomProgress& Room)
    {
        return Room.RoomId == TargetRoom;
    }) : INDEX_NONE;
    if (Index == INDEX_NONE || Director->Phase != EDungeonRunPhase::Exploring || Director->ActiveRoom != INDEX_NONE)
    {
        Error = TEXT("Move the test party only between encounters in a generated room");
        return false;
    }
    const FVector Center = Director->GetRoomCenter(Index);
    for (auto It = Local.GetWorld()->GetPlayerControllerIterator(); It; ++It)
    {
        auto* Member = Cast<ADungeonRunController>(It->Get());
        auto* Pawn = Member ? Cast<ADungeonPlayerCharacter>(Member->GetPawn()) : nullptr;
        if (!Pawn || Pawn->IsDungeonDowned() || !Member->GetExpeditionCharacterId().IsValid())
        {
            Error = TEXT("A prepared living expedition member is missing");
            return false;
        }
        const FVector Destination = Center + FVector(Member == &Local ? -105.f : 105.f, 0.f,
            Pawn->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 5.f);
        Pawn->GetCharacterMovement()->StopMovementImmediately();
        if (!Pawn->SetActorLocation(Destination, false, nullptr, ETeleportType::TeleportPhysics))
        {
            Error = TEXT("Could not position the test party inside the real room");
            return false;
        }
        Director->LastSafeLocations.Add(Pawn, Destination);
        Member->ClientSetLocation(Destination, Pawn->GetActorRotation());
        Pawn->ForceNetUpdate();
        if (Director->Rooms[Index].Role == EDungeonRoomRole::Merchant)
        {
            // 仅安排可重复的药水恢复基线。商店定价、服务器扣款及药水效果仍走生产逻辑。
            auto* ASC = Pawn->GetAbilitySystemComponent();
            const auto Health = UMyAttributeSet::GetHealthAttribute();
            const auto Mana = UMyAttributeSet::GetManaAttribute();
            ASC->SetNumericAttributeBase(Health, .5f * ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
            ASC->SetNumericAttributeBase(Mana, .5f * ASC->GetNumericAttribute(UMyAttributeSet::GetMaxManaAttribute()));
        }
    }
    return true;
}

// 以正式伤害服务结束已生成的一波。快照身份后再击杀，避免死亡回调使目标表迭代失效。
bool FExpeditionEconomyProbe::ClearWave(APlayerController& Local, const FString& RoomName, FJsonObject& Result,
                                        FString& Error)
{
    auto* Director = FindReadyRun(Local);
    const int32 Index = Director ? Director->ActiveRoom : INDEX_NONE;
    auto* Pawn = Cast<ACharacter>(Local.GetPawn());
    const FName ExpectedRoom(*RoomName);
    const bool bCleared = Director && Director->Rooms.ContainsByPredicate([ExpectedRoom](const FDungeonRoomProgress& Room)
    {
        return Room.RoomId == ExpectedRoom && Room.Phase == EDungeonRoomPhase::Cleared;
    });
    Result.SetBoolField(TEXT("cleared"), bCleared);
    if (!Director || !Pawn || !Director->Rooms.IsValidIndex(Index) ||
        Director->Rooms[Index].RoomId != ExpectedRoom || !Director->SpawnQueue.IsEmpty())
    {
        Result.SetBoolField(TEXT("ready"), false);
        return true;
    }
    FAbilitySourceToken Source;
    if (!AbilityExecutionIdentity::CaptureSource(Pawn, Source, Error))
    {
        return false;
    }
    TArray<FPureMassCombatTarget> Targets;
    TArray<TSharedPtr<FJsonValue>> Actors;
    for (const auto& Pair : Director->ActorTargets)
    {
        auto* Enemy = Cast<AEnemyCharacter>(Pair.Key.Get());
        if (!Enemy || Director->OptionalActors.Contains(Enemy))
        {
            continue;
        }
        if (auto* AI = Cast<AAIController>(Enemy->GetController()))
        {
            AI->StopMovement();
            if (auto* Brain = AI->GetBrainComponent())
            {
                Brain->StopLogic(TEXT("Isolated economy sample"));
            }
        }
        auto* ASC = Enemy->GetAbilitySystemComponent();
        ASC->CancelAllAbilities();
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("class"), Enemy->GetClass()->GetPathName());
        Row->SetNumberField(TEXT("max_health"), ASC->GetNumericAttribute(UMyAttributeSet::GetMaxHealthAttribute()));
        Actors.Add(MakeShared<FJsonValueObject>(Row));
        Targets.Add(FPureMassCombatTarget::FromActor(Enemy));
    }
    const int32 ActorsToKill = Targets.Num();
    for (const auto& Pair : Director->MassTargets)
    {
        if (!Director->OptionalMass.Contains(Pair.Key))
        {
            Targets.Emplace(Pair.Key);
        }
    }
    if (Targets.IsEmpty())
    {
        Result.SetBoolField(TEXT("ready"), false);
        return true;
    }
    FDamageEffectParams Damage;
    Damage.DamageGameplayEffectClass =
        LoadClass<UGameplayEffect>(nullptr, TEXT("/Game/BluePrints/AbilitySystem/Player/Effect/GE_Damage.GE_Damage_C"));
    Damage.DamageType = FMyGameplayTags::Get().Damage_Physics;
    Damage.BaseDamage = 1.e6f;
    if (!Damage.DamageGameplayEffectClass)
    {
        Error = TEXT("Could not resolve the real damage GE for the isolated trial");
        return false;
    }
    const int32 Wave = Director->Rooms[Index].Wave;
    for (const auto& Target : Targets)
    {
        FAbilityTargetToken Token;
        if (!AbilityExecutionIdentity::CaptureTarget(Source, Target, Token, Error) ||
            !AbilityDamageService::Apply(Source, Token, Damage).bKilled)
        {
            Error = TEXT("A required enemy did not complete the real damage and kill path");
            return false;
        }
    }
    Result.SetBoolField(TEXT("ready"), true);
    Result.SetNumberField(TEXT("wave"), Wave);
    Result.SetNumberField(TEXT("mass"), Targets.Num() - ActorsToKill);
    Result.SetArrayField(TEXT("actors"), Actors);
    return true;
}

// 采样所属客户端的复制账本、药水库存和实际属性，字段无需修改正式存档。
bool FExpeditionEconomyProbe::ReadPlayer(APlayerController& Local, const FString&, FJsonObject& Result,
                                         FString& Error)
{
    const auto* Run = Cast<ADungeonRunController>(&Local);
    const auto* State = Run ? Run->GetPlayerState<AMyPlayerState>() : nullptr;
    const auto* ASC = State ? State->GetAbilitySystemComponent() : nullptr;
    if (!ASC)
    {
        Error = TEXT("The local expedition member has no replicated player state");
        return false;
    }
    int32 HealthCount = 0;
    int32 ManaCount = 0;
    const auto Backpack = State->ExportBackpackSnapshot();
    for (const auto& Slot : Backpack.Slots)
    {
        if (Slot.ItemDefinitionId == HealthPotion)
        {
            HealthCount += Slot.Quantity;
        }
        if (Slot.ItemDefinitionId == ManaPotion)
        {
            ManaCount += Slot.Quantity;
        }
    }
    Result.SetNumberField(TEXT("health_potions"), HealthCount);
    Result.SetNumberField(TEXT("mana_potions"), ManaCount);
    Result.SetNumberField(TEXT("health"), ASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute()));
    Result.SetNumberField(TEXT("mana"), ASC->GetNumericAttribute(UMyAttributeSet::GetManaAttribute()));
    Result.SetNumberField(TEXT("coins"), Run->RunView.Coins);
    Result.SetNumberField(TEXT("orbs"), Run->RunView.ElementOrbs);
    Result.SetBoolField(TEXT("hammer_equipped"), Backpack.Equipment.ContainsByPredicate([](const FEquipmentSlot& Slot)
    {
        return Slot.ItemDefinitionId == FPrimaryAssetId(TEXT("BackpackItem"), TEXT("StanderWeaponHammer"));
    }));
    const auto& Augments = Run->GetAugmentView();
    TArray<TSharedPtr<FJsonValue>> Choices;
    for (const auto& Card : Augments.Choices)
    {
        Choices.Add(MakeShared<FJsonValueString>(Card.Id.ToString()));
    }
    Result.SetArrayField(TEXT("unchosen_cards"), Choices);
    Result.SetNumberField(TEXT("chosen_cards"), Augments.OwnedTitles.Num());
    return true;
}

// 按测试职业施放一瓶已购买的药水。房主预置半血、半法力后，客户端通过正式 RPC 消耗。
bool FExpeditionEconomyProbe::UsePotion(APlayerController& Local, const FString& ItemName, FJsonObject& Result,
                                        FString& Error)
{
    auto* Run = Cast<ADungeonRunController>(&Local);
    const auto* State = Run ? Run->GetPlayerState<AMyPlayerState>() : nullptr;
    const auto* Director = ADungeonRunDirector::Find(Local.GetWorld());
    const FPrimaryAssetId Item(TEXT("BackpackItem"), FName(*ItemName));
    if (!State || !Director || Director->Phase != EDungeonRunPhase::Exploring ||
        (Item != HealthPotion && Item != ManaPotion))
    {
        Error = TEXT("Potion samples must use a real item during exploration");
        return false;
    }
    const auto Bag = State->ExportBackpackSnapshot();
    const int32 Index = Bag.Slots.IndexOfByPredicate([Item](const FBackpackSnapshotSlot& Slot)
    {
        return !Slot.IsEmpty() && Slot.ItemDefinitionId == Item;
    });
    if (Index == INDEX_NONE)
    {
        Error = TEXT("The purchased potion is not in the player's working backpack");
        return false;
    }
    Run->ServerRequestUse(Index);
    Result.SetStringField(TEXT("item"), ItemName);
    return true;
}
#endif
