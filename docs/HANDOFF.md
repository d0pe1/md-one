# MD-One — session handoff

Paste this into a fresh session to continue. It is written to be read once,
top to bottom, before touching anything.

---

## What this is

**MD-One**: a THREE-voice drone synthesiser firmware for the **M-VAVE FM-1**
(JieLi AC791N, `pi32v2` ISA, **no FPU**, no 64-bit divide), built on Mutable
Instruments Braids oscillators and delivering audio into a DAW over USB.

- Repo: `C:\temp\GitHub\fm1-laboratory` — public at `github.com/d0pe1/md-one`
- WSL distro `archlinux` does all building. Windows side runs git and the flasher.

## Hard constraints — do not violate

1. **Never expose device identifiers, chip keys, or calibration data** in logs or
   commits. `artifacts/` is gitignored for this reason.
2. **Do not redistribute** the JieLi `pi32v2` toolchain or stock M-VAVE firmware.
3. **`dsp/` is MIT and must stay GPL-free.** `references/` contains GPL-3.0
   firmwares (JIANT, hortator, Felucca, lunar-modulator) — **read them for ideas,
   never copy code into `dsp/`.** `firmware/` is GPL-3.0 and may borrow there, but
   hasn't needed to.
4. **Never claim a command succeeded unless it was run and its output seen.**
5. Integer only in `dsp/`: no float, no 64-bit *division* (64-bit multiply is
   fine). `scripts/check-all.sh` enforces this by banning `__udivdi3` et al.

Flashing is routine and authorised.

## The loop

```bash
wsl -d archlinux -- bash scripts/check-all.sh          # 12 checks; must be green
python references\dinghy\tools\fm1_install.py firmware\build\dinghy.fwsc --yes
```

**The flasher needs exclusive access to the MIDI port.** If it reports
`disconnected after 0 requests; nothing was written`, Ableton (or anything
holding `Felucca`) is the cause — nothing was written, the device is safe, close
the DAW and retry. This cost several cycles; check it first.

Useful measurement targets:

| command | what it answers |
|---|---|
| `make -C dsp gain` | where output level goes, per gain stage |
| `make -C dsp fresp` | filter: real −3 dB corner vs what the knob claims |
| `make -C dsp envshape` | envelope curves, time at each tenth |
| `make -C dsp verb` | reverb: echo DENSITY, decay envelope, wet level |
| ASan build of `test_mix` | catches uninitialised/out-of-bounds (found two real bugs) |

Cycle measurement on real `pi32v2` goes through the emulator harness —
`scripts/measure-drone-cycles.sh`, and ad-hoc ladder scripts in the session
scratchpad. **The emulator is ~1.92× optimistic**; a device/emulator ratio of
**1.90-1.96×** has been confirmed four times, and it is simply CYCLES PER
INSTRUCTION. The BENCH page measures 199 MIPS on a register-only loop (core
~240 MHz) and 94 on one with a memory round trip and a taken branch. Real
DSP code averages about two cycles an instruction; the emulator counts one.
Not fetch stalls, not a slow clock.

## Current state

Everything below is on the device and green (`12 passed, nothing failed`).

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

- Sources: `---`, LFO1-4, DRIFT, VCA, EN1-4 (`MD_SRC_*`).
- Targets: a flat byte, **59 of them**, grouped so SHIFT + the target knob
  jumps a category — 3 voices × 9 destinations, an **ALL VOICES** run of 9,
  4 FX channels × (P1, P2, MIX), 4 mix buses × (LEVEL, PAN), MASTER and
  SPREAD. `fm1_modtgt_decode()` owns the layout; nothing else may.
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
renumbered 18 per-voice parameters — `PATCH_MAGIC` is `0xDD`.

**Effects** — `FX_NTYPES` is `NONE, CHORUS, FOLD, WIDTH, LP, HP, CRUSH,
DELAY, VERB, PLATE, SHIMR` — the last three are one reverb in three rooms,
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
9,574-sample loop against the hall's 15,460, so it recirculates 4.6 times a
second instead of 2.9 and the echoes merge sooner. SHIMMER is the plate
plus an octave-up pitch shifter CROSSFADED INTO one loop tap, which is what
keeps the loop gain at `krt²` whatever the knob says; summing it in instead
put the total at 1.34 and it climbed to the rail in six seconds.

**CPU**, measured one voice / triple saw / same build, as the cost of
switching one rack channel on:

| rack | cycles/block | % budget (emu) | ≈ device |
|---|---|---|---|
| `FX_NONE` | 117,082 | — | — |
| `FX_WIDTH` | 131,854 | 1.06% | 2.1% |
| `FX_CRUSH` | 132,009 | 1.07% | 2.1% |
| `FX_DELAY` | 154,703 | 2.70% | 5.3% |
| the three reverbs, at half rate | ~51,100 | ~3.7% | **~7.3%** |

The reverbs were 22–25% of the device before the network went to half rate.
They are priced from the four-parallel table below rather than one at a
time, because one at a time is not what anybody patches.

About 13,200 of every row is channel plumbing each effect pays regardless.

**MEASURED ON THE DEVICE**, which is the only authority — GLO → BENCH
applies fixed configurations to the running engine and reads `fm1_ticks()`,
so these include everything that preempts the audio ISR:

| BENCH, three voices | device peak |
|---|---|
| `3V +CHAIN` (both filters @24 dB, both slots, 3 EQ, drive) | **75%** |
| `3V +4FX` (the above + reverb, delay, chorus, lowpass) | **96%** |

So the worst case anyone can build fits, with four points to spare, and the
four effect channels cost 21 of it. Nothing played by accident is that
heavy on every axis at once.

**The matrix costs about 0.7 of a point on top of that**, measured rather
than assumed — `probe_drone.cc` takes `-DMOD_SLOTS_ON=n` and the heavy
config above was run at 0 and at 32:

| 3 voices, heavy config | emu cycles/block |
|---|---|
| matrix empty (a new patch) | 756,817 |
| all 32 slots routed, mixed targets and curves | 761,677 |

4,860 cycles, 0.35% of the emulator's budget and ~0.7% of the device's. An
EMPTY matrix is 2,368 cycles **cheaper** than the per-voice block it
replaced: that one called `ModOf` twice at several sites to decide whether
it wanted the answer, and each call was a table lookup.

So the real ceiling is about **96.7%** and the margin is three points, not
four.

Device against emulator here is 75 / 39.5 = **1.90×**, which is the
cycles-per-instruction story and not a mystery — see the clock section
below.

**The table below prices ONE channel at a time**, which is not what anybody
patches; `probe_drone.cc` takes `-DFX_PARALLEL=1` with `RACK1..RACK4` for
the realistic shape:

| four voices, plus… | cycles/block | emu | ≈ device |
|---|---|---|---|
| nothing | 347,188 | 24.9% | **49.8%** |
| 4 × WIDTH | 400,057 | 28.7% | 57.4% |
| HALL + DELAY + CHORUS + LP | 558,498 | 40.1% | **80.2%** |
| 4 × HALL | 551,618 | 39.6% | **79.2%** |

The last two were 88.7% and 139.7% at full rate — four reverbs were
impossible and now fit. A reverb channel is about **51,100 cycles, 7.3% of
the device**, down from 22%.

That is on the probe's MINIMAL voice chain (F2 off, EQ off, one slot).
With F1 and the comb slot on, four voices are 412,202 rather than 347,188,
so a realistic patch reads about 17 points higher: two reverbs ≈ 74%,
three ≈ 81%, four ≈ 88%. `FM1_RV_MAX` is 2 on that basis; 3 would be
defensible.

Three things follow, and they are the whole brief:

1. **The voices alone are most of the device.** Three with the full chain
   are 75% before one effect is switched on. Braids is only about a
   quarter of a voice; the rest is our filters, slots, EQ, drive, drift,
   envelope, pan and mix. A 6-op FM voice is ~60 instructions a sample
   against our ~665, which is why other firmwares fit more: FM makes
   timbre from arithmetic, subtractive makes it from filters.
2. **The reverb is the only discretionary item big enough to matter.** Four
   of them is 40% OVER budget. Everything else on the rack is rounding
   error beside it.
3. **A channel costs ~13,200 cycles before its effect runs** — the `fxin_`
   clear, the dry/wet blend, the deposit pass.

The third row is the owner's own 92% patch, and the harness reproduces it
to within 3%, so this model can be trusted to choose between fixes.

**What is NOT worth doing:** reducing `FM1_NODE_OUTS` from 4 to 2. The
cable loop runs once per BLOCK per node and an unplugged cable hits
`continue` on the first compare, so the change would save about eight
compares a block. The cost is per cable actually PLUGGED (a 512-sample
multiply-add-clamp pass), and that is already pay-for-what-you-use.

**Done: the reverb runs at half rate**, and the rack now refuses to load
more reverbs than it can run (`FM1_RV_MAX` in `fm1_rack.h`, enforced by
`fx_rack_set_type`, which is the only way a type should be set). The three
reverb types are the last entries in the list, so a channel that cannot
have one simply stops at DELAY on ALGORITHM — no hole in the middle to
navigate.

It saves CPU and only CPU. It does **not** free pool: the channel line is
shared with the delay, which needs all 16,384 samples for its 371 ms at
full rate, so the reverb leaves the top half unused.

### THE BIG ONE, NOT YET TRIED: the SECOND CORE

**The AC7911B8 is dual-core and we use one of them.** The stock firmware
renders its synth on cpu1. So do X0X, Melodee and ChoralRoot. MD-One is
the outlier. SLOOP's own release notes put the gain at *"about twice the
room for voices and INSERT effects without crackling"*.

The handshake is two writes, from `references/fm1-emu/docs/stock-firmware.md`:

> cpu1 starts when cpu0 sets `0x10008` bit 3 (latched at the write: X0X and
> Melodee hold the bit only briefly), at the word in `0x01C7FFF8`.

So: put cpu1's entry address in `0x01C7FFF8`, pulse bit 3 of `0x10008`.
cpu1 begins in **supervisor mode** and sets its own stack (the stock stub
does `usp = ..; sp = ..; reti = ..; rti`).

Why this is tractable rather than reckless:

- **The emulator models both cores** and interleaves them instruction by
  instruction, with `FM1_DUAL_TRACE` for diffing. This can be developed
  and verified without touching the device — which is exactly the lesson
  the PC-guard brick taught, since `check-all` passed on that too.
- **The audio path is already block-structured.** `fm1_drone_render_add`
  renders a block; the FX rack is already a separate block-rate stage.
  Splitting is a fan-out and a join, not a redesign.
- **The failure mode is survivable**: hang → watchdog → bootguard →
  recovery, now exercised for real.

Known traps before starting:

- `0x01C7FFF8` is inside the region `fm1_guard_lock_top()` write-protects.
  Write the entry word before that call, or unlock around it.
- The write limits are **per-CPU** — `fm1_sys.h:122` says "CPU0 write
  limits". Check what cpu1 inherits before giving it buffers to write.
- Our `.fast_text` lives in RAMTEXT; whatever cpu1 executes must be
  reachable and inside its own PC guard, if it has one.

A plausible split: cpu0 keeps the voices, UI and MIDI; cpu1 takes the FX
rack, which already consumes and produces whole blocks through `fxin_`.

### Done, and worth less than it sounded: run the audio path from RAM

**The vendor's engine does, and ours does not.** From their own SDK,
`references/mvave-sdk/x/app/synth/engine.h`:

```c
#define FM1_DSP_CODE __attribute__((section(".volatile_ram_code")))
```

Every hot function in the stock synth carries it. Ours executes from XIP
flash — instructions fetched over SPI, stalling on every miss. **That is
almost certainly what the 1.96× device/emulator ratio IS.** The emulator
counts instructions; the device pays instructions × cycles-per-instruction,
and ~2 CPI is what XIP execution looks like.

Corroborating: the stock engine is **soft float** (`dsp_sin`, `dsp_exp2`,
`float` throughout, linking `__addsf3`/`__mulsf3` from the SDK's
`libcompiler_rt.a`). There is no FPU — that premise was right — so they are
doing twelve voices of six-operator FM *plus* reverb *plus* delay in
software floating point, which is far dearer per operation than our integer
code. That only adds up if their instructions are much cheaper than ours.

The mechanism already exists here, unused. `firmware/firmware/app.ld`:

```
RAMTEXT (rwx): ORIGIN = 0x01C00000, LENGTH = 0x6000     /* 24 KiB */
.ram_text : { KEEP(*(.ram_text*)) } > RAMTEXT AT > XIP
```

We put **901 instructions** in it — the flash driver, and nothing else.
Measured `.text` per object in `firmware/build/`:

| object | bytes |
|---|---|
| `fm1_drone.o` (engine + FX rack) | 23,420 |
| `analog_oscillator.o` (triple saw) | 3,048 |
| `macro_oscillator.o` | 1,746 |
| `fm1_braids.o` | 402 |
| **hot path** | **~28.6 KB** |
| `digital_oscillator.o` (exotic shapes, cold) | 16,596 |

RAMTEXT has ~20 KiB free already, there is an 8 KiB "RAM-run debug" gap
beside it, and the 96 KiB RAM region uses only 16 KiB. **It fits.**

If the hypothesis holds this roughly HALVES every device figure in this
document and makes the reverb cap unnecessary. It is a hypothesis: the
vendor's intent is proven, the sizes are measured, the mechanism exists,
but nobody has moved code and re-measured. The experiment is cheap — move
the hot path, flash, have the owner re-read the same patch.

**RAM is not the obstacle — there is about 157 KiB free:**

| region | size | used | free |
|---|---|---|---|
| RAMTEXT `0x01C00000` | 24 KiB | 3.6 KiB (the flash driver) | 21 KiB |
| unassigned gap `0x01C06000` | 8 KiB | — | 8 KiB |
| RAM `0x01C08000` | 96 KiB | 16.2 KiB | 82 KiB |
| POOL `0x01C20000` | 336 KiB | 288 KiB | 48 KiB |

**It is NOT an overlay, and that distinction is the whole safety of it.**
Paging code in and out at run time means a flash read on every swap and can
easily cost more than it saves — a worry raised early in this project and a
correct one. `.ram_text` is not that: `firmware/src/platform.c:334` copies
it from its flash load address once at boot and never touches flash again.

**But moving CODE only fixes instruction fetches.** Data stays in XIP:

| | rodata in flash |
|---|---|
| `resources.o` — Braids wavetables | 55,444 B |
| `fm1_drone.o` — our tables (tan, sine, LFO, env, crush, pan) | 7,940 B |
| `app.o` — fonts and UI | 45,567 B (cold) |

Our 7,940 B is read every sample — the TPT tan table on each retune, the
sine table twice per reverb sample. Move the code and leave those behind
and you capture perhaps half the win. One piece of luck:
**`analog_oscillator.o` has zero rodata**, so TRIPLE_SAW computes rather
than looks up and Braids' 55 KB only matters for the digital shapes. For a
triple-saw patch the hot set is ~28.6 KB of code plus ~8 KB of tables.

Cost: `firmware/tools/build.py`'s brick check asserts `.ram_text` contains
no calls. That constraint exists for the FLASH DRIVER, which must not call
into flash while flash is busy; DSP code calling within RAM is fine, but
the check needs scoping to the driver rather than the whole section.

**And the honest caveat: nobody has shown the 2× IS XIP stall.** If the
part has an instruction cache, a tight 256-sample loop would mostly hit it
and this buys much less. No authoritative statement was found either way.
Which is the argument for doing the experiment rather than more analysis.

### Then, smaller

The ~13,200 cycles a channel pays before its effect runs (the `fxin_` clear
could fold into the first write; the dry/wet branch could come out of the
sample loop — maybe 2-3% across four channels), and the voice chain: four
voices with NO slot and NO filter still measure 292,863 cycles, so about
38,000 a voice is drift, envelope, pan, mix, matrix and cable distribution
— more than the 35,341 Braids itself costs.

`.pool` is 336 KiB, **294,644 B used, ~48 KiB free** — the FX lines took
128 KiB of it. `FM1_FX_LINE` in `fm1_route.h` is the single number to change
if that trade ever needs revisiting; the arithmetic is written out there.

Measurement harness: `scripts/measure-drone-cycles.sh [SHAPE] [FX]` takes an
effect name now, and `dsp/target/probe.ld`'s RAM region was raised to the
stack guard so the probe can hold what the firmware holds.

## Outstanding work, in the order I'd take it

### 1. The second core (see above) -- or accept the envelope

See the cost table above. Four FX channels plus four voices is already at
the edge, and that was WITHOUT every voice slot filled. Worth attacking in
this order: the per-channel plumbing (~13,200 cycles each, paid whatever
the effect is), then the reverb, then the per-voice cost.

### 2. The global parameter table is FULL

`NGPARAM` is **255**, and a global parameter index is a `uint8_t` — in
`fm1_drone_c.h`'s two prototypes, the CC map's `i + 1`, and the patch loops
in `drone.c`. The matrix took the last of the slack.

`fm1_global_index_fits_a_byte` in `fm1_params.h` is a negative-array-size
guard that turns the next addition into a compile error instead of a
silent wrap to `G_MASTER`. When it fires, **widen the index to `uint16_t`**
— do not shrink the matrix to make room. The three places are named in the
comment above the guard.

Already fixed on the way in: `fm1_ccmap_build`'s `next` counter was a
`uint8_t`, so with this many globals it ran past 255, wrapped, and began
assigning CC 0 upward to matrix slots. Bank Select would have edited a
modulation source. It is an `int` now.

### 3. Smaller, known

- **FM and MOD are hardwired matrix rows.** They are drift→pitch and
  drift→timbre attenuverters inherited from Braids' CV panel. Now that the
  matrix exists they are duplicates that silently sum with equivalent rows.
  Agreed to fold them in and give BRAIDS two knobs back — **not yet done.**
  They are deliberately untouched by the matrix work: folding them in is a
  second patch-format break and was not part of what was asked for.
- **The ADSR body draws straight segments**, so it shows timing but not the
  A/R curvature.
- **LFO sync** would mean syncing to incoming USB MIDI clock (bytes reach
  `usb.c:746`); there is no internal tempo.
- `fm1_svf.h` / `fm1_svf_table.h` are now referenced only by comments. Dead, left
  in place deliberately — deleting is the owner's call.
- The banded painter (vendor's 16-row dirty-band scheme in
  `references/mvave-sdk/x/app/screen.c`) was never built; the signature-based
  clear made it unnecessary for now.

## How this user works — read this

- Terse, fast, high trust, **zero patience for work that doesn't match the spec
  given**. Several rounds were lost to building adjacent-but-different things.
  When the ask is ambiguous, say the reading back in one line before building.
- "go" means build it. They will interrupt mid-turn with corrections — honour
  those immediately over the current plan.
- They want **engineering judgement, not compliance**. When their design has a
  flaw, say so with the reason and a recommendation, then build what they decide.
  They have accepted every well-argued pushback and rejected hand-waving.
- **Own mistakes plainly, once, and move on.** No grovelling, no re-litigating.

## Recurring bug families in this codebase

These have each bitten **more than once**. Check for them by reflex.

1. **`>>` on a negative value floors, it does not divide.** Six instances so far:
   detune, comb tuning, resonator tuning, envelope decay, the fine-detune Q8
   rewrite, slot tuning. Round symmetrically about zero for anything bipolar.
2. **A control with high internal resolution whose consumer reads the byte.**
   Fine editing only exists where the engine reads the **Q8 accumulator**
   (`acc[]` / `gacc_[]`). Adding a name to `HasFine` without doing that work
   ships a gesture with no effect. **Test the effect, never the list.**
3. **A knob whose travel collapses to a few values.** `span = 2048 >> (rate >> 4)`
   gave DRIFT eight speeds across 128 positions; GLIDE had the same fault
   earlier. Suspect every shift-based mapping.
4. **A parameter mirrored as a literal in `fm1_drone_c.h`.** Inserting mid-enum
   renumbers everything after. The `static_assert` block catches it — let it.
   Append at the end when unsure.
5. **C++ designated initialisers must follow declaration order.** Moving an enum
   entry without moving its `FM1_PDEF` row fails with an unhelpful message.
6. **A field added to `Drone` without initialising it in `Init()`.** `.pool` is
   zeroed at boot so the device hides it; only a host test with a *local* `Drone`
   finds it. ASan caught `scope_w_` this way.
7. **Ids collide between the voice and global tables.** `G_EN(0,G_EN_REL)` is 71
   and so is `P_SL(0,P_SL_P2)`. Any lookup keyed on a parameter id **must check
   scope first** — this shipped a modulation envelope's RELEASE knob labelled
   `FEEDBK`.
8. **The test can be wrong instead of the engine.** Two cables measured 1.79×
   (the limiter, working); the LFO sine measured 2.5% error (the test sampling a
   block early). Check the harness before believing a failure. The delay's
   headroom case was the same: it asserted a figure I had never computed,
   and the engine was doing exactly what the design said.
9. **A full suite of passing tests can miss the only property that
   matters.** The first reverb made a tail, honoured DECAY and DAMP,
   decorrelated its sides, stayed bounded and agreed across both code
   paths — seven assertions, all green — and sounded like "a broken chirpy
   resonator mess". Nothing measured ECHO DENSITY. When an effect is
   reported as sounding wrong while the tests are green, the tests are
   measuring the wrong axis; find the axis before touching the code.
   `make -C dsp verb` and the crest-factor case in `test_verb` are that
   axis for the reverb. **Before writing a DSP block, go and read how the
   references do it** — `references/eurorack/` is MIT and is the same
   source Braids comes from.
10. **Anything inside a feedback loop pays its rounding error once per pass.**
   Outside a loop a half-LSB is a half-LSB. Inside one it is multiplied by
   `1/(1-g)`, and every choice is wrong in a different direction: a floor is
   DC, round-to-nearest **amplifies** sub-LSB values into a limit cycle
   (measured: a reverb impulse that got *louder*), and truncation toward zero
   is an energy sink that eats the tail. The reverb went through all three
   before the answer turned out to be "stop quantising" — read the `32de9aa`
   commit before re-deriving it.
11. **A filter inside a feedback loop is not a tone control.** The player
    hears its per-pass attenuation, not its corner. The reverb's damper at a
    12.5 kHz corner — the top of the instrument's tuning table, which should
    sound like nothing at all — removed 4.2 dB of broadband energy *per
    pass*, 24 times a second, and turned a 20-second tail into a 4-second
    one. Its "off" position has to be a literal coefficient of 1.0.
12. **A `max` or a bound written as a literal beside a growing name table.**
    The per-voice matrix declared `max 5` for its SOURCE while
    `MD_SRC_COUNT` was 11, so VCA and all four modulation envelopes were
    implemented, named, documented as sources — and unselectable on every
    page, for as long as they existed. The same literal 5 was in `ui_fmt`,
    so even a slot set over MIDI displayed as `---`. Three copies, none
    wrong when written. **Nobody ever looks at a maximum**, so bound it by
    the count (`MD_SRC_COUNT - 1`) and assert it: `test_matrix` in
    `test_pages.c` is what that looks like.
13. **A counter that runs off the end of its type instead of its array.**
    `fm1_ccmap_build` guarded `cc < 128` on the WRITE and let its `next`
    counter keep incrementing — correct while there were 127 globals, and a
    wrap to 0 at 255. The bounds check was on the right variable in the
    wrong place. Prefer `int` for anything that counts past an array.

## Things that are true and easy to doubt

- **The LFOs are global**, shared by all voices. DRIFT is per-voice — that is the
  difference between them, and it is deliberate.
- **The VCA envelope must stay per-voice and per-sample.** The four modulation
  envelopes run per-sample but feed block-rate modulation, so their effective
  resolution is 5.8 ms. A half-millisecond click is the VCA's job.
- **The patch is not written on a timer.** A flash erase is ~50 ms with
  interrupts off and a drone never goes quiet, so the old idle autosave was a
  guaranteed dropout. It now writes on SHIFT+SAVE or when every voice is muted,
  and the header shows `*` while unsaved.
- **`PATCH_MAGIC` is `0xDB`** and was bumped three times in one session. Bump it
  whenever a stored byte changes meaning.
