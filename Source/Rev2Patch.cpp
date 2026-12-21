#include "Rev2Patch.h"

namespace Rev2Patch
{
juce::MemoryBlock editBufferRequest()
{
    const juce::uint8 bytes[] = { manufacturerId, deviceId, requestEditBuf };
    return { bytes, sizeof (bytes) };
}

static bool isRev2 (const juce::uint8* data, int size, juce::uint8 type, int minSize)
{
    return data != nullptr && size >= minSize
        && data[0] == manufacturerId && data[1] == deviceId && data[2] == type;
}

bool isEditBufferDump (const juce::uint8* data, int size)  { return isRev2 (data, size, editBufferDump, 100); }
bool isProgramDump (const juce::uint8* data, int size)     { return isRev2 (data, size, programDump, 100); }

juce::MemoryBlock programDumpToEditBuffer (const juce::uint8* data, int size)
{
    juce::MemoryBlock out;
    if (! isProgramDump (data, size))
        return out;

    const juce::uint8 header[] = { manufacturerId, deviceId, editBufferDump };
    out.append (header, sizeof (header));
    out.append (data + 5, (size_t) (size - 5)); // skip 01 2F 02 bank prog
    return out;
}

juce::MemoryBlock unpack (const juce::uint8* packed, int size)
{
    juce::MemoryBlock out;
    for (int i = 0; i < size; i += 8)
    {
        const auto msbs = packed[i];
        for (int j = 1; j < 8 && i + j < size; ++j)
        {
            const auto b = (juce::uint8) (packed[i + j] | (((msbs >> (j - 1)) & 1) << 7));
            out.append (&b, 1);
        }
    }
    return out;
}

juce::MemoryBlock pack (const juce::uint8* data, int size)
{
    juce::MemoryBlock out;
    for (int i = 0; i < size; i += 7)
    {
        const int n = juce::jmin (7, size - i);
        juce::uint8 msbs = 0;
        for (int j = 0; j < n; ++j)
            msbs |= (juce::uint8) (((data[i + j] >> 7) & 1) << j);
        out.append (&msbs, 1);
        for (int j = 0; j < n; ++j)
        {
            const auto b = (juce::uint8) (data[i + j] & 0x7F);
            out.append (&b, 1);
        }
    }
    return out;
}

juce::MemoryBlock makeEditBufferDump (const juce::uint8* data, int size)
{
    const juce::uint8 header[] = { manufacturerId, deviceId, editBufferDump };
    juce::MemoryBlock out (header, sizeof (header));
    const auto packed = pack (data, size);
    out.append (packed.getData(), packed.getSize());
    return out;
}

juce::String nameOf (const juce::MemoryBlock& dump)
{
    auto* d = static_cast<const juce::uint8*> (dump.getData());
    const auto size = (int) dump.getSize();
    if (! isEditBufferDump (d, size))
        return {};

    const auto data = unpack (d + 3, size - 3);
    constexpr int nameOffset = 235, nameLength = 20; // layer A name
    if ((int) data.getSize() < nameOffset + nameLength)
        return {};

    juce::String name;
    auto* u = static_cast<const juce::uint8*> (data.getData());
    for (int i = 0; i < nameLength; ++i)
    {
        const auto c = u[nameOffset + i];
        if (c < 32 || c > 126)
            return {}; // doesn't look like a name, so don't show junk
        name += (juce::juce_wchar) c;
    }
    return name.trimEnd();
}

juce::MemoryBlock fromProphet08 (const juce::uint8* p, int size)
{
    constexpr int p08Layer = 200, p08Size = 384, rev2Layer = 1024, rev2Size = 2046;
    if (size < p08Size)
        return {};

    juce::MemoryBlock out ((size_t) rev2Size, true);
    auto* r = static_cast<juce::uint8*> (out.getData());

    // The '08's destination list lacks the Rev2's sub oscillator entry, so everything after
    // noise level moves up one. Destinations the Rev2 doesn't have become Off.
    const auto dest = [] (int d) -> juce::uint8 { return (juce::uint8) (d <= 5 ? d : d <= 43 ? d + 1 : 0); };

    for (int layer = 0; layer < 2; ++layer)
    {
        const auto* a = p + layer * p08Layer;
        auto* b = r + layer * rev2Layer;
        const auto copy = [a, b] (int from, int to) { b[to] = a[from]; };

        // Oscillators. '08 shape: 0 off, 1 saw, 2 triangle, 3 saw/triangle, 4-103 pulse width 0-99.
        for (int o = 0; o < 2; ++o)
        {
            const int in = o * 5;
            copy (in, o);              // frequency
            copy (in + 1, 2 + o);      // fine
            const int shape = a[in + 2];
            b[4 + o] = (juce::uint8) (shape == 0 ? 0 : shape == 1 ? 1 : shape == 2 ? 3 : shape == 3 ? 2 : 4);
            b[6 + o] = (juce::uint8) (shape >= 4 ? juce::jmin (99, shape - 4) : 0);
            copy (in + 3, 8 + o);      // glide
            copy (in + 4, 10 + o);     // keyboard on/off
        }
        copy (10, 17);                                  // sync
        copy (11, 18);                                  // glide mode
        b[19] = (a[3] > 0 || a[8] > 0) ? 1 : 0;         // the '08 has no glide switch: glide is on when its rate is above 0
        b[21] = (juce::uint8) juce::jmin (127, a[12] * 8);   // slop is 0-5 on the '08 (estimate of the scale)
        copy (13, 14);  copy (14, 16);                  // mix, noise
        copy (93, 20);                                  // bend range

        // Filter and its envelope
        copy (15, 22);  copy (16, 23);  copy (17, 24);  copy (18, 25);  copy (19, 26);
        copy (20, 32);  copy (21, 35);  copy (22, 38);  copy (23, 41);  copy (24, 44);  copy (25, 47);  copy (26, 50);
        // Amplifier and its envelope
        copy (27, 27);  copy (28, 29);  copy (29, 28);
        copy (30, 33);  copy (31, 36);  copy (32, 39);  copy (33, 42);  copy (34, 45);  copy (35, 48);  copy (36, 51);
        // Envelope 3
        b[30] = dest (a[57]);  copy (58, 34);  copy (59, 37);  copy (60, 40);  copy (61, 43);  copy (62, 46);
        copy (63, 49);  copy (64, 52);  copy (98, 31);

        // LFOs. '08 rates above 150 are the tempo-synced ones; its saw and reverse saw are swapped.
        for (int i = 0; i < 4; ++i)
        {
            const int in = 37 + i * 5, rate = a[in], shape = a[in + 1];
            b[53 + i] = (juce::uint8) (rate > 150 ? juce::jmin (15, rate - 151) : rate);
            b[69 + i] = rate > 150 ? 1 : 0;
            b[57 + i] = (juce::uint8) (shape == 1 ? 2 : shape == 2 ? 1 : juce::jmin (4, shape));
            b[61 + i] = a[in + 2];
            b[65 + i] = dest (a[in + 3]);
            b[73 + i] = a[in + 4];
        }

        // Modulation: four slots on the '08, eight on the Rev2
        for (int i = 0; i < 8; ++i)
        {
            const int in = 65 + i * 3;
            b[77 + i] = (juce::uint8) (i < 4 && a[in] <= 20 ? a[in] : 0);
            b[85 + i] = i < 4 ? a[in + 1] : (juce::uint8) 127;
            b[93 + i] = i < 4 ? dest (a[in + 2]) : (juce::uint8) 0;
        }
        for (int i = 0; i < 5; ++i)        // wheel, pressure, breath, velocity, foot
        {
            b[101 + i * 2] = a[81 + i * 2];
            b[102 + i * 2] = dest (a[82 + i * 2]);
        }

        // Gated sequencer
        for (int t = 0; t < 4; ++t)
        {
            b[111 + t] = dest (a[77 + t]);
            std::memcpy (b + 140 + 16 * t, a + 120 + 16 * t, 16);
        }
        copy (94, 138);                                 // sequencer trigger mode
        b[139] = 0;                                     // gated

        // Clock, arpeggiator and voices
        copy (91, 130);  copy (92, 131);
        static const juce::uint8 arpModes[] = { 0, 1, 2, 4 };          // up, down, up/down, assign
        b[132] = arpModes[juce::jmin (3, (int) a[97])];
        copy (100, 136);
        static const juce::uint8 keyModes[] = { 0, 3, 1, 4, 2, 5 };    // the Rev2 lists the retrigger modes last
        b[122] = keyModes[juce::jmin (5, (int) a[96])];
        copy (99, 123);
        const int unisonMode = a[95];                   // 0 one voice, 1 all voices, 2-4 all voices with more detune
        b[124] = (juce::uint8) (unisonMode == 0 ? 0 : 7);
        static const juce::uint8 detunes[] = { 0, 0, 3, 6, 10 };
        b[208] = detunes[juce::jmin (4, unisonMode)];

        // Name: the '08 has one 16-character name
        std::memset (b + 235, ' ', 20);
        std::memcpy (b + 235, p + 184, 16);
    }
    r[231] = (juce::uint8) juce::jmin (2, (int) p[119]);   // normal, stack, split
    r[232] = p[118];
    return out;
}
}
