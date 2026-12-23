#pragma once
#include <juce_events/juce_events.h>

// Writes programs into the Rev2's own memory slots. This is the only code in the plugin
// that changes what is saved on the synth, so it is careful:
//
//  - Only user banks U1 to U4 (bank 0 to 3). The factory banks F1 to F4 are permanent on the
//    Rev2 (User's Guide, "Sound Banks"), and anything aimed at them is refused here anyway.
//  - Every slot that is about to be written is first read off the synth and saved to a
//    backup folder. Nothing is written until that backup is on disk and reads back whole.
//  - A slot that already holds the same program is left alone.
//  - After each write the slot is read back and compared.
//
// It talks to the synth through two callbacks, so the tests can stand a pretend Rev2 in.
class Rev2SlotJob : private juce::Timer
{
public:
    struct Write
    {
        int bank = 0, slot = 0;       // bank 0-3 = U1-U4, slot 0-127
        juce::MemoryBlock data;       // unpacked program, Rev2Params::dataSize bytes
    };

    struct Summary
    {
        bool ok = false;
        int written = 0, unchanged = 0, different = 0;   // different: stored, but some bytes read back changed
        int differentBytes = 0;                          // most bytes that differed in any one slot
        juce::File backup;
        juce::String message;
    };

    std::function<void (int bank, int slot)> request;             // ask the synth for one saved program
    std::function<void (const juce::MemoryBlock&)> send;          // SysEx without F0/F7
    std::function<void (const juce::String&)> onProgress;
    std::function<void (const Summary&)> onFinished;

    int replyTimeoutMs = 1500, settleMs = 300;

    static juce::String slotName (int bank, int slot);            // "U1 P001"
    static juce::MemoryBlock makeProgramDump (int bank, int slot, const juce::MemoryBlock& data);   // no F0/F7

    // Starts with the backup of every slot in `writes` into a new folder inside backupRoot.
    juce::Result start (std::vector<Write> writes, const juce::File& backupRoot, const juce::String& what);
    void stop();
    bool isRunning() const { return phase != Phase::idle; }
    juce::String progress() const { return progressText; }

    // What the timer does when it fires: a write has had time to settle, or a reply is late.
    // Public so the tests can step the job without waiting.
    void timerCallback() override;

    // A program dump from the synth (no F0/F7), on the message thread.
    void received (const juce::MemoryBlock& programDump);

    // Every Rev2 program dump in the .syx files of a backup folder, aimed back at the slot it came from.
    static std::vector<Write> readBackup (const juce::File& folder);

private:
    enum class Phase { idle, backup, settle, verify };
    void askForCurrent();
    void backupDone();
    void writeCurrent();
    void next (bool fromStart = false);
    void finish (bool ok, const juce::String& message);
    void say (const juce::String& s);

    Phase phase = Phase::idle;
    std::vector<Write> writes;
    std::vector<juce::MemoryBlock> before;     // what each slot held, as the raw dump
    std::vector<bool> skip;
    size_t index = 0;
    int retries = 0, attempts = 0;
    juce::File backupRoot;
    juce::String what, progressText;
    Summary summary;
};
