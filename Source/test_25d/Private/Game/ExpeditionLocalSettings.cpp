// 调用链：营地菜单或地牢控制器 → 本机混音目标 → 同步起播声部并按状态淡变；世界退出时释放。
#include "Game/ExpeditionLocalSettings.h"
#include "Engine/World.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Components/AudioComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Sound/AudioSettings.h"
#include "Sound/SoundMix.h"
#include "Sound/SoundBase.h"

namespace
{
    // 探索和交战共享一条时间线，其他阶段各自起播。
    EExpeditionMusicStage PlaybackGroup(EExpeditionMusicStage Stage)
    {
        return Stage == EExpeditionMusicStage::Encounter ? EExpeditionMusicStage::Exploration : Stage;
    }

    // 组件乘数只表示玩家偏好，淡变使用独立的音量包络。
    float MusicVolume()
    {
        return FMath::Clamp(GetDefault<UExpeditionLocalSettings>()->MusicPercent, 0, 100) / 100.f;
    }
} // namespace

// 血量在两个阈值之间时沿用本层上一次状态，防止持续回血与受伤导致反复淡变。
void FExpeditionMusicMix::Update(EExpeditionMusicStage NextStage, int32 NextFloor, float HealthFraction)
{
    const auto Group = PlaybackGroup(NextStage);
    const bool bInRun = Group == EExpeditionMusicStage::Exploration || Group == EExpeditionMusicStage::Guardian;
    const bool bStayCritical = bCritical && NextFloor == Floor && HealthFraction < .35f;
    bCritical = bInRun && HealthFraction > 0.f && (HealthFraction <= .25f || bStayCritical);
    Stage = NextStage;
    Floor = NextFloor;
}

// 加载中的曲组同样可复用，阶段变化不应取消整组请求。
bool FExpeditionMusicMix::SharesPlayback(const FExpeditionMusicMix& Other) const
{
    return Floor == Other.Floor && PlaybackGroup(Stage) == PlaybackGroup(Other.Stage);
}

// 两条普通区域曲等长；守关使用自己的时间线，二者均带公共低血量声部。
TArray<EExpeditionMusicStage> FExpeditionMusicMix::Layers() const
{
    using EStage = EExpeditionMusicStage;
    switch (PlaybackGroup(Stage))
    {
    case EStage::Exploration:
        return {EStage::Exploration, EStage::Encounter, EStage::Critical};
    case EStage::Guardian:
        return {EStage::Guardian, EStage::Critical};
    case EStage::Silence:
        return {};
    default:
        return {Stage};
    }
}

// 只压低当前主曲，不把另一个战斗状态的伴奏混入压力层。
float FExpeditionMusicMix::Gain(EExpeditionMusicStage Layer, bool bHasCriticalLayer) const
{
    const bool bPressure = bCritical && bHasCriticalLayer;
    if (Layer == EExpeditionMusicStage::Critical)
    {
        return bPressure ? .9f : 0.f;
    }
    if (Layer != Stage)
    {
        return 0.f;
    }
    return bPressure ? .5f : 1.f;
}

// 先读楼层覆盖，未配置的声部回退到公共曲目。
TSoftObjectPtr<USoundBase> UExpeditionMusicSettings::FindTrack(EExpeditionMusicStage Stage, int32 Floor) const
{
    if (const FExpeditionFloorScore* Score = FloorScores.Find(Floor))
    {
        TSoftObjectPtr<USoundBase> Track;
        switch (Stage)
        {
        case EExpeditionMusicStage::Exploration:
            Track = Score->Exploration;
            break;
        case EExpeditionMusicStage::Encounter:
            Track = Score->Encounter;
            break;
        case EExpeditionMusicStage::Guardian:
            Track = Score->Guardian;
            break;
        default:
            break;
        }
        if (!Track.IsNull())
        {
            return Track;
        }
    }
    return Music.FindRef(Stage);
}

FKey UExpeditionLocalSettings::GetInteractionKey()
{
    const FKey Key(GetDefault<UExpeditionLocalSettings>()->InteractionKey);
    return Key.IsValid() && Key.GetMenuCategory() == EKeys::NAME_KeyboardCategory ? Key : EKeys::F;
}

FText UExpeditionLocalSettings::FormatInteractionText(const FText& Pattern)
{
    FFormatNamedArguments Args;
    Args.Add(TEXT("Interact"), GetInteractionKey().GetDisplayName(false));
    return FText::Format(Pattern, Args);
}

// 每个游戏世界重新建立音量层。
void UExpeditionAudioPreferences::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);
    ApplyVolume();
}

// 主音量作用于整个世界，独立的音乐设置不改变当前混音比例。
void UExpeditionAudioPreferences::ApplyVolume()
{
    UWorld* World = GetWorld();
    if (!World || !World->IsGameWorld() || World->GetNetMode() == NM_DedicatedServer || !World->GetAudioDeviceRaw())
    {
        return;
    }
    auto* Master = GetDefault<UAudioSettings>()->GetDefaultSoundClass();
    if (!Master)
    {
        return;
    }
    if (!VolumeMix)
    {
        VolumeMix = NewObject<USoundMix>(this);
        UGameplayStatics::PushSoundMixModifier(World, VolumeMix);
    }
    const float Volume = FMath::Clamp(GetDefault<UExpeditionLocalSettings>()->VolumePercent, 0, 100) / 100.f;
    UGameplayStatics::SetSoundMixClassOverride(World, VolumeMix, Master, Volume, 1.f, .1f, true);
    RefreshMusic();
    for (const auto& Layer : PlayingMusic)
    {
        if (IsValid(Layer.Value))
        {
            Layer.Value->SetVolumeMultiplier(MusicVolume());
        }
    }
}

// 即使玩家已静音，仍记录本地目标，重新开启声音时可恢复正确阶段和低血量状态。
void UExpeditionAudioPreferences::SetMusicStage(EExpeditionMusicStage Stage, int32 Floor, float HealthFraction)
{
    RequestedMix.Update(Stage, Floor, HealthFraction);
    RefreshMusic();
}

// 控制器逐帧提交状态。相同目标直接返回，只有换曲组才取消加载或重新起播。
void UExpeditionAudioPreferences::RefreshMusic()
{
    const auto* Preferences = GetDefault<UExpeditionLocalSettings>();
    const bool bMuted = Preferences->MusicPercent <= 0 || Preferences->VolumePercent <= 0;
    const FExpeditionMusicMix Next = bMuted ? FExpeditionMusicMix{} : RequestedMix;
    if (ActiveMix.Stage == Next.Stage && ActiveMix.Floor == Next.Floor && ActiveMix.bCritical == Next.bCritical)
    {
        return;
    }
    UWorld* World = GetWorld();
    if (!World || World->bIsTearingDown || World->GetNetMode() == NM_DedicatedServer || !World->GetAudioDeviceRaw())
    {
        return;
    }
    const FExpeditionMusicMix Previous = ActiveMix;
    ActiveMix = Next;
    if (Previous.SharesPlayback(ActiveMix))
    {
        const float Seconds = !Previous.bCritical && ActiveMix.bCritical ? .45f : 1.f;
        for (const auto& Layer : PlayingMusic)
        {
            if (IsValid(Layer.Value))
            {
                Layer.Value->AdjustVolume(Seconds, PlaybackGain(Layer.Key), EAudioFaderCurve::Linear);
            }
        }
        return;
    }

    StopMusic(true);
    // 标题地图有自己的音乐蓝图，进入选档和营地世界后再接管音乐。
    if (ActiveMix.Stage == EExpeditionMusicStage::Camp &&
        UGameplayStatics::GetCurrentLevelName(this, true) == TEXT("MainMenu"))
    {
        return;
    }
    TArray<FSoftObjectPath> Paths;
    const auto* Settings = GetDefault<UExpeditionMusicSettings>();
    for (const auto Layer : ActiveMix.Layers())
    {
        const auto Track = Settings->FindTrack(Layer, ActiveMix.Floor);
        if (!Track.IsNull())
        {
            Paths.AddUnique(Track.ToSoftObjectPath());
        }
    }
    if (!Paths.IsEmpty())
    {
        MusicLoad = UAssetManager::GetStreamableManager().RequestAsyncLoad(
            MoveTemp(Paths), FStreamableDelegate::CreateUObject(this, &ThisClass::StartMusic));
    }
}

// 即使声部暂时听不见也保持播放。UE 的 AdjustVolume 到零会在淡变结束时停止声部。
float UExpeditionAudioPreferences::PlaybackGain(EExpeditionMusicStage Layer) const
{
    constexpr float SilentGain = .00001f;
    return FMath::Max(SilentGain, ActiveMix.Gain(Layer, PlayingMusic.Contains(EExpeditionMusicStage::Critical)));
}

// 同组只有一个异步请求。加载期间可能已进战或回血，按完成时的目标创建并同帧起播。
void UExpeditionAudioPreferences::StartMusic()
{
    if (!GetWorld() || GetWorld()->bIsTearingDown || !GetWorld()->GetAudioDeviceRaw())
    {
        return;
    }
    const auto* Settings = GetDefault<UExpeditionMusicSettings>();
    for (const auto Layer : ActiveMix.Layers())
    {
        USoundBase* Track = Settings->FindTrack(Layer, ActiveMix.Floor).Get();
        if (!Track)
        {
            continue;
        }
        if (auto* Component =
                UGameplayStatics::CreateSound2D(this, Track, MusicVolume(), 1.f, 0.f, nullptr, false, false))
        {
            PlayingMusic.Add(Layer, Component);
            if (!Track->IsLooping())
            {
                Component->OnAudioFinishedNative.AddUObject(this, &ThisClass::ReplayMusic, Layer);
            }
        }
    }
    for (const auto& Layer : PlayingMusic)
    {
        Layer.Value->FadeIn(.25f, PlaybackGain(Layer.Key));
    }
}

// 仅在用户替换为非循环声音时需要手动续播。
void UExpeditionAudioPreferences::ReplayMusic(UAudioComponent* Component, EExpeditionMusicStage Layer)
{
    if (IsValid(Component) && PlayingMusic.FindRef(Layer) == Component && GetWorld() && !GetWorld()->bIsTearingDown)
    {
        Component->FadeIn(0.f, PlaybackGain(Layer));
    }
}

// 取消句柄同时撤销已排队的完成回调。最多保留一组淡出组件，避免快速切层时叠播。
void UExpeditionAudioPreferences::StopMusic(bool bFadeOut)
{
    if (MusicLoad)
    {
        MusicLoad->CancelHandle();
        MusicLoad.Reset();
    }
    for (const auto& Layer : FadingMusic)
    {
        if (IsValid(Layer.Value))
        {
            Layer.Value->DestroyComponent();
        }
    }
    FadingMusic.Reset();
    for (const auto& Layer : PlayingMusic)
    {
        UAudioComponent* Component = Layer.Value;
        if (!IsValid(Component))
        {
            continue;
        }
        Component->OnAudioFinishedNative.RemoveAll(this);
        if (bFadeOut)
        {
            Component->bAutoDestroy = true;
            Component->FadeOut(.25f, 0.f);
            FadingMusic.Add(Layer.Key, Component);
        }
        else
        {
            Component->DestroyComponent();
        }
    }
    PlayingMusic.Reset();
}

// 世界销毁时不留跨地图的组件、委托或混音层。
void UExpeditionAudioPreferences::Deinitialize()
{
    StopMusic(false);
    if (VolumeMix)
    {
        UGameplayStatics::PopSoundMixModifier(GetWorld(), VolumeMix);
        VolumeMix = nullptr;
    }
    Super::Deinitialize();
}
