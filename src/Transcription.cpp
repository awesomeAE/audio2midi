#include "Transcription.h"

#include <complex>
#include <map>
#include <numeric>
#include <set>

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

// A track's instrument, named the way the stream names it.
juce::String instrumentName (const juce::MidiMessage& trackName)
{
    return trackName.getTextFromTextMetaEvent().trim().toLowerCase().replaceCharacter (' ', '_');
}

// Where every note-on's velocity byte sits in a standard MIDI file, keyed by track and pitch, in file
// order. Walks the chunks and running status the way juce::MidiFile reads them; nullopt if they don't parse.
using VelocityBytes = std::map<std::pair<int, int>, std::vector<size_t>>;

std::optional<VelocityBytes> velocityBytes (const juce::MemoryBlock& midi, int& tracks)
{
    const auto* data = static_cast<const juce::uint8*> (midi.getData());
    const auto size = midi.getSize();
    const auto u32 = [data] (size_t at) { return (size_t) data[at] << 24 | (size_t) data[at + 1] << 16 | (size_t) data[at + 2] << 8 | data[at + 3]; };
    const auto readLength = [data] (size_t& at, size_t end) -> std::optional<size_t>
    {
        size_t value = 0;

        for (int n = 0; n < 4 && at < end; ++n)
        {
            const auto byte = data[at++];
            value = value << 7 | (byte & 0x7f);

            if ((byte & 0x80) == 0)
                return value;
        }

        return std::nullopt;
    };

    if (size < 14 || std::memcmp (data, "MThd", 4) != 0 || u32 (4) < 6 || 8 + u32 (4) > size)
        return std::nullopt;

    const auto chunks = (int) (data[10] << 8 | data[11]);
    auto chunk = 8 + u32 (4);
    VelocityBytes found;
    tracks = 0;

    for (int i = 0; i < chunks; ++i)
    {
        if (chunk + 8 > size || chunk + 8 + u32 (chunk + 4) > size)
            return std::nullopt;

        const auto end = chunk + 8 + u32 (chunk + 4);

        if (std::memcmp (data + chunk, "MTrk", 4) == 0)
        {
            juce::uint8 status = 0;

            for (auto at = chunk + 8; at < end;)
            {
                if (! readLength (at, end).has_value())
                    return std::nullopt;

                if (at >= end)
                    break;

                const auto first = data[at];

                if (first == 0xff || first == 0xf0 || first == 0xf7) // meta event or sysex: skip by its length
                {
                    at += first == 0xff ? 2 : 1;
                    const auto length = readLength (at, end);

                    if (! length.has_value() || at + *length > end)
                        return std::nullopt;

                    at += *length;
                    continue;
                }

                if (first > 0xf0)
                    return std::nullopt;

                if ((first & 0x80) != 0)
                {
                    status = first;
                    ++at;
                }
                else if (status == 0)
                {
                    return std::nullopt;
                }

                const auto dataBytes = (status & 0xe0) == 0xc0 ? 1u : 2u; // program change and channel pressure take one

                if (at + dataBytes > end)
                    return std::nullopt;

                if ((status & 0xf0) == 0x90 && data[at + 1] > 0) // velocity 0 is a note-off
                    found[{ tracks, data[at] }].push_back (at + 1);

                at += dataBytes;
            }

            ++tracks;
        }

        chunk = end;
    }

    return found;
}

double pitchFrequency (int pitch) { return 440.0 * std::pow (2.0, (pitch - 69) / 12.0); }

// The amplitude of a sinusoid at `frequency` in `x`, through a Hann window: dividing by the window's
// sum makes frames of any length comparable.
double partialAmplitude (const float* x, int samples, double frequency, double sampleRate)
{
    const auto step = juce::MathConstants<double>::twoPi * frequency / sampleRate;
    const auto windowStep = juce::MathConstants<double>::twoPi / juce::jmax (1, samples - 1);
    const std::complex<double> rotation (std::cos (step), -std::sin (step)), windowRotation (std::cos (windowStep), std::sin (windowStep));
    std::complex<double> phasor (1.0, 0.0), windowPhasor (1.0, 0.0), sum;
    auto weights = 0.0;

    for (int i = 0; i < samples; ++i)
    {
        const auto weight = 0.5 - 0.5 * windowPhasor.real();
        sum += weight * (double) x[i] * phasor;
        weights += weight;
        phasor *= rotation;
        windowPhasor *= windowRotation;
    }

    return weights > 0.0 ? 2.0 * std::abs (sum) / weights : 0.0;
}

// A note's level from its partials `harmonics`, each scaled by its number: a spectrum that falls off
// as 1/h reads the same whichever partials are left after masking.
double partialsLevel (const float* x, int samples, double f0, double sampleRate, const std::vector<int>& harmonics)
{
    auto power = 0.0;

    for (const auto h : harmonics)
        power += juce::square (h * partialAmplitude (x, samples, h * f0, sampleRate));

    return std::sqrt (power / (double) harmonics.size());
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
                instrument = instrumentName (message);
            else if (message.isNoteOn())
                notes.push_back ({ instrument, message.getNoteNumber(), message.getTimeStamp(),
                                   event->noteOffObject != nullptr ? event->noteOffObject->message.getTimeStamp() : -1.0,
                                   message.getChannel(), message.getVelocity() });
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

namespace
{
using Sequence = juce::MidiMessageSequence;
using Message = juce::MidiMessage;
using Block = juce::MemoryBlock;

bool readScore (const Block& data, juce::MidiFile& file)
{
    juce::MemoryInputStream in (data, false);
    return file.readFrom (in) && file.getNumTracks() >= 2 && file.getTimeFormat() > 0;
}

Block encode (const juce::MidiFile& file)
{
    juce::MemoryOutputStream out;
    return file.writeTo (out, 1) ? out.getMemoryBlock() : Block();
}

Block manualMidi (const Block& data, Grid grid)
{
    juce::MidiFile source, output;
    if (! readScore (data, source))
        return {};

    int meter = 4;
    for (auto* e : *source.getTrack (0))
        if (e->message.isTimeSignatureMetaEvent())
        {
            int denominator;
            e->message.getTimeSignatureInfo (meter, denominator);
            if (denominator != 4 || meter < 1 || meter > 32)
                return {};
        }

    source.convertTimestampTicksToSeconds();
    const auto oldOffset = barOffset (source);
    const auto tempo = juce::roundToInt (60000000.0 / grid.bpm);
    const auto beat = tempo / 1000000.0;
    const auto bar = beat * meter;
    // Keep pickups, including any negative preview time from the engine's onset correction.
    double earliest = 0;
    for (int i = 1; i < source.getNumTracks(); ++i)
        for (auto* e : *source.getTrack (i))
            if (e->message.isNoteOn())
            {
                earliest = std::min (earliest, e->message.getTimeStamp() - oldOffset);
                break;
            }
    const auto offset = std::ceil ((grid.downbeat - earliest) / bar) * bar - grid.downbeat;
    if (! std::isfinite (offset) || offset > 86400)
        return {};
    const auto snap = [=] (double time)
    {
        return std::round ((time - oldOffset + offset) * 4 / beat) * 120;
    };

    output.setTicksPerQuarterNote (480);
    Sequence conductor;
    conductor.addEvent (Message::timeSignatureMetaEvent (meter, 4));
    conductor.addEvent (Message::tempoMetaEvent (tempo));
    conductor.addEvent (Message::textMetaEvent (6, "muscriptor:bar_offset=" + juce::String (offset, 9)));
    output.addTrack (conductor);

    for (int i = 1; i < source.getNumTracks(); ++i)
    {
        Sequence track;
        track.addEvent (Message::tempoMetaEvent (tempo));
        // Last strike wins at coincident onsets. End a ringing note before its next strike.
        std::map<int, std::map<double, std::pair<double, Message>>> strikes;
        for (auto* e : *source.getTrack (i))
        {
            const auto& m = e->message;
            if (m.isTrackNameEvent() || m.isProgramChange())
                track.addEvent (m.withTimeStamp (0));
            if (! m.isNoteOn())
                continue;
            if (e->noteOffObject == nullptr)
                return {};
            const auto start = snap (m.getTimeStamp());
            const auto end = m.getChannel() == 10 ? start + 15 : std::max (start + 120, snap (e->noteOffObject->message.getTimeStamp()));
            strikes[m.getNoteNumber()][start] = { end, m };
        }
        for (const auto& group : strikes)
            for (auto it = group.second.begin(); it != group.second.end(); ++it)
            {
                const auto& [end, note] = it->second;
                const auto next = std::next (it);
                track.addEvent (note.withTimeStamp (it->first));
                track.addEvent (Message::noteOff (note.getChannel(), note.getNoteNumber()),
                                next == group.second.end() ? end : std::min (end, next->first));
            }
        output.addTrack (track);
    }
    return encode (output);
}

Block replaceTrack (const Block& original, const Block& incoming, const juce::String& name)
{
    juce::MidiFile base, part, output;
    if (! readScore (original, base) || ! readScore (incoming, part) || part.getNumTracks() != 2
        || countNotes (*part.getTrack (1)) == 0 || trackName (*part.getTrack (1), 1).toLowerCase().replaceCharacter (' ', '_') != name
        || base.getTimeFormat() != part.getTimeFormat())
        return {};

    int index = -1, channel = 0;
    std::set<int> used;
    for (int i = 1; i < base.getNumTracks(); ++i)
    {
        const auto& track = *base.getTrack (i);
        if (trackName (track, i).toLowerCase().replaceCharacter (' ', '_') == name)
        {
            if (index >= 0)
                return {};
            index = i;
        }
        for (auto* e : track)
            if (e->message.isNoteOn())
            {
                used.insert (e->message.getChannel());
                if (index == i)
                    channel = e->message.getChannel();
            }
    }
    if (channel == 0)
    {
        for (int ch = 1; ch <= 16; ++ch)
            if ((ch == 10) == (name == "drums") && ! used.contains (ch))
            {
                channel = ch;
                break;
            }
        if (channel == 0)
            return {};
    }

    // The SSE beat array is rounded to milliseconds. Project through seconds
    // even when a re-export differs by just one tempo event or a whole pickup bar.
    const auto delta = barOffset (base) - barOffset (part);
    part.convertTimestampTicksToSeconds();
    Sequence replacement;
    double seconds = 0, tick = 0, rate = base.getTimeFormat() * 2.0;
    auto* conductor = base.getTrack (0);
    int cursor = 0;
    for (auto* e : *conductor)
        if (e->message.isTempoMetaEvent())
            replacement.addEvent (e->message);

    for (auto* e : *part.getTrack (1))
    {
        auto m = e->message;
        if (m.isTempoMetaEvent() || m.isEndOfTrackMetaEvent())
            continue;
        if (m.isNoteOn() && e->noteOffObject == nullptr)
            return {};
        if (m.getChannel() != 0)
            m.setChannel (channel);
        const auto time = m.isNoteOnOrOff() ? m.getTimeStamp() + delta : 0.0;
        while (cursor < conductor->getNumEvents())
        {
            const auto& event = conductor->getEventPointer (cursor)->message;
            const auto at = seconds + (event.getTimeStamp() - tick) / rate;
            if (at > time)
                break;
            ++cursor;
            if (event.isTempoMetaEvent())
            {
                seconds = at;
                tick = event.getTimeStamp();
                rate = base.getTimeFormat() / event.getTempoSecondsPerQuarterNote();
            }
        }
        const auto position = std::round (tick + (time - seconds) * rate);
        if (! std::isfinite (position) || position < 0)
            return {};
        replacement.addEvent (m.withTimeStamp (position));
    }

    output.setTicksPerQuarterNote (base.getTimeFormat());
    for (int i = 0; i < base.getNumTracks(); ++i)
        output.addTrack (i == index ? replacement : *base.getTrack (i));
    if (index < 0)
        output.addTrack (replacement);
    return encode (output);
}
} // namespace

bool setGrid (Status& result, std::optional<Grid> grid)
{
    if (! grid)
    {
        if (result.manual)
        {
            result.alignedMidi = std::move (result.detectedMidi);
            result.estimatedAlignedMidi = std::move (result.detectedEstimate);
            result.manual.reset();
        }
        return true;
    }
    if (! grid->valid())
        return false;
    auto aligned = manualMidi (result.midi, *grid);
    auto estimate = result.estimatedMidi.isEmpty() ? Block() : manualMidi (result.estimatedMidi, *grid);
    if (aligned.isEmpty() || (! result.estimatedMidi.isEmpty() && estimate.isEmpty()))
        return false;
    if (! result.manual)
    {
        result.detectedMidi = std::move (result.alignedMidi);
        result.detectedEstimate = std::move (result.estimatedAlignedMidi);
    }
    result.manual = grid;
    result.alignedMidi = std::move (aligned);
    result.estimatedAlignedMidi = std::move (estimate);
    return true;
}

bool mergeInstrument (Status& result, const Status& retry, const juce::String& instrument)
{
    if (retry.stage != Status::Stage::done || ! instrumentNames().contains (instrument))
        return false;
    auto candidate = result;
    setGrid (candidate, {});
    const auto merge = [&] (Block& fixed, Block& estimated, const Block& next, const Block& nextEstimate)
    {
        if (! estimated.isEmpty() || ! nextEstimate.isEmpty())
        {
            estimated = replaceTrack (estimated.isEmpty() ? fixed : estimated, nextEstimate.isEmpty() ? next : nextEstimate, instrument);
            if (estimated.isEmpty())
                return false;
        }
        fixed = replaceTrack (fixed, next, instrument);
        return ! fixed.isEmpty();
    };
    if (! merge (candidate.midi, candidate.estimatedMidi, retry.midi, retry.estimatedMidi)
        || (! candidate.alignedMidi.isEmpty() && ! merge (candidate.alignedMidi, candidate.estimatedAlignedMidi,
                                                          retry.alignedMidi, retry.estimatedAlignedMidi))
        || ! setGrid (candidate, result.manual))
        return false;
    result = std::move (candidate);
    return true;
}

bool completeResult (const Status& result)
{
    const auto complete = [&] (const Block& data, const std::vector<Part>& parts)
    {
        if (data.isEmpty())
            return true;
        if (parts.size() != result.parts.size())
            return false;
        // Quantization can change which instrument sounds first.
        return std::is_permutation (parts.begin(), parts.end(), result.parts.begin(),
                                    [] (const Part& a, const Part& b) { return a.name == b.name; });
    };
    return result.stage == Status::Stage::done && ! result.parts.empty()
        && complete (result.estimatedMidi, result.estimatedParts) && complete (result.alignedMidi, result.alignedParts)
        && complete (result.estimatedAlignedMidi, result.estimatedAlignedParts);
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

juce::String resultSummary (const std::vector<Part>& parts)
{
    if (parts.empty())
        return TRANS ("No notes found.");
    return (parts.size() == 2 ? TRANS ("%notes% notes in 1 part") : TRANS ("%notes% notes in %parts% parts"))
        .replace ("%notes%", juce::String (parts.front().notes))
        .replace ("%parts%", juce::String (parts.size() - 1));
}

Status finishedStatus (Status done, const juce::File& dir, const juce::String& baseName)
{
    done.parts.clear();
    done.estimatedParts.clear();
    done.alignedParts.clear();
    done.estimatedAlignedParts.clear();
    done.stage = Status::Stage::done;
    done.progress = 1.0;

    if (const auto written = writeParts (done.midi, dir, baseName, done.parts); written.failed())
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
    done.message = resultSummary (done.parts);

    if (! done.alignedMidi.isEmpty())
        if (const auto written = writeParts (done.alignedMidi, dir.getChildFile ("Aligned"), baseName, done.alignedParts); written.failed())
        {
            done.alignError = written.getErrorMessage();
            done.alignedParts.clear();
        }

    // Optional like the aligned version: without them the engine's fixed velocities are all there is.
    const auto writeEstimate = [&] (const juce::MemoryBlock& midi, const juce::File& folder, std::vector<Part>& parts)
    {
        if (! midi.isEmpty() && writeParts (midi, folder, baseName, parts).failed())
            parts.clear();
    };

    const auto estimates = dir.getChildFile ("Estimated velocity");
    writeEstimate (done.estimatedMidi, estimates, done.estimatedParts);
    writeEstimate (done.estimatedAlignedMidi, estimates.getChildFile ("Aligned"), done.estimatedAlignedParts);
    return done;
}

bool estimateVelocities (juce::AudioFormatReader& audio, std::vector<Note>& notes, std::vector<VelocitySource>* sources)
{
    const auto sampleRate = audio.sampleRate;
    const auto channels = (int) audio.numChannels;

    if (sampleRate <= 0.0 || channels <= 0)
        return false;

    std::vector<size_t> order (notes.size());
    std::iota (order.begin(), order.end(), size_t { 0 });
    std::stable_sort (order.begin(), order.end(), [&] (size_t a, size_t b) { return notes[a].start < notes[b].start; });
    std::vector<double> starts;

    for (const auto i : order)
        starts.push_back (notes[i].start);

    // Per note: the level of its partials after the onset; 0 when it can't be measured, -1 when it takes no part.
    std::vector<double> levels (notes.size(), -1.0);
    std::vector<bool> capped (notes.size()); // measured under a note of its pitch still ringing
    juce::AudioBuffer<float> buffer;
    std::vector<int> harmonics;
    std::vector<double> sounding; // partials of the other notes heard around the onset

    for (size_t i = 0; i < notes.size(); ++i)
    {
        if (juce::Thread::currentThreadShouldExit())
            return false;

        auto& note = notes[i];
        note.velocity = 0;
        const auto f0 = pitchFrequency (note.pitch);

        // Drums keep the engine's velocity: their hits have no pitch to follow.
        if (note.instrument == "drums" || note.end < note.start || ! juce::isPositiveAndBelow (note.pitch, 128) || f0 >= 0.45 * sampleRate)
            continue;

        levels[i] = 0.0;

        // Streamed onsets can be a little late, so frames start up to 30 ms after the onset; what rang
        // before is measured up to 20 ms before it, in case the onset is early.
        const auto from = note.start, to = note.start + 0.03, preEnd = note.start - 0.02;
        auto length = juce::jlimit (0.046, 0.12, 16.0 / f0); // 16 periods keep neighbours a tone away apart
        auto end = to + length;                               // where the last frame ends
        auto previous = -1.0e9;                               // the last earlier onset of this pitch on this instrument
        const auto first = std::lower_bound (starts.begin(), starts.end(), note.start - 10.0) - starts.begin();
        const auto last = std::lower_bound (starts.begin(), starts.end(), end) - starts.begin();

        for (auto k = first; k < last; ++k)
            if (const auto& other = notes[order[(size_t) k]]; &other != &note && other.pitch == note.pitch && other.instrument == note.instrument)
            {
                if (other.start > note.start + 0.005)
                    end = std::min (end, other.start - 0.005); // frames stop before the next attack of this pitch
                else if (other.start < note.start - 0.005)
                    previous = std::max (previous, other.start);
            }

        length = std::min (length, end - from);
        const auto preLength = std::min (length, preEnd - previous - 0.03); // after the last attack of this pitch

        if (length < 0.02 || preLength < 0.01)
            continue;

        sounding.clear();

        for (auto k = first; k < last; ++k)
        {
            const auto& other = notes[order[(size_t) k]];

            if (&other == &note || other.instrument == "drums" || (other.pitch == note.pitch && other.instrument == note.instrument))
                continue;

            if (other.start < end && (other.end < other.start || other.end > preEnd - preLength))
                for (int h = 1; h <= 4; ++h)
                    sounding.push_back (h * pitchFrequency (other.pitch));
        }

        const auto masked = [&] (double frequency)
        {
            const auto tolerance = std::max (0.03 * frequency, 2.0 / length); // the window's main lobe
            return std::any_of (sounding.begin(), sounding.end(), [&] (double f) { return std::abs (f - frequency) < tolerance; });
        };

        // Without a fundamental of its own, e.g. an octave above another note, the level would be the other note's.
        if (masked (f0))
            continue;

        harmonics.clear();

        for (int h = 1; h <= 4 && h * f0 < 0.45 * sampleRate; ++h)
            if (! masked (h * f0))
                harmonics.push_back (h);

        const auto readStart = (juce::int64) std::floor ((preEnd - preLength) * sampleRate);
        const auto samples = (int) std::ceil ((end - preEnd + preLength) * sampleRate);
        buffer.setSize (channels, samples, false, false, true);

        if (! audio.read (buffer.getArrayOfWritePointers(), channels, readStart, samples))
            return false;

        for (int channel = 1; channel < channels; ++channel)
            buffer.addFrom (0, 0, buffer, channel, 0, samples);

        buffer.applyGain (0, 0, samples, 1.0f / (float) channels);
        const auto* mono = buffer.getReadPointer (0);
        const auto pre = (int) std::round (preLength * sampleRate);
        const auto onset = (int) std::round ((from - preEnd + preLength) * sampleRate);
        const auto frame = (int) std::round (length * sampleRate);
        const auto lastFrame = onset + (int) std::round ((to - from) * sampleRate);
        const auto before = partialsLevel (mono, pre, f0, sampleRate, harmonics);
        auto peak = 0.0;

        for (auto at = onset; at <= lastFrame && at + frame <= samples; at += (int) std::round (0.01 * sampleRate))
            peak = std::max (peak, partialsLevel (mono + at, frame, f0, sampleRate, harmonics));

        // Below -80 dBFS, or far under everything else playing, it is too faint to rank. A note still ringing
        // at this pitch adds to the level with a phase that can't be told apart from the new attack's, so an
        // attack that doesn't at least double it only tells that it was no louder than usual.
        const auto everything = buffer.getRMSLevel (0, onset, samples - onset);
        levels[i] = peak > 1.0e-4 && peak > 0.03 * everything ? peak : 0.0;
        capped[i] = peak < 2.0 * before;
    }

    std::map<juce::String, std::vector<double>> decibels;
    std::set<juce::String> estimated;

    for (size_t i = 0; i < notes.size(); ++i)
        if (levels[i] > 0.0 && ! capped[i])
            decibels[notes[i].instrument].push_back (juce::Decibels::gainToDecibels (levels[i]));

    for (auto& [instrument, values] : decibels)
    {
        // Too few notes to tell what loud is for this instrument.
        if (values.size() < 4)
            continue;

        estimated.insert (instrument);

        std::nth_element (values.begin(), values.begin() + (std::ptrdiff_t) (values.size() / 2), values.end());
        const auto median = values[values.size() / 2];

        // General MIDI and DLS synths play velocity v at 40 log10 (v / 127) dB, so velocities a factor
        // 10^(d / 40) apart sound d dB apart, as the notes did in the audio.
        for (size_t i = 0; i < notes.size(); ++i)
            if (notes[i].instrument == instrument && levels[i] >= 0.0)
                notes[i].velocity = levels[i] > 0.0 ? juce::jlimit (20, capped[i] ? 80 : 127, juce::roundToInt (80.0 * std::pow (10.0, (juce::Decibels::gainToDecibels (levels[i]) - median) / 40.0)))
                                                    : 80;
    }

    if (sources != nullptr)
    {
        sources->clear();

        for (size_t i = 0; i < notes.size(); ++i)
            sources->push_back (levels[i] < 0.0                            ? VelocitySource::none
                                : estimated.count (notes[i].instrument) == 0 ? VelocitySource::sparse
                                : levels[i] == 0.0                         ? VelocitySource::fallback
                                : capped[i]                                ? VelocitySource::capped
                                                                           : VelocitySource::measured);
    }

    return true;
}

bool estimateVelocities (const juce::File& audio, std::vector<Note>& notes, std::vector<VelocitySource>* sources)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (audio));
    return reader != nullptr && estimateVelocities (*reader, notes, sources);
}

juce::MemoryBlock withVelocities (const juce::MemoryBlock& midi, const std::vector<Note>& notes, double onsetDelay)
{
    juce::MemoryInputStream in (midi, false);
    juce::MidiFile file;
    int tracks = 0;
    const auto bytes = velocityBytes (midi, tracks);

    if (! bytes.has_value() || ! file.readFrom (in) || file.getTimeFormat() <= 0 || tracks != file.getNumTracks())
        return {};

    const auto offset = barOffset (file);
    file.convertTimestampTicksToSeconds(); // through the tempo map

    std::map<std::pair<juce::String, int>, std::vector<const Note*>> streamed;

    for (const auto& note : notes)
        if (note.end >= note.start) // the engine only writes closed notes
            streamed[{ note.instrument, note.pitch }].push_back (&note);

    for (auto& [key, group] : streamed)
        std::stable_sort (group.begin(), group.end(), [] (const Note* a, const Note* b) { return a->start < b->start; });

    juce::MemoryBlock result (midi);
    auto* data = static_cast<juce::uint8*> (result.getData());
    auto set = false;

    for (int track = 0; track < file.getNumTracks(); ++track)
    {
        juce::String instrument;
        std::map<int, std::vector<double>> onsets; // per pitch, on the audio's clock

        for (const auto* event : *file.getTrack (track))
            if (event->message.isTrackNameEvent())
                instrument = instrumentName (event->message);
            else if (event->message.isNoteOn())
                onsets[event->message.getNoteNumber()].push_back (event->message.getTimeStamp() - offset + onsetDelay);

        for (const auto& [pitch, times] : onsets)
        {
            const auto group = streamed.find ({ instrument, pitch });
            const auto at = bytes->find ({ track, pitch });

            // More notes than were streamed: the file isn't the stream's, so nothing to pair them with.
            if (group == streamed.end() || at == bytes->end() || at->second.size() != times.size() || times.size() > group->second.size())
                continue;

            const auto& candidates = group->second;

            for (size_t k = 0, next = 0; k < times.size(); ++k)
            {
                // The nearest onset that leaves one candidate for each later note, so equal counts pair in order.
                const auto lastCandidate = candidates.size() - (times.size() - k);
                const auto distance = [&] (size_t c, size_t to) { return std::abs (candidates[c]->start - times[to]); };
                auto best = next;

                for (auto c = next + 1; c <= lastCandidate; ++c)
                    if (distance (c, k) <= distance (best, k))
                        best = c;

                // Of notes the engine put on one onset it kept the last: later ones nearer this onset than the next.
                while (best < lastCandidate && (k + 1 == times.size() || distance (best + 1, k) < distance (best + 1, k + 1)))
                    ++best;

                next = best + 1;

                if (const auto velocity = candidates[best]->velocity; velocity > 0)
                {
                    data[at->second[k]] = (juce::uint8) juce::jlimit (1, 127, velocity);
                    set = true;
                }
            }
        }
    }

    return set ? result : juce::MemoryBlock();
}

juce::String alignRequest (const std::vector<Note>& notes, const juce::var& beatGrid, bool quantize)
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
    options->setProperty ("quantize", quantize);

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

static juce::Result resolvePython (juce::Thread& caller, const juce::String& package, juce::File& python,
                                   const std::function<void (const juce::String&)>& report)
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
                                               "--from", package,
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

    for (const auto& line : juce::StringArray::fromLines (installOutput))
        if (const auto path = line.trim(); juce::File::isAbsolutePath (path) && juce::File (path).existsAsFile())
            python = juce::File (path);

    if (installer.getExitCode() != 0 || python == juce::File())
        return fail (TRANS ("Installing the transcription engine failed.") + "\n\n" + installOutput.trim());

    return juce::Result::ok();
}

juce::Result Engine::launch (juce::Thread& caller, const juce::String& model, const std::function<void (const juce::String&)>& report)
{
    juce::File python;
    if (auto resolved = resolvePython (caller, juce::String ("muscriptor==") + engineVersion, python, report); resolved.failed())
        return resolved;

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

    const auto ready = useDettato ? juce::Result::ok() : engine.ensureRunning (*this, model, [this] (const juce::String& message)
    {
        publish (Status::Stage::startingEngine, message, -1.0);
    });

    if (ready.failed())
    {
        if (! threadShouldExit())
            publish (Status::Stage::failed, ready.getErrorMessage(), 0.0);

        return;
    }

    const juce::ScopeGuard released { [this] { if (! useDettato) engine.release(); } };

    if (threadShouldExit())
        return;

    if (! useDettato)
        publish (Status::Stage::transcribing, TRANS ("Transcribing"), 0.0);
    StreamState state;

    if (const auto result = useDettato ? transcribeDettato (state) : transcribe (state); result.failed())
    {
        if (! threadShouldExit())
            publish (Status::Stage::failed, result.getErrorMessage(), 0.0, (int) state.notes.size());

        return;
    }

    Status result;
    result.fromDettato = useDettato;
    result.midi = *state.midi;
    // Conditioning changes onset-delay and subdivision detection. Re-export both
    // versions against the first pass, without changing its conductor track.
    if (retryGrid.isObject())
    {
        state.beatGrid = retryGrid;
        result.midi.reset();
        if (const auto raw = align (state, result.midi, false); raw.failed())
            return publish (Status::Stage::failed, raw.getErrorMessage(), 0.0);
    }
    result.detectedGrid = state.beatGrid;

    if (! state.beatGrid.isObject())
        result.alignError = TRANS ("No beat was found in this audio.");
    else if (const auto aligned = align (state, result.alignedMidi); aligned.failed())
        result.alignError = aligned.getErrorMessage();

    // On this thread, never the host's audio thread. Without an estimate the fixed velocities stay.
    if (estimateVelocities (audio, state.notes))
    {
        const auto onsetDelay = static_cast<double> (state.beatGrid["onset_delay"]);
        result.estimatedMidi = withVelocities (result.midi, state.notes, onsetDelay);

        if (! result.estimatedMidi.isEmpty() && ! result.alignedMidi.isEmpty())
            result.estimatedAlignedMidi = withVelocities (result.alignedMidi, state.notes, onsetDelay);
    }

    if (! threadShouldExit())
        publish (finishedStatus (std::move (result), outputDir, audio.getFileNameWithoutExtension()));
}

juce::Result TranscriptionJob::transcribeDettato (StreamState& state)
{
    juce::File python;
    auto resolved = resolvePython (*this, "dettato==2.0.1", python, [this] (const juce::String& message)
    {
        publish (Status::Stage::startingEngine, message, -1.0);
    });
    if (resolved.failed())
        return resolved;

    if (! outputDir.createDirectory())
        return fail (TRANS ("Could not create %path%").replace ("%path%", outputDir.getFullPathName()));

    // One isolated process per job. Pass paths as arguments, never as Python source.
    const juce::TemporaryFile midi (outputDir.getChildFile ("performance.mid"));
    const auto script = "import sys; from dettato.pipeline import Dettato; "
                        "Dettato.from_pretrained().transcribe(sys.argv[1]).save_midi(sys.argv[2])";
    juce::ChildProcess child;
    publish (Status::Stage::transcribing, TRANS ("Transcribing"), -1.0);
    if (! child.start (juce::StringArray { python.getFullPathName(), "-I", "-X", "utf8", "-c", script,
                                           audio.getFullPathName(), midi.getFile().getFullPathName() }))
        return fail (TRANS ("Could not start %path%").replace ("%path%", python.getFullPathName()));

    juce::String details;
    std::thread drain ([&] { details = child.readAllProcessOutput(); });
    while (child.isRunning())
    {
        if (threadShouldExit())
        {
            child.kill();
            drain.join();
            return fail (TRANS ("Cancelled."));
        }
        child.waitForProcessToFinish (200);
    }
    drain.join();

    juce::MidiFile file;
    if (child.getExitCode() != 0 || ! midi.getFile().loadFileAsData (state.midi.emplace())
        || ! readScore (*state.midi, file))
        return fail (TRANS ("Transcription failed") + "\n" + details.getLastCharacters (1500).trim());

    file.convertTimestampTicksToSeconds();
    state.notes = midiNotes (file);
    return juce::Result::ok();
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

juce::Result TranscriptionJob::align (const StreamState& state, juce::MemoryBlock& aligned, bool quantize)
{
    juce::WebInputStream stream (Engine::url ("/export").withPOSTData (alignRequest (state.notes, state.beatGrid, quantize)), true);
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
