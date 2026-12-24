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
                {
                    // Tracks 2 and 4 of the sequencer have one destination more, Slew (53).
                    const int max = id == "seq2dest" || id == "seq4dest" ? 53 : d->max;
                    data[(size_t) (d->offset + layer * Rev2Params::layerBOffset)] = (char) juce::jlimit (d->min, max, value);
                }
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

    // Round 7 (rounds 1 to 6 are in the git history; their recordings are fitted): everything the
    // recordings so far can't answer, in one unattended run. Most useful first, one file per
    // subject, and every step stands on its own, so a stopped run is still useful and carries on
    // where it left off.
    auto phrase = [this, &add] (const juce::String& section, const juce::String& name, const Set& set, const std::vector<int>& notes, float hold, float release)
    {
        // Notes without a patch load between them, so they go round the voices.
        for (size_t i = 0; i < notes.size(); ++i)
        {
            add (section, name, set, notes[i], hold, release);
            steps.back().keep = i > 0;
            steps.back().gap = 0.03f;
        }
    };
    const Set noise { { "osc1shape", 0 }, { "noise", 127 } }, tri { { "osc1shape", 3 } };
    const Set ring { { "osc1shape", 0 }, { "reso", 127 }, { "keyamt", 0 } };     // the filter whistling by itself
    auto fx = [] (int type, int mix, int p1, int p2, int sync = 0, int time = 3)
    {
        return Set { { "fxon", 1 }, { "fxtype", type }, { "fxmix", mix }, { "fxp1", p1 }, { "fxp2", p2 }, { "fxsync", sync }, { "fxdiv", time } };
    };

    // 1. The filter's tuning now, on each of four voices, then its level with noise and a saw.
    //    Played again half way and at the end: the play-through of 22 December was recorded with
    //    the filter up to a semitone lower than the runs around it.
    auto tuning = [&] (const juce::String& section)
    {
        for (int cutoff : { 60, 78, 96, 114, 132 })
            phrase (section, "ring", withExtra (ring, { { "cutoff", cutoff } }), { 60, 60, 60, 60 }, 0.5f, 0.1f);
        phrase (section, "ring-keys", withExtra (ring, { { "cutoff", 60 }, { "keyamt", 64 } }), { 36, 48, 60, 72 }, 0.5f, 0.1f);
        for (int poles : { 1, 0 })
            add (section, "noise", withExtra (noise, { { "cutoff", 96 }, { "poles", poles } }), 60, 2.0f, 0.1f);
        add (section, "saw", { { "cutoff", 72 } }, 36, 1.0f, 0.1f);
        add (section, "saw-open", {}, 60, 1.0f, 0.1f);
    };
    tuning ("tuning-start");

    // 2. Factory patches again, twice each, as BANK TEST plays them: the ones furthest from the
    //    22 December play-through, and some that whistle. Two takes minutes apart show how far
    //    the Rev2 is from itself, which is as close as the soft synth can get.
    for (int take = 1; take <= 2; ++take)
    {
        for (int i = 0; i < (int) bank.size(); ++i)
        {
            const auto section = "patches-take-" + juce::String (take);
            const Set off { { "fxon", 0 }, { "arp", 0 } };
            add (section, "chord", off, 48, 1.2f, 0.5f, { 55, 60, 64 });
            steps.back().patch = i;  steps.back().gap = 0.0f;
            for (int n : { 48, 60, 67, 72, 64, 55 })
            {
                add (section, "arpeggio", off, n, 0.14f, 0.03f);
                steps.back().patch = i;  steps.back().gap = 0.0f;  steps.back().keep = true;
            }
            steps.back().release = 0.5f;
        }
        if (take == 1)
            tuning ("tuning-middle");
    }

    // 3. Voices: more keys than the four voices the play-through used, then a split, then
    //    oscillators with Note Reset off and on, then Pan Mode.
    for (auto& chord : std::vector<std::vector<int>> { { 43, 50, 57, 64 }, { 43, 50, 57, 64, 71 }, { 43, 50, 57, 64, 71, 78, 85 } })
        add ("voices", "keys", tri, 36, 1.5f, 0.3f, chord);
    phrase ("voices", "keys-in-turn", withExtra (tri, { { "spread", 127 }, { "aenvrelease", 90 } }), { 36, 43, 50, 57, 64, 71, 78, 85, 92, 99 }, 0.2f, 0.05f);
    phrase ("voices", "split", { { "layermode", 2 }, { "splitpoint", 60 }, { "b:osc1shape", 3 } }, { 48, 59, 60, 72 }, 0.5f, 0.1f);
    phrase ("voices", "stack", { { "layermode", 1 }, { "b:osc1shape", 3 } }, { 48, 72 }, 0.5f, 0.1f);
    for (int reset : { 0, 1 })
        phrase ("voices", "note-reset", { { "osc1reset", reset }, { "osc2reset", reset }, { "osc2shape", 1 }, { "osc2freq", 31 }, { "mix", 64 } }, { 48, 48, 48, 48, 48, 48 }, 0.4f, 0.1f);
    for (int mode : { 0, 1 })
        phrase ("voices", "pan-mode", withExtra (tri, { { "panmode", mode }, { "spread", 40 }, { "mod1src", 21 }, { "mod1amt", 131 }, { "mod1dest", 14 } }), { 60, 60, 60, 60, 60, 60, 60, 60 }, 0.3f, 0.1f);

    // 4. The gated sequencer's clock against the keys (odd gaps between notes, three tempos), and
    //    Slew: how long track 1 takes to slide to each step.
    const Set steps2 { { "seqmode", 0 }, { "seqtype", 0 }, { "clockdiv", 6 }, { "seq1dest", 1 }, { "seq1step1", 0 }, { "seq1step2", 24 }, { "seq1step3", 48 }, { "seq1step4", 24 }, { "seq1step5", 126 } };
    for (int bpm : { 60, 120, 200 })
        phrase ("sequencer", "clock", withExtra (steps2, { { "osc1shape", 3 }, { "bpm", bpm } }), { 60, 62, 64, 65, 67, 69 }, 1.13f, 0.17f);
    for (int slew : { 0, 16, 32, 64, 96, 125 })
        add ("sequencer", "slew", withExtra (steps2, { { "osc1shape", 3 }, { "bpm", 60 }, { "clockdiv", 2 }, { "seq2dest", 53 }, { "seq2step1", slew }, { "seq2step2", slew },
                                                      { "seq2step3", slew }, { "seq2step4", slew }, { "seq2step5", 126 } }), 60, 2.2f, 0.1f);
    // A second key while the first still sounds: does each voice run a sequence of its own from its key,
    // or does the new key join the old one's. And the arpeggiator's order, gate and clock.
    for (int mode : { 0, 1, 2 })
    {
        add ("sequencer", "second-key", withExtra (steps2, { { "seqmode", mode }, { "osc1shape", 3 }, { "bpm", 100 }, { "aenvrelease", 100 } }), 67, 1.2f, 0.1f);
        steps.back().firstNote = 48;
    }
    // Key Step, the engine's rule read off one play-through (stepVoices): each voice has its own place in the
    // tracks, every key moves them all on, a patch load does not. A semitone a step on track 1 tells which step
    // each voice plays; track 2 (on oscillator 2, two octaves up) starts again after five. Twice each: the second
    // time shows whether the load put the places back. The chord shows whether its four keys count as one.
    Set keyStep { { "osc1shape", 3 }, { "osc2shape", 3 }, { "osc2freq", 48 }, { "mix", 64 }, { "seqtype", 0 }, { "seqmode", 4 }, { "seq1dest", 1 }, { "seq2dest", 2 }, { "seq2step6", 126 } };
    for (int step = 0; step < 16; ++step)
    {
        keyStep.push_back ({ "seq1step" + juce::String (step + 1), 2 * step });
        if (step < 5)
            keyStep.push_back ({ "seq2step" + juce::String (step + 1), 4 * step });
    }
    for (int voices : { 0, 2, 4 })                      // 0: poly
        for (int take = 0; take < 2; ++take)
        {
            const auto set = withExtra (keyStep, { { "unison", voices > 0 ? 1 : 0 }, { "unisonmode", juce::jmax (0, voices - 1) } });
            phrase ("sequencer", "key-step", set, { 48, 48, 48, 48, 48 }, 0.3f, 0.05f);
            add ("sequencer", "key-step-chord", set, 48, 0.6f, 0.05f, { 55, 60, 64 });
            steps.back().keep = true;
            steps.back().gap = 0.03f;
            for (int i = 0; i < 3; ++i)
            {
                add ("sequencer", "key-step", set, 48, 0.3f, 0.05f);
                steps.back().keep = true;
                steps.back().gap = 0.03f;
            }
        }
    // Only a key restarts a Key Sync LFO under the gated sequencer; and under the arpeggiator?
    for (int arp : { 0, 1 })
        add ("sequencer", arp ? "arp-key-sync" : "seq-key-sync", withExtra ({ { "osc1shape", 3 }, { "bpm", 100 }, { "clockdiv", 6 }, { "seqmode", 0 }, { "seqtype", arp ? 1 : 0 }, { "arp", arp } },
             { { "lfo1rate", 20 }, { "lfo1shape", 1 }, { "lfo1amt", 60 }, { "lfo1dest", 1 }, { "lfo1keysync", 1 } }), 60, 1.7f, 0.2f);
    for (int mode : { 0, 1, 2, 4 })
        add ("sequencer", "arp", { { "osc1shape", 3 }, { "arp", 1 }, { "arpmode", mode }, { "arprange", 1 }, { "bpm", 100 }, { "clockdiv", 6 } }, 60, 1.7f, 0.2f, { 55, 67 });

    // 5. Resonance low on the knob, where the last fits lean on guesses, and the filter
    //    envelope's sustain level.
    for (int poles : { 1, 0 })
        for (int reso : { 4, 8, 16, 24, 48, 80 })
            for (int cutoff : { 60, 96 })
                add ("low-resonance", "response", withExtra (noise, { { "poles", poles }, { "reso", reso }, { "cutoff", cutoff } }), 60, 1.5f, 0.1f);
    for (int sustain : { 0, 8, 16, 32, 48, 64, 80, 96, 112, 127 })
        add ("filter-sustain", "sustain", withExtra (ring, { { "cutoff", 48 }, { "fenvamt", 191 }, { "fenvsustain", sustain } }), 60, 0.6f, 0.1f);

    // 6. Oscillators: Shape Mod between the settings measured, wide leaps away from C, sub and
    //    oscillator 2, and Audio Mod with only oscillator 2 sounding.
    for (auto& shape : std::vector<std::pair<int, std::vector<int>>> { { 1, { 12, 37, 62, 88 } }, { 2, { 12, 37, 62, 88 } }, { 3, { 12, 37, 45, 55, 62, 88 } }, { 4, { 12, 37, 62, 88, 95 } } })
        for (int sm : shape.second)
            for (int note : { 43, 67 })
                add ("shape-mod", "shape", { { "osc1shape", shape.first }, { "osc1shapemod", sm } }, note, 0.8f, 0.1f);
    // The pulse's width in small steps, where it leaves the straight line; what gets past Osc Mix at its two
    // ends; and how far apart Note Reset starts the oscillators and the voices.
    for (int sm : { 5, 20, 30, 35, 40, 42, 45, 47, 53, 55, 58, 60, 65, 67, 70, 80, 85 })
        add ("shape-mod", "pulse-steps", { { "osc1shape", 4 }, { "osc1shapemod", sm } }, 48, 0.35f, 0.05f);
    for (int sm : { 30, 35, 42, 45, 47, 55, 60, 67 })
        add ("shape-mod", "saw-steps", { { "osc1shape", 1 }, { "osc1shapemod", sm } }, 48, 0.35f, 0.05f);
    for (int sm : { 25, 50, 75 })
        add ("shape-mod", "mix-ends", { { "osc1shape", 1 }, { "osc2shape", 3 }, { "osc2shapemod", sm }, { "osc2freq", 31 }, { "mix", 0 } }, 48, 0.6f, 0.05f);
    add ("shape-mod", "mix-ends", { { "osc1shape", 1 }, { "osc2shape", 4 }, { "osc2shapemod", 50 }, { "osc2freq", 31 }, { "mix", 0 } }, 48, 0.6f, 0.05f);
    add ("shape-mod", "mix-ends", { { "osc1shape", 3 }, { "osc1shapemod", 50 }, { "osc2shape", 1 }, { "osc2freq", 31 }, { "mix", 127 } }, 48, 0.6f, 0.05f);
    for (int unison : { 0, 1 })
        phrase ("note-reset", unison ? "unison" : "poly", { { "osc1shape", 1 }, { "osc2shape", 1 }, { "osc2freq", 24 }, { "mix", 64 }, { "osc1reset", 1 }, { "osc2reset", 1 },
                                                            { "unison", unison }, { "unisonmode", 3 } }, { 48, 60, 67, 72, 64, 55, 79, 43 }, 0.3f, 0.05f);
    for (int shape : { 1, 3, 4 })
        phrase ("leaps", "leap", { { "osc1shape", shape }, { "osc1shapemod", shape == 4 ? 50 : 0 } }, { 41, 77, 46, 82, 39, 70, 34, 94 }, 0.3f, 0.05f);
    for (int am : { 0, 64, 127 })
    {
        const Set osc2 { { "osc1shape", 0 }, { "osc2shape", 1 }, { "mix", 127 }, { "cutoff", 70 }, { "reso", 60 }, { "audiomod", am } };
        add ("audio-mod", "osc2-only", osc2, 48, 0.8f, 0.1f);
        add ("audio-mod", "osc1-mixed-out", withExtra (osc2, { { "osc1shape", 1 } }), 48, 0.8f, 0.1f);
    }
    // Low on the Audio Mod knob, and oscillators pushed up by a mod slot from three different keys: both rules
    // are read off the 300-patch play-through alone.
    for (int am : { 6, 10, 14, 18, 24, 30 })
        add ("audio-mod", "low-knob", { { "osc1shape", 3 }, { "cutoff", 70 }, { "reso", 60 }, { "audiomod", am } }, 48, 0.8f, 0.1f);
    for (int note : { 48, 72, 96 })
        for (int amt : { 157, 177 })
            add ("leaps", "pushed", withExtra (tri, { { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 1 } }), note, 0.6f, 0.1f);

    // 7. LFOs: where a free LFO stands on each voice of a chord, synced rates against the clock
    //    divide, and an LFO as the source of a mod slot.
    for (int rate : { 40, 40, 60, 60 })
        for (int shape : { 0, 1 })
            add ("lfo-free", "phase", withExtra (tri, { { "lfo1rate", rate }, { "lfo1shape", shape }, { "lfo1amt", 24 }, { "lfo1dest", 1 }, { "lfo1keysync", 0 } }), 36, 4.0f, 0.2f, { 55, 74, 93 });
    for (int divide : { 1, 2, 6, 9 })
        for (int rate : { 4, 8, 12 })
            add ("lfo-sync", "divide", withExtra (tri, { { "lfo1rate", rate }, { "lfo1sync", 1 }, { "lfo1shape", 1 }, { "lfo1amt", 60 }, { "lfo1dest", 1 }, { "lfo1keysync", 1 }, { "clockdiv", divide } }), 60, 3.0f, 0.1f);
    // The random LFO: a new value at every key, or only when its cycle comes round? One note, over and over,
    // round the voices.
    for (int sync : { 1, 0 })
        for (int rate : { 0, 30 })
            phrase ("lfo-random", sync ? "key-sync" : "free", withExtra (tri, { { "lfo1rate", rate }, { "lfo1shape", 4 }, { "lfo1amt", 24 }, { "lfo1dest", 1 }, { "lfo1keysync", sync } }),
                    { 60, 60, 60, 60, 60, 60, 60, 60, 60, 60 }, 0.3f, 0.1f);
    const Set lfo { { "lfo1rate", 60 }, { "lfo1shape", 0 }, { "lfo1keysync", 1 }, { "mod1src", 5 } };
    for (int amt : { 137, 159, 191, 254 })
    {
        add ("lfo-slot", "to-pitch",  withExtra (lfo, { { "osc1shape", 3 }, { "mod1amt", amt }, { "mod1dest", 1 } }), 60, 1.6f, 0.1f);
        add ("lfo-slot", "to-cutoff", withExtra (withExtra (ring, lfo), { { "cutoff", 72 }, { "mod1amt", amt }, { "mod1dest", 10 } }), 60, 1.6f, 0.1f);
        add ("lfo-slot", "to-shape",  withExtra (lfo, { { "osc1shape", 4 }, { "osc1shapemod", 50 }, { "mod1amt", amt }, { "mod1dest", 7 } }), 48, 1.6f, 0.1f);
        add ("lfo-slot", "to-amp",    withExtra (lfo, { { "aenvamt", 64 }, { "mod1amt", amt }, { "mod1dest", 13 } }), 60, 1.6f, 0.1f);
    }

    // 8. Envelope and glide times between the knob settings measured, times moved by a mod slot,
    //    and one slot moving another.
    for (auto& t : std::vector<std::pair<int, float>> { { 8, 0.5f }, { 24, 0.6f }, { 40, 0.9f }, { 56, 1.3f }, { 72, 2.2f }, { 104, 8.0f }, { 120, 27.0f } })
    {
        add ("envelope-times", "attack", withExtra (tri, { { "aenvattack", t.first } }), 60, t.second, 0.1f);
        add ("envelope-times", "decay",  withExtra (tri, { { "aenvdecay", t.first }, { "aenvsustain", 0 } }), 60, t.second, 0.1f);
        if (t.first < 104)
            add ("envelope-times", "release", withExtra (tri, { { "aenvrelease", t.first } }), 60, 0.2f, t.second);
    }
    // The slow end, off the whistling filter: the first three seconds are enough to tell the time.
    for (int time : { 114, 117, 120, 122, 124, 126 })
    {
        add ("envelope-times", "filter-attack", withExtra (ring, { { "cutoff", 48 }, { "fenvamt", 191 }, { "fenvattack", time } }), 60, 3.0f, 0.1f);
        add ("envelope-times", "filter-decay",  withExtra (ring, { { "cutoff", 48 }, { "fenvamt", 191 }, { "fenvdecay", time }, { "fenvsustain", 0 } }), 60, 3.0f, 0.1f);
    }
    for (int mode : { 0, 2 })
        for (auto& t : std::vector<std::pair<int, float>> { { 16, 0.6f }, { 48, 1.2f }, { 80, 3.0f }, { 112, 8.0f } })
        {
            add ("glide", "glide", withExtra (tri, { { "glide", 1 }, { "glidemode", mode }, { "osc1glide", t.first }, { "unison", 1 } }), 72, t.second, 0.1f);
            steps.back().firstNote = 48;
        }
    // Where a slide starts: from the last key, or from the last note of the voice that plays. Four voices
    // each on a note of their own, then four in unison, and back.
    for (int unison : { 0, 1, 0, 3 })
        phrase ("glide", unison ? "from-unison" : "from-poly", withExtra (tri, { { "glide", 1 }, { "glidemode", 0 }, { "osc1glide", 80 }, { "unison", unison > 0 ? 1 : 0 }, { "unisonmode", unison } }),
                { 48, 72, 55, 79, 41, 60 }, 0.4f, 0.05f);
    for (int amt : { 63, 95, 111, 143, 159, 191 })
    {
        add ("time-mods", "dc-to-decay",  withExtra (tri, { { "aenvdecay", 64 }, { "aenvsustain", 0 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 34 } }), 60, 2.5f, 0.1f);
        add ("time-mods", "dc-to-attack", withExtra (tri, { { "aenvattack", 64 }, { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 30 } }), 60, 2.5f, 0.1f);
        add ("time-mods", "dc-to-slot",   withExtra (tri, { { "mod1src", 21 }, { "mod1amt", 137 }, { "mod1dest", 1 }, { "mod2src", 21 }, { "mod2amt", amt }, { "mod2dest", 41 } }), 60, 0.6f, 0.1f);
        add ("time-mods", "dc-to-lfo",    withExtra (tri, { { "lfo1rate", 60 }, { "lfo1shape", 3 }, { "lfo1amt", 30 }, { "lfo1dest", 1 }, { "lfo1keysync", 1 },
                                                            { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 15 } }), 60, 2.0f, 0.1f);
    }

    // 9. Effects: clock sync on the moving ones, every note value on a delay, settings between
    //    those measured, a chord into the distortion, and the mix moved by a slot.
    const Set pluck { { "aenvdecay", 28 }, { "aenvsustain", 0 }, { "aenvrelease", 28 }, { "cutoff", 120 } };
    const Set burst = withExtra (noise, { { "aenvdecay", 20 }, { "aenvsustain", 0 }, { "aenvrelease", 20 } });
    for (int time = 0; time <= 10; ++time)
        add ("fx-synced-delay", "time", withExtra (pluck, fx (1, 64, 64, 0, 1, time)), 60, 0.15f, time < 8 ? 1.2f : 2.4f);
    for (int type : { 4, 5, 7, 8 })
        for (int time : { 0, 3, 6, 10 })
            add ("fx-synced-moving", "time", withExtra (noise, fx (type, type == 8 ? 127 : 64, 128, 110, 1, time)), 60, time < 6 ? 4.0f : 9.0f, 0.2f);
    for (int depth : { 32, 64, 96 })
        add ("fx-phaser", "depth", withExtra (noise, fx (5, 64, 60, depth)), 60, 8.0f, 0.2f);
    add ("fx-phaser", "wet-only", withExtra (noise, fx (5, 127, 60, 127)), 60, 8.0f, 0.2f);
    for (int gain : { 0, 32, 64, 96, 128, 165, 210 })
        add ("fx-distortion", "chord", fx (12, 127, gain, 127), 48, 1.0f, 0.2f, { 55, 60, 64 });
    for (int color : { 16, 48, 80, 112 })
    {
        add ("fx-reverb", "color", withExtra (burst, fx (10, 127, 128, color)), 60, 0.15f, 4.0f);
        add ("fx-reverb", "color-held", withExtra (noise, fx (10, 127, 128, color)), 60, 2.0f, 1.0f);
    }
    for (int mix : { 0, 32, 96 })
        for (int amt : { 95, 159, 254 })
            add ("fx-mix-slot", "dc-to-mix", withExtra (pluck, withExtra (fx (1, mix, 96, 0), { { "mod1src", 21 }, { "mod1amt", amt }, { "mod1dest", 50 } })), 60, 0.15f, 0.8f);

    tuning ("tuning-end");
}

// The factory patches round 7 plays again, by name (what to look for in the preset list).
const juce::StringArray& Rev2Calibrator::extraPatchNames()
{
    static const juce::StringArray names {
        "Clear The Room", "Warptik", "Hard Tech", "Engine Room", "Pitter Pattern", "Metal Danse", "CR Box", "Stalactites", "Analog Wave Seque",
        "Atonal Bells", "Balalaika2017", "Bubble Pad", "Bonzai Arp", "Reeds & Tines", "AnabeIle", "GatedPolyPluk", "LoTech Jam", "Toy Mallet",
        "Drank", "Anaconga", "Gamelan EnsembIe", "Funky Bends", "Nu Smooth", "P5 Bass", "ShiftingSands", "Ice Bowl", "Quirky Air", "InstantHorrors",
        "KaliPluckArp", "BoiteMusique", "Twilight Ritual", "Duck Sauce", "Jupiter Poor", "Housings", "For Bernie W", "Delay lay lay lay",
        "Elektrobass", "Pink Synthi", "Mosquito", "Funk Saw Brother", "Leads United", "VeloPluckster" };
    return names;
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
             { "bendrange", 2 }, { "bpm", 120 }, { "fxdiv", 3 }, { "panmode", 1 },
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
    return runKind == Run::extra ? "extra7" : runKind == Run::bank ? "bank" : "full";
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

    writePatches();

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

juce::String Rev2Calibrator::describeExtraSteps()
{
    Rev2Link dummyLink;
    Rev2Calibrator c (dummyLink);
    c.steps.clear();
    for (auto& name : extraPatchNames())
        c.bank.push_back ({ name, {} });
    c.buildExtraSteps();
    juce::String text;
    for (auto& s : c.steps)
    {
        text << s.section << " / " << s.name << "  note " << s.note << " vel " << s.velocity << " hold " << s.hold << " release " << s.release
             << (s.keep ? " keep" : "") << (s.patch >= 0 ? " patch" : "") << " :";
        for (auto& kv : s.set)
        {
            const auto id = kv.first.startsWith ("a:") || kv.first.startsWith ("b:") ? kv.first.substring (2) : kv.first;
            text << " " << kv.first << "=" << kv.second << (Rev2Params::find (id) == nullptr ? " (UNKNOWN)" : "");
        }
        text << "\n";
    }
    return text;
}

double Rev2Calibrator::extraMinutes()
{
    static const double minutes = []
    {
        Rev2Link dummyLink;
        Rev2Calibrator c (dummyLink);
        c.steps.clear();
        for (auto& name : extraPatchNames())   // counted as found
            c.bank.push_back ({ name, {} });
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

juce::String Rev2Calibrator::fileFor (int step) const
{
    // The file number is the section's place in the full test list, so a resumed or top-up
    // run writes the same file names as a run from the start.
    int number = 1;
    for (int i = 1; i <= step && i < (int) steps.size(); ++i)
        if (steps[(size_t) i].section != steps[(size_t) i - 1].section)
            ++number;
    return juce::String (number).paddedLeft ('0', 2) + "-" + steps[(size_t) step].section + ".flac";
}

void Rev2Calibrator::openSection (const juce::String& section)
{
    closeWriter();
    currentSection = section;
    currentFile = fileFor (index);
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
            done.add (describeStep (index, onSample, offSample, now));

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

// What the manifest says about one step.
juce::var Rev2Calibrator::describeStep (int step, juce::int64 on, juce::int64 off, juce::int64 end) const
{
    const auto& s = steps[(size_t) step];
    auto* o = new juce::DynamicObject();
    o->setProperty ("index", step);
    o->setProperty ("section", s.section);
    o->setProperty ("test", s.name);
    o->setProperty ("file", fileFor (step));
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
    o->setProperty ("noteOnSample", on);
    o->setProperty ("noteOffSample", off);
    o->setProperty ("endSample", end);
    auto* set = new juce::DynamicObject();
    for (auto& kv : s.set)
        set->setProperty (kv.first, kv.second);
    o->setProperty ("set", juce::var (set));
    return juce::var (o);
}

// The patches a run plays, beside the recordings, so the soft synth can play the same.
void Rev2Calibrator::writePatches() const
{
    if (bank.empty())
        return;
    const auto dir = folder.getChildFile ("patches");
    dir.createDirectory();
    for (auto& st : steps)
        if (st.patch >= 0 && st.patch < (int) bank.size() && ! st.keep)
        {
            // BANK TEST: as it is played (effects off and so on). EXTRA TESTS: as it is in the
            // list, with each step's own settings in the manifest.
            const auto prog = runKind == Run::bank ? programFor (st) : bank[(size_t) st.patch].second;
            juce::MemoryBlock syx;
            const juce::uint8 f0 = 0xF0, f7 = 0xF7;
            const auto dump = Rev2Patch::makeEditBufferDump (static_cast<const juce::uint8*> (prog.getData()), (int) prog.getSize());
            syx.append (&f0, 1);  syx.append (dump.getData(), dump.getSize());  syx.append (&f7, 1);
            dir.getChildFile (juce::String (st.patch).paddedLeft ('0', 3) + ".syx").replaceWithData (syx.getData(), syx.getSize());
        }
}

void Rev2Calibrator::writeExtraPlan (const juce::File& target, std::vector<std::pair<juce::String, juce::MemoryBlock>> patches, double sampleRate)
{
    Rev2Link dummyLink;
    Rev2Calibrator c (dummyLink);
    c.steps.clear();
    c.runKind = Run::extra;
    c.bank = std::move (patches);
    c.buildExtraSteps();
    c.folder = target;
    c.rate = sampleRate;
    c.base = plainProgram (juce::MemoryBlock ((size_t) Rev2Params::dataSize, true));
    target.createDirectory();
    c.writePatches();

    juce::int64 now = 0;
    auto after = [&now, sampleRate] (double seconds) { return now += (juce::int64) (seconds * sampleRate); };
    for (int i = 0; i < (int) c.steps.size(); ++i)
    {
        const auto& s = c.steps[(size_t) i];
        if (i == 0 || s.section != c.steps[(size_t) i - 1].section)
            now = 0;
        const auto on = after ((s.keep ? 0.0 : settleSeconds) + (s.firstNote >= 0 ? 0.5 : 0.0));
        const auto off = after (s.hold);
        const auto end = after (s.release + (s.gap >= 0.0f ? s.gap : gapSeconds));
        c.done.add (c.describeStep (i, on, off, end));
    }
    c.writeManifest (true);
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
