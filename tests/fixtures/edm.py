import json
import wave

import numpy as np

rng = np.random.default_rng(20261211)
sr = 44100
b = 60 / 126
x = np.zeros(sr * 13)
rows = []


def note(when, length, pitch, velocity, program, kind):
    start = 0.36 + when * b
    dur = length * b
    n = min(round(dur * sr), len(x) - round(start * sr))
    t = np.arange(n) / sr
    f = 440 * 2 ** ((pitch - 69) / 12)
    if kind == "kick":
        sig = np.sin(2 * np.pi * (45 * t + 4.1 * (1 - np.exp(-t * 48)))) * np.exp(
            -t * 12
        )
        gain = 0.60
    elif kind == "snare":
        sig = (rng.normal(0, 0.35, n) + 0.28 * np.sin(2 * np.pi * 182 * t)) * np.exp(
            -t * 22
        )
        gain = 0.25
    elif kind == "hat":
        u = rng.normal(0, 0.22, n + 1)
        sig = np.diff(u) * np.exp(-t * 54)
        gain = 0.15
    else:
        phase = 2 * np.pi * f * t
        if kind == "bass":
            sig = (
                0.76 * np.sin(phase)
                + 0.17 * np.sin(2 * phase)
                + 0.12 * np.sin(3 * phase)
            ) * np.exp(-t * 3)
            gain = 0.24
        elif kind == "lead":
            sig = (
                (np.sin(phase) + 0.34 * np.sin(2 * phase) + 0.18 * np.sin(3 * phase))
                * 0.57
                * np.exp(-t * 5)
            )
            gain = 0.17
        else:
            sig = sum(np.sin(phase * k) / k for k in range(1, 8)) * 0.24
            sig *= 0.40 + 0.60 * np.minimum(1, np.mod(when + t / b, 1) * 2.1)
            gain = 0.13
    env = np.minimum(
        1, (t + 0.000001) / (0.002 if kind in ("kick", "hat", "snare") else 0.010)
    ) * np.minimum(1, np.maximum(0, (dur - t) / 0.018))
    i = round(start * sr)
    x[i : i + n] += sig * env * gain * velocity / 100
    rows.append(
        {
            "start": start,
            "end": start + dur,
            "pitch": pitch,
            "velocity": velocity,
            "program": program,
            "channel": 9 if kind in ("kick", "snare", "hat") else 0,
            "part": kind,
        }
    )


roots = [45, 41, 48, 43, 45, 41]
lead = [81, 84, 86, 84, 79, 77, 79, 84, 88, 86, 84, 81]
for bar, root in enumerate(roots):
    off = bar * 4
    for j in range(4):
        note(off + j, 0.43, 36, 110, 0, "kick")
        note(off + j + 0.5, 0.18, 42, 70 + j * 6, 0, "hat")
        if j in (1, 3):
            note(off + j, 0.32, 38, 95, 0, "snare")
    for j in range(8):
        note(
            off + j * 0.5 + 0.018,
            0.38,
            root + (12 if j in [3, 7] else 0),
            [82, 98, 75, 92][j % 4],
            38,
            "bass",
        )
    for p in (root + 12, root + (15 if root == 45 else 16), root + 19, root + 24):
        note(off + 0.13, 3.54, p, 73 if bar % 2 == 0 else 89, 89, "pad")
    for j in range(4):
        note(
            off + j + 0.25,
            0.33,
            lead[(bar * 4 + j) % len(lead)],
            66 + 14 * j,
            81,
            "lead",
        )
y = np.asarray(np.tanh(x * 1.12) * 0.94 * 32767, dtype="<i2")
with wave.open("edm-reference.wav", "wb") as out:
    out.setparams((1, 2, sr, 0, "NONE", "not compressed"))
    out.writeframes(y.tobytes())
with open("edm-reference.truth.json", "w") as f:
    json.dump(rows, f)
print(len(rows), "reference notes", len(x) / sr, "seconds")
