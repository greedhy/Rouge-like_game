"""Register native workshop spells in the real Mage catalogs; verify in a fresh process.

WORKSHOP_CATALOG_MODE=author enables the exact whitelist mutation. Default is verify.
WORKSHOP_CATALOG_OUTPUT selects a new report directory. Existing unrelated rows are
preserved byte-for-byte in exported form; no player save or input slot is changed.
"""
import json
import os
import shutil
from pathlib import Path
from uuid import uuid4

import unreal as u

ROOT = Path(u.Paths.project_dir()).resolve()
SPECS = json.loads((ROOT / 'Scripts/GA/WorkshopMageCatalog/skills.json').read_text(encoding='utf-8'))
OUT = Path(os.environ.get('WORKSHOP_CATALOG_OUTPUT', str(ROOT / 'Saved/GAAuthoring/WorkshopMageCatalog' / uuid4().hex)))
OUT.mkdir(parents=True, exist_ok=False)
MODE = os.environ.get('WORKSHOP_CATALOG_MODE', 'verify')
assert MODE in ('author', 'verify')
CATALOGS = (
    '/Game/BluePrints/AbilitySystem/Data/DA_AbilityInfo',
    '/Game/PureMass/DA_MassAbilityInfo',
    '/Game/PrototypeExtensions/Batch5/DA_AbilityInfo',
)
report = {'mode': MODE, 'passed': False, 'catalogs': {}, 'errors': []}


def tag(name):
    value = u.GameplayTag()
    value.import_text(f'(TagName="{name}")')
    assert name in value.export_text(), name
    return value


try:
    classes = {s['id']: u.load_class(None, '/Script/test_25d.Workshop' + s['id']) for s in SPECS}
    icons = {s['id']: u.load_asset(s['icon_path']) for s in SPECS}
    assert all(classes.values()) and all(icons.values()), 'Missing class or icon'
    wanted = {tag('Abilities.Mage.' + s['id']).export_text() for s in SPECS}
    for path in CATALOGS:
        catalog = u.load_asset(path)
        assert catalog, path
        rows = list(catalog.get_editor_property('ability_information'))
        original = [row.export_text() for row in rows if row.get_editor_property('ability_tag').export_text() not in wanted]
        if MODE == 'author':
            relative = Path(path.replace('/Game/', 'Content/', 1) + '.uasset')
            backup = OUT / 'backup' / relative
            backup.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(ROOT / relative, backup)
        changed = False
        observed = []
        for spec in SPECS:
            identity = tag('Abilities.Mage.' + spec['id'])
            matching = [row for row in rows if row.get_editor_property('ability_tag').export_text() == identity.export_text()]
            assert len(matching) <= 1, ('Duplicate identity', path, spec['id'])
            if not matching:
                assert MODE == 'author', ('Not selectable', path, spec['id'])
                row = u.MyAbilityInfo()
                rows.append(row)
                changed = True
            else:
                row = matching[0]
                assert row.get_editor_property('ability') == classes[spec['id']], ('Identity conflict', path, spec['id'])
            expected = {
                'ability_tag': identity,
                'ability': classes[spec['id']],
                'cooldown_tag': tag('Cooldown.Mage.' + spec['id']),
                'ability_type': tag('Abilities.Type.Offensive'),
                'level_requirement': 1,
                'required_profession': u.PlayerProfession.MAGE,
                'icon': icons[spec['id']],
            }
            # EditDefaultsOnly struct members reject instance setters in UE Python.
            # ImportText is the existing catalog authoring route and preserves fields
            # omitted here (for example another author's background material).
            mismatches = []
            for key, value in expected.items():
                current = row.get_editor_property(key)
                same = current.export_text() == value.export_text() if hasattr(value, 'export_text') else current == value
                if not same:
                    assert MODE == 'author', ('Metadata mismatch', path, spec['id'], key)
                    mismatches.append(key)
            if mismatches:
                identity_name = 'Abilities.Mage.' + spec['id']
                cooldown_name = 'Cooldown.Mage.' + spec['id']
                row.import_text(
                    f'(AbilityTag=(TagName="{identity_name}"),CooldownTag=(TagName="{cooldown_name}"),'
                    'AbilityType=(TagName="Abilities.Type.Offensive"),LevelRequirement=1,RequiredProfession=Mage,'
                    f'Ability="/Script/CoreUObject.Class\'{classes[spec["id"]].get_path_name()}\'",'
                    f'Icon="/Script/Engine.Texture2D\'{icons[spec["id"]].get_path_name()}\'")')
                changed = True
                for key, value in expected.items():
                    current = row.get_editor_property(key)
                    same = current.export_text() == value.export_text() if hasattr(value, 'export_text') else current == value
                    assert same, ('ImportText mismatch', path, spec['id'], key)
            cdo = u.get_default_object(classes[spec['id']])
            assert str(cdo.get_editor_property('spell_name')) == spec['name']
            summary = str(cdo.get_editor_property('spell_summary'))
            usage = str(cdo.get_editor_property('spell_usage'))
            assert summary and usage, ('Missing player description', spec['id'])
            assert cdo.get_editor_property('graph'), spec['id']
            observed.append({'id': spec['id'], 'name': spec['name'], 'effect': summary, 'usage': usage,
                             'class': classes[spec['id']].get_path_name(), 'icon': icons[spec['id']].get_path_name()})
        assert [r.export_text() for r in rows if r.get_editor_property('ability_tag').export_text() not in wanted] == original
        if changed:
            catalog.set_editor_property('ability_information', rows)
            assert u.EditorAssetLibrary.save_loaded_asset(catalog, False), path
        persisted = list(catalog.get_editor_property('ability_information'))
        assert len(persisted) == len(rows)
        assert [r.export_text() for r in persisted] == [r.export_text() for r in rows]
        report['catalogs'][path] = {'total': len(rows), 'registered': observed, 'changed': changed}
    report['passed'] = True
except Exception as error:
    report['errors'].append(repr(error))
finally:
    (OUT / 'receipt.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
assert report['passed'], report['errors']
u.log('WORKSHOP_MAGE_CATALOG_OK ' + str(OUT / 'receipt.json'))
