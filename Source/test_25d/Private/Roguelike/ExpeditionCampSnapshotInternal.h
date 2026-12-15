// 营地快照创建、只读核验、多槽预检与隔离恢复预演 → 共用清单、收据和身份校验。仅限本模块。
#pragma once

#include "CoreMinimal.h"

class ULoadScreenSaveGame;
class UMyGameInstance;
class UExpeditionCampSave;
class UExpeditionMemberTicket;
class UExpeditionJournal;
class UCharacterLegacyInventoryClaim;
class UExpeditionCampSnapshotSave;

namespace ExpeditionCampSnapshot
{
    /** 入口提供固定顺序的三个本机槽，临时核实其他持有者，不使用候选提供的路径。 */
    bool PreflightSources(const UMyGameInstance& Game, const TArray<FString>& Profiles, FText& Message);

    enum ESource : int32
    {
        Profile,
        Camp,
        Ticket,
        HostJournal,
        LegacyClaim,
        Count
    };

    // 文件身份只能由程序定义。清单中的 Role 仅供核对，绝不拿它拼接磁盘路径。
    constexpr const TCHAR* Roles[] = {TEXT("Profile"), TEXT("Camp"), TEXT("Ticket"), TEXT("HostJournal"),
                                      TEXT("LegacyClaim")};
    static_assert(UE_ARRAY_COUNT(Roles) == Count);

    /** 只在本次同步调用中访问解码的临时对象，不把它们放入会话或授予任何运行时能力。 */
    struct FRecords
    {
        const ULoadScreenSaveGame* Character = nullptr;
        const UExpeditionCampSave* Residents = nullptr;
        const UExpeditionMemberTicket* Participation = nullptr;
        const UExpeditionJournal* Decision = nullptr;
        const UCharacterLegacyInventoryClaim* Claim = nullptr;
    };

    /** 计算完整原始字节的摘要，仅作完整性检查。 */
    FString Hash(const TArray<uint8>& Bytes);

    /** 仅接受当前本机离线营地的选角。 */
    bool IsLocalCamp(const UMyGameInstance& Game);

    /** 按选角与票据收集本人的完整原始清单，后续在持锁期间复核内容。 */
    bool Collect(const UMyGameInstance& Game, UExpeditionCampSnapshotSave& Archive, TArray<FString>& Slots,
                 FText& Error);
    /** 持锁后重新比对首次读取的来源，包括原先不存在的可选文件。 */
    bool Unchanged(const UExpeditionCampSnapshotSave& Archive, const TArray<FString>& Slots);

    /** 按独立选中的身份验证清单与各文件之间的业务关联，返回本次调用内有效的解码结果。 */
    bool Validate(const UExpeditionCampSnapshotSave& Archive, FGuid CharacterId, FRecords& Data, FText& Error);

    /** 校验本机已有的成员凭据，缺失时不补发。 */
    bool CheckCredential(const FRecords& Data, FText& Error);

    /** 比较从旧进度到拟保留进度的单向关系，不允许遗忘已确认的永久进度。 */
    bool PreservesHistory(const FRecords& Old, const FRecords& Current);

    /** 两份快照和本机凭据验证通过后，核对前进关系、独立角色进度、实例和旧背包归属。 */
    bool CheckForward(const UExpeditionCampSnapshotSave& Before, const UExpeditionCampSnapshotSave& After,
                      const FRecords& Old, const FRecords& Next, const TArray<TArray<uint8>>& OtherProfiles,
                      FText& Error);
} // namespace ExpeditionCampSnapshot
