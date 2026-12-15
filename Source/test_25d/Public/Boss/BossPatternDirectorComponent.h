// 调用链：正式关底出生 → Install 授予 GA → 地牢导演和 BT 共用选招 → 战吼冲击确认转阶段。
#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Boss/BossPatternTypes.h"
#include "BossPatternDirectorComponent.generated.h"

class ADungeonRunDirector;
class ATelegraphedEnemyCharacter;

/**
 * 只随服务器上的非池化守关者存在。由原服务器导演推进，不开第二个 Tick 或行为树。
 * 角色和 ASC 一同销毁时授予随之失效。客户端通过原攻击阶段和场地实体观察实际招式。
 */
UCLASS()
class TEST_25D_API UBossPatternDirectorComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    /** 正式守关者完成出生和生命初始化后调用，同一角色重复安装不会重置节奏或重复授予。 */
    static bool Install(ADungeonRunDirector& Run);

    /** 行为树近战选招及导演远距离检查都走此入口。没有可用招式时仍允许原来的加权选择。 */
    static bool TrySelect(ATelegraphedEnemyCharacter& Caster);

    /** 仅战吼实际执行冲击时确认转阶段。预警被打断仍可在原冷却结束后重试。 */
    static void NotifyRoarImpact(ATelegraphedEnemyCharacter& Caster);

private:
    friend class FBossPatternRotationTest;

    /** 记住已到达的半血阈值。受控、正在攻击或短暂回血均不会丢失转阶段机会。 */
    void ObserveHealth(float Health, float MaxHealth);

    /** 战吼优先，常规特殊攻击按顺序轮换并跳过射程不足的候选。最终合法性和冷却由 GA 判断。 */
    void BuildCandidates(double Now, float Distance, TArray<EBossPattern>& Out) const;

    /** 成功开始预警后才推进顺序，间隔为两次特殊攻击开始之间的世界秒数。 */
    void RecordStart(EBossPattern Kind, double Now);

    /** 本次生命归属以导演登记的 Boss 和实际池租约为准，不依赖可能被 AI 接管的 Actor Owner。 */
    bool IsCurrent(const ATelegraphedEnemyCharacter& Caster) const;

    TWeakObjectPtr<ADungeonRunDirector> Director;
    double NextSpecial = 0;
    double NextCheck = 0;
    int32 Cursor = 0;
    bool bRoarPending = false;
    bool bSecondPhase = false;
};
