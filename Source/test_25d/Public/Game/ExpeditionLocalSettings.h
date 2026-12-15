// 调用链：营地设置 → 本机用户配置；房间菜单和本地地牢控制器 → 世界音频子系统 → 阶段配乐与低血量混音。
#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "Engine/DeveloperSettings.h"
#include "Subsystems/WorldSubsystem.h"
#include "ExpeditionLocalSettings.generated.h"

class USoundMix;
class USoundBase;
class UAudioComponent;
class UInputMappingContext;
struct FStreamableHandle;

UENUM()
enum class EExpeditionMusicStage : uint8
{
    Silence,
    Camp,
    Exploration,
    Encounter,
    Guardian,
    Settlement,
    Critical
};

/** 一台客户端的混音目标。Critical 是随主曲一起起播的叠层，不替换战局阶段。 */
struct FExpeditionMusicMix
{
    EExpeditionMusicStage Stage = EExpeditionMusicStage::Silence;
    int32 Floor = 0;
    bool bCritical = false;

    /** 按当前玩家的生命比例更新目标，25% 进入、35% 退出，倒地或离局清除。 */
    void Update(EExpeditionMusicStage NextStage, int32 NextFloor, float HealthFraction);
    /** 探索和交战共享同层播放进度，切到守关或换层则另起一组。 */
    bool SharesPlayback(const FExpeditionMusicMix& Other) const;
    /** 返回需要一起加载和起播的所有声部，包含当前听不见的声部。 */
    TArray<EExpeditionMusicStage> Layers() const;
    /** 声部相对于玩家音乐音量的目标增益。缺少压力层时不压低主曲。 */
    float Gain(EExpeditionMusicStage Layer, bool bHasCriticalLayer) const;
};

/** 地区覆盖探索、交战和守关配乐，营地、低血量和结算沿用公共曲目。空项采用公共阶段配置。 */
USTRUCT()
struct FExpeditionFloorScore
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere)
    TSoftObjectPtr<USoundBase> Exploration;

    UPROPERTY(EditAnywhere)
    TSoftObjectPtr<USoundBase> Encounter;

    UPROPERTY(EditAnywhere)
    TSoftObjectPtr<USoundBase> Guardian;
};

/** 远征 HUD 用服务器复制的阶段和楼层选曲，每台设备用自己的混音偏好播放。 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "远征阶段音乐"))
class TEST_25D_API UExpeditionMusicSettings : public UDeveloperSettings
{
    GENERATED_BODY()
public:
    UPROPERTY(Config, EditAnywhere, Category = "音乐")
    TMap<EExpeditionMusicStage, TSoftObjectPtr<USoundBase>> Music;

    UPROPERTY(Config, EditAnywhere, Category = "音乐")
    TMap<int32, FExpeditionFloorScore> FloorScores;

    /** 地区专属曲、公共阶段曲均可从项目设置替换；缺少曲目时只保留环境和战斗音效。 */
    TSoftObjectPtr<USoundBase> FindTrack(EExpeditionMusicStage Stage, int32 Floor) const;
};

/** 机器级设置放在 GameUserSettings.ini，换存档、角色、房主均沿用本机的偏好。 */
UCLASS(Config = GameUserSettings)
class TEST_25D_API UExpeditionLocalSettings : public UObject
{
    GENERATED_BODY()

public:
    UPROPERTY(Config)
    int32 VolumePercent = 100;
    UPROPERTY(Config)
    int32 MusicPercent = 60;
    UPROPERTY(Config)
    FName InteractionKey = TEXT("F");

    /** 只保存与项目默认值不同的物理按键；不会更改共享 IMC 及其方向修饰器。 */
    UPROPERTY(Config)
    TMap<FName, FName> GameplayKeys;

    /** 营地、局内提示和本地控制器使用同一份设备偏好。 */
    static FKey GetGameplayKey(FKey DefaultKey);
    /** 校验正式角色映射和房间交互键；成功时写入设备配置。 */
    bool AssignKey(const UInputMappingContext* Context, FKey Original, FKey Chosen, bool bRoomInteraction,
                   FText& Feedback);

    UPROPERTY(Config)
    bool bReduceTorchFlashes = false;
    UPROPERTY(Config)
    bool bDisableCameraShakes = false;
    /** 配置缺失时回到 F。设置面板另外验证是否占用角色基础映射。 */
    static FKey GetInteractionKey();
    /** 本地化手册使用 {Interact} 占位，让大厅和地牢提示与本机映射保持一致。 */
    static FText FormatInteractionText(const FText& Pattern);
};

/** 每个游戏世界持有自己的音频混音对象。营地更新时复用同一对象，旅行时由新世界重建。 */
UCLASS()
class TEST_25D_API UExpeditionAudioPreferences : public UWorldSubsystem
{
    GENERATED_BODY()

public:
    /** 独立游戏及 PIE 创建音量层；专用服务端没有音频设备。 */
    virtual void OnWorldBeginPlay(UWorld& InWorld) override;
    /** 在本世界的默认声音类别及其子类上施加持久偏好，保留相机淡出等独立音量层。 */
    void ApplyVolume();
    /** 更新本机阶段和生命比例。只在更换曲组时加载资源，组内切换只调节声部增益。 */
    void SetMusicStage(EExpeditionMusicStage Stage, int32 Floor = 0, float HealthFraction = 1.f);
    /** 撤销当前世界推入的混音，避免同进程 PIE 重启后叠加。 */
    virtual void Deinitialize() override;

private:
    UPROPERTY(Transient)
    TObjectPtr<USoundMix> VolumeMix;
    UPROPERTY(Transient)
    TMap<EExpeditionMusicStage, TObjectPtr<UAudioComponent>> PlayingMusic;
    UPROPERTY(Transient)
    TMap<EExpeditionMusicStage, TObjectPtr<UAudioComponent>> FadingMusic;
    TSharedPtr<FStreamableHandle> MusicLoad;
    FExpeditionMusicMix RequestedMix;
    FExpeditionMusicMix ActiveMix;

    /** 将静音设置应用到最新请求，决定保持、交叉淡变或换曲。 */
    void RefreshMusic();
    /** 整组加载完成后，同帧起播并使用最新的混音目标。 */
    void StartMusic();
    /** 取消未完成的加载，换曲时保留短淡出，世界退出时立即清理。 */
    void StopMusic(bool bFadeOut);
    /** 兼容配置中未打开循环的替代曲目，重播时沿用该声部的当前增益。 */
    void ReplayMusic(UAudioComponent* Component, EExpeditionMusicStage Layer);
    /** 保持静音声部的播放位置，避免把音量调整解释为停播。 */
    float PlaybackGain(EExpeditionMusicStage Layer) const;
};
