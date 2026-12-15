// 自动化入口：真实关底蓝图 → ASC 激活 / 前摇取消 → 蒙太奇接触 → 原伤害 GE → 施法收尾及脱手寿命。
#if WITH_DEV_AUTOMATION_TESTS

#include "Tests/AbilityGraphTestFixture.h"
#include "Tests/DungeonPlayerRunTestTypes.h"
#include "AbilitySystem/Data/CharacterClassInfo.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimMontage.h"
#include "Boss/BossPatternAbility.h"
#include "Boss/BossPatternField.h"
#include "Character/TelegraphedEnemyCharacter.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Engine/GameInstance.h"
#include "EngineUtils.h"
#include "Game/MyGameModeBase.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Misc/AutomationTest.h"
#include "MyGameplayTags.h"
#include "TimerManager.h"
#include "UObject/Script.h"

namespace
{
    // 测试世界不 BeginPlay，直接驱动真实蒙太奇及 GA 定时器，不启动行为树、联机或存档。
    struct FBossCastFixture : FAbilityGraphTestFixture
    {
        ATelegraphedEnemyCharacter* Guardian = nullptr;
        ADungeonPlayerRunTestPawn* Player = nullptr;
        UAbilitySystemComponent* BossASC = nullptr;
        UAbilitySystemComponent* PlayerASC = nullptr;

        // 按真实角色蓝图配置设置武器、骨架和蒙太奇。用原生动画实例单独验证接触时钟。
        bool Setup(const TCHAR* Path)
        {
            Source->Destroy();
            Target->Destroy();
            World->SetGameInstance(NewObject<UGameInstance>(GEngine));
            FURL URL;
            URL.AddOption(TEXT("game=/Script/test_25d.MyGameModeBase"));
            World->SetGameMode(URL);
            auto* Mode = Cast<AMyGameModeBase>(World->GetAuthGameMode());
            auto* Type = LoadClass<ATelegraphedEnemyCharacter>(nullptr, Path);
            if (!Mode || !Type)
            {
                return false;
            }
            Mode->CharacterClassInfo = LoadObject<UCharacterClassInfo>(
                nullptr, TEXT("/Game/BluePrints/AbilitySystem/Data/DA_CharacterClassInfo.DA_CharacterClassInfo"));
            if (!Mode->CharacterClassInfo || !Mode->CharacterClassInfo->DamageCalConst)
            {
                return false;
            }

            auto* Floor = World->SpawnActor<AActor>();
            auto* Ground = NewObject<UBoxComponent>(Floor);
            Floor->SetRootComponent(Ground);
            Floor->AddInstanceComponent(Ground);
            Ground->SetBoxExtent(FVector(2000, 2000, 10));
            Ground->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
            Ground->SetCollisionObjectType(ECC_WorldStatic);
            Ground->SetCollisionResponseToAllChannels(ECR_Block);
            Ground->RegisterComponent();
            Floor->SetActorLocation(FVector(0, 0, -10));

            Guardian = World->SpawnActor<ATelegraphedEnemyCharacter>(Type, FVector(0, 0, 200), FRotator::ZeroRotator);
            if (!Guardian || !Guardian->GetCombatConfig() || !Guardian->GetCombatConfig()->DamageEffect)
            {
                return false;
            }
            if (!Guardian->IsActorInitialized())
            {
                Guardian->AutoPossessAI = EAutoPossessAI::Disabled;
                Guardian->InitializeComponents();
                Guardian->PostInitializeComponents();
            }
            Guardian->GetMesh()->SetAnimationMode(EAnimationMode::AnimationBlueprint);
            Guardian->GetMesh()->SetAnimInstanceClass(UAnimInstance::StaticClass());
            BossASC = Guardian->GetAbilitySystemComponent();
            BossASC->InitAbilityActorInfo(Guardian, Guardian);
            BossASC->AddAttributeSetSubobject(CastChecked<UMyAttributeSet>(Guardian->GetAttributeSet()));
            BossASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxHealthAttribute(), 10000.f);
            BossASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 10000.f);
            auto* State = World->SpawnActor<AMyPlayerState>();
            Player = World->SpawnActor<ADungeonPlayerRunTestPawn>(FVector(310, 0, 200), FRotator::ZeroRotator);
            if (!Player || !State)
            {
                return false;
            }
            Player->AttachState(State);
            if (!Player->IsActorInitialized())
            {
                Player->InitializeComponents();
                Player->PostInitializeComponents();
            }
            Player->Tags.AddUnique(TEXT("Player"));
            PlayerASC = State->GetAbilitySystemComponent();
            PlayerASC->AddAttributeSetSubobject(CastChecked<UMyAttributeSet>(State->GetAttributeSet()));
            PlayerASC->SetNumericAttributeBase(UMyAttributeSet::GetMaxHealthAttribute(), 10000.f);
            PlayerASC->SetNumericAttributeBase(UMyAttributeSet::GetHealthAttribute(), 10000.f);
            // 玩家参与命中查询，冲锋沿预警走廊通过目标，不让测试胶囊提前阻挡位移。
            Player->GetCapsuleComponent()->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
            Player->GetCapsuleComponent()->SetCollisionObjectType(ECC_Pawn);
            Player->GetCapsuleComponent()->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
            Player->SetActorLocation(FVector(310, 0, Player->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2));
            Guardian->SetCombatTarget_Implementation(Player);
            return Guardian->GetMesh()->GetAnimInstance() && Guardian->CombatTarget == Player;
        }

        // 仅观察本施法者生成的实体，不调用其释放入口。
        ABossPatternField* Field(EBossPattern Kind) const
        {
            for (TActorIterator<ABossPatternField> It(World); It; ++It)
            {
                if (It->GetOwner() == Guardian && It->GetPatternState().Kind == Kind && !It->IsActorBeingDestroyed())
                {
                    return *It;
                }
            }
            return nullptr;
        }

        // 手动推进世界时钟，不调用其他角色的 AI 或输入。重复玩家碰撞查询和伤害均走生产代码。
        void Frame(EBossPattern Kind)
        {
            constexpr float Step = .02f;
            ++GFrameCounter;
            World->TimeSeconds += Step;
            Guardian->GetMesh()->TickAnimation(Step, false);
            Guardian->GetMesh()->GetAnimInstance()->DispatchQueuedAnimEvents();
            World->GetTimerManager().Tick(Step);
            if (auto* Active = Field(Kind))
            {
                Active->Tick(Step);
            }
        }

        // 观察实际生命变化，不能仅凭 GA 返回成功判定命中。
        float Health() const
        {
            return PlayerASC->GetNumericAttribute(UMyAttributeSet::GetHealthAttribute());
        }
    };
} // namespace

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FBossPatternCastTest, "test_25d.BossPatterns.AuthoredMontageCasts",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 两套正式资产各跑七种能力，验证独立冷却、打断、原蒙太奇、实际伤害和退场。
bool FBossPatternCastTest::RunTest(const FString&)
{
    FEditorScriptExecutionGuard Guard;
    for (const auto* Path : {TEXT("/Game/BluePrints/Characters/StoneGolem/BP_StoneGolemElite.BP_StoneGolemElite_C"),
                             TEXT("/Game/BluePrints/Characters/Grux/Expansion/BP_GruxBoss.BP_GruxBoss_C")})
    {
        FBossCastFixture F;
        if (!TestTrue(Path, F.Setup(Path)))
        {
            continue;
        }
        for (const auto Kind :
             {EBossPattern::PhaseRoar, EBossPattern::DelayedCircles, EBossPattern::Charge, EBossPattern::Nova,
              EBossPattern::Barrage, EBossPattern::Pillars, EBossPattern::SpinningAxe})
        {
            const auto& Row = UBossPatternAbility::GetTuning(Kind);
            FStoneGolemAttackTuning Tuning;
            const auto Label = FString::Printf(TEXT("%s %s"), *F.Guardian->GetName(),
                                               *StaticEnum<EBossPattern>()->GetNameStringByValue(int64(Kind)));
            if (!TestTrue(Label + TEXT(" has a compatible montage"),
                          UBossPatternAbility::AnimationFor(*F.Guardian, Row, Tuning)))
            {
                continue;
            }
            F.Guardian->SetActorLocation(
                FVector(0, 0, F.Guardian->GetCapsuleComponent()->GetScaledCapsuleHalfHeight() + 2));
            F.Guardian->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
            auto* ASC = F.BossASC;
            const auto Handle = ASC->GiveAbility(FGameplayAbilitySpec(UBossPatternAbility::ForPattern(Kind), 1));
            const float Before = F.Health();
            if (!TestTrue(Label + TEXT(" starts a warning"),
                          ASC->TryActivateAbility(Handle) && F.Guardian->HasActiveAttackWarning() && F.Field(Kind)))
            {
                ASC->CancelAllAbilities();
                continue;
            }

            ASC->CancelAbilityHandle(Handle);
            TestTrue(Label + TEXT(" cancelled windup leaves no hit"),
                     !F.Field(Kind) && !F.Guardian->IsAttacking() && F.Health() == Before);
            TestFalse(Label + TEXT(" cannot bypass cooldown"), ASC->TryActivateAbility(Handle));
            ASC->RemoveActiveEffects(FGameplayEffectQuery());
            if (!TestTrue(Label + TEXT(" restarts"), ASC->TryActivateAbility(Handle) && F.Field(Kind)))
            {
                continue;
            }
            bool SawMontage = false;
            bool SawStun = false;
            for (int32 Step = 0; Step < 260 && F.Guardian->IsAttacking(); ++Step)
            {
                F.Frame(Kind);
                SawMontage |= F.Guardian->GetMesh()->GetAnimInstance()->Montage_IsActive(Tuning.Montage);
                SawStun |= F.PlayerASC->HasMatchingGameplayTag(FMyGameplayTags::Get().Debuff_Stun);
            }
            TestTrue(Label + TEXT(" plays original contact animation"), SawMontage);
            const auto* EndedSpec = ASC->FindAbilitySpecFromHandle(Handle);
            TestTrue(Label + TEXT(" restores movement and ends the spec"),
                     !F.Guardian->IsAttacking() && EndedSpec && !EndedSpec->IsActive() &&
                         F.Guardian->GetCharacterMovement()->MovementMode == MOVE_Walking);
            if (Kind == EBossPattern::PhaseRoar)
            {
                TestTrue(Label + TEXT(" sends the stun to the player ASC"), SawStun);
            }
            if (Kind == EBossPattern::Charge)
            {
                TestTrue(Label + TEXT(" moved along the locked direction"), F.Guardian->GetActorLocation().X > 270);
            }
            if (Kind == EBossPattern::SpinningAxe)
            {
                TestTrue(Label + TEXT(" persists after recovery"), F.Field(Kind) && F.Field(Kind)->IsDetached());
                const auto* NextSpec =
                    ASC->FindAbilitySpecFromClass(UBossPatternAbility::ForPattern(EBossPattern::Nova));
                if (TestNotNull(TEXT("Follow-up spec"), NextSpec))
                {
                    const auto Next = NextSpec->Handle;
                    TestTrue(Label + TEXT(" allows a second cast while moving"),
                             ASC->TryActivateAbility(Next) && F.Guardian->IsAttacking() && F.Field(Kind));
                    ASC->CancelAbilityHandle(Next);
                }
            }
            for (int32 Step = 0; Step < 380 && F.Field(Kind); ++Step)
            {
                F.Frame(Kind);
            }
            TestTrue(Label + TEXT(" expires"), !F.Field(Kind));
            TestTrue(Label + TEXT(" actual damage matches the role"),
                     Kind == EBossPattern::Pillars ? F.Health() == Before : F.Health() < Before);
        }
    }
    return true;
}

#endif
