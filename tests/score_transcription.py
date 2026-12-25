"""Score exported performance MIDI against a timed MIDI or fixtures/edm.py truth file.

uv run --with pretty-midi tests/score_transcription.py truth.mid result.mid --start 45 --duration 18
Use the original timeline for truth and the clipped timeline for result.
"""
import argparse
import json
from pathlib import Path

import pretty_midi


def read(path):
    if path.suffix == ".json":
        return [(n["start"], n["end"], n["pitch"], n["channel"] == 9)
                for n in json.loads(path.read_text())]
    midi = pretty_midi.PrettyMIDI(str(path))
    # pretty_midi omits MIDI marker events.
    import mido
    offset = next((float(m.text.split("=")[1]) for m in mido.MidiFile(path).tracks[0]
                   if m.type == "marker" and m.text.startswith("muscriptor:bar_offset=")), 0)
    return [(n.start - offset, n.end - offset, n.pitch, i.is_drum)
            for i in midi.instruments for n in i.notes]


def f1(truth, predicted, drums):
    # Ordered one-to-one matching per MIDI pitch, including exact GM drum keys.
    def events(rows):
        return sorted((p, a) for a, _, p, d in rows if d == drums and a >= 0)
    ref, got = events(truth), events(predicted)
    if not ref:
        return None
    j = hits = 0
    for p, t in ref:
        while j < len(got) and got[j] < (p, t - 0.05):
            j += 1
        if j < len(got) and got[j] <= (p, t + 0.05):
            hits += 1
            j += 1
    return round(200 * hits / (len(ref) + len(got)), 2)


def harmony(truth, predicted, duration):
    # All pitched parts, independent of track names and octave.
    def active(rows, t):
        return {p % 12 for a, b, p, d in rows if not d and a <= t < b}
    scores = []
    for frame in range(int(duration * 20)):
        t = (frame + 0.5) / 20
        ref = active(truth, t)
        if len(ref) >= 3:
            got = active(predicted, t)
            scores.append(len(ref & got) / len(ref | got))
    return round(100 * sum(scores) / len(scores), 2) if scores else None


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("truth", type=Path)
    parser.add_argument("result", type=Path)
    parser.add_argument("--start", type=float, default=0)
    parser.add_argument("--duration", type=float, required=True)
    args = parser.parse_args()
    ref = [(a - args.start, b - args.start, p, d) for a, b, p, d in read(args.truth)
           if b > args.start and a < args.start + args.duration]
    got = read(args.result)
    print(json.dumps(dict(notes_f1=f1(ref, got, False), chord_jaccard=harmony(ref, got, args.duration),
                          drums_f1=f1(ref, got, True))))
