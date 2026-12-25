// Unit tests:          Audio2MidiTests
// Real engine run:     Audio2MidiTests --e2e <audio file> [--model small|medium|large] [instrument ...]
// Velocity timing:     Audio2MidiTests --velocity-bench <audio file>
#include "Transcription.h"

#include <array>
#include <iostream>
#include <map>

namespace
{
int countNotes (const juce::MidiMessageSequence& track)
{
    int notes = 0;

    for (const auto* event : track)
        notes += event->message.isNoteOn() ? 1 : 0;

    return notes;
}

juce::MidiFile readMidi (const juce::MemoryBlock& data)
{
    juce::MemoryInputStream in (data, false);
    juce::MidiFile file;
    file.readFrom (in);
    return file;
}

// Shaped like MuScriptor's output: a conductor track, then one named track per instrument.
juce::MemoryBlock engineStyleMidi()
{
    juce::MidiMessageSequence conductor, bass, drums, silent;
    conductor.addEvent (juce::MidiMessage::tempoMetaEvent (500000));
    conductor.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4));
    conductor.addEvent (juce::MidiMessage::textMetaEvent (6, "muscriptor:bar_offset=0.2500"));

    bass.addEvent (juce::MidiMessage::textMetaEvent (3, "electric bass"));
    drums.addEvent (juce::MidiMessage::textMetaEvent (3, "drums"));
    silent.addEvent (juce::MidiMessage::textMetaEvent (3, "acoustic piano"));

    for (int i = 0; i < 2; ++i)
    {
        bass.addEvent (juce::MidiMessage::noteOn (2, 40 + i, (juce::uint8) 100), i * 480.0);
        bass.addEvent (juce::MidiMessage::noteOff (2, 40 + i), i * 480.0 + 240.0);
    }

    for (int i = 0; i < 3; ++i)
    {
        drums.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), i * 240.0);
        drums.addEvent (juce::MidiMessage::noteOff (10, 36), i * 240.0 + 30.0);
    }

    juce::MidiFile file;
    file.setTicksPerQuarterNote (480);

    for (const auto* track : { &conductor, &bass, &drums, &silent })
        file.addTrack (*track);

    juce::MemoryOutputStream out;
    file.writeTo (out, 1);
    return out.getMemoryBlock();
}

struct SplitPartsTest final : juce::UnitTest
{
    SplitPartsTest() : juce::UnitTest ("splitParts", "Audio2MIDI") {}

    void runTest() override
    {
        beginTest ("one file per instrument, all parts first, empty tracks dropped");
        const auto source = engineStyleMidi();
        const auto parts = a2m::splitParts (source);

        expectEquals ((int) parts.size(), 3);
        expectEquals (parts[0].name, juce::String ("All parts"));
        expectEquals (parts[0].notes, 5);
        expect (parts[0].midi == source);
        expectEquals (parts[1].name, juce::String ("Electric bass"));
        expectEquals (parts[1].notes, 2);
        expectEquals (parts[2].name, juce::String ("Drums"));
        expectEquals (parts[2].notes, 3);

        beginTest ("each part keeps the conductor track and its timing");
        const auto bass = readMidi (parts[1].midi);
        expectEquals (bass.getNumTracks(), 2);
        expectEquals ((int) bass.getTimeFormat(), 480);
        juce::MidiMessageSequence tempos;
        bass.findAllTempoEvents (tempos);
        expectEquals (tempos.getNumEvents(), 1);
        expectEquals (countNotes (*bass.getTrack (1)), 2);
        juce::Array<double> onsets;

        for (const auto* event : *bass.getTrack (1))
            if (event->message.isNoteOn())
                onsets.add (event->message.getTimeStamp());

        expect (onsets == juce::Array<double> { 0.0, 480.0 });

        beginTest ("the piano roll's notes carry the stream's instrument names and times in seconds");
        auto all = readMidi (source);
        all.convertTimestampTicksToSeconds();
        const auto notes = a2m::midiNotes (all);
        expectEquals ((int) notes.size(), 5);
        expectEquals (notes[1].instrument, juce::String ("electric_bass"));
        expectEquals (notes[1].pitch, 41);
        expectWithinAbsoluteError (notes[1].start, 0.5, 1.0e-9);
        expectWithinAbsoluteError (notes[1].end, 0.75, 1.0e-9);
        expectEquals (notes[1].channel, 2);
        expectEquals (notes[4].instrument, juce::String ("drums"));
        expectEquals (notes[4].channel, 10);

        beginTest ("the bar offset is read from the engine's marker");
        expectEquals (a2m::barOffset (all), 0.25);
        expectEquals (a2m::barOffset (juce::MidiFile()), 0.0);

        beginTest ("unreadable or note-free input gives no parts");
        expect (a2m::splitParts (juce::MemoryBlock ("nope", 4)).empty());

        juce::MidiFile tempoOnly;
        tempoOnly.setTicksPerQuarterNote (480);
        juce::MidiMessageSequence conductor, empty;
        conductor.addEvent (juce::MidiMessage::tempoMetaEvent (500000));
        tempoOnly.addTrack (conductor);
        tempoOnly.addTrack (empty);
        juce::MemoryOutputStream out;
        tempoOnly.writeTo (out, 1);
        expect (a2m::splitParts (out.getMemoryBlock()).empty());
    }
};

struct StreamTest final : juce::UnitTest
{
    StreamTest() : juce::UnitTest ("handleStreamLine", "Audio2MIDI") {}

    void runTest() override
    {
        beginTest ("progress, notes and the final MIDI are picked up");
        a2m::StreamState state;
        a2m::handleStreamLine (R"(data: {"type": "progress", "completed": 1, "total": 3})", state);
        a2m::handleStreamLine (R"(data: {"type": "start", "pitch": 54, "start_time": 0.15, "index": 0, "instrument": "drums"})", state);
        a2m::handleStreamLine (R"(data: {"type": "end", "end_time": 0.16, "start_event_index": 0})", state);
        a2m::handleStreamLine (R"(data: {"type": "start", "pitch": 30, "start_time": 0.2, "index": 1, "instrument": "electric_bass"})", state);
        expectEquals (state.completedChunks, 1);
        expectEquals (state.totalChunks, 3);
        expectEquals ((int) state.notes.size(), 2);
        expectEquals (state.notes[0].instrument, juce::String ("drums"));
        expectEquals (state.notes[0].end, 0.16);
        expectEquals (state.notes[1].pitch, 30);
        expect (state.notes[1].end < 0.0);
        expectEquals (state.notes[0].channel, 10);
        expectEquals (state.notes[1].channel, 1);
        expect (! state.midi.has_value());

        const auto midi = engineStyleMidi();
        a2m::handleStreamLine ("data: {\"type\": \"transcription_complete\", \"data\": \"" + juce::Base64::toBase64 (midi.getData(), midi.getSize())
                               + "\", \"beat_grid\": {\"bpm\": 120.0, \"beats\": [0.5, 1.0]}}", state);
        expect (state.midi.has_value() && *state.midi == midi);
        expectEquals (static_cast<double> (state.beatGrid["bpm"]), 120.0);

        beginTest ("the align request carries the closed notes and the grid as streamed");
        const auto request = juce::JSON::parse (a2m::alignRequest (state.notes, state.beatGrid));
        const auto* notes = request["notes"].getArray();
        expect (notes != nullptr && notes->size() == 1);
        expectEquals ((*notes)[0]["instrument"].toString(), juce::String ("drums"));
        expectEquals (static_cast<double> ((*notes)[0]["start"]), 0.15);
        expectEquals (static_cast<double> ((*notes)[0]["end"]), 0.16);
        expectEquals (request["beat_grid"]["beats"].size(), 2);
        expect (static_cast<bool> (request["options"]["quantize"]));

        beginTest ("blank lines, comments and junk are ignored");
        a2m::StreamState untouched;

        for (const auto* line : { "", ": keep-alive", "event: ping", "data: not json", "data: {\"type\": \"unknown\"}" })
            a2m::handleStreamLine (line, untouched);

        expect (untouched.notes.empty());
        expect (untouched.beatGrid.isVoid());
        expectEquals (untouched.totalChunks, 0);
        expect (! untouched.midi.has_value());
    }
};

//==============================================================================
constexpr double testRate = 44100.0;

// A plucked tone: six partials falling off as 1/h, a 5 ms attack and an exponential decay.
void addTone (juce::AudioBuffer<float>& audio, int pitch, double start, double length, float amplitude)
{
    const auto f0 = 440.0 * std::pow (2.0, (pitch - 69) / 12.0);
    const auto first = (int) (start * testRate), samples = (int) (length * testRate);

    for (int i = 0; i < samples && first + i < audio.getNumSamples(); ++i)
    {
        const auto t = i / testRate;
        auto value = 0.0;

        for (int h = 1; h <= 6; ++h)
            value += std::sin (juce::MathConstants<double>::twoPi * h * f0 * t) / h;

        const auto envelope = juce::jmin (1.0, t / 0.005) * std::exp (-t / 0.4) * juce::jmin (1.0, (length - t) / 0.01);

        for (int channel = 0; channel < audio.getNumChannels(); ++channel)
            audio.addSample (channel, first + i, (float) (amplitude * envelope * value));
    }
}

std::unique_ptr<juce::AudioFormatReader> wavReader (const juce::AudioBuffer<float>& audio)
{
    juce::MemoryBlock wav;
    std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::MemoryOutputStream> (wav, false);
    auto writer = juce::WavAudioFormat().createWriterFor (out, juce::AudioFormatWriterOptions{}
                                                                   .withSampleRate (testRate)
                                                                   .withNumChannels (audio.getNumChannels())
                                                                   .withBitsPerSample (24));
    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    writer.reset();
    return std::unique_ptr<juce::AudioFormatReader> (juce::WavAudioFormat().createReaderFor (new juce::MemoryInputStream (wav, true), true));
}

std::vector<int> velocities (const std::vector<a2m::Note>& notes)
{
    std::vector<int> result;

    for (const auto& note : notes)
        result.push_back (note.velocity);

    return result;
}

std::vector<int> estimate (const juce::AudioBuffer<float>& audio, std::vector<a2m::Note>& notes)
{
    const auto reader = wavReader (audio);
    return reader != nullptr && a2m::estimateVelocities (*reader, notes) ? velocities (notes) : std::vector<int>();
}

std::vector<a2m::VelocitySource> sourcesOf (const juce::AudioBuffer<float>& audio, std::vector<a2m::Note> notes)
{
    const auto reader = wavReader (audio);
    std::vector<a2m::VelocitySource> sources;
    return reader != nullptr && a2m::estimateVelocities (*reader, notes, &sources) ? sources : std::vector<a2m::VelocitySource>();
}

struct VelocityEstimateTest final : juce::UnitTest
{
    VelocityEstimateTest() : juce::UnitTest ("estimateVelocities", "Audio2MIDI") {}

    void runTest() override
    {
        beginTest ("soft, medium and loud notes of one pitch get velocities as far apart as they sound");
        juce::AudioBuffer<float> audio (2, (int) (8 * testRate));
        audio.clear();
        std::vector<a2m::Note> notes;
        const float levels[] = { 0.1f, 0.2f, 0.4f, 0.1f, 0.2f, 0.4f }; // 6 dB apart

        for (int i = 0; i < 6; ++i)
        {
            addTone (audio, 69, 0.5 + i, 0.6, levels[i]);
            notes.push_back ({ "acoustic_piano", 69, 0.5 + i, 1.1 + i, 1 });
        }

        const auto measured = estimate (audio, notes);
        expectEquals ((int) measured.size(), 6);
        // The median note gets 80; 6 dB is a factor 10^(6/40) in velocity.
        for (int i = 0; i < 6; ++i)
            expectWithinAbsoluteError (measured[(size_t) i], std::vector<int> { 57, 80, 113, 57, 80, 113 }[(size_t) i], 2);

        // The median notes come out 80 like a fallback, but were measured.
        expect (sourcesOf (audio, notes) == std::vector<a2m::VelocitySource> (6, a2m::VelocitySource::measured));

        beginTest ("the recording's gain doesn't change the estimate");
        auto quieter = audio;
        quieter.applyGain (0.5f);
        auto again = notes;
        expect (estimate (quieter, again) == measured);

        beginTest ("onsets detected up to 30 ms early or 40 ms late give the same velocities");
        for (const auto shift : { -0.03, 0.04 })
        {
            auto shifted = notes;

            for (auto& note : shifted)
            {
                note.start += shift;
                note.end += shift;
            }

            expect (estimate (audio, shifted) == measured);
        }

        beginTest ("a soft note under a louder one of its pitch still ringing never ranks above the median");
        juce::AudioBuffer<float> repeated (1, (int) (6 * testRate));
        repeated.clear();
        std::vector<a2m::Note> repeats;
        // Loud notes 6 dB apart, each followed 0.26 s later by a soft one while it still rings for 40 ms.
        // Not phase-locked: 0.26 s is no whole number of periods of this pitch.
        for (int i = 0; i < 16; ++i)
        {
            const auto start = 0.5 + i * 0.26;
            addTone (repeated, 64, start, 0.3, i % 2 == 1 ? 0.05f : (i % 4 == 0 ? 0.2f : 0.4f));
            repeats.push_back ({ "electric_piano", 64, start, start + 0.26, 1 });
        }

        const auto alternating = estimate (repeated, repeats);

        expectEquals ((int) alternating.size(), 16);

        for (size_t i = 0; i < alternating.size(); ++i)
        {
            if (i % 2 == 0)
                expectWithinAbsoluteError (alternating[i], i % 4 == 0 ? 57 : 80, 3);
            else // 18 dB under the median would be 28; the ringing note adds to it, but never past the median
                expect (alternating[i] >= 25 && alternating[i] < 80, juce::String (alternating[i]));
        }

        const auto ringing = sourcesOf (repeated, repeats);
        expectEquals ((int) ringing.size(), 16);

        for (size_t i = 0; i < ringing.size(); ++i)
            expect (ringing[i] == (i % 2 == 1 ? a2m::VelocitySource::capped : a2m::VelocitySource::measured));

        beginTest ("a note under a louder one of its pitch still ringing isn't pushed past the median by it");
        juce::AudioBuffer<float> pushed (1, (int) (10 * testRate));
        pushed.clear();
        std::vector<a2m::Note> pushes;
        // Eight medium notes on their own set the median; then loud notes, each followed 0.26 s later by a
        // medium one while it still rings, which adds to its level.
        for (int i = 0; i < 16; ++i)
        {
            const auto start = i < 8 ? 0.5 + i * 0.6 : 5.5 + (i - 8) * 0.26;
            addTone (pushed, 64, start, i < 8 ? 0.5 : 0.3, i >= 8 && i % 2 == 0 ? 0.4f : 0.2f);
            pushes.push_back ({ "acoustic_piano", 64, start, start + 0.26, 1 });
        }

        const auto underRinging = estimate (pushed, pushes);
        expectEquals ((int) underRinging.size(), 16);

        for (size_t i = 0; i < underRinging.size(); ++i)
        {
            if (i < 8)
                expectWithinAbsoluteError (underRinging[i], 80, 3);
            else if (i % 2 == 0)
                expectWithinAbsoluteError (underRinging[i], 113, 3);
            else
                expect (underRinging[i] >= 77 && underRinging[i] <= 80, juce::String (underRinging[i]));
        }

        beginTest ("a note struck again while its pitch still sounds isn't made softer by the phase it meets");
        // Eight notes set the median; then pairs where the second attack lands inside the first's sustain,
        // stepped over one period of the pitch so it meets the ringing at every phase.
        const auto restrikes = [&] (float first, float second)
        {
            juce::AudioBuffer<float> overlapping (1, (int) (24 * testRate));
            overlapping.clear();
            std::vector<a2m::Note> strikes;

            for (int i = 0; i < 8; ++i)
            {
                addTone (overlapping, 64, 0.5 + i * 0.6, 0.5, 0.2f);
                strikes.push_back ({ "acoustic_piano", 64, 0.5 + i * 0.6, 1.0 + i * 0.6, 1 });
            }

            for (int k = 0; k < 8; ++k)
            {
                const auto start = 6.0 + k * 2.0, restrike = start + 0.25 + k * 0.0004; // 3.2 ms: a period of E4
                addTone (overlapping, 64, start, 1.2, first);
                addTone (overlapping, 64, restrike, 0.6, second);
                strikes.push_back ({ "acoustic_piano", 64, start, restrike, 1 });
                strikes.push_back ({ "acoustic_piano", 64, restrike, restrike + 0.6, 1 });
            }

            const auto all = estimate (overlapping, strikes);
            std::vector<int> result;

            for (size_t i = 9; i < all.size(); i += 2)
                result.push_back (all[i]);

            return result;
        };

        // As loud as the median: 80 when capped, a little more when the phases add up.
        for (const auto velocity : restrikes (0.2f, 0.2f))
            expect (velocity >= 77 && velocity <= 95, juce::String (velocity));

        // 12 dB under loud notes that are now the median (40): the ringing only adds to it.
        for (const auto velocity : restrikes (0.4f, 0.1f))
            expect (velocity >= 40 && velocity <= 80, juce::String (velocity));

        beginTest ("a soft note right after a louder one of its pitch was released is measured below the median");
        juce::AudioBuffer<float> released (1, (int) (6 * testRate));
        released.clear();
        std::vector<a2m::Note> releases;
        // Loud, soft, medium, soft, ...: each tone stops 20 ms before the next starts, as a played legato line
        // does, so what rang before every onset is the louder neighbour.
        for (int i = 0; i < 16; ++i)
        {
            const auto start = 0.5 + i * 0.25;
            addTone (released, 64, start, 0.23, i % 2 == 1 ? 0.05f : (i % 4 == 0 ? 0.4f : 0.2f));
            releases.push_back ({ "acoustic_piano", 64, start, start + 0.23, 1 });
        }

        const auto legato = estimate (released, releases);
        expectEquals ((int) legato.size(), 16);
        // The loud notes are the median: medium is 6 dB under it, soft 18 dB.
        for (size_t i = 0; i < legato.size(); ++i)
            expectWithinAbsoluteError (legato[i], i % 2 == 1 ? 28 : (i % 4 == 0 ? 80 : 57), 3);

        beginTest ("an instrument playing along leaks no dynamics into another's estimate");
        juce::AudioBuffer<float> duet (1, (int) (8 * testRate));
        duet.clear();
        std::vector<a2m::Note> both;

        for (int i = 0; i < 6; ++i)
        {
            addTone (duet, 60, 0.5 + i, 0.6, 0.2f);                       // steady
            addTone (duet, 66, 0.5 + i, 0.6, i % 2 == 0 ? 0.6f : 0.05f); // loud, soft, ...
            both.push_back ({ "acoustic_piano", 60, 0.5 + i, 1.1 + i, 1 });
            both.push_back ({ "violin", 66, 0.5 + i, 1.1 + i, 2 });
        }

        const auto mixed = estimate (duet, both);

        for (size_t i = 0; i < mixed.size(); i += 2)
            expectWithinAbsoluteError (mixed[i], 80, 3);

        for (size_t i = 1; i + 2 < mixed.size(); i += 4)
            expectGreaterThan (mixed[i], mixed[i + 2] + 40);

        beginTest ("a soft note an octave above a loud one gets its instrument's median, not the loud note's level");
        juce::AudioBuffer<float> octave (1, (int) (8 * testRate));
        octave.clear();
        std::vector<a2m::Note> chord;

        for (int i = 0; i < 6; ++i)
        {
            addTone (octave, 48, 0.5 + i, 0.6, 0.1f + 0.05f * (float) i);
            chord.push_back ({ "acoustic_piano", 48, 0.5 + i, 1.1 + i, 1 });
        }

        addTone (octave, 60, 2.5, 0.6, 0.02f);
        chord.push_back ({ "acoustic_piano", 60, 2.5, 3.1, 1 });
        expectEquals (estimate (octave, chord).back(), 80);
        auto expected = std::vector<a2m::VelocitySource> (6, a2m::VelocitySource::measured);
        expected.push_back (a2m::VelocitySource::fallback);
        expect (sourcesOf (octave, chord) == expected);

        beginTest ("silence, drums, open notes and tiny tracks keep the engine's velocity");
        juce::AudioBuffer<float> silence (1, (int) (8 * testRate));
        silence.clear();
        auto quiet = notes;
        expect (estimate (silence, quiet) == std::vector<int> (6, 0));
        expect (sourcesOf (silence, notes) == std::vector<a2m::VelocitySource> (6, a2m::VelocitySource::sparse));
        expect (a2m::withVelocities (engineStyleMidi(), quiet, 0.0).isEmpty());

        std::vector<a2m::Note> sparse { { "violin", 69, 0.5, 1.1, 1 }, { "violin", 69, 2.5, 3.1, 1 },
                                        { "drums", 36, 1.5, 1.51, 10 }, { "acoustic_piano", 69, 4.5, -1.0, 1 } };
        expect (estimate (audio, sparse) == std::vector<int> (4, 0));
        expect (sourcesOf (audio, sparse) == std::vector<a2m::VelocitySource> { a2m::VelocitySource::sparse, a2m::VelocitySource::sparse,
                                                                                a2m::VelocitySource::none, a2m::VelocitySource::none });

        beginTest ("audio that can't be read gives no estimate");
        const auto junk = juce::File::createTempFile (".wav");
        junk.replaceWithText ("not audio");
        auto unread = notes;
        expect (! a2m::estimateVelocities (junk, unread));
        junk.deleteFile();
    }
};

// An engine-style file with a tempo change, the bar offset marker and repeated pitches:
// `pianoTicks` are the piano's onsets on pitch 60, each 30 ticks long.
juce::MemoryBlock tempoChangeMidi (const std::vector<int>& pianoTicks)
{
    juce::MidiMessageSequence conductor, piano, drums;
    conductor.addEvent (juce::MidiMessage::timeSignatureMetaEvent (4, 4));
    conductor.addEvent (juce::MidiMessage::textMetaEvent (6, "muscriptor:bar_offset=0.5000"));
    conductor.addEvent (juce::MidiMessage::tempoMetaEvent (500000));
    conductor.addEvent (juce::MidiMessage::tempoMetaEvent (1000000), 1920.0); // 120 bpm, then 60 from bar 2

    for (auto* track : { &piano, &drums })
    {
        track->addEvent (juce::MidiMessage::textMetaEvent (3, track == &piano ? "acoustic piano" : "drums"));
        track->addEvent (juce::MidiMessage::programChange (track == &piano ? 1 : 10, 0));
        track->addEvent (juce::MidiMessage::tempoMetaEvent (500000)); // the engine repeats the tempo in every track
        track->addEvent (juce::MidiMessage::tempoMetaEvent (1000000), 1920.0);
    }

    for (const auto tick : pianoTicks)
    {
        piano.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), tick);
        piano.addEvent (juce::MidiMessage::noteOff (1, 60), tick + 30.0);
    }

    piano.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 480.0);
    piano.addEvent (juce::MidiMessage::noteOff (1, 64), 960.0);
    drums.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0.0);
    drums.addEvent (juce::MidiMessage::noteOff (10, 36, (juce::uint8) 0), 15.0);

    juce::MidiFile file;
    file.setTicksPerQuarterNote (480);

    for (auto* track : { &conductor, &piano, &drums })
    {
        track->updateMatchedPairs();
        file.addTrack (*track);
    }

    juce::MemoryOutputStream out;
    file.writeTo (out, 1);
    return out.getMemoryBlock();
}

// Seconds on the audio's clock of a tick in tempoChangeMidi: 0.5 s bar offset taken out, `delay` put back.
double audioSeconds (int tick, double delay)
{
    const auto seconds = tick <= 1920 ? tick / 960.0 : 2.0 + (tick - 1920) / 480.0;
    return seconds - 0.5 + delay;
}

struct WithVelocitiesTest final : juce::UnitTest
{
    WithVelocitiesTest() : juce::UnitTest ("withVelocities", "Audio2MIDI") {}

    static std::vector<int> fileVelocities (const juce::MemoryBlock& midi, int track)
    {
        std::vector<int> result;
        const auto file = readMidi (midi); // outlives the loop, unlike a temporary in its range

        for (const auto* event : *file.getTrack (track))
            if (event->message.isNoteOn())
                result.push_back (event->message.getVelocity());

        return result;
    }

    // The events of `midi` with every note-on at velocity 100, as bytes: equal for files that only differ in velocity.
    static juce::MemoryBlock withoutVelocities (const juce::MemoryBlock& midi)
    {
        auto file = readMidi (midi);
        juce::MidiFile flat;
        flat.setTicksPerQuarterNote (file.getTimeFormat());

        for (int t = 0; t < file.getNumTracks(); ++t)
        {
            juce::MidiMessageSequence track (*file.getTrack (t));

            for (auto* event : track)
                if (event->message.isNoteOn())
                    event->message.setVelocity (100.0f / 127.0f);

            flat.addTrack (track);
        }

        juce::MemoryOutputStream out;
        flat.writeTo (out, 1);
        return out.getMemoryBlock();
    }

    void runTest() override
    {
        constexpr auto delay = 0.03;
        const std::vector<int> ticks { 0, 480, 960, 1000, 1920, 2400, 2880 }; // the last two after the tempo change
        const std::vector<int> estimated { 30, 50, 70, 90, 110, 127, 64 };
        std::vector<a2m::Note> notes;

        for (size_t i = 0; i < ticks.size(); ++i)
            notes.push_back ({ "acoustic_piano", 60, audioSeconds (ticks[i], delay), audioSeconds (ticks[i] + 30, delay), 1, estimated[i] });

        notes.push_back ({ "acoustic_piano", 64, audioSeconds (480, delay), audioSeconds (960, delay), 1, 99 });
        notes.push_back ({ "drums", 36, audioSeconds (0, delay), audioSeconds (15, delay), 10, 0 });

        beginTest ("each note-on gets its streamed note's velocity, through a tempo change and the bar offset");
        const auto original = tempoChangeMidi (ticks);
        const auto patched = a2m::withVelocities (original, notes, delay);
        expect (fileVelocities (patched, 1) == std::vector<int> { 30, 50, 99, 70, 90, 110, 127, 64 });
        expect (fileVelocities (patched, 2) == std::vector<int> { 100 }); // drums keep the engine's

        beginTest ("no other byte changes: timing, pitches, channels, tempo, marker and note-offs stay");
        expectEquals ((int) patched.getSize(), (int) original.getSize());
        int changed = 0;

        for (size_t i = 0; i < original.getSize(); ++i)
            changed += original[i] != patched[i] ? 1 : 0;

        expectEquals (changed, 8);
        expect (withoutVelocities (patched) == withoutVelocities (original));

        auto fixed = notes;

        for (auto& note : fixed)
            note.velocity = note.velocity > 0 ? 100 : 0;

        expect (a2m::withVelocities (patched, fixed, delay) == original); // setting 100 back restores every byte

        beginTest ("parts split from it and the preview's notes carry the same velocities");
        const auto parts = a2m::splitParts (patched);
        expectEquals ((int) parts.size(), 3);
        expect (fileVelocities (parts[1].midi, 1) == fileVelocities (patched, 1));
        auto all = readMidi (patched);
        all.convertTimestampTicksToSeconds();
        expectEquals (a2m::midiNotes (all)[2].velocity, 99);

        beginTest ("an aligned file where the engine dropped one of two notes on one onset pairs the rest by time");
        // Aligned: the notes at 960 and 1000 snapped onto 960, where the engine keeps only the last.
        const auto aligned = a2m::withVelocities (tempoChangeMidi ({ 0, 480, 960, 1920, 2400, 2880 }), notes, delay);
        expect (fileVelocities (aligned, 1) == std::vector<int> { 30, 50, 99, 90, 110, 127, 64 });

        beginTest ("a file with more notes than were streamed, or one that doesn't parse, is left alone");
        const auto crowded = a2m::withVelocities (tempoChangeMidi ({ 0, 240, 480, 720, 960, 1200, 1440, 1920 }), notes, delay);
        expect (fileVelocities (crowded, 1) == std::vector<int> { 100, 100, 100, 99, 100, 100, 100, 100, 100 });
        expect (a2m::withVelocities (juce::MemoryBlock ("MThd", 4), notes, delay).isEmpty());
        auto truncated = original;
        truncated.setSize (original.getSize() - 5);
        expect (a2m::withVelocities (truncated, notes, delay).isEmpty());

        beginTest ("a finished result writes the estimated version next to the fixed one");
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Audio2MidiTests-" + juce::Uuid().toString());
        a2m::Status result;
        result.midi = original;
        result.estimatedMidi = patched;
        const auto done = a2m::finishedStatus (result, dir, "Song");
        expectEquals ((int) done.estimatedParts.size(), 3);
        expect (done.estimatedAlignedParts.empty());
        juce::MemoryBlock written;
        done.estimatedParts[1].file.loadFileAsData (written);
        expect (fileVelocities (written, 1) == fileVelocities (patched, 1));
        juce::MemoryBlock fixedPart;
        done.parts[1].file.loadFileAsData (fixedPart);
        expect (fileVelocities (fixedPart, 1) == std::vector<int> (8, 100));
        dir.deleteRecursively();
    }
};

SplitPartsTest splitPartsTest;
StreamTest streamTest;
VelocityEstimateTest velocityEstimateTest;
WithVelocitiesTest withVelocitiesTest;

int runEndToEnd (const juce::File& audio, const juce::StringArray& instruments, const juce::String& model, bool dettato)
{
    juce::SharedResourcePointer<a2m::Engine> engine;
    const auto outputDir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("Audio2MidiE2E-" + juce::Uuid().toString());

    juce::CriticalSection lock;
    juce::WaitableEvent finished;
    a2m::Status last;
    std::shared_ptr<const std::vector<a2m::Note>> live; // what the piano roll drew last while the notes streamed in
    const auto started = juce::Time::getMillisecondCounterHiRes();

    {
        a2m::TranscriptionJob job (*engine, audio, instruments, model, "e2e", outputDir, [&] (const a2m::Status& status)
        {
            const juce::ScopedLock sl (lock);

            if (status.stage != last.stage || status.message != last.message)
                std::cout << juce::String ((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) << "s  "
                          << status.message << std::endl;

            last = status;

            if (status.liveNotes != nullptr)
                live = status.liveNotes;

            if (status.stage == a2m::Status::Stage::done || status.stage == a2m::Status::Stage::failed)
                finished.signal();
        });

        job.useDettato = dettato;
        job.startThread();
        finished.wait (30 * 60 * 1000);
    }

    if (last.stage != a2m::Status::Stage::done || last.parts.empty())
    {
        std::cerr << "FAILED: " << last.message << std::endl;
        return 1;
    }

    auto ok = true;

    for (const auto& part : last.parts)
    {
        const auto file = readMidi ([&] { juce::MemoryBlock data; part.file.loadFileAsData (data); return data; }());
        int notes = 0;

        for (int i = 1; i < file.getNumTracks(); ++i)
            notes += countNotes (*file.getTrack (i));

        ok = ok && notes == part.notes && notes > 0;
        std::cout << "  " << part.name << ": " << part.notes << " notes -> " << part.file.getFullPathName()
                  << (notes == part.notes ? "" : "  (MISMATCH: file has " + juce::String (notes) + ")") << std::endl;
    }

    if (dettato)
    {
        auto file = readMidi (last.midi);
        file.convertTimestampTicksToSeconds();
        auto notes = a2m::midiNotes (file);
        a2m::estimateVelocities (audio, notes);
        ok = ok && last.fromDettato && last.alignedMidi.isEmpty() && a2m::completeResult (last)
             && last.estimatedMidi == a2m::withVelocities (last.midi, notes, 0)
             && a2m::setGrid (last, a2m::Grid { 126, 0.36 }) && ! last.alignedMidi.isEmpty();
        std::cout << (ok ? "PASS" : "FAIL") << std::endl;
        return ok ? 0 : 1;
    }

    // The roll must not jump or recolour when the result replaces the streamed notes: same notes,
    // same channel per instrument and, with the file's bar offset removed, onsets apart by no more
    // than the onset delay the file has taken out.
    auto result = readMidi (last.midi);
    const auto offset = a2m::barOffset (result);
    result.convertTimestampTicksToSeconds();
    auto final = a2m::midiNotes (result);
    auto streamed = live != nullptr ? *live : std::vector<a2m::Note>();
    const auto byOnset = [] (const a2m::Note& a, const a2m::Note& b) { return a.start < b.start; };
    std::sort (final.begin(), final.end(), byOnset);
    std::sort (streamed.begin(), streamed.end(), byOnset);
    auto shift = 0.0;

    for (size_t i = 0; i < juce::jmin (final.size(), streamed.size()); ++i)
        shift = juce::jmax (shift, std::abs (final[i].start - offset - streamed[i].start));

    const auto channelOf = [] (const std::vector<a2m::Note>& notes, const juce::String& instrument)
    {
        const auto found = std::find_if (notes.begin(), notes.end(), [&] (const a2m::Note& note) { return note.instrument == instrument; });
        return found != notes.end() ? found->channel : 0;
    };
    const auto sameChannels = std::all_of (final.begin(), final.end(), [&] (const a2m::Note& note) { return channelOf (streamed, note.instrument) == note.channel; });
    ok = ok && streamed.size() == final.size() && shift < 0.1 && sameChannels;
    std::cout << "  live: " << streamed.size() << " notes streamed, " << final.size() << " in the result, " << juce::String (offset, 3)
              << " s later than the audio, onsets within " << juce::roundToInt (shift * 1000.0) << " ms" << (sameChannels ? "" : "  (CHANNELS DIFFER)") << std::endl;

    // Aligned onsets must sit on a beat subdivision: a sixteenth or a triplet eighth of the quarter note.
    if (last.alignedParts.empty())
        std::cout << "  aligned: none (" << last.alignError << ")" << std::endl;

    for (const auto& part : last.alignedParts)
    {
        const auto file = readMidi ([&] { juce::MemoryBlock data; part.file.loadFileAsData (data); return data; }());
        const auto step = file.getTimeFormat() / 12.0;
        int onsets = 0, onGrid = 0;

        for (int i = 1; i < file.getNumTracks(); ++i)
            for (const auto* event : *file.getTrack (i))
                if (event->message.isNoteOn())
                {
                    ++onsets;
                    const auto ticks = event->message.getTimeStamp() / step;
                    onGrid += std::abs (ticks - std::round (ticks)) < 0.01 ? 1 : 0;
                }

        ok = ok && onsets == part.notes && onGrid == onsets;
        std::cout << "  aligned " << part.name << ": " << onGrid << "/" << onsets << " onsets on the grid" << std::endl;
    }

    // Estimated velocities. The last live snapshot is sent after the stream closed, so it holds the notes the
    // job estimated: estimating them again tells each note's class before rounding (a measured note can come
    // out 80 like a fallback) and what every file must carry.
    if (last.estimatedMidi.isEmpty())
        std::cout << "  velocity: no estimate" << std::endl;
    else
    {
        auto expected = streamed;
        std::vector<a2m::VelocitySource> sources;
        // Called before `ok &&`, which would skip it once another check has failed.
        const auto reran = a2m::estimateVelocities (audio, expected, &sources);
        ok = ok && reran;

        if (! reran)
            std::cout << "  velocity: estimating again failed" << std::endl;
        std::map<juce::String, std::array<int, 5>> classes; // per instrument, indexed by VelocitySource

        for (size_t i = 0; i < sources.size(); ++i)
            if (sources[i] != a2m::VelocitySource::none)
                ++classes[expected[i].instrument][(size_t) sources[i]];

        std::array<int, 5> total {};

        for (const auto& [instrument, counts] : classes)
            for (size_t c = 0; c < counts.size(); ++c)
                total[c] += counts[c];

        using Source = a2m::VelocitySource;
        const auto count = [] (const std::array<int, 5>& counts, Source source) { return counts[(size_t) source]; };
        std::cout << "  velocity: " << count (total, Source::measured) + count (total, Source::capped) + count (total, Source::fallback) + count (total, Source::sparse)
                  << " pitched notes, " << count (total, Source::measured) << " measured, " << count (total, Source::capped) << " capped under a ringing note, "
                  << count (total, Source::fallback) << " fallback 80, " << count (total, Source::sparse) << " in instruments with too few measured notes (kept 100)" << std::endl;

        for (const auto& [instrument, counts] : classes)
        {
            const auto notes = count (counts, Source::measured) + count (counts, Source::capped) + count (counts, Source::fallback) + count (counts, Source::sparse);
            std::cout << "    " << instrument << ": " << notes << " notes, ";

            if (count (counts, Source::sparse) > 0)
                std::cout << "not estimated (fewer than 4 measured notes)" << std::endl;
            else
                std::cout << count (counts, Source::measured) << " measured, " << count (counts, Source::capped) << " capped, " << count (counts, Source::fallback) << " fallback"
                          << ((count (counts, Source::measured) + count (counts, Source::capped)) * 10 < notes ? "  (LOW COVERAGE)" : "") << std::endl;
        }

        // Per instrument and pitch, in onset order on the audio's clock: (onset, velocity).
        using Groups = std::map<std::pair<juce::String, int>, std::vector<std::pair<double, int>>>;
        const auto sortedByOnset = [] (Groups groups)
        {
            for (auto& [key, group] : groups)
                std::stable_sort (group.begin(), group.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });

            return groups;
        };
        const auto groupsOf = [&] (const juce::MemoryBlock& midi)
        {
            Groups groups;
            auto file = readMidi (midi);
            const auto barOffset = a2m::barOffset (file);
            file.convertTimestampTicksToSeconds();

            for (const auto& note : a2m::midiNotes (file))
                groups[{ note.instrument, note.pitch }].push_back ({ note.start - barOffset, note.velocity });

            return sortedByOnset (groups);
        };

        Groups reference; // the engine writes closed notes only, and 100 where there is no estimate

        for (const auto& note : expected)
            if (note.end >= note.start)
                reference[{ note.instrument, note.pitch }].push_back ({ note.start, note.velocity > 0 ? note.velocity : 100 });

        // A group the engine dropped notes from must keep the others' velocities in order, each within
        // `tolerance` seconds of its own; any other group must match note for note.
        const auto compare = [&] (const Groups& from, const Groups& file, const juce::String& name, double tolerance)
        {
            int complete = 0, wrong = 0, dropped = 0, droppedNotes = 0, unpaired = 0;
            juce::String example;

            for (const auto& [key, kept] : file)
            {
                const auto found = from.find (key);
                const auto all = found != from.end() ? found->second : std::vector<std::pair<double, int>>();

                if (kept.size() > all.size())
                {
                    ++unpaired;
                    continue;
                }

                auto inOrder = true;

                for (size_t k = 0, next = 0; k < kept.size() && inOrder; ++k)
                {
                    while (next < all.size() && (all[next].second != kept[k].second || std::abs (all[next].first - kept[k].first) > tolerance))
                        ++next;

                    inOrder = next++ < all.size();
                }

                if (kept.size() == all.size())
                {
                    const auto same = std::equal (kept.begin(), kept.end(), all.begin(), [] (const auto& a, const auto& b) { return a.second == b.second; });
                    complete += same ? 1 : 0;
                    wrong += same ? 0 : 1;
                    continue;
                }

                ++dropped;
                droppedNotes += (int) (all.size() - kept.size());
                wrong += inOrder ? 0 : 1;

                if (example.isEmpty())
                {
                    const auto list = [] (const std::vector<std::pair<double, int>>& notes)
                    {
                        juce::StringArray items;

                        for (const auto& [onset, velocity] : notes)
                            items.add (juce::String (onset, 3) + "s:" + juce::String (velocity));

                        return items.joinIntoString (" ");
                    };
                    example = "    first group with dropped notes, " + key.first + " " + juce::String (key.second) + (inOrder ? "" : " (OUT OF ORDER)")
                            + "\n      before: " + list (all) + "\n      file:   " + list (kept);
                }
            }

            ok = ok && wrong == 0;
            std::cout << "  velocity " << name << ": " << file.size() << " groups (instrument, pitch), " << complete << " complete and equal, " << dropped << " with "
                      << droppedNotes << " notes dropped by the engine, " << wrong << " wrong, " << unpaired << " with more notes than before (left at 100)" << std::endl;

            if (example.isNotEmpty())
                std::cout << example << std::endl;
        };

        const auto raw = groupsOf (last.estimatedMidi);
        compare (sortedByOnset (reference), raw, "raw vs stream", 0.1);

        if (! last.estimatedAlignedMidi.isEmpty())
            compare (raw, groupsOf (last.estimatedAlignedMidi), "aligned vs raw", 0.25);
    }

    if (! instruments.isEmpty())
        for (size_t i = 1; i < last.parts.size(); ++i)
        {
            const auto name = last.parts[i].name.toLowerCase().replaceCharacter (' ', '_');
            ok = ok && instruments.contains (name);
        }

    std::cout << (ok ? "PASS" : "FAIL") << std::endl;
    return ok ? 0 : 1;
}
} // namespace

int main (int argc, char* argv[])
{
    if (argc >= 3 && (juce::String (argv[1]) == "--e2e" || juce::String (argv[1]) == "--dettato"))
    {
        juce::StringArray instruments;
        juce::String model = a2m::defaultModel;

        for (int i = 3; i < argc; ++i)
            if (juce::String (argv[i]) == "--model" && i + 1 < argc)
                model = argv[++i];
            else
                instruments.add (argv[i]);

        return runEndToEnd (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), instruments, model, juce::String (argv[1]) == "--dettato");
    }

    // Times the estimate on real audio with a dense made-up part: eight notes a second on two instruments.
    // It shows the cost of reading and analysing, not whether the velocities are right.
    if (argc == 3 && juce::String (argv[1]) == "--velocity-bench")
    {
        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2])));

        if (reader == nullptr)
            return 1;

        const auto seconds = (double) reader->lengthInSamples / reader->sampleRate;
        std::vector<a2m::Note> notes;

        for (int i = 0; i * 0.125 < seconds; ++i)
            notes.push_back ({ i % 2 == 0 ? "electric_bass" : "acoustic_piano", (i % 2 == 0 ? 36 : 60) + (i * 7) % 12, i * 0.125, i * 0.125 + 0.2, 1 });

        const auto started = juce::Time::getMillisecondCounterHiRes();
        a2m::estimateVelocities (*reader, notes);
        const auto elapsed = (juce::Time::getMillisecondCounterHiRes() - started) / 1000.0;
        const auto given = std::count_if (notes.begin(), notes.end(), [] (const a2m::Note& note) { return note.velocity > 0; });
        const auto measured = std::count_if (notes.begin(), notes.end(), [] (const a2m::Note& note) { return note.velocity > 0 && note.velocity != 80; });
        std::cout << notes.size() << " notes over " << juce::String (seconds, 1) << " s of audio: " << juce::String (elapsed, 2) << " s, "
                  << given << " with a velocity, " << measured << " of them other than the fallback 80" << std::endl;
        return 0;
    }

    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTests ({ &splitPartsTest, &streamTest, &velocityEstimateTest, &withVelocitiesTest });

    int failures = 0;

    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    return failures == 0 ? 0 : 1;
}
