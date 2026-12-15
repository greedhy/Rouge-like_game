"""长夜将明 / First Light. Two hands, pedal and accompaniment in G-sharp minor.

Each cell represents a sixteenth. 1..7 span G#4..F#5. 8,9,a,b,c are
G#5..D#6. Below 1 are z=F#4, y=E4, x=D#4, w=C#4, v=B3.
A dot releases the key, a dash holds it. R/r are the D# dominant's leading tones.
"""
from dataclasses import dataclass
from math import pi, sin
from random import Random

BPM = 80
BAR = 16
TICK = 60 / BPM / 4
KEY = dict(zip('vwxyzr1234567R89abc',
               (59, 61, 63, 64, 66, 67, 68, 70, 71, 73, 75, 76, 78, 79, 80, 82, 83, 85, 87)))
# Bass and hand positions for each broken chord. The last three also guide the strings.
VOICING = {
    'i': (44, 51, 56, 59, 63, 68),   # G#m
    'v': (39, 46, 51, 54, 58, 63),   # D#m
    'e': (40, 47, 52, 56, 59, 64),   # E
    'b': (35, 42, 47, 54, 59, 63),   # B
    'm': (37, 44, 49, 52, 56, 61),   # C#m
    'f': (42, 49, 54, 58, 61, 66),   # F#
    'r': (39, 46, 51, 55, 58, 61),   # D#7
    'n': (39, 46, 51, 56, 58, 63),   # D#sus
    't': (42, 46, 51, 54, 58, 63),   # D#m/F#
    'u': (39, 47, 51, 54, 59, 63),   # B/D#
    'j': (35, 44, 47, 51, 56, 59),   # G#m/B
    'k': (44, 47, 52, 56, 59, 64),   # E/G#
    'h': (39, 44, 51, 56, 59, 63),   # G#m/D#
    's': (42, 49, 54, 59, 61, 66),   # F#sus
    'a': (34, 40, 46, 49, 56, 61),   # A#ø
}

# Two letters split a bar in half. The first sentence climbs, its answer tumbles
# down to the middle register. Later sections keep the accents and change the destination.
NIGHT = [
    ('i',  '1--3 --2- 3--5 --8-'),
    ('t',  '7--5 ---- 2-3- 5-4-'),
    ('e',  '3--- 1-3- 4--3 1-z-'),
    ('u',  'x--- z-1- 3--2 3-5-'),
    ('m',  '6--5 4--3 1-3- 4-6-'),
    ('j',  '5--- 3-2- 1--x z-1-'),
    ('ef', 'y-1- 3-1- 2--z 4-3-'),
    ('i',  '1--- --x- 1-2- 31z2'),
]
BEACON = [
    ('i',  '1--3 --2- 3--5 --8-'),
    ('v',  '9--8 7-5- --2- 45-7'),
    ('e',  '8--- 6-5- 3--4 5-6-'),
    ('u',  '5--3 2-3- ---- .-35'),
    ('m',  '6--8 --7- 6--4 3-4-'),
    ('i',  '5--- 3-5- 8787 5-3-'),
    ('ef', '4-3- 1-y- z-2- 4-2-'),
    ('nr', '1--- ---- r-x- 21rz'),
]
STREAM = [
    ('m',  'y--1 w-y1 3-4- 31y1'),
    ('i',  'x--1 z-13 5-32 1-x-'),
    ('ef', 'y-13 5-6- 7--4 2z24'),
    ('b',  '3--- --2- 3-5- 73-5'),
    ('m',  '6--5 4-31 3-1y w-y-'),
    ('h',  'x-13 5--2 13-5 8--7'),
    ('ef', '1-3- 6-5- 4-7- 9-7-'),
    ('i',  '8--- ---- 5-3- 2123'),
]
WIND = [
    ('m',  '4--6 --5- 4--1 3-4-'),
    ('i',  '3-5- 8--5 3-57 8-9-'),
    ('ef', 'a--8 6-5- 7--9 8-7-'),
    ('b',  '5--- ---- 3-2- z-3-'),
    ('em', '1--3 4-5- 6--4 1-3-'),
    ('jt', '5--3 1-3- 2--5 z-2-'),
    ('a',  '4-2- y-1- 4--6 5-4-'),
    ('nr', '2--- 1--- r--- ....'),
]
LOST = [
    ('b',  'x--- .-z- 3--- --2-'),
    ('f',  'z--- 2-4- ---- .-2-'),
    ('i',  '3--2 1--- x--v x-1-'),
    ('v',  'z--- ---- .... x-z-'),
    ('e',  'y--x y-1- 3--- 1-y-'),
    ('u',  'z-x- v--- .-z- 2-3-'),
    ('m',  '4--3 1-y- w--- 1-3-'),
    ('sf', '4--- 3--- 2--z 1234'),
]
HORIZON = [
    ('b',  '5--3 --7- 5--3 2-z-'),
    ('f',  '4--2 z-2- 4-5- 7-9-'),
    ('i',  '8--5 3-5- 8--- 7-8-'),
    ('t',  '9--- --7- 5--2 3-5-'),
    ('e',  '6-5- 3--1 3-6- 8-6-'),
    ('u',  '7--5 3-2- 3--- 2-3-'),
    ('mf', '4-6- 8-6- 7--5 4-2-'),
    ('nr', '5--- --4- 2-R- 5-R-'),
]
LIGHT = [
    ('i',  '8--a --9- 8--5 753-'),
    ('t',  '7--5 ---- 2-3- 5-7-'),
    ('e',  '8-6- 5-3- 4--6 8-a-'),
    ('u',  '9--7 5-3- --23 57-5'),
    ('m',  '6--8 7-8- b--a 8-6-'),
    ('j',  '5--3 5-8- a--9 8-5-'),
    ('ef', '6-8- a-8- 7--9 b-9-'),
    ('i',  '8--- ---- --75 3-2-'),
]
ASHES = [
    ('k',  '1--3 --2- 3--5 --8-'),
    ('t',  '7--5 ---- .-2- 3-5-'),
    ('e',  '6--5 3-1- --y- 1-3-'),
    ('u',  'z--- x--- .-v- x-z-'),
    ('m',  'y--1 4--- 3-1- y-w-'),
    ('h',  'x--- 1--2 3--- 1-z-'),
    ('ef', 'y-1- 3--- 2--z w-z-'),
    ('nr', 'x--- ---- r--- .-xz'),
]
CODA = [
    ('i',  '1--3 --2- 3--5 --8-'),
    ('t',  '7--- 5--- 2--- --3-'),
    ('em', '1--- y--- w--- y-z-'),
    ('i',  '1--- ---- ---- ----'),
]

SECTIONS = (NIGHT, BEACON, STREAM, WIND, LOST, HORIZON, LIGHT, ASHES)
assert all(len(p) == 8 for p in SECTIONS)
# A few crushed notes into the high register give the return its lift.
ORNAMENTS = {(0, 14): '7', (7, 8): 'z', (8, 14): '7', (9, 0): '8',
             (12, 3): '7', (23, 0): '7', (26, 0): '9', (31, 0): '1',
             (41, 14): '8', (44, 0): '5', (50, 14): '9', (52, 8): 'a',
             (54, 12): 'a', (56, 14): '7'}


@dataclass
class Strike:
    hand: str
    key: int
    at: float
    lift: float
    damp: float
    weight: float


def intervals(line):
    """Return attack and release positions in sixteenths, allowing silent pickups."""
    cells = line.replace(' ', '')
    assert len(cells) == BAR, line
    for j, symbol in enumerate(cells):
        if symbol in '.-':
            continue
        end = j+1
        while end < BAR and cells[end] == '-':
            end += 1
        yield j, end, KEY[symbol]


def bar_chords(chords):
    for j, letter in enumerate(chords):
        yield j * BAR // len(chords), (j+1) * BAR // len(chords), VOICING[letter]


def timing(pos):
    """A slight pull at the end of a phrase is paid back at the next downbeat."""
    return (pos * TICK + .013*sin(pos*pi/8) + .024*sin(pos*pi/32)
            - .030*sin(pos*pi/64) + .015*sin(pos*pi/4))


def compose(ending=False):
    bars = sum(SECTIONS, []) + (CODA if ending else [])
    rng = Random(61108)
    notes = []
    pedal = []
    for i, (chords, line) in enumerate(bars):
        section, j = divmod(i, 8)
        base = BAR*i
        lift = (.91, 1., .92, 1.055, .72, .979, 1.095, .824, .75)[section]
        lift *= (1., .963, 1.02, .91, 1., .98, 1.04, .92)[j]
        if section == 7:
            lift *= 1.13 - j*.036
        if section == 8:
            lift *= 1 - j*.073

        def hit(hand, slot, key, span, weight, hold, roll=0):
            at = timing(base+slot) + roll + rng.uniform(-.008, .008)
            end = timing(base+slot+span) - .034
            damp = max(end, timing(base+hold) + .035)
            notes.append(Strike(hand, key, at, end, damp, weight*rng.uniform(.957, 1.043)))

        for first, stop, v in bar_chords(chords):
            # Half-pedal at the change of bass. Restrike the upper notes before
            # the next chord rather than holding every moving voice across it.
            pedal.append((timing(base+first)+.056, timing(base+stop)-.041))
            dense = section in (2, 3, 5, 6)
            pattern = ('01234321','01234231','01235432','01324321')[j%4]
            if section == 4 or section == 7 and j >= 3:
                pattern = ('012.4.32', '0123..21', '012.3.4.', '012.3...')[j%4]
            elif j == 7:
                pattern = '0123432.' if dense else '012.432.'
            if section == 8:
                pattern = ('01234321','012.43..','012.012.','01234...')[j]
            if stop-first == 8:
                pattern = '0123' if first == 0 else '0124'
            if v[0] >= 40 and first == 0 and section not in (4, 8):
                hit('left', first, v[0]-12, 1.45, .37*lift, stop, -.024)
            for k, token in enumerate(pattern):
                if token == '.':
                    continue
                slot = first+2*k
                key = v[int(token)]
                accent = 1.28 if k == 0 else 1.07 if k%2 == 0 else .88
                hold = min(stop, slot+ (16 if k == 0 else 7 if k < 3 else 5))
                hit('left', slot, key, 1.94, .45*lift*accent, hold, -.009)

        for start, end, n in intervals(line):
            span = end-start
            v = VOICING[chords[-1 if start >= 8 else 0]]
            accent = 1.04 if start == 0 else 1 if span >= 3 else .95 if span == 2 else .815
            weight = lift*accent
            phrasing = .009 + (.016 if span >= 4 else 0) - (.012 if start >= 14 else 0)
            hold = min(16, end + (.84 if span > 1 else .26))
            if (i, start) in ORNAMENTS:
                hit('right', start-.34, KEY[ORNAMENTS[i, start]], .32, weight*.53, start+.08)
            hit('right', start, n, span, weight, hold, phrasing)
            # Open octaves at the apex, with a quieter inner third elsewhere.
            if n >= 74 and (section == 6 or section in (1, 3, 5) and span >= 3):
                hit('right', start, n-12, min(span, 3), weight*.50, hold, phrasing-.019)
            elif (span >= 4 or start == 0) and section not in (0, 4, 8) and n >= 67:
                lower = [k for k in range(n-9, n-2) if k%12 in {p%12 for p in v}]
                if lower:
                    hit('right', start, lower[-1], min(span, 3), weight*.44, hold, -.003)
    # Fold coincidences into one hammer strike, and damp an old string on repetition.
    last = {}
    result = []
    for note in sorted(notes, key=lambda event: event.at):
        old = last.get(note.key)
        if old and note.at-old.at < .065:
            old.weight = max(old.weight, note.weight)
            old.damp = max(old.damp, note.damp)
            continue
        if old:
            old.lift = min(old.lift, note.at-.03)
            old.damp = min(old.damp, note.at-.01)
        last[note.key] = note
        result.append(note)
    return bars, result, pedal
