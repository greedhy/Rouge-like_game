"""Exercise the real character skill page, all native entries and learn/equip actions.

Run in a fresh editor on the QA map via -ExecCmds="py <this file>". Uses only the
temporary PIE player, never writes catalogs, settings or a player save. The C++
FormalCast suite separately verifies actual activation and graph cleanup.
"""
import json
import os
import time
import traceback
from pathlib import Path

import unreal as u

ROOT = Path(u.Paths.project_dir()).resolve()
OUT = Path(os.environ.get('WORKSHOP_MENU_OUTPUT', str(ROOT / 'Saved/GAAuthoring/WorkshopMageCatalog/PIE')))
OUT.mkdir(parents=True, exist_ok=True)
specs = json.loads((ROOT / 'Scripts/GA/WorkshopMageCatalog/skills.json').read_text(encoding='utf-8'))
result = {'phase': 'startup', 'started': time.monotonic(), 'selected': [], 'learned': [], 'equipped': [], 'passed': False}
level = u.get_editor_subsystem(u.LevelEditorSubsystem)
pc = menu = skill_page = control = tree = asc = None
entries = {}


def tag(name):
    value = u.GameplayTag()
    value.import_text(f'(TagName="{name}")')
    return value


def owns(root, obj):
    return obj.get_path_name().startswith(root.get_path_name() + '.')


def phase(name, delay=0.15):
    result.update(phase=name, ready=time.monotonic() + delay)
    (OUT / 'progress.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')


def capture(name):
    path = str(OUT / (name + '.png')).replace('\\', '/')
    u.SystemLibrary.execute_console_command(pc.get_world(), 'shot showui filename="' + path + '" -nosuffix', pc)
    result.setdefault('screenshots', []).append(path)


def finish(error=None):
    result.update(passed=error is None, error=error, finished=True)
    result['dirty_content'] = [p.get_path_name() for p in u.EditorLoadingAndSavingUtils.get_dirty_content_packages()]
    result['dirty_maps'] = [p.get_path_name() for p in u.EditorLoadingAndSavingUtils.get_dirty_map_packages()]
    (OUT / 'receipt.json').write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
    u.unregister_slate_post_tick_callback(handle)
    level.editor_request_end_play()
    if not result['dirty_content'] and not result['dirty_maps']:
        u.SystemLibrary.quit_editor()


def tick(_):
    global pc, menu, skill_page, control, tree, asc, entries
    try:
        now = time.monotonic()
        assert now - result['started'] < 150, ('Timeout', result['phase'])
        if now < result.get('ready', 0):
            return
        if result['phase'] == 'startup':
            if now - result['started'] > 4:
                if not level.is_in_play_in_editor():
                    level.editor_request_begin_play()
                phase('player', 1)
        elif result['phase'] == 'player':
            pcs = [p for p in u.ObjectIterator(u.MyPlayerController) if u.SystemLibrary.is_valid(p)
                   and 'UEDPIE_' in p.get_path_name() and p.is_local_controller() and p.get_controlled_pawn()
                   and isinstance(p.get_hud(), u.MyHUD)]
            if len(pcs) != 1:
                return
            pc = pcs[0]
            assert pc.get_local_role() == u.NetRole.ROLE_AUTHORITY, 'Use one standalone PIE player'
            assert isinstance(pc.get_controlled_pawn(), u.PlayerCharacter), 'Expected the real Mage player'
            state = pc.get_editor_property('player_state')
            assert state.get_editor_property('profession') in (u.PlayerProfession.MAGE, u.PlayerProfession.UNSELECTED)
            asc = state.get_component_by_class(u.MyAbilitySystemComponent)
            pawn = pc.get_controlled_pawn()
            pawn.call_method('AddToSpellPoints', (len(specs),))
            pc.get_hud().show_character_menu(2)
            phase('page', 1)
        elif result['phase'] == 'page':
            menu = pc.get_hud().get_character_menu()
            assert menu and menu.is_visible() and menu.get_active_page() == 2, 'Character skill page is not open'
            # Embedded pages are outered to the player controller, not the Slate host.
            skill_pages = [w for w in u.ObjectIterator(u.MyUserWidget) if u.SystemLibrary.is_valid(w)
                           and w.get_owning_player() == pc
                           and w.get_class().get_path_name().endswith('WBP_SpellMune_C')]
            assert len(skill_pages) == 1, ('Expected one actual embedded spell page', len(skill_pages))
            skill_page = skill_pages[0]
            result['skill_page'] = skill_page.get_path_name()
            trees = [t for t in u.ObjectIterator(u.PrototypeSpellTree) if owns(skill_page, t)]
            assert len(trees) == 1, ('Expected one actual skill tree', len(trees))
            tree = trees[0]
            tree.call_method('ShowPrototypes')
            control = tree.get_editor_property('widget_controller')
            menu.force_layout_prepass()
            labels = [t for t in u.ObjectIterator(u.TextBlock) if owns(tree, t)]
            icons = [i for i in u.ObjectIterator(u.Image) if owns(tree, i)]
            candidates = [e for e in u.ObjectIterator(u.PrototypeSpellEntry) if owns(tree, e) and e.get_parent()]
            for spec in specs:
                matching = [e for e in candidates if any(owns(e, t) and str(t.get_text()) == spec['name'] for t in labels)]
                assert len(matching) == 1, ('Missing/duplicate entry', spec['id'], len(matching))
                entries[spec['id']] = matching[0]
                assert any(owns(matching[0], icon) for icon in icons), ('No icon widget', spec['id'])
            result.update(index=0, pawn_class=pc.get_controlled_pawn().get_class().get_path_name(), entry_count=len(candidates))
            phase('select')
        elif result['phase'] == 'select':
            spec = specs[result['index']]
            entries[spec['id']].call_method('Select')
            phase('description')
        elif result['phase'] == 'description':
            spec = specs[result['index']]
            texts = [str(t.get_text()) for t in u.ObjectIterator(u.RichTextBlock) if owns(skill_page, t)]
            assert any(spec['name'] in t and '效果：' in t and '用法：' in t and '法力' in t for t in texts), ('Description missing', spec['id'], texts)
            result['selected'].append(spec['id'])
            result['before_points'] = pc.get_controlled_pawn().call_method('GetSpellPoints')
            # Existing menu action runs on the PIE timer exactly as its button callback.
            u.get_default_object(u.SystemLibrary).call_method('K2_SetTimer', (control, 'SpendPointButtonPressed', 0.02, False, False, 0.0, 0.0))
            phase('learned')
        elif result['phase'] == 'learned':
            spec = specs[result['index']]
            identity = tag('Abilities.Mage.' + spec['id'])
            assert pc.get_controlled_pawn().call_method('GetSpellPoints') == result['before_points'] - 1
            result['learned'].append(spec['id'])
            entries[spec['id']].call_method('Select')
            control.equip_button_pressed()
            assert u.GameplayMenuInputProbe.queue_spell_slot(control, tag('InputTag.4'), tag('Abilities.Type.Offensive'))
            phase('equipped')
        elif result['phase'] == 'equipped':
            spec = specs[result['index']]
            identity = tag('Abilities.Mage.' + spec['id'])
            assert asc.get_slot_from_ability_tag(identity).export_text() == tag('InputTag.4').export_text()
            result['equipped'].append(spec['id'])
            if spec['id'] in ('ArcaneBarrier', 'WaterElectrify', 'ConductiveRelay'):
                entries[spec['id']].call_method('Select')
                for scroll in u.ObjectIterator(u.ScrollBox):
                    if owns(tree, scroll):
                        scroll.scroll_widget_into_view(entries[spec['id']], False)
                phase('capture', .3)
            else:
                phase('next')
        elif result['phase'] == 'capture':
            capture(specs[result['index']]['id'])
            phase('next', .3)
        elif result['phase'] == 'next':
            result['index'] += 1
            if result['index'] == len(specs):
                finish()
            else:
                phase('select')
    except Exception as error:
        result['traceback'] = traceback.format_exc()
        finish(repr(error))


handle = u.register_slate_post_tick_callback(tick)
