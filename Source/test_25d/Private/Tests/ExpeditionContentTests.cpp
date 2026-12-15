// 调用链：UE 自动化 → 地区配置、布局、音乐混音、休整账本与营地服务 → 验证正式内容及旧档解释。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AbilitySystem/Data/AttributeInfo.h"
#include "Game/CampWorkshop.h"
#include "Game/ExpeditionCamp.h"
#include "Game/ExpeditionLocalSettings.h"
#include "Game/LoadScreenSaveGame.h"
#include "MyGameplayTags.h"
#include "Roguelike/DungeonGenerationProfile.h"
#include "Roguelike/DungeonLayoutLibrary.h"
#include "Roguelike/DungeonRunProfile.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Roguelike/ExpeditionRuneState.h"
#include "Sound/SoundWave.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionPublishedRoutes, "test_25d.Expedition.Content.PublishedRoutes",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 用两层正式 DA 和固定种子批量检验入口、补给、关底、支路悬赏和编队分布。
bool FExpeditionPublishedRoutes::RunTest(const FString&)
{
    const auto* Guide = GetDefault<UExpeditionGuideSettings>();
    for (const int32 Floor : {1, 2})
    {
        FExpeditionFloorContent Normal;
        FExpeditionFloorContent Veteran;
        if (!TestTrue(TEXT("Published route exists"), Guide->CaptureFloorContent(Floor, Normal)) ||
            !TestTrue(TEXT("Veteran route exists"), Guide->CaptureFloorContent(Floor, Veteran, true)))
        {
            return false;
        }
        const auto* Encounter = Normal.EncounterProfile.LoadSynchronous();
        const auto* Profile = Normal.GenerationProfile.LoadSynchronous();
        if (!TestNotNull(TEXT("Encounter profile loads"), Encounter) ||
            !TestNotNull(TEXT("Generation profile loads"), Profile))
        {
            return false;
        }

        FString Error;
        const bool bNormalValid = Normal.ValidateFormations(*Encounter, Error);
        TestTrue(FString::Printf(TEXT("Normal roster validates (%s)"), *Error), bNormalValid);
        Error.Reset();
        const bool bVeteranValid = Veteran.ValidateFormations(*Encounter, Error);
        TestTrue(FString::Printf(TEXT("Veteran roster validates (%s)"), *Error), bVeteranValid);
        FString NormalDigest;
        FString VeteranDigest;
        Normal.AppendEncounterDigest(NormalDigest);
        Veteran.AppendEncounterDigest(VeteranDigest);
        TestNotEqual(TEXT("Different difficulty changes the encounter digest"), NormalDigest, VeteranDigest);

        auto* Local = DuplicateObject(Profile, GetTransientPackage());
        auto& Settings = Local->FloorSettings;
        Settings.MainRoomsMin = Normal.MainRooms;
        Settings.MainRoomsMax = Normal.MainRooms;
        Settings.SideRoomsMin = Normal.SideRooms;
        Settings.SideRoomsMax = Normal.SideRooms;
        Settings.BranchesMin = Normal.Branches;
        Settings.BranchesMax = Normal.Branches;
        TArray<int32> Seeds = {17491, 28902};
        for (int32 Seed = 0; Seed < 128; ++Seed)
        {
            Seeds.Add(Seed);
        }
        for (const int32 Seed : Seeds)
        {
            FDungeonLayout Layout;
            Error.Reset();
            const bool bBuilt = UDungeonLayoutLibrary::BuildFloor(Local, Seed, Layout, Error);
            if (!TestTrue(FString::Printf(TEXT("Floor %d seed %d builds (%s)"), Floor, Seed, *Error), bBuilt))
            {
                continue;
            }
            TestEqual(TEXT("Room count follows published route"), Layout.Rooms.Num(), Normal.MainRooms + Normal.SideRooms);
            if (!TestTrue(TEXT("The published layout passes connection and door validation"),
                          UDungeonLayoutLibrary::ValidateFloor(Local, Layout, Error)))
            {
                AddError(FString::Printf(TEXT("Floor %d seed %d: %s"), Floor, Seed, *Error));
                continue;
            }
            // 按实际主路连接找关底。悬赏支路不参与入口到补给点与关底的连通性。
            bool bContinuous = true;
            TSet<FName> MainFormations;
            for (int32 Room = 1; Room < Layout.MainPathLength; ++Room)
            {
                bContinuous &= Layout.Connections.ContainsByPredicate([Room](const FDungeonRoomConnection& Door)
                {
                    return (Door.From == Room - 1 && Door.To == Room) || (Door.To == Room - 1 && Door.From == Room);
                });
                if (const auto* Formation = Normal.FindFormation(Layout, Room))
                {
                    MainFormations.Add(Formation->Id);
                }
            }
            const int32 BossIndex = Layout.MainPathLength - 1;
            const bool bMainExit = Layout.Rooms[0].Role == EDungeonRoomRole::Entrance &&
                                   Layout.Rooms[BossIndex - 1].Role == EDungeonRoomRole::Rest &&
                                   Layout.Rooms[BossIndex].Role == EDungeonRoomRole::Boss;
            TestTrue(TEXT("The entrance reaches its rest extraction and guardian via the main path"),
                     bContinuous && bMainExit);
            TestEqual(TEXT("All three main formations appear before the guardian"), MainFormations.Num(), 3);
            const int32 BountyRoom = Normal.FindBountyRoom(Layout);
            if (!TestTrue(TEXT("Bounty is on a valid optional branch"),
                          Layout.Rooms.IsValidIndex(BountyRoom) && BountyRoom >= Layout.MainPathLength))
            {
                continue;
            }
            TestEqual(TEXT("Veteran bounty uses the same branch"), Veteran.FindBountyRoom(Layout), BountyRoom);
            const auto* RegularBounty = Normal.FindFormation(Layout, BountyRoom);
            const auto* VeteranBounty = Veteran.FindFormation(Layout, BountyRoom);
            if (TestNotNull(TEXT("Regular bounty resolves"), RegularBounty) &&
                TestNotNull(TEXT("Veteran bounty resolves"), VeteranBounty))
            {
                TestEqual(TEXT("Normal bounty retains authored coins"), RegularBounty->BountyCoins, Floor == 1 ? 20 : 35);
                TestEqual(TEXT("Veteran doubles the personal bonus"), VeteranBounty->BountyCoins, RegularBounty->BountyCoins * 2);
                TestTrue(TEXT("Veteran increases the guard health multiplier"),
                         FMath::IsNearlyEqual(VeteranBounty->NormalHealthScale, RegularBounty->NormalHealthScale * 1.25f));
            }
        }
        AddInfo(FString::Printf(TEXT("Floor %d checked on %d published layout seeds"), Floor, Seeds.Num()));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionMusicAssets, "test_25d.Expedition.Content.MusicAssets",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 编辑器直接读正式软引用，核对同组声部的采样率、循环长度与静音续播策略。
bool FExpeditionMusicAssets::RunTest(const FString&)
{
    using EStage = EExpeditionMusicStage;
    const auto* Music = GetDefault<UExpeditionMusicSettings>();
    TSet<FSoftObjectPath> Scores;
    const auto CheckWave = [this, Music, &Scores](EStage Stage, int32 Floor)
    {
        auto Track = Music->FindTrack(Stage, Floor);
        Scores.Add(Track.ToSoftObjectPath());
        const FString Path = Track.ToString();
        const auto* Wave = Cast<USoundWave>(Track.LoadSynchronous());
        if (!TestNotNull(Path + TEXT(" resolves to a SoundWave"), Wave))
        {
            return;
        }
        TestTrue(Path + TEXT(" loops"), Wave->Duration > 0.f && Wave->IsLooping());
        TestTrue(Path + TEXT(" keeps time when silent"), Wave->IsPlayWhenSilent());
#if WITH_EDITORONLY_DATA
        TestEqual(Path + TEXT(" imported sample rate"), Wave->GetImportedSampleRate(), 48000u);
#endif
        if (Stage == EStage::Exploration || Stage == EStage::Encounter)
        {
            TestEqual(Path + TEXT(" aligned 48 bars"), Wave->Duration, 96.f);
        }
        else if (Stage == EStage::Critical)
        {
            TestEqual(Path + TEXT(" pressure repeats every 16 bars"), Wave->Duration, 32.f);
        }
        else if (Stage == EStage::Guardian)
        {
            TestTrue(Path + TEXT(" loops on a downbeat"), FMath::IsNearlyZero(FMath::Fmod(Wave->Duration, 2.f)));
        }
    };
    for (const auto Stage : {EStage::Camp, EStage::Settlement, EStage::Critical})
    {
        CheckWave(Stage, 0);
    }
    for (const int32 Floor : {1, 2})
    {
        for (const auto Stage : {EStage::Exploration, EStage::Encounter, EStage::Guardian})
        {
            CheckWave(Stage, Floor);
        }
    }
    TestEqual(TEXT("Six area scores plus camp, settlement and pressure"), Scores.Num(), 9);
    TestTrue(TEXT("Silence stays silent on a configured floor"), Music->FindTrack(EStage::Silence, 1).IsNull());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionMusicMixTest, "test_25d.Expedition.Content.MusicMix",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 不依赖音频设备，驱动运行时使用的同一份状态。切换战斗、低血量、守关和离局分别验证。
bool FExpeditionMusicMixTest::RunTest(const FString&)
{
    using EStage = EExpeditionMusicStage;
    FExpeditionMusicMix Mix;
    Mix.Update(EStage::Exploration, 1, .30f);
    const auto Exploring = Mix;
    TestTrue(TEXT("Start both full mixes with pressure"),
             Mix.Layers() == TArray<EStage>{EStage::Exploration, EStage::Encounter, EStage::Critical});
    TestEqual(TEXT("Exploration begins at full gain"), Mix.Gain(EStage::Exploration, true), 1.f);
    TestEqual(TEXT("Combat waits silently"), Mix.Gain(EStage::Encounter, true), 0.f);
    TestEqual(TEXT("No pressure at 30% on entry"), Mix.Gain(EStage::Critical, true), 0.f);

    Mix.Update(EStage::Encounter, 1, .25f);
    TestTrue(TEXT("Combat keeps the playhead"), Mix.SharesPlayback(Exploring));
    TestEqual(TEXT("Exploration fades away"), Mix.Gain(EStage::Exploration, true), 0.f);
    TestEqual(TEXT("Combat ducks at 25%"), Mix.Gain(EStage::Encounter, true), .5f);
    TestEqual(TEXT("Pressure comes in at 25%"), Mix.Gain(EStage::Critical, true), .9f);
    TestEqual(TEXT("A missing pressure stem never ducks music"), Mix.Gain(EStage::Encounter, false), 1.f);
    Mix.Update(EStage::Exploration, 1, .30f);
    TestTrue(TEXT("Leaving combat keeps time and pressure"), Mix.SharesPlayback(Exploring) && Mix.bCritical);
    Mix.Update(EStage::Guardian, 1, .30f);
    TestFalse(TEXT("The guardian starts a new timeline"), Mix.SharesPlayback(Exploring));
    TestTrue(TEXT("Guardian carries only its own score and pressure"),
             Mix.Layers() == TArray<EStage>{EStage::Guardian, EStage::Critical});
    TestEqual(TEXT("Guardian keeps pressure below 35%"), Mix.Gain(EStage::Guardian, true), .5f);
    Mix.Update(EStage::Guardian, 1, .35f);
    TestEqual(TEXT("Recovery restores the guardian score"), Mix.Gain(EStage::Guardian, true), 1.f);
    TestEqual(TEXT("Recovery mutes pressure"), Mix.Gain(EStage::Critical, true), 0.f);
    Mix.Update(EStage::Guardian, 1, .1f);
    Mix.Update(EStage::Guardian, 1, 0.f);
    TestFalse(TEXT("Downed players release pressure"), Mix.bCritical);

    Mix.Update(EStage::Exploration, 1, .1f);
    Mix.Update(EStage::Exploration, 2, .3f);
    TestFalse(TEXT("Changing floor resets playback and hysteresis"), Mix.SharesPlayback(Exploring) || Mix.bCritical);
    for (const auto Stage : {EStage::Settlement, EStage::Camp})
    {
        Mix.Update(EStage::Encounter, 2, .1f);
        Mix.Update(Stage, 2, .1f);
        TestTrue(TEXT("Outside a run only the main track plays"),
                 !Mix.bCritical && Mix.Layers() == TArray<EStage>{Stage});
    }
    Mix.Update(EStage::Silence, 0, .1f);
    TestTrue(TEXT("No music while loading"), Mix.Layers().IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionAttributeLabels, "test_25d.Expedition.Content.AttributeLabels",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 使用属性界面的真实数据查询，检查启动时报告的两个代表性标签仍能取得显示数据。
bool FExpeditionAttributeLabels::RunTest(const FString&)
{
    const auto* Info = LoadObject<UAttributeInfo>(nullptr, TEXT("/Game/BluePrints/AbilitySystem/Data/DA_AttributeInfo.DA_AttributeInfo"));
    if (!TestNotNull(TEXT("The attribute menu data loads"), Info))
    {
        return false;
    }
    const auto& Tags = FMyGameplayTags::Get();
    for (const FGameplayTag Tag : {Tags.Attributes_Primary_Intelligence, Tags.Attributes_Secondary_MaxMana})
    {
        const FMyAttributeInfo Row = Info->FindAttributeInfoForTag(Tag);
        TestTrue(FString::Printf(TEXT("Attribute menu resolves a labelled row for %s"), *Tag.ToString()),
                 Tag.IsValid() && Row.AttributeTag == Tag && !Row.AttributeName.IsEmpty());
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionOrbAccounting, "test_25d.Expedition.Runes.ProtectedBalance",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 记录实际付款来源。读档应拒绝重复领奖，也应拒绝无付款依据的武器兑换。
bool FExpeditionOrbAccounting::RunTest(const FString&)
{
    FExpeditionRuneState State;
    State.BroughtOrbs = 2;
    State.SpendOne();
    State.bChainInstalled = true;
    TestEqual(TEXT("First purchase consumed a brought orb"), State.ProtectedOrbs(), 1);
    State.ClaimedEliteRooms.Add(TEXT("2.A12"));
    State.SpendOne();
    State.BoltElement = EExpeditionBoltElement::Ice;
    TestEqual(TEXT("The earned orb paid for conversion first"), State.ProtectedOrbs(), 1);
    TestEqual(TEXT("One orb remains after two paid upgrades"), State.AvailableOrbs(), 1);
    TestTrue(TEXT("Valid paid chain and element can resume"), State.IsValidForSave());

    FExpeditionRuneState Duplicate = State;
    Duplicate.ClaimedEliteRooms.Add(TEXT("2.A12"));
    TestFalse(TEXT("A floor and room receipt can only be counted once"), Duplicate.IsValidForSave());
    State.bHammerClaimed = true;
    TestFalse(TEXT("Unpaid weapon receipt cannot be restored"), State.IsValidForSave());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FExpeditionCampBuildRead, "test_25d.Expedition.Camp.ProfessionTracking",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 读取导师收藏时，角色必须拥有岗位和可用职业，老字段只在缺少新值时生效。
bool FExpeditionCampBuildRead::RunTest(const FString&)
{
    auto* Record = NewObject<UExpeditionCampSave>();
    Record->bTrackFireBoltChain = true;
    TestTrue(TEXT("Tracking requires the rescued tutor"), CampWorkshop::ReadTrackedBuild(Record, EPlayerProfession::Mage).IsNone());
    Record->RescueOrigins.Add(TEXT("RuneTutor"), FGuid::NewGuid());
    TestEqual(TEXT("Legacy Mage favourite maps to chain"),
              CampWorkshop::ReadTrackedBuild(Record, EPlayerProfession::Mage), FName(TEXT("FireBoltChain")));
    TestTrue(TEXT("Stander never receives a Mage route"), CampWorkshop::ReadTrackedBuild(Record, EPlayerProfession::Stander).IsNone());
    Record->TrackedBuild = TEXT("IceBolt");
    TestEqual(TEXT("Current Mage selection takes precedence"),
              CampWorkshop::ReadTrackedBuild(Record, EPlayerProfession::Mage), FName(TEXT("IceBolt")));
    Record->TrackedBuild = TEXT("Hammer");
    TestEqual(TEXT("Stander reads its saved weapon track"),
              CampWorkshop::ReadTrackedBuild(Record, EPlayerProfession::Stander), FName(TEXT("Hammer")));
    return true;
}
#endif
