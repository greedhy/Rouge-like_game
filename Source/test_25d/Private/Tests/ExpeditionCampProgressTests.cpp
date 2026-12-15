// 自动化入口 → 真实选角迁移/营地登记/条件写入 → 重读独立的随机测试槽并清理。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/LocalCharacterIdentity.h"
#include "Game/MyGameInstance.h"
#include "Game/MyGameModeBase.h"
#include "Game/VerifiedLocalSave.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "UI/ViewModel/MVVM_LoadSlot.h"

namespace
{
    /** 每个用例分配自己的槽名前缀，防止并行或重复运行碰到已有角色。 */
    FString NewTestSlot()
    {
        return TEXT("ExpeditionCampQA_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    }

    /** 为新建的本机 GameInstance 重做正式的角色身份解析，避免从上次实例复制运行中状态。 */
    UMyGameInstance* ReopenCharacter(const FString& SlotName, int32 SlotIndex)
    {
        FText Error;
        const ULoadScreenSaveGame* Character = FLocalCharacterIdentity::ResolveForPlay(SlotName, SlotIndex, Error);
        if (!Character || !Character->CharacterId.IsValid())
        {
            return nullptr;
        }
        auto* Game = NewObject<UMyGameInstance>(GEngine);
        Game->LoadSlotName = SlotName;
        Game->LoadSlotIndex = SlotIndex;
        Game->SelectedCharacterId = Character->CharacterId;
        return Game;
    }
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionLegacyIdentityCommitTest, "test_25d.Expedition.Profile.LegacyIdentityCommit",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 保留无身份旧槽的原始字节，真实继续入口迁移后重新开档，再次进入仍使用同一个持久身份。
bool FExpeditionLegacyIdentityCommitTest::RunTest(const FString&)
{
    const FString Slot = NewTestSlot();
    auto* Legacy = NewObject<ULoadScreenSaveGame>();
    Legacy->SaveSlotStatus = Taken;
    Legacy->Profession = EPlayerProfession::Stander;
    Legacy->XP = 471;
    TArray<uint8> Original;
    if (!TestTrue(TEXT("Serialize historical profile"), UGameplayStatics::SaveGameToMemory(Legacy, Original)))
    {
        return false;
    }
    const FString Backup = FString::Printf(TEXT("LegacyIdentity_%s_0_%s"), *Slot,
                                           *FSHA1::HashBuffer(Original.GetData(), Original.Num()).ToString());
    ON_SCOPE_EXIT
    {
        FVerifiedLocalSave::DeleteGameInSlot(Slot, 0);
        FVerifiedLocalSave::DeleteGameInSlot(Backup, 0);
    };
    if (!TestTrue(TEXT("Write only the random legacy slot"), UGameplayStatics::SaveDataToSlot(Original, Slot, 0)))
    {
        return false;
    }
    FText Error;
    const auto* Migrated = FLocalCharacterIdentity::ResolveForPlay(Slot, 0, Error);
    const auto* FromDisk = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Slot, 0));
    if (!TestNotNull(TEXT("Continue migrates occupied legacy slot"), Migrated) ||
        !TestNotNull(TEXT("Migrated character reloads from primary"), FromDisk))
    {
        return false;
    }
    TestTrue(TEXT("Migrated identity is valid"), FromDisk->CharacterId.IsValid());
    TestEqual(TEXT("Selected identity matches disk"), Migrated->CharacterId, FromDisk->CharacterId);
    TestEqual(TEXT("Migration preserves XP"), FromDisk->XP, 471);
    TestEqual(TEXT("Migration preserves profession"), FromDisk->Profession, EPlayerProfession::Stander);
    TArray<uint8> SavedBackup;
    TestTrue(TEXT("Raw legacy backup exists"), UGameplayStatics::LoadDataFromSlot(SavedBackup, Backup, 0));
    TestTrue(TEXT("Backup matches pre-migration bytes"), SavedBackup == Original);

    TArray<uint8> BeforeRetry;
    TestTrue(TEXT("Read committed bytes"), FVerifiedLocalSave::LoadDataFromSlot(BeforeRetry, Slot, 0));
    const auto* Retry = FLocalCharacterIdentity::ResolveForPlay(Slot, 0, Error);
    if (!TestNotNull(TEXT("Repeated continue resolves"), Retry))
    {
        return false;
    }
    TestEqual(TEXT("Repeated continue keeps committed GUID"), Retry->CharacterId, FromDisk->CharacterId);
    TArray<uint8> AfterRetry;
    TestTrue(TEXT("Read profile after retry"), FVerifiedLocalSave::LoadDataFromSlot(AfterRetry, Slot, 0));
    TestTrue(TEXT("Retry leaves committed bytes untouched"), AfterRetry == BeforeRetry);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionCampOwnershipTest, "test_25d.Expedition.Camp.RescuePersistsPerCharacter",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 通过实际新建入口创建两个同名角色。另起 GameInstance 后，只有获救者保有首次救援的勘测图。
bool FExpeditionCampOwnershipTest::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create isolated world"), World))
    {
        return false;
    }
    const FString Prefix = NewTestSlot();
    const FString FirstSlot = Prefix + TEXT("_A");
    const FString SecondSlot = Prefix + TEXT("_B");
    TArray<FString> CampSlots;
    ON_SCOPE_EXIT
    {
        for (const FString& Slot : CampSlots)
        {
            FVerifiedLocalSave::DeleteGameInSlot(Slot, 0);
        }
        FVerifiedLocalSave::DeleteGameInSlot(FirstSlot, 0);
        FVerifiedLocalSave::DeleteGameInSlot(SecondSlot, 1);
        World->DestroyWorld(false);
    };
    auto* Mode = World->SpawnActor<AMyGameModeBase>();
    if (!TestNotNull(TEXT("Spawn game mode"), Mode))
    {
        return false;
    }
    auto* Model = NewObject<UMVVM_LoadSlot>();
    Model->SetPlayerName(TEXT("同名探险者"));
    Model->SetLoadSlotName(FirstSlot);
    if (!TestTrue(TEXT("Create first character"), Mode->SaveSlotData(Model, 0, EPlayerProfession::Stander)))
    {
        return false;
    }
    Model->SetLoadSlotName(SecondSlot);
    if (!TestTrue(TEXT("Create second same-name character"), Mode->SaveSlotData(Model, 1, EPlayerProfession::Stander)))
    {
        return false;
    }
    const auto* FirstProfile = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(FirstSlot, 0));
    const auto* SecondProfile = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(SecondSlot, 1));
    if (!TestTrue(TEXT("First new slot already has a GUID"), FirstProfile && FirstProfile->CharacterId.IsValid()) ||
        !TestTrue(TEXT("Second new slot already has a GUID"), SecondProfile && SecondProfile->CharacterId.IsValid()))
    {
        return false;
    }
    UMyGameInstance* First = ReopenCharacter(FirstSlot, 0);
    UMyGameInstance* Second = ReopenCharacter(SecondSlot, 1);
    if (!TestNotNull(TEXT("Select first character"), First) || !TestNotNull(TEXT("Select second character"), Second))
    {
        return false;
    }
    TestTrue(TEXT("Two characters have different identities"), First->SelectedCharacterId != Second->SelectedCharacterId);
    CampSlots.Add(TEXT("ExpeditionCamp_") + First->SelectedCharacterId.ToString(EGuidFormats::Digits));
    CampSlots.Add(TEXT("ExpeditionCamp_") + Second->SelectedCharacterId.ToString(EGuidFormats::Digits));

    FText Error;
    constexpr int32 FirstLayout = 17491;
    if (!TestTrue(TEXT("Save first rescue"), ExpeditionCamp::RecordCartographerRescue(*First, FirstLayout, Error)))
    {
        return false;
    }
    UMyGameInstance* Restarted = ReopenCharacter(FirstSlot, 0);
    if (!TestNotNull(TEXT("Select character in a fresh game instance"), Restarted))
    {
        return false;
    }
    int32 Seed = 0;
    TestTrue(TEXT("Fresh game instance reads saved chart"), ExpeditionCamp::FindChart(*Restarted, Seed, Error));
    TestEqual(TEXT("Chart preserves the rescued layout"), Seed, FirstLayout);
    TestTrue(TEXT("A second rescue is accepted"), ExpeditionCamp::RecordCartographerRescue(*Restarted, 28902, Error));
    TestTrue(TEXT("Reload chart after duplicate rescue"), ExpeditionCamp::FindChart(*First, Seed, Error));
    TestEqual(TEXT("First rescue still chooses the layout"), Seed, FirstLayout);
    TestFalse(TEXT("Second character has no chart"), ExpeditionCamp::FindChart(*Second, Seed, Error));
    TestTrue(TEXT("Absence is distinct from an unreadable chart"), Error.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionLocalSaveConflictTest, "test_25d.Expedition.Profile.ConditionalWriteConflict",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 模拟两个调用者持有相同旧版本。第一笔更新提交后，过期更新和重复创建都必须保留胜出的字节。
bool FExpeditionLocalSaveConflictTest::RunTest(const FString&)
{
    const FString Slot = NewTestSlot();
    ON_SCOPE_EXIT
    {
        FVerifiedLocalSave::DeleteGameInSlot(Slot, 0);
    };
    const TArray<uint8> Original = {1, 2, 3};
    const TArray<uint8> Accepted = {4, 5, 6};
    const TArray<uint8> Stale = {7, 8, 9};
    FText Error;
    if (!TestTrue(TEXT("Create a new slot"), FVerifiedLocalSave::Write(Slot, 0, Original, nullptr, Error)) ||
        !TestTrue(TEXT("Commit matching revision"), FVerifiedLocalSave::Write(Slot, 0, Accepted, &Original, Error)))
    {
        return false;
    }
    TestFalse(TEXT("Reject the stale prior revision"), FVerifiedLocalSave::Write(Slot, 0, Stale, &Original, Error));
    TestFalse(TEXT("Conflict gives a reason"), Error.IsEmpty());
    TestFalse(TEXT("Reject duplicate creation"), FVerifiedLocalSave::Write(Slot, 0, Stale, nullptr, Error));
    TArray<uint8> Committed;
    TestTrue(TEXT("Read final value"), FVerifiedLocalSave::LoadDataFromSlot(Committed, Slot, 0));
    TestTrue(TEXT("Winning bytes survived both conflicts"), Committed == Accepted);
    return true;
}
#endif
