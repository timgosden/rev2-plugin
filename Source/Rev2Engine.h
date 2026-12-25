#pragma once
#include <optional>
#include "Rev2Params.h"
#include "Rev2Effects.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>

// A software stand-in for the Rev2, played from the same program data, for when the
// hardware isn't connected or the host is rendering offline. It follows the Rev2's
// signal path (two DCOs, sub, noise, low-pass filter, three envelopes, four LFOs and
// the mod matrix, the arpeggiator, the gated and the poly sequencer) but it is an
// approximation, not a circuit model.
class Rev2Engine
{
public:
    Rev2Engine();

    void prepare (double sampleRate);
    // The voices run at a raised rate (no filter cramping near Nyquist, cleaner oscillators),
    // then come down through polyphase IIR half-band filters, which delay the output by this
    // many host samples.
    int getLatencySamples() const { return latency; }
    void setProgram (const juce::uint8* data, int size);   // audio thread
    void setTempo (double bpm, std::optional<double> songBeats = {});   // songBeats: where the song is, while the host plays
    // The Rev2's sequencer is started with its Play button, which is not part of a program.
    void setSequencerPlaying (bool shouldPlay) { seqPlaying = shouldPlay; }
    void render (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int numSamples); // overwrites L/R
    // The Rev2's own idle noise under the sound: 1 = as measured on Tim's unit, 0 = none.
    void setNoiseFloor (float gain) { noiseFloorGain = juce::jmax (0.0f, gain); }
    int soundingNote (int layer) const;                              // tests: the key a layer's first held voice is on, or -1
    std::vector<int> heldNotes (int layer) const;                    // tests: the keys a layer's voices are holding, lowest first
    int rememberedKeys (int layer) const { return monoCount[layer]; }   // tests: the keys unison thinks are down
    int stepPlace (int slot, int track) const { return voices[slot].tracks.step[track]; }   // tests: see stepVoices
    // Tests: the same draws for a patch whatever was played before it, and with scatterLfos the same
    // places in the LFOs' cycles too.
    void seedRandom (juce::int64 seed, bool scatterLfos = false);
    void setSplitAtKey (bool atKey) { splitAtKey = atKey; }   // false: a split patch plays layer A on every note (scoring only)
    // How many voices a Normal patch steps round. An 8-voice Rev2 has 8, but every recording made of
    // Tim's shows only 4 (see findVoice), so Rev2Shot sets 4 when it scores against them.
    void setNormalVoices (int voices) { normalVoices = juce::jlimit (1, polyphony, voices); }
    void reset();
    void setIdleNotes (const std::vector<int>& notes);   // tests: the notes the Rev2's voices last played, first voice first; they drone as idle voices do
    // Tests: Tim's Rev2 runs its left side 1.9 dB under its right, ahead of the effects (the mono
    // delay's echoes come back even). Set to 0.95 this does the same, to compare effects with it.
    void setSideLean (float db) { sideLean = std::pow (10.0f, -0.05f * db); }
    void resetKeepingPitches();   // tests: a reset that leaves each voice's oscillators where its last note put them
    void restartEffectLfos (float holdSeconds = 0.0f);   // as a program load does
    void resetVoiceOrder();   // the next note starts again at the first voice, as after a program load

    // For tests: called for every note the engine starts or releases (sample time, layer, note, on).
    std::function<void (juce::int64, int, int, bool)> noteLog;

private:
    static constexpr int maxVoices = 16, tick = 16;
    int polyphony = 8;   // Tim's Rev2 is the 8-voice model
    int normalVoices = 8;                               // see setNormalVoices

    struct Lfo  { int rate, shape, amount, dest; bool sync, keySync; };
    struct Slot { int source, amount, dest; };
    struct Env  { int amount, velocity, delay, attack, decay, sustain, release; };

    struct Layer
    {
        int oscFreq[2], oscFine[2], oscShape[2], oscShapeMod[2], oscGlide[2];
        bool oscKey[2], oscReset[2];
        bool sync, glideOn; int glideMode;
        int slop, mix, noise, sub;
        int cutoff, reso, keyAmt, audioMod; bool fourPole;
        Env fenv, aenv, env3; int env3Dest; bool env3Repeat;
        int spread, volume, vcaLevel;
        bool unison; int unisonDetune, unisonVoices, keyMode;
        int chordNotes, chord[4];              // Unison Mode "Chord": semitones above the key, one voice each
        int bendRange, bpm;
        Lfo lfo[4];
        Slot mod[8];
        Slot wheel, pressure, velocity, breath, foot;

        bool drones;                          // something other than an envelope can hold the VCA open (see startDrones)
        bool arpOn; int arpMode, arpRange, arpRepeats, clockDiv;
        int seqType, seqMode;                 // type: 0 gated, 1 poly
        int gatedDest[4]; juce::uint8 gated[4][16];
        bool fxOn, fxSync; int fxType, fxMix, fxP1, fxP2, fxDiv;
        juce::uint8 polyNote[6][64], polyVel[6][64];
    };

    // Turns held keys into notes when the arpeggiator or a sequencer is running. One per layer.
    // The four gated sequencer tracks as they run: the next step of each, the value it is sliding to
    // and where it has got to.
    struct Tracks
    {
        double untilStep = 0.0;
        int stepCount = 0;
        int step[4] = {}; float target[4] = {}, value[4] = {}; bool rest = false;
    };

    struct Player
    {
        enum Mode { direct, arp, gatedSeq, polySeq };
        Mode mode = direct;
        int keyNote[16] = {}; float keyVel[16] = {}; bool keyNew[16] = {}; int numKeys = 0;   // in the order pressed
        bool running = false;
        double untilGateOff = 0.0;
        double sinceTick = 0.0;                 // samples since the free-running clock last ticked (see untilPattern)
        int arpPos = 0, arpRepeat = 0;
        int sounding[16] = {}; int numSounding = 0; bool gateOpen = false;
        int polySounding[6] = { -1, -1, -1, -1, -1, -1 }; bool polyHold[6] = {};
        Tracks tracks;                          // the arpeggiator and the poly sequencer use only its step clock
        int polyStep = 0, transpose = 0;
    };

    struct EnvState
    {
        enum Stage { off, delay, attack, decay, release };
        Stage stage = off;
        float level = 0.0f, time = 0.0f;
        float knobAdd[3] = {};                 // modulation of attack, decay and release, in knob steps
        float wait = 0.0f;                     // seconds until it starts to move (see startMono)
        void noteOn()  { stage = delay; time = 0.0f; }
        void noteOff() { if (stage != off) stage = release; }
        float advance (const Env&, float dt, bool repeat);
    };

    struct Voice
    {
        bool active = false, held = false, sustained = false;
        bool played = false;                   // has sounded since the last reset: it can drone (see startDrones)
        float auHeld = 0.0f, auDc = 0.0f, leak = 0.013f;
        juce::int64 envFrom = 0;  float ampRan = 1.0f;  // while silent: up to when its envelopes have run on, and how much of its amp envelope's unheard end is over
        juce::int64 silentSince = 0, idleFrom = 0;      // since when it is silent, and up to when its oscillators have run on since
        int settle = 0;                                 // samples its filter still runs on in silence after a new patch (see setProgram)
        float cutoffMod = 0.0f;                         // modulation of the cutoff as it reaches the filter, semitones
        bool warm = false;   // its filter holds a live signal (see startVoice)
        int layer = 0, note = 60, index = 0, chordOffset = 0;
        float oscNote[2] = { 60.0f, 60.0f };   // the note each oscillator plays (see holdNote)
        float velocity = 1.0f, detuneCents = 0.0f, pan = 0.0f;   // pan: dB, right over left, at full Pan Spread
        int slotInLayer = 0;                   // 0 to 3 in a stack or split, 0 to 7 in Normal
        float seq[4] = {};                     // gated sequencer values this voice took at its key press (Key Step)
        Tracks tracks; bool ownTracks = false; // the sequence it goes on with while it rings out (see leaveTracksToRinging)
        juce::uint32 age = 0;
        juce::Random draw;                     // its own chance: phases, slop, noise. Kept apart per voice and note, so one voice ending early never changes another
        float pitch = 60.0f, glideFrom = 60.0f;        // in semitones
        float oscPitch[2] = { 60.0f, 60.0f }, oscFrom[2] = { 60.0f, 60.0f };   // each oscillator glides by itself
        // Each oscillator is a timer and a ramp (see renderVoice): how far the timer has counted
        // towards its reset (0 to 1), how high the ramp has climbed, and how high it was at the last reset.
        float phase[2] = {}, ramp[2] = {}, top[2] = { 1.0f, 1.0f };  bool subHigh = false;  float subOut = 0.0f, subFall = 0.0f, subHold = 0.0f, subWait = 0.0f;
        float fmMul[2] = { 1.0f, 1.0f }, fmCore[2] = { 1.0f, 1.0f }, cutMul = 1.0f;   // the audio-rate mod sources' pull on pitch, ramp current and cutoff
        float drift[2] = {}, driftMid[2] = {}, driftTarget[2] = {};
        bool driftStarted = false;
        float inc[2] = {}, pw[2] = { 0.5f, 0.5f };
        float core[2] = { 1.0f, 1.0f }, oscMean[2] = {};   // each oscillator's ramp size at its pitch, and its folded wave's average
        float mixA = 0.5f, mixB = 0.5f, subLevel = 0.0f, noiseLevel = 0.0f, noiseTop[2] = {};
        // What the waves' pulses carry into the filter beyond what the coupling capacitor has
        // taken up (see updateVoice): the capacitor's charge, and the kick now and at the next tick.
        float offsetHeld = 0.0f, offset = 0.0f, offsetTarget = 0.0f;
        float rampMean[2] = {}, idleSize[2] = { 1.0f, 1.0f }, idleHz[2] = { 261.6f, 261.6f }, idleMean[2] = {}, lift[2] = {}, idleLift[2] = {};   // for the waves' averages: now, and where the idle voice was left
        bool offsetCold = true;
        float voiceDc = 0.0f, voiceDcTarget = 0.0f, voiceDcHeld = 0.0f;     // the voice's own steady offset (see filterOffset), and what its coupling has taken up
        float dcHeld = 0.0f;                              // the steady offset kept from its VCA (see renderVoice)
        float lastSeq[4] = {}, lastVelocity = 0.0f;       // the sequencer and velocity it was left on
        int idleNote = 60;                                // the last note this voice played
        float nzHeld = 0.0f, nzCount = 0.0f;
        float hissFast[2] = { 0.0f, 0.0f };                     // each oscillator's own hiss (see oscillator)
        float gainSlow = 0.0f, gainFast[2] = { 0.0f, 0.0f };    // the amp's flutter (see renderVoice)
        int hissCount = 0;
        float g = 0.1f, gTarget = 0.1f, k = 0.0f, audioMod = 0.0f, audioModDepth = 0.0f, audioModLean = 0.0f, s[4] = {};
        float gain = 0.0f, gainTarget = 0.0f, panL = 0.7f, panR = 0.7f;
        float volumeGain = 1.0f; int volumeSeen = -1;
        EnvState fenv, aenv, env3;
        float lfoPhase[4] = {}, lfoValue[4] = {}, lfoHold[4] = {};
        float lfoRateAdd[4] = {}, lfoAmtAdd[4] = {}, slotAmtAdd[8] = {};
        float fmDepth[6] = {};                 // noise then audio out, to osc 1, osc 2, cutoff
        float lastOut = 0.0f;
    };

    void decodeLayer (Layer&, const juce::uint8* data, int base) const;
    void handleMidi (const juce::MidiMessage&);
    void keyDown (int note, float velocity);
    void keyUp (int note);
    bool layerPlays (int layer, int note) const;
    Player::Mode modeFor (int layer) const;
    void voiceOn (int layer, int note, float velocity, bool sameVoice = false);
    void startMono (int layer, int note, float velocity);
    void voiceOff (int layer, int note);
    void advancePlayers (int samples);
    void fireStep (int layer);
    void stepTracks (int layer, Tracks&) const;
    void stepVoices (int layer);
    void slideTracks (int layer, Tracks&, int samples) const;
    void leaveTracksToRinging (int layer);
    void releaseSounding (int layer, bool all);
    void stopPlayer (int layer);
    void changeMode (int layer, Player::Mode);
    void nothingHeld (int layer);
    double layerBpm (int layer) const;
    double clockTick (int layer) const;
    double untilPattern (int layer) const;
    double stepLength (int layer) const;
    double stepSamples (int layer, int stepIndex) const;
    void runSilentOscillators (Voice&);
    void runSilentEnvelopes (Voice&);
    void startVoice (Voice&, int layer, int note, float velocity, float detune, int index);
    Voice* findVoice (int layer);
    void startDrones();
    void runLfos (Voice&, float dt);
    void updateVoice (Voice&, bool silent = false, bool starting = false);                   // control rate
    void renderVoice (Voice&, float* left, float* right, int n, int untilTick);

    double sr = 44100.0, osr = 88200.0, hostBpm = 0.0;
    static constexpr int osChunk = 1024;
    // One bus per layer: each layer has its own effect.
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampler[2];
    juce::AudioBuffer<float> hostChunk[2];
    Rev2Effects effects[2];
    std::array<juce::uint8, (size_t) Rev2Params::dataSize> lastProgram {};
    float fxMod[2][3] = {};                        // modulation of FX mix, param 1 and param 2, per layer
    juce::uint32 newestAge[2] = {};
    float lowestHz[2] = { 261.63f, 261.63f };
    void updateEffects();
    int latency = 0, osFactor = 2;
    float noiseScale = 1.0f, noiseCoeff = 1.0f;
    int hissPeriod = 96;
    float hissFastCoeff = 0.013f, hissFastScale = 0.02f;
    float gainFastCoeff = 0.023f, gainFastScale = 0.054f;
    float dcCoeff = 0.0001f, voiceDcCoeff = 0.0002f, auDcCoeff = 0.001f, dcState[2][2][2] = {};   // bus, stage, side
    struct FloorNoise { float pink[7] = {}; float lp = 0.0f, brown = 0.0f; };
    FloorNoise floorNoise[3];                           // shared, left only, right only
    juce::Random floorRandom, noiseRandom;
    std::vector<float> sharedNoise;       // one noise for all the voices, a stretch at a time (see renderVoice)
    float sideLean = 1.0f;
    float noiseFloorGain = 0.0f, floorHpCoeff = 0.0f, floorBrownCoeff = 0.0f, floorWhiteScale = 1.0f;
    // Audio Out mod source: what the voices of each layer put out together (after their VCAs),
    // kept for one control tick so every voice hears the others.
    float auRing[2][8192] = {};
    float auAcc[2][2048] = {};
    int auBase = 0, auDelay = 64, auLag = 200;
    Layer layers[2] {};
    int layerMode = 0, splitPoint = 60;
    bool splitAtKey = true;      // see layerPlays
    bool hasProgram = false;
    // The note an oscillator plays: with Key Follow off, as if the lowest C (MIDI 12) were held.
    // It is settled when the key goes down: a voice still ringing when the next patch loads stays
    // where the old patch's Key Follow had put it (300-patch play-through: Cats In Space, Key Follow
    // off, rings on at 16 Hz into Canadian, which has it on).
    static float oscNote (const Voice& v, int o)    { return v.oscNote[o]; }
    void holdNote (Voice& v, int note) const
    {
        v.note = note;
        for (int o = 0; o < 2; ++o)
            v.oscNote[o] = layers[v.layer].oscKey[o] ? (float) note : 12.0f;
    }
    void setLastPitch (int layer, int note)
    {
        lastPitch[layer] = (float) note;
        for (int o = 0; o < 2; ++o)
            lastOscPitch[layer][o] = layers[layer].oscKey[o] ? (float) note : 12.0f;
    }
    Voice voices[maxVoices];
    float subHang[maxVoices] {};                    // the last program's sub level still fading on each voice, as a share of the knob
    juce::uint32 clock = 0;
    float bend = 0.0f, modWheel = 0.0f, pressure = 0.0f;
    float breath = 0.0f, foot = 0.0f, expression = 0.0f;   // CC 2, 4 and 11
    bool sustainPedal = false;
    float lastPitch[2] = { 60.0f, 60.0f };
    float lastOscPitch[2][2] = { { 60.0f, 60.0f }, { 60.0f, 60.0f } };   // the same for each oscillator (see holdNote)
    // Unison: the keys held on each layer in the order they went down, and the one sounding.
    struct MonoKey { int note; float velocity; };
    MonoKey monoKeys[2][16] {};
    int monoCount[2] = { 0, 0 }, monoNote[2] = { -1, -1 };
    double monoWait[2] = { 0.0, 0.0 };       // samples until a retriggered unison note starts
    MonoKey monoWaitNote[2] {};
    bool stepping = false, monoWaitStep[2] = {};   // the note being started is a later step of a gated sequence, not a key
    bool monoForget (int layer, int note);
    int monoWinner (int layer) const;
    void monoMove (int layer, int note, bool ringing = false);
    int layerRobin[2] = { 0, 0 };
    juce::Random random;
    juce::int64 drawSeed = 0;                      // each note's own draws start from this and its number (see Voice::draw)
    juce::uint32 drawClock = 0;
    std::vector<int> offsets;
    Player players[2];
    bool seqPlaying = false;
    int tickPos = 0;
    juce::int64 sampleTime = 0;
};
