// 调用链：选档或打开营地 / 大厅 → 读当前角色、个人票据与本机房主日志 → 生成短标签与下一步引导。
// 这是只读界面状态，不作为出征权限。实际操作仍由 RoomSubsystem 与 ExpeditionRecovery 重新核验。
#pragma once

#include "CoreMinimal.h"

class ULoadScreenSaveGame;
class UMyGameInstance;
class UExpeditionJournal;
class UExpeditionMemberTicket;

enum class EExpeditionEntry : uint8
{
    Free,
    Solo,
    Host,
    Guest,
    Settlement,
    FinishGuest,
    CheckSave
};

struct TEST_25D_API FExpeditionEntryStatus
{
    EExpeditionEntry Action = EExpeditionEntry::Free;
    bool bCanLeadBounty = false;
    FString Location;

    /** 选档复用刚读出的存档镜像。菜单只在页面切换和处理回执时重读，不在 Tick 访问磁盘。 */
    static FExpeditionEntryStatus Read(const ULoadScreenSaveGame& Profile);
    static FExpeditionEntryStatus ReadSelected(const UMyGameInstance& Game);

    /** 同一判定用于记录页与自动化。客人只核对自己的收据，不能离线推断房主终局。 */
    static FExpeditionEntryStatus Resolve(const ULoadScreenSaveGame& Profile, const UExpeditionMemberTicket* Ticket,
                                          const UExpeditionJournal* Journal);

    /** 使用正式手册地区名称，缺少配置时仍能定位楼层和房间。 */
    static FString DescribeLocation(int32 Floor, FName Room);
    /** 选档短标签。空字符串表示该槽沿用原来的地图显示。 */
    FString SlotLabel() const;
    /** 营地和大厅给出当前角色确实可做的事。 */
    FString Hint(bool bInLobby, bool bHosting) const;
};
