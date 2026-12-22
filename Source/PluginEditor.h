#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"
#include "Rev2Look.h"

class PanelControl;
class EnvGraph;

// The panel is laid out at a fixed size and scaled to the window.
class Rev2Panel : public juce::Component,
                  private juce::ChangeListener,
                  private juce::Timer
{
public:
    explicit Rev2Panel (Rev2LinkProcessor&);
    ~Rev2Panel() override;

    static constexpr int panelWidth = 1180, panelHeight = 706;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseUp (const juce::MouseEvent&) override;   // clicking the patch name opens the preset browser
    void mouseMove (const juce::MouseEvent&) override;

    // Used by the controls
    Rev2LinkProcessor& processor;
    int layer = 0, lfoSlot = 0, modSlot = 0;
    juce::String resolve (const juce::String& idTemplate) const;
    void showValue (const juce::String& label, const juce::String& value);
    void refreshAll();
    void paintSetup (juce::Graphics&, juce::Rectangle<int> box);
    void closeOverlays();
    void showVaryForScreenshot() { varyButton.onClick(); }
    void showStepsForScreenshot() { stepsButton.onClick(); }
    void showPresetsForScreenshot() { presetsButton.onClick(); }
    void showSetupForScreenshot() { refreshAudioChoices(); setupOverlay->setVisible (true); setupOverlay->toFront (false); }

private:
    struct Section { juce::String title; juce::Rectangle<int> bounds; };

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void buildLayout();
    void refreshPorts();
    void refreshOptions();
    void selectLayer (int);
    void selectLfo (int);
    void selectMod (int);

    Rev2Look look;
    juce::OwnedArray<PanelControl> controls;
    juce::OwnedArray<juce::Component> extras;
    juce::Array<Section> sections;
    juce::OwnedArray<EnvGraph> graphs;

    // Display
    juce::Rectangle<int> displayArea;
    juce::String touchedLabel, touchedValue;
    juce::uint32 touchedAt = 0;

    // Top row
    juce::ComboBox outPort, inPort, channelBox, audioBox, soundBox;
    std::vector<Rev2AudioIn::Choice> audioChoices;
    void refreshAudioChoices();
    juce::TextButton grabButton { "GRAB" }, sendButton { "SEND" }, measureButton { "MEASURE" };
    juce::TextButton presetsButton { "PRESETS" }, setupButton { "SETUP" }, prevButton { "<" }, nextButton { ">" }, stepsButton { "STEPS" };
    std::unique_ptr<juce::Component> setupOverlay, presetOverlay, varyOverlay, seqOverlay, takeChip;
    juce::TextButton varyButton { "VARY" }, calibrateButton { "CALIBRATE" }, extraButton { "EXTRA TESTS" }, bankButton { "BANK TEST" }, matchButton { "MATCH" };
    juce::TextButton printButton { "PRINT" };
    void refreshPrint();
    juce::Rectangle<int> setupBox;
    juce::ToggleButton followLed { "FOLLOW" }, playLed { "PLAY" }, sendOnLoadLed { "AUTO SEND" }, seqLed { "SEQ" };
    juce::ToggleButton layerA { "A" }, layerB { "B" };
    juce::Slider latencyKnob, volumeKnob, noiseKnob;
    juce::Rectangle<int> volumeLabel, noiseLabel;
    juce::Rectangle<int> meterArea, fromRev2Area;
    juce::OwnedArray<juce::ToggleButton> lfoButtons, modButtons;
    juce::StringArray outIds, inIds;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Rev2Panel)
};

class Rev2LinkEditor : public juce::AudioProcessorEditor
{
public:
    explicit Rev2LinkEditor (Rev2LinkProcessor&);
    ~Rev2LinkEditor() override;
    void resized() override;

private:
    Rev2LinkProcessor& proc;
    Rev2Panel panel;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Rev2LinkEditor)
};
