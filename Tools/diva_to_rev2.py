#!/usr/bin/env python3
"""Converts u-he Diva presets (.h2p) into Prophet Rev2 programs.

Usage: diva_to_rev2.py <Rev2 factory bank .syx> <Diva preset folder> <output folder>

Writes one .syx bank per Diva sub-folder (128 programs per file) and a report.txt saying what was
approximated for each preset. Nothing is read from or written to the Diva folder except reading
the .h2p files.

This is a best-effort translation. Diva has five oscillator models, five filter models, a high-pass
filter and effects; the Rev2 has two oscillators with a sub and noise, one low-pass filter, and its
effects are left off here. The meaning of several Diva parameters is inferred from the user guide
and from statistics over many presets, not from a published specification. The inferred ones are
marked GUESS below.
"""
import math
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_bank import BIPOLAR, D_CUTOFF, D_PAN, D_PITCH, D_SHAPE, D_VCA, O, PULSE, SAW, SAWTRI, TRI, base_program, make, pack  # noqa: E402

# Diva modulation sources, by their position in the preset's #ms list
MODWHEEL, VELOCITY, PRESSURE, KEYFOLLOW, ENV1, ENV2, LFO1, LFO2 = 1, 6, 7, 8, 14, 15, 16, 17

# Rev2 envelope knob to seconds (attack), from published measurements. Decay and release run longer.
KNOB_SECONDS = [(0, 0.003), (15, 0.031), (31, 0.135), (63, 0.605), (95, 1.83), (119, 14.2), (127, 24.7)]
DECAY_SCALE = 1.6


def clamp(v, lo, hi):
    return max(lo, min(hi, int(round(v))))


def read_preset(path):
    d, section = {}, None
    with open(path, errors="replace") as f:
        for line in f:
            line = line.strip()
            if line.startswith("#cm="):
                section = line[4:]
            else:
                m = re.match(r"^([A-Za-z0-9]+)=(-?[0-9.]+)$", line)
                if m and section:
                    d.setdefault(section + "." + m.group(1), float(m.group(2)))
    return d


def diva_seconds(x):
    # GUESS: Diva's 0-100 envelope knobs as an exponential from 5 ms to 20 s (50 is about 0.3 s).
    return 0.005 * 4000.0 ** (max(0.0, min(100.0, x)) / 100.0)


def knob_for(seconds, scale=1.0):
    seconds /= scale
    if seconds <= KNOB_SECONDS[0][1]:
        return 0
    for (k0, t0), (k1, t1) in zip(KNOB_SECONDS, KNOB_SECONDS[1:]):
        if seconds <= t1:
            return clamp(k0 + (k1 - k0) * math.log(seconds / t0) / math.log(t1 / t0), 0, 127)
    return 127


def lfo_hz(d, n, bpm=122.0):
    sync, rate = d.get(f"LFO{n}.Sync", -2), d.get(f"LFO{n}.Rate", 0.0)
    if sync < 0:
        base = {-3: 0.1, -2: 1.0, -1: 10.0}[int(sync)]           # seconds per cycle
    else:
        # GUESS: the tempo-synced list, in beats per cycle.
        beats = [1 / 16, 1 / 8, 1 / 4, 1 / 2, 1, 2, 4, 8, 16, 32, 3 / 8, 3 / 4, 1.5, 3, 1 / 6, 1 / 3, 2 / 3, 4 / 3, 8 / 3,
                 1 / 16, 1 / 8, 1 / 4, 1 / 2, 1]
        base = beats[min(int(sync), len(beats) - 1)] * 60.0 / bpm
    return (2.0 ** rate) / base


def rev2_lfo_rate(hz):
    # Rev2: 0-89 runs from 30 s per cycle to 8 Hz; 90-150 goes up in semitones from 8.18 Hz.
    hz = max(1 / 30.0, hz)
    if hz <= 8.0:
        return clamp(89 * math.log(hz * 30.0) / math.log(8.0 * 30.0), 0, 89)
    return clamp(90 + 12 * math.log2(hz / 8.18), 90, 150)


def rev2_lfo_shape(wave):
    # Diva: sine, triangle, saw up, saw down, square, square, random hold, random glide
    return {0: 0, 1: 0, 2: 1, 3: 2, 4: 3, 5: 3, 6: 4, 7: 4}.get(int(wave), 0)


def tune(p, prefix, semis, transpose):
    whole = round(semis)
    p[prefix + "freq"] = clamp(36 + transpose + whole, 0, 120)
    p[prefix + "fine"] = clamp(50 + (semis - whole) * 100, 0, 100)


def triple_shape(s):
    # GUESS: 5 is the default sawtooth; lower values head towards triangle, higher towards pulses.
    if s < 2.5:
        return TRI, 0
    if s < 4.0:
        return SAWTRI, 0
    if s < 5.75:
        return SAW, 0
    return PULSE, clamp(50 - max(0.0, s - 7.0) * 20, 8, 50)


def oscillators(d, p, notes):
    """Returns the two Diva oscillators as (shape, shapemod, semitones, level), plus sub and noise."""
    model = int(d.get("OSC.Model", 0))
    g = lambda k, default=0.0: d.get("OSC." + k, default)
    noise, sub, oscs = g("Noise") / 100.0, 0.0, []
    if model == 0:        # Triple VCO
        three = [(triple_shape(g(f"Shape{i}", 5)), g(f"Tune{i}"), g(f"Vol{i}") / 100.0) for i in (1, 2, 3)]
        three = [(s[0], s[1], t, v) for s, t, v in three if v > 0.02]
        three.sort(key=lambda o: -o[3])
        if len(three) == 3:
            low = min(three, key=lambda o: o[2])
            rest = [o for o in three if o is not low]
            if abs((min(o[2] for o in rest) - low[2]) - 12) < 0.6:
                sub, three = low[3], rest          # an oscillator an octave down becomes the sub
            else:
                three = three[:2]
                notes.append("third oscillator dropped")
        oscs = three
    elif model == 1:      # Dual VCO
        def wave(tri, saw, pulse, sine=0):
            if g(saw) and g(tri):
                return SAWTRI, 0
            if g(saw):
                return SAW, 0
            if g(pulse):
                return PULSE, clamp(g("PW", 50), 1, 99)
            if g(tri) or (sine and g(sine)):
                return TRI, 0
            return 0, 0
        mix = g("OscMix", 50) / 100.0
        s1, s2 = wave("Tri1", "Saw1", "PWM1"), wave("Tri2", "Saw2", "PW2", "Sin2")
        if g("Noise1"):
            noise = max(noise, 0.4 * (1 - mix))
        oscs = [(s1[0], s1[1], g("Tune1"), 1 - mix), (s2[0], s2[1], g("Tune2"), mix)]
    elif model == 2:      # DCO: pulse and saw from one oscillator, plus sub and noise
        octave = g("Tune1")                        # the octave switch
        if g("SawShp"):
            oscs.append((SAW, 0, octave, 1.0))
        if g("PWShp"):
            oscs.append((PULSE, clamp(g("PW", 50), 1, 99) if g("PWShp") == 3 else 50, octave, 1.0))
        sub = g("Vol2") / 100.0                    # GUESS: the sub fader
        if g("SubShp") >= 4:
            notes.append("sub is two octaves down in Diva, one on the Rev2")
    elif model == 3:      # Dual VCO Eco
        w1 = {1: (TRI, 0), 2: (SAW, 0), 3: (PULSE, 50), 4: (0, 0)}[clamp(g("Wave1", 2), 1, 4)]
        w2 = {1: (SAW, 0), 2: (PULSE, 50), 3: (PULSE, 20), 4: (PULSE, 50)}[clamp(g("Wave2", 1), 1, 4)]
        if g("Wave1") == 4:
            noise = max(noise, g("Vol1") / 100.0)
        if g("Wave2") == 4:
            notes.append("ring modulation not available")
        oscs = [(w1[0], w1[1], g("Tune1"), g("Vol1") / 100.0), (w2[0], w2[1], g("Tune2"), g("Vol2") / 100.0)]
    else:                 # Digital
        kinds = {0: (SAW, 0), 1: (TRI, 0), 2: (0, 0), 3: (SAW, 0), 4: (PULSE, 50), 5: (SAW, 0), 6: (TRI, 0)}
        mix = g("OscMix", 50) / 100.0
        t1, t2 = int(g("DgtlTp1")), int(g("DgtlTp2"))
        if 0 in (t1, t2):
            notes.append("multisaw becomes one saw")
            p["slop"] = 30
        if 2 in (t1, t2):
            noise = max(noise, 0.5)
        oscs = [(kinds[t1][0], kinds[t1][1], g("Tune1"), 1 - mix), (kinds[t2][0], kinds[t2][1], g("Tune2"), mix)]
    oscs = [o for o in oscs if o[0] and o[3] > 0.02]
    return oscs, sub, noise, bool(g("Sync2")) and model in (0, 1, 4)


def cutoff_mod(d, p, src, depth, notes):
    src = int(src)
    if abs(depth) < 0.5 or src == 0:
        return
    if src in (ENV1, ENV2):
        p["fenvamt"] = clamp(127 + depth, 0, 254)
        p["_fenv"] = src
    elif src in (LFO1, LFO2):
        n = 1 if src == LFO1 else 2
        p[f"lfo{n}dest"] = D_CUTOFF
        p[f"lfo{n}amt"] = clamp(abs(depth), 0, 127)
    elif src == MODWHEEL:
        p["wheeldest"], p["wheelamt"] = D_CUTOFF, clamp(127 + depth, 0, 254)
    elif src == VELOCITY:
        p["veldest"], p["velamt"] = D_CUTOFF, clamp(127 + depth, 0, 254)
    elif src == PRESSURE:
        p["pressdest"], p["pressamt"] = D_CUTOFF, clamp(127 + depth, 0, 254)
    elif src == KEYFOLLOW:
        p["_keyextra"] = depth / 100.0
    else:
        notes.append("a filter modulation was dropped")


def convert(d):
    p, notes = {}, []
    g = lambda k, default=0.0: d.get(k, default)
    transpose = int(g("VCC.Trsp"))

    oscs, sub, noise, sync = oscillators(d, p, notes)
    if sync and len(oscs) == 2:
        oscs.reverse()            # the Rev2 syncs oscillator 1 to oscillator 2; Diva the other way round
        p["sync"] = 1
    if not oscs:
        p["osc1shape"] = 0
    for i, (shape, shapemod, semis, level) in enumerate(oscs[:2]):
        prefix = f"osc{i + 1}"
        p[prefix + "shape"], p[prefix + "shapemod"] = shape, shapemod
        tune(p, prefix, semis, transpose)
    if len(oscs) == 2:
        p["mix"] = clamp(127 * oscs[1][3] / (oscs[0][3] + oscs[1][3]), 0, 127)
    else:
        p["mix"] = 0
    p["sub"], p["noise"] = clamp(sub * 127, 0, 127), clamp(noise * 127, 0, 127)
    p["slop"] = max(p.get("slop", 0), clamp(g("OSC.Drift") * 0.2, 0, 60))

    # Pulse width modulation from an LFO
    if int(g("OSC.PWMSrc")) in (LFO1, LFO2) and abs(g("OSC.PWMDpt")) > 2 and any(o[0] == PULSE for o in oscs):
        n = 1 if int(g("OSC.PWMSrc")) == LFO1 else 2
        p[f"lfo{n}dest"], p[f"lfo{n}amt"] = D_SHAPE, clamp(abs(g("OSC.PWMDpt")) * 1.5, 0, 127)

    # Filter. Diva's cutoff is in semitones; the Rev2's 96 is middle C with no key tracking, and its
    # key tracking counts from an octave below MIDI note 0, so the cutoff is lowered to compensate.
    p["_keyextra"] = 0.0
    cutoff_mod(d, p, g("VCF1.FMSrc"), g("VCF1.FMDpt"), notes)
    cutoff_mod(d, p, g("VCF1.FM2Src"), g("VCF1.FM2Dpt"), notes)
    key = max(0.0, min(1.98, g("VCF1.KeyScl") / 100.0 + p.pop("_keyextra")))
    p["keyamt"] = clamp(64 * key, 0, 127)
    p["cutoff"] = clamp(g("VCF1.Freq", 150) + 36 - 72 * key, 0, 164)
    p["reso"] = clamp(g("VCF1.Res") * 1.15, 0, 127)
    model = int(g("VCF1.Model"))
    if model in (0, 1):
        p["poles"] = 0 if g("VCF1.LMode") else 1
    elif model == 2:
        p["poles"] = 1 if g("VCF1.SvfMode") == 0 else 0
        if g("VCF1.SvfMode") >= 2:
            notes.append("high-pass or band-pass filter became low-pass")
    else:
        p["poles"] = 0
    if g("HPF.Model") and g("HPF.Freq", 30) > 60:
        notes.append("high-pass filter not available")

    # Envelopes: Diva's envelope 1 drives the amp; whichever envelope moves the cutoff becomes the filter envelope.
    def envelope(n, prefix):
        e = lambda k: g(f"ENV{n}.{k}")
        ads = int(e("Model")) == 0
        release = (e("Dec") if e("RelOn") else 0.0) if ads else e("Rel")
        p[prefix + "attack"] = knob_for(diva_seconds(e("Atk")))
        p[prefix + "decay"] = knob_for(diva_seconds(e("Dec")), DECAY_SCALE)
        p[prefix + "sustain"] = clamp(e("Sus") * 1.27, 0, 127)
        p[prefix + "release"] = knob_for(diva_seconds(release), DECAY_SCALE)
        return e("Vel") / 100.0

    vel = envelope(1, "aenv")
    p["aenvamt"], p["aenvvel"] = clamp(127 - 80 * vel, 0, 127), clamp(100 * vel, 0, 127)   # velocity adds on the Rev2
    fvel = envelope(p.pop("_fenv", ENV2) - ENV1 + 1, "fenv")
    if "fenvamt" in p and p["fenvamt"] > 127:
        depth = p["fenvamt"] - 127
        p["fenvamt"], p["fenvvel"] = clamp(127 + depth * (1 - 0.5 * fvel), 0, 254), clamp(depth * 0.5 * fvel, 0, 127)

    # LFOs
    for n in (1, 2):
        p[f"lfo{n}rate"] = rev2_lfo_rate(lfo_hz(d, n))
        p[f"lfo{n}shape"] = rev2_lfo_shape(g(f"LFO{n}.Wave"))
        p[f"lfo{n}keysync"] = 1 if g(f"LFO{n}.Trig") == 1 else 0
    for slot, on in (("TM1", "TM1On"), ("TM2", "TM2On")):       # vibrato
        src, depth = int(g(f"OSC.{slot}Src")), g(f"OSC.{slot}Dpt")
        if src in (LFO1, LFO2) and abs(depth) > 0.02 and f"lfo{src - LFO1 + 1}dest" not in p:
            n = src - LFO1 + 1
            p[f"lfo{n}dest"], p[f"lfo{n}amt"] = D_PITCH, clamp(abs(depth) * 8, 1, 127)   # 8 per semitone
    src, depth = int(g("VCA1.ModSrc")), g("VCA1.ModDpt")
    if src in (LFO1, LFO2) and abs(depth) > 3 and f"lfo{src - LFO1 + 1}dest" not in p:
        n = src - LFO1 + 1
        p[f"lfo{n}dest"], p[f"lfo{n}amt"] = D_VCA, clamp(abs(depth) * 1.27, 0, 127)
    src, depth = int(g("VCA1.PanSrc")), g("VCA1.PanDpt")
    if src in (LFO1, LFO2) and abs(depth) > 3 and f"lfo{src - LFO1 + 1}dest" not in p:
        n = src - LFO1 + 1
        p[f"lfo{n}dest"], p[f"lfo{n}amt"] = D_PAN, clamp(abs(depth) * 1.27, 0, 127)
    elif src and abs(depth) > 3:
        p["spread"] = clamp(abs(depth) * 0.9, 0, 127)      # per-voice panning in Diva: use the Rev2's pan spread
    for n in (1, 2):
        if f"lfo{n}dest" not in p:
            p[f"lfo{n}amt"] = 0

    # Voices
    mode, stack = int(g("VCC.Mode")), int(g("VCC.Voicing", 1))
    if mode in (1, 2):
        p["unison"], p["unisonmode"], p["keymode"] = 1, clamp(stack - 1, 0, 15), 5 if mode == 1 else 2
        p["unisondetune"] = 4 if stack > 1 else 0
        p["panmode"] = 1 if stack == 1 else 0
    elif stack > 1:
        notes.append("stacked voices in poly mode: single voices on the Rev2")
        p["slop"] = max(p["slop"], 25)
    if g("VCC.Porta") > 0.5:
        rate = clamp(g("VCC.Porta") * 1.6, 1, 127)
        p["glide"], p["osc1glide"], p["osc2glide"] = 1, rate, rate
    p["bendrange"] = clamp(g("VCC.PB", 2), 0, 12)
    if g("ARP.OnOff"):
        p["arp"], p["arprange"], p["bpm"], p["clockdiv"] = 1, clamp(g("ARP.Oct", 1) - 1, 0, 2), 122, 6
        p["arpmode"] = {0: 0, 1: 0, 2: 1, 3: 2, 4: 2, 5: 3}.get(int(g("ARP.Dir")), 0)       # GUESS at the order
    return p, notes


def short_name(filename):
    name = os.path.splitext(filename)[0]
    name = re.sub(r"[^\x20-\x7e]", "", name).replace("_", " ")
    words = name.split()
    while len(" ".join(words)) > 20 and len(words) > 1:
        words.pop(0)                                   # drop pack prefixes first
    return " ".join(words)[:20]


def main():
    factory, source, out = sys.argv[1:4]
    base = base_program(factory)
    os.makedirs(out, exist_ok=True)
    report, total = [], 0
    for folder, _, files in sorted(os.walk(source)):
        files = sorted(f for f in files if f.endswith(".h2p"))
        if not files:
            continue
        pack_name = re.sub(r"[^A-Za-z0-9 .-]", "", os.path.relpath(folder, source).replace(os.sep, " - "))
        if pack_name == ".":
            pack_name = "Diva"
        for part in range(0, len(files), 128):
            chunk = files[part:part + 128]
            suffix = "" if len(files) <= 128 else f" {part // 128 + 1}"
            with open(os.path.join(out, f"Diva - {pack_name}{suffix}.syx"), "wb") as f:
                for i, filename in enumerate(chunk):
                    params, notes = convert(read_preset(os.path.join(folder, filename)))
                    name = short_name(filename)
                    f.write(bytes([0xF0, 0x01, 0x2F, 0x02, 0, i]) + pack(make(base, name, **params)) + b"\xf7")
                    report.append(f"{pack_name} / {filename} -> {name}" + (": " + "; ".join(notes) if notes else ""))
                    total += 1
    with open(os.path.join(out, "report.txt"), "w") as f:
        f.write("Diva to Rev2 conversion. Effects are not converted. Notes list what else was approximated.\n\n")
        f.write("\n".join(report) + "\n")
    print(total, "presets converted into", out)


if __name__ == "__main__":
    main()
