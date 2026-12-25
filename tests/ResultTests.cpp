#include "PluginProcessor.h"
#include <iostream>

namespace
{
using namespace juce;
using namespace a2m;

void check (bool ok, const char* why)
{
    if (! ok)
        throw std::runtime_error (why);
}

MemoryBlock score (StringArray names, int pitch, int velocity = 100, int meter = 4)
{
    MidiFile file;
    file.setTicksPerQuarterNote (480);
    MidiMessageSequence conductor;
    conductor.addEvent (MidiMessage::tempoMetaEvent (500000));
    conductor.addEvent (MidiMessage::timeSignatureMetaEvent (meter, 4));
    conductor.addEvent (MidiMessage::textMetaEvent (6, "muscriptor:bar_offset=0.25"));
    file.addTrack (conductor);
    int channel = 0;
    for (const auto& name : names)
    {
        ++channel;
        MidiMessageSequence track;
        track.addEvent (MidiMessage::textMetaEvent (3, name));
        track.addEvent (MidiMessage::programChange (channel, 33));
        for (int tick : { 300, 600, 1080 })
        {
            track.addEvent (MidiMessage::noteOn (channel, pitch, (uint8) velocity), tick);
            track.addEvent (MidiMessage::noteOff (channel, pitch), tick + 171);
        }
        file.addTrack (track);
        ++pitch;
    }
    MemoryOutputStream out;
    file.writeTo (out);
    return out.getMemoryBlock();
}

MidiFile parse (const MemoryBlock& data)
{
    MidiFile file;
    MemoryInputStream in (data, false);
    check (file.readFrom (in), "invalid MIDI");
    return file;
}

void parity (Audio2MidiProcessor& p)
{
    for (bool aligned : { false, true })
        for (bool estimate : { false, true })
        {
            p.alignToBeats = aligned;
            p.estimatedVelocity = estimate;
            auto s = p.getStatus();
            const auto& fixed = aligned ? s.alignedMidi : s.midi;
            const auto& estimated = aligned ? s.estimatedAlignedMidi : s.estimatedMidi;
            auto files = splitParts (estimate && ! estimated.isEmpty() ? estimated : fixed);
            check (files.size() == s.parts.size() && files.size() > 1, "part list mismatch");
            for (size_t i = 0; i < files.size(); ++i)
            {
                MemoryBlock data;
                check (s.parts[i].file.loadFileAsData (data) && data == files[i].midi, "drag export mismatch");
                p.setPreviewMidi (s.parts[i].file);
                auto file = parse (data);
                file.convertTimestampTicksToSeconds();
                auto notes = midiNotes (file);
                auto preview = p.getPreviewNotes();
                check (notes.size() == preview->size(), "preview count");
                for (size_t j = 0; j < notes.size(); ++j)
                {
                    const auto& n = notes[j];
                    const auto& v = preview->at (j);
                    check (n.pitch == v.pitch && n.velocity == v.velocity && n.channel == v.channel
                           && std::abs (n.start - barOffset (file) - v.start) < 1e-6
                           && std::abs (n.end - barOffset (file) - v.end) < 1e-6, "preview timing or velocity");
                }
            }
        }
}

void invariants()
{
    const StringArray names { "synth pad", "electric bass", "acoustic bass" };
    Status s, update;
    s.midi = s.alignedMidi = score (names, 40);
    s.estimatedMidi = s.estimatedAlignedMidi = score (names, 40, 65);
    const auto raw = s.midi, estimated = s.estimatedMidi;
    check (! setGrid (s, a2m::Grid { 0, 0 }) && ! setGrid (s, a2m::Grid { 128, -1 }), "invalid grid");
    check (setGrid (s, a2m::Grid { 128, 0.36 }), "EDM grid");
    const auto file = parse (s.estimatedAlignedMidi);
    check (s.midi == raw && s.estimatedMidi == estimated, "performance changed");
    check (std::abs (barOffset (file) + 0.36 - 1.875) < 1e-7, "pickup bar");
    check (std::abs (file.getTrack (0)->getEventPointer (1)->message.getTempoSecondsPerQuarterNote() - 0.46875) < 1e-8, "tempo");
    const auto notes = midiNotes (file);
    check (notes.size() == 9 && roundToInt (notes[0].start) == 1560 && roundToInt (notes[1].start) == 1920
           && roundToInt (notes[0].end) == 1800 && notes[0].velocity == 65, "off-grid pickup and release");

    update.midi = update.alignedMidi = score ({ "electric bass" }, 52);
    check (! mergeInstrument (s, update, "electric_bass") && s.midi == raw, "cancelled before completion");
    update.stage = Status::Stage::failed;
    check (! mergeInstrument (s, update, "electric_bass"), "failed pass");
    update.stage = Status::Stage::done;
    update.midi.reset();
    check (! mergeInstrument (s, update, "electric_bass"), "empty pass");
    update.midi = update.alignedMidi = score ({ "electric bass" }, 52);
    check (! mergeInstrument (s, update, "acoustic_bass") && s.midi == raw, "wrong family");
    auto duplicate = s;
    duplicate.midi = score ({ "electric bass", "electric bass" }, 40);
    check (! mergeInstrument (duplicate, update, "electric_bass"), "ambiguous replacement");
    auto missingAlignment = update;
    missingAlignment.alignedMidi.reset();
    check (! mergeInstrument (s, missingAlignment, "electric_bass") && s.midi == raw, "partial pass");
    check (mergeInstrument (s, update, "electric_bass"), "replace");
    for (auto i : { 1u, 3u })
    {
        check (splitParts (s.midi)[i].midi == splitParts (raw)[i].midi, "unrelated performance changed");
        check (splitParts (s.estimatedMidi)[i].midi == splitParts (estimated)[i].midi, "unrelated velocities changed");
    }
    auto replaced = midiNotes (parse (s.estimatedMidi));
    check (replaced[3].pitch == 52 && replaced[3].velocity == 100 && replaced[3].channel == 2, "replacement channel or fallback");
    check (s.manual && roundToInt (s.manual->bpm) == 128 && setGrid (s, {}) && s.alignedMidi == s.midi, "reset after retry");
    update.midi = update.alignedMidi = score ({ "flutes" }, 72);
    update.estimatedMidi = update.estimatedAlignedMidi = score ({ "flutes" }, 72, 99);
    check (mergeInstrument (s, update, "flutes") && splitParts (s.midi).size() == 5, "add missing flute");
    check (midiNotes (parse (s.estimatedMidi)).back().channel == 4, "channel collision");

    // A pre-grid project, no source path, no engine and no estimates.
    XmlElement xml ("Audio2MIDI");
    const auto old = score ({ "flutes", "synth pad" }, 60, 100, 3);
    xml.setAttribute ("midi", old.toBase64Encoding());
    MemoryBlock state;
    AudioProcessor::copyXmlToBinary (xml, state);
    Audio2MidiProcessor p;
    p.useDettato = true;
    p.setStateInformation (state.getData(), (int) state.getSize());
    check (! p.useDettato, "legacy engine");
    p.useDettato = true;
    const auto before = p.getStatus().parts.at (0).file;
    p.applyGrid (a2m::Grid { 120, 0.5 }, before);
    check (p.getStatus().manual && p.getStatus().midi == old && p.getStatus().estimatedMidi.isEmpty(), "legacy manual grid");
    check (std::abs (barOffset (parse (p.getStatus().alignedMidi)) - 1.0) < 1e-6, "triple meter");
    p.applyGrid (a2m::Grid { 90, 0 }, before);
    check (roundToInt (p.getStatus().manual->bpm) == 120, "stale edit");
    parity (p);
    p.getStateInformation (state);
    p.useDettato = false;
    p.setStateInformation (state.getData(), (int) state.getSize());
    check (p.useDettato && ! p.getStatus().fromDettato, "engine choice independent of saved result");
    check (p.getStatus().manual && p.getStatus().manual->downbeat == 0.5, "restore");
    p.applyGrid ({}, p.getStatus().parts.front().file);
    check (p.getStatus().alignedMidi.isEmpty() && p.getStatus().midi == old, "legacy reset");
}

void smoke (const File& audio, const String& target)
{
    Audio2MidiProcessor p;
    p.useDettato = target == "dettato";
    p.setSource (audio);
    p.transcribe();
    const auto wait = [&]
    {
        for (int i = 0; i < 6000; ++i)
        {
            const auto s = p.getStatus();
            if (! s.retrying && (s.stage == Status::Stage::done || s.stage == Status::Stage::failed))
            {
                std::cout << s.message << std::endl;
                return s;
            }
            Thread::sleep (50);
        }
        throw std::runtime_error ("job timeout");
    };
    const auto initial = wait();
    check (completeResult (initial), "initial transcription");
    p.applyGrid (a2m::Grid { 128, 0.36 }, initial.parts.front().file);
    const auto manual = p.getStatus();
    check (manual.manual && manual.midi == initial.midi, "manual grid");
    if (initial.fromDettato)
    {
        check (! initial.estimatedMidi.isEmpty() && ! manual.estimatedAlignedMidi.isEmpty(), "Dettato estimates");
        parity (p);
        p.useDettato = false;
        MemoryBlock session;
        p.getStateInformation (session);
        p.setStateInformation (session.getData(), (int) session.getSize());
        check (! p.useDettato && p.getStatus().fromDettato && p.getStatus().midi == initial.midi, "Dettato restore");
        p.retryInstrument ("flutes", p.getStatus().parts.front().file);
        check (! p.getStatus().retrying, "mixed-engine retry");
        parity (p);
        return;
    }
    p.retryInstrument (target, initial.parts.front().file);
    check (! p.getStatus().retrying, "stale retry");
    p.retryInstrument (target, manual.parts.front().file);
    check (p.getStatus().retrying, "retry never started");
    p.cancelTranscription();
    check (! p.getStatus().retrying && p.getStatus().midi == initial.midi, "cancel");
    p.retryInstrument (target, manual.parts.front().file);
    const auto result = wait();
    check (result.manual && result.parts.front().file != manual.parts.front().file, "retry not committed");
    for (const auto& part : splitParts (initial.midi))
        if (part.name != "All parts" && part.name.toLowerCase().replaceCharacter (' ', '_') != target)
        {
            const auto parts = splitParts (result.midi);
            check (std::any_of (parts.begin(), parts.end(), [&] (const auto& item) { return item.midi == part.midi; }), "unselected part");
        }
    parity (p);
    MemoryBlock saved;
    p.getStateInformation (saved);
    p.setStateInformation (saved.getData(), (int) saved.getSize());
    check (p.getStatus().alignedMidi == result.alignedMidi && p.getStatus().manual, "manual reopen");
    p.applyGrid ({}, p.getStatus().parts.front().file);
    parity (p);
}
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    try
    {
        invariants();
        if (argc == 3)
            smoke (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]), argv[2]);
        std::cout << "PASS" << std::endl;
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
