"""Round-trip the master files, check the mixes, export MIDI, the listening room and a short suite."""
from pathlib import Path
import base64
import io
import json
import numpy as np
import mido
import soundfile as sf

from render import OUT, RATE, METER, TARGET
from arrange import TITLES, arrange
from instruments import ROOT

# GM instruments are a portable score guide. The game plays the sampled WAV masters.
CHANNELS = {'piano': (0, 0), 'cello': (1, 42), 'violin': (2, 48), 'horn': (3, 60),
            'bow': (4, 42), 'short': (5, 40), 'glass': (6, 10), 'bass': (7, 38),
            'pulse': (8, 39), 'drums': (9, 0)}
DRUM_KEYS = dict(boom=36, drum=41, hit=77, skin=45, snare=38, shaker=54, crash=49,
                 metal=56, gong=52, air=57)


def midi(name, score):
    song = mido.MidiFile(ticks_per_beat=480)
    length = score.length*480
    tempo = song.add_track(name)
    tempo.append(mido.MetaMessage('set_tempo', tempo=mido.bpm2tempo(score.tempo)))
    tempo.append(mido.MetaMessage('time_signature', numerator=4, denominator=4))
    tempo.append(mido.MetaMessage('end_of_track', time=length))
    parts = {}
    for e in score.events:
        voice = 'drums' if e.voice in DRUM_KEYS else 'bow' if e.voice == 'bow2' else e.voice
        pitch = DRUM_KEYS.get(e.voice, e.pitch)
        start = max(0, round(e.beat*480))
        end = min(length, start + round(480*e.duration))
        velocity = max(1, min(122, round(105 * e.level**.72)))
        parts.setdefault(voice, {}).setdefault(pitch, []).append((start, end, velocity))
    for voice, notes in parts.items():
        ch, program = CHANNELS[voice]
        track = song.add_track(voice)
        if ch != 9:
            track.append(mido.Message('program_change', channel=ch, program=program))
        changes = []
        for pitch, items in notes.items():
            # Merge coincident attacks and release a held key before re-striking.
            attacks = {}
            for t, off, vel in items:
                old_end, old_vel = attacks.get(t, (0, 0))
                attacks[t] = max(old_end, off), max(old_vel, vel)
            starts = sorted(attacks)
            for t, following in zip(starts, starts[1:] + [length]):
                end, vel = attacks[t]
                changes.extend(((t, vel, pitch), (min(end, following), 0, pitch)))
        last = 0
        for t, vel, pitch in sorted(changes):
            track.append(mido.Message('note_on' if vel else 'note_off', channel=ch, note=pitch,
                                      velocity=vel, time=t-last))
            last = t
        track.append(mido.MetaMessage('end_of_track', time=length-last))
    path = OUT/'MIDI'/f'Music_{name}.mid'
    path.parent.mkdir(exist_ok=True)
    song.save(path)
    assert abs(mido.MidiFile(path).length - score.length*60/score.tempo) < .001


def audio(name):
    f = OUT/f'Music_{name}.wav'
    assert sf.info(f).subtype == 'PCM_16'
    x, sr = sf.read(f, dtype='float32')
    assert sr == RATE and x.shape[1] == 2 and np.isfinite(x).all()
    assert not x[0].any() and not x[-1].any()
    assert np.abs(x).max() <= .701
    return x


def validate():
    pressure = audio('Critical')
    assert len(pressure) == RATE*32
    for name in TITLES:
        x = audio(name)
        s = arrange(name)
        assert len(x) == RATE*s.length*60/s.tempo
        loudness = METER.integrated_loudness(x)
        assert abs(loudness - TARGET[name.split('_')[-1]]) < .25
        peak = np.abs(x).max()
        if '_' in name:
            assert len(x) % len(pressure) == 0
            combined = x*.5 + .9*np.tile(pressure, (len(x)//len(pressure), 1))
            peak = max(peak, np.abs(combined).max())
            assert peak < .96
        print(f'{name:24s} {len(x)/RATE:5.1f}s  {loudness:.1f} LUFS  max incl. pressure {20*np.log10(peak):.2f} dBFS')
        midi(name, s)
    for area in ('Workshop', 'Depths'):
        a, b = (audio(area+'_'+state) for state in ('Exploration', 'Encounter'))
        assert a.shape == b.shape == (96*RATE, 2)
        # Shared take, positive stereo correlation in every bar. Check for phase loss.
        a, b = a.reshape(48, -1), b.reshape(48, -1)
        corr = (a*b).mean(1)/np.sqrt((a*a).mean(1)*(b*b).mean(1))
        print(area, 'minimum / average bar correlation', round(float(min(corr)), 3), round(float(corr.mean()), 3))
        assert min(corr) > .10


def mix_demo():
    # The first two switches are the same linear fades as the in-game layer changes.
    def field(area, seconds, off, combat, low=None):
        a, b = [audio(area+'_'+stage)[off*RATE:(off+seconds)*RATE] for stage in ('Exploration','Encounter')]
        t = np.arange(len(a), dtype='float32')[:, None] / RATE
        w = np.clip(t-combat, 0, 1)
        x = a*(1-w) + b*w
        if low:
            amount = np.minimum(np.clip((t-low)/.45, 0, 1), np.clip(low+7-t, 0, 1))
            pulse = np.tile(audio('Critical'), (3, 1))[off*RATE:(off+seconds)*RATE]
            x = x*(1-.5*amount) + .9*amount*pulse
        return x

    # Two seconds of release from the previous cue underneath each new downbeat.
    pieces = [audio('Camp')[:26*RATE], field('Workshop', 34, 0, 10, 20),
              audio('Workshop_Guardian')[:18*RATE], field('Depths', 26, 0, 8),
              audio('Depths_Guardian')[96*RATE:], audio('Settlement')[48*RATE:]]
    output = pieces[0]
    dt = 2*RATE
    w = np.linspace(0, 1, dt, dtype='float32')[:, None]
    for x in pieces[1:]:
        overlap = output[-dt:]*(1-w)**1.4 + x[:dt]*np.minimum(1, w*5)
        output = np.concatenate([output[:-dt], overlap, x[dt:]])
    output[:RATE//10] *= np.linspace(0, 1, RATE//10)[:, None]
    output[-4*RATE:] *= np.linspace(1, 0, 4*RATE)[:, None]**1.7
    output *= min(1.31, .855/np.abs(output).max())
    path = OUT/'Embers_Suite.mp3'
    with sf.SoundFile(path, 'w', RATE, 2, format='MP3', compression_level=.1) as stream:
        stream.title = '余烬回声 · 远征组曲'
        stream.album = '余烬回声 / Echoes of Embers'
        stream.comment = (ROOT/'Content/Credits/Embers/Credits.txt').read_text(encoding='utf-8')
        stream.write(output)
    demo, rate = sf.read(path, dtype='float32')
    assert demo.shape == output.shape and rate == RATE and abs(demo).max() < 1
    with sf.SoundFile(path) as stream:
        assert 'Alexander Holm' in stream.comment
    print('Suite', len(demo)/RATE, 's')


def listening_room():
    tracks = {}
    # The optional camp solo belongs to the player, separate from the nine-cue arrangement.
    titles = TITLES.copy()
    if (OUT/'Music_CampFirstLight.wav').is_file():
        titles['CampFirstLight'] = '长夜将明'
    for name, title in titles.items():
        x = audio(name)
        if name == 'CampFirstLight':
            assert len(x) == RATE*192
        buf = io.BytesIO()
        sf.write(buf, x, RATE, format='MP3', compression_level=.32)
        buf.seek(0)
        decoded, rate = sf.read(buf, dtype='float32')
        assert rate == RATE and decoded.shape == x.shape and np.abs(decoded).max() < 1
        tracks[name] = dict(title=title, duration=len(x)/RATE, audio=base64.b64encode(buf.getvalue()).decode())
    template = Path(__file__).with_name('listen.html').read_text(encoding='utf-8')
    assert template.count('__EMBERS_TRACKS__') == 1
    output = template.replace('__EMBERS_TRACKS__', json.dumps(tracks, ensure_ascii=False))
    (OUT/'Embers.html').write_text(output, encoding='utf-8')
    print(len(tracks), 'tracks embedded,', sum(t['duration'] for t in tracks.values()), 'seconds')


if __name__ == '__main__':
    validate()
    mix_demo()
    listening_room()
