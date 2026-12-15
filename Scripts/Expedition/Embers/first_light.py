"""Render the camp loop, the OST with a coda and the solo piano reduction.

Run with --study PATH to also generate an isolated sample-based listening
copy under Saved. It is deliberately separate from every game-facing export.
"""
import argparse
from pathlib import Path
from functools import lru_cache
from scipy.signal import resample_poly, sosfilt
import numpy as np
import soundfile as sf
import mido

from instruments import ROOT, CACHE
from score import Event
from render import RATE, METER, OUT, LEAD, add_loop, play, hall, filter_audio, master
from first_light_score import BAR, BPM, KEY, TICK, timing, compose, bar_chords

NAME = 'Music_CampFirstLight'
ALBUM = OUT/'FirstLight'
STUDY = CACHE.parent/'PianoStudy'
LEAD_IN = .093

# The strings complete long phrases in the gaps left by the right hand.
# Each pair is held for half a bar. Dot = let the keyboard sing alone.
ANSWER = (
    '.. .. .. .. .1 3- 12 1-',
    '3- 25 6- 53 41 35 34 2r',
    '1- .x y2 3- 46 53 67 8-',
    '16 35 67 5- 34 32 4- 2r',
    '.. .. .. .. .. .. .1 32',
    '3- 24 5- 72 31 35 64 2R',
    '53 25 68 75 84 53 67 8-',
    '31 2- .1 .. .. .. .. ..',
    '.. .. .. ..',
)


def answer_lines():
    for section, phrases in enumerate(ANSWER):
        for index, pair in enumerate(phrases.split()):
            for k, key in enumerate(pair):
                if key in '.-':
                    continue
                start = (section*8 + index)*BAR + k*8
                end = start + (16 if pair[1] == '-' else 8)
                yield start, end, KEY[key]


def place(dst, when, sound):
    add_loop(dst, round((LEAD_IN+when)*RATE), sound)


def keyboard(dst, notes, samples):
    for strike in notes:
        n, weight = strike.key, strike.weight
        is_top = strike.hand == 'right' and weight > .54
        length = strike.damp-strike.at
        # Carry high strings with the pedal, ending bass notes cleanly at changes.
        pad = .17 if is_top else .03
        # Select the brighter hammer layer for accented treble without increasing loudness.
        touch = weight * (1.14 if is_top else 1.04)
        event = Event('piano', 0, n, 0, touch, np.clip((n-63)*.006, -.165, .175))
        y = play(event, length+pad) * (weight/touch)
        if samples and is_top and n in samples:
            # Crossfade the isolated attack into the natural grand's longer tail.
            attack = samples[n]
            count = min(len(y), len(attack))
            a = np.linspace(0, 1, count, dtype='float32')[:, None]
            y[:count] *= .75 + .25*np.sin(a*np.pi/2)**2
            y[:count] += .56*weight*attack[:count]
        place(dst, strike.at-LEAD['piano'], y)


@lru_cache(None)
def resonance(midi, choir):
    # A quiet bowed foundation and a breath-like high halo, no recorded voices.
    rate = 12000
    time = np.arange(rate*4, dtype='float32')/rate
    freq = 440 * 2**((midi-69)/12)
    rng = np.random.default_rng(midi+7)
    result = np.zeros((len(time), 2), dtype='float32')
    for cents, pan in ((-5.6, -.62), (-1., .24), (3.7, .58), (1., -.27)):
        phase = rng.uniform(0, 2*np.pi)
        w = 2*np.pi*freq*2**(cents/1200)
        angle = w*time + .14*np.sin(time*29+phase) + .33*np.sin(time*3.1+phase)
        for part in range(1, 15 if choir else 5):
            if choir:
                hz = freq*part
                amp = (.62*np.exp(-((hz-670)/235)**2) + .31*np.exp(-((hz-1070)/185)**2)
                       + .12*np.exp(-((hz-2460)/360)**2) + .16) / part**.76
            else:
                amp = 1/part**2.05
            result += (amp*np.sin(angle*part+phase))[:, None]*np.sqrt([1-pan, 1+pan])
    return resample_poly(result * (.086 / np.sqrt(np.mean(result**2))), RATE, rate, axis=0)


def presence(x, sampled):
    # Broad bell filters keep the bass open under the crossing middle voices.
    bands = ((97, .76, 3.4), (446, .98, -2.55), (1920, .83, 1.8),
             (5190, 1.04, 4.2 if sampled else 7.25))
    filters = []
    for hz, q, db in bands:
        a = 10**(db/40)
        w = 2*np.pi*hz/RATE
        c, d = -2*np.cos(w), np.sin(w)/(2*q)
        filters.append(np.array([1+d*a, c, 1-d*a, 1+d/a, c, 1-d/a])/(1+d/a))
    padded = np.concatenate([x[-RATE:], x])
    return sosfilt(np.asarray(filters, 'float32'), padded, axis=0)[RATE:]


def swell(dst, note, start, duration, level, choir=False):
    duration += .49
    n = round(duration*RATE)
    t = np.arange(n, dtype='float32')/RATE
    env = np.minimum(1, t/(.60 if choir else .28))*np.minimum(1, (duration-t)/.62)
    env *= .82 + .18*np.sin(np.pi*t/duration)
    place(dst, start-.13, resonance(note, choir)[:n]*(env[:, None]*level))


def ensemble(dst, bars):
    def string(voice, pitch, start, end, level, pan):
        e = Event(voice, 0, pitch, 0, level, pan)
        place(dst, start-LEAD[voice], play(e, end-start+.04))

    for i, (chords, _) in enumerate(bars):
        section, j = divmod(i, 8)
        power = (.70, 1., .88, 1.07, .28, .90, 1.13, .54, .34)[section]
        if section == 0:
            power *= .75+.04*j
        if section == 7:
            power *= 1.14 - j*.13
        if section == 8 and j == 3:
            power = 0
        for first, stop, v in bar_chords(chords):
            start, end = timing(BAR*i+first), timing(BAR*i+stop)
            root = v[0] - 12 if v[0] > 39 else v[0]
            swell(dst, root, start, end-start, .48*power)
            string('cello', v[2], start, end, .28*power, .22)
            if section != 4 or j >= 5:
                string('violin', v[3]+12, start, end, .139*power, -.30)
            if section in (1, 3, 5, 6):
                swell(dst, v[4], start, end-start, .15*power, True)
    for start, end, pitch in answer_lines():
        # Paired upper lines rise into the second half of the piece.
        swell(dst, pitch, timing(start), timing(end)-timing(start), .113, True)
        string('violin', pitch, timing(start), timing(end), .159, .12)


def generate(ending, solo=False, samples=None):
    bars, notes, _ = compose(ending)
    duration = len(bars)*BAR*TICK + (4 if ending else 0)
    mix = np.zeros((round(RATE*duration), 2), 'float32')
    keyboard(mix, notes, samples)
    if ending:
        # Keep the coda dry of any pickup from the opening.
        mix[-RATE:] = 0
    # A little extra hammer presence, plus diffuse reflections behind the piano.
    mix += .29*filter_audio(mix, 1550, 'high')
    delay = round(2*TICK*RATE)
    mix += np.roll(mix[:, ::-1], delay, axis=0)*.052
    hall(mix, mix.copy(), 3.7 if solo else 3.48, .337 if solo else .298)
    mix = presence(mix, samples is not None)
    if not solo:
        bed = np.zeros_like(mix)
        ensemble(bed, bars)
        if ending:
            bed[-RATE:] = 0
        hall(bed, bed.copy(), 4.35, .45)
        mix += bed
    if ending:
        mix[-4*RATE:] *= np.cos(np.linspace(0, np.pi/2, 4*RATE))[:, None]**2
    mix = master(mix, -17.6 if ending else -20.5)
    edge = np.sin(np.linspace(0, np.pi/2, 144))[:, None]**2
    mix[:len(edge)] *= edge
    mix[-len(edge):] *= edge[::-1]
    return mix


def export_recording(path, audio, subtitle, study=False):
    credits = (ROOT/'Content/Credits/Embers/Credits.txt').read_text(encoding='utf8')
    if study:
        credits = ('Local sampling study using short filtered piano attacks from Dreamtale - Intro, '
                   '02:03–02:50. Not included in game assets.\n' + credits)
    formats = {'mp3': dict(format='MP3', compression_level=.055)}
    if not study:
        formats['flac'] = dict(format='FLAC', subtype='PCM_24')
    for extension, settings in formats.items():
        with sf.SoundFile(path.with_suffix('.'+extension), 'w', RATE, 2, **settings) as stream:
            stream.title = '长夜将明 · '+subtitle
            stream.album = '余烬回声 / Echoes of Embers'
            stream.comment = credits
            stream.write(audio)
    x, sr = sf.read(path, dtype='float32')
    assert sr == RATE and audio.shape == x.shape and np.abs(x).max() < .98
    print(path.name, len(x)/RATE, 's', round(METER.integrated_loudness(x), 2), 'LUFS', flush=True)


def export_midi(ending):
    bars, notes, pedal = compose(ending)
    song = mido.MidiFile(ticks_per_beat=960)
    seconds = len(bars)*BAR*TICK + (4 if ending else 0)
    total = round(seconds*1280)
    track = song.add_track('First Light')
    track.append(mido.MetaMessage('set_tempo', tempo=mido.bpm2tempo(BPM)))
    track.append(mido.MetaMessage('time_signature', numerator=4, denominator=4))
    track.append(mido.MetaMessage('key_signature', key='G#m'))
    track.append(mido.MetaMessage('end_of_track', time=total))
    for part, (role, patch) in enumerate((('right', 0), ('left', 0), ('strings', 48))):
        tr = song.add_track(role)
        tr.append(mido.Message('program_change', channel=part, program=patch))
        changes = []

        def note(t1, t2, p, gain):
            velocity = min(120, int(100 * gain**.78))
            changes.append((t1, mido.Message('note_on', channel=part, note=p, velocity=velocity)))
            changes.append((t2, mido.Message('note_off', channel=part, note=p, velocity=0)))

        if role == 'strings':
            for t1, t2, key in answer_lines():
                note(timing(t1), timing(t2)-.03, key, .27)
        else:
            for n in notes:
                if n.hand == role:
                    note(n.at, n.lift, n.key, n.weight)
            for down, up in pedal:
                for t, val in ((down, 92), (up, 0)):
                    changes.append((t, mido.Message('control_change', channel=part, control=64, value=val)))
        last = 0
        for t, event in sorted(changes, key=lambda v: v[0]):
            tick = min(total, round((t+LEAD_IN)*1280))
            tr.append(event.copy(time=tick-last))
            last = tick
        tr.append(mido.MetaMessage('end_of_track', time=total-last))
    path = ALBUM/('FirstLight.mid' if ending else 'FirstLight_Loop.mid')
    song.save(path)
    assert abs(mido.MidiFile(path).length - seconds) < .001


def main():
    args = argparse.ArgumentParser()
    args.add_argument('--study', type=Path, help='Optional local six-channel source for the sampling demo')
    args.add_argument('--study-only', action='store_true')
    options = args.parse_args()
    if not options.study_only:
        ALBUM.mkdir(parents=True, exist_ok=True)
        for ending in (False, True):
            export_midi(ending)
            x = generate(ending)
            if ending:
                export_recording(ALBUM/'FirstLight.mp3', x, '钢琴与弦乐')
            else:
                sf.write(OUT/(NAME+'.wav'), x, RATE, subtype='PCM_16')
                print(NAME, len(x)/RATE, 's', round(METER.integrated_loudness(x), 2), 'LUFS', flush=True)
        export_recording(ALBUM/'FirstLight_Solo.mp3', generate(True, solo=True), '钢琴独奏')
    if options.study:
        from first_light_study import bank
        STUDY.mkdir(parents=True, exist_ok=True)
        export_recording(STUDY/'FirstLight_Sampled.mp3', generate(True, samples=bank(options.study)),
                         '本地采样试听', True)
    elif options.study_only:
        args.error('--study-only requires --study')


if __name__ == '__main__':
    main()
