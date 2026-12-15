// 选档或结算 → 独立营地世界 → 职业 Pawn → 本机交互。房间大厅复用相同场景与人物生成函数。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerController.h"
#include "Game/PlayerProfession.h"
#include "CampSanctuary.generated.h"

class URoomMenuWidget;
class UMyGameInstance;

/** 关卡中的唯一场景锚点。两端各自构建静态环境，所有玩家共享相同阻挡，NPC 外观按本机进度呈现。 */
UCLASS()
class TEST_25D_API ACampSanctuary : public AActor
{
    GENERATED_BODY()

public:
    ACampSanctuary();

    /** 选档后或退出房间时进入独立营地，未选有效角色时由调用方保留选档画面。 */
    static bool Travel(UMyGameInstance& Game);
    /** 仅在实际营地和房间世界中使用。服务器和客户端分别调用，重复进入页面不重建。 */
    static void EnsureScene(UWorld& World);
    /** 用远征的职业预设解析同一个 Pawn 蓝图。缺失预设时拒绝用其他职业替代。 */
    static UClass* ResolveHero(EPlayerProfession Profession);
    /** 由当前世界的 GameMode 为每个有效 Controller 生成并接管一个真实角色。 */
    static bool SpawnHero(APlayerController& Player);
    /** 仅在营地使用的角色配置，不持久化临时站位和视距。 */
    static void ConfigureHero(APawn& Pawn);
    /** 配置控制器的本地视野，保持中心区域可见。 */
    static void FrameHero(APawn& Pawn);
    /** 工作台与中央机关共用真实碰撞位置，客户端只生成自己的居民外观。 */
    static FVector StationLocation(FName Name);
    /** 按当前脚底位置查询，交互时也会重新计算。 */
    static FName NearestStation(const FVector& Location);

private:
    /** 地形和固定碰撞只生成一次。角色进度不参与服务器走路判定。 */
    void Build();
    bool bBuilt = false;
};

/** 单人安全区不启动远征、房间会话或战斗背包保存。 */
UCLASS()
class TEST_25D_API ACampSanctuaryGameMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    ACampSanctuaryGameMode();
    /** 所选存档决定职业，缺少有效选档时回存档页。 */
    virtual void HandleStartingNewPlayer_Implementation(APlayerController* Player) override;
};

/** 玩家拥有原角色及其移动组件，界面只负责输入路由和岗位提示。 */
UCLASS()
class TEST_25D_API ACampSanctuaryController : public APlayerController
{
    GENERATED_BODY()
protected:
    /** 菜单与当前本地控制器同生，旅行时解除绑定。 */
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    UPROPERTY(Transient)
    TObjectPtr<URoomMenuWidget> Menu;
};
