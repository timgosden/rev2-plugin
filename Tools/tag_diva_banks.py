#!/usr/bin/env python3
"""Give the converted Diva banks their sound types in the preset browser.

Usage: tag_diva_banks.py <preset folder>     (e.g. ~/Music/Rev2 Link Presets)

Reads "From Diva/report.txt" written by diva_to_rev2.py. The Rev2's 20-character names often
lose the pack's type code ("AML_Divine_BA_Back to the Future" becomes "Back to the Future"),
but the original file names keep it, so the type is taken from those and written into
"Preset Tags.json" beside the presets. Types Tim has already set by hand are left alone.
"""
import json
import os
import re
import sys

WORDS = {
    "BASS": ["BA", "BS", "BASS", "BASSES", "BASSLINE", "SUB", "SUBBASS", "808", "REESE", "BAS"],
    "LEAD": ["LD", "LEAD", "LEADS", "SOLO", "BRASS", "BR", "HOOK"],
    "PAD": ["PD", "PAD", "PADS", "ATM", "ATMO", "ATMOS", "ATMOSPHERE", "AMB", "AMBIENT", "STR", "ST", "STRING",
            "STRINGS", "DRONE", "TX", "TEXTURE", "CHOIR", "VOX", "VOICE", "VOICES", "SWELL", "WASH", "SOUNDSCAPE"],
    "PLUCK": ["PL", "PLK", "PLUCK", "PLUCKS", "BELL", "BELLS", "MALLET", "MALLETS", "HARP", "MARIMBA", "KALIMBA", "PIZZ"],
    "KEYS": ["KS", "KY", "KEY", "KEYS", "KB", "PIANO", "PNO", "EP", "RHODES", "ORGAN", "ORG", "CLAV", "WURLI"],
    "ARP": ["AR", "ARP", "ARPS", "ARPEGGIO", "SQ", "SEQ", "SEQUENCE", "SEQUENCED"],
    "CHORD": ["STB", "STAB", "STABS", "CHD", "CHORD", "CHORDS", "CH"],
    "FX": ["FX", "SFX", "DR", "DRUM", "DRUMS", "PERC", "NOISE", "RISER", "SWEEP", "HIT", "IMPACT", "KICK", "SNARE", "HH"],
}
LOOKUP = {w: t for t, ws in WORDS.items() for w in ws}
# Pack names that come before the type code, so short codes after them still count
PACK_WORDS = {"PML", "AML", "DIVINE", "DMT", "DMT2", "DMT3", "DMT4", "RISE", "XTRA"}


def guess(filename):
    tokens = [t for t in re.split(r"[ _\-.:/()\[\]+,]+", os.path.splitext(filename)[0].upper()) if t]
    real = 0
    for t in tokens:
        if t in PACK_WORDS:
            continue
        if t in LOOKUP and (len(t) > 3 or real <= 1):
            return LOOKUP[t]
        real += 1
    upper = filename.upper()
    for word, t in (("BASS", "BASS"), ("LEAD", "LEAD"), ("PAD", "PAD"), ("PLUCK", "PLUCK"), ("PIANO", "KEYS"),
                    ("ARP", "ARP"), ("STAB", "CHORD"), ("CHORD", "CHORD"), ("STRING", "PAD"), ("BELL", "PLUCK")):
        if word in upper:
            return t
    return None


def main():
    folder = os.path.expanduser(sys.argv[1])
    report = os.path.join(folder, "From Diva", "report.txt")
    entries = {}
    for line in open(report, encoding="utf-8"):
        m = re.match(r"(.+?) / (.+?) -> (.+)$", line.rstrip("\n"))
        if m:
            pack, filename, rest = m.groups()
            name = rest.split(": ", 1)[0] if ": " in rest else rest
            entries.setdefault(pack, []).append((filename, name))

    tags_path = os.path.join(folder, "Preset Tags.json")
    tags = json.load(open(tags_path)) if os.path.exists(tags_path) else {}
    counts, added = {}, 0
    for pack, items in entries.items():
        for i, (filename, name) in enumerate(items):
            suffix = "" if len(items) <= 128 else f" {i // 128 + 1}"
            key = f"From Diva/Diva - {pack}{suffix}|{name}"
            t = guess(filename)
            if t is None or "type" in tags.get(key, {}):
                continue
            tags.setdefault(key, {})["type"] = t
            counts[t] = counts.get(t, 0) + 1
            added += 1
    with open(tags_path, "w") as f:
        json.dump(tags, f, indent=1, sort_keys=True)
    print(added, "presets typed:", ", ".join(f"{k} {v}" for k, v in sorted(counts.items())))


if __name__ == "__main__":
    main()
