// Renders the panel to a PNG with a made-up patch, so the look can be checked without a host.
#include "../Source/PluginEditor.h"
#include "../Source/Rev2Patch.h"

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
        juce::StringArray silentNames, hotNames, names;
        for (int i = 0; i < (int) presets.size(); ++i)
        {
            if (names.size() < 10) names.add (presets[(size_t) i].name);
            if (presets[(size_t) i].data.isEmpty()) { ++passThrough; continue; }
            proc.loadPreset (i);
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
            if (peak > 1.5f)   { ++hot; hotNames.add (presets[(size_t) i].name + " " + juce::String (peak, 1)); }
        }
        std::cout << "presets " << presets.size() << " played " << played << " passThrough " << passThrough
                  << " silent " << silent << " hot " << hot << " unstable " << bad << std::endl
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

    std::cout << "calibration: " << Rev2Calibrator::estimateMinutes() << " minutes" << std::endl;
    Rev2Panel panel (proc);
    if (argc > 2 && juce::String (argv[2]) == "setup")
        panel.showSetupForScreenshot();
    if (argc > 2 && juce::String (argv[2]) == "vary")
        panel.showVaryForScreenshot();
    const auto image = panel.createComponentSnapshot (panel.getLocalBounds(), false, 2.0f);
    juce::File out (juce::File::getCurrentWorkingDirectory().getChildFile (argc > 1 ? argv[1] : "panel.png"));
    out.deleteFile();
    juce::FileOutputStream stream (out);
    juce::PNGImageFormat().writeImageToStream (image, stream);
    return 0;
}
