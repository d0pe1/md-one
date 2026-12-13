# MD-One — session handoff

Paste this into a fresh session to continue. It is written to be read once,
top to bottom, before touching anything.

---

## What this is

**MD-One**: a THREE-voice drone synthesiser firmware for the **M-VAVE FM-1**
(JieLi AC7911B8, `pi32v2` ISA, **no reachable FPU**, no 64-bit divide), built
on Mutable Instruments Braids oscillators and delivering audio into a DAW
over USB.

**From the official JieLi AC7911B datasheet** (V1.1, 2021-09-03), which the
owner supplied:

| | |
|---|---|
| CPU | **double-core** 32-bit RISC, *"Support FPU"* — see below |
| cache | **32 KB I-cache 8-way, 24 KB D-cache 6-way** |
| clock | datasheet **DC–320 MHz**; the boot loader runs it at **360**, read not assumed |
| interrupts | 128 vectored, four priority levels |
| flash | the trailing `8` of `AC7911B8` is the part-number field for **8 Mbit = 1 MB** |

**THE FPU IS REAL, AND THIS PARAGRAPH USED TO SAY IT WAS NOT.** It read
"the toolchain cannot emit it — tested directly, not inferred. Do not relax
rule 5 on the strength of a datasheet bullet." The test was real and the
inference from it was wrong, in exactly the shape of the clock mistake
above: **a missing FPU and a switched-off FPU produce the identical link
error.** `__addsf3` undefined means "this compiler did not emit hardware
float", not "this chip has none.

The switch is one undocumented JieLi clang flag. Verified on this toolchain
2026-12-02:

```
clang -target pi32v2 -O2                        -> __addsf3 __mulsf3 __divsf3
clang -target pi32v2 -mcpu=r3 -mfprev1 -ffp-contract=off  -> no undefined symbols

fadd:  r0 = r0 + r1 (f)   rts        fdiv:  r0 = r0 / r1 (f)   rts
```

One instruction per operation, **divide included**. The datasheet bullet was
right and we talked ourselves out of it.

**AND IT IS FAST ENOUGH TO MATTER — measured on `FM-1_971`, telemetry rev 8:**

| loop (8-deep dependency chain) | MIPS | cycles/op at 360 MHz |
| --- | --- | --- |
| integer, registers only | 203.8 | **1.77** |
| **hardware float** (4 add + 4 mul) | **126.8** | **2.84** |
| integer, with a memory round trip | 94.2 | 3.82 |

A float operation costs about **1.6× an integer ALU operation**, and *less*
than an integer operation that touches memory. Not 20×, which is the number
that would have made this a curiosity.

**WHAT THAT DOES NOT SAY.** The chain measures LATENCY, not throughput —
independent operations may pipeline better. Divide is untested and is where
float should win hardest, since integer divide is brutal. Single precision
only; no doubles; no fused multiply-add (hence `-ffp-contract=off`, which is
also what keeps a host render bit-comparable with the device). Float code is
still code and still pays the ~3× XIP stall unless it lives in RAM. And
nothing has been ported: these are the properties of the silicon, not a
claim about the engine.

`firmware/tools/build.py` carries the flags now. `dsp/` stays integer-only,
but for its own reasons — portability and bit-exact host/device agreement —
and not because the chip cannot.

**The I-cache is why XIP was survivable** and why moving the audio path into
RAM bought only ~8%: instructions were not being fetched over SPI one at a
time, as the earlier guess in this document assumed. 32 KB against our
23 KB `fm1_drone.o` is most of the hot path already resident.

- Repo: `C:\temp\GitHub\fm1-laboratory` — public at `github.com/d0pe1/md-one`
- WSL distro `archlinux` does all building. Windows side runs git and the flasher.

---

## THE DEVICE HAS A USB SERIAL NOW, 2026-12-06

`FM-1_971` identifies itself to the host as
**`USB\VID_1209&PID_0001\46708C3C3333361500F1D95C`** -- 24 hex digits folded
from the SPI flash's factory unique ID, not the USB port path it used to be
(`7&20273A94&0&3`).

**Why it had to change.** Two FM-1s with the same VID:PID and no serial are
folded into one device container, and the second never gets a MIDI endpoint
however different the firmwares are -- the host deduplicates before it looks
at the product string. The old identity also moved with the cable.

The value names the **BOX, not the firmware**: it comes from the flash and
uses `felucca-bsp`'s fold byte for byte, so a unit keeps one identity across
MD-One and fm1-base. The update loader reports the same one.

Verified on the bench, before and after flashing, with both forms of
`Get-PnpDevice`. The owner's other unit (R'LYEH, `FM-1_7700`) reads
`4670973C333336100073FB5C` -- note the shared `4670…333336…5C`, which is two
Puya parts off one lot and is the evidence the `0x4B` read is genuine.

> **Windows treats this as a brand-new device.** Anything paired to the old
> instance ID needs re-selecting once, and the stale `Felucca` friendly name
> corrected itself to `MD-One FM-1` in the process.
>
> **WHAT THAT COSTS A DAW, observed 2026-12-07 and worth more than the
> sentence above gave it.** Ableton keys its MIDI preferences to the device,
> so the new identity arrived with **Track / Sync / Remote unticked** on both
> halves of the port. The instrument then does exactly what it is told and
> none of what is expected: a clip plays and nothing triggers, and the PLAY
> button's LED -- which is `st.on[ui_voice()]`, the gate of the selected
> voice (`drone.c:1412`) -- starts and stops with the transport, because the
> only note-ons still reaching the engine are the ones the transport sends.
> Three symptoms, no firmware change behind any of them: five commits
> separate the last happy build from this one and not one touches MIDI,
> voices, gates or LEDs.
>
> This is a ONE-TIME cost and it lands on **every FM-1 that installs this
> firmware**, because the serial appears where the unit had none. Re-tick the
> port in Preferences -> Link/MIDI after the first boot and it never recurs.

**Two FM-1s on one bench is now an ordinary situation, so pin the unit:**
> `fm1_install.py --expect FM-1_971` refuses any other unit *before* the
> loader starts. The plain model check cannot help -- it compares `"FM-1"`
> with `"FM-1"` and has to, because installing onto a stock `FM-1_906` is the
> normal first install. `tools/fm1_bridge.py` now defaults its port match to
> `MD-One` and refuses an ambiguous match outright.

**Not fixed, and it would bite on a newer unit:** `platform.c` and
`recovery.c` hardcode `flash_ok = (jedec == 0x856014)`. fm1-base also accepts
`0xB36014`, the UC25HQ80 on a newer FM-1. On one of those, MD-One would have
no serial *and* no settings storage at all.

## READ THIS FIRST: ground truth, 2026-12-10

| | was | **is** |
| --- | --- | --- |
| `PATCH_MAGIC` | 0xEB | **0xEC** |
| params / voice | 63 | **64** |
| globals | 324 | **328** |
| parameters | 513 | **520** |
| patch image | 709 B | **719 B** |
| telemetry rev | 8 | **9** |
| descriptor revision | 2312 | **7AD8** |

`tools/fm1_patch_eb_to_ec.py` converts and keeps the originals as `.eb`. All
four of the owner's patches are migrated and the device is flashed and
verified. **Write the migration in the same session as the bump.**

### PROGRAM CHANGE WORKS, END TO END, PROVEN ON HARDWARE

This is the headline of 2026-12-10 and the feature the 0xEC bump was for.

> **Still true, but no longer the primary path. Corrected 2026-12-13.**
> "a clip" below is wrong: Live's clip Bank/Sub-Bank/Pgm fields are not in
> the Live Object Model, so nothing but a hand can author one. A **note on
> channel 16** is how a preset change gets into a clip — note = slot,
> velocity ≥ 64 now / below at the boundary — verified in Live on
> 2026-12-13. See `CAPABILITIES.md`. Program change remains correct for a
> hardware sequencer on the DIN chain.

```
ClyphX / a sequencer   Program Change n on the MD-One FM-1 port, any channel
     |
     v
 firmware         49 PC [program, channel] -- unsolicited; the box has no
     |            library, so it reports the number and waits
     v
 plugin           slot n of the session's bank -> a file in the librarian
     |
     v
 firmware         03 LOAD_BEGIN [len_lo, len_hi, POLICY] + 7 chunks + 05 END
     |
     v
 the bar line     the patch takes effect
```

Written up properly in **`docs/BRIDGE_PROTOCOL.md`** — the protocol's only
prose record, new this session. `docs/MIDI_SPEC.md` is an unimplemented CC
proposal for a different layer and is not it.

**Three things to carry forward:**

1. **The commit policy byte's ABSENCE is not the same as 0.** No third byte on
   `LOAD_BEGIN` means the old `patch_apply`, which restores notes and gates and
   re-strikes every voice. That is right for "the user pressed Send" and wrong
   for a program change landing mid-performance. A program change therefore
   pushes `0` rather than pushing nothing, and the difference is audible.
2. **Quantised commit needs MIDI clock on that port**, or every commit lands
   immediately — correct, silent, and indistinguishable from "the feature is
   broken". Telemetry reports `xport_synced` so a host can say so out loud. In
   Live it is the **Sync** tick for the `MD-One FM-1` output port, which is not
   on by default and has been lost once already when the USB serial changed.
3. **Unsolicited frames arrive on every receive path.** `0x45 CHANGE` and
   `0x49 PC` interleave with command replies. **Both hosts in this repository
   shipped the same bug** — the plugin handled `0x49` on one of its three
   paths, so the idle poll where it spends all its time dropped every program
   change silently; `fm1_bridge.py` had the hole in `info()`, `expect_ack()`,
   `telemetry()` and `dump()`, and it only surfaced once the plugin was alive
   on the port at the same time. Both are fixed with one funnel called from
   every path that reads. **If a third host is ever written, start there.**

### A fourth thing, about measuring

**The MIDI port accepts several hosts at once.** The plugin and a
command-line tool can both hold `MD-One FM-1` open, which is how the plugin
was tested with Live running — and it means ClyphX and the plugin are not in
contention. But **a reply carries no sender and no sequence number**, so two
hosts asking the same question read each other's answers. Observed directly:
`fm1_pc_test` printing `last program 0` on a run that sent program 1.

Telemetry read while another host is on the port is **advisory**. The reliable
check is a `DUMP` before and after, compared byte for byte. That is how the
feature was proven: programs 0, 1 and 2 each rewrote 24-51 of the 719 bytes at
named controls.

### What the plugin gained

- **`BANK` tab** — 128 slots, names not bytes, fill / clear / reorder /
  save / load, the commit policy, the live slot marked, missing patches amber
  in the row. Designed in `docs/PLUGIN_DESIGN.md` §5.6.
- **A `Recall` button** — sends the selected slot down
  `handleProgramChange` itself, so the button and the pedal are one path.
  **Installed 2026-12-10 23:26 and not yet pressed by a human**; the host load
  test passes and the feature is otherwise proven, but that specific gesture
  is unverified.

### Still open from this session

- Timing was measured against **Python's clock**, not Live's. The device-side
  lags are sound either way (they are measured on the instrument against the
  pulse it last received), but the absolute placement wants a run with Live as
  the clock source.
- Whether the FX sends are **per voice** — decides whether a dub delay throw
  on one stab is a mapping job or a build.

---

## Superseded: ground truth, 2026-12-02

| | was | **is** |
| --- | --- | --- |
| `PATCH_MAGIC` | 0xEA | **0xEB** |
| params / voice | 62 | **63** (`P_STRUCT`) |
| globals | 320 | **324** (`G_MACRO1..4`) |
| parameters | 506 | **513** |
| patch image | 699 B | **709 B** |
| matrix sources | 15 | **19** |

**`tools/fm1_patch_ea_to_eb.py` converts, and this is the first bump in the
family that loses nothing at all** — both changes are pure appends, so no
existing index moves and the conversion is three copies and a magic byte.
`--selftest` walks every old byte to its new home; `--in-place DIR` keeps the
originals as `.ea`. The owner's three patches are converted and Chordster has
been loaded onto `FM-1_971` and read back with its FM depths intact
(78/46/52). **Write the migration in the same session as the bump.**

### What landed with it, flashed and verified on `FM-1_971`

- **`P_STRUCT` on SHIFT + KNOB1 of the BRAIDS page** — the Plaits string's
  third macro control, which was a compile-time 0.25 when shape 48 shipped.
  Default 32, which is 0.2520 and lands inside `String`'s dead zone, so a
  converted patch sounds exactly as it did. Proven on hardware by its cost
  signature: STRUCT 0 and 32 both take the curved-bridge branch at 23.1% of
  budget, 127 takes dispersion at 22.1%, and returning to 32 reproduces.
  (Dispersion is *cheaper* — it swaps 4-point Hermite interpolation for a
  plain read plus an all-pass.)
- **`MACRO1..4` on a new GLO ▸ MACRO page** — four globals that are also
  matrix sources. Proven end to end: the device names the source `MACRO1`
  and the target `ALL LEVEL` itself, and turning the knob moves the
  instrument between silent and sounding.

> **`ks[]` IS NOT FREE ANY MORE, and that is why the macros got a page.**
> `docs/IDEAS.md` §2a proposed putting the macros on SHIFT + KNOB1-4 across
> all twenty-three pages. That would have spent the per-page modifier
> permanently, everywhere, at once — and `P_STRUCT` wanted exactly one of
> those slots in the same session. A global claim on a per-page field is
> free until the first time it is not.

> **FM and MOD were NOT folded into the matrix**, though the outstanding-work
> list below still proposes it. All three of the owner's patches use FM, at a
> **different depth per voice**, so the migration would have had to
> synthesise two or three matrix rows per patch and spend slots the player
> never chose to spend. Matrix targets *are* per-voice (`MT_VBASE = 1`,
> V1–V3 with 16 destinations each), so it remains expressible — it is just
> not an append, and it does not belong in a bump whose selling point is that
> it cannot lose anything.

## Plaits STRING shipped, 2026-12-02

**Shape 48 is the Plaits string.** `FM1_NSHAPES` is 49, `P_SHAPE`'s max is 48,
and there is a thirteenth shape category called PLAITS. Not a format change:
widening a max cannot alter what a stored byte means, so `PATCH_MAGIC` stays
0xEA.

| | |
| --- | --- |
| flash | 238,396 B of 581,564 (+7,272) |
| pool | 330,704 B of 344,064 (+16,764) |
| **RAMTEXT** | **63,724 B of 65,536 — 1,812 B spare** |
| cost, 3 voices, no FX | **23.1% of budget vs TRIPLE SAW's 22.5%** — on `FM-1_971` |
| pitch | within 7 cents over four octaves |

**Flashed and measured on `FM-1_971`, 2026-12-02.** Three STRING voices
sounding peak at **23.1%** of the audio budget with zero late blocks, and the
device reports shape 48 as `STRING` through its own descriptor walk. It is
the dearest shape in the instrument — by 0.6 points over TRIPLE SAW. An
86%-of-budget patch becomes about 86.6%.

> **The emulator over-predicted that five-fold and ranked the shapes
> wrongly** — it puts STRUCK BELL above TRIPLE SAW; the device puts it below,
> tied with the cheapest. The cause is not the known ~2.9 CPI: it is that the
> ratio is **not uniform across shapes**, because Braids' digital shapes read
> 55 KB of wavetables from XIP flash while STRING's 5 KB working set is in
> RAM. **Never rank shapes with `measure-drone-cycles.sh`** — it is sound
> only for "did this change make this code cheaper".
> `docs/BRAIDS_PORT.md` has both tables side by side.

**RAMTEXT IS NOW THE BINDING CONSTRAINT ON THIS INSTRUMENT.** Flash has 343 KB
spare and the pool 13 KB; the 64 KiB the audio path executes from has 1.8 KB.
Anything further that must run from RAM needs something moved out first.
`build.py` fails the build rather than overflowing — and it has to run from
RAM, not merely for speed: `fm1_drone.o` is in `.fast_text`, so a call to XIP
is 4 MB and `R_PI32V2_LONG_JUMP_23M2` cannot encode 4 MB. Objects left in
flash fail the link.

Everything about the port is in **docs/BRAIDS_PORT.md § Plaits STRING,
ported** — including why it is `StringVoice` and not `StringEngine`, why
`resources.cc` is generated, and the one behaviour that is ours.

**It is not on hardware yet.** Verified: 19/19 checks, firmware links and
boots in the emulator, host render in tune and at a level matching Braids'
own shapes. The device figure is the one that decides, and the BENCH page
will give it.

**Two things to know before touching it.**

1. **STRUCTURE has nowhere to go.** Plaits gives the string three macro
   controls; this engine has TIMBRE and COLOR. We keep brightness and damping
   and fix structure at 0.25. The fix is `P_STRUCT`, and the moment is the
   `PATCH_MAGIC` bump the macros work already needs — one migration, not two.
2. **`-DTEST` is now on the whole engine build.** It is MI's own "not an
   STM32" switch; without it `stmlib/dsp/dsp.h` is ARM inline assembly. It is
   safe for Braids and `firmware/tools/build.py` argues why in place.

## What changed on 2026-11-24/25

**The numbers in the rest of this document predate this section.** Where they
disagree, this wins.

| | was | **is** |
| --- | --- | --- |
| `PATCH_MAGIC` | 0xE8 | 0xEA (now 0xEB, see the top) |
| globals / parameters | 312 / 498 | 320 / 506 (now 324 / 513) |
| patch image | 691 B | 699 B (now 709 B) |
| telemetry rev | 6 | **7** (now 8) |

**Two format breaks landed, and nobody loses a patch.**
`tools/fm1_patch_e8_to_ea.py` converts E8/E9 images losslessly —
`--in-place DIR` keeps the originals as `.e8`, and `--selftest` walks every
old byte to its new home. The owner's three patches are converted and
`Chordster` was loaded onto `FM-1_971` and played. **Write the migration in
the same session as the bump.**

### Landed, flashed and verified on `FM-1_971`

- **The device boots SILENT.** `drone.c` no longer latches voices; boot state
  is the parameter table's defaults. Idle CPU is **3.4%** against 26% before.
  A saved patch still overrides. Init shape is **SINE TRIANGLE** — TRIPLE SAW
  rails the limiter at the default LEVEL, and `test_mix` said so.
- **Per-voice MIDI channel** — `G_V1..V3_CH` (OFF / 1-16 / OMNI, default
  1/2/3) and `G_VOICE_MODE` (UNISON / CYCLE / RANDOM) on a new **GLO > MIDI**
  page. UNISON + three voices on one channel is the chord machine; CYCLE and
  RANDOM make it a three-note poly synth. A note-off never goes through the
  allocator — it goes to every voice holding that note.
- **Mod-envelope `POL`** on **MENV > EN POL**, 3-way, POS default. The
  mapping MIRRORS the LFO's because an envelope starts unipolar, and an idle
  BI envelope rests at FULL NEGATIVE — the idle short-circuit carries the
  polarity or a BI envelope jumps to centre when it finishes.
- **Banded label sets** (`BR_EF_BANDED`) — a 0..127 control can publish named
  RANGES with the lowest value that reaches each. Reverb **ROOM** is a
  drop-down in the plugin again; filter poles came free. The control stays
  128 steps, so automation is untouched.
- **An 11-byte modulator feed** in telemetry rev 7 (4 LFO, 4 ENV, 3 VCA) —
  SOURCES, not slots, because the host has already walked the matrix. The
  plugin draws it as a **live dot** on every modulated ring, and the arc now
  spans the source's real range (bipolar sources reach both ways).

### The Braids port: ONE shape open, not two, and not ten

> **No DSP changed on 2026-11-25.** The session's entire output is two
> measuring tools, a 109-line comment, and the evidence for *not* making a
> change that five separate derivations all said was correct. If that reads
> as a wasted day, read the table in `BRAIDS_PORT.md`: four of those five
> would have shipped a regression above A2, and the fifth — a pure tuning
> correction touching no filter — costs 5.5 dB.


`scripts/compare-braids-ref.sh` HAD NOT LINKED since 2026-10-23, and `make`
reported the stale binary up to date, so check-all's "render_braids builds"
passed for a month without compiling. Fixed; `MI_HDR` now lists `dsp/shared/`.

| | |
| --- | --- |
| **Fixed** | `vowel` (patch 0002 — formants 2.177x flat), `vowel_fof` (patch 0003) |
| **Never broken** | `struck_bell`, `plucked`, `fluted` — all within 1 dB |
| **Harness cannot answer** | `filtered_noise`, `twin_peaks`, `granular` — noise, and `compare_partials` matches peaks |
| **Characterised, deliberately not fixed** | **`bowed`** — see below |
| **OPEN** | **`blown`** — 2.2 dB hot and the gap widens; untouched |

#### `bowed` is closed, and the answer is "change nothing"

**The previous entry here was wrong in three ways, and all three came from
one instrument used outside its range.** It said `bowed` ran 2–3 dB hot,
that `blown` shared its excitation path, and that `excitation_ptr`'s rate
was the suspect. In fact: `bowed` is not hot, it is *tilted*;
`RenderBlown` calls **neither** envelope and drives its breath from
`Random::GetSample()`, so the two shapes share nothing; and
`lut_bowing_envelope` **is** regenerated per rate (752 entries at 96 kHz,
362 at 44.1 kHz, same peak and sustain), so the attack is already 29.9 ms
against 30.0. The function the theory was built on is called by
`RenderFluted`, which was never broken.

What `bowed` actually has is two real rate errors — its bridge one-pole
(corner 4567 → 2098 Hz) and its body biquad (resonance 497.8 → 228.7 Hz),
both because the loop runs at half the sample rate — plus 0.78 of a sample
of missing delay compensation, worth **+9 cents at A2 and +27 at A4**.

**All three corrections were derived, built and measured over nine notes.
Every one is a net loss.** The two filter errors partly cancel, and the
string is a nonlinear limit cycle: brightening the loop lets the stick-slip
nonlinearity sharpen its corner and put energy where a 22.05 kHz loop with
50 cells at A4 cannot hold it. Even the pure tuning fix costs 5.5 dB of
mean envelope error. Running the loop at the full rate flattens the tilt
and *destroys the Helmholtz sawtooth*. The table and the reasoning are in
`docs/BRAIDS_PORT.md`; re-run it any time with `scripts/bowsweep.sh`.

**Already tried and ruled out, do not repeat:** raising the SVF clamp to
fs/4 (recovers 3 dB of 19.6); swapping the FOF bank to TPT (broke the BASS
case, which was RIGHT, by 25.6 dB — the Chamberlin there is a hard-clipped
resonator, pinned at 32767 for inputs of 1000 and 8000 alike); **every one
of the five `bowed` coefficient sets in the table in `BRAIDS_PORT.md`**,
including the full-rate loop, `int8` saturation on the delay-line stores
(bit-identical — it never overflows) and the bow attack rate.

**Two tools came out of it**, and the next `bowed`-shaped question should
start with them rather than with `compare_partials.py`:

- `scripts/harmonic_envelope.py` — measures *every* harmonic 1..N at a
  told fundamental instead of ranking the twelve loudest peaks, and
  normalises to each file's whole envelope rather than its fundamental
  (the filters under test have a zero at DC, so harmonic 1 is the worst
  possible reference). Reports **tilt, offset, scatter and an rms total**,
  because a tilt and a scatter need opposite fixes and a worst-harmonic
  number cannot tell them apart.
- `scripts/bowsweep.sh` — builds every candidate coefficient set from one
  tree via `FM1_BOWED_OVERRIDE` and scores it across the keyboard. A new
  idea costs one line.

### Three lessons, and all three cost real time

1. **The harness lied three times.** `compare_partials` matched random noise
   peaks on `filtered_noise` and manufactured three bugs; `pcmenv.py`
   hardcoded 44100 while every reference render is 96 kHz, so a bell whose
   decay MATCHED looked like one dying early; and `compare_partials` again
   reported `bowed` as "2.7 dB hot" when what it had was a 35 dB spectral
   tilt — because ranking the twelve loudest peaks re-ranks them when a
   shape loses its top octave, and a sentence about peak ORDER came out
   wearing the costume of a sentence about LEVEL. **Check that the
   instrument can express the defect before believing it has not found
   one.** Recurring bug family 8 is not only about the device's tests.
2. **Measure one thing in isolation before changing it.** Two TPT attempts
   failed inside a five-formant shape; `dsp/host/svfcmp.cc` answered in one
   run. It and `dsp/host/pcmenv.py` are kept for exactly this.
3. **Compute the response at the frequency that matters BEFORE changing a
   coefficient.** The bridge filter's corner is wrong by 2.177x and is
   nonetheless exactly right at the fundamental, where the loop's energy
   actually balances.
4. **A correct derivation is not an argument that the change is right.**
   Every `bowed` coefficient in the rejected table was derived by matching
   pole radius and angle, and every one holds its analog response to under
   1.5 Hz. All of them make the instrument worse, because the filter sits
   inside a nonlinear limit cycle that the arithmetic says nothing about.
   **Measure the whole range before shipping a fix that is obviously
   correct** — these all looked best at the one note first tried.

### Live threads, in no particular order

- **`blown`** — the only Braids shape still genuinely open. 2.2 dB hot at
  0.7 s with the gap widening. It has *not* been investigated: everything
  previously written about it was the shared-excitation theory, which was
  wrong about which functions it calls. Start by reading `RenderBlown`
  itself — it is short, it uses `Random::GetSample()` for breath,
  `lut_flute_body_filter[normalized_pitch]` on the output, and a bore delay
  line, and the first question is which of those three carries the rate.
- **The plugin shell** — the owner wants Serum-shaped: modulators always
  visible as a rail across every page, drag a source onto a control to
  assign, drag ON the control to scale. `docs/PLUGIN_DESIGN.md` §2 and §10
  already specify all of it; step 11 is drag-to-assign. Envelope curves on
  VOICE are still missing.
- **Macros** — `MACRO1..4` as matrix sources with patch-stored names
  (`docs/IDEAS.md:267`). Would need a third `PATCH_MAGIC` bump; deliberately
  deferred so the format can settle.
- A per-voice **semitone** offset. There is OCTAVE (±4) and DETUNE (±50
  cents) and nothing between, so cross-voice chords need a matrix row.

---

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
wsl -d archlinux -- bash scripts/check-all.sh          # 18 checks; must be green
python references\dinghy\tools\fm1_install.py firmware\build\dinghy.fwsc --yes
```

### When a flash goes wrong, read this before theorising

It has now cost several hours across two sessions, and every time the device
was fine.

**Stream the installer's output. Never pipe it.** `python -u …` with no
`| Select-Object -Last N` — that pipeline buffers everything, so an
installer that is working and one that is wedged look **identical**: no
output at all. Reading that silence as a hang is what turned a stuck pipe
into a real problem.

**Do not kill a transfer.** Killing one mid-frame leaves the loader and the
installer out of step, and the next attempt then blocks with flat CPU. If
it looks stuck, check the process's CPU is actually flat before touching
it, and power-cycle in preference to killing.

**A killed transfer is still safe.** The OTA commits only at the very end,
so the app slot keeps the previous build and the device boots back into it.
`Felucca Update` enumerating with a DARK SCREEN is the update loader
working correctly — it has no LCD driver.

**If the MIDI port vanishes entirely**, in both the app and rescue mode,
the problem is this PC and not the firmware:

- `Get-PnpDevice … -match 'Felucca'` still showing the device means it is
  alive; only the MIDI endpoint is missing.
- It may be a **USB enumeration hang across a whole hub**, not just this
  device. `MidiSrv` will then refuse to stop — it is blocked on something
  that is not answering — and restarting it does nothing until **the
  offending hub is unplugged**. That is what actually fixed it, not the
  service restart it appeared to fix.
- A DAW or anything else holding `Felucca` exclusively is the *other*
  cause, and reports `disconnected after 0 requests; nothing was written`.

**Below the app there are three layers and you are unlikely to need any:**
the bootguard (two failed boots → recovery), OCT− held at power-on (the USB
rescue), and the chip ROM, which the web installer can always reach.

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
scratchpad. **The emulator is ~1.92× optimistic**, and it is simply CYCLES PER
INSTRUCTION: the emulator counts one, the device averages about **2.9**.
The BENCH page measures ~204 MIPS on a register-only loop and ~86 on one
with a memory round trip and a taken branch. Not fetch stalls, not a slow
clock — **the core runs at 360 MHz**, read off PLL2 and shown on GLO ▸ BENCH
as `268/360M`.

> Two corrections live in that paragraph, both from 2026-12-01.
>
> **The CPI used to read "about two", because the clock was assumed to be
> 240 MHz.** Only the PRODUCT `CPI × f_core` is measured — the two are
> degenerate in every measurement this repo has ever taken — so fixing the
> clock moves the CPI and nothing else. The 1.92× ratio itself is unaffected:
> both of its inputs are wall-clock, the 240 MHz in the middle cancels, and
> it remains valid as a predictor at any clock.
>
> **"Confirmed four times" was overstated.** One derivation is clean (device
> 42% ÷ emulator 21.8% = 1.926). One is contaminated — its 75% is retracted
> to 84% two hundred lines further down, and it divided a *two-core* reading
> by a *single-core* count; redone it is 2.13×. One (1.96) has no derivation
> anywhere in the tree. The band is real but wider and softer than it reads.
>
> **An emulator count must never be quoted as a percentage of cycles.** That
> is what put "Plaits needs 113% of budget" in `BRAIDS_PORT.md`, which the
> clock correction would have turned into "75%, fits" — the opposite of the
> truth, because the numerator is instructions and the denominator cycles.
> Quote **MIPS required** against the measured 204/86 instead; it names no
> clock and so cannot be rescaled into optimism.

## THE PANEL WAS REORGANISED. READ THIS BEFORE TOUCHING THE UI.

The button map in your head is probably the old one. It is now:

```
  top   EDIT   LFO    ENV    MENV   FX     GLO
  bot   SHIFT  PATCH  MIX    MTX    MUTE   HIT
```

Four changes, all in `docs/UX_DESIGN.md` sections 2 and 4 with the reasoning:

1. **SHIFT moved from top 2 to bot 1**, the Elektron FUNC position — closing
   open decision 1, which said to settle it by playing. **Invariant 4 is
   restated, not broken: SHIFT is only ever SHIFT and there is exactly ONE
   modifier.** A second modifier on HOME was considered and rejected.
2. **HOME and SAVE merged into PATCH** (pages HOME, STORE). HOME had a button
   for one page of text; SAVE had one for a page that drew nothing at all.
   The device still boots into the same overview.
3. **MENV took the freed key** — the four modulation envelopes split out of
   the LFO menu, where they had been making a key marked LFO open two pages of
   envelopes. The plugin had already renamed that menu to work around it.
4. **MOD → MTX.** It holds the matrix and nothing else.

**EDIT was deliberately NOT split.** Its eight pages are the signal path in
order and PRESETS turns the page, so one press and one sweep walks a voice end
to end. A seam puts a hand-change in the middle of that sweep.

### Two gestures moved

| was | is |
|---|---|
| `SHIFT+HOME` zeroes the peaks | **`SHIFT+GLO`** — GLO owns the BENCH page that shows them |
| `SHIFT+SAVE` writes the patch | **`SHIFT+PATCH`** — same chord, and now two adjacent keys |

### Seven pages used to draw nothing

PITCH, F1, SLOT, F2, AMP, GLOBAL and the old SAVE page each matched no branch
in `ui_draw_body` and left the whole 118 px body black — more than a third of
the instrument. All seven have bodies now, and the `body` field in
`fm1_page_t` is the only dispatch: **there is no `menu ==` inference left in
`ui_draw_body`.** `ui_body_lfo` was deleted; it had been unreachable for some
time because both LFO pages carry `PB_MODS`.

### Two caches, and the rule behind them

A repaint blocks the main loop on SPI and the main loop is the only thing
draining MIDI, so **every picture is a latency decision.** Two generalisations
of fixes that previously existed for one page each:

- **`ui_bar` paints only the span between its old fill and its new one.** The
  first version repainted both halves and measured 8.568 ms on an idle HOME —
  barely better than what it replaced, because three 232 x 5 meters are
  2,320 bytes each and a sounding drone moves all three most frames.
- **`ui_pic_changed(sig)` rebuilds a canvas only when its subject moved.**
  This retroactively fixes the EQ page, which blit 33,600 bytes — 22.4 ms —
  on *every detent of four knobs*, and the ADSR curve's 30,720.

**`ui_body_clear` must drop all three caches** (text, bar, picture). Missing
one is the subtlest possible bug: the page would be correct on arrival if the
value happened to differ and blank if it happened to match.

Measured on `FM-1_971`, HOME idling, peaks cleared first:

| | worst paint | worst MIDI gap | late blocks |
|---|---|---|---|
| before | 9.710 ms | 1.893 ms | 0 |
| after | **2.188 ms** | 2.551 ms | 0 in 8,997 |

> **The gap rose slightly and that is expected.** The old page made a few
> large transfers; the new one makes many small fills, and each `lcd_fill`
> costs a window command plus its data between pump calls. 2.551 ms is well
> inside the 5.804 ms block, and `gaps over 1 ms` is still 0.

### The value column is SEVEN characters, and that is why the fine display broke

`FONT_S` is **monospace at 8 px** (`FONT_S_ADV` is 8 for every glyph, whatever
`felucca_font_t`'s "proportional" comment says) and `COL_W` is 60. Seven fit;
the eighth is clipped.

The fine-edit display used to append `.37` — hundredths of a coarse STEP — to
an **already formatted** value, unit and all. `12.5k` became `12.5k.37`: eight
characters, two decimal points, a fraction-of-a-step stapled to a frequency,
clipped on every unit-bearing control.

**The rule now:** a fraction of a *step* is only ever shown on a value that has
no unit of its own (`064.4` on TIMBRE). Where there is a real unit the fraction
goes **inside** it, and every unit formatter reads the **Q8 accumulator**
rather than the byte — `ui_sig4` gives four significant figures, which is what
it takes to make half a hertz at 1 kHz move a digit.

> **THE TUNING TABLE WAS NOT THE PROBLEM, and this was measured rather than
> argued.** `fm1_tpt_g` lerps `tan(pi·fc/fs)` between 129 per-semitone
> entries. Against the shipped table that is accurate to **0.72 cents across
> the whole musical range**, reaching 7.5 cents only above 13 kHz. Engine
> cutoff resolution is **0.78 cents**. What reads as stepping is the SCREEN
> (fixed) and the KNOB — **one coarse detent is still one whole semitone,
> 415 Hz to 440 Hz in a single click.** That one is a feel decision and is
> open; see the note in the report.

### Still true and worth knowing

- **The screen is 240x240 RGB565**, an ST7789 over SPI1 at 12 MHz. Not mono,
  not 128x64. There are exactly two fonts, `FONT_S` (16 px) and `FONT_L`
  (32 px); `gfx.c` references a `tools/gen_font.py` that **does not exist in
  this repo**, so a third weight needs that generator built first.
- **`gfx.c` carries a six-palette colour system** (`PALETTES`, `C_HI`,
  `C_AMB`, `C_GRAY`, `C_DIM`, `C_LINE`) that **nothing calls** — `ui.c` uses
  its own hardcoded constants. It is inherited from the Felucca/Hügelton
  lineage along with the file. Free groundwork if the UI ever wants themes.
- **The power-on escape hatch that keeps core 1 down is `BTN_FX`**
  (`platform.c:668`), which is the PHYSICAL top-1 key — the one the overlay
  prints **EDIT** on. It has never been the key the overlay calls FX.
- **Arriving at GLO/BENCH costs ~34 ms of paint** — seven uncached
  `draw_text_box` rows — so the page masks the paint peak of whatever you
  walked there to measure. Pre-existing, not fixed, and the reason to measure
  through `fm1_bridge.py bench` instead, which reads telemetry without
  touching the page.

## Current state

Everything below is on the device and green (`18 passed, nothing failed`).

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
| `FX_DELAY` | 159,231 | 3.31% | **6.6%** |
| the three reverbs, at half rate | ~51,100 | ~3.7% | **~7.3%** |

DELAY was 5.3% and is 6.6% since it learned to stage its rate: at the full
rate it pays the phase counter and the output interpolation for nothing,
because there every input sample is already a line step. Recovering it means
hoisting the delay's state into locals for the block path, the way `FX_LP`
already does — a duplicate of the effect's hottest loop, for 1.3 points,
against the 21 the second core just freed. Left alone deliberately.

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
| `3V +4FX`, **two cores**, voices split 2/1 | **~75%** |

So the worst case anyone can build fits, with four points to spare, and the
four effect channels cost 21 of it. Nothing played by accident is that
heavy on every axis at once.

> **EVERY ROW ABOVE IS A PEAK, AND A PEAK IS A MAX-HOLD.** It keeps the
> highest block since the last clear, so one transient sticks to it for ever
> — including the transient of *setting the measurement up*. Turning
> ALGORITHM to load a bench configuration rebuilds the patch, and that
> rebuild lands in the number the rebuild was meant to measure.
>
> Measured on `FM-1_971` over the bridge, `3V +4FX` bench patch loaded,
> three voices sounding, **nothing touched for eight seconds**:
>
> | | ticks | of budget |
> |---|---|---|
> | last block | 84,215 | 60.4% |
> | peak | 84,486 | **60.6%** |
>
> **Peak and steady 0.2 points apart, 0 late in 4,207 blocks.** The audio
> path is flat. Reading telemetry over SysEx 6.7 times a second does not
> move it either — the peak stayed 60.6%. Clearing after the configuration
> is applied is still the rule: **clear, then measure**, or a rebuild's
> transient is in the number the rebuild was meant to take.

> ### THE 60% ROW IS A TWO-VOICE FIGURE. ⚠️
>
> **"Three voices sounding" was not three voices sounding.** The 60.4% above
> and the 91% the owner reads under 16th notes are the same engine with a
> different number of voices *awake*, and the gap is almost entirely the
> third one.
>
> `Drone::RenderVoiceRange` skips a voice outright when `fm1_env_idle()` —
> level zero and not attacking. The patch on `FM-1_971` sustains voice 1 at
> **zero** with a 2.4 s decay, so between notes that voice is silent and
> skipped, and the only thing a note does is wake it up. The bench loader
> sets LEVEL, DEST, SHAPE and the chain but **not SUSTAIN**, so loading
> `3V +4FX` does not change this.
>
> Measured on `FM-1_971` over the bridge, same patch, same `3V +4FX` chain
> built over MIDI, `last` sampled four times a second through each window so
> a sustained cost separates from a transient:
>
> | | held | 16ths at 145 BPM | delta |
> |---|---|---|---|
> | voice SUSTAIN as the patch has it (voice 1 asleep) | 60.4% | 91.2% | **+30.8** |
> | every voice SUSTAIN 127 — **the engine's own default** | 83.4% | 87.7% | **+4.3** |
> | bare voices, SUSTAIN as the patch has it | 15.6% | 29.7% | +14.1 |
> | bare voices, SUSTAIN 127 | 22.1% | 26.3% | **+4.2** |
>
> With nothing asleep the dense-note cost is **4.3 points**, and it is the
> *same number* bare and with the full rack — so what is left is a prologue
> cost, not anything in the voice or FX path. Three controls close the other
> readings off: note-ons on a channel no voice listens to cost **nothing**
> (so it is not USB, the ring or `midi_service`), note-*offs* cost nothing,
> and striking at a fixed pitch and a fixed velocity costs exactly as much
> as a walking melody (so it is not `ApplyPitch`, not the cascade, and not
> `MD_SRC_KEY` / `MD_SRC_VEL`, neither of which is implicated at all).
>
> So the honest reading of the table above is **~91% for three sounding
> voices of `3V +4FX`**, and 60% for two of them. There is no 30-point
> control-path transient; there was a sleeping voice.
>
> A real transient does exist and is much smaller — a type change, including
> `fx_chan_clear_line`'s 32 KiB scrub, moved the peak ~3.6 points and an
> ordinary parameter write ~0.1.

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

**The four modulation envelopes were not free, and an empty matrix did not
make them so.** `G_EN*_SUS` defaults to 127 and `G_EN*_TRIG` to FREE, so all
four are gated open at `Init` and sustain for ever, and the prologue
advanced each of them 256 times a block to re-assign a constant that nothing
need be reading. `probe_drone.cc` takes `-DMENV_ON=n` and prices them:

| 3 voices, TRIPLE SAW, no rack | emu cycles/block |
|---|---|
| per-sample tick loop (what shipped) | 260,956 |
| `fm1_env_block`, the stage short-circuit | 243,761 |

**17,195 cycles a block, 1.23% of the emulator's budget**, and it was 43% of
the engine's *entire fixed per-block overhead* (39,672 → 22,476 with the
per-voice cost taken out). On the device the same quantity reads larger:
switching two envelopes between asleep and awake-at-sustain moved the meter
**2.9 points**, so four is ~5.8.

> **THE SAVING ONLY APPLIES TO AN ENVELOPE THAT IS RUNNING.** The tick loop
> was already guarded by
> `if (fm1_env_idle(e) && !menv_loop_[n]) { menv_out_[n] = 0; continue; }`,
> so an *idle* modulation envelope cost nothing before this change either.
> What `fm1_env_block` removes is the 256 ticks spent by an envelope sitting
> in SUSTAIN or HOLD — a state the defaults walk straight into, since
> `G_EN*_SUS` is 127 and `G_EN*_TRIG` is FREE.
>
> Measured after flashing the fix, which is how this qualifier was found:
> `envsleep.py`'s three rows — EN3/EN4 awake, all four awake, all four asleep
> — now read **12.2% held in all three**, where the same rows differed before.
> But `awake.py`'s `3V +4FX` row read **83.4% held both before and after**,
> because that configuration leaves the modulation envelopes idle and they
> were already being skipped.
>
> So quote the 5.8 as a ceiling for four sustaining envelopes, not as a
> number any patch collects. A patch whose envelopes are idle gains nothing,
> and that is not a regression — it is a cost it never paid.

Bit-identical output —
`dsp/tests/test_env.cc` holds the block form against the tick loop sample
for sample across every stage, both curves, both modes and block sizes that
divide nothing, and a deliberately wrong HOLD short-circuit fails 7 of its
12 assertions.

Every emulator figure in the rest of this document was taken with the tick
loop and so is ~17,200 cycles high for three voices.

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

**The AC7911B8 is dual-core and we use one of them.** Reconnaissance is
done; no code is written. Three GPL-3.0 firmwares on our own Felucca
lineage already do this and are pinned in `scripts/clone-references.ps1`:

| | what it does |
|---|---|
| `references/melodee/` | Kerem Kilic — found the start-up sequence on the device first |
| `references/sloop-fm1/` | isod89 + Andre Rezemini's `dualcore` branch. **`DUALCORE.md` is required reading**: the only written account of splitting a real render on this chip, with measured figures |
| `references/fm-106/` | PatttF — six voices across both cores, a different split |

The canonical bring-up is **X0X's** (Charles Vestal), `hal/fm1_cpu1.{h,S}`,
carried into SLOOP unchanged but for a notice. `firmware/` is GPL-3.0 and
**may borrow it**; `dsp/` is MIT and must not see a line of it. The cpu1
work is entirely `firmware/hal/`, so it falls on the right side.

#### The handshake, which is NOT the two writes recorded here before

From the AC79 SDK's `EnableOtherCpu`, in X0X and independently in Melodee:

1. zero core 1's interrupt bank — 32 words at `0x1EEF300` (core 0's is `0x1EEF100`)
2. entry address into `0x01C7FFF8`
3. `0x10008` |= 8, **held across the start and restored after** — not pulsed before
4. **`C1_CON` (`0x1EEE004`): set bit 3 (enable), clear bit 1 (out of hold)**
5. poll an alive flag with a 20 ms timeout off TIMER4 (`0x10804`, 24 MHz)
6. to hold it again: set bit 1, then clear bit 3

**Step 4 was missing from this document.** `C1_CON` was not in our notes at
all, and without it nothing starts.

#### Two traps that would have cost a device

- **Core 1 boots through the chip's ROM, which the PC limits refuse.** X0X's
  comment is explicit: the limits must be **open** until it has reported in
  from `fm1_c1_main`, then closed. We have `fm1_guard_unlock_top()` and
  `fm1_guard_lock_top()` but **no `fm1_guard_pc_open()`** — SLOOP added one
  as patch 1. This is the same class of mistake as the PC-guard brick,
  approached from the other side.
- **Core 1 must be halted before a reboot and before the loader.** Our
  `fm1_reboot()`, `fm1_enter_uboot()` and `fm1_enter_update()` would all
  reset with core 1 live. SLOOP's patch 1 covers this in `fm1_sys.h`.

Melodee adds one more answer: core 1 sets **its own** stack-limit guard bank
at `0x1EEF2D0..0x1EEF2E4`. That settles "what do the per-CPU write limits do
for cpu1" — it has a bank of its own and must configure it.

#### The gain: correcting "about twice the room"

That phrase is SLOOP's release note. Their own dual-core document gives the
**measured device figure** instead:

| | CPU |
|---|---|
| 2ND CORE OFF | 31% |
| 2ND CORE ON | 23% |

**26% of core 0's load freed, not half.** And that is for a partial split —
one synth part plus drums.

**Our load shape is better suited than theirs**, which is the one place
optimism is warranted. Our 96% is three near-equal voices (~25 points each)
plus the FX rack (~21). Split 2 voices on core 0 against 1 voice + the rack
on core 1 and it is **50 against 46** — close to ideal balance, which SLOOP
never had. So something near 2× is plausible *for us*. It is a projection
from two device measurements, not a measurement, and the join, the 8 ms
timeout margin and a shared cache will all take their cut.

#### The correctness trap that is ours alone

**`stmlib::Random` is ONE static `rng_state_` shared by every Braids voice**,
consumed at a dozen sites in `digital_oscillator.cc` — noise, breath,
plucked, particle, the lot. Two voices rendering on two cores is a data race
on that word *and* non-deterministic audio, which also destroys golden-hash
testing. SLOOP hit the same class of thing (two FORMANT parts sharing a
breath-noise xorshift) and solved it by pinning those parts to one core.

For us the better answer is **per-voice RNG state**: it removes the race and
makes a render reproducible, which the testing below needs anyway. It is a
small change to vendored MIT `stmlib`, so there is no licence question —
only our own "keep it re-pullable" convention, and it belongs in
`docs/BRAIDS_PORT.md` with the other port notes.

Note which shapes are affected: the *analog* oscillator never draws, so
TRIPLE SAW — every benchmark figure in this document — would not have shown
this. It would have appeared the first time somebody played a noisy shape.

#### How to verify it without hardware (this supersedes the emulator claim)

An earlier version of this section said the emulator lets us develop and
verify this without touching the device. **That was too strong.** `fm1-emu`
does interleave two cores, but `fm1-emu/docs/isa-notes.md` says the real
cpu1 entry chain is *unknown* — the runner enters cpu1 directly at stock's
`0x01C022B6` — and **interrupts are not modelled**. It cannot tell us
whether our handshake starts core 1 on silicon.

SLOOP's answer is better and we should copy it: **a host double of core 1.**
`firmware/src/cpu1.h` exposes three calls (`cpu1_run` / `cpu1_wait` /
`cpu1_on`) and `tests/cpu1_host.c` redefines them, so the same render code
runs on a PC as `CORES=1` (inline), `CORES=2` (a POSIX thread),
`CHAOS=N` (an erratic thread), `CPU1_TIMEOUT_AT=K` (a lost job), and under
ThreadSanitizer. Golden render hashes must be **identical in every mode**.
That proves the split bit-exact and race-free; the device then answers only
timing and boot.

#### Robustness to copy verbatim

One job at a time, a function and an argument, single writer each way,
`csync` around each (**the cores share the caches**). `fm1_cpu1_wait()`
carries a **4 ms timeout** — this document said 8; `hal/fm1_cpu1.h:215` has
always said 4, and a block is 5.804 ms, so 4 ms is past any honest stretch.
Trust the code. Past it, core 1 is held for good and core 0 renders its
units itself. A watchdog is not the fallback — silence is
unacceptable and a held core is merely slower.

#### What we do NOT have to solve

SLOOP had to invent a `.lowram` section to find room. **We are not short.**
Current build: RAM `.data+.bss` 16,240 of 81,920; RAMTEXT 43,580 of 49,152;
pool 268,908 of 344,064. Core 1 needs ~3 KB of stacks and `.c1_text` is 60
bytes.

#### IT WORKS: 96% -> 75% ON THE DEVICE

`2 CORES  V2/1  C1 C1000002`, and **`3V +4FX` reads ~75% where it read 96%**.
Two voices on core 0, one on core 1, the rack and everything after the join
still on core 0.

| `3V +4FX`, device peak | |
|---|---|
| single core | 96% |
| voice split, 2/1 | **~75%** |

**The overhead is about 2 points, not 3.** One voice is ~23 points and 21
of them came back, so the join and the contention together cost ~2 --
cheaper than the idle-spin figure below, and for a reason worth keeping:
a core spinning on the mailbox issues a `csync` per iteration against a
shared cache, while a core doing real work issues useful memory traffic.
**Budget ~2 points per hand-over, not 3**, when modelling the next one.

#### 4b IS DONE: 84% -> 58% ON THE DEVICE, FOR 5.804 ms

**The rack is pipelined onto core 1, behind a switch, OFF at every boot.**
SHIFT + ALGORITHM on GLO/BENCH throws it; `fm1_bridge.py bench --pipe
on|off` throws it from a host. The BENCH cores line gains `PIPE` (asked for
and live) or `PIPE?` (asked for and fell back).

**First, a correction to the row above.** `3V +4FX` does not read 75% on
the device, it reads **84%**. The 75 was measured through the BENCH page,
which cannot be driven from a host, so it was never re-taken after the
reverb types collapsed into one. Every figure below comes from
`scripts/bench-pipeline.py`, which rebuilds `drone_bench_apply(BM_MAX)` as a
PATCH and loads it over the bridge -- same configuration, same base patch,
repeatable from a script, and no hand on a knob inside a max-hold window.

| `3V +4FX`, split 2/1, device peak | |
|---|---|
| rack on core 0 (the shipped default) | **84.3%** |
| rack pipelined onto core 1 | **58.3%** |
| 3 voices with the rack unplugged, for reference | 55.6% |

**26 points, and the rack is 28.4 of the 84.** The two independent
measurements agree to within two points, which is the join, the banking and
the extra buffer traffic. 0 late blocks and 0 UAC missed in both.

**WHAT IT COSTS IS ONE BLOCK OF LATENCY: 5.804 ms, on everything.**

The rack eats what the voices produce. There is nothing for it to read
until they have finished, so it cannot run BESIDE them on the same block --
the only way it ever runs in parallel is for it to process the PREVIOUS
one. That is not an implementation detail that could be optimised away; it
is the dependency.

And it lands on a path that had **one** block of committed buffering and
now has two. `platform.c`'s `abuf` is the only stage between `Render` and
the codec, so Render-to-pin goes from 5.8-11.6 ms (mean 8.7) to 11.6-17.4
(mean 14.5). Over USB the ring adds 80-128 frames on top of that either
way. **The instrument's output latency roughly doubles.** That is the
whole of the trade and it is a listening decision, which is why it is a
switch and why it is off.

**The delay is UNIFORM, and that was the other real design choice.** A
cheaper version delays only the FX return: 8 KiB instead of 18, no
ping-pong on the bus or the mix buses. It was rejected. A voice sent both
straight to OUT and through an insert would then have its two copies
5.8 ms apart, which is a comb filter with notches every 172 Hz -- a tone
change, not a latency change, and one that would arrive silently. The
shipped form holds the dry path back with the wet one, so the whole output
is simply later.

**The design that was rejected for taking too little.** The rack's four
channels are independent in the block path, so they can be split two and
two across the cores AFTER the join -- no latency at all. It prices out at
about 7 points rather than 26: the voice stage still has an unavoidable
barrier at 2 voices, the second hand-over costs another ~2, and it only
works when no cable points at another FX channel (a forward FX-to-FX cable
is a serial dependency the per-sample path exists to honour). Worth
knowing about if the 5.8 ms is ever judged unacceptable; it is the
no-latency fallback position, not a replacement.

**A backward cable is unchanged.** `fx_rack_has_feedback` and the
per-sample interleave both moved into `Drone::RackBlock` verbatim, so the
decision is still made from `rack_`, about the block being processed, on
whichever core runs it. A backward cable still buys one SAMPLE of feedback,
not one block. `test_split` asserts it on its own patch rather than
assuming it follows from the forward case.

**A LOST JOB CAN NO LONGER BE BIT-IDENTICAL, and that is honest rather
than hidden.** A voice job clears what it fills, so taking it back is free
and exact -- `fm1_par.h`'s "safe to run twice". The rack is not: it is
128 KiB of delay line, eight reverb cursors and six filter states being
read, modified and written, and a channel run again has advanced its line
twice. So the worker raises a flag the moment it finishes the rack and
core 0 only takes it back if that flag is down. If the worker dies
half-way through the rack, one block has some channels processed twice --
one glitch, once, then the worker is held and everything after is
single-core. That is exactly what `fm1_par.h` already promises ("one
glitch and then one core, never silence").

`dsp/tests/test_split.cc` states the new contract instead of weakening the
old one:

| mode | what is asserted |
|---|---|
| no worker / REFUSE | **no delay at all** and byte-identical -- a unit that cannot pipeline must not pay 5.8 ms for the privilege |
| INLINE / THREAD / CHAOS | byte-identical to the single-core render **delayed by exactly one block**, first block silent |
| backward cable, THREAD | the same, on a feedback patch |
| LOSE | every block before the lost one exact; not silent; and **the same loss twice gives the same bytes twice** |

Proven red first: with `SetPipeline` stubbed out, five of those fail.
Clean under ThreadSanitizer.

**Cost in RAM: 18 KiB** (`bus_`, `fxin_` and `mixin_` each ping-pong).
`.pool` goes 294,644 -> 313,604 of 344,064, so ~30 KiB is still free. Three
epochs are live inside one block -- this core's voices and the worker's
voices of block N, and the joined block N-1 the rack is chewing on -- and
ping-pong rather than a copy because copying 18 KiB a block would cost
about a point of what the move is buying.

**Direct evidence the rack really executes over there**, since a rack that
silently did nothing would read as the same saving: with every voice
muted and the four channels still plugged, `core 1 wait` goes from 0.000 ms
to **1.363 ms** -- 23.5% of a block, which is the rack's measured cost.
Core 0 ran out of work and stood waiting for it.

#### MEASURED ON THE DEVICE: an idle core 1 costs 3 points

Step 1 is built and flashed (`hal/fm1_cpu1.{h,S}`, borrowed from Felucca
1.6.1).

**Core 1 is running — INFERRED, not yet read off the screen.** The BENCH
line that states it (`2 CORES  C1 C1000002`) has not been reported back.
What has been measured is the cost below, and a core that failed to start
cannot produce it: `fm1_cpu1_start()` holds it after a 20 ms timeout, and
a held core costs nothing. Only a running one spins. Confirm the line
anyway — "it must be running because it is expensive" is exactly the kind
of reasoning this document's rule 4 exists to distrust.

It produced the first real number, by regressing:

| `3V +4FX`, device peak | |
|---|---|
| core 1 held | **96%** |
| core 1 started, given NOTHING to do | **99%**, audible artefacts |

Its wait loop reads the mailbox with a `csync` every iteration at full
clock, and the cores share the caches. **A spinning core 1 is not idle in
any sense that matters to the one doing the work.**

> **THE POLARITY IN THIS PARAGRAPH IS STALE AND WAS REVERTED.** It once
> read "off unless FX is held at power-on". The shipped behaviour is the
> opposite and `platform.c:511` says why: the split is the feature, so it
> is ON by default, and **FX held at power-on is the ESCAPE HATCH** that
> keeps the second core down. The window opens before the screen does, so
> anyone pressing FX when they see something has already missed it.

**That 3 points is a floor on the overhead the split has to beat**, and it
makes the "96 → ~50" projection above too optimistic. Note also that
`fm1_cpu1_wait()` spins the same way, so during the join BOTH cores are
burning cache bandwidth — which is an argument for a BALANCED split, where
neither waits long, rather than merely a large one.

**And it retired the other suspect, which is the good news.** `.c1_text`
inserted 160 bytes in front of `.fast_text`, moving the whole audio path.
`.fast_text` is ~40 KB against a 32 KB I-cache, so it does not fit and
which lines collide depends on where it starts — a few points were
plausible. A normal boot came back at exactly 96%. **The audio path's cost
is not sitting on a cache-alignment accident**, so RAMTEXT can be changed
without re-measuring everything.

#### The order to take it — REVISED, and the first split is the FX rack

The per-voice RNG work below is **not needed for the first split**, which
changes the order:

1. ~~bring-up~~ **done.**
2. **Golden-hash renders on the host.** A split is only correct if it is
   bit-identical, and that needs a baseline that fails loudly.
3. **The host double of core 1** — `cpu1_run` / `cpu1_wait` / `cpu1_on`
   redefined for a PC, run as `CORES=1`, `CORES=2`, `CHAOS`, a lost job,
   and under ThreadSanitizer. Hashes identical in every mode.
4. ~~**Split the FX RACK onto core 1.**~~ **done** — see "4b IS DONE"
   above. Behind a switch, default off, with the 4 ms fallback. It moved
   **26 points on the device** (84.3% -> 58.3%), not the ~21 projected
   here, because the rack is 28.4 of the 84 rather than 21 of a 96 that
   was never re-measured.
5. ~~Device.~~ **done.**

**What is left after it**, and the honest reading is that nothing on this
list is urgent any more: `3V +4FX` sits at 58% with the switch on and 84%
with it off, and the owner has to decide which of those he wants to live
with before anything else is worth doing. The next structural item would
be the voice split going 1/2 or finer, and THAT is where
`stmlib::Random` finally has to be solved.

**The voice split comes after**, and only then does `stmlib::Random` have
to be solved. Worth knowing when it is: the ISA has **`cnum`, the core id**
(`fm1-emu/docs/isa-notes.md`), so per-core RNG storage is reachable without
inventing a thread-local.

### Done, and worth less than it sounded: run the audio path from RAM

**The vendor's engine does, and ours does not.** From their own SDK,
`references/mvave-sdk/x/app/synth/engine.h`:

```c
#define FM1_DSP_CODE __attribute__((section(".volatile_ram_code")))
```

Every hot function in the stock synth carries it. Ours executed from XIP
flash, and the guess written here was that instructions were *"fetched over
SPI, stalling on every miss"*, making XIP the whole of the 1.96× ratio.

**That guess was wrong twice over, and the datasheet settles it.** There is
a **32 KB 8-way instruction cache**, so XIP was never a fetch per
instruction — against a 23 KB `fm1_drone.o` most of the hot path was already
resident, which is why moving it to RAM bought only ~8% rather than halving
anything. And the ratio was separately measured on the BENCH page to be
cycles per instruction (199 MIPS registers-only, 94 with a memory round
trip), which is a pipeline property, not a fetch property.

Still true, and still interesting: the stock engine is **soft float**
(`dsp_sin`, `dsp_exp2`, `float` throughout, linking `__addsf3`/`__mulsf3`
from the SDK's `libcompiler_rt.a`) — so they do twelve voices of
six-operator FM *plus* reverb *plus* delay in software floating point, far
dearer per operation than our integer code. The explanation is not that
their instructions are cheaper: it is that they run on **two cores**.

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

### 2. The global parameter table has room again

`NGPARAM` reached exactly **255** — the last value a `uint8_t` index holds —
and the guard that stood here turned the next addition into a compile error.
It has fired and been answered: **a global parameter index is `fm1_gidx_t`,
a `uint16_t`**, everywhere it travels. The engine's `SetGlobal` /
`GetGlobal` / `ApplyGlobal`, the C mirror's prototypes, the CC map's
`index + 1`, the firmware's patch loops, and eleven casts in `ui.c`.

Verified by behaviour rather than by compiling: `SetGlobal(300, 7)` leaves
index 44 untouched where a byte would have written `G_FX4_P2`, and
`SetGlobal(256, 3)` leaves `G_MASTER` alone where a byte would have turned
the output down to 3. The render is byte-identical to before the change.

**The value stays a byte.** That is what the CC map, the patch format and
the screen speak, and fine editing already lives in the Q8 accumulator.

What this unblocks, and what should be done while nothing external depends
on the numbering:

- **A third and fourth effect parameter.** Knob 4 is free on the EFFECT page
  for every type (`{ P1, P2, MIX, --- }`), and the page can become a `rows`
  page like MATRIX. The reverb especially has diffusion, pre-delay and the
  damping corner sitting as compile-time constants.
- **Collapse HALL / PLATE / SHIMMER into one REVERB with a ROOM
  algorithm.** They are three types that can never coexist — one line each,
  and `FM1_RV_MAX` caps it — so presenting them as three choices is the
  wrong shape.
- **Make the heavy effects unique and repartition the lines.** FOLD, WIDTH,
  LP, HP and CRUSH allocate *nothing* and are unconstrained. Only CHORUS
  (2,048), DELAY (all of it) and the reverbs (16,375) need a line, and every
  channel carries 32 KiB whether it needs one or not. One delay + one reverb
  + a small per-channel chorus buffer is ~100 KiB against today's 128, and a
  32768-sample delay line reaches **2.97 s**.
- **A tempo source.** MIDI clock bytes already arrive at `usb.c:746`; there
  is no internal tempo. Divisions (1/4, 1/8, dotted) are what the TIME knob
  wants once there is something to divide.

### The VST, and why the numbering should break NOW

The owner intends an Overbridge-style plugin: every parameter reachable,
patch management, and extra modulation slots computed host-side.

**Parameter indices are positional.** `G_FX_STRIDE` 12 → 13 renumbers the
LFOs, envelopes, mix buses and the whole matrix. A host that hardcodes an
index gets silently pointed somewhere else, and a wrong index is a valid
write. So every renumbering above belongs *before* a plugin exists.

**CC space is far larger than it looks.** `fm1_drone_midi_cc` serves
channels 1-3 (voices) and 16 (globals) and **returns 0 for 4-15**. Channel 4
stays reserved for a fourth voice; 5-15 is eleven free channels, ~1,300
addresses, against the 146 globals that currently have no CC number. Paging
globals across two or three channels reaches all of them with no SysEx at
all, and every DAW automates CC natively. Avoid CC 0/32 (bank select) and
120-127 (channel mode) on a page.

**SysEx is for what CC cannot do**: patch dump and load (622 bytes, needs
atomicity), the sub-step `fine[]` fraction a 7-bit CC cannot carry, and —
the important one — a **descriptor dump**. `FM1_PDEF` / `FM1_GDEF` already
carry name, max, default and display kind for every parameter. Let the
device report its own table at connect and the plugin never hardcodes an
index, so a firmware update is a reconnect rather than a new plugin build.
Address as **(block, instance, control)**, not a flat number.

Today SysEx handles only the 6-byte UBOOT / M-UPGRADE key (`usb.c:675`).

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
14. **A value DERIVED from the descriptor and cached, while the descriptor
    itself is live.** `Layout::build` resolved `Widget::automatic` into a
    concrete knob-or-drop-down once, when the editor's tabs were built, and
    stored the answer in `Group::widgets`. Everything else about an FX slot —
    its name, its inert flag, its label set, its value set — was re-read from
    the directory on every rebuild and was always right; the one *derived*
    value was not, so each slot kept the widget the **first-seen effect**
    gave it. A REVERB ROOM drop-down stayed a drop-down over DELAY TIME,
    filled from an entry that no longer had labels: an empty box with no unit,
    sitting among correctly-renamed neighbours that had visibly re-packed
    around it. The whole dynamic-descriptor machinery worked. One cached
    *conclusion* about it did not. **Ask of every cached value: what did I
    derive this from, and can that thing change?** Prefer re-deriving at the
    point of use when the answer is yes and the derivation is a function call.
15. **Two names that were distinct collapse into one when a second vendored
    tree arrives.** Both of these landed within an hour of each other when
    Plaits was added beside Braids, and neither error named its cause.
    * **Object files, by stem.** `firmware/tools/build.py`,
      `dsp/target/check.sh` and `scripts/measure-drone-cycles.sh` all built
      `build/<stem>.o`. `braids/resources.cc` and `plaits/resources.cc` are
      different files with the same stem, so the second silently overwrote
      the first *and* the link list named it twice. Whether that produced a
      missing-symbol error or a quietly wrong binary depended on
      `--gc-sections`. All three now use `<parent>_<stem>.o`. **If a source
      list can hold two paths with the same basename, the basename is not an
      identifier.**
    * **Preprocessor macros, by include order.** `dsp/target/probe_drone.cc`
      had `#ifndef SLOPE / #define SLOPE FP_12` as a build knob.
      `stmlib/dsp/dsp.h` defines a *function-like* `SLOPE(out, in, pos, neg)`,
      and it entered that probe's include graph the moment the engine grew a
      Plaits oscillator. MI's definition came first, the `#ifndef` suppressed
      ours, and the two bare uses expanded to a function-like macro name with
      no arguments — which the preprocessor leaves alone. The compiler said
      "use of undeclared identifier 'SLOPE'", which names the symbol and
      nothing else. **A short ALL-CAPS name in our own code is a collision
      waiting for the next vendored header.** Renamed to `VSLOPE`, which
      `probe_change.cc` had been using all along.

## Things that are true and easy to doubt

- **The LFOs are global**, shared by all voices. DRIFT is per-voice — that is the
  difference between them, and it is deliberate.
- **The VCA envelope must stay per-voice and per-sample.** The four modulation
  envelopes run per-sample but feed block-rate modulation, so their effective
  resolution is 5.8 ms. A half-millisecond click is the VCA's job.
- **The patch is not written on a timer.** A flash erase is ~50 ms with
  interrupts off and a drone never goes quiet, so the old idle autosave was a
  guaranteed dropout. It now writes on SHIFT+PATCH or when every voice is muted,
  and the header shows `*` while unsaved.
- **`PATCH_MAGIC` is `0xEA`** (this line said `0xDB` long after it stopped being
  true — the dated section at the top of this file is the one that is kept
  current). It has been bumped three times in one session before now. Bump it
  whenever a stored byte changes meaning, and write the migration in the same
  session.
