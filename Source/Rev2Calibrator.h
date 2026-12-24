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
    // extra: the follow-up run, aimed at what the recordings so far can't answer, instead of
    // the full test list.
    enum class Run { full, extra, bank };
    juce::String start (const juce::MemoryBlock& baseProgram, double sampleRate, int midiChannel, Run run = Run::full);
    bool isExtraRun() const { return runKind == Run::extra; }
    bool isBankRun() const { return runKind == Run::bank; }
    // The patches a bank run or EXTRA TESTS plays (name and unpacked program), set before start.
    void setBank (std::vector<std::pair<juce::String, juce::MemoryBlock>> patches) { bank = std::move (patches); }
    static double bankMinutes (int patches);
    void stop (const juce::String& reason = "Calibration stopped");
    bool isRunning() const { return running; }
    juce::String getProgress() const;
    juce::File getFolder() const { return folder; }
    static double estimateMinutes();
    // One saw, filter open, no modulation, no effects: the patch every test starts from.
    static juce::MemoryBlock plainProgram (const juce::MemoryBlock& from);
    static double topUpMinutes();   // the sections a top-up records again
    static double extraMinutes();
    // The EXTRA TESTS list as text, one step a line, with any setting name the synth doesn't have marked (for checking a new round).
    static juce::String describeExtraSteps();
    // The factory patches EXTRA TESTS plays, by name; hand the ones found to setBank before start.
    static const juce::StringArray& extraPatchNames();
    // Writes EXTRA TESTS' manifest and patches as a run would, with no recording: what the soft
    // synth plays from it shows whether each step tests what it should before the Rev2 is needed.
    static void writeExtraPlan (const juce::File& folder, std::vector<std::pair<juce::String, juce::MemoryBlock>> patches, double sampleRate);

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
        std::vector<int> chord;   // more notes played with note
        bool ownPatch = false;    // play the patch that was grabbed, not the plain test patch
        bool quietChordFirst = false;   // chord notes go first at velocity 1, to use up voices
        bool keep = false;        // part of a phrase: the patch is not sent again and there is no wait
        int patch = -1;           // bank run: which of the bank's patches to play
        float gap = -1.0f;        // seconds after the release, or the usual gap when negative
    };

    enum class Phase { settle, firstNote, hold, release };

    void timerCallback() override;
    void buildSteps();
    void buildExtraSteps();
    void buildBankSteps();
    juce::String runName() const;
    static double minutesOf (const std::vector<Step>&);
    static bool needsLongNotes (const juce::String& section);
    void beginStep();
    void openSection (const juce::String& section);
    void closeWriter();
    void writeManifest (bool complete);
    void writePatches() const;
    juce::String fileFor (int step) const;
    juce::var describeStep (int step, juce::int64 on, juce::int64 off, juce::int64 end) const;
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
    Run runKind = Run::full;
    std::vector<std::pair<juce::String, juce::MemoryBlock>> bank;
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
