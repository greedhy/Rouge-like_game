// 调用链：房间导演确认救援 → 所属控制器通知本机 → 提交角色营地档 → 营地与房主出征读取勘测图。
#include "Game/ExpeditionCamp.h"

#include "Game/JsonSaveCodec.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "Roguelike/ExpeditionSession.h"

#define LOCTEXT_NAMESPACE "ExpeditionCamp"

namespace
{
    /** 按磁盘上的实际选角确认本机所有者。删除角色后即使重用同一个槽名，也有不同的营地。 */
    bool ResolveCampSlot(const UMyGameInstance& Game, FString& OutSlot, FText& OutError)
    {
        if (!Game.SelectedCharacterId.IsValid() || Game.LoadSlotName.IsEmpty())
        {
            OutError = LOCTEXT("SelectCharacter", "请先在存档页选择角色。");
            return false;
        }
        const auto* Selected = Cast<ULoadScreenSaveGame>(
            FVerifiedLocalSave::LoadGameFromSlot(Game.LoadSlotName, Game.LoadSlotIndex));
        if (!Selected || Selected->SaveSlotStatus != Taken || Selected->CharacterId != Game.SelectedCharacterId)
        {
            OutError = LOCTEXT("CharacterChanged", "无法确认当前角色存档，请返回选角页重新选择。");
            return false;
        }
        OutSlot = TEXT("ExpeditionCamp_") + Game.SelectedCharacterId.ToString(EGuidFormats::Digits);
        return true;
    }

    /** 营地槽由全局唯一的角色 GUID 命名，各角色选档索引可变，营地统一使用本机用户 0。 */
    bool ReadChart(const FString& Slot, const FGuid& CharacterId, int32& OutSeed, FText& OutError)
    {
        if (!FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
        {
            return false;
        }
        const auto* Record = Cast<UExpeditionCampSave>(FVerifiedLocalSave::LoadGameFromSlot(Slot, 0));
        if (!Record || Record->FormatVersion != 1 || Record->CharacterId != CharacterId)
        {
            OutError = LOCTEXT("InvalidRecord", "营地存档无法读取，或版本与当前游戏不兼容。请保留存档以便恢复。");
            return false;
        }
        OutSeed = Record->CartographerLayoutSeed;
        return true;
    }
}

bool ExpeditionCamp::FindChart(const UMyGameInstance& Game, int32& OutSeed, FText& OutError)
{
    OutError = FText::GetEmpty();
    OutSeed = 0;
    FString Slot;
    return ResolveCampSlot(Game, Slot, OutError) && ReadChart(Slot, Game.SelectedCharacterId, OutSeed, OutError);
}

// 绘图师救援首次成功时立即建营地档，重复回执不能覆盖其他居民的解锁进度。
bool ExpeditionCamp::RecordCartographerRescue(const UMyGameInstance& Game, int32 LayoutSeed, FText& OutError,
                                               FGuid Expedition)
{
    OutError = FText::GetEmpty();
    FString Slot;
    if (!ResolveCampSlot(Game, Slot, OutError))
    {
        return false;
    }
    int32 PreviousSeed = 0;
    if (ReadChart(Slot, Game.SelectedCharacterId, PreviousSeed, OutError))
    {
        return true;
    }
    if (!OutError.IsEmpty())
    {
        return false;
    }

    auto* Record = NewObject<UExpeditionCampSave>();
    Record->CharacterId = Game.SelectedCharacterId;
    Record->CartographerLayoutSeed = LayoutSeed;
    Record->RescueOrigins.Add(TEXT("Cartographer"), Expedition);
    TArray<uint8> Data;
    if (!FJsonSaveCodec::Encode(*Record, Data, OutError))
    {
        OutError = LOCTEXT("SerializeFailed", "未能保存救援，请再次和绘图师交谈。");
        return false;
    }

    // 写入要求目标尚不存在。两个进程或重复回执发生竞争时，读回首次已提交的图即可。
    if (!FVerifiedLocalSave::WriteJson(Slot, 0, Data, nullptr, OutError))
    {
        FText ReadError;
        if (ReadChart(Slot, Game.SelectedCharacterId, PreviousSeed, ReadError))
        {
            OutError = FText::GetEmpty();
            return true;
        }
        return false;
    }
    return true;
}

// 仅返回当前选中角色的营地服务，已占用但无法解码的档案通过 Error 与尚未救援区分。
const UExpeditionCampSave* ExpeditionCamp::ReadServices(const UMyGameInstance& Game, FText& Error)
{
    Error = FText::GetEmpty();
    FString Slot;
    if (!ResolveCampSlot(Game, Slot, Error) || !FVerifiedLocalSave::DoesSaveGameExist(Slot, 0))
    {
        return nullptr;
    }
    const auto* Record = Cast<UExpeditionCampSave>(FVerifiedLocalSave::LoadGameFromSlot(Slot, 0));
    if (!Record || Record->FormatVersion != 1 || Record->CharacterId != Game.SelectedCharacterId)
    {
        Error = LOCTEXT("InvalidServices", "无法读取该角色的营地解锁记录。");
        return nullptr;
    }
    return Record;
}

bool ExpeditionCamp::HasResident(const UMyGameInstance& Game, FName Resident, FText& Error, FGuid BeforeRun)
{
    return HasResident(ReadServices(Game, Error), Resident, BeforeRun);
}

// 营地引导复用相同的旧档兼容规则，已读快照不再触发磁盘访问。
bool ExpeditionCamp::HasResident(const UExpeditionCampSave* Record, FName Resident, FGuid BeforeRun)
{
    if (!Record)
    {
        return false;
    }
    const FGuid* Origin = Record->RescueOrigins.Find(Resident);
    return (Origin || Resident == TEXT("Cartographer")) && (!BeforeRun.IsValid() || !Origin || *Origin != BeforeRun);
}

// 先核对磁盘上的归属，再运行服务变更。已有档案出现并发更新时拒绝覆盖。
bool ExpeditionCamp::UpdateResidentServices(const UMyGameInstance& Game,
    TFunctionRef<bool(UExpeditionCampSave&, FText&)> Change, FText& Error)
{
    Error = FText::GetEmpty();
    FString Slot;
    if (!ResolveCampSlot(Game, Slot, Error))
    {
        return false;
    }
    TArray<uint8> Original;
    auto* Record = FVerifiedLocalSave::LoadDataFromSlot(Original, Slot, 0)
                       ? Cast<UExpeditionCampSave>(FJsonSaveCodec::Decode(Original))
                       : nullptr;
    if (!Record || Record->FormatVersion != 1 || Record->CharacterId != Game.SelectedCharacterId)
    {
        Error = LOCTEXT("NoCamp", "请先找回绘图师并确认当前角色的营地记录。");
        return false;
    }
    if (!Change(*Record, Error))
    {
        return false;
    }
    TArray<uint8> Bytes;
    if (!FJsonSaveCodec::Encode(*Record, Bytes, Error))
    {
        Error = LOCTEXT("ServiceWrite", "无法保存营地服务。");
        return false;
    }
    return Original == Bytes || FVerifiedLocalSave::WriteJson(Slot, 0, Bytes, &Original, Error);
}

bool ExpeditionCamp::RecordRescue(const UMyGameInstance& Game, FName Resident, FGuid Expedition, FText& Error)
{
    return UpdateResidentServices(Game, [&](UExpeditionCampSave& Record, FText& Failure)
    {
        if (!Expedition.IsValid() || (Resident != TEXT("Smith") && Resident != TEXT("RuneTutor")))
        {
            Failure = LOCTEXT("InvalidResident", "无法识别救援授权。");
            return false;
        }
        if (Record.RescueOrigins.Contains(Resident))
        {
            return true;
        }
        const FName Required = Resident == TEXT("Smith") ? TEXT("Cartographer") : TEXT("Smith");
        const FGuid* Origin = Record.RescueOrigins.Find(Required);
        if ((!Origin && Required != TEXT("Cartographer")) || (Origin && *Origin == Expedition))
        {
            Failure = LOCTEXT("PriorQuest", "请先在较早的远征中完成前置居民的救援。");
            return false;
        }
        Record.RescueOrigins.Add(Resident, Expedition);
        return true;
    }, Error);
}

bool ExpeditionCamp::DeliverResidents(const UMyGameInstance& Game, FGuid Expedition, FGuid CharacterId,
                                      int32 SurveySeed, const TArray<FName>& Residents, FText& Error)
{
    if (Residents.IsEmpty())
    {
        return true;
    }
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(CharacterId, Error);
    if (!Ticket || Ticket->Expedition != Expedition || Game.SelectedCharacterId != CharacterId)
    {
        Error = LOCTEXT("WrongRecipient", "请使用原来参与救援的角色。");
        return false;
    }
    for (const FName& Resident : Residents)
    {
        const bool bSaved = Resident == TEXT("Cartographer")
                                ? RecordCartographerRescue(Game, SurveySeed, Error, Expedition)
                                : RecordRescue(Game, Resident, Expedition, Error);
        if (!bSaved)
        {
            return false;
        }
    }
    return true;
}

#undef LOCTEXT_NAMESPACE
