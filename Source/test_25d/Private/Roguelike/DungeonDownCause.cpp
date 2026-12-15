// Actor GE / Mass 实体 / 守关脉冲或地表 → 实际致命的生命伤害 → 倒地 HUD、安全点和终局战报。
#include "Roguelike/DungeonDownCause.h"
#include "AbilitySystem/MyAttributeSet.h"
#include "Character/EnemyCharacter.h"
#include "MyAbilityTypes.h"
#include "MyGameplayTags.h"
#include "Roguelike/DungeonPlayerCharacter.h"
#include "Roguelike/DungeonRunController.h"
#include "Roguelike/DungeonRunDirector.h"
#include "Roguelike/ExpeditionGuideSettings.h"
#include "Terrain/TerrainSurface.h"
#include "Terrain/TerrainSurfaceConfig.h"

namespace
{
    /** 只翻译明确记录的伤害标签；多元素合并命中没有单一元素时不猜测。 */
    FString ElementLabel(const FGameplayTag Tag)
    {
        const auto& T = FMyGameplayTags::Get();
        const TPair<FGameplayTag, const TCHAR*> Labels[] = {
            {T.Damage_Fire, TEXT("火焰")},    {T.Damage_Ice, TEXT("冰霜")},     {T.Damage_Water, TEXT("水")},
            {T.Damage_Thunder, TEXT("雷电")}, {T.Damage_Physics, TEXT("物理")}, {T.Damage_Magic, TEXT("魔法")},
            {T.Damage_Pure, TEXT("纯粹")}};
        for (const auto& Entry : Labels)
        {
            if (Tag.IsValid() && Entry.Key == Tag)
            {
                return Entry.Value;
            }
        }
        return {};
    }

    /** 资产路径严格对应实际命中来源，派生敌人可以沿父类复用正式名称。 */
    FString EnemyLabel(const AEnemyCharacter& Enemy)
    {
        const auto& Names = GetDefault<UExpeditionGuideSettings>()->DamageSourceNames;
        for (const UClass* Type = Enemy.GetClass(); Type; Type = Type->GetSuperClass())
        {
            if (const auto* Name = Names.Find(FName(*Type->GetPathName())))
            {
                return *Name;
            }
        }
        return TEXT("敌人");
    }
} // namespace

FString DungeonDownCause::DescribeHit(const FEffectProperties& Props, bool bPeriodic)
{
    const auto* Context = FMyGameplayEffectContext::GetMutable(Props.EffectContextHandle);
    const auto* MassType = Context ? Context->ExpeditionMassAttackerType.Get() : nullptr;
    const auto* Terrain = Cast<ATerrainSurface>(Props.EffectContextHandle.GetEffectCauser());
    const auto* Enemy = Cast<AEnemyCharacter>(Props.SourceAvatarActor);
    if (MassType)
    {
        const auto* Name =
            GetDefault<UExpeditionGuideSettings>()->DamageSourceNames.Find(FName(*MassType->GetPathName()));
        return FString(Name ? **Name : TEXT("近战怪物")) + TEXT(" · 物理近战");
    }
    if (Terrain && Terrain->Config)
    {
        if (Terrain->Config->SurfaceType == ETerrainSurfaceType::Lava)
        {
            return TEXT("熔岩地面 · 持续灼伤");
        }
        if (Terrain->Config->SurfaceType == ETerrainSurfaceType::Toxic)
        {
            return TEXT("剧毒地面 · 持续毒伤");
        }
    }
    FString Result = Enemy ? EnemyLabel(*Enemy) : FString{};
    if (Context && Context->bExpeditionGuardianPulse)
    {
        return Result.IsEmpty() ? TEXT("守关脉冲") : Result + TEXT(" · 守关脉冲");
    }
    FGameplayTag Damage;
    if (Context)
    {
        // 周期效果的 DamageType 在施加持续状态时明确记录；即时伤害另读执行计算写的标签。
        Damage = bPeriodic && Context->GetDamageType() ? *Context->GetDamageType() : Context->DirectDamageType;
    }
    const FString Element = ElementLabel(Damage);
    if (Result.IsEmpty())
    {
        Result = TEXT("来源未识别");
    }
    Result += TEXT(" · ") + Element + (bPeriodic ? TEXT("持续伤害") : TEXT("命中伤害"));
    return Result;
}

void DungeonDownCause::Record(ADungeonRunDirector& Director, ADungeonPlayerCharacter& Player, const FString& Cause)
{
    auto* PC = Cast<ADungeonRunController>(Player.GetController());
    if (!Director.HasAuthority() || !Player.IsDungeonDowned() || !PC || PC->GetPawn() != &Player ||
        Director.GetWorld() != Player.GetWorld() || !Director.RunId.IsValid() || PC->RunView.RunId != Director.RunId)
    {
        return;
    }
    FString Location = FString::Printf(TEXT("第 %d 层"), Director.ExpeditionFloor);
    const int32 Index = Director.GetRoomIndex(Player.GetActorLocation());
    if (Director.Rooms.IsValidIndex(Index))
    {
        const auto& Room = Director.Rooms[Index];
        const auto* Note = GetDefault<UExpeditionGuideSettings>()->FindRoomNote(Room.Role);
        Location +=
            FString::Printf(TEXT(" · %s %s"), Note ? *Note->Label.ToString() : TEXT("房间"), *Room.RoomId.ToString());
    }
    PC->RunView.LastDown = Location + TEXT(" · ") + Cause;
    PC->ForceNetUpdate();
}
