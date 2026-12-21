#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_events/juce_events.h>
#include "Rev2Link.h"

// CALIBRATE: steps the real Rev2 through a few hundred test patches, plays a note on
// each and records what comes back, with a manifest saying exactly what was set and
// where each note sits in the recording. The recordings are then used to fit the
// soft synth to this particular Rev2.
class Rev2Calibrator : private juce::Timer
{
public:
    explicit Rev2Calibrator (Rev2Link&);
    ~Rev2Calibrator() override;

    // Message thread. base = the program currently on the synth (it is restored at the end).
    juce::String start (const juce::MemoryBlock& baseProgram, double sampleRate, int midiChannel);
    void stop (const juce::String& reason = "Calibration stopped");
    bool isRunning() const { return running; }
    juce::String getProgress() const;
    juce::File getFolder() const { return folder; }
    static double estimateMinutes();
    // One saw, filter open, no modulation, no effects: the patch every test starts from.
    static juce::MemoryBlock plainProgram (const juce::MemoryBlock& from);
    static double topUpMinutes();   // the sections a top-up records again

    // Audio thread: the Rev2's audio for this block.
    void process (const float* left, const float* right, int numSamples);

    std::function<void (const juce::String&)> onStatus;
    std::function<void()> onFinished;

private:
    struct Step
    {
        juce::String section, name;
        std::vector<std::pair<juce::String, int>> set;
        int note = 60, velocity = 100, firstNote = -1;   // firstNote: played first and held, for glide
        float hold = 0.7f, release = 0.25f;
    };

    enum class Phase { settle, firstNote, hold, release };

    void timerCallback() override;
    void buildSteps();
    static bool needsLongNotes (const juce::String& section);
    void beginStep();
    void openSection (const juce::String& section);
    void closeWriter();
    void writeManifest (bool complete);
    juce::MemoryBlock programFor (const Step&) const;
    void sendProgram (const juce::MemoryBlock& program);

    Rev2Link& link;
    std::vector<Step> steps;
    juce::MemoryBlock original, base;
    juce::File folder;
    juce::var manifest;
    juce::Array<juce::var> done;
    int channel = 1, index = 0;
    bool topUp = false;
    double rate = 48000.0;
    bool running = false;
    Phase phase = Phase::settle;
    juce::int64 phaseStart = 0, onSample = 0, offSample = 0, lastCount = 0;
    juce::uint32 lastAdvanceMs = 0;
    juce::String currentSection, currentFile;

    juce::TimeSliceThread thread { "Rev2 Link calibrate" };
    juce::SpinLock writerLock;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> writer;
    std::atomic<juce::int64> samples { 0 };          // position in the current section file
};
