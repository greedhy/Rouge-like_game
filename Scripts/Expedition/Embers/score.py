"""Embers / 余烬回声. All melodies, harmony, orchestrations and cues in beats.

Each bar has eight eighth-note slots, dash sustains and dot rests. Lowercase
is C4..Bb4 and capitals C5..Bb5, x is C#, r is F#, u is B natural.
The six pitches in a voicing are bass, left-hand reach and four inner voices.
"""
from dataclasses import dataclass
from random import Random
from math import sin, pi


NOTES = dict(zip("cxdefrgabu", (60, 61, 62, 64, 65, 66, 67, 69, 70, 71)))
NOTES.update({key.upper(): note + 12 for key, note in NOTES.items()})
VOICES = {
    'd':  (38, 45, 50, 53, 57, 64),    # Dm(add9)
    'b':  (34, 41, 46, 50, 57, 62),    # Bbmaj7
    'f':  (41, 48, 53, 57, 60, 67),    # F
    'a':  (33, 40, 45, 49, 55, 61),    # A7
    's':  (33, 40, 45, 50, 57, 64),    # Asus4
    'c':  (36, 43, 48, 52, 55, 62),    # Cadd9
    'g':  (31, 38, 43, 46, 53, 62),    # Gm7
    'm':  (33, 40, 45, 48, 55, 64),    # Am7
    'e':  (40, 43, 48, 52, 55, 60),    # C/E
    'j':  (41, 45, 50, 53, 57, 62),    # Dm/F
    'l':  (33, 41, 48, 53, 57, 60),    # F/A
    'k':  (34, 41, 46, 50, 55, 62),    # Gm/Bb
    'o':  (40, 46, 52, 55, 58, 62),    # E half-diminished
    'p':  (39, 46, 51, 55, 58, 65),    # Eb
    't':  (38, 45, 50, 54, 57, 64),    # D(add9)
    'h':  (31, 38, 43, 47, 54, 62),    # Gmaj7
    'q':  (35, 42, 47, 50, 57, 62),    # Bm7
}
# Phrases are composed in pairs of four bars. Shared phrases carry the call
# A-D-E-F across changes of metre, register, instrumentation and bass.
PHRASES = {
    'hearth': ('dbfcgjba', '.aD--EF- E-D-a-fg a--CD-Ca g-e---.e fga-b-a- f-d--.da b-agf-ed e---X---'),
    'sparks': ('dblckjga', 'aD-EFA-- G-FED-a- c-fga-C- G-E--DC- b--abD-C a-f-d-fg agf-ed-g e-X--a--'),
    'light':  ('fcebdgsa', 'C---a-ga G-E-D-E- C-gaC--a b----a-g aDF-A-GF G---FD-b a--D-E-D X-e--ga-'),
    'vow':    ('bjgcdboa', 'F---D-FG A-GFE-D- b-agb-DF E-C--gaC D--EFA-F D-ba--gf e--gbed- X---..e-'),
    'road':   ('dbfcgjba', 'aD--EF-E D-a-f--g a-C-D-F- E--DC-ga b--D-Cb- a-f-d--a g-fga-D- X--a-eg-'),
    'arches': ('dbgcdlsa', 'F--E-D-a bD-F-G-F D--b-agf e-gaC-E- F-DEA--G F-C-a-C- D-E-F-ED X---a-g-'),
    'answer': ('bcjmgbsa', 'd-fab--a g-e-g-CE F-D-a-f- e--ga-C- b--a-g-b D---ba-g a-D--FED E--X--eg'),
    'flame':  ('dbfcgboa', 'aD-EF-A- G-F-D-a- C-D-FA-G E-D-C-eg bD-FG-FD F-Db-a-g e-g-b-ED X--a--eg'),
    'snow':   ('dgblpdfa', 'D--a--.e f-g--b-a f-D---ab C--a-f-- g-b--G-F E-D--a-d a--ga-C- X---e---'),
    'well':   ('bcdmgpda', 'F-E-D--a g-E--C-e f-a-D-ED C-a--g-e dgb-D--- G-F--Db- a-FE--D- X--e-ag-'),
    'hollow': ('gdbcpbsa', 'b-D--ba- f---.df- D-a--D-F E--C--ga b--g-b-G F-D-b--- aDEF-E-D X---.ega'),
    'ice':    ('dpbglcsa', 'aD-EF--A G-b-D--G F---a-DF G-D-b--a C--a-gaC E-G-E--C D---F-ED X-e--g-a'),
    'hammer': ('ddbccgba', 'd-aD-.a- DEF-ED-a b--DF-AG E--GE-DC g-e-C-ga bD-G--FD b-agf-D- X--e-agX'),
    'anvil':  ('dbfcgbsa', 'D-aD-F-A G-FE-Dab a-CF-A-F G-EC--ga b-DG-B-G F-Db-agf e-aD-EFD X-eg-a-X'),
    'giant':  ('gdbfgpda', 'G--FD-b- A-F-ED-a b-a-D-F- C--aC-FA G--F-D-b G-Db--gf aDEF-GFE X----gaX'),
    'rift':   ('dpgadbsa', 'D-.aDEF- G-D-.bg- b-DF-G-B A-E-X-ga aD--AFED b-D-F-ab a-DEF-GF E-X--gaX'),
    'pursuit':('dgpcbjga', 'a-Da-DEF G-bD-G-F D-b-g-bG E--CEG-E F-D-b-DF A-GF-ED- b-ga-b-D X--eg-aX'),
    'crown':  ('bcdjgpda', 'F-A--GFD E-G--EDC aD--EF-A A--GFE-D bD--G-B- G--Db-g- a-FED-EF E-X---a-'),
    'ash':    ('dblcgbsa', '.aD---E- F--D-a-- C-a-f--g e----.eg b--a-gf- D----ba- a---DE-D X-----..'),
    'home':   ('thqslhta', 'aD--ER-E D--u-g-a r-D-a--r e---.dea C--a-f-g u-D-G-E- R---ED-a e-X---..'),
}


@dataclass(frozen=True)
class Event:
    voice: str
    beat: float
    pitch: int
    duration: float
    level: float
    pan: float


class Score:
    def __init__(self, names, tempo=120, seed=1):
        self.tempo = tempo
        self.events = []
        self.rng = Random(seed)
        self.bars = []
        for name in names.split():
            chords, line = PHRASES[name]
            assert len(chords) == len(line.split()) == 8, name
            for chord, bar in zip(chords, line.split()):
                assert len(bar) == 8, (name, bar)
                self.bars.append((VOICES[chord], bar))
        self.length = len(self.bars) * 4

    def play(self, voice, beat, pitch, duration, level, pan=0):
        if level > 0:
            self.events.append(Event(voice, beat, pitch, duration, level, pan))

    def piano(self, beat, n, duration, level, hand=0, slow=False):
        # Subtle hand separation and phrase breathing, returning to tempo on bar lines.
        offset = (.027 if slow else .009) * sin(pi * beat / 2)
        offset += self.rng.uniform(-.012, .012) + hand * .011
        self.play('piano', beat + offset, n, duration, level * self.rng.uniform(.93, 1.05))

    def tune(self, i, level, octave=0, double=0, harmony=0, triplets=False, slow=False):
        chord, bar = self.bars[i]
        grid = [x // 2 + ((2/3 if triplets else .5) if x % 2 else 0) for x in range(9)]
        for j, key in enumerate(bar):
            if key in '-.':
                continue
            end = j + 1
            while end < 8 and bar[end] == '-':
                end += 1
            t = 4 * i + grid[j]
            n = NOTES[key] + octave
            span = grid[end] - grid[j]
            gain = level * (1 + .038 * (min(n, 78) - 69) / 3) * (1 if j % 2 == 0 else .88)
            self.piano(t, n, span * .95 + .17, gain, 1, slow)
            if double and (j % 2 == 0 or span > .6):
                self.piano(t - .018, n - 12, span + .06, gain * double)
            if harmony and (span >= 1 or j == 0):
                # Choose an inner chord tone a third to a sixth below the soprano.
                options = [k for k in range(n - 8, n - 2) if k % 12 in {p % 12 for p in chord[:5]}]
                if options:
                    self.piano(t + .009, options[-1], span + .1, gain * harmony)

    def roll(self, i, pattern, level, pad=.84, slow=False):
        chord = self.bars[i][0]
        step = 4 / len(pattern)
        for j, key in enumerate(pattern):
            if key == '.':
                continue
            pos = step * j
            weight = (1.24 if j == 0 else 1 if j % 2 == 0 else .84)
            duration = min(4 - pos + .02, 3.7 if j == 0 else pad + step)
            self.piano(4*i + pos, chord[int(key)], duration, level * weight, -1, slow)

    def arc(self, i, gain, high=False):
        # Slow, shifting inner voices under the piano.
        notes = self.bars[i][0]
        self.play('cello', i*4 - .11, notes[0]+12, 4.05, gain, .23)
        self.play('violin', i*4 + .08, notes[3]+12, 3.81, gain * .61, -.27)
        if high:
            self.play('violin', i*4 + .78, notes[4]+12, 3.17, gain * .46, -.08)
