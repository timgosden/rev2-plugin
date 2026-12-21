#!/usr/bin/env python3
"""Builds a bank of Rev2 programs from plain parameter lists.

Usage: make_bank.py <factory bank .syx, used only for a base program> <output .syx>

Every program starts from the same plain patch (one saw, filter open, no modulation, effects off,
one layer) and then sets only the parameters listed for it. Offsets are the Rev2's program data
offsets, the same ones Source/Rev2Params.cpp uses.
"""
import sys

O = dict(osc1freq=0, osc2freq=1, osc1fine=2, osc2fine=3, osc1shape=4, osc2shape=5, osc1shapemod=6, osc2shapemod=7,
         osc1glide=8, osc2glide=9, osc1key=10, osc2key=11, osc1reset=12, osc2reset=13, mix=14, sub=15, noise=16, sync=17,
         glidemode=18, glide=19, bendrange=20, slop=21, cutoff=22, reso=23, keyamt=24, audiomod=25, poles=26, vcalevel=27,
         volume=28, spread=29, env3dest=30, env3repeat=31, fenvamt=32, aenvamt=33, env3amt=34, fenvvel=35, aenvvel=36,
         env3vel=37, fenvdelay=38, aenvdelay=39, env3delay=40, fenvattack=41, aenvattack=42, env3attack=43, fenvdecay=44,
         aenvdecay=45, env3decay=46, fenvsustain=47, aenvsustain=48, env3sustain=49, fenvrelease=50, aenvrelease=51,
         env3release=52, wheelamt=101, wheeldest=102, pressamt=103, pressdest=104, breathamt=105, breathdest=106,
         velamt=107, veldest=108, footamt=109, footdest=110, fxselect=115, fxon=116, fxmix=117, keymode=122, unison=123,
         unisonmode=124, bpm=130, clockdiv=131, arpmode=132, arprange=133, arprepeats=134, arprelatch=135, arp=136,
         seqmode=138, seqtype=139, unisondetune=208, panmode=209)
for i in range(4):
    O.update({f"lfo{i+1}rate": 53 + i, f"lfo{i+1}shape": 57 + i, f"lfo{i+1}amt": 61 + i, f"lfo{i+1}dest": 65 + i,
              f"lfo{i+1}sync": 69 + i, f"lfo{i+1}keysync": 73 + i})
for i in range(8):
    O.update({f"mod{i+1}src": 77 + i, f"mod{i+1}amt": 85 + i, f"mod{i+1}dest": 93 + i})

LAYER_B, NAME, SIZE = 1024, 235, 2046
SAW, SAWTRI, TRI, PULSE = 1, 2, 3, 4
# Destinations and sources, by their position in the Rev2's lists
D_PITCH, D_MIX, D_SHAPE, D_CUTOFF, D_VCA, D_PAN, D_LFO1AMT = 3, 4, 9, 10, 13, 14, 20
S_WHEEL, S_PRESSURE, S_VELOCITY, S_KEY = 13, 14, 18, 19
BIPOLAR = ("fenvamt", "env3amt", "wheelamt", "pressamt", "breathamt", "velamt", "footamt") + tuple(f"mod{i}amt" for i in range(1, 9))


def unpack(p):
    out = bytearray()
    for i in range(0, len(p), 8):
        g = p[i:i + 8]
        for j, b in enumerate(g[1:]):
            out.append(b | (((g[0] >> j) & 1) << 7))
    return out


def pack(d):
    out = bytearray()
    for i in range(0, len(d), 7):
        g = d[i:i + 7]
        ms = 0
        for j, b in enumerate(g):
            ms |= ((b >> 7) & 1) << j
        out.append(ms)
        out.extend(b & 0x7F for b in g)
    return out


def base_program(factory):
    raw = open(factory, "rb").read()
    a = raw.find(b"\xf0\x01\x2f\x02")
    d = unpack(raw[a + 6:raw.find(b"\xf7", a)])
    assert len(d) == SIZE
    plain = dict(osc1freq=24, osc2freq=24, osc1fine=50, osc2fine=50, osc1shape=SAW, osc1key=1, osc2key=1, mix=64,
                 bendrange=2, cutoff=164, poles=1, volume=127, aenvamt=127, aenvsustain=127, bpm=120, panmode=0)
    for layer in (0, LAYER_B):
        for name, off in O.items():
            d[layer + off] = 127 if name in BIPOLAR else plain.get(name, 0)
        for off in range(111, 122):          # gated sequencer destinations and the effect
            d[layer + off] = 0
        for off in range(140, 204):          # gated sequencer steps
            d[layer + off] = 0
        for off in range(256, min(1024, SIZE - layer)):   # poly sequencer
            d[layer + off] = 0
    d[231] = 0                               # layer A only
    d[232] = 60
    return d


def make(base, name, **params):
    d = bytearray(base)
    for layer in (0, LAYER_B):
        for k, v in params.items():
            lo, hi = (0, 254) if k in BIPOLAR else (0, 255)
            assert lo <= v <= hi, (name, k, v)
            d[layer + O[k]] = v
        d[layer + NAME:layer + NAME + 20] = name[:20].ljust(20).encode("ascii")
    return d


def up(n):    # a positive amount for the Rev2's centre-zero parameters
    return 127 + n


PROGRAMS = [
    # Pads
    ("MH Warm Pad", dict(osc2shape=SAW, osc1fine=46, osc2fine=55, sub=30, slop=18, cutoff=66, reso=18, keyamt=64,
                         fenvamt=up(28), fenvattack=72, fenvdecay=92, fenvsustain=80, fenvrelease=88, aenvattack=62,
                         aenvdecay=90, aenvrelease=88, spread=60, lfo1rate=28, lfo1amt=10, lfo1dest=D_CUTOFF,
                         wheelamt=up(50), wheeldest=D_CUTOFF)),
    ("MH Bloom Pad", dict(osc2shape=SAWTRI, osc1shape=SAWTRI, osc1fine=45, osc2fine=56, slop=24, cutoff=48, reso=30,
                          keyamt=48, fenvamt=up(55), fenvattack=104, fenvdecay=100, fenvsustain=70, fenvrelease=96,
                          aenvattack=80, aenvrelease=96, spread=80, lfo1rate=18, lfo1amt=14, lfo1dest=D_PAN,
                          wheelamt=up(45), wheeldest=D_CUTOFF)),
    ("MH Velvet Pad", dict(osc1shape=TRI, osc2shape=SAW, osc2fine=57, mix=50, sub=20, slop=14, cutoff=72, reso=10,
                           poles=0, keyamt=64, fenvamt=up(18), fenvattack=60, fenvsustain=90, fenvrelease=84,
                           aenvattack=56, aenvrelease=86, spread=50, wheelamt=up(40), wheeldest=D_CUTOFF)),
    ("MH PWM Strings", dict(osc1shape=PULSE, osc2shape=PULSE, osc1shapemod=50, osc2shapemod=50, osc1fine=47, osc2fine=54,
                            slop=12, cutoff=84, reso=8, keyamt=64, aenvattack=48, aenvrelease=74, fenvamt=up(12),
                            fenvattack=50, fenvsustain=100, fenvrelease=74, spread=70, lfo1rate=40, lfo1amt=38,
                            lfo1dest=D_SHAPE, wheelamt=up(40), wheeldest=D_CUTOFF)),
    ("MH Air Pad", dict(osc1shape=SAW, osc2shape=TRI, osc2freq=36, mix=44, noise=18, slop=20, cutoff=78, reso=22,
                        keyamt=64, fenvamt=up(20), fenvattack=88, fenvsustain=85, fenvrelease=92, aenvattack=74,
                        aenvrelease=94, spread=90, lfo1rate=22, lfo1amt=8, lfo1dest=D_CUTOFF, wheelamt=up(45),
                        wheeldest=D_CUTOFF)),
    # Plucks
    ("MH Glass Pluck", dict(osc2shape=PULSE, osc2shapemod=50, osc2fine=53, slop=8, cutoff=42, reso=34, keyamt=64,
                            fenvamt=up(74), fenvvel=60, fenvdecay=56, fenvrelease=56, aenvdecay=72, aenvsustain=0,
                            aenvrelease=62, aenvvel=40, spread=40, wheelamt=up(40), wheeldest=D_CUTOFF)),
    ("MH Soft Pluck", dict(osc1shape=SAWTRI, osc2shape=TRI, osc2freq=36, mix=40, slop=10, cutoff=46, reso=20, keyamt=64,
                           fenvamt=up(52), fenvvel=50, fenvdecay=62, fenvrelease=62, aenvdecay=78, aenvsustain=0,
                           aenvrelease=68, aenvvel=45, spread=50, wheelamt=up(40), wheeldest=D_CUTOFF)),
    ("MH Hollow Pluck", dict(osc1shape=PULSE, osc1shapemod=50, osc2shape=PULSE, osc2shapemod=30, osc2freq=36, mix=46,
                             cutoff=50, reso=28, poles=0, keyamt=64, fenvamt=up(60), fenvvel=55, fenvdecay=52,
                             fenvrelease=52, aenvdecay=68, aenvsustain=0, aenvrelease=58, aenvvel=40, spread=40)),
    ("MH Arp Pluck", dict(osc2shape=SAW, osc2fine=54, slop=8, cutoff=44, reso=30, keyamt=64, fenvamt=up(66), fenvvel=50,
                          fenvdecay=50, fenvrelease=50, aenvdecay=64, aenvsustain=0, aenvrelease=56, spread=60, arp=1,
                          arpmode=0, arprange=1, clockdiv=6, bpm=122, wheelamt=up(45), wheeldest=D_CUTOFF)),
    ("MH Chord Stab", dict(osc2shape=SAW, osc1fine=47, osc2fine=54, slop=12, cutoff=54, reso=16, keyamt=64,
                           fenvamt=up(58), fenvvel=45, fenvdecay=60, fenvrelease=54, aenvdecay=70, aenvsustain=0,
                           aenvrelease=56, spread=50, wheelamt=up(45), wheeldest=D_CUTOFF)),
    # Keys
    ("MH Soft Keys", dict(osc1shape=TRI, osc2shape=SAW, mix=38, slop=8, cutoff=58, reso=10, keyamt=64, fenvamt=up(40),
                          fenvvel=70, fenvdecay=76, fenvsustain=30, fenvrelease=58, aenvdecay=88, aenvsustain=60,
                          aenvrelease=58, aenvvel=50, spread=30)),
    ("MH Bell Keys", dict(osc1shape=TRI, osc2shape=TRI, osc2freq=43, mix=36, cutoff=90, reso=6, keyamt=64,
                          fenvamt=up(24), fenvdecay=70, fenvrelease=70, aenvdecay=84, aenvsustain=0, aenvrelease=74,
                          aenvvel=55, spread=60, env3dest=D_MIX, env3amt=up(40), env3decay=58)),
    ("MH Organ Keys", dict(osc1shape=PULSE, osc1shapemod=50, osc2shape=TRI, osc2freq=36, mix=44, sub=50, cutoff=70,
                           reso=8, keyamt=64, fenvamt=up(16), fenvdecay=60, fenvsustain=70, aenvrelease=40, spread=30)),
    # Basses (one voice)
    ("MH Deep Bass", dict(osc1freq=12, osc2freq=12, osc2shape=PULSE, osc2shapemod=50, mix=50, sub=90, cutoff=40, reso=22,
                          keyamt=40, fenvamt=up(46), fenvvel=40, fenvdecay=60, fenvsustain=20, fenvrelease=30,
                          aenvrelease=28, unison=1, unisonmode=0, keymode=5, panmode=1)),
    ("MH Pluck Bass", dict(osc1freq=12, osc2freq=12, osc2shape=SAW, osc2fine=53, sub=70, cutoff=34, reso=30, keyamt=40,
                           fenvamt=up(70), fenvvel=50, fenvdecay=48, fenvrelease=40, aenvdecay=70, aenvsustain=40,
                           aenvrelease=36, unison=1, unisonmode=0, keymode=5, panmode=1)),
    ("MH Sub Bass", dict(osc1freq=12, osc1shape=TRI, sub=110, cutoff=52, reso=4, keyamt=40, aenvattack=6, aenvrelease=30,
                         unison=1, unisonmode=0, keymode=5, panmode=1)),
    # Leads
    ("MH Soft Lead", dict(osc1shape=TRI, osc2shape=SAW, osc2fine=53, mix=44, cutoff=74, reso=14, keyamt=64,
                          fenvamt=up(26), fenvdecay=70, fenvsustain=60, aenvattack=10, aenvrelease=56, unison=1,
                          unisonmode=0, keymode=5, glide=1, osc1glide=40, osc2glide=40, lfo1rate=78, lfo1dest=D_PITCH,
                          wheelamt=up(24), wheeldest=D_LFO1AMT, panmode=1)),
    ("MH Wide Lead", dict(osc2shape=SAW, osc2fine=56, osc1fine=45, cutoff=80, reso=18, keyamt=64, fenvamt=up(30),
                          fenvdecay=72, fenvsustain=50, aenvrelease=58, unison=1, unisonmode=3, unisondetune=5, keymode=5,
                          spread=70, lfo1rate=78, lfo1dest=D_PITCH, wheelamt=up(20), wheeldest=D_LFO1AMT)),
    # Texture
    ("MH Noise Riser", dict(osc1shape=0, noise=127, cutoff=30, reso=70, keyamt=0, aenvattack=90, aenvrelease=70,
                            fenvamt=up(100), fenvattack=110, fenvsustain=127, fenvrelease=70, spread=90,
                            wheelamt=up(80), wheeldest=D_CUTOFF)),
]


def main():
    factory, out = sys.argv[1], sys.argv[2]
    base = base_program(factory)
    with open(out, "wb") as f:
        for i, (name, params) in enumerate(PROGRAMS):
            f.write(bytes([0xF0, 0x01, 0x2F, 0x02, 0, i]) + pack(make(base, name, **params)) + b"\xf7")
    print(len(PROGRAMS), "programs written to", out)


if __name__ == "__main__":
    main()
