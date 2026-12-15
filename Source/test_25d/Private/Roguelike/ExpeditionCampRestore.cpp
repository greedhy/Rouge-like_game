// 调用链：开发版隔离探针或自动化 → Step → 核验双份档案 → 准备原件 → 依赖优先分步替换 → 复核后封存。
// 所有落盘均在预演目录。原件和候选永久分离，磁盘上的完整前缀是唯一进度，不依赖进程内计数。
#include "Roguelike/ExpeditionCampRestore.h"

#if WITH_DEV_AUTOMATION_TESTS && PLATFORM_WINDOWS
#include "Game/CampRestoreFiles.h"
#include "HAL/CriticalSection.h"
#include "Roguelike/ExpeditionCampSnapshotInternal.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"

namespace ExpeditionCampRestore
{
    using namespace ExpeditionCampSnapshot;
    using CampRestoreFiles::Read;
    using CampRestoreFiles::Publish;

    /** 验证逻辑与磁盘推进分离。结果只供当前持锁的同步调用使用。 */
    bool Inspect(const FInput& Input, const UExpeditionCampSnapshotSave*& Before,
                 const UExpeditionCampSnapshotSave*& After, FText& Error);

    /** 角色最后替换。不会删除已经存在的来源以满足不完整的候选。 */
    constexpr int32 Order[] = {LegacyClaim, HostJournal, Camp, Ticket, Profile};
    static_assert(UE_ARRAY_COUNT(Order) == Count);

    /** 标记绑定操作、选择身份、两份完整快照及其他持有者。阶段有独立标签，不能复制准备标记冒充完成。 */
    static TArray<uint8> Seal(const FInput& Input, const TCHAR* Phase)
    {
        FString Contents = FString::Printf(
            TEXT("CampRestore/1/%s/%s/%s/%s/%s"), Phase, *Input.Operation.ToString(EGuidFormats::Digits),
            *Input.Character.ToString(EGuidFormats::Digits), *Hash(Input.Before), *Hash(Input.After));
        for (const auto& Other : Input.OtherProfiles)
        {
            Contents += TEXT("/") + Hash(Other);
        }
        FTCHARToUTF8 Encoded(*Contents);
        TArray<uint8> Bytes;
        Bytes.Append(reinterpret_cast<const uint8*>(Encoded.Get()), Encoded.Length());
        return Bytes;
    }

    /** 名称来自程序的固定清单，文件内容可以是 JSON 或历史 GVAS 的完整字节。 */
    static FString WorkName(int32 Index)
    {
        return FString(Roles[Index]) + TEXT(".bytes");
    }

    /** 准备阶段允许补齐缺失的原件。发布准备标记后只读核对这些文件，永不修补丢失的证据。 */
    static bool MatchOriginal(FGuid Operation, const FString& Name, const TArray<uint8>& Expected, bool bInitializing)
    {
        TArray<uint8> Current;
        return Read(Operation, Name, Current) && (Current == Expected || (bInitializing && Current.IsEmpty()));
    }

    /** 仅准备时首次写入。若准备途中进程退出，重试复用相同字节，不覆盖已有原件。 */
    static bool KeepOriginal(FGuid Operation, const FString& Name, const TArray<uint8>& Bytes, FText& Error)
    {
        TArray<uint8> Current;
        return Read(Operation, Name, Current) &&
               (Current == Bytes || (Current.IsEmpty() && Publish(Operation, Name, Current, Bytes, Error)));
    }

    /** 在任何替换前检查所有文件。中断只能留下「已更新前缀 + 原版后缀」，不能拼接来源不明的中间态。 */
    static bool FindNext(FGuid Operation, const UExpeditionCampSnapshotSave& Before,
                         const UExpeditionCampSnapshotSave& After, bool bInitializing, int32& Next)
    {
        Next = INDEX_NONE;
        for (int32 Index : Order)
        {
            const auto& Original = Before.Files[Index].Bytes;
            const auto& Target = After.Files[Index].Bytes;
            TArray<uint8> Actual;
            if ((!Original.IsEmpty() && Target.IsEmpty()) || !Read(Operation, WorkName(Index), Actual))
            {
                return false;
            }
            if (bInitializing && Actual.IsEmpty())
            {
                continue;
            }
            if (Actual == Original)
            {
                if (Original != Target && Next == INDEX_NONE)
                {
                    Next = Index;
                }
            }
            else if (bInitializing || Actual != Target || Next != INDEX_NONE)
            {
                return false;
            }
        }
        return true;
    }

    /** 写入失败保留此前已完成的前缀。下次从文件内容重新判定，即使在重命名后立即退出也不会重放。 */
    static EResult Advance(const FInput& Input, const UExpeditionCampSnapshotSave& Before,
                           const UExpeditionCampSnapshotSave& After, FText& Error)
    {
        const FGuid Id = Input.Operation;
        const TArray<uint8> Prepared = Seal(Input, TEXT("Prepared"));
        const TArray<uint8> Completed = Seal(Input, TEXT("Completed"));
        TArray<uint8> Started;
        TArray<uint8> Finished;
        if (!Read(Id, TEXT("Prepared.seal"), Started) || !Read(Id, TEXT("Completed.seal"), Finished) ||
            (!Started.IsEmpty() && Started != Prepared) ||
            (!Finished.IsEmpty() && (Started.IsEmpty() || Finished != Completed)))
        {
            Error = FText::FromString(TEXT("恢复标记与当前输入不符，请保留原件与预演目录。"));
            return EResult::Rejected;
        }

        const bool bInitializing = Started.IsEmpty();
        int32 Next = INDEX_NONE;
        if (!MatchOriginal(Id, TEXT("Before.json"), Input.Before, bInitializing) ||
            !MatchOriginal(Id, TEXT("After.json"), Input.After, bInitializing) ||
            !FindNext(Id, Before, After, bInitializing, Next) || (!Finished.IsEmpty() && Next != INDEX_NONE))
        {
            Error = FText::FromString(TEXT("预演文件缺失、被修改或顺序不符，未继续替换。"));
            return EResult::Rejected;
        }
        if (!Finished.IsEmpty())
        {
            return EResult::AlreadyApplied;
        }
        if (bInitializing)
        {
            if (!KeepOriginal(Id, TEXT("Before.json"), Input.Before, Error) ||
                !KeepOriginal(Id, TEXT("After.json"), Input.After, Error))
            {
                return EResult::Rejected;
            }
            for (int32 Index : Order)
            {
                if (!KeepOriginal(Id, WorkName(Index), Before.Files[Index].Bytes, Error))
                {
                    return EResult::Rejected;
                }
            }
            return Publish(Id, TEXT("Prepared.seal"), {}, Prepared, Error) ? EResult::Prepared : EResult::Rejected;
        }
        if (Next == INDEX_NONE)
        {
            // 必须再进入一次并核对整组，最后一个文件替换成功本身不等于完成。
            return Publish(Id, TEXT("Completed.seal"), {}, Completed, Error) ? EResult::Completed : EResult::Rejected;
        }
        return Publish(Id, WorkName(Next), Before.Files[Next].Bytes, After.Files[Next].Bytes, Error)
                   ? EResult::Advanced
                   : EResult::Rejected;
    }

    // 同一操作只能由一个进程推进。退出临界区即释放令牌，不持有任何跨帧或跨进程内存状态。
    EResult Step(const FInput& Input, FText& Error)
    {
        Error = FText::GetEmpty();
        if (!IsInGameThread() || !Input.Operation.IsValid() || !Input.Character.IsValid() ||
            Input.OtherProfiles.Num() > 2)
        {
            Error = FText::FromString(TEXT("预演身份或选档范围无效。"));
            return EResult::Rejected;
        }
        FSystemWideCriticalSection Guard(TEXT("Test25D_CampRestore_") + Input.Operation.ToString(EGuidFormats::Digits));
        if (!Guard.IsValid())
        {
            Error = FText::FromString(TEXT("同一预演正在进行。"));
            return EResult::Rejected;
        }
        const UExpeditionCampSnapshotSave* Before = nullptr;
        const UExpeditionCampSnapshotSave* After = nullptr;
        if (!Inspect(Input, Before, After, Error))
        {
            return EResult::Rejected;
        }
        const EResult Result = Advance(Input, *Before, *After, Error);
        if (Result == EResult::Rejected && Error.IsEmpty())
        {
            Error = FText::FromString(TEXT("预演文件未能完整写入。请检查写入权限与可用空间后重试。"));
        }
        return Result;
    }
} // namespace ExpeditionCampRestore
#endif
