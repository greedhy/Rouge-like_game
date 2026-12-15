// 角色本机读取私钥 → 按远征派生成员凭据 → 原房主在入场、恢复及补领时验证同一条记录。
#pragma once

#include "CoreMinimal.h"

class UMyGameInstance;
struct FExpeditionMemberRecord;
class UExpeditionJournal;

namespace ExpeditionMemberIdentity
{
    /** 查询历史远征时不能创建替代密钥；没有密钥只可尝试旧日志的连接身份核验。 */
    enum class EProofAccess : uint8
    {
        CreateIfMissing,
        ExistingOrLegacy
    };

    /** 未能取得原房主证据时，只能核实本地文件的长度。 */
    enum class ECredentialCheck : uint8
    {
        Missing,
        Unreadable,
        LocalOnly,
        Match,
        Mismatch
    };

    /** 只检查已有凭据。密钥和派生值都不返回给选档界面，缺失时不走生成流程。 */
    ECredentialCheck InspectCredential(FGuid Character, FGuid Run, const FString& ExpectedProof);
    /** 仅为本机选中且已落盘的角色派生凭据。私钥只存在于与背包相同的本机存档目录。 */
    bool MakeProof(const UMyGameInstance& Game, FGuid Run, FString& Out, FText& Error,
                   EProofAccess Access = EProofAccess::CreateIfMissing);
    bool IsProof(const FString& Proof);
    /** 新记录只接受局级凭据。旧记录可使用原连接身份或已在本机核验的活动房主票据。 */
    bool Matches(const FExpeditionMemberRecord& Member, const FString& Proof, const FString& NetworkId,
                 bool bVerifiedLegacyHost = false);
    bool HasLocalHostTicket(const UMyGameInstance& Game, FGuid Character, FGuid Run);
    /** 离线营地和旅行预检也必须验证房主的本地持久身份。未登记的首个入口允许由活动票据恢复。 */
    bool CheckLocalHost(const UMyGameInstance& Game, const UExpeditionJournal& Journal, FText& Error);
}
