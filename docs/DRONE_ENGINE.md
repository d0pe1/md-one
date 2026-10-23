# The drone engine

Four always-on Braids voices, each through a tuned comb, with slow independent
drift, mixed to stereo. Built 2026-10-16. Runs on the host today; compiles for
pi32v2 and measured in the emulator.

```
dsp/engine/fm1_params.h   the parameter table: label, range, default, MIDI CC
dsp/engine/fm1_comb.h     tuned feedback comb -- the resonator
dsp/engine/fm1_drift.h    slow random walk, block rate
dsp/engine/fm1_drone.h/cc the engine: voices, mix, control
dsp/host/render_drone.cc  host renderer with four presets
dsp/target/probe_drone.cc the same engine, measured on the emulated CPU
```

All MIT and written here. It links the MIT Braids port in `dsp/mi/` and
contains no GPL-derived code, so the engine stays reusable outside this device
(`docs/LICENSE_REGISTER.md`).

## Hear it

```sh
cd dsp
make drone                       # one preset
make drone-all                   # all four, with restrikes
./build/render_drone --list
./build/render_drone --preset bell --sec 60 --restrike 6000 --out bell.wav
```

| Preset | What it is |
| --- | --- |
| `drift` | four detuned saw stacks, slow independent wander |
| `bell` | struck bells over a bowed bed, long comb tails |
| `breath` | flute and vowel formants, noisy and alive |
| `glass` | harmonics and wavetables, slow spectral morph |

Check them with `python scripts/wavmotion.py <wav>`, which reports stereo width
and whether the sound is actually evolving.

## Design decisions, and why

**Four voices, full `MacroOscillator` each.** Measurement said neither CPU nor
memory constrains this (below), so every voice keeps all 48 shapes rather than
being specialised to the cheap ones. Four is already twelve oscillators, since
the `TRIPLE_*` shapes are three detuned oscillators apiece.

**A tuned comb instead of reverb.** The output goes straight into a DAW over
USB audio, where reverb is better and free. Reverb also smears everything into
an average, which is the opposite of what a drone wants; a tuned comb imposes
pitch and structure. It costs ~4 KB a voice against ~306 KB of pool.

**The comb does not follow the drift.** It tracks the base pitch only. A fixed
resonator against a drifting source is what produces the slow beating — if
both drifted together the beats would vanish. It also keeps two divisions out
of the per-block path.

**Drift runs at block rate, not per sample.** A block is 5.8 ms, far finer
than anything audible as movement when full-scale travel takes seconds to
minutes. Per-sample updating would cost 256× for no perceptible gain.

**Drift moves pitch and timbre together.** Pitch is the one that matters:
against the fixed comb and the other voices it beats. ±25 cents at full depth
— enough to beat, not enough to sound out of tune.

**No 64-bit division anywhere.** The comb needs `delay = samplerate/frequency`,
and the oscillator already carries `inc = 2^32·f/fs`, so `delay = 2^32/inc`.
`2^32` does not fit in 32 bits, but `0xFFFFFFFF/inc` differs by less than one
part in four billion, and a second 32-bit division of the remainder gives the
fractional part to 1/256 of a sample.

## Cost on the target

Measured with `scripts/measure-drone-cycles.sh` — the whole engine, not a bare
oscillator, so it includes the combs, drift, per-sample panning and the
saturating stereo mix. Shape TRIPLE_SAW, comb mix 50%, feedback 0.7:

| Voices | cycles/block | µs | % of budget | marginal |
| --- | --- | --- | --- | --- |
| 1 | 117,082 | 487.8 | 8.4% | — |
| 2 | 193,811 | 807.5 | 13.9% | 76,729 |
| 3 | 270,583 | 1127.4 | 19.4% | 76,772 |
| 4 | **347,188** | **1446.6** | **24.9%** | 76,606 |

The marginal cost is flat to within 166 cycles across the sweep, so the engine
scales linearly and there is no hidden per-voice overhead.

A bare TRIPLE_SAW oscillator is 35,341 cycles, so **Braids is only 46% of a
voice** — the other 41,000 is the comb slot, the filters, drift, the envelope,
panning and the mix. That is where the instrument's character lives, and also
where any per-voice saving would have to come from.

**Four voices is 24.9% of the audio budget on the emulator, about 50% on the
device** at the 1.96× ratio measured independently twice. That is the floor
before a single effect is switched on, and it is why CPU is now the binding
constraint — see docs/HANDOFF.md.

> These figures replace an earlier table that read 202,277 cycles and 14.5%
> for four voices. That was measured before the insert slots, the channel EQ,
> the second filter, the modulation envelopes and the patchbay existed; the
> per-voice cost has gone from 48,880 to 76,606 since. The old numbers were
> not wrong when they were taken, they were stale — which is the more
> dangerous kind, because they read as current. Re-measure before quoting any
> figure in this file.

Flash: the whole engine plus Braids is **101,864 B (~99 KB)** of the ~526 KB
free, of which our engine is 3,700 B.

## Verification

`scripts/wavmotion.py` checks the two things that matter for a drone and that
neither peak nor RMS reveals: whether it is genuinely stereo, and whether it is
actually evolving. It measures *level* (per-second RMS) and *brightness*
(per-second zero-crossing rate, a cheap stand-in for spectral centroid)
separately, because a drone can hold a steady level while its spectrum moves —
measuring only amplitude would call that static.

That distinction caught a real bug. The first version of `Render()` applied
drift to timbre but not pitch, despite a comment claiming both; `glass` read as
"static" at 0.8% level spread. With pitch drift added:

```
drone-drift.wav   level 7.6% subtle   bright 9.8% clearly moving
drone-glass.wav   level 4.1% subtle   bright 3.7% subtle
```

Note `drift` reports side/mid = +2.1 dB — the voices are hard-panned and
largely uncorrelated, so the stereo image is very wide. That is a preset
choice, not a fault, but anything summed to mono will lose a few dB.

## Not done yet

* **MIDI is not wired.** The parameter table carries the CC assignments
  (`docs/MIDI_SPEC.md`) and `fm1_ccmap_build()` builds the lookup, but nothing
  parses MIDI yet — that belongs in the firmware, where `midi_get()` lives.
* **No parameter smoothing.** 7-bit CC is 128 steps, which will zipper on a
  slowly automated cutoff over a sustained drone. A one-pole slew at block rate
  is the fix; it is not written.
* **No unison, binaural or Haas.** The globals exist in the table; only
  `SPREAD` and `MASTER` are implemented.
* **No glide.** `P_GLIDE` is in the table and ignored.
* **Not on hardware.** Nothing has been flashed; no device exists yet.
