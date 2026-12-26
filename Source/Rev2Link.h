#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_events/juce_events.h>

// Talks to the Rev2 directly through macOS CoreMIDI, because Logic doesn't let
// plugins send MIDI out to hardware. Port changes happen on the message thread and wait
// for anyone still sending; the audio thread never waits.
class Rev2Link : private juce::MidiInputCallback,
                 private juce::Timer
{
public:
    Rev2Link();
    ~Rev2Link() override;

    // Ports, by device identifier. Empty = pick the first port whose name looks like a Rev2.
    void openPorts (const juce::String& outputId, const juce::String& inputId);
    void closePorts();
    juce::String getOutputId() const   { return outputId; }
    juce::String getInputId() const    { return inputId; }
    juce::String getOutputName() const { return outputName; }
    bool isOutputOpen() const;
    std::atomic<bool> online { false };   // safe to read from the audio thread
    bool isInputOpen() const;

    static juce::String findRev2 (const juce::Array<juce::MidiDeviceInfo>& devices);

    // Patch handling (message thread).
    void requestEditBuffer();
    // announce: say in the display that it was sent, or why it couldn't be.
    void sendEditBuffer (const juce::MemoryBlock& dumpNoFraming, bool announce);
    void sendSysEx (const juce::MemoryBlock& bytesNoFraming);
    // Asks the synth for one saved program (bank 0-3 = U1-U4, 4-7 = F1-F4). Read only.
    void requestProgram (int bank, int program);
    // Called on the message thread with the program dump that was asked for (no F0/F7).
    std::function<void (const juce::MemoryBlock&)> onProgramReceived;

    // While true, knob moves or program changes on the synth trigger a fresh grab.
    std::atomic<bool> followHardware { true };
    // Asked from the MIDI and message threads before following a change made on the synth.
    std::function<bool()> mayFollow;
    // A knob or switch moved on the Rev2 (NRPN number and value), on the message thread.
    std::function<void (int nrpn, int value)> onHardwareParam;
    // The last thing the Rev2 sent, for the SETUP box: what it was, and whether it was followed.
    juce::String describeLastReceived() const;

    // Called on the message thread with a new edit buffer dump (no F0/F7).
    std::function<void (const juce::MemoryBlock&)> onPatchReceived;
    // Called on the message thread when something worth showing happens.
    std::function<void (const juce::String&)> onStatus;
    // Called on the message thread when the Rev2 is found after having been missing (switched on, plugged in).
    std::function<void()> onConnected;

    // Audio thread: send these messages out, starting now, spread across the block.
    void sendBlock (const juce::MidiBuffer& buffer, double sampleRate);
    // Any thread: send one message straight away.
    void sendNow (const juce::MidiMessage& m);
    // Any thread: one parameter as an NRPN, its four messages kept together. The audio thread
    // passes mayWait = false, and gets false back if another thread was in the middle of one.
    bool sendNrpn (int channel, int nrpn, int value, bool mayWait);

    // For the tests: something that stands in for the Rev2's ports.
    std::function<void (const juce::MidiMessage&)> pretendOutput;
    void pretendInput (const juce::MidiMessage& m) { handleIncomingMidiMessage (nullptr, m); }

private:
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    void timerCallback() override;
    void status (const juce::String& s);

    // Held while a message goes out, so the ports aren't closed under it.
    struct PortUse
    {
        explicit PortUse (Rev2Link& l) : link (l) { ++link.portUsers; ok = ! link.portsChanging.load(); }
        ~PortUse() { --link.portUsers; }
        Rev2Link& link;
        bool ok;
    };
    std::atomic<int> portUsers { 0 };
    std::atomic<bool> portsChanging { false };
    void swapPorts (std::unique_ptr<juce::MidiOutput>&, std::unique_ptr<juce::MidiInput>&);
    juce::SpinLock nrpnLock;
    std::unique_ptr<juce::MidiOutput> output;
    std::unique_ptr<juce::MidiInput> input;
    juce::String outputId, inputId, outputName;

    std::atomic<bool> awaitingDump { false }, awaitingProgram { false };
    std::atomic<juce::uint32> lastRequestMs { 0 };
    // What was sent to the synth since the patch was last asked for. A reply that is older than
    // that must not undo it: after a new patch it is dropped, after a knob move asked for again.
    std::atomic<int> patchesSent { 0 }, paramsSent { 0 };
    std::atomic<int> patchesAtRequest { 0 }, paramsAtRequest { 0 };
    std::atomic<juce::uint32> lastParamMs { 0 };
    bool askAgain = false;                          // message thread
    std::atomic<bool> hardwareChanged { false };
    std::atomic<juce::uint32> quietUntilMs { 0 };   // ignore the synth just after we send it a patch
    int nrpnMsb = -1, nrpnLsb = -1, valueMsb = 0;   // MIDI thread only
    bool following() const;
    void noteReceived (int kind, int a, int b, int followed);
    // kind: 0 nothing yet, 1 NRPN, 2 CC, 3 program change, 4 SysEx, 5 note; followed: 1 yes, 0 no.
    std::atomic<int> lastKind { 0 }, lastA { 0 }, lastB { 0 }, lastFollowed { 0 };
    std::atomic<juce::uint32> lastReceivedMs { 0 };
    std::atomic<int> receivedCount { 0 }, clockCount { 0 };
    juce::uint32 lastHardwareMs = 0;
    int ticksSinceScan = 0;
    bool everOpened = false;
    void watchForDevice();
    juce::String inputToOpen();
    juce::String inputTried;                        // the MIDI in that was there but didn't open

    JUCE_DECLARE_WEAK_REFERENCEABLE (Rev2Link)
    JUCE_DECLARE_NON_COPYABLE (Rev2Link)
};
