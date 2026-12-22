#include "Rev2Calibrator.h"
#include "Rev2Params.h"
#include "Rev2Patch.h"

namespace
{
    constexpr float settleSeconds = 0.25f;   // after sending a patch, before the note
    constexpr float gapSeconds = 0.08f;

    // "a:" or "b:" in front of an id sets that layer only; otherwise both layers.
    void setParam (juce::MemoryBlock& data, const juce::String& name, int value)
    {
        const bool onlyA = name.startsWith ("a:"), onlyB = name.startsWith ("b:");
        const auto id = onlyA || onlyB ? name.substring (2) : name;
        if (auto* d = Rev2Params::find (id))
            for (int layer = 0; layer < (d->global ? 1 : 2); ++layer)
                if (! (onlyA && layer == 1) && ! (onlyB && layer == 0))
                    data[(size_t) (d->offset + layer * Rev2Params::layerBOffset)] = (char) juce::jlimit (d->min, d->max, value);
    }
}

Rev2Calibrator::Rev2Calibrator (Rev2Link& l) : link (l)  { buildSteps(); }
Rev2Calibrator::~Rev2Calibrator()                        { stopTimer(); closeWriter(); thread.stopThread (2000); }

//==============================================================================
void Rev2Calibrator::buildSteps()
{
    using Set = std::vector<std::pair<juce::String, int>>;
    auto add = [this] (juce::String section, juce::String name, Set set, int note = 60, float hold = 0.7f, float release = 0.25f, int velocity = 100)
    {
        Step s;
        s.section = std::move (section);  s.name = std::move (name);  s.set = std::move (set);
        s.note = note;  s.hold = hold;  s.release = release;  s.velocity = velocity;
        steps.push_back (std::move (s));
    };
    auto withExtra = [] (Set a, const Set& b) { a.insert (a.end(), b.begin(), b.end()); return a; };

    const Set noiseOnly { { "osc1shape", 0 }, { "noise", 127 } };
    const Set silentIn  { { "osc1shape", 0 } };                      // nothing into the filter: for self-oscillation
    const Set selfOsc   = withExtra (silentIn, { { "reso", 127 }, { "poles", 1 }, { "cutoff", 84 }, { "keyamt", 0 } });

    // 1. Oscillator shapes and shape mod, across the keyboard
    for (int shape = 1; shape <= 4; ++shape)
        for (int sm : { 0, 25, 50, 75, 99 })
            for (int note : { 36, 48, 60, 72, 84 })
                add ("oscillators", "shape", { { "osc1shape", shape }, { "osc1shapemod", sm } }, note, 0.6f, 0.15f);
    for (int level : { 0, 32, 64, 96, 127 })
    {
        add ("oscillators", "sub", { { "sub", level } }, 48);
        add ("oscillators", "noise", { { "osc1shape", 0 }, { "noise", level } }, 48);
        add ("oscillators", "mix", { { "osc2shape", 4 }, { "osc2shapemod", 50 }, { "osc2freq", 36 }, { "mix", level } }, 48);
    }
    for (int fine : { 0, 25, 50, 75, 100 })
        add ("oscillators", "fine", { { "osc1fine", fine } }, 69, 1.0f);
    for (int freq : { 0, 12, 24, 36, 48, 72, 96, 120 })
        add ("oscillators", "freq", { { "osc1freq", freq } }, 60, 0.6f);
    for (int sync = 0; sync <= 1; ++sync)
        for (int f : { 24, 31, 36, 43, 48 })
            add ("oscillators", "sync", { { "sync", sync }, { "osc2shape", 1 }, { "osc2freq", 24 }, { "osc1freq", f }, { "mix", 0 } }, 48);

    // 2. Filter response to noise and to a low saw
    for (int poles = 0; poles <= 1; ++poles)
        for (int reso : { 0, 32, 64, 96, 127 })
            for (int cutoff = 0; cutoff <= 164; cutoff += 6)
                add ("filter-noise", "response", withExtra (noiseOnly, { { "poles", poles }, { "reso", reso }, { "cutoff", cutoff } }), 60, 0.7f, 0.1f);
    for (int poles = 0; poles <= 1; ++poles)
        for (int reso : { 0, 64, 110 })
            for (int cutoff = 12; cutoff <= 164; cutoff += 12)
                add ("filter-saw", "response", { { "poles", poles }, { "reso", reso }, { "cutoff", cutoff } }, 36, 0.7f, 0.1f);

    // 3. Self-oscillation: where the cutoff really is, and how it tracks keys, envelope, mods
    for (int cutoff = 24; cutoff <= 150; cutoff += 6)
        add ("filter-tuning", "cutoff", withExtra (selfOsc, { { "cutoff", cutoff } }), 60, 0.8f);
    for (int key : { 0, 32, 64, 96, 127 })
        for (int note : { 36, 60, 84 })
            add ("filter-tuning", "keyamt", withExtra (selfOsc, { { "keyamt", key } }), note, 0.8f);
    for (int amt : { 0, 32, 64, 96, 127, 159, 191, 223, 254 })
        add ("filter-tuning", "envamt", withExtra (selfOsc, { { "cutoff", 72 }, { "fenvamt", amt }, { "fenvsustain", 127 } }), 60, 0.8f);
    for (int vel : { 1, 32, 64, 96, 127 })
        for (int velAmt : { 0, 64, 127 })
            add ("filter-tuning", "envvel", withExtra (selfOsc, { { "cutoff", 60 }, { "fenvamt", 127 + 64 }, { "fenvsustain", 127 }, { "fenvvel", velAmt } }), 60, 0.8f, 0.25f, vel);
    for (int amt : { 0, 32, 64, 96, 119, 135, 159, 191, 223, 254 })
        add ("filter-tuning", "dc-to-cutoff", withExtra (selfOsc, { { "cutoff", 84 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 10 } }), 60, 0.8f);
    for (int am : { 0, 32, 64, 96, 127 })
        add ("filter-tuning", "audiomod", { { "cutoff", 70 }, { "reso", 60 }, { "audiomod", am } }, 48, 0.8f);

    // 4. Envelope times. The hold is generous because the real times are what we're measuring.
    const int times[] = { 0, 16, 32, 48, 64, 80, 96, 112, 127 };
    auto guess = [] (int v)   // published attack times for the Rev2, see Rev2Engine.cpp
    {
        static const float knob[] = { 0, 15, 31, 63, 95, 119, 127 };
        static const float secs[] = { 0.003f, 0.031f, 0.135f, 0.605f, 1.83f, 14.22f, 24.66f };
        int i = 0;
        while (i < 5 && (float) v > knob[i + 1]) ++i;
        return secs[i] * std::pow (secs[i + 1] / secs[i], ((float) v - knob[i]) / (knob[i + 1] - knob[i]));
    };
    for (int t : times)
    {
        const float len = juce::jlimit (0.5f, 45.0f, guess (t) * 1.7f + 0.4f);
        add ("amp-envelope", "attack",  { { "aenvattack", t } }, 60, len, 0.2f);
        add ("amp-envelope", "decay",   { { "aenvdecay", t }, { "aenvsustain", 0 } }, 60, len, 0.2f);
        add ("amp-envelope", "release", { { "aenvrelease", t } }, 60, 0.4f, len);
        add ("amp-envelope", "delay",   { { "aenvdelay", t } }, 60, len, 0.2f);
        const Set f = withExtra (selfOsc, { { "cutoff", 36 }, { "fenvamt", 127 + 100 } });
        add ("filter-envelope", "attack",  withExtra (f, { { "fenvattack", t }, { "fenvsustain", 127 } }), 60, len, 0.2f);
        add ("filter-envelope", "decay",   withExtra (f, { { "fenvdecay", t } }), 60, len, 0.2f);
        add ("filter-envelope", "release", withExtra (f, { { "fenvrelease", t }, { "fenvsustain", 127 }, { "aenvrelease", 127 } }), 60, 0.4f, len);
    }
    for (int s : { 0, 32, 64, 96, 127 })
        add ("amp-envelope", "sustain", { { "aenvsustain", s }, { "aenvdecay", 20 } }, 60, 1.0f);

    // 5. Levels and velocity
    for (int v : { 0, 32, 64, 96, 127 })
    {
        add ("levels", "vcalevel", { { "vcalevel", v }, { "aenvamt", 0 } }, 60);
        add ("levels", "aenvamt", { { "aenvamt", v } }, 60);
        add ("levels", "volume", { { "volume", v } }, 60);
        add ("levels", "resonance-loss", { { "reso", v }, { "cutoff", 100 } }, 36);
        for (int velAmt : { 0, 64, 127 })
        {
            // Two envelope amounts, to tell whether velocity adds to the amount or scales it.
            add ("levels", "velocity", { { "aenvvel", velAmt }, { "aenvamt", 40 } }, 60, 0.6f, 0.2f, juce::jmax (1, v));
            add ("levels", "velocity", { { "aenvvel", velAmt }, { "aenvamt", 127 } }, 60, 0.6f, 0.2f, juce::jmax (1, v));
        }
    }
    // Pan spread: the same note 16 times at each setting, so every voice is heard once and its
    // stereo position can be read from the left and right levels.
    for (int spread : { 0, 32, 64, 96, 127 })
        for (int rep = 0; rep < 16; ++rep)
            add ("pan", "pan-spread", { { "osc1shape", 3 }, { "spread", spread } }, 60, 0.5f);

    // 6. LFOs: rate (as tremolo on the VCA), shapes and depth (as vibrato)
    for (int r = 0; r <= 150; r += 10)
    {
        const float period = 1.0f / (r >= 90 ? 8.1758f * std::pow (2.0f, (float) (r - 90) / 12.0f) : 0.0333f * std::pow (240.0f, (float) r / 89.0f));
        add ("lfo", "rate", { { "lfo1rate", r }, { "lfo1shape", 3 }, { "lfo1amt", 127 }, { "lfo1dest", 13 }, { "lfo1keysync", 1 },
                              { "vcalevel", 64 }, { "aenvamt", 0 } }, 60, juce::jlimit (1.5f, 65.0f, period * 2.2f));
    }
    for (int r = 0; r <= 15; ++r)
        add ("lfo", "sync-rate", { { "lfo1rate", r }, { "lfo1sync", 1 }, { "lfo1shape", 3 }, { "lfo1amt", 127 }, { "lfo1dest", 13 },
                                   { "lfo1keysync", 1 }, { "vcalevel", 64 }, { "aenvamt", 0 }, { "bpm", 120 } },
             60, juce::jlimit (1.5f, 10.0f, 0.3f * (float) (32 >> juce::jmin (r, 5))));
    for (int shape = 0; shape <= 4; ++shape)
        add ("lfo", "shape", { { "osc1shape", 3 }, { "lfo1rate", 60 }, { "lfo1shape", shape }, { "lfo1amt", 60 }, { "lfo1dest", 1 }, { "lfo1keysync", 1 } }, 60, 3.0f);
    for (int amt : { 1, 2, 4, 8, 16, 32, 64, 127 })
    {
        add ("lfo", "depth-to-pitch", { { "osc1shape", 3 }, { "lfo1rate", 55 }, { "lfo1shape", 3 }, { "lfo1amt", amt }, { "lfo1dest", 1 }, { "lfo1keysync", 1 } }, 60, 2.5f);
        add ("lfo", "depth-to-cutoff", withExtra (selfOsc, { { "lfo1rate", 55 }, { "lfo1shape", 3 }, { "lfo1amt", amt }, { "lfo1dest", 10 }, { "lfo1keysync", 1 } }), 60, 2.5f);
        add ("lfo", "depth-to-pw", { { "osc1shape", 4 }, { "osc1shapemod", 50 }, { "lfo1rate", 55 }, { "lfo1shape", 3 }, { "lfo1amt", amt }, { "lfo1dest", 7 }, { "lfo1keysync", 1 } }, 48, 2.5f);
    }

    // 7. Mod matrix scale, using a constant source
    for (int amt : { 0, 32, 64, 96, 119, 123, 131, 135, 159, 191, 223, 254 })
        add ("mods", "dc-to-pitch", { { "osc1shape", 3 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 1 } }, 60, 0.7f);
    for (int amt : { 127, 159, 191, 223, 254 })
    {
        add ("mods", "dc-to-vca", { { "vcalevel", 30 }, { "aenvamt", 0 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 13 } }, 60);
        add ("mods", "env3-to-pitch", { { "osc1shape", 3 }, { "env3dest", 1 }, { "env3amt", amt }, { "env3sustain", 127 } }, 60, 0.8f);
    }
    for (int t : times)
        add ("mods", "env3-decay", { { "osc1shape", 3 }, { "env3dest", 1 }, { "env3amt", 200 }, { "env3decay", t } },
             60, juce::jlimit (0.5f, 45.0f, guess (t) * 1.7f + 0.4f));

    // 8. Voice behaviour: slop, unison and glide
    // Slop: long single notes (one voice each, eight voices per setting) to follow each voice's
    // pitch wander over time, then long unison stacks with no detune to hear the voices beat.
    for (int slop : { 0, 16, 32, 64, 127 })
        for (int rep = 0; rep < 8; ++rep)
            add ("slop", "slop", { { "osc1shape", 3 }, { "slop", slop } }, 69, 8.0f);
    for (int slop : { 0, 32, 64, 127 })
        for (int voices : { 1, 15 })
            add ("slop", "slop-unison", { { "osc1shape", 3 }, { "slop", slop }, { "unison", 1 }, { "unisonmode", voices },
                                          { "unisondetune", 0 } }, 57, 30.0f);
    for (int voices : { 1, 3, 7, 15 })
        for (int detune : { 0, 4, 8, 16 })
            add ("voices", "unison", { { "unison", 1 }, { "unisonmode", voices }, { "unisondetune", detune } }, 48, 2.0f);
    for (int mode = 0; mode <= 3; ++mode)
        for (int rate : { 0, 32, 64, 96, 127 })
        {
            add ("voices", "glide", { { "osc1shape", 3 }, { "glide", 1 }, { "glidemode", mode }, { "osc1glide", rate }, { "unison", 1 } }, 72,
                 juce::jlimit (1.0f, 10.0f, guess (rate) * 1.5f + 0.6f));
            steps.back().firstNote = 48;
        }

    // 9. Effects. One effect at a time, with a test sound chosen for what is being measured:
    // a short pluck for delays and reverb (echo spacing, feedback, decay), a steady triangle for
    // pitch sweeps and added harmonics, and noise for notches, combs and filter curves.
    const Set pluck { { "aenvdecay", 28 }, { "aenvsustain", 0 }, { "aenvrelease", 28 }, { "cutoff", 120 } };
    const Set burst = withExtra (noiseOnly, { { "aenvdecay", 20 }, { "aenvsustain", 0 }, { "aenvrelease", 20 } });
    const Set tri   { { "osc1shape", 3 } };
    auto fx = [] (int type, int mix, int p1, int p2, int sync = 0)
    {
        return Set { { "fxon", 1 }, { "fxtype", type }, { "fxmix", mix }, { "fxp1", p1 }, { "fxp2", p2 }, { "fxsync", sync } };
    };
    const int knob255[] = { 0, 32, 64, 96, 128, 160, 192, 224, 255 };
    const int knob127[] = { 0, 32, 64, 96, 127 };

    for (int type = 1; type <= 3; ++type)
    {
        const juce::String sec = type == 1 ? "fx-delay-mono" : type == 2 ? "fx-delay-stereo" : "fx-delay-bbd";
        for (int t : knob255)
            add (sec, "time", withExtra (pluck, fx (type, 64, t, 0)), 60, 0.15f, 1.6f);
        for (int fb : knob127)
            add (sec, "feedback", withExtra (pluck, fx (type, 64, 64, fb)), 60, 0.15f, 5.0f);
        for (int t = 0; t <= 255; t += 15)      // finds where each of the synced values sits on the knob
            add (sec, "sync", withExtra (pluck, withExtra (fx (type, 64, t, 0, 1), { { "bpm", 120 } })), 60, 0.15f, 1.6f);
        for (int bpm : { 60, 90, 150, 240 })
            add (sec, "sync-tempo", withExtra (pluck, withExtra (fx (type, 64, 128, 0, 1), { { "bpm", bpm } })), 60, 0.15f, 1.6f);
        for (int mix : { 0, 16, 32, 48, 64, 80, 96, 112, 127 })
            add (sec, "mix", withExtra (pluck, fx (type, mix, 96, 0)), 60, 0.15f, 1.0f);
        add (sec, "tone", withExtra (burst, fx (type, 64, 128, 110)), 60, 0.15f, 6.0f);   // how each repeat darkens
    }

    for (int type = 4; type <= 9; ++type)
    {
        static const char* names[] = { "fx-chorus", "fx-phaser-high", "fx-phaser-low", "fx-phaser-mst", "fx-flanger-1", "fx-flanger-2" };
        const juce::String sec = names[type - 4];
        const int mix = type >= 8 ? 127 : 64;
        for (int r : knob255)
        {
            const float len = juce::jlimit (3.0f, 22.0f, 2.2f / (0.05f * std::pow (200.0f, (float) r / 255.0f)));
            add (sec, "rate-noise", withExtra (noiseOnly, fx (type, mix, r, 127)), 60, len, 0.3f);
            add (sec, "rate-tone",  withExtra (tri, fx (type, mix, r, 127)), 72, len, 0.3f);
        }
        for (int d : knob127)
        {
            add (sec, "depth-noise", withExtra (noiseOnly, fx (type, mix, 110, d)), 60, 5.0f, 0.3f);
            add (sec, "depth-tone",  withExtra (tri, fx (type, mix, 110, d)), 72, 5.0f, 0.3f);
        }
        for (int m : knob127)
            add (sec, "mix", withExtra (noiseOnly, fx (type, m, 110, 100)), 60, 4.0f, 0.3f);
        add (sec, "wet-only-tone", withExtra (tri, fx (type, 127, 110, 127)), 72, 5.0f, 0.3f);
    }

    for (int t : knob255)
    {
        const float tail = juce::jlimit (1.5f, 20.0f, 0.25f * std::pow (48.0f, (float) t / 255.0f) * 1.6f + 1.0f);
        add ("fx-reverb", "time", withExtra (burst, fx (10, 127, t, 64)), 60, 0.15f, tail);
        add ("fx-reverb", "time-pluck", withExtra (pluck, fx (10, 64, t, 64)), 60, 0.15f, tail);
    }
    for (int c : knob127)
        for (int t : { 96, 192 })
            add ("fx-reverb", "color", withExtra (burst, fx (10, 127, t, c)), 60, 0.15f, t == 96 ? 4.0f : 10.0f);
    for (int mix : { 0, 16, 32, 48, 64, 80, 96, 112, 127 })
        add ("fx-reverb", "mix", withExtra (noiseOnly, fx (10, mix, 128, 64)), 60, 2.0f, 4.0f);
    for (int rep = 0; rep < 4; ++rep)             // repeats, to see how much the tail varies by itself
        add ("fx-reverb", "repeat", withExtra (burst, fx (10, 127, 160, 64)), 60, 0.15f, 8.0f);

    for (int t = 0; t <= 255; t += 15)
        add ("fx-ring-mod", "tuning", withExtra (tri, fx (11, 127, t, 0)), 60, 1.0f);
    for (int note : { 36, 60, 84 })
        for (int t : knob255)
            add ("fx-ring-mod", "tracking", withExtra (tri, fx (11, 127, t, 127)), note, 1.0f);
    for (int tr : { 0, 32, 63, 64, 96, 127 })     // where tracking switches on
        add ("fx-ring-mod", "track-switch", withExtra (tri, fx (11, 127, 128, tr)), 72, 1.0f);
    for (int mix : knob127)
        add ("fx-ring-mod", "mix", withExtra (tri, fx (11, mix, 128, 0)), 60, 1.0f);

    for (int gain = 0; gain <= 255; gain += 15)
        add ("fx-distortion", "gain", withExtra (tri, fx (12, 127, gain, 127)), 48, 1.0f);
    for (int vel : { 20, 50, 80, 127 })
        for (int gain : { 64, 128, 255 })
            add ("fx-distortion", "gain-level", withExtra (tri, withExtra (fx (12, 127, gain, 127), { { "aenvvel", 127 } })), 48, 1.0f, 0.25f, vel);
    for (int tone = 0; tone <= 127; tone += 16)
    {
        add ("fx-distortion", "tone-noise", withExtra (noiseOnly, fx (12, 127, 40, tone)), 60, 1.5f);
        add ("fx-distortion", "tone-saw", fx (12, 127, 160, tone), 36, 1.0f);
    }
    for (int mix : knob127)
        add ("fx-distortion", "mix", withExtra (tri, fx (12, mix, 128, 127)), 48, 1.0f);

    for (int reso : { 0, 64, 127 })
        for (int cutoff = 0; cutoff <= 255; cutoff += 15)
            add ("fx-hp-filter", "response", withExtra (noiseOnly, fx (13, 127, cutoff, reso)), 60, 1.5f, 0.15f);
    for (int reso : knob127)
        add ("fx-hp-filter", "resonance", withExtra (noiseOnly, fx (13, 127, 128, reso)), 60, 1.5f, 0.15f);

    // Effect modulation: how far a full-scale constant moves the mix and the two knobs.
    for (int dest = 50; dest <= 52; ++dest)
        for (int amt : { 0, 64, 127, 191, 254 })
            add ("fx-mods", "dc-to-fx", withExtra (pluck, withExtra (fx (1, 48, 96, 48), { { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", dest } })),
                 60, 0.15f, 3.0f);
}

double Rev2Calibrator::estimateMinutes()
{
    static const double minutes = []
    {
        Rev2Link dummyLink;
        Rev2Calibrator c (dummyLink);
        return minutesOf (c.steps);
    }();
    return minutes;
}

//==============================================================================
// The extra run, round 2 (21 Dec 2026, afternoon): aimed at what the scorecard showed was
// furthest off after round 1. Round 1 (audio-rate mods, chorus, stack, unison) is recorded
// in "2026-12-21 1354 extra" and is in the repository history.
void Rev2Calibrator::buildBankSteps()
{
    // Every patch in the bank, effects and arpeggiator off: a chord, then an arpeggio. One
    // patch load each; a file per 50 patches, so a stopped run keeps what it has.
    for (int i = 0; i < (int) bank.size(); ++i)
    {
        auto note = [&] (int n, float hold, float release, std::vector<int> chord, bool keep)
        {
            Step s;
            s.section = "bank-" + juce::String (i / 50 + 1).paddedLeft ('0', 2);
            s.name = keep ? "arpeggio" : "chord";
            s.set = { { "fxon", 0 }, { "arp", 0 } };
            s.note = n;  s.hold = hold;  s.release = release;  s.chord = std::move (chord);
            s.patch = i;  s.keep = keep;  s.gap = 0.0f;
            steps.push_back (std::move (s));
        };
        note (48, 1.2f, 0.5f, { 55, 60, 64 }, false);
        for (int n : { 48, 60, 67, 72, 64, 55 })
            note (n, 0.14f, 0.03f, {}, true);
        steps.back().release = 0.5f;
    }
}

double Rev2Calibrator::bankMinutes (int patches)
{
    return patches * (settleSeconds + 1.7 + 6 * 0.17 + 0.47) / 60.0;
}

void Rev2Calibrator::buildExtraSteps()
{
    using Set = std::vector<std::pair<juce::String, int>>;
    auto add = [this] (juce::String section, juce::String name, Set set, int note = 60, float hold = 1.5f, float release = 0.3f,
                       std::vector<int> chord = {}, bool ownPatch = false)
    {
        Step s;
        s.section = std::move (section);  s.name = std::move (name);  s.set = std::move (set);
        s.note = note;  s.hold = hold;  s.release = release;  s.chord = std::move (chord);  s.ownPatch = ownPatch;
        steps.push_back (std::move (s));
    };
    auto withExtra = [] (Set a, const Set& b) { a.insert (a.end(), b.begin(), b.end()); return a; };
    auto silent = [] (const juce::String& layer)
    {
        return Set { { layer + "osc1shape", 0 }, { layer + "osc2shape", 0 }, { layer + "noise", 0 }, { layer + "sub", 0 } };
    };

    // Round 4 (rounds 1 to 3 are in the git history; their recordings are fitted).
    // A phrase is one patch load and then notes with "keep", so the Rev2 carries its voices,
    // envelopes and drift from note to note as it does when played.
    auto phrase = [&] (const juce::String& section, const juce::String& name, const Set& set)
    {
        auto note = [&] (int n, int velocity, float hold, float release, float gap, std::vector<int> chord = {})
        {
            add (section, name, set, n, hold, release, std::move (chord), true);
            steps.back().velocity = velocity;  steps.back().gap = gap;  steps.back().keep = true;
        };
        const size_t first = steps.size();
        note (48, 100, 1.5f, 1.0f, 0.0f, { 55, 60, 64 });        // chord from silence
        for (int i = 0; i < 2; ++i)
            note (48, 100, 0.6f, 0.2f, 0.0f, { 55, 60, 64 });    // struck again while it rings
        for (int i = 0; i < 6; ++i)
            note (60, 100, 0.12f, 0.05f, 0.0f);                  // fast repeats of one note
        for (int n : { 48, 55, 60, 64, 67, 72, 67, 64 })
            note (n, 100, 0.15f, 0.02f, 0.0f);                   // arpeggio
        for (int velocity : { 30, 64, 100, 127 })
            note (60, velocity, 0.5f, 0.3f, 0.0f);
        note (36, 100, 1.0f, 1.5f, 0.0f, { 48, 55, 64 });        // last chord and its tail
        steps[first].keep = false;
    };

    // 1. The grabbed patch played as a phrase: whole (three times over, to see how much the
    //    Rev2 varies by itself), without effects, and each layer alone without effects.
    const Set noFx = { { "fxon", 0 } };
    for (int pass = 1; pass <= 3; ++pass)
        phrase ("own-phrase", "whole-" + juce::String (pass), {});
    phrase ("own-phrase", "no-fx", noFx);
    phrase ("own-phrase", "a-only", withExtra (silent ("b:"), noFx));
    phrase ("own-phrase", "b-only", withExtra (silent ("a:"), noFx));

    // 2. The grabbed patch's layers taken apart for level: one thing changed at a time.
    struct Part { const char* name; Set set; };
    const Set bOnly = withExtra (silent ("a:"), noFx), aOnly = withExtra (silent ("b:"), noFx);
    const Part bParts[] = {
        { "b", {} },                              { "b-osc1-only", { { "b:mix", 0 } } },
        { "b-osc2-only", { { "b:mix", 127 } } },  { "b-no-noise", { { "b:noise", 0 } } },
        { "b-no-audiomod", { { "b:audiomod", 0 } } }, { "b-no-reso", { { "b:reso", 0 } } },
        { "b-no-velocity", { { "b:aenvvel", 0 } } },  { "b-amp-full", { { "b:aenvamt", 127 } } },
        { "b-no-spread", { { "b:spread", 0 } } },
    };
    const Part aParts[] = {
        { "a", {} },                              { "a-osc1-only", { { "a:mix", 0 } } },
        { "a-osc2-only", { { "a:mix", 127 } } },  { "a-no-noise", { { "a:noise", 0 } } },
        { "a-no-spread", { { "a:spread", 0 } } },
    };
    for (auto& part : bParts)
        for (int note : { 48, 60 })
            add ("own-level", part.name, withExtra (bOnly, part.set), note, 2.0f, 0.4f, {}, true);
    for (auto& part : aParts)
        for (int note : { 48, 60 })
            add ("own-level", part.name, withExtra (aOnly, part.set), note, 1.0f, 0.3f, {}, true);

    // 2b. The warble (Sitcom Piano's main layer: mod slot 1 is Audio Out to Osc 2 Freq). On
    //     the Rev2 that slot drags osc 2 15 to 20 cents off 4x osc 1, and which way depends on
    //     the filter audio mod, so the two beat. Layer A alone, no effects, drift off, 4 s
    //     holds for fine pitch resolution: as the patch has it, slot 1 off and at four
    //     amounts, filter audio mod off, osc 2 fine tune centred; then the patch's own drift
    //     three times over.
    {
        const Set still = withExtra (aOnly, { { "a:slop", 0 } });
        for (int note : { 60, 72, 79, 84 })
        {
            add ("own-warble", "as-patch", still, note, 4.0f, 0.3f, {}, true);
            add ("own-warble", "slot1-off", withExtra (still, { { "a:mod1amt", 127 } }), note, 4.0f, 0.3f, {}, true);
            add ("own-warble", "no-audiomod", withExtra (still, { { "a:audiomod", 0 } }), note, 4.0f, 0.3f, {}, true);
            add ("own-warble", "no-audiomod-slot1-off", withExtra (still, { { "a:audiomod", 0 }, { "a:mod1amt", 127 } }), note, 4.0f, 0.3f, {}, true);
        }
        for (int amount : { 32, 64, 96, 127 })
            for (int note : { 72, 79 })
                add ("own-warble", "slot1-" + juce::String (amount), withExtra (still, { { "a:mod1amt", 127 + amount } }), note, 4.0f, 0.3f, {}, true);
        for (int note : { 72, 79 })
            add ("own-warble", "fine-centred", withExtra (still, { { "a:osc2fine", 50 } }), note, 4.0f, 0.3f, {}, true);
        for (int pass = 1; pass <= 3; ++pass)
            for (int note : { 72, 79 })
                add ("own-warble", "drift-" + juce::String (pass), aOnly, note, 4.0f, 0.3f, {}, true);
    }

    // 2c. Noise through the envelopes. In Tim's passage the Rev2's hiss from 5 to 18 kHz
    //     jumps about 8 dB at each note and dies away with it; the soft synth's stays flat.
    //     Layer A with its oscillators off, so only its noise goes through the filter and amp
    //     envelopes (as the patch has it, and at full), then oscillators on with no noise:
    //     short and held notes, soft and hard, each left to ring out.
    {
        const Part noiseParts[] = {
            { "noise-only", { { "a:osc1shape", 0 }, { "a:osc2shape", 0 } } },
            { "noise-full", { { "a:osc1shape", 0 }, { "a:osc2shape", 0 }, { "a:noise", 127 } } },
            { "no-noise",   { { "a:noise", 0 } } },
        };
        for (auto& part : noiseParts)
            for (int note : { 60, 79 })
                for (int velocity : { 50, 110 })
                    for (float hold : { 0.1f, 1.5f })
                    {
                        add ("own-noise", juce::String (part.name) + (hold < 1.0f ? "-short" : "-held"),
                             withExtra (aOnly, part.set), note, hold, 1.5f, {}, true);
                        steps.back().velocity = velocity;
                    }
    }

    // 2c. Short notes on the pad layer alone. Its amp envelope has a delay and a slow attack, and
    //     every test so far held its notes past both. On Tim's 0.1 second notes the Rev2 leaves
    //     a faint trace of the pad (30 to 45 dB under the main layer) where the soft synth is
    //     silent: what the envelopes do when the key comes up during the delay or the attack.
    for (int note : { 76, 83 })
        for (float hold : { 0.05f, 0.08f, 0.10f, 0.12f, 0.16f, 0.25f, 0.5f })
        {
            add ("own-short", "pad-" + juce::String (juce::roundToInt (hold * 1000.0f)) + "ms", bOnly, note, hold, 2.0f, {}, true);
            steps.back().velocity = 83;
        }

    // 3. Oscillator mix in fine steps. Osc 2 sits a tritone above osc 1, so none of their
    //    harmonics land on each other and each oscillator's level can be read on its own.
    for (int shape : { 1, 3 })
        for (int mix : { 0, 16, 32, 48, 64, 80, 96, 112, 127 })
            for (int note : { 48, 60 })
                add ("mix-law", shape == 1 ? "saw" : "triangle",
                     { { "osc1shape", shape }, { "osc2shape", shape }, { "osc1freq", 24 }, { "osc2freq", 30 }, { "mix", mix } },
                     note, 0.5f, 0.12f);

    // 3b. Each wave at high pitch. CALIBRATE showed the triangle is clean at 830 Hz but a
    //     sawtooth at 2.1 kHz, with nothing measured between: every 2 semitones from 523 Hz to
    //     6.6 kHz, by the oscillator's own frequency and, for the triangle, by the key as well.
    for (int shape : { 3, 2, 1, 4 })
        for (int freq = 48; freq <= 92; freq += 2)
            add ("high-pitch", shape == 3 ? "triangle" : shape == 2 ? "saw-tri" : shape == 1 ? "saw" : "pulse",
                 { { "osc1shape", shape }, { "osc1freq", freq }, { "osc1shapemod", shape == 4 ? 50 : 0 } }, 60, 0.3f, 0.08f);
    for (int note = 72; note <= 108; note += 2)
        add ("high-pitch", "triangle-by-key", { { "osc1shape", 3 }, { "osc1freq", 36 } }, note, 0.3f, 0.08f);

    // 4. The same notes five times over: how much the Rev2 differs from one take to the next.
    for (int pass = 1; pass <= 5; ++pass)
    {
        const auto n = juce::String (pass);
        for (int note : { 48, 60 })
        {
            add ("repeats", "saw-" + n, { { "osc1shape", 1 } }, note, 0.5f, 0.12f);
            add ("repeats", "triangle-" + n, { { "osc1shape", 3 } }, note, 0.5f, 0.12f);
            add ("repeats", "filter-" + n, { { "osc1shape", 1 }, { "cutoff", 60 }, { "reso", 80 } }, note, 0.5f, 0.12f);
            add ("repeats", "saw-tri-25-" + n, { { "osc1shape", 2 }, { "osc1shapemod", 25 } }, note, 0.5f, 0.12f);
        }
    }
    // Slop: one patch load, then the same note again and again, so the drift runs on.
    for (int slop : { 64, 127 })
        for (int pass = 0; pass < 10; ++pass)
        {
            add ("repeats-slop", "slop-" + juce::String (slop), { { "osc1shape", 1 }, { "slop", slop } }, 60, 1.5f, 0.1f);
            steps.back().keep = pass > 0;  steps.back().gap = 0.0f;
        }
}

juce::MemoryBlock Rev2Calibrator::plainProgram (const juce::MemoryBlock& from)
{
    // A plain starting patch: one saw, filter open, no modulation, no effects, one layer.
    // (The effect sections switch one effect on per step.)
    auto base = from;
    for (auto& d : Rev2Params::all())
        setParam (base, d.id, d.display == Rev2Params::Display::Signed127 ? 127
                            : d.display == Rev2Params::Display::Centre50 ? 50 : d.min);
    for (auto& p : std::vector<std::pair<juce::String, int>> {
             { "osc1freq", 24 }, { "osc2freq", 24 }, { "osc1shape", 1 }, { "osc1key", 1 }, { "osc2key", 1 }, { "osc1reset", 1 },
             { "cutoff", 164 }, { "poles", 1 }, { "aenvamt", 127 }, { "aenvsustain", 127 }, { "volume", 127 },
             { "bendrange", 2 }, { "bpm", 120 }, { "panmode", 1 },
             { "seqmode", 2 } })   // No Gate: a running sequencer must not chop the test notes
        setParam (base, p.first, p.second);
    for (int layer = 0; layer < 2; ++layer)
        for (int offset : { 111, 112, 113, 114, 116 })   // gated sequencer destinations and FX on/off
            base[(size_t) (offset + layer * Rev2Params::layerBOffset)] = 0;
    return base;
}

//==============================================================================
juce::String Rev2Calibrator::runName() const
{
    return runKind == Run::extra ? "extra4" : runKind == Run::bank ? "bank" : "full";
}

juce::String Rev2Calibrator::start (const juce::MemoryBlock& baseProgram, double sampleRate, int midiChannel, Run run)
{
    if (running)
        return {};
    runKind = run;
    const bool extra = run != Run::full;
    steps.clear();
    if (run == Run::extra) buildExtraSteps(); else if (run == Run::bank) buildBankSteps(); else buildSteps();
    if (steps.empty())
        return "No patches to play: the preset browser's list is empty.";
    const juce::String runName = this->runName();
    if (! link.isOutputOpen())
        return "Calibration needs the Rev2 connected.";
    if ((int) baseProgram.getSize() < Rev2Params::dataSize)
        return "Press GRAB first, so the current patch can be restored afterwards.";

    const auto root = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Rev2 Link Calibration");

    // Carry on from a run that stopped part way (same test list, same sample rate, last few
    // days): keep every recording file that was finished and start again at the one that wasn't.
    done.clear();
    int resumeIndex = 0, resumeFile = 0;
    juce::File resumeFolder;
    {
        juce::Time newest;
        for (const auto& f : root.findChildFiles (juce::File::findDirectories, false))
        {
            const auto m = f.getChildFile ("manifest.json");
            if (! m.existsAsFile() || m.getLastModificationTime() < newest
                || juce::Time::getCurrentTime() - m.getLastModificationTime() > juce::RelativeTime::days (7))
                continue;
            const auto v = juce::JSON::parse (m);
            const auto* list = v["steps"].getArray();
            if (list == nullptr || list->isEmpty() || (bool) v["complete"] || (int) v["stepsPlanned"] != (int) steps.size()
                || (v.hasProperty ("run") ? v["run"].toString() : juce::String ("full")) != runName
                || std::abs ((double) v["sampleRate"] - sampleRate) > 0.5)
                continue;

            const auto lastFile = list->getLast()["file"].toString();
            juce::Array<juce::var> kept;
            for (auto& e : *list)
                if (e["file"].toString() != lastFile)   // the last file may have been cut short
                    kept.add (e);
            if (kept.isEmpty())
                continue;
            const int next = (int) kept.getLast()["index"] + 1;
            const auto keptFile = kept.getLast()["file"].toString();
            if (next <= 0 || next >= (int) steps.size() || ! f.getChildFile (keptFile).existsAsFile())
                continue;
            newest = m.getLastModificationTime();
            resumeFolder = f;
            resumeIndex = next;
            resumeFile = keptFile.upToFirstOccurrenceOf ("-", false, false).getIntValue();
            done = kept;
        }
    }

    // Top-up: runs recorded before format 2 had the Rev2's sequencer gating every held note
    // (half a second on, half a second off), which spoiled the tests that need a long note.
    // If the newest finished run is one of those, record only those sections again, into the
    // same folder, and keep the rest.
    topUp = false;
    if (resumeFolder == juce::File() && ! extra)
    {
        juce::Time newest;
        for (const auto& f : root.findChildFiles (juce::File::findDirectories, false))
        {
            const auto m = f.getChildFile ("manifest.json");
            if (! m.existsAsFile() || m.getLastModificationTime() < newest
                || juce::Time::getCurrentTime() - m.getLastModificationTime() > juce::RelativeTime::days (7))
                continue;
            const auto v = juce::JSON::parse (m);
            const auto* list = v["steps"].getArray();
            if (list == nullptr || ! (bool) v["complete"] || (int) v["format"] >= 2 || v.hasProperty ("run")
                || (int) v["stepsPlanned"] != (int) steps.size() || std::abs ((double) v["sampleRate"] - sampleRate) > 0.5)
                continue;
            newest = m.getLastModificationTime();
            resumeFolder = f;
            topUp = true;
            done.clear();
            for (auto& e : *list)
                if (! needsLongNotes (e["section"].toString()))
                    done.add (e);
        }
        if (topUp)
            while (resumeIndex < (int) steps.size() && ! needsLongNotes (steps[(size_t) resumeIndex].section))
                ++resumeIndex;
    }

    folder = resumeFolder != juce::File() ? resumeFolder
                                          : root.getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H%M") + (extra ? " " + runName : juce::String()));
    if (! folder.createDirectory())
        return "Couldn't create " + folder.getFullPathName();

    original = baseProgram;
    rate = sampleRate;
    channel = midiChannel;

    base = plainProgram (baseProgram);

    {
        juce::MemoryBlock syx;
        const juce::uint8 f0 = 0xF0, f7 = 0xF7;
        const auto dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (original.getData()), (int) original.getSize());
        syx.append (&f0, 1);  syx.append (dump.getData(), dump.getSize());  syx.append (&f7, 1);
        const auto backup = folder.getChildFile ("patch-before-calibration.syx");
        if (resumeIndex == 0 || ! backup.existsAsFile())
            backup.replaceWithData (syx.getData(), syx.getSize());
    }

    if (run == Run::bank)
    {
        // Each patch as it is played (effects off and so on), so the soft synth can play the same.
        const auto dir = folder.getChildFile ("patches");
        dir.createDirectory();
        for (auto& st : steps)
            if (st.patch >= 0 && ! st.keep)
            {
                const auto prog = programFor (st);
                juce::MemoryBlock syx;
                const juce::uint8 f0 = 0xF0, f7 = 0xF7;
                const auto dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (prog.getData()), (int) prog.getSize());
                syx.append (&f0, 1);  syx.append (dump.getData(), dump.getSize());  syx.append (&f7, 1);
                dir.getChildFile (juce::String (st.patch).paddedLeft ('0', 3) + ".syx").replaceWithData (syx.getData(), syx.getSize());
            }
    }

    // Stop the Rev2's sequencer (global NRPN 1088, Seq Play/Stop) on every channel.
    for (int ch = 1; ch <= 16; ++ch)
    {
        link.sendNow (juce::MidiMessage::controllerEvent (ch, 99, 1088 >> 7));
        link.sendNow (juce::MidiMessage::controllerEvent (ch, 98, 1088 & 127));
        link.sendNow (juce::MidiMessage::controllerEvent (ch, 6, 0));
        link.sendNow (juce::MidiMessage::controllerEvent (ch, 38, 0));
    }

    index = resumeIndex;
    juce::ignoreUnused (resumeFile);
    currentSection.clear();
    if (! thread.isThreadRunning())
        thread.startThread();
    running = true;
    beginStep();
    startTimer (5);
    return {};
}

void Rev2Calibrator::stop (const juce::String& reason)
{
    if (! running)
        return;
    stopTimer();
    running = false;
    link.sendNow (juce::MidiMessage::allNotesOff (channel));
    closeWriter();
    writeManifest (index >= (int) steps.size());
    sendProgram (original);
    if (onStatus)   onStatus (reason);
    if (onFinished) onFinished();
}

bool Rev2Calibrator::needsLongNotes (const juce::String& section)
{
    return section.contains ("envelope") || section == "lfo" || section == "mods" || section == "slop" || section == "voices"
        || section == "fx-chorus" || section.startsWith ("fx-phaser") || section.startsWith ("fx-flanger");
}

double Rev2Calibrator::minutesOf (const std::vector<Step>& list)
{
    double seconds = 0.0;
    for (auto& s : list)
        seconds += (s.keep ? 0.0 : settleSeconds) + s.hold + s.release + (s.gap >= 0.0f ? s.gap : gapSeconds) + (s.firstNote >= 0 ? 0.5 : 0.0);
    return seconds / 60.0;
}

double Rev2Calibrator::extraMinutes()
{
    static const double minutes = []
    {
        Rev2Link dummyLink;
        Rev2Calibrator c (dummyLink);
        c.steps.clear();
        c.buildExtraSteps();
        return minutesOf (c.steps);
    }();
    return minutes;
}

double Rev2Calibrator::topUpMinutes()
{
    Rev2Link dummyLink;
    Rev2Calibrator c (dummyLink);
    double seconds = 0.0;
    for (auto& s : c.steps)
        if (needsLongNotes (s.section))
            seconds += (s.keep ? 0.0 : settleSeconds) + s.hold + s.release + (s.gap >= 0.0f ? s.gap : gapSeconds) + (s.firstNote >= 0 ? 0.5 : 0.0);
    return seconds / 60.0;
}

juce::String Rev2Calibrator::getProgress() const
{
    if (! running)
        return {};
    return juce::String (topUp ? "Top-up " : "Calibrating ") + juce::String (index + 1) + " of " + juce::String ((int) steps.size()) + ": " + currentSection;
}

juce::MemoryBlock Rev2Calibrator::programFor (const Step& s) const
{
    auto p = s.patch >= 0 && s.patch < (int) bank.size() ? bank[(size_t) s.patch].second : s.ownPatch ? original : base;
    for (auto& kv : s.set)
        setParam (p, kv.first, kv.second);
    return p;
}

void Rev2Calibrator::sendProgram (const juce::MemoryBlock& program)
{
    link.sendSysEx (Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (program.getData()), (int) program.getSize()));
}

void Rev2Calibrator::openSection (const juce::String& section)
{
    closeWriter();
    currentSection = section;
    // The file number is the section's place in the full test list, so a resumed or top-up
    // run writes the same file names as a run from the start.
    int number = 1;
    for (int i = 1; i <= index && i < (int) steps.size(); ++i)
        if (steps[(size_t) i].section != steps[(size_t) i - 1].section)
            ++number;
    currentFile = juce::String (number).paddedLeft ('0', 2) + "-" + section + ".flac";
    const auto file = folder.getChildFile (currentFile);
    file.deleteFile();   // a cut-short take from an earlier run is recorded again from its start
    if (auto stream = file.createOutputStream())
    {
        std::unique_ptr<juce::AudioFormatWriter> w (juce::FlacAudioFormat().createWriterFor (stream.get(), rate, 2, 24, {}, 5));
        if (w != nullptr)
        {
            stream.release();
            samples = 0;
            lastCount = 0;
            const juce::SpinLock::ScopedLockType sl (writerLock);
            writer = std::make_unique<juce::AudioFormatWriter::ThreadedWriter> (w.release(), thread, 1 << 17);
        }
    }
}

void Rev2Calibrator::closeWriter()
{
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> old;
    {
        const juce::SpinLock::ScopedLockType sl (writerLock);
        old = std::move (writer);
    }
    old.reset();
}

void Rev2Calibrator::beginStep()
{
    const auto& s = steps[(size_t) index];
    if (s.section != currentSection)
    {
        writeManifest (false);
        openSection (s.section);
    }
    if (! s.keep)
        sendProgram (programFor (s));
    phase = Phase::settle;
    phaseStart = samples.load();
    lastAdvanceMs = juce::Time::getMillisecondCounter();
    if (onStatus)
        onStatus (getProgress());
}

void Rev2Calibrator::timerCallback()
{
    if (! running)
        return;

    // The clock is the recorded audio itself, so timings in the manifest are exact to a block.
    const auto now = samples.load();
    const auto nowMs = juce::Time::getMillisecondCounter();
    if (now != lastCount) { lastCount = now; lastAdvanceMs = nowMs; }
    else if (nowMs - lastAdvanceMs > 3000)
    {
        stop ("Calibration stopped: no audio is being processed. Keep this track selected in Logic and try again.");
        return;
    }

    auto& s = steps[(size_t) index];
    const auto elapsed = (double) (now - phaseStart) / rate;
    auto next = [&] (Phase p) { phase = p; phaseStart = now; };

    switch (phase)
    {
        case Phase::settle:
            if (! s.keep && elapsed < settleSeconds)
                break;
            if (s.firstNote >= 0)
            {
                link.sendNow (juce::MidiMessage::noteOn (channel, s.firstNote, (juce::uint8) s.velocity));
                next (Phase::firstNote);
                break;
            }
            if (s.quietChordFirst)
                for (int n : s.chord)
                    link.sendNow (juce::MidiMessage::noteOn (channel, n, (juce::uint8) 1));
            link.sendNow (juce::MidiMessage::noteOn (channel, s.note, (juce::uint8) s.velocity));
            if (! s.quietChordFirst)
                for (int n : s.chord)
                    link.sendNow (juce::MidiMessage::noteOn (channel, n, (juce::uint8) s.velocity));
            onSample = samples.load();
            next (Phase::hold);
            break;

        case Phase::firstNote:
            if (elapsed < 0.5)
                break;
            link.sendNow (juce::MidiMessage::noteOn (channel, s.note, (juce::uint8) s.velocity));
            link.sendNow (juce::MidiMessage::noteOff (channel, s.firstNote));
            onSample = samples.load();
            next (Phase::hold);
            break;

        case Phase::hold:
            if (elapsed < s.hold)
                break;
            link.sendNow (juce::MidiMessage::noteOff (channel, s.note));
            for (int n : s.chord)
                link.sendNow (juce::MidiMessage::noteOff (channel, n));
            offSample = samples.load();
            next (Phase::release);
            break;

        case Phase::release:
        {
            if (elapsed < s.release + (s.gap >= 0.0f ? s.gap : gapSeconds))
                break;
            auto* o = new juce::DynamicObject();
            o->setProperty ("index", index);
            o->setProperty ("section", s.section);
            o->setProperty ("test", s.name);
            o->setProperty ("file", currentFile);
            o->setProperty ("note", s.note);
            if (s.firstNote >= 0)
                o->setProperty ("firstNote", s.firstNote);
            o->setProperty ("velocity", s.velocity);
            if (! s.chord.empty())
            {
                juce::Array<juce::var> c;
                for (int n : s.chord) c.add (n);
                o->setProperty ("chord", c);
            }
            if (s.ownPatch)
                o->setProperty ("ownPatch", true);
            if (s.quietChordFirst)
                o->setProperty ("quietChordFirst", true);
            if (s.keep)
                o->setProperty ("keep", true);
            if (s.patch >= 0 && s.patch < (int) bank.size())
            {
                o->setProperty ("patch", s.patch);
                o->setProperty ("patchName", bank[(size_t) s.patch].first);
                o->setProperty ("patchFile", "patches/" + juce::String (s.patch).paddedLeft ('0', 3) + ".syx");
            }
            o->setProperty ("noteOnSample", onSample);
            o->setProperty ("noteOffSample", offSample);
            o->setProperty ("endSample", now);
            auto* set = new juce::DynamicObject();
            for (auto& kv : s.set)
                set->setProperty (kv.first, kv.second);
            o->setProperty ("set", juce::var (set));
            done.add (juce::var (o));

            ++index;
            while (topUp && index < (int) steps.size() && ! needsLongNotes (steps[(size_t) index].section))
                ++index;
            if (index >= (int) steps.size())
            {
                stop (juce::String (runKind == Run::extra ? "Extra tests" : runKind == Run::bank ? "Bank test" : "Calibration") + " finished. The recordings are in Music > Rev2 Link Calibration.");
                return;
            }
            beginStep();
            break;
        }
    }
}

void Rev2Calibrator::writeManifest (bool complete)
{
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", complete || ! topUp ? 2 : 1);
    root->setProperty ("sampleRate", rate);
    root->setProperty ("complete", complete || topUp);
    root->setProperty ("stepsPlanned", (int) steps.size());
    root->setProperty ("run", runName());
    root->setProperty ("settleSeconds", settleSeconds);
    auto* b = new juce::DynamicObject();
    for (auto& d : Rev2Params::all())
        b->setProperty (d.id, (int) (juce::uint8) base[(size_t) d.offset]);
    root->setProperty ("base", juce::var (b));
    root->setProperty ("steps", done);
    folder.getChildFile ("manifest.json").replaceWithText (juce::JSON::toString (juce::var (root)));
}

// Audio thread
void Rev2Calibrator::process (const float* left, const float* right, int n)
{
    const juce::SpinLock::ScopedTryLockType sl (writerLock);
    if (! sl.isLocked() || writer == nullptr)
        return;
    const float* channels[] = { left, right };   // stereo, so pan spread can be measured
    writer->write (channels, n);
    samples += n;
}
