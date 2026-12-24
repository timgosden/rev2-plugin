#pragma once
#include <juce_core/juce_core.h>

// Prophet Rev2 program parameters: NRPN numbers, byte positions in the unpacked
// program data, and ranges. Taken from the Rev2 MIDI implementation as mapped
// in Edisyn by Sean Luke (Apache 2.0, https://github.com/eclab/edisyn).
// Layer B: NRPN + 2048, data offset + 1024. FX are left out on purpose.
namespace Rev2Params
{
    constexpr int dataSize = 2046;      // unpacked program data
    constexpr int layerBOffset = 1024;
    constexpr int layerBNrpn = 2048;
    constexpr int nameOffset = 235, nameLength = 20;

    enum class Display { Number, Signed127, Centre50, Note, OnOff, Choice, Bpm };

    struct Def
    {
        juce::String id;
        const char* label;
        int nrpn;       // layer A (-1: not known, the whole patch is sent instead)
        int offset;     // layer A
        int min, max;
        Display display;
        const juce::StringArray* choices = nullptr;
        bool global = false; // same for both layers (layer mode, split point)
    };

    const std::vector<Def>& all();
    const Def* find (const juce::String& id);
    juce::String format (const Def& d, int value);
    juce::String noteName (int value); // 0 = C0
}
