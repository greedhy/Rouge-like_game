// 本机种子原子创建后重读。网络只传绑定本次远征和角色的摘要，重新连接不依赖 NULL 的临时 ID。
#include "Roguelike/ExpeditionMemberIdentity.h"
#include "Backpack/InventorySaveLock.h"
#include "Game/LoadScreenSaveGame.h"
#include "Game/MyGameInstance.h"
#include "Game/VerifiedLocalSave.h"
#include "Hash/Blake3.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Kismet/GameplayStatics.h"
#include "Roguelike/ExpeditionSession.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#include <bcrypt.h>
#endif

namespace
{
    constexpr int32 SeedBytes = 32;

    // 凭据是单独的二进制文件，不能回退到同名 JSON。
    FString CredentialSlot(FGuid Character)
    {
        return TEXT("ExpeditionCharacterKey_") + Character.ToString(EGuidFormats::Digits);
    }

    // 正式入场与只读检查使用相同的角色、局号和域名，不向调用方暴露原始密钥。
    FString DeriveProof(const TArray<uint8>& Seed, FGuid Character, FGuid Run)
    {
        const FString Scope = TEXT("test25d/expedition/member/v1/") + Run.ToString(EGuidFormats::Digits) + TEXT("/") +
                              Character.ToString(EGuidFormats::Digits);
        FTCHARToUTF8 Utf8(*Scope);
        FBlake3 Hash;
        Hash.Update(Seed.GetData(), Seed.Num());
        Hash.Update(Utf8.Get(), Utf8.Length());
        const FBlake3Hash Digest = Hash.Finalize();
        return BytesToHex(Digest.GetBytes(), sizeof(Digest.GetBytes()));
    }

    bool RejectIdentity(FText& Error, const TCHAR* Message)
    {
        Error = FText::FromString(Message);
        return false;
    }

    /** 只创建缺失文件。两个进程同刻进入时以磁盘上唯一成功提交的值为准。 */
    bool LoadSeed(FGuid Character, TArray<uint8>& Seed, FText& Error, ExpeditionMemberIdentity::EProofAccess Access)
    {
        const FString Slot = CredentialSlot(Character);
        if (!UGameplayStatics::DoesSaveGameExist(Slot, 0))
        {
            if (Access == ExpeditionMemberIdentity::EProofAccess::ExistingOrLegacy)
            {
                // 没有密钥的旧局返回空凭据。已登记局级凭据的新日志始终拒绝空值。
                Seed.Reset();
                Error = FText::GetEmpty();
                return true;
            }
#if PLATFORM_WINDOWS
            TArray<uint8> Candidate;
            Candidate.SetNumUninitialized(SeedBytes);
            if (::BCryptGenRandom(nullptr, Candidate.GetData(), SeedBytes, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
            {
                return RejectIdentity(Error, TEXT("本机无法生成角色远征凭据。"));
            }
            if (!FVerifiedLocalSave::Write(Slot, 0, Candidate, nullptr, Error) && !UGameplayStatics::DoesSaveGameExist(Slot, 0))
            {
                return false;
            }
#else
            return RejectIdentity(Error, TEXT("当前平台无法创建本机远征凭据。"));
#endif
        }
        if (!UGameplayStatics::LoadDataFromSlot(Seed, Slot, 0) || Seed.Num() != SeedBytes)
        {
            return RejectIdentity(Error, TEXT("本机角色远征凭据无法读取，请恢复此角色原来的凭据备份。"));
        }
        Error = FText::GetEmpty();
        return true;
    }
} // namespace

// 核验选角档后才允许读取独立的二进制密钥。密钥不进入角色 JSON，也不会通过网络传输。
bool ExpeditionMemberIdentity::MakeProof(const UMyGameInstance& Game, FGuid Run, FString& Out, FText& Error,
                                         EProofAccess Access)
{
    Out.Reset();
    const FGuid Character = Game.SelectedCharacterId;
    if (!Run.IsValid() || !Character.IsValid())
    {
        return RejectIdentity(Error, TEXT("请先选择有效的角色与远征。"));
    }
    FSystemWideCriticalSection Guard(InventorySaveLock::CharacterInventory(Character));
    const auto* Profile = Guard.IsValid()
                              ? Cast<ULoadScreenSaveGame>(
                                    FVerifiedLocalSave::LoadGameFromSlot(Game.LoadSlotName, Game.LoadSlotIndex))
                              : nullptr;
    if (!Profile || Profile->SaveSlotStatus != Taken || Profile->CharacterId != Character)
    {
        return RejectIdentity(Error, TEXT("无法核验所选角色的本机存档。"));
    }
    TArray<uint8> Seed;
    if (!LoadSeed(Character, Seed, Error, Access))
    {
        return false;
    }
    if (!Seed.IsEmpty())
    {
        Out = DeriveProof(Seed, Character, Run);
    }
    return true;
}

// 本地文件缺失不可补造，否则会让缺少凭据的问题变成身份冲突。没有房主记录时无法证明归属。
ExpeditionMemberIdentity::ECredentialCheck ExpeditionMemberIdentity::InspectCredential(FGuid Character, FGuid Run,
                                                                                       const FString& ExpectedProof)
{
    const FString Slot = CredentialSlot(Character);
    if (!Character.IsValid() || !UGameplayStatics::DoesSaveGameExist(Slot, 0))
    {
        return ECredentialCheck::Missing;
    }
    const FString Path = FPaths::ProjectSavedDir() / TEXT("SaveGames") / (Slot + TEXT(".sav"));
    TArray<uint8> Seed;
    if (IFileManager::Get().FileSize(*Path) != SeedBytes || !UGameplayStatics::LoadDataFromSlot(Seed, Slot, 0) ||
        Seed.Num() != SeedBytes)
    {
        return ECredentialCheck::Unreadable;
    }
    if (!Run.IsValid() || ExpectedProof.IsEmpty())
    {
        return ECredentialCheck::LocalOnly;
    }
    return DeriveProof(Seed, Character, Run).Equals(ExpectedProof, ESearchCase::CaseSensitive)
               ? ECredentialCheck::Match
               : ECredentialCheck::Mismatch;
}

bool ExpeditionMemberIdentity::IsProof(const FString& Proof)
{
    if (Proof.Len() != 64)
    {
        return false;
    }
    for (const TCHAR Ch : Proof)
    {
        if (!((Ch >= '0' && Ch <= '9') || (Ch >= 'A' && Ch <= 'F')))
        {
            return false;
        }
    }
    return true;
}

bool ExpeditionMemberIdentity::Matches(const FExpeditionMemberRecord& Member, const FString& Proof,
                                       const FString& NetworkId, bool bVerifiedLegacyHost)
{
    if (!Member.MemberProof.IsEmpty())
    {
        return IsProof(Proof) && Member.MemberProof.Equals(Proof, ESearchCase::CaseSensitive);
    }
    return bVerifiedLegacyHost || (!NetworkId.IsEmpty() && Member.NetworkIdentity == NetworkId);
}

bool ExpeditionMemberIdentity::HasLocalHostTicket(const UMyGameInstance& Game, FGuid Character, FGuid Run)
{
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(Character, Error);
    return Game.SelectedCharacterId == Character && Ticket && !Ticket->bClosed && Ticket->bHost && Ticket->Expedition == Run;
}

bool ExpeditionMemberIdentity::CheckLocalHost(const UMyGameInstance& Game, const UExpeditionJournal& Journal, FText& Error)
{
    const auto* Member = Journal.Members.FindByPredicate([&](const FExpeditionMemberRecord& Row)
    {
        return Row.Character == Game.SelectedCharacterId;
    });
    const bool bLocalTicket = HasLocalHostTicket(Game, Game.SelectedCharacterId, Journal.Expedition);
    if (!Member)
    {
        return (bLocalTicket && Journal.Floor.Revision == 0) || RejectIdentity(Error, TEXT("此角色未登记为该远征成员。"));
    }
    FString Proof;
    if (!Member->MemberProof.IsEmpty() && !MakeProof(Game, Journal.Expedition, Proof, Error))
    {
        return false;
    }
    const auto* Controller = Game.GetFirstLocalPlayerController();
    const FString Id = Controller ? UExpeditionSessionSubsystem::GetMemberNetworkIdentity(*Controller) : FString{};
    return Matches(*Member, Proof, Id, bLocalTicket) || RejectIdentity(Error, TEXT("本机角色与原房主登记的凭据不符。"));
}
