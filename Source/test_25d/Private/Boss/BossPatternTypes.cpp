// 调用链：项目设置 → 预设校验 → 服务器规划和客户端表现共用的几何采样。
#include "Boss/BossPatternTypes.h"

// 仅定义物理参数；接触姿态和红区材质由当前怪物的攻击资产提供。
UBossPatternSettings::UBossPatternSettings()
{
    CategoryName = TEXT("Game");
    auto Add = [this](EBossPattern Kind, float Range, float Cooldown, float Warning, float Scale, float Radius,
                      int32 Count, float Distance, float Duration)
    {
        auto& Row = Patterns.AddDefaulted_GetRef();
        Row.Kind = Kind;
        Row.ActivationRange = Range;
        Row.Cooldown = Cooldown;
        Row.Warning = Warning;
        Row.DamageScale = Scale;
        Row.Radius = Radius;
        Row.Count = Count;
        Row.Distance = Distance;
        Row.Duration = Duration;
        Row.PushSpeed = Kind == EBossPattern::PhaseRoar ? 680.f : 0.f;
    };
    Add(EBossPattern::PhaseRoar, 1100, 4, 1, .35f, 650, 1, 0, .8f);
    Add(EBossPattern::DelayedCircles, 1400, 7, 1.45f, .95f, 135, 4, 420, 0);
    Add(EBossPattern::Charge, 1100, 9, 1, .9f, 115, 1, 720, .43f);
    Add(EBossPattern::Nova, 540, 8, 1.55f, 1.3f, 520, 1, 0, 0);
    Add(EBossPattern::Barrage, 1300, 8, 1, .65f, 45, 8, 1150, 1.65f);
    Add(EBossPattern::Pillars, 1250, 14, 1.3f, 0, 62, 3, 300, 6);
    Add(EBossPattern::SpinningAxe, 1300, 10, 1, .55f, 115, 1, 1100, 5);
}

// 不接受会生成无穷持续体、负冷却或比弹体还短的走廊的作者配置。
bool FBossPatternTuning::Validate(FString& Error) const
{
    Error.Reset();
    const bool Moving = Kind == EBossPattern::Barrage || Kind == EBossPattern::SpinningAxe;
    const bool Corridor = Moving || Kind == EBossPattern::Charge;
    const bool Multiple =
        Kind == EBossPattern::DelayedCircles || Kind == EBossPattern::Barrage || Kind == EBossPattern::Pillars;
    for (float Value : {ActivationRange, Cooldown, Warning, DamageScale, Radius, Distance, Duration, HitInterval,
                        PushSpeed, PillarHeight})
    {
        if (!FMath::IsFinite(Value) || Value < 0.f)
        {
            Error = TEXT("Boss pattern requires nonnegative finite values.");
            return false;
        }
    }
    if (Kind > EBossPattern::SpinningAxe || ActivationRange < 50 || ActivationRange > 3000 || Cooldown < 1 ||
        Cooldown > 120 || Warning < .5f || Warning > 5 || DamageScale > 10 || Radius < 20 || Radius > 1000 ||
        Count < (Multiple ? 2 : 1) || Count > (Multiple ? 12 : 1) || Distance > 2000 || Duration > 12 ||
        PushSpeed > 2000 || (Corridor && (Distance <= 2 * Radius || Duration < .2f)) ||
        (Kind == EBossPattern::Charge && Duration > 1.2f) || (Moving && (HitInterval < .15f || Duration > Cooldown)) ||
        (Kind == EBossPattern::PhaseRoar && (Duration < .1f || Duration > 2 || PushSpeed <= 0)) ||
        (Kind == EBossPattern::Pillars && (PillarHeight < Radius * 2 || PillarHeight > 500 ||
                                           Distance < 2 * Radius + 100 || Duration < 1 || Duration > Cooldown)) ||
        (Kind == EBossPattern::DelayedCircles && Distance < Radius * 2))
    {
        Error = TEXT("Invalid warning, lifetime, lane geometry or density for boss pattern.");
    }
    return Error.IsEmpty();
}

// 形状只表达实际作用范围，头顶提示由原怪物的预警阶段控制。
FStoneGolemAttackTuning FBossPatternLane::Shape(const FBossPatternState& State) const
{
    FStoneGolemAttackTuning T;
    T.Shape = Length > 0 ? EStoneGolemShape::Rectangle : EStoneGolemShape::Circle;
    T.Radius = Radius;
    T.Width = Radius * 2;
    T.Length = FMath::Max(1.f, Length);
    T.HeightTolerance = State.HeightTolerance;
    T.WarningMaterial = State.WarningMaterial;
    T.CenterOffset = FVector::ZeroVector;
    T.bExclamation = false;
    return T;
}

// 以同一服务器起点采样，不对低帧率客户端进行逐帧积分。
FVector FBossPatternLane::Position(const FBossPatternState& State, float Seconds) const
{
    if (Length <= 0 || State.Duration <= 0)
    {
        return Start;
    }
    float Alpha = FMath::Clamp(Seconds / State.Duration, 0.f, 1.f);
    if (State.Kind == EBossPattern::SpinningAxe)
    {
        Alpha = 1.f - FMath::Abs(2.f * Alpha - 1.f);
    }
    const float Offset = State.Kind == EBossPattern::Charge ? Alpha * Length : Radius + Alpha * (Length - 2 * Radius);
    return Start + FRotator(0, Yaw, 0).Vector() * Offset;
}
