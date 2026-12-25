#include "Rev2Engine.h"
#include "Rev2Params.h"

namespace
{
    constexpr float twoPi = juce::MathConstants<float>::twoPi;

    // Log-domain interpolation in a table of 9 points, at knob 0, 16, 32 ... 112 and 127.
    inline float knobTable (const float* t, float v)
    {
        static const float knob[] = { 0, 16, 32, 48, 64, 80, 96, 112, 127 };
        const float x = juce::jlimit (0.0f, 127.0f, v);
        int i = 0;
        while (i < 7 && x > knob[i + 1]) ++i;
        const float f = (x - knob[i]) / (knob[i + 1] - knob[i]);
        if (t[i] <= 0.0f)
            return t[i + 1] * f;
        return t[i] * std::pow (t[i + 1] / t[i], f);
    }

    // Envelopes, measured on Tim's Rev2 (CALIBRATE, December 2026). All three follow one law, a
    // capacitor charging through a resistor: the attack heads for 1 and is over at 0.99 (4.6 time
    // constants; the kink is plain to see at every setting), decay and release glide towards their
    // targets for good, attack and decay share their times to 0.1%, and the release takes exactly
    // twice as long on the same knob setting. The filter envelope was read period by period off the
    // pitch of the ringing filter, down to the bottom. The amp envelope was read from the level, and
    // every attack, decay and release from 48 up falls on one curve of level against envelope, to
    // 0.05 dB: that curve is the VCA's (see vcaGain). (Until v0.6.36 the VCA's bend at the bottom was
    // taken for a 2% undershoot in the amp envelope and shorter times.) Time constants in seconds:
    constexpr float envTau[] = { 0.00045f, 0.00675f, 0.031f, 0.0586f, 0.1345f, 0.2163f, 0.4215f, 1.427f, 5.355f };
    constexpr float releaseTauScale = 2.0f, attackDone = 0.99f, shortestAttack = 0.0016f;
    // Envelope times between the measured settings. A curve in equal ratios is not quite it: from 16 to
    // 32 the Rev2 is slower (10.1 ms at 20 where the curve gives 8.2, 20.3 ms at 28 for 18.1, read off the
    // dry notes of CALIBRATE's delay and reverb tests), from 48 to 64 too (111 to 114 ms at 59, off the
    // ringing filter; the curve gives 104), and from 64 to 112 a little faster (all envelopes of the
    // 300-patch play-through fitted together, chance taken out: 4% at 88, 2 to 3% at 104). The time at 16 and
    // the bend under it come from that recording's quick releases, 14 patches from 8 to 26: with 7.75 ms at 16
    // those from 12 to 20 fell a tenth too slowly.
    inline float envTime (float v)
    {
        static constexpr float straighter[] = { 0.0f, 0.65f, 0.0f, 0.65f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };
        static constexpr float faster[]     = { -0.07f, 0.0f, 0.012f, 0.0f, 0.015f, 0.04f, 0.025f, 0.0f, 0.0f };
        const float curve = knobTable (envTau, v);
        const int i = juce::jlimit (0, 7, (int) (v / 16.0f));
        const float t = (v - 16.0f * (float) i) / 16.0f;
        if (straighter[i] > 0.0f)
            return curve + straighter[i] * (envTau[i] + (envTau[i + 1] - envTau[i]) * t - curve);
        return curve * (1.0f - 4.0f * faster[i] * t * (1.0f - t));
    }
    // The Sub Octave knob, measured at 32, 64, 96 and 127 on the plain test patch (dB under full:
    // 14.4, 6.9, 2.6) and at 8, 11 and 18 on factory patches (43, 32.6, 22.2; Racer, Nova Pad and
    // four more): close to a straight line that starts at knob 8, with a soft foot like the VCA's.
    // At 4 (Rev2 Horns) the Rev2's sub cannot be found, under 60 dB down.
    inline float subGain (float knob)
    {
        const auto law = [] (float c) { return std::pow (0.01155f * std::log1p (std::exp ((c - 0.0638f) / 0.01155f)), 1.028f); };
        static const float full = law (1.0f);
        return knob <= 0.0f ? 0.0f : law (knob) / full;
    }
    // The VCA: gain against its control, 0 to 1. Read off the amp envelope's decays, releases and
    // attacks at once (see envTau), 0 to -60 dB, within 0.12 dB of the measured curve. It does not open
    // until the control passes about 0.02 (the chip's data sheet: linear from 0.15 to 4.5 V), and bends
    // a little towards the top. So a slow swell stays silent at first: 0.3 s at attack 127.
    inline float vcaGain (float control)
    {
        static const auto bend = [] (float c)
        {
            const float over = (c - 0.02415f) / 0.00768f;
            const float x = 0.00768f * (over > 20.0f ? over : std::log1p (std::exp (over)));
            return std::pow (x, 1.197f) / (1.0f + 0.167f * x);
        };
        static const float shut = bend (0.0f), full = bend (127.0f / 128.0f) - shut;   // 1 with the envelope at sustain 127
        return (bend (juce::jlimit (0.0f, 1.0f, control)) - shut) / full;
    }
    // The delay stage, in seconds (a step of about 4 ms up to 48, then much longer). 16 was
    // 71 ms from single notes; two layers of BoiteMusique against each other over 36 notes
    // give 68.3 (the Rev2 starts each note up to 4 ms late, which the single notes could not
    // tell from the delay).
    constexpr float envDelay[] = { 0.0f, 0.0683f, 0.133f, 0.200f, 0.601f, 1.316f, 2.594f, 3.871f, 5.988f };
    // Up to 48 the delay is a count of fixed steps (4.27, 4.16 and 4.17 ms a step at 16, 32 and
    // 48), so it is a straight line between the measured points there, not the curve the
    // other tables use: Sitcom Piano's pad has Delay 25 on its amp envelope, which is 105 ms
    // on the line and 99 on the curve, and Tim's first passage (notes of about 100 ms, where
    // the pad must not speak) tells the two apart.
    inline float delayTime (float knob)
    {
        if (knob >= 48.0f)
            return knobTable (envDelay, knob);
        const int i = knob > 32.0f ? 2 : knob > 16.0f ? 1 : 0;
        return envDelay[i] + (envDelay[i + 1] - envDelay[i]) * (juce::jmax (0.0f, knob) - 16.0f * (float) i) / 16.0f;
    }
    // LFO rate below 90 (Hz), measured as tremolo; from 90 up it steps in semitones.
    inline float lfoHz (float rate)
    {
        rate = juce::jlimit (0.0f, 150.0f, rate);
        static const float hz[] = { 0.033f, 0.130f, 0.403f, 0.903f, 1.501f, 2.419f, 3.383f, 4.449f, 5.818f, 8.128f };
        // Measured up to 130: 8.1, 14.5, 25.8, 45.9, 81.1 Hz at 90 to 130, a tenth of an octave
        // less than a semitone a step (the semitone law ran 60% fast by 130).
        if (rate >= 90.0f)
            return 8.128f * std::pow (2.0f, (rate - 90.0f) * 0.08297f);
        const int i = juce::jlimit (0, 8, (int) (rate / 10.0f));
        return hz[i] * std::pow (hz[i + 1] / hz[i], (rate - (float) i * 10.0f) / 10.0f);
    }
    // Slop: each oscillator wanders slowly and a long way. How far it sits from its pitch (the
    // spread, in cents) and how fast it moves are two different things on the Rev2 (CALIBRATE,
    // osc 1 alone, 8 notes of 8 s at each setting, read as one 64 s track): at 16 the notes sat
    // 1.4 to 6.5 cents out, at 32 6 to 15, at 64 up to 60, at 127 up to 163 - a spread of about
    // 96 x (slop / 127)^1.55 - while inside one 8 s note the pitch moved only 0.6, 1.1, 13.5 and
    // 71 cents. So low settings wander slowly (a turn takes a minute) and high ones quickly.
    // The 21 Dec table was fitted to the movement inside a note alone and left low settings a
    // quarter of their real spread: Sitcom Piano (slop 23) had osc 2 within 3 cents of where
    // Fine put it, where the Rev2's voices sat 4 and 14 cents away and stayed there (Tim's
    // passage, 22 Dec: the same voice 8 s later had moved 2 to 3 cents). That offset sets how
    // fast osc 2 beats against osc 1's 4th harmonic: the fast warble on the high notes.
    constexpr float slopCents[] = { 0.0f, 3.5f, 9.5f, 21.0f, 38.0f, 52.0f, 65.0f, 76.0f, 86.5f };
    // How fast the wander runs, against the 21 Dec speed (a new target every 20 s or so).
    constexpr float slopSpeed[] = { 0.45f, 0.45f, 0.45f, 0.75f, 1.1f, 1.5f, 1.9f, 2.25f, 2.6f };
    // Glide, measured over two octaves cycle by cycle: a constant rate (Fixed Rate modes) or a fixed
    // time (Fixed Time modes). Seconds for 24 semitones, or seconds for any glide. At 32, 64 and 96
    // the time doubles with every 32 steps, and Fixed Time takes a third longer than Fixed Rate's two
    // octaves at every setting; 0, 16, 48 and 80 are filled in from that. Above 96 the speed, not the time,
    // runs straight down to its value at 127: Bock Box!, on 120, slides at 46 to 48 semitones a second
    // on the play-through, and the straight line says 48.5 (the table's own curve said 21).
    constexpr float glideRate24[] = { 0.001f, 0.0203f, 0.0338f, 0.048f, 0.0683f, 0.0959f, 0.1347f, 0.262f, 2.23f };
    constexpr float glideTime[]   = { 0.0013f, 0.027f, 0.0451f, 0.064f, 0.0909f, 0.128f, 0.1796f, 0.349f, 2.975f };
    inline float glideSeconds (const float* table, float knob)
    {
        if (knob <= 96.0f)
            return knobTable (table, knob);
        const float slow = 1.0f / table[8], fast = 1.0f / table[6];
        return 1.0f / (fast + (slow - fast) * (juce::jmin (127.0f, knob) - 96.0f) / 31.0f);
    }
    inline float semitonesToHz (float s)  { return 8.1758f * std::pow (2.0f, s / 12.0f); }

    inline float polyBlep (float t, float dt)
    {
        if (t < dt)         { t /= dt;             return t + t - t * t - 1.0f; }
        if (t > 1.0f - dt)  { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
        return 0.0f;
    }

    // How the Rev2's oscillators work, from the high-pitch test of 22 December (every wave at
    // 23 pitches from C5 to 6.6 kHz, compared cycle by cycle):
    //   - Each oscillator is a ramp (the saw core) that the other waves are cut from. The pulse
    //     is high while the ramp is under a fixed level. The triangle is the ramp folded over
    //     at its middle, and Saw + Triangle is the ramp folded over at two thirds, both through
    //     a stage that rounds off softly near its limit.
    //   - The ramp's size is not constant: it swells and shrinks with pitch (coreSize below),
    //     while the levels it is compared with stay put. So above C5 the saw's level, the pulse
    //     width and the triangle's symmetry all move together: at 2.1 kHz the saw is 2 dB down,
    //     a 50% pulse is 63% wide and the triangle has a step in it where the ramp resets early.
    //     One number per pitch fits the saw's level to 0.2 dB and the pulse width to 1%, and the
    //     folded shapes fit each recorded cycle to about -30 dB (triangle) and -27 dB (Saw + Tri).
    // The ramp's size against pitch, in steps of two semitones from C5 (523 Hz); above 6.6 kHz
    // the last slope carries on. Below C5 the size is right on every C and bulges in between,
    // by (1 + x) / 2^x for a pitch the fraction x of an octave above a C: 6% at F sharp. That is
    // what a ramp current set exactly at each octave and drawn in a straight line between them
    // gives. Measured on Sitcom Piano's pad layer (22 Dec): its oscillator 1 sits a fifth above
    // the key, where Shape Mod 99 leaves a 5.9% pulse on the triangle (null at harmonic 17, on
    // all four pad voices), against 0.5% on a C.
    inline float coreSize (float hz)
    {
        static const float size[] = { 1.006f, 1.053f, 1.076f, 1.083f, 1.052f, 1.030f, 1.000f, 0.979f, 0.949f, 0.914f, 0.876f, 0.835f, 0.793f,
                                      0.883f, 0.944f, 0.980f, 1.000f, 1.000f, 0.991f, 0.952f, 0.910f, 0.870f, 0.832f, 0.795f, 0.760f };
        const float pos = 6.0f * std::log2 (hz / 523.25f);
        if (hz < 32.7f)
        {
            // Under C1 the ramp stays too tall: 1.15 at 21 Hz, 1.19 at 8.4 Hz, 1.18 at the bottom.
            static const float at[] = { -6.0f, -5.96f, -4.626f, -3.9999f }, low[] = { 1.18f, 1.194f, 1.152f, 1.012f };
            const float oct = juce::jmax (-6.0f, pos / 6.0f);
            const int i = oct < at[1] ? 0 : oct < at[2] ? 1 : 2;
            return low[i] + (low[i + 1] - low[i]) * (oct - at[i]) / (at[i + 1] - at[i]);
        }
        if (pos <= 0.0f)
        {
            const float oct = std::log2 (hz / 523.25f);
            const float x = oct - std::floor (oct);
            return 1.012f * (1.0f + x) / std::exp2 (x);
        }     // Shape Mod 50 is a 49.4% pulse on every C from C1 to C5 (CALIBRATE)
        const int i = juce::jmin (23, (int) pos);
        return size[i] + (size[i + 1] - size[i]) * juce::jmin (1.0f, pos - (float) i);
    }

    // The voice's own steady offsets. The coupling ahead of the VCA takes a steady one off, but every
    // quick move of the cutoff, the resonance or Osc Mix moves the offset too, and thumps. Read off
    // the low end (under 60 Hz) of the 300-patch play-through, all patches fitted together: the thumps
    // worked out from each voice's cutoff, resonance, level and mix, against what the Rev2 has there and
    // the soft synth had not. Sizes fitted on one half of the patches predict the other half as well as
    // its own fit does, and come out the same for every voice, and for saws, triangles and pulses.
    // The filter: nothing for a cutoff under 40, a dip that is deepest at 105 to 118, and a strong lift
    // at the very top. It shrinks with resonance as the filter's own gain does, 1 / (1 + k). The first
    // CALIBRATE run agrees (no oscillators, full resonance, a square LFO on the cutoff): next to nothing
    // for jumps from 84 to anywhere up to 125, and 0.0027 when it goes past the top, here 0.007.
    // Resonance adds an offset in step with k, whatever the cutoff: most of the thump of Duck Sauce,
    // whose resonance falls from full at the start of every note.
    inline float filterOffset (float semis, float k)
    {
        constexpr int points = 12;
        static constexpr float cutoff[points] = { 40.0f, 55.0f, 70.0f, 85.0f, 105.0f, 118.0f, 130.0f, 142.0f, 150.0f, 158.0f, 166.0f, 175.0f };
        static constexpr float offset[points] = { 0.0f, -0.0042f, -0.0062f, -0.0098f, -0.0125f, -0.0124f, -0.0112f, -0.0063f, -0.0022f, 0.0044f, 0.0225f, 0.0350f };
        int i = 1;
        while (i < points - 1 && semis > cutoff[i])
            ++i;
        const float f = juce::jlimit (0.0f, 1.0f, (semis - cutoff[i - 1]) / (cutoff[i] - cutoff[i - 1]));
        return 0.0135f * k + (offset[i - 1] + (offset[i] - offset[i - 1]) * f) / (1.0f + k);
    }
    constexpr float mixOffset = -0.0295f;    // oscillator 1's side of Osc Mix, fully up (oscillator 2's: too small to read)
    constexpr float ampOffset = -0.0023f;    // the VCA's own, which goes up and down with its gain

    // The filter's laws (refit 23 December, all recordings at once: saws, noise and the ringing
    // filter from CALIBRATE, saws and triangles with and without Audio Mod from rounds 2 and 3).
    //
    // Resonance. The chip's resonance amplifier does not take the filter's output alone but the
    // output less a share of the input: input + k x clip (share x input - output). That is what
    // the data sheets of this chip family call a constant output against resonance, and it
    // explains by itself how far the bass drops, 5.5 to 8 dB at every resonance and in both
    // modes, which took five separate rules before. The amplifier's gain climbs straight up the
    // knob, 0.0595 a step, and starts to bend near the top. In 4-pole mode the filter rings by
    // itself over a gain of 4 (from about 76 on the knob), and as the gain is well past 4 at the
    // top, the clip holds the ring at a steady level even with noise going through it, as the
    // Rev2 does. In 2-pole mode the gain is 0.955 of that.
    // Before this the ring depended on a gain only just over 4, and noise made it waver.
    // Results against the recordings, before and after: the filter response test 80.3 to 83.4%,
    // the ring's pitch 40 cents out to 11, the filter nearly closed 86.1 to 91.8%.
    // All nine constants fitted again together on 24 December, on the same recordings and only while their
    // notes last (they stop at 0.53 s): saws through the 2-pole filter at resonance 64 come within 0.10 dB
    // a harmonic (0.34 before), through the 4-pole at 110 within 1.2 (1.7), and the 98 factory patches
    // that use resonance stay as they were.
    constexpr float inputShare4 = 0.265f, inputShare2 = 0.284f, resoLimit = 0.230f, resoOffset = 0.075f;
    inline float resoClip (float u) { const float q = u * u; return u / std::sqrt (std::sqrt (1.0f + q * q)); }
    const float resoClipRest = resoClip (resoOffset);
    inline float resoGain (float knob, bool fourPole)
    {
        // The first five steps do nothing, and the gain is back on its straight line by 45: the data sheet
        // has the resonance off up to 0.3 V. The CALIBRATE recordings start at 32, so this is read off the
        // 300-patch play-through: patches with the knob at 8 to 24 each fit best about five steps down
        // (45 patches gain a point or more, 10 lose, and the recordings from 32 up are matched as before).
        // Under 20 it is a little later still, about 1.7 steps at 10 (all patches and knobs fitted together).
        knob = juce::jmax (0.0f, knob - 5.0f * juce::jlimit (0.0f, 1.0f, (45.0f - knob) / 21.0f) - 1.7f * juce::jlimit (0.0f, 1.0f, (20.0f - knob) / 10.0f));
        const float u = 0.0595f * knob / 6.08f;
        return (fourPole ? 1.0f : 0.955f) * 6.08f * u / std::cbrt (1.0f + u * u * u);
    }
    // Each stage of the filter gives way a little when it has to move fast.
    constexpr float stageDrive = 0.752f;
    inline float stageClip (float u) { u = juce::jlimit (-3.0f, 3.0f, u); return u * (27.0f + u * u) / (27.0f + 9.0f * u * u); }
    // How far a full amount of the envelope or of a modulation moves the cutoff, in semitones: read off the
    // ringing filter's pitch with DC at -31, -8, 8 and 32 and the envelope at 32 and 64 (163 until v0.6.36,
    // which came out 0.8 semitones high at 32 and 1.6 at 64).
    constexpr float cutoffReach = 159.7f;
    // Tuning, in semitones over what the knob says (84 = middle C). Set so that the ringing filter
    // lands on the Rev2's pitch, measured every 6 steps of the knob from 24 to 150: it runs 2%
    // sharp of the scale all the way up, and bends up further near the top. The ring itself sits
    // about a semitone under the stages' own corner. (Noise through the 2-pole filter asks for a peak a
    // semitone higher at resonance 32, 64 and 127, but not at 96, and saws through it at 90, which match to
    // 0.1 dB as it stands, go 0.4 dB out: not built.)
    inline float cutoffTuning (float semis, float k, bool fourPole)
    {
        static const float full = resoGain (127.0f, true);
        return 0.9f + 0.0205f * (semis - 84.0f) + juce::jmin (2.2f, 0.7f * std::exp2 ((semis - 138.0f) / 8.5f))
             + (fourPole ? 0.032f * (k - full) : 0.0f);
    }

    // The waves, as the Rev2's voice chip makes them (refit 23 December). The voice chip is a DSI
    // PA397, of the Curtis CEM3396 family, and the data sheet of a modern copy (AS3397) gives the
    // layout. A timing capacitor makes the ramp. One shaper turns it into the wave: its output
    // climbs from a floor to a peak while the ramp goes from 0 to half way, and falls back to the
    // floor by the top. How tall the ramp is against that shaper is what picks the wave: half
    // height only ever climbs (sawtooth), full height climbs and falls (triangle), and three
    // quarters is Saw + Triangle. The pulse is a comparator on the same ramp, high from the
    // reset until the ramp passes the Shape Mod level, and it is added to the wave after the
    // shaper.
    // Fitted jointly, level and phase of up to 23 harmonics, to 121 recordings: every wave at 5 or
    // 15 Shape Mod settings, C1 to C5 (CALIBRATE; EXTRA TESTS round 2), and at 13 pitches from C5
    // to 2.3 kHz (round 4). One shaper serves all three waves, and the ramp heights, left free,
    // came out at 0.491 and 0.753 of the triangle's. Mean error of harmonics 2 to 10 on the plain
    // waves: triangle 0.4 dB, saw 0.2, Saw + Tri 0.25 (the separate formulas used before: 2.2, 1.05
    // and 0.7). (Those had the triangle's rounding at the wrong end, and the saw's
    // step falling as Shape Mod went up where the chip's grows.)
    // `ratio` is the ramp's height for the wave, `gain` its level, `base` and `height` where the
    // wave and the pulse sit on the output stage, which bends a little (stage below). `corner` is
    // how round the shaper's peak is and `fall` how much steeper than its climb the turn there is.
    // The saw's top just reaches that peak, and folds over it between the Cs, where the ramp is
    // taller: at F sharp its 6th to 9th harmonics are 0.8 to 1.3 dB down for it (saws at C1 to
    // C5, F sharp 2 and 3, A3 and every second note from C5 up, December 2026: 0.03 dB left over).
    // `out` is the wave's level at the end. The four waves are balanced on held notes from both days
    // of recordings (21 and 22 December): within 0.1 dB of each other.
    struct ChipWave { float ratio, gain, base, height, corner, fall, bend, limit, out; };
    constexpr ChipWave chipWaves[] = { {}, { 0.5034f, 0.9889f, -0.8493f, 1.3192f, 0.0059f, 1.6434f, 0.0927f, 0.0381f, 1.0108f },     // saw
                                           { 0.7526f, 1.0328f, -1.2372f, 1.3960f, 0.0098f, 1.9225f, 0.0463f, 0.0335f, 1.0180f },     // saw + triangle
                                           { 1.0f,    1.0f,    -1.0f,    1.3487f, 0.0098f, 1.9225f, 0.0460f, 0.0319f, 1.0283f } };   // triangle
    constexpr float pulseHeight = 1.385f;                  // the pulse on its own

    // The shaper: the ramp's level in (the triangle's ramp runs from 0 to about 1), the wave out.
    // The corners: sharp where it leaves the floor (0.026), a little round at the peak (0.500), and
    // at 1.021 it is back on the floor and stays there. It falls 8% slower than it climbs. The far
    // floor shows on the low notes, where the ramp is taller than the shaper needs (coreSize): a
    // triangle at 8 Hz lies flat for a sixth of its cycle, at 21 Hz for an eighth (CALIBRATE, DC to
    // pitch, with the high-passes after it undone; 5 dB of error in its harmonics became 0.5).
    inline float chipShaper (const ChipWave& w, float ramp)
    {
        const auto over = [] (float u, float soft) { return 0.5f * (u + std::sqrt (u * u + soft * soft)); };
        const float x = ramp * w.ratio;
        return 4.121f * (over (x - 0.0262f, 0.0f) - w.fall * over (x - 0.5003f, w.corner) + (w.fall - 1.0f) * over (x - 1.0206f, 0.0163f));
    }
    // On the saw the whole ramp sits higher the lower the note (0.033 of its height at C2, 0.066 at
    // C1). Its comparator sees the same: the pulse Shape Mod adds gets narrower (chipPulseWidth).
    inline float rampLift (int shape, float hz) { return shape == 1 ? 0.0328f * 65.4f / juce::jmax (32.7f, hz) : 0.0f; }
    // The output stage: `bend` is its lean to one side, `limit` how it flattens towards both ends. Refit
    // on 23 December to the saw and Saw + Tri on C1 to C5 at five Shape Mod settings each, levels
    // included (0.1 and 0.2 dB left over in 25 recordings apiece; with one bend for all, the waves
    // with Shape Mod near the top were 1 dB too quiet), and then to the triangle (0.2 dB). The triangle's second harmonic is 27 to
    // 29 dB down in six recordings, two days apart.
    inline float chipStage (const ChipWave& w, float y) { return w.out * (y + w.bend * y * y - w.limit * y * y * y); }

    // What each wave and its added pulse carry over a stretch of the ramp, from 0 to x: the area
    // under the wave, and under the pulse on top of it. The averages come from these.
    struct ChipAreas
    {
        static constexpr int size = 650;
        static constexpr float top = 1.3f;
        float wave[4][size + 1] {}, pulse[4][size + 1] {};
        ChipAreas()
        {
            constexpr int sub = 8;
            const float dx = top / (float) (size * sub);
            for (int s = 1; s < 4; ++s)
            {
                const auto& w = chipWaves[s];
                double a = 0.0, b = 0.0;
                for (int i = 0; i < size * sub; ++i)
                {
                    const float y = w.gain * chipShaper (w, ((float) i + 0.5f) * dx) + w.base, plain = chipStage (w, y);
                    a += plain * dx;
                    b += (chipStage (w, y + w.height) - plain) * dx;
                    if ((i + 1) % sub == 0) { wave[s][(i + 1) / sub] = (float) a;  pulse[s][(i + 1) / sub] = (float) b; }
                }
            }
        }
        static float read (const float* t, float x)
        {
            const float pos = juce::jlimit (0.0f, (float) size - 0.001f, x * ((float) size / top));
            const int i = (int) pos;
            return t[i] + (t[i + 1] - t[i]) * (pos - (float) i);
        }
        static float between (const float* t, float from, float to) { return read (t, to) - (from > 0.0f ? read (t, from) : 0.0f); }
    };
    const ChipAreas chipAreas;

    // The wave's own average over a cycle (without the pulse), for a ramp of size `core` that
    // starts from `lift`.
    inline float waveMean (int shape, float core, float lift)
    {
        return shape >= 1 && shape <= 3 ? ChipAreas::between (chipAreas.wave[shape], lift, lift + core) / juce::jmax (0.002f, core) : 0.0f;
    }
    // The average the pulse adds: high for the first `width` of the cycle.
    inline float pulseMean (int shape, float core, float lift, float width)
    {
        return shape == 4 ? pulseHeight * width : ChipAreas::between (chipAreas.pulse[shape], lift, lift + core * width) / juce::jmax (0.002f, core);
    }

    // How much of the cycle the pulse is high for, from the Shape Mod knob (0 to 1, modulation
    // included), the ramp's size and the oscillator's pitch. The comparator's level against the
    // knob is not quite a straight line, and each wave has its own offset; the tables hold that
    // level every 5 knob steps (triangle and Saw + Tri: 15 settings, saw and pulse: 5). The dip
    // at 50 on the triangle and Saw + Tri is there in both runs, a day's use apart. The saw and the pulse
    // have it too: their settings in between come from the 300-patch play-through, where pulses at 42 to
    // 47 and 53 to 55 are 1 to 2% of the cycle wider than a straight line from 25 to 50 to 75 makes them
    // (Mod Me, Ultra Split, Pixels, Stalactites, Psyncopath, Bwem Bass), and those at 10 to 27, 39, 50, 51
    // and 62 are on it. On the saw
    // the level sinks towards the low notes (at Shape Mod 50: 0.048 at 33 Hz, 0.030 at 65, 0.019
    // at 131 and 0.010 at 523), and on Saw + Tri by a third as much. The pulse alone also widens
    // with pitch by a fixed time at the low settings (about 10 us). On the other waves the pulse is
    // off at Shape Mod 0 and never closes above that either (Termina, a triangle at Shape Mod 1:
    // its whole top end is that pulse).
    inline float chipPulseWidth (int shape, float knob, float core, float hz)
    {
        if (shape < 1 || shape > 4 || (shape != 4 && knob <= 0.004f))
            return 0.0f;
        static const float level[4][21] = {
            { -0.0084f, 0.0407f, 0.0897f, 0.1388f, 0.1878f, 0.2369f, 0.2868f, 0.3369f, 0.3873f, 0.4469f, 0.4768f, 0.5427f, 0.5882f, 0.6421f, 0.6916f, 0.7390f, 0.7920f, 0.8450f, 0.8980f, 0.9510f, 0.9934f },
            { -0.0220f, 0.0288f, 0.0800f, 0.1290f, 0.1768f, 0.2367f, 0.2954f, 0.3458f, 0.3962f, 0.4397f, 0.4831f, 0.5402f, 0.5973f, 0.6480f, 0.6987f, 0.7465f, 0.8012f, 0.8577f, 0.9141f, 0.9608f, 1.0043f },
            { -0.0100f, 0.0382f, 0.0886f, 0.1383f, 0.1891f, 0.2376f, 0.2921f, 0.3450f, 0.3978f, 0.4417f, 0.4828f, 0.5422f, 0.6015f, 0.6531f, 0.7046f, 0.7532f, 0.8093f, 0.8676f, 0.9258f, 0.9800f, 1.0040f },
            {  0.0029f, 0.0531f, 0.1023f, 0.1514f, 0.2006f, 0.2497f, 0.3015f, 0.3532f, 0.4055f, 0.4667f, 0.4985f, 0.5663f, 0.6136f, 0.6693f, 0.7206f, 0.7699f, 0.8270f, 0.8741f, 0.9143f, 0.9624f, 1.0034f } };
        const float pos = juce::jlimit (0.0f, 1.0f, knob) * 99.0f / 5.0f;
        const int i = juce::jmin (19, (int) pos);
        float at = level[shape - 1][i] + (level[shape - 1][i + 1] - level[shape - 1][i]) * (pos - (float) i) * (i == 19 ? 1.25f : 1.0f);   // the last step is 95 to 99
        if (shape <= 2)
        {
            // Low notes narrow the pulse: the ramp stands taller there (see rampLift).
            const float k = juce::jlimit (0.0f, 1.0f, knob), low = std::pow (65.4f / juce::jmax (32.7f, hz), shape == 1 ? 0.9f : 0.75f);
            at -= shape == 1 ? (0.0067f + 0.0317f * k) * low : 0.0116f * juce::jmin (1.0f, 0.28f + 1.44f * k) * low;
        }
        // On the triangle and the pulse they widen it, near the top of the knob: at 99 the gap left at
        // the end of the cycle is 0.2 to 0.3% wider with every octave up, and at C1 it is all but shut
        // (0.13% on the triangle; the pulse falls silent there). Read off both days of recordings. The
        // gap itself was 0.8% wider on the first day than on the second: this is half way between.
        if (shape >= 3)
        {
            const float k = juce::jlimit (0.0f, 1.0f, knob);
            at += k * k * k * 0.0023f * std::log2 (130.8f / juce::jmax (16.0f, hz))
                  + 0.0065f * juce::jlimit (0.0f, 1.0f, 2.0f * k - 0.5f) * juce::jlimit (0.0f, 1.0f, (65.4f - hz) / 32.7f);
        }
        if (shape == 4)
        {
            // The falling edge comes late by this many microseconds at Shape Mod 0, 25, 50, 75 and 99.
            static const float late[] = { 8.4f, 11.0f, 4.8f, 0.0f, 0.0f, 0.0f };
            const float q = juce::jlimit (0.0f, 1.0f, knob) * 3.96f;
            const int j = (int) q;
            // The thinnest pulse: 0.29% of the cycle at C1 and 0.16% more with every octave up.
            const float thinnest = 0.0029f + 0.0016f * std::log2 (juce::jmax (16.4f, hz) / 32.7f);
            return juce::jlimit (thinnest, 0.999f, at / core + 1.0e-6f * hz * (late[j] + (late[j + 1] - late[j]) * (q - (float) j)));
        }
        static const float gap[] = { 0.002f, 0.007f, 0.001f };
        return juce::jlimit (0.004f, 1.0f - gap[shape - 1], at / core);
    }

    // One sample of a wave, in units where the plain sawtooth swings between -1 and +1 below C5.
    // `width` is chipPulseWidth, `core` the ramp's size at this pitch and `mean` waveMean at that
    // size. Every shape is centred on zero, as it is after the chip's coupling capacitor.
    // `edge` is the oscillator's own hiss at this moment (Voice::hissFast, a fraction of the
    // ramp's height). Measured between the harmonics of held notes: what the amp's flutter (see
    // renderVoice) does not explain is a little hiss under every wave, strongest under the saw,
    // and edges that jitter on the waves cut with a comparator: the pulse, and the step Shape Mod
    // adds to the other waves. The jitter grows with the comparator's threshold: a saw-triangle or
    // triangle with Shape Mod at 20 to 50 has a flat hiss 94 and 101 dB a hertz under the note, and
    // the triangle at 99 one of 86. (Until v0.6.36 all of this was fitted to the very first
    // CALIBRATE recording, whose notes flutter three times as much as in every run since.)
    // `phase` is how far the timer has counted towards the reset, `ramp` the ramp's own height,
    // which is `core` times the phase unless the pitch has moved within the cycle, and `top` the
    // height the last reset fell from (see renderVoice). `comparator` takes the bare pulse that Shape Mod
    // adds, centred on zero.
    inline float oscillator (int shape, float phase, float inc, float width, float core, float lift, float mean, float edge, float ramp, float top,
                             float* comparator = nullptr)
    {
        static constexpr float hiss[] = { 0.0f, 0.85f, 0.2f, 0.17f, 0.15f };
        if (shape < 1 || shape > 4)
            return 0.0f;
        const bool justReset = phase < inc, resetsNext = phase > 1.0f - inc;
        const float from = justReset ? top : ramp + (1.0f - phase) * core;                // the height the ramp drops from
        const float resetBlep = justReset || resetsNext ? 0.5f * polyBlep (phase, inc) : 0.0f;
        float on = 0.0f, w = 0.0f;                         // the comparator: 1 until the ramp passes `w` of a full cycle
        if (width > 0.0f)
        {
            w = juce::jlimit (0.001f, 0.999f, width - (0.02f + 0.11f * width) * edge / core);
            const float past = ramp / core - w;
            // The edge is only ever next to `past` = 0. (When the pitch jumps up mid-cycle the ramp
            // can stand taller than its new size, which would otherwise look like a second edge.)
            const float edgeAt = past < 0.0f ? past + 1.0f : juce::jmin (past, 0.5f);
            // It is not a clean step: the comparator needs a little of the ramp to change over, so the
            // slower the ramp the softer the edge. Over nine pulses (C1, C2 and C3, Shape Mod 25, 50 and
            // 75) the edge's harmonics fall away at the same harmonic number, 6 dB down at the 200th, as
            // a tanh 0.05% of the cycle wide would make them, within 0.1 to 0.5 dB; the reset is sharp.
            // Here the band-limited step is widened by as much; on the saw it takes 1.7 times the width.
            // (With a clean step, waves with Shape Mod up were 3 to 9 dB too bright over 5 kHz at C1 and
            // 1 to 7 at C2.)
            static constexpr float softnesses[] = { 0.0f, 3.8e-3f, 2.5e-3f, 2.2e-3f, 2.1e-3f };
            const float softness = softnesses[shape];
            on = (past < 0.0f ? 1.0f : 0.0f) - 0.5f * polyBlep (edgeAt, std::sqrt (inc * inc + softness * softness))
                 + (from > w * core ? resetBlep : 0.0f);
        }
        if (shape == 4)
            return pulseHeight * (on - w) + hiss[4] * edge;

        const auto& c = chipWaves[shape];
        float y = chipShaper (c, ramp + lift);
        if (resetBlep != 0.0f)                             // the reset, from wherever the wave had got to
            y += (chipShaper (c, lift) - chipShaper (c, from + lift)) * resetBlep;
        y = c.gain * y + c.base;
        if (comparator != nullptr)
            *comparator = on - w;
        float out = chipStage (c, y + c.height * on) - mean + hiss[shape] * edge;
        if (w > 0.0f)
            out -= pulseMean (shape, core, lift, w);
        return out;
    }

    // Each wave's average over a cycle, which oscillator() leaves out (every shape there is
    // centred on zero). On the Rev2 that average goes into the filter with the wave and only
    // the chip's coupling capacitor takes it off, slowly: see updateVoice. Two things move it:
    // the comparator's pulse (the pulse wave itself, and the one Shape Mod adds to the other
    // waves), and the ramp's size, because the ramp starts from the same level at every pitch
    // and only its top moves (counted from its size on a C). `core` is the ramp as the
    // comparator sees it and `mean` waveMean at the ramp's own size. How the waves' averages
    // sit against each other is not known, so they are taken as equal: an oscillator mix that
    // moves throws no kick of its own (with the waves' full averages in, the two factory
    // patches that sweep the mix with an LFO at full depth each scored 14 points worse on the
    // play-through).
    constexpr float rampOnC = 1.012f;
    inline float shapeOffset (int shape, float width, float core, float lift, float mean)
    {
        if (shape == 4)               return pulseHeight * width;
        if (shape < 1 || shape > 3)   return 0.0f;
        static const float onC[] = { 0.0f, waveMean (1, rampOnC, 0.0f), waveMean (2, rampOnC, 0.0f), waveMean (3, rampOnC, 0.0f) };
        return mean - onC[shape] + (width > 0.0f ? pulseMean (shape, core, lift, width) : 0.0f);
    }

    // The ids the engine reads, resolved once to byte offsets.
    const char* const ids[] = {
        "osc1freq", "osc2freq", "osc1fine", "osc2fine", "osc1shape", "osc2shape", "osc1shapemod", "osc2shapemod",
        "osc1glide", "osc2glide", "osc1key", "osc2key", "osc1reset", "osc2reset", "sync", "glide", "glidemode", "slop", "mix", "noise", "sub",
        "cutoff", "reso", "keyamt", "audiomod", "poles",
        "fenvamt", "fenvvel", "fenvdelay", "fenvattack", "fenvdecay", "fenvsustain", "fenvrelease",
        "aenvamt", "aenvvel", "aenvdelay", "aenvattack", "aenvdecay", "aenvsustain", "aenvrelease",
        "env3amt", "env3vel", "env3delay", "env3attack", "env3decay", "env3sustain", "env3release", "env3dest", "env3repeat",
        "spread", "volume", "vcalevel", "panmode", "unison", "unisondetune", "unisonmode", "bendrange", "bpm",
        "wheelamt", "wheeldest", "pressamt", "pressdest", "velamt", "veldest", "layermode", "splitpoint", "keymode" };
    enum Id {
        osc1freq, osc2freq, osc1fine, osc2fine, osc1shape, osc2shape, osc1shapemod, osc2shapemod,
        osc1glide, osc2glide, osc1key, osc2key, osc1reset, osc2reset, syncId, glideId, glidemodeId, slopId, mixId, noiseId, subId,
        cutoffId, resoId, keyamt, audiomodId, poles,
        fenvamt, fenvvel, fenvdelay, fenvattack, fenvdecay, fenvsustain, fenvrelease,
        aenvamt, aenvvel, aenvdelay, aenvattack, aenvdecay, aenvsustain, aenvrelease,
        env3amt, env3vel, env3delay, env3attack, env3decay, env3sustain, env3release, env3dest, env3repeat,
        spreadId, volumeId, vcalevel, panmode, unisonId, unisondetune, unisonmode, bendrange, bpmId,
        wheelamt, wheeldest, pressamt, pressdest, velamt, veldest, layermodeId, splitpointId, keymodeId, numIds };
}

Rev2Engine::Rev2Engine()
{
    for (auto* id : ids)
    {
        auto* d = Rev2Params::find (id);
        jassert (d != nullptr);
        offsets.push_back (d != nullptr ? d->offset : 0);
    }
    for (int i = 0; i < 4; ++i)
        for (auto* suffix : { "rate", "shape", "amt", "dest", "sync", "keysync" })
            offsets.push_back (Rev2Params::find ("lfo" + juce::String (i + 1) + suffix)->offset);
    for (int i = 0; i < 8; ++i)
        for (auto* suffix : { "src", "amt", "dest" })
            offsets.push_back (Rev2Params::find ("mod" + juce::String (i + 1) + suffix)->offset);
}

void Rev2Engine::prepare (double sampleRate)
{
    sr = sampleRate;
    // Voices run near 176.4/192 kHz whatever the host rate (4x at 44.1/48k, 2x at 88.2/96k,
    // as is at 176.4/192k), so the filter and oscillators sound the same at every rate.
    osFactor = sampleRate < 70000.0 ? 4 : sampleRate < 140000.0 ? 2 : 1;
    osr = osFactor * sampleRate;
    for (int bus = 0; bus < 2; ++bus)
    {
    oversampler[bus] = std::make_unique<juce::dsp::Oversampling<float>> (2, (size_t) (osFactor == 4 ? 2 : osFactor == 2 ? 1 : 0),
                                                                     juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
    oversampler[bus]->initProcessing ((size_t) osChunk);
    hostChunk[bus].setSize (2, osChunk);
    effects[bus].prepare (sampleRate, osFactor);
    }
    sharedNoise.assign ((size_t) juce::jmax (256, osFactor * osChunk), 0.0f);     // 256: a cold voice's run-in, see startVoice
    noiseScale = std::sqrt ((float) (osr / 48000.0));      // as loud per Hz at every rate (set at 48 kHz; from the factor alone it was 3 dB down at 96)
    noiseCoeff = 1.0f - std::exp (-6.2832f * 60000.0f / (float) osr);
    hissPeriod = juce::jmax (1, juce::roundToInt ((float) osr / 2000.0f));
    hissFastCoeff = 1.0f - std::exp (-6.2832f * 400.0f / (float) osr);
    hissFastScale = std::sqrt (2.22e-9f * (float) osr);
    gainFastCoeff = 1.0f - std::exp (-6.2832f * 550.0f / (float) osr);
    gainFastScale = std::sqrt (9.4e-10f * (float) osr);
    dcCoeff = 1.0f - std::exp (-1.0f / (0.135f * (float) osr));     // see render
    voiceDcCoeff = 1.0f - std::exp (-1.0f / (0.05f * (float) osr));   // see renderVoice
    // The Rev2's own idle noise (see setNoiseFloor): fixed corners in Hz, and levels per Hz, so
    // it sounds the same at every host rate.
    floorHpCoeff = std::exp (-6.2832f * 9000.0f / (float) sampleRate);
    floorBrownCoeff = std::exp (-6.2832f * 20.0f / (float) sampleRate);
    floorWhiteScale = std::sqrt ((float) sampleRate / 48000.0f);
    auDcCoeff = 1.0f - std::exp (-6.2832f * 20.0f / (float) osr);
    auLag = juce::jmin (8000, juce::roundToInt (0.0021 * osr));
    latency = juce::roundToInt (oversampler[0]->getLatencyInSamples());
    reset();
}

// Mixes a seed and a count into a seed that shares nothing with its neighbours (splitmix64).
static juce::int64 mixSeed (juce::int64 seed, juce::int64 count)
{
    auto x = (juce::uint64) seed + 0x9e3779b97f4a7c15ULL * (juce::uint64) (count + 1);
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return (juce::int64) (x ^ (x >> 31));
}

void Rev2Engine::reset()
{
    for (auto& v : voices)
        v = Voice();
    for (auto& p : players)
        p = Player();
    bend = modWheel = pressure = breath = foot = expression = 0.0f;
    std::memset (auRing, 0, sizeof (auRing));
    std::memset (auAcc, 0, sizeof (auAcc));
    std::memset (dcState, 0, sizeof (dcState));
    auBase = 0;
    sustainPedal = false;
    layerRobin[0] = layerRobin[1] = 0;
    monoCount[0] = monoCount[1] = 0;
    monoNote[0] = monoNote[1] = -1;
    monoWait[0] = monoWait[1] = 0.0;
    std::fill (std::begin (subHang), std::end (subHang), 0.0f);
    tickPos = 0;
    // Same notes in, same audio out: bounces match real time and tests can null.
    seedRandom (0x5265763211LL);
    // Where the voices stand in a Key Step sequence is left from everything they have played. In the 300-patch
    // play-through they are a few steps apart, so they start out like that.
    for (int i = 0; i < maxVoices; ++i)
        for (auto& step : voices[i].tracks.step)
            step = (int) (mixSeed (drawSeed, -40 - i) & 3);
    for (int bus = 0; bus < 2; ++bus)
    {
        if (oversampler[bus] != nullptr)
            oversampler[bus]->reset();
        effects[bus].reset();
        for (auto& m : fxMod[bus]) m = 0.0f;
    }
}

static constexpr int chordOffset = 126;   // in a layer's data; not a panel parameter

void Rev2Engine::decodeLayer (Layer& l, const juce::uint8* data, int base) const
{
    auto get = [&] (int id) { return (int) data[base + offsets[(size_t) id]]; };

    for (int o = 0; o < 2; ++o)
    {
        l.oscFreq[o] = get (osc1freq + o);         l.oscFine[o] = get (osc1fine + o);
        l.oscShape[o] = get (osc1shape + o);       l.oscShapeMod[o] = get (osc1shapemod + o);
        l.oscGlide[o] = get (osc1glide + o);       l.oscKey[o] = get (osc1key + o) != 0;
        l.oscReset[o] = get (osc1reset + o) != 0;
    }
    l.sync = get (syncId) != 0;   l.glideOn = get (glideId) != 0;   l.glideMode = get (glidemodeId);
    l.slop = get (slopId);        l.mix = get (mixId);   l.noise = get (noiseId);   l.sub = get (subId);
    l.cutoff = get (cutoffId);    l.reso = get (resoId); l.keyAmt = get (keyamt);   l.audioMod = get (audiomodId);
    l.fourPole = get (poles) != 0;
    l.fenv = { get (fenvamt) - 127, get (fenvvel), get (fenvdelay), get (fenvattack), get (fenvdecay), get (fenvsustain), get (fenvrelease) };
    l.aenv = { get (aenvamt), get (aenvvel), get (aenvdelay), get (aenvattack), get (aenvdecay), get (aenvsustain), get (aenvrelease) };
    l.env3 = { get (env3amt) - 127, get (env3vel), get (env3delay), get (env3attack), get (env3decay), get (env3sustain), get (env3release) };
    l.env3Dest = get (env3dest);  l.env3Repeat = get (env3repeat) != 0;
    l.spread = get (spreadId);    l.volume = get (volumeId);  l.vcaLevel = get (vcalevel);
    l.unison = get (unisonId) != 0;  l.unisonDetune = get (unisondetune);
    l.unisonVoices = get (unisonmode) >= 16 ? 1 : get (unisonmode) + 1;
    l.keyMode = juce::jlimit (0, 5, get (keymodeId));
    // Unison Mode 16 is Chord: one key plays a stored chord, one voice a note. Measured on the
    // 300-patch play-through (Chord Shadowland, Lush House, Wobbly Stab): the notes sit in the
    // four bytes after Unison Mode's neighbour, as semitones above the key, 127 for an unused
    // slot (0 3 5 8, 0 5 10, 0 4 7 11 match the pitches the Rev2 played). Programs saved by an
    // older OS hold 60 in all four, which is taken as the key alone.
    l.chordNotes = 0;
    if (get (unisonmode) >= 16)
    {
        const int first = data[base + chordOffset];
        for (int i = 0; i < 4; ++i)
        {
            const int value = data[base + chordOffset + i];
            const int semis = value - (first >= 24 && first != 127 ? first : 0);   // older OS: MIDI notes
            bool fresh = value != 127 && semis >= 0 && semis <= 60;
            for (int j = 0; j < l.chordNotes; ++j)
                fresh = fresh && l.chord[j] != semis;
            if (fresh)
                l.chord[l.chordNotes++] = semis;
        }
        if (l.chordNotes == 0)
            l.chord[l.chordNotes++] = 0;
    }
    l.bendRange = get (bendrange);   l.bpm = get (bpmId);
    l.wheel = { 13, get (wheelamt) - 127, get (wheeldest) };
    l.pressure = { 14, get (pressamt) - 127, get (pressdest) };
    l.velocity = { 18, get (velamt) - 127, get (veldest) };
    // Breath and Foot have an amount and a destination of their own like these, but no panel controls.
    l.breath = { 15, (int) data[base + 105] - 127, data[base + 106] };
    l.foot = { 16, (int) data[base + 109] - 127, data[base + 110] };

    int i = numIds;
    for (auto& lfo : l.lfo)
    {
        lfo.rate = data[base + offsets[(size_t) i]];       lfo.shape = data[base + offsets[(size_t) i + 1]];
        lfo.amount = data[base + offsets[(size_t) i + 2]]; lfo.dest = data[base + offsets[(size_t) i + 3]];
        lfo.sync = data[base + offsets[(size_t) i + 4]] != 0;
        lfo.keySync = data[base + offsets[(size_t) i + 5]] != 0;
        i += 6;
    }
    for (auto& m : l.mod)
    {
        m.source = data[base + offsets[(size_t) i]];
        m.amount = (int) data[base + offsets[(size_t) i + 1]] - 127;
        m.dest = data[base + offsets[(size_t) i + 2]];
        i += 3;
    }

    // Does anything but an envelope reach the VCA? (13 = VCA Level; sources 9 to 11 are the envelopes.)
    l.drones = l.vcaLevel > 0;
    for (auto& lfo : l.lfo)
        l.drones = l.drones || (lfo.dest == 13 && lfo.amount > 0);
    for (auto& m : l.mod)
        l.drones = l.drones || (m.dest == 13 && m.amount != 0 && m.source >= 5 && (m.source < 9 || m.source > 11)
                                && (m.amount > 0 || m.source <= 8 || m.source == 12 || m.source == 20 || m.source == 22));
    for (auto* m : { &l.wheel, &l.pressure, &l.velocity })
        l.drones = l.drones || (m->dest == 13 && m->amount > 0);

    // Arpeggiator and sequencers. Offsets into the program data, from the Rev2's parameter list.
    l.clockDiv = data[base + 131];    l.arpMode = data[base + 132];   l.arpRange = data[base + 133];
    l.arpRepeats = data[base + 134];  l.arpOn = data[base + 136] != 0;
    l.seqMode = data[base + 138];     l.seqType = data[base + 139];
    l.fxType = data[base + 115];      l.fxOn = data[base + 116] != 0;  l.fxMix = data[base + 117];
    l.fxP1 = data[base + 118];        l.fxP2 = data[base + 119];       l.fxSync = data[base + 120] != 0;  l.fxDiv = data[base + 121];
    for (int t = 0; t < 4; ++t)
    {
        l.gatedDest[t] = data[base + 111 + t];
        std::memcpy (l.gated[t], data + base + 140 + 16 * t, 16);
    }
    for (int t = 0; t < 6; ++t)
    {
        // The program is 2046 bytes, so layer B's last track is two steps short of 64.
        const auto copy = [data] (juce::uint8* dest, int from)
        {
            const int n = juce::jlimit (0, 64, Rev2Params::dataSize - from);
            std::memset (dest, 0, 64);
            std::memcpy (dest, data + from, (size_t) n);
        };
        copy (l.polyNote[t], base + 256 + 128 * t);
        copy (l.polyVel[t], base + 320 + 128 * t);
    }
}

void Rev2Engine::setProgram (const juce::uint8* data, int size)
{
    if (size < Rev2Params::dataSize)
        return;
    // A turned knob changes a byte or two, a newly loaded patch many.
    int changed = 0;
    for (int i = 0; i < Rev2Params::dataSize; ++i)
        changed += data[i] != lastProgram[(size_t) i] ? 1 : 0;
    if (changed > 0)
        std::copy (data, data + Rev2Params::dataSize, lastProgram.begin());
    if (changed > 12)
        restartEffectLfos();
    // A new patch starts its resting voices' envelopes from zero; a voice that hasn't rested yet carries on,
    // also when it can't be heard any more. Rests means that the amp envelope is over, see runSilentEnvelopes:
    // Trancetta comes half a second after a patch with a long filter release, and its filter is wide open from
    // the first moment (from zero, 3 kHz up was 12 to 30 dB too weak for 10 ms). On the 300-patch play-through
    // that touches 34 patches and Trancetta, Ensembull, Thx4TheMemory and Melt-Fi gain most. Keeping the
    // envelopes of the resting voices too is wrong: Wave's chord is then 8 dB further off.
    if (changed > 12)
        for (auto& v : voices)
            if (! v.active)
            {
                for (int t = 0; t < 4; ++t)
                    v.tracks.value[t] = v.tracks.target[t] = 0.0f;
                runSilentEnvelopes (v);
                if (v.ampRan > 0.9999f)
                    v.fenv.level = v.env3.level = 0.0f;
                // Its filter runs on behind the closed VCA and settles into the new patch. Without this the
                // next note started from what the last patch had left there: up to 17 dB too much click on
                // Lost In Octavia's 65 Hz filter (300-patch play-through).
                v.settle = v.warm ? (int) (0.15 * sr) : 0;
            }
    const int oldSub[2] = { layers[0].sub, layers[1].sub };
    const int oldMode = layerMode;
    decodeLayer (layers[0], data, 0);
    decodeLayer (layers[1], data, Rev2Params::layerBOffset);
    layerMode = data[offsets[(size_t) layermodeId]];   // 0 normal, 1 stack, 2 split
    splitPoint = data[offsets[(size_t) splitpointId]];
    // The sub oscillator's level does not settle at once. Measured on the 300-patch play-through
    // (22 December), which plays each chord a quarter of a second after loading the patch: where
    // the patch before had its sub up and the new one has it at 0, a square an octave under every
    // note of the chord is still there, 15 to 18 dB under the old sub's level 0.4 s after the
    // load and falling 12.5 dB a second (16 patches; none where the patch before had no sub).
    // So a quarter of the old level hangs on and dies away with a time constant of 0.7 s, and the
    // other three quarters are gone before the first note. It is kept voice by voice, because a voice
    // that was layer A's keeps layer A's old level. Cutoff shows nothing of the kind (no relation
    // between the early level error and the last patch's cutoff over 180 patches); noise and
    // oscillator mix could not be told either way.
    if (hasProgram)
        for (int slot = 0; slot < maxVoices; ++slot)
        {
            const int was = oldMode == 0 || slot < polyphony / 2 ? 0 : 1;
            const int now = layerMode == 0 || slot < polyphony / 2 ? 0 : 1;
            subHang[slot] += 0.25f * (subGain ((float) oldSub[was] / 127.0f) - subGain ((float) layers[now].sub / 127.0f));
        }
    hasProgram = true;
}

//==============================================================================
static float modKnob (int knob, float add) { return juce::jlimit (0.0f, 127.0f, (float) knob + add); }
// Sustain counts from 128, so at 127 it settles 0.8% under the peak: Envelope 3 on the pitch at five
// amounts ends 0.80 to 0.87% short of the same amount of DC, and the amp envelope's sustain at 32, 64
// and 96 gives the levels the VCA has at 0.249, 0.495 and 0.741.
static float sustainLevel (int knob) { return (float) knob / 128.0f; }

float Rev2Engine::EnvState::advance (const Env& e, float dt, bool repeat)
{
    if (wait > 0.0f)
    {
        const float held = juce::jmin (wait, dt);
        wait -= held;
        dt -= held;
        if (dt <= 0.0f)
            return level;
    }
    auto glide = [&] (float target, float tau) { level += (target - level) * (1.0f - std::exp (-dt / tau)); };
    switch (stage)
    {
        case delay:
            time += dt;
            if (e.delay == 0 || time >= delayTime ((float) e.delay))
            {
                stage = attack;
                time = 0.0f;
            }
            break;
        case attack:
        {
            const float knob = modKnob (e.attack, knobAdd[0]);
            if (knob <= 0.0f)
            {
                // With the knob at 0 the attack is a jump, rounded off by the voltage's own lag, and the decay
                // is under way after a set time: AnabeIle's filter snaps open and shut 1.75 ms apart on every
                // note. It lands on the full 1: on the ringing filter a decay starts 0.75% above where a
                // release from sustain 127 does.
                const float left = shortestAttack - time;
                time += dt;
                if (dt < left)
                {
                    glide (1.0f, envTime (0.0f));
                    break;
                }
                level = 1.0f;
                dt -= juce::jmax (0.0f, left);
                stage = decay;
                time = 0.0f;
                glide (sustainLevel (e.sustain), envTime (modKnob (e.decay, knobAdd[1])));
                break;
            }
            glide (1.0f, envTime (knob));
            if (level >= attackDone)
                stage = decay;
            break;
        }
        case decay:
        {
            // never quite arrives: the cutoff goes on gliding towards the knob
            const float target = sustainLevel (e.sustain);
            glide (target, envTime (modKnob (e.decay, knobAdd[1])));
            // how close counts as there: MysteriousSpaces pulses every 350 ms on the Rev2
            if (repeat && level <= target + 0.0009f)
            {
                stage = attack;
                time = 0.0f;
            }
            break;
        }
        case release:
            glide (0.0f, envTime (modKnob (e.release, knobAdd[2])) * releaseTauScale);
            if (level <= 1.0e-5f) { level = 0.0f; stage = off; }
            break;
        case off:
            break;
    }
    return level;
}

//==============================================================================
Rev2Engine::Voice* Rev2Engine::findVoice (int layer)
{
    // In stack and split modes each layer gets half the voices, as on the hardware (the Prophet
    // '08 guide: layer A on voices 1-4, B on 5-8, measured the same on Tim's 8-voice Rev2).
    // Each layer steps round its own voices, so release tails ring on and pan spread alternates
    // sides. The next voice in turn is taken if its key is up, even while its last note is
    // still dying away (measured, EXTRA TESTS rounds 2 and 3): its envelopes then carry on from
    // where the release had got to.
    // Tim's 8-voice Rev2 steps round only 4 voices in Normal mode too when it is played over MIDI:
    // with 1 to 8 keys down (EXTRA TESTS round 3) the self-oscillating filter's pitch repeats every
    // four voices to 0.01 Hz, unison stops at 4, and in the 300-patch play-through the notes after
    // the chord start from where the chord's own envelopes had got to (Melt-Fi, Soundtreck, 4ainA).
    // The user's guide describes just that for the global Multi Mode: voices 1-4 and layer A only on
    // the first MIDI channel. The plugin plays all 8, as the synth does with that setting off.
    const int first = layerMode == 0 ? 0 : layer * (polyphony / 2);
    const int count = layerMode == 0 ? normalVoices : polyphony / 2;
    auto& roundRobin = layerRobin[layer];

    Voice* oldest = nullptr;
    for (int i = 0; i < count; ++i)
    {
        auto& v = voices[first + (roundRobin + i) % count];
        if (! v.active || ! (v.held || v.sustained))
        {
            roundRobin = (roundRobin + i + 1) % count;
            return &v;
        }
        if (oldest == nullptr || v.age < oldest->age)
            oldest = &v;
    }
    return oldest;
}

void Rev2Engine::resetKeepingPitches()
{
    int last[maxVoices];  bool played[maxVoices];  float pitches[maxVoices][2], oscNotes[maxVoices][2];
    for (int i = 0; i < maxVoices; ++i)
    {
        last[i] = voices[i].note;
        played[i] = voices[i].played;
        std::copy_n (voices[i].oscPitch, 2, pitches[i]);
        std::copy_n (voices[i].oscNote, 2, oscNotes[i]);
    }
    reset();
    for (int i = 0; i < maxVoices; ++i)
    {
        voices[i].note = last[i];
        voices[i].played = played[i];
        std::copy_n (pitches[i], 2, voices[i].oscPitch);
        std::copy_n (oscNotes[i], 2, voices[i].oscNote);
    }
}

void Rev2Engine::setIdleNotes (const std::vector<int>& notes)
{
    for (int i = 0; i < juce::jmin (maxVoices, (int) notes.size()); ++i)
    {
        voices[i].note = notes[(size_t) i];
        std::fill_n (voices[i].oscNote, 2, (float) notes[(size_t) i]);
        voices[i].played = true;
    }
}

// On the Rev2 a voice's oscillators and filter never stop: only its VCA closes. With VCA Level
// up, or a source other than an envelope sent to it, the VCA does not close, and all eight voices
// drone on the last notes they played, from the moment the patch loads (measured, CALIBRATE's DC
// to VCA and VCA Level steps: the chord Tim had played before the run sounds under every step,
// each of its notes at the same level as the held one, before the key goes down and after it
// comes up). Here a voice joins the drone once it has played a note, so a new song stays silent
// until its first note, and All Sound Off ends it.
void Rev2Engine::startDrones()
{
    for (int i = 0; i < polyphony; ++i)
    {
        auto& v = voices[i];
        const int layer = layerMode == 0 || i < polyphony / 2 ? 0 : 1;
        if (v.active || ! v.played || ! layers[layer].drones)
            continue;
        v.active = true;  v.held = false;  v.sustained = false;
        v.layer = layer;
        v.pitch = v.glideFrom = (float) v.note;
        for (int o = 0; o < 2; ++o)
            v.oscPitch[o] = v.oscFrom[o] = oscNote (v, o);
        v.idleNote = v.note;
        v.fenv = v.aenv = v.env3 = {};
        v.gain = 0.0f;
        v.offset = v.offsetTarget = 0.0f;
        v.offsetCold = true;
        for (int o = 0; o < 2; ++o)
        {
            v.phase[o] = v.draw.nextFloat();
            v.inc[o] = 0.0f;
        }
    }
}

void Rev2Engine::seedRandom (juce::int64 seed, bool scatterLfos)
{
    random.setSeed (mixSeed (seed, -21));   // seeds close together would start with nearly the same numbers
    noiseRandom.setSeed (mixSeed (seed, -20));
    drawSeed = seed;
    drawClock = clock;
    for (int i = 0; i < maxVoices; ++i)
        voices[i].draw.setSeed (mixSeed (seed, -2 - i));
    if (scatterLfos)                                       // else they run on, as they do on the Rev2
        for (int i = 0; i < 4; ++i)
        {
            const float where = random.nextFloat();
            for (auto& v : voices)                         // all voices alike: how far they stand apart comes from the
            {                                              // keys that restarted them earlier, on the Rev2 as here
                v.lfoPhase[i] += where;
                v.lfoPhase[i] -= std::floor (v.lfoPhase[i]);
            }
        }
    if (scatterLfos)                                       // the oscillators too: a change to one patch's
        for (auto& v : voices)                             // pitch must not move the beating of all that follow
            for (int o = 0; o < 2; ++o)
            {
                v.phase[o] = random.nextFloat();
                v.drift[o] = v.driftMid[o] = v.driftTarget[o] = random.nextFloat() * 2.0f - 1.0f;
            }
    if (scatterLfos)
        for (int i = 0; i < maxVoices; ++i)                // and each voice's place in a Key Step sequence
            for (auto& step : voices[i].tracks.step)
                step = (int) (mixSeed (seed, -40 - i) & 15);
    if (scatterLfos)
        for (int layer = 0; layer < 2; ++layer)            // the sequencer's clock runs on by itself (see untilPattern)
            players[layer].sinceTick = random.nextFloat() * clockTick (layer);
}

void Rev2Engine::restartEffectLfos (float holdSeconds)
{
    for (auto& e : effects)
        e.restartLfo (holdSeconds);
}

void Rev2Engine::resetVoiceOrder()
{
    // Loading a program on the Rev2 starts the voice order again at the first voice (measured:
    // every CALIBRATE step, which reloads the patch, plays on the same voice).
    layerRobin[0] = layerRobin[1] = 0;
}

void Rev2Engine::runSilentOscillators (Voice& v)
{
    const double silent = (double) (sampleTime - v.idleFrom) * osr / sr;
    for (int o = 0; o < 2; ++o)
    {
        const double turns = (double) v.phase[o] + (double) v.inc[o] * silent;
        v.phase[o] = juce::jmin (0.9999f, (float) (turns - std::floor (turns)));
    }
    v.idleFrom = sampleTime;
}

// The filter envelope and Envelope 3 go on dying away after the VCA has closed, so a voice
// that is used again picks them up where they have got to, not at zero (300-patch
// play-through, 23 Dec: Rezo Concertina, Drank and Melt-Fi gain 6 points each, none lose).
// They stop when the amp envelope itself has run out, and hold what they have: with its release
// at 8 (Rezo Concertina) the filter of every new note starts as open as the last one left it, at
// 12 (Rev2 Horns) nearly so, and at 29 (Melt-Fi) it goes on falling for a second or more. All
// three fit an amp envelope that counts as over near a billionth of its height (30 bits).
void Rev2Engine::runSilentEnvelopes (Voice& v)
{
    const auto& l = layers[v.layer];
    const float whole = envTime (modKnob (l.aenv.release, v.aenv.knobAdd[2])) * releaseTauScale * 15.6f;      // from 0.006, where the voice falls silent here
    const float ran = juce::jmin ((1.0f - v.ampRan) * whole, (float) ((double) (sampleTime - v.envFrom) / sr));
    if (v.fenv.stage == EnvState::release)
        v.fenv.advance (l.fenv, ran, false);
    if (v.env3.stage == EnvState::release)
        v.env3.advance (l.env3, ran, false);
    v.ampRan += ran / whole;
    v.envFrom = sampleTime;
}

void Rev2Engine::startVoice (Voice& v, int layer, int note, float velocity, float detune, int index)
{
    const auto& l = layers[layer];
    const bool wasActive = v.active;
    v.active = true;  v.held = true;  v.sustained = false;  v.played = true;  v.ownTracks = false;
    std::copy (std::begin (v.tracks.value), std::end (v.tracks.value), std::begin (v.seq));      // see stepVoices
    if (! wasActive)
        v.idleNote = v.note;
    const bool sameNote = wasActive && v.layer == layer && v.note == note;
    v.layer = layer;  holdNote (v, note);  v.velocity = velocity;  v.detuneCents = detune;  v.index = index;
    v.age = ++clock;
    v.draw.setSeed (mixSeed (drawSeed, (juce::int64) (clock - drawClock)));
    newestAge[layer] = v.age;
    // The two A (Auto) glide modes slide only when the key is played while another is held: in the bank
    // run Bock Box! and Rez Bass jump straight to every detached note and slide through the chord.
    bool legato = l.unison && monoCount[layer] > 1;
    if (! l.unison)
        for (auto& other : voices)
            legato = legato || (&other != &v && other.active && other.held && other.layer == layer);
    const bool glides = l.glideOn && ((l.glideMode & 1) == 0 || legato);
    // A later step of a gated sequence gates the voice again but doesn't play the key again, so a slide
    // just goes on (Dirty Watergates gains 3 points).
    // In unison each voice slides from its own pitch. A slide that is cut short carries on from where it had
    // got to: Swarmatron, on the slowest glide, never reaches its short notes on the Rev2. And after a patch
    // that is not in unison each starts from the last note it played there itself: Clear The Room's two voices
    // set out from a sixth apart, and Funkz Bass, whose voice had the chord's own top note before, does not
    // slide into the chord at all (300-patch play-through; Over Lead, Boombox Bap and Brutality Bass agree).
    if (! (stepping && sameNote))
    {
        v.glideFrom = ! glides ? (float) note : l.unison ? v.pitch : lastPitch[layer] + (float) v.chordOffset;
        v.pitch = v.glideFrom;
        for (int o = 0; o < 2; ++o)
        {
            // Each oscillator slides from the pitch it was itself last at, also when that was the fixed C of
            // one that didn't follow the keys: Canadian and DigLeads, each loaded after such a patch, climb
            // three octaves into their chords.
            if (! glides)             v.oscPitch[o] = oscNote (v, o);
            else if (! l.unison)      v.oscPitch[o] = lastOscPitch[layer][o] + (l.oscKey[o] ? (float) v.chordOffset : 0.0f);
            v.oscFrom[o] = v.oscPitch[o];
        }
    }
    // Pan spread, from the guide: every other voice goes the other way, each by a different amount.
    {
        const int slot = (int) (&v - voices);
        // Measured (round 3), in dB between right and left at full Pan Spread: voice 1 right 8,
        // 2 left 8, 3 right 16, 4 left 16, and 5 to 8 taken to repeat them (the
        // recordings never reach those voices, see findVoice).
        const int inLayer = slot - (layerMode == 0 ? 0 : layer * (polyphony / 2));
        v.slotInLayer = inLayer;
        v.pan = (inLayer % 2 == 0 ? 1.0f : -1.0f) * ((inLayer / 2) % 2 == 0 ? 8.0f : 16.0f);
        // Measured (round 2): layer B's first voice sits to the left where layer A's sits right.
        if (layerMode != 0 && layer == 1)
            v.pan = -v.pan;
    }

    if (! v.driftStarted)
    {
        // Each voice has been wandering since the synth was switched on.
        for (int o = 0; o < 2; ++o)
        {
            v.driftTarget[o] = (v.draw.nextFloat() * 2.0f - 1.0f) * 2.2f;
            v.driftMid[o] = v.drift[o] = (v.draw.nextFloat() * 2.0f - 1.0f) * 1.6f;
            v.phase[o] = v.draw.nextFloat();
            v.inc[o] = 0.0f;
        }
        for (auto& hold : v.lfoHold)                       // and its random LFOs have long had a value
            hold = v.draw.nextFloat() * 2.0f - 1.0f;
        v.driftStarted = true;
    }
    if (! wasActive)
    {
        // On the Rev2 a voice's oscillators and filter run all the time: only its VCA closes.
        // So the filter keeps whatever it held when the voice fell silent, and the VCA opens
        // onto a live signal: that is the click at the start of every note, even from silence
        // (measured on Tim's layer A print: 30 dB over the note's own top end for 2 ms).
        v.gain = 0.0f;
        v.offset = v.offsetTarget = 0.0f;
        v.offsetCold = true;
        v.aenv.level = 0.0f;
        runSilentEnvelopes (v);
        for (auto* e : { &v.fenv, &v.env3 })
            if (e->stage != EnvState::release)
                e->level = 0.0f;
        // The oscillators run on at their last pitch while the voice is silent, so stacked voices with
        // Slop and Detune at 0 stand in the same phase to each other on every note. On the Rev2 such a
        // patch is equally strong from note to note (Industries Bass, Elektrobass and Freestyle Bee
        // hold their level to 0.1 to 0.3 dB over six notes; a fresh start for each note moved it by 2).
        runSilentOscillators (v);
        v.settle = 0;
    }
    const bool cold = ! v.warm;
    v.warm = true;
    v.fenv.noteOn();  v.aenv.noteOn();  v.env3.noteOn();
    // Key Sync follows the keys, not the steps of a gated sequence: those start the envelopes again but
    // not the LFOs. On the 300-patch play-through Blip N Time's filter goes on opening through the five
    // steps of its chord with a slow synced LFO, and Jupiter Poor's random one takes a new value every
    // four steps, counted from the key.
    if (! stepping)
        for (int i = 0; i < 4; ++i)
            if (l.lfo[i].keySync)
                v.lfoPhase[i] = 0.0f;
    updateVoice (v, false, true);
    v.g = v.gTarget;
    // A key press nudges the filter, which is enough to start it self-oscillating when nothing is
    // fed into it. No noise is added to the signal.
    // On the synth the filter runs all the time, so when it self-oscillates it is already going
    // at full level when the VCA opens (BoiteMusique's ping layer, 22 Dec: full level within
    // 1 to 2 ms of the amp envelope starting, at every pitch and velocity). So the nudge is
    // decided from this note's resonance, after updateVoice has worked it out, and a filter
    // that is still ringing from the last note is left alone: the Rev2 shows no jump there.
    {
        const float ringing = std::abs (v.s[0]) + std::abs (v.s[1]) + std::abs (v.s[2]) + std::abs (v.s[3]);
        if (! l.fourPole || v.k <= 4.0f)
            v.s[0] += 0.002f;
        else if (ringing < 0.05f)
        {
            // Start close to the steady ring: each stage a little smaller and an eighth of a
            // cycle later than the one before, as a four-pole ladder rings at its corner.
            const float amp = 0.83f;   // the ring's own level, at the first stage
            v.s[0] += amp;  v.s[1] += 0.5f * amp;  v.s[3] -= 0.25f * amp;
        }
    }
    if (cold)
    {
        // A voice that has not sounded since the patch loaded: let its oscillators and filter
        // run for a few milliseconds behind the closed VCA first.
        const float gain = v.gain, gainTarget = v.gainTarget;
        v.gain = v.gainTarget = 0.0f;
        float scratch[2][256] = {};
        for (int done = 0, total = (int) (0.008 * osr); done < total; done += 256)
            renderVoice (v, scratch[0], scratch[1], 256, 256);
        v.gain = gain;  v.gainTarget = gainTarget;
        v.g = v.gTarget;
    }
    // Note Reset. Oscillator 2's comes about a third of a millisecond after oscillator 1's: with the two at the
    // same pitch or an octave apart, the harmonics of ten notes out of ten in Reeds & Tines and in Goldsmith Split,
    // and of Clear The Room's short ones, put it at 0.32 to 0.4 ms whatever the pitch (300-patch play-through).
    // Between voices, and between layers, there is no such gap.
    if (l.oscReset[0])
        v.phase[0] = v.ramp[0] = 0.0f;
    if (l.oscReset[1])
    {
        const float late = 0.00035f * v.inc[1] * (float) osr;
        v.phase[1] = late > 0.0f ? juce::jmax (0.0f, 1.0f - std::fmod (late, 1.0f)) : 0.0f;
        v.ramp[1] = v.phase[1] * v.core[1];
    }
}

bool Rev2Engine::layerPlays (int layer, int note) const
{
    if (layerMode == 0) return layer == 0;
    if (layerMode == 1) return true;
    // Split: layer A below the stored key, layer B from that key up, as on the Rev2's own keys
    // (the stored value is a MIDI note; factory patches use 60 to 76).
    // Measured, and NOT followed here: in the 300-patch play-through (41 split patches) every
    // note the plugin sent over MIDI, 48 to 72, played layer A on the Rev2, on its 4 voices
    // (those patches fit the recording at 66% that way, 49% split at the key, and 48% with both
    // layers on every note). Why is not known and nothing above 72 was recorded, so the plugin
    // keeps the split and both sounds stay playable. Rev2Shot clears splitAtKey when it scores
    // against that recording, so the score judges the sound and not the key split.
    if (! splitAtKey) return layer == 0;
    return layer == 0 ? note < splitPoint : note >= splitPoint;
}

// Unison key priority. Key Mode: 0 Low, 1 High, 2 Last, 3 to 5 the same with the envelopes
// started again on every key that takes over.
// Measured (the 300-patch play-through: four keys down together, 48 55 60 64 in that order, and
// up in the same order): Low-priority patches sound 48 while the chord is held and ring out on
// 64, so as each sounding key comes up the Rev2 falls back to the next one still held; Last and
// High patches sound 64 throughout.
bool Rev2Engine::monoForget (int layer, int note)
{
    auto& n = monoCount[layer];
    for (int i = 0; i < n; ++i)
        if (monoKeys[layer][i].note == note)
        {
            for (int j = i; j < n - 1; ++j)
                monoKeys[layer][j] = monoKeys[layer][j + 1];
            --n;
            return true;
        }
    return false;
}

int Rev2Engine::monoWinner (int layer) const
{
    const int n = monoCount[layer], priority = layers[layer].keyMode % 3;
    if (n == 0)
        return -1;
    int best = monoKeys[layer][n - 1].note;                    // last
    if (priority != 2)
        for (int i = 0; i < n; ++i)
            best = priority == 0 ? juce::jmin (best, monoKeys[layer][i].note)
                                 : juce::jmax (best, monoKeys[layer][i].note);
    return best;
}

// The sounding unison voices move to another key without their envelopes starting again
// (ringing: also the ones whose gate has closed).
void Rev2Engine::monoMove (int layer, int note, bool ringing)
{
    for (auto& v : voices)
        if (v.active && (v.held || ringing) && v.layer == layer)
        {
            v.glideFrom = v.pitch;
            v.oscFrom[0] = v.oscPitch[0];  v.oscFrom[1] = v.oscPitch[1];
            holdNote (v, juce::jlimit (0, 127, note + v.chordOffset));
        }
    monoNote[layer] = note;
    setLastPitch (layer, note);
}

int Rev2Engine::soundingNote (int layer) const
{
    for (auto& v : voices)
        if (v.active && v.held && v.layer == layer)
            return v.note;
    return -1;
}

std::vector<int> Rev2Engine::heldNotes (int layer) const
{
    std::vector<int> notes;
    for (auto& v : voices)
        if (v.active && v.held && v.layer == layer)
            notes.push_back (v.note);
    std::sort (notes.begin(), notes.end());
    return notes;
}

void Rev2Engine::startMono (int layer, int note, float velocity)
{
    const auto& l = layers[layer];
    monoNote[layer] = note;
    // Measured (EXTRA TESTS, 8-voice Rev2): unison stops at 4 voices; 5 to 8 sound as 4.
    const int n = l.chordNotes > 0 ? l.chordNotes : juce::jmin (l.unisonVoices, polyphony / 2);
    const int first = layerMode == 0 ? 0 : layer * (polyphony / 2);
    // Silent voices follow the pitch too (Swarmatron comes after a patch with one voice, and all four of its
    // own set out from that one's last note).
    for (int i = n; i < (layerMode == 0 ? polyphony : polyphony / 2); ++i)
        if (! voices[first + i].active)
            voices[first + i].pitch = (float) note;
    // Voices the note does not use let go of any key they still have, and what is dying away on them rings
    // on: after a patch with four voices, Canadian's one voice (300-patch play-through) plays over the last
    // patch's tail, which goes on falling for the whole chord.
    for (int i = 0; i < (layerMode == 0 ? polyphony : polyphony / 2); ++i)
        if (auto& v = voices[first + i]; i >= n && v.layer == layer && v.active && (v.held || v.sustained))
        {
            v.held = v.sustained = false;
            v.fenv.noteOff();  v.aenv.noteOff();  v.env3.noteOff();
        }
    // Measured: the voices sit in pairs either side of the note, at 1, 2, 3 ... times the
    // Detune knob in cents (4 voices at 16: -32, -16, +16, +32). An odd one out stays on the note.
    for (int i = 0; i < n; ++i)
    {
        const int pair = i / 2 + 1;
        const float side = (n % 2 == 1 && i == n - 1) ? 0.0f : (i % 2 == 0 ? -1.0f : 1.0f);
        auto& v = voices[first + i];
        v.chordOffset = l.chordNotes > 0 ? l.chord[i] : 0;
        startVoice (v, layer, juce::jlimit (0, 127, note + v.chordOffset), velocity,
                    l.chordNotes > 0 ? 0.0f : side * (float) pair * (float) l.unisonDetune, i);
        // Unison on one voice stays in the middle whatever the Pan Spread (Arpbass and Robert Rock at 125 and
        // 127, 300-patch play-through); two and more take their usual places.
        if (n == 1)
            v.pan = 0.0f;
        // The Rev2 works its eight voices out one after another, about 2,300 times a second, so the envelopes of
        // stacked voices start a hair apart, 54 microseconds from each to the next. It shows where an envelope
        // sweeps the pitch: the voices reach the end of the sweep in different phases, the same ones on every
        // take of a note (Kick 1 Time and Kick 2 U, 300-patch play-through, which gain 8 and 6 points: started
        // exactly together the voices add up to an edge 10 dB too bright over 2 kHz).
        v.fenv.wait = v.aenv.wait = v.env3.wait = (float) i / (8.0f * 2300.0f);
    }
    setLastPitch (layer, note);
}

void Rev2Engine::voiceOn (int layer, int note, float velocity, bool sameVoice)
{
    note = juce::jlimit (0, 127, note);
    if (noteLog) noteLog (sampleTime, layer, note, true);
    const auto& l = layers[layer];
    if (l.unison)
    {
        // Mono: every unison voice plays the key that has priority.
        monoForget (layer, note);
        if (monoCount[layer] == 16)
            monoForget (layer, monoKeys[layer][0].note);
        monoKeys[layer][monoCount[layer]++] = { note, velocity };
        bool legato = false;                                  // a key of this layer is still sounding
        if (monoNote[layer] >= 0)
            for (auto& v : voices)
                legato = legato || (v.active && v.held && v.layer == layer);
        if (monoWinner (layer) != note)
            return;                                           // remembered, but another key has priority
        if (legato && l.keyMode < 3)
        {
            monoMove (layer, note);                           // no retrigger: the envelopes carry on
            return;
        }
        if (l.keyMode >= 3)
        {
            // A key that retriggers while another is still held costs 8.5 ms before its note starts.
            // Measured on the 300-patch play-through: with four keys landing together every Last
            // Retrigger patch starts 25 to 28 ms late (12 of 12; three retriggers), while their single
            // notes, and every other key mode, start on time. Whatever was ringing rings on until then:
            // Percutron X and New Wave Finger play such chords from the gated sequencer, and each step's
            // sound carries on right up to the next. So the first key waits a sample too, in case
            // others land with it.
            const bool alone = ! legato && monoWait[layer] <= 0.0;
            monoWait[layer] += alone ? 1.0 : 0.0085 * sr;
            monoWaitNote[layer] = { note, velocity };
            monoWaitStep[layer] = stepping;
            monoNote[layer] = note;
            setLastPitch (layer, note);
            return;
        }
        startMono (layer, note, velocity);
    }
    else
    {
        monoCount[layer] = 0;  monoNote[layer] = -1;  monoWait[layer] = 0.0;
        // The gated sequencer gates the voice its key already has: each step carries on from
        // where that voice's envelopes had got to. Measured on the 300-patch play-through
        // (Stalactites, amp attack 93 on sixteenth steps): the level climbs step after step with
        // no odd and even pattern, where a fresh voice each step gave two groups of voices
        // taking turns, each climbing at half the rate.
        Voice* own = nullptr;
        if (sameVoice)
            for (auto& c : voices)
                if (c.active && ! c.held && c.layer == layer && c.note == note && c.chordOffset == 0
                    && (own == nullptr || c.age > own->age))
                    own = &c;
        if (auto* v = own != nullptr ? own : findVoice (layer))
        {
            v->chordOffset = 0;
            startVoice (*v, layer, note, velocity, 0.0f, (int) (clock & 0xffff));
        }
    }
    setLastPitch (layer, note);
}

void Rev2Engine::voiceOff (int layer, int note)
{
    note = juce::jlimit (0, 127, note);
    if (noteLog) noteLog (sampleTime, layer, note, false);
    bool wholeLayer = false;
    const bool remembered = monoForget (layer, note);
    if (remembered && ! layers[layer].unison)
    {
        // The patch changed to one without unison while the key was down.
        if (monoCount[layer] == 0)
        {
            monoNote[layer] = -1;
            monoWait[layer] = 0.0;
        }
    }
    else if (remembered)
    {
        if (note != monoNote[layer])
            return;                                           // a key that was not sounding
        if (monoWait[layer] > 0.0)
        {
            // The key came up before its note had started: the wait goes on for the key that
            // now has priority, or ends with nothing to play.
            if (monoCount[layer] > 0)
            {
                const int next = monoWinner (layer);
                for (int i = 0; i < monoCount[layer]; ++i)
                    if (monoKeys[layer][i].note == next)
                        monoWaitNote[layer] = monoKeys[layer][i];
                monoNote[layer] = next;
                return;
            }
            monoWait[layer] = 0.0;
        }
        else if (monoCount[layer] > 0)
        {
            monoMove (layer, monoWinner (layer));             // back to a key that is still down
            return;
        }
        monoNote[layer] = -1;
        wholeLayer = true;
    }
    for (auto& v : voices)
        if (v.active && v.held && v.layer == layer && (wholeLayer || v.note - v.chordOffset == note))
        {
            v.held = false;
            if (sustainPedal)
                v.sustained = true;
            else
            {
                v.fenv.noteOff();  v.aenv.noteOff();  v.env3.noteOff();
            }
        }
}

//==============================================================================
// Arpeggiator and sequencers
Rev2Engine::Player::Mode Rev2Engine::modeFor (int layer) const
{
    const auto& l = layers[layer];
    // From the user's guide: the arpeggiator and the sequencer exclude each other. The poly
    // sequencer runs while Play is on. The gated sequencer has no Play button: with the type set
    // to Gated it runs whenever a note is held, even with no destination on any track: Amato's Elektro's
    // layer B is such a program, and on the Rev2 it plays again on every eighth.
    if (seqPlaying && l.seqType == 1)
        return Player::polySeq;
    if (l.arpOn)
        return Player::arp;
    if (l.seqType == 0)
        return Player::gatedSeq;
    return Player::direct;
}

double Rev2Engine::layerBpm (int layer) const
{
    return hostBpm > 1.0 ? hostBpm : (double) juce::jlimit (30, 250, layers[layer].bpm);
}

double Rev2Engine::clockTick (int layer) const { return 60.0 / layerBpm (layer) / 48.0 * sr; }

// Where a pattern that a key has just started begins: samples to its first step.
// The Rev2's clock runs all the time, 48 ticks to the beat, and patterns step on its ticks. Measured on
// the 300-patch play-through: in 15 patches with a gated sequence the steps of the chord and of all six
// short notes lie on one such grid to within a millisecond or so, whatever moment the keys came. A key
// waits for the next tick (Robert Rock, CR Box, Hard Tech, LoTech Jam: silent until then), unless a tick
// has only just gone by; then it sounds at once, and its steps still count from that tick.
double Rev2Engine::untilPattern (int layer) const
{
    const double since = players[layer].sinceTick;
    return since <= 0.003 * sr ? -since : clockTick (layer) - since;
}

void Rev2Engine::setTempo (double bpm, std::optional<double> songBeats)
{
    if (bpm > 1.0 && hostBpm > 1.0 && bpm != hostBpm)
    {
        // A song that changes speed in the middle of a step: the rest of it goes at the new speed.
        const double stretch = hostBpm / bpm;
        for (auto& p : players)
        {
            p.tracks.untilStep *= stretch;
            p.untilGateOff *= stretch;
        }
        for (auto& v : voices)
            v.tracks.untilStep *= stretch;
    }
    hostBpm = bpm;
    if (bpm <= 1.0 || ! songBeats)
        return;
    // While the host plays, its song position is the clock. The players move on once every control tick,
    // so the count is as of the last one (or of the one before, when one is due right now).
    const double length = clockTick (0), lag = tickPos == 0 ? tick : tickPos;
    const double ticks = *songBeats * 48.0;
    const double since = std::fmod ((ticks - std::floor (ticks)) * length - lag + length, length);
    for (auto& p : players)
        p.sinceTick = since;
}

// Length of one step. Divide: 0 half, 1 quarter, 2 eighth, 3 eighth half swing, 4 eighth full swing,
// 5 eighth triplet, 6 sixteenth, 7 sixteenth half swing, 8 sixteenth full swing, 9 sixteenth triplet,
// 10 thirty-second, 11 thirty-second triplet, 12 sixty-fourth triplet.
double Rev2Engine::stepLength (int layer) const
{
    static const double beats[] = { 2.0, 1.0, 0.5, 0.5, 0.5, 1.0 / 3.0, 0.25, 0.25, 0.25, 1.0 / 6.0, 0.125, 1.0 / 12.0, 1.0 / 24.0 };   // the last measured on 8-Bit's sequence, 24 steps to the beat (the guide's BPM x 16 is wrong)
    return 60.0 / layerBpm (layer) * beats[juce::jlimit (0, 12, layers[layer].clockDiv)] * sr;
}

double Rev2Engine::stepSamples (int layer, int stepIndex) const
{
    static const double swing[] = { 0, 0, 0, 0.167, 0.333, 0, 0, 0.167, 0.333, 0, 0, 0, 0 };
    const double sw = swing[juce::jlimit (0, 12, layers[layer].clockDiv)];   // the first step of each pair is longer, the second shorter
    return stepLength (layer) * (stepIndex % 2 == 0 ? 1.0 + sw : 1.0 - sw);
}

void Rev2Engine::releaseSounding (int layer, bool all)
{
    auto& p = players[layer];
    // A step's keys all go together. In unison the key that sounds goes last, or its voices would
    // move on to the next key still down and ring out there: Hard Tech's chord on the Rev2 (Low
    // Note, C G C E held) fades on the low C at every step.
    for (const bool soundingKey : { false, true })
        for (int i = 0; i < p.numSounding; ++i)
            if ((layers[layer].unison && p.sounding[i] == monoNote[layer]) == soundingKey)
                voiceOff (layer, p.sounding[i]);
    p.numSounding = 0;
    for (int t = 0; t < 6; ++t)                 // poly sequencer notes; a tied note carries on
        if (p.polySounding[t] >= 0 && (all || ! p.polyHold[t]))
        {
            voiceOff (layer, p.polySounding[t]);
            p.polySounding[t] = -1;
        }
    p.gateOpen = false;
}

void Rev2Engine::stopPlayer (int layer)
{
    auto& p = players[layer];
    releaseSounding (layer, true);
    p.running = false;
}

// The arpeggiator or a sequencer was switched on or off: whatever is held under the old way of playing ends.
void Rev2Engine::changeMode (int layer, Player::Mode mode)
{
    auto& p = players[layer];
    stopPlayer (layer);
    if (p.mode == Player::direct || p.mode == Player::gatedSeq)
        for (int i = 0; i < p.numKeys; ++i)
            voiceOff (layer, p.keyNote[i]);
    p.mode = mode;
    p.numKeys = 0;
    for (int t = 0; t < 4; ++t)
        p.tracks.value[t] = p.tracks.target[t] = 0.0f;
    for (auto& v : voices)
        if (v.layer == layer)
            v.ownTracks = false;
}

// Moves a layer's four gated tracks on one step.
void Rev2Engine::stepTracks (int layer, Tracks& tracks) const
{
    const auto& l = layers[layer];
    for (int t = 0; t < 4; ++t)
    {
        tracks.value[t] = tracks.target[t];     // a slide that is not over yet jumps to its end (see slideTracks)
        int value = l.gated[t][tracks.step[t] & 15];
        if (value == 126)                       // reset: this track starts again from its first step
        {
            tracks.step[t] = 0;
            value = l.gated[t][0];
        }
        if (t == 0)
            tracks.rest = value == 127;         // only track 1 can rest
        if (value <= 125)
            tracks.target[t] = (float) value;
        tracks.step[t] = (tracks.step[t] + 1) & 15;
    }
    slideTracks (layer, tracks, 0);
}

// Key Step: every key moves each of the layer's voices on one step, the silent ones too, and a voice keeps the
// values it had when its own note started. But every voice has its own place in the tracks, and a new patch does
// not put it back to the first step. Read off the 300-patch play-through: Bonzai Arp resets its oscillators on
// every note, so the waveform itself shows which octaves its two unison voices are at. One set of places, a step on
// for each key (four for its chord, though only the first of those keys sounds), gives all seven notes: the
// voices stand at different steps every time, also in the empty steps behind the end of its pattern, where they
// can only have come from an earlier patch. Big N Bouncy's four voices play about four different steps too. With one
// place for all voices GatedCommunity and StruckHarpeggio fit no better than by luck.
void Rev2Engine::stepVoices (int layer)
{
    for (int slot = 0; slot < polyphony; ++slot)
        if (layerMode == 0 || (slot < polyphony / 2 ? 0 : 1) == layer)
            stepTracks (layer, voices[slot].tracks);
}

void Rev2Engine::slideTracks (int layer, Tracks& tracks, int samples) const
{
    // Tracks 2 and 4 can be sent to Slew instead of a sound parameter: they then set how slowly the
    // track before them slides from step to step. Measured on Dirty Watergates (300-patch play-through),
    // whose layers slide an octave at three settings: a straight line in pitch, 34 ms at 62, 64 ms at 93
    // and 103 ms at 107, so its speed goes with the distance of the knob from the top. A slide of 5
    // semitones is shorter to match. A new step slides from where the last one was going, even if it had
    // not got there.
    const auto& l = layers[layer];
    for (int t = 0; t < 4; ++t)
    {
        const bool slides = t % 2 == 0 && l.gatedDest[t + 1] == 53;
        const float most = slides ? 10.7f * (128.0f - tracks.target[t + 1]) * (float) (samples / sr) : 128.0f;
        tracks.value[t] += juce::jlimit (-most, most, tracks.target[t] - tracks.value[t]);
    }
}

// The Rev2 runs a sequence in every voice. A new key starts its own from the first step, and a voice
// still ringing goes on with the one it had: on Dirty Watergates (300-patch play-through) all six short
// notes drop an octave 328 ms, one step, after their own key, whatever keys came in between.
void Rev2Engine::leaveTracksToRinging (int layer)
{
    for (auto& v : voices)
        if (v.active && ! v.held && v.layer == layer && ! v.ownTracks)
        {
            v.tracks = players[layer].tracks;
            v.ownTracks = true;
        }
}

void Rev2Engine::fireStep (int layer)
{
    const auto& l = layers[layer];
    auto& p = players[layer];
    releaseSounding (layer, false);

    p.gateOpen = true;

    auto play = [&] (int note, float velocity, bool sameVoice = false)
    {
        if (p.numSounding >= 16)
            return;
        stepping = sameVoice;
        voiceOn (layer, note, velocity, sameVoice);
        stepping = false;
        p.sounding[p.numSounding++] = juce::jlimit (0, 127, note);
    };

    if (p.mode == Player::arp)
    {
        if (p.numKeys == 0)
            return;
        // The notes of one pass, in playing order.
        int order[16];
        for (int i = 0; i < p.numKeys; ++i)
            order[i] = i;
        if (l.arpMode != 4)                     // everything but Assign plays by pitch
            std::sort (order, order + p.numKeys, [&p] (int a, int b) { return p.keyNote[a] < p.keyNote[b]; });

        const int octaves = juce::jlimit (0, 2, l.arpRange) + 1;
        const int up = p.numKeys * octaves;
        const int length = l.arpMode == 2 ? juce::jmax (1, up * 2 - 2) : up;   // up+down doesn't repeat the ends
        int pos = l.arpMode == 3 ? random.nextInt (up) : p.arpPos % length;
        if (l.arpMode == 1)       pos = up - 1 - pos;
        else if (pos >= up)       pos = 2 * up - 2 - pos;
        const int key = order[pos % p.numKeys];
        play (p.keyNote[key] + 12 * (pos / p.numKeys), p.keyVel[key]);

        if (++p.arpRepeat > juce::jlimit (0, 3, l.arpRepeats))
        {
            p.arpRepeat = 0;
            p.arpPos = (p.arpPos + 1) % length;
        }
    }
    else if (p.mode == Player::gatedSeq)
    {
        stepTracks (layer, p.tracks);
        if (! p.tracks.rest)
            for (int i = 0; i < p.numKeys; ++i)
            {
                // A key's first step takes the next voice in turn, like any note; the steps after it stay on
                // that voice. Measured on the 300-patch play-through: Stalactites' short notes come out of
                // voices 1, 2, 3, 4, 1, 2 (by their sides), also where the chord before had held the same key.
                play (p.keyNote[i], p.keyVel[i], ! p.keyNew[i]);
                p.keyNew[i] = false;
            }
    }
    else if (p.mode == Player::polySeq)
    {
        // Velocity byte: 0 = nothing here (on track 1, the end of the sequence), 128 = rest,
        // above 128 = a note with velocity (value - 128). Note byte: bit 7 = tie to the previous step.
        if (p.polyStep >= 64 || l.polyVel[0][p.polyStep] == 0)
            p.polyStep = 0;
        const int s = p.polyStep;
        const int next = (s + 1 >= 64 || l.polyVel[0][s + 1] == 0) ? 0 : s + 1;
        for (int t = 0; t < 6; ++t)
        {
            const int note = l.polyNote[t][s], vel = l.polyVel[t][s];
            const bool tieNext = next != 0 && (l.polyNote[t][next] & 0x80) != 0;
            if ((note & 0x80) != 0)
            {
                // A tie: the note from the step before keeps sounding through this one.
                if (p.polySounding[t] >= 0)
                    p.polyHold[t] = tieNext;
                continue;
            }
            if (p.polySounding[t] >= 0)
            {
                voiceOff (layer, p.polySounding[t]);
                p.polySounding[t] = -1;
            }
            if (vel > 128)
            {
                const int n = juce::jlimit (0, 127, (note & 0x7f) + p.transpose);
                voiceOn (layer, n, (float) (vel - 128) / 127.0f);
                p.polySounding[t] = n;
                p.polyHold[t] = tieNext;
            }
        }
        p.polyStep = next;
    }
}

void Rev2Engine::advancePlayers (int samples)
{
    for (int layer = 0; layer < 2; ++layer)
        if (monoWait[layer] > 0.0)
        {
            monoWait[layer] -= samples;
            if (monoWait[layer] <= 0.0)
            {
                monoWait[layer] = 0.0;
                // A slide sets out from each voice's own pitch as it was before the keys landed: DigLeads,
                // and DoubleWideBass, on glide 115 on its chord's top note within a tenth of a second.
                stepping = monoWaitStep[layer];
                startMono (layer, monoWaitNote[layer].note, monoWaitNote[layer].velocity);
                stepping = false;
            }
        }

    for (int layer = 0; layer < 2; ++layer)
    {
        auto& p = players[layer];
        const auto& l = layers[layer];
        p.sinceTick = std::fmod (p.sinceTick + samples, clockTick (layer));
        const auto mode = modeFor (layer);
        if (mode != p.mode)
        {
            changeMode (layer, mode);
            continue;
        }

        // In the two "no gate" modes the gated sequencer runs free and the keys play normally.
        const bool freeRun = mode == Player::gatedSeq && (l.seqMode == 2 || l.seqMode == 3);
        const bool keyStep = mode == Player::gatedSeq && l.seqMode == 4;
        if (mode == Player::direct || keyStep)
            continue;
        if (! p.running)
        {
            if (! freeRun)
                continue;
            p.running = true;
            p.tracks.untilStep = 0.0;
            p.tracks.stepCount = 0;
        }

        if (mode == Player::gatedSeq)
        {
            slideTracks (layer, p.tracks, samples);
            for (auto& v : voices)
                if (v.active && v.ownTracks && v.layer == layer)
                {
                    slideTracks (layer, v.tracks, samples);
                    v.tracks.untilStep -= samples;
                    if (v.tracks.untilStep <= 0.0)
                    {
                        v.tracks.untilStep += stepSamples (layer, v.tracks.stepCount++);
                        stepTracks (layer, v.tracks);
                    }
                }
        }
        if (p.gateOpen && ! freeRun)
        {
            p.untilGateOff -= samples;
            if (p.untilGateOff <= 0.0)
                releaseSounding (layer, false);
        }
        p.tracks.untilStep -= samples;
        if (p.tracks.untilStep <= 0.0)
        {
            const double length = stepSamples (layer, p.tracks.stepCount++);
            // With the keys up the gated sequencer's tracks keep stepping; only the gating
            // stops. Measured on the 300-patch play-through (Stalactites, Blip N Time): the
            // release tail goes on changing in step time until the next key starts it again.
            if (freeRun || (mode == Player::gatedSeq && p.numKeys == 0))
                stepTracks (layer, p.tracks);
            else
                fireStep (layer);
            if (mode == Player::gatedSeq)                // where a voice's own sequence stands when a Key Step patch comes
                for (auto& v : voices)
                    if (v.active && ! v.ownTracks && v.layer == layer)
                        std::copy (std::begin (p.tracks.step), std::end (p.tracks.step), std::begin (v.tracks.step));
            p.tracks.untilStep += length;
            p.untilGateOff = length * 0.5;
        }
    }
}

void Rev2Engine::keyDown (int note, float velocity)
{
    if (! hasProgram)
        return;

    for (int layer = 0; layer < 2; ++layer)
    {
        if (! layerPlays (layer, note))
            continue;
        auto& p = players[layer];
        const auto& l = layers[layer];
        // A patch that arrives together with a key: the keys already down are let go first.
        if (const auto mode = modeFor (layer); mode != p.mode)
        {
            if (p.numKeys > 0 || p.gateOpen)
                changeMode (layer, mode);
            p.mode = mode;
        }

        // Remember the key (newest last); a key already in the list moves to the end.
        for (int i = 0; i < p.numKeys; ++i)
            if (p.keyNote[i] == note)
            {
                for (int j = i; j < p.numKeys - 1; ++j) { p.keyNote[j] = p.keyNote[j + 1]; p.keyVel[j] = p.keyVel[j + 1]; p.keyNew[j] = p.keyNew[j + 1]; }
                --p.numKeys;
                break;
            }
        if (p.numKeys == 16)
        {
            for (int j = 0; j < 15; ++j) { p.keyNote[j] = p.keyNote[j + 1]; p.keyVel[j] = p.keyVel[j + 1]; p.keyNew[j] = p.keyNew[j + 1]; }
            --p.numKeys;
        }
        p.keyNote[p.numKeys] = note;
        p.keyNew[p.numKeys] = true;
        p.keyVel[p.numKeys] = velocity;
        const bool first = p.numKeys++ == 0;

        const bool gated = p.mode == Player::gatedSeq;
        if (p.mode == Player::direct || (gated && l.seqMode >= 2))
        {
            if (gated && l.seqMode == 4)
                stepVoices (layer);
            else if (gated && l.seqMode == 2 && first)   // no gate: the first key starts the sequence again
            {
                leaveTracksToRinging (layer);
                for (auto& step : p.tracks.step) step = 0;
                p.tracks.untilStep = untilPattern (layer);
                p.tracks.stepCount = 0;
            }
            voiceOn (layer, note, velocity);
            continue;
        }

        p.transpose = note - 60;                         // the poly sequence follows the newest key, from middle C
        if (first)
        {
            // The first key starts the pattern; later keys join it in time.
            if (gated)
                leaveTracksToRinging (layer);
            const bool keepPlace = gated && l.seqMode == 1;   // no reset
            if (! keepPlace)
            {
                p.arpPos = 0;  p.arpRepeat = 0;  p.polyStep = 0;
                for (auto& step : p.tracks.step) step = 0;
            }
            p.running = true;
            p.tracks.untilStep = untilPattern (layer);
            p.tracks.stepCount = 0;
        }
    }
}

void Rev2Engine::keyUp (int note)
{
    for (int layer = 0; layer < 2; ++layer)
    {
        auto& p = players[layer];
        bool found = false;
        for (int i = 0; i < p.numKeys; ++i)
            if (p.keyNote[i] == note)
            {
                for (int j = i; j < p.numKeys - 1; ++j) { p.keyNote[j] = p.keyNote[j + 1]; p.keyVel[j] = p.keyVel[j + 1]; p.keyNew[j] = p.keyNew[j + 1]; }
                --p.numKeys;
                found = true;
                break;
            }
        if (! found)
        {
            // Only the newest 16 keys are kept: an older one is up all the same.
            monoForget (layer, note);
            if (p.numKeys == 0)
                nothingHeld (layer);
            continue;
        }

        const bool gated = p.mode == Player::gatedSeq;
        if (p.mode == Player::direct || (gated && layers[layer].seqMode >= 2))
            voiceOff (layer, note);
        else if (p.numKeys == 0 && gated)
            releaseSounding (layer, true);               // the tracks step on: see advancePlayers
        else if (p.numKeys == 0)
            stopPlayer (layer);
        else if (gated && p.gateOpen)
            voiceOff (layer, note);                      // this key's step note ends with the key
        else if (gated && layers[layer].unison)
        {
            // Between two gates the unison voices are ringing out, and still follow the keys that
            // are down. Measured on the 300-patch play-through (Chariots, Low Note): a chord let go
            // there, its keys leaving from the bottom up, rings out on its top note.
            int winner = p.keyNote[p.numKeys - 1];
            for (int i = 0; i < p.numKeys; ++i)
                if (layers[layer].keyMode % 3 == 0)      winner = juce::jmin (winner, p.keyNote[i]);
                else if (layers[layer].keyMode % 3 == 1) winner = juce::jmax (winner, p.keyNote[i]);
            if (winner != (int) lastPitch[layer])
                monoMove (layer, winner, true);
        }

        if (p.numKeys == 0)
            nothingHeld (layer);
    }
}

// With every key of the layer up nothing may stay held. A voice could: a patch that lets the keys play
// straight (Key Step), changed under a held key for one whose sequencer does the gating. So could a key in
// unison's list, which then kept other keys from sounding, or a unison note still waiting to start.
void Rev2Engine::nothingHeld (int layer)
{
    for (auto& v : voices)
        if (v.active && v.held && v.layer == layer)
        {
            v.held = false;
            v.sustained = sustainPedal;
            if (! sustainPedal)
            {
                v.fenv.noteOff();  v.aenv.noteOff();  v.env3.noteOff();
            }
        }
    monoCount[layer] = 0;
    monoNote[layer] = -1;
    monoWait[layer] = 0.0;
}

void Rev2Engine::handleMidi (const juce::MidiMessage& m)
{
    if (m.isNoteOn())                 keyDown (m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff())           keyUp (m.getNoteNumber());
    else if (m.isPitchWheel())        bend = (float) (m.getPitchWheelValue() - 8192) / 8192.0f;
    else if (m.isChannelPressure())   pressure = (float) m.getChannelPressureValue() / 127.0f;
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        for (auto& v : voices)
        {
            if (v.active) { v.held = false; v.sustained = false; v.fenv.noteOff(); v.aenv.noteOff(); v.env3.noteOff(); }
            if (m.isAllSoundOff()) v.played = false;             // no drone either (see startDrones)
        }
        for (auto& p : players)
        {
            p.numKeys = 0;
            p.numSounding = 0;
            for (auto& n : p.polySounding) n = -1;
            p.gateOpen = false;
            p.running = false;
        }
        // The keys unison remembers are up too. Left in the list, a low one kept every higher note of a
        // Low Note patch from sounding.
        monoWait[0] = monoWait[1] = 0.0;
        monoCount[0] = monoCount[1] = 0;
        monoNote[0] = monoNote[1] = -1;
    }
    else if (m.isController())
    {
        if (m.getControllerNumber() == 2)       breath = (float) m.getControllerValue() / 127.0f;
        else if (m.getControllerNumber() == 4)  foot = (float) m.getControllerValue() / 127.0f;
        else if (m.getControllerNumber() == 11) expression = (float) m.getControllerValue() / 127.0f;
        if (m.getControllerNumber() == 1)
            modWheel = (float) m.getControllerValue() / 127.0f;
        else if (m.getControllerNumber() == 64)
        {
            sustainPedal = m.getControllerValue() >= 64;
            if (! sustainPedal)
                for (auto& v : voices)
                    if (v.sustained) { v.sustained = false; v.fenv.noteOff(); v.aenv.noteOff(); v.env3.noteOff(); }
        }
    }
}

// The LFOs run all the time, whether a voice is sounding or not, so with Key Sync off every voice
// of a layer is at the same point of the cycle, and only Key Sync moves one against the others.
// Measured (23 Dec) on the vibrato of each note of a chord in the 300-patch play-through: on
// Duck Sauce, C.S.A.T., Soundtreck, Melancholic Wobble, Melt-Fi and Taking the Hi-Pass the
// voices sit within 0.02 of a cycle of each other, and on Choir in two pairs; and on the drone
// in CALIBRATE's LFO rate test, eight voices within a tenth of a cycle at every rate, tempo sync
// included. (Until v0.6.34 each note drew its own place in the cycle, which made a chord's
// vibrato a blur. The play-through's score cannot tell the two apart: where in the cycle the
// Rev2 was at each chord is not known.)
void Rev2Engine::runLfos (Voice& v, float dt)
{
    const auto& l = layers[v.layer];
    // Synced, the rate knob keeps its 0 to 150 and each division takes nine steps of it. Measured on the
    // 300-patch play-through by trying each division in turn: 16 is the second one, 40 and 41 the
    // fifth, 61 the seventh, 65 the eighth and 72 the ninth. (Until v0.6.35 the knob was read as the
    // division itself, so nearly every synced LFO in the factory programs crept along at the slowest.)
    // The divisions are in the sequencer's own steps, so Clock Divide moves them too: with it on eighths
    // Simple Bell's tremolo at "2 steps" comes round every 0.65 s at 92 BPM, twice as slow as in
    // sixteenths, and over three takes each Dark Angels, Simple Bell, New Wave Finger, Gentle Phase, Prrg
    // Nexus (eighths), RillyTrilly and Hallow Bass Arp (quarters) all score 2 to 8 points better this way.
    static const float steps[] = { 32, 16, 8, 6, 4, 3, 2, 1.5f, 1, 0.6667f, 0.5f, 0.3333f, 0.25f, 0.1667f, 0.125f, 0.0625f };
    for (int i = 0; i < 4; ++i)
    {
        const auto& lfo = l.lfo[i];
        // Modulation turns the knob, a step for every step of its amount, synced or not. Until v0.6.38 it
        // moved the speed itself by up to four octaves, but the knob covers two octaves in its first ten
        // steps and half of one between 60 and 70: on the play-through this way Stretch scores 12 points
        // more, XfadePluck 8 and Engine Room 4, and the pulses of Engine Room and Stretch fall in time.
        const float rate = (float) lfo.rate + v.lfoRateAdd[i];
        const float hz = lfo.sync ? (float) (sr / stepLength (v.layer)) / steps[juce::jlimit (0, 15, (int) (rate / 9.0f))]
                            // DSI's manuals for this engine family: 0 is one cycle in 30 s, rising to
                            // 8 Hz at 89; from 90 it steps in semitones, 8.18 Hz up to 261.6 Hz at 150.
                            // Measured on Tim's Rev2 (see lfoHz).
                            : lfoHz (rate);
        v.lfoPhase[i] += hz * dt;
        if (v.lfoPhase[i] >= 1.0f)
        {
            v.lfoPhase[i] -= std::floor (v.lfoPhase[i]);
            v.lfoHold[i] = v.draw.nextFloat() * 2.0f - 1.0f;
        }
        const float p = v.lfoPhase[i];
        switch (lfo.shape)
        {
            // Measured: the triangle swings half as far each way, so every shape covers the same range.
            case 0:  v.lfoValue[i] = 0.5f - 2.0f * std::abs (p - 0.5f); break;   // triangle
            // The guide: triangle and random swing both ways; sawtooth, reverse sawtooth and
            // square only go positive (so a square gives a trill above the note).
            case 1:  v.lfoValue[i] = p; break;                                   // sawtooth
            case 2:  v.lfoValue[i] = 1.0f - p; break;                            // reverse saw
            // Measured (CALIBRATE, each shape on pitch with Key Sync on): the square starts on its
            // low half, so a trill begins on the played note and steps up half a cycle later.
            case 3:  v.lfoValue[i] = p < 0.5f ? 0.0f : 1.0f; break;              // square
            default: v.lfoValue[i] = v.lfoHold[i]; break;                        // random
        }
    }
}

//==============================================================================
// Runs every `tick` samples per voice: envelopes, LFOs, the mod matrix, then the
// values the audio loop needs.
// silent: only its oscillators and filter run on, behind the closed VCA (see setProgram).
// starting: called between two ticks for a note's first values, so no time has passed for the LFOs.
void Rev2Engine::updateVoice (Voice& v, bool silent, bool starting)
{
    const auto& l = layers[v.layer];
    const float dt = (float) tick / (float) sr;

    // Before anything can return: the LFOs of all voices keep the same time, whatever the voices play.
    // (Until v0.6.47 every note started and ended moved its voice's LFOs a tick or more against the
    // others'. Many programs leave an unused LFO at about 100 Hz, where 11 notes made a third of a cycle:
    // Double Impact's four voices, in step on the Rev2, then swept their filters in two pairs.)
    runLfos (v, starting ? 0.0f : dt);

    const float fenv = silent ? v.fenv.level : v.fenv.advance (l.fenv, dt, false);
    const float aenv = silent ? 0.0f : v.aenv.advance (l.aenv, dt, false);
    const float env3 = silent ? v.env3.level : v.env3.advance (l.env3, dt, l.env3Repeat);
    // Released and under the VCA's threshold, by 10 dB or more below the hiss: the voice is done.
    if (v.aenv.stage == EnvState::release && aenv < 0.006f)
    {
        v.aenv.level = 0.0f;
        v.aenv.stage = EnvState::off;
    }
    if (! silent && v.aenv.stage == EnvState::off && ! (l.drones && v.played))
    {
        v.gainTarget = 0.0f;
        if (v.gain < 0.0002f)
        {
            v.active = false;
            v.silentSince = v.idleFrom = v.envFrom = sampleTime;
            v.ampRan = 0.0f;
        }
        return;
    }

    // Mod matrix
    struct Sum
    {
        float osc[2] = {}, mix = 0, noise = 0, sub = 0, pw[2] = {}, cutoff = 0, reso = 0, audioMod = 0, vca = 0, pan = 0;
        float slotAmt[8] = {};                 // Mod 1 to 8 Amt
        float slop = 0, lfoFreq[4] = {}, lfoAmt[4] = {}, fenvAmt = 0, aenvAmt = 0, env3Amt = 0;
        float envTime[3][3] = {};              // [filter, amp, env 3][attack, decay, release]
        float fx[3] = {};                      // FX mix, param 1, param 2
    } sum;

    // What the envelopes add to each Shape Mod and to the mix: an idle voice is without it
    // (see the coupling capacitor below).
    float envPw[2] = {}, envOsc[2] = {}, envMix = 0.0f;
    float restA = 0.0f, restB = 0.0f;                 // Osc Mix with the envelopes at rest

    // Pitch depth, measured on a real Rev2 (presetpatch.com): an LFO amount of 8 is one
    // semitone, a mod matrix amount of 2 is one semitone. x arrives as amount / 127.
    float pitchRange = 63.5f;
    // Shape Mod depth: a full amount of a full-scale source moves the wave shape through 105%
    // of the knob's range. Measured on the first CALIBRATE run with a square LFO on a 50% pulse
    // (the duty cycle read off the recording, cycle by cycle): amounts 8, 16 and 32 widen the
    // pulse by 6.7, 13.3 and 26.4% of the cycle, where half that depth, used until v0.6.31,
    // gave 3.2, 6.3 and 12.4. Envelope 3, the mod matrix and the sequencer have no test of
    // their own: on the 300 factory patches of the play-through this depth scores best for each
    // against half, double and (for the first two) four times it (Envelope 3: 13 patches, 2.3
    // points up on half the depth, 7 better and none worse).
    constexpr float shapeRange = 1.05f;
    // Pan depth: a source at full scale turns a voice 2.7 dB (right against left) for every step of the
    // amount, from a slot or from an LFO's own destination alike. Measured on the 300-patch play-through:
    // PolyTine (Note Number at -15 with DC at 8) puts notes 48, 55 and 60 at 6, 5 and 3 dB; a triangle
    // LFO, which runs from -0.5 to 0.5 here, moves the sound 1.2 to 1.35 dB either way a step (4 swings
    // Piano and Skip Feet 4 dB, 18 swings 1 Finger Rave 21 dB).
    constexpr float panRange = 2.7f * 127.0f;
    auto apply = [&sum, &pitchRange] (int dest, float x)
    {
        switch (dest)
        {
            case 1:  sum.osc[0] += x * pitchRange; break;
            case 2:  sum.osc[1] += x * pitchRange; break;
            case 3:  sum.osc[0] += x * pitchRange; sum.osc[1] += x * pitchRange; break;
            case 4:  sum.mix += x; break;
            case 5:  sum.noise += x; break;
            case 6:  sum.sub += x; break;
            case 7:  sum.pw[0] += x * shapeRange; break;
            case 8:  sum.pw[1] += x * shapeRange; break;
            case 9:  sum.pw[0] += x * shapeRange; sum.pw[1] += x * shapeRange; break;
            case 10: sum.cutoff += x * cutoffReach; break;   // measured: same reach as the filter envelope
            case 11: sum.reso += x; break;
            case 12: sum.audioMod += x; break;
            case 13: sum.vca += x; break;
            case 14: sum.pan += x * panRange; break;
            case 15: case 16: case 17: case 18: sum.lfoFreq[dest - 15] += x; break;
            case 19: for (auto& f : sum.lfoFreq) f += x; break;
            case 20: case 21: case 22: case 23: sum.lfoAmt[dest - 20] += x; break;
            case 24: for (auto& a : sum.lfoAmt) a += x; break;
            case 25: sum.fenvAmt += x; break;
            case 26: sum.aenvAmt += x; break;
            case 27: sum.env3Amt += x; break;
            case 28: sum.fenvAmt += x; sum.aenvAmt += x; sum.env3Amt += x; break;
            // Envelope times, in knob steps. 29-32 attack, 33-36 decay, 37-40 release; each group is
            // filter, amp, env 3, all. A positive amount makes the stage faster: all 35 factory
            // programs that send velocity to an attack use a positive amount (plucks, claviers,
            // brass), and all 16 that send it to a decay use a negative one. A knob step for every
            // step of the amount: on the play-through 0.8 and 1.2 of that both score 1.2 to 1.5
            // points less on the ten patches that show it.
            case 29: case 30: case 31: case 33: case 34: case 35: case 37: case 38: case 39:
                sum.envTime[(dest - 29) % 4][(dest - 29) / 4] -= x * 127.0f; break;
            case 32: case 36: case 40:
                for (auto& e : sum.envTime) e[(dest - 29) / 4] -= x * 127.0f;
                break;
            // Mod 1 to 8 Amount: a full source moves the amount by half its range. Judged on the 25
            // factory patches that do this, three takes each: none, a half and a full range give
            // 80.3, 80.4 and 79.9%, and Vibranova, Discovery Pad and Percutron X gain 2 to 3 points at a half.
            case 41: case 42: case 43: case 44: case 45: case 46: case 47: case 48: sum.slotAmt[dest - 41] += 0.5f * x; break;
            case 49: sum.slop += x; break;
            case 50: case 51: case 52: sum.fx[dest - 50] += x; break;
            default: break;
        }
    };

    // In Key Step mode each voice keeps the sequencer values from its own key press, which is
    // what lets a sequence stand in for a table of per-voice offsets.
    const auto applyEnvelope = [&] (int dest, float x)
    {
        const float pw0 = sum.pw[0], pw1 = sum.pw[1], osc0 = sum.osc[0], osc1 = sum.osc[1], mix = sum.mix;
        apply (dest, x);
        envPw[0] += sum.pw[0] - pw0;
        envPw[1] += sum.pw[1] - pw1;
        envOsc[0] += sum.osc[0] - osc0;
        envOsc[1] += sum.osc[1] - osc1;
        envMix += sum.mix - mix;
    };
    // The sources that jump when a note starts (velocity, note number, the sequencer): the idle
    // voice was left on their last values, so the coupling capacitor sees the jump (see v.offsetCold).
    // On CR Box the sequencer flips layer B from a pulse to a triangle and back, and the Rev2 thumps
    // on exactly the steps where it flips, down one way and up the other.
    const auto applyJump = [&] (int dest, float x, float idle)
    {
        apply (dest, idle);
        applyEnvelope (dest, x - idle);
    };
    const bool seqRuns = players[v.layer].mode == Player::gatedSeq;
    const float* seqValues = l.seqMode == 4 ? v.seq : v.ownTracks ? v.tracks.value : players[v.layer].tracks.value;
    const bool cold = v.offsetCold;
    // What counts from 0 to 127 as a source counts in 128ths, so it never quite reaches full. Velocity 100
    // at an amount of 157 puts VeloPluckster's osc 1 at 61.24 semitones, not 61.73; with velocity to pitch
    // NaturalLeader and Psyncopath fit best at 128 too, and so do Gamelan Ensemble's Note Number and 16 of
    // the 31 patches whose sequencer moves anything but the pitch (4 the other way; all from the 300-patch
    // play-through). Mod Wheel and Pressure are at 0 in that recording and are taken to be alike.
    constexpr float per128 = 127.0f / 128.0f;
    const auto idleSource = [&] (int s, float now)
    {
        return ! cold ? now
             : s >= 1 && s <= 4 ? (seqRuns ? v.lastSeq[s - 1] / 128.0f : 0.0f)
             : s == 18 ? v.lastVelocity * per128
             : s == 19 ? (float) v.idleNote / 128.0f : now;
    };

    auto source = [&] (int s) -> float
    {
        switch (s)
        {
            case 1: case 2: case 3: case 4: return seqRuns ? seqValues[s - 1] / 128.0f : 0.0f;
            case 5: case 6: case 7: case 8: return v.lfoValue[s - 5];
            case 9:  return fenv;
            case 10: return aenv;
            case 11: return env3;
            case 12: return bend;
            case 13: return modWheel * per128;
            case 14: return pressure * per128;
            case 15: return breath * per128;
            case 16: return foot * per128;
            case 17: return expression * per128;
            case 18: return v.velocity * per128;
            // Note Number runs from 0 at the bottom of the MIDI range to 1 at the top. Measured
            // on the 300-patch play-through: a factory patch that sends it to the cutoff of a
            // ringing filter (Gamelan Ensemble, amount 64) rings at 0.373, 0.424, 0.470 and 0.510
            // of the cutoff's full reach above the knob on notes 48, 55, 60 and 64, and note / 128
            // is 0.375, 0.430, 0.469 and 0.500. (It was taken to be centred on middle C before.)
            case 19: return (float) v.note / 128.0f;
            case 20: return sharedNoise[0];
            case 21: return 1.0f;
            default: return 0.0f;
        }
    };

    // Noise and Audio Out into pitch or cutoff run at audio rate (in renderVoice): they make
    // FM and noisy, gritty tones, not a slow wobble. Depths in semitones per unit of source.
    for (auto& f : v.fmDepth) f = 0.0f;
    for (int slot = 0; slot < 8; ++slot)
    {
        const auto& m = l.mod[slot];
        const float amount = juce::jlimit (-1.0f, 1.0f, (float) m.amount / 127.0f + v.slotAmtAdd[slot]);
        if (m.source != 0 && m.dest != 0 && amount != 0.0f)
        {
            const bool audioRate = (m.source == 20 || m.source == 22) && (m.dest <= 3 || m.dest == 10);
            if (! audioRate)
            {
                if (m.source >= 9 && m.source <= 11)
                    applyEnvelope (m.dest, source (m.source) * amount);
                else
                {
                    // An LFO picked as a slot's source reaches a quarter as far as the other sources do
                    // (so into pitch it goes as deep as the LFO's own destination does). On the 300-patch
                    // play-through, over two takes each, that lifts Melt-Fi, Moove Along Sir and Chastain
                    // Halls by 14 to 16 points, Engine Room by 10 and Horn Busker by 8, and full reach, half
                    // and an eighth are all worse. Into the pan it is a quarter too: MassmorphWheel and How To Fake
                    // Delay swing 0.65 to 0.73 dB for every step, where a DC slot moves 2.7.
                    const float x = source (m.source) * (m.source >= 5 && m.source <= 8 ? 0.25f : 1.0f);
                    applyJump (m.dest, x * amount, idleSource (m.source, x) * amount);
                }
                continue;
            }
            const int src = m.source == 20 ? 0 : 1;
            // Fitted to EXTRA TESTS (21 Dec 2026, Audio Out and Noise into osc 1, osc 2 and cutoff
            // at 7 amounts). Full amount: Noise bends the pitch up to 7.8 semitones either way, a
            // plain full-level oscillator on Audio Out 6.4. Into the cutoff, Audio Out was 0.15 until
            // v0.6.43: all six amounts fit best at 0.26 to 0.3, and Anaconga gains 2 points. Noise into the
            // cutoff goes less deep at small amounts than at large (0.53 at 8 to 32, 0.68 at 64, 1.1 at 127).
            const float x = amount * (m.source == 22 ? 0.25f : 1.0f);
            const float ps = src == 0 ? 0.123f : 0.4f;
            const float cs = src == 0 ? 0.52f + 0.5f * amount * amount : 0.27f;
            if (m.dest == 1 || m.dest == 3) v.fmDepth[src * 3 + 0] += x * 63.5f * ps;
            if (m.dest == 2 || m.dest == 3) v.fmDepth[src * 3 + 1] += x * 63.5f * ps;
            if (m.dest == 10)               v.fmDepth[src * 3 + 2] += x * cutoffReach * cs;
        }
    }
    for (const auto* m : { &l.wheel, &l.pressure, &l.velocity, &l.breath, &l.foot })
        if (m->dest != 0 && m->amount != 0)
        {
            const float x = source (m->source), depth = (float) m->amount / 127.0f;
            applyJump (m->dest, x * depth, idleSource (m->source, x) * depth);
        }
    for (int i = 0; i < 4; ++i)
        if (l.lfo[i].dest != 0)
        {
            pitchRange = 127.0f / 8.0f;
            const float x = v.lfoValue[i] * juce::jlimit (0.0f, 1.0f, (float) l.lfo[i].amount / 127.0f + v.lfoAmtAdd[i]);
            apply (l.lfo[i].dest, x);
            pitchRange = 63.5f;
        }
    {
        // Velocity adds to the envelope amount (it does not scale it): 56 of the 62 factory
        // programs with a low amp envelope amount rely on velocity to be heard at all.
        const float velAdd = (float) l.env3.velocity / 128.0f * v.velocity * per128;
        if (l.env3Dest != 0)
            applyEnvelope (l.env3Dest, env3 * juce::jlimit (-1.0f, 1.0f, (float) l.env3.amount / 127.0f + sum.env3Amt + velAdd));
    }
    // Gated sequencer tracks. To an oscillator a step counts in quarter tones (24 to the
    // octave); to anything else it acts like a full-depth modulation source.
    if (players[v.layer].mode == Player::gatedSeq)
        for (int t = 0; t < 4; ++t)
        {
            const int dest = l.gatedDest[t];
            const float value = seqValues[t];
            if (dest >= 1 && dest <= 3)
            {
                const float moved = value - idleSource (t + 1, value / 128.0f) * 128.0f;
                if (dest != 2) { sum.osc[0] += value * 0.5f;  envOsc[0] += moved * 0.5f; }
                if (dest != 1) { sum.osc[1] += value * 0.5f;  envOsc[1] += moved * 0.5f; }
            }
            else if (dest != 0)
                applyJump (dest, value / 128.0f, idleSource (t + 1, value / 128.0f));            // checked on the 300-patch play-through: half or double this depth scores 4 points worse on the 31 patches that use it
        }

    for (int a = 0; a < 3; ++a)
    {
        v.fenv.knobAdd[a] = sum.envTime[0][a];
        v.aenv.knobAdd[a] = sum.envTime[1][a];
        v.env3.knobAdd[a] = sum.envTime[2][a];
    }
    v.lastVelocity = v.velocity;
    std::copy (seqValues, seqValues + 4, v.lastSeq);
    std::copy (std::begin (sum.slotAmt), std::end (sum.slotAmt), v.slotAmtAdd);   // heard from the next tick on
    for (int i = 0; i < 4; ++i)
    {
        v.lfoRateAdd[i] = sum.lfoFreq[i] * 127.0f;
        v.lfoAmtAdd[i] = sum.lfoAmt[i];
    }
    // The effect belongs to the layer, not to a voice: it follows the newest voice's modulation.
    if (! silent && v.age == newestAge[v.layer])
        for (int i = 0; i < 3; ++i)
            fxMod[v.layer][i] = sum.fx[i];

    // Pitch
    if (l.glideOn)
    {
        // Measured: the pitch moves in a straight line. Fixed Rate modes (0, 1) at a set number
        // of semitones a second; Fixed Time modes (2, 3) take the same time whatever the interval.
        const auto glide = [&] (float& pitch, float from, float to, float knob)
        {
            const float rate = l.glideMode >= 2 ? std::abs (to - from) / glideSeconds (glideTime, knob)
                                                : 24.0f / glideSeconds (glideRate24, knob);
            const float step = rate * dt, gap = to - pitch;
            pitch = std::abs (gap) <= step ? to : pitch + std::copysign (step, gap);
        };
        glide (v.pitch, v.glideFrom, (float) v.note, (float) juce::jmax (l.oscGlide[0], l.oscGlide[1]));
        for (int o = 0; o < 2; ++o)
            glide (v.oscPitch[o], v.oscFrom[o], oscNote (v, o), (float) l.oscGlide[o]);
    }
    else
    {
        v.pitch = (float) v.note;
        for (int o = 0; o < 2; ++o)
            v.oscPitch[o] = oscNote (v, o);
    }

    for (int o = 0; o < 2; ++o)
    {
        const float slopKnob = juce::jlimit (0.0f, 127.0f, (float) l.slop + sum.slop * 127.0f);
        // Slow wander, smoothed twice so it turns round gently; in units of the spread.
        const float dw = dt * knobTable (slopSpeed, slopKnob);
        if (v.draw.nextFloat() < dw / 20.0f)
            v.driftTarget[o] = (v.draw.nextFloat() * 2.0f - 1.0f) * 2.2f;
        v.driftMid[o] += (v.driftTarget[o] - v.driftMid[o]) * dw / 3.5f;
        v.drift[o] += (v.driftMid[o] - v.drift[o]) * dw / 3.5f;
        const float driftCents = v.drift[o] * knobTable (slopCents, slopKnob);

        // With Key Follow off an oscillator plays as if the lowest C (MIDI 12) were held: measured off
        // Kick 1 Time in the bank run, whose hard-synced oscillator 1 gives the pitch away by its level.
        // Such an oscillator still glides: Sync Drone's falls from the last patch's note to that C over
        // several seconds, whatever is played meanwhile.
        const float base = v.oscPitch[o];
        const float semis = base + (float) (l.oscFreq[o] - 36) + ((float) l.oscFine[o] - 50.0f) * 0.0078f   // measured: 0.78 cents a step
                          + bend * (float) l.bendRange + (v.detuneCents + driftCents) / 100.0f + sum.osc[o];
        // Measured: the oscillators stop at 8.18 Hz and 8.37 kHz (MIDI notes 0 and 120) however
        // far the pitch is pushed. (The bottom had been read as 16.3 Hz: the triangle's second
        // harmonic.)
        const float lastInc = v.inc[o];
        v.inc[o] = juce::jlimit (0.000005f, 0.45f, semitonesToHz (juce::jlimit (0.0f, 120.0f, semis)) / (float) osr);
        // The ramp's size at this pitch, and with it the folded waves' average (see oscillator).
        // The Rev2 only keeps the ramp up to size over the first 41 semitones a modulation pushes the pitch
        // up, and up to MIDI note 89 (1.4 kHz) at any rate: past both the ramp shrinks as the pitch rises,
        // and once it is under half size the triangle never folds and comes out as a small sawtooth. Measured from C3
        // (CALIBRATE, DC and envelope 3 to pitch): a normal triangle 32 semitones up at 830 Hz,
        // a sawtooth 2 dB down at 48 semitones (2.1 kHz) and 12 dB down at 63 (5.1 kHz), where
        // the same pitches reached by the Frequency knob or the keys keep their triangle.
        // From low notes it is the pitch that counts: Blood Vain, 50 semitones up, keeps its triangle, and so
        // does Hard Tech's kick, pushed 64 up from the bottom C by the sequencer and envelope 3. From high
        // notes it is how far they were pushed: Stalactites, BoiteMusique and GatedPolyPluk go past note 89
        // with a push of under 41 semitones and are at full strength (300-patch play-through, 2 to 3 points
        // each).
        const float size = coreSize (v.inc[o] * (float) osr);
        const float over = juce::jmin (120.0f, semis) - juce::jmax (89.2f, semis - sum.osc[o] + 41.2f);
        v.core[o] = size * (over > 0.0f ? std::exp2 (-over / 10.0f) : 1.0f);
        v.lift[o] = rampLift (l.oscShape[o], v.inc[o] * (float) osr);
        v.oscMean[o] = waveMean (l.oscShape[o], v.core[o], v.lift[o]);
        if (lastInc > 0.0f)
            v.phase[o] *= v.inc[o] / lastInc;              // the timer's count stands, its target moves (see renderVoice)
        else
        {
            v.ramp[o] = v.phase[o] * v.core[o];
            v.top[o] = v.core[o];
        }
        // The ramp's size for the wave's own average (see shapeOffset): the shrinking above is
        // left out of that, because no recording shows what it does there.
        v.rampMean[o] = size == v.core[o] ? v.oscMean[o] : waveMean (l.oscShape[o], size, v.lift[o]);
        if (v.offsetCold)
        {
            // An idle voice's oscillators run on at the last note it played, under the
            // settings of the patch that is loaded now and with the envelopes at rest.
            const float idleSemis = semis - envOsc[o] - (l.oscKey[o] ? v.oscPitch[o] - (float) v.idleNote : 0.0f);
            v.idleHz[o] = semitonesToHz (juce::jlimit (0.0f, 120.0f, idleSemis));
            v.idleSize[o] = coreSize (v.idleHz[o]);
            v.idleLift[o] = rampLift (l.oscShape[o], v.idleHz[o]);
            v.idleMean[o] = waveMean (l.oscShape[o], v.idleSize[o], v.idleLift[o]);
        }
        const float width = (float) l.oscShapeMod[o] / 99.0f + sum.pw[o];
        v.pw[o] = chipPulseWidth (l.oscShape[o], width, v.core[o], v.inc[o] * (float) osr);
        // (The 6% pulse once pinned on "voice 5" at Shape Mod 99 was the pitch, not the voice:
        // see coreSize. All eight voices leave the same pulse on the same note.)
    }

    const float mix = juce::jlimit (0.0f, 1.0f, (float) l.mix / 127.0f + sum.mix);
    // Measured: oscillator 1 fades a little faster than a straight line, the sub oscillator
    // is linear and quiet (a quarter of the saw at full), and noise comes up in an S curve
    // (almost nothing at 32, most of the way by 64).
    // Measured directly (EXTRA TESTS 22 Dec, "mix-law"): two saws, then two triangles, a tritone
    // apart so each oscillator's level reads on its own, at nine knob positions and two notes.
    // Both waves and both notes agree within 0.2 dB. The cross-fade is a straight line from
    // about 8 to 112 with rounded ends: each oscillator is full for the last tenth of the knob
    // at its own end, and oscillator 2 never quite goes away (-45 dB at 0). Alone, oscillator 2
    // is 0.2 dB the louder of the pair. (It was taken as 0.8 dB until the saw's shape at F sharp
    // was right, see chipWaves; the first CALIBRATE run's pulse and the 300 patches agree: 0.4
    // points better on their mean, most on patches with both oscillators up.)
    // (The centre had been raised to 0.66 for both on 21 Dec, to bring up oscillator 1 in
    // Sitcom Piano's layer B. This measurement says that was the wrong place to fix it.)
    {
        static const float gainA[] = { 1.0f, 0.917f, 0.772f, 0.620f, 0.462f, 0.307f, 0.156f, 0.027f, 0.0005f };
        static const float gainB[] = { 0.0054f, 0.0828f, 0.2372f, 0.3980f, 0.5589f, 0.7161f, 0.8658f, 0.9942f, 1.0230f };
        const auto gains = [] (float m, float& ga, float& gb)
        {
            const float pos = m * 127.0f / 16.0f;
            const int i = juce::jmin (7, (int) pos);
            const float f = juce::jmin (1.0f, (pos - (float) i) * (i == 7 ? 16.0f / 15.0f : 1.0f));   // the last step is 112 to 127
            ga = gainA[i] + (gainA[i + 1] - gainA[i]) * f;
            gb = gainB[i] + (gainB[i + 1] - gainB[i]) * f;
            if (i > 0) return;
            // Between 0 and 16 oscillator 2 does not come up in a straight line: it stays down until about
            // 8, where its slope from 16 up points to, and then rises (Dark Organ, mix at 10: its pulse
            // is 7 dB below what a straight line gives, on every note).
            static const float knee[] = { 0.0054f, 0.0054f, 0.0054f, 0.0054f, 0.006f, 0.018f, 0.040f, 0.0614f, 0.0828f };   // every 2 on the knob
            const float at = juce::jmin (7.999f, pos * 8.0f);
            const int j = (int) at;
            gb = knee[j] + (knee[j + 1] - knee[j]) * (at - (float) j);
        };
        gains (mix, v.mixA, v.mixB);
        gains (juce::jlimit (0.0f, 1.0f, mix - envMix), restA, restB);

        // The coupling capacitor between the chip's mixer and its filter. The pulse that Shape
        // Mod cuts (the pulse wave itself, and the one it adds to the saw and the triangle) is
        // not centred on zero when it leaves the mixer: it carries its own average, its height
        // times its width. The capacitor takes that off, but slowly, so every jump in pulse
        // width kicks the filter's input by the change and the kick then dies away.
        // Measured on the first CALIBRATE run (a 50% pulse on C2 with a square LFO on its
        // width, eight amounts): the output's average over one cycle jumps at every edge of the
        // LFO, by 0.14, 0.26 and 0.54 of the note's rms at amounts 8, 16 and 32, which is the
        // pulse's own height, 1.24, times the change in width (soft synth: 0.13, 0.25, 0.50).
        // It then falls through zero after 55 ms and sits 14% or more the other way from 110 ms
        // on: 50 ms here and the output's two stages of 135 ms (see render) give 54 ms and 18%,
        // and sit three times closer to the recording at the two big amounts than the 65 ms here
        // and one stage of 40 ms at the output that were in place until v0.6.37. A steady
        // pulse gives no kick when its note starts, nor do the sub oscillator and the noise, so
        // this capacitor is ahead of the VCA and they join after it.
        // Only the pulse is measured. The saw's and the triangle's added pulses are taken to
        // carry their average the same way: on the 300 factory patches of the play-through,
        // leaving either out scores worse on the patches that move that wave's Shape Mod (saw:
        // 26 patches, 4 worse and none better; triangle: 34 patches, 7 worse and 3 better).
        // On those 300 this is part of the low thump at the start of a note: under 80 Hz the
        // soft synth was 2.2 dB short on the chords and 3.6 dB on the short notes, and with
        // this and the Shape Mod depth above it is 1.0 and 2.5 dB short.
        // The ramp's size moves the average too (shapeOffset), so a jump in pitch kicks the
        // same way. Measured on the first CALIBRATE run (a triangle on C2 with a square LFO on
        // its pitch, six amounts from half a semitone to sixteen): the kick repeats every
        // octave like the ramp's size, 0.015, 0.029, 0.041 and 0.074 of the note's rms for
        // jumps of a half, one, two and four semitones, and the folded ramp's own average gives
        // 0.014, 0.026, 0.044 and 0.065 with nothing fitted. (At eight and sixteen semitones
        // the Rev2 has a short extra spike on top, 0.082 and 0.115 against 0.060 and 0.079,
        // which is not modelled.) The saw has no such test: its ramp's average is taken to
        // move the same way, by its size. On the play-through's short notes the Rev2's step at
        // the note start follows that, note by note (142 patches with a saw, 852 notes: 0.4 of
        // the model's size overall, and 0.7 to 1.4 of it on the notes that change pitch class
        // on patches without unison). A voice that starts a note comes from where it was left: at
        // its last note, so the size of its ramp, and with it each pulse's width, jumps.
        // On the 300 patches the pitch part lifts 8 by a point or more and lowers none
        // (saw-only patches +0.3, triangle-only +0.2, short notes under 80 Hz 0.3 dB closer).
        {
            const auto offset = [&] (const float* w, float ga, float gb, const float* core, const float* lift, const float* mean)
            {
                return ga * shapeOffset (l.oscShape[0], w[0], core[0], lift[0], mean[0])
                     + gb * shapeOffset (l.oscShape[1], w[1], core[1], lift[1], mean[1]);
            };
            const float now = offset (v.pw, v.mixA, v.mixB, v.core, v.lift, v.rampMean);
            if (v.offsetCold)
            {
                // A voice that was idle has settled on what its waves carry with the envelopes
                // at rest, at the pitch of the last note it played.
                float idle[2];
                for (int o = 0; o < 2; ++o)
                    idle[o] = chipPulseWidth (l.oscShape[o], (float) l.oscShapeMod[o] / 99.0f + sum.pw[o] - envPw[o], v.idleSize[o], v.idleHz[o]);
                v.offsetHeld = offset (idle, restA, restB, v.idleSize, v.idleLift, v.idleMean);
                v.offsetCold = false;
            }
            else
                v.offsetHeld += (now - v.offsetHeld) * (1.0f - std::exp (-dt / 0.05f));
            v.offsetTarget = now - v.offsetHeld;
        }
    }
    // subHang: what is left of the last patch's sub, see setProgram.
    {
        const float c = juce::jlimit (0.0f, 1.0f, (float) l.sub / 127.0f + sum.sub);
        v.subLevel = 0.25f * juce::jmax (0.0f, subGain (c) + subHang[&v - voices]);
        // The sub is not a clean square. It jumps up at once, but it comes down in a straight slide, after a
        // short wait: 110 microseconds at full level, less for a quieter sub (as its square root). Read off
        // CALIBRATE's sub notes at 32, 64, 96 and 127, where a clean square was 1.5 dB strong at 2.5 kHz and
        // 9 at 6 kHz, on the saw's own harmonics as well, because the slide starts with every other saw;
        // this way both agree to half a dB. An octave under a very high oscillator 1 the slide never gets to
        // the bottom, which makes that sub 5 dB weaker: found on VeloPluckster (300-patch play-through),
        // whose velocity pushes oscillator 1 up to 8 kHz.
        const float full = juce::jlimit (0.001f, 1.0f, 4.0f * v.subLevel);
        v.subFall = 2.0f * v.subLevel / (110.0e-6f * std::sqrt (full) * (float) osr);
        v.subHold = 10.0e-6f * full * (float) osr;
    }
    {
        const float n = juce::jlimit (0.0f, 1.0f, (float) l.noise / 127.0f + sum.noise) * 127.0f;
        // The Noise knob, measured at 32, 64, 96 and 127 on the plain test patch and at 24
        // against 127 on Sitcom Piano (dB under full: 42, 26.7, 3.9, 0.5): the level climbs as
        // a power of the knob from about 13 and flattens out slowly above 64. Under 24 it is 3 dB more
        // than that (five play-through patches with the knob at 12 to 18 and nothing else up top).
        const auto law = [] (float x)
        {
            const float low = 1.0f + 0.4f * juce::jlimit (0.0f, 1.0f, (24.0f - x) / 6.0f);
            const float u = low * juce::jmax (1.9e-4f * juce::jmin (1.0f, x / 19.0f), 0.8152f * std::pow (juce::jmax (0.0f, x - 12.82f) / 46.0f, 3.288f));
            return 0.9554f * u / std::pow (1.0f + std::pow (u, 1.2826f), 1.0f / 1.2826f);
        };
        v.noiseLevel = n <= 0.0f ? 0.0f : 1.17f * law (n);
    }

    // Filter
    {
        // Velocity into the filter envelope is a straight line, like the amp's. Measured with
        // noise through Sitcom Piano's filter (EXTRA TESTS, 22 December; Env Velocity 3, Env
        // Amount 0): velocity 50 lifts the cutoff 2.2 to 2.7 semitones and 110 lifts it 3.3,
        // where the square law used until v0.6.17 gave 0.3 to 1.0 and 1.9 to 2.7. (The first
        // CALIBRATE reading that suggested a square law was beyond what that test could measure.)
        // The knob and the velocity both count in 128ths: with the filter ringing (plain patch, 22 Dec
        // round 6) that keeps within 0.4 semitones of the Rev2 at 13 velocities, Env Velocity 36 and 127.
        // Amount and velocity add up past full: of the 12 factory patches that go there, Bass, Simple Brass,
        // SynBass and Make Noise Perc gain 6 to 10 points without a stop at 1 (Surgical loses 3).
        const float envAmt = juce::jlimit (-2.0f, 2.0f, (float) l.fenv.amount / 127.0f + sum.fenvAmt
                                                         + (float) l.fenv.velocity / 128.0f * v.velocity * per128);
        // Measured on Tim's Rev2 from the self-oscillating filter (CALIBRATE, December 2026):
        // cutoff moves in semitones and 84 is middle C (262 Hz); a key amount of 64 tracks the
        // keyboard 1:1, counted from MIDI note 0; the envelope at full amount moves it 159.7
        // semitones. How far it strays from that scale is cutoffTuning.
        // The key it follows is the new one from the start, however slowly the pitch glides there: ten
        // factory patches with Glide and Key Amt come closer that way (Funkz Bass 0.4 dB), none worse.
        float semis = (float) l.cutoff + (float) v.note * (float) l.keyAmt / 64.0f
                    + fenv * envAmt * cutoffReach;
        // What the mod matrix, the LFOs and the sequencer add gets there about half a millisecond late, as
        // through the hold capacitor of a control voltage. Seen on Marshmallow Pie, whose saw LFOs jump the
        // cutoff: without it the click at each jump is up to 9 dB louder than the Rev2's between 500 Hz and
        // 1 kHz, with it within 2 dB. (The filter envelope's own edge is timed in EnvState and is not held up.)
        if (cold || silent)
            v.cutoffMod = sum.cutoff;
        else
            v.cutoffMod += (sum.cutoff - v.cutoffMod) * (1.0f - std::exp (-dt / 0.00045f));
        semis += v.cutoffMod;
        const float reso = juce::jlimit (0.0f, 1.0f, (float) l.reso / 127.0f + sum.reso);
        v.k = resoGain (reso * 127.0f, l.fourPole);
        semis += cutoffTuning (semis, v.k, l.fourPole);
        const float hz = juce::jlimit (4.0f, (float) osr * 0.45f, semitonesToHz (semis - 24.0f));
        v.gTarget = std::tan (juce::MathConstants<float>::pi * hz / (float) osr);
        const bool oscOneOn = l.oscShape[0] != 0;
        v.voiceDcTarget = filterOffset (semis, v.k) + (oscOneOn ? mixOffset * v.mixA : 0.0f);
        if (cold)
        {
            // While a voice rests, the coupling settles on what it carries with the envelopes shut.
            float restSemis = (float) l.cutoff + (float) v.note * (float) l.keyAmt / 64.0f;
            const float restK = resoGain ((float) l.reso, l.fourPole);
            restSemis += cutoffTuning (restSemis, restK, l.fourPole);
            const float rest = filterOffset (restSemis, restK) + (oscOneOn ? mixOffset * restA : 0.0f);
            const float gap = (float) ((double) (sampleTime - v.silentSince) / sr);
            v.voiceDcHeld = rest + (v.voiceDcHeld - rest) * std::exp (-gap / 0.05f);
            v.voiceDc = v.voiceDcTarget;
        }
        v.leak = l.fourPole ? 0.0082f : 0.02f;
        // Like the sub and the resonance, the knob does nothing for its first eight steps, and is back on its
        // straight line by 36. The test recordings hold 30 and up, which fit the line, so this is read off
        // the 300-patch play-through: Mosquito (19), NaturalLeader (16), Shift Strings (24) and Plush Pluck
        // (22) come closer, and none of the 16 others tried gets worse by more than 0.03 dB.
        const float amKnob = 127.0f * juce::jlimit (0.0f, 1.0f, (float) l.audioMod / 127.0f + sum.audioMod);
        v.audioMod = juce::jmax (0.0f, amKnob - 8.0f * juce::jlimit (0.0f, 1.0f, (36.0f - amKnob) / 28.0f)) / 127.0f;
        // Osc 1 moves the cutoff in proportion (the filter opens on its low half), and so
        // does the knob: 1.54 at full, the same in both modes, levelling off in renderVoice. Fitted
        // on 100 notes, triangle and saw through both modes at five amounts (rounds 2 and 3).
        v.audioModDepth = 1.54f * v.audioMod;
        const int modWave = l.oscShape[0] == 4 ? 3 : l.oscShape[0];      // see renderVoice
        v.audioModLean = v.audioMod > 0.0f && v.core[0] < 1.0f ? waveMean (modWave, v.core[0], 0.0f) - waveMean (modWave, 1.0f, 0.0f) : 0.0f;
    }

    // Amp and pan
    {
        const float envAmt = juce::jlimit (0.0f, 1.0f, (float) l.aenv.amount / 127.0f + sum.aenvAmt
                                                        + (float) l.aenv.velocity / 128.0f * v.velocity * per128);
        // The VCA's control is a sum: the envelope, VCA Level and any modulation, with the
        // envelope at full amount, or VCA Level at full, opening it all the way (1), and nothing
        // opening it further. vcaGain turns that sum into the gain.
        // Measured note by note in the drone (CALIBRATE, 23 Dec): a voice held open by VCA Level
        // at 127, or by 30 plus DC at 96 or more, is as loud as one with its envelope at full
        // (-25.2 against -24.9 dB); DC at 32 and 64 on top of 30 are 7.3 and 3.1 dB under that,
        // the sum below with 1.04 for a full amount; and a square LFO at 127 on a VCA Level of 64
        // swings from that level to full. (Until v0.6.34 VCA Level and modulation went 9.4 dB
        // higher: that was the eight droning voices adding up, taken for one.)
        // Downwards the reach is the same within a few percent: eleven factory patches send Note
        // Number to VCA Level at -54 to -83 with the level coming from the envelope alone, and
        // score 2 points better on average with 0.92 to 1.04 than with 1.15 or 0.8.
        const float open = juce::jlimit (0.0f, 1.0f, aenv * envAmt + (float) l.vcaLevel / 127.0f + sum.vca * (sum.vca > 0.0f ? 1.04f : 1.0f));
        const float level = vcaGain (open);
        // Volume, measured at 0, 32, 64, 96 and 127: silent, -22.6, -12.6, -3.2 and 0 dB. In between
        // it runs in decibels: the factory patches set to 64 to 94 are 1.4 dB under a line in gain.
        static constexpr float volumeDb[] = { -27.6f, -22.6f, -12.6f, -3.2f, 0.0f };
        static constexpr float volumeAt[] = { 16.0f, 32.0f, 64.0f, 96.0f, 127.0f };
        if (l.volume != v.volumeSeen)
        {
            v.volumeSeen = l.volume;
            const float at = (float) l.volume;
            int vi = 0;
            while (vi < 3 && at > volumeAt[vi + 1]) ++vi;
            const float db = volumeDb[vi] + (at - volumeAt[vi]) / (volumeAt[vi + 1] - volumeAt[vi]) * (volumeDb[vi + 1] - volumeDb[vi]);
            v.volumeGain = at < 16.0f ? at / 16.0f * 0.0417f : juce::Decibels::decibelsToGain (db);
        }
        v.gainTarget = level * v.volumeGain;

        // Pan modulation turns voices 1 and 3 of a layer one way and 2 and 4 the other, whatever Pan Mod Mode
        // says and in both layers alike (layer B's own places in the spread are the other way round, its
        // modulation is not). Measured on the 300-patch play-through, note by note: up is to the left for
        // voice 1. DC at a negative amount so throws the voices outwards (GroovyGate and Agitater Fader in
        // Alternate, PolyTine, Delay lay lay lay and Hanna-Barbashop in Fixed), an LFO that restarts with the
        // key starts them outwards (Padded Cell, Nova Pad on both layers), and a stack with DC at -127 on one
        // layer and 127 on the other has the two on opposite sides (Agitater Fader, BalineseOrgan). The guide
        // has Fixed pan every voice the same way; no patch in the recording does.
        const float turn = v.slotInLayer % 2 == 0 ? -1.0f : 1.0f;
        const float panDb = v.pan * (float) l.spread / 127.0f + turn * sum.pan;
        const float pan = std::tanh (panDb * 0.05756f);   // ln 10 / 40
        // The chip's pan is a pair of transistors that share one current: the difference between the sides
        // follows the control voltage in dB, and what one side gains the other loses. Measured
        // (CALIBRATE, pan-spread): at 32, 64, 96 and 127 the first voice is 2.1, 4.1, 6.0 and 8.0 dB
        // louder on the right than on the left; a voice panned hard is 6 dB up on its side.
        v.panL = 0.7071f * (1.0f - pan);
        v.panR = 0.7071f * (1.0f + pan);
    }
}

void Rev2Engine::renderVoice (Voice& v, float* left, float* right, int n, int untilTick)
{
    const auto& l = layers[v.layer];
    // Cutoff and level glide to their targets by the next control tick, the same ramp however
    // the tick is cut up by MIDI events or host blocks.
    const float gStep = (v.gTarget - v.g) / (float) untilTick;
    const float voiceDcStep = (v.voiceDcTarget - v.voiceDc) / (float) untilTick;
    const float gainStep = (v.gainTarget - v.gain) / (float) untilTick;
    const float offsetStep = (v.offsetTarget - v.offset) / (float) untilTick;
    const bool fourPole = l.fourPole;

    bool fm = false;
    for (auto f : v.fmDepth) fm = fm || f != 0.0f;

    for (int i = 0; i < n; ++i)
    {
        // Audio-rate modulation. The Rev2 works its pitch and cutoff controls out about 2,300
        // times a second, so both sources come in steps: Noise takes a new random value at each
        // one, and Audio Out is read there.
        // Audio Out is the whole layer's sound after the VCAs (so a chord's notes bend each
        // other, and a louder note bends more), upside down, less its average, and 2.1 ms old.
        // The delay was read off the ramp's slope through the cycle on EXTRA TESTS (Audio Out
        // into osc 1 and osc 2 at seven amounts): the slope follows the level that was heard
        // 2 to 3 ms before.
        if (fm || v.fmMul[0] != 1.0f || v.fmMul[1] != 1.0f || v.cutMul != 1.0f)
        {
            const float heard = auRing[v.layer][(auBase + i - juce::jmax (auDelay, auLag)) & 8191];
            v.auDc += auDcCoeff * (heard - v.auDc);
            if ((v.nzCount -= 2300.0f / (float) osr) <= 0.0f)
            {
                v.nzHeld = sharedNoise[(size_t) i];         // the voices' one noise: two pads that use it score 1 to 1.5 more than with a noise each
                v.auHeld = juce::jlimit (-1.5f, 1.5f, v.auDc - heard);
                v.nzCount += 1.0f;
                const float* d = v.fmDepth;
                for (int o = 0; o < 2; ++o)
                {
                    // The timer that ends the cycle and the current that sets the ramp's slope both
                    // take the new pitch here: the time gone by stays as it is (so the phase is
                    // rescaled), and the ramp carries on from where it stands.
                    const float mul = std::exp2 ((d[o] * v.nzHeld + d[3 + o] * v.auHeld) / 12.0f);
                    v.phase[o] *= mul / v.fmMul[o];
                    v.fmMul[o] = mul;
                    const float hz = v.inc[o] * (float) osr;
                    v.fmCore[o] = mul == 1.0f ? 1.0f : coreSize (hz * mul) / coreSize (hz);
                }
                v.cutMul = std::exp2 ((d[2] * v.nzHeld + d[5] * v.auHeld) / 12.0f);
            }
        }
        // Oscillators. On the Rev2, sync resets oscillator 1 each time oscillator 2 wraps.
        const float inc0 = juce::jmin (0.45f, v.inc[0] * v.fmMul[0]), inc1 = juce::jmin (0.45f, v.inc[1] * v.fmMul[1]);
        const float climb0 = inc0 * v.core[0] * v.fmCore[0], climb1 = inc1 * v.core[1] * v.fmCore[1];
        v.phase[1] += inc1;
        v.ramp[1] += climb1;
        bool wrapped = false;
        if (v.phase[1] >= 1.0f)
        {
            v.phase[1] = juce::jmin (v.phase[1] - 1.0f, inc1);
            const float past = climb1 / inc1 * v.phase[1];
            v.top[1] = v.ramp[1] - past;
            v.ramp[1] = past;
            wrapped = true;
        }
        // The sub oscillator is a divider on oscillator 1: it flips each time oscillator 1 starts
        // a cycle, whether on its own or because sync forced it. Without sync that is a square an
        // octave under oscillator 1. With sync it repeats with oscillator 2 instead (play-through
        // of 22 December: Trancetta, osc 1 nine semitones over osc 2, has nothing at half osc 1's
        // pitch where a free-running sub would sit; Pixels, osc 1 below osc 2, and MassmorphWheel,
        // osc 1 a shade over the octave, both have a square at half osc 2's pitch, which is what
        // one and three flips a cycle give).
        v.phase[0] += inc0;
        v.ramp[0] += climb0;
        if (v.phase[0] >= 1.0f)
        {
            v.phase[0] = juce::jmin (v.phase[0] - 1.0f, inc0);
            const float past = climb0 / inc0 * v.phase[0];
            v.top[0] = v.ramp[0] - past;
            v.ramp[0] = past;
            v.subHigh = ! v.subHigh;
        }
        if (l.sync && wrapped)
        {
            // A forced start that lands on oscillator 1's own (the two at the same pitch) is one
            // start, not two: Let's Go Slow, both oscillators at the same pitch with Slop at 0,
            // has a clean square an octave down on every note.
            if (v.phase[0] > 0.01f)
                v.subHigh = ! v.subHigh;
            v.phase[0] = juce::jmin (0.999f, v.phase[1] * inc0 / inc1);
            const float past = climb0 / inc0 * v.phase[0];
            v.top[0] = v.ramp[0] - past;
            v.ramp[0] = past;
        }

        // The amp's flutter. On the Rev2 every voice's level shivers by about a tenth of a percent: a slow
        // part (most of it under 30 Hz) and a hiss part reaching to about 1 kHz. It puts a skirt of
        // noise round every partial that rises and dies with the note: 88 dB a hertz under the note
        // 100 Hz to either side, 94 at 350, 98 at 700 and 104 at 1.4 kHz. Measured on every held
        // note of nine recordings (level from one 15 ms to the next, and noise between the partials):
        // it is the same at any level, pitch, cutoff and velocity. Only the first four minutes of the
        // first CALIBRATE run have three times as much, and until v0.6.36 it was fitted to those and
        // to Sitcom Piano, whose haze is mostly its Noise knob moving the pitch and the filter.
        // The slow part is stepped 2,000 times a second, as the Rev2's control voltages are.
        if (--v.hissCount <= 0)
        {
            v.hissCount = hissPeriod;
            v.gainSlow += 0.046f * (0.0085f * (v.draw.nextFloat() + v.draw.nextFloat() + v.draw.nextFloat() - 1.5f) * 2.0f - v.gainSlow);
        }
        v.gainFast[0] += gainFastCoeff * (gainFastScale * (v.draw.nextFloat() * 2.0f - 1.0f) - v.gainFast[0]);
        v.gainFast[1] += gainFastCoeff * (v.gainFast[0] - v.gainFast[1]);
        for (int o = 0; o < 2; ++o)
            if (l.oscShape[o] != 0)
                v.hissFast[o] += hissFastCoeff * (hissFastScale * (v.draw.nextFloat() * 2.0f - 1.0f) - v.hissFast[o]);
        float comparator = 0.0f;
        const float o1 = oscillator (l.oscShape[0], v.phase[0], inc0, v.pw[0], v.core[0], v.lift[0], v.oscMean[0], v.hissFast[0], v.ramp[0], v.top[0]);
        const float o2 = oscillator (l.oscShape[1], v.phase[1], inc1, v.pw[1], v.core[1], v.lift[1], v.oscMean[1], v.hissFast[1], v.ramp[1], v.top[1], &comparator);
        // The pulse that Shape Mod adds to osc 2 gets past Osc Mix: with the mix hard on osc 1, a triangle at
        // Shape Mod 46 to 50 is still there 31 dB under itself, with a pulse's harmonics (Canadian, E Harp,
        // Pulse Train and Pink Synthi, 300-patch play-through; 13 dB more than what the mix alone lets
        // through). Without Shape Mod, and with osc 2 on Pulse, there is no more than the mix's own. Osc 1
        // does not do it.
        const float past2 = 0.039f * comparator * juce::jmax (0.0f, 1.0f - v.mixB);
        v.subWait = v.subHigh ? v.subHold : v.subWait - 1.0f;
        if (v.subHigh)
            v.subOut = v.subLevel;
        else if (v.subWait <= 0.0f)
            v.subOut = juce::jmax (-v.subLevel, v.subOut - v.subFall);
        const float sub = v.subOut;
        // white noise at the raised rate: most of its power lands above the host's band, so it
        // is louder here to keep the audible level the same at every rate
        // The chip's noise falls away above about 60 kHz (two poles). It is out of hearing, but it still
        // loads the resonance loop: with noise all the way up to half the oversampled rate the loop gave
        // way too early, and with resonance up the noise came out 1 dB loud under the cutoff and 1 dB weak
        // on it (CALIBRATE's noise through the filter, 1.63 dB out on average before, 1.44 after).
        // All the voices are fed the same noise, so it adds up like one sound: twice the voices is 6 dB
        // more noise, not 3. On the play-through Cats In Space (four voices in unison) was 5 to 6 dB short
        // of hiss with a noise per voice, and gains 20 points this way; Jungleizer, CR Box and CloudyBass
        // gain 6 to 7.
        float noise = 0.0f;
        if (v.noiseLevel > 0.0f)
        {
            v.noiseTop[0] += noiseCoeff * (sharedNoise[(size_t) i] * v.noiseLevel * noiseScale - v.noiseTop[0]);
            noise = v.noiseTop[1] += noiseCoeff * (v.noiseTop[0] - v.noiseTop[1]);
        }
        v.offset += offsetStep;
        const float in = (o1 * v.mixA + o2 * v.mixB + past2 + v.offset + sub + noise) * 0.35f;

        // Low-pass ladder (zero-delay feedback; see the filter's laws at the top of this file)
        v.g += gStep;
        float g = fm ? juce::jlimit (0.0005f, 3.0f, v.g * v.cutMul) : v.g;
        // Osc 1 pushes the cutoff the other way up: the filter opens on the low half of the
        // wave (measured, round 3: with a saw as the source the other polarity came out 10 dB
        // too dark; a plain triangle cannot tell the two apart).
        if (v.audioMod > 0.0f)
        {
            // What reaches the cutoff is the output of osc 1's wave shaper, without the pulse, and
            // at full bandwidth. With osc 1 on Pulse, whose shaper is not heard, that is the
            // triangle: on the 14 play-through patches with Audio Mod and a pulse, the triangle
            // scores 7 points over the pulse as the source and 2 over the saw (Trem Pad 29 to 68,
            // Housings 53 to 71). With the saw and Saw + Tri it is the wave without its pulse (11
            // patches, 0.7 better, Knock Knock 4). First measured on Sitcom Piano's pad layer (rounds 3
            // and 4, 22 Dec), whose osc 1 is a triangle at Shape Mod 99: with the whole wave as
            // the source, held notes came out 14 to 23 dB too strong from harmonic 16 up at
            // amounts of 70 and 127; with the triangle alone they sit within 3 to 5 dB at every
            // amount. Earlier builds hid that excess by smoothing the path (800 Hz, then
            // 1.6 kHz), which also took away the tones the modulation throws off at 1 to 2 kHz on
            // high notes and the top end of both layers on Tim's passages.
            const int wave = l.oscShape[0] == 4 ? 3 : l.oscShape[0];
            const float src = oscillator (wave, v.phase[0], inc0, 0.0f, v.core[0], wave == l.oscShape[0] ? v.lift[0] : 0.0f, wave == l.oscShape[0] ? v.oscMean[0] : waveMean (wave, v.core[0], 0.0f), v.hissFast[0], v.ramp[0], v.top[0]);
            // The shaper is wired straight to the cutoff, so its average counts too. The ramp shrinks as
            // the pitch goes up (coreSize), which lowers the saw's average and opens the filter, and
            // raises the triangle's and shuts it. With osc 1 three octaves up and Audio Mod at 127 the
            // ringing filter came out up to 4 semitones low (Atonal Bells: 70 to 83 points), with a
            // triangle four octaves up it came out 3 high (Metal Danse: 75 to 79). Where the ramp is a little
            // tall, between the Cs, the Rev2's filter does not move (Gamelan Ensemble, AnabeIle).
            // The lower limit is far under any cutoff the knobs can set. It used to be 30 Hz,
            // which froze the modulation whenever the filter was nearly shut: on short pad notes
            // the tones at osc 1 minus osc 2 came out 21 dB short.
            // The push levels off towards 1.4 times the knob's own cutoff either way (a tanh): with it in a
            // straight line, Audio Mod at 127 opened the filter 2 dB too far on a saw and up to 6 on a
            // triangle (rounds 2 and 3), and Housings, Bronto Bass and Trem Pad lost 1 to 4 points.
            // Osc 1 off: the shaper rests at the bottom of its swing and so holds the filter open, by 8
            // semitones with Audio Mod at 52 (Tangerillo Arp) and 11 at 127 (Robert Rock, 300-patch play-through).
            const float source = l.oscShape[0] == 0 ? -0.9f : src + v.audioModLean;
            const float push = -source * v.audioModDepth * (1.0f / 1.4f), push2 = push * push;
            g = juce::jlimit (0.00001f, 3.0f, g * juce::jmax (0.02f, 1.0f + 1.4f * juce::jlimit (-1.0f, 1.0f, push * (27.0f + push2) / (27.0f + 9.0f * push2))));
        }
        const float a = 1.0f / (1.0f + g), G = g * a;
        const float S = fourPole ? a * (G * G * G * v.s[0] + G * G * v.s[1] + G * v.s[2] + v.s[3])
                                 : a * (G * v.s[0] + v.s[1]);
        const float feedbackGain = fourPole ? G * G * G * G : G * G;
        float x = in;
        if (v.k > 0.0f)
        {
            const float across = 1.0f / (1.0f + v.k * feedbackGain);
            const float share = (fourPole ? inputShare4 : inputShare2) * in;
            float y = ((in + v.k * share) * feedbackGain + S) * across;
            for (int it = 0; it < 2; ++it)
            {
                x = in + v.k * resoLimit * (resoClip ((share - y) / resoLimit + resoOffset) - resoClipRest);
                y += (x * feedbackGain + S - y) * across;
            }
            x = in + v.k * resoLimit * (resoClip ((share - y) / resoLimit + resoOffset) - resoClipRest);
        }
        const int stages = fourPole ? 4 : 2;
        float tap[5] = { x };
        for (int st = 0; st < stages; ++st)
        {
            const float vv = stageClip ((x - v.s[st]) * stageDrive) * (G / stageDrive);
            x = vv + v.s[st];
            v.s[st] = x + vv;
            tap[st + 1] = x;
        }
        // Worked out in steps, each stage goes silent at half the oversampled rate, where the chip's own
        // has only fallen to the cutoff over that frequency, so slopes came out 0.3 dB a stage too deep at 10 kHz
        // and 0.9 at 16 kHz. The output is read as if each stage let that much of its input past (eps),
        // which puts it right at any cutoff. In 2-pole mode the same amount is taken away instead: the size
        // is the same, and the part that lands on the leak below adds to it rather than eating it.
        // It fades out with the cutoff above 12 kHz: with the filter open the plain stages are bright enough.
        // The resonance loop keeps the plain stages, whose tuning is measured. Noise through the 4-pole
        // filter was 1 to 3 dB short over 10 kHz and is now within 0.5.
        const float angle = g < 1.0f ? g / (1.0f + 0.28f * g * g) : 1.5707963f - g / (g * g + 0.28f);     // arc tangent
        const float ratio = 0.63661977f * angle;
        const float eps = (fourPole ? 1.0f : -1.0f) * juce::jlimit (0.0f, 1.0f, 1.5f - 2.0f * ratio) * ratio / std::sqrt (1.0f + ratio * ratio), keep = 1.0f - eps;
        const float stage1 = keep * tap[1] + eps * tap[0];
        x = fourPole ? keep * keep * (keep * keep * tap[4] + 4.0f * keep * eps * tap[3] + 6.0f * eps * eps * tap[2]) + eps * eps * eps * (4.0f * keep * tap[1] + eps * tap[0])
                     : keep * keep * tap[2] + eps * (2.0f * keep * tap[1] + eps * tap[0]);
        // The Rev2's filter never shuts completely: a little of its first stage reaches the output,
        // upside down. Past about 35 dB down the slope therefore eases from 24 (or 12) dB an octave
        // to 6, and the patch's noise and the oscillators' top end ride on every note, through the
        // amp envelope. Measured from CALIBRATE's noise-through-the-filter test at every cutoff
        // (December 2026): 0.8% in 4-pole mode, 2% in 2-pole. With no leak the 4-pole response
        // was 17 dB out on average over cutoffs 30 to 120; the other way up it has a notch the Rev2 does not.
        // It was 3% in 2-pole mode until v0.6.42, 2 to 3 dB too loud from 35 dB down at cutoffs under 80;
        // the right way up fits the noise as well, but costs 17 of the factory patches 1 to 3 points. Both
        // modes now stay within 1 dB down to 45 dB under the top at cutoffs 42 to 126.
        x -= v.leak * stage1;
        // Both oscillators' ramps also reach the amplifier directly, round the mixer and the
        // filter: faint (65 dB under a full-level saw), but with the filter nearly shut it is all
        // there is above the note, a buzz at every harmonic of the oscillator out to 12 kHz and
        // beyond that rides the amp envelope. Measured on Sitcom Piano (EXTRA TESTS, 22 Dec).
        // Oscillator 2, on the main layer: the same strength at 261 Hz and at 2.1 kHz (so not the
        // pitch-dependent ramp size the waves are cut from), within 2 dB whether the mix knob is
        // at 0, 46 or 127, and there in the plain test patch with a closed filter, where
        // oscillator 2 is switched off but still runs. Oscillator 1, on the pad layer alone
        // (notes of 160 to 500 ms, and Tim's bounce of that layer): a 1/k series on its own
        // harmonics, the same at every hold time, a little stronger than oscillator 2's. On the
        // pad layer it sits a fifth above the key, which is the "other notes" ringing from 2 kHz
        // up. (An earlier reading that oscillator 1 does not leak came from the main layer, where
        // it is two octaves under oscillator 2 and so 12 dB lower at any one frequency.)
        // An oscillator that is switched off does not bleed: with both shapes off (noise only,
        // CALIBRATE and round 5) the Rev2 shows no line at the oscillators' pitch, 40 dB under
        // where this would put it. (The plain-patch reading above had oscillator 1 playing a
        // saw at the same pitch, so that was probably oscillator 1's own bleed.)
        // A plain saw bleeds less than Sitcom Piano's triangles: through a 4-pole filter shut
        // to 3 to 13 Hz (round 5) the Rev2's floor is the same 1/k series, 6.5 dB lower at
        // every harmonic from the first to the fortieth. The other shapes are not measured
        // alone and keep the triangle's strength.
        // A ramp that modulation has pushed up until it shrinks (see coreSize) bleeds that much less: with
        // osc 1 eight octaves up VeloPluckster was 10 dB too bright over 4 kHz with its filter nearly shut.
        if (l.oscShape[1] != 0)
            x += 0.35f * (l.oscShape[1] == 1 ? 4.6e-4f : 7.5e-4f) * juce::jmin (1.0f, v.core[1] * v.fmCore[1]) * (2.0f * v.phase[1] - 1.0f - polyBlep (v.phase[1], inc1));
        if (l.oscShape[0] != 0)
            x += 0.35f * (l.oscShape[0] == 1 ? 4.6e-4f : 9.7e-4f) * juce::jmin (1.0f, v.core[0] * v.fmCore[0]) * (2.0f * v.phase[0] - 1.0f - polyBlep (v.phase[0], inc0));
        // No steady offset reaches the VCA on the Rev2. The filter makes one when Audio Mod rectifies
        // osc 1, and so does osc sync, which cuts the wave short and leaves it off centre. Let through,
        // it thumps with every note, at up to the note's own level: after a fast release the Rev2 is
        // 20 to 25 dB quieter under 60 Hz than the soft synth was on such patches (For Bernie W,
        // DigLeads, PerkyVeloOrgan). The kicks of updateVoice are measured as they come out, so they pass.
        const float kick = 0.35f * v.offset * (1.0f + v.k * (fourPole ? inputShare4 : inputShare2)) / (1.0f + v.k);
        v.dcHeld += voiceDcCoeff * (x - kick - v.dcHeld);
        x -= v.dcHeld;
        // Of the voice's own offsets (see filterOffset) only their moves get through.
        v.voiceDc += voiceDcStep;
        v.voiceDcHeld += voiceDcCoeff * (v.voiceDc - v.voiceDcHeld);
        x += v.voiceDc - v.voiceDcHeld;
        v.lastOut = x * (1.0f / 0.35f);
        if (i < 2048) auAcc[v.layer][i] += v.lastOut * (v.gain + gainStep);

        v.gain += gainStep;
        // 1.17: the soft synth came out 1.4 dB below the Rev2 in the CALIBRATE recordings
        // (Tim's unit and interface gain, December 2026).
        const float out = (x + ampOffset) * v.gain * 1.17f * (1.0f + v.gainSlow + v.gainFast[1]);
        left[i] += out * v.panL;
        right[i] += out * v.panR;
    }

    if (! std::isfinite (v.s[0] + v.s[1] + v.s[2] + v.s[3]))
        v.s[0] = v.s[1] = v.s[2] = v.s[3] = 0.0f;
}

void Rev2Engine::updateEffects()
{
    for (int layer = 0; layer < 2; ++layer)
    {
        const auto& l = layers[layer];
        const auto& p = players[layer];
        if (p.numKeys > 0)
        {
            int lowest = 127;
            for (int i = 0; i < p.numKeys; ++i)
                lowest = juce::jmin (lowest, p.keyNote[i]);
            lowestHz[layer] = 440.0f * std::pow (2.0f, ((float) lowest - 69.0f) / 12.0f);
        }
        Rev2Effects::Settings s;
        s.on = hasProgram && l.fxOn;
        s.type = l.fxType;
        s.sync = l.fxSync;
        s.divide = l.fxDiv;
        // Measured with DC in the mod matrix on a delay: all three move one knob step per step of
        // amount. FX Mix moves only the effect's own share, not the dry sound, and downwards it
        // stops at a third of the knob.
        s.mix = (float) l.fxMix;
        s.wet = juce::jlimit ((float) l.fxMix / 3.0f, 127.0f, (float) l.fxMix + fxMod[layer][0] * 127.0f);
        s.p1 = juce::jlimit (0.0f, 255.0f, (float) l.fxP1 + fxMod[layer][1] * 127.0f);
        s.p2 = juce::jlimit (0.0f, 127.0f, (float) l.fxP2 + fxMod[layer][2] * 127.0f);
        s.bpm = hostBpm > 0.0 ? hostBpm : (double) l.bpm;
        s.lowestNoteHz = lowestHz[layer];
        effects[layer].set (s);
    }
}

void Rev2Engine::render (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int numSamples)
{
    if (buffer.getNumChannels() < 2 || oversampler[0] == nullptr)
        return;
    auto* left = buffer.getWritePointer (0);
    auto* right = buffer.getWritePointer (1);

    // The control rate tick carries over from block to block, so envelopes, LFOs and the
    // sequencer clock keep exact time whatever the host's block size. MIDI lands on its own
    // sample: the audio is split at every event.
    auto event = midi.cbegin();
    for (int chunkStart = 0; chunkStart < numSamples; chunkStart += osChunk)
    {
        const int chunk = juce::jmin (osChunk, numSamples - chunkStart);
        const int buses = layerMode == 0 ? 1 : 2;
        float* upL[2] = {};
        float* upR[2] = {};
        for (int bus = 0; bus < buses; ++bus)
        {
            hostChunk[bus].clear();
            juce::dsp::AudioBlock<float> hostBlock (hostChunk[bus].getArrayOfWritePointers(), 2, (size_t) chunk);
            auto up = oversampler[bus]->processSamplesUp (hostBlock);
            up.clear();
            upL[bus] = up.getChannelPointer (0);
            upR[bus] = up.getChannelPointer (1);
        }
        updateEffects();
        {
            const float keep = std::exp (-(float) chunk / (0.70f * (float) sr));
            for (auto& h : subHang)
                h *= keep;
        }

        for (int pos = 0; pos < chunk;)
        {
            const int abs = chunkStart + pos;
            for (; event != midi.cend() && (*event).samplePosition <= abs; ++event)
                handleMidi ((*event).getMessage());
            int n = juce::jmin (tick - tickPos, chunk - pos);
            if (event != midi.cend())
                n = juce::jmin (n, (*event).samplePosition - abs);
            n = juce::jmax (1, n);

            for (int i = 0; i < osFactor * n; ++i)
                sharedNoise[(size_t) i] = noiseRandom.nextFloat() * 2.0f - 1.0f;

            const bool control = tickPos == 0;
            if (control)
            {
                advancePlayers (tick);
                if (layers[0].drones || (layerMode != 0 && layers[1].drones))
                    startDrones();
            }
            for (auto& v : voices)
            {
                if (! v.active)
                {
                    if (&v - voices >= polyphony)
                        continue;
                    if (control)
                    {
                        v.layer = layerMode == 0 || &v - voices < polyphony / 2 ? 0 : 1;
                        if (v.settle <= 0)
                            runLfos (v, (float) tick / (float) sr);
                        else
                        {
                            runSilentOscillators (v);
                            updateVoice (v, true);
                            v.gain = v.gainTarget = 0.0f;
                        }
                    }
                    if (v.settle > 0)
                    {
                        float unheard[2][4 * tick];
                        renderVoice (v, unheard[0], unheard[1], osFactor * n, osFactor * (tick - tickPos));
                        v.settle -= n;
                        v.idleFrom = sampleTime + n;
                    }
                    continue;
                }
                if (control)
                    updateVoice (v);
                if (v.active)
                {
                    const int bus = buses == 1 ? 0 : v.layer;
                    renderVoice (v, upL[bus] + osFactor * pos, upR[bus] + osFactor * pos, osFactor * n, osFactor * (tick - tickPos));
                }
            }
            // Hand what each layer's voices put out in this stretch to the Audio Out mod source.
            auDelay = osFactor * tick;
            for (int ly = 0; ly < 2; ++ly)
            {
                const int m = juce::jmin (2048, osFactor * n);
                for (int j = 0; j < m; ++j)
                {
                    auRing[ly][(auBase + j) & 8191] = auAcc[ly][j];
                    auAcc[ly][j] = 0.0f;
                }
            }
            auBase = (auBase + osFactor * n) & 8191;
            tickPos = (tickPos + n) % tick;
            pos += n;
            sampleTime += n;
        }
        std::memset (left + chunkStart, 0, sizeof (float) * (size_t) chunk);
        std::memset (right + chunkStart, 0, sizeof (float) * (size_t) chunk);
        for (int bus = 0; bus < buses; ++bus)
        {
            // Ring mod, distortion and the high-pass run up here, the other effects after the
            // voices are back at the host rate.
            // The output's coupling: two high-passes of 135 ms (1.2 Hz). Read off what is left under
            // 60 Hz after a fast release on ten factory patches: it falls through zero after 120 to
            // 180 ms and is a seventh of the way out on the other side at 300 ms.
            for (int i = 0, m = osFactor * chunk; i < m; ++i)
            {
                for (int stage = 0; stage < 2; ++stage)
                {
                    auto* held = dcState[bus][stage];
                    held[0] += dcCoeff * (upL[bus][i] - held[0]);
                    held[1] += dcCoeff * (upR[bus][i] - held[1]);
                    upL[bus][i] -= held[0];
                    upR[bus][i] -= held[1];
                }
            }
            if (! juce::exactlyEqual (sideLean, 1.0f))
                for (int i = 0; i < osFactor * chunk; ++i)
                {
                    upL[bus][i] *= sideLean;
                    upR[bus][i] /= sideLean;
                }
            effects[bus].processOversampled (upL[bus], upR[bus], osFactor * chunk);
            juce::dsp::AudioBlock<float> hostBlock (hostChunk[bus].getArrayOfWritePointers(), 2, (size_t) chunk);
            oversampler[bus]->processSamplesDown (hostBlock);
            float* busL = hostChunk[bus].getWritePointer (0);
            float* busR = hostChunk[bus].getWritePointer (1);
            effects[bus].processHost (busL, busR, chunk);
            for (int i = 0; i < chunk; ++i)
            {
                left[chunkStart + i] += busL[i];
                right[chunkStart + i] += busR[i];
            }
        }
    }
    for (; event != midi.cend(); ++event)
        handleMidi ((*event).getMessage());

    for (int i = 0; i < numSamples; ++i)
    {
        // Headroom: a four-note chord on a typical factory program peaks near -10 dB, and
        // only the very loudest programs reach the soft limit.
        left[i] = std::tanh (left[i] * 0.3056f);
        right[i] = std::tanh (right[i] * 0.3056f);
    }

    // The Rev2's idle noise, as recorded between the notes of the CALIBRATE run (December 2026):
    // about -92 dBFS, level per octave from 31 Hz to 16 kHz -110 -111 -114 -115 -116 -116 -114
    // -112 -108 -100 dB, the two sides two-thirds alike. It followed the Rev2's volume knob in
    // later runs, so it is the synth's own floor and not the interface's. Built from pink,
    // white, high-passed white and a little rumble, which fits those levels within 1.5 dB.
    if (noiseFloorGain > 0.0f)
    {
        const float shared = 0.806f * noiseFloorGain, own = 0.592f * noiseFloorGain;
        for (int i = 0; i < numSamples; ++i)
        {
            float out[3];
            for (int c = 0; c < 3; ++c)
            {
                auto& f = floorNoise[c];
                const float w = floorRandom.nextFloat() * 2.0f - 1.0f;      // pink
                f.pink[0] = 0.99886f * f.pink[0] + w * 0.0555179f;
                f.pink[1] = 0.99332f * f.pink[1] + w * 0.0750759f;
                f.pink[2] = 0.96900f * f.pink[2] + w * 0.1538520f;
                f.pink[3] = 0.86650f * f.pink[3] + w * 0.3104856f;
                f.pink[4] = 0.55000f * f.pink[4] + w * 0.5329522f;
                f.pink[5] = -0.7616f * f.pink[5] - w * 0.0168980f;
                const float pink = f.pink[0] + f.pink[1] + f.pink[2] + f.pink[3] + f.pink[4] + f.pink[5] + f.pink[6] + w * 0.5362f;
                f.pink[6] = w * 0.115926f;
                const float white = floorRandom.nextFloat() * 2.0f - 1.0f;
                const float h = floorRandom.nextFloat() * 2.0f - 1.0f;      // high-passed white
                f.lp = floorHpCoeff * f.lp + (1.0f - floorHpCoeff) * h;
                const float b = floorRandom.nextFloat() * 2.0f - 1.0f;      // rumble
                f.brown = floorBrownCoeff * f.brown + (1.0f - floorBrownCoeff) * b;
                out[c] = 2.46e-6f * pink + floorWhiteScale * (7.68e-6f * white + 4.07e-5f * (h - f.lp))
                       + 3.0e-4f / floorWhiteScale * f.brown;
            }
            left[i] += shared * out[0] + own * out[1];
            right[i] += shared * out[0] + own * out[2];
        }
    }
}
