# Rev2 Link

An AU instrument (and VST3) that makes a Sequential Prophet Rev2 behave like a plugin in Logic.

- **Patch recall**: the Rev2's current sound is stored in the plugin, so it saves and loads with the project.
- **Editor**: a Rev2-style panel for both layers (no FX section). Knob moves go to the synth as NRPNs, and knob moves on the synth show up in the plugin.
- **Preset browser**: point it at a folder of `.syx` files and audition programs. Only the Rev2's edit buffer is written, never a saved program.
- **Instrument mode**: MIDI from the Logic track is sent to the Rev2, and its audio comes back through the plugin's side chain input with latency compensation.
- **Soft synth**: when the Rev2 is off or unplugged, or the host is bouncing offline, a built-in engine plays the same program, including the arpeggiator and both sequencers (SEQ is the Play button). It follows published measurements and the voice chip's datasheet, and is an approximation until CALIBRATE has been run.
- **CALIBRATE** (in SETUP): plays about 80 minutes of test patches on the Rev2 (synth, then each effect) and records them in stereo to `~/Music/Rev2 Link Calibration`, for fitting the soft synth to the hardware. If a run stops part way, pressing CALIBRATE again within a week carries on from the last finished recording (delete the folder to start afresh).
- **EXTRA TESTS** (in SETUP): about 20 minutes of the tests CALIBRATE and the factory play-through couldn't answer (filter tuning at the start, middle and end, 42 factory patches twice, in-between knob settings, synced effects). It loads its own patches, so the Rev2 just needs leaving alone. `Rev2Shot x extraplan <folder> <bank run's manifest.json>` writes the same list with no Rev2, and `Rev2Shot calrender <folder>/manifest.json <out>` plays it on the soft synth.
- **PRINT, VARY, COPY FROM SYNTH**: record the Rev2 in time with the transport, make variations of a patch, and copy all saved programs off the synth into the preset folder.

## Checks

`Tools/Shot.cpp` builds a small tool on Linux (`cmake -DREV2_BUILD_SHOT=ON`): `selftest` (SysEx packing), `seqtest` (arpeggiator and sequencer notes and timing), `linktest` (what goes to and comes from a stand-in Rev2, saved state, favourites), `stresstest <folder> [seed] [rounds]` (random patches, keys and controllers: nothing may hang), `bank <folder>` (plays every program in a folder of `.syx` files through the soft synth), and panel screenshots.

## Using it in Logic

1. Put Rev2 Link on a software instrument track.
2. Press SETUP and check MIDI OUT and MIDI IN point at the Rev2.
3. Set the plugin's Side Chain (top right of the plugin window) to the audio input the Rev2 is plugged into.
4. In SETUP press MEASURE once with a patch that has a fast attack, to set the latency.
5. Offline bounce will be silent because the hardware plays in real time. Use a real-time bounce.

On the Rev2, Globals: MIDI Param Send and Receive = NRPN, MIDI SysEx = USB, and Local Control as you prefer.

## Building

GitHub Actions builds a universal Mac binary on every push to `main` and publishes it under Releases > Latest build. Locally: `cmake -S . -B build -G Xcode && cmake --build build --config Release`.

Parameter map taken from the Rev2 MIDI implementation as laid out in [Edisyn](https://github.com/eclab/edisyn) (Apache 2.0). Built with [JUCE](https://juce.com).
