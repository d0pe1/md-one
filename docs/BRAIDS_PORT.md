# Porting Braids to the FM-1

Status of the vertical slice, 2026-10-16. Everything below was measured.

**Result: Braids' macro oscillator — all 48 shapes — compiles for pi32v2, fits
in ~97 KB of the ~526 KB free, needs no soft-float, and renders in tune at
44.1 kHz with no regenerated tables.**

## Why Braids and not Plaits, Rings or Clouds

Mutable's catalogue splits cleanly along one line: which MCU it was written
for. Counting `float`/`double` tokens across each module's DSP sources:

| Module | float tokens / 100 lines | Original MCU |
| --- | --- | --- |
| **braids** | **0.0** | STM32F1, 72 MHz, **no FPU** |
| **tides (v1)** | **0.0** | STM32F1 |
| **peaks** | **0.0** | STM32F1 |
| **streams**, **frames** | **0.0** | STM32F1 |
| stages | 4.0 | STM32F4 + FPU |
| tides2 | 5.8 | STM32F4 + FPU |
| clouds, marbles | 6.0 | STM32F4 + FPU |
| rings | 8.2 | STM32F4 + FPU |
| warps | 8.9 | STM32F4 + FPU |
| elements | 9.4 | STM32F4 + FPU |
| **plaits** | **10.0** | STM32F4 + FPU |

~~The FM-1 has no FPU and no libgcc soft-float, so a single `float` fails the
link.~~ Braids was written under exactly that constraint and ports almost
directly. ~~Rings, Clouds, Elements and Plaits assume hardware floating point
and would each need a full fixed-point rewrite — a different project.~~

> **The premise of this whole section was wrong, and the table is still
> useful.** The FM-1 *does* have a hardware FPU, reachable through one
> undocumented JieLi flag (`-mfprev1`); see
> `docs/HARDWARE_ARCHITECTURE.md`. Every argument below that reasons from
> "no FPU" to "cannot run" is void, and the sections that follow show what
> happened when each was re-measured with the flag on. Plaits' `string` now
> ships as shape 48 — **Plaits STRING, ported**, below.
>
> The float-token column keeps its value: it still predicts *how much work a
> port is*, which is why Braids was the right first choice and still is. It
> just never predicted what it was read as predicting.

This is also why hortator could ship Plaits' *drum* models: those are the
cheap, mostly-integer ones. It is not evidence the rest of Plaits fits.

### Plaits, measured — the prediction above, confirmed

The section above argued from source inspection that Plaits assumes an FPU.
On 2026-10-17 it became possible to test that claim rather than infer it:
M-VAVE's official SDK ships `libcompiler_rt.a`, which supplies the soft-float
arithmetic our toolchain lacks, so Plaits **links** for the first time
(`docs/LICENSE_REGISTER.md`).

It links. It does not run.

These are **emulator instruction counts**, and the honest way to read them is
against the rate this chip can actually retire instructions — not against a
cycle budget, because the emulator counts one cycle per instruction and the
device does not.

| Engine | insns / 24-frame call | per 256-frame block | **MIPS required** |
| --- | --- | --- | --- |
| wavetable | 146,938 | 1,567,336 | **270** |
| virtual_analog | 172,597 | 1,841,033 | **317** |
| fm | 220,687 | 2,353,998 | **405** |

A 256-frame block is 5.804 ms, so 1,567,336 instructions inside one demands
270 million instructions a second. **The device's measured ceiling is 204
MIPS** — and that is the ALU loop, a dependency chain of register adds
touching no memory at all, timed against the 24 MHz crystal on GLO ▸ BENCH.
Put a memory round trip in the loop and it measures **86**.

So Plaits' *cheapest* engine needs 1.3× more instruction throughput than the
chip manages with zero memory traffic, and 3.1× what it manages with any.
Soft-float Plaits, linking `libcompiler_rt.a`, will be nowhere near a
register-only ceiling. That is **one voice, free-running**; the shipping
four-voice engine — two filters, EQ, drive, AHDSR, patchbay and mixer — runs
at **42% of wall-clock block time**, measured on the device.

> **AND THE WHOLE TABLE IS VOID, because it measured SOFT float.** See below.
> It is kept because what it got wrong is worth more than what it got right.

The gap is the whole story:

```
Braids, dearest shape  (HARMONICS)     45,139 insns / voice / block
Plaits, cheapest engine (wavetable) 1,567,336 insns / voice / block
                                        ~35x
```

Same algorithm class, same chip, same harness. The only difference is the
number format — and on a chip with no FPU, that difference is everything.

### It links, it does not run — and that was the missing compiler flag

**2026-12-02. The table above is void.** It linked `libcompiler_rt.a`, which
is M-VAVE's **soft-float** library, so every `+` in it was a call. Those
calls disassemble out of the SDK's own copy at:

| helper | instructions |
| --- | --- |
| `__addsf3` | **130** |
| `__mulsf3` | 99 |
| `__divsf3` | 111 |
| `__fixsfsi` | 24 |

The chip has a hardware FPU — it was switched off by a missing compiler flag,
not absent (`HARDWARE_ARCHITECTURE.md`) — and with `-mcpu=r3 -mfprev1` each of
those becomes **one instruction**. Re-measured with
`scripts/measure-plaits-cycles.sh`, same harness, same 24-frame call, same
`-DTEST` portable stmlib paths:

| engine | soft float | **hardware float** | ratio | **MIPS required** | was |
| --- | ---: | ---: | ---: | ---: | ---: |
| wavetable | 147,594 | **9,137** | 16.2× | **17** | 270 |
| virtual_analog | 172,597 | **9,046** | 19.1× | **17** | 317 |
| fm | 220,687 | **13,178** | 16.7× | **24** | 405 |
| string | — | **12,486** | — | **23** | — |
| modal | — | **17,629** | — | **32** | — |

against the device's measured **204 MIPS** register-only and **86** with a
memory round trip. **Every one of them fits, with room to spare.**

**The harness was validated by reproducing the number it overturns.** Run in
`SOFT=1` mode it reports 147,594 instructions a call against the 146,938 this
document has carried since 2026-10-17 — 0.45% apart. That is the check that
matters: it proves the probe measures what the original measured, that the
engine is doing real work rather than cheaply rendering silence, and
therefore that the hardware-float column is real.

**`modal` halted until the harness was fixed, and the fix matters more than
the engine.** `dsp/target/probe.ld` claimed no `.ctors`, so the linker placed
it as an **orphan section**: inside RAM, but outside `_data_start.._data_end`
and outside `.bss` — neither loaded from flash nor zeroed — and crt0 never ran
it either. Braids has no global constructors and never noticed in seven weeks
of probes.

Plaits' two **resonator** engines have one each, and they failed differently:

- `modal` called through the unconstructed object and halted with *"core 0
  jumped to 0x00000000"*.
- `string` **ran anyway and produced a number**, which is the worse failure of
  the two. It happens to be the right number — 12,486 both before and after —
  but that could not have been asserted before the fix, only observed after.

`.ctors` and `.init_array` are now claimed inside `.data`, so the probe's
existing copy loop carries them, and the probe runs them before `Init()`.
Verified neutral for every other probe: Braids' HARMONICS measures 52,633
instructions a block with the old linker script and the new one.

**What this does and does not mean.** These are emulator instructions at one
per cycle; the device averages ~2.9, so read them as a lower bound — but a
lower bound 10× under the ceiling is still a different answer from
"impossible". Nothing is ported: Plaits is built straight out of
`references/eurorack`, not vendored, because measuring before porting is
still the right order. `string` needs `fabsf` **inside** its sample loop,
which `dsp/target/fpshim/fastmath.c` supplies as a sign-bit clear — a real
port needs a real single-precision libm, which is the one genuine deliverable
this leaves behind.

> **The sentence this section replaces was "It links. It does not run."** It
> was true, carefully measured, falsifiable, and it answered a question
> nobody had asked: *how fast is Plaits when every float operation is a
> hundred-instruction function call?* The port decision for the whole
> instrument — Braids rather than Plaits, Rings, Elements or Clouds — rested
> on it. Recurring bug family 8 does not only apply to tests.

#### What was done to make the measurement falsifiable

* **Trigger state was handled, not ignored.** 11 of Plaits' 22 engines read
  `EngineParameters::trigger`, and nine branch on `TRIGGER_UNPATCHED`
  specifically — they behave *differently* unpatched rather than merely
  staying silent. Free-running engines were measured unpatched; triggered
  ones get a rising edge on the first block and are measured while ringing,
  which is the expensive part. Measuring an untriggered percussive engine
  would have given a flatteringly low number — the same trap Braids'
  `strike_` flag set, documented above.
* **The spread was sampled rather than assumed**: 1.5x between cheapest and
  dearest, against 3x across Braids' shapes. No spread rescues something that
  starts at 270 MIPS against a 204 MIPS ceiling.
* **stmlib's portable paths** were used (`-DTEST`), not its ARM inline
  assembly (`ssat`, `usat`, `vsqrt.f32`), which this chip cannot execute.
* **The libm surface is tiny** and was not the obstacle: Plaits calls no libm
  at all — its own comments say *"to avoid the call to sinf, we use a 3rd
  order polynomial"* — and stmlib needs only `sqrtf`, `sinf`, `cosf` and
  `fabsf`, none at audio rate.

#### What this does not overturn

**Float is not forbidden by the chip, only by our link.** That correction
stands and is useful on its own: it removes the failure mode where a stray
`0.5` produces a cryptic missing-symbol error, and it allows `exp()` and
`sin()` at setup rate.

**Plaits is still interesting as algorithms, not as code.** A hand-written
fixed-point port of one or two engines is a different project with a
plausible budget — exactly how Braids got here. The two worth the effort for
a drone instrument are `modal` and `string`, the resonators.

hortator's integer Plaits *drum* ports are evidence the approach works, but
they are **GPL-3.0-only** and would live in `firmware/`, never `dsp/`. A port
written from the MIT original keeps `dsp/` reusable and is the cleaner route.

> **Superseded, and not by a fixed-point rewrite.** The paragraph above
> picked the right two engines for the wrong reason. `string` shipped as
> shape 48 — Emilie's float source, unmodified, through the hardware FPU. No
> hand-written port was needed and none should be attempted: the vendored
> code is MIT, re-pullable, and *measurably correct* against upstream in a
> way a transcription never is. See **Plaits STRING, ported** below.

#### The experiment is not in the tree

~~Plaits was never vendored into `dsp/`, and the probe was never added to
`dsp/target/`, because measuring before porting was the entire point.~~

Both halves of that are now out of date. `dsp/target/probe_plaits.cc` and
`scripts/measure-plaits-cycles.sh` are in the tree — they are what overturned
the verdict — and `dsp/mi/plaits/` holds the string path. The measuring-first
principle held; it just produced a different answer the second time it was
applied with the right compiler flags.

## Plaits STRING, ported

Shape 48. Extended Karplus–Strong, Emilie Gillet's `StringVoice` vendored
unmodified under MIT, running on the hardware FPU at 44.1 kHz.

### What it actually cost

| | |
| --- | --- |
| Vendored files | 9 (`scripts/vendor-plaits.sh`) |
| Generated tables | `lut_svf_shift`, 257 floats, 1,028 B |
| Local patches | 1, and it changes two numbers |
| libm written | `fabsf`. That is the whole list for this path |
| Flash | +7,272 B of 581,564 |
| RAM pool | +16,764 B — 5,588 B per voice, of which 5,120 is String's two delay lines |
| **RAMTEXT** | **+4,318 B, leaving 1,812 B of 65,536** |
| Cost, 3 voices | 284,291 instructions/block against TRIPLE SAW's 241,600 |

**RAMTEXT is now the binding constraint on this instrument**, and by a wide
margin — flash has 343 KB spare and the pool 13 KB, but the 64 KiB of RAM the
audio path executes from has 1.8 KB. Anything further that must run from RAM
needs something else moved out first. `firmware/tools/build.py` fails the
build rather than letting it overflow.

It has to run from RAM, too, and not merely for speed: `fm1_drone.o` lives in
`.fast_text`, so a call from it down to XIP is 4 MB and
`R_PI32V2_LONG_JUMP_23M2` cannot encode 4 MB. Leaving the Plaits objects in
flash does not run slowly, it fails the link.

### Per-voice cost against the Braids shapes

**Measured on `FM-1_971`, 2026-12-02** — three voices sounding, no FX,
default patch, peak over a 5-second window read from GLO ▸ BENCH. The budget
is 139,319 ticks:

| shape | peak ticks | **% of budget** |
| --- | ---: | ---: |
| SINE TRIANGLE (3) | 27,511 | 19.7% |
| STRUCK BELL (32) | 27,490 | 19.7% |
| TRIPLE SAW (9) | 31,350 | 22.5% |
| **STRING (48)** | **32,314** | **23.1%** |

Idle, with nothing gated, is 3.3%. Zero late blocks throughout, and STRING
repeated to the exact tick across two separate runs.

**STRING is the dearest shape, by 0.6 points of budget over TRIPLE SAW.**
The whole spread from cheapest shape to dearest is 3.4 points across three
voices — about 1.1 points per voice — because the oscillator is a minority
of what a block costs. Filters, envelopes, EQ, panning and the mix are most
of the 16.4 points that gating three voices adds.

Oscillator cost and FX cost add independently, so a patch sitting at 86% of
budget becomes about 86.6% with STRING in it rather than a Braids shape.

#### The emulator over-predicted this five-fold, and mis-ranked the shapes

The same comparison through `scripts/measure-drone-cycles.sh`, marginal cost
of the third voice so the fixed overhead is already paid:

| shape | insns/block | per voice |
| --- | ---: | ---: |
| BOWED | 186,290 | 54,471 |
| PLUCKED | 200,597 | 59,079 |
| TRIPLE SAW | 241,600 | 73,082 |
| STRUCK BELL | 256,732 | 77,962 |
| STRING (48) | 284,291 | 87,186 |

That table says STRING costs 19% more than TRIPLE SAW per voice. The device
says 2.7% more of a block. **It also gets the order wrong**: STRUCK BELL
ranks above TRIPLE SAW here and below it — tied with the cheapest shape —
on hardware.

`docs/MEASUREMENTS.md` already warns that the emulator is a lower bound, because it
counts one instruction per cycle where the device averages ~2.9. This is a
second and separate effect: **that ratio is not uniform across shapes.**
Braids' digital shapes read `braids/resources.o`'s 55 KB of wavetables,
which `firmware/app.ld` deliberately leaves in XIP flash because they do not
fit in RAM, while STRING's entire working set is 5 KB of delay lines in
`.fast_text`. Shapes that touch flash and shapes that do not are not on one
scale, and no instruction count can see the difference.

**Do not use the emulator to compare one shape against another.** It is
sound for "did this change make this code cheaper", which is what it was
built for. The BENCH page is the only thing that ranks shapes.

### The sample rate did not bite, and here is why

Braids cost weeks of rate bugs because its constants are baked into
`digital_oscillator.cc` where no table generator can see them. Plaits is the
opposite: every rate dependency on the string path is symbolic in two
constants in `plaits/dsp/dsp.h`. The audit is in the preamble of
`dsp/mi/patches/0005-plaits-sample-rate.patch`; the whole list is three lines,
two of them in `string.cc` and one in `engine.h`, and `string_voice.cc`
contains no absolute time or frequency at all.

`scripts/check-plaits-pitch.sh` measures it rather than asserting it —
autocorrelation over four octaves, because a struck string's loudest partial
is frequently not its first:

```
note   expected        measured       error
  36      65.41 Hz       65.52 Hz      +3.0 cents
  48     130.81 Hz      131.00 Hz      +2.5 cents
  60     261.63 Hz      261.94 Hz      +2.1 cents
  72     523.25 Hz      525.47 Hz      +7.3 cents
```

The failure it is built to catch is 48000/44100 = **+147 cents**.

### Three knobs into two

Upstream's `StringEngine` maps `harmonics → structure`, `timbre² →
brightness`, `morph → damping`. The engine has TIMBRE and COLOR, so the
bottom two are kept, in order and with the same squaring, and **STRUCTURE has
nowhere to go** — it is fixed at 0.25, deliberately the dead zone where
`String` takes neither the curved-bridge nor the dispersion branch, i.e. the
plain Karplus–Strong string.

That is a gap, not a design. The fix is a third oscillator parameter,
`P_STRUCT`, and the moment to add it is the `PATCH_MAGIC` bump the macros
work already needs — both are patch-format changes and one migration is
cheaper than two.

### What is ours rather than Emilie's

One thing: the sequencing in `PlaitsStringVoice::Strike()`. Upstream chooses
between a continuously-excited string and a plucked one from whether a
trigger is patched. A drone instrument wants both, so the adapter runs the
string sustained by default and, on a strike, switches the dust off for
exactly one period — `1/f0` samples, the same figure `StringVoice` computes
for itself — and lets the noise burst through. Both are upstream code paths.

### It takes StringVoice, not StringEngine

`StringEngine` is three `StringVoice`s behind a round-robin allocator so a new
note does not cut the ringing one. This engine already has three independent
voices with their own envelopes, so that allocator would be a second, worse
copy of something we have, at three times the cost and three times the RAM.

### Why resources.cc is generated and not copied

Upstream's is 76,484 B of object — wavetables, chord tables, FM patch banks,
speech data — and the string path references exactly one symbol out of it.
`scripts/gen-plaits-resources.sh` recomputes `lut_svf_shift` from MI's own
formula and **refuses to write the file unless all 257 entries match
upstream's shipped values as float32**. They do. That proves two things at
once: the formula in `lookup_tables.py` is the one that produced the shipped
table, and our file carries upstream's exact bits.

## FM, measured — what the chip was built for

Plaits' `fm` engine needs 405 MIPS for one voice, against a measured ceiling
of 204. The thing it is *imitating* needs about 8.

Measured with `dsp/target/probe_fm.cc` via `scripts/measure-fm-cycles.sh`:
`OPS` operators in a serial stack, the deepest one fed back into itself. A
stack is the worst case — every operator runs every sample and none can be
skipped.

| Configuration | cyc/block | per voice | **per operator** | % budget |
| --- | ---: | ---: | ---: | ---: |
| 2-op, no feedback | 59,412 | 14,853 | 7,427 | 4.26% |
| 2-op, feedback | 62,489 | 15,622 | 7,811 | 4.49% |
| 4-op, feedback | 123,929 | 30,982 | 7,746 | 8.90% |
| 6-op, feedback | 181,274 | 45,318 | **7,553** | 13.01% |
| 6-op, 1 voice | 45,316 | 45,316 | 7,553 | 3.25% |
| 6-op, 12 voices | 525,378 | 43,782 | 7,297 | 37.71% |

> **Every figure in this section is from the emulator, and the emulator was
> 1.92x optimistic about the engine as a whole** when checked against
> hardware on 2026-10-22 (`ROADMAP.md`). The stall falls entirely on code
> that reads flash, and FM is almost nothing but sine-table lookup -- so
> these numbers are the ones most likely to be wrong, in the direction of
> being too good. At a Braids-like 3x, twelve 6-operator voices would need
> ~270 MIPS rather than ~90, and would not fit. It may stall less:
> one small table with high locality is a kinder access pattern than
> mip-mapped wavetables. **Nobody has measured it on the device.**

**An operator costs 7,553 cycles per voice per block, and that figure barely
moves** — 7,427 to 7,811 across every configuration, including the step from
one voice to twelve. FM scales linearly in operators and in voices, with no
shared state to contend for. Feedback costs 5%: one multiply and one `q15_t`.

The number that reframes the engine question:

```
one Braids oscillator (HARMONICS)   45,139 cycles / voice / block
a six-operator FM voice             45,318 cycles / voice / block
```

**A full DX7-class voice costs the same as one Braids shape.** And the stock
FM-1 firmware's own configuration — 12 voices of 6 operators, 72 simultaneous
operators — comes to **~90 MIPS**, with the filters, EQ and patchbay still
affordable on top. (This read "37.7% of budget" before the clock was
corrected; see the warning on the Plaits table above for why an emulator
count must not be quoted as a percentage of cycles. 90 MIPS against the
device's measured 86 mixed / 204 register-only is the same caution the box
below gives, stated in a unit that cannot be rescaled into optimism.)

### Why it is so cheap, when Braids is not

Two reasons, and neither is implementation quality.

1. **A Braids "shape" is usually several oscillators.** `TRIPLE_SAW` is three
   detuned saws; `HARMONICS` is an additive bank. Priced in operators, every
   Braids shape is already a small FM patch: `FILTERED_NOISE` at 15,129 is two
   operators, `HARMONICS` at 45,139 is six.
2. **Sines do not alias.** Band-limiting is the expensive part of a saw or a
   pulse — Braids pays for wavetable lookups, interpolation, and in places a
   correction term. A sine has one partial, so an FM operator is a table read,
   a linear interpolation and an add. The modulation *is* the add.

Phase modulation is the cheapest way to get a moving spectrum out of a chip
with no floating point, which is presumably why this chip is in this box.

### The primitive already existed

`fm1_osc_sine_pm()` has been in `dsp/shared/fm1_osc.c` since bootstrap,
validated against a double-precision sine by `dsp/tests/test_osc.c`. The
header's opening comment anticipated exactly this:

> *The six-operator engine, harmonic-spectrum editor and wavetables come later
> and plug in at the same seam.*

Making it usable took one change: `extern "C"` guards. The implementation is
C, the engine and probes are C++, and nothing had ever included the header
from C++ before — so the first attempt failed to link against a function
plainly present in the object file.

### What the table deliberately excludes

**Envelopes.** A DX7 voice carries one per operator, and ours is priced at
~4,575 cycles/voice/block (`SIGNAL_PATH.md` §8). Six of those is 27,450 —
*more than half again what the six operators cost*. Leaving them out is the
point: the envelopes, not the oscillators, are where a six-operator voice
gets expensive.

**Algorithm routing.** A serial stack is one hardwired topology. The DX7's 32
algorithms need a per-operator sum of selected modulator outputs — a few adds
per operator, small but not zero, and not measured here.

This is a cost measurement, not a design. Nothing is built.

## Provenance — take it from upstream, not from VCV

AudibleInstruments is two projects in one tree, and the distinction decides
our licence:

```
AudibleInstruments/
  src/        GPL-3.0-or-later  (c) Andrew Belt   <- Rack wrappers. NO DSP.
  res/        (c) Emilie Gillet, by permission    <- panel art. NOT open.
  eurorack/   MIT (c) Emilie Gillet               <- the actual algorithms.
```

`src/Braids.cpp` is parameter plumbing; every sample comes from
`eurorack/braids/`. We vendor from **`pichenettes/eurorack`** upstream
(`f4cfa76`, stmlib `e3bd7c9`), MIT, headers intact — so the port can live in
`dsp/` and stay reusable. Taking the same algorithm from VCV's `src/` or from
hortator would have made it GPL and confined it to `firmware/`.

Caveat inside `eurorack/` itself, per its README: **STM32F projects are MIT,
AVR projects are GPL-3.0.** Braids is STM32F. Check before porting anything
else.

`scripts/vendor-mi.sh` copies the minimal set and writes `dsp/mi/PROVENANCE.md`
with a SHA-256 per file.

### The one place we diverge from upstream

`dsp/mi/patches/0001-random-per-core.patch` — **`stmlib::Random` keeps its
generator state per CORE**, applied by `vendor-mi.sh` after every copy so a
re-vendor cannot silently drop it.

Upstream holds one static word shared by every caller, which is right on a
single-core STM32 and wrong here: the second core renders voices alongside
the first, so two cores step that word at once. It is a data race, and —
the part that actually costs us — it makes the output non-deterministic,
which would take every hash-based test of the split with it.
`fm1_core_id()` (`dsp/shared/fm1_core.h`) reads the `cnum` register in one
instruction and returns 0 on a host, so the host suite is unchanged.

Separately, and in **our** code rather than theirs, each voice now carries
its own stream (`DroneVoice::rng`, swapped in around `osc.Render`). The two
fix different things: the patch stops the race, the swap stops a voice's
output from depending on which core rendered it or on what the other voices
drew. `test_voice_independence` in `test_mix.cc` is the guard — verified to
fail (64 of 64 blocks differing) with the swap removed.

Only the **digital** shapes draw from this generator. `analog_oscillator.cc`
never does, which is why TRIPLE SAW — the shape every cycle figure in
`docs/` was measured with — would pass that test either way.

**If the patch ever fails to apply**, upstream has changed `random.h` and the
change has to be re-made by hand. Do not skip it: the failure is invisible
until somebody plays a noisy shape on two cores.

## What it took to compile

The toolchain does support C++ (`clang++` is a symlink to `clang`,
`-target pi32v2`), but it is strictly freestanding — no libc headers, no
libstdc++. MI includes `<inttypes.h>`, `<cstring>`, `<algorithm>`, `<cstdlib>`
but uses almost nothing from them, so `dsp/mi/shim/` provides a few dozen
lines: the `stdint` typedefs, three `mem*` declarations (linked from Dinghy's
`libc.c`), and `min`/`max`/`swap`/`fill`/`fill_n`/`upper_bound`.

`<cmath>` and `<cstdio>` are deliberately **empty**, so any real use of libm
fails loudly at compile time instead of silently pulling in soft-float.

Compiled for pi32v2, `-O2 -ffreestanding -nostdlib -fno-exceptions -fno-rtti`:

| Object | Size |
| --- | --- |
| `fm1_braids.cc` (our adapter) | 1,032 B |
| `analog_oscillator.cc` | 4,864 B |
| `digital_oscillator.cc` | 28,056 B |
| `macro_oscillator.cc` | 4,860 B |
| `resources.cc` (all LUTs) | 60,172 B |
| `random.cc` | 392 B |
| **total** | **99,376 B (~97 KB)** |

`dsp/target/check.sh` confirms **no soft-float helpers and no 64-bit division**
in any of it. `resources.cc` is 400 KB of *source* but only 60 KB of data.

## The sample-rate problem — solved at source

**Resolved 2026-10-16: the tables are now regenerated at 44.1 kHz and
`kPitchCorrection` is 0.** `scripts/gen-braids-resources.sh` re-runs MI's own
generators with `sample_rate = 44100`, so every rate-dependent table is right:
pitch, SVF cutoffs, resonator tuning, bowing/blowing envelopes, granular rates
and oscillator delays. The interim pitch-offset hack is described below for the
record, because the reasoning still explains *why* the tables matter.

### Running MI's python2 generators

The generators are Python 2 and predate modern numpy, so the script copies them
to a temp directory and applies the minimum mechanical fixes, leaving
`references/eurorack` pristine:

| Fix | Why |
| --- | --- |
| `print x` → `print(x)` | py2 print statement |
| `builtins.xrange/unicode/long` | py2 builtins the compiler uses |
| `string.uppercase` → `ascii_uppercase` | renamed in py3 |
| `str.translate(table, delete)` → 3-arg `str.maketrans` | py2's 2-arg translate has no py3 equivalent |
| `file(…, 'wb')` → `open(…, 'w')` | `file` is gone; it writes text |
| `map(ord, …read())` → `list(…read())` | py3 binary reads already yield ints |
| `n = size / ratio` → `//` | int division used as a slice index |
| `.astype(int)` on fmod results | numpy ≥ 1.12 rejects float indices |
| `sys.path` insert | py2 implicit relative imports |

### Validating the pipeline

Correctness was established by **regenerating at 96000 and diffing against
upstream's committed `resources.cc`**:

```
upstream tables: 45   ours: 45
ALL DATA TABLES IDENTICAL -- the diff was declarations only
```

The only textual differences are `const X*` vs `const X* const` in the index
arrays, because the committed file predates a const-correctness change in
stmlib's compiler. Every one of the 45 data tables matches byte for byte.

That check immediately caught a real bug. `lookup_tables.py` **reassigns
`sample_rate = 48000` partway through**, in the envelope-increments section,
deliberately pinning envelope rates to 48 kHz independently of the audio rate.
A naive `s/^sample_rate = .*/` replaced both and silently corrupted
`lut_env_portamento_increments` — 127 of 128 entries wrong. The generator now
substitutes `count=1` and says so:

```
sample_rate: 2 assignment(s) present, first set to 44100
```

Without the 96 kHz round-trip that corruption would have shipped unnoticed.

### Result

| | Before (96 kHz tables) | After (44.1 kHz tables) |
| --- | --- | --- |
| `kPitchCorrection` | 1724 (13.47 semitones) | **0** |
| Pitch | correct, via the offset | correct natively |
| Envelopes, filters, grains | **2.18× fast** | correct |
| `resources.cc` object | 60,172 B | 58,964 B |

Measured after regeneration, TRIPLE_SAW at timbre 0, with no correction:

| MIDI | Expected | Measured |
| --- | --- | --- |
| 36 | 65.41 Hz | 65.1 Hz |
| 48 | 130.81 Hz | 131.1 Hz |
| 60 | 261.63 Hz | 261.5 Hz |

The physical models now behave too — `plucked` at MIDI 40 shows the harmonic
series of 82.4 Hz, `bowed` at 414.3 Hz (5× 82.9), `struck_bell` inharmonic as
it should be.

`dsp/mi/braids/resources.cc` and `.h` are therefore **generated, not copied**;
`vendor-mi.sh` no longer copies them and `dsp/mi/braids/RESOURCES_GENERATED.md`
records it.

## Appendix: the interim pitch-offset approach

Braids runs at 96 kHz (`braids.cc: sys.Init(F_CPU / 96000 - 1, true)`); the
FM-1 runs at 44.1 kHz. Its pitch table is generated by
`braids/resources/lookup_tables.py` as

```python
sample_rate = 96000
increments = excursion / sample_rate * pitches     # excursion = 2**32
```

Replay those increments at 44.1 kHz and

```
f_out = increment * 44100 / 2^32 = f(pitch) * 44100 / 96000
```

— **flat** by `12 * log2(96000/44100) = 13.4676` semitones. Asking the table
for a note that much *higher* returns exactly the increment 44.1 kHz needs, so
a constant pitch offset of `13.4676 * 128 = 1724` units cancels it, with a
0.12-cent residual. No table is regenerated.

Measured, TRIPLE_SAW at timbre 0:

| MIDI | Expected | Measured |
| --- | --- | --- |
| 36 | 65.41 Hz | 65.1 Hz |
| 48 | 130.81 Hz | 131.1 Hz |
| 60 | 261.63 Hz | 261.5 Hz |

with clean saw harmonic series above each. The residual is `wavstat.py`'s
~17-cent log-bin resolution, not pitch error.

> I first applied this correction with the wrong sign, and the render came out
> 26.94 semitones flat — exactly twice 13.47. The octave ratios were still
> perfect, which is what identified it as a constant offset rather than a table
> problem. Worth keeping as a reminder that "it sounds wrong" is much less
> useful than "it is wrong by exactly 2x the correction".

### What the offset does and does not fix

**Pitch is correct for every shape.** Both `AnalogOscillator` and
`DigitalOscillator` read `lut_oscillator_increments`, so one correction covers
all of them — verified: `saw_swarm` and `harmonics`, both digital shapes, come
out at the right fundamental.

**Character is still wrong for shapes calibrated in seconds or absolute Hz.**
The SVF and resonator coefficients, bowing/blowing envelopes, granular rates
and oscillator delays were 96 kHz tables running 2.18× fast. Affected shapes
are listed in `shape_is_rate_calibrated()` — the physical models, filtered,
vowel and granular ones. They are *in tune but wrong in timbre*.

Re-running `lookup_tables.py` at 44100 fixed the TABLES, and for a month this
section said that finished the job. **It did not, and the predicate's own
comment claiming it should "report nothing" was wrong.** Measured against a
96 kHz reference build of the same source, 2026-11-23:

| | shapes |
| --- | --- |
| **MATCH**, all 16 | every shape the predicate returns false for |
| **DIFFERS**, all 11 | every shape it returns true for |

The generator can only reach tables it generates. Anything calibrated in a
constant **hardcoded inside `digital_oscillator.cc`** is invisible to it.

**VOWEL is the first one run down and fixed** —
`dsp/mi/patches/0002-vowel-formant-rate.patch`. Its formant frequencies are
the hardcoded `vowels_data[9]` / `consonant_data[8]` tables in that file,
turned straight into a per-sample phase increment, so every formant sat
96000/44100 = 2.177× too low:

| MIDI 45, mid TIMBRE/COLOR | partials matched | worst level error | centroid |
| --- | --- | --- | --- |
| before | 9 / 12 | 14.9 dB | 445 Hz |
| after | 11 / 12 | 0.2 dB above −22 dB | 914 Hz |
| 96 kHz reference | — | — | 915 Hz |

It did not present as a dull vowel. Every note-on plays one of eight random
consonants for 40 ms, and in Braids that burst sits near 950 Hz — clear of a
110 Hz note. Two octaves down it landed on the fundamental's own low
harmonics and beat against them, so **the attack read as the pitch jumping**,
which is how the owner found it by ear. COLOR could not compensate: it drives
`formant_shift` over 200..711 and mid-COLOR alone needs 993.

**The open list is shorter than "ten", and two of the three reasons are
not bugs in the port at all.**

| | |
| --- | --- |
| **FIXED** | `vowel` (patch 0002), `vowel_fof` (patch 0003) |
| **THE HARNESS, not the engine** | `filtered_noise`, and almost certainly `twin_peaks` and `granular` |
| **GENUINELY OPEN** | bowed, blown, fluted, plucked, struck_bell |

**`filtered_noise` is not broken.** Its SVF cutoff comes from `pitch_`, so
at the test note it sits at 110 Hz — nowhere near the 5.5 kHz clamp. And
the twelve "partials" `compare_partials` matched were all between 92 and
157 Hz: random spectral peaks in a noise band around that cutoff, not
harmonics. The reported 24–86 cent "pitch errors" are different noise
peaks landing in adjacent bins, the levels agree within a few dB, and both
renders put their energy in the same place.

That is recurring bug family 8 exactly — *the test can be wrong instead of
the engine* — and it was predicted before it was checked, which is the only
reason it was checked rather than chased. **Before judging `twin_peaks` or
`granular`, the harness needs a noise-appropriate comparison** (band
energies, or a spectral envelope) rather than peak matching. Partial
matching is the wrong instrument for a shape with no partials.

**And then the five turned out to be two.** Decay envelopes measured
directly, one strike, 100 ms slices, against the 96 kHz reference:

| shape | reference @ 0.7 s | ours @ 0.7 s | verdict |
| --- | --- | --- | --- |
| `struck_bell` | −67.1 dB | **−67.6 dB** | matches within 0.5 dB throughout |
| `plucked` | −23.4 dB | −22.5 dB | within 0.9 dB throughout |
| `fluted` | −5.6 dB | −5.2 dB | 0.4 dB at steady state |
| `blown` | −14.3 dB | **−12.1 dB** | 2.2 dB hot, and the gap WIDENS |
| `bowed` | −17.0 dB | **−14.3 dB** | 2.7 dB hot, sustained |

`struck_bell` is exact — the `FM1_BRAIDS_CHUNK` 12/10 alternation does
precisely what it was built to do, and the bell is the shape it was built
for. `plucked` and `fluted` are within a decibel. **Only `bowed` and
`blown` are genuinely wrong**, and they share a signature: both run
2–3 dB hot, both are EXCITATION-driven (bow and breath), and in both the
excess grows over the first half-second rather than being a fixed offset.
That points at the excitation path they share, not at five separate bugs.

> **THE PARAGRAPH ABOVE IS WRONG, AND IT IS LEFT STANDING BECAUSE OF HOW
> IT WENT WRONG.** `bowed` is not hot; its harmonic envelope is TILTED,
> which an RMS envelope cannot see and which `compare_partials.py` —
> ranking the twelve loudest peaks — reported as a level error because a
> shape that has lost its top octave re-ranks which twelve those are.
> And `blown` does not share an excitation path with `bowed`: `RenderBlown`
> never touches `lut_bowing_envelope` or `lut_blowing_envelope` at all, and
> drives its breath from `Random::GetSample()`. The shared-excitation
> theory was built on a function neither shape calls, and it survived
> because nobody opened `RenderBlown` to check. See the next section.

> **AND THE TOOL LIED FIRST — twice in one investigation.** The envelope
> measurements above initially showed the bell dying at 0.4 s while the
> reference rang on, which is what sent this at `RenderStruckBell` and its
> per-call decay at all. That was `pcmenv.py` hardcoding 44100 while the
> reference renders at 96 kHz: its time axis was out by 2.177× on exactly
> the files being compared against, so a decay that MATCHED looked like one
> that collapsed. Recurring bug family 8 again, this time in a tool written
> during this very investigation to check the harness that had already
> misled it once. **Read the rate from the file.**

### `bowed`: two real rate errors, and why neither one gets fixed

Both of `RenderBowed`'s filters live at the loop rate, and `RenderBowed`
emits two samples a pass — so its loop runs at **half** the sample rate,
48 kHz under Braids and 22.05 kHz here. Both filters have hardcoded
coefficients. Both therefore land an octave and a fifth low:

| filter | where it sits | at 48 kHz | at 22.05 kHz |
| --- | --- | --- | --- |
| bridge one-pole | **inside** the string's feedback path | corner 4567 Hz | 2098 Hz |
| body biquad | on the output | resonance 497.8 Hz | 228.7 Hz |

Both are real. Measured at A2 against the 96 kHz reference with
`scripts/harmonic_envelope.py`, the body filter alone accounts for about
−0.85 dB per harmonic of tilt; the loop tracks the reference **to within
2 dB up to the eleventh harmonic** and then falls away to −25 dB by the
twenty-fourth.

Both corrections are straightforward to derive — match pole radius and
angle at the new rate — and both hold their analog response to under
1.5 Hz and 0.0001 of gain. So is the tuning: upstream subtracts a rounded
2 samples to compensate a filter whose delay is 1.222, leaving every note
sharp by 0.78 of a sample, which is **+9 cents at A2 and +27 at A4**.

**All of them were built. None of them ships.** Ranked by rms
harmonic-envelope error against the reference over MIDI 21–69 in minor
thirds (`scripts/bowsweep.sh`, lower is better):

| coefficients | 21 | 27 | 33 | 39 | 45 | 51 | 57 | 63 | 69 | mean |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **shipped** | 6.5 | 7.4 | 8.0 | 8.6 | 12.3 | 7.3 | 19.7 | 17.2 | 43.5 | **14.5** |
| bridge + body | 6.0 | 5.1 | 5.7 | 7.3 | 7.2 | 11.4 | 25.5 | 17.1 | 46.2 | 14.6 |
| bridge only | 6.2 | 5.7 | 4.7 | 7.3 | 7.8 | 10.0 | 30.0 | 22.4 | 54.1 | 16.5 |
| body only | 6.2 | 6.6 | 7.8 | 8.7 | 7.7 | 19.0 | 25.5 | 20.4 | 56.9 | 17.6 |
| tuning only | 6.6 | 7.3 | 7.6 | 10.0 | 11.5 | 17.2 | 30.7 | 27.9 | 61.2 | 20.0 |

Every correction helps below A2 and hurts above it. The two errors were
**partly cancelling**, and the bowed string is a *nonlinear limit cycle*:
brightening the loop lets the stick-slip nonlinearity sharpen its corner,
and that puts energy where a 22.05 kHz loop with 50 cells at A4 cannot
hold it. Even the pure tuning fix — 0.78 of a sample, not one filter
touched — costs 5.5 dB of mean envelope error. That is the measure of how
sensitive this is, and the reason the derivation being right is not an
argument that the change is right.

**Also built and rejected:** running the loop at the full 44.1 kHz, with
both filters re-derived again. It flattened the tilt at every note *and
destroyed the waveform* — the reference's clean Helmholtz sawtooth became
a periodic but jagged thing with the fundamental 12 dB down. Building all
four corners of (half, full) × (upstream, retuned) showed it was the rate
and not the coefficients: both half-rate builds keep the sawtooth, both
full-rate builds lose it. **Ruled out along the way:** `int8` wraparound
on the delay-line stores (saturating them is bit-identical, so it never
happens), and the bow attack length — `lut_bowing_envelope` *is*
regenerated per rate, 752 entries at 96 kHz against 362 at 44.1 kHz with
the same 6553 peak and 5242 sustain, so the attack is already 29.9 ms
against 30.0.

> **What this cost, and what it bought.** The investigation started from a
> handoff that said `bowed` ran "2.7 dB hot" with the excess growing, and
> named the excitation path it shares with `blown` as the suspect. Three
> things in that sentence were wrong: it is not a level error, `blown`
> shares nothing (`RenderBlown` calls neither envelope), and the suspect
> function is called by `RenderFluted`, which was never broken. What
> produced all three was one measuring instrument used outside its range.
> `scripts/harmonic_envelope.py` is the replacement, and
> `scripts/bowsweep.sh` makes the next candidate a one-line experiment.

### The SVF clamp: one cause, most of the remaining shapes

Not every one of the ten is its own puzzle. `lookup_tables.py` builds the
state-variable filter's cutoff table like this:

```python
f = cutoff / sample_rate
f[f > 1 / 8.0] = 1 / 8.0        # the Chamberlin SVF's stability limit
f = 2 * numpy.sin(numpy.pi * f)
```

That clamp is **a fraction of the sample rate**, so regenerating the table
moves it:

| | clamp bites above | in Hz |
| --- | --- | --- |
| 96 kHz (upstream) | semitone 127 | **12.4 kHz** |
| 44.1 kHz (ours) | semitone 113 | **5.5 kHz** |

**Fourteen semitones of filter range disappear**, and every cutoff between
5.5 and 12.4 kHz collapses onto 5.5 kHz. The generator is behaving
correctly; the limit is the Chamberlin topology, which goes unstable above
fs/8 and cannot simply be given a higher ceiling.

**Proven rather than argued**, by a prediction the clamp makes and nothing
else does. `formant_f_data`'s five formants for a BASS voice top out at
semitone 112.7 — below the clamp at both rates. A SOPRANO's reach 122.9 —
above it at 44.1 kHz only. So bass should match and soprano should not:

| `vowel_fof`, MIDI 45 | partials | worst level error |
| --- | --- | --- |
| COLOR 0 (bass) | **12 / 12** | **1.1 dB** |
| COLOR 32767 (soprano) | 10 / 12 | **19.6 dB** |

It is the same filter, the same code and the same patch; only the formant
frequencies differ, and they differ exactly across the clamp.

This reaches every shape built on `lut_svf_cutoff` — `VOWEL_FOF`,
`FILTERED_NOISE`, `TWIN_PEAKS` and the four `DIGITAL_FILTER_*` shapes — so
most of the open list is one fix rather than seven.

**THE CHEAP FIX WAS TRIED FIRST AND IS NOT ENOUGH.** Before changing a
filter topology it is worth asking whether fs/8 is a real wall or a
conservative one. It is conservative -- the generator already constrains
`damp` against instability separately -- so the clamp was raised to fs/4
(11.0 kHz at 44.1 kHz), the tables regenerated and `vowel_fof` re-measured:

| soprano, MIDI 45 | partials | worst level error |
| --- | --- | --- |
| clamp fs/8 (shipped) | 10 / 12 | 19.6 dB |
| clamp fs/4 | 11 / 12 | **16.4 dB** |
| what MATCH looks like (bass) | 12 / 12 | 1.1 dB |

Better and nowhere near enough, for a reason the arithmetic gives: the
soprano's fifth formant sits at semitone 122.9, which wants **12.4 kHz**,
and fs/4 is 11.0. Reaching it needs fs/3.5, where a Chamberlin is
genuinely marginal rather than merely conservative. The experiment cost
two renders and it closes the cheap route off properly instead of leaving
it as a thing somebody tries again next year. The generator and the
shipped tables were restored immediately afterwards.

**AND A DIRECT TPT SUBSTITUTION IS NOT EQUIVALENT. Attempted, measured,
reverted** (recoverable as `git stash` "tpt-svf attempt"). Five
`fm1_tpt_t` in place of the five Chamberlins, `fm1_tpt_g(frequency)` from
the same 1/128-semitone formant tables, `k = 64` for the Q 64 the
`>> 6` damping gives, the two integrators kept in the two state words the
Chamberlin already used:

| `vowel_fof`, MIDI 45 | bass | soprano |
| --- | --- | --- |
| Chamberlin (shipped) | **12/12, 1.1 dB** | 10/12, 19.6 dB |
| TPT, direct swap | 9/12, **25.6 dB** | 10/12, 15.9 dB |
| TPT + Braids' clipping | 9/12, **25.6 dB** | 10/12, 17.4 dB |

**The bass row is the finding.** Bass formants are all below the clamp, so
the Chamberlin was already correct there -- and the swap broke it by
25.6 dB while barely helping the soprano. The two topologies' bandpass
taps do not carry the same gain, and the error is large and
frequency-dependent, which points at a factor in `g` rather than a
constant.

The obvious suspect was ruled out on the way: Braids runs stmlib's
`CLIP()` -- a hard +-32767 -- over BOTH integrator states every sample,
and at Q 64 those states sit far above that, so the bank is a limiter
inside a resonant loop rather than a clean filter. Reproducing that
clipping in the TPT changed the bass result by **nothing at all**
(25.6 dB either way), so the saturation is not what the difference is.

So the conversion needs the two transfer functions equated on paper
first -- specifically what the Chamberlin's `bp` is scaled by relative to
Simper's `v1` -- and not a swap plus measurement. Guess-and-check in
vendored DSP is how a shape ends up subtly wrong in a way no test
catches.

### What the two filters actually do, measured in isolation

Inferring the relation from a five-formant spectrum failed twice, so the
third attempt drove ONE filter of each topology with a sine at its own
centre frequency and read the output. `dsp/build/svfcmp.cc`, 44.1 kHz,
Q 64 on both:

| fc | in | Chamberlin out | TPT out |
| --- | --- | --- | --- |
| 300 Hz | 1000 | **32767** | 1046 |
| 300 Hz | 8000 | **32767** | 8350 |
| 1500 Hz | 1000 | **32767** | 1031 |
| 1500 Hz | 8000 | **32767** | 8244 |
| 5400 Hz | 8000 | **32767** | 6942 |
| 8000 Hz | 8000 | 11557 | 5385 |

**The Chamberlin is pinned at the clip.** 32767 for an input of 1000 and
32767 for an input of 8000, at every frequency it can still reach. At Q 64
its states run some sixty times the input and stmlib's `CLIP()` catches
them on every sample, so the bank is not a filter with a little saturation
in it -- it is a **hard-clipped resonator**, and its output level carries
no information about its input level at all. That is what the shape sounds
like.

So the question was never "what gain relates the two bandpass taps". The
Chamberlin's gain is not a number here; it is the rail.

**So the fix was rate, not topology — and VOWEL_FOF is now SOLVED.**
`dsp/mi/patches/0003-fof-oversample.patch` runs the bank at 2fs, which
doubles the clamp's ceiling past every formant in the tables:

| `vowel_fof`, MIDI 45 | bass | soprano |
| --- | --- | --- |
| before | 12/12, 1.1 dB | 10/12, **19.6 dB** |
| after | 12/12, **0.8 dB** | 12/12, **1.2 dB** |

and the shape also MATCHES at the default mid TIMBRE/COLOR, where it had
been failing since the port.

**No new table was needed**, which is what made it cheap. The table holds
`2·sin(π·fc/fs)` and 2fs wants `2·sin(π·fc/2fs)` — the same table read
**one octave lower**. An exact identity, not an approximation, so the
generator is untouched and so is every other shape's view of it.

Proven in isolation before it was applied, which is the lesson of the two
failed TPT attempts: at 1x the Chamberlin's output falls away above
5.5 kHz (11557 at 8 kHz, 5292 at 12.4); at 2x it is still fully resonant
at 12.4 kHz, upstream's own ceiling.

Zero-order hold on the input, and the output taken from the SECOND pass
rather than an average — averaging is a one-zero lowpass at the 2x rate in
front of the clipper, and would take the edge off exactly the saturation
the approach exists to preserve.

**Cost: 30,777 → 52,193 cycles a block**, 2.2% → 3.7% of the emulator's
budget and about 7.4% of the device's. It is now the dearest shape, above
TRIPLE_SAW's 35,341, and it is paid only when the shape is loaded.

**The other SVF shapes may well answer differently.** `FILTERED_NOISE`,
`TWIN_PEAKS` and the four `DIGITAL_FILTER_*` shapes go through
`braids/svf.h`, which takes its damping from `lut_svf_damp` rather than a
hardcoded `>> 6`. They are not necessarily saturated, and a TPT conversion
may be straightforward for them. Measure each one before assuming either
way -- this shape's answer was a surprise and cost three attempts.

**For those, the fix may still be a TPT filter, and this project has
already made that move once.** Our own engine is entirely Simper TPT with no Chamberlin left in it
(`dsp/engine/fm1_tpt.h`), for exactly this reason: a TPT state-variable
filter is unconditionally stable and accurate to Nyquist, so it needs no
clamp at all. Braids' vendored `svf.h` and `RenderVowelFof`'s inline bank
are the last Chamberlin filters in the tree. Converting them is a third
vendored patch and changes the sound of those shapes — toward upstream, which
is the point — at some CPU cost, since a TPT step is a few more multiplies
than a Chamberlin one.

**Not every remaining shape is this.** The physical models (bowed, blown,
fluted, plucked) show envelope deltas of 1.0-1.6 dB mean, which is a timing
difference rather than a filter one, and `plucked` picks its oversampling
`shift` from the absolute phase increment — a quantity that is 2.177x larger
at 44.1 kHz for the same note. And treat the noise shapes' reported "pitch
errors" with suspicion: `FILTERED_NOISE`, `TWIN_PEAKS` and `GRANULAR` have
no stable partials, so the comparator is being asked a question it cannot
answer. That is recurring bug family 8 waiting to happen — check the harness
before believing the failure.

> **The harness that settles these had not built since 2026-10-23.**
> `render_braids`, `bench_braids` and `compare-braids-ref.sh` link the
> vendored tree without the engine, and `ee3ff32` put `fm1_host_core_id`
> (which they need) in `fm1_drone.cc`. `dsp/host/core_id_host.c` carries it
> now. Worse, `make` reported the stale binary "up to date" for the whole
> month, so `check-all.sh`'s `render_braids builds` check passed every run
> without compiling anything — `MI_HDR` did not list `dsp/shared/`, where
> both vendored patches reach. It does now.
>
> And note what the harness still does **not** do: it never passes
> `--strike`, so the consonant and excitation paths go uncompared. The vowel
> onset above was measured by hand.

## Cost on the real CPU, measured in the emulator

`scripts/measure-braids-cycles.sh` builds `dsp/target/probe_braids.cc` as a
flat pi32v2 image, runs it in fm1-emu, and subtracts a zero-block build from a
64-block build so setup, `Init()`, the `.data` copy and the harness all cancel.

The emulator counts one instruction per cycle -- the device averages ~2.9 at
its real 360 MHz -- so
retired instructions are the cycle estimate. **One block is 256 frames at
44.1 kHz = 5.805 ms = 1,393,152 cycles.**

> **This is optimistic.** One instruction per cycle ignores XIP flash stalls —
> and every Braids lookup table lives in flash — plus RAM contention with core
> 1 and interrupt overhead. Treat it as a lower bound on time and therefore an
> upper bound on voice count. Halve it again for RULES.md's "stay under half
> the budget" advice.

### Getting the probe to run at all

Three things the upstream probe harness does not cover, all worth knowing
before writing another probe:

1. **`main` is mangled.** This clang emits `_Z4mainv` in C++ mode while
   `crt0.S` calls `main`. Declare it `extern "C"`.
2. **`.data` is never copied.** Upstream's probes are plain C with no
   initialised globals. Braids' three `fn_table_` dispatch arrays *are*
   initialised data, so without a copy they read as zeros and `Render()` jumps
   to `0x00000000`. `dsp/target/probe.ld` adds `_data_start/_end/_load` and the
   probe copies them. (A real firmware's crt0 does this.)
3. **The image needs `.data` too.** `objcopy -O binary -j .text` drops it, and
   this LLVM objcopy accepts exactly one `-j`, so the two sections are
   extracted separately and concatenated — `.data`'s load address follows
   `.text` directly.

Also: `--break-pc` *reports* without halting, and crt0 ends in `goto .`, so the
breakpoint re-fires forever. The first break line carries the count; a second
bounded run with `--steps n+8 --dump` reads the results block back to confirm
the probe actually completed.

### Results

Measured on the emulated pi32v2, one voice, per 256-frame block:

| Shape | cycles/block | µs/block | % of budget | voices at 100% |
| --- | --- | --- | --- | --- |
| FILTERED_NOISE | 15,129 | 63.0 | 1.1% | 92 |
| BOWED | 19,190 | 80.0 | 1.4% | 72 |
| SAW_COMB | 19,788 | 82.4 | 1.4% | 70 |
| WAVETABLES | 20,348 | 84.8 | 1.5% | 68 |
| TRIPLE_SINE | 23,553 | 98.1 | 1.7% | 59 |
| PLUCKED | 25,211 | 105.0 | 1.8% | 55 |
| SAW_SWARM | 29,313 | 122.1 | 2.1% | 47 |
| FLUTED | 29,702 | 123.8 | 2.1% | 46 |
| GRANULAR_CLOUD | 29,927 | 124.7 | 2.1% | 46 |
| VOWEL_FOF | 30,777 | 128.2 | 2.2% | 45 |
| TRIPLE_SAW | 35,341 | 147.3 | 2.5% | 39 |
| HARMONICS | 45,139 | 188.1 | 3.2% | 30 |

**Four voices of the most expensive shape is 12.9% of the budget.** Even
assuming the 1 insn/cycle model is 3x optimistic FOR THE OSCILLATOR -- which
is the only part reading flash, and a worst case even for it -- four
HARMONICS voices land
near 39% — still inside RULES.md's "stay under half" advice.

The spread is only 3× across the whole catalogue, so shape choice is a sound
decision, not a CPU one. The physical models are *cheaper* than the analog
triples, which is counter-intuitive until you notice `TRIPLE_*` runs three
oscillators per voice while BOWED runs one.

**Conclusion: CPU is not a constraint at four voices.** Neither is memory. The
instrument is bounded by design and taste.

### Memory, for completeness

| Object | Size |
| --- | --- |
| `braids::AnalogOscillator` | **36 B** |
| `braids::DigitalOscillator` | **16,856 B** |
| `braids::MacroOscillator` | 17,064 B — 99% of it is DigitalOscillator |
| `fm1::BraidsVoice` | 17,152 B |

### The device has 512 KiB of RAM, not 96

It is easy to read the build summary — `RAM .data+.bss 12368 B of 98304` — as
the whole budget. It is not. The FM-1 has **512 KiB** of data RAM at
`0x01C00000` (`fm1-soc/src/lib.rs`), carved up by
`references/dinghy/firmware/app.ld`:

| Region | Base | Size | Dinghy uses | Free |
| --- | --- | --- | --- | --- |
| RAMTEXT | `0x01C00000` | 24 KiB | flash driver | — |
| *(debug gap)* | `0x01C06000` | 8 KiB | — | — |
| **RAM** `.data/.bss` | `0x01C08000` | 96 KiB | 12,368 B | **~84 KiB** |
| **POOL** `.pool` | `0x01C20000` | 336 KiB | 30,720 B (canvas) | **~306 KiB** |
| user stack | `0x01C74100` | ~24 KiB | — | — |
| supervisor stack | `0x01C7A100` | ~8 KiB | — | — |
| NOINIT | `0x01C7C000` | 15 KiB | survives reset | — |
| reserved | `0x01C7FD50` | 688 B | boot_info, vectors | — |
| | | **512 KiB** | **~42 KiB** | **~390 KiB** |

Dinghy occupies about **42 KiB of 512**, leaving roughly **390 KiB** for us
across the two regions we can use.

| Voices | Full MacroOscillator | in `.bss` | in `.pool` |
| --- | --- | --- | --- |
| 4 | 68,608 B | tight | ok |
| 6 | 102,912 B | over | ok |
| 12 | 205,824 B | over | ok |
| 16 | 274,432 B | over | tight |

So one `MacroOscillator` per voice caps at five voices *only if the array is
left in `.bss`*. Put it in `.pool` —

```c
static fm1::BraidsVoice voices[N] __attribute__((section(".pool")));
```

— and sixteen fit. The pool is zero-initialised at boot and `Init()` runs
anyway, so nothing is lost by doing so.

### Why that cap does not matter

It is tempting to read "five voices" as a limit to engineer around, by building
voices on `AnalogOscillator` (36 B) instead and getting hundreds. That would be
optimising the wrong thing.

Four oscillators is already a lot for a drone instrument. A tanpura has four
strings; a shruti box a handful of reeds; a Subharmonicon makes six tones
total. Drone richness comes from beating between a few detuned sources, slow
spectral movement and resonance — not from voice count.

And the count is already higher than it looks: the `TRIPLE_*` shapes are
**three detuned oscillators each**, so four voices is twelve oscillators, and
`SAW_SWARM` is a supersaw on top of that.

Trading `MacroOscillator` for `AnalogOscillator` would buy voices nobody needs
at the cost of every interesting drone timbre — BOWED, FLUTED, VOWEL_FOF,
GRANULAR_CLOUD all live in `DigitalOscillator`, which is the 16.8 KB.

**Design consequence: keep the full `MacroOscillator` per voice, and use four.**
Every voice can then be any of the 48 shapes.

### Budgeting voices against effects

The pool is declared for exactly this kind of buffer:

```c
static int16_t delay[65536] __attribute__((section(".pool")));
```

A drone box wants a long reverb, and that is the real competitor for pool
space. At 44.1 kHz, 16-bit mono, 306 KiB is about **3.5 seconds** of delay
line — generous. A reasonable split for four voices:

| | |
| --- | --- |
| 4 voices in `.bss` | 68.6 KiB of 84 KiB — leaves ~15 KiB for UI and modulation |
| reverb + delay in `.pool` | up to ~306 KiB |

or, if the modulation and UI state grows, move the voices into `.pool` too and
split it ~69 KiB voices / ~237 KiB effects, freeing the whole 84 KiB `.bss`.

Either way the binding constraint is **CPU and taste, not bytes**.

## Try it

```sh
wsl -d archlinux
cd /mnt/c/temp/GitHub/fm1-laboratory/dsp

make braids             # one drone note -> build/braids-triple_saw-36.wav
make braids-all         # every candidate drone shape
make braids-bench       # cost per voice
make braids-ram         # footprint and polyphony limits
make target             # prove it all still builds for pi32v2
./build/render_braids --list
./build/render_braids --shape saw_swarm --note 29 --timbre 24000 --sec 8 --out drone.wav
```

18 auditioned shapes are in `artifacts/dsp/braids/`.

## Triggering

14 of `DigitalOscillator`'s 34 render paths consume a `strike_` flag and are
silent or static without one:

`Plucked` · `StruckBell` · `StruckDrum` · `Kick` · `Snare` · `Bowed` ·
`Blown` · `Fluted` · `Vowel` · `SawSwarm` · `ClockedNoise` ·
`DigitalModulation` · `WaveParaphonic` · `QuestionMark`

`Strike()` just sets the flag; the next `Render` consumes it. `BraidsVoice`
exposes it, so MIDI note-on maps straight onto it. The host renderer has
`--strike MS` to re-trigger on a block boundary, which is how the firmware will
do it (note-on handled in the main loop, flag seen by the ISR on its next
block).

```sh
./build/render_braids --shape plucked --note 40 --sec 4 --strike 700
```

## Next

1. Get a cycle count from `fm1-emu` (`--trace`, `--break-pc`) for a real
   per-voice budget instead of host-relative numbers.
2. Design the MIDI CC map, modelled on obervave's `pdef_t` table
   (`docs/PLATFORM_SURVEY.md`) — voice-per-channel, note-on → `Strike()`.
3. Build the drone voice: four `MacroOscillator`s with slow detune, drift and
   spectral evolution, plus the tuned comb/resonator section.
