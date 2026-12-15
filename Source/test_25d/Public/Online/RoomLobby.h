// 调用链：大厅登录登记职业与成员 → 客人提交准备状态 → 房主确认名单 → 房间子系统启动旅行。
#pragma once
#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerController.h"
#include "Roguelike/ExpeditionSession.h"
#include "RoomLobby.generated.h"
class URoomMenuWidget;

UCLASS()
class TEST_25D_API ARoomLobbyGameState : public AGameStateBase
{
    GENERATED_BODY()
public:
    UPROPERTY(Replicated, BlueprintReadOnly)
    FString RoomPassword;
    UPROPERTY(Replicated, BlueprintReadOnly)
    int32 Capacity = 2;
    UPROPERTY(Replicated, BlueprintReadOnly)
    TObjectPtr<APlayerState> RoomOwner;
    UPROPERTY(Replicated, BlueprintReadOnly)
    bool bStarting = false;
    /** 当前公布的勘测难度。房主变更后撤销客人的旧确认。 */
    UPROPERTY(Replicated, BlueprintReadOnly)
    bool bVeteranBounty = false;
    void SelectBountyMode(const APlayerController* Requester, bool bVeteran);
    /** 只有房主可更新大厅设置。 */
    bool CanManage(const APlayerController* Requester) const;
    /** 房主点击出发即确认，其余在场成员必须已准备。客户端据此绘制按钮，服务端在旅行前复核。 */
    bool CanStartRoom(const APlayerController* Requester) const;
    /** 读取本大厅内该成员的显式确认状态。房主通过点击出发确认。 */
    UFUNCTION(BlueprintPure, Category = "Room")
    bool IsMemberReady(const APlayerState* Member) const;
    /** 仅权威端接收连接自己的准备意向。重复请求保留版本，注销或切图时清理。 */
    void SetMemberReady(const APlayerController* Requester, bool bReady);
    /** 异步会话更新前后校验名单和准备状态是否发生过变更。 */
    uint32 GetReadinessRevision() const
    {
        return ReadinessRevision;
    }
    /** 玩家加入可能先于 PostLogin，实际新增有效成员即作废旧名单。 */
    virtual void AddPlayerState(APlayerState* PlayerState) override;
    /** 成员退出时清除确认，防止重连沿用此前选择。 */
    virtual void RemovePlayerState(APlayerState* PlayerState) override;
    virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:
    UPROPERTY(Replicated)
    TArray<TObjectPtr<APlayerState>> ReadyGuests;
    uint32 ReadinessRevision = 0;
};

UCLASS()
class TEST_25D_API ARoomLobbyController : public APlayerController
{
    GENERATED_BODY()
public:
    UFUNCTION(Server, Reliable)
    void ServerSetDisplayName(const FString& Name);
    UFUNCTION(Server, Reliable)
    void ServerChangePassword(const FString& Password);
    /** 客户端只传本人意向；玩家身份由接收 RPC 的 Controller 确定。 */
    UFUNCTION(Server, Reliable)
    void ServerSetReady(bool bReady);
    /** 准备/取消准备时读取所选角色的活动票据；原房主在旅行前检查能否恢复同一队伍。 */
    void RequestExpeditionReady(bool bReady);
    bool MatchesExpeditionRoster(FGuid Run, const UExpeditionJournal* Journal) const;
    UFUNCTION(Server, Reliable)
    void ServerReadyExpedition(bool bReady, FGuid CharacterId, FGuid ReservedRun, const FString& Proof, bool bVeteran);
    UFUNCTION(Server, Reliable)
    void ServerStartGame();
    /** 按本机所选角色的票据查询原房主。活动局核对个人消耗，终局仍按收据补发。 */
    void RequestPersonalExpeditionRecord(FGuid Run, FGuid CharacterId);
    UFUNCTION(Server, Reliable)
    void ServerQueryExpedition(FGuid Run, FGuid CharacterId, const FString& Proof);
    UFUNCTION(Client, Reliable)
    void ClientExpeditionDebrief(FGuid Run, FGuid CharacterId, const FExpeditionDebrief& Report);
    /** 服务器只发送通过成员身份核对的这一份个人清单。 */
    UFUNCTION(Client, Reliable)
    void ClientExpeditionReceipt(FGuid Run, FGuid CharacterId, EExpeditionOutcome Outcome, int64 Generation,
                                 const FBackpackSnapshot& Returned, const FExpeditionSettlementExtras& Extras);
    /** 客户端完成写盘再确认，权威成功保存确认前仍可重发。 */
    UFUNCTION(Server, Reliable)
    void ServerAcknowledgeExpedition(FGuid Run, FGuid CharacterId, const FString& Proof);
    /** 在当前打开的远征记录页面显示此请求的结果。 */
    UFUNCTION(Client, Reliable)
    void ClientExpeditionRecordStatus(FGuid Run, FGuid CharacterId, const FText& Message);
    /** 原房主只给所属连接补送本人的居民与消耗。未建立安全点时仍保留救援，不能伪造未消耗记录。 */
    UFUNCTION(Client, Reliable)
    void ClientActiveExpeditionRecord(FGuid Run, FGuid CharacterId, int32 SurveySeed, const TArray<FName>& Residents,
                                      const FExpeditionPersonalCheckpoint& Point, const FText& PointError);
    virtual void PreClientTravel(const FString& PendingURL, ETravelType TravelType, bool bIsSeamlessTravel) override;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UPROPERTY()
    TObjectPtr<URoomMenuWidget> RoomWidget;
    FGuid ReadyCharacter;
    FGuid ReadyReservation;
    FString ReadyProof;
};

UCLASS()
class TEST_25D_API ARoomLobbyGameMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    ARoomLobbyGameMode();
    virtual void PreLogin(const FString& Options, const FString& Address, const FUniqueNetIdRepl& UniqueId,
                          FString& ErrorMessage) override;
    virtual FString InitNewPlayer(APlayerController* Controller, const FUniqueNetIdRepl& UniqueId,
                                  const FString& Options, const FString& Portal) override;
    virtual void PostLogin(APlayerController* NewPlayer) override;
    virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;
};
