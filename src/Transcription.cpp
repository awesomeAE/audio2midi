#include "Transcription.h"

namespace a2m
{
namespace
{
juce::Result fail (const juce::String& message) { return juce::Result::fail (message); }

int countNotes (const juce::MidiMessageSequence& track)
{
    int notes = 0;

    for (const auto* event : track)
        notes += event->message.isNoteOn() ? 1 : 0;

    return notes;
}

juce::String trackName (const juce::MidiMessageSequence& track, int index)
{
    for (const auto* event : track)
        if (event->message.isTrackNameEvent())
        {
            const auto name = event->message.getTextFromTextMetaEvent().trim();
            return name.substring (0, 1).toUpperCase() + name.substring (1);
        }

    return "Part " + juce::String (index);
}

juce::MemoryBlock writeTracks (int ticksPerQuarterNote, std::initializer_list<const juce::MidiMessageSequence*> tracks)
{
    juce::MidiFile file;
    file.setTicksPerQuarterNote (ticksPerQuarterNote);

    for (const auto* track : tracks)
        file.addTrack (*track);

    juce::MemoryOutputStream out;
    file.writeTo (out, 1);
    return out.getMemoryBlock();
}

juce::File findUvx()
{
   #if JUCE_WINDOWS
    const juce::String executable = "uvx.exe", separator = ";";
   #else
    const juce::String executable = "uvx", separator = ":";
   #endif

    // Hosts started from the Dock or Explorer don't inherit the shell's PATH, so also try
    // the places uv's installers use.
    auto dirs = juce::StringArray::fromTokens (juce::SystemStats::getEnvironmentVariable ("PATH", {}), separator, {});
    const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    dirs.add (home.getChildFile (".local/bin").getFullPathName());
    dirs.add (home.getChildFile (".cargo/bin").getFullPathName());
    dirs.add ("/opt/homebrew/bin");
    dirs.add ("/usr/local/bin");

    for (const auto& dir : dirs)
        if (juce::File::isAbsolutePath (dir))
            if (const auto candidate = juce::File (dir).getChildFile (executable); candidate.existsAsFile())
                return candidate;

    return {};
}
} // namespace

const juce::StringArray& instrumentNames()
{
    static const juce::StringArray names {
        "acoustic_piano", "electric_piano", "chromatic_percussion", "organ", "acoustic_guitar",
        "clean_electric_guitar", "distorted_electric_guitar", "acoustic_bass", "electric_bass", "violin",
        "viola", "cello", "contrabass", "orchestral_harp", "timpani", "string_ensemble", "synth_strings",
        "voice", "orchestra_hit", "trumpet", "trombone", "tuba", "french_horn", "brass_section",
        "soprano_and_alto_sax", "tenor_sax", "baritone_sax", "oboe", "english_horn", "bassoon",
        "clarinet", "flutes", "synth_lead", "synth_pad", "drums"
    };
    return names;
}

const juce::StringArray& modelNames()
{
    static const juce::StringArray names { "small", "medium", "large" };
    return names;
}

std::vector<PartData> splitParts (const juce::MemoryBlock& midi)
{
    juce::MemoryInputStream in (midi, false);
    juce::MidiFile file;

    if (! file.readFrom (in) || file.getNumTracks() < 2 || file.getTimeFormat() <= 0)
        return {};

    const auto* conductor = file.getTrack (0);
    std::vector<PartData> parts;
    int total = 0;

    for (int i = 1; i < file.getNumTracks(); ++i)
    {
        const auto* track = file.getTrack (i);
        const auto notes = countNotes (*track);

        if (notes == 0)
            continue;

        total += notes;
        parts.push_back ({ trackName (*track, i), writeTracks (file.getTimeFormat(), { conductor, track }), notes });
    }

    if (! parts.empty())
        parts.insert (parts.begin(), { NEEDS_TRANS ("All parts"), midi, total });

    return parts;
}

std::vector<Note> midiNotes (const juce::MidiFile& file)
{
    std::vector<Note> notes;

    for (int i = 0; i < file.getNumTracks(); ++i)
    {
        juce::String instrument;

        for (const auto* event : *file.getTrack (i))
        {
            const auto& message = event->message;

            if (message.isTrackNameEvent())
                instrument = message.getTextFromTextMetaEvent().trim().toLowerCase().replaceCharacter (' ', '_');
            else if (message.isNoteOn())
                notes.push_back ({ instrument, message.getNoteNumber(), message.getTimeStamp(),
                                   event->noteOffObject != nullptr ? event->noteOffObject->message.getTimeStamp() : -1.0,
                                   message.getChannel() });
        }
    }

    return notes;
}

double barOffset (const juce::MidiFile& file)
{
    const juce::String marker ("muscriptor:bar_offset=");

    if (file.getNumTracks() > 0)
        for (const auto* event : *file.getTrack (0))
            if (const auto& message = event->message; message.isTextMetaEvent() && message.getMetaEventType() == 6)
                if (const auto text = message.getTextFromTextMetaEvent(); text.startsWith (marker))
                    return text.fromFirstOccurrenceOf (marker, false, false).getDoubleValue();

    return 0.0;
}

juce::Result writeParts (const juce::MemoryBlock& midi, const juce::File& dir, const juce::String& baseName, std::vector<Part>& parts)
{
    if (! dir.createDirectory())
        return fail (TRANS ("Could not create %path%").replace ("%path%", dir.getFullPathName()));

    // A leading "~" would make JUCE treat the name as a home-relative path; a short base keeps
    // createLegalFileName from truncating part names into each other.
    const auto base = baseName.trimCharactersAtStart ("~.").substring (0, 60);

    for (const auto& part : splitParts (midi))
    {
        const auto file = dir.getNonexistentChildFile (juce::File::createLegalFileName (base + " - " + part.name), ".mid", false);

        if (! file.replaceWithData (part.midi.getData(), part.midi.getSize()))
            return fail (TRANS ("Could not write %path%").replace ("%path%", file.getFullPathName()));

        parts.push_back ({ part.name, part.notes, file });
    }

    return juce::Result::ok();
}

Status finishedStatus (const juce::MemoryBlock& midi, const juce::MemoryBlock& alignedMidi, const juce::String& alignError,
                       const juce::File& dir, const juce::String& baseName)
{
    Status done;
    done.stage = Status::Stage::done;
    done.progress = 1.0;
    done.midi = midi;
    done.alignedMidi = alignedMidi;
    done.alignError = alignError;

    if (const auto written = writeParts (midi, dir, baseName, done.parts); written.failed())
    {
        done.stage = Status::Stage::failed;
        done.message = written.getErrorMessage();
        done.parts.clear();
        return done;
    }

    if (done.parts.empty())
    {
        done.message = TRANS ("No notes found.");
        return done;
    }

    done.notes = done.parts.front().notes;
    done.message = (done.parts.size() == 2 ? TRANS ("%notes% notes in 1 part") : TRANS ("%notes% notes in %parts% parts"))
                       .replace ("%notes%", juce::String (done.notes))
                       .replace ("%parts%", juce::String (done.parts.size() - 1));

    if (! alignedMidi.isEmpty())
        if (const auto written = writeParts (alignedMidi, dir.getChildFile ("Aligned"), baseName, done.alignedParts); written.failed())
        {
            done.alignError = written.getErrorMessage();
            done.alignedParts.clear();
        }

    return done;
}

juce::String alignRequest (const std::vector<Note>& notes, const juce::var& beatGrid)
{
    juce::Array<juce::var> list;

    for (const auto& note : notes)
    {
        if (note.end < note.start)
            continue;

        auto* item = new juce::DynamicObject();
        item->setProperty ("instrument", note.instrument);
        item->setProperty ("pitch", note.pitch);
        item->setProperty ("start", note.start);
        item->setProperty ("end", note.end);
        list.add (juce::var (item));
    }

    auto* options = new juce::DynamicObject();
    options->setProperty ("quantize", true);

    auto* request = new juce::DynamicObject();
    request->setProperty ("notes", list);
    request->setProperty ("beat_grid", beatGrid);
    request->setProperty ("options", juce::var (options));
    return juce::JSON::toString (juce::var (request), true);
}

void handleStreamLine (const juce::String& line, StreamState& state)
{
    if (! line.startsWith ("data:"))
        return;

    const auto event = juce::JSON::parse (line.substring (5).trim());
    const auto type = event["type"].toString();

    if (type == "start")
    {
        // The engine numbers notes from 0 in stream order.
        if (static_cast<int> (event["index"]) != (int) state.notes.size())
            return;

        // The channel the finished file will use, so a note keeps its colour when the result
        // replaces the stream: 1-9 and 11-16 in order of first appearance, 10 for drums.
        const auto instrument = event["instrument"].toString();
        auto channel = 10;

        if (instrument != "drums")
        {
            state.instruments.addIfNotAlreadyThere (instrument);
            const auto rank = state.instruments.indexOf (instrument);
            channel = juce::jmin (16, rank < 9 ? rank + 1 : rank + 2);
        }

        state.notes.push_back ({ instrument, static_cast<int> (event["pitch"]), static_cast<double> (event["start_time"]), -1.0, channel });
    }
    else if (type == "end")
    {
        if (const auto index = static_cast<int> (event["start_event_index"]); juce::isPositiveAndBelow (index, (int) state.notes.size()))
            state.notes[(size_t) index].end = static_cast<double> (event["end_time"]);
    }
    else if (type == "progress")
    {
        state.completedChunks = static_cast<int> (event["completed"]);
        state.totalChunks = static_cast<int> (event["total"]);
    }
    else if (type == "transcription_complete")
    {
        juce::MemoryOutputStream decoded;

        if (juce::Base64::convertFromBase64 (decoded, event["data"].toString()))
            state.midi = decoded.getMemoryBlock();

        if (event["beat_grid"].isObject())
            state.beatGrid = event["beat_grid"];
    }
}

//==============================================================================
Engine::~Engine() { stop(); }

juce::URL Engine::url (const juce::String& path)
{
    return juce::URL ("http://127.0.0.1:" + juce::String (enginePort) + path);
}

bool Engine::isServing()
{
    int status = 0;
    const auto stream = url ("/instruments").createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                                    .withConnectionTimeoutMs (2000)
                                                                    .withStatusCode (&status));
    if (stream == nullptr || status != 200)
        return false;

    // Something else could own the port; only a MuScriptor server lists its instruments.
    juce::MemoryBlock body; // capped: whatever answers on the port is not trusted
    stream->readIntoMemoryBlock (body, 1 << 16);
    const auto json = juce::JSON::parse (body.toString());
    const auto* list = json["instruments"].getArray();
    return list != nullptr && list->contains ("acoustic_piano");
}

juce::Result Engine::ensureRunning (juce::Thread& caller, const juce::String& model, const std::function<void (const juce::String&)>& report)
{
    // Instances that start at the same time queue here instead of each launching a server.
    while (! launchLock.tryEnter())
    {
        if (caller.threadShouldExit())
            return fail (TRANS ("Cancelled."));

        caller.wait (100);
    }

    const juce::ScopeGuard unlock { [this] { launchLock.exit(); } };

    // shortcut: a server another process started doesn't report its model, so it is used as is;
    // ask it over HTTP if MuScriptor ever exposes the loaded model.
    if (isServing() && (server == nullptr || serverModel == model))
    {
        ++users;
        return juce::Result::ok();
    }

    if (server != nullptr && server->isRunning() && serverModel != model)
    {
        if (users > 0)
            return fail (TRANS ("The engine is busy with a transcription on the %model% model. Try again when it has finished.").replace ("%model%", serverModel));

        stop();
    }

    if (server == nullptr || ! server->isRunning())
    {
        stop();

        if (const auto launched = launch (caller, model, report); launched.failed())
            return launched;
    }

    report (TRANS ("Loading the model. The first run downloads the weights."));

    while (! isServing())
    {
        if (caller.threadShouldExit())
            return fail (TRANS ("Cancelled."));

        if (! server->isRunning())
        {
            stop(); // joins the output reader, so the output below is complete
            const auto details = recentOutput();
            const auto error = details.lastIndexOf ("Error:");
            return fail (TRANS ("The transcription engine stopped.") + "\n\n" + (error >= 0 ? details.substring (error) : details).trim());
        }

        caller.wait (500);
    }

    ++users;
    return juce::Result::ok();
}

juce::Result Engine::launch (juce::Thread& caller, const juce::String& model, const std::function<void (const juce::String&)>& report)
{
    const auto uvx = findUvx();

    if (uvx == juce::File())
        return fail (TRANS ("uv was not found. Install it from https://docs.astral.sh/uv/ and try again."));

    // Resolve the engine's Python environment, then run that Python directly: killing a uvx
    // wrapper would leave the server orphaned on the port. 3.12 has PyTorch wheels everywhere,
    // including Intel Macs.
    report (TRANS ("Installing the transcription engine. The first run downloads about 1 GB."));
    juce::ChildProcess installer;

    if (! installer.start (juce::StringArray { uvx.getFullPathName(), "--quiet", "--python", "3.12",
                                               "--from", juce::String ("muscriptor==") + engineVersion,
                                               "python", "-I", "-X", "utf8", "-c", "import sys; print(sys.executable)" }))
        return fail (TRANS ("Could not run %path%").replace ("%path%", uvx.getFullPathName()));

    // Drained while it runs: a full pipe would block the installer until the user cancels.
    juce::String installOutput;
    std::thread drain ([&] { installOutput = installer.readAllProcessOutput(); });

    while (installer.isRunning())
    {
        if (caller.threadShouldExit())
        {
            installer.kill();
            drain.join();
            return fail (TRANS ("Cancelled."));
        }

        installer.waitForProcessToFinish (200);
    }

    drain.join();
    juce::File python;

    for (const auto& line : juce::StringArray::fromLines (installOutput))
        if (const auto path = line.trim(); juce::File::isAbsolutePath (path) && juce::File (path).existsAsFile())
            python = juce::File (path);

    if (installer.getExitCode() != 0 || python == juce::File())
        return fail (TRANS ("Installing the transcription engine failed.") + "\n\n" + installOutput.trim());

    report (TRANS ("Starting the transcription engine."));
    server = std::make_unique<juce::ChildProcess>();

    // -I: never import modules from the host's working directory or PYTHON* variables.
    // The watcher exits the server once its parent (this host) is gone, so a crashed DAW
    // doesn't leave it running. shortcut: getppid() never changes on Windows, so the server
    // outlives a crashed host there; watch the host's process handle if Windows gets tested.
    const auto watchedServe = "import os, sys, threading, time\n"
                              "host = os.getppid()\n"
                              "def watch():\n"
                              "    while os.getppid() == host:\n"
                              "        time.sleep(1)\n"
                              "    os._exit(0)\n"
                              "threading.Thread(target=watch, daemon=True).start()\n"
                              "sys.argv[0] = 'muscriptor'\n"
                              "from muscriptor.main import main\n"
                              "main()\n";

    if (! server->start (juce::StringArray { python.getFullPathName(), "-I", "-X", "utf8", "-c", watchedServe, "serve",
                                             "--host", "127.0.0.1", "--port", juce::String (enginePort), "--model", model }))
    {
        server.reset();
        return fail (TRANS ("Could not start %path%").replace ("%path%", python.getFullPathName()));
    }

    serverModel = model;

    {
        const juce::ScopedLock sl (outputLock);
        output.clear();
    }

    outputReader = std::thread ([this, process = server.get()]
    {
        char buffer[1024];

        for (int n; (n = process->readProcessOutput (buffer, sizeof (buffer))) > 0;)
        {
            const juce::ScopedLock sl (outputLock);
            output = (output + juce::String::fromUTF8 (buffer, n)).getLastCharacters (8000);
        }
    });

    return juce::Result::ok();
}

juce::String Engine::recentOutput() const
{
    const juce::ScopedLock sl (outputLock);
    return output;
}

void Engine::stop()
{
    if (server != nullptr)
        server->kill();

    if (outputReader.joinable())
        outputReader.join();

    server.reset();
}

//==============================================================================
TranscriptionJob::TranscriptionJob (Engine& e, juce::File audioFile, juce::StringArray instrumentsToUse, juce::String modelToUse, juce::String id,
                                    juce::File outputDirectory, std::function<void (const Status&)> callback)
    : juce::Thread ("Audio2MIDI transcription"),
      engine (e),
      audio (std::move (audioFile)),
      instruments (std::move (instrumentsToUse)),
      model (std::move (modelToUse)),
      clientId (std::move (id)),
      outputDir (std::move (outputDirectory)),
      onUpdate (std::move (callback))
{
}

TranscriptionJob::~TranscriptionJob()
{
    signalThreadShouldExit();

    {
        const juce::ScopedLock sl (streamLock);

        if (activeStream != nullptr)
            activeStream->cancel();
    }

    stopThread (10000);
}

void TranscriptionJob::run()
{
    publish (Status::Stage::startingEngine, TRANS ("Starting the transcription engine."), -1.0);

    const auto ready = engine.ensureRunning (*this, model, [this] (const juce::String& message)
    {
        publish (Status::Stage::startingEngine, message, -1.0);
    });

    if (ready.failed())
    {
        if (! threadShouldExit())
            publish (Status::Stage::failed, ready.getErrorMessage(), 0.0);

        return;
    }

    const juce::ScopeGuard released { [this] { engine.release(); } };

    if (threadShouldExit())
        return;

    publish (Status::Stage::transcribing, TRANS ("Transcribing"), 0.0);
    StreamState state;

    if (const auto result = transcribe (state); result.failed())
    {
        if (! threadShouldExit())
            publish (Status::Stage::failed, result.getErrorMessage(), 0.0, (int) state.notes.size());

        return;
    }

    juce::MemoryBlock aligned;
    juce::String alignError;

    if (! state.beatGrid.isObject())
        alignError = TRANS ("No beat was found in this audio.");
    else if (const auto result = align (state, aligned); result.failed())
        alignError = result.getErrorMessage();

    if (! threadShouldExit())
        publish (finishedStatus (*state.midi, aligned, alignError, outputDir, audio.getFileNameWithoutExtension()));
}

juce::Result TranscriptionJob::transcribe (StreamState& state)
{
    // The upload is buffered in memory inside the host, so keep it far from what could take a DAW down.
    if (audio.getSize() > 250 * 1024 * 1024)
        return fail (TRANS ("The audio file is larger than 250 MB. Transcribe a shorter section."));

    auto url = Engine::url ("/transcribe").withFileToUpload ("file", audio, "application/octet-stream");

    for (const auto& name : instruments)
        url = url.withParameter ("instruments", name);

    juce::WebInputStream stream (url, true);
    // Long, dense recordings can go minutes between events on a slow machine.
    stream.withConnectionTimeout (10 * 60 * 1000).withExtraHeaders ("X-Client-Id: " + clientId);

    if (! setActiveStream (&stream))
        return fail (TRANS ("Cancelled."));

    const juce::ScopeGuard forget { [this] { setActiveStream (nullptr); } };

    if (! stream.connect (nullptr))
        return fail (TRANS ("Could not reach the transcription engine."));

    if (const auto status = stream.getStatusCode(); status != 200)
    {
        if (status == 503)
            return fail (TRANS ("The engine is busy with another transcription. Try again when it has finished."));

        const auto body = stream.readEntireStreamAsString();
        const auto detail = juce::JSON::parse (body)["detail"].toString();
        return fail (TRANS ("The engine rejected the audio (HTTP %status%):").replace ("%status%", juce::String (status)) + " " + (detail.isNotEmpty() ? detail : body));
    }

    auto reportedChunks = -1;
    juce::uint32 reported = 0;

    const auto report = [&]
    {
        reportedChunks = state.completedChunks;
        reported = juce::Time::getMillisecondCounter();
        Status status;
        status.stage = Status::Stage::transcribing;
        status.message = TRANS ("Transcribing");
        status.progress = state.totalChunks > 0 ? (double) state.completedChunks / state.totalChunks : 0.0;
        status.notes = (int) state.notes.size();
        // A copy: later "end" events still change notes the editor would be drawing.
        status.liveNotes = std::make_shared<const std::vector<Note>> (state.notes);
        publish (std::move (status));
    };

    while (! threadShouldExit() && ! stream.isExhausted() && ! state.midi.has_value())
    {
        const auto line = stream.readNextLine();
        handleStreamLine (line, state);

        // Ten snapshots a second are enough to watch the notes arrive. A finished chunk always
        // reports, because its progress event is the last line until the next chunk is done.
        if (state.completedChunks != reportedChunks || (line.isNotEmpty() && juce::Time::getMillisecondCounter() - reported >= 100))
            report();
    }

    if (state.midi.has_value())
        report(); // the stream closes held notes after the last progress event

    if (threadShouldExit())
        return fail (TRANS ("Cancelled."));

    if (! state.midi.has_value())
        return fail (TRANS ("The engine stopped before the transcription finished."));

    return juce::Result::ok();
}

juce::Result TranscriptionJob::align (const StreamState& state, juce::MemoryBlock& aligned)
{
    juce::WebInputStream stream (Engine::url ("/export").withPOSTData (alignRequest (state.notes, state.beatGrid)), true);
    stream.withConnectionTimeout (60 * 1000).withExtraHeaders ("Content-Type: application/json");

    // Cancellable like the transcription: a job the destructor gives up on never releases the engine.
    if (! setActiveStream (&stream))
        return fail (TRANS ("Cancelled."));

    const juce::ScopeGuard forget { [this] { setActiveStream (nullptr); } };

    if (! stream.connect (nullptr))
        return fail (TRANS ("Could not reach the transcription engine to align the notes."));

    const auto status = stream.getStatusCode();
    stream.readIntoMemoryBlock (aligned);

    if (threadShouldExit())
        return fail (TRANS ("Cancelled."));

    if (status != 200)
    {
        const auto body = aligned.toString().substring (0, 300);
        aligned.reset();
        return fail (TRANS ("Aligning the notes failed (HTTP %status%):").replace ("%status%", juce::String (status)) + " " + body);
    }

    return juce::Result::ok();
}

bool TranscriptionJob::setActiveStream (juce::WebInputStream* stream)
{
    const juce::ScopedLock sl (streamLock);

    if (stream != nullptr && threadShouldExit())
        return false;

    activeStream = stream;
    return true;
}

void TranscriptionJob::publish (Status status) { onUpdate (status); }

void TranscriptionJob::publish (Status::Stage stage, const juce::String& message, double progress, int notes)
{
    Status status;
    status.stage = stage;
    status.message = message;
    status.progress = progress;
    status.notes = notes;
    publish (std::move (status));
}
} // namespace a2m
