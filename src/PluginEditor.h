#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Notes over time, live while they are transcribed; click or use the arrow keys to move the playhead. */
class PianoRoll final : public juce::Component
{
public:
    explicit PianoRoll (Audio2MidiProcessor&);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

    void setNotes (std::shared_ptr<const std::vector<a2m::Note>>); // times in seconds
    /** Moves the drawn playhead to the preview position, repainting only its old and new strip. */
    void repaintPlayhead();

    bool pastelNotes = false;

private:
    void seekTo (float x);
    juce::Rectangle<float> playheadBounds() const;
    /** The seconds the roll's width stands for: the preview, or the notes streamed so far when they
        run past the audio (or its length is unknown), so nothing rescales when the result arrives. */
    double span() const { return juce::jmax (processor.getPreviewLength(), lastNote); }

    Audio2MidiProcessor& processor;
    std::shared_ptr<const std::vector<a2m::Note>> notes;
    int low = 127, high = 0; // the pitch range of `notes`
    double lastNote = 0.0;   // where the last of them starts or ends
    double playhead = 0.0; // 0..1 across the roll, as drawn; only repaintPlayhead() moves it
};

/** Near-black panels, outlined rounded controls and pastel notes. */
class GraphiteLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    GraphiteLookAndFeel();
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
};

class Audio2MidiEditor final : public juce::AudioProcessorEditor,
                               public juce::FileDragAndDropTarget,
                               private juce::ListBoxModel,
                               private juce::Timer
{
public:
    explicit Audio2MidiEditor (Audio2MidiProcessor&);
    ~Audio2MidiEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override;
    void fileDragExit (const juce::StringArray&) override;
    void filesDropped (const juce::StringArray& files, int, int) override;

private:
    int getNumRows() override;
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    juce::String getNameForRow (int row) override;
    void selectedRowsChanged (int lastRowSelected) override;
    juce::var getDragSourceDescription (const juce::SparseSet<int>& rows) override;

    void timerCallback() override;
    void chooseFile();
    void toggleRecording();
    void showInstrumentMenu();
    void showRetryMenu();
    void refreshInstrumentButton();
    void previewSelectedPart();
    void applyTheme (int index);
    bool isGraphite() const { return &getLookAndFeel() == &graphite; }

    Audio2MidiProcessor& audioProcessor;
    GraphiteLookAndFeel graphite; // declared before the components that use it
    juce::PropertiesFile settings { [] {
        juce::PropertiesFile::Options options;
        options.applicationName = "Preferences";
        options.folderName = "Audio2MIDI";
        options.filenameSuffix = ".settings";
        options.osxLibrarySubFolder = "Application Support";
        return options;
    }() };
    a2m::Status status;
    juce::String notice;
    bool dragOver = false, draggingPart = false;
    double progress = 0.0;
    juce::Rectangle<int> titleArea, dropZone, partsHeader, mixArea;

    juce::TextButton chooseButton { TRANS ("Choose file") }, recordButton { TRANS ("Record") },
                     instrumentsButton, transcribeButton { TRANS ("Transcribe") }, revealButton { TRANS ("Show files") },
                     playButton { TRANS ("Play") };
    juce::ComboBox engineBox, modelBox, themeBox;
    int shownEngine = 0;
    int shownModel = -1; // the processor's model as modelBox last showed it
    juce::StringArray shownInstruments; // the processor's instruments as instrumentsButton last showed them
    juce::ToggleButton alignButton { TRANS ("Align to beats") };
    juce::ToggleButton velocityButton { TRANS ("Estimated velocity") };
    juce::Slider mixSlider { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Label positionLabel;
    juce::Component gridRow;
    juce::Label bpmLabel { {}, "BPM" }, downbeatLabel { {}, TRANS ("Downbeat (s)") };
    juce::TextEditor bpm, downbeat;
    juce::TextButton applyButton { TRANS ("Apply") }, resetButton { TRANS ("Detected") }, retryButton { TRANS ("Retry part...") };
    juce::ProgressBar progressBar { progress };
    juce::Label statusLabel;
    PianoRoll pianoRoll { audioProcessor };
    juce::ListBox partsList { TRANS ("Parts"), this };
    juce::TextEditor details;
    juce::TooltipWindow tooltips { this };
    std::unique_ptr<juce::FileChooser> chooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Audio2MidiEditor)
};
