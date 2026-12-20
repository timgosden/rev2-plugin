#pragma once
#include <juce_core/juce_core.h>

// Makes alternate versions of a program: small, musical changes applied to both layers.
namespace Rev2Variations
{
    const juce::StringArray& names();

    // base is unpacked program data. Returns a changed copy, with a short tag added to the patch name.
    juce::MemoryBlock make (const juce::MemoryBlock& base, int kind, juce::Random& random);
}
