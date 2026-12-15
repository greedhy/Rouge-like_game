// 调用链：房间子系统创建旅行 URL → 生成器在 BeginPlay 读取 → 布局与人数一次性发布。
#include "Roguelike/ExpeditionDeparture.h"
#include "Engine/EngineBaseTypes.h"
#include "Engine/World.h"

namespace
{
    /** URL 是文本边界。拒绝空值、超出 int32 的值及尾随字符，避免错误参数降级为种子 0。 */
    bool ReadDecimal(const TCHAR* Text, int32& Out)
    {
        if (!Text || !*Text || (*Text != TEXT('-') && !FChar::IsDigit(*Text)))
        {
            return false;
        }
        TCHAR* End = nullptr;
        const int64 Parsed = FCString::Strtoi64(Text, &End, 10);
        if (End == Text || *End || Parsed < MIN_int32 || Parsed > MAX_int32)
        {
            return false;
        }
        Out = static_cast<int32>(Parsed);
        return true;
    }
} // namespace

FString ExpeditionDeparture::MakeOptions(int32 PartySize, TOptional<int32> ChartSeed, FGuid ExpeditionId, int32 Floor,
                                         bool bResume, bool bVeteranBounty)
{
    const int32 Seed = ChartSeed.IsSet() ? ChartSeed.GetValue() : static_cast<int32>(FGuid::NewGuid().A & MAX_int32);
    if (!ExpeditionId.IsValid())
    {
        ExpeditionId = FGuid::NewGuid();
    }
    return FString::Printf(
        TEXT("ArrivalGroup=RG_Entrance?ExpeditionSeed=%d?ExpeditionPlayers=%d?ExpeditionId=%s?ExpeditionFloor=%d%s%s"),
        Seed, PartySize, *ExpeditionId.ToString(EGuidFormats::Digits), Floor,
        bResume || Floor > 1 ? TEXT("?ResumeExpedition") : TEXT(""), bVeteranBounty ? TEXT("?VeteranBounty") : TEXT(""));
}

FGuid ExpeditionDeparture::GetExpeditionId(const UWorld* World)
{
    FGuid Id;
    if (World && UWorld::RemovePIEPrefix(World->GetOutermost()->GetName()) == MapPackage)
    {
        FGuid::ParseExact(World->URL.GetOption(TEXT("ExpeditionId="), TEXT("")), EGuidFormats::Digits, Id);
    }
    return Id;
}

bool ExpeditionDeparture::ReadOptions(const FURL& URL, int32& Seed, int32& ExpectedPlayers)
{
    if (!URL.HasOption(TEXT("ExpeditionSeed")) && !URL.HasOption(TEXT("ExpeditionPlayers")))
    {
        return true;
    }
    int32 TravelSeed = 0;
    int32 PartySize = 0;
    if (!ReadDecimal(URL.GetOption(TEXT("ExpeditionSeed="), nullptr), TravelSeed) ||
        !ReadDecimal(URL.GetOption(TEXT("ExpeditionPlayers="), nullptr), PartySize) || PartySize < 1 ||
        PartySize > MaxPartySize)
    {
        return false;
    }
    Seed = TravelSeed;
    ExpectedPlayers = PartySize;
    return true;
}
