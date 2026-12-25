#include "PluginEditor.h"

namespace
{
// What the engine can decode (Python's wave module, then libsndfile).
const juce::String audioExtensions = "wav;aif;aiff;flac;mp3;ogg";

juce::String formatDuration (double seconds)
{
    const auto total = (int) seconds;
    return juce::String (total / 60) + ":" + juce::String (total % 60).paddedLeft ('0', 2);
}

juce::String displayName (const juce::String& instrument)
{
    const auto spaced = instrument.replaceCharacter ('_', ' ');
    return TRANS (spaced.substring (0, 1).toUpperCase() + spaced.substring (1));
}

const juce::StringArray themeNames { NEEDS_TRANS ("Default"), "Graphite" };
const juce::StringArray modelLabels { NEEDS_TRANS ("Small model"), NEEDS_TRANS ("Medium model"), NEEDS_TRANS ("Large model") };

juce::String noteCount (int notes)
{
    return TRANS ("%count% notes").replace ("%count%", juce::String (notes));
}

auto matchingParts (const a2m::Status& status, const juce::String& name)
{
    return std::count_if (status.parts.begin(), status.parts.end(), [&] (const auto& part)
    {
        return part.name.toLowerCase().replaceCharacter (' ', '_') == name;
    });
}

bool isBusy (const a2m::Status& status)
{
    return status.retrying || status.stage == a2m::Status::Stage::startingEngine || status.stage == a2m::Status::Stage::transcribing;
}
} // namespace

PianoRoll::PianoRoll (Audio2MidiProcessor& p) : processor (p)
{
    setTitle (TRANS ("Notes"));
    setDescription (TRANS ("Left and right arrow keys move the playhead by 5 seconds."));
    setWantsKeyboardFocus (true);
    setOpaque (true); // a moving playhead then never repaints the editor behind it
}

void PianoRoll::setNotes (std::shared_ptr<const std::vector<a2m::Note>> newNotes)
{
    notes = std::move (newNotes);
    low = 127;
    high = 0;
    lastNote = 0.0;

    if (notes != nullptr)
        for (const auto& note : *notes)
        {
            low = juce::jmin (low, note.pitch);
            high = juce::jmax (high, note.pitch);
            lastNote = juce::jmax (lastNote, note.start, note.end);
        }

    repaint();
}

void PianoRoll::paint (juce::Graphics& g)
{
    const auto text = getLookAndFeel().findColour (juce::Label::textColourId);
    const auto bounds = getLocalBounds().toFloat();
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));
    g.setColour (text.withAlpha (0.05f));
    g.fillRoundedRectangle (bounds, 6.0f);

    const auto length = span();

    if (length <= 0.0 || low > high)
    {
        g.setColour (text.withAlpha (0.4f));
        g.setFont (juce::FontOptions (13.0f));
        g.drawText (TRANS ("No notes to show"), getLocalBounds(), juce::Justification::centred);
    }
    else
    {
        const auto area = bounds.reduced (0.0f, 4.0f);
        const auto rowHeight = area.getHeight() / (float) (high - low + 1);
        const auto secondsToX = [&] (double seconds) { return area.getX() + (float) (seconds / length) * area.getWidth(); };
        auto channel = 0;

        for (const auto& note : *notes)
        {
            // A note the stream has not closed yet is drawn short.
            const auto end = note.end > note.start ? note.end : note.start + 0.1;
            const auto x = secondsToX (note.start);
            const juce::Rectangle<float> rect (x, area.getY() + rowHeight * (float) (high - note.pitch),
                                               juce::jmax (1.5f, secondsToX (end) - x), juce::jmax (1.0f, rowHeight - 0.5f));

            // While playing only the playhead's strip is repainted, which few notes touch.
            if (! g.clipRegionIntersects (rect.getSmallestIntegerContainer()))
                continue;

            // One colour per MIDI channel, which the engine assigns per instrument.
            if (std::exchange (channel, note.channel) != note.channel)
                g.setColour (juce::Colour::fromHSV (std::fmod (0.58f + 0.17f * (float) channel, 1.0f),
                                                    pastelNotes ? 0.38f : 0.55f, pastelNotes ? 0.92f : 0.9f, 0.9f));

            g.fillRect (rect);
        }
    }

    if (length > 0.0)
    {
        g.setColour (text);
        g.fillRect (playheadBounds());
    }
}

juce::Rectangle<float> PianoRoll::playheadBounds() const
{
    return { (float) playhead * (float) getWidth(), 0.0f, 1.5f, (float) getHeight() };
}

void PianoRoll::repaintPlayhead()
{
    const auto length = span();
    const auto now = length > 0.0 ? processor.getPreviewPosition() / length : 0.0;

    if (juce::exactlyEqual (now, playhead))
        return;

    repaint (playheadBounds().getSmallestIntegerContainer());
    playhead = now;
    repaint (playheadBounds().getSmallestIntegerContainer());
}

void PianoRoll::mouseDown (const juce::MouseEvent& e) { seekTo ((float) e.x); }
void PianoRoll::mouseDrag (const juce::MouseEvent& e) { seekTo ((float) e.x); }

bool PianoRoll::keyPressed (const juce::KeyPress& key)
{
    const auto step = key == juce::KeyPress::leftKey ? -5.0 : key == juce::KeyPress::rightKey ? 5.0 : 0.0;

    if (step == 0.0)
        return false;

    processor.seekPreview (processor.getPreviewPosition() + step);
    repaintPlayhead();
    return true;
}

void PianoRoll::seekTo (float x)
{
    processor.seekPreview (juce::jlimit (0.0f, 1.0f, x / (float) getWidth()) * span());
    repaintPlayhead();
}

GraphiteLookAndFeel::GraphiteLookAndFeel()
    : juce::LookAndFeel_V4 ({ 0xff141414, 0xff1f1f1f, 0xff1c1c1c, 0xff353535, 0xfff2f2f2,
                              0xffececec, 0xffffffff, 0xff2b2b2b, 0xfff2f2f2 })
{
    setColour (juce::TextButton::buttonColourId, juce::Colour (0xff1f1f1f));
    setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff1f1f1f));
    setColour (juce::ListBox::backgroundColourId, juce::Colour (0xff141414));
    setColour (juce::TextEditor::highlightColourId, juce::Colour (0xff3d5f8a));
    setColour (juce::Slider::trackColourId, juce::Colour (0xffececec));
    setColour (juce::Slider::backgroundColourId, juce::Colour (0xff353535));
    setColour (juce::ProgressBar::backgroundColourId, juce::Colour (0xff1f1f1f));
    setColour (juce::ProgressBar::foregroundColourId, juce::Colour (0xff8db4e2));
}

void GraphiteLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                                                bool highlighted, bool down)
{
    const auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = background.withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.5f);

    if (down || highlighted)
        fill = fill.brighter (down ? 0.25f : 0.12f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, 8.0f);
    g.setColour (findColour (juce::ComboBox::outlineColourId).withMultipliedAlpha (button.isEnabled() ? 1.0f : 0.5f));
    g.drawRoundedRectangle (bounds, 8.0f, 1.0f);
}

Audio2MidiEditor::Audio2MidiEditor (Audio2MidiProcessor& p)
    : AudioProcessorEditor (p), audioProcessor (p)
{
    for (auto* button : { &chooseButton, &recordButton, &instrumentsButton, &transcribeButton, &revealButton, &playButton })
        addAndMakeVisible (button);

    chooseButton.onClick = [this] { chooseFile(); };
    recordButton.onClick = [this] { toggleRecording(); };
    instrumentsButton.onClick = [this] { showInstrumentMenu(); };
    transcribeButton.onClick = [this] { isBusy (status) ? audioProcessor.cancelTranscription() : audioProcessor.transcribe(); };
    revealButton.onClick = [this]
    {
        if (! status.parts.empty())
            status.parts.front().file.revealToUser();
    };
    playButton.onClick = [this] { audioProcessor.isPreviewing() ? audioProcessor.stopPreview() : audioProcessor.startPreview(); };

    engineBox.addItem ("MuScriptor", 1);
    engineBox.addItem ("Dettato", 2);
    engineBox.setTitle (TRANS ("Transcription engine"));
    engineBox.setTooltip (TRANS ("Dettato detects all parts automatically. Use the manual grid for beat alignment."));
    engineBox.onChange = [this]
    {
        shownEngine = engineBox.getSelectedId();
        audioProcessor.useDettato = shownEngine == 2;
    };
    addAndMakeVisible (engineBox);

    jassert (modelLabels.size() == a2m::modelNames().size());
    for (const auto& label : modelLabels)
        modelBox.addItem (TRANS (label), modelBox.getNumItems() + 1);

    modelBox.setTitle (TRANS ("Model size"));
    modelBox.setTooltip (TRANS ("Larger models are more accurate but slower. Each size downloads its own weights."));
    modelBox.onChange = [this] { audioProcessor.model = shownModel = modelBox.getSelectedItemIndex(); };
    addAndMakeVisible (modelBox);

    for (const auto& name : themeNames)
        themeBox.addItem (TRANS (name), themeBox.getNumItems() + 1);
    themeBox.setTitle (TRANS ("Theme"));
    themeBox.onChange = [this]
    {
        // The untranslated name, so the choice survives a change of system language.
        settings.setValue ("theme", themeNames[themeBox.getSelectedItemIndex()]);
        applyTheme (themeBox.getSelectedItemIndex());
    };
    addAndMakeVisible (themeBox);

    alignButton.setToggleState (audioProcessor.alignToBeats, juce::dontSendNotification);
    alignButton.onClick = [this] { audioProcessor.alignToBeats = alignButton.getToggleState(); };
    addAndMakeVisible (alignButton);
    addChildComponent (gridRow);
    gridRow.addAndMakeVisible (bpmLabel);
    gridRow.addAndMakeVisible (downbeatLabel);
    for (auto* field : { &bpm, &downbeat })
    {
        gridRow.addAndMakeVisible (field);
        field->setSelectAllWhenFocused (true);
        field->onReturnKey = [this] { applyButton.triggerClick(); };
    }
    bpm.setTitle ("BPM");
    downbeat.setTitle (downbeatLabel.getText());
    downbeat.setTooltip (TRANS ("First downbeat in seconds from the start of the audio."));
    for (auto* button : { &applyButton, &resetButton, &retryButton })
        gridRow.addAndMakeVisible (button);
    applyButton.onClick = [this]
    {
        const auto value = [] (const juce::TextEditor& field)
        {
            const auto s = field.getText().trim().replaceCharacter (',', '.');
            return s.containsOnly ("0123456789.") && s.containsAnyOf ("0123456789")
                && s.indexOfChar ('.') == s.lastIndexOfChar ('.') ? s.getDoubleValue() : -1.0;
        };
        if (! status.parts.empty())
            audioProcessor.applyGrid (a2m::Grid { value (bpm), value (downbeat) }, status.parts.front().file);
    };
    resetButton.onClick = [this]
    {
        if (! status.parts.empty())
            audioProcessor.applyGrid ({}, status.parts.front().file);
    };
    retryButton.onClick = [this]
    {
        const auto row = partsList.getSelectedRow();
        if (row > 0 && row < (int) status.parts.size())
        {
            const auto name = status.parts[(size_t) row].name.toLowerCase().replaceCharacter (' ', '_');
            audioProcessor.retryInstrument (name, status.parts.front().file);
        }
        else
            showRetryMenu();
    };

    velocityButton.setToggleState (audioProcessor.estimatedVelocity, juce::dontSendNotification);
    velocityButton.onClick = [this] { audioProcessor.estimatedVelocity = velocityButton.getToggleState(); };
    addAndMakeVisible (velocityButton);

    mixSlider.setTitle (TRANS ("Audio and MIDI mix"));
    mixSlider.setRange (0.0, 1.0);
    mixSlider.setValue (audioProcessor.previewMix, juce::dontSendNotification);
    mixSlider.onValueChange = [this] { audioProcessor.previewMix = (float) mixSlider.getValue(); };
    addAndMakeVisible (mixSlider);
    addAndMakeVisible (positionLabel);
    addAndMakeVisible (pianoRoll);

    addChildComponent (progressBar);
    addAndMakeVisible (statusLabel);
    addAndMakeVisible (partsList);
    partsList.setRowHeight (32);

    details.setMultiLine (true);
    details.setReadOnly (true);
    details.setScrollbarsShown (true);
    details.setTitle (TRANS ("Error details"));
    addChildComponent (details);

    refreshInstrumentButton();
    themeBox.setSelectedItemIndex (juce::jmax (0, themeNames.indexOf (settings.getValue ("theme"))), juce::dontSendNotification);
    applyTheme (themeBox.getSelectedItemIndex());
    // The size is shared by every instance, like the theme; extra height goes to the piano roll.
    setSize (settings.getIntValue ("width", 640), settings.getIntValue ("height", 620));
    setResizable (true, true);
    setResizeLimits (640, 550, 1600, 1400);
    timerCallback();
    startTimerHz (30);
}

Audio2MidiEditor::~Audio2MidiEditor() { setLookAndFeel (nullptr); }

void Audio2MidiEditor::applyTheme (int index)
{
    const auto graphiteTheme = themeNames[index] == "Graphite";
    setLookAndFeel (graphiteTheme ? &graphite : nullptr);
    pianoRoll.pastelNotes = graphiteTheme;
    // Graphite draws each part as a separate outlined row with a gap below it.
    partsList.setRowHeight (graphiteTheme ? 33 : 32);
    repaint();
}

void Audio2MidiEditor::paint (juce::Graphics& g)
{
    auto& lf = getLookAndFeel();
    const auto text = lf.findColour (juce::Label::textColourId);
    g.fillAll (lf.findColour (juce::ResizableWindow::backgroundColourId));

    g.setColour (text);
    g.setFont (juce::FontOptions (20.0f, juce::Font::bold));
    g.drawText ("Audio2MIDI", titleArea, juce::Justification::centredLeft);

    const auto zone = dropZone.toFloat().reduced (1.0f);
    const auto radius = isGraphite() ? 12.0f : 8.0f;
    g.setColour (text.withAlpha (dragOver ? 0.12f : 0.04f));
    g.fillRoundedRectangle (zone, radius);

    juce::Path border, dashed;
    border.addRoundedRectangle (zone, radius);
    const float dashes[] = { 6.0f, 4.0f };
    juce::PathStrokeType (1.0f).createDashedStroke (dashed, border, dashes, 2);
    g.setColour (text.withAlpha (dragOver ? 0.9f : 0.35f));
    g.fillPath (dashed);

    const auto source = audioProcessor.getSource();
    const auto recording = (audioProcessor.isRecordingPaused() ? TRANS ("Recording paused until playback starts") : TRANS ("Recording"))
                         + "  " + formatDuration (audioProcessor.recordedSeconds());
    const auto line = audioProcessor.isRecording() ? recording
                    : source.existsAsFile()   ? source.getFileName()
                                              : TRANS ("Drop an audio file");
    g.setColour (text);
    g.setFont (juce::FontOptions (16.0f));
    g.drawFittedText (line, dropZone.reduced (16), juce::Justification::centred, 2);

    g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
    const auto partsTitle = TRANS ("Parts");
    g.drawText (partsTitle, partsHeader, juce::Justification::centredLeft);
    const auto titleWidth = juce::roundToInt (juce::GlyphArrangement::getStringWidth (g.getCurrentFont(), partsTitle));
    g.setColour (text.withAlpha (0.6f));
    g.setFont (juce::FontOptions (13.0f));
    g.drawText (TRANS ("Drag into your DAW"), partsHeader.withTrimmedLeft (titleWidth + 12), juce::Justification::centredLeft);

    g.setColour (text.withAlpha (mixSlider.isEnabled() ? 0.8f : 0.4f));
    g.drawText (TRANS ("Audio"), mixArea.withWidth (44), juce::Justification::centredRight);
    g.drawText ("MIDI", mixArea.withTrimmedLeft (mixArea.getWidth() - 40), juce::Justification::centredLeft);
}

void Audio2MidiEditor::resized()
{
    auto area = getLocalBounds().reduced (16);
    titleArea = area.removeFromTop (28);
    themeBox.setBounds (titleArea.removeFromRight (116).withSizeKeepingCentre (116, 26));
    titleArea.removeFromRight (8);
    engineBox.setBounds (titleArea.removeFromRight (136).withSizeKeepingCentre (136, 26));
    area.removeFromTop (8);
    dropZone = area.removeFromTop (72);
    area.removeFromTop (12);

    auto controls = area.removeFromTop (28);
    chooseButton.setBounds (controls.removeFromLeft (104));
    controls.removeFromLeft (8);
    recordButton.setBounds (controls.removeFromLeft (84));
    transcribeButton.setBounds (controls.removeFromRight (104));
    controls.removeFromRight (8);
    instrumentsButton.setBounds (controls.removeFromRight (168));
    controls.removeFromRight (8);
    modelBox.setBounds (controls.removeFromRight (116));

    area.removeFromTop (12);
    auto statusRow = area.removeFromTop (22);
    progressBar.setBounds (statusRow.removeFromRight (180));
    statusLabel.setBounds (statusRow);

    area.removeFromTop (12);
    auto previewRow = area.removeFromTop (28);
    playButton.setBounds (previewRow.removeFromLeft (72));
    previewRow.removeFromLeft (8);
    positionLabel.setBounds (previewRow.removeFromLeft (96));
    alignButton.setBounds (previewRow.removeFromRight (128));
    previewRow.removeFromRight (12);
    mixArea = previewRow;
    mixSlider.setBounds (previewRow.reduced (48, 0));

    area.removeFromTop (8);
    if (gridRow.isVisible())
    {
        gridRow.setBounds (area.removeFromTop (26));
        auto row = gridRow.getLocalBounds();
        bpmLabel.setBounds (row.removeFromLeft (44));
        bpm.setBounds (row.removeFromLeft (74));
        downbeatLabel.setBounds (row.removeFromLeft (108));
        downbeat.setBounds (row.removeFromLeft (80));
        row.removeFromLeft (6);
        applyButton.setBounds (row.removeFromLeft (76));
        row.removeFromLeft (6);
        resetButton.setBounds (row.removeFromLeft (92));
        retryButton.setBounds (row.removeFromRight (116));
        area.removeFromTop (8);
    }
    pianoRoll.setBounds (area.removeFromTop (area.getHeight() - 208)); // leaves the parts list five rows

    area.removeFromTop (8);
    partsHeader = area.removeFromTop (28);
    revealButton.setBounds (partsHeader.removeFromRight (128));
    partsHeader.removeFromRight (8);
    velocityButton.setBounds (partsHeader.removeFromRight (156));
    area.removeFromTop (4);
    partsList.setBounds (area);
    details.setBounds (area);
    settings.setValue ("width", getWidth());
    settings.setValue ("height", getHeight());
}

void Audio2MidiEditor::mouseUp (const juce::MouseEvent& e)
{
    if (dropZone.contains (e.getPosition()) && chooseButton.isEnabled() && ! e.mouseWasDraggedSinceMouseDown())
        chooseFile();
}

bool Audio2MidiEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    // A drop replaces the source, which would cancel a running transcription.
    return files.size() == 1 && ! audioProcessor.isRecording() && ! isBusy (status) && juce::File (files[0]).hasFileExtension (audioExtensions);
}

void Audio2MidiEditor::fileDragEnter (const juce::StringArray&, int, int)
{
    dragOver = true;
    repaint();
}

void Audio2MidiEditor::fileDragExit (const juce::StringArray&)
{
    dragOver = false;
    repaint();
}

void Audio2MidiEditor::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    audioProcessor.setSource (juce::File (files[0]));
    repaint();
}

int Audio2MidiEditor::getNumRows() { return (int) status.parts.size(); }

void Audio2MidiEditor::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    if (! juce::isPositiveAndBelow (row, (int) status.parts.size()))
        return;

    const auto& part = status.parts[(size_t) row];
    const auto text = getLookAndFeel().findColour (juce::Label::textColourId);

    if (isGraphite())
    {
        const auto card = juce::Rectangle<float> ((float) width, (float) height - 4.0f).reduced (0.5f);
        g.setColour (juce::Colour (0xff2b2b2b).withAlpha (selected ? 1.0f : 0.0f));
        g.fillRoundedRectangle (card, 8.0f);
        g.setColour (findColour (juce::ComboBox::outlineColourId).withAlpha (selected ? 0.0f : 1.0f));
        g.drawRoundedRectangle (card, 8.0f, 1.0f);

        juce::AttributedString label;
        label.append (TRANS (part.name) + " ", juce::FontOptions (14.0f), text);
        label.append ("(" + noteCount (part.notes) + ")", juce::FontOptions (12.0f), text.withAlpha (0.5f));
        label.setJustification (juce::Justification::centredLeft);
        label.draw (g, card.reduced (14.0f, 0.0f));
        return;
    }

    if (selected)
        g.fillAll (getLookAndFeel().findColour (juce::TextEditor::highlightColourId));

    const auto bounds = juce::Rectangle<int> (width, height).reduced (10, 0);
    g.setColour (text);
    g.setFont (juce::FontOptions (15.0f, row == 0 ? juce::Font::bold : juce::Font::plain));
    g.drawText (TRANS (part.name), bounds, juce::Justification::centredLeft);
    g.setColour (text.withAlpha (0.6f));
    g.drawText (noteCount (part.notes), bounds, juce::Justification::centredRight);
}

juce::String Audio2MidiEditor::getNameForRow (int row)
{
    if (! juce::isPositiveAndBelow (row, (int) status.parts.size()))
        return {};

    const auto& part = status.parts[(size_t) row];
    return TRANS (part.name) + ", " + noteCount (part.notes);
}

void Audio2MidiEditor::selectedRowsChanged (int) { previewSelectedPart(); }

juce::var Audio2MidiEditor::getDragSourceDescription (const juce::SparseSet<int>& rows)
{
    // Start the system file drag as soon as the row is dragged, the way a file dragged out of
    // Finder arrives, instead of turning an internal drag into one at the window's edge.
    // Returning no description keeps the list from starting an internal drag as well.
    if (draggingPart || rows.isEmpty() || ! juce::isPositiveAndBelow (rows[0], (int) status.parts.size()))
        return {};

    draggingPart = juce::DragAndDropContainer::performExternalDragDropOfFiles ({ status.parts[(size_t) rows[0]].file.getFullPathName() },
                                                                              false, this, [this] { draggingPart = false; });
    return {};
}

void Audio2MidiEditor::previewSelectedPart()
{
    const auto row = partsList.getSelectedRow();
    audioProcessor.setPreviewMidi (juce::isPositiveAndBelow (row, (int) status.parts.size()) ? status.parts[(size_t) row].file : juce::File());
    pianoRoll.setNotes (audioProcessor.getPreviewNotes());
}

void Audio2MidiEditor::timerCallback()
{
    const auto previous = std::exchange (status, audioProcessor.getStatus());
    const auto busy = isBusy (status);
    const auto recording = audioProcessor.isRecording();
    const auto failed = status.stage == a2m::Status::Stage::failed;
    const auto previewing = audioProcessor.isPreviewing();
    const auto length = audioProcessor.getPreviewLength();

    if (recording && audioProcessor.hasReachedRecordingLimit())
        notice = audioProcessor.stopRecording();

    const auto hasSource = audioProcessor.getSource().existsAsFile(); // one disk query per tick

    const bool hasResult = ! status.parts.empty();
    if (gridRow.isVisible() != hasResult)
    {
        gridRow.setVisible (hasResult);
        resized();
    }
    if (hasResult && (previous.parts.empty() || previous.parts.front().file != status.parts.front().file))
    {
        const auto& grid = status.detectedGrid;
        const auto show = [] (double n) { return juce::String (n, 3).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."); };
        bpm.setText (status.manual ? show (status.manual->bpm) : grid.isObject() ? show ((double) grid["bpm"]) : juce::String(), false);
        downbeat.setText (show (status.manual ? status.manual->downbeat : std::max (0.0, (double) grid["first_downbeat"])), false);
    }
    gridRow.setEnabled (! busy && ! recording);
    resetButton.setEnabled (status.manual.has_value());
    const auto row = partsList.getSelectedRow();
    const auto selected = row > 0 && row < (int) status.parts.size();
    retryButton.setButtonText (selected ? TRANS ("Retry selected") : TRANS ("Retry part..."));
    const auto target = selected ? status.parts[(size_t) row].name.toLowerCase().replaceCharacter (' ', '_') : juce::String();
    const bool dettato = audioProcessor.useDettato;
    const int engineId = dettato ? 2 : 1;
    if (engineId != shownEngine)
        engineBox.setSelectedId (shownEngine = engineId, juce::dontSendNotification);
    engineBox.setEnabled (! busy);
    retryButton.setVisible (! dettato && ! status.fromDettato);
    retryButton.setEnabled (hasSource && (! selected || (a2m::instrumentNames().contains (target) && matchingParts (status, target) == 1)));
    retryButton.setTooltip (hasSource ? TRANS ("Transcribe one instrument from the full mix.") : TRANS ("Original audio unavailable."));
    progress = status.progress;
    progressBar.setVisible (busy);
    chooseButton.setEnabled (! busy && ! recording);
    recordButton.setEnabled (! busy);
    recordButton.setButtonText (recording ? TRANS ("Stop") : TRANS ("Record"));
    instrumentsButton.setVisible (! dettato);
    modelBox.setVisible (! dettato);
    instrumentsButton.setEnabled (! busy);
    modelBox.setEnabled (! busy);

    // Only follow real changes, e.g. a restored state: onChange arrives asynchronously, so a
    // selection would otherwise be reset to the old model before it reaches the processor.
    if (audioProcessor.model != shownModel)
        modelBox.setSelectedItemIndex (shownModel = audioProcessor.model, juce::dontSendNotification);

    if (audioProcessor.getInstruments() != shownInstruments)
        refreshInstrumentButton();

    transcribeButton.setButtonText (busy ? TRANS ("Cancel") : TRANS ("Transcribe"));
    transcribeButton.setEnabled (busy || (! recording && hasSource));
    revealButton.setEnabled (! status.parts.empty());

    playButton.setButtonText (previewing ? TRANS ("Stop") : TRANS ("Play"));
    playButton.setEnabled (previewing || (! recording && length > 0.0 && (audioProcessor.canPreviewMidi() || hasSource)));
    positionLabel.setText (length > 0.0 ? formatDuration (audioProcessor.getPreviewPosition()) + " / " + formatDuration (length) : juce::String(),
                           juce::dontSendNotification);
    mixSlider.setEnabled (audioProcessor.canPreviewMidi() && ! status.parts.empty() && hasSource);
    alignButton.setEnabled (! status.alignedParts.empty());
    // The host can restore a state while the editor is open.
    alignButton.setToggleState (audioProcessor.alignToBeats, juce::dontSendNotification);

    if (! mixSlider.isMouseButtonDown())
        mixSlider.setValue (audioProcessor.previewMix, juce::dontSendNotification);
    alignButton.setTooltip (status.alignedParts.empty() && status.alignError.isNotEmpty() ? status.alignError
                            : status.manual ? TRANS ("Use the manual grid.")
                                            : TRANS ("Moves every note onto the detected beat grid."));
    velocityButton.setEnabled (! status.estimatedParts.empty());
    velocityButton.setToggleState (audioProcessor.estimatedVelocity, juce::dontSendNotification);
    velocityButton.setTooltip (status.estimatedParts.empty() && ! status.parts.empty()
                                   ? TRANS ("This result has no velocity estimate, e.g. it was transcribed by an earlier version.")
                                   : TRANS ("Estimate dynamics from the audio. Drums keep their original velocity. Turn off to use the engine velocities."));

    const auto message = audioProcessor.isPreviewWaitingForHost()     ? TRANS ("Start playback in your DAW to hear the preview.")
                       : status.stage == a2m::Status::Stage::idle         ? notice
                       : status.stage == a2m::Status::Stage::transcribing && dettato ? TRANS ("Transcribing")
                       : status.stage == a2m::Status::Stage::transcribing ? TRANS ("Transcribing, %notes% notes").replace ("%notes%", juce::String (status.notes))
                       : failed                                           ? TRANS ("Transcription failed")
                                                                          : status.message;
    statusLabel.setText (message, juce::dontSendNotification);

    details.setVisible (failed);
    partsList.setVisible (! failed);

    if (failed && details.getText() != status.message)
        details.setText (status.message, false);

    if (previous.parts.size() != status.parts.size()
        || (! status.parts.empty() && previous.parts.front().file != status.parts.front().file))
    {
        // updateContent alone leaves the old painted counts when the row count is unchanged.
        partsList.updateContent();
        partsList.repaint();

        if (status.parts.empty())
            partsList.deselectAllRows();
        else
        {
            int next = 0;
            if (row > 0 && row < (int) previous.parts.size() && previous.stage == status.stage)
                for (size_t i = 1; i < status.parts.size(); ++i)
                    if (status.parts[i].name == previous.parts[(size_t) row].name)
                        next = (int) i;
            partsList.selectRow (next);
        }

        previewSelectedPart();
    }
    else if (previous.stage == a2m::Status::Stage::transcribing && status.stage != previous.stage)
    {
        previewSelectedPart(); // cancelled or failed: the notes drawn so far are no result
    }

    if (status.stage == a2m::Status::Stage::transcribing && status.liveNotes != nullptr && status.liveNotes != previous.liveNotes)
        pianoRoll.setNotes (status.liveNotes);

    pianoRoll.repaintPlayhead();

    if (recording)
        repaint (dropZone);
}

void Audio2MidiEditor::chooseFile()
{
    chooser = std::make_unique<juce::FileChooser> (TRANS ("Choose audio to transcribe"), juce::File(),
                                                   "*." + audioExtensions.replace (";", ";*."));
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (const auto file = fc.getResult(); file.existsAsFile())
                              {
                                  audioProcessor.setSource (file);
                                  repaint();
                              }
                          });
}

void Audio2MidiEditor::toggleRecording()
{
    notice.clear();

    if (audioProcessor.isRecording())
        notice = audioProcessor.stopRecording();
    else if (! audioProcessor.startRecording())
        notice = TRANS ("Recording needs an audio input and a running audio engine.");

    repaint();
}

void Audio2MidiEditor::showRetryMenu()
{
    if (status.parts.empty())
        return;
    const auto file = status.parts.front().file;
    juce::PopupMenu menu, additions;
    for (const auto& name : a2m::instrumentNames())
    {
        const auto matches = matchingParts (status, name);
        auto& target = matches == 0 ? additions : menu;
        const auto label = matches == 0 ? displayName (name) : TRANS ("Replace %name%").replace ("%name%", displayName (name));
        target.addItem (label, matches <= 1, false, [this, name, file] { audioProcessor.retryInstrument (name, file); });
    }
    menu.addSubMenu (TRANS ("Add instrument"), additions);
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (retryButton).withDeletionCheck (*this));
}

void Audio2MidiEditor::showInstrumentMenu()
{
    juce::PopupMenu menu;
    const auto selected = audioProcessor.getInstruments();
    menu.addItem (TRANS ("Detect automatically"), true, selected.isEmpty(), [this]
    {
        audioProcessor.setInstruments ({});
        refreshInstrumentButton();
    });
    menu.addSeparator();

    for (const auto& name : a2m::instrumentNames())
        menu.addItem (displayName (name), true, selected.contains (name), [this, name]
        {
            auto instruments = audioProcessor.getInstruments();

            if (instruments.contains (name))
                instruments.removeString (name);
            else
                instruments.add (name);

            audioProcessor.setInstruments (instruments);
            refreshInstrumentButton();
            showInstrumentMenu(); // reopen so several instruments can be picked in a row
        });

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (instrumentsButton).withDeletionCheck (*this));
}

void Audio2MidiEditor::refreshInstrumentButton()
{
    const auto selected = shownInstruments = audioProcessor.getInstruments();
    instrumentsButton.setButtonText (selected.isEmpty()   ? TRANS ("Instruments: auto")
                                   : selected.size() == 1 ? TRANS ("Instruments: %name%").replace ("%name%", displayName (selected[0]))
                                                          : TRANS ("Instruments: %count% selected").replace ("%count%", juce::String (selected.size())));
}
