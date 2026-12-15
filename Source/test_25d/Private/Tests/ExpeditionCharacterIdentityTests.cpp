// 自动化：用独立临时槽经 GameMode 创建角色，再从磁盘读回，核对身份的生成和保留时机。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Engine/World.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameModeBase.h"
#include "Game/VerifiedLocalSave.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/ScopeExit.h"
#include "UI/ViewModel/MVVM_LoadSlot.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionCharacterIdentityTest, "test_25d.Expedition.Profile.CharacterIdentity",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同名角色、重复创建、删除后复用槽位都经过真实菜单使用的存储入口。只清理本次生成的两个槽。
bool FExpeditionCharacterIdentityTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create isolated world"), World))
    {
        return false;
    }
    const FString Prefix = TEXT("ExpeditionIdentityQA_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString FirstSlot = Prefix + TEXT("_A");
    const FString SecondSlot = Prefix + TEXT("_B");
    ON_SCOPE_EXIT
    {
        AMyGameModeBase::DeleteSlot(FirstSlot, 0);
        AMyGameModeBase::DeleteSlot(SecondSlot, 1);
        World->DestroyWorld(false);
    };

    AMyGameModeBase* Mode = World->SpawnActor<AMyGameModeBase>();
    if (!TestNotNull(TEXT("Spawn game mode"), Mode))
    {
        return false;
    }
    UMVVM_LoadSlot* Slot = NewObject<UMVVM_LoadSlot>();
    Slot->SetPlayerName(TEXT("同名角色"));
    Slot->SetLoadSlotName(FirstSlot);
    const ULoadScreenSaveGame* Vacant = Mode->GetSaveSlotData(FirstSlot, 0);
    if (!TestNotNull(TEXT("Vacant slot preview"), Vacant))
    {
        return false;
    }
    TestFalse(TEXT("Preview has no player identity"), Vacant->CharacterId.IsValid());
    TestFalse(TEXT("Preview does not create a save"), FVerifiedLocalSave::DoesSaveGameExist(FirstSlot, 0));
    if (!TestTrue(TEXT("Create first character"), Mode->SaveSlotData(Slot, 0, EPlayerProfession::Mage)))
    {
        return false;
    }
    const ULoadScreenSaveGame* First = Mode->GetSaveSlotData(FirstSlot, 0);
    if (!TestNotNull(TEXT("Read first character from disk"), First))
    {
        return false;
    }
    const FGuid OriginalId = First->CharacterId;
    TestTrue(TEXT("Created character has a persistent identity"), OriginalId.IsValid());
    TestFalse(TEXT("Repeated creation is refused"), Mode->SaveSlotData(Slot, 0, EPlayerProfession::Stander));
    const ULoadScreenSaveGame* Reopened = Mode->GetSaveSlotData(FirstSlot, 0);
    if (!TestNotNull(TEXT("Reopen occupied slot"), Reopened))
    {
        return false;
    }
    TestEqual(TEXT("Repeated load preserves identity"), Reopened->CharacterId, OriginalId);
    TestEqual(TEXT("Repeated creation preserves profession"), Reopened->Profession, EPlayerProfession::Mage);

    Slot->SetLoadSlotName(SecondSlot);
    if (!TestTrue(TEXT("Create same-named character"), Mode->SaveSlotData(Slot, 1, EPlayerProfession::Mage)))
    {
        return false;
    }
    const ULoadScreenSaveGame* Second = Mode->GetSaveSlotData(SecondSlot, 1);
    if (!TestNotNull(TEXT("Read second character from disk"), Second))
    {
        return false;
    }
    TestTrue(TEXT("Same-named characters have separate IDs"),
             Second->CharacterId.IsValid() && Second->CharacterId != OriginalId);

    AMyGameModeBase::DeleteSlot(FirstSlot, 0);
    Slot->SetLoadSlotName(FirstSlot);
    if (!TestTrue(TEXT("Reuse vacated slot"), Mode->SaveSlotData(Slot, 0, EPlayerProfession::Mage)))
    {
        return false;
    }
    const ULoadScreenSaveGame* Replacement = Mode->GetSaveSlotData(FirstSlot, 0);
    if (!TestNotNull(TEXT("Read replacement character"), Replacement))
    {
        return false;
    }
    TestTrue(TEXT("A new character in the old slot has a fresh identity"),
             Replacement->CharacterId.IsValid() && Replacement->CharacterId != OriginalId);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionLegacyIdentityTest, "test_25d.Expedition.Profile.LegacyReadIsNonMutating",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 读取零身份的既有角色仍可显示原始进度，查看存档不会隐式迁移或覆盖磁盘上的角色数据。
bool FExpeditionLegacyIdentityTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create isolated world"), World))
    {
        return false;
    }
    const FString SlotName = TEXT("ExpeditionLegacyQA_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    ON_SCOPE_EXIT
    {
        AMyGameModeBase::DeleteSlot(SlotName, 0);
        World->DestroyWorld(false);
    };

    AMyGameModeBase* Mode = World->SpawnActor<AMyGameModeBase>();
    if (!TestNotNull(TEXT("Spawn game mode"), Mode))
    {
        return false;
    }
    ULoadScreenSaveGame* Legacy = NewObject<ULoadScreenSaveGame>();
    Legacy->SaveSlotStatus = Taken;
    Legacy->Profession = EPlayerProfession::Stander;
    Legacy->XP = 417;
    TArray<uint8> Before;
    if (!TestTrue(TEXT("Write legacy-shaped fixture"), UGameplayStatics::SaveGameToSlot(Legacy, SlotName, 0)) ||
        !TestTrue(TEXT("Read original bytes"), UGameplayStatics::LoadDataFromSlot(Before, SlotName, 0)))
    {
        return false;
    }
    const ULoadScreenSaveGame* Loaded = Mode->GetSaveSlotData(SlotName, 0);
    if (!TestNotNull(TEXT("Existing character still loads"), Loaded))
    {
        return false;
    }
    TestFalse(TEXT("Load does not invent an unsaved identity"), Loaded->CharacterId.IsValid());
    TestEqual(TEXT("Existing progress retained"), Loaded->XP, 417);
    TestEqual(TEXT("Existing profession retained"), Loaded->Profession, EPlayerProfession::Stander);
    TArray<uint8> After;
    TestTrue(TEXT("Read slot after preview"), UGameplayStatics::LoadDataFromSlot(After, SlotName, 0));
    TestTrue(TEXT("Preview leaves file contents untouched"), Before == After);
    return true;
}
#endif
