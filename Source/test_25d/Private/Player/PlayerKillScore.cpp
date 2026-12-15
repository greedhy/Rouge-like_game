// 调用链：伤害结算识别真实死亡 → 定位玩家 → UnLua 计数 → 发布当前世界与房间快照。
#include "Player/PlayerKillScore.h"

#include "GameFramework/Controller.h"
#include "GameFramework/Pawn.h"
#include "Misc/ScopeExit.h"
#include "Player/MyPlayerState.h"
#include "Roguelike/DungeonRunController.h"
#include "UnLuaModule.h"

DEFINE_LOG_CATEGORY_STATIC(LogPlayerKillScore, Log, All);

namespace
{
    // 对脚本调用使用受保护的 Lua 栈，构建错误或运行时错误不会打断伤害结算。
    bool Call(lua_State* Lua, int32 Arguments, int32 Results)
    {
        if (lua_pcall(Lua, Arguments, Results, 0) == LUA_OK)
        {
            return true;
        }
        const char* Error = lua_tostring(Lua, -1);
        UE_LOG(LogPlayerKillScore, Error, TEXT("Gameplay.PlayerKillScore: %s"),
               Error ? UTF8_TO_TCHAR(Error) : TEXT("unknown Lua error"));
        return false;
    }

    // 每次取当前模块函数，以便热重载后的逻辑用于后续事件。
    bool PushFunction(lua_State* Lua, const char* Function)
    {
        lua_getglobal(Lua, "require");
        lua_pushliteral(Lua, "Gameplay.PlayerKillScore");
        if (!Call(Lua, 1, 1) || !lua_istable(Lua, -1))
        {
            return false;
        }
        lua_pushstring(Lua, Function);
        lua_rawget(Lua, -2);
        return lua_isfunction(Lua, -1);
    }

    // 空字符串表示走廊或没有房间系统的地图，避免把 NAME_None 当作房间 ID。
    void PushRoom(lua_State* Lua, FName Room)
    {
        lua_pushstring(Lua, Room.IsNone() ? "" : TCHAR_TO_UTF8(*Room.ToString()));
    }

    // 仅使用 UnLua 已为当前对象定位的环境，退出期间没有环境时可安全跳过。
    lua_State* GetLuaState(AMyPlayerState& Player)
    {
        auto* Module = FModuleManager::GetModulePtr<IUnLuaModule>(TEXT("UnLua"));
        auto* Env = Module ? Module->GetEnv(&Player) : nullptr;
        return Env ? Env->GetMainState() : nullptr;
    }
}

void PlayerKillScore::Credit(AActor* Source, const UWorld* World, FName VictimRoom, bool bElite)
{
    if (!IsValid(Source) || Source->GetWorld() != World)
    {
        return;
    }

    auto* State = Cast<AMyPlayerState>(Source);
    const auto* Pawn = Cast<APawn>(Source);
    if (!State && Pawn)
    {
        State = Pawn->GetPlayerState<AMyPlayerState>();
    }
    if (!State)
    {
        const auto* Controller = Cast<AController>(Source);
        if (!Controller)
        {
            Controller = Pawn ? Pawn->GetController() : Source->GetInstigatorController();
        }
        State = Controller ? Controller->GetPlayerState<AMyPlayerState>() : nullptr;
    }
    if (IsValid(State) && State->HasAuthority() && !State->IsABot() && State->GetWorld() == World)
    {
        State->RecordMonsterKill(VictimRoom, bElite);
        if (!VictimRoom.IsNone())
        {
            if (auto* DungeonPlayer = Cast<ADungeonRunController>(State->GetPlayerController()))
            {
                DungeonPlayer->NotifyAugmentKill(VictimRoom, bElite);
            }
        }
    }
}

// 首次进入房间或房间改变时投影该房间历史；逐帧调用时，同房间不访问 Lua。
void AMyPlayerState::SetKillScoreRoom(FName Room)
{
    if (HasAuthority() && (KillScoreWorld.Get() != GetWorld() || KillScore.Room != Room))
    {
        UpdateKillScore(Room, NAME_None, 0);
    }
}

// 一次调用同时记击杀和投影 HUD，避免先复制新总数再复制旧房间小计。
void AMyPlayerState::RecordMonsterKill(FName VictimRoom, bool bElite)
{
    if (HasAuthority())
    {
        const FName CurrentRoom = KillScoreWorld.Get() == GetWorld() ? KillScore.Room : NAME_None;
        UpdateKillScore(CurrentRoom, VictimRoom, bElite ? 2 : 1);
    }
}

// Session 随世界更换，允许同一个 PlayerState 参与无缝旅行而不继承旧世界计数。
void AMyPlayerState::UpdateKillScore(FName Room, FName VictimRoom, int32 Kind)
{
    if (KillScoreWorld.Get() != GetWorld() || KillScoreSession.IsEmpty())
    {
        ForgetKillScore();
        KillScoreWorld = GetWorld();
        KillScoreSession = FGuid::NewGuid().ToString(EGuidFormats::Digits);
        KillScore = {};
        ForceNetUpdate();
    }
    auto* Lua = GetLuaState(*this);
    if (!Lua)
    {
        return;
    }
    const int32 StackTop = lua_gettop(Lua);
    ON_SCOPE_EXIT { lua_settop(Lua, StackTop); };
    if (!PushFunction(Lua, "Update"))
    {
        return;
    }
    lua_pushstring(Lua, TCHAR_TO_UTF8(*KillScoreSession));
    PushRoom(Lua, Room);
    PushRoom(Lua, VictimRoom);
    lua_pushinteger(Lua, Kind);
    if (!Call(Lua, 4, 4))
    {
        return;
    }

    FPlayerKillScore View;
    View.Room = Room;
    int32* Counts[] = {&View.WorldNormal, &View.WorldElite, &View.RoomNormal, &View.RoomElite};
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(Counts); ++Index)
    {
        int bIsInteger = 0;
        const lua_Integer Count = lua_tointegerx(Lua, -4 + Index, &bIsInteger);
        if (!bIsInteger || Count < 0 || Count > MAX_int32)
        {
            UE_LOG(LogPlayerKillScore, Error, TEXT("Lua returned an invalid kill count."));
            return;
        }
        *Counts[Index] = static_cast<int32>(Count);
    }
    if (KillScore != View)
    {
        KillScore = View;
        ForceNetUpdate();
    }
}

// 安全点复制 Lua 的完整计数表。房间的历史小计不能从当前位置的 HUD 快照推算。
bool AMyPlayerState::CaptureKillCheckpoint(FPlayerKillCheckpoint& Out)
{
    Out = {};
    auto* Lua = GetLuaState(*this);
    if (!HasAuthority() || !Lua || KillScoreSession.IsEmpty())
    {
        return false;
    }
    const int32 Top = lua_gettop(Lua);
    ON_SCOPE_EXIT { lua_settop(Lua, Top); };
    if (!PushFunction(Lua, "ExportCheckpoint"))
    {
        return false;
    }
    lua_pushstring(Lua, TCHAR_TO_UTF8(*KillScoreSession));
    if (!Call(Lua, 1, 3) || !lua_istable(Lua, -1))
    {
        return false;
    }
    auto ReadCount = [Lua](int32 Index, int32& Result)
    {
        int bInteger = 0;
        const auto Count = lua_tointegerx(Lua, Index, &bInteger);
        if (!bInteger || Count < 0 || Count > MAX_int32)
        {
            return false;
        }
        Result = static_cast<int32>(Count);
        return true;
    };
    if (!ReadCount(-3, Out.World.X) || !ReadCount(-2, Out.World.Y))
    {
        return false;
    }
    lua_pushnil(Lua);
    while (lua_next(Lua, -2))
    {
        if (lua_type(Lua, -2) != LUA_TSTRING || !lua_istable(Lua, -1) || Out.Rooms.Num() >= 4096)
        {
            return false;
        }
        const FName Room(UTF8_TO_TCHAR(lua_tostring(Lua, -2)));
        FIntPoint Count;
        lua_rawgeti(Lua, -1, 1);
        lua_rawgeti(Lua, -2, 2);
        if (Room.IsNone() || Out.Rooms.Contains(Room) || !ReadCount(-2, Count.X) || !ReadCount(-1, Count.Y))
        {
            return false;
        }
        Out.Rooms.Add(Room, Count);
        lua_pop(Lua, 3);
    }
    return true;
}

// 绑定当前世界的新会话，替换计数而不发送击杀、经验或刻印事件。随后立即发布所属客户端视图。
bool AMyPlayerState::RestoreKillCheckpoint(const FPlayerKillCheckpoint& Saved, FName CurrentRoom)
{
    auto* Lua = GetLuaState(*this);
    if (!HasAuthority() || !Lua || Saved.World.X < 0 || Saved.World.Y < 0 || Saved.Rooms.Num() > 4096)
    {
        return false;
    }
    int64 Normal = 0;
    int64 Elite = 0;
    for (const auto& Pair : Saved.Rooms)
    {
        if (Pair.Key.IsNone() || Pair.Value.X < 0 || Pair.Value.Y < 0)
        {
            return false;
        }
        Normal += Pair.Value.X;
        Elite += Pair.Value.Y;
    }
    if (Normal > Saved.World.X || Elite > Saved.World.Y)
    {
        return false;
    }
    SetKillScoreRoom(CurrentRoom);
    const int32 Top = lua_gettop(Lua);
    ON_SCOPE_EXIT { lua_settop(Lua, Top); };
    if (KillScoreSession.IsEmpty() || !PushFunction(Lua, "RestoreCheckpoint"))
    {
        return false;
    }
    lua_pushstring(Lua, TCHAR_TO_UTF8(*KillScoreSession));
    lua_pushinteger(Lua, Saved.World.X);
    lua_pushinteger(Lua, Saved.World.Y);
    lua_createtable(Lua, 0, Saved.Rooms.Num());
    for (const auto& Pair : Saved.Rooms)
    {
        PushRoom(Lua, Pair.Key);
        lua_createtable(Lua, 2, 0);
        lua_pushinteger(Lua, Pair.Value.X);
        lua_rawseti(Lua, -2, 1);
        lua_pushinteger(Lua, Pair.Value.Y);
        lua_rawseti(Lua, -2, 2);
        lua_rawset(Lua, -3);
    }
    if (!Call(Lua, 4, 0))
    {
        return false;
    }
    UpdateKillScore(CurrentRoom, NAME_None, 0);
    return KillScore.WorldNormal == Saved.World.X && KillScore.WorldElite == Saved.World.Y;
}

// 结束 PlayerState 或切换世界时解除 Lua 模块对该会话的引用。
void AMyPlayerState::ForgetKillScore()
{
    if (KillScoreSession.IsEmpty())
    {
        return;
    }
    if (auto* Lua = GetLuaState(*this))
    {
        const int32 StackTop = lua_gettop(Lua);
        ON_SCOPE_EXIT { lua_settop(Lua, StackTop); };
        if (PushFunction(Lua, "Forget"))
        {
            lua_pushstring(Lua, TCHAR_TO_UTF8(*KillScoreSession));
            Call(Lua, 1, 0);
        }
    }
    KillScoreSession.Reset();
}
