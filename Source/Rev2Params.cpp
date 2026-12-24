#include "Rev2Params.h"

namespace Rev2Params
{
using D = Display;

static const juce::StringArray oscShapes { "Off", "Saw", "Saw/Tri", "Triangle", "Pulse" };
static const juce::StringArray lfoShapes { "Triangle", "Sawtooth", "Rev Saw", "Square", "Random" };
static const juce::StringArray poles { "2 Pole", "4 Pole" };
static const juce::StringArray glideModes { "Fixed Rate", "Fixed Rate A", "Fixed Time", "Fixed Time A" };
static const juce::StringArray keyModes { "Low", "High", "Last", "Low Retrig", "High Retrig", "Last Retrig" };
static const juce::StringArray arpModes { "Up", "Down", "Up/Down", "Random", "Assign" };
static const juce::StringArray arpRanges { "1 Oct", "2 Oct", "3 Oct" };
static const juce::StringArray arpRepeats { "None", "1", "2", "3" };
static const juce::StringArray clockDivides { "1/2", "1/4", "1/8", "1/8 half swing", "1/8 full swing", "1/8 triplet",
                                              "1/16", "1/16 half swing", "1/16 full swing", "1/16 triplet", "1/32", "1/32 triplet", "1/64 triplet" };
static const juce::StringArray layerModes { "Normal", "Stack", "Split" };
static const juce::StringArray panModes { "Alternate", "Fixed" };
static const juce::StringArray seqTypes { "Gated", "Poly" };
static const juce::StringArray seqModes { "Normal", "No Reset", "No Gate", "No Gate/Reset", "Key Step" };
static const juce::StringArray unisonModes { "1 Voice", "2 Voices", "3 Voices", "4 Voices", "5 Voices", "6 Voices", "7 Voices", "8 Voices",
                                             "9 Voices", "10 Voices", "11 Voices", "12 Voices", "13 Voices", "14 Voices", "15 Voices", "16 Voices", "Chord" };
static const juce::StringArray fxTypes { "Off", "Delay Mono", "DDL Stereo", "BBD Delay", "Chorus", "Phaser High", "Phaser Low",
                                          "Phaser Mst", "Flanger 1", "Flanger 2", "Reverb", "Ring Mod", "Distortion", "HP Filter" };
static const juce::StringArray fxDivides { "1/16", "1/16 dot", "1/8 triplet", "1/8", "1/8 dot", "1/4 triplet", "1/4", "1/4 dot", "1/2", "1/2 dot", "1/1" };
static const juce::StringArray modSources { "Off", "Seq 1", "Seq 2", "Seq 3", "Seq 4", "LFO 1", "LFO 2", "LFO 3", "LFO 4",
                                            "Filter Env", "Amp Env", "Env 3", "Pitch Bend", "Mod Wheel", "Pressure", "Breath",
                                            "Foot", "Expression", "Velocity", "Note Number", "Noise", "DC", "Audio Out" };
static const juce::StringArray modDests { "Off", "Osc 1 Freq", "Osc 2 Freq", "Osc All Freq", "Osc Mix", "Noise Level", "Sub Osc Level",
                                          "Osc 1 Shape", "Osc 2 Shape", "Osc All Shape", "Cutoff", "Resonance", "Audio Mod", "VCA Level",
                                          "Pan Spread", "LFO 1 Freq", "LFO 2 Freq", "LFO 3 Freq", "LFO 4 Freq", "LFO All Freq",
                                          "LFO 1 Amt", "LFO 2 Amt", "LFO 3 Amt", "LFO 4 Amt", "LFO All Amt", "Filter Env Amt",
                                          "Amp Env Amt", "Env 3 Amt", "Env All Amt", "Filter Attack", "Amp Attack", "Env 3 Attack",
                                          "Env All Attack", "Filter Decay", "Amp Decay", "Env 3 Decay", "Env All Decay",
                                          "Filter Release", "Amp Release", "Env 3 Release", "Env All Release", "Mod 1 Amt",
                                          "Mod 2 Amt", "Mod 3 Amt", "Mod 4 Amt", "Mod 5 Amt", "Mod 6 Amt", "Mod 7 Amt", "Mod 8 Amt",
                                          "Osc Slop", "FX Mix", "FX Param 1", "FX Param 2" };

static std::vector<Def> build()
{
    std::vector<Def> v {
        // Oscillators
        { "osc1freq",    "Freq",       0,   0, 0, 120, D::Note },
        { "osc1fine",    "Fine",       1,   2, 0, 100, D::Centre50 },
        { "osc1shape",   "Shape",      2,   4, 0, 4,   D::Choice, &oscShapes },
        { "osc1glide",   "Glide",      3,   8, 0, 127, D::Number },
        { "osc1key",     "Key",        4,  10, 0, 1,   D::OnOff },
        { "osc1shapemod","Shape Mod",102,   6, 0, 99,  D::Number },
        { "osc1reset",   "Note Reset", 99, 12, 0, 1,   D::OnOff },
        { "osc2freq",    "Freq",       5,   1, 0, 120, D::Note },
        { "osc2fine",    "Fine",       6,   3, 0, 100, D::Centre50 },
        { "osc2shape",   "Shape",      7,   5, 0, 4,   D::Choice, &oscShapes },
        { "osc2glide",   "Glide",      8,   9, 0, 127, D::Number },
        { "osc2key",     "Key",        9,  11, 0, 1,   D::OnOff },
        { "osc2shapemod","Shape Mod",103,   7, 0, 99,  D::Number },
        { "osc2reset",   "Note Reset",104, 13, 0, 1,   D::OnOff },
        { "sync",        "Sync",      10,  17, 0, 1,   D::OnOff },
        { "glidemode",   "Glide Mode",11,  18, 0, 3,   D::Choice, &glideModes },
        { "glide",       "Glide",    111,  19, 0, 1,   D::OnOff },
        { "slop",        "Slop",      12,  21, 0, 127, D::Number },
        { "mix",         "Osc Mix",   13,  14, 0, 127, D::Number },
        { "noise",       "Noise",     14,  16, 0, 127, D::Number },
        { "sub",         "Sub Osc",  110,  15, 0, 127, D::Number },

        // Low-pass filter
        { "cutoff",      "Cutoff",    15,  22, 0, 164, D::Number },
        { "reso",        "Resonance", 16,  23, 0, 127, D::Number },
        { "keyamt",      "Key Amt",   17,  24, 0, 127, D::Number },
        { "audiomod",    "Audio Mod", 18,  25, 0, 127, D::Number },
        { "poles",       "4 Pole",    19,  26, 0, 1,   D::OnOff },
        { "fenvamt",     "Env Amt",   20,  32, 0, 254, D::Signed127 },
        { "fenvvel",     "Velocity",  21,  35, 0, 127, D::Number },
        { "fenvdelay",   "Delay",     22,  38, 0, 127, D::Number },
        { "fenvattack",  "Attack",    23,  41, 0, 127, D::Number },
        { "fenvdecay",   "Decay",     24,  44, 0, 127, D::Number },
        { "fenvsustain", "Sustain",   25,  47, 0, 127, D::Number },
        { "fenvrelease", "Release",   26,  50, 0, 127, D::Number },

        // Amplifier
        { "spread",      "Pan Spread",28,  29, 0, 127, D::Number },
        { "volume",      "Volume",    29,  28, 0, 127, D::Number },
        { "vcalevel",    "VCA Level", 98,  27, 0, 127, D::Number },
        { "aenvamt",     "Env Amt",   30,  33, 0, 127, D::Number },
        { "aenvvel",     "Velocity",  31,  36, 0, 127, D::Number },
        { "aenvdelay",   "Delay",     32,  39, 0, 127, D::Number },
        { "aenvattack",  "Attack",    33,  42, 0, 127, D::Number },
        { "aenvdecay",   "Decay",     34,  45, 0, 127, D::Number },
        { "aenvsustain", "Sustain",   35,  48, 0, 127, D::Number },
        { "aenvrelease", "Release",   36,  51, 0, 127, D::Number },
        { "panmode",     "Pan Mode", 114, 209, 0, 1,   D::Choice, &panModes },

        // Env 3
        { "env3dest",    "Destination",57, 30, 0, 52,  D::Choice, &modDests },
        { "env3amt",     "Amount",    58,  34, 0, 254, D::Signed127 },
        { "env3vel",     "Velocity",  59,  37, 0, 127, D::Number },
        { "env3delay",   "Delay",     60,  40, 0, 127, D::Number },
        { "env3attack",  "Attack",    61,  43, 0, 127, D::Number },
        { "env3decay",   "Decay",     62,  46, 0, 127, D::Number },
        { "env3sustain", "Sustain",   63,  49, 0, 127, D::Number },
        { "env3release", "Release",   64,  52, 0, 127, D::Number },
        { "env3repeat",  "Repeat",    97,  31, 0, 1,   D::OnOff },

        // Voice, arp and clock
        { "unison",      "Unison",   168, 123, 0, 1,   D::OnOff },
        { "unisondetune","Detune",   167, 208, 0, 16,  D::Number },
        { "unisonmode",  "Voices",   169, 124, 0, 16,  D::Choice, &unisonModes },
        { "keymode",     "Key Mode", 170, 122, 0, 5,   D::Choice, &keyModes },
        { "bendrange",   "Bend Range",113, 20, 0, 12,  D::Number },
        { "arp",         "Arp",      172, 136, 0, 1,   D::OnOff },
        { "arpmode",     "Mode",     173, 132, 0, 4,   D::Choice, &arpModes },
        { "arprange",    "Range",    174, 133, 0, 2,   D::Choice, &arpRanges },
        { "arprepeats",  "Repeats",  177, 134, 0, 3,   D::Choice, &arpRepeats },
        { "arprelatch",  "Relatch",  178, 135, 0, 1,   D::OnOff },
        { "bpm",         "BPM",      179, 130, 30, 250, D::Bpm },
        { "clockdiv",    "Divide",   175, 131, 0, 12,  D::Choice, &clockDivides },
        { "seqtype",     "Seq Type", 183, 139, 0, 1,   D::Choice, &seqTypes },
        { "seqmode",     "Seq Mode", 182, 138, 0, 4,   D::Choice, &seqModes },
        { "layermode",   "Layers",   163, 231, 0, 2,   D::Choice, &layerModes, true },
        { "splitpoint",  "Split",    171, 232, 0, 120, D::Note, nullptr, true },

        // Effect (one per layer)
        { "fxon",        "On",       153, 116, 0, 1,   D::OnOff },
        { "fxtype",      "Effect",   154, 115, 0, 13,  D::Choice, &fxTypes },
        { "fxmix",       "Mix",      155, 117, 0, 127, D::Number },
        { "fxp1",        "Param 1",  156, 118, 0, 255, D::Number },
        { "fxp2",        "Param 2",  157, 119, 0, 127, D::Number },
        { "fxsync",      "Clk Sync", 158, 120, 0, 1,   D::OnOff },

        // Mod wheel and other fixed sources
        { "wheelamt",    "Wheel Amt",116, 101, 0, 254, D::Signed127 },
        { "wheeldest",   "Wheel Dest",117,102, 0, 52,  D::Choice, &modDests },
        { "pressamt",    "Pressure Amt",118,103,0, 254, D::Signed127 },
        { "pressdest",   "Pressure Dest",119,104,0, 52, D::Choice, &modDests },
        { "velamt",      "Velocity Amt",122,107,0, 254, D::Signed127 },
        { "veldest",     "Velocity Dest",123,108,0, 52, D::Choice, &modDests },
    };

    // LFOs 1-4: rate, shape, amount, destination, clock sync, key sync
    for (int i = 0; i < 4; ++i)
    {
        auto add = [&v] (juce::String id, const char* label, int nrpn, int off, int mn, int mx, D d, const juce::StringArray* c = nullptr)
        {
            v.push_back ({ id, label, nrpn, off, mn, mx, d, c });
        };
        const auto n = juce::String (i + 1);
        add ("lfo" + n + "rate",  "Rate",        37 + i * 5, 53 + i, 0, 150, D::Number);
        add ("lfo" + n + "shape", "Shape",       38 + i * 5, 57 + i, 0, 4,   D::Choice, &lfoShapes);
        add ("lfo" + n + "amt",   "Amount",      39 + i * 5, 61 + i, 0, 127, D::Number);
        add ("lfo" + n + "dest",  "Destination", 40 + i * 5, 65 + i, 0, 52,  D::Choice, &modDests);
        add ("lfo" + n + "sync",  "Clock Sync",  41 + i * 5, 69 + i, 0, 1,   D::OnOff);
        add ("lfo" + n + "keysync","Key Sync",  105 + i,     73 + i, 0, 1,   D::OnOff);
    }

    // Mod matrix slots 1-8: source, amount, destination
    for (int i = 0; i < 8; ++i)
    {
        auto add = [&v] (juce::String id, const char* label, int nrpn, int off, int mn, int mx, D d, const juce::StringArray* c = nullptr)
        {
            v.push_back ({ id, label, nrpn, off, mn, mx, d, c });
        };
        const auto n = juce::String (i + 1);
        add ("mod" + n + "src",  "Source",      65 + i * 3, 77 + i, 0, 22,  D::Choice, &modSources);
        add ("mod" + n + "amt",  "Amount",      66 + i * 3, 85 + i, 0, 254, D::Signed127);
        add ("mod" + n + "dest", "Destination", 67 + i * 3, 93 + i, 0, 52,  D::Choice, &modDests);
    }

    // Gated sequencer: four tracks, each a destination and 16 steps (0-125, 126 = reset, 127 = rest).
    for (int t = 0; t < 4; ++t)
    {
        const auto n = juce::String (t + 1);
        v.push_back ({ "seq" + n + "dest", "Destination", 184 + t, 111 + t, 0, 52, D::Choice, &modDests });
        for (int s = 0; s < 16; ++s)
            v.push_back ({ "seq" + n + "step" + juce::String (s + 1), "Step", 192 + 16 * t + s, 140 + 16 * t + s, 0, 127, D::Number });
    }

    // The note value of a synced delay has its own byte and leaves Param 1 alone. Found from the
    // recordings: they held 3 here and gave an 8th note wherever Param 1 stood, and the factory
    // patches with Clk Sync on hold 0 to 7, 4 (dotted 8th) the most after 3. The order is the
    // guide's, from the short end. Its NRPN isn't known, so it goes to the Rev2 with the whole patch.
    // (Kept last: MIDI maps store a parameter's place in this list.)
    v.push_back ({ "fxdiv", "Time", -1, 121, 0, 10, D::Choice, &fxDivides });
    return v;
}

const std::vector<Def>& all()
{
    static const std::vector<Def> defs = build();
    return defs;
}

const Def* find (const juce::String& id)
{
    for (auto& d : all())
        if (id == d.id)
            return &d;
    return nullptr;
}

juce::String noteName (int v)
{
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return juce::String (names[v % 12]) + juce::String (v / 12);
}

juce::String format (const Def& d, int v)
{
    switch (d.display)
    {
        case D::Signed127: return (v - 127 > 0 ? "+" : "") + juce::String (v - 127);
        case D::Centre50:  return (v - 50 > 0 ? "+" : "") + juce::String (v - 50);
        case D::Note:      return noteName (v);
        case D::OnOff:     return v ? "On" : "Off";
        case D::Choice:    return d.choices != nullptr && juce::isPositiveAndBelow (v, d.choices->size()) ? (*d.choices)[v] : juce::String (v);
        case D::Bpm:       return juce::String (v) + " BPM";
        case D::Number:    break;
    }
    return juce::String (v);
}
}
