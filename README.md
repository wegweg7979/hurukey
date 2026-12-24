# hurukey

A small polyphonic synth for the [hururack](../hururack) PipeWire chain: a
stereo LADSPA plugin (`hurukey_synth`) plus a Qt6/QML window, live parameters
and a MIDI event ring in one shared mmap file, and an ALSA-sequencer MIDI
input (raw ioctl, no libasound).

Building needs a sibling checkout of `../huruverb` — the `glue/` sources
(mmap/seqlock shared file, spectrum, LADSPA run loop) are shared across the
suite and referenced in place, not vendored.

```
src/hurukey_dsp.*      synth core: 8 voices, 2 oscs, SVF filter, 2 ADSRs, LFO, look-ahead limiter
src/hurukey_shared.*   shared state file: 30 params (seqlock), MPSC event ring, meters/spectrum
src/hurukey_ladspa.c   LADSPA wrapper, label hurukey_synth (2 in / 2 out + Bypass)
src/hurukey_cli.c      hurukey (--emit-conf, --defaults, --live, --note, --save/--load-preset)
src/gui/               hurukey-gui: SynthModel, MidiInput, Main.qml, Knob.qml, Theme
bin/hurukey-ctl        standalone sink chain on/off (same pattern as the other plugins)
bin/ctl-check          hurukey-ctl dry-run checks
bin/chain-check        emitted config in a private PipeWire daemon (real host check)
tools/synth_harness.c  DSP checks: pitch, waveforms, envelopes, filter, LFO, limiter, voices, arpeggiator
tools/shared_lifecycle_check.c   shared-file states + event ring order/overflow
tools/host_check.c     dlopen host: bypass bit-exact, look-ahead passthrough, live params, ring
tools/cli_push_check.c CLI --push-note/--push-all-off into a throwaway shared ring
tests/                 Qt tests: model, QML wiring (clicks/keys), real ALSA sequencer round trip
```

## Sound

* 2 oscillators: sine / square / saw / triangle (square + saw polyBLEP), osc 2 detune in semitones.
* Per-voice 2-pole state-variable filter LP/HP/BP/off, cutoff 20 Hz–20 kHz, resonance, envelope amount.
* Amp ADSR + filter ADSR (linear attack; exponential decay/release segments reach
  ~99.9% of the target in the labelled ms), velocity scales the amp (sqrt curve).
* Global LFO: sine / triangle / square, 0.05–20 Hz, depth to pitch (cents) and cutoff (octaves).
* 8-voice polyphony, retrigger same note, steal releasing voice first then oldest.
* MIDI: note on/off (velocity 0 = off), pitch bend (±2 st, per channel, smoothed),
  CC64 sustain (per channel), CC7 volume, CC120 all-sound-off (immediate) /
  CC123 all-notes-off releasing (per channel).
* Output: input passes through at unity and the synth is added on top, then master volume
  and a 5 ms look-ahead brickwall limiter (ceiling −12..0 dBFS, 60 ms release, hard clamp).
  Bypass is bit-exact pass-through (no synth, no delay); active path adds 5 ms latency to the
  passthrough.
* Live params smooth over ~10 ms (master, cutoff, bend, sustain levels, CC7);
  everything else applies immediately.
* Arpeggiator (in the DSP core, so external MIDI and computer keys both
  arpeggiate): hold notes and they step one at a time — up / down / up-down /
  down-up / random (never repeats a pitch twice in a row) / as-played order,
  1–4 octave range, tempo 40–280 BPM with divisions 1/4–1/32 (incl. dotted
  and triplet), gate 10–100% of each step. The first note plays immediately,
  notes added mid-pattern join at the next step, and each step takes its
  velocity from the key that contributed it. With hold on, releasing the
  keys latched-freezes the chord as first released and the pattern keeps
  playing until a fresh note starts a new pattern (CC120 always stops it).
  Turning the arp on over a held chord adopts it; turning it off restores
  the held chord as plain voices. The sounding step lights up on the GUI
  keyboard. Built-in arp presets (Classic Up, Octave Excursion, Berlin
  School, Downhill, Random Walk, As Played, Wide Sweep, Latched Pad) set
  only the arp parameters — the patch is never touched.

## MIDI

`hurukey-gui` opens `/dev/snd/seq`, creates the client `hurukey` / port `hurukey in`, and
subscribes to every source port (a USB keyboard's port, another app's port, Midi Through).
It rescans every 2 s, so hot-plugging a keyboard works without restarting the window.
The on-screen keyboard and the computer keys (`Z S X D C V G B H N J M` + `Q 2 W 3 E R 5 T 6 Y 7 U`,
`−`/`=` change octave) push into the same event ring, so keyboard and MIDI mix freely.

MIDI enters the plugin through the shared ring (`HukEvent`: note on/off, bend, CC, all-off),
consumed at the start of every audio chunk (≤512 frames → ≤10.7 ms at 48 kHz). Outside the
window, `hurukey --push-note 60` / `--push-all-off` queue into that same ring, which is how a
scripted or private-host run drives the synth without an ALSA sequencer.

## Presets

The GUI debounced-autosaves every edit to `$HURUKEY_PRESET` (default
`~/.config/hurukey/preset.txt`) and restores it on the first run of a boot
session, when the shared file is fresh. The same file is manageable from the
CLI (preset files are the `--defaults` KEY=VALUE format):

```
hurukey --save-preset [FILE]
hurukey --load-preset [FILE]   # merges the file's keys into the live params
hurukey --arp-presets          # list the built-in arpeggiator presets
hurukey --arp-preset NAME      # apply one live (case-insensitive, arp on)
```

Double-clicking a knob resets it to its factory default; shift-drag is fine.

## Using it with the rack

```
./bin/gui-build && make install && make install-gui
hururack add hurukey_synth          # adds the slot, rewrites the rack config
hururack-ctl reload                 # PipeWire restarts (~2 s)
hurukey-gui                         # the window; chain button drives hururack-ctl when racked
```

The rack emitter drops `node.passive` when any slot label ends in `_synth`, so a rack with
the synth keeps processing while nothing plays into `rack.sink` (a passive chain would only
run while another app feeds it, and MIDI notes would be silent). Effect-only racks stay passive.

Standalone (no rack): `hurukey-ctl on` emits `90-hurukey-sink.conf` (also non-passive) and
routes the default sink through `hurukey.sink`; `hurukey-ctl off` removes it and restores the
hardware sink (in source mode it leaves the default sink alone — the chain never owned it
there). `hurukey-ctl bypass` routes straight to hardware with no restart (`use` routes back);
`hurukey-ctl latency 256|auto` pins/releases the graph quantum live. The emitted chain
*requests* a low quantum (`node.latency = "256/48000"`, ~5.3 ms; `$HURUKEY_LATENCY` frames,
`0` disables) — it is a request, not a guarantee: the driver owns the quantum, so read back
what actually happened with `pw-top`'s QUANT column or `keep quantum:<n>` in the daemon's
own log (`PIPEWIRE_DEBUG=4`), measured while audio flows. `hurukey-ctl sources|sinks` list
devices; `input NAME` taps that Pulse source through the synth (which passes its input
through and adds its voices) to the output sink instead of presenting `hurukey.sink`
(`input system` restores it), and `output NAME` selects the playback sink. A `.monitor`
input is emitted as the native sink tap WirePlumber links without the Pulse layer
(`stream.capture.sink` with the sink itself as target, suffix stripped) — a `.monitor` node
name only exists inside pipewire-pulse. Input/output changes restart PipeWire to apply;
re-selecting the current device is a no-op, and a device picked while the chain is off is
only recorded (the next `on` installs it, nothing restarts). While the synth is a hururack
slot the rack owns routing: the window's pickers and refresh are disabled and dimmed with a
`slot N — in/out follow the chain (routing is set in hururack)` hint, and
`hurukey-ctl input|output|retarget` refuse without touching state, config or the session
(use `hururack-ctl input|output`); bare reads still work. In source mode bypass mutes the
processed output. The window's footer pickers drive the same commands (through
`hururack-ctl` when the synth is a rack slot), binding on the model's device indices rather
than on label text.

## CLI

```
hurukey --emit-conf [--plugin PATH] [--target NAME] [--input NAME|system]
                                                   filter-chain block
hurukey --defaults                                    factory parameters
hurukey --live [--set KEY=VALUE ...]                  read/write the shared params
                                                   (--set merges into current values)
hurukey --save-preset [FILE] / --load-preset [FILE]   preset file <-> shared params
hurukey --arp-presets / --arp-preset NAME             built-in arpeggiator presets
hurukey --push-note N | --push-all-off                queue a MIDI event into the ring
hurukey --note 60 --secs 1                            render one note (f32le stereo)
```

## Checks

```
make check              # synth_harness + shared_lifecycle_check + host_check + ctl-check
make chain-test         # emitted chain in a private PipeWire daemon
./bin/gui-test          # builds the GUI in the image, runs ctest, renders build/smoke.png
../audio-ci.sh          # whole suite (now includes hurukey)
```

`bin/ctl-check` covers the device pickers (a monitor input emitted as the native sink tap,
re-selecting the current device as a no-op, a name pactl does not list refused, a selection
made while the chain is off recorded but not installed), source-mode bypass resolving
`hurukey.playback` through `wpctl status -n` with a stub wpctl that rejects `inspect -n`,
and the latency pin naming a missing `pw-metadata` (package `pipewire-utils`) instead of
blaming PipeWire. `bin/chain-check` also greps the emitted monitor-tap config.
`tools/cli_push_check` runs the real binary's `--push-note`/`--push-all-off` against a
throwaway `$HURUKEY_SHARED` and pops the ring through the shared API (hermetic: no ALSA
sequencer, no session file).
