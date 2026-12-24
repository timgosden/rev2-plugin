#include "Rev2Effects.h"
#include <cmath>

namespace
{
    constexpr float pi = 3.14159265358979f;

    inline float coefFor (double seconds, double rate) { return (float) (1.0 - std::exp (-1.0 / (seconds * rate))); }
    inline float lowPassCoef (float hz, double rate)   { return (float) (1.0 - std::exp (-2.0 * 3.14159265358979 * (double) hz / rate)); }
}

//==============================================================================
// Knob laws. Where it says "measured", the numbers come from CALIBRATE recordings of a Rev2
// (December 2026). The rest are estimates, apart from what the user's guide states (the clock
// sync table and its halving).
namespace
{
    // Straight-line interpolation in a table with equal steps along the knob.
    template <size_t N>
    float fromTable (const float (&table)[N], float position01)
    {
        const float x = juce::jlimit (0.0f, 1.0f, position01) * (float) (N - 1);
        const int i = juce::jmin ((int) x, (int) N - 2);
        return table[i] + (x - (float) i) * (table[i + 1] - table[i]);
    }
}

// Measured on all three delays, the reverb, the ring mod and the distortion: up to half way the
// knob brings the effect in under a full dry signal, and from there it takes the dry signal out
// under a full effect. The dry signal is almost gone by 112.
float Rev2Effects::mixWet (float mix01)   { return juce::jmin (1.0f, mix01 * (127.0f / 64.0f)); }
float Rev2Effects::mixDry (float mix01)
{
    static const float table[] = { 1.0f, 0.94f, 0.6f, 0.032f, 0.0f };   // at 64, 80, 96, 112, 127
    const float x = mix01 * 127.0f;
    return x <= 64.0f ? 1.0f : fromTable (table, (x - 64.0f) / 63.0f);
}

float Rev2Effects::delaySeconds (float p1, int delayType)
{
    // Measured, to 0.02 ms: straight lines. Mono runs to 1.45 s, stereo to half that, and the
    // bucket-brigade one from 0.19 s to 1.49 s.
    if (delayType == 2) return 0.00051f + 0.0028434f * p1;
    if (delayType == 3) return 0.1861f + 0.005099f * p1;
    return 0.00101f + 0.005687f * p1;
}

float Rev2Effects::syncedDelaySeconds (int divide, double bpm)
{
    // The guide's note values from the short end (see "fxdiv" in Rev2Params.cpp): 16th, 16th dot,
    // 8th triplet, 8th, 8th dot, quarter triplet, quarter, quarter dot, half, half dot, whole.
    // Measured at 3: an 8th note at 60, 90, 120, 150 and 240 BPM.
    static const float beats[] = { 0.25f, 0.375f, 1.0f / 3.0f, 0.5f, 0.75f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f };
    float seconds = beats[juce::jlimit (0, 10, divide)] * 60.0f / (float) juce::jlimit (30.0, 250.0, bpm);
    while (seconds > 1.0f)
        seconds *= 0.5f;                       // guide: halved until it fits in one second
    return seconds;
}

// Measured: straight line, 0.51 Hz at 32 to 3.286 Hz at 224, flat above.
float Rev2Effects::chorusHz (float p1)           { return 0.0458f + 0.014465f * juce::jlimit (0.0f, 224.0f, p1); }
// Measured on every rate step of the three phasers and two flangers, to 0.2%: straight lines up to
// 7.3 Hz and 11 Hz.
float Rev2Effects::phaserHz (float p1)           { return 0.0458f + 0.028557f * juce::jlimit (0.0f, 255.0f, p1); }
float Rev2Effects::flangerHz (float p1)          { return 0.0157f + 0.04319f * juce::jlimit (0.0f, 255.0f, p1); }

// Measured decay times (to -60 dB) at knob 0, 32, 64 ... 255.
float Rev2Effects::reverbSeconds (float p1)
{
    static const float table[] = { 0.32f, 0.523f, 0.62f, 0.76f, 1.025f, 1.387f, 1.89f, 2.92f, 5.5f };
    return fromTable (table, p1 / 255.0f);
}

// Measured: colour tilts the reverb. Below the middle it closes a one-pole low-pass on it (32 reads
// 4 kHz, 0 bottoms out at 90 Hz), above the middle a one-pole low cut opens instead: 96 cuts under
// 2.35 kHz and 127 under 5 kHz.
float Rev2Effects::reverbTopCoef (float p2)     { return juce::jlimit (0.0117f, 1.0f, std::pow (juce::jmax (0.0f, p2) / 64.0f, 1.32f)); }
float Rev2Effects::reverbLowCutCoef (float p2)  { return juce::jlimit (0.0f, 0.5f, (p2 - 64.0f) / 128.0f); }

// Measured, every 15 steps of the knob: the slope through the clipper in dB, read off the wet cycle
// against the dry one, and the level it clips at. (One voice only starts to clip at about 170, so
// the clipping level below 165 is my guess. The slope from 240 up is carried on in a straight line.)
float Rev2Effects::distortionGainDb (float p1)
{
    static const float table[] = { -7.1f, -8.3f, -9.2f, -7.8f, -6.4f, -5.0f, -4.1f, -3.6f, -2.0f, -0.3f, 1.9f, 6.4f, 11.9f, 17.5f, 23.8f, 29.5f, 34.0f, 38.0f };
    return fromTable (table, p1 / 255.0f);
}

float Rev2Effects::distortionCeiling (float p1)
{
    static const float table[] = { 0.700f, 0.572f, 0.487f, 0.440f, 0.4155f, 0.4055f, 0.4018f };
    return fromTable (table, (p1 - 165.0f) / 90.0f);
}

// Measured with noise: the tone low-pass at 0, 16, 32 ... 127.
float Rev2Effects::distortionToneHz (float p2)
{
    static const float table[] = { 350.0f, 1200.0f, 3000.0f, 5500.0f, 8000.0f, 12000.0f, 16000.0f, 20000.0f, 20000.0f };
    return fromTable (table, p2 / 127.0f);
}

// Measured with noise at every 15 steps and five resonances.
float Rev2Effects::highPassHz (float p1)         { return 8.0f + 1.236f * std::pow (juce::jmax (0.0f, p1), 1.5f); }
float Rev2Effects::highPassQ (float p2)          { return 0.79f + 0.0395f * juce::jlimit (0.0f, 127.0f, p2); }

// Measured to a tenth of a hertz: without tracking the two sides have a sine each, 1 to 1,020 Hz on
// the left and 2 to 2,000 Hz on the right, in a straight line. With tracking (any setting but 0)
// both sides follow the note, at its frequency times knob x 8 / 255.
float Rev2Effects::ringHz (float p1, bool track, float lowestNoteHz, bool right)
{
    if (! track)
        return right ? 2.45f + 7.8331f * p1 : 1.15f + 3.9951f * p1;
    return juce::jlimit (0.0f, 12000.0f, lowestNoteHz * p1 / 31.9f);
}

//==============================================================================
void Rev2Effects::Delay::setSize (int samples)
{
    int n = 16;
    while (n < samples + 8)
        n <<= 1;
    data.assign ((size_t) n, 0.0f);
    mask = n - 1;
    write = 0;
}

void Rev2Effects::Delay::clear()
{
    std::fill (data.begin(), data.end(), 0.0f);
}

float Rev2Effects::Delay::read (float delay) const
{
    // Third-order Hermite between the stored samples.
    const float pos = (float) write - delay;
    const float fl = std::floor (pos);
    const float f = pos - fl;
    const int i = (int) fl;
    const float ym = data[(size_t) ((i - 1) & mask)], y0 = data[(size_t) (i & mask)];
    const float y1 = data[(size_t) ((i + 1) & mask)], y2 = data[(size_t) ((i + 2) & mask)];
    const float c1 = 0.5f * (y1 - ym);
    const float c2 = ym - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
    const float c3 = 0.5f * (y2 - ym) + 1.5f * (y0 - y1);
    return ((c3 * f + c2) * f + c1) * f + y0;
}

//==============================================================================
void Rev2Effects::prepare (double hostRate, int oversampling)
{
    sr = hostRate;
    osr = hostRate * oversampling;
    mixCoef = coefFor (0.004, sr);
    mixCoefOs = coefFor (0.004, osr);
    inFadeCoef = coefFor (0.008, sr);
    clipUp = std::make_unique<juce::dsp::Oversampling<float>> (2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
    clipUp->initProcessing ((size_t) clipBlock);
    clipBuffer.setSize (2, clipBlock);

    for (auto& l : line)
        l.setSize ((int) (sr * 1.55) + 16);
    lateBy = juce::roundToInt (0.001988 * osr);
    for (auto& l : lateLine)
        l.setSize (lateBy + 16);
    for (auto& l : dryLine)
        l.setSize ((int) (0.002 * sr) + 16);

    // Reverb: eight delay lines of mutually prime lengths (41 to 93 ms), two chains of four
    // all-pass diffusers and a short pre-delay.
    static const int lengths[numLines] = { 1973, 2377, 2749, 3089, 3433, 3767, 4111, 4463 };
    static const int diffuse[2][numDiffusers] = { { 113, 337, 199, 421 }, { 127, 311, 211, 409 } };
    const double scale = sr / 48000.0;
    for (int i = 0; i < numLines; ++i)
    {
        fdnLength[i] = (float) (lengths[i] * scale);
        fdn[i].setSize ((int) fdnLength[i] + 64);
    }
    for (int c = 0; c < 2; ++c)
    {
        for (int d = 0; d < numDiffusers; ++d)
        {
            diffuserLength[c][d] = (float) std::floor (diffuse[c][d] * scale);
            diffuser[c][d].setSize ((int) diffuserLength[c][d] + 8);
        }
        preDelay[c].setSize ((int) (0.02 * sr));
        earlyLine[c].setSize ((int) (0.14 * sr) + 8);
        // Early echoes, about one every 4 ms from 17 to 105 ms, at uneven times and random signs, each a
        // little weaker than the last because the tail comes in under them. Measured: the right side's
        // first echo is 12 ms behind the left's.
        juce::Random draw (0x72766231 + c);
        for (int t = 0; t < numEarly; ++t)
        {
            earlyTap[c][t] = (int) (sr * 0.001 * (17.0 + 12.0 * c + (88.0 - 12.0 * c) * (t + 0.15 + 0.7 * draw.nextDouble()) / numEarly));
            earlyGain[c][t] = (draw.nextBool() ? 1.0f : -1.0f) * (c == 0 ? 0.102f : 0.087f) * (1.35f - 0.8f * (float) t / (float) numEarly);
        }
    }
    reset();
}

void Rev2Effects::clearState()
{
    for (auto& l : line) l.clear();
    for (auto& l : lateLine) l.clear();
    for (auto& l : dryLine) l.clear();
    sweepHz = -1.0f;
    for (int c = 0; c < 2; ++c)
    {
        loopLp[c].z = loopLp2[c].z = loopHp[c].z = wetLp[c].z = wetLow[c].z = crossLp[c].z = 0.0f;
        phaserPart[c] = topIn[c] = topOut[c] = 0.0f;
        for (auto& s : phaserBack[c]) s = 0.0f;
        for (auto& s : ap[c]) s = 0.0f;
        for (auto& d : diffuser[c]) d.clear();
        for (auto& h : topHist[c]) h = 0.0f;
        preDelay[c].clear();
        earlyLine[c].clear();
        distLast[c] = distLastF[c] = 0.0;
        distDc[c].z = distTone[c].z = 0.0f;
        svf1[c] = svf2[c] = 0.0f;
    }
    for (int i = 0; i < numLines; ++i)
    {
        fdn[i].clear();
        fdnDamp[i].z = fdnDc[i].z = 0.0f;
    }
    if (clipUp != nullptr)
        clipUp->reset();
    lfoPhase = type == 4 || type == 7 ? 0.5f : 0.0f;
    inFade = dryLate = 0.0f;
    dryFill = 0;
    reverbPhase = 0.0f;
    ringPhase = 0.15;     // (not nought: with the knob at 0 and tracking on, the carrier stands still)
    ringPhaseR = 0.2;
    controlCount = 0;
    reverbTimeSet = -1.0f;
    primed = false;
}

// Measured: loading a patch starts the effects' own LFO again, the phasers' at the bottom of the
// sweep, the flangers' half way up it, the chorus's half a cycle in. Phaser Mst starts from the
// top; from one patch with it to the next the Rev2's only waits and then carries on, which the
// test tool leaves out.
void Rev2Effects::restartLfo (float holdSeconds)
{
    lfoPhase = target.type == 4 || target.type == 7 ? 0.5f : 0.0f;
    lfoHold = holdSeconds;
}

void Rev2Effects::reset()
{
    clearState();
    type = 0;
    mix = wet = 0.0f;
}

void Rev2Effects::set (const Settings& s)
{
    target = s;
    if (! target.on || target.type < 1 || target.type > 13)
        target.type = 0;
}

// Moves to a newly chosen effect once the old one has faded out. Returns true when this stage
// has work to do.
bool Rev2Effects::advanceType (bool oversampledStage)
{
    if (type != target.type && (type == 0 || (juce::jmax (mix, wet) < 0.0005f && dryLate < 0.0005f)))
    {
        type = target.type;
        clearState();
        mix = wet = 0.0f;
    }
    return oversampledStage ? isOversampledType (type) : isHostType (type);
}

void Rev2Effects::processOversampled (float* left, float* right, int n)
{
    if (! advanceType (true))
        return;
    switch (type)
    {
        case 11: ringBlock (left, right, n); break;
        case 12: distortionBlock (left, right, n); break;
        default: highPassBlock (left, right, n); break;
    }
}

void Rev2Effects::processHost (float* left, float* right, int n)
{
    if (! advanceType (false))
        return;
    switch (type)
    {
        case 1: case 2: case 3: delayBlock (left, right, n); break;
        case 4:                 chorusBlock (left, right, n); break;
        case 5: case 6: case 7: phaserBlock (left, right, n); break;
        case 8: case 9:         flangerBlock (left, right, n); break;
        default:                reverbBlock (left, right, n); break;
    }
}

// Every block starts the same way: where the mix is heading, and the two working values.
#define REV2_FX_FADE_IN  inFade = inFade > 0.9999f ? 1.0f : inFade + inFadeCoef * (1.0f - inFade);
#define REV2_FX_BEGIN(valueA, valueB)                                                       \
    const float mixTarget = type == target.type ? juce::jlimit (0.0f, 1.0f, target.mix / 127.0f) : 0.0f; \
    const float wetTarget = type == target.type ? juce::jlimit (0.0f, 1.0f, (target.wet < 0.0f ? target.mix : target.wet) / 127.0f) : 0.0f; \
    const float targetA = (valueA), targetB = (valueB);                                     \
    if (! primed) { a = targetA; b = targetB; primed = true; }

//==============================================================================
void Rev2Effects::delayBlock (float* l, float* r, int n)
{
    // Measured on all three (the raw recordings, echo by echo): the effect answers 1.95 ms late on
    // top of its delay time, comes back at 0.9 of the dry level, and feeds back knob / 128.
    REV2_FX_BEGIN (juce::jmax (0.0005f, target.sync ? syncedDelaySeconds (target.divide, target.bpm) : delaySeconds (target.p1, type)) * (float) sr,
                   juce::jmin (127.0f, target.p2) / 128.0f)
    const bool bbd = type == 3, stereo = type == 2;
    // Delay time glides to a new setting, which bends the pitch of the repeats as a tape or
    // bucket-brigade delay does. The bucket-brigade one is slower about it.
    const float timeCoef = coefFor (bbd ? 0.12 : 0.05, sr), paramCoef = coefFor (0.01, sr);
    const float late = 0.00195f * (float) sr;
    const float lpCoef = lowPassCoef (9500.0f, sr), topCoef = lowPassCoef (15000.0f, sr);
    constexpr float level = 0.9f;

    for (int i = 0; i < n; ++i)
    {
        a += timeCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        wet += mixCoef * (wetTarget - wet);
        const float wetG = level * mixWet (wet), dryG = mixDry (mix);
        const float loop = juce::jmax (3.0f, a);
        REV2_FX_FADE_IN
        float wetL, wetR;
        if (stereo)
        {
            // The sides cross on every pass: left's first echo comes out on the right, its
            // second on the left, and so on.
            const float back0 = line[1].read (loop), back1 = line[0].read (loop);
            wetL = line[1].read (a + late);
            wetR = line[0].read (a + late);
            line[0].push (inFade * l[i] + b * back0);
            line[1].push (inFade * r[i] + b * back1);
        }
        else
        {
            float back = line[0].read (loop), d = line[0].read (a + late);
            if (bbd)
            {
                // The bucket-brigade line loses some top on every pass and turns the repeats
                // over: every second one comes back upside down. It rounds loud repeats off.
                d = wetLp[0].lp (d, lpCoef);
                back = -4.0f * std::tanh (0.25f * loopLp[0].lp (back, lpCoef));
            }
            line[0].push (inFade * 0.5f * (l[i] + r[i]) + b * back);
            wetL = wetR = d;
        }
        // (the echoes come back a little duller than the dry sound: 1 dB down at 7.5 kHz)
        l[i] = dryG * l[i] + wetG * crossLp[0].lp (wetL, topCoef);
        r[i] = dryG * r[i] + wetG * crossLp[1].lp (wetR, topCoef);
    }
}

void Rev2Effects::chorusBlock (float* l, float* r, int n)
{
    // Taken apart from the noise recordings (half mix: the dry sound is left plus right, the wet one
    // left minus right), where this explains 98% of the wet sound at every rate and depth.
    // Two taps, left's and right's, sweep against each other in a straight-line triangle:
    // 25.2 ms down to 7.8 ms and 48.4 ms down to 31 ms at full depth. Each side then takes the
    // other's tap away from its own, but only above about 400 Hz. That is what makes it wide, and
    // why it all but cancels in mono. The right side comes out one 48 kHz sample late.
    REV2_FX_BEGIN (chorusHz (target.p1), juce::jlimit (0.0f, 127.0f, target.p2))
    const float paramCoef = coefFor (0.02, sr), hpCoef = lowPassCoef (390.0f, sr), shelfCoef = lowPassCoef (120.0f, sr);
    // The Rev2 reads its line at 48 kHz, straight between two samples, which dulls the top
    // (1 dB at 8 kHz, 5 at 16). The second value is the same tap one 48 kHz sample later.
    const float step = (float) (sr / 48000.0);
    const auto tap = [step] (const Delay& d, float ms, float& now, float& after)
    {
        const float at = 48.0f * ms, whole = std::floor (at), f = at - whole;
        const float x0 = d.read (whole * step), x1 = d.read ((whole + 1.0f) * step), x2 = d.read ((whole + 2.0f) * step);
        now = x0 + f * (x1 - x0);
        after = x1 + f * (x2 - x1);
    };

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        wet += mixCoef * (wetTarget - wet);
        const float wetG = mixWet (wet), dryG = mixDry (mix);
        const float up = 1.0f - std::abs (2.0f * lfoPhase - 1.0f), range = 0.17f + 0.13575f * b;
        moveLfo();
        const float t1 = 25.18f - 0.0007f * b - range * up, t2 = 48.37f - 0.0006f * b - range * (1.0f - up);
        REV2_FX_FADE_IN
        line[0].push (inFade * l[i]);
        line[1].push (inFade * r[i]);
        float own1, late1, own2, late2;
        tap (line[0], t1, own1, late1);
        tap (line[1], t2, own2, late2);
        // (the taps lose half a decibel under about 120 Hz)
        const float wetL = 0.69f * (own1 - 0.07f * wetLp[0].lp (own1, shelfCoef)) - 0.485f * (own2 - crossLp[0].lp (own2, hpCoef));
        const float wetR = 0.69f * (late2 - 0.07f * wetLp[1].lp (late2, shelfCoef)) - 0.485f * (late1 - crossLp[1].lp (late1, hpCoef));
        l[i] = dryG * l[i] + wetG * wetL;
        r[i] = dryG * r[i] + wetG * wetR;
    }
}

void Rev2Effects::phaserBlock (float* l, float* r, int n)
{
    // Worked out from the slow sweeps: size and turn of each harmonic of a held triangle, and the
    // noise slice by slice (a tenth to half a decibel on the harmonics, a decibel on the noise).
    // High and Low are one phaser: six equal stages, 222 Hz to 4 kHz in a straight-line triangle,
    //        0.865 fed back on High and 0.44 on Low; the right side comes out 11.6 ms behind the left
    // Mst    three stages together, the others at 2 and 13.5 times their corner and at 390 Hz plus
    //        3.6 times it, nothing fed back; the sweep is curved and then smoothed (92 ms), so a
    //        fast one is a small one, as an optical phaser's is
    // The wet sound is 94 samples behind the dry one, which puts a fine comb over the notches, and on
    // High and Low 4 dB brighter at the top. The feedback takes 1.12 samples to come round.
    REV2_FX_BEGIN (phaserHz (target.p1), juce::jlimit (0.0f, 127.0f, target.p2))
    const bool master = type == 7;
    const float paramCoef = coefFor (0.02, sr), lagCoef = coefFor (0.0922, sr / 8.0);
    const float feedback = type == 5 ? 0.865f : type == 6 ? 0.44f : 0.0f;
    const float step = (float) (sr / 48000.0), lag[2] = { 94.2f * step, (master ? 94.2f : 650.3f) * step };

    const float round = juce::jmax (1.0f, 1.12f * step);
    const int whole = juce::jlimit (1, 7, (int) (round - 0.01f));
    const float part = round - (float) whole, partCoef = (1.0f - part) / (1.0f + part);

    const float zeroTan = std::tan (pi * 3300.0f / (float) sr), poleTan = std::tan (pi * 5250.0f / (float) sr);
    const float topB0 = master ? 0.72f : 0.58f * (poleTan / zeroTan) * (1.0f + zeroTan) / (1.0f + poleTan);
    const float topB1 = master ? 0.0f : 0.58f * (poleTan / zeroTan) * (zeroTan - 1.0f) / (1.0f + poleTan);
    const float topA1 = master ? 0.0f : (poleTan - 1.0f) / (1.0f + poleTan);

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        wet += mixCoef * (wetTarget - wet);
        const float wetG = mixWet (wet), dryG = mixDry (mix);
        const float up = 1.0f - std::abs (2.0f * lfoPhase - 1.0f);        // 0 at the start of a cycle, 1 half way
        moveLfo();
        if ((controlCount++ & 7) == 0)
        {
            float corner[6];
            if (master)
            {
                static const float curve[8] = { 5.580f, 5.878f, 6.492f, 7.029f, 7.484f, 7.909f, 8.253f, 8.495f };   // natural logs of Hz
                const float to = b / 127.0f * std::exp (fromTable (curve, up));
                sweepHz = sweepHz < 0.0f ? to : sweepHz + lagCoef * (to - sweepHz);
                corner[0] = corner[1] = corner[2] = sweepHz;
                corner[3] = 2.03f * sweepHz;
                corner[4] = 13.55f * sweepHz;
                corner[5] = 392.0f + 3.57f * sweepHz;
            }
            else
            {
                sweepHz = 222.0f + (30.5f - 0.0075f * b) * b * up;
                for (float& c : corner) c = sweepHz;
            }
            for (int s = 0; s < 6; ++s)
            {
                const float t = std::tan (pi * juce::jlimit (1.0f, 0.45f * (float) sr, corner[s]) / (float) sr);
                apCoef[s] = (t - 1.0f) / (t + 1.0f);
            }
        }
        REV2_FX_FADE_IN
        float* io[2] = { l + i, r + i };
        for (int c = 0; c < 2; ++c)
        {
            auto& ring = phaserBack[c];                                     // what came out, up to seven samples ago
            const float last = ring[(controlCount - whole) & 7];
            phaserPart[c] = partCoef * (last - phaserPart[c]) + ring[(controlCount - whole - 1) & 7];
            float x = inFade * *io[c] + feedback * phaserPart[c];
            for (int s = 0; s < 6; ++s)
            {
                const float y = apCoef[s] * x + ap[c][s];
                ap[c][s] = x - apCoef[s] * y;
                x = y;
            }
            ring[controlCount & 7] = x;
            const float out = topB0 * x + topB1 * topIn[c] - topA1 * topOut[c];
            topIn[c] = x;
            topOut[c] = out;
            line[c].push (out);
            *io[c] = dryG * *io[c] + wetG * line[c].read (lag[c] + 1.0f);
        }
    }
}

void Rev2Effects::flangerBlock (float* l, float* r, int n)
{
    // Measured: one swept delay a side, 0.08 to 2.8 ms at full depth round a middle of 1.43 ms, on a
    // sine, the right side a sixteenth of a cycle behind the left. The dry sound is held back to
    // the middle, so at half mix the sweep passes through zero. Flanger 1 feeds 0.71 back, upside
    // down on the left and right way up on the right, Flanger 2 the same way but only 0.095. Both
    // take the whole sound down, dry too: by 2.3 dB and 1.7 dB.
    REV2_FX_BEGIN (flangerHz (target.p1), juce::jlimit (0.0f, 127.0f, target.p2))
    const float paramCoef = coefFor (0.02, sr), step = (float) (sr / 48000.0);
    const float back1 = type == 8 ? 0.71f : 0.095f, feedback[2] = { -back1, back1 };
    const float level = type == 8 ? 0.79f : 0.845f, dryLevel = type == 8 ? 0.77f : 0.82f;
    constexpr float middle = 68.5f;
    const float dryBack = std::round (middle * step);          // a whole sample: the Rev2's dry sound keeps its top
    // Switching the flanger in or out slides the dry sound between on time and held back, once there is
    // something in the line to slide to: no click.
    const float lateTarget = type == target.type ? 1.0f : 0.0f;

    for (int i = 0; i < n; ++i)
    {
        if (dryFill < (int) (middle * step) + 4) ++dryFill;
        else dryLate += inFadeCoef * (lateTarget - dryLate);
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        wet += mixCoef * (wetTarget - wet);
        const float wetG = level * mixWet (wet), dryG = mixDry (mix);
        const float at[2] = { lfoPhase + 0.0625f, lfoPhase };
        moveLfo();
        REV2_FX_FADE_IN
        float* io[2] = { l + i, r + i };
        for (int c = 0; c < 2; ++c)
        {
            const float back = middle + 0.5f * juce::jmax (0.0f, 1.0f - b) + 0.512f * b * std::sin (2.0f * pi * at[c]), whole = std::floor (back), f = back - whole;
            const float x0 = line[c].read (whole * step), moving = x0 + f * (line[c].read ((whole + 1.0f) * step) - x0);
            const float x = inFade * *io[c];
            line[c].push (x + feedback[c] * moving);
            const float dry = *io[c] + dryLate * (dryLevel * dryLine[c].read (dryBack) - *io[c]);
            dryLine[c].push (*io[c]);
            *io[c] = dryG * dry + wetG * moving;
        }
    }
}

void Rev2Effects::reverbBlock (float* l, float* r, int n)
{
    REV2_FX_BEGIN (reverbSeconds (target.p1), target.p2)
    const float blockCoef = coefFor (0.05, sr / juce::jmax (1, n));
    a += blockCoef * (targetA - a);
    b += blockCoef * (targetB - b);
    if (std::abs (a - reverbTimeSet) > 0.0005f * a)
    {
        for (int i = 0; i < numLines; ++i)
            fdnGain[i] = std::pow (10.0f, -3.0f * fdnLength[i] / (a / 0.94f * (float) sr));   // 0.94: this network measures that much short
        reverbTimeSet = a;
    }
    // The tail itself loses a little top each time round; the colour knob shapes what comes out.
    // Measured per octave at five Time settings: 8 kHz dies away 3.3 dB a second faster than the middle,
    // 14 kHz 6 dB faster, whatever the Time, and the lows last at least as long as the middle.
    const float dampCoef = lowPassCoef (juce::jmin (14000.0f, 0.45f * (float) sr), sr);
    const auto atRate = [this] (float c) { return 1.0f - std::pow (1.0f - c, 48000.0f / (float) sr); };   // a coefficient at the Rev2's 48 kHz
    const float toneCoef = atRate (reverbTopCoef (b)), lowCutCoef = atRate (reverbLowCutCoef (b));
    const float lowCutGain = (1.0f - 0.5f * lowCutCoef) / (1.0f - lowCutCoef);   // measured: the top keeps its level however far the low cut opens
    const float dcCoef = lowPassCoef (4.0f, sr);
    // Measured: the Rev2's reverb has 3 to 4 dB less under 200 Hz than this network makes, except with the
    // colour right down or over 64 (where the low cut takes over). These delay lengths also come out 1 dB
    // louder on the right than the Rev2's, against the left.
    const float lowShelfCoef = lowPassCoef (220.0f, sr), lowShelf = 0.42f * juce::jlimit (0.0f, 1.0f, juce::jmin (b / 32.0f, 3.0f - b / 32.0f));
    const float tailGain[2] = { 0.84f, 0.75f };
    const int topStep = juce::jlimit (1, 7, juce::roundToInt (sr / 48000.0));
    const int tailDelay = (int) (0.05f * (float) sr);
    const float pre = 0.008f * (float) sr, early = 0.023f * (float) sr, wobble = 5.0f * (float) (sr / 48000.0);

    for (int s = 0; s < n; ++s)
    {
        mix += mixCoef * (mixTarget - mix);
        wet += mixCoef * (wetTarget - wet);
        const float wetG = mixWet (wet), dryG = mixDry (mix);
        reverbPhase += 0.61f / (float) sr;
        if (reverbPhase >= 1.0f) reverbPhase -= 1.0f;

        // Pre-delay, then smear each side through its all-pass chain.
        REV2_FX_FADE_IN
        float in[2] = { inFade * l[s], inFade * r[s] };
        for (int c = 0; c < 2; ++c)
        {
            float x = preDelay[c].read (pre);
            preDelay[c].push (in[c]);
            for (int d = 0; d < numDiffusers; ++d)
            {
                const float delayed = diffuser[c][d].read (diffuserLength[c][d]);
                const float v = x + 0.6f * delayed;
                diffuser[c][d].push (v);
                x = delayed - 0.6f * v;
            }
            earlyLine[c].push (x);
            in[c] = earlyLine[c].at (tailDelay);
        }

        // Feedback delay network. Two lines move very slightly, which keeps a long tail from
        // ringing on fixed pitches.
        float out[numLines], heard[numLines], sum = 0.0f;
        for (int i = 0; i < numLines; ++i)
        {
            float length = fdnLength[i];
            if (i == 1) length += wobble * std::sin (2.0f * pi * reverbPhase);
            if (i == 6) length += wobble * std::cos (2.0f * pi * reverbPhase);
            heard[i] = fdn[i].read (length - early);     // measured: the first echo is 26.5 ms behind the note
            const float raw = fdn[i].read (length);
            float o = raw + 0.31f * (fdnDamp[i].lp (raw, dampCoef) - raw);
            o -= fdnDc[i].lp (o, dcCoef);
            out[i] = o;
            sum += o;
        }
        sum *= 2.0f / (float) numLines;
        for (int i = 0; i < numLines; ++i)
            fdn[i].push ((out[i] - sum) * fdnGain[i] + in[i & 1] * ((i & 2) != 0 ? -0.5f : 0.5f));

        float wetL = 0.40f * (heard[0] - heard[2] + heard[4] - heard[6]), wetR = 0.40f * (heard[1] - heard[3] + heard[5] - heard[7]);
        // Measured (noise bursts at every Time setting): the echoes come up over 40 ms and then stay level
        // until 150 ms after the note whatever the Time, and only then does the tail start to die away.
        wetL *= tailGain[0];
        wetR *= tailGain[1];
        for (int t = 0; t < numEarly; ++t)
        {
            wetL += earlyGain[0][t] * earlyLine[0].at (earlyTap[0][t]);
            wetR += earlyGain[1][t] * earlyLine[1].at (earlyTap[1][t]);
        }
        // Measured: the very top is dull at any colour, 6 dB down at 16 kHz and 12 at 20, which is
        // what reading between two samples at 48 kHz does.
        const int was = (topPos + 8 - topStep) & 7;
        topHist[0][topPos] = wetL;
        topHist[1][topPos] = wetR;
        wetL = wetLp[0].lp (0.5f * (wetL + topHist[0][was]), toneCoef);
        wetR = wetLp[1].lp (0.5f * (wetR + topHist[1][was]), toneCoef);
        topPos = (topPos + 1) & 7;
        if (lowCutCoef > 0.0f)
        {
            wetL = lowCutGain * (wetL - loopHp[0].lp (wetL, lowCutCoef));
            wetR = lowCutGain * (wetR - loopHp[1].lp (wetR, lowCutCoef));
        }
        wetL -= lowShelf * wetLow[0].lp (wetL, lowShelfCoef);
        wetR -= lowShelf * wetLow[1].lp (wetR, lowShelfCoef);
        l[s] = dryG * l[s] + wetG * wetL;
        r[s] = dryG * r[s] + wetG * wetR;
    }
}

//==============================================================================
void Rev2Effects::ringBlock (float* l, float* r, int n)
{
    // (0.5: the Rev2 counts middle C as 130.8 Hz for this.)
    const bool track = target.p2 >= 1.0f;
    REV2_FX_BEGIN (ringHz (target.p1, track, 0.5f * target.lowestNoteHz, false), ringHz (target.p1, track, 0.5f * target.lowestNoteHz, true))
    const float paramCoef = coefFor (0.01, osr);

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoefOs * (mixTarget - mix);
        wet += mixCoefOs * (wetTarget - wet);
        const float wetG = 0.845f * mixWet (wet), dryG = mixDry (mix);
        ringPhase += (double) a / osr;
        if (ringPhase >= 1.0) ringPhase -= 1.0;
        ringPhaseR += (double) b / osr;
        if (ringPhaseR >= 1.0) ringPhaseR -= 1.0;
        l[i] = dryG * l[i] + wetG * late (0, l[i]) * (float) std::sin (2.0 * 3.14159265358979 * ringPhase);
        r[i] = dryG * r[i] + wetG * late (1, r[i]) * (float) std::sin (2.0 * 3.14159265358979 * ringPhaseR);
    }
}

void Rev2Effects::distortionBlock (float* l, float* r, int total)
{
    REV2_FX_BEGIN (std::pow (10.0f, distortionGainDb (target.p1) / 20.0f), distortionToneHz (target.p2))
    const float paramCoef = coefFor (0.01, osr), dcCoef = lowPassCoef (25.7f, osr);
    // The curve is a hard clip: straight, then flat (measured cycle by cycle). A 26 Hz high-pass
    // follows it, which makes the tops of a clipped wave lean over.
    ceiling += juce::jlimit (0.0f, 1.0f, paramCoef * (float) total) * (distortionCeiling (target.p1) - ceiling);

    for (int start = 0; start < total; start += clipBlock)
    {
        const int n = juce::jmin (clipBlock, total - start);
        float* io[2] = { l + start, r + start };
        float* work[2] = { clipBuffer.getWritePointer (0), clipBuffer.getWritePointer (1) };

        // Drive.
        for (int i = 0; i < n; ++i)
        {
            a += paramCoef * (targetA - a);
            work[0][i] = late (0, io[0][i]) * a / ceiling;
            work[1][i] = late (1, io[1][i]) * a / ceiling;
        }

        // Clip, four times higher again than the voices run (about 768 kHz), and with
        // first-order antiderivative anti-aliasing on top: the output is the average of the clipped
        // curve over the step from the last sample to this one.
        juce::dsp::AudioBlock<float> block (work, 2, (size_t) n);
        auto up = clipUp->processSamplesUp (block);
        for (int c = 0; c < 2; ++c)
        {
            float* x = up.getChannelPointer ((size_t) c);
            double last = distLast[c], lastBig = distLastF[c];
            for (int i = 0; i < 4 * n; ++i)
            {
                const double v = (double) x[i], av = std::abs (v);
                const double big = av < 1.0 ? 0.5 * v * v : av - 0.5;      // the curve's area
                const double step = v - last;
                x[i] = (float) (std::abs (step) > 1.0e-6 ? (big - lastBig) / step : juce::jlimit (-1.0, 1.0, 0.5 * (v + last)));
                last = v;
                lastBig = big;
            }
            distLast[c] = last;
            distLastF[c] = lastBig;
        }
        clipUp->processSamplesDown (block);

        // High-pass, tone and level.
        for (int i = 0; i < n; ++i)
        {
            b += paramCoef * (targetB - b);
            mix += mixCoefOs * (mixTarget - mix);
            wet += mixCoefOs * (wetTarget - wet);
            const float wetG = mixWet (wet), dryG = mixDry (mix);
            const float toneCoef = (i & 15) == 0 || i == 0 ? (lastToneCoef = lowPassCoef (juce::jmin (b, 0.45f * (float) osr), osr)) : lastToneCoef;
            for (int c = 0; c < 2; ++c)
            {
                float out = work[c][i];
                out -= distDc[c].lp (out, dcCoef);
                out = distTone[c].lp (out, toneCoef) * ceiling;
                io[c][i] = dryG * io[c][i] + wetG * out;
            }
        }
    }
}

void Rev2Effects::highPassBlock (float* l, float* r, int n)
{
    REV2_FX_BEGIN (highPassHz (target.p1), highPassQ (target.p2))
    const float paramCoef = coefFor (0.01, osr);

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoefOs * (mixTarget - mix);
        wet += mixCoefOs * (wetTarget - wet);
        const float wetG = 0.89f * mixWet (wet), dryG = mixDry (mix);      // measured: 1 dB down at every setting
        if ((i & 15) == 0 || svfG == 0.0f)
        {
            svfG = std::tan (pi * juce::jmin (a, 0.45f * (float) osr) / (float) osr);
            svfK = 1.0f / juce::jmax (0.5f, b);
        }
        const float a1 = 1.0f / (1.0f + svfG * (svfG + svfK)), a2 = svfG * a1, a3 = svfG * a2;
        float* io[2] = { l + i, r + i };
        for (int c = 0; c < 2; ++c)
        {
            const float dry = *io[c], x = late (c, dry);
            const float v3 = x - svf2[c];
            const float v1 = a1 * svf1[c] + a2 * v3;
            const float v2 = svf2[c] + a2 * svf1[c] + a3 * v3;
            svf1[c] = 2.0f * v1 - svf1[c];
            svf2[c] = 2.0f * v2 - svf2[c];
            *io[c] = dryG * dry + wetG * (x - svfK * v1 - v2);
        }
    }
}
