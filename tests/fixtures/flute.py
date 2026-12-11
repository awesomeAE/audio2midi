"""Self-made fixtures with known velocities, rendered later by ./render (Apple DLS GM synth).
Writes <name>.events.json (for render) and <name>.truth.json (notes with their true velocity)."""

import json
import sys
from pathlib import Path

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
PIANO, BASS, STRINGS, FLUTE = 0, 33, 48, 73


def write(name, notes, tail=2.0):
    """notes: (part, program, channel, pitch, start, end, velocity)"""
    events = []
    programs = {}
    for part, program, channel, pitch, start, end, velocity in notes:
        programs[channel] = program
        events += [
            {"t": start, "type": "on", "channel": channel, "a": pitch, "b": velocity},
            {"t": end, "type": "off", "channel": channel, "a": pitch, "b": 0},
        ]
    events += [
        {"t": 0.0, "type": "program", "channel": c, "a": p, "b": 0}
        for c, p in programs.items()
        if c != 9
    ]
    duration = max(n[5] for n in notes) + tail
    (out / f"{name}.events.json").write_text(
        json.dumps({"duration": duration, "events": events})
    )
    truth = [
        {
            "part": n[0],
            "program": n[1],
            "channel": n[2],
            "pitch": n[3],
            "start": n[4],
            "end": n[5],
            "velocity": n[6],
        }
        for n in notes
    ]
    (out / f"{name}.truth.json").write_text(json.dumps(truth, indent=1))


# 4. A flute melody shaped in phrases (crescendo, accents) over a steady string pad and bass.
notes = []
melody = [72, 74, 76, 77, 79, 77, 76, 74, 72, 76, 79, 84, 83, 81, 79, 77]
for i, pitch in enumerate(melody):
    start = 0.5 + i * 0.5
    velocity = 40 + (i % 8) * 10 if i < 8 else (115 if i % 4 == 0 else 55)
    notes.append(("flute", FLUTE, 2, pitch, start, start + 0.45, velocity))
for bar in range(4):
    start = 0.5 + bar * 2.0
    for pitch in [60, 64, 67] if bar % 2 == 0 else [57, 60, 64]:
        notes.append(("strings", STRINGS, 3, pitch, start, start + 1.95, 70))
    notes.append(("bass", BASS, 1, 36 if bar % 2 == 0 else 33, start, start + 1.9, 80))
write("4-flute-over-pad", notes)
