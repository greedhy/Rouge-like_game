// 测试链：磁盘正式目录 -> 菜单选择/学习/装槽 -> ASC 正式输入 -> 真实目标数据/一次 Commit -> 原生图收尾。
// 临时世界包含 Actor 与 Mass 敌人；无视口时只模拟拥有者的合法预测传输，不替换图、不写存档。
#if WITH_DEV_AUTOMATION_TESTS

#include "AbilityActualMageFrontendFixture.h"
#include "AbilitySystem/Data/AbilityInfo.h"
#include "AbilitySystem/Unified/WorkshopUtilityAbilities.h"
#include "Blueprint/UserWidget.h"
#include "Components/BoxComponent.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Framework/Text/RichTextMarkupProcessing.h"
#include "Misc/AutomationTest.h"
#include "PureMass/PureMassSubsystem.h"
#include "UI/WidgetController/SpellMenuWidgetController.h"

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FWorkshopMageFormalCatalog, "test_25d.UnifiedGA.WorkshopMageCatalog.FormalCast",
                                  EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** 从独立的交付白名单枚举每个真实 GA 和三个正式目录，避免只测工作台的追加目录。 */
void FWorkshopMageFormalCatalog::GetTests(TArray<FString>& Names, TArray<FString>& Commands) const
{
    const TCHAR* Spells[] = {
        TEXT("ArcaneBarrier"),    TEXT("StasisField"),     TEXT("SoakingRain"),       TEXT("CinderBlast"),
        TEXT("ThunderImpact"),    TEXT("CrystalBurst"),    TEXT("VenomMire"),         TEXT("MireIgnition"),
        TEXT("FrostSurge"),       TEXT("WetArc"),          TEXT("TerrainDispel"),     TEXT("GaleSweep"),
        TEXT("IceShatter"),       TEXT("EmberDetonation"), TEXT("TidalMend"),         TEXT("FrostAegis"),
        TEXT("LavaFreeze"),       TEXT("FrostCorrode"),    TEXT("SteamCondensation"), TEXT("ConductiveRecharge"),
        TEXT("ThunderMarkBurst"), TEXT("FrostShower"),     TEXT("WaterShallows"),     TEXT("WaterFreeze"),
        TEXT("WaterElectrify"),   TEXT("FrostHarvest"),    TEXT("BogHarvest"),        TEXT("TidalPhases"),
        TEXT("EmberRush"),        TEXT("MistLift"),        TEXT("MistCondense"),      TEXT("StormMist"),
        TEXT("MistDispel"),       TEXT("StormCatalyst"),   TEXT("FrostCatalyst"),     TEXT("EmberRupture"),
        TEXT("ConductiveRelay")};
    for (const TCHAR* Catalog : {TEXT("Actor"), TEXT("Mass"), TEXT("Batch5")})
    {
        for (const TCHAR* Spell : Spells)
        {
            Names.Add(FString::Printf(TEXT("%s.%s"), Catalog, Spell));
            Commands.Add(FString::Printf(TEXT("%s|%s"), Catalog, Spell));
        }
    }
}

/** 正式学习必须扣点、职业匹配且能从普通槽释放；条件技能的空放也必须正常提交和结束。 */
bool FWorkshopMageFormalCatalog::RunTest(const FString& Parameters)
{
    FString CatalogName;
    FString Name;
    Parameters.Split(TEXT("|"), &CatalogName, &Name);
    const TCHAR* CatalogPath =
        CatalogName == TEXT("Mass")     ? TEXT("/Game/PureMass/DA_MassAbilityInfo.DA_MassAbilityInfo")
        : CatalogName == TEXT("Batch5") ? TEXT("/Game/PrototypeExtensions/Batch5/DA_AbilityInfo.DA_AbilityInfo")
                                        : TEXT("/Game/BluePrints/AbilitySystem/Data/DA_AbilityInfo.DA_AbilityInfo");
    auto* Catalog = LoadObject<UAbilityInfo>(nullptr, CatalogPath);
    const FGameplayTag Identity = FGameplayTag::RequestGameplayTag(*FString::Printf(TEXT("Abilities.Mage.%s"), *Name));
    if (!TestNotNull(TEXT("Formal catalog loads"), Catalog))
    {
        return false;
    }
    const auto Row = Catalog->FindAbilityInfoForTag(Identity);
    const FString ClassPath = FString::Printf(TEXT("/Script/test_25d.Workshop%s"), *Name);
    if (!TestTrue(TEXT("Exact native identity is selectable, with a real icon"),
                  Row.Ability && Row.Ability->GetPathName() == ClassPath && Row.Icon &&
                      Row.RequiredProfession == EPlayerProfession::Mage && Row.LevelRequirement == 1 &&
                      Row.AbilityType == FMyGameplayTags::Get().Abilities_Type_Offensive))
    {
        return false;
    }
    FAbilityActualMageFrontendFixture F;
    auto* Mode = CastChecked<AMyGameModeBase>(F.World->GetAuthGameMode());
    Mode->AbilityInfo = Catalog;
    F.Pawn->SetActorLocation(FVector(0, 0, 96));
    F.Pawn->GetCharacterMovement()->SetMovementMode(MOVE_Walking);
    // 实际地面供位移投影与地形接触使用；不绕过角色移动租约或改技能的射程。
    auto* Floor = F.World->SpawnActor<AActor>();
    auto* Collision = NewObject<UBoxComponent>(Floor);
    Floor->SetRootComponent(Collision);
    Collision->SetBoxExtent(FVector(2000, 2000, 10));
    Collision->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
    Collision->SetCollisionObjectType(ECC_WorldStatic);
    Collision->SetCollisionResponseToAllChannels(ECR_Block);
    Collision->RegisterComponent();
    Floor->SetActorLocation(FVector(0, 0, -10));
    auto* Mass = F.World->GetSubsystem<UPureMassSubsystem>();
    Mass->Enable();
    auto* Monster = NewObject<UPureMassMonsterType>(F.World);
    Monster->Health = 10000.f;
    Monster->XPReward = 0;
    TestTrue(TEXT("A live Mass target accompanies the Actor target"),
             Mass->SpawnMonster(Monster, FVector(250, 70, 0)) > 0);

    F.State->SetSpellPoints(1);
    F.PlayerASC->UpdateAbilityStatuses(1);
    const auto& Tags = FMyGameplayTags::Get();
    TestEqual(TEXT("New native skill is eligible through the production catalog"),
              F.PlayerASC->GetStatusFromAbilityTag(Identity), Tags.Abilities_Status_Eligible);
    auto* Menu = NewObject<USpellMenuWidgetController>(F.State);
    Menu->SetWidgetControllerParams(
        FWidgetControllerParams(F.Controller, F.State, F.PlayerASC, F.State->GetAttributeSet()));
    Menu->SpellGlobeSelected(Identity);
    Menu->SpendPointButtonPressed();
    TestEqual(TEXT("Learning spends exactly one point"), F.State->GetSpellPoints(), 0);
    TestEqual(TEXT("The real spec becomes unlocked"), F.PlayerASC->GetStatusFromAbilityTag(Identity),
              Tags.Abilities_Status_Unlocked);
    Menu->EquipButtonPressed();
    Menu->SpellRowGlobePressed(Tags.InputTag_4, Tags.Abilities_Type_Offensive);
    TestEqual(TEXT("Equip uses the normal fourth active slot"), F.PlayerASC->GetSlotFromAbilityTag(Identity),
              Tags.InputTag_4);
    auto* Spec = F.PlayerASC->GetSpecFromAbilityTag(Identity);
    auto* Ability = Spec ? Cast<UWorkshopUtilityAbility>(Spec->GetPrimaryInstance()) : nullptr;
    if (!TestNotNull(TEXT("Formal grant creates the original native frontend"), Ability))
    {
        return false;
    }
    FString Description;
    FString Next;
    F.PlayerASC->GetDescriptionsByAbilityTag(Identity, Description, Next);
    TestTrue(TEXT("The actual menu has effect, usage, cost and cooldown descriptions"),
             !Ability->SpellUsage.IsEmpty() && Description.Contains(TEXT("效果：")) &&
                 Description.Contains(TEXT("用法：")) && Description.Contains(TEXT("法力")) &&
                 Description.Contains(Ability->SpellName.ToString()) && Next == Description);
    // 用引擎真实解析器检查每行，捕获富文本跨行导致的标签外露，而非只检查原始字符串含有说明。
    TArray<FTextLineParseResults> DescriptionLines;
    FString ParsedDescription;
    FDefaultRichTextMarkupParser::GetStaticInstance()->Process(DescriptionLines, Description, ParsedDescription);
    TestEqual(TEXT("The description contains five styled paragraphs"), DescriptionLines.Num(), 5);
    for (const auto& Line : DescriptionLines)
    {
        TestTrue(TEXT("Each paragraph parses as a complete rich-text run, without literal markup"),
                 Line.Runs.Num() == 1 && !Line.Runs[0].Name.IsEmpty());
    }
    const float Before = F.PlayerASC->GetNumericAttribute(UMyAttributeSet::GetManaAttribute());
    F.PlayerASC->AbilityInputTagPressed(Tags.InputTag_4);
    F.PlayerASC->AbilityInputTagHeld(Tags.InputTag_4);
    TestTrue(TEXT("Normal input reaches the equipped formal spec"), Spec->InputPressed);
    if (!Ability->IsActive() && Ability->GetNetExecutionPolicy() == EGameplayAbilityNetExecutionPolicy::LocalPredicted)
    {
        // 无本地视口的服务器夹具接收拥有者预测包，保持原 GA 网络策略。
        FPredictionKey Prediction;
        Prediction.Current = 2401;
        F.PlayerASC->CallServerTryActivateAbility(Spec->Handle, true, Prediction);
    }
    if (Ability->TargetMode != EUnifiedAbilityTargetMode::Self)
    {
        if (!TestTrue(TEXT("The real target task is awaiting ground input"), Ability->IsActive()))
        {
            return false;
        }
        auto* Hit = new FGameplayAbilityTargetData_SingleTargetHit();
        Hit->HitResult.bBlockingHit = true;
        Hit->HitResult.Location = Hit->HitResult.ImpactPoint = FVector(200, 0, 0);
        Hit->HitResult.Item = INDEX_NONE;
        FGameplayAbilityTargetDataHandle Data;
        Data.Add(Hit);
        F.PlayerASC->ServerSetReplicatedTargetData(Spec->Handle,
                                                   Ability->GetCurrentActivationInfo().GetActivationPredictionKey(),
                                                   Data, FGameplayTag(), FPredictionKey());
    }
    F.PlayerASC->AbilityInputTagReleased(Tags.InputTag_4);
    TestTrue(TEXT("A genuine Commit spends mana"),
             F.PlayerASC->GetNumericAttribute(UMyAttributeSet::GetManaAttribute()) < Before);
    TestTrue(TEXT("The skill grants its catalog cooldown"), F.PlayerASC->HasMatchingGameplayTag(Row.CooldownTag));
    F.Step(2.5f);
    TestFalse(TEXT("The finite native skill ends without a forced cancel"), Ability->IsActive());
    TestFalse(TEXT("No target task, graph task or timeout survives the cast"), Ability->HasPendingGraphWork());
    TestTrue(TEXT("Movement is available after the cast"), F.Pawn->GetCharacterMovement()->MovementMode != MOVE_None);
    TestFalse(TEXT("Formal casting did not create a free workshop preview"), F.Developer->GetPreviewHandle().IsValid());
    // 职业检查沿用生产目录，不向其他职业泄漏可学习项。
    F.State->Profession = EPlayerProfession::Stander;
    TestFalse(TEXT("The native mage spell remains Mage-only"), Catalog->CanLearn(Identity, F.Pawn));
    return true;
}
#endif
