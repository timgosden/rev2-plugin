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

        // Per-voice character, the way old polysynths have it: each voice card is a little out
        // in its own fixed way, so a chord shimmers without the wobble that Slop adds.
        //
        // The Rev2 can do this with the gated sequencer in Key Step mode: every key press moves
        // the sequence on one step, and the voice keeps that step's values. A reset after
        // `voices` steps makes the sequence a table of offsets for that many virtual voices.
        // The technique is described by Jason Cooper ("Voice Component Modeling"); the tables
        // here are our own, drawn fresh each time.
        //
        // Track 1 and 2 tune oscillator 1 and 2 through the mod matrix at amount 1 (roughly 0.4
        // to 0.5 cents a step: not yet measured on the synth), track 3 moves the cutoff and
        // track 4 the envelope decays. The tuning tracks sit around a small centre value and the
        // fine tune knobs come down to match, so an error in that scale stays under one cent.
        bool voiceCharacter (juce::Random& random, int voices = 8)
        {
            static const int centre = 16, fineDown = 7;
            bool done = false;
            for (int layer = 0; layer < 2; ++layer)
            {
                const auto base = (size_t) (layer * Rev2Params::layerBOffset);
                if (base + 204 > data.getSize())
                    continue;
                auto at = [this, base] (int offset) -> juce::uint8& { return ((juce::uint8*) data.getData())[base + (size_t) offset]; };

                // Leave programs alone that already use the gated sequencer.
                if ((at (111) | at (112) | at (113) | at (114)) != 0)
                    continue;
                bool usesSeq = false;
                juce::Array<int> freeSlots;
                for (int i = 0; i < 8; ++i)
                {
                    const int source = at (77 + i), amount = at (85 + i), dest = at (93 + i);
                    if (source >= 1 && source <= 4 && dest != 0 && amount != 127)
                        usesSeq = true;
                    if (source == 0 || dest == 0 || amount == 127)
                        freeSlots.add (i);
                }
                if (usesSeq || freeSlots.size() < 2)
                    continue;

                at (139) = 0;                               // sequencer type: gated
                at (138) = 4;                               // mode: key step
                for (int t = 0; t < 4; ++t)
                    for (int s = 0; s < 16; ++s)
                        at (140 + 16 * t + s) = (juce::uint8) (s == voices ? 126 : 0);

                const int odd = random.nextInt (voices);    // one voice card that is further out
                for (int s = 0; s < voices; ++s)
                {
                    const int lean = random.nextInt (9) - 4 + (s == odd ? (random.nextBool() ? 9 : -9) : 0);
                    at (140 + s)      = (juce::uint8) juce::jlimit (0, 2 * centre + 8, centre + lean + random.nextInt (7) - 3);
                    at (156 + s)      = (juce::uint8) juce::jlimit (0, 2 * centre + 8, centre + lean + random.nextInt (7) - 3);
                    at (172 + s)      = (juce::uint8) random.nextInt (81);     // cutoff
                    at (188 + s)      = (juce::uint8) random.nextInt (101);    // envelope decay
                }

                struct Route { int source, dest, amount; };
                static const Route routes[] = { { 1, 1, 1 }, { 2, 2, 1 }, { 3, 10, 4 }, { 4, 36, 5 } };
                for (int r = 0; r < juce::jmin (4, freeSlots.size()); ++r)
                {
                    const int i = freeSlots[r];
                    at (77 + i) = (juce::uint8) routes[r].source;
                    at (85 + i) = (juce::uint8) (127 + routes[r].amount);
                    at (93 + i) = (juce::uint8) routes[r].dest;
                }
                at (2) = (juce::uint8) juce::jmax (0, (int) at (2) - fineDown);
                at (3) = (juce::uint8) juce::jmax (0, (int) at (3) - fineDown);
                at (21) = (juce::uint8) juce::jlimit (1, 3, (int) at (21) / 5);   // most of the Slop makes way for it
                done = true;
            }
            return done;
        }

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
        case 5: // Vintage: every voice gets its own small, fixed character
            if (! e.voiceCharacter (random))
            {
                e.add ("slop", 28); e.add ("osc2fine", 4);   // no room for it in this program
            }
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
