# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Projekt

Audio2MIDI: JUCE-9-Plugin (VST3, AU, Standalone; C++20, CMake) für Audio-zu-MIDI-Transkription. Das Modell (MuScriptor, PyTorch) ist nicht eingebettet. Das Plugin startet es als lokalen Python-HTTP-Server und spricht per HTTP mit ihm. Veröffentlicht wird ausschließlich unter `awesomeAE/audio2midi` mit der repo-lokalen Git-Identität `awesomeAE`.

## Befehle

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release   # JUCE 9.0.5 wird per FetchContent geholt
cmake --build build                                        # kopiert VST3/AU nach ~/Library/Audio/Plug-Ins (nur macOS); -DAUDIO2MIDI_COPY_PLUGINS=OFF beim Konfigurieren verhindert das
ctest --test-dir build                                     # Unit-Tests (Target Audio2MidiTests)
build/Audio2MidiTests_artefacts/Release/Audio2MidiTests --e2e song.mp3 [--model small] [drums electric_bass]   # echter Engine-Lauf, startet/stoppt die Engine selbst
build/Audio2MidiTests_artefacts/Release/Audio2MidiTests --velocity-bench song.mp3   # Laufzeit der Velocity-Schätzung auf echtem Audio, ohne Engine
pluginval --strictness-level 10 --validate ~/Library/Audio/Plug-Ins/VST3/Audio2MIDI.vst3
auval -strict -v aufx A2md A2Mo
```

Es gibt keinen Lint-Schritt und kein Einzeltest-Flag: `Audio2MidiTests` ohne Argumente führt alle `juce::UnitTest`-Klassen (`splitParts`, `handleStreamLine`, `estimateVelocities`, `withVelocities`) aus. `--e2e` prüft auch, dass die gestreamten Noten zum Ergebnis passen (Anzahl, Kanal pro Instrument, Onsets nach Abzug des Takt-Offsets) und schätzt die Velocities aus dem letzten Live-Schnappschuss (= den Noten des Jobs) noch einmal: Klassen pro Instrument vor dem Runden (`VelocitySource`), rohe Datei gleich der Schätzung, ausgerichtete gleich der rohen; Gruppen mit von der Engine verworfenen Noten werden getrennt gezählt und nur auf Reihenfolge und Zeit geprüft. Build-Verzeichnisse `build*/` sind gitignored.

## Architektur

Drei Schichten, alles in `src/`:

- **`Transcription.{h,cpp}`** (Namespace `a2m`, kein GUI-Code): der gesamte Engine-Kontakt.
  - `Engine` wird über `juce::SharedResourcePointer` von allen Plugin-Instanzen im Host-Prozess geteilt. Der Server stoppt mit der letzten Instanz und nur, wenn dieser Prozess ihn gestartet hat. Läuft auf Port 8722 schon ein Server, wird er wiederverwendet.
  - Start: `uvx --from muscriptor==<engineVersion>` löst die Python-3.12-Umgebung auf, danach wird das ermittelte Python direkt mit `-I -X utf8 -m muscriptor serve --host 127.0.0.1 --port 8722` gestartet. Absichtlich nicht über den `uvx`-Wrapper, weil ein Kill des Wrappers den Server verwaist zurückließe.
  - `TranscriptionJob` (eigener `juce::Thread`) lädt die Audiodatei per `POST /transcribe` hoch und liest den Server-Sent-Event-Stream (`handleStreamLine` → `StreamState`). Das Ergebnis ist eine Type-1-MIDI-Datei; `splitParts` zerlegt sie in „All parts“ plus eine Datei pro Instrument, jeweils mit Tempo-/Taktspur, damit sie im DAW-Raster landen. Danach schickt der Job die gestreamten Noten plus `beat_grid` einmal an `POST /export` (`quantize: true`) und hält so eine zweite, auf Beats ausgerichtete Version (`alignedParts`). `finishedStatus` schreibt beide Versionen als Dateien, für Job und State-Restore gleich. Während des Streams veröffentlicht der Job höchstens zehnmal pro Sekunde (und bei jedem fertigen Chunk) einen Schnappschuss der Noten als `Status::liveNotes`; jede Note trägt den MIDI-Kanal, den die Engine dem Instrument später gibt (Reihenfolge des ersten Auftretens, Drums 10), damit sie beim Wechsel aufs Ergebnis ihre Farbe behält.
  - Die Engine verzögert die MIDI-Datei, bis der erste Downbeat auf einem Taktstrich liegt, und schreibt den Versatz als Marker `muscriptor:bar_offset=` in Spur 0 (`barOffset`). Dateien fürs DAW bleiben so; die Vorschau zieht den Versatz ab, damit MIDI und Audio synchron laufen.
  - Der Server läuft über `python -c <Watcher>`: ein Thread beendet ihn, sobald sich `getppid()` ändert (Host abgestürzt). Unter Windows greift das nicht.
  - Das Modell (`small`/`medium`/`large`, Default `medium`) wird beim Serverstart per `--model` gewählt. Wechselt ein Job das Modell, startet `ensureRunning` einen selbst gestarteten Server neu, aber nur wenn kein Job ihn hält (`users`, freigegeben per `release()`). Fremde Server werden mit ihrem Modell weiterverwendet.
  - Velocity: Die Engine schreibt immer Velocity 100 (auch `/export`, das keine Velocity annimmt). Nach `/export` schätzt der Job auf seinem Thread `estimateVelocities` aus dem Original-Audio (Pegel der Teiltöne der Tonhöhe nach dem gestreamten Onset; verdoppelt er sich gegenüber davor nicht, klingt dieselbe Tonhöhe noch nach: dann zählt er nicht zum Median und höchstens 80; pro Instrument Median 80, 40·log10-Kurve; Drums, < 4 messbare Noten und offene Noten bleiben 0 = unverändert) und `withVelocities` ersetzt in roher und ausgerichteter Datei nur die Velocity-Bytes der Note-ons. Zuordnung pro Spur (Instrument) und Tonhöhe in Onset-Reihenfolge; hat die Engine Noten verworfen (`trim_overlapping_notes`: von zwei Noten auf einem Onset bleibt die letzte), nach Zeit über `barOffset`, Tempo-Map und `beat_grid.onset_delay`. `Status` hält beide Versionen (`estimated*`), der State speichert sie als `estimatedMidi`/`estimatedAlignedMidi`; alte Projekte ohne diese Schlüssel bleiben fest, beim Laden wird nie geschätzt. `getStatus` wählt per `estimatedVelocity` und `alignToBeats`.
  - `engineVersion`, `instrumentNames()` und `modelNames()` sind an `muscriptor==0.4.0` gekoppelt. Bei einem Versions-Bump alles gemeinsam prüfen.
- **`PluginProcessor.{h,cpp}`**: `processBlock` reicht Audio durch und schreibt beim Aufnehmen eine Kopie über `ThreadedWriter` (nur während der Host-Transport läuft; der Audio-Thread nimmt nur `try-lock` auf `recorderLock`). Aufnahmen sind 16-Bit-WAV, weil die Engine WAV über Pythons `wave`-Modul liest. Sie landen dauerhaft in `~/Music/Audio2MIDI` (Fallback: Temp-Ordner der Instanz), weil der State nur ihren Pfad speichert. Während des Vorhörens ersetzt `renderPreview` den Ausgang: Quell-Audio über `AudioTransportSource` plus MIDI über Apples eingebauten DLS-Synth (AU-Hosting, `JUCE_PLUGINHOST_AU=1`, nur macOS), Übergabe an den Audio-Thread per `try-lock` auf `previewLock` und `seekTarget`. Ausnahme: `AudioTransportSource` nimmt intern den `callbackLock` von `BufferingAudioSource`, den der `ioThread` beim Dekodieren hält; bewusst akzeptiert. Der State enthält Instrumente, Quelle, Mix, Ausrichtung und das Ergebnis (beide MIDI-Versionen base64), damit ein Projekt beim Öffnen sein Ergebnis zurückbekommt. `setStateInformation` von einem anderen Thread wird per `AsyncUpdater` auf dem Message-Thread angewendet; bis dahin liefert `getStateInformation` den wartenden State. Das Member `job` steht absichtlich zuletzt, damit es zuerst zerstört und gejoint wird.
- **`PluginEditor.{h,cpp}`**: UI per Timer-Polling von `getStatus()`. Datei-Drop rein, MIDI-Parts raus: `getDragSourceDescription` startet direkt `performExternalDragDropOfFiles`. `PianoRoll` zeichnet eine Notenliste (`setNotes`, Sekunden auf der Uhr des Audios): beim Transkribieren `Status::liveNotes`, sonst `getPreviewNotes()` des gewählten Parts. Fenstergröße und Theme liegen global in `Preferences.settings`; zusätzliche Höhe bekommt die Piano-Roll.

Thread-Modell: Alles in `Audio2MidiProcessor` mit Kommentar „Message thread only“ nur vom Message-Thread aufrufen. `TranscriptionJob` meldet über `onUpdate` auf seinem eigenen Thread; `statusLock` schützt den Status.

`tests/Tests.cpp` kompiliert dasselbe `src/Transcription.cpp` wie das Plugin, daher testet `--e2e` exakt den Plugin-Code. Der Test-Target linkt kein GUI.

## Fallstricke

- UI-Texte laufen über `TRANS` (bzw. `NEEDS_TRANS` für Namen, die erst später übersetzt werden) und brauchen einen Eintrag in jeder `i18n/*.txt`. Die Sprache folgt `SystemStats::getDisplayLanguage()` (einmal in `useSystemLanguage`), Englisch ist Quelltext und Fallback. Gespeicherte Werte (State, Settings, Dateinamen wie „All parts“) bleiben englisch. `ctest` prüft die Tabellen per `tests/check_translations.py`. Website-Texte stehen in `site/src/i18n/*.ts`, `tsc` erzwingt vollständige Wörterbücher.

- Port **8722** (`a2m::enginePort`) ist bewusst gewählt, um nicht mit anderen lokalen Servern zu kollidieren. Nicht ändern.
- Upload-Limit 250 MB (Datei wird im Host-Speicher gepuffert), Verbindungs-Timeout 10 Minuten.
- Das HuggingFace-Token liegt in `~/.cache/huggingface/token`. Die Modellgewichte sind gated (CC BY-NC 4.0) und werden nie gebündelt.
- Nativer `NSOpenPanel` ist per Accessibility nicht erreichbar; GUI-Tests brauchen `--headed`.
- Release-Binaries sind unsigniert und nicht notarisiert. Nie mit den lokalen Apple-Zertifikaten signieren: Die tragen Lucas' Namen. Der Installer kommt aus `packaging/macos/build-pkg.sh` (installiert ohne Admin nach `~/Library`, installierte Bundles haben kein Quarantäne-Attribut).
- Synthetische Drags (agent-desktop) importieren in FL Studio nichts, auch nicht aus dem Finder. Drag in FL nur von Hand prüfen. Windows baut, ist aber ungetestet.
- Lizenz AGPL-3.0 (wegen JUCE-Open-Source-Lizenz).
