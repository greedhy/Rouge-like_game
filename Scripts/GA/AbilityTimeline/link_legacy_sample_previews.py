"""Link the three retained authoring samples to the real action montages used to create them."""
from pathlib import Path
import shutil
import uuid

import unreal


root = Path(unreal.Paths.project_dir()).resolve()
run = root / "Saved/GAAuthoring/StanderTimelineSources" / uuid.uuid4().hex
library = unreal.EditorAssetLibrary
pending = []
for family, action in (("Sword_Shield", "Attack1"), ("Sword_Shield", "Block"), ("Magic", "Attack1")):
    sample = f"/Game/AbilityTimelines/Stander/DA_{family}_{action}"
    current = f"/Game/AbilityTimelines/Stander/{family}/DA_{action}"
    source = library.load_asset(f"/Game/BluePrints/Characters/Stander/Weapons/{family}/DA_{action}")
    timeline = library.load_asset(sample)
    if not isinstance(timeline, unreal.AbilityTimelineDefinition) or not isinstance(source, unreal.StanderWeaponActionConfig):
        raise RuntimeError(f"Missing timeline or original action: {sample}")
    montage = source.get_editor_property("montage")
    if not isinstance(montage, unreal.AnimMontage) or source.get_editor_property("timeline") != library.load_asset(current):
        raise RuntimeError(f"Published action or montage has changed: {current}")
    existing = timeline.get_editor_property("preview_montage")
    if existing and existing != montage:
        raise RuntimeError(f"Preserving a different author preview on {sample}")
    if not existing:
        pending.append((sample, timeline, montage))

for sample, timeline, montage in pending:
    package = root / "Content" / (sample.removeprefix("/Game/") + ".uasset")
    run.mkdir(parents=True, exist_ok=True)
    shutil.copy2(package, run / package.name)
    timeline.set_editor_property("preview_montage", montage)
    if not library.save_loaded_asset(timeline, False):
        raise RuntimeError(f"Could not save {sample}")
    unreal.log(f"AUTHORED_SAMPLE_PREVIEW {sample} -> {montage.get_path_name()}")
