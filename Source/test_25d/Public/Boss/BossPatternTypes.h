// 调用链：关底 AI 读取项目设置 → GA 冻结数值 → 服务器规划落点 → 双端按相同轨迹重建预警。
#pragma once
#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "StoneGolem/StoneGolemConfig.h"
#include "BossPatternTypes.generated.h"

UENUM(BlueprintType)
enum class EBossPattern : uint8
{
    PhaseRoar,
    DelayedCircles,
    Charge,
    Nova,
    Barrage,
    Pillars,
    SpinningAxe
};

/** 每次施法都复制数值。按类型定位配置，不依赖编辑器行号。 */
USTRUCT(BlueprintType)
struct TEST_25D_API FBossPatternTuning
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, Category = "Pattern")
    EBossPattern Kind = EBossPattern::PhaseRoar;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float ActivationRange = 1100;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float Cooldown = 4;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float Warning = 1;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float DamageScale = .35f;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float Radius = 650;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    int32 Count = 1;
    /** 直线总长或随机分布半径，单位 cm。 */
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float Distance = 0;
    /** 眩晕、冲锋、弹道或障碍存活时间。 */
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float Duration = .8f;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float HitInterval = .5f;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float PushSpeed = 680.f;
    UPROPERTY(EditAnywhere, Category = "Pattern")
    float PillarHeight = 230.f;

    /** 非有限数、过量实例和无法留出反应窗口的参数不可执行。 */
    bool Validate(FString& Error) const;
};

/** Project Settings → Game → Boss Patterns。现有怪物 DA 仍负责模型、接触位置、基础伤害和材质。 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "Boss Patterns"))
class TEST_25D_API UBossPatternSettings : public UDeveloperSettings
{
    GENERATED_BODY()
public:
    /** 首次创建七种预设，之后沿用作者在 DefaultGame.ini 中保存的配置。 */
    UBossPatternSettings();
    UPROPERTY(Config, EditAnywhere, Category = "Boss")
    TArray<FBossPatternTuning> Patterns;
};

struct FBossPatternState;

/** 一条通道或一个地面圆。Start 为地面坐标，Length 为零时只绘制圆。 */
USTRUCT()
struct TEST_25D_API FBossPatternLane
{
    GENERATED_BODY()
    UPROPERTY()
    FVector Start = FVector::ZeroVector;
    UPROPERTY()
    float Yaw = 0;
    UPROPERTY()
    float Length = 0;
    UPROPERTY()
    float Radius = 0;
    /** 预警和采样复用完全相同的几何参数。 */
    FStoneGolemAttackTuning Shape(const FBossPatternState& State) const;
    /** 保留半径边距，飞斧折返时圆形危险区不越过预警端点。 */
    FVector Position(const FBossPatternState& State, float Seconds) const;
};

/** 一个 RepNotify 传递全部轨迹与阶段，不逐帧同步弹幕坐标。 */
USTRUCT()
struct TEST_25D_API FBossPatternState
{
    GENERATED_BODY()
    UPROPERTY()
    EBossPattern Kind = EBossPattern::PhaseRoar;
    UPROPERTY()
    TArray<FBossPatternLane> Lanes;
    UPROPERTY()
    TObjectPtr<UMaterialInterface> WarningMaterial;
    UPROPERTY()
    float Duration = 0;
    UPROPERTY()
    float Height = 0;
    UPROPERTY()
    float HeightTolerance = 60;
    UPROPERTY()
    int32 Lease = 0;
    UPROPERTY()
    bool bActive = false;
    UPROPERTY()
    double StartedAt = 0;
};
