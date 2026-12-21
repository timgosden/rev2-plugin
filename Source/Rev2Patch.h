#pragma once
#include <juce_core/juce_core.h>

// Helpers for Prophet Rev2 SysEx, from the MIDI implementation in the Rev2 manual.
// DSI manufacturer ID is 0x01 and the Rev2 device ID is 0x2F.
namespace Rev2Patch
{
    constexpr juce::uint8 manufacturerId = 0x01;
    constexpr juce::uint8 deviceId       = 0x2F;
    constexpr juce::uint8 programDump    = 0x02; // F0 01 2F 02 bank prog <packed data> F7
    constexpr juce::uint8 editBufferDump = 0x03; // F0 01 2F 03 <packed data> F7
    constexpr juce::uint8 requestEditBuf = 0x06; // F0 01 2F 06 F7

    // The SysEx bytes WITHOUT the F0/F7 framing, as juce::MidiMessage::createSysExMessage wants.
    juce::MemoryBlock editBufferRequest();

    // True if these bytes (no F0/F7) are an edit buffer dump or a program dump from a Rev2.
    bool isEditBufferDump (const juce::uint8* data, int size);
    bool isProgramDump (const juce::uint8* data, int size);

    // Turns a program dump into an edit buffer dump so it loads into the edit buffer
    // without touching any saved program on the synth.
    juce::MemoryBlock programDumpToEditBuffer (const juce::uint8* data, int size);

    // DSI "packed MS bit" format: every 8 bytes carry 7 data bytes.
    juce::MemoryBlock unpack (const juce::uint8* packed, int size);
    juce::MemoryBlock pack (const juce::uint8* data, int size);

    // Builds an edit buffer dump (no F0/F7) from unpacked program data.
    juce::MemoryBlock makeEditBufferDump (const juce::uint8* data, int size);

    // Best-effort patch name (layer A) from an edit buffer dump. Empty if it can't be read.
    juce::String nameOf (const juce::MemoryBlock& editBufferDumpNoFraming);

    // Translates unpacked Prophet '08 program data (384 bytes) into Rev2 program data, for the
    // soft synth and the panel. The hardware is still sent the original, which it reads itself.
    juce::MemoryBlock fromProphet08 (const juce::uint8* p08, int size);
}
