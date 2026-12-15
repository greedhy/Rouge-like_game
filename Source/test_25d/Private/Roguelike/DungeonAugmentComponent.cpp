// 调用链：导演/角色事件 → UnLua 候选与效果规则 → 原生结算 → 复制本人 HUD 状态。
#include "Roguelike/DungeonAugmentComponent.h"

#include "DungeonAugmentEffects.h"
#include "AbilitySystem/Ability/MyFireBolt.h"
#include "AbilitySystem/Unified/AbilityRuntimeRecipeComponent.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "Misc/ScopeExit.h"
#include "MyGameplayTags.h"
#include "Net/UnrealNetwork.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/DungeonRunEconomy.h"
#include "UnLuaModule.h"

DEFINE_LOG_CATEGORY_STATIC(LogDungeonAugments, Log, All);

namespace
{
    constexpr int32 OfferSize = 3;
    constexpr int32 MaxChoices = 2;
    const char* const Events[] = {"room_clear", "normal_kill", "elite_kill", "on_choose"};
    const char* const Actions[] = {"coins", "heal_percent", "mana_percent", "fire_afterglow", "commission_coins"};

    bool IsCoinAction(EDungeonAugmentAction Action)
    {
        return Action == EDungeonAugmentAction::Coins || Action == EDungeonAugmentAction::CommissionCoins;
    }

    void PushRuleIds(lua_State* Lua, const TArray<FDungeonAugmentRule>& Rules)
    {
        lua_createtable(Lua, Rules.Num(), 0);
        for (int32 Index = 0; Index < Rules.Num(); ++Index)
        {
            lua_pushstring(Lua, TCHAR_TO_UTF8(*Rules[Index].Card.Id.ToString()));
            lua_rawseti(Lua, -2, Index + 1);
        }
    }

    // 保护 Lua 栈并每次读取当前模块函数。脚本失败时调用者可沿用原结算。
    bool CallRule(UObject& Context, const char* Function, int32 ArgCount, TFunctionRef<void(lua_State*)> PushArgs,
                  TFunctionRef<bool(lua_State*)> ReadResult)
    {
        auto* Module = FModuleManager::GetModulePtr<IUnLuaModule>(TEXT("UnLua"));
        auto* Env = Module ? Module->GetEnv(&Context) : nullptr;
        if (!Env)
        {
            return false;
        }
        auto* Lua = Env->GetMainState();
        const int32 StackTop = lua_gettop(Lua);
        ON_SCOPE_EXIT
        {
            lua_settop(Lua, StackTop);
        };
        auto Run = [Lua, Function](int32 Args)
        {
            if (lua_pcall(Lua, Args, 1, 0) == LUA_OK)
            {
                return true;
            }
            const char* Error = lua_tostring(Lua, -1);
            UE_LOG(LogDungeonAugments, Warning, TEXT("%hs: %s"), Function,
                   Error ? UTF8_TO_TCHAR(Error) : TEXT("Lua error"));
            return false;
        };

        lua_getglobal(Lua, "require");
        lua_pushliteral(Lua, "Gameplay.DungeonAugments");
        if (!Run(1) || !lua_istable(Lua, -1))
        {
            return false;
        }
        lua_pushstring(Lua, Function);
        lua_rawget(Lua, -2);
        if (!lua_isfunction(Lua, -1))
        {
            UE_LOG(LogDungeonAugments, Warning, TEXT("Missing DungeonAugments function %hs"), Function);
            return false;
        }
        PushArgs(Lua);
        if (!Run(ArgCount))
        {
            return false;
        }
        if (!ReadResult(Lua))
        {
            UE_LOG(LogDungeonAugments, Warning, TEXT("Invalid DungeonAugments result from %hs"), Function);
            return false;
        }
        return true;
    }

    // 只读取表中的原始字段，验证期间不会执行脚本元方法。
    void PushField(lua_State* Lua, const char* Key)
    {
        lua_pushstring(Lua, Key);
        lua_rawget(Lua, -2);
    }

    FString ReadText(lua_State* Lua, const char* Key, size_t MaxBytes)
    {
        PushField(Lua, Key);
        size_t Length = 0;
        const char* Value = lua_type(Lua, -1) == LUA_TSTRING ? lua_tolstring(Lua, -1, &Length) : nullptr;
        const FString Text = Value && Length <= MaxBytes ? UTF8_TO_TCHAR(Value) : TEXT("");
        lua_pop(Lua, 1);
        return Text;
    }

    int32 ReadInteger(lua_State* Lua, int32 Min, int32 Max)
    {
        if (!lua_isinteger(Lua, -1))
        {
            return INDEX_NONE;
        }
        const lua_Integer Value = lua_tointeger(Lua, -1);
        return Value >= Min && Value <= Max ? static_cast<int32>(Value) : INDEX_NONE;
    }

    // 将 Lua 描述转成固定动作。金额、恢复比例和节拍上限在宿主独立校验。
    bool ReadRule(lua_State* Lua, FDungeonAugmentRule& Rule)
    {
        const FString Id = ReadText(Lua, "id", 48);
        Rule.Card.Title = ReadText(Lua, "title", 120);
        Rule.Card.Description = ReadText(Lua, "description", 360);
        const FString Rarity = ReadText(Lua, "rarity", 12);
        const FString Trigger = ReadText(Lua, "trigger", 24);
        const FString Action = ReadText(Lua, "action", 24);
        int32 TriggerIndex = INDEX_NONE;
        int32 ActionIndex = INDEX_NONE;
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Events); ++Index)
        {
            if (Trigger == UTF8_TO_TCHAR(Events[Index]))
            {
                TriggerIndex = Index;
            }
        }
        for (int32 Index = 0; Index < UE_ARRAY_COUNT(Actions); ++Index)
        {
            if (Action == UTF8_TO_TCHAR(Actions[Index]))
            {
                ActionIndex = Index;
            }
        }
        PushField(Lua, "every");
        Rule.Every = ReadInteger(Lua, 1, TriggerIndex == 0 ? 1 : 100);
        lua_pop(Lua, 1);
        PushField(Lua, "amount");
        Rule.Amount = ReadInteger(Lua, 1, 50);
        lua_pop(Lua, 1);
        Rule.Card.Id = FName(*Id);
        if (Id.IsEmpty() || Rule.Card.Id.IsNone() || Rule.Card.Title.IsEmpty() || Rule.Card.Description.IsEmpty() ||
            TriggerIndex == INDEX_NONE || ActionIndex == INDEX_NONE || Rule.Every == INDEX_NONE ||
            Rule.Amount == INDEX_NONE || (Rarity != TEXT("common") && Rarity != TEXT("rare")))
        {
            return false;
        }
        Rule.Card.Rarity = Rarity == TEXT("rare") ? EDungeonAugmentRarity::Rare : EDungeonAugmentRarity::Common;
        Rule.Trigger = static_cast<EDungeonAugmentEvent>(TriggerIndex);
        Rule.Action = static_cast<EDungeonAugmentAction>(ActionIndex);
        if ((IsCoinAction(Rule.Action) && Rule.Trigger != EDungeonAugmentEvent::RoomClear) ||
            (Rule.Trigger == EDungeonAugmentEvent::OnChoose) != (Rule.Action == EDungeonAugmentAction::FireAfterglow) ||
            (Rule.Action == EDungeonAugmentAction::FireAfterglow && (Id != TEXT("fire_afterglow") || Rule.Every != 1)))
        {
            return false;
        }
        if (Rule.Action == EDungeonAugmentAction::CommissionCoins)
        {
            PushField(Lua, "room_goal");
            Rule.RoomGoal = ReadInteger(Lua, 1, 16);
            lua_pop(Lua, 1);
            PushField(Lua, "completed_amount");
            Rule.CompletedAmount = ReadInteger(Lua, Rule.Amount + 1, 50);
            lua_pop(Lua, 1);
            if (Id != TEXT("directed_commission") || Rule.RoomGoal == INDEX_NONE || Rule.CompletedAmount == INDEX_NONE)
            {
                return false;
            }
        }
        PushField(Lua, "presentation");
        const bool bNoPresentation = lua_isnil(Lua, -1);
        const bool bWarmEcho = lua_type(Lua, -1) == LUA_TSTRING && lua_rawlen(Lua, -1) == sizeof("warm_echo") - 1 &&
                               FCStringAnsi::Strcmp(lua_tostring(Lua, -1), "warm_echo") == 0;
        lua_pop(Lua, 1);
        // 脚本只能为有效的清场回血选择已注册表现，不接收资产路径或任意标签。
        Rule.bWarmEcho = bWarmEcho && Rule.Trigger == EDungeonAugmentEvent::RoomClear &&
                         Rule.Action == EDungeonAugmentAction::HealPercent;
        if (!bNoPresentation && !Rule.bWarmEcho)
        {
            UE_LOG(LogDungeonAugments, Warning, TEXT("Invalid presentation for dungeon augment %s"), *Id);
            return false;
        }
        return true;
    }

    int32 KillsFor(EDungeonAugmentEvent Event, int32 NormalKills, int32 EliteKills)
    {
        return Event == EDungeonAugmentEvent::NormalKill ? NormalKills : EliteKills;
    }
} // namespace

// 刻印由控制器持有，换 Pawn 不丢失本局选项。组件本身无需 Tick。
UDungeonAugmentComponent::UDungeonAugmentComponent()
{
    SetIsReplicatedByDefault(true);
}

void UDungeonAugmentComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);
    DOREPLIFETIME_CONDITION(UDungeonAugmentComponent, View, COND_OwnerOnly);
}

void UDungeonAugmentComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (GetOwner()->HasAuthority())
    {
        ObserveRun({});
    }
    Super::EndPlay(Reason);
}

void UDungeonAugmentComponent::ObserveRun(FGuid RunId)
{
    if (!GetOwner()->HasAuthority())
    {
        return;
    }
    if (View.RunId == RunId)
    {
        // 导演已有周期性视图更新，脚本重载恢复后可补发之前失败的候选。
        if (!bResolvingEvent && NextOfferRetryAt > 0.0 && GetWorld()->GetTimeSeconds() >= NextOfferRetryAt)
        {
            CreatePendingOffer(bRetryWithoutFireAfterglow);
        }
        return;
    }
    View = {};
    View.RunId = RunId;
    RoomReceipts.Reset();
    CommissionRooms.Reset();
    PendingRules.Reset();
    OwnedRules.Reset();
    RestoredChoiceSeed.Reset();
    ClearedCount = 0;
    PreviousFloorClears = 0;
    NormalKills = 0;
    EliteKills = 0;
    NextOfferRetryAt = 0.0;
    bRetryWithoutFireAfterglow = false;
    bSuppressFireAfterglowForOffer = false;
    bHasRerolled = false;
    LastWarmEchoFrame = MAX_uint64;
    RemoveFireAfterglow();
    MarkChanged();
}

int32 UDungeonAugmentComponent::HandleRoomClear(FGuid RunId, FName Room, int32 ClearedRooms)
{
    if (!GetOwner()->HasAuthority() || !RunId.IsValid() || Room.IsNone() || ClearedRooms < 1 || bResolvingEvent)
    {
        return 0;
    }
    ObserveRun(RunId);
    if (RoomReceipts.Contains(Room))
    {
        return 0;
    }
    RoomReceipts.Add(Room);
    ClearedCount = FMath::Max(ClearedCount, PreviousFloorClears + ClearedRooms);
    const int32 Coins = ResolveEvent(EDungeonAugmentEvent::RoomClear);
    if (View.RunId == RunId)
    {
        CreatePendingOffer();
    }
    return Coins;
}

bool UDungeonAugmentComponent::TryChoose(FGuid RunId, int32 Serial, FName CardId)
{
    if (!GetOwner()->HasAuthority() || !RunId.IsValid() || View.RunId != RunId || View.OfferSerial != Serial ||
        bResolvingEvent)
    {
        return false;
    }
    const auto* Rule = PendingRules.FindByPredicate(
        [CardId](const FDungeonAugmentRule& Choice)
        {
            return Choice.Card.Id == CardId;
        });
    if (!Rule)
    {
        return false;
    }
    TGuardValue<bool> Guard(bResolvingEvent, true);
    const auto Choice = *Rule;
    if (Choice.Action == EDungeonAugmentAction::FireAfterglow && !TryInstallFireAfterglow(RunId, Serial, Choice.Amount))
    {
        if (View.RunId == RunId && View.OfferSerial == Serial)
        {
            // 技能或配方可能在发卡后改变。保留领取次数，只在替补候选通过校验后交换可见卡面。
            // 排除持续到本轮领取结束，付费重抽也沿用已确认的结果。
            bSuppressFireAfterglowForOffer = true;
            CreatePendingOffer(true);
        }
        return false;
    }
    auto& Taken = OwnedRules.Add_GetRef(Choice);
    Taken.KillsAtChoice = KillsFor(Taken.Trigger, NormalKills, EliteKills);
    View.OwnedTitles.Add(Taken.Card.Title);
    if (Taken.Action == EDungeonAugmentAction::CommissionCoins)
    {
        View.Commission.Title = Taken.Card.Title;
        View.Commission.Goal = Taken.RoomGoal;
    }
    PendingRules.Reset();
    View.Choices.Reset();
    View.RerollCost = 0;
    bSuppressFireAfterglowForOffer = false;
    CreatePendingOffer();
    MarkChanged();
    return true;
}

bool UDungeonAugmentComponent::TryReroll(FGuid RunId, int32 Serial, UDungeonRunEconomy& Economy)
{
    const auto* Controller = CastChecked<ADungeonRunController>(GetOwner());
    const int32 Price = View.RerollCost;
    const auto* State = Controller->GetPlayerState<AMyPlayerState>();
    if (!Controller->HasAuthority() || !RunId.IsValid() || View.RunId != RunId || View.OfferSerial != Serial ||
        bResolvingEvent || bHasRerolled || Price <= 0 || PendingRules.IsEmpty() || !IsValid(State) ||
        State->GetPlayerController() != Controller || Economy.GetBalance(State->GetPlayerId()) < Price)
    {
        return false;
    }
    // 旧候选仍在服役，先完成 Lua 抽取和原生校验。扣费成功后才发布新序号。
    TGuardValue<bool> Guard(bResolvingEvent, true);
    TArray<FDungeonAugmentRule> Replacement;
    if (!BuildPendingRules(Replacement, bSuppressFireAfterglowForOffer, true) || View.RunId != RunId ||
        View.OfferSerial != Serial || !IsValid(State) || Controller->GetPlayerState<AMyPlayerState>() != State ||
        !Economy.SpendAugmentReroll(RunId, *State, Price))
    {
        return false;
    }
    bHasRerolled = true;
    View.LastTrigger = FString::Printf(TEXT("重抽花费 %d 金币"), Price);
    PublishOffer(MoveTemp(Replacement), 0);
    return true;
}

bool UDungeonAugmentComponent::TryInstallFireAfterglow(FGuid RunId, int32 Serial, int32 Percent)
{
    auto* Controller = CastChecked<ADungeonRunController>(GetOwner());
    const auto* FireBolt = DungeonAugmentEffects::FindLearnedFireBolt(*Controller);
    if (!FireBolt)
    {
        return false;
    }
    auto* State = Controller->GetPlayerState<AMyPlayerState>();
    auto* Recipes = State->RuntimeRecipeComponent.Get();
    const auto Tag = FMyGameplayTags::Get().Abilities_Fire_FireBolt;
    FString Error;
    if (Recipes->GetRevision(Tag) == 0)
    {
        const auto* Base = FireBolt->BuildRuntimeBaseGraph(Recipes, Error);
        if (!Base || !Recipes->RegisterBase(Tag, Base, Error))
        {
            UE_LOG(LogDungeonAugments, Verbose, TEXT("Fire Afterglow base was rejected: %s"), *Error);
            return false;
        }
    }
    // 注册基础的同步观察者可能已经重置局状态、替换 PlayerState 或移除正式技能。
    if (View.RunId != RunId || View.OfferSerial != Serial || !IsValid(Recipes) ||
        Controller->GetPlayerState<AMyPlayerState>() != State ||
        DungeonAugmentEffects::FindLearnedFireBolt(*Controller) != FireBolt)
    {
        return false;
    }

    FireAfterglowRecipes = Recipes;
    FireAfterglowSource = FName(*FString::Printf(TEXT("DungeonAugment.FireAfterglow.%s"), *RunId.ToString()));
    if (!DungeonAugmentEffects::InstallFireAfterglow(*Recipes, FireAfterglowSource, Percent, Error))
    {
        FireAfterglowRecipes.Reset();
        FireAfterglowSource = NAME_None;
        UE_LOG(LogDungeonAugments, Verbose, TEXT("Fire Afterglow contribution was rejected: %s"), *Error);
        return false;
    }
    // 刻印来源在广播前已登记，若广播导致离局，ObserveRun 已撤销它。
    if (View.RunId != RunId || View.OfferSerial != Serial)
    {
        return false;
    }
    if (Controller->GetPlayerState<AMyPlayerState>() != State ||
        DungeonAugmentEffects::FindLearnedFireBolt(*Controller) != FireBolt)
    {
        RemoveFireAfterglow();
        return false;
    }
    return true;
}

void UDungeonAugmentComponent::RemoveFireAfterglow()
{
    auto* Recipes = FireAfterglowRecipes.Get();
    const FName Source = FireAfterglowSource;
    FireAfterglowRecipes.Reset();
    FireAfterglowSource = NAME_None;
    if (Recipes && !Source.IsNone())
    {
        DungeonAugmentEffects::RemoveFireAfterglow(*Recipes, Source);
    }
}

// 里程碑累计进度与当前待选分离，下一次机会在领取后才生成。
void UDungeonAugmentComponent::CreatePendingOffer(bool bReplaceWithoutFireAfterglow)
{
    if (!View.RunId.IsValid() || (!PendingRules.IsEmpty() && !bReplaceWithoutFireAfterglow) ||
        OwnedRules.Num() >= MaxChoices)
    {
        return;
    }
    NextOfferRetryAt = 0.0;
    bRetryWithoutFireAfterglow = bReplaceWithoutFireAfterglow;
    int32 Earned = 0;
    if (!CallRule(
            *GetOwner(), "EarnedChoices", 1,
            [this](lua_State* Lua)
            {
                lua_pushinteger(Lua, ClearedCount);
            },
            [&Earned](lua_State* Lua)
            {
                Earned = ReadInteger(Lua, 0, MaxChoices);
                return Earned != INDEX_NONE;
            }))
    {
        NextOfferRetryAt = GetWorld()->GetTimeSeconds() + 2.0;
        return;
    }
    if (Earned <= OwnedRules.Num())
    {
        return;
    }
    TArray<FDungeonAugmentRule> NewRules;
    if (!BuildPendingRules(NewRules, bReplaceWithoutFireAfterglow, false))
    {
        NextOfferRetryAt = GetWorld()->GetTimeSeconds() + 2.0;
        return;
    }
    int32 RerollCost = 0;
    if (!bHasRerolled)
    {
        CallRule(
            *GetOwner(), "RerollCost", 0,
            [](lua_State*)
            {
            },
            [&RerollCost](lua_State* Lua)
            {
                const int32 Price = ReadInteger(Lua, 0, 50);
                if (Price == INDEX_NONE)
                {
                    return false;
                }
                RerollCost = Price;
                return true;
            });
    }
    PublishOffer(MoveTemp(NewRules), RerollCost);
}

// 首发和重抽共用候选验证。重抽用当前序号派生自己的种子，并额外证明有新卡。
bool UDungeonAugmentComponent::BuildPendingRules(TArray<FDungeonAugmentRule>& NewRules,
                                                 bool bReplaceWithoutFireAfterglow, bool bReroll)
{
    const auto* Controller = CastChecked<ADungeonRunController>(GetOwner());
    const auto* State = Controller->GetPlayerState<APlayerState>();
    const uint32 PlayerSeed = RestoredChoiceSeed.Get(
        HashCombineFast(GetTypeHash(View.RunId), GetTypeHash(State ? State->GetPlayerId() : 0)));
    const uint32 MilestoneSeed = HashCombineFast(PlayerSeed, GetTypeHash(OwnedRules.Num() + 1));
    const uint32 Seed = bReroll ? HashCombineFast(MilestoneSeed, GetTypeHash(View.OfferSerial)) : MilestoneSeed;
    const bool bSupportsFireAfterglow =
        !bReplaceWithoutFireAfterglow && DungeonAugmentEffects::FindLearnedFireBolt(*Controller);
    TSet<FName> Previous;
    if (bReroll)
    {
        for (const auto& Rule : PendingRules)
        {
            Previous.Add(Rule.Card.Id);
        }
    }
    auto Push = [&](lua_State* Lua)
    {
        lua_pushinteger(Lua, Seed);
        PushRuleIds(Lua, OwnedRules);
        lua_pushboolean(Lua, bSupportsFireAfterglow);
        if (bReroll)
        {
            PushRuleIds(Lua, PendingRules);
        }
    };
    auto Read = [&](lua_State* Lua)
    {
        if (!lua_istable(Lua, -1))
        {
            return false;
        }
        const size_t Count = lua_rawlen(Lua, -1);
        if (bReroll && Count == 0)
        {
            return true;
        }
        if (Count != OfferSize)
        {
            return false;
        }
        TSet<FName> Seen;
        for (const auto& Rule : OwnedRules)
        {
            Seen.Add(Rule.Card.Id);
        }
        bool bContainsNewCard = false;
        for (int32 Index = 1; Index <= OfferSize; ++Index)
        {
            FDungeonAugmentRule Rule;
            lua_rawgeti(Lua, -1, Index);
            const bool bValid = lua_istable(Lua, -1) && ReadRule(Lua, Rule);
            lua_pop(Lua, 1);
            if (!bValid || Seen.Contains(Rule.Card.Id) ||
                (Rule.Action == EDungeonAugmentAction::FireAfterglow && !bSupportsFireAfterglow))
            {
                return false;
            }
            Seen.Add(Rule.Card.Id);
            bContainsNewCard |= !Previous.Contains(Rule.Card.Id);
            NewRules.Add(MoveTemp(Rule));
        }
        return bContainsNewCard;
    };
    return CallRule(*GetOwner(), "BuildOffer", bReroll ? 4 : 3, Push, Read) && NewRules.Num() == OfferSize;
}

// 一次发布替换已冻结的集合，并使原按钮携带的请求失效。
void UDungeonAugmentComponent::PublishOffer(TArray<FDungeonAugmentRule>&& NewRules, int32 RerollCost)
{
    PendingRules = MoveTemp(NewRules);
    NextOfferRetryAt = 0.0;
    bRetryWithoutFireAfterglow = false;
    ++View.OfferSerial;
    View.RerollCost = RerollCost;
    View.Choices.Reset();
    for (const auto& Rule : PendingRules)
    {
        View.Choices.Add(Rule.Card);
    }
    MarkChanged();
}

void UDungeonAugmentComponent::RecordKill(FName VictimRoom, bool bElite)
{
    if (!GetOwner()->HasAuthority() || OwnedRules.IsEmpty() || bResolvingEvent)
    {
        return;
    }
    const auto* Director = ADungeonRunDirector::Find(GetWorld());
    if (!Director || Director->RunId != View.RunId || Director->Phase != EDungeonRunPhase::Encounter ||
        !Director->Rooms.IsValidIndex(Director->ActiveRoom) ||
        Director->Rooms[Director->ActiveRoom].RoomId != VictimRoom)
    {
        return;
    }
    const auto Role = Director->Rooms[Director->ActiveRoom].Role;
    if (bElite && (Role == EDungeonRoomRole::Combat || Role == EDungeonRoomRole::Elite))
    {
        UpdateCommission(VictimRoom);
    }
    int32& Count = bElite ? EliteKills : NormalKills;
    if (Count < MAX_int32)
    {
        ++Count;
        ResolveEvent(bElite ? EDungeonAugmentEvent::EliteKill : EDungeonAugmentEvent::NormalKill);
    }
}

// 将去重事实交给 Lua，服务端只接受单次合法步进并记录对应房间收据。
void UDungeonAugmentComponent::UpdateCommission(FName Room)
{
    const int32 Progress = View.Commission.Progress;
    const int32 Goal = View.Commission.Goal;
    if (Progress >= Goal)
    {
        return;
    }
    const bool bCredited = CommissionRooms.Contains(Room);
    int32 NextProgress = Progress;
    auto Push = [&](lua_State* Lua)
    {
        lua_pushliteral(Lua, "elite_kill");
        lua_pushboolean(Lua, bCredited);
        lua_pushinteger(Lua, Progress);
        lua_pushinteger(Lua, Goal);
    };
    auto Read = [&](lua_State* Lua)
    {
        NextProgress = ReadInteger(Lua, Progress, bCredited ? Progress : Progress + 1);
        return NextProgress != INDEX_NONE;
    };
    TGuardValue<bool> Guard(bResolvingEvent, true);
    const FGuid EventRun = View.RunId;
    if (CallRule(*GetOwner(), "AdvanceCommission", 4, Push, Read) && View.RunId == EventRun && NextProgress > Progress)
    {
        CommissionRooms.Add(Room);
        View.Commission.Progress = NextProgress;
        MarkChanged();
    }
}

// 先按原生类型筛选，再调用 Lua 判断触发。恢复回调期间阻止重入刻印事务。
int32 UDungeonAugmentComponent::ResolveEvent(EDungeonAugmentEvent Event)
{
    TGuardValue<bool> Guard(bResolvingEvent, true);
    auto* Controller = CastChecked<ADungeonRunController>(GetOwner());
    const FGuid EventRun = View.RunId;
    int32 Coins = 0;
    TWeakObjectPtr<APawn> EchoTarget;
    for (const auto& Rule : OwnedRules)
    {
        if (Rule.Trigger != Event)
        {
            continue;
        }
        const int32 Progress = Event == EDungeonAugmentEvent::RoomClear
                                   ? 1
                                   : KillsFor(Event, NormalKills, EliteKills) - Rule.KillsAtChoice;
        int32 Amount = 0;
        auto Push = [&](lua_State* Lua)
        {
            lua_pushstring(Lua, Events[static_cast<uint8>(Rule.Trigger)]);
            lua_pushstring(Lua, Actions[static_cast<uint8>(Rule.Action)]);
            lua_pushinteger(Lua, Rule.Every);
            lua_pushinteger(Lua, Rule.Amount);
            lua_pushstring(Lua, Events[static_cast<uint8>(Event)]);
            lua_pushinteger(Lua, Progress);
            lua_pushinteger(Lua, View.Commission.Progress);
            lua_pushinteger(Lua, Rule.RoomGoal);
            lua_pushinteger(Lua, Rule.CompletedAmount);
        };
        auto Read = [&](lua_State* Lua)
        {
            Amount = ReadInteger(Lua, 0, FMath::Max(Rule.Amount, Rule.CompletedAmount));
            return Amount == 0 || Amount == Rule.Amount ||
                   (Amount == Rule.CompletedAmount && View.Commission.Progress >= Rule.RoomGoal);
        };
        if (!CallRule(*Controller, "Resolve", 9, Push, Read) || Amount == 0)
        {
            continue;
        }
        if (IsCoinAction(Rule.Action))
        {
            Coins += Amount;
        }
        else
        {
            const FString Title = Rule.Card.Title;
            const bool bWarmEcho = Rule.bWarmEcho;
            const TWeakObjectPtr<APawn> TargetAtRestore = Controller->GetPawn();
            const bool bRestored =
                DungeonAugmentEffects::Restore(*Controller, Rule.Action == EDungeonAugmentAction::ManaPercent, Amount);
            // GAS 属性委托同步执行。若回调离开本局，停止使用已失效的选项迭代器和快照。
            if (View.RunId != EventRun)
            {
                return 0;
            }
            if (bRestored)
            {
                if (bWarmEcho)
                {
                    EchoTarget = TargetAtRestore;
                }
                View.LastTrigger = FString::Printf(TEXT("触发 · %s"), *Title);
                MarkChanged();
            }
        }
    }
    // 恢复独立结算，表现每位玩家同帧最多一次，并只发给仍持有原角色的 ASC。
    if (auto* Target = EchoTarget.Get();
        Target && Target == Controller->GetPawn() && LastWarmEchoFrame != GFrameCounter)
    {
        LastWarmEchoFrame = GFrameCounter;
        DungeonAugmentEffects::ExecuteWarmEcho(*Target);
    }
    return View.RunId == EventRun ? Coins : 0;
}

void UDungeonAugmentComponent::ConfirmCoinBonus(int32 Coins)
{
    if (GetOwner()->HasAuthority() && Coins > 0)
    {
        View.LastTrigger = FString::Printf(TEXT("清场额外获得 %d 金币"), Coins);
        MarkChanged();
    }
}

void UDungeonAugmentComponent::MarkChanged()
{
    GetOwner()->ForceNetUpdate();
}
