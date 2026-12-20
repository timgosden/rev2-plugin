#include "Rev2Engine.h"
#include "Rev2Params.h"

namespace
{
    constexpr float twoPi = juce::MathConstants<float>::twoPi;

    // Knob value (0-127) to seconds: about 1 ms up to about 10 s.
    // Envelope knob to seconds. Attack times measured on a real Rev2 by presetpatch.com
    // ("Prophet Rev2 Technical Details - Appendix"): 0 = 3 ms, 15 = 31 ms, 31 = 135 ms,
    // 63 = 605 ms, 95 = 1.83 s, 119 = 14.2 s, 127 = 24.7 s. Interpolated in the log domain.
    inline float knobToSeconds (int v)
    {
        static const float knob[] = { 0, 15, 31, 63, 95, 119, 127 };
        static const float secs[] = { 0.003f, 0.031f, 0.135f, 0.605f, 1.83f, 14.22f, 24.66f };
        const float x = (float) juce::jlimit (0, 127, v);
        int i = 0;
        while (i < 5 && x > knob[i + 1]) ++i;
        const float t = (x - knob[i]) / (knob[i + 1] - knob[i]);
        return secs[i] * std::pow (secs[i + 1] / secs[i], t);
    }
    // Sound On Sound's Rev2 review: delay tops out near 6 s, attack and decay near 25 s, release near 40 s.
    constexpr float delayScale = 0.25f, releaseScale = 1.6f;
    inline float semitonesToHz (float s)  { return 8.1758f * std::pow (2.0f, s / 12.0f); }

    inline float polyBlep (float t, float dt)
    {
        if (t < dt)         { t /= dt;             return t + t - t * t - 1.0f; }
        if (t > 1.0f - dt)  { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
        return 0.0f;
    }

    inline float oscillator (int shape, float phase, float inc, float width)
    {
        const auto saw = [&] { return 2.0f * phase - 1.0f - polyBlep (phase, inc); };
        const auto tri = [&] { return 4.0f * std::abs (phase - 0.5f) - 1.0f; };
        switch (shape)
        {
            case 1: return saw();
            case 2: return 0.5f * (saw() + tri());
            case 3: return tri();
            case 4:
            {
                float p2 = phase + 1.0f - width;
                if (p2 >= 1.0f) p2 -= 1.0f;
                return (phase < width ? 1.0f : -1.0f) + polyBlep (phase, inc) - polyBlep (p2, inc);
            }
            default: return 0.0f;
        }
    }

    // The ids the engine reads, resolved once to byte offsets.
    const char* const ids[] = {
        "osc1freq", "osc2freq", "osc1fine", "osc2fine", "osc1shape", "osc2shape", "osc1shapemod", "osc2shapemod",
        "osc1glide", "osc2glide", "osc1key", "osc2key", "osc1reset", "osc2reset", "sync", "glide", "slop", "mix", "noise", "sub",
        "cutoff", "reso", "keyamt", "audiomod", "poles",
        "fenvamt", "fenvvel", "fenvdelay", "fenvattack", "fenvdecay", "fenvsustain", "fenvrelease",
        "aenvamt", "aenvvel", "aenvdelay", "aenvattack", "aenvdecay", "aenvsustain", "aenvrelease",
        "env3amt", "env3vel", "env3delay", "env3attack", "env3decay", "env3sustain", "env3release", "env3dest", "env3repeat",
        "spread", "volume", "vcalevel", "panmode", "unison", "unisondetune", "unisonmode", "bendrange", "bpm",
        "wheelamt", "wheeldest", "pressamt", "pressdest", "velamt", "veldest", "layermode", "splitpoint" };
    enum Id {
        osc1freq, osc2freq, osc1fine, osc2fine, osc1shape, osc2shape, osc1shapemod, osc2shapemod,
        osc1glide, osc2glide, osc1key, osc2key, osc1reset, osc2reset, syncId, glideId, slopId, mixId, noiseId, subId,
        cutoffId, resoId, keyamt, audiomodId, poles,
        fenvamt, fenvvel, fenvdelay, fenvattack, fenvdecay, fenvsustain, fenvrelease,
        aenvamt, aenvvel, aenvdelay, aenvattack, aenvdecay, aenvsustain, aenvrelease,
        env3amt, env3vel, env3delay, env3attack, env3decay, env3sustain, env3release, env3dest, env3repeat,
        spreadId, volumeId, vcalevel, panmode, unisonId, unisondetune, unisonmode, bendrange, bpmId,
        wheelamt, wheeldest, pressamt, pressdest, velamt, veldest, layermodeId, splitpointId, numIds };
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
    reset();
}

void Rev2Engine::reset()
{
    for (auto& v : voices)
        v = Voice();
    bend = modWheel = pressure = 0.0f;
    sustainPedal = false;
}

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
    l.sync = get (syncId) != 0;   l.glideOn = get (glideId) != 0;
    l.slop = get (slopId);        l.mix = get (mixId);   l.noise = get (noiseId);   l.sub = get (subId);
    l.cutoff = get (cutoffId);    l.reso = get (resoId); l.keyAmt = get (keyamt);   l.audioMod = get (audiomodId);
    l.fourPole = get (poles) != 0;
    l.fenv = { get (fenvamt) - 127, get (fenvvel), get (fenvdelay), get (fenvattack), get (fenvdecay), get (fenvsustain), get (fenvrelease) };
    l.aenv = { get (aenvamt), get (aenvvel), get (aenvdelay), get (aenvattack), get (aenvdecay), get (aenvsustain), get (aenvrelease) };
    l.env3 = { get (env3amt) - 127, get (env3vel), get (env3delay), get (env3attack), get (env3decay), get (env3sustain), get (env3release) };
    l.env3Dest = get (env3dest);  l.env3Repeat = get (env3repeat) != 0;
    l.spread = get (spreadId);    l.volume = get (volumeId);  l.vcaLevel = get (vcalevel);  l.panFixed = get (panmode) != 0;
    l.unison = get (unisonId) != 0;  l.unisonDetune = get (unisondetune);
    l.unisonVoices = get (unisonmode) >= 16 ? 1 : get (unisonmode) + 1;
    l.bendRange = get (bendrange);   l.bpm = get (bpmId);
    l.wheel = { 13, get (wheelamt) - 127, get (wheeldest) };
    l.pressure = { 14, get (pressamt) - 127, get (pressdest) };
    l.velocity = { 18, get (velamt) - 127, get (veldest) };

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
}

void Rev2Engine::setProgram (const juce::uint8* data, int size)
{
    if (size < Rev2Params::dataSize)
        return;
    decodeLayer (layers[0], data, 0);
    decodeLayer (layers[1], data, Rev2Params::layerBOffset);
    layerMode = data[offsets[(size_t) layermodeId]];   // 0 normal, 1 stack, 2 split
    splitPoint = data[offsets[(size_t) splitpointId]];
    hasProgram = true;
}

//==============================================================================
float Rev2Engine::EnvState::advance (const Env& e, float dt, bool repeat)
{
    switch (stage)
    {
        case delay:
            time += dt;
            if (e.delay == 0 || time >= knobToSeconds (e.delay) * delayScale)
                stage = attack;
            break;
        case attack:
            level += dt / knobToSeconds (e.attack);
            if (level >= 1.0f) { level = 1.0f; stage = decay; }
            break;
        case decay:
        {
            const float target = (float) e.sustain / 127.0f;
            level = target + (level - target) * std::exp (-dt / (knobToSeconds (e.decay) * 0.25f));
            if (level - target < 0.001f)
            {
                level = target;
                stage = sustain;
                if (repeat) { stage = attack; }
            }
            break;
        }
        case sustain:
            level = (float) e.sustain / 127.0f;
            break;
        case release:
            level *= std::exp (-dt / (knobToSeconds (e.release) * releaseScale * 0.25f));
            if (level < 0.0005f) { level = 0.0f; stage = off; }
            break;
        case off:
            break;
    }
    return level;
}

//==============================================================================
Rev2Engine::Voice* Rev2Engine::findVoice (int layer)
{
    // In stack and split modes each layer gets half the voices, as on the hardware.
    const int first = layerMode == 0 ? 0 : layer * (maxVoices / 2);
    const int count = layerMode == 0 ? maxVoices : maxVoices / 2;

    Voice* oldest = nullptr;
    for (int i = 0; i < count; ++i)
    {
        auto& v = voices[first + (roundRobin + i) % count];
        if (! v.active)
        {
            roundRobin = (roundRobin + i + 1) % count;
            return &v;
        }
        if (oldest == nullptr || (! v.held && oldest->held) || (v.held == oldest->held && v.age < oldest->age))
            oldest = &v;
    }
    return oldest;
}

void Rev2Engine::startVoice (Voice& v, int layer, int note, float velocity, float detune, int index)
{
    const auto& l = layers[layer];
    const bool wasActive = v.active;
    v.active = true;  v.held = true;  v.sustained = false;
    v.layer = layer;  v.note = note;  v.velocity = velocity;  v.detuneCents = detune;  v.index = index;
    v.age = ++clock;
    v.glideFrom = l.glideOn ? lastPitch[layer] : (float) note;
    v.pitch = v.glideFrom;
    v.pan = l.panFixed ? ((int) (&v - voices) % 2 == 0 ? -1.0f : 1.0f) : (index % 2 == 0 ? -1.0f : 1.0f);

    for (int o = 0; o < 2; ++o)
        if (l.oscReset[o] || ! wasActive)
            v.phase[o] = l.oscReset[o] ? 0.0f : random.nextFloat();
    if (! wasActive)
    {
        v.s[0] = v.s[1] = v.s[2] = v.s[3] = 0.0f;
        v.gain = 0.0f;
        v.fenv.level = v.aenv.level = v.env3.level = 0.0f;
    }
    v.fenv.noteOn();  v.aenv.noteOn();  v.env3.noteOn();
    for (int i = 0; i < 4; ++i)
        if (l.lfo[i].keySync)
            v.lfoPhase[i] = 0.0f;
        else if (! wasActive)
            v.lfoPhase[i] = random.nextFloat();
    updateVoice (v);
    v.g = v.gTarget;
}

void Rev2Engine::noteOn (int note, float velocity)
{
    if (! hasProgram)
        return;

    for (int layer = 0; layer < 2; ++layer)
    {
        const bool plays = layerMode == 0 ? layer == 0
                         : layerMode == 1 ? true
                         : (layer == 0 ? note < splitPoint : note >= splitPoint);
        if (! plays)
            continue;

        const auto& l = layers[layer];
        if (l.unison)
        {
            // Mono: every unison voice moves to the new note.
            const int n = juce::jmin (l.unisonVoices, layerMode == 0 ? maxVoices : maxVoices / 2);
            const int first = layerMode == 0 ? 0 : layer * (maxVoices / 2);
            for (int i = 0; i < (layerMode == 0 ? maxVoices : maxVoices / 2); ++i)
                if (i >= n && voices[first + i].layer == layer)
                    voices[first + i].active = false;
            for (int i = 0; i < n; ++i)
                startVoice (voices[first + i], layer, note, velocity,
                            ((float) i - (float) (n - 1) * 0.5f) * (float) l.unisonDetune * 1.6f, i);
        }
        else if (auto* v = findVoice (layer))
        {
            startVoice (*v, layer, note, velocity, 0.0f, (int) (clock & 0xffff));
        }
        lastPitch[layer] = (float) note;
    }
}

void Rev2Engine::noteOff (int note)
{
    for (auto& v : voices)
        if (v.active && v.held && v.note == note)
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

void Rev2Engine::handleMidi (const juce::MidiMessage& m)
{
    if (m.isNoteOn())                 noteOn (m.getNoteNumber(), m.getFloatVelocity());
    else if (m.isNoteOff())           noteOff (m.getNoteNumber());
    else if (m.isPitchWheel())        bend = (float) (m.getPitchWheelValue() - 8192) / 8192.0f;
    else if (m.isChannelPressure())   pressure = (float) m.getChannelPressureValue() / 127.0f;
    else if (m.isAllNotesOff() || m.isAllSoundOff())
    {
        for (auto& v : voices)
            if (v.active) { v.held = false; v.fenv.noteOff(); v.aenv.noteOff(); v.env3.noteOff(); }
    }
    else if (m.isController())
    {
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

//==============================================================================
// Runs every `tick` samples per voice: envelopes, LFOs, the mod matrix, then the
// values the audio loop needs.
void Rev2Engine::updateVoice (Voice& v)
{
    const auto& l = layers[v.layer];
    const float dt = (float) tick / (float) sr;

    const float fenv = v.fenv.advance (l.fenv, dt, false);
    const float aenv = v.aenv.advance (l.aenv, dt, false);
    const float env3 = v.env3.advance (l.env3, dt, l.env3Repeat);
    if (v.aenv.stage == EnvState::off)
    {
        v.gainTarget = 0.0f;
        if (v.gain < 0.0002f)
            v.active = false;
        return;
    }

    // LFOs
    const double bpm = hostBpm > 1.0 ? hostBpm : (double) juce::jmax (30, l.bpm);
    static const float steps[] = { 32, 16, 8, 6, 4, 3, 2, 1.5f, 1, 0.6667f, 0.5f, 0.3333f, 0.25f, 0.1667f, 0.125f, 0.0625f };
    for (int i = 0; i < 4; ++i)
    {
        const auto& lfo = l.lfo[i];
        float hz = lfo.sync ? (float) (bpm / 60.0 * 4.0) / steps[juce::jlimit (0, 15, lfo.rate)]
                            // DSI's manuals for this engine family: 0 is one cycle in 30 s, rising to
                            // 8 Hz at 89; from 90 it steps in semitones, 8.18 Hz up to 261.6 Hz at 150.
                            : lfo.rate >= 90 ? semitonesToHz ((float) (lfo.rate - 90))
                                             : 0.0333f * std::pow (240.0f, (float) lfo.rate / 89.0f);
        hz *= v.lfoFreqMul[i];
        v.lfoPhase[i] += hz * dt;
        if (v.lfoPhase[i] >= 1.0f)
        {
            v.lfoPhase[i] -= std::floor (v.lfoPhase[i]);
            v.lfoHold[i] = random.nextFloat() * 2.0f - 1.0f;
        }
        const float p = v.lfoPhase[i];
        switch (lfo.shape)
        {
            case 0:  v.lfoValue[i] = 1.0f - 4.0f * std::abs (p - 0.5f); break;   // triangle
            case 1:  v.lfoValue[i] = 2.0f * p - 1.0f; break;                     // sawtooth
            case 2:  v.lfoValue[i] = 1.0f - 2.0f * p; break;                     // reverse saw
            case 3:  v.lfoValue[i] = p < 0.5f ? 1.0f : -1.0f; break;             // square
            default: v.lfoValue[i] = v.lfoHold[i]; break;                        // random
        }
    }

    // Mod matrix
    struct Sum
    {
        float osc[2] = {}, mix = 0, noise = 0, sub = 0, pw[2] = {}, cutoff = 0, reso = 0, audioMod = 0, vca = 0, pan = 0;
        float lfoFreq[4] = {}, lfoAmt[4] = {}, fenvAmt = 0, aenvAmt = 0, env3Amt = 0;
    } sum;

    // Pitch depth, measured on a real Rev2 (presetpatch.com): an LFO amount of 8 is one
    // semitone, a mod matrix amount of 2 is one semitone. x arrives as amount / 127.
    float pitchRange = 63.5f;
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
            case 7:  sum.pw[0] += x * 0.5f; break;
            case 8:  sum.pw[1] += x * 0.5f; break;
            case 9:  sum.pw[0] += x * 0.5f; sum.pw[1] += x * 0.5f; break;
            case 10: sum.cutoff += x * 100.0f; break;
            case 11: sum.reso += x; break;
            case 12: sum.audioMod += x; break;
            case 13: sum.vca += x; break;
            case 14: sum.pan += x; break;
            case 15: case 16: case 17: case 18: sum.lfoFreq[dest - 15] += x; break;
            case 19: for (auto& f : sum.lfoFreq) f += x; break;
            case 20: case 21: case 22: case 23: sum.lfoAmt[dest - 20] += x; break;
            case 24: for (auto& a : sum.lfoAmt) a += x; break;
            case 25: sum.fenvAmt += x; break;
            case 26: sum.aenvAmt += x; break;
            case 27: sum.env3Amt += x; break;
            case 28: sum.fenvAmt += x; sum.aenvAmt += x; sum.env3Amt += x; break;
            default: break;
        }
    };

    auto source = [&] (int s) -> float
    {
        switch (s)
        {
            case 5: case 6: case 7: case 8: return v.lfoValue[s - 5];
            case 9:  return fenv;
            case 10: return aenv;
            case 11: return env3;
            case 12: return bend;
            case 13: return modWheel;
            case 14: return pressure;
            case 18: return v.velocity;
            case 19: return ((float) v.note - 60.0f) / 60.0f;
            case 20: return random.nextFloat() * 2.0f - 1.0f;
            case 21: return 1.0f;
            default: return 0.0f;
        }
    };

    for (const auto& m : l.mod)
        if (m.source != 0 && m.dest != 0 && m.amount != 0)
            apply (m.dest, source (m.source) * (float) m.amount / 127.0f);
    for (const auto* m : { &l.wheel, &l.pressure, &l.velocity })
        if (m->dest != 0 && m->amount != 0)
            apply (m->dest, source (m->source) * (float) m->amount / 127.0f);
    for (int i = 0; i < 4; ++i)
        if (l.lfo[i].dest != 0)
        {
            pitchRange = 127.0f / 8.0f;
            apply (l.lfo[i].dest, v.lfoValue[i] * juce::jlimit (0.0f, 1.0f, (float) l.lfo[i].amount / 127.0f + v.lfoAmtAdd[i]));
            pitchRange = 63.5f;
        }
    {
        // Velocity adds to the envelope amount (it does not scale it): 56 of the 62 factory
        // programs with a low amp envelope amount rely on velocity to be heard at all.
        const float velAdd = (float) l.env3.velocity / 127.0f * v.velocity;
        if (l.env3Dest != 0)
            apply (l.env3Dest, env3 * juce::jlimit (-1.0f, 1.0f, (float) l.env3.amount / 127.0f + sum.env3Amt + velAdd));
    }
    for (int i = 0; i < 4; ++i)
    {
        v.lfoFreqMul[i] = std::pow (2.0f, sum.lfoFreq[i] * 4.0f);
        v.lfoAmtAdd[i] = sum.lfoAmt[i];
    }

    // Pitch
    if (l.glideOn)
    {
        const float time = knobToSeconds (juce::jmax (l.oscGlide[0], l.oscGlide[1])) * 0.3f;
        v.pitch += ((float) v.note - v.pitch) * (1.0f - std::exp (-dt / juce::jmax (0.001f, time)));
    }
    else
        v.pitch = (float) v.note;

    for (int o = 0; o < 2; ++o)
    {
        if (random.nextFloat() < dt * 3.0f)
            v.driftTarget[o] = (random.nextFloat() * 2.0f - 1.0f) * (float) l.slop * 0.25f; // cents
        v.drift[o] += (v.driftTarget[o] - v.drift[o]) * dt * 2.0f;

        const float base = l.oscKey[o] ? v.pitch : 60.0f;
        const float semis = base + (float) (l.oscFreq[o] - 24) + ((float) l.oscFine[o] - 50.0f) / 100.0f
                          + bend * (float) l.bendRange + (v.detuneCents + v.drift[o]) / 100.0f + sum.osc[o];
        v.inc[o] = juce::jlimit (0.00001f, 0.45f, semitonesToHz (semis) / (float) sr);
        v.pw[o] = juce::jlimit (0.03f, 0.97f, (float) l.oscShapeMod[o] / 99.0f + sum.pw[o]);
    }

    const float mix = juce::jlimit (0.0f, 1.0f, (float) l.mix / 127.0f + sum.mix);
    v.mixA = 1.0f - mix;
    v.mixB = mix;
    v.subLevel = juce::jlimit (0.0f, 1.0f, (float) l.sub / 127.0f + sum.sub);
    v.noiseLevel = juce::jlimit (0.0f, 1.0f, (float) l.noise / 127.0f + sum.noise);

    // Filter
    {
        const float envAmt = juce::jlimit (-1.0f, 1.0f, (float) l.fenv.amount / 127.0f + sum.fenvAmt
                                                         + (float) l.fenv.velocity / 127.0f * v.velocity);
        // Measured on a real Rev2 (presetpatch.com): cutoff moves in semitones, 96 is middle C
        // (0 is about 1 Hz), and a key amount of 64 tracks the keyboard 1:1, counted from an
        // octave below MIDI note 0, so cutoff 24 with key amount 64 plays in tune.
        const float semis = (float) l.cutoff + (v.pitch + 12.0f) * (float) l.keyAmt / 64.0f
                          + fenv * envAmt * 164.0f + sum.cutoff;
        const float hz = juce::jlimit (4.0f, (float) sr * 0.45f, semitonesToHz (semis - 36.0f));
        v.gTarget = std::tan (juce::MathConstants<float>::pi * hz / (float) sr);
        const float reso = juce::jlimit (0.0f, 1.0f, (float) l.reso / 127.0f + sum.reso);
        v.k = reso * (l.fourPole ? 4.0f : 2.6f);
        v.audioMod = juce::jlimit (0.0f, 1.0f, (float) l.audioMod / 127.0f + sum.audioMod);
    }

    // Amp and pan
    {
        const float envAmt = juce::jlimit (0.0f, 1.0f, (float) l.aenv.amount / 127.0f + sum.aenvAmt
                                                        + (float) l.aenv.velocity / 127.0f * v.velocity);
        const float level = juce::jlimit (0.0f, 1.0f, (float) l.vcaLevel / 127.0f + aenv * envAmt + sum.vca);
        v.gainTarget = level * level * (float) l.volume / 127.0f;

        const float pan = juce::jlimit (-1.0f, 1.0f, v.pan * (float) l.spread / 127.0f + sum.pan);
        const float angle = (pan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        v.panL = std::cos (angle);
        v.panR = std::sin (angle);
    }
}

void Rev2Engine::renderVoice (Voice& v, float* left, float* right, int n)
{
    const auto& l = layers[v.layer];
    const float gStep = (v.gTarget - v.g) / (float) n;
    const float gainStep = (v.gainTarget - v.gain) / (float) n;
    const bool fourPole = l.fourPole;

    for (int i = 0; i < n; ++i)
    {
        // Oscillators. On the Rev2, sync resets oscillator 1 each time oscillator 2 wraps.
        v.phase[1] += v.inc[1];
        bool wrapped = false;
        if (v.phase[1] >= 1.0f) { v.phase[1] -= 1.0f; wrapped = true; }
        v.phase[0] += v.inc[0];
        if (v.phase[0] >= 1.0f) v.phase[0] -= 1.0f;
        if (l.sync && wrapped)
            v.phase[0] = juce::jmin (0.999f, v.phase[1] * v.inc[0] / v.inc[1]);
        v.subPhase += v.inc[0] * 0.5f;
        if (v.subPhase >= 1.0f) v.subPhase -= 1.0f;

        const float o1 = oscillator (l.oscShape[0], v.phase[0], v.inc[0], v.pw[0]);
        const float o2 = oscillator (l.oscShape[1], v.phase[1], v.inc[1], v.pw[1]);
        const float sub = v.subLevel > 0.0f ? (v.subPhase < 0.5f ? 1.0f : -1.0f) * v.subLevel : 0.0f;
        const float noise = v.noiseLevel > 0.0f ? (random.nextFloat() * 2.0f - 1.0f) * v.noiseLevel : 0.0f;
        const float in = (o1 * v.mixA + o2 * v.mixB + sub + noise) * 0.5f;

        // Low-pass ladder (zero-delay feedback, one soft clip in the loop)
        v.g += gStep;
        float g = v.g;
        if (v.audioMod > 0.0f)
            g = juce::jlimit (0.0005f, 3.0f, g * (1.0f + o1 * v.audioMod * 0.9f));
        const float a = 1.0f / (1.0f + g), G = g * a;
        const float S = fourPole ? a * (G * G * G * v.s[0] + G * G * v.s[1] + G * v.s[2] + v.s[3])
                                 : a * (G * v.s[0] + v.s[1]);
        const float feedbackGain = fourPole ? G * G * G * G : G * G;
        float x = std::tanh ((in - v.k * S) / (1.0f + v.k * feedbackGain));
        const int stages = fourPole ? 4 : 2;
        for (int st = 0; st < stages; ++st)
        {
            const float vv = (x - v.s[st]) * G;
            x = vv + v.s[st];
            v.s[st] = x + vv;
        }

        v.gain += gainStep;
        const float out = x * v.gain * (1.0f + v.k * 0.25f); // make up some of the level resonance takes away
        left[i] += out * v.panL;
        right[i] += out * v.panR;
    }

    if (! std::isfinite (v.s[0] + v.s[1] + v.s[2] + v.s[3]))
        v.s[0] = v.s[1] = v.s[2] = v.s[3] = 0.0f;
}

void Rev2Engine::render (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int numSamples)
{
    if (buffer.getNumChannels() < 2)
        return;
    auto* left = buffer.getWritePointer (0);
    auto* right = buffer.getWritePointer (1);
    juce::FloatVectorOperations::clear (left, numSamples);
    juce::FloatVectorOperations::clear (right, numSamples);

    auto event = midi.cbegin();
    for (int pos = 0; pos < numSamples; pos += tick)
    {
        const int n = juce::jmin (tick, numSamples - pos);
        for (; event != midi.cend() && (*event).samplePosition < pos + n; ++event)
            handleMidi ((*event).getMessage());

        for (auto& v : voices)
        {
            if (! v.active)
                continue;
            updateVoice (v);
            if (v.active)
                renderVoice (v, left + pos, right + pos, n);
        }
    }

    for (int i = 0; i < numSamples; ++i)
    {
        left[i] = std::tanh (left[i] * 0.7f);
        right[i] = std::tanh (right[i] * 0.7f);
    }
}
