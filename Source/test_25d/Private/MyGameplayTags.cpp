// 调用链：模块注册原生标签 → 懒构建只读快照 → GAS 伤害、输入、表现与存档。
#include "MyGameplayTags.h"
#include "NativeGameplayTags.h"

namespace
{
    // 由引擎在模块加载时登记。资产反序列化和编辑器重载使用同一原生来源。
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Primary_Strength, "Attributes.Primary.Strength");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Primary_Intelligence, "Attributes.Primary.Intelligence");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Primary_Resilience, "Attributes.Primary.Resilience");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Primary_Vigor, "Attributes.Primary.Vigor");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_Armor, "Attributes.Secondary.Armor");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_MaxHealth, "Attributes.Secondary.MaxHealth");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_MaxMana, "Attributes.Secondary.MaxMana");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_ArmorPene, "Attributes.Secondary.ArmorPene");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_BlockChance, "Attributes.Secondary.BlockChance");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_CriticalHitChance, "Attributes.Secondary.CriticalHitChance");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_CriticalHitDamage, "Attributes.Secondary.CriticalHitDamage");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_CriticalHitResistence, "Attributes.Secondary.CriticalHitResistence");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_HealthRegeneration, "Attributes.Secondary.HealthRegeneration");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Secondary_ManaRegeneration, "Attributes.Secondary.ManaRegeneration");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Meta_IncomingXP, "Attributes.Meta.IncomingXP");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Resistance_Fire, "Attributes.Resistance.Fire");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Resistance_Water, "Attributes.Resistance.Water");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Resistance_Thunder, "Attributes.Resistance.Thunder");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Resistance_Magic, "Attributes.Resistance.Magic");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Resistance_Physics, "Attributes.Resistance.Physics");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Attributes_Resistance_Pure, "Attributes.Resistance.Pure");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_LMB, "InputTag.LMB");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_RMB, "InputTag.RMB");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_1, "InputTag.1");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_2, "InputTag.2");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_3, "InputTag.3");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_4, "InputTag.4");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_Backpack, "InputTag.Backpack");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_Pickup, "InputTag.Pickup");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_Dodge, "InputTag.Dodge");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_DeveloperRecipe, "InputTag.DeveloperRecipe");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_Passive_1, "InputTag.Passive.1");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_InputTag_Passive_2, "InputTag.Passive.2");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage, "Damage");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Physics, "Damage.Physics");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Magic, "Damage.Magic");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Pure, "Damage.Pure");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Fire, "Damage.Fire");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Thunder, "Damage.Thunder");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Water, "Damage.Water");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Damage_Ice, "Damage.Ice");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Effects_HitReact, "Effects.HitReact");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_None, "Abilities.None");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Attack, "Abilities.Attack");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Summon, "Abilities.Summon");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_HitReact, "Abilities.HitReact");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Status_Locked, "Abilities.Status.Locked");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Status_Eligible, "Abilities.Status.Eligible");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Status_Unlocked, "Abilities.Status.Unlocked");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Status_Equipped, "Abilities.Status.Equipped");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Type_Offensive, "Abilities.Type.Offensive");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Type_Passive, "Abilities.Type.Passive");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Type_None, "Abilities.Type.None");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Passive_HaloOfProtection, "Abilities.Passive.HaloOfProtection");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Passive_LifeSiphon, "Abilities.Passive.LifeSiphon");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Passive_ManaSiphon, "Abilities.Passive.ManaSiphon");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Passive_OrbitingFireBolt, "Abilities.Passive.OrbitingFireBolt");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Passive_ListenForEvent, "Abilities.Passive.ListenForEvent");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Fire_FireBolt, "Abilities.Fire.FireBolt");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Fire_FireBlast, "Abilities.Fire.FireBlast");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Thunder_Electrocute, "Abilities.Thunder.Electrocute");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Arcane_ArcaneShards, "Abilities.Arcane.ArcaneShards");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Abilities_Arcane_ArcaneNova, "Abilities.Arcane.ArcaneNova");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Cooldown_Fire_FireBolt, "Cooldown.Fire.FireBolt");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Cooldown_Thunder_Electrocute, "Cooldown.Thunder.Electrocute");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Cooldown_Arcane_ArcaneShards, "Cooldown.Arcane.ArcaneShards");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Cooldown_Arcane_ArcaneNova, "Cooldown.Arcane.ArcaneNova");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Burn, "Debuff.Burn");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Stun, "Debuff.Stun");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Arcane, "Debuff.Arcane");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Physical, "Debuff.Physical");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Chance, "Debuff.Chance");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Damage, "Debuff.Damage");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Duration, "Debuff.Duration");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Debuff_Frequency, "Debuff.Frequency");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Player_Block_InputPressed, "Player.Block.InputPressed");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Player_Block_InputHeld, "Player.Block.InputHeld");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Player_Block_InputReleased, "Player.Block.InputReleased");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Player_Block_CursorTrace, "Player.Block.CursorTrace");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_CombatSocket_Weapon, "CombatSocket.Weapon");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_CombatSocket_RightHand, "CombatSocket.RightHand");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_CombatSocket_LeftHand, "CombatSocket.LeftHand");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_CombatSocket_Tail, "CombatSocket.Tail");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Montage_Attack_1, "Montage.Attack.1");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Montage_Attack_2, "Montage.Attack.2");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Montage_Attack_3, "Montage.Attack.3");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_Montage_Attack_4, "Montage.Attack.4");

    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_GameplayCue_FireBlast, "GameplayCue.FireBlast");
    UE_DEFINE_GAMEPLAY_TAG_STATIC(Native_GameplayCue_ArcaneNova, "GameplayCue.ArcaneNova");
} // namespace

const FMyGameplayTags& FMyGameplayTags::Get()
{
    static const FMyGameplayTags Snapshot = BuildTagSnapshot();
    return Snapshot;
}

FMyGameplayTags FMyGameplayTags::BuildTagSnapshot()
{
    FMyGameplayTags Snapshot;

    Snapshot.Attributes_Primary_Strength = Native_Attributes_Primary_Strength.GetTag();
    Snapshot.Attributes_Primary_Intelligence = Native_Attributes_Primary_Intelligence.GetTag();
    Snapshot.Attributes_Primary_Resilience = Native_Attributes_Primary_Resilience.GetTag();
    Snapshot.Attributes_Primary_Vigor = Native_Attributes_Primary_Vigor.GetTag();
    Snapshot.Attributes_Secondary_Armor = Native_Attributes_Secondary_Armor.GetTag();
    Snapshot.Attributes_Secondary_MaxHealth = Native_Attributes_Secondary_MaxHealth.GetTag();
    Snapshot.Attributes_Secondary_MaxMana = Native_Attributes_Secondary_MaxMana.GetTag();
    Snapshot.Attributes_Secondary_ArmorPene = Native_Attributes_Secondary_ArmorPene.GetTag();
    Snapshot.Attributes_Secondary_BlockChance = Native_Attributes_Secondary_BlockChance.GetTag();
    Snapshot.Attributes_Secondary_CriticalHitChance = Native_Attributes_Secondary_CriticalHitChance.GetTag();
    Snapshot.Attributes_Secondary_CriticalHitDamage = Native_Attributes_Secondary_CriticalHitDamage.GetTag();
    Snapshot.Attributes_Secondary_CriticalHitResistence = Native_Attributes_Secondary_CriticalHitResistence.GetTag();
    Snapshot.Attributes_Secondary_HealthRegeneration = Native_Attributes_Secondary_HealthRegeneration.GetTag();
    Snapshot.Attributes_Secondary_ManaRegeneration = Native_Attributes_Secondary_ManaRegeneration.GetTag();
    Snapshot.Attributes_Meta_IncomingXP = Native_Attributes_Meta_IncomingXP.GetTag();
    Snapshot.Attributes_Resistance_Fire = Native_Attributes_Resistance_Fire.GetTag();
    Snapshot.Attributes_Resistance_Water = Native_Attributes_Resistance_Water.GetTag();
    Snapshot.Attributes_Resistance_Thunder = Native_Attributes_Resistance_Thunder.GetTag();
    Snapshot.Attributes_Resistance_Magic = Native_Attributes_Resistance_Magic.GetTag();
    Snapshot.Attributes_Resistance_Physics = Native_Attributes_Resistance_Physics.GetTag();
    Snapshot.Attributes_Resistance_Pure = Native_Attributes_Resistance_Pure.GetTag();

    Snapshot.InputTag_LMB = Native_InputTag_LMB.GetTag();
    Snapshot.InputTag_RMB = Native_InputTag_RMB.GetTag();
    Snapshot.InputTag_1 = Native_InputTag_1.GetTag();
    Snapshot.InputTag_2 = Native_InputTag_2.GetTag();
    Snapshot.InputTag_3 = Native_InputTag_3.GetTag();
    Snapshot.InputTag_4 = Native_InputTag_4.GetTag();
    Snapshot.InputTag_Backpack = Native_InputTag_Backpack.GetTag();
    Snapshot.InputTag_Pickup = Native_InputTag_Pickup.GetTag();
    Snapshot.InputTag_Dodge = Native_InputTag_Dodge.GetTag();
    Snapshot.InputTag_DeveloperRecipe = Native_InputTag_DeveloperRecipe.GetTag();
    Snapshot.InputTag_Passive_1 = Native_InputTag_Passive_1.GetTag();
    Snapshot.InputTag_Passive_2 = Native_InputTag_Passive_2.GetTag();

    Snapshot.Damage = Native_Damage.GetTag();
    Snapshot.Damage_Physics = Native_Damage_Physics.GetTag();
    Snapshot.Damage_Magic = Native_Damage_Magic.GetTag();
    Snapshot.Damage_Pure = Native_Damage_Pure.GetTag();
    Snapshot.Damage_Fire = Native_Damage_Fire.GetTag();
    Snapshot.Damage_Thunder = Native_Damage_Thunder.GetTag();
    Snapshot.Damage_Water = Native_Damage_Water.GetTag();
    Snapshot.Damage_Ice = Native_Damage_Ice.GetTag();

    Snapshot.Effects_HitReact = Native_Effects_HitReact.GetTag();

    Snapshot.Abilities_None = Native_Abilities_None.GetTag();
    Snapshot.Abilities_Attack = Native_Abilities_Attack.GetTag();
    Snapshot.Abilities_Summon = Native_Abilities_Summon.GetTag();
    Snapshot.Abilities_HitReact = Native_Abilities_HitReact.GetTag();
    Snapshot.Abilities_Status_Locked = Native_Abilities_Status_Locked.GetTag();
    Snapshot.Abilities_Status_Eligible = Native_Abilities_Status_Eligible.GetTag();
    Snapshot.Abilities_Status_Unlocked = Native_Abilities_Status_Unlocked.GetTag();
    Snapshot.Abilities_Status_Equipped = Native_Abilities_Status_Equipped.GetTag();
    Snapshot.Abilities_Type_Offensive = Native_Abilities_Type_Offensive.GetTag();
    Snapshot.Abilities_Type_Passive = Native_Abilities_Type_Passive.GetTag();
    Snapshot.Abilities_Type_None = Native_Abilities_Type_None.GetTag();
    Snapshot.Abilities_Passive_HaloOfProtection = Native_Abilities_Passive_HaloOfProtection.GetTag();
    Snapshot.Abilities_Passive_LifeSiphon = Native_Abilities_Passive_LifeSiphon.GetTag();
    Snapshot.Abilities_Passive_ManaSiphon = Native_Abilities_Passive_ManaSiphon.GetTag();
    Snapshot.Abilities_Passive_OrbitingFireBolt = Native_Abilities_Passive_OrbitingFireBolt.GetTag();
    Snapshot.Abilities_Passive_ListenForEvent = Native_Abilities_Passive_ListenForEvent.GetTag();
    Snapshot.Abilities_Fire_FireBolt = Native_Abilities_Fire_FireBolt.GetTag();
    Snapshot.Abilities_Fire_FireBlast = Native_Abilities_Fire_FireBlast.GetTag();
    Snapshot.Abilities_Thunder_Electrocute = Native_Abilities_Thunder_Electrocute.GetTag();
    Snapshot.Abilities_Arcane_ArcaneShards = Native_Abilities_Arcane_ArcaneShards.GetTag();
    Snapshot.Abilities_Arcane_ArcaneNova = Native_Abilities_Arcane_ArcaneNova.GetTag();

    Snapshot.Cooldown_Fire_FireBolt = Native_Cooldown_Fire_FireBolt.GetTag();
    Snapshot.Cooldown_Thunder_Electrocute = Native_Cooldown_Thunder_Electrocute.GetTag();
    Snapshot.Cooldown_Arcane_ArcaneShards = Native_Cooldown_Arcane_ArcaneShards.GetTag();
    Snapshot.Cooldown_Arcane_ArcaneNova = Native_Cooldown_Arcane_ArcaneNova.GetTag();

    Snapshot.Debuff_Burn = Native_Debuff_Burn.GetTag();
    Snapshot.Debuff_Stun = Native_Debuff_Stun.GetTag();
    Snapshot.Debuff_Arcane = Native_Debuff_Arcane.GetTag();
    Snapshot.Debuff_Physical = Native_Debuff_Physical.GetTag();
    Snapshot.Debuff_Chance = Native_Debuff_Chance.GetTag();
    Snapshot.Debuff_Damage = Native_Debuff_Damage.GetTag();
    Snapshot.Debuff_Duration = Native_Debuff_Duration.GetTag();
    Snapshot.Debuff_Frequency = Native_Debuff_Frequency.GetTag();

    Snapshot.Player_Block_InputPressed = Native_Player_Block_InputPressed.GetTag();
    Snapshot.Player_Block_InputHeld = Native_Player_Block_InputHeld.GetTag();
    Snapshot.Player_Block_InputReleased = Native_Player_Block_InputReleased.GetTag();
    Snapshot.Player_Block_CursorTrace = Native_Player_Block_CursorTrace.GetTag();

    Snapshot.CombatSocket_Weapon = Native_CombatSocket_Weapon.GetTag();
    Snapshot.CombatSocket_RightHand = Native_CombatSocket_RightHand.GetTag();
    Snapshot.CombatSocket_LeftHand = Native_CombatSocket_LeftHand.GetTag();
    Snapshot.CombatSocket_Tail = Native_CombatSocket_Tail.GetTag();

    Snapshot.Montage_Attack_1 = Native_Montage_Attack_1.GetTag();
    Snapshot.Montage_Attack_2 = Native_Montage_Attack_2.GetTag();
    Snapshot.Montage_Attack_3 = Native_Montage_Attack_3.GetTag();
    Snapshot.Montage_Attack_4 = Native_Montage_Attack_4.GetTag();

    Snapshot.GameplayCue_FireBlast = Native_GameplayCue_FireBlast.GetTag();
    Snapshot.GameplayCue_ArcaneNova = Native_GameplayCue_ArcaneNova.GetTag();

    // 保留伤害结算读取的抗性、减益映射及冰伤复用水抗的规则。
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Fire, Snapshot.Attributes_Resistance_Fire);
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Thunder, Snapshot.Attributes_Resistance_Thunder);
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Magic, Snapshot.Attributes_Resistance_Magic);
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Physics, Snapshot.Attributes_Resistance_Physics);
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Water, Snapshot.Attributes_Resistance_Water);
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Ice, Snapshot.Attributes_Resistance_Water);
    Snapshot.DamageTypesToResistance.Add(Snapshot.Damage_Pure, Snapshot.Attributes_Resistance_Pure);
    Snapshot.DamageTypesToDebuffs.Add(Snapshot.Damage_Fire, Snapshot.Debuff_Burn);
    Snapshot.DamageTypesToDebuffs.Add(Snapshot.Damage_Thunder, Snapshot.Debuff_Stun);
    Snapshot.DamageTypesToDebuffs.Add(Snapshot.Damage_Magic, Snapshot.Debuff_Arcane);
    Snapshot.DamageTypesToDebuffs.Add(Snapshot.Damage_Physics, Snapshot.Debuff_Physical);
    return Snapshot;
}
