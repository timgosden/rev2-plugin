#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <vector>

// The Rev2's effect section for one layer: one effect at a time, with Mix, Param 1, Param 2 and
// Clock Sync, as listed in the user's guide.
//
//   1 Delay Mono    2 DDL Stereo   3 BBD Delay     time, feedback
//   4 Chorus        5 Phaser High  6 Phaser Low    rate, depth
//   7 Phaser Mst    8 Flanger 1    9 Flanger 2     rate, depth
//  10 Reverb                                       time, color
//  11 Ring Mod                                     tuning, pitch tracking on/off
//  12 Distortion                                   gain, tone
//  13 HP Filter                                    cutoff, resonance
//
// The guide names the effects and their parameters but gives no numbers beyond the one second
// maximum delay and the clock sync table. Every knob law here (seconds, hertz, decibels for a
// knob value) is an estimate, kept in one place in Rev2Effects.cpp so it can be fitted to
// CALIBRATE recordings of a real Rev2.
//
// Ring mod, distortion and the high-pass filter run at the engine's raised sample rate, before
// the voices come down to the host rate, so they do not alias. The rest run at the host rate.
class Rev2Effects
{
public:
    struct Settings
    {
        bool on = false, sync = false;
        int type = 0;
        int divide = 3;                            // a synced delay's note value, 0 (16th) to 10 (whole)
        float mix = 0.0f, p1 = 0.0f, p2 = 0.0f;    // knob values, the last two with modulation: 0-127, 0-255, 0-127
        float wet = -1.0f;                         // the mix knob as modulated, for the effect's share only (below 0: same as mix)
        double bpm = 120.0;
        float lowestNoteHz = 261.63f;              // for the ring modulator's pitch tracking
    };

    void prepare (double hostRate, int oversampling);
    void reset();
    void set (const Settings&);
    void restartLfo (float holdSeconds = 0.0f);

    void processOversampled (float* left, float* right, int numSamples);
    void processHost (float* left, float* right, int numSamples);

    // Knob laws, public so tests and the calibration fit can use the same numbers.
    static float delaySeconds (float p1, int delayType = 1);   // 1 mono, 2 stereo, 3 BBD
    static float syncedDelaySeconds (int divide, double bpm);
    static float mixWet (float mix01);
    static float mixDry (float mix01);
    static float reverbLowCutCoef (float p2);
    static float chorusHz (float p1);
    static float phaserHz (float p1);
    static float flangerHz (float p1);
    static float reverbSeconds (float p1);
    static float reverbTopCoef (float p2);
    static float ringHz (float p1, bool track, float lowestNoteHz, bool right = false);
    static float distortionGainDb (float p1);
    static float distortionCeiling (float p1);
    static float distortionToneHz (float p2);
    static float highPassHz (float p1);
    static float highPassQ (float p2);

private:
    struct Delay
    {
        std::vector<float> data;
        int write = 0, mask = 0;
        void setSize (int samples);
        void clear();
        void push (float x)              { data[(size_t) write] = x; write = (write + 1) & mask; }
        float at (int delay) const       { return data[(size_t) ((write - 1 - delay) & mask)]; }   // whole samples behind the last push
        float read (float delay) const;  // delay in samples behind the next push, 3 or more
    };

    struct OnePole
    {
        float z = 0.0f;
        float lp (float x, float a)      { z += a * (x - z); return z; }
    };

    static bool isOversampledType (int t) { return t >= 11 && t <= 13; }
    static bool isHostType (int t)        { return t >= 1 && t <= 10; }
    void clearState();
    bool advanceType (bool thisStage);

    void delayBlock (float* l, float* r, int n);
    void chorusBlock (float* l, float* r, int n);
    void phaserBlock (float* l, float* r, int n);
    void flangerBlock (float* l, float* r, int n);
    void reverbBlock (float* l, float* r, int n);
    void ringBlock (float* l, float* r, int n);
    void distortionBlock (float* l, float* r, int n);
    void highPassBlock (float* l, float* r, int n);

    double sr = 48000.0, osr = 192000.0;
    Settings target;
    int type = 0;                    // the effect that is running; follows target.type through a fade
    float mix = 0.0f, wet = 0.0f;    // smoothed 0-1
    float a = 0.0f, b = 0.0f;        // smoothed working values for the two parameters
    bool primed = false;
    float mixCoef = 0.001f, mixCoefOs = 0.0003f;

    // Delays, chorus, flangers
    Delay line[2];
    OnePole loopLp[2], loopLp2[2], loopHp[2], wetLp[2], wetLow[2], crossLp[2];
    float topHist[2][8] = {};
    int topPos = 0;
    float lfoPhase = 0.0f, lfoHold = 0.0f;
    float dryLate = 0.0f;                  // flangers: how much of the dry sound is the held-back one
    int dryFill = 0;
    void moveLfo()                              // one sample on, at the rate in a
    {
        if (lfoHold > 0.0f) { lfoHold -= 1.0f / (float) sr; return; }
        lfoPhase += a / (float) sr;
        if (lfoPhase >= 1.0f) lfoPhase -= 1.0f;
    }
    float inFade = 0.0f, inFadeCoef = 0.002f;   // what goes into a freshly cleared delay line fades in

    // Phasers
    float ap[2][6] = {}, apCoef[6] = {}, phaserBack[2][8] = {}, phaserPart[2] = {}, topIn[2] = {}, topOut[2] = {}, sweepHz = -1.0f;
    Delay dryLine[2];                           // flangers: the dry sound, held back to the middle of the sweep
    int controlCount = 0;

    // Reverb
    static constexpr int numLines = 8, numDiffusers = 4;
    Delay fdn[numLines], diffuser[2][numDiffusers], preDelay[2], earlyLine[2];
    static constexpr int numEarly = 20;
    int earlyTap[2][numEarly] = {};
    float earlyGain[2][numEarly] = {};
    float fdnLength[numLines] = {}, fdnGain[numLines] = {}, diffuserLength[2][numDiffusers] = {};
    OnePole fdnDamp[numLines], fdnDc[numLines];
    float reverbPhase = 0.0f, reverbTimeSet = -1.0f;

    // Ring mod, distortion, high-pass. Measured on the distortion's half mixes: what goes through
    // an effect comes out 1.99 ms behind the dry sound, whatever the effect does to it.
    Delay lateLine[2];
    int lateBy = 0;
    float late (int side, float x)   { lateLine[side].push (x); return lateLine[side].at (lateBy); }
    float ceiling = 0.7f;
    double ringPhase = 0.0, ringPhaseR = 0.0;
    double distLast[2] = {}, distLastF[2] = {};
    static constexpr int clipBlock = 4096;
    std::unique_ptr<juce::dsp::Oversampling<float>> clipUp;   // the clipper alone runs four times higher again
    juce::AudioBuffer<float> clipBuffer;
    OnePole distDc[2], distTone[2];
    float lastToneCoef = 0.1f;
    float svf1[2] = {}, svf2[2] = {}, svfG = 0.0f, svfK = 1.0f;
};
