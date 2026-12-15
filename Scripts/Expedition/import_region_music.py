"""Import the six original loops created by render_region_music.py into their published UE paths."""
from pathlib import Path
import unreal


root = Path(unreal.Paths.project_dir()).resolve()
source = root / "Saved/ExpeditionAuthoring/Music"
folder = "/Game/Assets/Sounds/Music/Expedition"
library = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
for region in ("Workshop", "Depths"):
    for stage in ("Exploration", "Encounter", "Guardian"):
        name = f"Music_{region}_{stage}"
        target = f"{folder}/{name}"
        if library.does_asset_exist(target):
            if not isinstance(library.load_asset(target), unreal.SoundWave):
                raise RuntimeError(f"Occupied by another asset type: {target}")
            continue
        task = unreal.AssetImportTask()
        task.set_editor_property("filename", str(source / f"{name}.wav"))
        task.set_editor_property("destination_path", folder)
        task.set_editor_property("automated", True)
        task.set_editor_property("replace_existing", False)
        task.set_editor_property("save", False)
        tools.import_asset_tasks([task])
        results = task.get_objects()
        if len(results) != 1 or not isinstance(results[0], unreal.SoundWave) or results[0].get_name() != name:
            raise RuntimeError(f"Unexpected import result for {target}")
        sound = results[0]
        sound.set_editor_property("looping", True)
        if not library.save_loaded_asset(sound, False):
            raise RuntimeError(f"Could not write {target}")
        unreal.log(f"AUTHORED_REGION_SCORE {target}")
