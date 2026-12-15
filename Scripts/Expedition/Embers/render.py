"""48 kHz sampler, circular room and mastering for the nine Embers loops."""
from functools import lru_cache
import sys
import numpy as np
from scipy import signal, ndimage
import soundfile as sf
import pyloudnorm as pyln

from arrange import arrange, TITLES
from instruments import CACHE, ROOT

RATE = 48000
OUT = ROOT / 'SourceArt/Music/Embers'
BOWED = {'violin', 'cello', 'horn'}
SPICCATO = {'bow', 'bow2', 'short'}
DRUMS = {'snare', 'boom', 'hit', 'skin', 'drum', 'crash', 'gong', 'air', 'shaker', 'metal'}
GAIN = dict(piano=1, violin=.81, cello=.82, horn=.88, bow=.91, bow2=.91, short=.7,
            bass=1.45, pulse=.95, glass=.66, air=.74, boom=1.57, drum=1.44, snare=.92, skin=1.13,
            shaker=.61, gong=.73, crash=.58, hit=.88, metal=.54)
LEAD = dict(piano=.012, cello=.14, violin=.16, horn=.069, bow=.045, bow2=.045, short=.071)
TARGET = dict(Camp=-20.5, Settlement=-21, Critical=-22.0, Exploration=-20.5, Encounter=-18.5, Guardian=-18)
METER = pyln.Meter(RATE)


def filter_audio(x, cut, kind='low', order=2):
    sos = signal.butter(order, cut, btype=kind, fs=RATE, output='sos')
    return signal.sosfilt(sos.astype('float32'), x, axis=0)


@lru_cache(None)
def roots(group):
    return sorted(int(p.stem) for p in (CACHE/group).iterdir() if p.suffix in ('.wav', '.flac'))


def normalize(x):
    # Equalise recordings by the loudest 80 ms, leaving the decay and dynamics intact.
    size = RATE * 8 // 100
    a = x[:len(x)//size*size].reshape(-1, size*2)
    rms = np.sqrt((a*a).mean(1).max())
    return x * (.09 / max(rms, .0001))


@lru_cache(300)
def recording(voice, pitch, layer):
    if voice in DRUMS:
        path = CACHE/'drums'/f'{voice}.wav'
        base = 60
    else:
        group = f'key{layer}' if voice == 'piano' else voice
        base = min(roots(group), key=lambda p: abs(p - pitch))
        path = CACHE/group/(str(base) + ('.flac' if voice == 'piano' else '.wav'))
    with sf.SoundFile(path) as reader:
        rate = reader.samplerate
        # Take a steady bow from inside the recording. Attack and release follow each phrase.
        if voice in BOWED:
            reader.seek(int(rate * {'violin': 2.24, 'cello': 1.45, 'horn': .31}[voice]))
        seconds = 6 if voice in DRUMS else .66 if voice in SPICCATO else 4.3
        x = reader.read(int(rate * seconds), dtype='float32', always_2d=True)
    if x.shape[1] == 1:
        x = x.repeat(2, 1)
    ratio = RATE / rate * 2 ** ((base - pitch)/12)
    if ratio != 1:
        # Limit extreme high frequencies before interpolation.
        if ratio < .91:
            x = filter_audio(x, 18000 * ratio)
        grid = np.arange(0, len(x)-1, 1/ratio)
        x = np.column_stack([np.interp(grid, np.arange(len(x)), c) for c in x.T]).astype('float32')
    if voice == 'piano':
        x = filter_audio(x, (5100, 9000, 13800)[layer//4 - 1])
    elif voice in ('shaker', 'metal', 'snare', 'crash', 'air', 'skin'):
        x = filter_audio(x, 5700 if voice in ('skin', 'metal') else 8200)
        x = filter_audio(x, 130 if voice == 'skin' else 240, 'high')
    elif voice in ('drum', 'boom'):
        x = filter_audio(x, 1600)
    x = normalize(x)
    # Slightly narrow the close microphones for a stable centre on headphones.
    return x*.81 + x[:, ::-1]*.19


@lru_cache(None)
def synth(voice, pitch):
    t = np.arange(4*RATE)/RATE
    w = 2*np.pi*440*2**((pitch-69)/12)
    if voice == 'pulse':
        p = w*(t+.016*(1-np.exp(-59*t)))
        x = (np.sin(p)+.38*np.sin(2*p)+.14*np.sin(3*p))*(1-np.exp(-250*t))*np.exp(-16*t)
    elif voice == 'glass':
        x = (np.sin(w*t)+.44*np.sin(2.006*w*t)*np.exp(-2*t)+.16*np.sin(4.19*w*t)*np.exp(-4*t))
        x *= (1-np.exp(-60*t))*np.exp(-1.75*t)
    else:
        x = np.sin(w*t) + .47*np.sin(2*w*t) + .17*np.sin(3*w*t)
        x *= (1-np.exp(-35*t))*np.exp(-.56*t)
    return normalize(np.column_stack([x, x]).astype('float32'))


def play(event, seconds):
    v, n = event.voice, event.pitch
    if v in ('pulse', 'bass', 'glass'):
        src = synth(v, n)
    else:
        layer = 4 if event.level < .55 else 8 if event.level < .971 else 12
        src = recording(v, n, layer if v == 'piano' else 0)
    attack = {'violin': .32, 'cello': .29, 'horn': .155, 'bass': .032}.get(v, .0014)
    tail = .38 if v in BOWED else .13 if v in SPICCATO else .29 if v == 'piano' else .16
    length = min(len(src), round((seconds + tail)*RATE))
    gain = GAIN[v] * event.level
    if v == 'piano':
        # Close high strings die quickly, but their initial attack still carries.
        gain *= min(1, 1 - .008*(n-76))
    y = src[:length] * gain
    if event.pan:
        y *= np.sqrt([1-event.pan, 1+event.pan])
    a = min(length, round(attack*RATE))
    r = min(length-a, round(tail*RATE))
    y[:a] *= np.sin(np.linspace(0, np.pi/2, a))[:, None]**2
    if r:
        y[-r:] *= np.linspace(1, 0, r)[:, None]**(2.6 if v == 'piano' else 1.4)
    return y


def add_loop(mix, start, x):
    start %= len(mix)
    split = min(len(x), len(mix) - start)
    mix[start:start+split] += x[:split]
    if split < len(x):
        mix[:len(x)-split] += x[split:]


def hall(dry, sends, rt, amount):
    # Synthetic stereo hall. Fold the convolution tail back over the loop start.
    rng = np.random.default_rng(827)
    t = np.arange(round(rt*RATE)) / RATE
    for channel in (0, 1):
        ir = rng.normal(size=len(t)) * np.exp(-6.91*t/rt) * (1-np.exp(-24*t))
        ir = filter_audio(ir.astype('float32'), 5500)
        ir = filter_audio(ir, 185, 'high')
        ir /= np.linalg.norm(ir)
        for delay, gain in zip((.012, .023, .051, .083), (.32, -.23, .18, -.14)):
            ir[round((delay + channel*.0029)*RATE)] += gain
        src = sends[:, channel]*.75 + sends[:, 1-channel]*.25
        wet = signal.oaconvolve(src, ir) * amount
        add_loop(dry[:, channel], round(.021*RATE), wet)


def master(mix, target):
    # Circular filtering and a stereo-linked peak envelope preserve the seam.
    mix = filter_audio(np.concatenate([mix[-RATE:], mix]), 29, 'high')[RATE:]
    mix *= 10**((target - METER.integrated_loudness(mix))/20)
    frame = RATE//1000
    for _ in range(2):
        peaks = np.abs(mix).reshape(-1, frame*2).max(1)
        envelope = ndimage.maximum_filter1d(peaks, 91, mode='wrap')
        trim = ndimage.gaussian_filter1d(np.minimum(1, .69 / np.maximum(.001, envelope)), 16, mode='wrap')
        mix *= np.interp(np.arange(len(mix))/frame, np.arange(len(trim)), trim, period=len(trim))[:, None]
        mix *= min(.70 / np.abs(mix).max(), 10**((target-METER.integrated_loudness(mix))/20))
    return mix


def render(name):
    s = arrange(name)
    beat = 60/s.tempo
    mix = np.zeros((round(s.length * beat * RATE), 2), 'float32')
    sends = np.zeros_like(mix)
    for event in s.events:
        voice = event.voice
        pos = round((event.beat*beat - LEAD.get(voice, 0))*RATE)
        y = play(event, event.duration*beat)
        send = .08 if voice in ('bass', 'pulse', 'drum', 'boom') else .54 if voice in DRUMS else 1
        add_loop(mix, pos, y)
        add_loop(sends, pos, y*send)
    broad = name.startswith('Depths') or name in ('Camp', 'Settlement', 'Critical')
    hall(mix, sends, 3.15 if broad else 2.42, .32 if broad else .25)
    target = TARGET[name.split('_')[-1]]
    mix = master(mix, target)
    # Put the seam just ahead of the attack, preserving the offset across all
    # layers. A 3 ms raised cosine at either side also makes standalone stops safe.
    mix = np.roll(mix, round(.072*RATE), axis=0)
    edge = np.sin(np.linspace(0, np.pi/2, round(.003*RATE)))[:, None]**2
    mix[:len(edge)] *= edge
    mix[-len(edge):] *= edge[::-1]
    OUT.mkdir(parents=True, exist_ok=True)
    sf.write(OUT/f'Music_{name}.wav', mix, RATE, subtype='PCM_16')
    print(name, len(mix)/RATE, 's', round(METER.integrated_loudness(mix), 2), 'LUFS',
          round(20*np.log10(abs(mix).max()), 2), 'dBFS', flush=True)


if __name__ == '__main__':
    for track in sys.argv[1:] or TITLES:
        render(track)
