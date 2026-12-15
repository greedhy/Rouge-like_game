// 调用链：Automation → 随机三槽与真实营地快照 → 锁冲突或残存文件 → 只读预检 → 解除后重新核对。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Async/Async.h"
#include "Engine/Engine.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "HAL/Event.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Roguelike/ExpeditionCampSnapshot.h"
#include "Roguelike/ExpeditionCampSnapshotInternal.h"
#include "Roguelike/ExpeditionRecordFiles.h"

namespace CampPreflightLockTests
{
    /** 所有路径均以本次随机身份生成。只创建第一槽，另两槽用于模拟未完成的建角操作。 */
    struct FCase
    {
        const FGuid Id = FGuid::NewGuid();
        const FString Base = TEXT("CampSnapshotQA_") + Id.ToString(EGuidFormats::Digits);
        const TArray<FString> Profiles = {Base, Base + TEXT("_1"), Base + TEXT("_2")};
        const FString Snapshot = TEXT("CampSnapshot_") + Id.ToString(EGuidFormats::Digits);
        const FString Ticket = ExpeditionRecordFiles::TicketSlot(Id);
        UMyGameInstance* Game = nullptr;
        FText Error;
        bool bOwnsSlots = false;

        // 只在所有 QA 路径空闲时建档。先验证正常情况，避免错误的夹具让拒绝断言空过。
        bool Start()
        {
            for (const auto& Slot : {Profiles[0], Profiles[1], Profiles[2], Snapshot, Ticket})
            {
                if (FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
                {
                    return false;
                }
            }
            bOwnsSlots = true;
            auto* Save = NewObject<ULoadScreenSaveGame>();
            Save->CharacterId = Id;
            Save->SlotName = Base;
            Save->SaveSlotStatus = Taken;
            Save->Profession = EPlayerProfession::Mage;
            Save->PlayerName = TEXT("预检并发测试");
            Game = NewObject<UMyGameInstance>(GEngine);
            Game->SelectedCharacterId = Id;
            Game->LoadSlotName = Base;
            Game->LoadSlotIndex = 0;
            return FVerifiedLocalSave::SaveGameToSlot(Save, Base, 0) && FExpeditionCampSnapshot::Create(*Game, Error) &&
                   Check();
        }

        // 复用菜单调用的同步多槽检查，不在工作线程读取角色。
        bool Check()
        {
            return ExpeditionCampSnapshot::PreflightSources(*Game, Profiles, Error);
        }

        // 不扫描用户目录，仅清理本用例创建的角色、快照和第三槽备份。
        ~FCase()
        {
            if (bOwnsSlots)
            {
                FVerifiedLocalSave::DeleteGameInSlot(Profiles[2], 0);
                FVerifiedLocalSave::DeleteGameInSlot(Snapshot, 0);
                FVerifiedLocalSave::DeleteGameInSlot(Base, 0);
            }
        }
    };
} // namespace CampPreflightLockTests

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampPreflightBusySlot, "test_25d.Expedition.CampPreflight.BusyVacantSlot",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 即使文件尚不存在，第三槽的写入者也可能正在建角。Windows 互斥量允许同线程重入，必须由另一线程持锁。
bool FCampPreflightBusySlot::RunTest(const FString&)
{
    CampPreflightLockTests::FCase Case;
    if (!TestTrue(TEXT("Clean preflight"), Case.Start()))
    {
        return false;
    }

    FEventRef Locked;
    FEventRef Release;
    auto Worker = Async(EAsyncExecution::Thread,
                        [Slot = Case.Profiles[2], &Locked, &Release]()
                        {
                            FText Error;
                            return FVerifiedLocalSave::WithLockedSources(
                                {Slot},
                                [&Locked, &Release]()
                                {
                                    Locked->Trigger();
                                    return Release->Wait(10000);
                                },
                                Error);
                        });

    // 任一路径都要通知工作线程并等到解锁，避免事件或夹具先于异步访问析构。
    if (TestTrue(TEXT("Third slot acquired"), Locked->Wait(5000)))
    {
        TestFalse(TEXT("Cannot certify an empty slot during creation"), Case.Check());
    }
    Release->Trigger();
    TestTrue(TEXT("Owner released the slot on request"), Worker.Get());
    TestFalse(TEXT("Empty slot remains absent"), FVerifiedLocalSave::DoesSaveGameExist(Case.Profiles[2], 0));
    return TestTrue(TEXT("Preflight after unlock"), Case.Check());
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampPreflightPendingSource, "test_25d.Expedition.CampPreflight.PendingSource",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 既有快照和还没有主档的个人票据都可能残留未提交数据。预检不可替玩家删除暂存。
bool FCampPreflightPendingSource::RunTest(const FString&)
{
    CampPreflightLockTests::FCase Case;
    if (!TestTrue(TEXT("Clean preflight"), Case.Start()))
    {
        return false;
    }

    for (const auto& Slot : {Case.Ticket, Case.Snapshot})
    {
        const FString Path = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Slot + TEXT(".json.pending"));
        const TArray<uint8> Original = {0x7b, 0x22};
        if (!TestTrue(TEXT("Create partial QA staging file"),
                      FFileHelper::SaveArrayToFile(Original, *Path, &IFileManager::Get(), FILEWRITE_NoReplaceExisting)))
        {
            return false;
        }
        TestFalse(TEXT("Unresolved staging file blocks preflight"), Case.Check());
        TArray<uint8> Actual;
        TestTrue(TEXT("Staging bytes remain untouched"),
                 FFileHelper::LoadFileToArray(Actual, *Path) && Actual == Original);
        TestTrue(TEXT("Clear only QA staging file"), IFileManager::Get().Delete(*Path, true, false, true));
        TestTrue(TEXT("Retry after clearing staging"), Case.Check());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCampPreflightBackupOnly, "test_25d.Expedition.CampPreflight.BackupOnlySlot",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 第三槽只剩另一角色的合法上一版时，既不能跳过该槽，也不能把备份自动恢复为主档。
bool FCampPreflightBackupOnly::RunTest(const FString&)
{
    CampPreflightLockTests::FCase Case;
    if (!TestTrue(TEXT("Clean preflight"), Case.Start()))
    {
        return false;
    }

    const FString& Third = Case.Profiles[2];
    const FString Main = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Third + TEXT(".json"));
    auto* Other = NewObject<ULoadScreenSaveGame>();
    Other->CharacterId = FGuid::NewGuid();
    Other->SaveSlotStatus = Taken;
    Other->Profession = EPlayerProfession::Stander;
    Other->SlotName = Third;
    Other->SlotIndex = 2;
    Other->PlayerName = TEXT("第三槽");
    TArray<uint8> Original;
    if (!TestTrue(TEXT("Create unrelated role"), FVerifiedLocalSave::SaveGameToSlot(Other, Third, 0)) ||
        !TestTrue(TEXT("Read original bytes"), FVerifiedLocalSave::LoadDataFromSlot(Original, Third, 0)) ||
        !TestTrue(TEXT("Valid third slot accepted"), Case.Check()))
    {
        return false;
    }
    Other->PlayerName = TEXT("第三槽更新");
    if (!TestTrue(TEXT("Rotate previous version"), FVerifiedLocalSave::SaveGameToSlot(Other, Third, 0)) ||
        !TestTrue(TEXT("Remove only QA primary"), IFileManager::Get().Delete(*Main, true, false, true)))
    {
        return false;
    }
    TestFalse(TEXT("Unresolved backup blocks preflight"), Case.Check());
    TArray<uint8> Remaining;
    TestTrue(TEXT("Backup still has original bytes"),
             FVerifiedLocalSave::LoadJsonBackup(Third, 0, Remaining, Case.Error) && Remaining == Original);
    TestFalse(TEXT("Preflight never recreates primary"), IFileManager::Get().FileExists(*Main));
    TestTrue(TEXT("Clear QA backup"), FVerifiedLocalSave::DeleteGameInSlot(Third, 0));
    return TestTrue(TEXT("Empty third slot accepted again"), Case.Check());
}
#endif
