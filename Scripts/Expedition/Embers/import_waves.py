"""UE Python commandlet. Limit changes to the named Embers SoundWaves."""
from pathlib import Path
import unreal


root = Path(unreal.Paths.project_dir()).resolve()
folder = '/Game/Assets/Sounds/Music/Embers'
library = unreal.EditorAssetLibrary
tools = unreal.AssetToolsHelpers.get_asset_tools()
tracks = ['Camp', 'Settlement', 'Critical'] + [
    f'{area}_{stage}' for area in ('Workshop', 'Depths') for stage in ('Exploration', 'Encounter', 'Guardian')
]
# -FirstLightOnly imports just the new piano loop. The separate local study is never imported.
if '-firstlightonly' in unreal.SystemLibrary.get_command_line().lower().split():
    tracks = ['CampFirstLight']
elif (root/'SourceArt/Music/Embers/Music_CampFirstLight.wav').is_file():
    tracks.append('CampFirstLight')
for track in tracks:
    name = f'Music_{track}'
    target = f'{folder}/{name}'
    source = root/'SourceArt/Music/Embers'/f'{name}.wav'
    if not source.is_file():
        raise FileNotFoundError(source)
    if library.does_asset_exist(target) and not isinstance(library.load_asset(target), unreal.SoundWave):
        raise RuntimeError(f'Non-wave asset at {target}')
    task = unreal.AssetImportTask()
    task.set_editor_property('filename', str(source))
    task.set_editor_property('destination_path', folder)
    task.set_editor_property('automated', True)
    task.set_editor_property('replace_existing', True)
    task.set_editor_property('save', False)
    tools.import_asset_tasks([task])
    assets = task.get_objects()
    if len(assets) != 1 or not isinstance(assets[0], unreal.SoundWave) or assets[0].get_name() != name:
        raise RuntimeError(f'Unexpected import result at {target}')
    wave = assets[0]
    wave.set_editor_property('looping', True)
    wave.set_editor_property('virtualization_mode', unreal.VirtualizationMode.PLAY_WHEN_SILENT)
    wave.set_editor_property('compression_quality', 85)
    if not library.save_loaded_asset(wave, False):
        raise RuntimeError(f'Could not save {target}')
    unreal.log(f'EMBERS_SAVED {target}')
