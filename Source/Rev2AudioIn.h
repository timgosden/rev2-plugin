#pragma once
#include <juce_audio_devices/juce_audio_devices.h>

// Reads a stereo pair straight from the audio interface, so the Rev2's audio can
// reach the plugin without Logic's (mono-only) side chain menu. The device thread
// writes into a FIFO and the plugin's audio thread reads from it.
class Rev2AudioIn : private juce::AudioIODeviceCallback
{
public:
    struct Choice
    {
        juce::String device;
        int firstChannel = 0;
        juce::String label;
    };

    Rev2AudioIn();
    ~Rev2AudioIn() override;

    // Message thread
    std::vector<Choice> scan();
    juce::String open (const juce::String& deviceName, int firstChannel, double sampleRate); // returns an error, or empty
    void close();
    bool isOpen() const { return active; }
    juce::String getDeviceName() const { return deviceName; }
    int getFirstChannel() const { return firstChannel; }

    // Audio thread: fills left/right with n samples (silence while the FIFO is filling).
    void read (float* left, float* right, int n);

private:
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const*, int numOut, int n,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override {}

    juce::OwnedArray<juce::AudioIODeviceType> types;
    std::unique_ptr<juce::AudioIODevice> device;
    juce::String deviceName;
    int firstChannel = 0;
    std::atomic<bool> active { false };

    static constexpr int fifoSize = 1 << 16;
    juce::AbstractFifo fifo { fifoSize };
    juce::HeapBlock<float> bufL { fifoSize, true }, bufR { fifoSize, true };
    std::atomic<int> deviceBlock { 128 };
    bool primed = false;

    JUCE_DECLARE_NON_COPYABLE (Rev2AudioIn)
};
