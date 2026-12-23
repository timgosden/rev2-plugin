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

float Rev2Effects::delaySeconds (float p1, bool sync, double bpm, int delayType)
{
    if (! sync)
    {
        // Measured: straight lines. Mono runs to 1.45 s, stereo to half that, and the
        // bucket-brigade one from 0.19 s to 1.49 s.
        if (delayType == 2) return juce::jmax (0.002f, 0.00284f * p1);
        if (delayType == 3) return 0.190f + 0.0051f * p1;
        return juce::jmax (0.003f, 0.00568f * p1);
    }

    // Guide, in its order: whole, half dot, half, quarter dot, quarter, quarter triplet, 8th dot,
    // 8th, 8th triplet, 16th dot, 16th. Taken here from the short end at knob 0.
    // (The recordings gave an 8th note at every knob position with sync on, which is not
    // understood yet, so this stays as the guide has it.)
    static const float beats[] = { 0.25f, 0.375f, 1.0f / 3.0f, 0.5f, 0.75f, 2.0f / 3.0f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f };
    const int index = juce::jlimit (0, 10, (int) (p1 * 11.0f / 256.0f));
    float seconds = beats[index] * 60.0f / (float) juce::jlimit (30.0, 250.0, bpm);
    while (seconds > 1.0f)
        seconds *= 0.5f;                       // guide: halved until it fits in one second
    return seconds;
}

float Rev2Effects::lfoHz (float p1)              { return 0.05f * std::pow (200.0f, juce::jlimit (0.0f, 1.0f, p1 / 255.0f)); }
// Measured (EXTRA TESTS, wet only): straight line, 0.51 Hz at 32 to 3.28 Hz at 224, flat above.
float Rev2Effects::chorusHz (float p1)           { return 0.044f + 0.01448f * juce::jlimit (0.0f, 224.0f, p1); }

// Measured decay times (to -60 dB) at knob 0, 32, 64 ... 255.
float Rev2Effects::reverbSeconds (float p1)
{
    static const float table[] = { 0.33f, 0.55f, 0.70f, 0.84f, 1.05f, 1.40f, 1.91f, 2.84f, 4.96f };
    return fromTable (table, p1 / 255.0f);
}

// Measured: colour tilts the reverb. Below the middle it closes a low-pass on it, above the
// middle it thins the bass out instead.
float Rev2Effects::reverbColourHz (float p2)     { return 700.0f * std::pow (20000.0f / 700.0f, juce::jlimit (0.0f, 1.0f, p2 / 64.0f)); }
float Rev2Effects::reverbLowCutHz (float p2)     { return juce::jmax (0.0f, 3000.0f * (p2 - 64.0f) / 63.0f); }

// Measured level against the dry signal, in dB, every 15 steps of the knob. With one voice
// playing it stays clean until about 170.
float Rev2Effects::distortionGainDb (float p1)
{
    static const float table[] = { -7.6f, -8.8f, -9.7f, -8.4f, -7.0f, -5.6f, -4.6f, -4.1f, -2.6f, -0.8f, 1.3f, 5.9f, 9.4f, 9.4f, 9.0f, 8.7f, 8.5f, 8.4f };
    return fromTable (table, p1 / 255.0f);
}

// Measured with noise: the tone low-pass at 0, 16, 32 ... 127.
float Rev2Effects::distortionToneHz (float p2)
{
    static const float table[] = { 350.0f, 1200.0f, 3000.0f, 5500.0f, 8000.0f, 12000.0f, 16000.0f, 20000.0f, 20000.0f };
    return fromTable (table, p2 / 127.0f);
}

// Measured roughly (the reference take was silent, so only the knee could be read).
float Rev2Effects::highPassHz (float p1)         { return juce::jmax (10.0f, 1.83f * std::pow (juce::jmax (0.0f, p1), 1.4f)); }
float Rev2Effects::highPassQ (float p2)          { return 0.7071f * std::pow (6.0f, juce::jlimit (0.0f, 1.0f, p2 / 127.0f)); }

// Measured: a sine at 4 Hz per step of the knob, or with tracking on, the note's frequency
// times the knob over 32 (so 32, 64, 96 ... land on its harmonics). Notes from the top two
// octaves gave lower carriers than this, which is not worked out yet.
float Rev2Effects::ringHz (float p1, bool track, float lowestNoteHz)
{
    if (! track)
        return 4.0f * p1;
    return juce::jlimit (0.0f, 12000.0f, lowestNoteHz * p1 / 32.0f);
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
    }
    reset();
}

void Rev2Effects::clearState()
{
    for (auto& l : line) l.clear();
    for (int c = 0; c < 2; ++c)
    {
        loopLp[c].z = loopLp2[c].z = loopHp[c].z = wetLp[c].z = 0.0f;
        feedbackState[c] = phaserOut[c] = 0.0f;
        for (auto& s : ap[c]) s = 0.0f;
        for (auto& d : diffuser[c]) d.clear();
        preDelay[c].clear();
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
    lfoPhase = 0.0f;
    inFade = 0.0f;
    reverbPhase = 0.0f;
    ringPhase = 0.0;
    controlCount = 0;
    reverbTimeSet = -1.0f;
    primed = false;
}

void Rev2Effects::reset()
{
    clearState();
    type = 0;
    mix = 0.0f;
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
    if (type != target.type && (type == 0 || mix < 0.0005f))
    {
        clearState();
        type = target.type;
        mix = 0.0f;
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
    const float targetA = (valueA), targetB = (valueB);                                     \
    if (! primed) { a = targetA; b = targetB; primed = true; }

//==============================================================================
void Rev2Effects::delayBlock (float* l, float* r, int n)
{
    REV2_FX_BEGIN (juce::jmax (3.0f, delaySeconds (target.p1, target.sync, target.bpm, type) * (float) sr),
                   juce::jmin (0.985f, target.p2 / 127.0f))
    const bool bbd = type == 3, stereo = type == 2;
    // Delay time glides to a new setting, which bends the pitch of the repeats as a tape or
    // bucket-brigade delay does. The bucket-brigade one is slower about it.
    const float timeCoef = coefFor (bbd ? 0.12 : 0.05, sr), paramCoef = coefFor (0.01, sr);
    const float hpCoef = lowPassCoef (70.0f, sr);

    for (int i = 0; i < n; ++i)
    {
        a += timeCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        const float wetG = mixWet (mix), dryG = mixDry (mix);
        REV2_FX_FADE_IN
        float wetL, wetR;
        if (stereo)
        {
            wetL = line[0].read (a);
            wetR = line[1].read (a);
            line[0].push (inFade * l[i] + b * wetL);
            line[1].push (inFade * r[i] + b * wetR);
        }
        else
        {
            float d = line[0].read (a);
            if (bbd)
            {
                // A bucket-brigade line: band-limited, darker the longer it is, and it rounds
                // off loud repeats instead of clipping them.
                const float lpCoef = lowPassCoef (juce::jlimit (1500.0f, 8000.0f, 2500.0f * std::sqrt (0.25f * (float) sr / a)), sr);
                d = loopLp2[0].lp (loopLp[0].lp (d, lpCoef), lpCoef);
                d -= loopHp[0].lp (d, hpCoef);
                // (The small lift: measured, its repeats die away no faster than the other delays' do.)
                line[0].push (4.0f * std::tanh (0.25f * (inFade * 0.5f * (l[i] + r[i]) + b * (1.0f + 0.12f * b * b * b * b) * d)));
            }
            else
                line[0].push (inFade * 0.5f * (l[i] + r[i]) + b * d);
            wetL = wetR = d;
        }
        l[i] = dryG * l[i] + wetG * (wetL);
        r[i] = dryG * r[i] + wetG * (wetR);
    }
}

void Rev2Effects::chorusBlock (float* l, float* r, int n)
{
    // Measured on Tim's Rev2 (CALIBRATE top-up and EXTRA TESTS, wet only): rate and depth laws
    // in chorusHz and below; the two sides come out partly opposed (left/right correlation
    // -0.38 on noise at every rate), which is what makes it wide.
    REV2_FX_BEGIN (chorusHz (target.p1), juce::jlimit (0.0f, 1.0f, target.p2 / 127.0f))
    const float paramCoef = coefFor (0.02, sr), lpCoef = lowPassCoef (9000.0f, sr);
    const float base = 0.010f * (float) sr;

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        const float wetG = mixWet (mix), dryG = mixDry (mix);
        lfoPhase += a / (float) sr;
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
        const float lfo = std::sin (2.0f * pi * lfoPhase);
        // Measured: sweep depth 5.7 ms x (depth / 127) ^ 0.65, nothing at 0.
        const float sweep = 0.00566f * std::pow (b, 0.65f) * (float) sr;
        // Left and right sweep in opposite directions, which is where the width comes from.
        const float wetL = wetLp[0].lp (line[0].read (base + sweep * lfo), lpCoef);
        const float wetR = (wetLp[1].lp (line[1].read (base - sweep * lfo), lpCoef) - 0.38f * wetL) * 0.935f;
        REV2_FX_FADE_IN
        line[0].push (inFade * l[i]);
        line[1].push (inFade * r[i]);
        l[i] = dryG * l[i] + wetG * (wetL);
        r[i] = dryG * r[i] + wetG * (wetR);
    }
}

void Rev2Effects::phaserBlock (float* l, float* r, int n)
{
    REV2_FX_BEGIN (lfoHz (target.p1), juce::jlimit (0.0f, 1.0f, target.p2 / 127.0f))
    const float paramCoef = coefFor (0.02, sr);
    // Six all-pass stages give three notches once mixed with the dry signal.
    const float feedback = type == 5 ? 0.78f : type == 6 ? 0.40f : 0.25f;
    const float centre = type == 7 ? 520.0f : 760.0f, octaves = type == 7 ? 2.6f : 2.2f;
    const float wetGain = 1.0f - 0.4f * feedback;

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        const float wetG = mixWet (mix), dryG = mixDry (mix);
        lfoPhase += a / (float) sr;
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
        if ((controlCount++ & 7) == 0)
        {
            const float lfo = type == 7 ? 4.0f * std::abs (lfoPhase - 0.5f) - 1.0f      // triangle
                                        : std::sin (2.0f * pi * lfoPhase);
            const float hz = juce::jmin (0.45f * (float) sr, centre * std::pow (2.0f, octaves * b * lfo));
            const float t = std::tan (pi * hz / (float) sr);
            apCoef = (t - 1.0f) / (t + 1.0f);
        }
        float* io[2] = { l + i, r + i };
        for (int c = 0; c < 2; ++c)
        {
            float x = *io[c] + feedback * phaserOut[c];
            for (auto& state : ap[c])
            {
                const float y = apCoef * x + state;
                state = x - apCoef * y;
                x = y;
            }
            phaserOut[c] = x;
            *io[c] = dryG * *io[c] + wetG * (x * wetGain);
        }
    }
}

void Rev2Effects::flangerBlock (float* l, float* r, int n)
{
    REV2_FX_BEGIN (lfoHz (target.p1), juce::jlimit (0.0f, 1.0f, target.p2 / 127.0f))
    const float paramCoef = coefFor (0.02, sr);
    // Through-zero: one copy sits at a fixed short delay while the other sweeps from in front
    // of it to behind it. The guide says to run the flangers fully wet, so both copies are in
    // the wet signal.
    const float fixed = 0.0025f * (float) sr;
    const float feedback = type == 8 ? 0.7f : 0.0f;

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        b += paramCoef * (targetB - b);
        mix += mixCoef * (mixTarget - mix);
        const float wetG = mixWet (mix), dryG = mixDry (mix);
        lfoPhase += a / (float) sr;
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
        const float lfo = std::sin (2.0f * pi * lfoPhase);
        REV2_FX_FADE_IN
        const float swept = 3.0f + fixed * (1.0f + lfo * (0.15f + 0.85f * b));
        float* io[2] = { l + i, r + i };
        for (int c = 0; c < 2; ++c)
        {
            const float moving = line[c].read (swept), still = line[c].read (3.0f + fixed);
            line[c].push (inFade * *io[c] + feedback * feedbackState[c]);
            feedbackState[c] = moving;
            *io[c] = dryG * *io[c] + wetG * (0.5f * (moving + still));
        }
    }
}

void Rev2Effects::reverbBlock (float* l, float* r, int n)
{
    REV2_FX_BEGIN (reverbSeconds (target.p1), reverbColourHz (target.p2))
    const float blockCoef = coefFor (0.05, sr / juce::jmax (1, n));
    a += blockCoef * (targetA - a);
    b += blockCoef * (targetB - b);
    if (std::abs (a - reverbTimeSet) > 0.0005f * a)
    {
        for (int i = 0; i < numLines; ++i)
            fdnGain[i] = std::pow (10.0f, -3.0f * fdnLength[i] / (a / 0.88f * (float) sr));   // 0.88: this network measures that much short
        reverbTimeSet = a;
    }
    // The tail itself loses a little top each time round; the colour knob shapes what comes out.
    const float dampCoef = lowPassCoef (juce::jmin (14000.0f, 0.45f * (float) sr), sr);
    const float toneCoef = lowPassCoef (juce::jmin (b, 0.45f * (float) sr), sr);
    const float lowCut = reverbLowCutHz (target.p2);
    const float lowCutCoef = lowCut > 1.0f ? lowPassCoef (lowCut, sr) : 0.0f;
    const float dcCoef = lowPassCoef (20.0f, sr);
    const float pre = 0.008f * (float) sr, wobble = 5.0f * (float) (sr / 48000.0);

    for (int s = 0; s < n; ++s)
    {
        mix += mixCoef * (mixTarget - mix);
        const float wetG = mixWet (mix), dryG = mixDry (mix);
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
            in[c] = x;
        }

        // Feedback delay network. Two lines move very slightly, which keeps a long tail from
        // ringing on fixed pitches.
        float out[numLines], sum = 0.0f;
        for (int i = 0; i < numLines; ++i)
        {
            float length = fdnLength[i];
            if (i == 1) length += wobble * std::sin (2.0f * pi * reverbPhase);
            if (i == 6) length += wobble * std::cos (2.0f * pi * reverbPhase);
            float o = fdnDamp[i].lp (fdn[i].read (length), dampCoef);
            o -= fdnDc[i].lp (o, dcCoef);
            out[i] = o;
            sum += o;
        }
        sum *= 2.0f / (float) numLines;
        for (int i = 0; i < numLines; ++i)
            fdn[i].push ((out[i] - sum) * fdnGain[i] + in[i & 1] * ((i & 2) != 0 ? -0.5f : 0.5f));

        // The low-pass never takes the top away entirely (measured: it levels off about 20 dB down).
        float wetL = 0.45f * (out[0] - out[2] + out[4] - out[6]), wetR = 0.45f * (out[1] - out[3] + out[5] - out[7]);
        wetL = 0.92f * wetLp[0].lp (wetL, toneCoef) + 0.08f * wetL;
        wetR = 0.92f * wetLp[1].lp (wetR, toneCoef) + 0.08f * wetR;
        if (lowCutCoef > 0.0f)
        {
            wetL -= loopHp[0].lp (wetL, lowCutCoef);
            wetR -= loopHp[1].lp (wetR, lowCutCoef);
        }
        l[s] = dryG * l[s] + wetG * (wetL);
        r[s] = dryG * r[s] + wetG * (wetR);
    }
}

//==============================================================================
void Rev2Effects::ringBlock (float* l, float* r, int n)
{
    // (0.5: the Rev2 counts middle C as 130.8 Hz for this.)
    REV2_FX_BEGIN (ringHz (target.p1, target.p2 >= 64.0f, 0.5f * target.lowestNoteHz), 0.0f)
    const float paramCoef = coefFor (0.01, osr);

    for (int i = 0; i < n; ++i)
    {
        a += paramCoef * (targetA - a);
        mix += mixCoefOs * (mixTarget - mix);
        const float wetG = mixWet (mix), dryG = mixDry (mix);
        ringPhase += (double) a / osr;
        if (ringPhase >= 1.0) ringPhase -= 1.0;
        const float carrier = (float) std::sin (2.0 * 3.14159265358979 * ringPhase);
        l[i] = dryG * l[i] + wetG * (l[i] * carrier);
        r[i] = dryG * r[i] + wetG * (r[i] * carrier);
    }
}

void Rev2Effects::distortionBlock (float* l, float* r, int total)
{
    REV2_FX_BEGIN (std::pow (10.0f, distortionGainDb (target.p1) / 20.0f), distortionToneHz (target.p2))
    const float paramCoef = coefFor (0.01, osr), dcCoef = lowPassCoef (12.0f, osr);
    // The voices reach the output stage about 10 dB over its nominal level, so the drive is set
    // against that, and the result is brought back up afterwards.
    // Up to about 165 on the knob one voice passes clean and only the level changes; chords
    // and the top of the knob push into the clipper. (Measured: the level. The hardware's
    // harmonics above 180 grow without its peaks flattening, which a plain clipper does not do.)
    const float push = 1.2f * std::pow (10.0f, juce::jmax (0.0f, target.p1 - 165.0f) * 0.006f);
    const float inScale = push, outScale = std::pow (push / 1.2f, 0.75f) / push, bias = 0.0f;

    for (int start = 0; start < total; start += clipBlock)
    {
        const int n = juce::jmin (clipBlock, total - start);
        float* io[2] = { l + start, r + start };
        float* work[2] = { clipBuffer.getWritePointer (0), clipBuffer.getWritePointer (1) };

        // Drive.
        for (int i = 0; i < n; ++i)
        {
            a += paramCoef * (targetA - a);
            work[0][i] = io[0][i] * inScale * a + bias;
            work[1][i] = io[1][i] * inScale * a + bias;
        }

        // Clip, four times higher again than the voices run (about 768 kHz), and with
        // first-order antiderivative anti-aliasing on top: the output is the average of tanh
        // over the step from the last sample to this one. A full-level square wave from the
        // top of the keyboard then folds back more than 70 dB down.
        juce::dsp::AudioBlock<float> block (work, 2, (size_t) n);
        auto up = clipUp->processSamplesUp (block);
        for (int c = 0; c < 2; ++c)
        {
            float* x = up.getChannelPointer ((size_t) c);
            double last = distLast[c], lastBig = distLastF[c];
            for (int i = 0; i < 4 * n; ++i)
            {
                const double v = (double) x[i], av = std::abs (v);
                const double big = av + std::log1p (std::exp (-2.0 * av)) - 0.6931471805599453;   // ln cosh
                const double step = v - last;
                x[i] = (float) (std::abs (step) > 1.0e-6 ? (big - lastBig) / step : std::tanh (0.5 * (v + last)));
                last = v;
                lastBig = big;
            }
            distLast[c] = last;
            distLastF[c] = lastBig;
        }
        clipUp->processSamplesDown (block);

        // Remove the offset the lopsided clipper leaves, then tone and level.
        for (int i = 0; i < n; ++i)
        {
            b += paramCoef * (targetB - b);
            mix += mixCoefOs * (mixTarget - mix);
            const float wetG = mixWet (mix), dryG = mixDry (mix);
            const float toneCoef = (i & 15) == 0 || i == 0 ? (lastToneCoef = lowPassCoef (juce::jmin (b, 0.45f * (float) osr), osr)) : lastToneCoef;
            for (int c = 0; c < 2; ++c)
            {
                float out = work[c][i];
                out -= distDc[c].lp (out, dcCoef);
                out = distTone[c].lp (out, toneCoef) * outScale;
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
        const float wetG = mixWet (mix), dryG = mixDry (mix);
        if ((i & 15) == 0 || svfG == 0.0f)
        {
            svfG = std::tan (pi * juce::jmin (a, 0.45f * (float) osr) / (float) osr);
            svfK = 1.0f / juce::jmax (0.5f, b);
        }
        const float a1 = 1.0f / (1.0f + svfG * (svfG + svfK)), a2 = svfG * a1, a3 = svfG * a2;
        float* io[2] = { l + i, r + i };
        for (int c = 0; c < 2; ++c)
        {
            const float x = *io[c];
            const float v3 = x - svf2[c];
            const float v1 = a1 * svf1[c] + a2 * v3;
            const float v2 = svf2[c] + a2 * svf1[c] + a3 * v3;
            svf1[c] = 2.0f * v1 - svf1[c];
            svf2[c] = 2.0f * v2 - svf2[c];
            *io[c] = dryG * x + wetG * (x - svfK * v1 - v2);
        }
    }
}
