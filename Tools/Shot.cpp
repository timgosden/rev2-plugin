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
