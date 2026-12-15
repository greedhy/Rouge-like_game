"""Download single-note recordings used for Embers. See Content/Credits/Embers/Credits.txt."""
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha1
from pathlib import Path
from urllib.parse import quote
import json
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[3]
CACHE = ROOT / 'Saved/ExpeditionAuthoring/Embers'
PIANO = 'sfzinstruments/SalamanderGrandPiano/3382bf9496bba2486f5ab0de55a264d1dfc38404'
VSCO = 'sgossner/VSCO-2-CE/440300901dfe9275fd84e0b7763af1f8443ae62e'


def samples():
    for n in range(27, 94, 3):
        pitch = ('C', 'D#', 'F#', 'A')[n % 12 // 3] + str(n // 12 - 1)
        for layer in (4, 8, 12):
            yield PIANO, f'Samples/{pitch}v{layer}.flac', f'key{layer}/{n}.flac'

    # VSCO labels middle C as C3. Map to scientific MIDI pitch numbers.
    groups = [
        ('cello', 'Strings/Cello Section/susvib/susvib_{}_v1_1', 'C1 E1 G1 B1 D2 F2 A2 C3 E3 G3'),
        ('bow', 'Strings/Cello Section/spic/spic_{}_v2_RR1', 'C1 E1 G1 B1 D2 F2 A2 C3 E3 G3'),
        ('bow2', 'Strings/Cello Section/spic/spic_{}_v2_RR2', 'C1 E1 G1 B1 D2 F2 A2 C3 E3 G3'),
        ('violin', 'Strings/Violin Section/susVib/VlnEns_susVib_{}_v1', 'G2 B2 D3 F#3 A3 C4 E4 G4 B4'),
        ('short', 'Strings/Violin Section/Spic/VlnEns_Spic_{}_v2_rr1', 'G2 B2 D3 F#3 A3 C4 E4 G4 B4'),
        ('horn', 'Brass/F Horn/sus/MOHorn_sus_{}_v2_1', 'G1 A#1 D2 F2 A2 C3'),
    ]
    for group, pattern, pitches in groups:
        for pitch in pitches.split():
            n = 24 + 12 * int(pitch[-1]) + 'C D EF G A B'.index(pitch[0]) + ('#' in pitch)
            yield VSCO, pattern.format(pitch) + '.wav', f'{group}/{n}.wav'
    for key, filename in {
        'boom': 'BDrumNewhit_v5_rr1_Sum', 'drum': 'BDrumNewhit_v3_rr2_Sum',
        'snare': 'Snare2-HitSN_v5_rr1_Sum', 'skin': 'Snare2-HitNS_v5_rr2_Sum',
        'hit': 'LogDrumLo_MedM_v2_rr1_Sum', 'metal': 'Anvil_Hit1_v2_Sum',
        'air': 'susCymb1-cresc-Short_v1', 'crash': 'cymbal-crash1_mf_rr2',
        'shaker': 'Tamb1-Hit_v1_rr1_Sum',
        'gong': 'gongHit_mf',
    }.items():
        yield VSCO, 'Percussion/' + filename + '.wav', f'drums/{key}.wav'


def download(job):
    repo, path, dest = job
    out = CACHE / dest
    digest = trees[repo][path]
    url = 'https://raw.githubusercontent.com/' + repo + '/' + quote(path)

    def verify(data):
        return sha1(f'blob {len(data)}\0'.encode() + data).hexdigest() == digest

    if out.exists() and verify(out.read_bytes()):
        return
    out.parent.mkdir(exist_ok=True)
    for attempt in range(4):
        try:
            with urllib.request.urlopen(url, timeout=45) as response:
                data = response.read()
            if not verify(data):
                raise ValueError(f'Invalid sample {path}')
            out.write_bytes(data)
            print(dest, flush=True)
            return
        except OSError:
            if attempt == 3:
                raise
            time.sleep(2 + attempt)


if __name__ == '__main__':
    CACHE.mkdir(parents=True, exist_ok=True)
    trees = {}
    for repo, index in [(PIANO, 'piano.json'), (VSCO, 'vsco.json')]:
        project, commit = repo.rsplit('/', 1)
        target = CACHE / index
        if not target.exists():
            url = f'https://api.github.com/repos/{project}/git/trees/{commit}?recursive=1'
            target.write_bytes(urllib.request.urlopen(url, timeout=40).read())
        tree = json.loads(target.read_bytes())
        assert tree['sha'] == commit
        trees[repo] = {i['path']: i['sha'] for i in tree['tree']}
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(download, samples()))
