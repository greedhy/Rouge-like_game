"""Optional local sampling study. The UE master never loads this module.

Given the user's six-channel source, recover short harmonic attacks from the
first bars of the chosen piano passage. Only the locally auditioned version
uses these fragments. No extracted keys or source clips are saved.
"""
import numpy as np
from scipy import signal
import soundfile as sf
from render import RATE, normalize

# Key, seconds after 02:03, channel with the clearest fundamental, usable length.
ATTACKS = {
    63: (10.872, 1, .41),
    64: (7.099, 0, .31),
    66: (5.991, 4, .44),
    68: (10.098, 0, .54),
    70: (.933, 0, .47),
    71: (1.458, 0, .31),
    73: (7.106, 4, .49),
    75: (5.998, 1, .36),
    76: (5.620, 5, .34),
    78: (3.910, 5, .51),
    80: (2.938, 5, .39),
}


def partials(y, pitch, rate):
    # Keep piano partials, reject the surrounding bass, chords and diffuse noise.
    # The bandwidth grows to accommodate the slight stretch of the treble strings.
    f0 = 440 * 2**((pitch-69)/12)
    freq = np.fft.rfftfreq(rate*2, 1/rate)
    spectrum = np.fft.rfft(y, n=rate*2)
    mask = np.zeros_like(freq)
    for k in range(1, min(18, int(11500/f0))+1):
        centre = k*f0 * (1+.00031*(k*k-1))
        width = 10 + 1.7*k + (k*f0)*.003
        mask += np.exp(-.5*((freq-centre)/width)**2)
    recovery = np.fft.irfft(spectrum*mask)[:len(y)]
    return recovery


def bank(path):
    with sf.SoundFile(path) as f:
        rate = f.samplerate
        if f.channels != 6 or rate != 44100 or len(f) < rate*170:
            raise ValueError('These attack markers refer to the six-channel 44.1 kHz Intro recording.')
        f.seek(rate*123)
        passage = f.read(47*rate)
    keys = {}
    for pitch, (onset, channel, length) in ATTACKS.items():
        start = round((onset-.125)*rate)
        sample = passage[start:start+round((length+.235)*rate), channel]
        isolated = partials(sample, pitch, rate)
        # Anchor the onset 12 ms after the sample start, matching the piano renderer.
        begin = round(.113*rate)
        isolated = isolated[begin:begin+round(length*rate)]
        isolated = signal.resample_poly(isolated, RATE, rate).astype('float32')
        t = np.arange(len(isolated))/RATE
        isolated *= np.minimum(1, t/.013)**2 * np.cos(np.clip((t/length-.39)/.61, 0, 1)*np.pi/2)**2
        keys[pitch] = normalize(np.column_stack([isolated, isolated]))
    return keys
