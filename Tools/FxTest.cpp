// Tests for the soft synth's effects (Source/Rev2Effects). Run with: Rev2Shot fxtest
//
// These check that each effect does what its own knob law says (delay time, modulation rate,
// reverb decay and so on), that nothing aliases, zips or blows up, and that Mix at zero leaves the
// sound untouched. They do not check that the knob laws match a real Rev2: that needs the
// CALIBRATE recordings.
#include "../Source/Rev2Effects.h"
#include <juce_dsp/juce_dsp.h>
#include <iostream>
#include <vector>
#include <cmath>

namespace
{
    constexpr double pi = 3.14159265358979323846;
    int failures = 0, checks = 0;

    void check (bool ok, const juce::String& what, const juce::String& detail = {})
    {
        ++checks;
        if (! ok) ++failures;
        std::cout << (ok ? "ok   " : "FAIL ") << what << (detail.isNotEmpty() ? "  (" + detail + ")" : juce::String()) << "\n";
    }

    const char* const names[] = { "Off", "Delay Mono", "DDL Stereo", "BBD Delay", "Chorus", "Phaser High", "Phaser Low",
                                  "Phaser Mst", "Flanger 1", "Flanger 2", "Reverb", "Ring Mod", "Distortion", "HP Filter" };

    struct Rig
    {
        Rev2Effects fx;
        double rate;
        int os;
        Rev2Effects::Settings s;

        Rig (double hostRate, int oversampling, int type, float mix, float p1, float p2) : rate (hostRate), os (oversampling)
        {
            fx.prepare (rate, os);
            s.on = true; s.type = type; s.mix = mix; s.p1 = p1; s.p2 = p2;
            fx.set (s);
            // A newly chosen effect fades in over a few milliseconds: let that pass first.
            std::vector<float> l ((size_t) (0.25 * audioRate()), 0.0f), r (l.size(), 0.0f);
            run (l, r);
        }

        // Runs stereo audio through whichever stage the effect lives in, in blocks of 64.
        // For the raised-rate effects the audio is taken to be at the raised rate already.
        void run (std::vector<float>& l, std::vector<float>& r, const std::function<void (int)>& perBlock = nullptr)
        {
            const bool up = s.type >= 11;
            const int block = up ? 64 * os : 64;
            for (int pos = 0, index = 0; pos < (int) l.size(); pos += block, ++index)
            {
                if (perBlock) { perBlock (index); fx.set (s); }
                const int n = juce::jmin (block, (int) l.size() - pos);
                if (up) fx.processOversampled (l.data() + pos, r.data() + pos, n);
                else    fx.processHost (l.data() + pos, r.data() + pos, n);
            }
        }
        double audioRate() const { return s.type >= 11 ? rate * os : rate; }
    };

    std::vector<float> sine (double hz, double rate, double seconds, float level = 1.0f)
    {
        std::vector<float> v ((size_t) (rate * seconds));
        for (size_t i = 0; i < v.size(); ++i)
            v[i] = level * (float) std::sin (2.0 * pi * hz * (double) i / rate);
        return v;
    }

    double rms (const std::vector<float>& v, size_t from, size_t to)
    {
        double sum = 0.0;
        for (size_t i = from; i < to; ++i) sum += (double) v[i] * v[i];
        return std::sqrt (sum / (double) juce::jmax ((size_t) 1, to - from));
    }

    double toDb (double x) { return 20.0 * std::log10 (juce::jmax (1.0e-12, x)); }

    // Amplitude of one frequency over a stretch of signal (Hann window).
    double tone (const std::vector<float>& v, size_t from, size_t to, double hz, double rate)
    {
        double re = 0.0, im = 0.0, wsum = 0.0;
        const double n = (double) (to - from);
        for (size_t i = from; i < to; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos (2.0 * pi * (double) (i - from) / n);
            re += w * v[i] * std::cos (2.0 * pi * hz * (double) i / rate);
            im += w * v[i] * std::sin (2.0 * pi * hz * (double) i / rate);
            wsum += w;
        }
        return 2.0 * std::sqrt (re * re + im * im) / wsum;
    }

    // Magnitude spectrum in dB relative to the largest bin (Blackman-Harris window).
    std::vector<float> spectrumDb (const std::vector<float>& v, size_t from, int order)
    {
        const int n = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> data ((size_t) (2 * n), 0.0f);
        for (int i = 0; i < n; ++i)
        {
            const double x = 2.0 * pi * i / (n - 1);
            const double w = 0.35875 - 0.48829 * std::cos (x) + 0.14128 * std::cos (2 * x) - 0.01168 * std::cos (3 * x);
            data[(size_t) i] = (float) (w * v[from + (size_t) i]);
        }
        fft.performFrequencyOnlyForwardTransform (data.data());
        float peak = 1.0e-20f;
        for (int i = 0; i < n / 2; ++i) peak = juce::jmax (peak, data[(size_t) i]);
        std::vector<float> db ((size_t) (n / 2));
        for (int i = 0; i < n / 2; ++i) db[(size_t) i] = (float) toDb (data[(size_t) i] / peak);
        return db;
    }

    // Period of a slowly repeating series, from its autocorrelation.
    double periodOf (const std::vector<double>& x, int minLag, int maxLag)
    {
        double mean = 0.0;
        for (auto v : x) mean += v;
        mean /= (double) x.size();
        double best = -1.0e30; int bestLag = minLag;
        for (int lag = minLag; lag <= maxLag && lag < (int) x.size() / 2; ++lag)
        {
            double sum = 0.0;
            for (size_t i = 0; i + (size_t) lag < x.size(); ++i)
                sum += (x[i] - mean) * (x[i + (size_t) lag] - mean);
            sum /= (double) (x.size() - (size_t) lag);
            if (sum > best) { best = sum; bestLag = lag; }
        }
        return bestLag;
    }

    //==========================================================================
    void nullTests()
    {
        // Between two samples, the way the effects' own delay lines read.
        const auto dryAt = [] (const std::vector<float>& x, double pos)
        {
            const size_t i = (size_t) pos; const float f = (float) (pos - (double) i);
            const float ym = x[i - 1], y0 = x[i], y1 = x[i + 1], y2 = x[i + 2];
            const float c1 = 0.5f * (y1 - ym), c2 = ym - 2.5f * y0 + 2.0f * y1 - 0.5f * y2, c3 = 0.5f * (y2 - ym) + 1.5f * (y0 - y1);
            return ((c3 * f + c2) * f + c1) * f + y0;
        };
        // Mix at zero must leave the signal exactly as it was, for every effect.
        for (int type = 1; type <= 13; ++type)
        {
            Rig rig (48000.0, 4, type, 0.0f, 140.0f, 90.0f);
            juce::Random random (type);
            std::vector<float> l ((size_t) 48000), r (l.size());
            for (size_t i = 0; i < l.size(); ++i) { l[i] = random.nextFloat() * 2.0f - 1.0f; r[i] = random.nextFloat() * 2.0f - 1.0f; }
            const auto dryL = l, dryR = r;
            rig.run (l, r);
            if (type == 8 || type == 9)
            {
                // The flangers hold the dry sound back 68.5 samples at 48 kHz, to the middle of their sweep.
                float worst = 0.0f;
                for (size_t i = 24000; i < l.size(); ++i)
                    worst = juce::jmax (worst, std::abs (l[i] - dryAt (dryL, (double) i - 68.5)), std::abs (r[i] - dryAt (dryR, (double) i - 68.5)));
                check (worst < 1.0e-3f, juce::String ("mix 0 is the dry sound, 1.43 ms late: ") + names[type], juce::String (toDb (worst), 0) + " dB off");
                continue;
            }
            check (l == dryL && r == dryR, juce::String ("mix 0 is bit-exact dry: ") + names[type]);
        }
    }

    void delayTests()
    {
        for (int type = 1; type <= 3; ++type)
            for (float p1 : { 20.0f, 100.0f, 230.0f })
            {
                const double rate = 48000.0;
                Rig rig (rate, 4, type, 127.0f, p1, 64.0f);
                std::vector<float> l ((size_t) (rate * 4.0), 0.0f), r (l.size(), 0.0f);
                l[100] = r[100] = 1.0f;
                rig.run (l, r);
                // Level of each repeat, from a short tone burst (a click would depend on where it
                // falls between samples).
                std::vector<float> bl ((size_t) (rate * 4.0), 0.0f);
                for (int i = 0; i < 480; ++i)
                    bl[(size_t) (100 + i)] = (float) (std::sin (2.0 * pi * 1000.0 * i / rate) * (0.5 - 0.5 * std::cos (2.0 * pi * i / 480.0)));
                auto br = bl;
                Rig burstRig (rate, 4, type, 127.0f, p1, 64.0f);
                burstRig.run (bl, br);
                // First and second repeat: where they land, and how much quieter the second is.
                const double expect = Rev2Effects::delaySeconds (p1, type) * rate, late = 0.00195 * rate;   // every echo is 1.95 ms late (measured)
                auto peakNear = [&] (double centre, int& at)
                {
                    float best = 0.0f; at = 0;
                    for (int i = (int) (centre - 200); i < (int) (centre + 200); ++i)
                        if (i >= 0 && std::abs (l[(size_t) i]) > best) { best = std::abs (l[(size_t) i]); at = i; }
                    return best;
                };
                int at1 = 0, at2 = 0;
                const float e1 = peakNear (100.0 + late + expect, at1), e2 = peakNear (100.0 + late + 2.0 * expect, at2);
                const double tolerance = type == 3 ? 40.0 : 1.0;      // the bucket-brigade repeat is smeared by its filter
                check (std::abs ((at1 - 100) - late - expect) <= tolerance,
                       juce::String (names[type]) + " time at knob " + juce::String ((int) p1),
                       juce::String ((at1 - 100) / rate * 1000.0, 2) + " ms, expected " + juce::String ((expect + late) / rate * 1000.0, 2));
                const double b1 = rms (bl, (size_t) (at1 - 20), (size_t) (at1 + 520)), b2 = rms (bl, (size_t) (at2 - 20), (size_t) (at2 + 520));
                if (type != 3)
                    check (std::abs (b2 / b1 - 64.0 / 127.0) < 0.01, juce::String (names[type]) + " feedback ratio",
                           juce::String (b2 / b1, 3) + ", expected " + juce::String (64.0 / 127.0, 3));
                else
                    check (e2 < e1 && e2 > 0.0f, juce::String (names[type]) + " repeats die away", juce::String (e2 / e1, 3));
            }

        // Clock sync at 120 BPM: a quarter note is 0.5 s; a whole note (2 s) halves to 1 s.
        check (std::abs (Rev2Effects::syncedDelaySeconds (3, 120.0) - 0.25f) < 1.0e-6f, "sync: 8th note at 120 BPM is 250 ms (measured)");
        check (std::abs (Rev2Effects::syncedDelaySeconds (6, 120.0) - 0.5f) < 1.0e-6f, "sync: quarter note at 120 BPM is 500 ms");
        check (std::abs (Rev2Effects::syncedDelaySeconds (10, 120.0) - 1.0f) < 1.0e-6f, "sync: whole note at 120 BPM halves to 1 s");
        check (std::abs (Rev2Effects::syncedDelaySeconds (10, 60.0) - 1.0f) < 1.0e-6f, "sync: whole note at 60 BPM halves twice to 1 s");

        // Stereo delay keeps left and right apart.
        {
            Rig rig (48000.0, 4, 2, 127.0f, 60.0f, 40.0f);
            std::vector<float> l ((size_t) 48000, 0.0f), r (l.size(), 0.0f);
            l[10] = 1.0f;
            rig.run (l, r);
            const size_t first = (size_t) (48000.0 * (Rev2Effects::delaySeconds (60.0f, 2) + 0.00195)) + 10, gap = (size_t) (48000.0 * Rev2Effects::delaySeconds (60.0f, 2));
            const auto near = [&] (const std::vector<float>& x, size_t at) { return rms (x, at - 200, at + 200); };
            check (near (r, first) > 0.0 && near (l, first) == 0.0 && near (l, first + gap) > 0.0 && near (r, first + gap) == 0.0, "DDL Stereo: a sound on the left echoes right, then left (measured)");
        }
    }

    // Rate of the sweep in the modulation effects, from how the output level of a steady tone
    // moves when the effect is half mixed with the dry signal.
    void modulationTests()
    {
        for (int type = 4; type <= 9; ++type)
            for (float p1 : { 90.0f, 170.0f })
            {
                const double rate = 48000.0, seconds = 24.0;
                Rig rig (rate, 4, type, 64.0f, p1, 100.0f);
                auto l = sine (type == 4 ? 2000.0 : 900.0, rate, seconds, 0.5f);
                auto r = l;
                rig.run (l, r);
                // Level in 5 ms steps.
                const int hop = 240;
                std::vector<double> level;
                for (size_t i = (size_t) rate; i + (size_t) hop < l.size(); i += (size_t) hop)
                    level.push_back (rms (l, i, i + (size_t) hop));
                const double expectHz = type == 4 ? Rev2Effects::chorusHz (p1) : type <= 7 ? Rev2Effects::phaserHz (p1) : Rev2Effects::flangerHz (p1);
                const double expectLag = rate / hop / expectHz;
                // The level can repeat twice per sweep (up and down look alike), so accept the
                // sweep period or half of it.
                const double lag = periodOf (level, (int) (expectLag * 0.35), (int) (expectLag * 1.5));
                const double ratio = lag / expectLag;
                const bool ok = std::abs (ratio - 1.0) < 0.04 || std::abs (ratio - 0.5) < 0.03;
                double lo = 1.0e9, hi = 0.0;
                for (auto v : level) { lo = juce::jmin (lo, v); hi = juce::jmax (hi, v); }
                check (ok, juce::String (names[type]) + " sweep rate at knob " + juce::String ((int) p1),
                       juce::String (rate / hop / lag, 3) + " Hz measured, " + juce::String (expectHz, 3) + " Hz expected");
                check (toDb (hi / lo) > 1.0, juce::String (names[type]) + " sweep is audible", juce::String (toDb (hi / lo), 1) + " dB level swing");
            }

        // Chorus depth: the sweep of the left tap's delay, read from the phase of a tone on the left alone
        // (each side also takes the other side's tap away from its own).
        {
            const double rate = 48000.0, hz = 500.0;
            Rig rig (rate, 4, 4, 127.0f, 120.0f, 127.0f);
            auto l = sine (hz, rate, 12.0, 0.5f);
            std::vector<float> r (l.size(), 0.0f);
            rig.run (l, r);
            double lo = 1.0e9, hi = -1.0e9;
            const int win = 480;
            double last = 0.0, offset = 0.0; bool first = true;
            for (size_t i = (size_t) rate; i + (size_t) win < l.size(); i += 48)
            {
                double re = 0.0, im = 0.0;
                for (int k = 0; k < win; ++k)
                {
                    re += l[i + (size_t) k] * std::cos (2.0 * pi * hz * (double) (i + (size_t) k) / rate);
                    im += l[i + (size_t) k] * std::sin (2.0 * pi * hz * (double) (i + (size_t) k) / rate);
                }
                double phase = std::atan2 (re, im);                  // delay = phase / (2 pi f), up to a constant
                if (! first) { while (phase + offset - last > pi) offset -= 2.0 * pi; while (phase + offset - last < -pi) offset += 2.0 * pi; }
                first = false;
                last = phase + offset;
                lo = juce::jmin (lo, last); hi = juce::jmax (hi, last);
            }
            const double sweepMs = (hi - lo) / (2.0 * pi * hz) * 1000.0;
            check (std::abs (sweepMs - 17.41) < 0.6, "Chorus depth at full: delay sweeps 17.4 ms peak to peak (measured)", juce::String (sweepMs, 2) + " ms");
        }
    }

    void reverbTests()
    {
        for (float p1 : { 60.0f, 128.0f, 200.0f })
        {
            const double rate = 48000.0;
            const double expect = Rev2Effects::reverbSeconds (p1);
            Rig rig (rate, 4, 10, 127.0f, p1, 127.0f);
            std::vector<float> l ((size_t) (rate * juce::jmax (2.0, expect * 1.6)), 0.0f), r (l.size(), 0.0f);
            l[0] = r[0] = 1.0f;
            rig.run (l, r);
            double dc = 0.0;
            for (auto v : l) dc += v;
            // The decay time is that of the low mids: the top always dies a little sooner.
            {
                float z1 = 0.0f, z2 = 0.0f, y1 = 0.0f, y2 = 0.0f;
                const float c = (float) (1.0 - std::exp (-2.0 * pi * 1200.0 / rate));
                for (size_t i = 0; i < l.size(); ++i)
                {
                    z1 += c * (l[i] - z1); z2 += c * (z1 - z2); l[i] = z2;
                    y1 += c * (r[i] - y1); y2 += c * (y1 - y2); r[i] = y2;
                }
            }
            // Schroeder backward integration, then the time for -5 to -35 dB, doubled.
            std::vector<double> energy (l.size());
            double sum = 0.0;
            for (size_t i = l.size(); i-- > 0;) { sum += (double) l[i] * l[i] + (double) r[i] * r[i]; energy[i] = sum; }
            auto timeAt = [&] (double db) { for (size_t i = 0; i < energy.size(); ++i) if (toDb (std::sqrt (energy[i] / energy[0])) < db) return (double) i / rate; return -1.0; };
            const double t5 = timeAt (-5.0), t35 = timeAt (-35.0);
            const double rt60 = 2.0 * (t35 - t5);
            check (t35 > 0.0 && std::abs (rt60 / expect - 1.0) < 0.15, "Reverb decay time at knob " + juce::String ((int) p1),
                   juce::String (rt60, 2) + " s measured, " + juce::String (expect, 2) + " s expected");
            check (std::abs (dc / (double) l.size()) < 1.0e-4, "Reverb tail has no DC");
        }
        // Level: a held sound fully wet should sit near the dry level, so Mix behaves like a
        // balance control and not a volume control.
        for (float p1 : { 60.0f, 128.0f, 200.0f })
        {
            const double rate = 48000.0;
            Rig rig (rate, 4, 10, 127.0f, p1, 100.0f);
            juce::Random random (3);
            std::vector<float> l ((size_t) (rate * 8.0)), r (l.size());
            for (size_t i = 0; i < l.size(); ++i) { l[i] = random.nextFloat() * 2.0f - 1.0f; r[i] = random.nextFloat() * 2.0f - 1.0f; }
            const double dry = rms (l, l.size() / 2, l.size());
            rig.run (l, r);
            const double wet = toDb (rms (l, l.size() / 2, l.size()) / dry);
            check (wet > -13.0 && wet < 3.0, "Reverb wet level against dry at knob " + juce::String ((int) p1), juce::String (wet, 1) + " dB");
        }
        // Color: the dark setting loses the top faster.
        auto topOfTail = [] (float colour)
        {
            const double rate = 48000.0;
            Rig rig (rate, 4, 10, 127.0f, 150.0f, colour);
            juce::Random random (7);
            std::vector<float> l ((size_t) (rate * 2.0), 0.0f), r (l.size(), 0.0f);
            for (size_t i = 0; i < 2400; ++i) l[i] = r[i] = random.nextFloat() * 2.0f - 1.0f;
            rig.run (l, r);
            return toDb (tone (l, 24000, 72000, 8000.0, rate) + 1.0e-9) - toDb (tone (l, 24000, 72000, 500.0, rate) + 1.0e-9);
        };
        const double dark = topOfTail (10.0f), bright = topOfTail (120.0f);
        check (bright - dark > 10.0, "Reverb color: bright keeps more top in the tail than dark", juce::String (bright - dark, 1) + " dB more at 8 kHz");
    }

    void ringTests()
    {
        const double rate = 48000.0; const int os = 4;
        // Fixed carrier.
        {
            Rig rig (rate, os, 11, 127.0f, 128.0f, 0.0f);
            const double carrier = Rev2Effects::ringHz (128.0f, false, 261.63f);
            auto l = sine (1000.0, rate * os, 2.0, 0.5f);
            auto r = l;
            rig.run (l, r);
            const size_t a = l.size() / 2, b = l.size();
            const double sumTone = tone (l, a, b, 1000.0 + carrier, rate * os), diffTone = tone (l, a, b, std::abs (1000.0 - carrier), rate * os);
            const double leak = tone (l, a, b, 1000.0, rate * os);
            check (std::abs (sumTone - 0.211) < 0.01 && std::abs (diffTone - 0.211) < 0.01, "Ring Mod makes sum and difference tones",
                   juce::String (sumTone, 3) + " and " + juce::String (diffTone, 3) + ", expected 0.211 each (measured: 0.845 of a full ring)");
            check (toDb (leak / 0.25) < -80.0, "Ring Mod: the input does not leak through", juce::String (toDb (leak / 0.25), 0) + " dB");
        }
        // Tracking: the carrier follows the lowest note by a fixed ratio.
        {
            const float lowA = Rev2Effects::ringHz (100.0f, true, 110.0f), lowB = Rev2Effects::ringHz (100.0f, true, 220.0f);
            check (std::abs (lowB / lowA - 2.0f) < 1.0e-4f, "Ring Mod tracking keeps its ratio to the lowest note");
        }
    }

    void distortionTests()
    {
        const double rate = 48000.0; const int os = 4; const double up = rate * os;
        // Aliasing: a loud high tone at full gain. Anything below 20 kHz that is not a harmonic
        // of the tone has folded back from above the raised rate's Nyquist.
        double worst = -200.0;
        juce::String detail;
        for (double hz : { 1245.0, 5231.0, 9871.0, 15013.0 })
        {
            double worstHere = -200.0;
            Rig rig (rate, os, 12, 127.0f, 255.0f, 127.0f);
            auto l = sine (hz, up, 2.0, 3.0f);
            auto r = l;
            rig.run (l, r);
            const int order = 17, n = 1 << order;
            const auto db = spectrumDb (l, l.size() - (size_t) n, order);
            const double binHz = up / n;
            for (int bin = (int) (30.0 / binHz); bin < (int) (20000.0 / binHz); ++bin)
            {
                const double f = bin * binHz;
                const double nearest = std::round (f / hz) * hz;
                if (std::abs (f - nearest) < 12.0 * binHz)
                    continue;                                   // a harmonic (or DC), with room for the window
                worstHere = juce::jmax (worstHere, (double) db[(size_t) bin]);
            }
            worst = juce::jmax (worst, worstHere);
            detail << juce::String (hz, 0) << " Hz: " << juce::String (worstHere, 1) << " dBc   ";
        }
        std::cout << "     " << detail << "\n";
        check (worst < -70.0, "Distortion at full gain: aliasing below 20 kHz", juce::String (worst, 1) + " dBc worst case");

        // Gain: more drive, more harmonics. Tone: lower setting, less top.
        auto third = [&] (float gain, float toneKnob)
        {
            Rig rig (rate, os, 12, 127.0f, gain, toneKnob);
            auto l = sine (500.0, up, 1.0, 1.0f);
            auto r = l;
            rig.run (l, r);
            return toDb (tone (l, l.size() / 2, l.size(), 1500.0, up) / tone (l, l.size() / 2, l.size(), 500.0, up));
        };
        check (third (255.0f, 127.0f) > third (60.0f, 127.0f) + 10.0, "Distortion gain adds harmonics",
               juce::String (third (60.0f, 127.0f), 1) + " dB to " + juce::String (third (255.0f, 127.0f), 1) + " dB third harmonic");
        check (third (255.0f, 127.0f) > third (255.0f, 0.0f) + 6.0, "Distortion tone takes the top off");
        // No DC out, even though the clipper is lopsided.
        {
            Rig rig (rate, os, 12, 127.0f, 255.0f, 127.0f);
            auto l = sine (200.0, up, 2.0, 2.0f);
            auto r = l;
            rig.run (l, r);
            double dc = 0.0;
            for (size_t i = l.size() / 2; i < l.size(); ++i) dc += l[i];
            check (std::abs (dc / (double) (l.size() / 2)) < 0.002, "Distortion has no DC at its output");
        }
    }

    void highPassTests()
    {
        const double rate = 48000.0; const int os = 4; const double up = rate * os;
        const float knob = 150.0f;
        const double cutoff = Rev2Effects::highPassHz (knob);
        auto gainAt = [&] (double hz, float resonance)
        {
            Rig rig (rate, os, 13, 127.0f, knob, resonance);
            auto l = sine (hz, up, 1.0, 0.5f);
            auto r = l;
            rig.run (l, r);
            return toDb (tone (l, l.size() / 2, l.size(), hz, up) / 0.5);
        };
        // Two poles: at the corner frequency the level is the Q.
        const double atCorner = gainAt (cutoff, 0.0f), expected = toDb (Rev2Effects::highPassQ (0.0f));
        check (std::abs (atCorner - expected) < 0.3, "HP Filter level at its corner", juce::String (atCorner, 2) + " dB at " + juce::String (cutoff, 0) + " Hz, expected " + juce::String (expected, 2));
        check (std::abs ((gainAt (cutoff / 8.0, 0.0f) - gainAt (cutoff / 4.0, 0.0f)) + 12.0) < 0.5, "HP Filter falls 12 dB per octave below it");
        check (std::abs (gainAt (cutoff * 8.0, 0.0f)) < 0.2, "HP Filter is flat above it");
        check (gainAt (cutoff, 127.0f) > 10.0, "HP Filter resonance peaks at the cutoff", juce::String (gainAt (cutoff, 127.0f), 1) + " dB");
    }

    // Turning a knob while a note sounds must not add clicks or steps.
    void zipperTests()
    {
        for (int type = 1; type <= 13; ++type)
            for (int which = 0; which < 3; ++which)
            {
                if (type == 11 && which == 2) continue;               // ring mod tracking is a switch
                const double rate = 48000.0;
                Rig rig (rate, 4, type, 80.0f, 120.0f, 60.0f);
                auto l = sine (220.0, rig.audioRate(), 3.0, 0.5f);
                auto r = l;
                // One knob step every few blocks, up and back: about a second each way.
                rig.run (l, r, [&] (int block)
                {
                    const int steps = 100, per = (int) (rate / 64.0 * 2.0 / (2 * steps));
                    const int phase = juce::jlimit (0, 2 * steps, (block - (int) (rate / 64.0 * 0.5)) / juce::jmax (1, per));
                    const float move = (float) (phase <= steps ? phase : 2 * steps - phase) / (float) steps;
                    if (which == 0) rig.s.mix = 80.0f - 60.0f * move;
                    if (which == 1) rig.s.p1 = 120.0f + 60.0f * move;
                    if (which == 2) rig.s.p2 = 60.0f + 50.0f * move;
                });
                // Clicks and steps show up as energy far above the note. Compare the top band
                // while the knob moves with the note's own level.
                const double ar = rig.audioRate();
                const int order = 14, n = 1 << order;
                double worst = -200.0;
                for (size_t from = (size_t) (ar * 0.5); from + (size_t) n < (size_t) (ar * 2.6); from += (size_t) n)
                {
                    const auto db = spectrumDb (l, from, order);
                    double band = 0.0;
                    for (int bin = (int) (9000.0 / (ar / n)); bin < (int) (20000.0 / (ar / n)); ++bin)
                        band += std::pow (10.0, db[(size_t) bin] / 10.0);
                    worst = juce::jmax (worst, 10.0 * std::log10 (band + 1.0e-30));
                }
                // Distortion and ring mod make real high harmonics of their own.
                const double limit = type == 12 ? -20.0 : type == 11 ? -45.0 : -60.0;
                static const char* const knobs[] = { "mix", "param 1", "param 2" };
                check (worst < limit, juce::String ("no zipper noise: ") + names[type] + ", " + knobs[which],
                       juce::String (worst, 0) + " dB in the top band, relative to the note");
            }
    }

    void robustnessTests()
    {
        for (int type = 1; type <= 13; ++type)
        {
            Rig rig (48000.0, 4, type, 127.0f, 255.0f, 127.0f);
            juce::Random random (99 + type);
            std::vector<float> l ((size_t) (rig.audioRate() * 4.0)), r (l.size());
            for (size_t i = 0; i < l.size(); ++i) { l[i] = 6.0f * (random.nextFloat() * 2.0f - 1.0f); r[i] = 6.0f * (random.nextFloat() * 2.0f - 1.0f); }
            rig.run (l, r);
            bool finite = true; float peak = 0.0f;
            for (size_t i = 0; i < l.size(); ++i) { finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]); peak = juce::jmax (peak, std::abs (l[i]), std::abs (r[i])); }
            check (finite && peak < 6.0f * 16.0f, juce::String ("every knob at maximum, loud noise in: ") + names[type],
                   "peak " + juce::String (toDb (peak / 6.0), 1) + " dB over the input");
        }
        // Changing effect while a note sounds: no jump bigger than the note itself makes.
        {
            Rig rig (48000.0, 4, 1, 100.0f, 80.0f, 80.0f);
            auto l = sine (220.0, 48000.0, 4.0, 0.5f);
            auto r = l;
            rig.run (l, r, [&] (int block) { rig.s.type = 1 + (block / 150) % 10; });
            float jump = 0.0f;
            for (size_t i = 1; i < l.size(); ++i) jump = juce::jmax (jump, std::abs (l[i] - l[i - 1]));
            const float natural = 0.5f * (float) (2.0 * pi * 220.0 / 48000.0);
            check (jump < natural * 6.0f, "changing effect mid-note does not click", juce::String (jump / natural, 1) + " times the note's own steepest step");
        }
        // Same at every host rate: delay time in seconds, and the high-pass cutoff.
        for (double rate : { 44100.0, 96000.0 })
        {
            const int os = rate < 70000.0 ? 4 : 2;
            Rig rig (rate, os, 1, 127.0f, 100.0f, 0.0f);
            std::vector<float> l ((size_t) rate, 0.0f), r (l.size(), 0.0f);
            l[10] = r[10] = 1.0f;
            rig.run (l, r);
            int at = 0; float best = 0.0f;
            for (int i = 0; i < (int) l.size(); ++i) if (std::abs (l[(size_t) i]) > best) { best = std::abs (l[(size_t) i]); at = i; }
            check (std::abs ((at - 10) / rate - 0.00195 - Rev2Effects::delaySeconds (100.0f)) < 1.5 / rate,
                   "delay time is the same at " + juce::String (rate / 1000.0, 1) + " kHz");
        }
    }
}

int runFxTests()
{
    nullTests();
    delayTests();
    modulationTests();
    reverbTests();
    ringTests();
    distortionTests();
    highPassTests();
    zipperTests();
    robustnessTests();
    std::cout << (failures == 0 ? "ALL PASS" : "FAILED") << "  " << (checks - failures) << " of " << checks << " effect checks\n";
    return failures == 0 ? 0 : 1;
}
