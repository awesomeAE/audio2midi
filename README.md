<p align="center"><img src="assets/logo.png" alt="awesomeAE Audio-to-MIDI" width="280"></p>

# Audio2MIDI

Website: [awesomeae.com](https://awesomeae.com)

**A free, local, open-source alternative to Mirelo Audio-to-MIDI.** No subscription, no transcription credits, your audio stays on your machine. Choose MuScriptor or Dettato in the plugin. Only MuScriptor requires a free Hugging Face account.

Audio-to-MIDI plugin (VST3, AU, Standalone). Put it on an audio track, drop in a file or record the track, check the result in the piano roll and by ear, and drag the transcribed MIDI parts back into your DAW. Full mixes work: you get one MIDI file per instrument plus one with every part.

The default engine is [MuScriptor](https://github.com/muscriptor/muscriptor) by Kyutai and Mirelo. The second engine is [Dettato](https://github.com/kobimusic/dettato) by KobiMusic. This project is independent.

<p align="center">
  <img src="assets/preview.png" alt="Audio2MIDI with the Default theme" width="400">
  <img src="assets/preview-graphite.png" alt="Audio2MIDI with the Graphite theme" width="400">
</p>

## Audio2MIDI vs. Mirelo

**Transcribe on your own computer, without paying per song or buying credits.**

| | Audio2MIDI (this project) | Mirelo Audio-to-MIDI plugin |
| --- | --- | --- |
| Cost | **Free download and local transcription**; no subscription or credits | Free download; transcription uses account credits |
| Usage allowance | **No credit balance or monthly quota**; limited by your hardware | 2.5 credits per audio second; free plan includes 5,000 credits/month (about 33 minutes) |
| Processing | **Local**, on your computer | Cloud, on Mirelo's servers |
| Audio upload | **No audio sent to a cloud service** | Audio uploaded for transcription |
| Internet | Initial dependency and model downloads; transcription runs locally afterward | Required for transcription |
| Account | No Audio2MIDI account; Hugging Face login for MuScriptor only | Mirelo account required |
| Plugin source | **Open source**, AGPL-3.0 | Separate commercial product; Mirelo also co-released the open MuScriptor research model |
| DAW workflow | File drop or recording; full mixes; per-instrument and combined MIDI export | File drop or recording; full mixes; per-instrument and combined MIDI export |
| Transcription model | MuScriptor or Dettato | Audio-to-MIDI Pro production model |

Free does not mean unrestricted: MuScriptor's weights are **CC BY-NC 4.0 (non-commercial)**. You supply the hardware, disk space and electricity. This project does not claim the same transcription accuracy as Mirelo's production model. See [Requirements](#requirements) and [Limits](#limits) before installing, including the untested Windows support.

Comparison checked November 9, 2026 against Mirelo's [plugin announcement and FAQ](https://mirelo.ai/blog/audio-to-midi-vst-plugin), [model overview](https://mirelo.ai/models/audio-to-midi), and the [MuScriptor model card and licence](https://huggingface.co/MuScriptor/muscriptor-medium). Mirelo's plans and rates may change.

## How it works

```
DAW ── Audio2MIDI plugin (JUCE, C++) ──HTTP──▶ MuScriptor engine (Python, PyTorch) on 127.0.0.1:8722
```

MuScriptor is a PyTorch transformer, so the plugin does not embed it. It starts the engine itself on the first transcription (`uv` installs a pinned `muscriptor==0.4.0` in an isolated Python 3.12 environment) and stops it when the last plugin instance closes. The engine also exits on its own if the DAW crashes. An engine that is already running on port 8722 is reused. Switching the model size restarts an engine the plugin started, once no transcription is running; an engine started by another program keeps the model it has.

Dettato runs in a separate local Python process for each transcription via `uvx` and `dettato==2.0.1`. Its public weights download on first use. It returns performance MIDI when processing finishes. Its 120 BPM file tempo is a time base, not an estimate of your song’s tempo. Use **BPM** and **Downbeat (s)** for grid alignment. Use audio sampled at 40 kHz or higher for drum detection.

## Requirements

- macOS 11+ (Apple Silicon or Intel) or Windows 10+ x64
- [uv](https://docs.astral.sh/uv/getting-started/installation/)
- **MuScriptor only:** a free Hugging Face account. The model weights are gated under CC BY-NC 4.0:
  1. Accept the licence at [MuScriptor/muscriptor-medium](https://huggingface.co/MuScriptor/muscriptor-medium), and at [muscriptor-small](https://huggingface.co/MuScriptor/muscriptor-small) or [muscriptor-large](https://huggingface.co/MuScriptor/muscriptor-large) to use those sizes.
  2. Run `uvx hf auth login` once.
- About 2 GB of disk space for PyTorch and the medium weights, which download on the first run. The small model adds about 0.4 GB, the large one about 5.5 GB.

## Install (macOS)

1. Download `Audio2MIDI-macOS.pkg` from the [latest release](../../releases/latest) (Universal, macOS 11+).
2. Open it. The installer is not notarized, so macOS blocks it the first time: open **System Settings → Privacy & Security** and click **Open Anyway**.
3. Install. It puts the VST3 and AU into `~/Library/Audio/Plug-Ins` and needs no administrator password.
4. Restart or rescan your DAW. In Ableton Live, check that **Settings → Plug-Ins → Use VST3 Plug-In System Folders** is on.

`Audio2MIDI-macOS.zip` holds the same plugins for manual copying. Files copied from it keep the download quarantine; clear it with `xattr -dr com.apple.quarantine <plugin>`.

## Build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

JUCE 9.0.5 is fetched by CMake. The VST3 and AU are copied to `~/Library/Audio/Plug-Ins` after building; configure with `-DAUDIO2MIDI_COPY_PLUGINS=OFF` to leave the installed ones alone. Rescan plugins in your DAW.

## Use

1. Insert **Audio2MIDI** on an audio track.
2. Drop an audio file (wav, aiff, flac, mp3, ogg) on the plugin, click the drop area or **Choose file**, or press **Record** and play the track.
3. Select **MuScriptor** (default) or **Dettato** next to the theme menu. The choice is saved per project. Both engines support preview, velocity estimation, manual alignment and dragging MIDI into FL Studio. Dettato detects all parts automatically. With MuScriptor, optionally limit **Instruments** to the parts you expect. The default detects them automatically.
   Pick the **model** size: **Medium** is the default, **Small** is faster, **Large** is more accurate but slower and needs more memory. Each size downloads its weights on first use.
4. Press **Transcribe**. MuScriptor streams notes into the piano roll. Dettato shows them when the job finishes. The first run takes a few minutes while the engine and weights download.
5. Select a part and press **Play** to hear it. The preview plays through the track: the slider mixes the original audio with the MIDI, played by macOS's built-in General MIDI sounds. Click the piano roll to jump, and drag the window's corner to enlarge it. Some DAWs, such as Logic Pro, only run a track's plugins while the transport plays; the plugin tells you when that is the case.
6. Turn on **Align to beats** to snap every note to the detected beat grid. Leave it off to keep the performance as played.
7. **Estimated velocity** (on by default) gives each note a velocity from how strongly it starts in the audio, compared with the other notes of its instrument. Turn it off for the original engine velocities. Both versions are kept, so you can switch at any time. See [Velocity estimates](#velocity-estimates) for what it can and cannot tell.
8. Drag **All parts** or a single instrument into your DAW. **Show files** opens the MIDI files.
9. Pick a theme in the top-right menu: **Default** or **Graphite**, a near-black look with outlined controls. The choice applies to every instance.

The plugin shows its interface in your macOS system language: English, German, Spanish or French. Other languages fall back to English.

MuScriptor MIDI files carry the detected tempo and meter, so they land on the grid. To put the first downbeat on a bar line, the engine starts the MIDI later than the audio, usually by less than a bar. The plugin's preview compensates for that, so it plays in time with the audio. The result is saved with your project and comes back when you reopen it.

### Correcting a result

For a MuScriptor result with MuScriptor selected, select **Electric bass** and click **Retry selected** to run MuScriptor on the same full recording with only that instrument allowed. From **All parts**, **Retry part...** lists replacements and **Add instrument** lists missing groups. Acoustic and electric bass are independent choices. Conditioning can assign other sounds to the requested instrument. It does not isolate a stem. A missing source, ambiguous duplicate track or unsupported group prevents a direct retry. Cancel, an empty response or an incompatible result leaves the previous files selected. The main **Transcribe** button still starts a fresh full pass.

Below the playback controls, enter **BPM** (20–400) and **Downbeat (s)** (seconds from audio sample zero, including any leading silence). For example, enter 128 and 0.36 if the first bar starts 360 ms into the recording. **Apply** enables alignment and builds a constant grid locally from the saved performance MIDI. You can use a decimal point or comma. Invalid entries, times beyond the available recording or 24 hours, and unsupported meters leave the result unchanged.

- The time reference is the performance preview, including MuScriptor’s original onset correction. The plugin converts the original tempo map to seconds and removes the MIDI bar offset before snapping attacks and releases to sixteenths. Short notes get at least one step, repeated pitches stop at the next strike, and the last strike on a shared step wins. Drum hits last 1/32 of a beat.
- The grid extends backwards for pickups. MIDI adds enough leading time to put the downbeat on a bar line without negative ticks. The preview subtracts the new `muscriptor:bar_offset`. Quarter-note meters such as 3/4 and 5/4 keep their numerator (1–32). Missing meter defaults to 4/4. The manual grid is for a single meter.
- Switch **Align to beats** off for the untouched performance. **Detected** restores the original alignment for the current parts, or turns alignment off if none was available. Both velocity settings follow the same grid. Project state stores the manual values and the detected files. Older results can use the manual grid without audio or a new transcription. On retry, projects without saved beat metadata use the new pass mapped onto their existing MIDI conductor.

## Velocity estimates

MuScriptor transcribes which notes play and when, not how hard: its MIDI gives every note velocity 100. After a transcription the plugin estimates velocities itself, on your computer, from the audio you transcribed. It runs on the transcription's background thread, never on the DAW's audio thread, and takes well under a second for a typical song.

For each note it measures the level of the note's own partials (its fundamental and the first harmonics) in the first 30 to 150 ms after the onset, and checks that they at least doubled from just before, so that it is this note's attack. Within each instrument the typical note gets velocity 80, and the others are spaced by how many decibels louder or softer they started, on the curve General MIDI synths use. Turning the recording up or down changes nothing.

It is an estimate of relative dynamics, not the velocity that was played:

- Drums keep the engine velocity (100 with MuScriptor).
- A note gets its instrument's typical velocity (80) when it can't be measured on its own: its fundamental coincides with another note sounding at the same time (octaves, unisons across instruments), it is silent or far quieter than the rest of the mix, or another note of the same pitch on the same instrument starts less than about 60 ms before or 25 ms after it.
- An instrument with fewer than four measurable notes keeps the original engine velocity.
- A note whose pitch is still ringing from an earlier, similar or louder note gets at most the typical velocity: the ringing adds to what is measured, so it can come out louder than played, but never louder than typical. Fast repeated notes on sustaining instruments are often affected.
- In dense mixes, broadband sounds (drums, distortion, noise) and other instruments' overtones add to a note's measurement.
- Timing comes from the transcription, so notes whose detected onset is off by more than about 20 ms are measured at the wrong moment.
- Results saved by versions without velocity estimates keep velocity 100; transcribe again to get estimates.

## Test

```bash
ctest --test-dir build                                    # unit tests and translation table check
build/Audio2MidiTests_artefacts/Release/Audio2MidiTests --dettato song.mp3
build/Audio2MidiTests_artefacts/Release/Audio2MidiTests --e2e song.mp3 [--model small] [drums electric_bass]
build/Audio2MidiTests_artefacts/Release/Audio2MidiTests --velocity-bench song.mp3   # times the velocity estimate on real audio
pluginval --strictness-level 10 --validate ~/Library/Audio/Plug-Ins/VST3/Audio2MIDI.vst3
packaging/macos/build-pkg.sh build/Audio2Midi_artefacts/Release 1.2.0 Audio2MIDI-macOS.pkg
```

`--e2e` runs a real transcription through the same engine code the plugin uses. It starts and stops the engine when none is running, and estimates the velocities again from the streamed notes: it prints per instrument how many notes were measured, capped under a ringing note, fell back to 80 or kept 100, and checks that the raw file carries exactly those velocities and the beat-aligned file the raw one's, with groups the engine dropped notes from counted separately. `--velocity-bench` times the estimate on a dense made-up part over the given audio; it says nothing about how right the velocities are.

### Reproducing result checks

CTest includes a processor test using generated MIDI and a legacy project without a source file. To also run the real local engine with the two synthetic mixes, use macOS with NumPy, Swift and cached Medium weights. Run these commands from the repository root after building.

```bash
mkdir -p build/fixtures
(cd build/fixtures && python3 ../../tests/fixtures/edm.py)
python3 tests/fixtures/flute.py build/fixtures
swift tests/fixtures/render.swift build/fixtures/4-flute-over-pad.events.json build/fixtures/4-flute-over-pad.wav
export UV_OFFLINE=1 HF_HUB_OFFLINE=1 HF_HUB_DISABLE_IMPLICIT_TOKEN=1
build/ResultTests build/fixtures/edm-reference.wav electric_bass
build/ResultTests build/fixtures/4-flute-over-pad.wav flutes
```

These runs check cancellation, part replacement, grid reset, project restore and preview/export agreement. The generated truth JSON describes the input composition. For Dettato, run `build/ResultTests edm-reference.wav dettato` to check velocity estimates, the manual grid, DAW export files and project recall. To score either engine’s raw **All parts** file, use `uv run --with pretty-midi tests/score_transcription.py edm-reference.truth.json "All parts.mid" --duration 13`. The scorer also accepts a reference MIDI. It reports pitch/onset F1 within 50 ms, exact drum-key F1, and mean pitch-class Jaccard similarity over 50 ms frames with at least three reference pitch classes. Missing reference categories are reported as null. Use synchronized references. The separate `--e2e` check can fail on the flute mix even on v1.2.0 when the detected alignment leaves notes off the tested subdivisions.

## Limits

- No AAX, so no Pro Tools.
- Windows builds from source but is untested. The engine runs PyTorch on the CPU there, the MIDI preview is silent, and the engine outlives a crashed DAW.
- Release binaries are not signed or notarized.
- Recordings are kept in `~/Music/Audio2MIDI`, so a project finds its take again when reopened. Delete old takes there yourself.

## License

The plugin source is [AGPL-3.0](LICENSE), as required by JUCE's open-source licence. The MuScriptor model weights are CC BY-NC 4.0 and are downloaded at runtime, never bundled. Dettato code and weights are [Apache-2.0](https://github.com/kobimusic/dettato/blob/main/LICENSE) and also downloaded at runtime.
