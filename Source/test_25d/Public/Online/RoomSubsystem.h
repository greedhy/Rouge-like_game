/**
 * 调用链、网络与生命周期契约（2026-11-06）
 * 作用域：UGameInstanceSubsystem，由引擎随每个GameInstance创建/销毁；同一进程多个PIE实例各有一份，不是跨进程单例，普通地图旅行期间仍存活。
 * 主链路：模式/房间UI -> CreateRoom或JoinRoom -> OnlineSession异步完成委托 -> ServerTravel/ClientTravel -> LoadedMap更新本地房间流程状态。
 * 同步边界：子系统自身不复制。会话发现与连接走OnlineSubsystem；State/LastError及OnChanged是本地流程状态，不能当作服务端复制的大厅业务状态。
 * 生命周期：Initialize绑定引擎网络失败、旅行失败、地图加载及0.25秒Ticker；各会话操作保存委托句柄，完成/失败/超时移除。Deinitialize清除会话委托、发起会话销毁、解绑引擎事件和Ticker，防止旅行或退出后旧回调继续使用对象。
 */
#pragma once
#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Interfaces/OnlineSessionInterface.h"
#include "OnlineSessionSettings.h"
#include "Engine/EngineBaseTypes.h"
#include "Containers/Ticker.h"
#include "RoomSubsystem.generated.h"

UENUM(BlueprintType)
enum class ERoomFlowState : uint8
{
    Idle,
    Creating,
    Searching,
    Joining,
    InLobby,
    Updating,
    Starting,
    Leaving,
    Reopening
};
DECLARE_MULTICAST_DELEGATE(FRoomStateChanged);
class UNetDriver;

/** One LAN session per game instance. Owns delegates across map travel. */
UCLASS(Config = Game)
class TEST_25D_API URoomSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    UFUNCTION(BlueprintCallable)
    void StartSinglePlayer();
    /** 从所选角色进入正式生成地牢，由本地权威端确定本次出征的装配参数。 */
    UFUNCTION(BlueprintCallable)
    void StartSingleExpedition();
    /** 从当前房主角色持有的活动票据读取人数与种子，进入同一场远征。 */
    UFUNCTION(BlueprintCallable)
    void ResumeExpedition();
    /** 从当前角色营地读取永久解锁的布局种子；LAN 仅房主可以提交自己保存的图。 */
    void StartChartExpedition();
    /** 绘图师的支路图在提交时复查当前单人或房主的个人许可。 */
    void StartBranchExpedition();
    /** 绘图师勘测单人直接出征，LAN 修改公开难度并要求客人重新准备。 */
    void ChooseVeteranChart();
    /** 营地按钮确认后调用；离开进程或返回标题前先走正常会话清理。 */
    void LeaveCamp(bool bQuitGame);
    UFUNCTION(BlueprintCallable)
    void StartSwordShieldTrial();
#if WITH_DEV_AUTOMATION_TESTS
    // Isolated legacy map probe. Player-facing selection uses the saved profession.
    void StartStanderTrial();
#endif
    UFUNCTION(BlueprintCallable)
    void CreateRoom();
    UFUNCTION(BlueprintCallable)
    void JoinRoom(const FString& Password);
    UFUNCTION(BlueprintCallable)
    void LeaveRoom();
    /** 远征房主主动离开时，客人携带通知走同一退房流程，营地界面在旅行后显示原因。 */
    void LeaveRoomWithNotice(const FText& Notice);
    UFUNCTION(BlueprintCallable)
    void ChangeRoomPassword(const FString& Password);
    UFUNCTION(BlueprintCallable)
    void StartRoomGame();
    UFUNCTION(BlueprintPure)
    bool IsBusy() const;
    UFUNCTION(BlueprintPure)
    bool HasSelection() const;
    UFUNCTION(BlueprintPure)
    FString GetDefaultMapPackage() const;
    UFUNCTION(BlueprintPure)
    bool IsHosting() const
    {
        return bHosting;
    }
    UFUNCTION(BlueprintCallable)
    void ClearError();
    void ConfigureSelection(const FString& PlayerName, const TSoftObjectPtr<UWorld>& Map);
    bool AuthorizeIncoming(const FString& Options, int32 PlayerCount, FString& Error) const;
    void NotifyLobbyReady();
    FString GetHostPassword() const
    {
        return HostPassword;
    }
    FRoomStateChanged OnChanged;

    UPROPERTY(BlueprintReadOnly)
    ERoomFlowState State = ERoomFlowState::Idle;
    UPROPERTY(BlueprintReadOnly)
    FText LastError;
    UPROPERTY(BlueprintReadOnly)
    FString SelectedPlayerName;
    UPROPERTY(BlueprintReadOnly)
    bool bReturnToMode = false;
    UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, meta = (ClampMin = "1", ClampMax = "2"))
    int32 MaxPlayers = 2;
    static bool IsValidPassword(const FString& Password);
    static FString PasswordFingerprint(const FString& Password);
    static FString GeneratePassword();
    /** 只返回仍可加入且双版本相同的会话；可选输出用于向持有正确密码的玩家解释版本问题。 */
    static TArray<int32> MatchingRoomIndices(const TArray<FOnlineSessionSearchResult>& Results,
                                             const FString& Password, bool* bOutVersionMismatch = nullptr);
    /** 玩法内容交付时在 DefaultGame.ini 递增本版本；该值与代码的 LAN 协议独立更新。 */
    static int32 GetContentVersion();
    /** 成功加入会话后将本机双版本携入旅行；服务器接收登录时再次校验。 */
    static FString GetJoinVersionOptions();
    static bool HasCompatibleJoinVersion(const FString& Options);
    static const FString CurrentProtocol;
    static const FName ProtocolKey;
    static const FName ContentVersionKey;
    static const FName PasswordKey;
    static const FName OpenKey;

private:
    UPROPERTY(Config)
    int32 ExpeditionContentVersion = 1;
    IOnlineSessionPtr Sessions;
    TSharedPtr<FOnlineSessionSearch> Search;
    UPROPERTY()
    TSoftObjectPtr<UWorld> DefaultMap;
    FString HostPassword, PendingPassword;
    bool bHosting = false, bAcceptingPlayers = false, bReturnScheduled = false;
    bool bSwordShieldTrial = false;
    bool bStanderTrial = false;
    // 只在单人清理旧会话或房主关闭招募的异步阶段携带；每次正式出征都重新赋值。
    TOptional<int32> PendingChartSeed;
    FGuid PendingExpeditionId;
    int32 PendingExpeditionFloor = 1;
    bool bResumeExpedition = false;
    bool bPendingVeteran = false;
    // 仅房主在异步关闭大厅公告前记录。人数相同的成员替换或取消后再次准备也会改变版本。
    uint32 StartingRosterRevision = 0;
    double Deadline = 0, ReturnAt = 0;
    enum class EAfterDestroy : uint8
    {
        None,
        Create,
        Search,
        Single,
        SingleExpedition,
        Title,
        Quit,
        Return
    };
    EAfterDestroy AfterDestroy = EAfterDestroy::None;
    FDelegateHandle CreateHandle, FindHandle, JoinHandle, UpdateHandle, DestroyHandle, NetworkHandle, TravelHandle,
        MapHandle;
    FTSTicker::FDelegateHandle TickerHandle;
    bool EnsureSessions();
    /** 旧地图与试炼会修改角色库存，只允许未预留的所选角色旅行。 */
    bool CanUseLegacyCharacter();
    void ClearSessionDelegates();
    void SetState(ERoomFlowState NewState, double Timeout = 0);
    void Fail(const FText& Message, bool bKeepLobby = false);
    void DestroyThen(EAfterDestroy Next);
    void ContinueAfterDestroy();
    void BeginCreate();
    void BeginSearch();
    void Created(FName Name, bool bSuccess);
    void Found(bool bSuccess);
    void Joined(FName Name, EOnJoinSessionCompleteResult::Type Result);
    void Updated(FName Name, bool bSuccess);
    void Destroyed(FName Name, bool bSuccess);
    void LoadedMap(UWorld* World);
    void NetworkFailure(UWorld* World, UNetDriver* Driver, ENetworkFailure::Type Failure, const FString& Error);
    void TravelFailure(UWorld* World, ETravelFailure::Type Failure, const FString& Error);
    bool Tick(float Delta);
    void OpenLoadMenu();
    void OpenSinglePlayer();
    /** 复用单人选档检查、地图检查与旅行，普通按钮传空，勘测图按钮传已验证种子。 */
    void BeginSingleExpedition(TOptional<int32> ChartSeed, FGuid ResumeId = {}, int32 Floor = 1, bool bVeteran = false);
    /** 校验房主与就绪名单，再携带所选种子进入原有会话更新/服务器旅行链。 */
    void BeginRoomExpedition(TOptional<int32> ChartSeed, FGuid ResumeId = {}, int32 Floor = 1);
    bool PrepareDeparture(FGuid ResumeId, int32 Floor, bool bInLobby);
    /** 更新房间期间若名单已变或旅行失败，先恢复 LAN 公告，再允许玩家重试。 */
    void ReopenLobby(const FText& Reason);
    void PublishLobby();
};
