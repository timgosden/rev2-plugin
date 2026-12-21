#include "Rev2AudioIn.h"

Rev2AudioIn::Rev2AudioIn()
{
    juce::AudioDeviceManager().createAudioDeviceTypes (types);
}

Rev2AudioIn::~Rev2AudioIn() { close(); }

std::vector<Rev2AudioIn::Choice> Rev2AudioIn::scan()
{
    std::vector<Choice> choices;
    if (types.isEmpty())
        return choices;

    auto* type = types.getFirst();
    type->scanForDevices();
    for (auto& name : type->getDeviceNames (true))
    {
        int channels = 0;
        if (device != nullptr && name == deviceName)
            channels = device->getInputChannelNames().size();
        else if (std::unique_ptr<juce::AudioIODevice> d { type->createDevice ({}, name) })
            channels = d->getInputChannelNames().size();

        if (channels == 1)
            choices.push_back ({ name, 0, name + " 1" });
        for (int c = 0; c + 1 < channels; c += 2)
            choices.push_back ({ name, c, name + " " + juce::String (c + 1) + "-" + juce::String (c + 2) });
    }
    return choices;
}

juce::String Rev2AudioIn::open (const juce::String& name, int first, double sampleRate)
{
    close();
    if (types.isEmpty())
        return "No audio system found.";

    auto* type = types.getFirst();
    type->scanForDevices();
    if (! type->getDeviceNames (true).contains (name))
        return "Audio input not found: " + name;

    device.reset (type->createDevice ({}, name));
    if (device == nullptr)
        return "Couldn't open " + name;

    const int available = device->getInputChannelNames().size();
    juce::BigInteger ins;
    ins.setRange (juce::jlimit (0, juce::jmax (0, available - 1), first), juce::jmin (2, juce::jmax (1, available - first)), true);

    // Keep the interface's own buffer size. Asking for another could change it for the
    // host as well when the plugin runs inside the host's process.
    int bufferSize = device->getCurrentBufferSizeSamples();
    if (bufferSize <= 0)
        bufferSize = device->getDefaultBufferSize();
    const auto error = device->open (ins, {}, sampleRate, bufferSize);
    if (error.isNotEmpty())
    {
        device.reset();
        return error;
    }

    deviceName = name;
    firstChannel = first;
    fifo.reset();
    primed = false;
    device->start (this);
    active = true;

    if (std::abs (device->getCurrentSampleRate() - sampleRate) > 1.0)
        return name + " is running at " + juce::String (device->getCurrentSampleRate() / 1000.0, 1) + " kHz, not the project's rate.";
    return {};
}

void Rev2AudioIn::close()
{
    active = false;
    if (device != nullptr)
    {
        device->stop();
        device->close();
        device.reset();
    }
    deviceName.clear();
}

void Rev2AudioIn::audioDeviceAboutToStart (juce::AudioIODevice* d)
{
    deviceBlock = d->getCurrentBufferSizeSamples();
}

// Device thread
void Rev2AudioIn::audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n,
                                                    const juce::AudioIODeviceCallbackContext&)
{
    for (int c = 0; c < numOut; ++c)
        if (out[c] != nullptr)
            juce::FloatVectorOperations::clear (out[c], n);

    if (numIn < 1 || in[0] == nullptr || n > fifo.getFreeSpace())
        return; // nobody is reading: drop rather than block

    auto* l = in[0];
    auto* r = numIn > 1 && in[1] != nullptr ? in[1] : in[0];
    const auto scope = fifo.write (n);
    if (scope.blockSize1 > 0)
    {
        juce::FloatVectorOperations::copy (bufL + scope.startIndex1, l, scope.blockSize1);
        juce::FloatVectorOperations::copy (bufR + scope.startIndex1, r, scope.blockSize1);
    }
    if (scope.blockSize2 > 0)
    {
        juce::FloatVectorOperations::copy (bufL + scope.startIndex2, l + scope.blockSize1, scope.blockSize2);
        juce::FloatVectorOperations::copy (bufR + scope.startIndex2, r + scope.blockSize1, scope.blockSize2);
    }
}

// Plugin audio thread
void Rev2AudioIn::read (float* left, float* right, int n)
{
    auto silence = [&]
    {
        juce::FloatVectorOperations::clear (left, n);
        juce::FloatVectorOperations::clear (right, n);
    };

    if (! active || n >= fifoSize / 4)
        return silence();

    // Keep about one host block plus one device block queued: enough to never run dry,
    // small enough to keep the delay short and steady.
    const int target = n + deviceBlock.load();
    int ready = fifo.getNumReady();

    if (! primed)
    {
        if (ready < target)
            return silence();
        primed = true;
    }
    if (ready < n)
    {
        primed = false;
        return silence();
    }
    if (ready > 3 * target)
    {
        fifo.finishedRead (ready - target);
        ready = target;
    }

    const auto scope = fifo.read (n);
    if (scope.blockSize1 > 0)
    {
        juce::FloatVectorOperations::copy (left, bufL + scope.startIndex1, scope.blockSize1);
        juce::FloatVectorOperations::copy (right, bufR + scope.startIndex1, scope.blockSize1);
    }
    if (scope.blockSize2 > 0)
    {
        juce::FloatVectorOperations::copy (left + scope.blockSize1, bufL + scope.startIndex2, scope.blockSize2);
        juce::FloatVectorOperations::copy (right + scope.blockSize1, bufR + scope.startIndex2, scope.blockSize2);
    }
}
