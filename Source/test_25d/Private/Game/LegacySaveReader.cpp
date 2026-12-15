// 调用链：JsonSaveCodec::Decode → Read → 文件头预检与受限类解析 → UE 版本恢复 → 旧对象 Serialize → FText 属性边界核对。
// 只用于旧 GVAS 迁移。磁盘写入和新 JSON 的读写都不依赖此处的 UE 5.8 兼容逻辑。
#include "Game/LegacySaveReader.h"

#include "GameFramework/SaveGame.h"
#include "Kismet/GameplayStatics.h"
#include "Serialization/CustomVersion.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "UObject/FortniteMainBranchObjectVersion.h"

namespace LegacySaveReader
{
    // UE 的头部读取在某些短读后仍会分派版本格式。传入 UE 前先限制分支名、版本表和类路径，
    // 防止截断数据触发 Unknown 格式断言。只接受本项目 UE5 导出的 GVAS v3 和 Optimized 表。
    static UClass* ResolveHeader(const TArray<uint8>& Bytes, int64& Body,
                                 TFunctionRef<UClass*(const FString&)> ResolveClass)
    {
        constexpr int64 BranchOffset = 4 * sizeof(int32) + 3 * sizeof(uint16) + sizeof(uint32);
        constexpr int64 EntrySize = sizeof(FGuid) + sizeof(int32);
        if (Bytes.Num() < BranchOffset + sizeof(int32))
        {
            return nullptr;
        }
        FMemoryReader Header(Bytes);
        int32 Tag = 0;
        int32 Version = 0;
        Header << Tag << Version;
        if (Tag != 0x53415647 || Version != 3)
        {
            return nullptr;
        }
        Header.Seek(BranchOffset);
        int32 Branch = 0;
        Header << Branch;
        const int64 BranchBytes = Branch < 0 ? -int64(Branch) * 2 : Branch;
        if (BranchBytes > 2 * NAME_SIZE || Header.Tell() + BranchBytes + 2 * sizeof(int32) > Bytes.Num())
        {
            return nullptr;
        }
        Header.Seek(Header.Tell() + BranchBytes);
        int32 Format = 0;
        int32 Count = 0;
        Header << Format << Count;
        if (Format != static_cast<int32>(ECustomVersionSerializationFormat::Optimized) || Count < 0 ||
            Header.Tell() + EntrySize * Count + sizeof(int32) > Bytes.Num())
        {
            return nullptr;
        }
        Header.Seek(Header.Tell() + EntrySize * Count);
        int32 Length = 0;
        Header << Length;
        Body = Header.Tell() + Length;
        // 白名单中的路径均为 ANSI，长度包含结尾的零；正文至少要有一个字节。
        if (Length <= 1 || Length > NAME_SIZE || Body >= Bytes.Num() || Bytes[Body - 1] != 0)
        {
            return nullptr;
        }
        const FString Path(Length - 1, reinterpret_cast<const ANSICHAR*>(Bytes.GetData() + Header.Tell()));
        return Path.Len() == Length - 1 ? ResolveClass(Path) : nullptr;
    }

    /** UE 5.8 的本地化基础文本在编辑器存档中额外携带 DevNotes。打包版不编译这段序列化代码。
     * 通过属性标签的实际长度区分两种来源，源数据始终只读，不改变相邻字段和外层数组的长度。 */
    class FTextArchive final : public FObjectAndNameAsStringProxyArchive
    {
    public:
        // 版本来自 UE 已解析的原档头；保留对象、软引用和 FName 的原有加载方式。
        explicit FTextArchive(FMemoryReader& Reader) : FObjectAndNameAsStringProxyArchive(Reader, true), Input(Reader)
        {
        }

        using FObjectAndNameAsStringProxyArchive::operator<<;

        // 记住标签类型名的结束位置。仅匹配紧随其后的单一 TextProperty 值，不扫描正文或 Actor 自定义字节。
        FArchive& operator<<(FName& Name) override
        {
            FNameAsStringProxyArchive::operator<<(Name);
            TextTag = Name == NAME_TextProperty ? Tell() : INDEX_NONE;
            return *this;
        }

        // 单独读取普通本地化文本。未涉及备注的空文本、文化无关文本和其他历史类型交还给 UE。
        FArchive& operator<<(FText& Value) override
        {
            const int64 Start = Tell();
            const int64 End = TextEnd(Start);
            TextTag = INDEX_NONE;
            if (End == INDEX_NONE)
            {
                Input << Value;
                return *this;
            }

            // FTextHistory_Base 按顺序写入命名空间、键、源文本。先让 UE 只读通用部分，再检查可选的备注。
            const bool bOriginalFilter = Input.IsFilterEditorOnly();
            const int64 OriginalLimit = Input.TotalSize();
            Input.SetLimitSize(End);
            Input.SetFilterEditorOnly(true);
            Input << Value;
            Input.SetFilterEditorOnly(bOriginalFilter);
            if (!Input.IsError() && Input.Tell() < End)
            {
                if (!ConsumeNotes(End))
                {
                    Input.SetError();
                }
            }
            Input.SetLimitSize(OriginalLimit);
            return *this;
        }

    private:
        FMemoryReader& Input;
        int64 TextTag = INDEX_NONE;

        // 完整属性类型名后跟子类型数、值长度和标签标志。只处理本项目无额外标签的标量字段。
        // UE 的 ETextHistoryType::Base 序号为 0，前置一个 int32 文本标志。
        int64 TextEnd(int64 Start)
        {
            constexpr int64 TagBytes = 2 * sizeof(int32) + sizeof(uint8);
            constexpr int64 PrefixBytes = sizeof(int32) + sizeof(int8);
            if (TextTag == INDEX_NONE || Start - TextTag != TagBytes || Input.TotalSize() - Start < PrefixBytes ||
                Input.UEVer() < EUnrealEngineObjectUE5Version::PROPERTY_TAG_COMPLETE_TYPE_NAME ||
                Input.CustomVer(FFortniteMainBranchObjectVersion::GUID) <
                    FFortniteMainBranchObjectVersion::AddDevNotesToFText)
            {
                return INDEX_NONE;
            }
            int32 Parameters = 0;
            int32 Size = 0;
            uint8 TagFlags = 0;
            int8 History = -1;
            Input.Seek(TextTag);
            Input << Parameters << Size << TagFlags;
            Input.Seek(Start + sizeof(int32));
            Input << History;
            Input.Seek(Start);
            if (Parameters != 0 || TagFlags != 0 || History != 0)
            {
                return INDEX_NONE;
            }
            if (Size < PrefixBytes || Size > Input.TotalSize() - Start)
            {
                Input.SetError();
                return INDEX_NONE;
            }
            return Start + Size;
        }

        // DevNotes 是最后一个 FString。核对 ANSI 或 UTF-16 长度及终止符，拒绝截断或未知尾随数据。
        bool ConsumeNotes(int64 End)
        {
            if (End - Input.Tell() < sizeof(int32))
            {
                return false;
            }
            int32 Count = 0;
            Input << Count;
            const int64 Size = Count < 0 ? -static_cast<int64>(Count) * sizeof(uint16) : Count;
            if (Size != End - Input.Tell())
            {
                return false;
            }
            if (Count == 0)
            {
                return true;
            }
            uint8 Last = 0;
            Input.Seek(End - (Count < 0 ? 2 : 1));
            Input << Last;
            if (Count < 0 && Last == 0)
            {
                Input << Last;
            }
            return !Input.IsError() && Last == 0 && Input.Tell() == End;
        }
    };

    // 使用和 UGameplayStatics::LoadGameFromMemory 相同的 UE 头部与对象反序列化，增加类型和完整读取检查。
    USaveGame* Read(const TArray<uint8>& Bytes, TFunctionRef<UClass*(const FString&)> ResolveClass)
    {
        int64 Body = 0;
        UClass* Type = ResolveHeader(Bytes, Body, ResolveClass);
        if (!Type)
        {
            return nullptr;
        }
        FMemoryReader Reader = UGameplayStatics::StripSaveGameHeader(Bytes);
        if (Reader.IsError() || Reader.Tell() != Body)
        {
            return nullptr;
        }
        USaveGame* Result = NewObject<USaveGame>(GetTransientPackage(), Type);
        FTextArchive Archive(Reader);
        Result->Serialize(Archive);
        return !Archive.IsError() && !Reader.IsError() && Reader.Tell() == Reader.TotalSize() ? Result : nullptr;
    }
} // namespace LegacySaveReader
