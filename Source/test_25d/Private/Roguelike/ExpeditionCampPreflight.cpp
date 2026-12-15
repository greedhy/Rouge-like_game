// 离线营地「恢复前预检」→ 固定三槽和已提交的快照 → 锁定并重读所有依赖 → 比较进度与归属。
// 查询仅在游戏线程同步运行，既不创建密钥、不写盘，也不把本次查验结果用作后续导入许可。
#include "Roguelike/ExpeditionCampSnapshot.h"
#include "Backpack/BackpackPersistence.h"
#include "Backpack/InventorySaveLock.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Roguelike/ExpeditionCampSnapshotInternal.h"
#include "Roguelike/ExpeditionCampSnapshotSave.h"
#include "Roguelike/ExpeditionRecordFiles.h"
#include "Roguelike/ExpeditionSession.h"

namespace ExpeditionCampSnapshot
{
    namespace
    {
        // 仅提供玩家能处理的原因，不泄露本机路径、凭据或其他角色的物品清单。
        bool StopPreflight(FText& Error, const TCHAR* Reason)
        {
            Error = FText::FromString(Reason);
            return false;
        }

        // 旧背包先登记归属再写角色。即使角色档仍为空，也必须能发现中途留下的独立账本。
        // 仅将固定前缀和 40 位十六进制摘要组成的本机槽纳入锁表；主档和备份并为同一个槽。
        bool FindClaimSlots(TArray<FString>& Slots)
        {
            Slots.Reset();
            const FString Directory = FPaths::ProjectSavedDir() / TEXT("SaveGames");
            const FString Prefix = TEXT("ExpeditionInventoryClaim_");
            const auto CollectLedger = [&Prefix, &Slots](const TCHAR* Path, bool)
            {
                FString Name = FPaths::GetCleanFilename(Path);
                if (!Name.StartsWith(Prefix))
                {
                    return true;
                }
                Name.RemoveFromEnd(TEXT(".pending"));
                if (!Name.RemoveFromEnd(TEXT(".json.bak")) && !Name.RemoveFromEnd(TEXT(".json")) &&
                    !Name.RemoveFromEnd(TEXT(".sav")))
                {
                    return true;
                }
                const FString Suffix = Name.Mid(Prefix.Len());
                for (const TCHAR Ch : Suffix)
                {
                    if (!FChar::IsHexDigit(Ch))
                    {
                        return true;
                    }
                }
                if (Suffix.Len() == 40)
                {
                    Slots.AddUnique(Prefix + Suffix.ToUpper());
                }
                return true;
            };
            const bool bRead = IFileManager::Get().IterateDirectory(*Directory, CollectLedger);
            Slots.Sort();
            return bRead;
        }

        // 其他来源按实际读到的内容保留摘要，缺失也参与比较。预检不回退到 .bak 或清理暂存。
        struct FObservedFiles
        {
            TMap<FString, FString> Signatures;

            // 共同使用正常读档的 JSON 优先和旧版兼容规则，损坏或仅有备份的槽一律不能视为空槽。
            bool Read(const FString& Slot, TArray<uint8>& Bytes)
            {
                Bytes.Reset();
                if (FVerifiedLocalSave::DoesSaveGameExist(Slot, 0) &&
                    !FVerifiedLocalSave::LoadDataFromSlot(Bytes, Slot, 0))
                {
                    return false;
                }
                Signatures.Add(Slot, Bytes.IsEmpty() ? FString() : Hash(Bytes));
                return true;
            }

            // 其他进程或外部工具在收集期间变更过输入时，本轮结果失效。函数结束即释放所有临时副本。
            bool StillMatches() const
            {
                TArray<uint8> Bytes;
                for (const auto& Pair : Signatures)
                {
                    if (FVerifiedLocalSave::DoesSaveGameExist(Pair.Key, 0) != !Pair.Value.IsEmpty() ||
                        (!Pair.Value.IsEmpty() &&
                         (!FVerifiedLocalSave::LoadDataFromSlot(Bytes, Pair.Key, 0) || Hash(Bytes) != Pair.Value)))
                    {
                        return false;
                    }
                }
                return true;
            }
        };

        // 查看候选所指向的局号。不可用内嵌日志路径，客人也不能借同局本机日志冒充房主。
        bool CheckLocalJournal(const UExpeditionCampSnapshotSave& Candidate, const FRecords& Next,
                               FObservedFiles& Files, FText& Error)
        {
            if (!Next.Participation)
            {
                return true;
            }
            TArray<uint8> Local;
            const FString Slot = ExpeditionRecordFiles::RunSlot(Next.Participation->Expedition);
            if (!Files.Read(Slot, Local) || (!Local.IsEmpty() && Local != Candidate.Files[HostJournal].Bytes))
            {
                return StopPreflight(Error, TEXT("本机同局日志与快照不一致。\n请核对原房主的结算和队友确认。"));
            }
            return true;
        }

        // 账本与角色分两次提交。角色尚未记下的占用必须先在原入口完成，不以候选补完该事务。
        // 删掉角色后仍可能保留唯一领取凭证，没有触及本次角色或旧背包的历史归属不阻塞预检。
        bool CheckClaimOwners(const TArray<FString>& Slots, const FRecords& Old, const FRecords& Next,
                              FObservedFiles& Files, FText& Error)
        {
            const FString& Requested = Next.Character->ClaimedLegacyInventory;
            for (const auto& Slot : Slots)
            {
                TArray<uint8> Bytes;
                const auto* Ledger = Files.Read(Slot, Bytes)
                                         ? Cast<UCharacterLegacyInventoryClaim>(FJsonSaveCodec::Decode(Bytes))
                                         : nullptr;
                if (!Ledger || !Ledger->CharacterId.IsValid() || Ledger->LegacyBytes.IsEmpty() ||
                    !FServerLocalBackpackPersistenceProvider::IsValidPlayerId(Ledger->LegacyPlayerId) ||
                    FCharacterInventoryStore::LegacyClaimSlotName(Ledger->LegacyPlayerId) != Slot)
                {
                    return StopPreflight(Error, TEXT("旧背包归属账本无法核实，请保留主档与备份。"));
                }
                const bool bSelected = Ledger->CharacterId == Old.Character->CharacterId;
                // 大小写变体也属于潜在冲突。确认是同一份账本时则必须逐字符相同。
                if (!bSelected && !Ledger->LegacyPlayerId.Equals(Requested, ESearchCase::IgnoreCase))
                {
                    continue;
                }
                if (!bSelected || !Old.Claim || !Next.Claim ||
                    !Ledger->LegacyPlayerId.Equals(Requested, ESearchCase::CaseSensitive) ||
                    Ledger->LegacyBytes != Next.Claim->LegacyBytes)
                {
                    return StopPreflight(Error, TEXT("旧背包账本有未完成的认领或归属冲突，请先核对原角色。"));
                }
            }

            if (!Old.Claim && Next.Claim)
            {
                // 第一次引入认领记录时，不能让旧包最新写入的物品消失。已冻结的旧包只认上面的账本。
                TArray<uint8> Source;
                const FString Slot = FServerLocalBackpackPersistenceProvider::MakeSaveSlotName(Requested);
                if (!Files.Read(Slot, Source) || (!Source.IsEmpty() && Source != Next.Claim->LegacyBytes))
                {
                    return StopPreflight(Error, TEXT("本机旧背包与快照账本中的原件不一致。"));
                }
            }
            return true;
        }

        // 任何一项都只读。传入的槽名来自本机选档顺序，不能信任角色内部可能缺省的 SlotIndex。
        bool ReadOtherOwners(const UMyGameInstance& Game, const TArray<FString>& Profiles, FObservedFiles& Files,
                             TArray<TArray<uint8>>& Others, FText& Error)
        {
            for (const auto& Name : Profiles)
            {
                if (Name == Game.LoadSlotName)
                {
                    continue;
                }
                TArray<uint8> Bytes;
                if (!Files.Read(Name, Bytes))
                {
                    return StopPreflight(Error, TEXT("其他角色槽无法读取或仅剩备份，请从选档页核对。"));
                }
                if (!Bytes.IsEmpty())
                {
                    Others.Add(MoveTemp(Bytes));
                }
            }
            return true;
        }

        // 预检不能把正在写入或异常关窗留下的暂存视作已提交进度。显式检查主档缺失的空槽。
        bool HasUnfinishedWrite(const TArray<FString>& Slots)
        {
            return Slots.ContainsByPredicate(
                [](const FString& Slot)
                {
                    return FVerifiedLocalSave::HasPendingWrite(Slot);
                });
        }

        // 首轮读取用于定位来源。正式结论在所有来源锁内产生，展示给玩家后不再持有锁或存档对象。
        bool InspectLocalCamp(const UMyGameInstance& Game, const TArray<FString>& Profiles, FText& Message)
        {
            if (!IsLocalCamp(Game) || Profiles.Num() != 3 || !Profiles.IsValidIndex(Game.LoadSlotIndex) ||
                Profiles[Game.LoadSlotIndex] != Game.LoadSlotName)
            {
                return StopPreflight(Message, TEXT("请返回离线营地，重新选择要核对的角色。"));
            }

            // 与终局结算按相同顺序取得互斥量，避免在已入账和关票两步之间给出成功结论。
            const FGuid Id = Game.SelectedCharacterId;
            FSystemWideCriticalSection Decision(
                InventorySaveLock::Name(TEXT("Test25D_ExpeditionDecision_"), Id.ToString()));
            FSystemWideCriticalSection Inventory(InventorySaveLock::CharacterInventory(Id));
            if (!Decision.IsValid() || !Inventory.IsValid())
            {
                return StopPreflight(Message, TEXT("个人结算或角色库存正在写入，请稍后重试。"));
            }
            auto* Current = NewObject<UExpeditionCampSnapshotSave>();
            TArray<FString> Sources;
            if (!Collect(Game, *Current, Sources, Message))
            {
                return false;
            }
            const FString Digits = Id.ToString(EGuidFormats::Digits);
            const FString SnapshotSlot = TEXT("CampSnapshot_") + Digits;
            FObservedFiles Files;
            TArray<uint8> Bytes;
            if (!Files.Read(SnapshotSlot, Bytes) || Bytes.IsEmpty())
            {
                return StopPreflight(Message, TEXT("找不到可读的营地快照。请核对选档和原件。"));
            }
            const auto* Candidate = Cast<UExpeditionCampSnapshotSave>(FJsonSaveCodec::Decode(Bytes));
            FRecords Old;
            FRecords Next;
            if (!Candidate || !Validate(*Current, Id, Old, Message) || !Validate(*Candidate, Id, Next, Message))
            {
                if (Message.IsEmpty())
                {
                    return StopPreflight(Message, TEXT("营地快照无法读取，请保留原件。"));
                }
                return false;
            }
            TArray<FString> Claims;
            if (!FindClaimSlots(Claims))
            {
                return StopPreflight(Message, TEXT("无法检查本机旧背包账本目录，请稍后重试。"));
            }

            // 新旧票据可能对应不同远征。即使当前角色尚未建立依赖，也要锁定候选将使用的本机槽。
            TArray<FString> Locked = Sources;
            Locked.Remove(FString());
            Locked.Append(Profiles);
            Locked.Append(Claims);
            Locked.Add(SnapshotSlot);
            Locked.Add(TEXT("ExpeditionCharacterKey_") + Digits);
            if (Next.Participation)
            {
                Locked.Add(ExpeditionRecordFiles::RunSlot(Next.Participation->Expedition));
            }
            if (!Old.Claim && Next.Claim)
            {
                const FString& Legacy = Next.Claim->LegacyPlayerId;
                Locked.Add(FCharacterInventoryStore::LegacyClaimSlotName(Legacy));
                Locked.Add(FServerLocalBackpackPersistenceProvider::MakeSaveSlotName(Legacy));
            }
            return FVerifiedLocalSave::WithLockedSources(
                Locked,
                [&]()
                {
                    if (HasUnfinishedWrite(Locked))
                    {
                        return StopPreflight(Message, TEXT("发现尚未提交的暂存文件，请先核对写入状态。"));
                    }
                    TArray<TArray<uint8>> Others;
                    if (!ReadOtherOwners(Game, Profiles, Files, Others, Message) || !CheckCredential(Old, Message) ||
                        !CheckCredential(Next, Message) || !CheckLocalJournal(*Candidate, Next, Files, Message) ||
                        !CheckClaimOwners(Claims, Old, Next, Files, Message) ||
                        !CheckForward(*Current, *Candidate, Old, Next, Others, Message))
                    {
                        return false;
                    }

                    // 发现新账本、空槽被填充、原件或候选发生变化，都需要重新点击后从头核实。
                    TArray<FString> Now;
                    if (!Unchanged(*Current, Sources) || !Files.StillMatches() || !FindClaimSlots(Now) ||
                        Now != Claims || HasUnfinishedWrite(Locked) || Game.SelectedCharacterId != Id ||
                        !Profiles.IsValidIndex(Game.LoadSlotIndex) || Profiles[Game.LoadSlotIndex] != Game.LoadSlotName)
                    {
                        return StopPreflight(Message, TEXT("检查期间角色或存档已变化，请重新预检。"));
                    }
                    int32 Different = 0;
                    for (int32 Index = 0; Index < Count; ++Index)
                    {
                        if (Current->Files[Index].Bytes != Candidate->Files[Index].Bytes)
                        {
                            ++Different;
                        }
                    }
                    const FString Summary =
                        Different == 0 ? TEXT("快照与当前进度一致。")
                                       : FString::Printf(TEXT("快照包含较新进度，涉及 %d 份记录。"), Different);
                    Message = FText::FromString(FString::Printf(
                        TEXT("预检通过。%s\n已检查 3 个槽位，共 %d 个角色。未修改存档。"), *Summary, 1 + Others.Num()));
                    return true;
                },
                Message);
        }
    } // namespace

    // 核验失败时只显示本次原因，清除上次成功的消息；不会触发任何保存或身份迁移。
    bool PreflightSources(const UMyGameInstance& Game, const TArray<FString>& Profiles, FText& Message)
    {
        Message = FText::GetEmpty();
        if (InspectLocalCamp(Game, Profiles, Message))
        {
            return true;
        }
        Message =
            FText::Format(NSLOCTEXT("CampSnapshot", "PreflightRejected", "预检未通过。{0}\n未修改存档。"), Message);
        return false;
    }
} // namespace ExpeditionCampSnapshot

// 只允许游戏选档界面管理的三个槽参与正式预检。
bool FExpeditionCampSnapshot::Preflight(const UMyGameInstance& Game, FText& OutMessage)
{
    return ExpeditionCampSnapshot::PreflightSources(Game, {TEXT("LoadSlot_0"), TEXT("LoadSlot_1"), TEXT("LoadSlot_2")},
                                                    OutMessage);
}
