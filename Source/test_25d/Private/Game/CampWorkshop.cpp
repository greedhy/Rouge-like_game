// 营地菜单 → 验证角色、锻造师及样品目录 → 按实例预览/消耗 → 同档原子提交。
#include "Game/CampWorkshop.h"
#include "Game/CharacterInventoryStore.h"
#include "Game/ExpeditionCamp.h"
#include "Game/MyGameInstance.h"
#include "Backpack/ItemDefinition.h"
#include "Backpack/BackpackPersistence.h"
#include "Backpack/InventorySaveLock.h"
#include "Equipment/EquipmentGenerator.h"
#include "Equipment/UniqueEquipmentGameplayEffect.h"
#include "Roguelike/ExpeditionRecovery.h"
#include "Engine/World.h"
#include "Online/RoomLobby.h"
#include "Online/RoomSubsystem.h"

// 居民兑换、样品学习和实际制作共用准入条件，固定暗金不能作为普通样品流通。
bool CampWorkshop::IsForgeDefinition(const FBackpackItemDefEntry* Def)
{
    return Def && Def->bEquippable && Def->bRandomizedEquipment && !Def->bStackable &&
           !Def->GenerationProfile.IsNone() &&
           (!Def->EquipEffect || !Def->EquipEffect->IsChildOf(UUniqueEquipmentGameplayEffect::StaticClass()));
}

namespace
{
    bool RefuseWorkshop(FText& Error, const TCHAR* Reason)
    {
        Error = FText::FromString(Reason);
        return false;
    }

    const UBackpackItemDefinitions* ReadCatalog()
    {
        return LoadObject<UBackpackItemDefinitions>(nullptr,
            TEXT("/Game/BluePrints/DA/DA_BackpackItemDefinitions.DA_BackpackItemDefinitions"));
    }

    bool CanUseForge(const UMyGameInstance& Game, FText& Error)
    {
        const auto* World = Game.GetWorld();
        if (!World)
        {
            return RefuseWorkshop(Error, TEXT("无法读取当前营地。"));
        }
        if (World->GetNetMode() != NM_Standalone)
        {
            // 联机营地只操作访问者本机选中的角色档。远征内背包仍走权威组件。
            const auto* Rooms = Game.GetSubsystem<URoomSubsystem>();
            const auto* Lobby = World->GetGameState<ARoomLobbyGameState>();
            const auto* Visitor = Cast<ARoomLobbyController>(Game.GetFirstLocalPlayerController());
            if (!Rooms || Rooms->State != ERoomFlowState::InLobby || !Lobby || Lobby->bStarting ||
                !Visitor || !Visitor->IsLocalController() || !Visitor->PlayerState ||
                !Lobby->PlayerArray.Contains(Visitor->PlayerState))
            {
                return RefuseWorkshop(Error, TEXT("请在营地整备期间使用工房。"));
            }
            if (Lobby->IsMemberReady(Visitor->PlayerState))
            {
                return RefuseWorkshop(Error, TEXT("请先在大厅取消准备，再修改带入装备。"));
            }
        }
        if (!ExpeditionCamp::HasResident(Game, TEXT("Smith"), Error))
        {
            return !Error.IsEmpty() ? false : RefuseWorkshop(Error, TEXT("先找回绘图师，在之后的远征清完精英房，再前往休整房救出锻造师。"));
        }
        return FExpeditionRecovery::IsCharacterFree(Game.SelectedCharacterId, Error);
    }

    FBackpackSnapshotSlot* FindMaterial(const UBackpackItemDefinitions& Catalog, FBackpackSnapshot& Bag, FGuid Id)
    {
        return Bag.Slots.FindByPredicate([&](const FBackpackSnapshotSlot& Entry)
        {
            const auto* Def = Catalog.FindDefinition(Entry.ItemDefinitionId);
            return Id.IsValid() && Entry.ItemInstanceId == Id && Entry.Quantity == 1 && CampWorkshop::IsForgeDefinition(Def) &&
                   FEquipmentGenerator::ValidateForDefinition(Def, Entry.RollData);
        });
    }
}

bool CampWorkshop::ReadForge(const UMyGameInstance& Game, FCampForgeView& Out, FText& Error)
{
    Out = {};
    FBackpackSnapshot Bag;
    FPrimaryAssetId PaidPattern;
    if (!CanUseForge(Game, Error) || !FCharacterInventoryStore::Load(Game, Bag, Out.Generation, Error,
                                                                     nullptr, nullptr, nullptr, &PaidPattern))
    {
        return false;
    }
    const auto* Camp = ExpeditionCamp::ReadServices(Game, Error);
    const auto* Catalog = ReadCatalog();
    if (!Camp || !Catalog)
    {
        return RefuseWorkshop(Error, TEXT("无法读取角色图样或装备目录。"));
    }
    for (int32 Index = 0; Index < Bag.Slots.Num(); ++Index)
    {
        const auto& Entry = Bag.Slots[Index];
        const auto* Def = Catalog->FindDefinition(Entry.ItemDefinitionId);
        if (Entry.Quantity == 1 && IsForgeDefinition(Def) && FEquipmentGenerator::ValidateForDefinition(Def, Entry.RollData))
        {
            const FText Name = FEquipmentGenerator::MakeDisplayName(Def->DisplayName, Entry.RollData);
            Out.Materials.Add({Entry.ItemInstanceId, Entry.ItemDefinitionId,
                               FString::Printf(TEXT("格 %d · %s"), Index + 1, *Name.ToString())});
        }
    }
    // 免费登记来自居民档，印记兑换来自角色档。合并显示，避免消费时分两次写入。
    auto KnownPatterns = Camp->SmithPatterns;
    if (PaidPattern.IsValid())
    {
        KnownPatterns.AddUnique(PaidPattern);
    }
    for (const auto& Id : KnownPatterns)
    {
        const auto* Def = Catalog->FindDefinition(Id);
        if (IsForgeDefinition(Def))
        {
            Out.Patterns.Add(Id);
            Out.PatternNames.Add(Def->DisplayName.ToString());
        }
    }
    return true;
}

bool CampWorkshop::LearnPattern(const UMyGameInstance& Game, FGuid Sample, int64 Generation, FText& Error)
{
    // 免费登记写居民档，付费登记写角色档。两条路径共享角色锁，避免并发扣除刚学会的图样费用。
    FSystemWideCriticalSection Guard(InventorySaveLock::CharacterInventory(Game.SelectedCharacterId));
    if (!Guard.IsValid())
    {
        return RefuseWorkshop(Error, TEXT("角色正在整备或出征，请稍后再登记图样。"));
    }
    FCampForgeView View;
    if (!ReadForge(Game, View, Error))
    {
        return false;
    }
    const auto* Material = View.Materials.FindByPredicate([Sample](const FCampForgeItem& Item) { return Item.Instance == Sample; });
    if (!Material || View.Generation != Generation)
    {
        return RefuseWorkshop(Error, TEXT("样品已改变，请重新查看工房。"));
    }
    if (View.Patterns.Contains(Material->Definition))
    {
        return true;
    }
    return ExpeditionCamp::UpdateResidentServices(Game, [&](UExpeditionCampSave& Record, FText&)
    {
        Record.SmithPatterns.AddUnique(Material->Definition);
        return true;
    }, Error);
}

bool CampWorkshop::Craft(const UMyGameInstance& Game, FPrimaryAssetId Pattern, FGuid First, FGuid Second,
                         int64 Generation, FText& Error)
{
    int64 Actual = 0;
    FBackpackSnapshot Bag;
    FPrimaryAssetId PaidPattern;
    if (!CanUseForge(Game, Error) || !FCharacterInventoryStore::Load(Game, Bag, Actual, Error,
                                                                     nullptr, nullptr, nullptr, &PaidPattern))
    {
        return false;
    }
    const auto* Catalog = ReadCatalog();
    const auto* Camp = ExpeditionCamp::ReadServices(Game, Error);
    const auto* Def = Catalog ? Catalog->FindDefinition(Pattern) : nullptr;
    if (Actual != Generation || Bag.Revision == MAX_int32 || !Camp ||
        (PaidPattern != Pattern && !Camp->SmithPatterns.Contains(Pattern)) ||
        !IsForgeDefinition(Def) || First == Second)
    {
        return RefuseWorkshop(Error, TEXT("请核对已学图样，以及两件不同的未装备普通样品。"));
    }
    auto* A = FindMaterial(*Catalog, Bag, First);
    auto* B = FindMaterial(*Catalog, Bag, Second);
    if (!A || !B)
    {
        return RefuseWorkshop(Error, TEXT("材料已发生变化，请重新选择。"));
    }
    const FGuid NewId = FGuid::NewGuid();
    FEquipmentRollData Roll;
    FString Diagnostic;
    const int32 Level = FMath::Max(1, FMath::Min(A->RollData.ItemLevel, B->RollData.ItemLevel));
    if (!FEquipmentGenerator::Generate(*Catalog, *Def, Level, GetTypeHash(NewId), Roll, Diagnostic))
    {
        Error = FText::FromString(Diagnostic);
        return false;
    }
    A->Clear();
    A->ItemDefinitionId = Pattern;
    A->ItemInstanceId = NewId;
    A->RollData = MoveTemp(Roll);
    A->Quantity = 1;
    B->Clear();
    ++Bag.Revision;
    return FCharacterInventoryStore::Save(Game, Bag, Generation, Actual, Error);
}

TConstArrayView<FCampBuildGuide> CampWorkshop::BuildGuides()
{
    static const FCampBuildGuide Entries[] = {
        {TEXT("FireBoltChain"), EPlayerProfession::Mage, TEXT("逐跳火球"),
         TEXT("学会并装备火球术。安装逐跳后，用原技能键命中一个敌人，弹体可短暂延迟后追击附近敌人，每条最多 3 枚。")},
        {TEXT("WaterBolt"), EPlayerProfession::Mage, TEXT("潮汐弹"),
         TEXT("学会并装备火球术，在休整房安装潮汐弹。命中先让敌人潮湿，队友用冰击追击即可冻结。也可以等敌人冻僵后用水弹收尾。")},
        {TEXT("IceBolt"), EPlayerProfession::Mage, TEXT("凝霜弹"),
         TEXT("学会并装备火球术，在休整房安装凝霜弹。命中使敌人冻僵，降低移动与攻击速度。再命中冻僵或潮湿敌人可将其冻结，短暂停止其行动。")},
        {TEXT("SwordShield"), EPlayerProfession::Stander, TEXT("剑盾反击"),
         TEXT("在休整房兑换剑盾，从背包装备。用格挡招式迎击敌人的近战，再接普通攻击；成功撤离可带回这件剑盾。")},
        {TEXT("Hammer"), EPlayerProfession::Stander, TEXT("战锤环击"),
         TEXT("在休整房兑换战锤，从背包装备。被敌群包围时使用战锤环击，对身边敌人造成范围打击；成功撤离可带回战锤。")}
    };
    return MakeArrayView(Entries);
}

const FCampBuildGuide* CampWorkshop::FindBuild(EPlayerProfession Profession, FName Id)
{
    for (const auto& Build : BuildGuides())
    {
        if (Build.Profession == Profession && Build.Id == Id)
        {
            return &Build;
        }
    }
    return nullptr;
}

FName CampWorkshop::ReadTrackedBuild(const UExpeditionCampSave* Record, EPlayerProfession Profession)
{
    if (!Record || !Record->RescueOrigins.Contains(TEXT("RuneTutor")))
    {
        return NAME_None;
    }
    const FName Id = Record->TrackedBuild.IsNone() && Record->bTrackFireBoltChain ?
                     FName(TEXT("FireBoltChain")) : Record->TrackedBuild;
    return FindBuild(Profession, Id) ? Id : NAME_None;
}

bool CampWorkshop::TrackBuild(const UMyGameInstance& Game, FName Previous, FName Desired, FText& Error)
{
    const auto Profession = Game.GetSelectedProfession();
    if (Profession == EPlayerProfession::Unselected || (!Desired.IsNone() && !FindBuild(Profession, Desired)))
    {
        return RefuseWorkshop(Error, TEXT("请先选择本角色可以使用的路线。"));
    }
    return ExpeditionCamp::UpdateResidentServices(Game, [&](UExpeditionCampSave& Record, FText& Failure)
    {
        if (!Record.RescueOrigins.Contains(TEXT("RuneTutor")))
        {
            return RefuseWorkshop(Failure, TEXT("找回符文导师后可以收藏改装。"));
        }
        if (ReadTrackedBuild(&Record, Profession) != Previous)
        {
            return RefuseWorkshop(Failure, TEXT("追踪目标已改变，请重新打开符文导师手册。"));
        }
        Record.TrackedBuild = Desired;
        Record.bTrackFireBoltChain = Desired == TEXT("FireBoltChain");
        return true;
    }, Error);
}

bool CampWorkshop::TrackChain(const UMyGameInstance& Game, bool bTrack, FText& Error)
{
    const auto* Record = ExpeditionCamp::ReadServices(Game, Error);
    if (!Error.IsEmpty())
    {
        return false;
    }
    const FName Current = ReadTrackedBuild(Record, Game.GetSelectedProfession());
    // 旧调用者的“取消逐跳”不会取消后来选中的另一条路线。
    const FName Chain(TEXT("FireBoltChain"));
    const FName Desired = bTrack ? Chain : (Current == Chain ? NAME_None : Current);
    return TrackBuild(Game, Current, Desired, Error);
}
