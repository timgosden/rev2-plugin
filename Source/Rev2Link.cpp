#include "Rev2Link.h"
#include "Rev2Patch.h"

Rev2Link::Rev2Link()  { startTimer (100); }
Rev2Link::~Rev2Link() { stopTimer(); closePorts(); }

juce::String Rev2Link::findRev2 (const juce::Array<juce::MidiDeviceInfo>& devices)
{
    for (auto& d : devices)
        if (d.name.containsIgnoreCase ("rev2") || d.name.containsIgnoreCase ("prophet"))
            return d.identifier;
    return {};
}

// Puts new ports in place and hands the old ones back, once nobody is sending on them.
void Rev2Link::swapPorts (std::unique_ptr<juce::MidiOutput>& out, std::unique_ptr<juce::MidiInput>& in)
{
    portsChanging = true;
    while (portUsers.load() > 0)
        juce::Thread::yield();
    std::swap (output, out);
    std::swap (input, in);
    online = output != nullptr;
    portsChanging = false;
}

void Rev2Link::openPorts (const juce::String& wantedOut, const juce::String& wantedIn)
{
    closePorts();
    everOpened = true;

    const auto outs = juce::MidiOutput::getAvailableDevices();
    const auto ins  = juce::MidiInput::getAvailableDevices();

    auto pick = [] (const juce::Array<juce::MidiDeviceInfo>& list, const juce::String& wanted)
    {
        for (auto& d : list)
            if (d.identifier == wanted)
                return d.identifier;
        return findRev2 (list);
    };

    const auto outId = pick (outs, wantedOut);
    const auto inId  = pick (ins, wantedIn);

    std::unique_ptr<juce::MidiOutput> newOut;
    std::unique_ptr<juce::MidiInput> newIn;

    if (outId.isNotEmpty())
        newOut = juce::MidiOutput::openDevice (outId);
    if (inId.isNotEmpty())
        newIn = juce::MidiInput::openDevice (inId, this);

    if (newOut != nullptr)
        newOut->startBackgroundThread(); // needed for timed sendBlockOfMessages
    if (newIn != nullptr)
        newIn->start();

    swapPorts (newOut, newIn);
    outputId = output != nullptr ? outId : wantedOut;
    inputId = input != nullptr ? inId : wantedIn;
    outputName = output != nullptr ? output->getName() : juce::String();
    inputTried = input == nullptr ? inId : juce::String();

    if (output != nullptr)
    {
        // Patches travel as SysEx, which the Rev2 only accepts on the port its global
        // "MIDI Sysex Cable" names. Set that to USB (global NRPN 4104 = 1, user's guide).
        // The Rev2's channel isn't known here, so say it on every channel.
        for (int ch = 1; ch <= 16; ++ch)
        {
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 99, 4104 >> 7));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 98, 4104 & 0x7F));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 6, 0));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 38, 1));
            // Knob moves on the synth reach the plugin as NRPN only if "MIDI Param Send"
            // is NRPN (global NRPN 4101 = 0), so the plugin can follow the hardware live.
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 99, 4101 >> 7));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 98, 4101 & 0x7F));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 6, 0));
            output->sendMessageNow (juce::MidiMessage::controllerEvent (ch, 38, 0));
        }
    }

    if (output == nullptr)
        status ("Rev2 not found. Check the USB cable and pick the port.");
    else if (input == nullptr)
        status ("Connected to " + outputName + " (send only, no MIDI in)");
    else
        status ("Connected to " + outputName);
}

void Rev2Link::closePorts()
{
    std::unique_ptr<juce::MidiOutput> oldOut;
    std::unique_ptr<juce::MidiInput> oldIn;
    swapPorts (oldOut, oldIn);
    if (oldIn != nullptr)
        oldIn->stop();
    if (oldOut != nullptr)
        oldOut->stopBackgroundThread();
}

bool Rev2Link::isOutputOpen() const { return output != nullptr || pretendOutput; }
bool Rev2Link::isInputOpen() const  { return input != nullptr || pretendOutput; }

void Rev2Link::requestEditBuffer()
{
    if (! isOutputOpen()) { status ("Can't grab: Rev2 isn't connected."); return; }
    if (! isInputOpen())  { status ("Can't grab: no MIDI coming back from the Rev2."); return; }

    awaitingDump = true;
    askAgain = false;
    patchesAtRequest = patchesSent.load();
    paramsAtRequest = paramsSent.load();
    lastRequestMs = juce::Time::getMillisecondCounter();
    const auto req = Rev2Patch::editBufferRequest();
    sendNow (juce::MidiMessage::createSysExMessage (req.getData(), (int) req.getSize()));
}

void Rev2Link::sendEditBuffer (const juce::MemoryBlock& dump, bool announce)
{
    const auto say = [this, announce] (const char* text) { if (announce) status (text); };
    if (! isOutputOpen()) { say ("Can't send: Rev2 isn't connected."); return; }
    if (dump.isEmpty())   { say ("No patch stored yet. Press Grab first."); return; }

    ++patchesSent;
    sendNow (juce::MidiMessage::createSysExMessage (dump.getData(), (int) dump.getSize()));
    say ("Patch sent to the Rev2");
}

void Rev2Link::sendSysEx (const juce::MemoryBlock& bytes)
{
    if (isOutputOpen() && ! bytes.isEmpty())
    {
        quietUntilMs = juce::Time::getMillisecondCounter() + 600;
        if (bytes.getSize() > 100 && bytes[2] == (char) Rev2Patch::editBufferDump)
            ++patchesSent;
        sendNow (juce::MidiMessage::createSysExMessage (bytes.getData(), (int) bytes.getSize()));
    }
}

void Rev2Link::noteReceived (int kind, int a, int b, int followed)
{
    lastKind = kind; lastA = a; lastB = b; lastFollowed = followed;
    lastReceivedMs = juce::Time::getMillisecondCounter();
    ++receivedCount;
}

juce::String Rev2Link::describeLastReceived() const
{
    if (input == nullptr)
        return "FROM REV2: no MIDI in open. Pick the Rev2 under MIDI IN.";
    const int kind = lastKind.load();
    if (kind == 0 && clockCount.load() > 0)
        return "FROM REV2: only MIDI clock so far. Turn a knob; if this stays, on the synth check GLOBAL > MIDI Out Select (USB or MIDI+USB) and MIDI Param Send (NRPN).";
    if (kind == 0)
        return "FROM REV2: nothing yet. Turn a knob on the synth. If this never changes, on the synth check GLOBAL > MIDI Out Select (USB or MIDI+USB) and MIDI Param Send (NRPN).";
    juce::String what;
    switch (kind)
    {
        case 1:  what = "NRPN " + juce::String (lastA.load()) + " = " + juce::String (lastB.load()); break;
        case 2:  what = "CC " + juce::String (lastA.load()) + " = " + juce::String (lastB.load())
                        + (lastA.load() < 96 ? " (knobs are sending CC: set GLOBAL > MIDI Param Send to NRPN)" : ""); break;
        case 3:  what = "program change " + juce::String (lastA.load() + 1); break;
        case 4:  what = "SysEx, " + juce::String (lastA.load()) + " bytes"; break;
        default: what = "note " + juce::String (lastA.load()); break;
    }
    const auto ago = (juce::Time::getMillisecondCounter() - lastReceivedMs.load()) / 1000.0;
    juce::String result = "FROM REV2: " + what + ", " + juce::String (ago, 1) + " s ago, " + juce::String (receivedCount.load()) + " messages";
    if (kind <= 3)
        result << (lastFollowed.load() == 1 ? ". Followed." : ". Not followed (FOLLOW off, another Rev2 Link track is following, or a test is running).");
    return result;
}

bool Rev2Link::following() const
{
    return followHardware && (! mayFollow || mayFollow())
        && (int) (juce::Time::getMillisecondCounter() - quietUntilMs.load()) >= 0;
}

void Rev2Link::sendBlock (const juce::MidiBuffer& buffer, double sampleRate)
{
    if (buffer.isEmpty())
        return;

    const PortUse use (*this);
    if (! use.ok)
        return;
    if (output != nullptr)
        output->sendBlockOfMessages (buffer, juce::Time::getMillisecondCounterHiRes(), sampleRate);
    else if (pretendOutput)
        for (const auto meta : buffer)
            pretendOutput (meta.getMessage());
}

void Rev2Link::sendNow (const juce::MidiMessage& m)
{
    const PortUse use (*this);
    if (! use.ok)
        return;
    if (output != nullptr)
        output->sendMessageNow (m);
    else if (pretendOutput)
        pretendOutput (m);
}

// NRPN: 99/98 select the parameter, 6/38 carry the 14-bit value. Two of these mixed up, or one
// with a message missing, would set some other parameter on the synth.
bool Rev2Link::sendNrpn (int channel, int nrpn, int value, bool mayWait)
{
    if (mayWait)
        nrpnLock.enter();
    else if (! nrpnLock.tryEnter())
        return false;
    ++paramsSent;
    lastParamMs = juce::Time::getMillisecondCounter();
    sendNow (juce::MidiMessage::controllerEvent (channel, 99, (nrpn >> 7) & 0x7F));
    sendNow (juce::MidiMessage::controllerEvent (channel, 98, nrpn & 0x7F));
    sendNow (juce::MidiMessage::controllerEvent (channel, 6, (value >> 7) & 0x7F));
    sendNow (juce::MidiMessage::controllerEvent (channel, 38, value & 0x7F));
    nrpnLock.exit();
    return true;
}

void Rev2Link::requestProgram (int bank, int program)
{
    const juce::uint8 bytes[] = { Rev2Patch::manufacturerId, Rev2Patch::deviceId, 0x05,
                                  (juce::uint8) (bank & 7), (juce::uint8) (program & 127) };
    awaitingProgram = true;
    sendSysEx (juce::MemoryBlock (bytes, sizeof (bytes)));
}

// MIDI input thread.
void Rev2Link::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
{
    if (m.isMidiClock() || m.isActiveSense())
    {
        ++clockCount;
        return;
    }

    if (m.isSysEx())
    {
        auto* d = m.getSysExData();
        const int n = m.getSysExDataSize();
        noteReceived (4, n, 0, 0);

        if (Rev2Patch::isProgramDump (d, n) && awaitingProgram.exchange (false))
        {
            juce::MessageManager::callAsync ([weak = juce::WeakReference<Rev2Link> (this), raw = juce::MemoryBlock (d, (size_t) n)]
            {
                if (auto* self = weak.get())
                    if (self->onProgramReceived)
                        self->onProgramReceived (raw);
            });
            return;
        }

        juce::MemoryBlock dump;
        if (Rev2Patch::isEditBufferDump (d, n))
            dump.append (d, (size_t) n);
        else if (Rev2Patch::isProgramDump (d, n))
            dump = Rev2Patch::programDumpToEditBuffer (d, n);

        // Only take dumps this instance asked for, so two plugins on two tracks don't swap patches.
        if (dump.isEmpty() || ! awaitingDump.exchange (false))
            return;

        juce::MessageManager::callAsync ([weak = juce::WeakReference<Rev2Link> (this), dump]
        {
            if (auto* self = weak.get())
            {
                // Something newer went out while this was on its way (see patchesSent).
                if (self->patchesSent.load() != self->patchesAtRequest.load())
                    return;
                if (self->paramsSent.load() != self->paramsAtRequest.load())
                {
                    self->askAgain = true;
                    return;
                }
                if (self->onPatchReceived)
                    self->onPatchReceived (dump);
            }
        });
        return;
    }

    // Knob turns arrive as NRPN (CC 99/98/6/38) or CCs; program changes when a new sound is picked.
    // Playing controls (wheels, pedals, sustain, all notes off) are not patch changes.
    if (m.isController())
    {
        const int cc = m.getControllerNumber(), v = m.getControllerValue();
        if (cc == 1 || cc == 2 || cc == 4 || cc == 11 || (cc >= 64 && cc <= 67) || cc >= 120)
        {
            noteReceived (2, cc, v, 0);
            return;
        }
        const bool follow = following();

        if (cc == 99 || cc == 98 || cc == 6)
        {
            if (cc == 99) nrpnMsb = v;
            if (cc == 98) nrpnLsb = v;
            if (cc == 6)  valueMsb = v;
            if (follow)
                hardwareChanged = true;
            return;
        }
        const bool isNrpn = cc == 38 && nrpnMsb >= 0 && nrpnLsb >= 0;
        const int nrpn = (nrpnMsb << 7) | nrpnLsb, value = (valueMsb << 7) | v;
        if (isNrpn)
            noteReceived (1, nrpn, value, follow ? 1 : 0);
        else
            noteReceived (2, cc, v, follow ? 1 : 0);
        if (! follow)
            return;
        if (isNrpn)
        {
            juce::MessageManager::callAsync ([weak = juce::WeakReference<Rev2Link> (this), nrpn, value]
            {
                if (auto* self = weak.get())
                    if (self->onHardwareParam && self->following())
                        self->onHardwareParam (nrpn, value);
            });
        }
        hardwareChanged = true;   // read the whole patch back once the knobs settle
        return;
    }
    if (m.isProgramChange())
    {
        const bool follow = following();
        noteReceived (3, m.getProgramChangeNumber(), 0, follow ? 1 : 0);
        if (follow)
            hardwareChanged = true;
    }
    else if (m.isNoteOn())
        noteReceived (5, m.getNoteNumber(), 0, 0);
}

// A MIDI in to use that is there now and hasn't already refused to open.
juce::String Rev2Link::inputToOpen()
{
    const auto ins = juce::MidiInput::getAvailableDevices();
    auto id = findRev2 (ins);
    for (auto& d : ins)
        if (d.identifier == inputId)
            id = inputId;
    if (id.isEmpty())
        inputTried.clear();
    return id == inputTried ? juce::String() : id;
}

// Notices the Rev2 being switched on, plugged in or unplugged, so the plugin moves between
// the hardware and the soft synth by itself.
void Rev2Link::watchForDevice()
{
    if (! everOpened)
        return; // the owner hasn't asked for a connection yet

    const auto outs = juce::MidiOutput::getAvailableDevices();
    if (output == nullptr)
    {
        bool present = findRev2 (outs).isNotEmpty();
        for (auto& d : outs)
            present = present || (outputId.isNotEmpty() && d.identifier == outputId);
        if (present)
        {
            openPorts (outputId, inputId);
            if (output != nullptr && onConnected)
                onConnected();
        }
    }
    else if (input == nullptr && inputToOpen().isNotEmpty())
    {
        // Its MIDI in can turn up a moment after its MIDI out.
        openPorts (outputId, inputId);
    }
    else
    {
        bool present = false;
        for (auto& d : outs)
            present = present || d.identifier == outputId;
        if (! present)
        {
            const auto wantedOut = outputId, wantedIn = inputId;
            closePorts();
            outputId = wantedOut;
            inputId = wantedIn;
            status ("The Rev2 has gone. Playing the soft synth until it is back.");
        }
    }
}

void Rev2Link::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounter();

    if (++ticksSinceScan >= 20)   // every two seconds
    {
        ticksSinceScan = 0;
        watchForDevice();
    }

    // Grab again once the knobs have been still for 400 ms.
    if (hardwareChanged.exchange (false))
        lastHardwareMs = now;
    else if (lastHardwareMs != 0 && now - lastHardwareMs > 300)
    {
        lastHardwareMs = 0;
        if (following() && isOutputOpen() && isInputOpen() && ! awaitingDump)
            requestEditBuffer();
    }
    if (askAgain && ! awaitingDump && now - lastParamMs.load() > 300 && isOutputOpen() && isInputOpen())
        requestEditBuffer();

    if (awaitingDump && now - lastRequestMs.load() > 2000)
    {
        awaitingDump = false;
        status ("No reply from the Rev2. On the synth, set Globals > MIDI SysEx to USB.");
    }
}

void Rev2Link::status (const juce::String& s)
{
    juce::MessageManager::callAsync ([weak = juce::WeakReference<Rev2Link> (this), s]
    {
        if (auto* self = weak.get())
            if (self->onStatus)
                self->onStatus (s);
    });
}
