"""Render the original expedition score to PCM for Unreal import (Python 3, NumPy)."""
from pathlib import Path
import wave

import numpy as np


RATE = 32000
OUTPUT = Path(__file__).resolve().parents[2] / "Saved/ExpeditionAuthoring/Music"
STAGES = ("Exploration", "Encounter", "Guardian")

# Eight bars per region. All stages keep the same motif so the change in the room is audible.
REGIONS = {
    "Workshop": {
        "tempo": 88, "bass": (38, 38, 34, 36, 38, 41, 36, 33),
        "motif": (57, 60, 62, 65, 62, 60, 57, 55),
    },
    "Depths": {
        "tempo": 76, "bass": (40, 43, 38, 45, 40, 47, 45, 38),
        "motif": (71, 66, 67, 74, 76, 71, 69, 66),
    },
}


def render(region, stage):
    score = REGIONS[region]
    beat = 60 / score["tempo"]
    size = round(32 * beat * RATE)
    mix = np.zeros((size, 2))
    phase = STAGES.index(stage)
    icy = region == "Depths"

    def place(voice, when, pan):
        start = round(when * beat * RATE) % size
        left = np.sqrt((1 - pan) / 2)
        right = np.sqrt((1 + pan) / 2)
        stereo = voice[:, None] * (left, right)
        # Wrap reverberation and sustained notes into the opening of the loop.
        head = min(len(voice), size - start)
        mix[start:start + head] += stereo[:head]
        mix[:len(voice) - head] += stereo[head:]

    def note(pitch, when, beats, kind, gain, pan=0):
        t = np.arange(round(beats * beat * RATE)) / RATE
        omega = 2 * np.pi * 440 * 2 ** ((pitch - 69) / 12)
        if kind == "pad":
            voice = np.sin(omega * t) + .27 * np.sin(2.002 * omega * t) + .12 * np.sin(3 * omega * t)
            env = np.sin(np.pi * t / (beats * beat)) ** 2
        elif kind == "bell":
            voice = np.sin(omega * t) + .35 * np.sin((2.71 if icy else 2.17) * omega * t) * np.exp(-3 * t)
            env = (1 - np.exp(-65 * t)) * np.exp(-4.4 * t / (beats * beat))
        else:
            voice = np.sin(omega * t + 3.2 * (1 - np.exp(-25 * t))) + .15 * np.sin(2 * omega * t)
            env = (1 - np.exp(-145 * t)) * np.exp(-4.8 * t / (beats * beat))
        # All releases reach zero, including tails wrapped across the loop boundary.
        fade = min(len(t), round(.04 * RATE))
        env[-fade:] *= np.linspace(1, 0, fade)
        place(voice * env * gain, when, pan)

    for bar, root in enumerate(score["bass"]):
        start = 4 * bar
        motif = score["motif"][bar]
        pan = -.28 if bar % 2 == 0 else .28
        note(root, start - .4, 4.8, "pad", .15)
        note(root + (19 if icy else 7), start, 4.4, "pad", .065, -pan)
        note(motif, start + (.5 if icy else 1), 2.5, "bell", .12, pan)
        note(motif - 5, start + (2.25 if icy else 3), 1.7, "bell", .055, -pan)
        if phase >= 1:
            for off in ((0, 1.5, 3) if icy else (0, 2, 3.5)):
                note(root - 5, start + off, .75, "pulse", .16 if off == 0 else .11)
        if phase == 2:
            note(root + 12, start + .75, .8, "bell", .085, -.35)
            note(root + 19, start + 2.5, .8, "bell", .085, .35)
            note(root, start + 3.25, .55, "pulse", .13)
    # Leave headroom for telegraphs, footsteps and impact cues. Each stage keeps its relative dynamics.
    pcm = (np.clip(mix, -.75, .75) * 32767).astype("<i2")
    target = OUTPUT / f"Music_{region}_{stage}.wav"
    with wave.open(str(target), "wb") as stream:
        stream.setparams((2, 2, RATE, 0, "NONE", "not compressed"))
        stream.writeframes(pcm.tobytes())


if __name__ == "__main__":
    OUTPUT.mkdir(parents=True, exist_ok=True)
    for area in REGIONS:
        for intensity in STAGES:
            render(area, intensity)
