#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Rev2Patch.h"

Rev2LinkProcessor::Rev2LinkProcessor()
    : AudioProcessor (BusesProperties()
                        .withInput ("Rev2 Audio In", juce::AudioChannelSet::stereo(), true)
                        .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    loadMatch();
    loadMidiMap();
    // Output volume for whatever the plugin is passing on: the Rev2's audio or the soft synth.
    // A host parameter, so Logic can automate it.
    addParameter (volumeParam = new juce::AudioParameterFloat (juce::ParameterID { "volume", 1 }, "Volume",
                                                               juce::NormalisableRange<float> (-60.0f, 12.0f, 0.1f, 2.0f), 0.0f,
                                                               juce::AudioParameterFloatAttributes().withLabel ("dB")));
    // The soft synth's noise floor. 0 dB is the Rev2's own idle noise as measured on Tim's
    // unit (about -92 dBFS); the bottom of the knob is none at all.
    addParameter (noiseParam = new juce::AudioParameterFloat (juce::ParameterID { "noise", 1 }, "Noise",
                                                              juce::NormalisableRange<float> (-40.0f, 40.0f, 0.5f), 0.0f,
                                                              juce::AudioParameterFloatAttributes().withLabel ("dB")));

    link.onPatchReceived = [this] (const juce::MemoryBlock& dump)
    {
        loadEditBufferDump (dump);
        setStatus ("Grabbed: " + getPatchName());
    };
    link.onStatus = [this] (const juce::String& s) { setStatus (s); };
    link.mayFollow = [this]
    {
        return (editorOpen.load() || activeInstance.load() == this)
            && ! calibrating.load() && ! calibrator.isRunning() && ! slotJob.isRunning()
            && measure.load() == Measure::idle && match.load() == Match::idle;
    };
    link.onHardwareParam = [this] (int nrpn, int value) { hardwareParamMoved (nrpn, value); };
    {
        Rev2LinkProcessor* none = nullptr;
        activeInstance.compare_exchange_strong (none, this);
    }
    link.onConnected = [this]
    {
        // The Rev2 is back: give it the sound this project holds.
        outId = link.getOutputId();
        inId = link.getInputId();
        if (standIn)
            grab();
        else if (sendOnLoad && hasPatch())
            sendPatch();
    };
    calibrator.onStatus = [this] (const juce::String& s) { setStatus (s); };
    calibrator.onFinished = [this] { calibrating = false; setFollowHardware (getFollowHardware()); };

    juce::PropertiesFile::Options o;
    o.applicationName = "Rev2 Link";
    o.filenameSuffix = ".settings";
    o.folderName = "Rev2 Link";
    o.osxLibrarySubFolder = "Application Support";
    settings = std::make_unique<juce::PropertiesFile> (o);

    triggerAsyncUpdate(); // open the ports on the message thread
}

Rev2LinkProcessor::~Rev2LinkProcessor()
{
    cancelPendingUpdate();
    stopTimer();
    calibrator.onStatus = nullptr;
    calibrator.onFinished = nullptr;
    calibrator.stop();
    slotJob.onFinished = nullptr;
    slotJob.onProgress = nullptr;
    slotJob.stop();
    // Notes still held on the Rev2 would hang there.
    for (int note = 0; note < 128; ++note)
        if (const int ch = heldOnRev2[(size_t) note]; ch > 0)
            link.sendNow (juce::MidiMessage::noteOff (ch, note));
    if (pedalOnRev2 > 0)
        link.sendNow (juce::MidiMessage::controllerEvent (pedalOnRev2, 64, 0));
    link.onProgramReceived = nullptr;
    discardPrint();
    printThread.stopThread (2000);
    link.onPatchReceived = nullptr;
    link.mayFollow = nullptr;
    link.onHardwareParam = nullptr;
    {
        Rev2LinkProcessor* self = this;
        activeInstance.compare_exchange_strong (self, nullptr);
    }
    link.onStatus = nullptr;
    link.onConnected = nullptr;
}

//==============================================================================
bool Rev2LinkProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

    const auto in = layouts.getMainInputChannelSet();
    return in.isDisabled() || in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo();
}

void Rev2LinkProcessor::prepareToPlay (double sr, int)
{
    volumeGain.reset (sr, 0.02);
    volumeGain.setCurrentAndTargetValue (volumeParam->get() <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (volumeParam->get()));
    if (audioDevice.isNotEmpty() && (std::abs (sr - sampleRate) > 1.0 || ! audioIn.isOpen()))
    {
        audioNeedsOpen = true;
        triggerAsyncUpdate();
    }
    sampleRate = sr;
    engine.prepare (sr);
    engine.seedRandom (juce::Random::getSystemRandom().nextInt64());   // two instances must not hiss and drift in step
    engineDelay.setSize (2, (int) (sr * 0.25) + 1);
    engineDelay.clear();
    engineDelayPos = 0;
    midiScratch.ensureSize (4096);
    rev2Out.ensureSize (4096);
    setLatencySamples (juce::roundToInt (latencyMs * sampleRate / 1000.0));
}

// Adds a message to what goes to the Rev2 this block, keeping count of what is held there.
void Rev2LinkProcessor::addForRev2 (juce::MidiMessage m, int samplePosition, int channel)
{
    if (m.getChannel() > 0)
        m.setChannel (channel);
    if (m.isNoteOn())
    {
        auto& held = heldOnRev2[(size_t) m.getNoteNumber()];
        numHeldOnRev2 += held == 0 ? 1 : 0;
        held = (juce::uint8) channel;
    }
    else if (m.isNoteOff())
    {
        auto& held = heldOnRev2[(size_t) m.getNoteNumber()];
        numHeldOnRev2 -= held > 0 ? 1 : 0;
        held = 0;
    }
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        heldOnRev2.fill (0);
        numHeldOnRev2 = 0;
    }
    else if (m.isControllerOfType (64))
        pedalOnRev2 = m.getControllerValue() >= 64 ? channel : 0;
    rev2Out.addEvent (m, samplePosition);
}

void Rev2LinkProcessor::releaseRev2Notes()
{
    if (numHeldOnRev2 == 0 && pedalOnRev2 == 0)
        return;
    rev2Out.clear();
    for (int note = 0; note < 128; ++note)
        if (const int ch = heldOnRev2[(size_t) note]; ch > 0)
            rev2Out.addEvent (juce::MidiMessage::noteOff (ch, note), 0);
    if (pedalOnRev2 > 0)
        rev2Out.addEvent (juce::MidiMessage::controllerEvent (pedalOnRev2, 64, 0), 0);
    heldOnRev2.fill (0);
    numHeldOnRev2 = pedalOnRev2 = 0;
    link.sendBlock (rev2Out, sampleRate);
}

void Rev2LinkProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    releaseRev2Notes();
    AudioProcessor::processBlockBypassed (buffer, midi);
}

void Rev2LinkProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples();
    const int inChannels = getTotalNumInputChannels();
    const int outChannels = getTotalNumOutputChannels();

    // Controller knobs that are mapped to a control move it here, and go no further.
    applyMappedControllers (midi);

    // The input bus is Logic's side chain: the Rev2's audio coming back in.
    // In JUCE the input and output share channels, so stereo in passes straight through.
    const int mode = soundMode.load();
    const bool useEngine = outChannels >= 2 && ! calibrating && (mode == 2 || (mode == 0 && (! link.online || isNonRealtime())));
    if (useEngine != softSynthActive.load())
    {
        softSynthActive = useEngine;
        engine.reset();
        engineDelay.clear();     // what was left in it belongs to the last time the soft synth played
        if (useEngine)
            releaseRev2Notes();  // their note offs will go to the soft synth
        triggerAsyncUpdate();
    }

    if (useEngine)
    {
        {
            const juce::ScopedTryLock sl (stateLock);
            if (sl.isLocked() && program.getSize() >= (size_t) Rev2Params::dataSize)
                std::memcpy (engineProgram, program.getData(), (size_t) Rev2Params::dataSize);
        }
        engine.setProgram (engineProgram, Rev2Params::dataSize);
        if (auto* ph = getPlayHead())
            if (const auto pos = ph->getPosition())
            {
                const auto beats = pos->getPpqPosition();
                engine.setTempo (pos->getBpm().orFallback (0.0), pos->getIsPlaying() && beats ? std::optional<double> (*beats) : std::nullopt);
            }
        engine.setSequencerPlaying (seqPlay.load());
        engine.setNoiseFloor (noiseParam->get() <= -39.9f ? 0.0f : juce::Decibels::decibelsToGain (noiseParam->get()));
        engine.render (buffer, midi, n);
        if (const float trim = softTrimDb.load(); std::abs (trim) > 0.01f)
            buffer.applyGain (0, n, juce::Decibels::decibelsToGain (trim));

        // The host expects this plugin's audio to arrive late by the reported latency.
        // (less the engine's own half-band filter delay, which is part of the same total)
        const int delay = juce::jlimit (0, engineDelay.getNumSamples() - 1, getLatencySamples() - engine.getLatencySamples());
        if (delay > 0)
        {
            const int size = engineDelay.getNumSamples();
            for (int i = 0; i < n; ++i)
            {
                const int readPos = (engineDelayPos + size - delay) % size;
                for (int c = 0; c < 2; ++c)
                {
                    engineDelay.setSample (c, engineDelayPos, buffer.getSample (c, i));
                    buffer.setSample (c, i, engineDelay.getSample (c, readPos));
                }
                engineDelayPos = (engineDelayPos + 1) % size;
            }
        }
    }
    else if (audioIn.isOpen() && outChannels >= 2)
        audioIn.read (buffer.getWritePointer (0), buffer.getWritePointer (1), n);
    else if (inChannels == 0)
        buffer.clear();
    else if (inChannels == 1 && outChannels > 1)
        buffer.copyFrom (1, 0, buffer, 0, 0, n);

    if (calibrating && outChannels >= 2)
        calibrator.process (buffer.getReadPointer (0), buffer.getReadPointer (1), n);

    // MATCH listens to the Rev2 as it arrives; after that its two sides are evened out.
    if (! useEngine && outChannels >= 2)
    {
        if (match == Match::hold)
        {
            const float* l = buffer.getReadPointer (0);
            const float* r = buffer.getReadPointer (1);
            for (int i = 0; i < n; ++i)
            {
                const auto t = matchCount + i;
                if (t >= (juce::int64) (0.3 * sampleRate) && t < (juce::int64) (1.3 * sampleRate))
                {
                    matchSumL += (double) l[i] * l[i];
                    matchSumR += (double) r[i] * r[i];
                    ++matchSamples;
                }
            }
        }
        if (const float balance = balanceDb.load(); ! calibrating && std::abs (balance) > 0.01f)
        {
            buffer.applyGain (0, 0, n, juce::Decibels::decibelsToGain (0.5f * balance));
            buffer.applyGain (1, 0, n, juce::Decibels::decibelsToGain (-0.5f * balance));
        }
    }

    float peak = 0.0f;
    for (int ch = 0; ch < outChannels; ++ch)
        peak = juce::jmax (peak, buffer.getMagnitude (ch, 0, n));
    inputLevel = juce::jmax (peak, inputLevel.load() * 0.9f);

    // PRINT: start with the transport, stop with the transport.
    if (const auto state = printState.load(); state == PrintState::armed || state == PrintState::recording)
    {
        bool playing = false;
        juce::int64 timeInSamples = 0;
        int bar = 0;
        if (auto* ph = getPlayHead())
            if (const auto pos = ph->getPosition())
            {
                playing = pos->getIsPlaying();
                timeInSamples = pos->getTimeInSamples().orFallback (0);
                if (const auto ppq = pos->getPpqPosition())
                {
                    const auto sig = pos->getTimeSignature().orFallback (juce::AudioPlayHead::TimeSignature { 4, 4 });
                    const double beatsPerBar = 4.0 * sig.numerator / juce::jmax (1, sig.denominator);
                    bar = (int) std::floor (*ppq / beatsPerBar + 1.0e-6) + 1;
                }
            }

        if (state == PrintState::armed && playing)
        {
            printStartSample = timeInSamples;
            printBar = bar;
            printSkip = getLatencySamples(); // the Rev2's audio arrives this much late
            printWritten = 0;
            auto expected = PrintState::armed;      // unless it was cancelled just now
            printState.compare_exchange_strong (expected, PrintState::recording);
        }

        if (printState == PrintState::recording)
        {
            if (! playing)
            {
                auto expected = PrintState::recording;   // unless STOP has already finished it
                if (printState.compare_exchange_strong (expected, PrintState::finishing))
                    triggerAsyncUpdate();
            }
            else
            {
                const juce::SpinLock::ScopedTryLockType sl (printLock);
                if (sl.isLocked() && printWriter != nullptr && outChannels >= 2)
                {
                    const int skip = juce::jmin (printSkip, n);
                    printSkip -= skip;
                    if (n > skip)
                    {
                        const float* channels[] = { buffer.getReadPointer (0, skip), buffer.getReadPointer (1, skip) };
                        printWriter->write (channels, n - skip);
                        printWritten += n - skip;
                    }
                }
            }
        }
    }

    // Latency measuring: play a note, count samples until the Rev2's audio shows up.
    const int ch = juce::jlimit (1, 16, midiChannel.load());
    if (useEngine && measure != Measure::idle)
        measure = Measure::idle;
    if (match == Match::settle)
    {
        matchCount += n;
        if (matchCount > (juce::int64) (0.5 * sampleRate))
        {
            link.sendNow (juce::MidiMessage::noteOn (ch, 60, (juce::uint8) 100));
            matchCount = 0;
            match = Match::hold;
        }
    }
    else if (match == Match::hold)
    {
        matchCount += n;
        if (matchCount > (juce::int64) (1.4 * sampleRate))
        {
            link.sendNow (juce::MidiMessage::noteOff (ch, 60));
            match = Match::idle;
            matchFinished = true;
            triggerAsyncUpdate();
        }
    }
    if (measure == Measure::armed)
    {
        link.sendNow (juce::MidiMessage::noteOn (ch, 60, (juce::uint8) 110));
        measureCount = n;   // this block's input was in before the note left: the answer starts with the next one
        measure = Measure::waiting;
    }
    else if (measure == Measure::waiting)
    {
        for (int i = 0; i < n; ++i)
        {
            float s = 0.0f;
            for (int c = 0; c < outChannels; ++c)
                s = juce::jmax (s, std::abs (buffer.getSample (c, i)));
            if (s > 0.01f)
            {
                measuredSamples = (int) (measureCount + i);
                break;
            }
        }
        measureCount += n;
        if (measuredSamples >= 0 || measureCount > (juce::int64) sampleRate)
        {
            link.sendNow (juce::MidiMessage::noteOff (ch, 60));
            measure = Measure::idle;
            measureFinished = true;
            triggerAsyncUpdate();
        }
    }

    // Play the Rev2 from the Logic track. Notes held on another channel than the one set now end first.
    bool channelMoved = pedalOnRev2 > 0 && pedalOnRev2 != ch;
    if (numHeldOnRev2 > 0)
        for (const auto held : heldOnRev2)
            channelMoved = channelMoved || (held > 0 && held != ch);
    if (channelMoved)
        releaseRev2Notes();
    if (playFromLogic && ! useEngine && ! calibrating && measure == Measure::idle && match == Match::idle && ! midi.isEmpty())
    {
        rev2Out.clear();
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if (m.isNoteOn())
                activeInstance.store (this, std::memory_order_relaxed);
            if (! m.isSysEx())
                addForRev2 (m, meta.samplePosition, ch);
        }
        link.sendBlock (rev2Out, sampleRate);
    }
    else if (! useEngine && ! midi.isEmpty())
    {
        // Not passing notes on right now (measuring, calibrating or PLAY off), but a note
        // that is already sounding on the Rev2 must still be allowed to end.
        rev2Out.clear();
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if (m.isNoteOff() || m.isAllNotesOff() || m.isAllSoundOff() || (m.isController() && m.getControllerNumber() == 64 && m.getControllerValue() < 64))
                addForRev2 (m, meta.samplePosition, ch);
        }
        link.sendBlock (rev2Out, sampleRate);
    }
    midi.clear();

    // Output volume, last of all, so PRINT, CALIBRATE and the latency measurement see the
    // level that came in. The bottom of the knob is silence.
    const float db = volumeParam->get();
    volumeGain.setTargetValue (db <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain (db));
    if (volumeGain.isSmoothing() || std::abs (volumeGain.getTargetValue() - 1.0f) > 1.0e-6f)
    {
        for (int i = 0; i < n; ++i)
        {
            const float g = volumeGain.getNextValue();
            for (int c = 0; c < outChannels; ++c)
                buffer.getWritePointer (c)[i] *= g;
        }
    }
}

//==============================================================================
void Rev2LinkProcessor::handleAsyncUpdate()
{
    std::unique_ptr<juce::XmlElement> state;
    {
        const juce::ScopedLock sl (stateLock);
        state = std::move (pendingState);
    }

    if (state != nullptr)
    {
        const auto newOut = state->getStringAttribute ("out");
        const auto newIn = state->getStringAttribute ("in");
        if (! portsOpened || newOut != outId || newIn != inId)
        {
            outId = newOut;
            inId = newIn;
            link.openPorts (outId, inId);
            portsOpened = true;
        }
        const auto newDevice = state->getStringAttribute ("audioDevice");
        const auto newChannel = state->getIntAttribute ("audioChannel", 0);
        if (newDevice != audioDevice || newChannel != audioChannel || (newDevice.isNotEmpty() && ! audioIn.isOpen()))
        {
            audioDevice = newDevice;
            audioChannel = newChannel;
            openAudioInput();
        }
        if (sendOnLoad && hasPatch() && ! standIn)
            sendPatch();
        sendChangeMessage();
    }
    else if (! portsOpened)
    {
        link.openPorts (outId, inId);
        portsOpened = true;
    }

    // The soft synth with no patch at all is silent and its knobs do nothing, so it starts from a
    // plain one. A patch grabbed from the Rev2 or loaded later takes its place.
    if (softSynthActive.load() && ! hasPatch())
    {
        {
            const juce::ScopedLock sl (stateLock);
            program = initProgram();
        }
        standIn = true;
        status = "A plain patch to start from. PRESETS has more.";
    }

    if (const int cc = learnedCc.exchange (-1); cc >= 0)
    {
        saveMidiMap();
        for (int target : { midiCcFor (midiTargetVolume) == cc ? midiTargetVolume : -1, midiCcFor (midiTargetNoise) == cc ? midiTargetNoise : -1 })
            if (target >= 0)
                status = midiTargetName (target) + " is mapped to CC " + juce::String (cc);
        for (int i = 0; i < (int) Rev2Params::all().size(); ++i)
            for (int layer = 0; layer < 2; ++layer)
                if (midiCcFor (i | (layer << 12)) == cc)
                    status = midiTargetName (i | (layer << 12)) + " is mapped to CC " + juce::String (cc);
    }
    if (sendWholePatch.exchange (false))
        sendPatch();
    if (const int v = volumeCc.exchange (-1); v >= 0)
        volumeParam->setValueNotifyingHost ((float) v / 127.0f);
    if (const int v = noiseCc.exchange (-1); v >= 0)
        noiseParam->setValueNotifyingHost ((float) v / 127.0f);

    if (printState == PrintState::finishing)
        finishPrint();
    sendChangeMessage(); // the display shows whether the soft synth is playing

    if (audioNeedsOpen.exchange (false))
        openAudioInput();

    if (matchFinished.exchange (false))
        finishMatch();

    if (measureFinished.exchange (false))
    {
        const int s = measuredSamples.exchange (-1);
        if (s < 0)
            setStatus ("Measure failed: no sound came back. Check the audio input and the patch.");
        else
        {
            setLatencyMs (s * 1000.0 / sampleRate);
            setStatus ("Measured latency: " + juce::String (latencyMs, 1) + " ms");
        }
    }
}

void Rev2LinkProcessor::setStatus (const juce::String& s)
{
    status = s;
    sendChangeMessage();
}

void Rev2LinkProcessor::setPorts (const juce::String& o, const juce::String& i)
{
    outId = o;
    inId = i;
    link.openPorts (outId, inId);
    portsOpened = true;
}

void Rev2LinkProcessor::setAudioInput (const juce::String& deviceName, int firstChannel)
{
    audioDevice = deviceName;
    audioChannel = firstChannel;
    openAudioInput();
}

void Rev2LinkProcessor::openAudioInput()
{
    if (audioDevice.isEmpty())
    {
        audioIn.close();
        setStatus ("Audio in: Logic side chain");
        return;
    }
    const auto error = audioIn.open (audioDevice, audioChannel, sampleRate);
    setStatus (error.isNotEmpty() ? error
                                  : "Audio in: " + audioDevice + " " + juce::String (audioChannel + 1) + "-" + juce::String (audioChannel + 2));
}

//==============================================================================
int Rev2LinkProcessor::bankTestCount() const
{
    int n = 0;
    for (int i : filteredPresets())
        if (presets[(size_t) i].data.getSize() > 0)
            ++n;
    return juce::jmin (300, n);
}

void Rev2LinkProcessor::toggleCalibration (bool extra, bool bank)
{
    if (calibrator.isRunning())
    {
        calibrator.stop();
        return;
    }
    // Why a run won't start goes in the SETUP box too: the box covers the display's status line.
    calibrationNote.clear();
    calibrationNoteRun = bank ? 2 : extra ? 1 : 0;
    const auto refuse = [this] (const juce::String& why)
    {
        calibrationNote = why;
        setStatus (why);
    };
    if (slotJob.isRunning())
    {
        refuse ("Still writing to the Rev2. Try again when that has finished.");
        return;
    }
    if (copier.isTimerRunning())
    {
        refuse ("Still copying programs from the Rev2. Try again when that has finished.");
        return;
    }
    if (getTotalNumInputChannels() == 0 && ! audioIn.isOpen())
    {
        refuse ("Pick the Rev2's audio input in SETUP first.");
        return;
    }
    std::vector<std::pair<juce::String, juce::MemoryBlock>> list;
    if (bank)
    {
        // The browser's list as it is filtered now (bank, type, favourites, search), up to 300.
        // The folder is otherwise only read when PRESETS opens, so read it here if that hasn't happened.
        ensurePresets();
        for (int i : filteredPresets())
            if (presets[(size_t) i].data.getSize() > 0 && list.size() < 300)
                list.emplace_back (presets[(size_t) i].name, presets[(size_t) i].data);
        if (list.empty())
        {
            refuse (presets.empty() ? "No presets found. Open PRESETS and choose a folder of .syx files first."
                                    : "Nothing to play: the PRESETS list is empty with the search and filters it has on.");
            return;
        }
    }
    else if (extra)
    {
        // EXTRA TESTS plays some factory patches from the preset list by name, those that are there.
        ensurePresets();
        for (auto& name : Rev2Calibrator::extraPatchNames())
            for (auto& p : presets)
                if (p.data.getSize() > 0 && p.name.trim().equalsIgnoreCase (name))
                {
                    list.emplace_back (p.name.trim(), p.data);
                    break;
                }
    }
    link.followHardware = false; // the test patches shouldn't be grabbed back
    calibrating = true;
    calibrator.setBank (std::move (list));   // empty for CALIBRATE
    const auto error = calibrator.start (getProgram(), sampleRate, juce::jlimit (1, 16, midiChannel.load()),
                                         bank ? Rev2Calibrator::Run::bank : extra ? Rev2Calibrator::Run::extra : Rev2Calibrator::Run::full);
    if (error.isNotEmpty())
    {
        calibrating = false;
        setFollowHardware (getFollowHardware());
        refuse (error);
    }
}

//==============================================================================
void Rev2LinkProcessor::togglePrint()
{
    const auto state = printState.load();
    if (state == PrintState::recording)
    {
        auto expected = PrintState::recording;       // the transport may stop at the same moment
        if (printState.compare_exchange_strong (expected, PrintState::finishing))
            finishPrint();
        return;
    }
    if (state == PrintState::armed)
    {
        discardPrint();
        setStatus ("Print cancelled");
        return;
    }
    if (state != PrintState::idle)
        return;

    const auto folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Rev2 Link Prints");
    if (! folder.createDirectory())
    {
        setStatus ("Couldn't create " + folder.getFullPathName());
        return;
    }

    printTemp = folder.getNonexistentChildFile (".recording", ".wav", false);
    auto stream = printTemp.createOutputStream();
    if (stream == nullptr)
    {
        setStatus ("Couldn't write to " + folder.getFullPathName());
        return;
    }

    printRate = sampleRate;
    std::unique_ptr<juce::AudioFormatWriter> writer (juce::WavAudioFormat().createWriterFor (stream.get(), printRate, 2, 24, {}, 0));
    if (writer == nullptr)
    {
        setStatus ("Couldn't start the recording.");
        return;
    }
    stream.release(); // the writer owns it now

    if (! printThread.isThreadRunning())
        printThread.startThread();
    {
        const juce::SpinLock::ScopedLockType sl (printLock);
        printWriter = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (writer.release(), printThread, 1 << 16);
    }
    printState = PrintState::armed;
    setStatus ("Print armed. Press play in Logic, stop when done.");
}

void Rev2LinkProcessor::discardPrint()
{
    printState = PrintState::idle;
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
    {
        const juce::SpinLock::ScopedLockType sl (printLock);
        old = std::move (printWriter);
    }
    old.reset();
    if (printTemp.existsAsFile())
        printTemp.deleteFile();
    printTemp = juce::File();
}

void Rev2LinkProcessor::finishPrint()
{
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
    {
        const juce::SpinLock::ScopedLockType sl (printLock);
        old = std::move (printWriter);
    }
    old.reset(); // flushes to disk
    printState = PrintState::idle;

    const auto temp = printTemp;
    printTemp = juce::File();
    if (printWritten <= 0 || ! temp.existsAsFile())
    {
        temp.deleteFile();
        setStatus ("Nothing was printed.");
        return;
    }

    auto name = juce::File::createLegalFileName (getPatchName().isNotEmpty() ? getPatchName() : "Rev2");
    if (printBar > 0)
        name << " bar " << printBar;
    const auto file = temp.getParentDirectory().getNonexistentChildFile (name, ".wav", false);

    // Rewrite with a Broadcast Wave time stamp, so the DAW can also place it by its recorded position.
    // Logic counts from 01:00:00:00 at the project start by default.
    bool ok = false;
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (temp.createInputStream().release(), true));
        auto out = file.createOutputStream();
        if (reader != nullptr && out != nullptr)
        {
            const auto timeRef = printStartSample + (juce::int64) (3600.0 * printRate);
            const auto meta = juce::WavAudioFormat::createBWAVMetadata ("Rev2 Link print", "Rev2 Link", {}, juce::Time::getCurrentTime(), timeRef, {});
            std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (out.get(), printRate, 2, 24, meta, 0));
            if (writer != nullptr)
            {
                out.release();
                ok = writer->writeFromAudioReader (*reader, 0, reader->lengthInSamples);
            }
        }
    }

    if (ok)
        temp.deleteFile();
    else
        temp.moveFileTo (file);

    lastPrint = file;
    setStatus ("Printed " + file.getFileName() + ". Drag TAKE onto a track" + (printBar > 0 ? " at bar " + juce::String (printBar) : juce::String()) + ".");
}

void Rev2LinkProcessor::setLatencyMs (double ms)
{
    latencyMs = juce::jlimit (0.0, 200.0, ms);
    setLatencySamples (juce::roundToInt (latencyMs * sampleRate / 1000.0));
    sendChangeMessage();
}

void Rev2LinkProcessor::startLatencyMeasure()
{
    if (getTotalNumInputChannels() == 0 && ! audioIn.isOpen())
    {
        setStatus ("Pick the Rev2's audio input in SETUP first.");
        return;
    }
    if (calibrating || match != Match::idle || measure != Measure::idle)
        return;
    if (! link.isOutputOpen() || softSynthActive.load())
    {
        setStatus ("MEASURE needs the Rev2 connected and SOUND set to AUTO or REV2.");
        return;
    }
    measuredSamples = -1;
    measure = Measure::armed;
    setStatus ("Measuring... (play nothing for a second)");
}

//==============================================================================
juce::File Rev2LinkProcessor::matchFile()
{
    return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
#if JUCE_MAC
             .getChildFile ("Application Support")
#endif
             .getChildFile ("Norcoast Audio").getChildFile ("Rev2 Link").getChildFile ("match.xml");
}

void Rev2LinkProcessor::loadMatch()
{
    if (const auto xml = juce::parseXML (matchFile()))
    {
        softTrimDb = juce::jlimit (-12.0f, 12.0f, (float) xml->getDoubleAttribute ("softTrimDb", 0.0));
        balanceDb = juce::jlimit (-6.0f, 6.0f, (float) xml->getDoubleAttribute ("balanceDb", (double) defaultBalanceDb));
    }
}

void Rev2LinkProcessor::saveMatch() const
{
    juce::XmlElement xml ("Rev2LinkMatch");
    xml.setAttribute ("softTrimDb", (double) softTrimDb.load());
    xml.setAttribute ("balanceDb", (double) balanceDb.load());
    const auto file = matchFile();
    file.getParentDirectory().createDirectory();
    xml.writeTo (file);
}

void Rev2LinkProcessor::startMatch()
{
    if (calibrating || match != Match::idle || measure != Measure::idle)
        return;
    if (! link.isOutputOpen() || softSynthActive.load())
    {
        setStatus ("MATCH needs the Rev2 connected and SOUND set to AUTO or REV2.");
        return;
    }
    if (getTotalNumInputChannels() == 0 && ! audioIn.isOpen())
    {
        setStatus ("Pick the Rev2's audio input in SETUP first.");
        return;
    }
    juce::MemoryBlock current;
    {
        const juce::ScopedLock sl (stateLock);
        current = program;
    }
    if (current.getSize() < (size_t) Rev2Params::dataSize)
    {
        setStatus ("Press GRAB first, so the current patch can be put back afterwards.");
        return;
    }
    const auto plain = Rev2Calibrator::plainProgram (current);
    link.sendSysEx (Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (plain.getData()), (int) plain.getSize()));
    matchSumL = matchSumR = 0.0;
    matchSamples = 0;
    matchCount = 0;
    match = Match::settle;
    setStatus ("Matching... (play nothing for two seconds)");
}

void Rev2LinkProcessor::finishMatch()
{
    sendPatch();   // the patch that was there before
    if (matchSamples < 1000)
    {
        setStatus ("MATCH failed: no audio was processed.");
        return;
    }
    const double left = std::sqrt (matchSumL / (double) matchSamples), right = std::sqrt (matchSumR / (double) matchSamples);
    if (left < 1.0e-4 || right < 1.0e-4)
    {
        setStatus ("MATCH failed: one or both sides of the Rev2's audio were silent. Check the audio input.");
        return;
    }

    // The same plain note through the soft synth, measured over the same second.
    juce::MemoryBlock current;
    {
        const juce::ScopedLock sl (stateLock);
        current = program;
    }
    const auto plain = Rev2Calibrator::plainProgram (current);
    Rev2Engine reference;
    reference.prepare (sampleRate);
    reference.setProgram (static_cast<const juce::uint8*> (plain.getData()), Rev2Params::dataSize);
    const int block = 512, lag = reference.getLatencySamples();
    juce::AudioBuffer<float> buffer (2, block);
    double sum = 0.0;
    juce::int64 counted = 0;
    for (juce::int64 pos = 0; pos < (juce::int64) (1.4 * sampleRate) + lag; pos += block)
    {
        juce::MidiBuffer midi;
        if (pos == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
        buffer.clear();
        reference.render (buffer, midi, block);
        for (int i = 0; i < block; ++i)
        {
            const auto t = pos + i - lag;
            if (t >= (juce::int64) (0.3 * sampleRate) && t < (juce::int64) (1.3 * sampleRate))
            {
                sum += 0.5 * ((double) buffer.getSample (0, i) * buffer.getSample (0, i) + (double) buffer.getSample (1, i) * buffer.getSample (1, i));
                ++counted;
            }
        }
    }
    const double soft = std::sqrt (sum / (double) juce::jmax ((juce::int64) 1, counted));
    if (soft < 1.0e-6)
    {
        setStatus ("MATCH failed: the soft synth gave no sound to compare with.");
        return;
    }

    balanceDb = juce::jlimit (-6.0f, 6.0f, (float) juce::Decibels::gainToDecibels (right / left));
    softTrimDb = juce::jlimit (-12.0f, 12.0f, (float) juce::Decibels::gainToDecibels (std::sqrt (left * right) / soft));
    saveMatch();
    setStatus ("Matched: soft synth " + juce::String (softTrimDb.load() >= 0.0f ? "+" : "") + juce::String (softTrimDb.load(), 1)
                   + " dB, Rev2 balance " + juce::String (std::abs (balanceDb.load()), 1) + " dB to the " + (balanceDb.load() >= 0.0f ? "left" : "right"));
}

//==============================================================================
void Rev2LinkProcessor::loadEditBufferDump (const juce::MemoryBlock& dump)
{
    auto* d = static_cast<const juce::uint8*> (dump.getData());
    const int size = (int) dump.getSize();
    if (! Rev2Patch::isEditBufferDump (d, size))
        return;

    auto data = Rev2Patch::unpack (d + 3, size - 3);
    if ((int) data.getSize() < Rev2Params::dataSize)
        return;

    {
        const juce::ScopedLock sl (stateLock);
        program = std::move (data);
    }
    patchEdited();
    sendChangeMessage();
}

// The patch is Tim's now, and not only the one a new plugin starts from. Hosts that ask to
// save are told there is something to save.
void Rev2LinkProcessor::patchEdited()
{
    standIn = false;
    updateHostDisplay (ChangeDetails().withNonParameterStateChanged (true));
}

juce::MemoryBlock Rev2LinkProcessor::getProgram() const
{
    const juce::ScopedLock sl (stateLock);
    return program;
}

void Rev2LinkProcessor::setProgram (const juce::MemoryBlock& data, const juce::String& statusText)
{
    if ((int) data.getSize() < Rev2Params::dataSize)
        return;
    {
        const juce::ScopedLock sl (stateLock);
        program = data;
    }
    patchEdited();
    sendPatch();
    setStatus (statusText);
}

bool Rev2LinkProcessor::hasPatch() const
{
    const juce::ScopedLock sl (stateLock);
    return program.getSize() >= (size_t) Rev2Params::dataSize;
}

juce::String Rev2LinkProcessor::getPatchName() const
{
    const juce::ScopedLock sl (stateLock);
    if (program.getSize() < (size_t) Rev2Params::dataSize)
        return {};
    juce::String name;
    for (int i = 0; i < Rev2Params::nameLength; ++i)
    {
        const auto c = (juce::juce_wchar) (juce::uint8) program[Rev2Params::nameOffset + i];
        name += (c >= 32 && c < 127) ? c : (juce::juce_wchar) ' ';
    }
    return name.trim();
}

int Rev2LinkProcessor::getValue (const Rev2Params::Def& def, int layer) const
{
    const juce::ScopedLock sl (stateLock);
    const int off = def.offset + (layer == 1 && ! def.global ? Rev2Params::layerBOffset : 0);
    if (program.getSize() < (size_t) Rev2Params::dataSize)
        return def.min;
    return juce::jlimit (def.min, def.max, (int) (juce::uint8) program[off]);
}

std::atomic<Rev2LinkProcessor*> Rev2LinkProcessor::activeInstance { nullptr };

// A knob or switch was moved on the Rev2 itself: show it straight away. The whole patch is
// read back a moment later anyway, which also catches anything not sent as NRPN.
void Rev2LinkProcessor::hardwareParamMoved (int nrpn, int value)
{
    const bool layerB = nrpn >= Rev2Params::layerBNrpn && nrpn < 2 * Rev2Params::layerBNrpn;
    const int base = layerB ? nrpn - Rev2Params::layerBNrpn : nrpn;
    for (auto& def : Rev2Params::all())
    {
        if (def.nrpn < 0 || def.nrpn != base || (layerB && def.global))
            continue;
        const int offset = def.offset + (layerB ? Rev2Params::layerBOffset : 0);
        {
            const juce::ScopedLock sl (stateLock);
            if (program.getSize() < (size_t) Rev2Params::dataSize || offset >= Rev2Params::dataSize)
                return;
            program[offset] = (char) juce::jlimit (def.min, def.max, value);
        }
        sendChangeMessage();
        return;
    }
}

void Rev2LinkProcessor::setValue (const Rev2Params::Def& def, int layer, int value)
{
    value = juce::jlimit (def.min, def.max, value);
    const bool b = layer == 1 && ! def.global;
    {
        const juce::ScopedLock sl (stateLock);
        if (program.getSize() >= (size_t) Rev2Params::dataSize)
            program[def.offset + (b ? Rev2Params::layerBOffset : 0)] = (char) value;
    }
    patchEdited();

    if (def.nrpn < 0)
    {
        sendPatch();
        return;
    }

    // NRPN: 99/98 select the parameter, 6/38 carry the 14-bit value.
    const int nrpn = def.nrpn + (b ? Rev2Params::layerBNrpn : 0);
    const int ch = juce::jlimit (1, 16, midiChannel.load());
    link.sendNrpn (ch, nrpn, value, true);
}

void Rev2LinkProcessor::setSeqPlay (bool shouldPlay)
{
    seqPlay = shouldPlay;
    // NRPN 1088 is the Rev2's sequencer Play/Stop (user's guide, Control NRPN Data).
    const int ch = juce::jlimit (1, 16, midiChannel.load());
    link.sendNrpn (ch, 1088, shouldPlay ? 1 : 0, true);
}

void Rev2LinkProcessor::sendPatch (bool announce)
{
    juce::MemoryBlock dump;
    {
        const juce::ScopedLock sl (stateLock);
        if (program.getSize() >= (size_t) Rev2Params::dataSize)
            dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (program.getData()), (int) program.getSize());
    }
    link.sendEditBuffer (dump, announce);
}

//==============================================================================
static juce::String readName (const juce::MemoryBlock& data, int offset, int length)
{
    juce::String name;
    for (int i = 0; i < length && offset + i < (int) data.getSize(); ++i)
    {
        const auto c = (juce::juce_wchar) (juce::uint8) data[offset + i];
        name += (c >= 32 && c < 127) ? c : (juce::juce_wchar) ' ';
    }
    return name.trim();
}

static void parseSyxFile (const juce::File& file, std::vector<Rev2LinkProcessor::Preset>& out)
{
    if (file.getSize() > 16 * 1024 * 1024)
        return;

    juce::MemoryBlock mb;
    if (! file.loadFileAsData (mb))
        return;

    constexpr juce::uint8 prophet08 = 0x23;
    auto* bytes = static_cast<const juce::uint8*> (mb.getData());
    const int size = (int) mb.getSize();
    const auto source = file.getFileNameWithoutExtension();

    for (int i = 0; i < size; ++i)
    {
        if (bytes[i] != 0xF0)
            continue;
        int end = i + 1;
        while (end < size && bytes[end] != 0xF7)
            ++end;
        if (end >= size)
            break;

        auto* d = bytes + i + 1;      // without F0
        const int n = end - i - 1;    // without F7
        i = end;

        if (n < 100 || d[0] != Rev2Patch::manufacturerId)
            continue;
        const int header = d[2] == Rev2Patch::programDump ? 5 : d[2] == Rev2Patch::editBufferDump ? 3 : 0;
        if (header == 0)
            continue;

        Rev2LinkProcessor::Preset p;
        p.source = source;
        p.file = file;
        const auto data = Rev2Patch::unpack (d + header, n - header);

        if (d[1] == Rev2Patch::deviceId && (int) data.getSize() >= Rev2Params::dataSize)
        {
            p.data = data;
            p.name = readName (data, Rev2Params::nameOffset, Rev2Params::nameLength);
        }
        else if (d[1] == prophet08 && data.getSize() >= 200)
        {
            // The Rev2 reads Prophet '08 programs itself. Pass it through as an edit buffer dump.
            const juce::uint8 head[] = { Rev2Patch::manufacturerId, prophet08, Rev2Patch::editBufferDump };
            p.raw.append (head, sizeof (head));
            p.raw.append (d + header, (size_t) (n - header));
            p.name = readName (data, 184, 16);
            p.source = source + " (P08)";
            // For the soft synth and the panel, a translation into the Rev2's own layout.
            p.data = Rev2Patch::fromProphet08 (static_cast<const juce::uint8*> (data.getData()), (int) data.getSize());
        }
        else
            continue;

        if (p.name.isEmpty())
            p.name = "(no name)";
        out.push_back (std::move (p));
    }
}

juce::File Rev2LinkProcessor::getPresetFolder() const
{
    const auto path = settings->getValue ("presetFolder");
    if (path.isNotEmpty())
        return juce::File (path);
    // Until a folder is chosen, presets live in Music > Rev2 Link Presets.
    const auto folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Rev2 Link Presets");
    folder.createDirectory();
    return folder;
}

void Rev2LinkProcessor::setPresetFolder (const juce::File& folder)
{
    settings->reload();     // another Rev2 Link may have saved something since
    settings->setValue ("presetFolder", folder.getFullPathName());
    settings->saveIfNeeded();
    rescanPresets();
}

// A guess from the patch when the name says nothing: arp on, slow attack, or a short
// decay with no sustain.
static int guessTypeFromProgram (const juce::MemoryBlock& data)
{
    if ((int) data.getSize() < Rev2Params::dataSize)
        return PresetTags::untyped;
    auto at = [&data] (const char* id)
    {
        auto* d = Rev2Params::find (id);
        return d != nullptr ? (int) static_cast<const juce::uint8*> (data.getData())[d->offset] : 0;
    };
    if (at ("arp") != 0)                                  return PresetTags::arp;
    if (at ("aenvattack") >= 45)                          return PresetTags::pad;
    if (at ("aenvsustain") < 8 && at ("aenvdecay") < 75)  return PresetTags::pluck;
    return PresetTags::untyped;
}

void Rev2LinkProcessor::ensurePresets()
{
    if (! presetsScanned)
        rescanPresets();
}

int Rev2LinkProcessor::sameKeyBefore (int index) const
{
    int n = 0;
    if (juce::isPositiveAndBelow (index, (int) presets.size()))
        for (int i = 0; i < index; ++i)
            n += presets[(size_t) i].name == presets[(size_t) index].name && presets[(size_t) i].bank == presets[(size_t) index].bank ? 1 : 0;
    return n;
}

int Rev2LinkProcessor::findPreset (const juce::String& key, int place) const
{
    int found = -1;
    if (key.isNotEmpty())
        for (int i = 0; i < (int) presets.size(); ++i)
            if (presets[(size_t) i].tagKey() == key)
            {
                found = i;
                if (--place < 0)
                    break;
            }
    return found;
}

void Rev2LinkProcessor::rescanPresets()
{
    presetsScanned = true;
    settings->reload();     // another Rev2 Link may have chosen a different folder
    // Keep the preset being played selected if it's still there.
    const auto currentKey = juce::isPositiveAndBelow (currentPreset, (int) presets.size()) ? presets[(size_t) currentPreset].tagKey() : juce::String();
    const int currentPlace = sameKeyBefore (currentPreset);
    presets.clear();
    currentPreset = -1;
    const auto folder = getPresetFolder();
    tags.load (folder);
    if (folder.isDirectory())
    {
        auto files = folder.findChildFiles (juce::File::findFiles, true, "*.syx");
        PresetTags::sortFiles (files, folder);
        for (auto& f : files)
        {
            // Backups of the synth's own slots are kept beside the presets but aren't presets.
            if (f.isAChildOf (getBackupFolder()))
                continue;
            const auto first = presets.size();
            parseSyxFile (f, presets);
            const auto bank = PresetTags::bankName (f, folder);
            for (auto i = first; i < presets.size(); ++i)
            {
                auto& p = presets[i];
                p.bank = bank;
                p.inFile = (int) (presets.size() - first);
                p.guessedType = PresetTags::guessFromName (p.name);
                if (p.guessedType == PresetTags::untyped)
                    p.guessedType = guessTypeFromProgram (p.data);
            }
        }
    }
    currentPreset = findPreset (currentKey, currentPlace);
    sendChangeMessage();
}

int Rev2LinkProcessor::presetType (int index) const
{
    if (! juce::isPositiveAndBelow (index, (int) presets.size()))
        return PresetTags::untyped;
    const auto& p = presets[(size_t) index];
    const auto own = tags.typeFor (p.tagKey());
    return own >= 0 ? own : p.guessedType;
}

bool Rev2LinkProcessor::isFavourite (int index) const
{
    return juce::isPositiveAndBelow (index, (int) presets.size()) && tags.isFavourite (presets[(size_t) index].tagKey());
}

void Rev2LinkProcessor::setPresetType (int index, int type)
{
    if (juce::isPositiveAndBelow (index, (int) presets.size()))
        tags.setType (presets[(size_t) index].tagKey(), type == presets[(size_t) index].guessedType ? -1 : type);
}

void Rev2LinkProcessor::setFavourite (int index, bool on)
{
    if (juce::isPositiveAndBelow (index, (int) presets.size()))
        tags.setFavourite (presets[(size_t) index].tagKey(), on);
}

juce::StringArray Rev2LinkProcessor::getBanks() const { return PresetTags::banks (presets); }

//==============================================================================
bool Rev2LinkProcessor::isHidden (int index) const
{
    return juce::isPositiveAndBelow (index, (int) presets.size()) && tags.isHidden (presets[(size_t) index].tagKey());
}

bool Rev2LinkProcessor::hasOwnFile (int index) const
{
    return juce::isPositiveAndBelow (index, (int) presets.size()) && presets[(size_t) index].inFile == 1;
}

juce::Result Rev2LinkProcessor::deletePreset (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) presets.size()))
        return juce::Result::fail ("Pick a preset first.");
    const auto p = presets[(size_t) index];
    if (p.inFile == 1)
    {
        if (! p.file.existsAsFile() || ! p.file.isAChildOf (getPresetFolder()))
            return juce::Result::fail ("Couldn't find " + p.file.getFileName());
        if (! p.file.moveToTrash())
            return juce::Result::fail ("Couldn't move " + p.file.getFileName() + " to the Trash.");
        tags.forget (p.tagKey());
        rescanPresets();
        setStatus ("Moved to the Trash: " + p.name);
    }
    else
    {
        tags.setHidden (p.tagKey(), true);
        setStatus ("Hidden: " + p.name + " (MENU > Show hidden presets brings it back)");
    }
    return juce::Result::ok();
}

void Rev2LinkProcessor::unhidePreset (int index)
{
    if (juce::isPositiveAndBelow (index, (int) presets.size()))
    {
        tags.setHidden (presets[(size_t) index].tagKey(), false);
        sendChangeMessage();
    }
}

//==============================================================================
// Writing to the Rev2's saved programs.
juce::MemoryBlock Rev2LinkProcessor::initProgram()
{
    auto data = Rev2Calibrator::plainProgram (juce::MemoryBlock ((size_t) Rev2Params::dataSize, true));
    static const char name[] = "Init                ";
    for (int layer = 0; layer < 2; ++layer)
    {
        for (int i = 0; i < Rev2Params::nameLength; ++i)
            data[(size_t) (Rev2Params::nameOffset + layer * Rev2Params::layerBOffset + i)] = name[i];
        if (auto* d = Rev2Params::find ("seqmode"))
            data[(size_t) (d->offset + layer * Rev2Params::layerBOffset)] = (char) d->min;
        // Poly, which waits for Play: a Gated sequencer gates every held note, set up or not.
        if (auto* d = Rev2Params::find ("seqtype"))
            data[(size_t) (d->offset + layer * Rev2Params::layerBOffset)] = 1;
    }
    return data;
}

juce::File Rev2LinkProcessor::getBackupFolder() const { return getPresetFolder().getChildFile ("Rev2 Backups"); }

bool Rev2LinkProcessor::slotWriteProven() const { return settings->getBoolValue ("slotWriteProven", false); }

juce::StringArray Rev2LinkProcessor::slotBackups() const
{
    juce::StringArray names;
    for (auto& f : getBackupFolder().findChildFiles (juce::File::findDirectories, false))
        if (f.getNumberOfChildFiles (juce::File::findFiles, "*.syx") > 0)
            names.add (f.getFileName());
    names.sort (true);
    std::reverse (names.begin(), names.end());   // the names are dates, so this is newest first
    return names;
}

juce::Result Rev2LinkProcessor::startSlotJob (std::vector<Rev2SlotJob::Write> writes, const juce::String& what)
{
    if (! link.isOutputOpen() || ! link.isInputOpen())
        return juce::Result::fail ("Connect the Rev2 first (SETUP): it needs MIDI both ways.");
    if (calibrator.isRunning())
        return juce::Result::fail ("A test is running. Try again when it has finished.");
    if (copier.isTimerRunning())
        return juce::Result::fail ("Still copying programs from the Rev2. Try again when that has finished.");
    if (printState != PrintState::idle)
        return juce::Result::fail ("PRINT is on. Try again when it has finished.");
    if (writes.size() > 1 && ! slotWriteProven())
        return juce::Result::fail ("Store one preset to one slot first (right-click a preset), to check your Rev2 takes it.");
    if (! getPresetFolder().isDirectory() || ! getBackupFolder().createDirectory())
        return juce::Result::fail ("Couldn't create the Rev2 Backups folder.");

    const bool single = writes.size() == 1;
    slotJob.request = [this] (int bank, int slot) { link.requestProgram (bank, slot); };
    slotJob.send = [this] (const juce::MemoryBlock& bytes) { link.sendSysEx (bytes); };
    slotJob.onProgress = [this] (const juce::String& s) { setStatus (s); };
    slotJob.onFinished = [this, single] (const Rev2SlotJob::Summary& summary)
    {
        if (summary.ok && single && summary.written + summary.unchanged == 1)
        {
            settings->reload();
            settings->setValue ("slotWriteProven", true);
            settings->saveIfNeeded();
        }
        if (hasPatch() && ! standIn)
            sendPatch();    // the synth goes back to playing what the panel shows
        setStatus (summary.message);
    };
    link.onProgramReceived = [this] (const juce::MemoryBlock& raw) { slotJob.received (raw); };
    return slotJob.start (std::move (writes), getBackupFolder(), what);
}

juce::Result Rev2LinkProcessor::storePresetToSlot (int index, int bank, int slot)
{
    if (! juce::isPositiveAndBelow (index, (int) presets.size()))
        return juce::Result::fail ("Pick a preset first.");
    const auto& p = presets[(size_t) index];
    if ((int) p.data.getSize() < Rev2Params::dataSize)
        return juce::Result::fail ("That one isn't a whole Rev2 program.");
    std::vector<Rev2SlotJob::Write> writes (1);
    writes[0].bank = bank;
    writes[0].slot = slot;
    writes[0].data = p.data;
    return startSlotJob (std::move (writes), p.name + " to " + Rev2SlotJob::slotName (bank, slot));
}

std::vector<Rev2SlotJob::Write> Rev2LinkProcessor::favouritesPlan (juce::String& problem) const
{
    std::vector<Rev2SlotJob::Write> writes;
    for (int i = 0; i < (int) presets.size(); ++i)
    {
        const auto& p = presets[(size_t) i];
        if (! isFavourite (i) || isHidden (i) || (int) p.data.getSize() < Rev2Params::dataSize)
            continue;
        Rev2SlotJob::Write w;
        w.bank = (int) writes.size() / 128;
        w.slot = (int) writes.size() % 128;
        w.data = p.data;
        writes.push_back (std::move (w));
    }
    if (writes.empty())
    {
        problem = "No favourites yet. Star the presets you want on the Rev2 first.";
        return {};
    }
    if (writes.size() > 512)
    {
        problem = "You have " + juce::String ((int) writes.size()) + " favourites and the Rev2 holds 512. Unstar some first.";
        return {};
    }
    const auto blank = initProgram();
    while (writes.size() < 512)
    {
        Rev2SlotJob::Write w;
        w.bank = (int) writes.size() / 128;
        w.slot = (int) writes.size() % 128;
        w.data = blank;
        writes.push_back (std::move (w));
    }
    return writes;
}

juce::Result Rev2LinkProcessor::sendFavouritesToSynth()
{
    ensurePresets();
    juce::String problem;
    auto writes = favouritesPlan (problem);
    if (writes.empty())
        return juce::Result::fail (problem);
    return startSlotJob (std::move (writes), "Favourites sent to the Rev2");
}

juce::Result Rev2LinkProcessor::restoreBackup (const juce::String& name)
{
    const auto folder = getBackupFolder().getChildFile (name);
    if (name.isEmpty() || ! folder.isDirectory())
        return juce::Result::fail ("Couldn't find that backup.");
    auto writes = Rev2SlotJob::readBackup (folder);
    if (writes.empty())
        return juce::Result::fail ("That backup has no Rev2 programs in it.");
    return startSlotJob (std::move (writes), "Backup " + name + " restored");
}

std::vector<int> Rev2LinkProcessor::filteredPresets() const
{
    return PresetTags::filter (presets, browseFilter, [this] (int i) { return presetType (i); }, [this] (int i) { return isFavourite (i); },
                               [this] (int i) { return isHidden (i); });
}

void Rev2LinkProcessor::loadRandomPreset()
{
    ensurePresets();
    const auto rows = filteredPresets();
    if (rows.empty())
        return;
    auto pick = rows[(size_t) random.nextInt ((int) rows.size())];
    if (pick == currentPreset && rows.size() > 1)
        pick = rows[(size_t) random.nextInt ((int) rows.size())];
    loadPreset (pick);
}

void Rev2LinkProcessor::loadPreset (int index)
{
    if (! juce::isPositiveAndBelow (index, (int) presets.size()))
        return;

    currentPreset = index;
    const auto& p = presets[(size_t) index];
    if (p.raw.isEmpty())
    {
        {
            const juce::ScopedLock sl (stateLock);
            program = p.data;
        }
        patchEdited();
        sendPatch();
        setStatus ("Auditioning: " + p.name);
    }
    else
    {
        if (! p.data.isEmpty())
        {
            const juce::ScopedLock sl (stateLock);
            program = p.data;
        }
        patchEdited();
        link.sendSysEx (p.raw);
        if (link.isOutputOpen() && link.isInputOpen())
            startTimer (350); // then read back what the Rev2 made of it
        setStatus ("Auditioning Prophet '08 patch: " + p.name);
    }
}

void Rev2LinkProcessor::timerCallback()
{
    stopTimer();
    link.requestEditBuffer();
}

void Rev2LinkProcessor::stepPreset (int delta)
{
    ensurePresets();   // the arrows work before PRESETS has been opened
    if (presets.empty())
    {
        setStatus ("No presets yet. Open PRESETS and choose a folder of .syx files.");
        return;
    }
    // Step through what the browser shows; if the filter hides everything, through all of them.
    loadPreset (PresetTags::step (filteredPresets(), (int) presets.size(), currentPreset, delta));
}

//==============================================================================
// COPY FROM SYNTH: asks for the 1024 saved programs one at a time. Nothing is written to the synth.
void Rev2LinkProcessor::toggleCopyFromSynth()
{
    if (copier.isTimerRunning())
    {
        copier.stopTimer();
        rescanPresets();
        setStatus ("Copy stopped");
        return;
    }
    if (! link.isOutputOpen() || ! link.isInputOpen())
    {
        setStatus ("Connect the Rev2 first (SETUP).");
        return;
    }
    if (slotJob.isRunning())
    {
        setStatus ("Still writing to the Rev2. Try again when that has finished.");
        return;
    }
    if (calibrator.isRunning())
    {
        setStatus ("A test is running. Try again when it has finished.");
        return;
    }
    if (! getPresetFolder().isDirectory())
    {
        const auto folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Rev2 Link Presets");
        if (! folder.createDirectory())
        {
            setStatus ("Couldn't create " + folder.getFullPathName());
            return;
        }
        setPresetFolder (folder);
    }
    copier.folder = getPresetFolder().getChildFile ("From Synth");
    if (! copier.folder.createDirectory())
    {
        setStatus ("Couldn't create the From Synth folder.");
        return;
    }
    copier.index = 0;
    copier.retries = 0;
    copier.bank.reset();
    copier.onTimeout = [this]
    {
        if (++copier.retries <= 2)
        {
            requestNextProgram();
            return;
        }
        copier.stopTimer();
        rescanPresets();
        setStatus ("No reply from the Rev2. On the synth, set Globals > MIDI SysEx to USB.");
    };
    link.onProgramReceived = [this] (const juce::MemoryBlock& raw) { programArrived (raw); };
    requestNextProgram();
}

void Rev2LinkProcessor::requestNextProgram()
{
    link.requestProgram (copier.index / 128, copier.index % 128);
    copier.startTimer (1500);
}

void Rev2LinkProcessor::programArrived (const juce::MemoryBlock& raw)
{
    if (! copier.isTimerRunning())
        return;
    const auto* d = static_cast<const juce::uint8*> (raw.getData());
    if (raw.getSize() < 6 || d[3] != copier.index / 128 || d[4] != copier.index % 128)
        return; // not the one we asked for; the timeout will ask again

    const juce::uint8 f0 = 0xF0, f7 = 0xF7;
    copier.bank.append (&f0, 1);
    copier.bank.append (raw.getData(), raw.getSize());
    copier.bank.append (&f7, 1);
    copier.retries = 0;

    const int bank = copier.index / 128;
    if (++copier.index % 128 == 0)
    {
        static const char* names[] = { "U1", "U2", "U3", "U4", "F1", "F2", "F3", "F4" };
        copier.folder.getChildFile ("Rev2 " + juce::String (names[bank]) + ".syx")
            .replaceWithData (copier.bank.getData(), copier.bank.getSize());
        copier.bank.reset();
    }
    if (copier.index >= 8 * 128)
    {
        copier.stopTimer();
        rescanPresets();
        setStatus ("Copied 1024 programs from the Rev2");
        return;
    }
    if (copier.index % 16 == 0)
        setStatus ("Copying from the Rev2: " + juce::String (copier.index) + " of 1024");
    requestNextProgram();
}

juce::Result Rev2LinkProcessor::saveCurrentToFolder()
{
    return savePresetAs (getPatchName(), -1);
}

// Saves the sound in the panel as one .syx in the Saved folder, under the name given
// (the Rev2 keeps 20 characters), and files it under a sound type.
juce::Result Rev2LinkProcessor::savePresetAs (const juce::String& nameToUse, int type)
{
    const auto folder = getPresetFolder();
    if (! folder.isDirectory())
        return juce::Result::fail ("Choose a preset folder first.");
    if (! hasPatch())
        return juce::Result::fail ("No patch to save. Press GRAB first.");

    juce::String name;
    for (auto c : nameToUse.trim())
        if (c >= 32 && c < 127)
            name += c;
    name = name.substring (0, Rev2Params::nameLength).trim();
    if (name.isEmpty())
        return juce::Result::fail ("Give the sound a name first.");

    juce::MemoryBlock dump;
    bool renamed = false;
    {
        const juce::ScopedLock sl (stateLock);
        for (int i = 0; i < Rev2Params::nameLength; ++i)
        {
            const auto c = (char) (i < name.length() ? (name[i] & 0x7F) : ' ');
            renamed = renamed || program[Rev2Params::nameOffset + i] != c;
            program[Rev2Params::nameOffset + i] = c;
        }
        dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (program.getData()), (int) program.getSize());
    }

    const auto file = folder.getChildFile ("Saved").getNonexistentChildFile (juce::File::createLegalFileName (name), ".syx", false);
    if (! file.getParentDirectory().createDirectory())
        return juce::Result::fail ("Couldn't create the Saved folder.");

    juce::MemoryBlock out;
    const juce::uint8 f0 = 0xF0, f7 = 0xF7;
    out.append (&f0, 1);
    out.append (dump.getData(), dump.getSize());
    out.append (&f7, 1);
    if (! file.replaceWithData (out.getData(), out.getSize()))
        return juce::Result::fail ("Couldn't write " + file.getFileName());

    if (renamed)
        sendPatch();    // so the Rev2 shows the new name too
    rescanPresets();
    const auto bank = PresetTags::bankName (file, folder);
    for (int i = 0; i < (int) presets.size(); ++i)
        if (presets[(size_t) i].bank == bank)
        {
            currentPreset = i;
            if (type >= 0)
                setPresetType (i, type);
        }
    setStatus ("Saved " + file.getFileName());
    sendChangeMessage();
    return juce::Result::ok();
}

void Rev2LinkProcessor::browserRemember()
{
    rememberedProgram = getProgram();
    rememberedKey = juce::isPositiveAndBelow (currentPreset, (int) presets.size()) ? presets[(size_t) currentPreset].tagKey() : juce::String();
    rememberedPlace = sameKeyBefore (currentPreset);
}

void Rev2LinkProcessor::browserRestore()
{
    if (rememberedProgram.getSize() < (size_t) Rev2Params::dataSize || rememberedProgram == getProgram())
        return;
    currentPreset = findPreset (rememberedKey, rememberedPlace);
    setProgram (rememberedProgram, "Back to the sound you had");
    sendChangeMessage();
}

//==============================================================================
// MIDI mapping. One table for the whole process: CC number -> target, -1 = not mapped.
// Read on the audio thread, so it is plain atomics.
namespace
{
    struct MidiMapTable
    {
        MidiMapTable() { for (auto& t : cc) t.store (-1); }
        std::array<std::atomic<int>, 128> cc;
        std::atomic<bool> loaded { false };
    };
    MidiMapTable midiMap;

    // Controllers that mean something else: bank select, NRPN and RPN, data entry,
    // the sustain pedal, and the channel mode messages.
    bool canBeMapped (int cc)
    {
        return cc > 0 && cc < 120 && cc != 6 && cc != 32 && cc != 38 && cc != 64 && (cc < 96 || cc > 101);
    }

    bool validTarget (int target)
    {
        if (target == Rev2LinkProcessor::midiTargetVolume || target == Rev2LinkProcessor::midiTargetNoise)
            return true;
        return target >= 0 && (target >> 12) <= 1 && (target & 0xFFF) < (int) Rev2Params::all().size();
    }
}

int Rev2LinkProcessor::midiTargetFor (const Rev2Params::Def& def, int layer)
{
    const auto& all = Rev2Params::all();
    for (int i = 0; i < (int) all.size(); ++i)
        if (&all[(size_t) i] == &def || all[(size_t) i].id == def.id)
            return i | ((layer == 1 && ! def.global ? 1 : 0) << 12);
    return -1;
}

juce::String Rev2LinkProcessor::midiTargetName (int target)
{
    if (target == midiTargetVolume) return "Volume";
    if (target == midiTargetNoise)  return "Noise";
    if (! validTarget (target))     return {};
    const auto& def = Rev2Params::all()[(size_t) (target & 0xFFF)];
    return juce::String (def.label) + (def.global ? "" : (target >> 12) == 1 ? " (layer B)" : " (layer A)");
}

juce::File Rev2LinkProcessor::midiMapFile() { return matchFile().getSiblingFile ("midi-map.xml"); }

void Rev2LinkProcessor::loadMidiMap()
{
    if (midiMap.loaded.exchange (true))
        return;
    if (const auto xml = juce::parseXML (midiMapFile()))
        for (auto* e : xml->getChildWithTagNameIterator ("map"))
        {
            const int cc = e->getIntAttribute ("cc", -1);
            const auto id = e->getStringAttribute ("control");
            int target = id == "volume" ? midiTargetVolume : id == "noise" ? midiTargetNoise : -1;
            if (target < 0)
                if (auto* def = Rev2Params::find (id))
                    target = midiTargetFor (*def, e->getIntAttribute ("layer", 0));
            if (canBeMapped (cc) && validTarget (target))
                midiMap.cc[(size_t) cc] = target;
        }
}

void Rev2LinkProcessor::saveMidiMap()
{
    juce::XmlElement xml ("Rev2LinkMidiMap");
    for (int cc = 0; cc < 128; ++cc)
    {
        const int target = midiMap.cc[(size_t) cc].load();
        if (! validTarget (target))
            continue;
        auto* e = xml.createNewChildElement ("map");
        e->setAttribute ("cc", cc);
        if (target == midiTargetVolume)      e->setAttribute ("control", "volume");
        else if (target == midiTargetNoise)  e->setAttribute ("control", "noise");
        else
        {
            e->setAttribute ("control", Rev2Params::all()[(size_t) (target & 0xFFF)].id);
            e->setAttribute ("layer", target >> 12);
        }
    }
    const auto file = midiMapFile();
    file.getParentDirectory().createDirectory();
    xml.writeTo (file);
}

void Rev2LinkProcessor::startMidiLearn (int target)
{
    if (! validTarget (target))
        return;
    learnTarget = target;
    setStatus ("Map " + midiTargetName (target) + ": turn a knob on your controller");
}

void Rev2LinkProcessor::cancelMidiLearn()
{
    if (learnTarget.exchange (-1) >= 0)
        setStatus ("Mapping cancelled");
}

int Rev2LinkProcessor::midiCcFor (int target)
{
    if (target >= 0)
        for (int cc = 0; cc < 128; ++cc)
            if (midiMap.cc[(size_t) cc].load() == target)
                return cc;
    return -1;
}

int Rev2LinkProcessor::midiMappingCount()
{
    int n = 0;
    for (auto& t : midiMap.cc)
        n += t.load() >= 0 ? 1 : 0;
    return n;
}

void Rev2LinkProcessor::clearMidiMapping (int target)
{
    for (auto& t : midiMap.cc)
        if (t.load() == target)
            t = -1;
    learnTarget.compare_exchange_strong (target, -1);
    saveMidiMap();
    setStatus (midiTargetName (target) + ": mapping removed");
}

void Rev2LinkProcessor::clearAllMidiMappings()
{
    for (auto& t : midiMap.cc)
        t = -1;
    learnTarget = -1;
    saveMidiMap();
    setStatus ("All controller mappings removed");
}

// Audio thread. Takes mapped controllers out of the buffer and moves what they are mapped to:
// the patch value (so the soft synth and the window follow) and the same NRPN the panel's
// own knobs send to the Rev2.
void Rev2LinkProcessor::applyMappedControllers (juce::MidiBuffer& midi)
{
    bool removed = false, tellMessageThread = false;
    bool anyController = false;
    for (const auto meta : midi)
        if (meta.getMessage().isController()) { anyController = true; break; }

    if (anyController)
    {
        midiScratch.clear();
        const int ch = juce::jlimit (1, 16, midiChannel.load());
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            const int cc = m.isController() ? m.getControllerNumber() : -1;
            if (cc < 0 || ! canBeMapped (cc))
            {
                midiScratch.addEvent (m, meta.samplePosition);
                continue;
            }

            if (const int wanted = learnTarget.exchange (-1); wanted >= 0)
            {
                for (auto& t : midiMap.cc)
                    if (t.load() == wanted)
                        t = -1;
                midiMap.cc[(size_t) cc] = wanted;
                learnedCc = cc;
                tellMessageThread = true;
            }

            const int target = midiMap.cc[(size_t) cc].load();
            if (! validTarget (target))
            {
                midiScratch.addEvent (m, meta.samplePosition);
                continue;
            }

            removed = true;
            const int v = m.getControllerValue();
            if (target == midiTargetVolume)      { volumeCc = v; tellMessageThread = true; }
            else if (target == midiTargetNoise)  { noiseCc = v;  tellMessageThread = true; }
            else
            {
                const auto& def = Rev2Params::all()[(size_t) (target & 0xFFF)];
                const bool b = (target >> 12) == 1 && ! def.global;
                const int value = def.min + juce::roundToInt ((double) v * (def.max - def.min) / 127.0);
                const int offset = def.offset + (b ? Rev2Params::layerBOffset : 0);

                int slot = 0;
                while (slot < numPendingBytes && pendingBytes[(size_t) slot].offset != offset)
                    ++slot;
                if (slot < (int) pendingBytes.size())
                {
                    pendingBytes[(size_t) slot] = { offset, value };
                    numPendingBytes = juce::jmax (numPendingBytes, slot + 1);
                }

                if (def.nrpn < 0)
                    pendingWholePatch = true;    // goes with the whole patch, once the byte below is in it
                else
                {
                    const int nrpn = def.nrpn + (b ? Rev2Params::layerBNrpn : 0);
                    // Another thread in the middle of sending one: the whole patch goes instead.
                    if (! link.sendNrpn (ch, nrpn, value, false))
                        pendingWholePatch = true;
                }
            }
        }
        if (removed)
            midi.swapWith (midiScratch);
    }

    // The message thread may be holding the patch for a moment: then these wait for the next block.
    if (numPendingBytes > 0)
    {
        const juce::ScopedTryLock sl (stateLock);
        if (sl.isLocked())
        {
            if (program.getSize() >= (size_t) Rev2Params::dataSize)
                for (int i = 0; i < numPendingBytes; ++i)
                    if (pendingBytes[(size_t) i].offset < Rev2Params::dataSize)
                        program[pendingBytes[(size_t) i].offset] = (char) pendingBytes[(size_t) i].value;
            numPendingBytes = 0;
            standIn = false;
            ++midiMoves;   // the window redraws its knobs when it sees this change
            if (pendingWholePatch)
            {
                pendingWholePatch = false;
                sendWholePatch = true;
                tellMessageThread = true;
            }
        }
    }
    if (tellMessageThread)
        triggerAsyncUpdate();
}

//==============================================================================
void Rev2LinkProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement xml ("Rev2Link");
    xml.setAttribute ("version", 1);
    {
        const juce::ScopedLock sl (stateLock);
        xml.setAttribute ("out", outId);
        xml.setAttribute ("in", inId);
        if (program.getSize() > 0)
            xml.setAttribute ("program", program.toBase64Encoding());
        xml.setAttribute ("standIn", standIn.load());
    }
    xml.setAttribute ("channel", midiChannel.load());
    xml.setAttribute ("play", playFromLogic.load());
    xml.setAttribute ("follow", follow.load());
    xml.setAttribute ("sendOnLoad", sendOnLoad.load());
    xml.setAttribute ("latencyMs", latencyMs);
    xml.setAttribute ("volumeDb", (double) volumeParam->get());
    xml.setAttribute ("noiseDb", (double) noiseParam->get());
    xml.setAttribute ("sound", soundMode.load());
    xml.setAttribute ("seq", seqPlay.load());
    xml.setAttribute ("audioDevice", audioDevice);
    xml.setAttribute ("audioChannel", audioChannel);
    copyXmlToBinary (xml, destData);
}

void Rev2LinkProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName ("Rev2Link"))
        return;

    midiChannel = juce::jlimit (1, 16, xml->getIntAttribute ("channel", 1));
    playFromLogic = xml->getBoolAttribute ("play", true);
    setFollowHardware (xml->getBoolAttribute ("follow", true));
    sendOnLoad = xml->getBoolAttribute ("sendOnLoad", true);
    latencyMs = juce::jlimit (0.0, 200.0, xml->getDoubleAttribute ("latencyMs", 0.0));
    *volumeParam = (float) xml->getDoubleAttribute ("volumeDb", 0.0);
    *noiseParam = (float) xml->getDoubleAttribute ("noiseDb", 0.0);
    soundMode = juce::jlimit (0, 2, xml->getIntAttribute ("sound", 0));
    seqPlay = xml->getBoolAttribute ("seq", false);
    setLatencySamples (juce::roundToInt (latencyMs * sampleRate / 1000.0));

    juce::MemoryBlock prog;
    if (xml->hasAttribute ("program"))
        prog.fromBase64Encoding (xml->getStringAttribute ("program"));

    {
        const juce::ScopedLock sl (stateLock);
        program = prog;
        standIn = xml->getBoolAttribute ("standIn", false);
        pendingState = std::move (xml);
    }
    triggerAsyncUpdate();
}

juce::AudioProcessorEditor* Rev2LinkProcessor::createEditor() { return new Rev2LinkEditor (*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Rev2LinkProcessor(); }
