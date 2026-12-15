"""Bootstrap only. Never replace an existing designer-authored relationship asset."""
import json
from datetime import datetime
from pathlib import Path
import re
import shutil
import unreal as u

lib = u.EditorAssetLibrary
directory = "/Game/BluePrints/AbilitySystem/Data"
name = "DA_CombatTagRelationships"
dest = directory + "/" + name
player = "/Game/BluePrints/AbilitySystem/Player/Ability/"
fire = player + "Fire/FireBolt/GA_FireBolt"
beam = player + "Thunder/GA_Electrocute"
apply = "-ApplyCombatRelationships" in u.SystemLibrary.get_command_line()
backup = Path(u.Paths.project_saved_dir()) / "CombatRelationships" / datetime.now().strftime("%Y%m%d_%H%M%S")


def read(tags):
    return re.findall(r'TagName="([^"]*)"', tags.export_text())


def container(values):
    result = u.GameplayTagContainer()
    result.import_text("(GameplayTags=(" + ",".join('(TagName="' + v + '")' for v in values) + "))")
    assert sorted(read(result)) == sorted(values), values
    return result


def row(source, block=(), cancel=(), exempt=(), state=False, release=False, restore=False):
    rule = u.AbilityTagRelationship()
    for key, values in (("source_tags", source), ("block_tags", block),
                        ("cancel_tags", cancel), ("except_tags", exempt)):
        rule.set_editor_property(key, container(values))
    rule.set_editor_property("owner_state", state)
    rule.set_editor_property("wait_for_release_after_cancel", release)
    rule.set_editor_property("restores_movement_on_cancel", restore)
    return rule


move = ["Action.Move"]
dodge = ["Abilities.Common.PerfectDodge"]
firebolt = ["Abilities.Fire.FireBolt"]
basic = ["Abilities.Attack", "Abilities.Stander.Combo", "Abilities.SwordShield.Combo"]
weapon_ini = Path(u.Paths.project_dir()) / "Config/Tags/StanderWeaponsTags.ini"
weapon_attacks = re.findall(r'Tag="(Abilities\.StanderWeapons\.\w+\.Attack\d+)"', weapon_ini.read_text(encoding="utf-8-sig"))
assert weapon_attacks, "No weapon attack tags found"
# Sword/shield hands off only through its timeline cancel window.
restore_on_cancel = basic[1:] + [tag for tag in weapon_attacks if ".Sword_Shield." not in tag]
channels = ["Abilities.Thunder.Electrocute", "Abilities.Prototype.Beam"]
charges = ["Abilities.Stander.Dash", "Abilities.Grux.Charge", "Abilities.Boss.Charge", "Abilities.Mage.EmberRush"]
keep = ["Abilities.Passive", "Abilities.Prototype.Orbit", "Abilities.Batch6.StarFlameHalo", "Abilities.Enemy.Reaction"]
combat = ["Abilities"]
rules = [
    row(firebolt, block=combat, exempt=dodge),
    row(basic + weapon_attacks, block=basic + firebolt),
    row(restore_on_cancel, restore=True),
    row(channels, block=channels, release=True),
    row(["Abilities.Thunder.Electrocute"], restore=True),
    row(move, cancel=channels),
    row(dodge, block=move + combat, cancel=basic + firebolt + weapon_attacks + channels),
    row(charges, block=move + dodge),
    row(["Effects.HitReact", "State.Enemy.Hitstun", "State.Enemy.PoiseBroken"],
        block=basic + firebolt + weapon_attacks + channels + dodge + move,
        cancel=basic + firebolt + weapon_attacks, state=True),
    row(["Debuff.Stun"], block=combat + move, cancel=combat, exempt=keep, state=True),
    row(["State.Combat.Petrified"], block=combat + move, cancel=combat, state=True),
    row(["State.Combat.Dead"], block=combat + move + ["Effects.HitReact"],
        cancel=combat + ["Effects.HitReact"], state=True),
]


def snapshot(path):
    obj = u.get_default_object(lib.load_blueprint_class(path))
    return {key: obj.get_editor_property(key).export_text() for key in (
        "ability_tags", "activation_owned_tags", "activation_blocked_tags", "block_abilities_with_tag",
        "cancel_abilities_with_tag", "startup_input_tag", "activation_required_tags")}


changes = [(fire, "block_abilities_with_tag", "Abilities"), (beam, "activation_owned_tags", "Player.Block.InputPressed")]
before = {path: snapshot(path) for path, _, _ in changes}
if apply:
    backup.mkdir(parents=True, exist_ok=False)
    (backup / "before.json").write_text(json.dumps(before, indent=2), encoding="utf-8")
    for path, _, _ in changes:
        src = Path(u.Paths.project_content_dir()) / (path[6:] + ".uasset")
        shutil.copy2(src, backup / src.name)
    if not lib.does_asset_exist(dest):
        factory = u.DataAssetFactory()
        factory.set_editor_property("data_asset_class", u.AbilityTagRelationshipMapping.static_class())
        asset = u.AssetToolsHelpers.get_asset_tools().create_asset(name, directory, u.DataAsset, factory)
        asset.set_editor_property("rules", rules)
        assert lib.save_loaded_asset(asset, False)

asset = lib.load_asset(dest)
assert asset and len(asset.get_editor_property("rules")) > 0, dest
for path, key, tag in changes:
    obj = u.get_default_object(lib.load_blueprint_class(path))
    values = read(obj.get_editor_property(key))
    if apply and tag in values:
        values.remove(tag)
        obj.set_editor_property(key, container(values))
        bp = lib.load_asset(path)
        u.BlueprintEditorLibrary.compile_blueprint(bp)
        assert lib.save_loaded_asset(bp, False), path
    assert tag not in read(obj.get_editor_property(key)), (path, key)
    after = snapshot(path)
    assert all(after[k] == v for k, v in before[path].items() if k != key)
u.log("CombatRelationships verified: %d rules, two migrated GAs" % len(asset.get_editor_property("rules")))
