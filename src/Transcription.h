#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

namespace a2m
{
// Pinned: the HTTP contract, instrumentNames() and modelNames() below match this MuScriptor release.
inline constexpr auto engineVersion = "0.4.0";
inline constexpr int enginePort = 8722;

/** The instrument groups MuScriptor can be told to transcribe. */
const juce::StringArray& instrumentNames();

/** The model sizes `muscriptor serve --model` accepts. Each one has its own gated weights. */
const juce::StringArray& modelNames();
inline constexpr auto defaultModel = "medium";

struct Part
{
    juce::String name;
    int notes = 0;
    juce::File file;
};

/** A note as the /transcribe stream reports it, before the MIDI file moves it by the onset delay. */
struct Note
{
    juce::String instrument;
    int pitch = 0;
    double start = 0.0, end = -1.0; // end stays negative until the stream closes the note
    int channel = 1;                // the instrument's MIDI channel in the finished file: 10 for drums
    int velocity = 0;               // 1-127 once estimated from the audio (or read from a file), 0 for none
};

struct Grid
{
    double bpm = 120, downbeat = 0;
    bool valid() const { return bpm >= 20 && bpm <= 400 && downbeat >= 0 && downbeat <= 86400; }
};

struct Status
{
    enum class Stage { idle, startingEngine, transcribing, done, failed };

    Stage stage = Stage::idle;
    juce::String message;
    double progress = 0.0; // 0..1 while transcribing, -1 while the engine starts
    int notes = 0;
    std::shared_ptr<const std::vector<Note>> liveNotes; // while transcribing: a snapshot of the notes streamed so far
    std::vector<Part> parts;        // when done: all parts first, then one per instrument
    std::vector<Part> alignedParts; // the same, snapped to the beat grid; empty when that failed
    juce::var detectedGrid; // SSE grid for retry exports. Void in legacy sessions.
    std::optional<Grid> manual;
    juce::MemoryBlock detectedMidi, detectedEstimate; // saved while manual is active
    bool fromDettato = false;
    bool retrying = false;
    juce::String alignError;        // why alignedParts is empty
    juce::MemoryBlock midi, alignedMidi; // what the parts were split from, as the engine wrote them (velocity 100)
    // The same with velocities estimated from the audio; empty when there is no estimate.
    std::vector<Part> estimatedParts, estimatedAlignedParts;
    juce::MemoryBlock estimatedMidi, estimatedAlignedMidi;
};

/** One MIDI file per part, as written by splitParts(). */
struct PartData
{
    juce::String name;
    juce::MemoryBlock midi;
    int notes = 0;
};

/** Splits the engine's type-1 MIDI file (track 0 holds tempo and meter, then one track per
    instrument) into an "All parts" file followed by one file per instrument track. Every file
    keeps the conductor track so it lands on the DAW's grid. Empty when no notes were found. */
std::vector<PartData> splitParts (const juce::MemoryBlock& midi);

/** The notes of a MIDI file, named the way the stream names them: each track's name with
    underscores is the instrument. Times are the file's timestamps, so convert them to seconds first. */
std::vector<Note> midiNotes (const juce::MidiFile& file);

/** Seconds every note of an engine MIDI file sits later than in the audio. The engine delays the
    music until its first downbeat falls on a bar line and records by how much in a marker. */
double barOffset (const juce::MidiFile& file);

/** Writes splitParts (midi) into `dir` as "<baseName> - <part>.mid", appending one Part per file. */
juce::Result writeParts (const juce::MemoryBlock& midi, const juce::File& dir, const juce::String& baseName, std::vector<Part>& parts);

// Produce candidates in isolation. Only complete results may replace the active files.
bool setGrid (Status&, std::optional<Grid>);
bool mergeInstrument (Status&, const Status&, const juce::String& instrument);
bool completeResult (const Status&);
juce::String resultSummary (const std::vector<Part>&);

/** A finished transcription: `result`'s midi, alignedMidi, estimatedMidi and estimatedAlignedMidi (those not empty)
    written as part files under `dir`, with the parts and message filled in. */
Status finishedStatus (Status result, const juce::File& dir, const juce::String& baseName);

/** Sets each note's velocity from how strongly it starts in `audio`: the level of its pitch's partials
    just after the onset, relative to the other notes of its instrument (median 80). A relative estimate, not
    the performed velocity. Drums, instruments with fewer than four measurable notes and notes still
    open keep 0 (no estimate); a note that can't be measured (silent, masked by another note's
    partials, no room before the next onset of its pitch) gets its instrument's median, and one struck
    while its pitch still rings at most the median.
    False when the audio can't be read or the calling thread is asked to exit.
    `sources`, when given, gets how each note's velocity came about, before rounding. */
enum class VelocitySource
{
    none,     // takes no part (drums, open notes): 0
    sparse,   // its instrument has fewer than four measured notes: 0
    fallback, // couldn't be measured on its own: the median, 80
    capped,   // measured under its pitch still ringing: at most 80
    measured
};

bool estimateVelocities (juce::AudioFormatReader& audio, std::vector<Note>& notes, std::vector<VelocitySource>* sources = nullptr);
bool estimateVelocities (const juce::File& audio, std::vector<Note>& notes, std::vector<VelocitySource>* sources = nullptr);

/** `midi`, an engine MIDI file, with each note-on's velocity byte set from its streamed note in `notes`;
    no other byte changes. Notes pair up per instrument and pitch in onset order, or by onset time
    where the engine dropped some (`onsetDelay` is the beat grid's). Empty when no velocity was set. */
juce::MemoryBlock withVelocities (const juce::MemoryBlock& midi, const std::vector<Note>& notes, double onsetDelay);

/** The JSON body for POST /export that rewrites `notes` with every onset and release snapped to `beatGrid`. */
juce::String alignRequest (const std::vector<Note>& notes, const juce::var& beatGrid, bool quantize = true);

/** What the /transcribe event stream has delivered so far. */
struct StreamState
{
    std::vector<Note> notes; // indexed by the stream's note index
    juce::StringArray instruments; // all but drums, in order of first appearance
    int completedChunks = 0;
    int totalChunks = 0;
    std::optional<juce::MemoryBlock> midi; // set by the final "transcription_complete" event
    juce::var beatGrid;                     // set with it; void when no beat was found
};

/** Applies one line of the server-sent event stream. Lines other than "data: {...}" are ignored. */
void handleStreamLine (const juce::String& line, StreamState& state);

/** The local MuScriptor server, shared by every plugin instance in the host process.
    Use it through juce::SharedResourcePointer; the server is stopped with the last instance,
    and only if this process started it. */
class Engine
{
public:
    Engine() = default;
    ~Engine();

    /** Returns once the server answers with `model` loaded, launching it through uv first if needed.
        On success the caller holds the server until release(), so no other model replaces it meanwhile.
        Blocks, so call it from `caller`'s thread; gives up when that thread is asked to exit. */
    juce::Result ensureRunning (juce::Thread& caller, const juce::String& model, const std::function<void (const juce::String&)>& report);
    void release() { --users; }

    static juce::URL url (const juce::String& path);

private:
    static bool isServing();
    juce::Result launch (juce::Thread& caller, const juce::String& model, const std::function<void (const juce::String&)>& report);
    juce::String recentOutput() const;
    void stop();

    juce::CriticalSection launchLock;
    std::unique_ptr<juce::ChildProcess> server;
    juce::String serverModel; // what `server` was started with; guarded by launchLock
    std::atomic<int> users { 0 }; // jobs between ensureRunning() and release()
    std::thread outputReader; // drains the server's output so a full pipe never blocks it

    mutable juce::CriticalSection outputLock;
    juce::String output;

    JUCE_DECLARE_NON_COPYABLE (Engine)
};

/** Transcribes one audio file on a background thread, reporting through `onUpdate`
    (called on that thread). Destroying the job cancels it. */
class TranscriptionJob final : public juce::Thread
{
public:
    TranscriptionJob (Engine&, juce::File audio, juce::StringArray instruments, juce::String model, juce::String clientId,
                      juce::File outputDir, std::function<void (const Status&)> onUpdate);
    ~TranscriptionJob() override;

    void run() override;
    bool useDettato = false; // set before startThread
    juce::var retryGrid; // set before startThread to export on the original timeline

private:
    juce::Result transcribeDettato (StreamState&);
    juce::Result transcribe (StreamState&);
    juce::Result align (const StreamState&, juce::MemoryBlock& aligned, bool quantize = true);
    /** Makes `stream` the one the destructor cancels; false when the job is already cancelled. */
    bool setActiveStream (juce::WebInputStream*);
    void publish (Status);
    void publish (Status::Stage, const juce::String& message, double progress, int notes = 0);

    Engine& engine;
    const juce::File audio;
    const juce::StringArray instruments;
    const juce::String model;
    const juce::String clientId;
    const juce::File outputDir;
    const std::function<void (const Status&)> onUpdate;

    juce::CriticalSection streamLock;
    juce::WebInputStream* activeStream = nullptr; // guarded by streamLock, so the destructor can cancel it

    JUCE_DECLARE_NON_COPYABLE (TranscriptionJob)
};
} // namespace a2m
