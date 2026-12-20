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
}
