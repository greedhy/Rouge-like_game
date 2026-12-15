"""Author only the sanctuary level. Reopening an existing map validates it without replacing it."""
import json
from pathlib import Path

import unreal as u


def main():
    package = "/Game/levels/L_Sanctuary"
    levels = u.get_editor_subsystem(u.LevelEditorSubsystem)
    actors = u.get_editor_subsystem(u.EditorActorSubsystem)
    editor = u.get_editor_subsystem(u.UnrealEditorSubsystem)
    assert not u.EditorLoadingAndSavingUtils.get_dirty_map_packages(), "Save current editor maps first"
    if not u.EditorAssetLibrary.does_asset_exist(package):
        assert levels.new_level(package)
        world = editor.get_editor_world()
        world.get_world_settings().set_editor_property("default_game_mode", u.CampSanctuaryGameMode)
        stage = actors.spawn_actor_from_class(u.CampSanctuary, u.Vector(0, 0, 0))
        start = actors.spawn_actor_from_class(u.PlayerStart, u.Vector(-460, 0, 115))
        assert stage and start
        stage.set_actor_label("Sanctuary - Astrolabe")
        start.set_actor_label("Sanctuary - Arrival")
        assert levels.save_current_level()
    assert levels.load_level(package)
    world = editor.get_editor_world()
    mode = world.get_world_settings().get_editor_property("default_game_mode")
    assert mode == u.CampSanctuaryGameMode.static_class()
    all_actors = actors.get_all_level_actors()
    assert sum(isinstance(x, u.CampSanctuary) for x in all_actors) == 1
    assert sum(isinstance(x, u.PlayerStart) for x in all_actors) == 1
    assert not any(isinstance(x, u.Pawn) for x in all_actors), "Only the GameMode spawns a player"
    evidence = Path(u.Paths.project_saved_dir()) / "Sanctuary"
    evidence.mkdir(exist_ok=True)
    result = dict(package=package, game_mode=mode.get_path_name(), placed_pawns=0, passed=True)
    (evidence / "map.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    u.log("SANCTUARY_MAP_VERIFIED " + json.dumps(result))


main()
