// 调用链：Automation → 项目存档对象 → JSON 读写 → 核对真实字段、子文档和错误拒绝，不创建玩家槽。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Abilities/GameplayAbility.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Kismet/GameplayStatics.h"
#include "Roguelike/ExpeditionCheckpointSave.h"
#include "Roguelike/ExpeditionSession.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

namespace JsonSaveTests
{
    // 模拟外部 JSON 编辑器重写字段与缩进，避免依赖运行时排版。
    TArray<uint8> Bytes(const FString& Text)
    {
        const FTCHARToUTF8 Utf8(*Text);
        return TArray<uint8>(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    }

    // 从标准 JSON DOM 生成测试输入，检查读取端是否真正采用字段值。
    USaveGame* Read(const TSharedPtr<FJsonObject>& Root)
    {
        FString Text;
        if (!FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Text)))
        {
            return nullptr;
        }
        return FJsonSaveCodec::Decode(Bytes(Text));
    }
} // namespace JsonSaveTests

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonCharacterValuesTest, "test_25d.Expedition.Json.Codec.CharacterAndWorld",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 覆盖角色、技能、中文词条、GUID 键、64 位账户、地图变换和自定义 Actor 字节。
bool FJsonCharacterValuesTest::RunTest(const FString&)
{
    auto* Profile = NewObject<ULoadScreenSaveGame>();
    Profile->CharacterId = FGuid::NewGuid();
    Profile->SaveSlotStatus = Taken;
    Profile->PlayerName = TEXT("测试・雪原\n\"法师\"");
    Profile->QuestAccount.Marks = 9007199254740993LL;
    Profile->InventoryGeneration = MAX_int64;
    const FGuid Run = FGuid::NewGuid();
    FCharacterInventoryReceipt& Receipt = Profile->InventoryExtractionReceipts.Add(Run);
    Receipt.Outcome = EExpeditionOutcome::Extracted;
    Receipt.BaselineGeneration = MAX_int64 - 1;
    FBackpackSnapshotSlot& Slot = Profile->CampVault.AddDefaulted_GetRef();
    Slot.ItemDefinitionId = FPrimaryAssetId(TEXT("Equipment"), TEXT("JournalQA"));
    Slot.Quantity = 1;
    Slot.RollData.RarityName = NSLOCTEXT("JsonTest", "Rare", "稀有");
    Slot.RollData.Affixes.AddDefaulted_GetRef().DisplayName = FText::AsCultureInvariant(TEXT("风霜"));
    FSavedAbility& Skill = Profile->SavedAbilities.AddDefaulted_GetRef();
    Skill.GameplayAbility = UGameplayAbility::StaticClass();
    Skill.AbilityTag = FGameplayTag::RequestGameplayTag(TEXT("Abilities.Fire.FireBolt"));
    FSavedActor& Actor = Profile->SavedMaps.AddDefaulted_GetRef().SavedActors.AddDefaulted_GetRef();
    Actor.ActorName = TEXT("Checkpoint_23");
    Actor.Transform = FTransform(FRotator(23.45, -17.5, 9.875), FVector(1000876.234567, -501.0, 0.000001));
    Actor.Bytes = {0, 255, 0, 123, 128};

    FText Error;
    TArray<uint8> Encoded;
    if (!FJsonSaveCodec::Encode(*Profile, Encoded, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    FString Text;
    FFileHelper::BufferToString(Text, Encoded.GetData(), Encoded.Num());
    TSharedPtr<FJsonObject> Root;
    if (!TestTrue(TEXT("A normal JSON reader can parse it"),
                  FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root)))
    {
        return false;
    }
    const auto Data = Root->GetObjectField(TEXT("Data"));
    TestEqual(TEXT("No precision loss in the account"),
              Data->GetObjectField(TEXT("QuestAccount"))->GetStringField(TEXT("Marks")),
              FString(TEXT("9007199254740993")));
    TestEqual(TEXT("Escaped text stays readable"), Data->GetStringField(TEXT("PlayerName")), Profile->PlayerName);
    Data->SetNumberField(TEXT("XP"), 513);
    const auto* Copy = Cast<ULoadScreenSaveGame>(JsonSaveTests::Read(Root));
    if (!TestNotNull(TEXT("Read a third-party edit"), Copy))
    {
        return false;
    }
    TestEqual(TEXT("The edit wins"), Copy->XP, 513);
    TestEqual(TEXT("Generation is exact"), Copy->InventoryGeneration, MAX_int64);
    TestEqual(TEXT("Marks are exact"), Copy->QuestAccount.Marks, Profile->QuestAccount.Marks);
    const auto* SavedReceipt = Copy->InventoryExtractionReceipts.Find(Run);
    TestTrue(TEXT("GUID map and enum"), SavedReceipt && SavedReceipt->Outcome == Receipt.Outcome &&
                                            SavedReceipt->BaselineGeneration == Receipt.BaselineGeneration);
    TestTrue(TEXT("Equipment ID and localized roll"),
             Copy->CampVault.Num() == 1 && Copy->CampVault[0].ItemDefinitionId == Slot.ItemDefinitionId &&
                 Copy->CampVault[0].RollData == Slot.RollData);
    TestTrue(TEXT("Skill class and tag"), Copy->SavedAbilities.Num() == 1 &&
                                              Copy->SavedAbilities[0].GameplayAbility == Skill.GameplayAbility &&
                                              Copy->SavedAbilities[0].AbilityTag == Skill.AbilityTag);
    if (!TestTrue(TEXT("World snapshot"), Copy->SavedMaps.Num() == 1 && Copy->SavedMaps[0].SavedActors.Num() == 1))
    {
        return false;
    }
    const auto& Saved = Copy->SavedMaps[0].SavedActors[0];
    TestTrue(TEXT("Custom archive is byte exact"), Saved.Bytes == Actor.Bytes);
    TestTrue(TEXT("Coordinates and orientation"),
             Saved.Transform.Equals(Actor.Transform, 1.e-8) && Saved.ActorName == Actor.ActorName);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonCheckpointValuesTest, "test_25d.Expedition.Json.Codec.NestedCheckpoint",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 外层记录包含安全点，安全点包含个人进度。字节接口只存在于内存，磁盘中两层都应为对象。
bool FJsonCheckpointValuesTest::RunTest(const FString&)
{
    auto* Profile = NewObject<ULoadScreenSaveGame>();
    auto* Point = NewObject<UExpeditionCheckpointSave>();
    auto* Journal = NewObject<UExpeditionJournal>();
    FCheckpointMember& Member = Point->Members.AddDefaulted_GetRef();
    Profile->CharacterId = FGuid::NewGuid();
    Member.Character = Profile->CharacterId;
    Member.Augments.ChoiceSeed = MAX_uint32;
    Member.Augments.RoomReceipts.Add(TEXT("Room_1"));
    Member.Consumptions.Add(FPrimaryAssetId(TEXT("Item"), TEXT("Sample")), 2);
    Member.ActualSlots.Add(FGameplayTag::RequestGameplayTag(TEXT("Abilities.Fire.FireBolt")),
                           FGameplayTag::RequestGameplayTag(TEXT("InputTag.LMB")));
    TArray<uint8> Encoded;
    FText Error;
    if (!FJsonSaveCodec::Encode(*Profile, Member.Progress, Error) ||
        !FJsonSaveCodec::Encode(*Point, Journal->Floor.RuntimeState, Error) ||
        !FJsonSaveCodec::Encode(*Journal, Encoded, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    const auto* Reload = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Encoded, Error));
    const auto* Restored =
        Reload ? Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Reload->Floor.RuntimeState, Error)) : nullptr;
    if (!Restored || Restored->Members.Num() != 1)
    {
        AddError(FString(TEXT("Checkpoint restore failed ")) + Error.ToString());
        return false;
    }
    const FCheckpointMember& Copy = Restored->Members[0];
    const auto* Player = Cast<ULoadScreenSaveGame>(FJsonSaveCodec::Decode(Copy.Progress));
    TestTrue(TEXT("Nested character ID"), Player && Player->CharacterId == Profile->CharacterId);
    TestEqual(TEXT("Seed is unsigned"), Copy.Augments.ChoiceSeed, MAX_uint32);
    TestTrue(TEXT("Room receipts"), Copy.Augments.RoomReceipts.Contains(TEXT("Room_1")));
    TestTrue(TEXT("Typed keys"), Copy.ActualSlots.OrderIndependentCompareEqual(Member.ActualSlots) &&
                                     Copy.Consumptions.OrderIndependentCompareEqual(Member.Consumptions));
    // 历史日志内的两层 GVAS 也须在第一次正常保存后展开，不能留下整份角色档的 Base64。
    Member.Progress.Reset();
    if (!UGameplayStatics::SaveGameToMemory(Profile, Member.Progress) ||
        !UGameplayStatics::SaveGameToMemory(Point, Journal->PreviousSafePoint.RuntimeState) ||
        !FJsonSaveCodec::Encode(*Journal, Encoded, Error))
    {
        AddError(FString(TEXT("Legacy conversion failed ")) + Error.ToString());
        return false;
    }
    const auto* Converted = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Encoded));
    const auto* OldPoint =
        Converted ? Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Converted->PreviousSafePoint.RuntimeState))
                  : nullptr;
    TestTrue(TEXT("Legacy layers both migrated"), OldPoint && OldPoint->Members.Num() == 1 &&
                                                      Converted->PreviousSafePoint.RuntimeState[0] == '{' &&
                                                      OldPoint->Members[0].Progress == Copy.Progress);
    auto* Claim = NewObject<UCharacterLegacyInventoryClaim>();
    Claim->LegacyBytes = Encoded;
    if (!FJsonSaveCodec::Encode(*Claim, Encoded, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    const auto* ReadClaim = Cast<UCharacterLegacyInventoryClaim>(FJsonSaveCodec::Decode(Encoded));
    TestTrue(TEXT("Even valid JSON inside a claim is exact evidence"),
             ReadClaim && ReadClaim->LegacyBytes == Claim->LegacyBytes);
    return true;
}

#if WITH_EDITORONLY_DATA
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonLegacyTextTest, "test_25d.Expedition.Json.Codec.LegacyTextLayouts",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 同一份 UE 5.8 标签归档分别包含与排除编辑器备注。迁移后必须保留中文正文且相邻字段不移位。
bool FJsonLegacyTextTest::RunTest(const FString&)
{
    auto* Journal = NewObject<UExpeditionJournal>();
    auto& Formation = Journal->Floor.Content.Formations.AddDefaulted_GetRef();
    Formation.Id = TEXT("TextTest");
    Formation.Name = NSLOCTEXT("JsonTest", "Formation", "工坊射手");
    Formation.Tactic = FText::ChangeKey(TEXT("JsonTest"), TEXT("Tactic"), Formation.Name, TEXT("测试备注"));
    Formation.BountyCoins = 47;
    Formation.NormalHealthScale = 1.25f;
    TArray<uint8> Original;
    if (!UGameplayStatics::SaveGameToMemory(Journal, Original))
    {
        return false;
    }
    const int64 HeaderSize = UGameplayStatics::StripSaveGameHeader(Original).Tell();
    for (const bool bFilter : {true, false})
    {
        TArray<uint8> Input;
        Input.Append(Original.GetData(), static_cast<int32>(HeaderSize));
        {
            FMemoryWriter Writer(Input, true);
            Writer.Seek(HeaderSize);
            FObjectAndNameAsStringProxyArchive Archive(Writer, false);
            Archive.SetFilterEditorOnly(bFilter);
            Journal->Serialize(Archive);
        }
        FText Error;
        const auto* Loaded = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Input, Error));
        TArray<uint8> Encoded;
        if (!Loaded || !FJsonSaveCodec::Encode(*Loaded, Encoded, Error))
        {
            AddError(Error.ToString());
            return false;
        }
        const auto* Copy = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Encoded, Error));
        if (!TestTrue(TEXT("Recovered formation"), Copy && Copy->Floor.Content.Formations.Num() == 1))
        {
            return false;
        }
        const auto& Result = Copy->Floor.Content.Formations[0];
        TestEqual(TEXT("Text with empty notes"), Result.Name.ToString(), Formation.Name.ToString());
        TestEqual(TEXT("Text with non-empty notes"), Result.Tactic.ToString(), Formation.Tactic.ToString());
        TestEqual(TEXT("Adjacent integer"), Result.BountyCoins, Formation.BountyCoins);
        TestEqual(TEXT("Adjacent float"), Result.NormalHealthScale, Formation.NormalHealthScale);
    }
    return true;
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonLegacyHeaderTest, "test_25d.Expedition.Json.Codec.LegacyHeaderBounds",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 从真实存档截断，保证不把残缺头部交给 UE 的自定义版本分派，也不按损坏长度分配内存。
bool FJsonLegacyHeaderTest::RunTest(const FString&)
{
    TArray<uint8> Original;
    if (!UGameplayStatics::SaveGameToMemory(NewObject<ULoadScreenSaveGame>(), Original))
    {
        return false;
    }
    const int32 Body = UGameplayStatics::StripSaveGameHeader(Original).Tell();
    FMemoryReader Header(Original);
    Header.Seek(4 * sizeof(int32) + 3 * sizeof(uint16) + sizeof(uint32));
    FString Branch;
    Header << Branch;
    const int32 Format = Header.Tell();
    if (!TestTrue(TEXT("Fixture has a version table"), !Header.IsError() && Body > Format + 8))
    {
        return false;
    }
    for (const int32 Limit : {16, Format - 1, Format, Format + 7, Format + 9, Body - 1, Body})
    {
        TestNull(TEXT("Reject truncated header or absent body"),
                 FJsonSaveCodec::Decode(TArray<uint8>(Original.GetData(), Limit)));
    }
    for (const int32 Offset : {4, 26, Format, Format + 4})
    {
        TArray<uint8> Broken = Original;
        const int32 Invalid = MAX_int32;
        FMemory::Memcpy(Broken.GetData() + Offset, &Invalid, sizeof(Invalid));
        TestNull(TEXT("Reject invalid version, branch length, table format or count"), FJsonSaveCodec::Decode(Broken));
    }
    TestNotNull(TEXT("Original still loads"), FJsonSaveCodec::Decode(Original));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonLegacyIsolationTest, "test_25d.Expedition.Json.Codec.LegacySnapshotIsolation",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 历史日志两代独立。模拟当前快照坏、上一代坏及个人进度坏，验证失败状态可以落盘且坏数据不会成为角色。
bool FJsonLegacyIsolationTest::RunTest(const FString&)
{
    auto* Journal = NewObject<UExpeditionJournal>();
    auto* Point = NewObject<UExpeditionCheckpointSave>();
    Point->Floor = 2;
    TArray<uint8> Good;
    if (!UGameplayStatics::SaveGameToMemory(Point, Good))
    {
        return false;
    }
    const TArray<uint8> Bad(Good.GetData(), 16);
    for (const bool bCurrentDamaged : {true, false})
    {
        Journal->Floor.RuntimeState = bCurrentDamaged ? Bad : Good;
        Journal->PreviousSafePoint.RuntimeState = bCurrentDamaged ? Good : Bad;
        Journal->bRestoreFailed = bCurrentDamaged;
        TArray<uint8> Buffer;
        FText Error;
        if (!UGameplayStatics::SaveGameToMemory(Journal, Buffer))
        {
            return false;
        }
        const auto* Loaded = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Buffer));
        if (!Loaded || !FJsonSaveCodec::Encode(*Loaded, Buffer, Error))
        {
            AddError(TEXT("Corrupt snapshot blocked journal migration"));
            return false;
        }
        const auto* Copy = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(Buffer));
        if (!Copy || !FJsonSaveCodec::Encode(*Copy, Buffer, Error))
        {
            AddError(TEXT("Recovery marker blocked the next journal write"));
            return false;
        }
        TestEqual(TEXT("Restore failure state survives"), Copy->bRestoreFailed, bCurrentDamaged);
        const auto& Intact = bCurrentDamaged ? Copy->PreviousSafePoint : Copy->Floor;
        const auto& Damaged = bCurrentDamaged ? Copy->Floor : Copy->PreviousSafePoint;
        const auto* Restored = Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Intact.RuntimeState));
        TestTrue(TEXT("Other generation remains readable"), Restored && Restored->Floor == 2);
        TestFalse(TEXT("Do not turn damage into a missing checkpoint"), Damaged.RuntimeState.IsEmpty());
        TestNull(TEXT("No fabricated state"), FJsonSaveCodec::Decode(Damaged.RuntimeState));
    }
    Point->Members.AddDefaulted_GetRef().Progress = Bad;
    TArray<uint8> Encoded;
    FText Error;
    if (!FJsonSaveCodec::Encode(*Point, Encoded, Error))
    {
        return false;
    }
    const auto* Copy = Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Encoded));
    return TestTrue(TEXT("Damaged member cannot be restored as a default profile"),
                    Copy && Copy->Members.Num() == 1 && !Copy->Members[0].Progress.IsEmpty() &&
                        !FJsonSaveCodec::Decode(Copy->Members[0].Progress));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonPortableFieldsTest, "test_25d.Expedition.Json.Codec.PortableFieldNames",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 首版包体的名称池曾写出 floor 与 ID，同档转到编辑器后也必须能恢复，再次保存统一使用 Floor 与 Id。
bool FJsonPortableFieldsTest::RunTest(const FString&)
{
    auto* Journal = NewObject<UExpeditionJournal>();
    Journal->Floor.Number = 2;
    Journal->Floor.Content.Formations.AddDefaulted_GetRef().Id = TEXT("Crossplay");
    auto* Point = NewObject<UExpeditionCheckpointSave>();
    Point->Floor = 2;
    TArray<uint8> Encoded;
    FText Error;
    if (!FJsonSaveCodec::Encode(*Point, Journal->Floor.RuntimeState, Error) ||
        !FJsonSaveCodec::Encode(*Journal, Encoded, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    FString Text;
    FFileHelper::BufferToString(Text, Encoded.GetData(), Encoded.Num());
    Text.ReplaceInline(TEXT("\"Floor\""), TEXT("\"floor\""), ESearchCase::CaseSensitive);
    Text.ReplaceInline(TEXT("\"Id\""), TEXT("\"ID\""), ESearchCase::CaseSensitive);
    TestTrue(TEXT("Exercise cooked spelling"), Text.Contains(TEXT("\"floor\""), ESearchCase::CaseSensitive) &&
                                                   Text.Contains(TEXT("\"ID\""), ESearchCase::CaseSensitive));
    const auto* Copy = Cast<UExpeditionJournal>(FJsonSaveCodec::Decode(JsonSaveTests::Bytes(Text), Error));
    if (!TestTrue(TEXT("Recognize cooked save field names"),
                  Copy && Copy->Floor.Number == 2 && Copy->Floor.Content.Formations.Num() == 1 &&
                      Copy->Floor.Content.Formations[0].Id == TEXT("Crossplay")))
    {
        return false;
    }
    if (!FJsonSaveCodec::Encode(*Copy, Encoded, Error))
    {
        return false;
    }
    FFileHelper::BufferToString(Text, Encoded.GetData(), Encoded.Num());
    TestTrue(TEXT("Stable field names"), Text.Contains(TEXT("\"Floor\""), ESearchCase::CaseSensitive) &&
                                             Text.Contains(TEXT("\"Id\""), ESearchCase::CaseSensitive));
    TestFalse(TEXT("Nested snapshot spelling also normalized"),
              Text.Contains(TEXT("\"floor\""), ESearchCase::CaseSensitive));
    const auto* Restored = Cast<UExpeditionCheckpointSave>(FJsonSaveCodec::Decode(Copy->Floor.RuntimeState));
    TestTrue(TEXT("Nested floor number survives"), Restored && Restored->Floor == 2);
    // UE 的 DOM 可能在写回前就合并别名，故在原始文本上构造重复字段。
    const int32 Offset = Text.Find(TEXT("\"Floor\""), ESearchCase::CaseSensitive);
    if (Offset == INDEX_NONE)
    {
        return false;
    }
    Text.InsertAt(Offset, TEXT("\"floor\":{},"));
    TestNull(TEXT("Reject two spellings of the same field"), FJsonSaveCodec::Decode(JsonSaveTests::Bytes(Text)));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJsonStrictFieldsTest, "test_25d.Expedition.Json.Codec.RejectMalformedData",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 不允许类型混淆、缺字段、容器重复键和数值溢出悄悄改写已提交角色。
bool FJsonStrictFieldsTest::RunTest(const FString&)
{
    using namespace JsonSaveTests;
    auto* Profile = NewObject<ULoadScreenSaveGame>();
    FText Error;
    TArray<uint8> Encoded;
    if (!FJsonSaveCodec::Encode(*Profile, Encoded, Error))
    {
        AddError(Error.ToString());
        return false;
    }
    FString Text;
    FFileHelper::BufferToString(Text, Encoded.GetData(), Encoded.Num());
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root))
    {
        return false;
    }
    TestNull(TEXT("Duplicate key"), FJsonSaveCodec::Decode(Bytes(TEXT("{\"Version\":1,") + Text.Mid(1))));
    TestNull(TEXT("Trailing document"), FJsonSaveCodec::Decode(Bytes(Text + Text)));
    const auto Data = Root->GetObjectField(TEXT("Data"));
    Data->SetNumberField(TEXT("XP"), 1.5);
    TestNull(TEXT("Fractional XP"), Read(Root));
    Data->SetNumberField(TEXT("XP"), 2147483648.0);
    TestNull(TEXT("Signed overflow"), Read(Root));
    Data->SetNumberField(TEXT("XP"), 0);
    Data->SetStringField(TEXT("InventoryGeneration"), TEXT("9223372036854775808"));
    TestNull(TEXT("Out-of-range generation"), Read(Root));
    Data->SetStringField(TEXT("InventoryGeneration"), TEXT("0"));
    Data->SetStringField(TEXT("SaveSlotStatus"), TEXT("UnknownSlot"));
    TestNull(TEXT("Unknown enum"), Read(Root));
    Data->SetStringField(TEXT("SaveSlotStatus"), TEXT("Taken"));
    Data->SetBoolField(TEXT("FutureReward"), true);
    TestNull(TEXT("Reject unrecognized fields"), Read(Root));
    Data->RemoveField(TEXT("FutureReward"));
    TestNotNull(TEXT("Restored valid data"), Read(Root));
    Data->RemoveField(TEXT("QuestAccount"));
    TestNull(TEXT("Missing account must not become empty"), Read(Root));
    return true;
}

#endif
