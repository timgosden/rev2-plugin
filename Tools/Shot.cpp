// Renders the panel to a PNG with a made-up patch, so the look can be checked without a host.
int runFxTests();   // Tools/FxTest.cpp
int runLinkTests();                                  // Tools/BugTest.cpp
#include "../Source/Rev2Variations.h"
#include "../Source/PluginEditor.h"
#include "../Source/Rev2Patch.h"
#include "../Source/Rev2Engine.h"

int runStressTest (const juce::File& banks, int seed, int rounds);   // Tools/BugTest.cpp

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    Rev2LinkProcessor proc;

    juce::MemoryBlock data ((size_t) Rev2Params::dataSize, true);
    juce::Random rng (4);
    for (int layer = 0; layer < 2; ++layer)
        for (auto& d : Rev2Params::all())
            data[d.offset + (d.global ? 0 : layer * Rev2Params::layerBOffset)] = (char) (d.min + rng.nextInt (d.max - d.min + 1));
    const juce::String name ("Warm Brass Pad       ");
    for (int i = 0; i < Rev2Params::nameLength; ++i)
        data[Rev2Params::nameOffset + i] = (char) name[i];
    proc.loadEditBufferDump (Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (data.getData()), (int) data.getSize()));

    if (argc > 3 && juce::String (argv[1]) == "calrender")
    {
        // Plays a CALIBRATE manifest through the soft synth and writes one WAV per recording
        // file with every note at the same sample position, so the same analysis can be run
        // on the Rev2's recordings and on the engine. Optional 4th argument: only files
        // whose name contains it.
        const auto manifest = juce::JSON::parse (juce::File (argv[2]));
        const juce::File outDir (argv[3]);
        outDir.createDirectory();
        const juce::String only (argc > 4 ? argv[4] : "");
        const double rate = manifest["sampleRate"];
        const int settle = (int) (0.25 * rate);

        juce::MemoryBlock base ((size_t) Rev2Params::dataSize, true);
        auto set = [] (juce::MemoryBlock& d, const juce::String& name, int v)
        {
            const bool onlyA = name.startsWith ("a:"), onlyB = name.startsWith ("b:");   // one layer only
            if (auto* def = Rev2Params::find (onlyA || onlyB ? name.substring (2) : name))
                for (int layer = 0; layer < (def->global ? 1 : 2); ++layer)
                    if (! (onlyA && layer == 1) && ! (onlyB && layer == 0))
                        d[(size_t) (def->offset + layer * Rev2Params::layerBOffset)] = (char) v;
        };
        // The patch that was loaded when the run started, for "ownPatch" steps (EXTRA TESTS).
        juce::MemoryBlock own;
        {
            juce::MemoryBlock syx;
            juce::File (argv[2]).getSiblingFile ("patch-before-calibration.syx").loadFileAsData (syx);
            if (syx.getSize() > 5)
                own = Rev2Patch::unpack (static_cast<const juce::uint8*> (syx.getData()) + 4, (int) syx.getSize() - 5);
        }
        set (base, "fxdiv", 3);    // what the Rev2 held in every run made before this value was known
        if (auto* b = manifest["base"].getDynamicObject())
            for (auto& kv : b->getProperties())
                set (base, kv.name.toString(), (int) kv.value);

        struct Ev { juce::int64 at; int kind; int note, vel; juce::MemoryBlock prog; bool carry = false, bank = false; };   // 0 program, 1 on, 2 off
        std::map<juce::String, std::vector<Ev>> files;
        std::map<juce::String, juce::int64> lengths;
        if (auto* list = manifest["steps"].getArray())
            for (auto& st : *list)
            {
                const auto file = st["file"].toString();
                auto prog = (bool) st["ownPatch"] && own.getSize() > 0 ? own : base;
                const bool keep = (bool) st["keep"];   // a phrase: the patch is not sent again
                // What is sounding carries on through the patch send (see below). In the bank run
                // the last patch's tail is still ringing, with the new patch's release, when the
                // next chord starts: 38 to 48 dB under full scale on many patches.
                const bool carry = (bool) st["ownPatch"] || st.hasProperty ("patchFile");
                if (st.hasProperty ("patchFile"))      // bank run: the patch as it was played
                {
                    juce::MemoryBlock syx;
                    juce::File (argv[2]).getSiblingFile (st["patchFile"].toString()).loadFileAsData (syx);
                    if (syx.getSize() > 5)
                        prog = Rev2Patch::unpack (static_cast<const juce::uint8*> (syx.getData()) + 4, (int) syx.getSize() - 5);
                }
                // (A bank step's settings, effects off and arpeggiator off, go on top of its patch.)
                if (auto* o = st["set"].getDynamicObject())
                    for (auto& kv : o->getProperties())
                        set (prog, kv.name.toString(), (int) kv.value);
                const juce::int64 on = (juce::int64) st["noteOnSample"], off = (juce::int64) st["noteOffSample"];
                const int note = st["note"], vel = st["velocity"];
                auto& ev = files[file];
                if (st.hasProperty ("firstNote"))
                {
                    const juce::int64 first = on - (juce::int64) (0.5 * rate);
                    ev.push_back ({ first - settle, 0, 0, 0, prog, carry });
                    ev.push_back ({ first, 1, (int) st["firstNote"], vel, {} });
                    ev.push_back ({ on, 1, note, vel, {} });
                    ev.push_back ({ on + 1, 2, (int) st["firstNote"], 0, {} });
                }
                else
                {
                    if (! keep)
                        ev.push_back ({ on - settle, 0, 0, 0, prog, carry, st.hasProperty ("patchFile") });
                    ev.push_back ({ on, 1, note, vel, {} });
                }
                ev.push_back ({ off, 2, note, 0, {} });
                const bool quiet = (bool) st["quietChordFirst"];
                if (auto* chord = st["chord"].getArray())
                    for (auto& n : *chord)
                    {
                        ev.push_back ({ quiet ? on - 1 : on, 1, (int) n, quiet ? 1 : vel, {} });
                        ev.push_back ({ off, 2, (int) n, 0, {} });
                    }
                lengths[file] = (juce::int64) st["endSample"];
            }

        for (auto& [file, events] : files)
            std::stable_sort (events.begin(), events.end(), [] (const Ev& x, const Ev& y) { return x.at < y.at; });
        const std::vector<Ev>* before = nullptr;   // the file recorded just before this one
        juce::int64 beforeLength = 0;
        for (auto& [file, fileEvents] : files)
        {
            const auto* previous = std::exchange (before, &fileEvents);
            const auto previousLength = std::exchange (beforeLength, lengths[file]);
            if (only.isNotEmpty() && ! file.contains (only))
                continue;
            // The run went straight on from one file to the next, so where a patch send leaves
            // the voices sounding, a file's first note starts on top of the last file's tails:
            // the last 20 s of that file are played first, unrecorded. (Without this the first
            // pad note of round 4's level test looked 10 dB off.)
            std::vector<Ev> events;
            if (previous != nullptr && ! fileEvents.empty() && fileEvents.front().carry)
                for (auto& e : *previous)
                    if (e.at >= previousLength - (juce::int64) (20.0 * rate) && (! events.empty() || e.kind == 0))
                    {
                        events.push_back (e);
                        events.back().at -= previousLength;
                    }
            const juce::int64 leadIn = events.empty() ? 0 : (-events.front().at + 63) / 64 * 64;
            events.insert (events.end(), fileEvents.begin(), fileEvents.end());
            Rev2Engine engine;
            engine.prepare (rate);
            if (const char* nz = std::getenv ("REV2_NOISE_DB")) engine.setNoiseFloor (juce::Decibels::decibelsToGain ((float) std::atof (nz)));
            if (const char* lean = std::getenv ("REV2_LEAN")) engine.setSideLean ((float) std::atof (lean));
            // The Rev2 played layer A on every note of the split patches in the play-through
            // recording; a manifest copy with this set is rendered the same way.
            if ((bool) manifest["splitNotesPlayLayerA"]) engine.setSplitAtKey (false);
            engine.setNormalVoices (4);   // as recorded, see Rev2Engine::findVoice
            // With VCA Level up the Rev2's eight voices drone on their last notes. The test plays
            // everything on the first voice, so the others hold whatever was played before the
            // run. Read off the drone itself in the first CALIBRATE recording (pairs of voices on
            // four notes, as a four-note chord played twice leaves them).
            if (manifest["steps"].size() > 1000 && file.startsWith ("24-"))
                engine.setIdleNotes ({ 60, 48, 67, 72, 60, 48, 67, 72 });
            else if (manifest["steps"].size() > 1000 && (file.startsWith ("26-") || file.startsWith ("27-")))
                engine.setIdleNotes ({ 60, 67, 69, 76, 60, 67, 69, 76 });
            const int block = 64;
            const auto total = lengths[file] + block;
            juce::AudioBuffer<float> out (2, (int) total), buffer (2, block);
            out.clear();
            size_t next = 0;
            // REV2_SKIP: jump over long silences (free LFOs then stand still, so only compare such
            // renders with each other). Makes a run of a few patches out of a long file quick.
            const bool skip = std::getenv ("REV2_SKIP") != nullptr;
            int silentBlocks = 0;
            for (juce::int64 pos = -leadIn; pos + block <= total; pos += block)
            {
                if (skip && silentBlocks > 750 && next < events.size() && events[next].at > pos + 48000)
                    pos += (events[next].at - pos - 24000) / block * block;
                if (skip && silentBlocks > 750 && next >= events.size())
                    break;
                juce::MidiBuffer midi;
                while (next < events.size() && events[next].at < pos + block)
                {
                    auto& e = events[next++];
                    const int offset = (int) juce::jlimit ((juce::int64) 0, (juce::int64) block - 1, e.at - pos);
                    if (e.kind == 0)
                    {
                        // A new patch on the Rev2 starts the voice order again but does not cut
                        // what is sounding: with the grabbed patch's long release (Sitcom Piano's
                        // pad) the earlier test notes are still ringing under each new one, 5 dB
                        // under it in round 5's pad tests. Slop needs the drift to carry on too.
                        if (e.carry || file.contains ("pan") || file.contains ("slop") || file.contains ("own"))
                            engine.resetVoiceOrder();
                        else
                            engine.resetKeepingPitches();   // the Rev2's voice is still at the last step's pitch
                        engine.setProgram (static_cast<const juce::uint8*> (e.prog.getData()), (int) e.prog.getSize());
                        engine.restartEffectLfos (0.137f);   // measured: 0.25 s from sending a patch to the note, but the effect LFO is only 0.113 s into its sweep
                        // Bank run: each patch gets its own random draws, so a change that touches
                        // some patches leaves the others' renders as they were.
                        // REV2_TAKE=n gives every step other random draws: a second take of the
                        // same notes, for measuring how far two takes of one thing differ.
                        static const juce::int64 take = std::getenv ("REV2_TAKE") != nullptr ? std::atoll (std::getenv ("REV2_TAKE")) : 0;
                        // REV2_SCATTER=1 starts each bank patch's (2: every step's) LFOs anywhere in their cycle, for judging
                        // a change on more than the one set of phases a straight run gives.
                        static const bool scatter = std::getenv ("REV2_SCATTER") != nullptr;
                        static const bool scatterAll = scatter && std::atoi (std::getenv ("REV2_SCATTER")) == 2;
                        if (e.bank || take != 0)
                            engine.seedRandom (0x5265763211LL + e.at + take * 104729, scatterAll || (e.bank && scatter));
                    }
                    else if (e.kind == 1) midi.addEvent (juce::MidiMessage::noteOn (1, e.note, (juce::uint8) e.vel), offset);
                    else                  midi.addEvent (juce::MidiMessage::noteOff (1, e.note), offset);
                }
                buffer.clear();
                engine.render (buffer, midi, block);
                silentBlocks = buffer.getMagnitude (0, block) < 1.0e-5f ? silentBlocks + 1 : 0;
                for (int c = 0; c < 2 && pos >= 0; ++c)
                    out.copyFrom (c, (int) pos, buffer, c, 0, block);
            }
            const auto wav = outDir.getChildFile (file).withFileExtension ("wav");
            wav.deleteFile();
            if (auto stream = wav.createOutputStream())
                if (auto w = std::unique_ptr<juce::AudioFormatWriter> (juce::WavAudioFormat().createWriterFor (stream.release(), rate, 2, 24, {}, 0)))
                    w->writeFromAudioSampleBuffer (out, 0, out.getNumSamples());
            std::cout << file << " " << fileEvents.size() << " events" << std::endl;
        }
        return 0;
    }

    if (argc > 1 && juce::String (argv[1]) == "fxtest")
        return runFxTests();
    if (argc > 1 && juce::String (argv[1]) == "linktest")
        return runLinkTests();
    if (argc > 2 && juce::String (argv[1]) == "stresstest")
        return runStressTest (juce::File (argv[2]), argc > 3 ? juce::String (argv[3]).getIntValue() : 1,
                              argc > 4 ? juce::String (argv[4]).getIntValue() : 300);

    if (argc > 1 && juce::String (argv[1]) == "followtest")
    {
        // Knob moves arriving from the Rev2 change the plugin's patch without sending anything back.
        Rev2LinkProcessor proc;
        juce::MemoryBlock data ((size_t) Rev2Params::dataSize, true);
        proc.setProgram (data, "test");
        bool ok = true;
        for (auto& d : Rev2Params::all())
        {
            if (d.nrpn < 0)
                continue;    // the Rev2 has no known message for it
            for (int layer = 0; layer < (d.global ? 1 : 2); ++layer)
            {
                const int want = juce::jlimit (d.min, d.max, d.max > 0 ? (d.min + d.max) / 2 + 1 : 0);
                proc.hardwareParamMoved (d.nrpn + (layer ? Rev2Params::layerBNrpn : 0), want);
                const auto got = (int) (juce::uint8) proc.getProgram()[d.offset + (layer ? Rev2Params::layerBOffset : 0)];
                if (got != want) { ok = false; std::cout << "FAIL " << d.id << " layer " << layer << " got " << got << " want " << want << std::endl; }
            }
        }
        const auto before = proc.getProgram();
        proc.hardwareParamMoved (1088, 1);    // sequencer play/stop: not a patch value
        proc.hardwareParamMoved (4104, 1);    // a global
        proc.hardwareParamMoved (99999, 5);   // junk
        if (proc.getProgram() != before) { ok = false; std::cout << "FAIL non-patch NRPN changed the patch" << std::endl; }
        std::cout << (ok ? "ALL PASS follow" : "FOLLOW FAILED") << std::endl;
        return ok ? 0 : 1;
    }

    if (argc > 1 && juce::String (argv[1]) == "maptest")
    {
        // MIDI mapping: MAP, turn a controller knob, and from then on that knob moves the control.
        Rev2LinkProcessor proc;
        proc.clearAllMidiMappings();
        proc.soundMode = 2;
        proc.setPlayConfigDetails (0, 2, 48000.0, 256);
        proc.prepareToPlay (48000.0, 256);
        juce::MemoryBlock data ((size_t) Rev2Params::dataSize, true);
        proc.setProgram (data, "test");
        bool ok = true;
        const auto check = [&ok] (bool cond, const char* what) { if (! cond) { ok = false; std::cout << "FAIL " << what << std::endl; } };
        const auto send = [&proc] (int cc, int value)
        {
            juce::AudioBuffer<float> buffer (2, 256);
            buffer.clear();
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::controllerEvent (3, cc, value), 10);
            proc.processBlock (buffer, midi);
        };
        const auto byteAt = [&proc] (const Rev2Params::Def& d, int layer) { return (int) (juce::uint8) proc.getProgram()[d.offset + (layer ? Rev2Params::layerBOffset : 0)]; };

        const auto* cutoff = Rev2Params::find ("cutoff");
        const auto* reso = Rev2Params::find ("reso");
        if (cutoff == nullptr || reso == nullptr) { std::cout << "FAIL no cutoff or resonance parameter" << std::endl; return 1; }
        const int cutA = Rev2LinkProcessor::midiTargetFor (*cutoff, 0), cutB = Rev2LinkProcessor::midiTargetFor (*cutoff, 1);
        const int resA = Rev2LinkProcessor::midiTargetFor (*reso, 0);

        send (74, 90);
        check (byteAt (*cutoff, 0) == 0, "an unmapped controller moved something");

        proc.startMidiLearn (cutA);
        send (64, 127);   // the sustain pedal can't be mapped
        check (proc.getMidiLearnTarget() == cutA, "the sustain pedal ended the learn");
        send (74, 127);
        check (proc.getMidiLearnTarget() < 0, "learn did not finish");
        check (Rev2LinkProcessor::midiCcFor (cutA) == 74, "cutoff A is not on CC 74");
        check (byteAt (*cutoff, 0) == cutoff->max, "CC 127 is not the top of the knob");
        send (74, 0);
        check (byteAt (*cutoff, 0) == cutoff->min, "CC 0 is not the bottom of the knob");
        send (74, 64);
        check (std::abs (byteAt (*cutoff, 0) - (cutoff->min + cutoff->max) / 2) <= 1, "CC 64 is not the middle");
        check (byteAt (*cutoff, 1) == 0, "layer B moved with layer A");

        proc.startMidiLearn (cutB);
        send (21, 127);
        check (Rev2LinkProcessor::midiCcFor (cutB) == 21 && byteAt (*cutoff, 1) == cutoff->max, "layer B cutoff on CC 21");

        proc.startMidiLearn (resA);       // a knob that is already in use moves to the new control
        send (74, 127);
        check (Rev2LinkProcessor::midiCcFor (resA) == 74 && Rev2LinkProcessor::midiCcFor (cutA) < 0, "CC 74 did not move to resonance");
        check (byteAt (*reso, 0) == reso->max, "resonance did not follow CC 74");

        proc.startMidiLearn (cutA);       // one knob per control: the old one lets go
        send (22, 10);
        send (21, 0);
        check (Rev2LinkProcessor::midiCcFor (cutA) == 22 && Rev2LinkProcessor::midiCcFor (cutB) == 21, "remapping");

        proc.startMidiLearn (Rev2LinkProcessor::midiTargetVolume);
        send (23, 127);
        check (Rev2LinkProcessor::midiCcFor (Rev2LinkProcessor::midiTargetVolume) == 23, "volume on CC 23");
        // The message thread saves the map and moves the volume.
        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        juce::Timer::callAfterDelay (300, [] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        juce::MessageManager::getInstance()->runDispatchLoop();
        juce::Thread::sleep (50);
        juce::MessageManager::callAsync ([] { juce::MessageManager::getInstance()->stopDispatchLoop(); });
        juce::MessageManager::getInstance()->runDispatchLoop();
        check (proc.getVolume().get() > 11.9f, "volume did not follow its controller");
        check (Rev2LinkProcessor::midiMappingCount() == 4, "four mappings expected");

        // What was written for the next time the plugin opens.
        const auto file = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                            .getChildFile ("Norcoast Audio").getChildFile ("Rev2 Link").getChildFile ("midi-map.xml");
        int saved = 0;
        bool sawCutoffB = false;
        if (const auto xml = juce::parseXML (file))
            for (auto* e : xml->getChildWithTagNameIterator ("map"))
            {
                ++saved;
                sawCutoffB = sawCutoffB || (e->getIntAttribute ("cc") == 21 && e->getStringAttribute ("control") == "cutoff" && e->getIntAttribute ("layer") == 1);
            }
        check (saved == 4 && sawCutoffB, "the saved map");

        proc.clearMidiMapping (resA);
        send (74, 0);
        check (byteAt (*reso, 0) == reso->max, "a removed mapping still moves its control");
        proc.clearAllMidiMappings();
        check (Rev2LinkProcessor::midiMappingCount() == 0, "remove all");
        std::cout << (ok ? "ALL PASS map" : "MAP FAILED") << std::endl;
        return ok ? 0 : 1;
    }

    if (argc > 1 && juce::String (argv[1]) == "selftest")
    {
        // SysEx packing must survive a round trip, and a full program must come to the
        // 2346 bytes a real Rev2 program dump has (F0 01 2F 02 bank prog ... F7).
        juce::Random r (7);
        juce::MemoryBlock data ((size_t) Rev2Params::dataSize);
        for (size_t i = 0; i < data.getSize(); ++i)
            data[i] = (char) r.nextInt (256);
        const auto dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (data.getData()), (int) data.getSize());
        const auto* d = static_cast<const juce::uint8*> (dump.getData());
        bool sevenBit = true;
        for (size_t i = 0; i < dump.getSize(); ++i)
            sevenBit = sevenBit && d[i] < 0x80;
        const auto back = Rev2Patch::unpack (d + 3, (int) dump.getSize() - 3);
        const bool same = back.getSize() >= data.getSize() && std::memcmp (back.getData(), data.getData(), data.getSize()) == 0;
        const bool recognised = Rev2Patch::isEditBufferDump (d, (int) dump.getSize());
        const int programDumpBytes = (int) dump.getSize() + 2 /* F0 F7 */ + 2 /* bank, program */;
        std::cout << "roundtrip " << same << " sevenBit " << sevenBit << " recognised " << recognised
                  << " programDumpBytes " << programDumpBytes << std::endl;
        return same && sevenBit && recognised && programDumpBytes == 2346 ? 0 : 1;
    }
    if (argc > 1 && juce::String (argv[1]) == "voicetest")
    {
        // How the 8 voices are shared out: all 8 to a Normal patch, 4 a layer when stacked or split.
        int failures = 0;
        auto check = [&failures] (const char* name, int layerMode, std::vector<int> wantA, std::vector<int> wantB)
        {
            juce::MemoryBlock program ((size_t) Rev2Params::dataSize, true);
            program[139] = program[1024 + 139] = 1;                          // sequencer type Poly, not playing
            program[231] = (char) layerMode;  program[232] = (char) 60;      // Layers and Split, see Rev2Params
            Rev2Engine e;
            e.prepare (48000.0);
            e.setProgram (static_cast<const juce::uint8*> (program.getData()), (int) program.getSize());
            juce::AudioBuffer<float> buffer (2, 256);
            for (int k = 0; k < 10; ++k)      // ten keys, one after the other: 54 to 58 and 64 to 68
            {
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, k < 5 ? 54 + k : 59 + k, (juce::uint8) 100), 0);
                e.render (buffer, midi, 256);
            }
            const auto a = e.heldNotes (0), b = e.heldNotes (1);
            const bool ok = a == wantA && b == wantB;
            std::cout << (ok ? "ok   " : "FAIL ") << name << ": layer A holds " << a.size() << ", layer B " << b.size() << std::endl;
            failures += ok ? 0 : 1;
        };
        check ("normal", 0, { 56, 57, 58, 64, 65, 66, 67, 68 }, {});
        check ("stack", 1, { 65, 66, 67, 68 }, { 65, 66, 67, 68 });
        check ("split", 2, { 55, 56, 57, 58 }, { 65, 66, 67, 68 });
        // As loud at every rate the host may run at: until v0.6.50 noise was 3 dB down at 88.2 and 96 kHz.
        const auto levelAt = [] (double rate, std::vector<std::pair<const char*, int>> settings)
        {
            auto d = Rev2Calibrator::plainProgram (juce::MemoryBlock ((size_t) Rev2Params::dataSize, true));
            for (auto& s : settings)
                d[(size_t) Rev2Params::find (s.first)->offset] = (char) s.second;
            Rev2Engine e;
            e.prepare (rate);
            e.setProgram (static_cast<const juce::uint8*> (d.getData()), (int) d.getSize());
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
            juce::IIRFilter high, low;             // 300 Hz to 6 kHz, the same band at every rate
            high.setCoefficients (juce::IIRCoefficients::makeHighPass (rate, 300.0));
            low.setCoefficients (juce::IIRCoefficients::makeLowPass (rate, 6000.0));
            double sum = 0.0;
            const auto total = (juce::int64) (3.0 * rate), from = (juce::int64) (0.3 * rate);
            for (juce::int64 at = 0; at < total; at += 256, midi.clear())
            {
                e.render (buffer, midi, 256);
                high.processSamples (buffer.getWritePointer (0), 256);
                low.processSamples (buffer.getWritePointer (0), 256);
                for (int i = 0; i < 256; ++i)
                    if (at + i >= from)
                        sum += juce::square ((double) buffer.getSample (0, i));
            }
            return 10.0 * std::log10 (sum / (double) (total - from) + 1.0e-20);
        };
        const std::vector<std::pair<juce::String, std::vector<std::pair<const char*, int>>>> sounds {
            { "noise", { { "osc1shape", 0 }, { "noise", 127 } } },
            { "noise through the filter", { { "osc1shape", 0 }, { "noise", 127 }, { "cutoff", 116 }, { "reso", 64 } } },
            { "saw", {} },
            { "ringing filter", { { "osc1shape", 0 }, { "cutoff", 84 }, { "reso", 127 } } } };
        for (auto& sound : sounds)
        {
            const double want = levelAt (48000.0, sound.second);
            juce::String line;
            bool ok = want > -80.0;
            for (double rate : { 44100.0, 88200.0, 96000.0, 176400.0, 192000.0 })
            {
                const double off = levelAt (rate, sound.second) - want;
                ok = ok && std::abs (off) < 0.35;
                line << "  " << juce::String (rate / 1000.0, 1) << ": " << juce::String (off, 2);
            }
            std::cout << (ok ? "ok   " : "FAIL ") << sound.first << " at every rate, dB from 48 kHz:" << line << std::endl;
            failures += ok ? 0 : 1;
        }
        // A patch loaded half a second after a note with a long filter release starts with the filter still
        // open, until the voice's amp envelope is over (Trancetta, v0.6.51). Gives the level in dB above
        // 2 kHz of the first 5 ms of a new patch's note, whose own filter envelope is slow, after a chord on the
        // patch before.
        const auto firstMoment = [] (int ampRelease, double wait)
        {
            const auto patch = [] (std::vector<std::pair<const char*, int>> settings)
            {
                auto d = Rev2Calibrator::plainProgram (juce::MemoryBlock ((size_t) Rev2Params::dataSize, true));
                for (auto& s : settings)
                    d[(size_t) Rev2Params::find (s.first)->offset] = (char) s.second;
                return d;
            };
            const auto before = patch ({ { "cutoff", 20 }, { "fenvamt", 254 }, { "fenvsustain", 127 }, { "fenvrelease", 122 }, { "aenvrelease", ampRelease } });
            auto after = patch ({ { "osc1shape", 0 }, { "noise", 127 }, { "cutoff", 20 }, { "fenvamt", 254 }, { "fenvattack", 60 }, { "fenvsustain", 127 }, { "fenvrelease", 122 } });
            for (int i = 0; i < Rev2Params::nameLength; ++i)      // a new name: a few bytes alone would count as turned knobs
                after[(size_t) (Rev2Params::nameOffset + i)] = 'x';
            Rev2Engine e;
            e.prepare (48000.0);
            juce::AudioBuffer<float> buffer (2, 240);
            juce::IIRFilter high;
            high.setCoefficients (juce::IIRCoefficients::makeHighPass (48000.0, 2000.0));
            const auto run = [&] (double seconds, int key, bool on)
            {
                juce::MidiBuffer midi;
                if (key > 0)
                    midi.addEvent (on ? juce::MidiMessage::noteOn (1, key, (juce::uint8) 100) : juce::MidiMessage::noteOff (1, key), 0);
                double sum = 0.0;
                for (int n = juce::roundToInt (seconds * 200.0); --n >= 0; midi.clear())
                {
                    e.render (buffer, midi, 240);
                    high.processSamples (buffer.getWritePointer (0), 240);
                    for (int i = 0; i < 240; ++i)
                        sum += juce::square ((double) buffer.getSample (0, i));
                }
                return sum;
            };
            e.setProgram (static_cast<const juce::uint8*> (before.getData()), (int) before.getSize());
            for (int key = 48; key < 56; ++key)       // all eight voices
                run (0.05, key, true);
            for (int key = 48; key < 56; ++key)
                run (0.005, key, false);
            run (wait, 0, false);
            e.setProgram (static_cast<const juce::uint8*> (after.getData()), (int) after.getSize());
            run (0.25, 0, false);
            return 10.0 * std::log10 (run (0.005, 60, true) + 1.0e-20);
        };
        const double running = firstMoment (37, 0.5), over = firstMoment (0, 0.5);
        const bool carries = running > over + 15.0;
        std::cout << (carries ? "ok   " : "FAIL ") << "filter still open after a patch change: " << juce::String (running - over, 1)
                  << " dB more at a note's start while the amp envelope runs than when it is over" << std::endl;
        failures += carries ? 0 : 1;
        // Key Step: every key moves every voice on one step, from its own place, and a new patch leaves them there.
        {
            juce::MemoryBlock d ((size_t) Rev2Params::dataSize, true);
            d[139] = 0;  d[138] = 4;  d[1024 + 139] = 1;                 // layer A gated in Key Step, B Poly
            d[111] = 1;                                                  // track 1 to osc 1
            for (int step = 0; step < 16; ++step)
                d[(size_t) (140 + step)] = (char) (2 * step);
            Rev2Engine e;
            e.prepare (48000.0);
            juce::AudioBuffer<float> buffer (2, 256);
            const auto load = [&] (char name)
            {
                for (int i = 0; i < Rev2Params::nameLength; ++i)
                    d[(size_t) (Rev2Params::nameOffset + i)] = name;
                e.setProgram (static_cast<const juce::uint8*> (d.getData()), (int) d.getSize());
            };
            load ('a');
            int from[8];
            bool apart = false;
            for (int slot = 0; slot < 8; ++slot)
            {
                from[slot] = e.stepPlace (slot, 0);
                apart = apart || from[slot] != from[0];
            }
            for (int k = 0; k < 5; ++k)
            {
                if (k == 3)
                    load ('b');
                juce::MidiBuffer midi;
                midi.addEvent (juce::MidiMessage::noteOn (1, 60 + k, (juce::uint8) 100), 0);
                e.render (buffer, midi, 256);
            }
            bool ok = apart;
            for (int slot = 0; slot < 8; ++slot)
                ok = ok && e.stepPlace (slot, 0) == ((from[slot] + 5) & 15);
            std::cout << (ok ? "ok   " : "FAIL ") << "Key Step: eight voices with places of their own, five keys on across a patch change" << std::endl;
            failures += ok ? 0 : 1;
        }
        std::cout << (failures == 0 ? "ALL PASS voices" : "FAILED voices") << std::endl;
        return failures == 0 ? 0 : 1;
    }
    if (argc > 1 && juce::String (argv[1]) == "seqtest")
    {
        // Arpeggiator and sequencer checks on the engine alone: which notes start, and when.
        struct Event { juce::int64 t; int note; bool on; };
        auto base = [] { juce::MemoryBlock d ((size_t) Rev2Params::dataSize, true); d[139] = d[1024 + 139] = 1; return d; };   // sequencer type Poly, not playing
        auto set = [] (juce::MemoryBlock& d, int offset, int value) { d[(size_t) offset] = (char) value; };
        auto run = [] (const juce::MemoryBlock& program, bool seqPlay, std::vector<int> keys, int block, double seconds)
        {
            Rev2Engine e;
            std::vector<Event> events;
            e.noteLog = [&events] (juce::int64 t, int, int note, bool on) { events.push_back ({ t, note, on }); };
            e.prepare (48000.0);
            if (const char* nz = std::getenv ("REV2_NOISE_DB")) e.setNoiseFloor (juce::Decibels::decibelsToGain ((float) std::atof (nz)));
            e.setProgram (static_cast<const juce::uint8*> (program.getData()), (int) program.getSize());
            e.setTempo (0.0);
            e.setSequencerPlaying (seqPlay);
            juce::AudioBuffer<float> buffer (2, block);
            const int total = (int) (48000.0 * seconds);
            for (int done = 0; done < total; done += block)
            {
                juce::MidiBuffer midi;
                if (done == 0)
                    for (int k : keys)
                        midi.addEvent (juce::MidiMessage::noteOn (1, k, (juce::uint8) 100), 0);
                e.render (buffer, midi, block);
            }
            return events;
        };
        auto ons = [] (const std::vector<Event>& ev) { std::vector<int> n; for (auto& e : ev) if (e.on) n.push_back (e.note); return n; };
        auto show = [] (const std::vector<int>& v) { juce::String s; for (int x : v) s << x << " "; return s; };
        int failures = 0;
        auto expect = [&] (const char* name, const std::vector<int>& got, const std::vector<int>& want)
        {
            const bool ok = got.size() >= want.size() && std::equal (want.begin(), want.end(), got.begin());
            std::cout << (ok ? "ok   " : "FAIL ") << name << ": " << show (std::vector<int> (got.begin(), got.begin() + (long) juce::jmin (got.size(), want.size() + 2))) << std::endl;
            failures += ok ? 0 : 1;
        };

        // Arpeggiator: 120 bpm, sixteenths, so a step every 6000 samples at 48 kHz.
        auto arp = base();
        set (arp, 130, 120); set (arp, 131, 6); set (arp, 136, 1); set (arp, 133, 1);   // on, 2 octaves
        set (arp, 132, 0);
        auto ev = run (arp, false, { 64, 60, 67 }, 256, 1.6);
        expect ("arp up 2 oct", ons (ev), { 60, 64, 67, 72, 76, 79, 60, 64 });
        {
            std::vector<juce::int64> t;
            for (auto& e : ev) if (e.on) t.push_back (e.t);
            bool timing = t.size() > 8;
            for (size_t i = 1; timing && i < 9; ++i)
                timing = std::abs ((t[i] - t[i - 1]) - 6000) <= 16;
            bool gate = false;
            for (auto& e : ev) if (! e.on) { gate = std::abs ((e.t - t[0]) - 3000) <= 32; break; }
            std::cout << (timing ? "ok   " : "FAIL ") << "arp step every 6000 samples" << std::endl
                      << (gate ? "ok   " : "FAIL ") << "arp gate is half a step" << std::endl;
            failures += (timing ? 0 : 1) + (gate ? 0 : 1);
        }
        // The same notes whatever the host block size.
        {
            const auto a = run (arp, false, { 64, 60, 67 }, 100, 1.6), b = run (arp, false, { 64, 60, 67 }, 1024, 1.6);
            bool same = a.size() == b.size();
            for (size_t i = 0; same && i < a.size(); ++i)
                same = a[i].note == b[i].note && a[i].on == b[i].on && std::abs (a[i].t - b[i].t) <= 16;
            std::cout << (same ? "ok   " : "FAIL ") << "block size 100 and 1024 give the same notes and times (" << a.size() << " events)" << std::endl;
            failures += same ? 0 : 1;
        }
        set (arp, 132, 1);  expect ("arp down", ons (run (arp, false, { 64, 60, 67 }, 256, 1.6)), { 79, 76, 72, 67, 64, 60, 79 });
        set (arp, 132, 2);  set (arp, 133, 0);
        expect ("arp up+down", ons (run (arp, false, { 64, 60, 67 }, 256, 1.6)), { 60, 64, 67, 64, 60, 64, 67 });
        set (arp, 132, 4);  expect ("arp assign", ons (run (arp, false, { 64, 60, 67 }, 256, 1.6)), { 64, 60, 67, 64, 60 });
        set (arp, 132, 0);  set (arp, 134, 1);
        expect ("arp repeats 1", ons (run (arp, false, { 64, 60, 67 }, 256, 1.6)), { 60, 60, 64, 64, 67, 67, 60 });

        // Gated sequencer: step, step, rest, then reset back to the first step.
        auto gated = base();
        set (gated, 130, 120); set (gated, 131, 6); set (gated, 139, 0); set (gated, 138, 0); set (gated, 111, 1);
        set (gated, 140, 0); set (gated, 141, 24); set (gated, 142, 127); set (gated, 143, 126);
        ev = run (gated, true, { 60 }, 256, 1.0);
        {
            std::vector<juce::int64> t;
            for (auto& e : ev) if (e.on) t.push_back (e.t);
            // Steps 0 and 1 sound, step 2 rests, step 3 resets to step 0 and sounds: gaps 6000, 12000, 6000, 12000.
            const bool ok = t.size() >= 5 && std::abs (t[1] - t[0] - 6000) <= 16 && std::abs (t[2] - t[1] - 12000) <= 16
                         && std::abs (t[3] - t[2] - 6000) <= 16 && std::abs (t[4] - t[3] - 12000) <= 16;
            std::cout << (ok ? "ok   " : "FAIL ") << "gated seq: rest and reset" << std::endl;
            failures += ok ? 0 : 1;
        }
        {
            // The gated sequencer has no Play button: it runs whenever a note is held.
            const bool ok = ons (run (gated, false, { 60 }, 256, 1.0)).size() >= 5;
            std::cout << (ok ? "ok   " : "FAIL ") << "gated seq runs without Play" << std::endl;
            failures += ok ? 0 : 1;
        }
        {
            // It gates the keys even with no destination on any track. Set to Poly and not playing,
            // it leaves them alone.
            auto bare = gated;
            set (bare, 111, 0);
            const bool gates = ons (run (bare, false, { 60 }, 256, 1.0)).size() >= 5;
            std::cout << (gates ? "ok   " : "FAIL ") << "gated seq runs with no destination" << std::endl;
            failures += gates ? 0 : 1;
            set (bare, 139, 1);
            const bool once = ons (run (bare, false, { 60 }, 256, 1.0)).size() == 1;
            std::cout << (once ? "ok   " : "FAIL ") << "key plays once when nothing is running" << std::endl;
            failures += once ? 0 : 1;
        }

        // Poly sequencer: C, D tied over a step, rest, E with a second voice, then the end.
        auto poly = base();
        set (poly, 130, 120); set (poly, 131, 6); set (poly, 139, 1);
        const int notes[] = { 60, 62, 62 | 0x80, 60, 64 }, vels[] = { 228, 228, 128, 128, 228 };
        for (int i = 0; i < 5; ++i) { set (poly, 256 + i, notes[i]); set (poly, 320 + i, vels[i]); }
        set (poly, 384 + 4, 67); set (poly, 448 + 4, 200);
        ev = run (poly, true, { 62 }, 256, 1.0);     // held D: everything a tone up
        expect ("poly seq transposed", ons (ev), { 62, 64, 66, 69, 62, 64 });
        {
            // The tied D (sounding as E, 64) must last a step and a half, not half a step.
            juce::int64 on = -1, off = -1;
            for (auto& e : ev)
            {
                if (e.on && e.note == 64 && on < 0) on = e.t;
                else if (! e.on && e.note == 64 && on >= 0 && off < 0) off = e.t;
            }
            const bool ok = on >= 0 && off >= 0 && std::abs ((off - on) - 9000) <= 32;
            std::cout << (ok ? "ok   " : "FAIL ") << "poly seq tie holds the note (" << (off - on) << " samples)" << std::endl;
            failures += ok ? 0 : 1;
        }
        // In a playing song the song position is the sequencer's clock, 48 ticks to the beat. Keys a
        // little before, on or after a beat; block sizes that don't divide the beat; a song that starts
        // part way through; one that loops; one that speeds up.
        {
            auto inSong = [&] (double startBeat, double keyBeat, int block, double bpm, double bpmAfter, double loopEnd)
            {
                Rev2Engine e;
                std::vector<double> beats;                          // of every step, counted without the loop
                std::vector<std::pair<juce::int64, double>> at;     // block starts and their beats
                e.noteLog = [&] (juce::int64 t, int, int, bool on)
                {
                    if (! on) return;
                    size_t i = at.size() - 1;
                    while (i > 0 && at[i].first > t) --i;
                    beats.push_back (at[i].second + (double) (t - at[i].first) * bpm / 60.0 / 48000.0);
                };
                e.prepare (48000.0);
                auto d = gated;
                set (d, 142, 24);                                   // no rest: three steps, then round again
                e.setProgram (static_cast<const juce::uint8*> (d.getData()), (int) d.getSize());
                juce::AudioBuffer<float> buffer (2, block);
                double beat = startBeat, song = startBeat;
                bool sent = false;
                const double wasBpm = bpm;
                for (juce::int64 done = 0; beat < keyBeat + 3.0; done += block)
                {
                    bpm = beat < keyBeat + 1.1 ? wasBpm : bpmAfter;
                    const double length = block * bpm / 60.0 / 48000.0;
                    at.push_back ({ done, beat });
                    e.setTempo (bpm, song);
                    juce::MidiBuffer midi;
                    if (! sent && beat + length > keyBeat)
                    {
                        midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), juce::jlimit (0, block - 1, (int) std::lround ((keyBeat - beat) / length * block)));
                        sent = true;
                    }
                    e.render (buffer, midi, block);
                    beat += length;  song += length;
                    if (song >= loopEnd) song -= 4.0;
                }
                return beats;
            };
            auto checkSong = [&] (const char* name, const std::vector<double>& got, double first, double grid)
            {
                // Within 1 ms of where they should be, at 120 beats a minute.
                bool ok = got.size() >= 11 && std::abs (got[0] - first) < 0.002;
                double worst = 0.0;
                for (size_t i = 1; i < got.size(); ++i)
                    worst = juce::jmax (worst, std::abs (got[i] - (grid + 0.25 * (double) i)));
                ok = ok && worst < 0.002;
                std::cout << (ok ? "ok   " : "FAIL ") << name << ": first step at beat " << juce::String (got.empty() ? -1.0 : got[0], 4) << ", the others within " << juce::String (worst * 500.0, 2) << " ms" << std::endl;
                failures += ok ? 0 : 1;
            };
            for (int block : { 64, 441, 1024 })
            {
                checkSong ("song: key on the beat",          inSong (6.37, 8.0,    block, 120, 120, 1e9), 8.0,   8.0);
                checkSong ("song: key 4 ms early",           inSong (6.37, 7.992,  block, 120, 120, 1e9), 8.0,   8.0);
                checkSong ("song: key 2 ms late",            inSong (6.37, 8.004,  block, 120, 120, 1e9), 8.004, 8.0);
                checkSong ("song: key 6 ms late, next tick", inSong (6.37, 8.012,  block, 120, 120, 1e9), 8.0 + 1.0 / 48.0, 8.0 + 1.0 / 48.0);
                checkSong ("song: loops under the key",      inSong (6.37, 8.0,    block, 120, 120, 9.0), 8.0,   8.0);
                checkSong ("song: speeds up",                inSong (6.37, 8.0,    block, 120, 150, 1e9), 8.0,   8.0);
            }
        }
        // Unison key priority (Key Mode): which key sounds as keys go down and come up.
        {
            auto sounding = [&] (int keyMode, std::vector<std::pair<int, bool>> keys)
            {
                auto d = base();
                set (d, 123, 1); set (d, 124, 1); set (d, 122, keyMode);      // unison on, 2 voices
                Rev2Engine e;
                e.prepare (48000.0);
                e.setProgram (static_cast<const juce::uint8*> (d.getData()), (int) d.getSize());
                juce::AudioBuffer<float> buffer (2, 512);          // 10.7 ms: longer than a retrigger's wait
                std::vector<int> got;
                for (auto& k : keys)
                {
                    juce::MidiBuffer midi;
                    midi.addEvent (k.second ? juce::MidiMessage::noteOn (1, k.first, (juce::uint8) 100) : juce::MidiMessage::noteOff (1, k.first), 0);
                    e.render (buffer, midi, 512);
                    got.push_back (e.soundingNote (0));
                }
                return got;
            };
            const std::vector<std::pair<int, bool>> keys { { 60, true }, { 64, true }, { 55, true }, { 55, false }, { 60, false }, { 64, false } };
            expect ("unison low note",  sounding (0, keys), { 60, 60, 55, 60, 64, -1 });
            expect ("unison high note", sounding (1, keys), { 60, 64, 64, 64, 64, -1 });
            expect ("unison last note", sounding (2, keys), { 60, 64, 55, 64, 64, -1 });
            expect ("unison last note retrigger", sounding (5, keys), { 60, 64, 55, 64, 64, -1 });
            // A key that retriggers while another is held starts 8.5 ms later.
            {
                auto d = base();
                set (d, 123, 1); set (d, 124, 1); set (d, 122, 5);
                Rev2Engine e;
                e.prepare (48000.0);
                e.setProgram (static_cast<const juce::uint8*> (d.getData()), (int) d.getSize());
                juce::AudioBuffer<float> buffer (2, 256);
                juce::MidiBuffer first, second, none;
                first.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
                second.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 0);
                std::vector<int> got;
                e.render (buffer, first, 256);   got.push_back (e.soundingNote (0));
                e.render (buffer, second, 256);  got.push_back (e.soundingNote (0));   // 5.3 ms on: still waiting
                e.render (buffer, none, 256);    got.push_back (e.soundingNote (0));   // 10.7 ms on: started
                expect ("unison retrigger waits 8.5 ms", got, { 60, 60, 64 });
            }
        }

        std::cout << (failures == 0 ? "ALL PASS" : "FAILURES: ") << (failures == 0 ? juce::String() : juce::String (failures)) << std::endl;
        return failures;
    }
    if (argc > 4 && juce::String (argv[1]) == "play")
    {
        // Plays the first program in a folder of .syx files on the soft synth, from a text file
        // of notes ("seconds note velocity length" per line), into a WAV: for A/B against a PRINT.
        // Anything after the WAV's name changes the patch first, as name=value with "a:" or "b:"
        // in front for one layer: "a:fxon=0" prints with layer A's effect off.
        proc.setPresetFolder (juce::File (argv[2]));
        proc.soundMode = 2;
        const double rate = 48000.0;
        const int block = 64;
        proc.setPlayConfigDetails (0, 2, rate, block);
        proc.prepareToPlay (rate, block);
        if (proc.getPresets().empty()) { std::cout << "no presets" << std::endl; return 1; }
        proc.loadPreset (0);
        for (int i = 5; i < argc; ++i)
        {
            const juce::String arg (argv[i]);
            const auto name = arg.upToFirstOccurrenceOf ("=", false, false);
            const int value = arg.fromFirstOccurrenceOf ("=", false, false).getIntValue();
            const bool onlyA = name.startsWith ("a:"), onlyB = name.startsWith ("b:");
            if (auto* def = Rev2Params::find (onlyA || onlyB ? name.substring (2) : name))
            {
                for (int layer = 0; layer < (def->global ? 1 : 2); ++layer)
                    if (! (onlyA && layer == 1) && ! (onlyB && layer == 0))
                        proc.setValue (*def, layer, value);
            }
            else
                std::cout << "unknown parameter " << name << std::endl;
        }
        struct Ev { juce::int64 at; int note, vel; };
        std::vector<Ev> events;
        double end = 0.0;
        for (auto line : juce::StringArray::fromLines (juce::File (argv[3]).loadFileAsString()))
        {
            auto t = juce::StringArray::fromTokens (line.trim(), " \t", "");
            if (t.size() < 4) continue;
            const double on = t[0].getDoubleValue(), len = t[3].getDoubleValue();
            events.push_back ({ (juce::int64) (on * rate), t[1].getIntValue(), t[2].getIntValue() });
            events.push_back ({ (juce::int64) ((on + len) * rate), t[1].getIntValue(), 0 });
            end = juce::jmax (end, on + len + 3.0);
        }
        std::sort (events.begin(), events.end(), [] (const Ev& a, const Ev& b) { return a.at < b.at; });
        const auto total = (juce::int64) (end * rate);
        juce::AudioBuffer<float> out (2, (int) total), buffer (2, block);
        size_t next = 0;
        for (juce::int64 pos = 0; pos + block <= total; pos += block)
        {
            juce::MidiBuffer midi;
            while (next < events.size() && events[next].at < pos + block)
            {
                const auto& e = events[next++];
                const int offset = (int) juce::jlimit ((juce::int64) 0, (juce::int64) block - 1, e.at - pos);
                midi.addEvent (e.vel > 0 ? juce::MidiMessage::noteOn (1, e.note, (juce::uint8) e.vel)
                                         : juce::MidiMessage::noteOff (1, e.note), offset);
            }
            buffer.clear();
            proc.processBlock (buffer, midi);
            for (int c = 0; c < 2; ++c)
                out.copyFrom (c, (int) pos, buffer, c, 0, block);
        }
        const juce::File wav (argv[4]);
        wav.deleteFile();
        if (auto stream = wav.createOutputStream())
            if (auto w = std::unique_ptr<juce::AudioFormatWriter> (juce::WavAudioFormat().createWriterFor (stream.release(), rate, 2, 24, {}, 0)))
                w->writeFromAudioSampleBuffer (out, 0, out.getNumSamples());
        std::cout << proc.getPresets()[0].name << ": " << events.size() / 2 << " notes" << std::endl;
        return 0;
    }
    // Deleting presets, and writing to the Rev2's own slots, against a pretend Rev2.
    if (argc > 2 && juce::String (argv[1]) == "slottest")
    {
        bool ok = true;
        const auto check = [&ok] (bool condition, const char* what)
        {
            if (! condition) { ok = false; std::cout << "FAIL " << what << std::endl; }
        };
        const auto folder = juce::File::createTempFile ("slottest");
        folder.createDirectory();
        const auto bankFile = folder.getChildFile ("Bank.syx");
        juce::File (argv[2]).copyFileTo (bankFile);
        Rev2LinkProcessor proc;
        const auto previous = proc.getPresetFolder();
        proc.setPresetFolder (folder);
        const auto total = (int) proc.getPresets().size();
        check (total > 100, "bank loaded");

        // Delete inside a bank: hidden, bank file untouched, and it comes back.
        const auto bankBytes = bankFile.getSize();
        check (! proc.hasOwnFile (5) && proc.deletePreset (5).wasOk() && proc.isHidden (5), "hide a preset inside a bank");
        check ((int) proc.filteredPresets().size() == total - 1 && bankFile.getSize() == bankBytes, "hidden preset leaves the list, file untouched");
        {
            Rev2LinkProcessor second;      // another track sees it too
            second.rescanPresets();
            check (second.isHidden (5), "hidden is kept in the preset folder");
        }
        auto f = proc.getBrowseFilter();
        f.showHidden = true;
        proc.setBrowseFilter (f);
        check ((int) proc.filteredPresets().size() == total, "show hidden");
        f.showHidden = false;
        proc.setBrowseFilter (f);
        proc.unhidePreset (5);
        check (! proc.isHidden (5) && (int) proc.filteredPresets().size() == total, "unhide");

        // Delete a preset in a file of its own: the file goes to the Trash.
        juce::File ("~/.local/share/Trash/files").createDirectory();   // where JUCE looks on Linux
        proc.loadPreset (7);
        check (proc.savePresetAs ("Bin Me", PresetTags::bass).wasOk(), "save a single preset");
        const auto own = proc.getCurrentPreset();
        const auto ownFile = folder.getChildFile ("Saved/Bin Me.syx");
        check (own >= 0 && proc.hasOwnFile (own) && ownFile.existsAsFile(), "saved preset has its own file");
        proc.setFavourite (own, true);
        check (proc.deletePreset (own).wasOk() && ! ownFile.existsAsFile() && (int) proc.getPresets().size() == total, "single preset goes to the Trash");
        check (! folder.getChildFile ("Preset Tags.json").loadFileAsString().contains ("Bin Me"), "its star and type are forgotten");

        // Favourites plan: starred, not hidden, in library order, then Init to the end.
        for (int i : { 3, 10, 20 })
            proc.setFavourite (i, true);
        proc.deletePreset (10);
        juce::String problem;
        const auto plan = proc.favouritesPlan (problem);
        const auto init = Rev2LinkProcessor::initProgram();
        check (plan.size() == 512 && problem.isEmpty(), "plan fills 512 slots");
        if (plan.size() == 512)
        {
            check (plan[0].data == proc.getPresets()[3].data && plan[1].data == proc.getPresets()[20].data, "favourites first, hidden one left out");
            bool rest = true, places = true;
            for (size_t i = 0; i < plan.size(); ++i)
            {
                rest = rest && (i < 2 || plan[i].data == init);
                places = places && plan[i].bank == (int) i / 128 && plan[i].slot == (int) i % 128 && plan[i].bank < 4;
            }
            check (rest, "spare slots are Init");
            check (places, "slots run U1 P001 to U4 P128");
        }
        check ((int) init.getSize() == Rev2Params::dataSize && juce::String::fromUTF8 (static_cast<const char*> (init.getData()) + Rev2Params::nameOffset, 4) == "Init", "Init program");

        // A pretend Rev2: 8 banks of 128, factory banks refuse writes like the real one.
        struct Synth
        {
            std::vector<juce::MemoryBlock> slots;
            int writes = 0, factoryWrites = 0, requests = 0;
            bool answers = true, takesWrites = true;
            int fiddle = 0;      // bytes it changes on the way in
        } synth;
        for (int i = 0; i < 1024; ++i)
        {
            auto d = proc.getPresets()[(size_t) (i % total)].data;
            d.setSize ((size_t) Rev2Params::dataSize);
            d[300] = (char) (i & 0x7f);     // make every slot different
            d[301] = (char) (i >> 7);
            synth.slots.push_back (d);
        }
        const auto original = synth.slots;
        const auto backups = folder.getChildFile ("Rev2 Backups");
        size_t expectBackup = 0;
        bool backupFirst = true;
        Rev2SlotJob job;
        Rev2SlotJob::Summary summary;
        bool finished = false;
        job.onFinished = [&] (const Rev2SlotJob::Summary& s) { summary = s; finished = true; };
        job.request = [&] (int bank, int slot)
        {
            ++synth.requests;
            if (synth.answers)
                job.received (Rev2SlotJob::makeProgramDump (bank, slot, synth.slots[(size_t) (bank * 128 + slot)]));
        };
        job.send = [&] (const juce::MemoryBlock& bytes)
        {
            const auto* d = static_cast<const juce::uint8*> (bytes.getData());
            if (! Rev2Patch::isProgramDump (d, (int) bytes.getSize()))
                return;
            ++synth.writes;
            // By the first write, a whole backup must already be on disk.
            size_t saved = 0;
            for (auto& dir : backups.findChildFiles (juce::File::findDirectories, false))
                saved = juce::jmax (saved, Rev2SlotJob::readBackup (dir).size());
            backupFirst = backupFirst && saved >= expectBackup;
            if (d[3] > 3) { ++synth.factoryWrites; return; }
            if (! synth.takesWrites)
                return;
            auto data = Rev2Patch::unpack (d + 5, (int) bytes.getSize() - 5);
            data.setSize ((size_t) Rev2Params::dataSize);
            for (int i = 0; i < synth.fiddle; ++i)
                data[(size_t) (900 + i)] = (char) (data[(size_t) (900 + i)] ^ 1);
            synth.slots[(size_t) (d[3] * 128 + d[4])] = data;
        };
        const auto run = [&] (std::vector<Rev2SlotJob::Write> writes, const char* what)
        {
            finished = false;
            summary = {};
            synth.writes = synth.requests = 0;
            expectBackup = writes.size();
            const auto started = job.start (std::move (writes), backups, what);
            for (int i = 0; started.wasOk() && ! finished && i < 5000; ++i)
                job.timerCallback();
            juce::Thread::sleep (1100);    // backup folders are named to the second
            return started;
        };
        const auto userSame = [&] (const std::vector<juce::MemoryBlock>& a)
        {
            for (size_t i = 0; i < 512; ++i)
                if (a[i] != synth.slots[i])
                    return false;
            return true;
        };
        const auto factorySame = [&]
        {
            for (size_t i = 512; i < 1024; ++i)
                if (original[i] != synth.slots[i])
                    return false;
            return true;
        };

        // One slot.
        std::vector<Rev2SlotJob::Write> one (1);
        one[0].bank = 3; one[0].slot = 127; one[0].data = proc.getPresets()[3].data;
        check (run (one, "one slot").wasOk() && finished && summary.ok && summary.written == 1 && synth.writes == 1, "one slot stored and read back");
        check (synth.slots[511] == proc.getPresets()[3].data && backupFirst, "one slot holds the preset, backed up first");
        const auto firstBackup = Rev2SlotJob::readBackup (summary.backup);
        check (firstBackup.size() == 1 && firstBackup[0].bank == 3 && firstBackup[0].slot == 127 && firstBackup[0].data == original[511], "one-slot backup holds what was there");
        check (run (firstBackup, "undo").wasOk() && summary.ok && userSame (original), "one-slot backup restores");

        // All favourites.
        std::vector<juce::MemoryBlock> wanted;
        for (auto& w : plan)
            wanted.push_back (w.data);
        check (run (plan, "favourites").wasOk() && finished && summary.ok, "favourites job finishes");
        check (summary.written + summary.unchanged == 512 && synth.writes == summary.written, "every slot written or already right");
        check (userSame (wanted) && factorySame() && synth.factoryWrites == 0, "U banks hold the plan, factory banks untouched");
        check (backupFirst, "the whole backup was on disk before the first write");
        const auto fullBackup = summary.backup;
        const auto saved = Rev2SlotJob::readBackup (fullBackup);
        bool backupRight = saved.size() == 512 && fullBackup.getChildFile ("Rev2 U1.syx").existsAsFile() && fullBackup.getChildFile ("Rev2 U4.syx").existsAsFile();
        for (auto& w : saved)
            backupRight = backupRight && w.data == original[(size_t) (w.bank * 128 + w.slot)];
        check (backupRight, "backup holds all 512 as they were");

        // Again: nothing to do, nothing sent.
        check (run (plan, "again").wasOk() && summary.ok && summary.written == 0 && summary.unchanged == 512 && synth.writes == 0, "second run writes nothing");

        // Restore.
        check (run (saved, "restore").wasOk() && summary.ok && userSame (original) && factorySame(), "restore puts every slot back");
        proc.rescanPresets();
        check ((int) proc.getPresets().size() == total && proc.slotBackups().size() >= 4, "backups are listed, and aren't presets");

        // Refusals: factory banks, bad slots, short programs, the same slot twice.
        auto bad = one;
        bad[0].bank = 4;
        check (run (bad, "factory").failed() && synth.requests == 0 && synth.writes == 0, "factory bank refused");
        bad = one; bad[0].slot = 128;
        check (run (bad, "slot").failed(), "slot 129 refused");
        bad = one; bad[0].data.setSize (100);
        check (run (bad, "short").failed(), "short program refused");
        bad = one; bad.push_back (one[0]);
        check (run (bad, "twice").failed(), "same slot twice refused");

        // A synth that doesn't answer: no backup, so nothing is written.
        synth.answers = false;
        check (run (plan, "silent").wasOk() && finished && ! summary.ok && synth.writes == 0 && userSame (original), "no reply means no write");
        synth.answers = true;

        // A synth that ignores writes: stops at the first slot, says so.
        synth.takesWrites = false;
        check (run (plan, "deaf").wasOk() && finished && ! summary.ok && synth.writes == 3 && summary.written == 0, "a slot that doesn't take stops the job");
        synth.takesWrites = true;

        // A synth that tidies a few bytes: stored, and reported.
        synth.fiddle = 3;
        check (run (one, "fiddle").wasOk() && summary.ok && summary.written == 1 && summary.different == 1 && summary.differentBytes == 3, "small read-back differences are reported");
        synth.fiddle = 200;
        check (run (one, "mangle").wasOk() && ! summary.ok, "big read-back differences fail");
        synth.fiddle = 0;

        // STOP part way.
        synth.slots = original;
        finished = false;
        expectBackup = 512;
        check (job.start (plan, backups, "stop").wasOk(), "start for stop");
        for (int i = 0; i < 10; ++i)
            job.timerCallback();
        job.stop();
        check (finished && ! summary.ok && ! job.isRunning() && summary.message.contains ("Stopped"), "stop");

        proc.setPresetFolder (previous);
        folder.deleteRecursively();
        std::cout << "slottest " << (ok ? "passed" : "FAILED") << std::endl;
        return ok ? 0 : 1;
    }

    // Preset browser: CANCEL puts the sound back, SAVE AS writes a named, typed preset.
    if (argc > 2 && juce::String (argv[1]) == "browsertest")
    {
        const auto folder = juce::File::createTempFile ("browsertest");
        folder.createDirectory();
        juce::File (argv[2]).copyFileTo (folder.getChildFile ("Bank.syx"));
        Rev2LinkProcessor proc;
        const auto previous = proc.getPresetFolder();
        proc.setPresetFolder (folder);
        bool ok = proc.getPresets().size() > 10;
        proc.loadPreset (3);
        const auto before = proc.getProgram();
        proc.browserRemember();
        proc.loadPreset (10);
        ok = ok && proc.getProgram() != before;
        proc.browserRestore();
        ok = ok && proc.getProgram() == before && proc.getCurrentPreset() == 3;
        const auto count = proc.getPresets().size();
        ok = ok && proc.savePresetAs ("My Test Sound", PresetTags::keys).wasOk();
        ok = ok && proc.getPresets().size() == count + 1 && folder.getChildFile ("Saved/My Test Sound.syx").existsAsFile();
        const auto saved = proc.getCurrentPreset();
        ok = ok && saved >= 0 && proc.getPresets()[(size_t) saved].name == "My Test Sound" && proc.presetType (saved) == PresetTags::keys
                && proc.getPatchName() == "My Test Sound";
        PresetTags::Filter f;
        f.sortColumn = 1;
        proc.setBrowseFilter (f);
        const auto rows = proc.filteredPresets();
        for (size_t i = 1; i < rows.size(); ++i)
            ok = ok && proc.getPresets()[(size_t) rows[i - 1]].name.compareIgnoreCase (proc.getPresets()[(size_t) rows[i]].name) <= 0;
        proc.setPresetFolder (previous);
        folder.deleteRecursively();
        std::cout << "browsertest " << (ok ? "passed" : "FAILED") << std::endl;
        return ok ? 0 : 1;
    }

    if (argc > 2 && juce::String (argv[1]) == "banktry")
    {
        // What BANK TEST does in a session where PRESETS has never been opened, as far as it
        // gets with no Rev2: the preset folder is in the settings, but nothing has read it yet.
        // An optional PNG name draws the SETUP box afterwards.
        proc.setPresetFolder (juce::File (argv[2]));
        Rev2LinkProcessor cold;
        cold.setPlayConfigDetails (2, 2, 48000.0, 256);
        cold.prepareToPlay (48000.0, 256);
        std::cout << "presets before " << cold.getPresets().size() << ", bank test count before " << cold.bankTestCount() << std::endl;
        cold.toggleCalibration (false, true);
        std::cout << "presets after " << cold.getPresets().size() << ", bank test count after " << cold.bankTestCount() << std::endl;
        std::cout << "status: " << cold.getStatus() << std::endl << "note: " << cold.getCalibrationNote (2) << std::endl;
        if (argc > 3)
        {
            Rev2Panel panel (cold);
            panel.showSetupForScreenshot();
            const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), false, 2.0f);
            juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]));
            out.deleteFile();
            juce::FileOutputStream stream (out);
            juce::PNGImageFormat().writeImageToStream (image, stream);
        }
        return 0;
    }
    if (argc > 2 && juce::String (argv[1]) == "bank")
    {
        // Loads every program in a folder of .syx files and plays a chord on the soft synth:
        // checks the parser, and that no factory sound is silent, deafening or unstable.
        proc.setPresetFolder (juce::File (argv[2]));
        proc.soundMode = 2;
        const double rate = 48000.0;
        const int block = 256, blocks = (int) (rate * 1.5) / block;
        proc.setPlayConfigDetails (0, 2, rate, block);
        proc.prepareToPlay (rate, block);
        juce::AudioBuffer<float> buffer (2, block);
        const auto& presets = proc.getPresets();
        int played = 0, passThrough = 0, silent = 0, hot = 0, bad = 0;
        int vintageApplied = 0;
        juce::StringArray silentNames, hotNames, names;
        juce::Array<float> peaks;
        for (int i = 0; i < (int) presets.size(); ++i)
        {
            if (names.size() < 10) names.add (presets[(size_t) i].name);
            if (presets[(size_t) i].data.isEmpty()) { ++passThrough; continue; }
            proc.loadPreset (i);
            if (argc > 3 && juce::String (argv[3]) == "vintage")
            {
                // The same bank with the per-voice character variation applied to every program.
                juce::Random r (i + 1);
                const auto varied = Rev2Variations::make (proc.getProgram(), 5, r);
                if (std::memcmp ((const char*) varied.getData() + 140, (const char*) proc.getProgram().getData() + 140, 64) != 0)
                    ++vintageApplied;
                proc.setProgram (varied, "vintage");
            }
            float peak = 0.0f;
            bool finite = true;
            for (int b = 0; b < blocks; ++b)
            {
                juce::MidiBuffer midi;
                if (b == 2)
                    for (int note : { 48, 60, 64, 67 })
                        midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
                if (b == blocks - 60)
                {
                    for (int note : { 48, 60, 64, 67 })
                        midi.addEvent (juce::MidiMessage::noteOff (1, note), 0);
                    midi.addEvent (juce::MidiMessage::allSoundOff (1), 1);
                }
                buffer.clear();
                proc.processBlock (buffer, midi);
                peak = juce::jmax (peak, buffer.getMagnitude (0, block));
                for (int c = 0; c < 2; ++c)
                    for (int n = 0; n < block; ++n)
                        finite = finite && std::isfinite (buffer.getSample (c, n));
            }
            ++played;
            if (! finite) ++bad;
            if (peak < 0.003f) { ++silent; silentNames.add (presets[(size_t) i].name); }
            if (peak > 0.9f)   { ++hot; hotNames.add (presets[(size_t) i].name + " " + juce::String (peak, 2)); }   // into the output limiter
            peaks.add (peak);
        }
        std::cout << "vintage applied " << vintageApplied << "\n";
        std::cout << "presets " << presets.size() << " played " << played << " passThrough " << passThrough
                  << " silent " << silent << " hot " << hot << " unstable " << bad << std::endl
                  << "peak level, quietest / median / loudest: " << (peaks.sort(), peaks.isEmpty() ? 0.0f : peaks.getFirst()) << " / "
                  << (peaks.isEmpty() ? 0.0f : peaks[peaks.size() / 2]) << " / " << (peaks.isEmpty() ? 0.0f : peaks.getLast()) << std::endl
                  << "first: " << names.joinIntoString (" | ") << std::endl
                  << "silent: " << silentNames.joinIntoString (" | ") << std::endl
                  << "hot: " << hotNames.joinIntoString (" | ") << std::endl;
        return bad == 0 ? 0 : 1;
    }
    if (argc > 2 && juce::String (argv[2]) == "audio")
    {
        // A plain test patch: two saws, filter half open with an envelope, some release.
        auto set = [&data] (const char* id, int v)
        {
            if (auto* d = Rev2Params::find (id))
                for (int layer = 0; layer < (d->global ? 1 : 2); ++layer)
                    data[d->offset + layer * Rev2Params::layerBOffset] = (char) v;
        };
        for (auto& d : Rev2Params::all())
            set (d.id.toRawUTF8(), d.display == Rev2Params::Display::Signed127 ? 127 : d.min);
        set ("osc1freq", 24); set ("osc2freq", 24); set ("osc1shape", 1); set ("osc2shape", 1); set ("osc1key", 1); set ("osc2key", 1);
        set ("osc1fine", 50); set ("osc2fine", 56); set ("mix", 64); set ("cutoff", 70); set ("reso", 40); set ("poles", 1);
        set ("fenvamt", 127 + 50); set ("fenvdecay", 80); set ("fenvsustain", 40); set ("fenvrelease", 70); set ("keyamt", 64);
        set ("aenvamt", 127); set ("aenvdecay", 90); set ("aenvsustain", 100); set ("aenvrelease", 75); set ("volume", 127);
        set ("spread", 60); set ("slop", 10); set ("bendrange", 2); set ("bpm", 120); set ("unisonmode", 0);
        proc.loadEditBufferDump (Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (data.getData()), (int) data.getSize()));
        proc.soundMode = 2;

        const double rate = 48000.0;
        const int block = 256, blocks = (int) (rate * 4.0) / block;
        proc.setPlayConfigDetails (0, 2, rate, block);
        proc.prepareToPlay (rate, block);
        juce::AudioBuffer<float> out (2, block * blocks), buffer (2, block);
        const auto start = juce::Time::getMillisecondCounterHiRes();
        for (int b = 0; b < blocks; ++b)
        {
            juce::MidiBuffer midi;
            if (b == 4)
                for (int note : { 48, 60, 64, 67, 72 })
                    midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 100), 0);
            if (b == blocks / 2)
                for (int note : { 48, 60, 64, 67, 72 })
                    midi.addEvent (juce::MidiMessage::noteOff (1, note), 0);
            buffer.clear();
            proc.processBlock (buffer, midi);
            for (int c = 0; c < 2; ++c)
                out.copyFrom (c, b * block, buffer, c, 0, block);
        }
        const auto ms = juce::Time::getMillisecondCounterHiRes() - start;
        bool finite = true;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < out.getNumSamples(); ++i)
                finite = finite && std::isfinite (out.getSample (c, i));
        std::cout << "peak " << out.getMagnitude (0, out.getNumSamples()) << " rmsL " << out.getRMSLevel (0, 0, out.getNumSamples())
                  << " rmsR " << out.getRMSLevel (1, 0, out.getNumSamples())
                  << " tail " << out.getMagnitude (out.getNumSamples() - 4800, 4800)
                  << " finite " << finite << " cpu " << ms / 4000.0 * 100.0 << "% of real time" << std::endl;
        juce::File wavFile (juce::File::getCurrentWorkingDirectory().getChildFile (argv[1]));
        wavFile.deleteFile();
        std::unique_ptr<juce::AudioFormatWriter> w (juce::WavAudioFormat().createWriterFor (wavFile.createOutputStream().release(), rate, 2, 16, {}, 0));
        w->writeFromAudioSampleBuffer (out, 0, out.getNumSamples());
        return 0;
    }

    if (argc > 4 && juce::String (argv[2]) == "extraplan")
    {
        // Rev2Shot x extraplan <folder> <a bank run's manifest.json>: writes what EXTRA TESTS would
        // play into the folder, with its patches taken from that run. calrender then plays it.
        const juce::File from (argv[4]);
        std::vector<std::pair<juce::String, juce::MemoryBlock>> patches;
        const auto manifest = juce::JSON::parse (from);
        if (auto* list = manifest["steps"].getArray())
            for (auto& name : Rev2Calibrator::extraPatchNames())
                for (auto& st : *list)
                    if (st["patchName"].toString().trim().equalsIgnoreCase (name))
                    {
                        juce::MemoryBlock syx;
                        from.getSiblingFile (st["patchFile"].toString()).loadFileAsData (syx);
                        if (syx.getSize() > 5)
                            patches.emplace_back (name, Rev2Patch::unpack (static_cast<const juce::uint8*> (syx.getData()) + 4, (int) syx.getSize() - 5));
                        break;
                    }
        std::cout << patches.size() << " of " << Rev2Calibrator::extraPatchNames().size() << " patches found" << std::endl;
        Rev2Calibrator::writeExtraPlan (juce::File (argv[3]), std::move (patches), 48000.0);
        return 0;
    }
    if (argc > 2 && juce::String (argv[2]) == "extrasteps")
    {
        std::cout << Rev2Calibrator::describeExtraSteps() << std::endl;
        return 0;
    }
    std::cout << "calibration: " << Rev2Calibrator::estimateMinutes() << " minutes, top-up " << Rev2Calibrator::topUpMinutes() << " minutes, extra " << Rev2Calibrator::extraMinutes() << " minutes" << std::endl;
    if (argc > 3 && juce::String (argv[2]) == "patch")     // the panel with a program dump loaded
    {
        juce::MemoryBlock syx;
        juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]).loadFileAsData (syx);
        if (syx.getSize() > 5)
        {
            const auto d = Rev2Patch::unpack (static_cast<const juce::uint8*> (syx.getData()) + 4, (int) syx.getSize() - 5);
            proc.loadEditBufferDump (Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (d.getData()), (int) d.getSize()));
        }
    }
    Rev2Panel panel (proc);
    if (argc > 2 && juce::String (argv[2]) == "setup")
        panel.showSetupForScreenshot();
    if (argc > 2 && juce::String (argv[2]) == "vary")
        panel.showVaryForScreenshot();
    if (argc > 2 && juce::String (argv[2]) == "steps")
        panel.showStepsForScreenshot();
    if (argc > 3 && juce::String (argv[2]) == "presets")
    {
        proc.setPresetFolder (juce::File (argv[3]));
        PresetTags::Filter f;
        if (argc > 4) f.type = PresetTags::typeFromName (argv[4]);
        proc.setBrowseFilter (f);
        panel.showPresetsForScreenshot (argc > 5 ? juce::String (argv[5]).getIntValue() : 0);
    }
    const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), false, 2.0f);
    juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argc > 1 ? argv[1] : "panel.png"));
    out.deleteFile();
    juce::FileOutputStream stream (out);
    juce::PNGImageFormat().writeImageToStream (image, stream);
    return 0;
}
