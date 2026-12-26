// Tests for faults that are not about the sound: what goes to and comes from the Rev2 (with a
// stand-in for the synth), saved state, favourites, and notes that hang.
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/Rev2Patch.h"
#include "../Source/Rev2Engine.h"

namespace
{
    bool allOk = true;
    void check (bool cond, const juce::String& what)
    {
        if (! cond) { allOk = false; std::cout << "FAIL " << what << std::endl; }
    }

    void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

    // Keeps what is sent and answers a patch request with the patch it holds.
    struct PretendRev2
    {
        std::vector<juce::MidiMessage> sent;
        juce::MemoryBlock holds;
        bool answers = false;
        Rev2Link* link = nullptr;
        int requests = 0;

        void take (const juce::MidiMessage& m)
        {
            sent.push_back (m);
            if (! m.isSysEx())
                return;
            const auto* d = m.getSysExData();
            if (d[2] == Rev2Patch::requestEditBuf)
            {
                ++requests;
                if (answers)
                    link->pretendInput (juce::MidiMessage::createSysExMessage (holds.getData(), (int) holds.getSize()));
            }
        }
        int heldNotes() const
        {
            std::set<int> held;
            for (auto& m : sent)
                if (m.isNoteOn())       held.insert (m.getChannel() * 128 + m.getNoteNumber());
                else if (m.isNoteOff()) held.erase (m.getChannel() * 128 + m.getNoteNumber());
            return (int) held.size();
        }
    };

    juce::MemoryBlock patchNamed (const juce::String& name)
    {
        auto data = Rev2LinkProcessor::initProgram();
        const auto padded = name.paddedRight (' ', Rev2Params::nameLength);
        for (int i = 0; i < Rev2Params::nameLength; ++i)
            data[Rev2Params::nameOffset + i] = (char) padded[i];
        return data;
    }
    juce::MemoryBlock dumpOf (const juce::MemoryBlock& data)
    {
        return Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (data.getData()), (int) data.getSize());
    }

    float play (Rev2LinkProcessor& proc, std::vector<juce::MidiMessage> events, int blocks = 1)
    {
        juce::AudioBuffer<float> buffer (2, 256);
        float peak = 0.0f;
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 0)
                for (auto& e : events)
                    midi.addEvent (e, 0);
            buffer.clear();
            proc.processBlock (buffer, midi);
            peak = juce::jmax (peak, buffer.getMagnitude (0, 256));
        }
        return peak;
    }
    using M = juce::MidiMessage;
}

int runLinkTests()
{
    const auto* cutoff = Rev2Params::find ("cutoff");
    {
        // A new track with no Rev2: there is something to play and to turn.
        Rev2LinkProcessor proc;
        proc.setPlayConfigDetails (0, 2, 48000.0, 256);
        proc.prepareToPlay (48000.0, 256);
        play (proc, {});
        pump (100);
        check (proc.hasPatch() && proc.isStandInPatch(), "no plain patch without a Rev2");
        check (play (proc, { M::noteOn (1, 60, (juce::uint8) 100) }, 60) > 0.01f, "the plain patch is silent");
        juce::MemoryBlock state;
        proc.getStateInformation (state);
        Rev2LinkProcessor again;
        again.setStateInformation (state.getData(), (int) state.getSize());
        check (again.isStandInPatch(), "a saved project forgets that its patch is only the plain one");
        proc.setValue (*cutoff, 0, 40);
        check (! proc.isStandInPatch(), "an edited patch still counts as the plain one");

        // What the display says after a preset is loaded.
        proc.setProgram (patchNamed ("One"), "Loaded One");
        pump (100);
        check (proc.getStatus() == "Loaded One", "the display says \"" + proc.getStatus() + "\" after loading a patch");
        check (proc.getTailLengthSeconds() > 1.0, "no tail is reported");
    }
    // MEASURE has to find the delay a track hears. A note leaves while block k is worked on, and
    // the sound that answers it can only arrive in block k + 1, so the buffer counts too.
    for (const int block : { 64, 256, 1024 })
    {
        const int synthDelay = 300;     // samples from the note going out to its sound coming in
        juce::int64 clock = 0, soundsAt = -1;
        Rev2LinkProcessor proc;
        proc.setPlayConfigDetails (2, 2, 48000.0, block);
        proc.soundMode = 1;
        proc.getLink().pretendOutput = [&] (const M& m) { if (m.isNoteOn()) soundsAt = clock + block + synthDelay; };
        proc.prepareToPlay (48000.0, block);
        juce::AudioBuffer<float> buffer (2, block);
        const auto run = [&] (const juce::MidiBuffer& events)       // true when the sound starts in this block
        {
            buffer.clear();
            const bool starts = soundsAt >= clock && soundsAt < clock + block;
            if (soundsAt >= 0)
                for (int i = 0; i < block; ++i)
                    if (clock + i >= soundsAt)
                    {
                        buffer.setSample (0, i, 0.5f);
                        buffer.setSample (1, i, 0.5f);
                    }
            auto midi = events;
            proc.processBlock (buffer, midi);
            clock += block;
            return starts;
        };
        run ({});
        pump (50);

        // What a track hears: a note at the start of a block, and where its sound lands.
        juce::MidiBuffer note;
        note.addEvent (M::noteOn (1, 60, (juce::uint8) 100), 0);
        const auto played = clock;
        run (note);
        for (int b = 0; b < 40; ++b)
            run ({});
        const auto heard = soundsAt - played;
        note.clear();
        note.addEvent (M::noteOff (1, 60), 0);
        run (note);
        soundsAt = -1;

        proc.startLatencyMeasure();
        for (int b = 0; b < 40; ++b)
            run ({});
        pump (100);
        check (std::abs (proc.getLatencySamples() - (int) heard) <= 1,
               "MEASURE at a buffer of " + juce::String (block) + " says " + juce::String (proc.getLatencySamples()) + " samples, a track hears " + juce::String (heard) + " (" + proc.getStatus() + ")");
    }
    {
        // Notes held on the Rev2 are always ended.
        PretendRev2 synth;      // outlives the plugin, which ends its notes as it goes
        Rev2LinkProcessor proc;
        synth.link = &proc.getLink();
        proc.getLink().pretendOutput = [&synth] (const M& m) { synth.take (m); };
        proc.soundMode = 1;
        proc.setPlayConfigDetails (2, 2, 48000.0, 256);
        proc.prepareToPlay (48000.0, 256);
        const auto chord = [&proc] { play (proc, { M::noteOn (1, 60, (juce::uint8) 100), M::noteOn (1, 64, (juce::uint8) 100), M::controllerEvent (1, 64, 127) }); };
        chord();
        check (synth.heldNotes() == 2, "notes don't reach the Rev2");
        proc.soundMode = 2;
        play (proc, { M::noteOff (1, 60), M::noteOff (1, 64) });
        check (synth.heldNotes() == 0, "notes hang on the Rev2 when the sound moves to the soft synth");
        check (synth.sent.back().isController() && synth.sent.back().getControllerValue() == 0, "the pedal stays down on the Rev2");
        proc.soundMode = 1;
        play (proc, {});
        chord();
        proc.midiChannel = 5;
        play (proc, { M::noteOff (1, 60), M::noteOff (1, 64) });
        check (synth.heldNotes() == 0, "notes hang when the channel changes");
        chord();
        juce::AudioBuffer<float> buffer (2, 256);
        juce::MidiBuffer none;
        proc.processBlockBypassed (buffer, none);
        check (synth.heldNotes() == 0, "notes hang when the plugin is bypassed");
        proc.midiChannel = 1;

        // A knob goes out as one whole NRPN, and an old patch on its way back doesn't undo it.
        proc.setProgram (patchNamed ("Mine"), "Mine");
        synth.sent.clear();
        proc.setValue (*cutoff, 0, 150);
        check (synth.sent.size() == 4 && synth.sent[0].getControllerNumber() == 99 && synth.sent[1].getControllerValue() == cutoff->nrpn
                   && synth.sent[2].getControllerValue() == 1 && synth.sent[3].getControllerValue() == 22, "a knob's NRPN");
        synth.answers = true;
        synth.holds = dumpOf (patchNamed ("Old"));
        synth.requests = 0;
        proc.grab();
        proc.setProgram (patchNamed ("New"), "New");
        pump (700);
        check (proc.getPatchName() == "New", "a late reply put back the patch from before: " + proc.getPatchName());
        proc.grab();
        proc.setValue (*cutoff, 0, 33);
        synth.holds = dumpOf (proc.getProgram());
        pump (50);
        check (proc.getValue (*cutoff, 0) == 33, "a late reply undid a knob");
        pump (800);
        check (synth.requests == 3 && proc.getValue (*cutoff, 0) == 33 && proc.getPatchName() == "New", "the patch wasn't asked for again after the knob");
        synth.holds = dumpOf (patchNamed ("Grabbed"));
        proc.grab();
        pump (100);
        check (proc.getPatchName() == "Grabbed", "GRAB");

        // Two threads turning knobs at once never mix their messages.
        std::vector<M> seen;
        juce::SpinLock seenLock;
        proc.getLink().pretendOutput = [&] (const M& m) { const juce::SpinLock::ScopedLockType sl (seenLock); seen.push_back (m); };
        std::atomic<bool> go { true };
        juce::Thread::launch ([&] { while (go) { proc.getLink().sendNrpn (1, 15, 100, false); juce::Thread::yield(); } go = true; });
        for (int i = 0; i < 20000; ++i)
            proc.getLink().sendNrpn (1, 2063, 27, true);
        go = false;
        while (! go) juce::Thread::sleep (1);
        bool whole = seen.size() % 4 == 0;
        for (size_t i = 0; whole && i + 3 < seen.size(); i += 4)
        {
            const int nrpn = seen[i].getControllerValue() * 128 + seen[i + 1].getControllerValue();
            whole = seen[i].getControllerNumber() == 99 && seen[i + 3].getControllerNumber() == 38
                 && seen[i + 3].getControllerValue() == (nrpn == 15 ? 100 : 27);
        }
        check (whole, "knob messages from two threads got mixed up");
        proc.getLink().pretendOutput = [&synth] (const M& m) { synth.take (m); };
        chord();
        synth.answers = false;
        proc.soundMode = 1;
        synth.link = nullptr;
    }
    {
        // Two plugins open on the same preset folder keep each other's favourites.
        const auto folder = juce::File::createTempFile ("tags");
        folder.createDirectory();
        PresetTags::Store a, b;
        a.load (folder);
        b.load (folder);
        a.setFavourite ("Bank|One", true);
        b.setFavourite ("Bank|Two", true);
        a.setType ("Bank|One", PresetTags::pad);
        PresetTags::Store c;
        c.load (folder);
        check (c.isFavourite ("Bank|One") && c.isFavourite ("Bank|Two") && c.typeFor ("Bank|One") == PresetTags::pad, "a second plugin lost favourites");
        folder.getChildFile ("Preset Tags.json").replaceWithText ("{ \"Bank|One\": { \"fav\": tr");
        c.load (folder);
        c.setFavourite ("Bank|Three", true);
        check (folder.getNumberOfChildFiles (juce::File::findFiles) == 2, "a damaged favourites file was written over");
        folder.deleteRecursively();
    }
    {
        // The effect's first knob stays a knob when the window opens on a synced delay.
        Rev2LinkProcessor proc;
        proc.setProgram (patchNamed ("Synced"), "");
        proc.setValue (*Rev2Params::find ("fxtype"), 0, 2);
        proc.setValue (*Rev2Params::find ("fxsync"), 0, 1);
        const auto countSliders = [&proc]
        {
            Rev2Panel panel (proc);
            std::function<int (juce::Component&)> count = [&count] (juce::Component& c)
            {
                int n = dynamic_cast<juce::Slider*> (&c) != nullptr ? 1 : 0;
                for (auto* child : c.getChildren())
                    n += count (*child);
                return n;
            };
            return count (panel);
        };
        const int synced = countSliders();
        proc.setValue (*Rev2Params::find ("fxsync"), 0, 0);
        check (synced == countSliders(), "a synced delay turns the effect's Time knob into a list");
    }
    std::cout << (allOk ? "ALL PASS link" : "LINK FAILED") << std::endl;
    return allOk ? 0 : 1;
}

// Random playing: patches change under held keys, the arpeggiator and sequencers switch on and off,
// controllers and channel mode messages arrive, at uneven block sizes. Then every key comes up: no voice may
// stay held, nothing may be infinite, and a plain patch must still sound.
int runStressTest (const juce::File& banks, int seed, int rounds)
{
    Rev2LinkProcessor library;
    library.setPresetFolder (banks);
    const auto& presets = library.getPresets();
    juce::Random r (seed);
    int hung = 0, bad = 0, dead = 0, loud = 0;
    const auto plain = Rev2LinkProcessor::initProgram();
    static const double rates[] = { 44100.0, 48000.0, 96000.0 };
    Rev2Engine engine;
    engine.prepare (rates[seed % 3]);
    juce::AudioBuffer<float> buffer (2, 1024);
    for (int round = 0; round < rounds; ++round)
    {
        std::set<int> down;
        juce::MemoryBlock patch;
        juce::StringArray story;
        const auto choose = [&]
        {
            const auto& p = presets[(size_t) r.nextInt ((int) presets.size())];
            patch = p.data;
            juce::String what = p.name;
            if (r.nextInt (3) == 0)     // knobs anywhere
            {
                what << " with knobs";
                for (int i = r.nextInt (60); --i >= 0;)
                {
                    const auto& d = Rev2Params::all()[(size_t) r.nextInt ((int) Rev2Params::all().size())];
                    patch[d.offset + (d.global ? 0 : r.nextInt (2) * Rev2Params::layerBOffset)] = (char) (d.min + r.nextInt (d.max - d.min + 1));
                }
            }
            if (r.nextInt (3) == 0)
            {
                const int mode = r.nextInt (6);
                if (auto* d = Rev2Params::find ("unison"))  patch[d->offset] = 1;
                if (auto* d = Rev2Params::find ("keymode")) patch[d->offset] = (char) mode;
                what << " unison " << mode;
            }
            story.add (what);
        };
        choose();
        bool finite = true;
        float peak = 0.0f;
        const auto run = [&] (juce::MidiBuffer& midi, int n)
        {
            engine.setProgram (static_cast<const juce::uint8*> (patch.getData()), (int) patch.getSize());
            engine.render (buffer, midi, n);
            for (int c = 0; c < 2; ++c)
                for (int i = 0; i < n; ++i)
                    finite = finite && std::isfinite (buffer.getSample (c, i));
            peak = juce::jmax (peak, buffer.getMagnitude (0, n));
        };
        const int blocks = 12 + r.nextInt (20);
        for (int b = 0; b < blocks; ++b)
        {
            if (r.nextInt (5) == 0) choose();
            if (r.nextInt (8) == 0) engine.setSequencerPlaying (r.nextBool());
            const int n = 1 + r.nextInt (1024);
            juce::MidiBuffer midi;
            for (int e = r.nextInt (5); --e >= 0;)
            {
                const int at = r.nextInt (n), note = 36 + r.nextInt (48);
                const int kind = r.nextInt (12);
                if (kind < 6)
                {
                    midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) (1 + r.nextInt (127))), at);
                    down.insert (note);
                }
                else if (kind < 9 && ! down.empty())
                {
                    auto it = down.begin();
                    std::advance (it, r.nextInt ((int) down.size()));
                    midi.addEvent (juce::MidiMessage::noteOff (1, *it), n - 1);
                    down.erase (it);
                }
                else if (kind == 9)  midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, r.nextBool() ? 127 : 0), at);
                else if (kind == 10) midi.addEvent (juce::MidiMessage::controllerEvent (1, r.nextInt (12), r.nextInt (128)), at);
                else if (r.nextInt (6) == 0) midi.addEvent (juce::MidiMessage::allNotesOff (1), at);
            }
            run (midi, n);
        }
        juce::MidiBuffer up;
        for (int note : down)
            up.addEvent (juce::MidiMessage::noteOff (1, note), 0);
        up.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 1);
        up.addEvent (juce::MidiMessage::pitchWheel (1, 8192), 1);
        for (int cc : { 1, 2, 4, 11 })
            up.addEvent (juce::MidiMessage::controllerEvent (1, cc, 0), 1);
        run (up, 1024);
        juce::MidiBuffer none;
        for (int i = 0; i < 3; ++i)
            run (none, 1024);
        if (! engine.heldNotes (0).empty() || ! engine.heldNotes (1).empty() || engine.rememberedKeys (0) + engine.rememberedKeys (1) > 0)
        {
            ++hung;
            if (hung <= 5) std::cout << "HUNG round " << round << " held " << engine.heldNotes (0).size() << " " << engine.heldNotes (1).size()
                                     << " remembered " << engine.rememberedKeys (0) << " " << engine.rememberedKeys (1) << ": " << story.joinIntoString (" > ") << std::endl;
        }
        if (! finite)
        {
            ++bad;
            if (bad <= 5) std::cout << "NOT FINITE round " << round << ": " << story.joinIntoString (" > ") << std::endl;
            engine.prepare (rates[seed % 3]);
        }
        if (peak > 1.01f) ++loud;

        const int leftBehind = engine.rememberedKeys (0);

        // A Low Note unison patch, the one that a key left behind would silence, must sound on a high key.
        patch = plain;
        patch[Rev2Params::find ("unison")->offset] = 1;
        patch[Rev2Params::find ("keymode")->offset] = 0;
        engine.setSequencerPlaying (false);
        run (none, 512);
        juce::MidiBuffer key;
        key.addEvent (juce::MidiMessage::noteOn (1, 100, (juce::uint8) 100), 0);
        run (key, 1024);
        if (engine.soundingNote (0) != 100)
        {
            ++dead;
            if (dead <= 5) std::cout << "SILENT KEY round " << round << " plays " << engine.soundingNote (0) << ", remembered " << leftBehind << ": " << story.joinIntoString (" > ") << std::endl;
        }
        juce::MidiBuffer off;
        off.addEvent (juce::MidiMessage::noteOff (1, 100), 0);
        run (off, 1024);
    }
    const bool ok = hung + bad + dead + loud == 0 && ! presets.empty();
    std::cout << "rounds " << rounds << " hung " << hung << " not finite " << bad << " silent key " << dead << " over full scale " << loud
              << (ok ? "  ALL PASS stress" : "  STRESS FAILED") << std::endl;
    return ok ? 0 : 1;
}
