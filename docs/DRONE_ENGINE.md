# The drone engine

Three always-on Braids voices, each through a tuned comb, with slow independent
drift, into a four-channel effects rack and out as stereo. **It runs on the
device** — see [FIRMWARE_SAFETY.md](FIRMWARE_SAFETY.md) for how it gets there,
and [MEASUREMENTS.md](MEASUREMENTS.md) for what it costs.

```
dsp/engine/fm1_params.h   the parameter table: label, range, default, MIDI CC
dsp/engine/fm1_comb.h     tuned feedback comb -- the resonator
dsp/engine/fm1_drift.h    slow random walk, block rate
dsp/engine/fm1_route.h    the effects rack: types, routing, tempo sync
dsp/engine/fm1_drone.h/cc the engine: voices, mix, control
dsp/host/render_drone.cc  host renderer with four presets
dsp/target/probe_drone.cc the same engine, measured on the emulated CPU
```

All MIT and written here. It links the MIT Braids port in `dsp/mi/` and
contains no GPL-derived code, so the engine stays reusable outside this device
([LICENSE_REGISTER.md](LICENSE_REGISTER.md)).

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

## The signal path, as built

**Signal path**

```
voice 1..3 ─┐                           ┌─ CH1..4 ─┐
            ├─ 4 cables each, DEST+GAIN ┤          ├─ SUM ─ master ─ OUT
FX 1..4   ──┘                           └──────────┘
```

- Every node has **four output cables**, each with a destination and a gain.
  `DEST = ---` unplugs one. Mixer channels have no DEST — they always sum to SUM,
  which is the last stage.
- FX rack runs **block-at-a-time** unless a cable points backward (proven
  bit-identical to the per-sample path via `dsp/host/fx_equiv.cc`).

**Filters** — all trapezoidal (Simper TPT), no Chamberlin left anywhere.
6/12/24 dB all land on the stated cutoff; RES 0 is Butterworth.

**Modulators** — 4 LFOs (rate/amount/phase/wave/jitter/energy/trig/polarity,
waves SINE·TRI·SAW·RAMP·SQR·S&H·SMOOTH) and **4 modulation envelopes** (AHDSR +
per-segment curves + trigger + loop), all available as matrix sources.

**The modulation matrix** — **32 global slots**, each `SOURCE / TARGET /
CURVE / AMOUNT`, one per knob on one page (MOD → MATRIX), ALGORITHM walking
the rows in a seven-row window with a live bar per row.

- Sources: `---`, LFO1-4, DRIFT, VCA, EN1-4, VEL, KEY, RND, RNDQ
  (`MD_SRC_*`, `MD_SRC_COUNT` 15). The last four are per-voice and sampled
  at the note-on EDGE — the `strikes` counter, not the gate level — and held
  without slewing until the next note. RND is a continuous random, RNDQ the
  same thing quantised to `MD_RNDQ_LEVELS` (7) steps with an exact zero in
  the middle. Appended, so stored SOURCE bytes keep their meaning and
  `PATCH_MAGIC` does not move.
- Targets: a flat byte, **139 of them** (`MT_NTARGET` is 140 counting NONE),
  grouped so SHIFT + the target knob jumps an INSTANCE — 3 voices × 16
  destinations (`MD_NDEST`), an **ALL VOICES** run of 16, 4 FX channels × 16
  slots (`MT_FX_N`), 4 mix buses × (LEVEL, PAN), and MASTER / SPREAD / GAIN.
  `fm1_modtgt_decode()` owns the layout; nothing else may. The SHIFT stops
  are `FM1_MTJUMP` (14 of them, one per instance), **not** `FM1_MTCAT_BASE`,
  which is the six category bases.
- **PUSH, not pull.** `ModBlock()` runs once a block, before any voice, and
  sums every slot into `DroneVoice::mod[]` and `Drone::gmod_`. A use site
  reads one array entry. Pulling — which is what the per-voice block it
  replaced did — would mean scanning all 32 slots per destination.
- `ALL` re-reads its source per voice, so `DRIFT → ALL PITCH` is three
  independent wanders and `LFO1 → ALL PITCH` is one shared movement. That
  distinction is the reason drift is a source at all.
- Global targets split two ways: FX P1/P2/MIX and SPREAD are **pushed**
  through their setters every block (and once more when a row is unplugged —
  `gmod_live_`, or the parameter freezes where the source left it); mix
  levels, pan and master are **read through `ModGlobal()`** where they are
  used.

**It replaced the per-voice block**, which was nine fixed destinations with
the source hidden under SHIFT and no reach outside a voice. Removing it
renumbered 18 per-voice parameters — `PATCH_MAGIC` was `0xDD` at the time. <!-- doc-check: history -->

**Effects** — `FX_NTYPES` is `NONE, CHORUS, FOLD, DRIVE, WIDTH, LP, HP,
CRUSH, DELAY, VERB, PLATE, SHIMR` — the last three are one reverb in three rooms,
shown as HALL / PLATE / SHIMMER and selected on ALGORITHM like any other
type. Each channel owns one **32 KiB line**, handed to whichever
effect is loaded: the chorus keeps a 1024-sample window at each end, the
delay takes the whole thing as int16 (371 ms), and the reverb carves it
into ten lines totalling 16,375 of the 16,384.

The reverb is the **Griesinger/Dattorro** topology — four input diffusers
into a figure-of-eight loop of two halves, each a long delay, a damping low
pass and two more allpasses — following Clouds
(`references/eurorack/clouds/dsp/fx/reverb.h`, MIT, same source as Braids),
reimplemented in integer. Its first version was a Hadamard FDN that passed
every test and sounded like a chirpy resonator; see bug family 9.

PLATE is the same topology at two thirds the size with more diffusion — a

## Design decisions, and why

**Three voices, full `MacroOscillator` each.** Every voice keeps all 48 shapes
rather than being specialised to the cheap ones. Three is already nine
oscillators, since the `TRIPLE_*` shapes are three detuned oscillators apiece.
The count is `FD_VOICES` in `dsp/engine/fm1_drone_c.h`; it was four while the
engine ran only on the host, and the device settled it at three.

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
