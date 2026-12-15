// 调用链：重建模块的标签快照 → 原生注册表 → 校验标签值和伤害映射。
#if WITH_EDITOR && WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "MyGameplayTags.h"
#include "GameplayTagsManager.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGameplayTagModuleReloadTest, "test_25d.EnemyCombat.DamageTagsAfterModuleReload",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FGameplayTagModuleReloadTest::RunTest(const FString&)
{
    const FMyGameplayTags Before = FMyGameplayTags::Get();
    const FMyGameplayTags Restored = FMyGameplayTags::BuildTagSnapshot();
    auto& Manager = UGameplayTagsManager::Get();
    TestEqual(TEXT("Physical damage is registered in the engine dictionary"),
              Manager.RequestGameplayTag(TEXT("Damage.Physics"), false), Restored.Damage_Physics);
    FGameplayTag Redirected;
    TestTrue(TEXT("Legacy melee Blueprint pin imports as an asset reference"),
             Manager.ImportSingleGameplayTag(Redirected, TEXT("Damage_Physics"), true));
    TestEqual(TEXT("Legacy melee pin resolves to physical damage"), Redirected, Restored.Damage_Physics);
    TestTrue(TEXT("The editor's existing tag tree supplies the new module's physical damage tag"),
             Restored.Damage_Physics.IsValid() && Restored.Damage_Physics == Before.Damage_Physics);
    TestEqual(TEXT("All original damage types still resolve their resistance after reload"),
              Restored.DamageTypesToResistance.Num(), Before.DamageTypesToResistance.Num());
    TestTrue(TEXT("Physical damage maps to physical resistance"),
             Restored.DamageTypesToResistance.FindRef(Before.Damage_Physics).IsValid() &&
                 Restored.DamageTypesToResistance.FindRef(Before.Damage_Physics) == Before.Attributes_Resistance_Physics);
    TestTrue(TEXT("Damage auxiliary tags and death XP remain usable"),
             Restored.Debuff_Chance.IsValid() && Restored.Attributes_Meta_IncomingXP.IsValid());
    return true;
}
#endif
