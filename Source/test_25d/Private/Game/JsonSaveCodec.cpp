// 调用链：各存档服务 → Encode/Decode → 递归映射 UPROPERTY 与 UTF-8 JSON → 本地存档层或内嵌安全点。
// 外层版本只描述编码约定。角色身份、房主权威、奖励幂等与领域版本仍由各自服务决定。
#include "Game/JsonSaveCodec.h"

#include "Dom/JsonObject.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/LegacySaveReader.h"
#include "Misc/Base64.h"
#include "Misc/PackageName.h"
#include "Misc/ScopeExit.h"
#include "Roguelike/ExpeditionCheckpointSave.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"
#include "Roguelike/ExpeditionSession.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/EnumProperty.h"
#include "UObject/UnrealType.h"

namespace ExpeditionJson
{
    using FValue = TSharedPtr<FJsonValue>;
    using FObject = TSharedPtr<FJsonObject>;
    constexpr int32 Version = 1;
    constexpr int32 MaxDepth = 64;
    constexpr int32 MaxEntries = 1000000;
    constexpr TCHAR Format[] = TEXT("test_25d.SaveGame");

    // 只允许登记过的值快照和项目实际使用的角色蓝图。存档中的类名不作为任意 UObject 的构造入口。
    UClass* ResolveClass(const FString& Path)
    {
        UClass* Types[] = {ULoadScreenSaveGame::StaticClass(),         UExpeditionCampSave::StaticClass(),
                           UExpeditionJournal::StaticClass(),          UExpeditionMemberTicket::StaticClass(),
                           UExpeditionCheckpointSave::StaticClass(),   UCharacterLegacyInventoryClaim::StaticClass(),
                           UBackpackPersistenceSaveGame::StaticClass(), UExpeditionCampSnapshotSave::StaticClass()};
        for (UClass* Type : Types)
        {
            if (Type->GetPathName() == Path)
            {
                return Type;
            }
        }
        if (Path == TEXT("/Game/BluePrints/Game/BP_LoadScreenSaveGame.BP_LoadScreenSaveGame_C"))
        {
            return LoadClass<ULoadScreenSaveGame>(nullptr, *Path);
        }
        return nullptr;
    }

    // UE 的 JSON 词法器处理转义和数值。构造树时拒绝重复键、超深嵌套和不受支持的 null，避免后值覆盖前值。
    FValue ReadNode(TJsonReader<>& Reader, EJsonNotation Token, int32 Depth, int32& Remaining)
    {
        if (Depth > MaxDepth || --Remaining < 0)
        {
            return nullptr;
        }
        switch (Token)
        {
        case EJsonNotation::String:
            return MakeShared<FJsonValueString>(Reader.GetValueAsString());
        case EJsonNotation::Number:
            if (FMath::IsFinite(Reader.GetValueAsNumber()))
            {
                return MakeShared<FJsonValueNumber>(Reader.GetValueAsNumber());
            }
            return nullptr;
        case EJsonNotation::Boolean:
            return MakeShared<FJsonValueBoolean>(Reader.GetValueAsBoolean());
        case EJsonNotation::ObjectStart:
        case EJsonNotation::ArrayStart:
        {
            const bool bMap = Token == EJsonNotation::ObjectStart;
            const EJsonNotation End = bMap ? EJsonNotation::ObjectEnd : EJsonNotation::ArrayEnd;
            FObject Object;
            if (bMap)
            {
                Object = MakeShared<FJsonObject>();
            }
            TArray<FValue> Items;
            while (Reader.ReadNext(Token))
            {
                if (Token == End)
                {
                    if (bMap)
                    {
                        return MakeShared<FJsonValueObject>(Object);
                    }
                    return MakeShared<FJsonValueArray>(MoveTemp(Items));
                }
                const FString Key = Reader.GetIdentifier();
                FValue Child = ReadNode(Reader, Token, Depth + 1, Remaining);
                if (!Child || (bMap && Object->HasField(Key)))
                {
                    return nullptr;
                }
                if (bMap)
                {
                    Object->SetField(Key, MoveTemp(Child));
                }
                else
                {
                    Items.Add(MoveTemp(Child));
                }
            }
            return nullptr;
        }
        default:
            return nullptr;
        }
    }

    // 接受带或不带 UTF-8 BOM 的编辑器输出。往返核对使无效字节不能悄悄变成替代字符。
    FObject Parse(const TArray<uint8>& Bytes)
    {
        const int32 Offset = Bytes.Num() >= 3 && Bytes[0] == 0xef && Bytes[1] == 0xbb && Bytes[2] == 0xbf ? 3 : 0;
        if (Bytes.Num() <= Offset || Bytes.Num() > FJsonSaveCodec::MaxBytes || Bytes.Contains(0))
        {
            return nullptr;
        }
        const FUTF8ToTCHAR Text(reinterpret_cast<const ANSICHAR*>(Bytes.GetData() + Offset), Bytes.Num() - Offset);
        const FTCHARToUTF8 Check(Text.Get(), Text.Length());
        if (Check.Length() != Bytes.Num() - Offset ||
            FMemory::Memcmp(Check.Get(), Bytes.GetData() + Offset, Check.Length()))
        {
            return nullptr;
        }
        const auto Reader = TJsonReaderFactory<>::Create(FString(Text.Length(), Text.Get()));
        EJsonNotation Token;
        int32 Remaining = MaxEntries;
        if (!Reader->ReadNext(Token) || Token != EJsonNotation::ObjectStart)
        {
            return nullptr;
        }
        const FValue Root = ReadNode(*Reader, Token, 0, Remaining);
        if (!Root || Reader->ReadNext(Token) || !Reader->GetErrorMessage().IsEmpty())
        {
            return nullptr;
        }
        return Root->AsObject();
    }

    // 输出无 BOM、无尾零的 UTF-8 正文，同一方法还原内嵌存档的字节接口。
    bool Render(const FObject& Root, TArray<uint8>& Bytes)
    {
        FString Text;
        if (!Root || !FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Text)))
        {
            return false;
        }
        const FTCHARToUTF8 Utf8(*Text);
        if (Utf8.Length() <= 0 || Utf8.Length() > FJsonSaveCodec::MaxBytes)
        {
            return false;
        }
        Bytes.Reset(Utf8.Length());
        Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
        return true;
    }

    // 严格检查字段类型。字符串形式的 "1" 不可用作版本号，避免隐式转换。
    FValue Field(const FObject& Object, const TCHAR* Key, EJson Type)
    {
        const FValue Found = Object ? Object->TryGetField(Key) : nullptr;
        return Found && Found->Type == Type ? Found : nullptr;
    }

    // 解析外层编码版本，内嵌检查点仍可保留自己的 Format 和 Version。
    UClass* Header(const FObject& Object)
    {
        const FValue Magic = Field(Object, TEXT("Format"), EJson::String);
        const FValue Schema = Field(Object, TEXT("Version"), EJson::Number);
        const FValue Class = Field(Object, TEXT("Class"), EJson::String);
        if (!Magic || Magic->AsString() != Format || !Schema || Schema->AsNumber() != Version || !Class ||
            !Field(Object, TEXT("Data"), EJson::Object) || Object->Values.Num() != 4)
        {
            return nullptr;
        }
        return ResolveClass(Class->AsString());
    }

    // 沿用 UE SaveGame 的非临时字段范围。旧角色姓名、技能和大量安全点字段并未加 SaveGame 标记。
    bool Persistent(const FProperty& Prop)
    {
        return !Prop.HasAnyPropertyFlags(CPF_Transient | CPF_SkipSerialization | CPF_Deprecated);
    }

    // 仅两种领域快照是嵌套文档。旧背包认领凭证和 Actor 的自定义归档必须原字节保留。
    UClass* EmbeddedType(const FProperty& Prop)
    {
        if (Prop.GetFName() == GET_MEMBER_NAME_CHECKED(FExpeditionFloorCheckpoint, RuntimeState))
        {
            return UExpeditionCheckpointSave::StaticClass();
        }
        if (Prop.GetFName() == GET_MEMBER_NAME_CHECKED(FCheckpointMember, Progress))
        {
            return ULoadScreenSaveGame::StaticClass();
        }
        return nullptr;
    }

    // 普通枚举与旧 TEnumAsByte 统一按名字持久化。
    const UEnum* EnumType(const FProperty& Prop, const FNumericProperty*& Numeric)
    {
        if (const auto* Enum = CastField<FEnumProperty>(&Prop))
        {
            Numeric = Enum->GetUnderlyingProperty();
            return Enum->GetEnum();
        }
        Numeric = CastField<FNumericProperty>(&Prop);
        return Numeric ? Numeric->GetIntPropertyEnum() : nullptr;
    }

    FValue WriteValue(const FProperty& Prop, const void* Ptr, FText& Error);
    bool ReadValue(const FProperty& Prop, void* Ptr, const FValue& Value, FText& Error);

    // 首个失败字段的路径只用于诊断，不把角色名、凭证或存档正文写到日志里。
    void FieldFailure(const FProperty& Prop, FText& Error)
    {
        if (Error.IsEmpty())
        {
            Error = FText::Format(NSLOCTEXT("JsonSave", "InvalidField", "存档字段无法转换：{0}"),
                                  FText::FromString(Prop.GetPathName()));
        }
    }

    // 非编辑器构建会复用名称池中先出现的大小写（例如 floor 和 ID）。磁盘字段沿用首版编辑器拼写。
    // 只作用于结构成员，绝不修改物品键、地图 ID 或玩家输入的内容。
    FString FieldName(const FProperty& Prop)
    {
        if (Prop.GetFName() == TEXT("Floor"))
        {
            return TEXT("Floor");
        }
        if (Prop.GetFName() == TEXT("Id"))
        {
            return TEXT("Id");
        }
        return Prop.GetName();
    }

    // 保留已发布包体的字段拼写兼容性。缺失、重复键与未知字段仍分别由结构和词法读取器拒绝。
    FValue ReadField(const FObject& Object, const FProperty& Prop)
    {
        const FString Key = FieldName(Prop);
        if (const FValue Exact = Object->TryGetField(Key))
        {
            return Exact;
        }
        if (Key == TEXT("Floor"))
        {
            return Object->TryGetField(TEXT("floor"));
        }
        if (Key == TEXT("Id"))
        {
            return Object->TryGetField(TEXT("ID"));
        }
        return nullptr;
    }

    // 反射遍历也包含父类。拒绝未支持的定长数组和没有可序列化成员的自定义结构。
    template <typename ContainerType>
    FObject WriteFields(const UStruct& Type, const ContainerType* Container, FText& Error)
    {
        FObject Result = MakeShared<FJsonObject>();
        for (TFieldIterator<FProperty> It(&Type); It; ++It)
        {
            const FProperty& Prop = **It;
            if (!Persistent(Prop))
            {
                continue;
            }
            FValue Item =
                Prop.ArrayDim == 1 ? WriteValue(Prop, Prop.ContainerPtrToValuePtr<void>(Container), Error) : nullptr;
            const FString Key = FieldName(Prop);
            if (!Item || Result->HasField(Key))
            {
                FieldFailure(Prop, Error);
                return nullptr;
            }
            Result->SetField(Key, MoveTemp(Item));
        }
        return Result->Values.IsEmpty() ? nullptr : Result;
    }

    // 从临时对象读取完整文档。缺字段或多字段都失败，禁止旧程序重存时吞掉新版本内容。
    template <typename ContainerType>
    bool ReadFields(const UStruct& Type, ContainerType* Container, const FObject& Object, FText& Error)
    {
        int32 Count = 0;
        for (TFieldIterator<FProperty> It(&Type); It; ++It)
        {
            const FProperty& Prop = **It;
            if (!Persistent(Prop))
            {
                continue;
            }
            const FValue Item = ReadField(Object, Prop);
            if (!Item || Prop.ArrayDim != 1 ||
                !ReadValue(Prop, Prop.ContainerPtrToValuePtr<void>(Container), Item, Error))
            {
                FieldFailure(Prop, Error);
                return false;
            }
            ++Count;
        }
        return Count > 0 && Count == Object->Values.Num();
    }

    // 历史角色、安全点和日志的文件头均由 UE SaveGame 写入。只在识别头部后才交给旧格式读取器。
    bool IsLegacy(const TArray<uint8>& Bytes)
    {
        return Bytes.Num() >= 16 && Bytes.Num() <= FJsonSaveCodec::MaxBytes &&
               FMemory::Memcmp(Bytes.GetData(), "GVAS", 4) == 0;
    }

    // 损坏的旧子档保留为明确不可加载的占位对象，绝不能用默认角色或空安全点代替。
    // 该对象没有存档头，独立 Decode 必定失败，但允许外层日志记录失败、回退或放弃。原 .sav 仍保留。
    bool IsDamagedSnapshot(const FObject& Document)
    {
        const FValue Damaged = Field(Document, TEXT("InvalidLegacySnapshot"), EJson::Boolean);
        return Damaged && Damaged->AsBool() && Document->Values.Num() == 1;
    }

    // 快照经字节接口转交时不重新构造全部成员。仅统一已知的楼层字段，不能误改玩家字典里的 floor。
    bool CheckSnapshot(const FObject& Document, UClass* Expected)
    {
        if (!Expected || !Document)
        {
            return false;
        }
        if (IsDamagedSnapshot(Document))
        {
            return true;
        }
        UClass* Actual = Header(Document);
        if (!Actual || !Actual->IsChildOf(Expected))
        {
            return false;
        }
        if (Expected == UExpeditionCheckpointSave::StaticClass())
        {
            const FObject Data = Document->GetObjectField(TEXT("Data"));
            // UE 的字段查找可能忽略大小写，不能用两次 HasField 推断两个键同时存在。
            // ReadNode 已拒绝重复键。只在确实使用小写时更名，正常快照保持字段顺序。
            FValue OldFloor;
            for (const auto& Pair : Data->Values)
            {
                if (FStringView(*Pair.Key).Equals(TEXT("floor"), ESearchCase::CaseSensitive))
                {
                    OldFloor = Pair.Value;
                    break;
                }
            }
            if (OldFloor)
            {
                Data->RemoveField(TEXT("floor"));
                Data->SetField(TEXT("Floor"), OldFloor);
            }
        }
        return true;
    }

    // 安全点和个人进度在存档中都是子文档。首次保存旧日志时一并展开旧快照，原 .sav 仍留在磁盘。
    FValue WriteBytes(const FProperty& Prop, const TArray<uint8>& Bytes, FText& Error)
    {
        UClass* Expected = EmbeddedType(Prop);
        if (Expected && IsLegacy(Bytes))
        {
            const USaveGame* Legacy = FJsonSaveCodec::Decode(Bytes);
            if (!Legacy)
            {
                const FObject Damaged = MakeShared<FJsonObject>();
                Damaged->SetBoolField(TEXT("InvalidLegacySnapshot"), true);
                return MakeShared<FJsonValueObject>(Damaged);
            }
            TArray<uint8> Upgraded;
            if (!Legacy->IsA(Expected) || !FJsonSaveCodec::Encode(*Legacy, Upgraded, Error))
            {
                return nullptr;
            }
            return WriteBytes(Prop, Upgraded, Error);
        }
        if (Expected && !Bytes.IsEmpty() && Bytes[0] == '{')
        {
            const FObject Document = Parse(Bytes);
            if (CheckSnapshot(Document, Expected))
            {
                return MakeShared<FJsonValueObject>(Document);
            }
            return nullptr;
        }
        return MakeShared<FJsonValueString>(FBase64::Encode(Bytes));
    }

    // 结构化读写不调用 UObject 的任意序列化函数。物品、标签、引用和大整数使用可逆的稳定字符串。
    FValue WriteValue(const FProperty& Prop, const void* Ptr, FText& Error)
    {
        if (const auto* Bool = CastField<FBoolProperty>(&Prop))
        {
            return MakeShared<FJsonValueBoolean>(Bool->GetPropertyValue(Ptr));
        }
        const FNumericProperty* Numeric = nullptr;
        if (const UEnum* Enum = EnumType(Prop, Numeric))
        {
            const FString Name = Enum->GetNameStringByValue(Numeric->GetSignedIntPropertyValue(Ptr));
            if (Name.IsEmpty() || Name.EndsWith(TEXT("_MAX")))
            {
                return nullptr;
            }
            return MakeShared<FJsonValueString>(Name);
        }
        if (Numeric)
        {
            if (Numeric->IsInteger())
            {
                if (Numeric->GetSize() == 8)
                {
                    return MakeShared<FJsonValueString>(Numeric->GetNumericPropertyValueToString(Ptr));
                }
                return MakeShared<FJsonValueNumber>(static_cast<double>(Numeric->GetSignedIntPropertyValue(Ptr)));
            }
            const double Number = Numeric->GetFloatingPointPropertyValue(Ptr);
            if (!FMath::IsFinite(Number))
            {
                return nullptr;
            }
            return MakeShared<FJsonValueNumber>(Number);
        }
        if (const auto* String = CastField<FStrProperty>(&Prop))
        {
            return MakeShared<FJsonValueString>(String->GetPropertyValue(Ptr));
        }
        if (const auto* Name = CastField<FNameProperty>(&Prop))
        {
            return MakeShared<FJsonValueString>(Name->GetPropertyValue(Ptr).ToString());
        }
        if (const auto* Text = CastField<FTextProperty>(&Prop))
        {
            FString Buffer;
            FTextStringHelper::WriteToBuffer(Buffer, Text->GetPropertyValue(Ptr), true);
            return MakeShared<FJsonValueString>(Buffer);
        }
        if (const auto* Soft = CastField<FSoftObjectProperty>(&Prop))
        {
            return MakeShared<FJsonValueString>(Soft->GetPropertyValue(Ptr).ToSoftObjectPath().ToString());
        }
        if (const auto* Class = CastField<FClassProperty>(&Prop))
        {
            const UObject* Reference = Class->GetObjectPropertyValue(Ptr);
            return MakeShared<FJsonValueString>(Reference ? Reference->GetPathName() : FString());
        }
        if (const auto* Struct = CastField<FStructProperty>(&Prop))
        {
            if (Struct->Struct == TBaseStructure<FGuid>::Get())
            {
                return MakeShared<FJsonValueString>(
                    static_cast<const FGuid*>(Ptr)->ToString(EGuidFormats::DigitsWithHyphens));
            }
            if (Struct->Struct == FGameplayTag::StaticStruct())
            {
                return MakeShared<FJsonValueString>(static_cast<const FGameplayTag*>(Ptr)->ToString());
            }
            if (Struct->Struct->GetFName() == TEXT("PrimaryAssetId"))
            {
                return MakeShared<FJsonValueString>(static_cast<const FPrimaryAssetId*>(Ptr)->ToString());
            }
            const FObject Fields = WriteFields(*Struct->Struct, Ptr, Error);
            if (!Fields)
            {
                return nullptr;
            }
            return MakeShared<FJsonValueObject>(Fields);
        }
        if (const auto* Array = CastField<FArrayProperty>(&Prop))
        {
            if (Array->Inner->IsA<FByteProperty>() && !CastFieldChecked<FByteProperty>(Array->Inner)->Enum)
            {
                return WriteBytes(Prop, *static_cast<const TArray<uint8>*>(Ptr), Error);
            }
            FScriptArrayHelper Values(Array, Ptr);
            TArray<FValue> Items;
            Items.Reserve(Values.Num());
            for (int32 I = 0; I < Values.Num(); ++I)
            {
                FValue Item = WriteValue(*Array->Inner, Values.GetRawPtr(I), Error);
                if (!Item)
                {
                    return nullptr;
                }
                Items.Add(MoveTemp(Item));
            }
            return MakeShared<FJsonValueArray>(MoveTemp(Items));
        }
        if (const auto* Set = CastField<FSetProperty>(&Prop))
        {
            FScriptSetHelper Values(Set, Ptr);
            TArray<FValue> Items;
            for (int32 I = 0; I < Values.GetMaxIndex(); ++I)
            {
                if (!Values.IsValidIndex(I))
                {
                    continue;
                }
                FValue Item = WriteValue(*Set->ElementProp, Values.GetElementPtr(I), Error);
                if (!Item)
                {
                    return nullptr;
                }
                Items.Add(MoveTemp(Item));
            }
            return MakeShared<FJsonValueArray>(MoveTemp(Items));
        }
        if (const auto* Map = CastField<FMapProperty>(&Prop))
        {
            FScriptMapHelper Values(Map, Ptr);
            FObject Items = MakeShared<FJsonObject>();
            for (int32 I = 0; I < Values.GetMaxIndex(); ++I)
            {
                if (!Values.IsValidIndex(I))
                {
                    continue;
                }
                const FValue Key = WriteValue(*Map->KeyProp, Values.GetKeyPtr(I), Error);
                FValue Item = WriteValue(*Map->ValueProp, Values.GetValuePtr(I), Error);
                if (!Key || Key->Type != EJson::String || Key->AsString().IsEmpty() ||
                    Items->HasField(Key->AsString()) || !Item)
                {
                    return nullptr;
                }
                Items->SetField(Key->AsString(), MoveTemp(Item));
            }
            return MakeShared<FJsonValueObject>(Items);
        }
        return nullptr;
    }

    // 64 位计数不经过 double，强制十进制往返相同以拒绝溢出和尾随文本。其余整数在赋值前检查范围。
    bool ReadNumber(const FNumericProperty& Numeric, void* Ptr, const FValue& Value)
    {
        if (Numeric.IsInteger() && Numeric.GetSize() == 8)
        {
            if (Value->Type != EJson::String || Value->AsString().Len() > 20)
            {
                return false;
            }
            const FString String = Value->AsString();
            if (Numeric.IsA<FUInt64Property>())
            {
                uint64 Parsed = 0;
                if (!LexTryParseString(Parsed, *String) || LexToString(Parsed) != String)
                {
                    return false;
                }
                Numeric.SetIntPropertyValue(Ptr, Parsed);
            }
            else
            {
                int64 Parsed = 0;
                if (!LexTryParseString(Parsed, *String) || LexToString(Parsed) != String)
                {
                    return false;
                }
                Numeric.SetIntPropertyValue(Ptr, Parsed);
            }
            return true;
        }
        if (Value->Type != EJson::Number)
        {
            return false;
        }
        const double Number = Value->AsNumber();
        if (Numeric.IsInteger())
        {
            if (Number < MIN_int32 || Number > MAX_uint32 || Number != FMath::TruncToDouble(Number) ||
                !Numeric.CanHoldValue(static_cast<int64>(Number)))
            {
                return false;
            }
            Numeric.SetIntPropertyValue(Ptr, static_cast<int64>(Number));
            return true;
        }
        if (Numeric.IsA<FFloatProperty>() && FMath::Abs(Number) > MAX_flt)
        {
            return false;
        }
        Numeric.SetFloatingPointPropertyValue(Ptr, Number);
        return true;
    }

    // 子树按槽位区分类型。原样字节只用于自定义数据，不能用 Base64 把 UE 二进制安全点重新放进 JSON。
    bool ReadBytes(const FProperty& Prop, TArray<uint8>& Bytes, const FValue& Value)
    {
        if (Value->Type == EJson::Object)
        {
            return CheckSnapshot(Value->AsObject(), EmbeddedType(Prop)) && Render(Value->AsObject(), Bytes) &&
                   Bytes.Num() <= 16 * 1024 * 1024;
        }
        if (Value->Type != EJson::String)
        {
            return false;
        }
        const FString Encoded = Value->AsString();
        Bytes.Reset();
        return Encoded.IsEmpty() || (FBase64::Decode(Encoded, Bytes) && FBase64::Encode(Bytes) == Encoded &&
                                     !(EmbeddedType(Prop) && IsLegacy(Bytes)));
    }

    // 在临时容器内解析；同名异形键（如 FName 大小写不同）不能覆盖早先项。
    bool ReadMap(const FMapProperty& Map, void* Ptr, const FObject& Object, FText& Error)
    {
        FScriptMapHelper Values(&Map, Ptr);
        Values.EmptyValues();
        for (const auto& Pair : Object->Values)
        {
            void* Key = Map.KeyProp->AllocateAndInitializeValue();
            void* Item = Map.ValueProp->AllocateAndInitializeValue();
            ON_SCOPE_EXIT
            {
                Map.KeyProp->DestroyAndFreeValue(Key);
                Map.ValueProp->DestroyAndFreeValue(Item);
            };
            if (Pair.Key.IsEmpty() ||
                !ReadValue(*Map.KeyProp, Key, MakeShared<FJsonValueString>(FString(*Pair.Key)), Error) ||
                !ReadValue(*Map.ValueProp, Item, Pair.Value, Error))
            {
                return false;
            }
            const int32 Before = Values.Num();
            Values.AddPair(Key, Item);
            if (Values.Num() == Before)
            {
                return false;
            }
        }
        return true;
    }

    // 集合按值比较，重复项视为坏档。临时键的构造和析构均交给属性系统。
    bool ReadSet(const FSetProperty& Set, void* Ptr, const TArray<FValue>& Items, FText& Error)
    {
        FScriptSetHelper Values(&Set, Ptr);
        Values.EmptyElements();
        for (const FValue& Child : Items)
        {
            void* Element = Set.ElementProp->AllocateAndInitializeValue();
            ON_SCOPE_EXIT
            {
                Set.ElementProp->DestroyAndFreeValue(Element);
            };
            if (!ReadValue(*Set.ElementProp, Element, Child, Error))
            {
                return false;
            }
            const int32 Before = Values.Num();
            Values.AddElement(Element);
            if (Values.Num() == Before)
            {
                return false;
            }
        }
        return true;
    }

    // 字符串叶子只还原声明的属性类型。技能类受原 TSubclassOf 约束，软引用只恢复路径，不在选角时加载关卡。
    bool ReadString(const FProperty& Prop, void* Ptr, const FString& String)
    {
        if (const auto* Str = CastField<FStrProperty>(&Prop))
        {
            Str->SetPropertyValue(Ptr, String);
            return true;
        }
        if (const auto* Text = CastField<FTextProperty>(&Prop))
        {
            FText Parsed;
            const TCHAR* End = FTextStringHelper::ReadFromBuffer(*String, Parsed, nullptr, nullptr, true);
            if (!End || *End)
            {
                return false;
            }
            Text->SetPropertyValue(Ptr, Parsed);
            return true;
        }
        if (String.Len() >= NAME_SIZE)
        {
            return false;
        }
        if (const auto* Name = CastField<FNameProperty>(&Prop))
        {
            Name->SetPropertyValue(Ptr, FName(*String));
            return true;
        }
        if (const auto* Soft = CastField<FSoftObjectProperty>(&Prop))
        {
            if (!String.IsEmpty() && !FPackageName::IsValidObjectPath(String))
            {
                return false;
            }
            Soft->SetPropertyValue(Ptr, FSoftObjectPtr(FSoftObjectPath(String)));
            return true;
        }
        if (const auto* Class = CastField<FClassProperty>(&Prop))
        {
            UClass* Resolved = nullptr;
            if (!String.IsEmpty())
            {
                if (!(String.StartsWith(TEXT("/Game/")) || String.StartsWith(TEXT("/Script/"))) ||
                    !FPackageName::IsValidObjectPath(String))
                {
                    return false;
                }
                Resolved = StaticLoadClass(Class->MetaClass, nullptr, *String, nullptr, LOAD_NoWarn);
                if (!Resolved || !Resolved->IsChildOf(Class->MetaClass))
                {
                    return false;
                }
            }
            Class->SetObjectPropertyValue(Ptr, Resolved);
            return true;
        }
        if (const auto* Struct = CastField<FStructProperty>(&Prop))
        {
            if (Struct->Struct == TBaseStructure<FGuid>::Get())
            {
                return FGuid::ParseExact(String, EGuidFormats::DigitsWithHyphens, *static_cast<FGuid*>(Ptr));
            }
            if (Struct->Struct == FGameplayTag::StaticStruct())
            {
                const FName Name(*String);
                FGameplayTag& Tag = *static_cast<FGameplayTag*>(Ptr);
                Tag = Name.IsNone() ? FGameplayTag() : FGameplayTag::RequestGameplayTag(Name, false);
                return Name.IsNone() || Tag.IsValid();
            }
            if (Struct->Struct->GetFName() == TEXT("PrimaryAssetId"))
            {
                FPrimaryAssetId& Id = *static_cast<FPrimaryAssetId*>(Ptr);
                Id = String.IsEmpty() ? FPrimaryAssetId() : FPrimaryAssetId(String);
                return String.IsEmpty() || (Id.IsValid() && Id.ToString().Equals(String, ESearchCase::IgnoreCase));
            }
        }
        return false;
    }

    // 解码时严格区分 JSON 字符串、布尔、数字和容器。只有全部字段成功后调用者才能拿到 UObject。
    bool ReadValue(const FProperty& Prop, void* Ptr, const FValue& Value, FText& Error)
    {
        if (const auto* Bool = CastField<FBoolProperty>(&Prop))
        {
            if (Value->Type != EJson::Boolean)
            {
                return false;
            }
            Bool->SetPropertyValue(Ptr, Value->AsBool());
            return true;
        }
        const FNumericProperty* Numeric = nullptr;
        if (const UEnum* Enum = EnumType(Prop, Numeric))
        {
            if (Value->Type != EJson::String || Value->AsString().Len() >= NAME_SIZE ||
                Value->AsString().EndsWith(TEXT("_MAX")))
            {
                return false;
            }
            const int64 Parsed = Enum->GetValueByNameString(Value->AsString());
            if (Parsed == INDEX_NONE || Enum->GetNameStringByValue(Parsed) != Value->AsString() ||
                !Numeric->CanHoldValue(Parsed))
            {
                return false;
            }
            Numeric->SetIntPropertyValue(Ptr, Parsed);
            return true;
        }
        if (Numeric)
        {
            return ReadNumber(*Numeric, Ptr, Value);
        }
        if (const auto* Array = CastField<FArrayProperty>(&Prop))
        {
            if (Array->Inner->IsA<FByteProperty>() && !CastFieldChecked<FByteProperty>(Array->Inner)->Enum)
            {
                return ReadBytes(Prop, *static_cast<TArray<uint8>*>(Ptr), Value);
            }
            if (Value->Type != EJson::Array ||
                Value->AsArray().Num() > FJsonSaveCodec::MaxBytes / Array->Inner->GetSize())
            {
                return false;
            }
            FScriptArrayHelper Values(Array, Ptr);
            Values.Resize(Value->AsArray().Num());
            for (int32 I = 0; I < Values.Num(); ++I)
            {
                if (!ReadValue(*Array->Inner, Values.GetRawPtr(I), Value->AsArray()[I], Error))
                {
                    return false;
                }
            }
            return true;
        }
        if (const auto* Map = CastField<FMapProperty>(&Prop))
        {
            return Value->Type == EJson::Object && ReadMap(*Map, Ptr, Value->AsObject(), Error);
        }
        if (const auto* Set = CastField<FSetProperty>(&Prop))
        {
            return Value->Type == EJson::Array && ReadSet(*Set, Ptr, Value->AsArray(), Error);
        }
        if (Value->Type == EJson::Object)
        {
            const auto* Struct = CastField<FStructProperty>(&Prop);
            return Struct && Struct->Struct != TBaseStructure<FGuid>::Get() &&
                   Struct->Struct != FGameplayTag::StaticStruct() &&
                   Struct->Struct->GetFName() != TEXT("PrimaryAssetId") &&
                   ReadFields(*Struct->Struct, Ptr, Value->AsObject(), Error);
        }
        return Value->Type == EJson::String && ReadString(Prop, Ptr, Value->AsString());
    }
} // namespace ExpeditionJson

// 一次组装完整文档。失败时清空输出，调用方不得写入半份档案。
bool FJsonSaveCodec::Encode(const USaveGame& Object, TArray<uint8>& Bytes, FText& Error)
{
    using namespace ExpeditionJson;
    Error = FText::GetEmpty();
    Bytes.Reset();
    const FString Path = Object.GetClass()->GetPathName();
    if (ResolveClass(Path) == Object.GetClass())
    {
        const FObject Data = WriteFields(*Object.GetClass(), &Object, Error);
        if (Data)
        {
            const FObject Document = MakeShared<FJsonObject>();
            Document->SetStringField(TEXT("Format"), Format);
            Document->SetNumberField(TEXT("Version"), Version);
            Document->SetStringField(TEXT("Class"), Path);
            Document->SetObjectField(TEXT("Data"), Data);
            if (Render(Document, Bytes))
            {
                return true;
            }
        }
    }
    if (Error.IsEmpty())
    {
        Error = NSLOCTEXT("JsonSave", "Encode", "无法将存档转换为支持的 JSON 格式，原文件未修改。");
    }
    return false;
}

// 旧版 GVAS 只在内存中兼容读取。仅由后续正常保存触发槽位迁移，浏览存档不会改变文件。
USaveGame* FJsonSaveCodec::Decode(const TArray<uint8>& Bytes, FText& Error)
{
    using namespace ExpeditionJson;
    Error = FText::GetEmpty();
    if (IsLegacy(Bytes))
    {
        if (USaveGame* Legacy = LegacySaveReader::Read(Bytes, ResolveClass))
        {
            return Legacy;
        }
    }
    else
    {
        const FObject Root = Parse(Bytes);
        if (UClass* Type = Header(Root))
        {
            USaveGame* Result = NewObject<USaveGame>(GetTransientPackage(), Type);
            if (ReadFields(*Type, Result, Root->GetObjectField(TEXT("Data")), Error))
            {
                return Result;
            }
        }
    }
    if (Error.IsEmpty())
    {
        Error = NSLOCTEXT("JsonSave", "Decode", "存档格式、类型或版本不受支持，或内容已损坏。");
    }
    return nullptr;
}

// 由已有领域存档服务给出自己的失败提示。
USaveGame* FJsonSaveCodec::Decode(const TArray<uint8>& Bytes)
{
    FText Error;
    return Decode(Bytes, Error);
}
