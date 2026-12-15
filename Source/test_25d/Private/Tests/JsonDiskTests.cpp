// 调用链：Automation RunTests test_25d.Expedition.Json.Disk → 独立 GUID 槽 → 存档 API → 真实文件核验。
// 测试用 UE 默认 .sav 接口构造历史原件，不访问玩家槽或改动默认成员密钥。

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS

#include "Backpack/BackpackPersistence.h"
#include "Dom/JsonObject.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/VerifiedLocalSave.h"
#include "HAL/FileManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"

namespace JsonDiskTests
{
    /** 每个场景都有独立路径。提前返回时也只清理由本用例创建的槽位。 */
    struct FSlot
    {
        const FString Name = TEXT("JsonDiskQA_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
        const FString Json = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Name + TEXT(".json"));
        const FString Backup = Json + TEXT(".bak");
        const FString Pending = Json + TEXT(".pending");
        const FString BackupPending = Backup + TEXT(".pending");

        /** 撤销测试注入的空目录，再通过与游戏相同的入口删除历史文件。 */
        ~FSlot()
        {
            IFileManager::Get().DeleteDirectory(*Pending, false, false);
            FVerifiedLocalSave::DeleteGameInSlot(Name, 0);
            // 仅有暂存文件的首次写入不占槽。即使用例提前失败也要清理这两条独立测试路径。
            IFileManager::Get().Delete(*Pending, false, false, true);
            IFileManager::Get().Delete(*BackupPending, false, false, true);
        }

        /** 生成可区分每次保存的角色，便于识别读到了旧版还是最新主档。 */
        ULoadScreenSaveGame* MakeCharacter(int32 Experience) const
        {
            auto* Character = NewObject<ULoadScreenSaveGame>();
            Character->SlotName = Name;
            Character->PlayerName = TEXT("旧营地·甲");
            Character->CharacterId = FGuid::NewGuid();
            Character->SaveSlotStatus = Taken;
            Character->XP = Experience;
            return Character;
        }

        /** 在实际主档上仅提升外层格式版本，验证未来版本不能被当前写入器覆盖。 */
        bool WriteFutureVersion() const
        {
            FString Text;
            TSharedPtr<FJsonObject> Root;
            if (!FFileHelper::LoadFileToString(Text, *Json) ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid() ||
                !Root->HasTypedField<EJson::Number>(TEXT("Version")))
            {
                return false;
            }
            Root->SetNumberField(TEXT("Version"), 999999);
            FString Future;
            return FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Future)) &&
                   FFileHelper::SaveStringToFile(Future, *Json, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        }
    };
} // namespace JsonDiskTests

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonDiskUpgradeTest, "test_25d.Expedition.Json.Disk.LegacyUpgradeAndConflict",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 用原始 UE 文件跨格式写入。首存须匹配 .sav，此后须匹配 .json，删除不能让旧角色复活。
bool FJsonDiskUpgradeTest::RunTest(const FString&)
{
    const JsonDiskTests::FSlot Slot;
    const JsonDiskTests::FSlot Other;
    auto* Character = Slot.MakeCharacter(11);
    TArray<uint8> Legacy;
    TArray<uint8> Initial;
    TArray<uint8> Winner;
    TArray<uint8> Actual;
    FText Error;
    if (!TestTrue(TEXT("Write historical GVAS"), UGameplayStatics::SaveGameToSlot(Character, Slot.Name, 0)) ||
        !TestTrue(TEXT("Read exact legacy bytes"), FVerifiedLocalSave::LoadDataFromSlot(Legacy, Slot.Name, 0)) ||
        !TestTrue(TEXT("Legacy reader accepts this character"),
                  Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0)) != nullptr))
    {
        return false;
    }
    TestFalse(TEXT("Load never migrates"), IFileManager::Get().FileExists(*Slot.Json));
    TestTrue(TEXT("UE and conditional reader see identical bytes"),
             UGameplayStatics::LoadDataFromSlot(Actual, Slot.Name, 0) && Actual == Legacy);
    Character->XP = 22;
    if (!TestTrue(TEXT("Encode new version"), FJsonSaveCodec::Encode(*Character, Initial, Error)))
    {
        return false;
    }
    TestFalse(TEXT("Create cannot replace legacy"),
              FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, nullptr, Error));
    TestFalse(TEXT("Different valid preimage cannot migrate the slot"),
              FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, &Initial, Error));
    TestFalse(TEXT("Never publish GVAS as JSON"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Legacy, &Legacy, Error));
    if (!TestTrue(TEXT("Migrate exact original"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, &Legacy, Error)))
    {
        return false;
    }
    TestTrue(TEXT("JSON exists at the redirected save path"),
             FFileHelper::LoadFileToArray(Actual, *Slot.Json) && Actual == Initial);
    TestTrue(TEXT("Migration keeps original GVAS"),
             UGameplayStatics::LoadDataFromSlot(Actual, Slot.Name, 0) && Actual == Legacy);
    TestFalse(TEXT("No fabricated previous JSON on migration"), IFileManager::Get().FileExists(*Slot.Backup));

    Character->XP = 33;
    if (!TestTrue(TEXT("Encode next revision"), FJsonSaveCodec::Encode(*Character, Winner, Error)) ||
        !TestTrue(TEXT("Commit matching JSON"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Winner, &Initial, Error)))
    {
        return false;
    }
    TestFalse(TEXT("Reject repeated create"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, nullptr, Error));
    TestFalse(TEXT("Reject stale GVAS"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, &Legacy, Error));
    TestFalse(TEXT("Reject stale JSON"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, &Initial, Error));
    // BOM 不影响角色内容，但不能用重新生成的等价 JSON 冒充本次读取的精确原字节。
    TArray<uint8> Equivalent = {0xef, 0xbb, 0xbf};
    Equivalent.Append(Winner);
    TestNotNull(TEXT("BOM document is valid"), FJsonSaveCodec::Decode(Equivalent, Error));
    TestFalse(TEXT("Equivalent JSON is not an exact preimage"),
              FVerifiedLocalSave::WriteJson(Slot.Name, 0, Initial, &Equivalent, Error));
    TestFalse(TEXT("Reject a different save type"),
              FVerifiedLocalSave::SaveGameToSlot(NewObject<UBackpackPersistenceSaveGame>(), Slot.Name, 0));
    TestTrue(TEXT("Read winning bytes"),
             FVerifiedLocalSave::LoadDataFromSlot(Actual, Slot.Name, 0) && Actual == Winner);
    const auto* Loaded = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0));
    if (!TestNotNull(TEXT("Load JSON character"), Loaded))
    {
        return false;
    }
    TestEqual(TEXT("JSON takes precedence over GVAS"), Loaded->XP, 33);
    TestEqual(TEXT("UTF-8 name round trip"), Loaded->PlayerName, Character->PlayerName);
    TestTrue(TEXT("Previous JSON is accessible for inspection"),
             FVerifiedLocalSave::LoadJsonBackup(Slot.Name, 0, Actual, Error) && Actual == Initial);
    TestTrue(TEXT("Simulate abandoned write"), FFileHelper::SaveArrayToFile(Winner, *Slot.Pending));
    TestTrue(TEXT("Keep a neighboring slot"),
             FVerifiedLocalSave::SaveGameToSlot(Other.MakeCharacter(55), Other.Name, 0));
    TestTrue(TEXT("Explicitly delete character"), FVerifiedLocalSave::DeleteGameInSlot(Slot.Name, 0));
    TestFalse(TEXT("No stale UE character"), UGameplayStatics::DoesSaveGameExist(Slot.Name, 0));
    TestFalse(TEXT("No residual JSON"), IFileManager::Get().FileExists(*Slot.Json));
    TestFalse(TEXT("No residual backup"), IFileManager::Get().FileExists(*Slot.Backup));
    TestFalse(TEXT("No abandoned candidate"), IFileManager::Get().FileExists(*Slot.Pending));
    TestFalse(TEXT("Deleted slot remains vacant"), FVerifiedLocalSave::DoesSaveGameExist(Slot.Name, 0));
    TestTrue(TEXT("Neighbor survives"), FVerifiedLocalSave::DoesSaveGameExist(Other.Name, 0));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonDiskNoDowngradeTest, "test_25d.Expedition.Json.Disk.NoSilentDowngrade",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同时保留三个版本，逐一模拟未知格式、主档截断和主档丢失，验证不回退、不覆盖、不重放。
bool FJsonDiskNoDowngradeTest::RunTest(const FString&)
{
    const JsonDiskTests::FSlot Slot;
    auto* Character = Slot.MakeCharacter(1);
    TArray<uint8> Initial;
    TArray<uint8> Current;
    TArray<uint8> Damaged;
    TArray<uint8> Actual;
    FText Error;
    if (!TestTrue(TEXT("Seed legacy history"), UGameplayStatics::SaveGameToSlot(Character, Slot.Name, 0)))
    {
        return false;
    }
    Character->XP = 2;
    if (!TestTrue(TEXT("First JSON"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0)) ||
        !TestTrue(TEXT("Capture first JSON"), FVerifiedLocalSave::LoadDataFromSlot(Initial, Slot.Name, 0)))
    {
        return false;
    }
    Character->XP = 3;
    if (!TestTrue(TEXT("Second JSON"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0)) ||
        !TestTrue(TEXT("Capture current JSON"), FVerifiedLocalSave::LoadDataFromSlot(Current, Slot.Name, 0)) ||
        !TestTrue(TEXT("Change version on disk"), Slot.WriteFutureVersion()) ||
        !TestTrue(TEXT("Capture exact future bytes"), FFileHelper::LoadFileToArray(Damaged, *Slot.Json)))
    {
        return false;
    }
    TestNull(TEXT("Future format does not fall back"), FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0));
    TestFalse(TEXT("Even matching future bytes cannot be replaced"),
              FVerifiedLocalSave::WriteJson(Slot.Name, 0, Current, &Damaged, Error));
    TestFalse(TEXT("Object save also rejects downgrade"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0));
    TestTrue(TEXT("Future bytes preserved"), FFileHelper::LoadFileToArray(Actual, *Slot.Json) && Actual == Damaged);

    Damaged = {'{', '"', 'X'};
    if (!TestTrue(TEXT("Truncate main JSON"), FFileHelper::SaveArrayToFile(Damaged, *Slot.Json)))
    {
        return false;
    }
    TestTrue(TEXT("Damaged slot still occupied"), FVerifiedLocalSave::DoesSaveGameExist(Slot.Name, 0));
    TestNull(TEXT("No automatic backup or legacy recovery"), FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0));
    TestFalse(TEXT("Exact damaged preimage still rejected"),
              FVerifiedLocalSave::WriteJson(Slot.Name, 0, Current, &Damaged, Error));
    TestFalse(TEXT("Convenience save fails closed"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0));
    TestTrue(TEXT("Preserve damaged original"), FFileHelper::LoadFileToArray(Actual, *Slot.Json) && Actual == Damaged);
    TestTrue(TEXT("Preserve last good backup"),
             FVerifiedLocalSave::LoadJsonBackup(Slot.Name, 0, Actual, Error) && Actual == Initial);
    TestTrue(TEXT("Simulate missing primary"), IFileManager::Get().Delete(*Slot.Json, true));
    TestTrue(TEXT("Backup-only JSON lineage is still occupied"), FVerifiedLocalSave::DoesSaveGameExist(Slot.Name, 0));
    TestNull(TEXT("Do not revive older GVAS"), FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0));
    TestFalse(TEXT("Do not recreate over backup"),
              FVerifiedLocalSave::WriteJson(Slot.Name, 0, Current, nullptr, Error));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonDiskBlockedStageTest, "test_25d.Expedition.Json.Disk.BlockedStage",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 在提交前制造暂存路径冲突，验证失败不会轮换备份或写坏主档，解除阻塞后可原地重试。
bool FJsonDiskBlockedStageTest::RunTest(const FString&)
{
    const JsonDiskTests::FSlot Slot;
    auto* Character = Slot.MakeCharacter(7);
    TArray<uint8> First;
    TArray<uint8> Second;
    TArray<uint8> Actual;
    FText Error;
    if (!TestTrue(TEXT("First save"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0)) ||
        !TestTrue(TEXT("Record first save"), FVerifiedLocalSave::LoadDataFromSlot(First, Slot.Name, 0)))
    {
        return false;
    }
    Character->XP = 8;
    if (!TestTrue(TEXT("Second save"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0)) ||
        !TestTrue(TEXT("Record second save"), FVerifiedLocalSave::LoadDataFromSlot(Second, Slot.Name, 0)) ||
        !TestTrue(TEXT("Block .json.pending"), IFileManager::Get().MakeDirectory(*Slot.Pending, false)))
    {
        return false;
    }
    Character->XP = 9;
    TestFalse(TEXT("Staging fails"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0));
    TestTrue(TEXT("Failed write preserves primary"),
             FVerifiedLocalSave::LoadDataFromSlot(Actual, Slot.Name, 0) && Actual == Second);
    TestTrue(TEXT("Failed write preserves backup"),
             FVerifiedLocalSave::LoadJsonBackup(Slot.Name, 0, Actual, Error) && Actual == First);
    TestTrue(TEXT("Unblock staging"), IFileManager::Get().DeleteDirectory(*Slot.Pending, true, false));
    TestTrue(TEXT("Clean retry"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0));
    TestTrue(TEXT("Backup advanced exactly once"),
             FVerifiedLocalSave::LoadJsonBackup(Slot.Name, 0, Actual, Error) && Actual == Second);
    TestFalse(TEXT("No leaked staging file"), IFileManager::Get().FileExists(*Slot.Pending));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonDiskAbandonedStageTest, "test_25d.Expedition.Json.Disk.AbandonedStaging",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 首次写入和后续覆盖都可能中断。读档只能看到提交过的版本，下一次保存必须能安全复用暂存路径。
bool FJsonDiskAbandonedStageTest::RunTest(const FString&)
{
    const JsonDiskTests::FSlot Slot;
    auto* Character = Slot.MakeCharacter(11);
    TArray<uint8> Abandoned;
    TArray<uint8> First;
    TArray<uint8> Second;
    TArray<uint8> Actual;
    FText Error;
    if (!TestTrue(TEXT("Encode unpublished character"), FJsonSaveCodec::Encode(*Character, Abandoned, Error)) ||
        !TestTrue(TEXT("Create isolated save directory"),
                  IFileManager::Get().MakeDirectory(*FPaths::GetPath(Slot.Json), true)) ||
        !TestTrue(TEXT("Interrupt first publish"), FFileHelper::SaveArrayToFile(Abandoned, *Slot.Pending)))
    {
        return false;
    }
    TestFalse(TEXT("Unpublished save does not occupy a slot"), FVerifiedLocalSave::DoesSaveGameExist(Slot.Name, 0));
    TestNull(TEXT("Even a complete candidate cannot be loaded"), FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0));

    Character->XP = 22;
    if (!TestTrue(TEXT("Encode replacement"), FJsonSaveCodec::Encode(*Character, First, Error)) ||
        !TestTrue(TEXT("First commit after interruption"),
                  FVerifiedLocalSave::WriteJson(Slot.Name, 0, First, nullptr, Error)))
    {
        return false;
    }
    TestFalse(TEXT("Unpublished character was not backed up"), IFileManager::Get().FileExists(*Slot.Backup));
    Character->XP = 33;
    if (!TestTrue(TEXT("Encode second commit"), FJsonSaveCodec::Encode(*Character, Second, Error)) ||
        !TestTrue(TEXT("Publish second commit"), FVerifiedLocalSave::WriteJson(Slot.Name, 0, Second, &First, Error)))
    {
        return false;
    }

    // 模拟两条暂存路径上残缺的 JSON。读档和只读核对均不修改它们，也不退回更早的主档。
    Abandoned.SetNum(Abandoned.Num() / 2);
    if (!TestTrue(TEXT("Leave partial main"), FFileHelper::SaveArrayToFile(Abandoned, *Slot.Pending)) ||
        !TestTrue(TEXT("Leave partial backup"), FFileHelper::SaveArrayToFile(Abandoned, *Slot.BackupPending)))
    {
        return false;
    }
    TestTrue(TEXT("Committed primary still visible"),
             FVerifiedLocalSave::LoadDataFromSlot(Actual, Slot.Name, 0) && Actual == Second);
    TestTrue(TEXT("Previous commit still visible"),
             FVerifiedLocalSave::LoadJsonBackup(Slot.Name, 0, Actual, Error) && Actual == First);
    TestTrue(TEXT("Read preserves both partial files"),
             FFileHelper::LoadFileToArray(Actual, *Slot.Pending) && Actual == Abandoned &&
                 FFileHelper::LoadFileToArray(Actual, *Slot.BackupPending) && Actual == Abandoned);
    Character->XP = 44;
    TestTrue(TEXT("Normal update recovers both paths"), FVerifiedLocalSave::SaveGameToSlot(Character, Slot.Name, 0));
    const auto* Saved = Cast<ULoadScreenSaveGame>(FVerifiedLocalSave::LoadGameFromSlot(Slot.Name, 0));
    TestTrue(TEXT("Only the fresh update was committed"), Saved && Saved->XP == 44);
    TestTrue(TEXT("Backup was the previous primary"),
             FVerifiedLocalSave::LoadJsonBackup(Slot.Name, 0, Actual, Error) && Actual == Second);
    TestFalse(TEXT("No abandoned main"), IFileManager::Get().FileExists(*Slot.Pending));
    TestFalse(TEXT("No abandoned backup"), IFileManager::Get().FileExists(*Slot.BackupPending));
    return true;
}

#endif
