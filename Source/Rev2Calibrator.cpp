#include "Rev2Calibrator.h"
#include "Rev2Params.h"
#include "Rev2Patch.h"

namespace
{
    constexpr float settleSeconds = 0.25f;   // after sending a patch, before the note
    constexpr float gapSeconds = 0.08f;

    void setParam (juce::MemoryBlock& data, const juce::String& id, int value)
    {
        if (auto* d = Rev2Params::find (id))
            for (int layer = 0; layer < (d->global ? 1 : 2); ++layer)
                data[(size_t) (d->offset + layer * Rev2Params::layerBOffset)] = (char) juce::jlimit (d->min, d->max, value);
    }
}

Rev2Calibrator::Rev2Calibrator (Rev2Link& l) : link (l)  { buildSteps(); }
Rev2Calibrator::~Rev2Calibrator()                        { stopTimer(); closeWriter(); thread.stopThread (2000); }

//==============================================================================
void Rev2Calibrator::buildSteps()
{
    using Set = std::vector<std::pair<juce::String, int>>;
    auto add = [this] (juce::String section, juce::String name, Set set, int note = 60, float hold = 0.7f, float release = 0.25f, int velocity = 100)
    {
        Step s;
        s.section = std::move (section);  s.name = std::move (name);  s.set = std::move (set);
        s.note = note;  s.hold = hold;  s.release = release;  s.velocity = velocity;
        steps.push_back (std::move (s));
    };
    auto withExtra = [] (Set a, const Set& b) { a.insert (a.end(), b.begin(), b.end()); return a; };

    const Set noiseOnly { { "osc1shape", 0 }, { "noise", 127 } };
    const Set silentIn  { { "osc1shape", 0 } };                      // nothing into the filter: for self-oscillation
    const Set selfOsc   = withExtra (silentIn, { { "reso", 127 }, { "poles", 1 }, { "cutoff", 84 }, { "keyamt", 0 } });

    // 1. Oscillator shapes and shape mod, across the keyboard
    for (int shape = 1; shape <= 4; ++shape)
        for (int sm : { 0, 25, 50, 75, 99 })
            for (int note : { 36, 48, 60, 72, 84 })
                add ("oscillators", "shape", { { "osc1shape", shape }, { "osc1shapemod", sm } }, note, 0.6f, 0.15f);
    for (int level : { 0, 32, 64, 96, 127 })
    {
        add ("oscillators", "sub", { { "sub", level } }, 48);
        add ("oscillators", "noise", { { "osc1shape", 0 }, { "noise", level } }, 48);
        add ("oscillators", "mix", { { "osc2shape", 4 }, { "osc2shapemod", 50 }, { "osc2freq", 36 }, { "mix", level } }, 48);
    }
    for (int fine : { 0, 25, 50, 75, 100 })
        add ("oscillators", "fine", { { "osc1fine", fine } }, 69, 1.0f);
    for (int freq : { 0, 12, 24, 36, 48, 72, 96, 120 })
        add ("oscillators", "freq", { { "osc1freq", freq } }, 60, 0.6f);
    for (int sync = 0; sync <= 1; ++sync)
        for (int f : { 24, 31, 36, 43, 48 })
            add ("oscillators", "sync", { { "sync", sync }, { "osc2shape", 1 }, { "osc2freq", 24 }, { "osc1freq", f }, { "mix", 0 } }, 48);

    // 2. Filter response to noise and to a low saw
    for (int poles = 0; poles <= 1; ++poles)
        for (int reso : { 0, 32, 64, 96, 127 })
            for (int cutoff = 0; cutoff <= 164; cutoff += 6)
                add ("filter-noise", "response", withExtra (noiseOnly, { { "poles", poles }, { "reso", reso }, { "cutoff", cutoff } }), 60, 0.7f, 0.1f);
    for (int poles = 0; poles <= 1; ++poles)
        for (int reso : { 0, 64, 110 })
            for (int cutoff = 12; cutoff <= 164; cutoff += 12)
                add ("filter-saw", "response", { { "poles", poles }, { "reso", reso }, { "cutoff", cutoff } }, 36, 0.7f, 0.1f);

    // 3. Self-oscillation: where the cutoff really is, and how it tracks keys, envelope, mods
    for (int cutoff = 24; cutoff <= 150; cutoff += 6)
        add ("filter-tuning", "cutoff", withExtra (selfOsc, { { "cutoff", cutoff } }), 60, 0.8f);
    for (int key : { 0, 32, 64, 96, 127 })
        for (int note : { 36, 60, 84 })
            add ("filter-tuning", "keyamt", withExtra (selfOsc, { { "keyamt", key } }), note, 0.8f);
    for (int amt : { 0, 32, 64, 96, 127, 159, 191, 223, 254 })
        add ("filter-tuning", "envamt", withExtra (selfOsc, { { "cutoff", 72 }, { "fenvamt", amt }, { "fenvsustain", 127 } }), 60, 0.8f);
    for (int vel : { 1, 32, 64, 96, 127 })
        for (int velAmt : { 0, 64, 127 })
            add ("filter-tuning", "envvel", withExtra (selfOsc, { { "cutoff", 60 }, { "fenvamt", 127 + 64 }, { "fenvsustain", 127 }, { "fenvvel", velAmt } }), 60, 0.8f, 0.25f, vel);
    for (int amt : { 0, 32, 64, 96, 119, 135, 159, 191, 223, 254 })
        add ("filter-tuning", "dc-to-cutoff", withExtra (selfOsc, { { "cutoff", 84 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 10 } }), 60, 0.8f);
    for (int am : { 0, 32, 64, 96, 127 })
        add ("filter-tuning", "audiomod", { { "cutoff", 70 }, { "reso", 60 }, { "audiomod", am } }, 48, 0.8f);

    // 4. Envelope times. The hold is generous because the real times are what we're measuring.
    const int times[] = { 0, 16, 32, 48, 64, 80, 96, 112, 127 };
    auto guess = [] (int v)   // published attack times for the Rev2, see Rev2Engine.cpp
    {
        static const float knob[] = { 0, 15, 31, 63, 95, 119, 127 };
        static const float secs[] = { 0.003f, 0.031f, 0.135f, 0.605f, 1.83f, 14.22f, 24.66f };
        int i = 0;
        while (i < 5 && (float) v > knob[i + 1]) ++i;
        return secs[i] * std::pow (secs[i + 1] / secs[i], ((float) v - knob[i]) / (knob[i + 1] - knob[i]));
    };
    for (int t : times)
    {
        const float len = juce::jlimit (0.5f, 45.0f, guess (t) * 1.7f + 0.4f);
        add ("amp-envelope", "attack",  { { "aenvattack", t } }, 60, len, 0.2f);
        add ("amp-envelope", "decay",   { { "aenvdecay", t }, { "aenvsustain", 0 } }, 60, len, 0.2f);
        add ("amp-envelope", "release", { { "aenvrelease", t } }, 60, 0.4f, len);
        add ("amp-envelope", "delay",   { { "aenvdelay", t } }, 60, len, 0.2f);
        const Set f = withExtra (selfOsc, { { "cutoff", 36 }, { "fenvamt", 127 + 100 } });
        add ("filter-envelope", "attack",  withExtra (f, { { "fenvattack", t }, { "fenvsustain", 127 } }), 60, len, 0.2f);
        add ("filter-envelope", "decay",   withExtra (f, { { "fenvdecay", t } }), 60, len, 0.2f);
        add ("filter-envelope", "release", withExtra (f, { { "fenvrelease", t }, { "fenvsustain", 127 }, { "aenvrelease", 127 } }), 60, 0.4f, len);
    }
    for (int s : { 0, 32, 64, 96, 127 })
        add ("amp-envelope", "sustain", { { "aenvsustain", s }, { "aenvdecay", 20 } }, 60, 1.0f);

    // 5. Levels and velocity
    for (int v : { 0, 32, 64, 96, 127 })
    {
        add ("levels", "vcalevel", { { "vcalevel", v }, { "aenvamt", 0 } }, 60);
        add ("levels", "aenvamt", { { "aenvamt", v } }, 60);
        add ("levels", "volume", { { "volume", v } }, 60);
        add ("levels", "resonance-loss", { { "reso", v }, { "cutoff", 100 } }, 36);
        for (int velAmt : { 0, 64, 127 })
        {
            // Two envelope amounts, to tell whether velocity adds to the amount or scales it.
            add ("levels", "velocity", { { "aenvvel", velAmt }, { "aenvamt", 40 } }, 60, 0.6f, 0.2f, juce::jmax (1, v));
            add ("levels", "velocity", { { "aenvvel", velAmt }, { "aenvamt", 127 } }, 60, 0.6f, 0.2f, juce::jmax (1, v));
        }
    }
    // Pan spread: the same note 16 times at each setting, so every voice is heard once and its
    // stereo position can be read from the left and right levels.
    for (int spread : { 0, 32, 64, 96, 127 })
        for (int rep = 0; rep < 16; ++rep)
            add ("pan", "pan-spread", { { "osc1shape", 3 }, { "spread", spread } }, 60, 0.5f);

    // 6. LFOs: rate (as tremolo on the VCA), shapes and depth (as vibrato)
    for (int r = 0; r <= 150; r += 10)
    {
        const float period = 1.0f / (r >= 90 ? 8.1758f * std::pow (2.0f, (float) (r - 90) / 12.0f) : 0.0333f * std::pow (240.0f, (float) r / 89.0f));
        add ("lfo", "rate", { { "lfo1rate", r }, { "lfo1shape", 3 }, { "lfo1amt", 127 }, { "lfo1dest", 13 }, { "lfo1keysync", 1 },
                              { "vcalevel", 64 }, { "aenvamt", 0 } }, 60, juce::jlimit (1.5f, 65.0f, period * 2.2f));
    }
    for (int r = 0; r <= 15; ++r)
        add ("lfo", "sync-rate", { { "lfo1rate", r }, { "lfo1sync", 1 }, { "lfo1shape", 3 }, { "lfo1amt", 127 }, { "lfo1dest", 13 },
                                   { "lfo1keysync", 1 }, { "vcalevel", 64 }, { "aenvamt", 0 }, { "bpm", 120 } },
             60, juce::jlimit (1.5f, 10.0f, 0.3f * (float) (32 >> juce::jmin (r, 5))));
    for (int shape = 0; shape <= 4; ++shape)
        add ("lfo", "shape", { { "osc1shape", 3 }, { "lfo1rate", 60 }, { "lfo1shape", shape }, { "lfo1amt", 60 }, { "lfo1dest", 1 }, { "lfo1keysync", 1 } }, 60, 3.0f);
    for (int amt : { 1, 2, 4, 8, 16, 32, 64, 127 })
    {
        add ("lfo", "depth-to-pitch", { { "osc1shape", 3 }, { "lfo1rate", 55 }, { "lfo1shape", 3 }, { "lfo1amt", amt }, { "lfo1dest", 1 }, { "lfo1keysync", 1 } }, 60, 2.5f);
        add ("lfo", "depth-to-cutoff", withExtra (selfOsc, { { "lfo1rate", 55 }, { "lfo1shape", 3 }, { "lfo1amt", amt }, { "lfo1dest", 10 }, { "lfo1keysync", 1 } }), 60, 2.5f);
        add ("lfo", "depth-to-pw", { { "osc1shape", 4 }, { "osc1shapemod", 50 }, { "lfo1rate", 55 }, { "lfo1shape", 3 }, { "lfo1amt", amt }, { "lfo1dest", 7 }, { "lfo1keysync", 1 } }, 48, 2.5f);
    }

    // 7. Mod matrix scale, using a constant source
    for (int amt : { 0, 32, 64, 96, 119, 123, 131, 135, 159, 191, 223, 254 })
        add ("mods", "dc-to-pitch", { { "osc1shape", 3 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 1 } }, 60, 0.7f);
    for (int amt : { 127, 159, 191, 223, 254 })
    {
        add ("mods", "dc-to-vca", { { "vcalevel", 30 }, { "aenvamt", 0 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 13 } }, 60);
        add ("mods", "env3-to-pitch", { { "osc1shape", 3 }, { "env3dest", 1 }, { "env3amt", amt }, { "env3sustain", 127 } }, 60, 0.8f);
    }
    for (int t : times)
        add ("mods", "env3-decay", { { "osc1shape", 3 }, { "env3dest", 1 }, { "env3amt", 200 }, { "env3decay", t } },
             60, juce::jlimit (0.5f, 45.0f, guess (t) * 1.7f + 0.4f));

    // 8. Voice behaviour: slop, unison and glide
    // Slop: long single notes (one voice each, eight voices per setting) to follow each voice's
    // pitch wander over time, then long unison stacks with no detune to hear the voices beat.
    for (int slop : { 0, 16, 32, 64, 127 })
        for (int rep = 0; rep < 8; ++rep)
            add ("slop", "slop", { { "osc1shape", 3 }, { "slop", slop } }, 69, 8.0f);
    for (int slop : { 0, 32, 64, 127 })
        for (int voices : { 1, 15 })
            add ("slop", "slop-unison", { { "osc1shape", 3 }, { "slop", slop }, { "unison", 1 }, { "unisonmode", voices },
                                          { "unisondetune", 0 } }, 57, 30.0f);
    for (int voices : { 1, 3, 7, 15 })
        for (int detune : { 0, 4, 8, 16 })
            add ("voices", "unison", { { "unison", 1 }, { "unisonmode", voices }, { "unisondetune", detune } }, 48, 2.0f);
    for (int mode = 0; mode <= 3; ++mode)
        for (int rate : { 0, 32, 64, 96, 127 })
        {
            add ("voices", "glide", { { "osc1shape", 3 }, { "glide", 1 }, { "glidemode", mode }, { "osc1glide", rate }, { "unison", 1 } }, 72,
                 juce::jlimit (1.0f, 10.0f, guess (rate) * 1.5f + 0.6f));
            steps.back().firstNote = 48;
        }
}

double Rev2Calibrator::estimateMinutes()
{
    static const double minutes = []
    {
        Rev2Link dummyLink;
        Rev2Calibrator c (dummyLink);
        double seconds = 0.0;
        for (auto& s : c.steps)
            seconds += settleSeconds + s.hold + s.release + gapSeconds + (s.firstNote >= 0 ? 0.5 : 0.0);
        return seconds / 60.0;
    }();
    return minutes;
}

//==============================================================================
juce::String Rev2Calibrator::start (const juce::MemoryBlock& baseProgram, double sampleRate, int midiChannel)
{
    if (running)
        return {};
    if (! link.isOutputOpen())
        return "Calibration needs the Rev2 connected.";
    if ((int) baseProgram.getSize() < Rev2Params::dataSize)
        return "Press GRAB first, so the current patch can be restored afterwards.";

    folder = juce::File::getSpecialLocation (juce::File::userMusicDirectory)
                 .getChildFile ("Rev2 Link Calibration")
                 .getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M"));
    if (! folder.createDirectory())
        return "Couldn't create " + folder.getFullPathName();

    original = baseProgram;
    rate = sampleRate;
    channel = midiChannel;

    // A plain starting patch: one saw, filter open, no modulation, no effects, one layer.
    base = baseProgram;
    for (auto& d : Rev2Params::all())
        setParam (base, d.id, d.display == Rev2Params::Display::Signed127 ? 127
                            : d.display == Rev2Params::Display::Centre50 ? 50 : d.min);
    for (auto& p : std::vector<std::pair<juce::String, int>> {
             { "osc1freq", 24 }, { "osc2freq", 24 }, { "osc1shape", 1 }, { "osc1key", 1 }, { "osc2key", 1 }, { "osc1reset", 1 },
             { "cutoff", 164 }, { "poles", 1 }, { "aenvamt", 127 }, { "aenvsustain", 127 }, { "volume", 127 },
             { "bendrange", 2 }, { "bpm", 120 }, { "panmode", 1 } })
        setParam (base, p.first, p.second);
    for (int layer = 0; layer < 2; ++layer)
        for (int offset : { 111, 112, 113, 114, 116 })   // gated sequencer destinations and FX on/off
            base[(size_t) (offset + layer * Rev2Params::layerBOffset)] = 0;

    {
        juce::MemoryBlock syx;
        const juce::uint8 f0 = 0xF0, f7 = 0xF7;
        const auto dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (original.getData()), (int) original.getSize());
        syx.append (&f0, 1);  syx.append (dump.getData(), dump.getSize());  syx.append (&f7, 1);
        folder.getChildFile ("patch-before-calibration.syx").replaceWithData (syx.getData(), syx.getSize());
    }

    done.clear();
    index = 0;
    sectionFile = 0;
    currentSection.clear();
    if (! thread.isThreadRunning())
        thread.startThread();
    running = true;
    beginStep();
    startTimer (5);
    return {};
}

void Rev2Calibrator::stop (const juce::String& reason)
{
    if (! running)
        return;
    stopTimer();
    running = false;
    link.sendNow (juce::MidiMessage::allNotesOff (channel));
    closeWriter();
    writeManifest (index >= (int) steps.size());
    sendProgram (original);
    if (onStatus)   onStatus (reason);
    if (onFinished) onFinished();
}

juce::String Rev2Calibrator::getProgress() const
{
    if (! running)
        return {};
    return "Calibrating " + juce::String (index + 1) + " of " + juce::String ((int) steps.size()) + ": " + currentSection;
}

juce::MemoryBlock Rev2Calibrator::programFor (const Step& s) const
{
    auto p = base;
    for (auto& kv : s.set)
        setParam (p, kv.first, kv.second);
    return p;
}

void Rev2Calibrator::sendProgram (const juce::MemoryBlock& program)
{
    link.sendSysEx (Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (program.getData()), (int) program.getSize()));
}

void Rev2Calibrator::openSection (const juce::String& section)
{
    closeWriter();
    currentSection = section;
    currentFile = juce::String (++sectionFile).paddedLeft ('0', 2) + "-" + section + ".flac";
    const auto file = folder.getChildFile (currentFile);
    if (auto stream = file.createOutputStream())
    {
        std::unique_ptr<juce::AudioFormatWriter> w (juce::FlacAudioFormat().createWriterFor (stream.get(), rate, 2, 24, {}, 5));
        if (w != nullptr)
        {
            stream.release();
            samples = 0;
            lastCount = 0;
            const juce::SpinLock::ScopedLockType sl (writerLock);
            writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (w.release(), thread, 1 << 17);
        }
    }
}

void Rev2Calibrator::closeWriter()
{
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
    {
        const juce::SpinLock::ScopedLockType sl (writerLock);
        old = std::move (writer);
    }
    old.reset();
}

void Rev2Calibrator::beginStep()
{
    const auto& s = steps[(size_t) index];
    if (s.section != currentSection)
    {
        writeManifest (false);
        openSection (s.section);
    }
    sendProgram (programFor (s));
    phase = Phase::settle;
    phaseStart = samples.load();
    lastAdvanceMs = juce::Time::getMillisecondCounter();
    if (onStatus)
        onStatus (getProgress());
}

void Rev2Calibrator::timerCallback()
{
    if (! running)
        return;

    // The clock is the recorded audio itself, so timings in the manifest are exact to a block.
    const auto now = samples.load();
    const auto nowMs = juce::Time::getMillisecondCounter();
    if (now != lastCount) { lastCount = now; lastAdvanceMs = nowMs; }
    else if (nowMs - lastAdvanceMs > 3000)
    {
        stop ("Calibration stopped: no audio is being processed. Keep this track selected in Logic and try again.");
        return;
    }

    auto& s = steps[(size_t) index];
    const auto elapsed = (double) (now - phaseStart) / rate;
    auto next = [&] (Phase p) { phase = p; phaseStart = now; };

    switch (phase)
    {
        case Phase::settle:
            if (elapsed < settleSeconds)
                break;
            if (s.firstNote >= 0)
            {
                link.sendNow (juce::MidiMessage::noteOn (channel, s.firstNote, (juce::uint8) s.velocity));
                next (Phase::firstNote);
                break;
            }
            link.sendNow (juce::MidiMessage::noteOn (channel, s.note, (juce::uint8) s.velocity));
            onSample = samples.load();
            next (Phase::hold);
            break;

        case Phase::firstNote:
            if (elapsed < 0.5)
                break;
            link.sendNow (juce::MidiMessage::noteOn (channel, s.note, (juce::uint8) s.velocity));
            link.sendNow (juce::MidiMessage::noteOff (channel, s.firstNote));
            onSample = samples.load();
            next (Phase::hold);
            break;

        case Phase::hold:
            if (elapsed < s.hold)
                break;
            link.sendNow (juce::MidiMessage::noteOff (channel, s.note));
            offSample = samples.load();
            next (Phase::release);
            break;

        case Phase::release:
        {
            if (elapsed < s.release + gapSeconds)
                break;
            auto* o = new juce::DynamicObject();
            o->setProperty ("index", index);
            o->setProperty ("section", s.section);
            o->setProperty ("test", s.name);
            o->setProperty ("file", currentFile);
            o->setProperty ("note", s.note);
            if (s.firstNote >= 0)
                o->setProperty ("firstNote", s.firstNote);
            o->setProperty ("velocity", s.velocity);
            o->setProperty ("noteOnSample", onSample);
            o->setProperty ("noteOffSample", offSample);
            o->setProperty ("endSample", now);
            auto* set = new juce::DynamicObject();
            for (auto& kv : s.set)
                set->setProperty (kv.first, kv.second);
            o->setProperty ("set", juce::var (set));
            done.add (juce::var (o));

            if (++index >= (int) steps.size())
            {
                stop ("Calibration finished. The recordings are in Music > Rev2 Link Calibration.");
                return;
            }
            beginStep();
            break;
        }
    }
}

void Rev2Calibrator::writeManifest (bool complete)
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", 1);
    root->setProperty ("sampleRate", rate);
    root->setProperty ("complete", complete);
    root->setProperty ("stepsPlanned", (int) steps.size());
    root->setProperty ("settleSeconds", settleSeconds);
    auto* b = new juce::DynamicObject();
    for (auto& d : Rev2Params::all())
        b->setProperty (d.id, (int) (juce::uint8) base[(size_t) d.offset]);
    root->setProperty ("base", juce::var (b));
    root->setProperty ("steps", done);
    folder.getChildFile ("manifest.json").replaceWithText (juce::JSON::toString (juce::var (root)));
}

// Audio thread
void Rev2Calibrator::process (const float* left, const float* right, int n)
{
    const juce::SpinLock::ScopedTryLockType sl (writerLock);
    if (! sl.isLocked() || writer == nullptr)
        return;
    const float* channels[] = { left, right };   // stereo, so pan spread can be measured
    writer->write (channels, n);
    samples += n;
}
