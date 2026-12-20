#include "Rev2Variations.h"
#include "Rev2Params.h"

namespace Rev2Variations
{
namespace
{
    struct Editor
    {
        juce::MemoryBlock data;

        void forEachLayer (const juce::String& id, const std::function<int (const Rev2Params::Def&, int)>& change)
        {
            auto* d = Rev2Params::find (id);
            if (d == nullptr)
                return;
            for (int layer = 0; layer < (d->global ? 1 : 2); ++layer)
            {
                const auto offset = (size_t) (d->offset + layer * Rev2Params::layerBOffset);
                if (offset >= data.getSize())
                    continue;
                const int v = (int) (juce::uint8) data[offset];
                data[offset] = (char) juce::jlimit (d->min, d->max, change (*d, v));
            }
        }

        void add (const juce::String& id, int delta)  { forEachLayer (id, [delta] (auto&, int v) { return v + delta; }); }
        void set (const juce::String& id, int value)  { forEachLayer (id, [value] (auto&, int) { return value; }); }
        void atMost (const juce::String& id, int max) { forEachLayer (id, [max] (auto&, int v) { return juce::jmin (v, max); }); }

        void tag (const juce::String& suffix)
        {
            juce::String name;
            for (int i = 0; i < Rev2Params::nameLength; ++i)
                name += (juce::juce_wchar) (juce::uint8) data[(size_t) (Rev2Params::nameOffset + i)];
            name = name.trim().substring (0, Rev2Params::nameLength - suffix.length() - 1) + " " + suffix;
            name = name.paddedRight (' ', Rev2Params::nameLength);
            for (int i = 0; i < Rev2Params::nameLength; ++i)
                data[(size_t) (Rev2Params::nameOffset + i)] = (char) (name[i] & 0x7F);
        }
    };

    const char* const tags[] = { "Brt", "Drk", "Sft", "Pch", "Wide", "Vtg", "Long", "Alt" };
}

const juce::StringArray& names()
{
    static const juce::StringArray n { "BRIGHTER", "DARKER", "SOFTER", "PUNCHIER", "WIDER", "VINTAGE", "LONGER", "SURPRISE ME" };
    return n;
}

juce::MemoryBlock make (const juce::MemoryBlock& base, int kind, juce::Random& random)
{
    Editor e { base };
    if ((int) base.getSize() < Rev2Params::dataSize || ! juce::isPositiveAndBelow (kind, names().size()))
        return base;

    switch (kind)
    {
        case 0: // Brighter
            e.add ("cutoff", 18);  e.add ("fenvamt", 8);  e.add ("keyamt", 10);
            break;
        case 1: // Darker
            e.add ("cutoff", -18); e.add ("fenvamt", -8); e.add ("reso", -6);
            break;
        case 2: // Softer
            e.add ("aenvattack", 22); e.add ("fenvattack", 18); e.add ("aenvrelease", 15);
            e.add ("cutoff", -6);     e.add ("fenvvel", -15);
            break;
        case 3: // Punchier
            e.atMost ("aenvattack", 2); e.atMost ("fenvattack", 2);
            e.add ("fenvdecay", -12);   e.add ("fenvamt", 14); e.add ("aenvvel", 20); e.add ("fenvvel", 15);
            break;
        case 4: // Wider
            e.add ("spread", 45); e.set ("panmode", 0); e.add ("slop", 10); e.add ("osc2fine", 5); e.add ("osc1fine", -3);
            break;
        case 5: // Vintage
            e.add ("slop", 28); e.add ("noise", 6); e.add ("cutoff", -8); e.add ("osc2fine", 4); e.add ("reso", 6);
            break;
        case 6: // Longer
            e.add ("aenvrelease", 28); e.add ("fenvrelease", 28); e.add ("aenvdecay", 18); e.add ("fenvdecay", 18);
            break;
        default: // Surprise me: nudge the main tone controls by up to about 12 percent
            for (auto* id : { "osc1shapemod", "osc2shapemod", "osc2fine", "mix", "sub", "noise", "slop", "cutoff", "reso",
                              "keyamt", "audiomod", "fenvamt", "fenvvel", "fenvattack", "fenvdecay", "fenvsustain", "fenvrelease",
                              "aenvvel", "aenvattack", "aenvdecay", "aenvsustain", "aenvrelease", "spread",
                              "lfo1rate", "lfo1amt", "lfo2rate", "lfo2amt" })
            {
                const float r = random.nextFloat() * 2.0f - 1.0f;
                e.forEachLayer (id, [r] (const Rev2Params::Def& d, int v)
                {
                    return v + juce::roundToInt (r * 0.12f * (float) (d.max - d.min));
                });
            }
            break;
    }

    e.tag (tags[kind]);
    return e.data;
}
}
