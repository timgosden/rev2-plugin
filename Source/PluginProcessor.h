#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "Rev2Link.h"
#include "Rev2AudioIn.h"
#include "Rev2Engine.h"
#include "Rev2Calibrator.h"
#include "Rev2Params.h"
#include "PresetTags.h"
#include "Rev2SlotJob.h"
#include <juce_data_structures/juce_data_structures.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>

class Rev2LinkProcessor : public juce::AudioProcessor,
                          public juce::ChangeBroadcaster,
                          private juce::AsyncUpdater,
                          private juce::Timer
{
public:
    Rev2LinkProcessor();
    ~Rev2LinkProcessor() override;

    // AudioProcessor
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlockBypassed;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "Rev2 Link"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    // Long releases, delays and the reverb ring on after the last note. How long depends on the
    // patch, so this is a generous fixed answer: with 0 a host may cut them off.
    double getTailLengthSeconds() const override { return 10.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // Patch (message thread)
    bool hasPatch() const;
    juce::String getPatchName() const;
    int getValue (const Rev2Params::Def&, int layer) const;
    void setValue (const Rev2Params::Def&, int layer, int value); // also sends the NRPN
    void grab()            { link.requestEditBuffer(); }
    void sendPatch (bool announce = false);   // announce: say so in the display (the SEND button)
    // True while the patch is only the plain one the soft synth starts from when there is no Rev2
    // to grab from. It is never sent to the Rev2 by itself.
    bool isStandInPatch() const { return standIn.load(); }

    void loadEditBufferDump (const juce::MemoryBlock& dumpNoFraming);
    juce::MemoryBlock getProgram() const;                   // unpacked program data
    void setProgram (const juce::MemoryBlock&, const juce::String& statusText); // also sends it to the Rev2

    // Preset library: every program found in the .syx files of one folder.
    // Auditioning only ever writes the Rev2's edit buffer, never a saved program.
    struct Preset
    {
        juce::String name, source;
        juce::MemoryBlock data;   // unpacked Rev2 program, or
        juce::MemoryBlock raw;    // a Prophet '08 edit buffer dump to pass through
        juce::String bank;        // file path inside the preset folder, without .syx ("From Diva/Diva - Cercle Vol. 1")
        int guessedType = PresetTags::untyped;
        juce::File file;          // the .syx it came from
        int inFile = 1;           // how many presets that file holds
        juce::String tagKey() const { return PresetTags::Store::keyFor (bank, name); }
    };
    const std::vector<Preset>& getPresets() const { return presets; }
    int getCurrentPreset() const { return currentPreset; }
    juce::File getPresetFolder() const;
    void setPresetFolder (const juce::File&);
    void rescanPresets();
    // Copies every saved program (factory and user banks) off the Rev2 into the preset folder.
    void toggleCopyFromSynth();
    bool isCopyingFromSynth() const { return copier.isTimerRunning(); }
    void loadPreset (int index);
    void stepPreset (int delta);   // through the browser's current filter

    // Sound types and favourites (preset browser)
    int presetType (int index) const;              // Tim's own type, else the guess
    bool isFavourite (int index) const;
    void setPresetType (int index, int type);      // -1 = back to the guess
    void setFavourite (int index, bool);
    juce::StringArray getBanks() const;            // every bank, in folder order
    const PresetTags::Filter& getBrowseFilter() const { return browseFilter; }
    void setBrowseFilter (const PresetTags::Filter& f) { browseFilter = f; }
    std::vector<int> filteredPresets() const;      // indices matching the filter
    void loadRandomPreset();                       // from the filtered list
    juce::Result savePresetAs (const juce::String& name, int type);   // into Saved, under a new name
    // Delete: a preset in a file of its own goes to the Trash; one inside a bank file is
    // hidden instead (the bank file is never rewritten) and can be shown again.
    bool isHidden (int index) const;
    bool hasOwnFile (int index) const;
    juce::Result deletePreset (int index);
    void unhidePreset (int index);

    // Writing to the Rev2's own memory (user banks U1 to U4 only; see Rev2SlotJob.h). Every one
    // of these backs up the slots it is about to change into "Rev2 Backups" in the preset folder.
    juce::Result storePresetToSlot (int index, int bank, int slot);
    // Favourites in library order from U1 P001 up, a blank "Init" program in every slot after them.
    juce::Result sendFavouritesToSynth();
    std::vector<Rev2SlotJob::Write> favouritesPlan (juce::String& problem) const;
    juce::File getBackupFolder() const;
    juce::StringArray slotBackups() const;                 // folder names, newest first
    juce::Result restoreBackup (const juce::String& name);
    bool isSlotJobRunning() const { return slotJob.isRunning(); }
    juce::String slotJobText() const { return slotJob.progress(); }
    void stopSlotJob() { slotJob.stop(); }
    // Sending a whole bank is only offered once a single slot has been stored and read back on this computer.
    bool slotWriteProven() const;
    static juce::MemoryBlock initProgram();
    Rev2SlotJob& getSlotJob() { return slotJob; }          // for the tests

    void browserRemember();                        // the sound as the browser opens
    void browserRestore();                         // CANCEL: back to that sound
    juce::Result saveCurrentToFolder();

    // Ports and options (message thread)
    void setPorts (const juce::String& outId, const juce::String& inId);
    Rev2Link& getLink() { return link; }
    juce::String getStatus() const { return status; }

    std::atomic<bool> playFromLogic { true };
    std::atomic<bool> sendOnLoad { true };
    std::atomic<int> midiChannel { 1 };   // Rev2's receive channel, 1-16
    // Knob moves on the synth are picked up while the plugin window is open.
    void setFollowHardware (bool b) { follow = b; updateFollow(); }
    bool getFollowHardware() const   { return follow; }
    void setEditorOpen (bool b)      { editorOpen = b; updateFollow(); }

    // Audio from the Rev2: Logic's side chain (empty device name) or a stereo pair read
    // straight from the audio interface.
    Rev2AudioIn& getAudioIn() { return audioIn; }
    void setAudioInput (const juce::String& deviceName, int firstChannel);
    juce::String getAudioDevice() const { return audioDevice; }
    int getAudioChannel() const { return audioChannel; }

    // PRINT: records what the Rev2 plays while the host transport runs, as a WAV to drag onto a track.
    enum class PrintState { idle, armed, recording, finishing };
    PrintState getPrintState() const { return printState; }
    void togglePrint();                      // arm, or cancel/stop
    juce::File getLastPrint() const { return lastPrint; }

    // CALIBRATE: records the real Rev2 playing a long set of test patches.
    void toggleCalibration (bool extra = false, bool bank = false);
    bool isExtraCalibration() const { return calibrator.isRunning() && calibrator.isExtraRun(); }
    bool isBankCalibration() const { return calibrator.isRunning() && calibrator.isBankRun(); }
    int bankTestCount() const;                     // patches a BANK TEST would play now
    // Why the last CALIBRATE (0), EXTRA TESTS (1) or BANK TEST (2) press didn't start, for the SETUP box.
    juce::String getCalibrationNote (int run) const { return run == calibrationNoteRun ? calibrationNote : juce::String(); }
    void ensurePresets();                          // read the preset folder if it hasn't been read yet
    bool isCalibrating() const { return calibrator.isRunning(); }

    // Where the sound comes from: 0 = automatic (the built-in soft synth when the Rev2
    // isn't connected or the host renders offline), 1 = Rev2 only, 2 = soft synth only.
    std::atomic<int> soundMode { 0 };
    // The sequencer's Play button (soft synth). Not part of a Rev2 program, so it is kept with the plugin.
    std::atomic<bool> seqPlay { false };
    void setSeqPlay (bool shouldPlay);   // the soft synth's sequencer, and the Rev2's own Play button
    std::atomic<bool> softSynthActive { false };

    // Instrument mode: latency in ms, and the measure helper.
    void setLatencyMs (double ms);
    double getLatencyMs() const { return latencyMs; }
    juce::AudioParameterFloat& getVolume() const { return *volumeParam; }
    juce::AudioParameterFloat& getNoise() const { return *noiseParam; }
    void startLatencyMeasure();
    // MATCH: plays one plain note on the Rev2 and sets the soft synth's level and the left/right
    // balance of the Rev2's audio from it. Both are kept for every project on this computer.
    void startMatch();
    float getSoftTrimDb() const { return softTrimDb.load(); }
    float getBalanceDb() const  { return balanceDb.load(); }
    std::atomic<float> inputLevel { 0.0f };

    // A knob or switch moved on the Rev2 itself (public for the tests).
    void hardwareParamMoved (int nrpn, int value);

    // MIDI mapping: right-click a control, MAP, turn a knob on the controller. The map is one
    // controller number (CC) per control, kept for every project on this computer and shared
    // by every Rev2 Link that is open. A "target" names what a CC moves: a patch parameter on
    // one layer, or the VOLUME or NOISE knob.
    static constexpr int midiTargetVolume = 0x4000, midiTargetNoise = 0x4001;
    static int midiTargetFor (const Rev2Params::Def&, int layer);
    static juce::String midiTargetName (int target);
    void startMidiLearn (int target);
    void cancelMidiLearn();
    int getMidiLearnTarget() const { return learnTarget.load(); }
    static int midiCcFor (int target);             // -1 = not mapped
    static int midiMappingCount();
    void clearMidiMapping (int target);
    void clearAllMidiMappings();
    std::atomic<juce::uint32> midiMoves { 0 };     // counts patch values moved by the controller

private:
    static juce::File midiMapFile();
    static void loadMidiMap();
    static void saveMidiMap();
    void applyMappedControllers (juce::MidiBuffer&);   // audio thread
    std::atomic<int> learnTarget { -1 }, learnedCc { -1 };
    std::atomic<int> volumeCc { -1 }, noiseCc { -1 };   // values waiting for the message thread
    struct PendingByte { int offset, value; };
    std::array<PendingByte, 64> pendingBytes {};
    int numPendingBytes = 0;
    bool pendingWholePatch = false;                  // audio thread: a mapped knob without an NRPN moved
    std::atomic<bool> sendWholePatch { false };      // and the message thread sends the patch for it
    juce::MidiBuffer midiScratch;
    // Audio thread: the channel each key is held on at the Rev2 (0 = up), so every note that went
    // out is ended, also when the sound moves to the soft synth or the channel changes.
    std::array<juce::uint8, 128> heldOnRev2 {};
    int numHeldOnRev2 = 0, pedalOnRev2 = 0;       // the pedal: its channel, or 0 when it is up
    juce::MidiBuffer rev2Out;
    void addForRev2 (juce::MidiMessage, int samplePosition, int channel);
    void releaseRev2Notes();
    std::atomic<bool> standIn { false };
    void patchEdited();                            // message thread

    void updateFollow() { link.followHardware = follow.load(); if (editorOpen) activeInstance = this; }
    // The Rev2 Link that last had its window open or played the Rev2 is the one that follows
    // the synth, so two tracks with two patches don't both copy whatever the synth is doing.
    static std::atomic<Rev2LinkProcessor*> activeInstance;
    std::atomic<bool> follow { true }, editorOpen { false };
    void handleAsyncUpdate() override;
    void timerCallback() override;
    void setStatus (const juce::String& s);

    Rev2Link link;
    Rev2AudioIn audioIn;
    Rev2Engine engine;
    Rev2Calibrator calibrator { link };
    std::atomic<bool> calibrating { false };
    juce::HeapBlock<juce::uint8> engineProgram { 2048, true };
    juce::AudioBuffer<float> engineDelay;
    int engineDelayPos = 0;
    juce::String audioDevice;
    int audioChannel = 0;
    std::atomic<bool> audioNeedsOpen { false };
    void openAudioInput();

    mutable juce::CriticalSection stateLock;
    juce::MemoryBlock program;           // unpacked program data
    juce::String outId, inId;
    std::unique_ptr<juce::XmlElement> pendingState;
    bool portsOpened = false;

    struct Copier : juce::Timer
    {
        std::function<void()> onTimeout;
        void timerCallback() override { if (onTimeout) onTimeout(); }
        int index = 0, retries = 0;
        juce::MemoryBlock bank;
        juce::File folder;
    } copier;
    Rev2SlotJob slotJob;
    juce::Result startSlotJob (std::vector<Rev2SlotJob::Write>, const juce::String& what);
    void requestNextProgram();
    void programArrived (const juce::MemoryBlock&);
    std::vector<Preset> presets;
    int currentPreset = -1;
    // A preset's place among those of the same bank and name, so it is found again after a rescan.
    int sameKeyBefore (int index) const;
    int findPreset (const juce::String& key, int sameKeyBefore) const;
    int rememberedPlace = 0;
    PresetTags::Store tags;
    PresetTags::Filter browseFilter;
    juce::MemoryBlock rememberedProgram;
    juce::String rememberedKey;
    bool presetsScanned = false;
    juce::String calibrationNote;
    int calibrationNoteRun = -1;
    juce::Random random;
    std::unique_ptr<juce::PropertiesFile> settings;

    void finishPrint();
    void discardPrint();
    std::atomic<PrintState> printState { PrintState::idle };
    juce::TimeSliceThread printThread { "Rev2 Link print" };
    juce::SpinLock printLock;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> printWriter;
    juce::File printTemp, lastPrint;
    juce::int64 printStartSample = 0, printWritten = 0;
    int printSkip = 0, printBar = 0;
    double printRate = 44100.0;

    juce::String status;
    double latencyMs = 0.0;
    juce::AudioParameterFloat* noiseParam = nullptr;    // soft synth noise floor, dB against the Rev2's own
    juce::AudioParameterFloat* volumeParam = nullptr;   // output volume in dB, owned by the processor
    juce::SmoothedValue<float> volumeGain { 1.0f };
    double sampleRate = 44100.0;

    enum class Measure { idle, armed, waiting };
    enum class Match { idle, settle, hold };
    std::atomic<Match> match { Match::idle };
    std::atomic<bool> matchFinished { false };
    juce::int64 matchCount = 0;
    double matchSumL = 0.0, matchSumR = 0.0;
    juce::int64 matchSamples = 0;
    // Balance: positive lifts the left. The default is what CALIBRATE measured on Tim's Rev2 and
    // interface (the right came back 1.9 dB louder); MATCH replaces it with this computer's value.
    static constexpr float defaultBalanceDb = 1.9f;
    std::atomic<float> softTrimDb { 0.0f }, balanceDb { defaultBalanceDb };
    static juce::File matchFile();
    void loadMatch();
    void saveMatch() const;
    void finishMatch();
    std::atomic<Measure> measure { Measure::idle };
    std::atomic<int> measuredSamples { -1 };
    juce::int64 measureCount = 0;
    std::atomic<bool> measureFinished { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Rev2LinkProcessor)
};
