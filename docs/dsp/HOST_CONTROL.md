# Host control: what a computer can and cannot reach

This document exists because an Overbridge-style plugin is about to be built
against an instrument whose parameter count grew by a third in one day, and
nobody had checked what a host can actually touch.

The short answer: **295 of 494 parameters are reachable over MIDI CC, and the
199 that are not include the entire modulation matrix, every modulation
envelope, three of the four LFOs, all four mix buses and the new OUT GAIN.**
The CC map is not *broken* — no parameter silently loses its number today, and
the `uint8_t` wrap that once handed CC 0 to a matrix slot is gone — but eight
global parameters sit on the eight reserved MIDI channel-mode controller
numbers, and one of them is unreachable in practice.

Everything below is read from source or printed by a probe compiled against
`dsp/engine/fm1_params.h`. Arithmetic is shown.

## 1. The sizes

| Constant | Value | Where |
|---|---|---|
| `NPARAM` (per voice) | 62 | `fm1_params.h`, mirrored as `FD_NPARAM` |
| `NGPARAM` (global) | 308 | `fm1_params.h`, mirrored as `FD_NGPARAM` |
| `FM1_VOICES` | 3 | `fm1_drone.h:52`, mirrored as `FD_VOICES` |
| `MD_NDEST` | 16 | per-voice matrix destinations |
| `MT_NTARGET` | 140 | matrix targets, bases 1 / 49 / 65 / 129 / 137 |

**Total parameters: 3 × 62 + 308 = 494.**

The global table decomposes as 3 singletons (MASTER, SPREAD, HAAS) + 4 × 25 FX
+ 4 × 8 LFO + 4 × 9 EN + 4 × 2 MIX + 32 × 4 MD + 1 (GAIN) = 3 + 100 + 32 + 36
+ 8 + 128 + 1 = 308.

### Patch size

`patch_t` (`firmware/firmware/src/drone.c:338`) is all `uint8_t`, so there is
no padding:

```
magic        1
note[3]      3
on[3]        3
p[3][62]   186
g[308]     308
fine[3][62] 186
           ---
           687 bytes
```

**687, not 622.** The comment above the struct (`drone.c:328`), `MIDI_SPEC.md`
and `HANDOFF.md` all still say 622, computed from 60 voice parameters and 255
globals. A plugin must take the size from the bridge's INFO reply, never from
the prose. At `BR_CHUNK` 112 a dump is 7 DATA frames.

## 2. MIDI CC coverage

`fm1_ccmap_build` (`fm1_params.h:1445`) walks each table in order. A parameter
with a non-zero `cc` field takes that number; a zero takes the next free
number from `CC_AUTO_BASE` (20) upward, skipping anything already occupied.
Numbers at or above 128 are dropped by `if (cc < 128)`.

### Voice channels (1–3): complete

All 62 voice parameters get a unique CC. Four are pinned (7 LEVEL, 10 PAN, 71
F1 RES, 74 F1 CUT); the other 58 are auto-assigned over CC 20–79, with 72 and
75 taken out of order because the skip-list stepped over the two pins.

| | |
|---|---|
| Parameters with a CC | **62 of 62** |
| CC numbers used | 7, 10, 20–70, 72–79 (and 71, 74) |
| Highest auto number issued | 79 |
| Free numbers above the counter | 80–127 = **48** |

So the voice table can absorb 48 more parameters before the first one silently
drops off the end. That is the headroom, and it is finite.

### Global channel (16): stops dead at index 108

`G_MASTER` is pinned to CC 7. Every other global is auto-assigned, so for
index *i* ≥ 1 the number is simply **cc = i + 19**, with no skips — the sole
pin is below `CC_AUTO_BASE`. The condition `cc < 128` fails at *i* = 109.

| | |
|---|---|
| Parameters with a CC | **109 of 308** |
| Parameters with no CC | **199** |
| Last reachable | index 108, `LFO1 ENERGY`, CC 127 |
| First unreachable | index 109, `LFO1 TRIG` |
| Free CC numbers on ch 16 | 19 (CC 0–6, 8–19) |

| Block | Indices | Count | With a CC | CC range |
|---|---|---|---|---|
| MASTER / SPREAD / HAAS | 0–2 | 3 | 3 | 7, 20–21 |
| FX1 | 3–27 | 25 | 25 | 22–46 |
| FX2 | 28–52 | 25 | 25 | 47–71 |
| FX3 | 53–77 | 25 | 25 | 72–96 |
| FX4 | 78–102 | 25 | 25 | 97–121 |
| LFO1 | 103–110 | 8 | **6** | 122–127 |
| LFO2 / LFO3 / LFO4 | 111–134 | 24 | **0** | — |
| EN1–EN4 | 135–170 | 36 | **0** | — |
| MIX1–MIX4 | 171–178 | 8 | **0** | — |
| Matrix, 32 × 4 | 179–306 | 128 | **0** | — |
| `G_GAIN` | 307 | 1 | **0** | — |

Note the shape of this: 109 is a **constant**, not a property of the table. It
is 1 pin + (128 − 20) auto numbers, and it will stay 109 however large
`NGPARAM` grows. What changes when a parameter is added is *which* parameters
are in the reachable set — silently, with nothing to catch it.

### Is the map sound?

**Yes, with two defects that are not the old one.**

The `uint8_t` wrap is genuinely fixed. `next` and `i` are `int`, the auto
counter runs to 19 + 308 = 327 without wrapping, and everything at or past 128
is discarded rather than folded back onto CC 0. The map is a bijection in both
tables: 62 occupied voice slots for 62 voice parameters, 109 occupied global
slots for 109 reachable globals. **No two parameters share a CC, and no
parameter's number is overwritten by another's pin.**

The two defects that remain:

**(a) Eight globals sit on the reserved channel-mode controller numbers.**
`MIDI_SPEC.md` says a page "should avoid CC 0/32 (bank select) and 120–127
(channel mode)". The auto-assigner does not:

| CC | Reserved meaning | Global it writes |
|---|---|---|
| 32 | Bank Select LSB | FX1 P2 (idx 13) |
| 120 | All Sound Off | FX4 P15 (idx 101) |
| 121 | Reset All Controllers | FX4 P16 (idx 102) |
| 122 | Local Control | LFO1 RATE (idx 103) |
| 123 | All Notes Off | LFO1 AMOUNT (idx 104) |
| 124 | Omni Off | LFO1 PHASE (idx 105) |
| 125 | Omni On | LFO1 MODE (idx 106) |
| 126 | Mono On | LFO1 JITTER (idx 107) |
| 127 | Poly On | LFO1 ENERGY (idx 108) |

The symptom a player reports: *"stopping the transport in my DAW changes the
reverb"*. Many hosts emit Reset All Controllers (121) on stop and a panic
(120/123) on demand, and those land in FX4's last two slots and LFO1.

**(b) `LFO1 AMOUNT` has a CC number and cannot be reached by it.**
`drone.c:595` tests `msg == 0xB0u && d1 == 123u` **before** the channel is
examined, so CC 123 on channel 16 is consumed as All Notes Off and never
reaches `fm1_drone_midi_cc`. The map says LFO1 AMOUNT is reachable; it is not.
Effective global coverage is 108, not 109.

### What happens to an unmapped CC

`fm1_drone_midi_cc` (`fm1_drone_c.cc:206`) reads `g_cc.global[cc]`, finds 0,
and **returns 0 silently**. `drone.c:600` ignores the return value and sets
`midi_dirty = 1` regardless, so an unmapped CC costs a screen repaint and
changes nothing. There is no error, no NAK, and no way for a host to discover
by probing that a CC does nothing. A plugin that assumes "CC written ⇒ value
changed" will be wrong 199 times out of 308 on the global channel.

Channels 4–15 return 0 at the channel test and do nothing at all.

## 3. SysEx coverage: FM-Bridge

`firmware/firmware/src/bridge.c`. Frame is `F0 7D 4D 31 <cmd> pack7(body) F7`,
proto 1.

| Command | Reply | What it does |
|---|---|---|
| `01` HELLO | `41` INFO | proto, `PATCH_MAGIC`, `NV`, `NPARAM`, `NGPARAM` (16-bit), `sizeof(patch_t)` (16-bit) |
| `02` DUMP | `42` DATA × 7, `43` END | the whole 687-byte patch, taken fresh via `patch_store`, CRC16 at the end |
| `03`/`04`/`05` LOAD | `44` ACK | staged whole, CRC-checked, magic-checked, then `patch_apply` — nothing is applied until the image checks |
| `06` SUBSCRIBE | `44` ACK, then `45` CHANGE | 25 ms poll, byte-run deltas over the patch image, ≤ 96 delta bytes per frame |

That is the entire surface. The confirmation the owner asked for: **HELLO,
DUMP, LOAD and SUBSCRIBE are exactly what exists.** Unknown commands are
ignored (`default: break`), so a plugin probing for more gets silence.

### What it cannot do, and a plugin needs

**No single-parameter write.** There is no "set parameter" command. Moving one
knob means LOAD_BEGIN + 7 × LOAD_DATA + LOAD_END — 687 bytes, four round
trips, and `patch_apply` rewrites *all* 494 parameters, calls
`fm1_drone_snap_params()` and re-triggers `apply_gates()`. For the 199
globals with no CC, that is the only write path, and it is unusable for
automation: a host moving one FX slot would re-apply the whole instrument
forty times a second.

**No single-parameter read.** DUMP is whole-patch only. A plugin that wants
one value polls 687 bytes.

**No descriptor dump.** INFO reports three counts and a size. It does not
report names, ranges, defaults, display kinds, block bases or strides —
although `FM1_PDEF` and `FM1_GDEF` hold every one of those for all 370 table
entries. This is the gap that matters most, because without it a plugin must
compile in the indices, and §5 shows how reliably those move. (Budget 12 bytes
per name, not 8: the longest are `DRIFT RATE` at 10 and `FX1 O1 SEND` at 11,
so the "8 characters at most" comment on `fm1_pdef_t` is already stale.)

**The patch field order is not reported either.** INFO gives enough to compute
the offsets of `p[]`, `g[]` and `fine[]` *provided the host already knows the
order* `magic, note[], on[], p[], g[], fine[]`. That order is hardcoded in
every host, undeclared on the wire, and not covered by the size check — a
reordering that kept the size would pass `BR_E_SIZE` and land every byte in
the wrong parameter. Either report the layout or bump `BR_PROTO` when it
moves.

### Does `fine[]` reach the host?

**Per-voice, yes. Global, no.**

`patch_t` carries `fine[3][62]` — the full Q8 fraction of every voice target —
so DUMP, LOAD and SUBSCRIBE all move it. 15 voice parameters actually consume
it (`Drone::HasFine`, `fm1_drone.cc:671`): TIMBRE, COLOR, DRIFT RATE, DETUNE,
F1/F2 CUT, EQ1–3 FREQ, ATTACK, HOLD, DECAY, RELEASE, SL1/SL2 P1. The rest are
stored and inert, deliberately, so widening `HasFine` costs no format change.

There is **no global fine array in `patch_t` at all**, even though
`HasFineGlobal` and `GetFineGlobal` exist and the engine keeps a Q8
accumulator for every global. So the FX channels' P2/P3 and the four LFO rates
can be fine-edited on the panel, and that fraction is never saved, never
dumped, and never sent to a host. A plugin cannot read or write it by any
route.

And `HasFineGlobal` (`fm1_drone.cc:760`) is wrong at the top end. The branch
`if (param >= G_LFO_BASE)` has no upper bound, so it answers the LFO question
for every index above 103. Any global where `(idx − 103) % 8 == 0` reports
fine: that is 26 indices, of which only 4 are real LFO rates. The 22 false
positives are `EN1 ATT`, `EN1 LOOP`, `EN2 TRIG`, `EN3 RCURV`, `EN4 ACURV`,
`MIX3 LVL` and 16 matrix `SOURCE` bytes — enum parameters being offered a
sub-step fraction that cannot mean anything. Not host-visible today only
because the global fraction never leaves the device.

## 4. Addressing

### How many channels to cover everything by CC

A page avoiding CC 0, 32 and 120–127 carries 128 − 10 = **118** usable
numbers.

- Voices keep channels 1–3: 62 ≤ 118, one page each, notes alongside.
  Channel 4 stays reserved for a fourth voice (`MIDI_SPEC.md` §Channel layout).
- Globals: 308 ÷ 118 = 2.6, so **three pages**, 354 addresses for 308
  parameters. Put them on channels 5, 6, 7.
- Channel 16 stays exactly as it is — its pinned GM numbers are what make a
  generic controller useful out of the box — and is understood as a *legacy*
  page that happens to duplicate the first 109 globals.

**Seven of sixteen channels, 8–15 still free.** That reaches every one of the
494 parameters over plain CC, which every DAW automates natively, with no
SysEx in the live path at all.

If instead only the 199 orphans are paged, two channels suffice (2 × 118 =
236). Three is better: a uniform `page = idx / 118, cc = idx % 118` mapping is
one line in the plugin and one line in the firmware, where "ch 16 for the
first 109 then ch 5–6 for the rest" is two special cases that will be gotten
wrong.

### Flat index or (block, instance, control)?

**(block, instance, control), and the layout of `FM1_GDEF` is the argument.**

The global table is already written that way. Every macro in the header is
base-plus-stride:

| Block | Base | Stride | Instances | Controls |
|---|---|---|---|---|
| `G_FX` | 3 | 25 | 4 | TYPE, DEST, O1–O4 DEST/GAIN, P1–P16 |
| `G_LFO` | 103 | 8 | 4 | RATE, AMT, PHASE, MODE, JIT, ENG, TRIG, POL |
| `G_EN` | 135 | 9 | 4 | ATK, HOLD, DEC, SUS, REL, ACRV, RCRV, TRIG, LOOP |
| `G_MIX` | 171 | 2 | 4 | LEVEL, PAN |
| `G_MD` | 179 | 4 | 32 | SRC, TGT, CRV, AMT |
| — | 0–2, 307 | — | — | MASTER, SPREAD, HAAS, GAIN |

**304 of 308 globals live in a strided block; only 4 are singletons.** The
voice table is the same shape: `P_EQ` (base 17, stride 5), `P_OUT` (base 41,
stride 2), `P_SL` (base 51, stride 4).

So the flat index is not the address — it is a *derived* value,
`base + instance × stride + control`, and the base and the stride are the two
things this project changes most often. The magic-byte history in `drone.c`
proves it: `G_FX_STRIDE` has gone 12 → 14 → 17 → 25 in recorded history
(DD→DE, DE→DF, DF→E0), each time renumbering the LFOs, the envelopes, the mix
buses and the entire matrix. DC→DD removed the 18-byte per-voice modulation
block and shifted everything above it down. E5→E6 appended `G_GAIN`.

**Every one of those breaks is invisible to a (block, instance, control)
host.** `(FX, 0, P1)` meant the same control before and after all three stride
changes; only its flat index moved. The breaks that a triple *would* still see
are the ones that changed a byte's *meaning* rather than its position —
D7→D8 (detune rescaled), D9→DA, DA→DB (LFO wave list), E0→E1, E1→E2, E2→E3,
E3→E4, E4→E5 — and those need a version check whatever the wire format is,
which is what `PATCH_MAGIC` is for.

Concretely, the recommendation:

- Wire address: `(block_id, instance, control)` as three bytes, where
  `block_id` is a *stable enum declared in the protocol*, not an index into
  anything. `VOICE, FX, LFO, EN, MIX, MD, GLOBAL` plus the voice sub-blocks
  `EQ, OUT, SL`.
- The descriptor dump reports, per block: id, name, instance count, control
  count, and then per control its name, max, default and `kind`. The host
  builds its own flat index from that and never hardcodes one.
- Keep the flat index on the wire only inside the patch image, where it is a
  byte offset and the CRC and magic already guard it.

## 5. What breaks a plugin written today

### Stable — safe to compile in

- **The SysEx frame.** `F0 7D 4D 31 <cmd> … F7`, the 8-to-7 packing, proto 1,
  command numbers `01`–`06` and `41`–`45`, the ACK codes `BR_OK`/`BR_E_*`.
- **Control offsets within a block.** `G_FX_TYPE` 0, `G_FX_DEST` 1,
  `G_FX_P1` 9; `G_LFO_RATE` 0 … `G_LFO_POL` 7; `G_EN_ATK` 0 … `G_EN_LOOP` 8;
  `G_MIX_LEVEL` 0 / `G_MIX_PAN` 1; `G_MD_SRC` 0 … `G_MD_AMT` 3; `P_EQ_MODE` 0
  … `P_EQ_MIX` 4; `P_SL_TYPE` 0 … `P_SL_MIX` 3; `P_OUT_DEST` 0 /
  `P_OUT_GAIN` 1. These have only ever grown at the end of their block.
- **The four pinned voice CCs**: 7, 10, 71, 74, and global CC 7. They are
  declared in the table rather than counted into it. (See the hazard below.)
- **`PATCH_MAGIC` as a gate.** It will change; *checking* it is what makes a
  stale plugin fail loudly instead of writing a patch into the wrong bytes.

### Shifting — never compile in

- **Every flat index in `FM1_PDEF` / `FM1_GDEF`.** A stride change renumbers
  everything above it. This has happened four times.
- **`sizeof(patch_t)` = 687** and every offset into it. The bridge's size
  check rejects a mismatch, which is the good failure — but the plugin must
  derive its offsets from INFO's `NV`/`NPARAM`/`NGPARAM`, not from a constant.
- **Every auto-assigned CC number.** Inserting one parameter anywhere before
  the end of a table shifts every auto CC above it by one. All 58 non-pinned
  voice CCs and all 108 non-pinned global CCs are positional.
- **Which globals are CC-reachable.** The boundary is fixed at index 108; the
  *parameter* sitting there is not. Add one FX slot and `LFO1 ENERGY` falls
  off the reachable set with no compile error, no runtime error and no
  notification to a subscribed host.
- **`MD_NDEST` (9 → 16) and the `MT_*` target bases** (`MT_ABASE` 28 → 49,
  `MT_FBASE` 37 → 65, `MT_MBASE` 101 → 129, `MT_GBASE` 109 → 137,
  `MT_NTARGET` 60 → 112 → 140 — all in one day). A matrix TARGET byte is
  arithmetic, never a table lookup: decode it with `fm1_modtgt_decode`'s
  formula using device-reported bases.
- **`FM1_FX_PN` / `FM1_FX_PKIND` labels**, which depend on the channel's
  current TYPE. An FX slot has no fixed name; a plugin showing "FX1 P7" must
  re-read the label whenever TYPE changes.

### The one latent CC-map hazard

The pinned CCs survive today only by **ordering luck**. In `FM1_PDEF`, CC 74
is pinned at index 10, and the auto counter does not reach 74 until index 57 —
by which time the slot is occupied and the skip-list steps over it. Reverse
that order and the auto counter claims 74 first, and then `m->voice[74] = i+1`
in the pinned branch **overwrites it without checking**, silently stealing the
number from whichever parameter had it.

The skip only works in one direction. It holds now, and it would be broken by
either moving `P_F1_CUT`/`P_F1_RES` later in the table or adding roughly 47
parameters ahead of them. The globals are immune today only because their sole
pin (CC 7) is below `CC_AUTO_BASE`; pinning any global at 20 or above
reintroduces the hazard immediately.

A `static_assert`-style check that every pinned CC is claimed before the auto
counter can reach it would turn this into a compile error, which is where it
belongs.

### Summary of the gaps a plugin must have closed

1. A **descriptor dump** over SysEx, built from `FM1_PDEF`/`FM1_GDEF`.
2. A **single-parameter set and get** over SysEx, addressed as
   (block, instance, control).
3. **CC paging across channels 5–7** so live control reaches all 494
   parameters.
4. Move the global auto-assignment off CC 32 and 120–127, or accept that a
   DAW's transport-stop writes FX4 and LFO1.
5. A **global `fine[]` block** in `patch_t`, or an explicit decision that
   global sub-step resolution is panel-only — and `HasFineGlobal` bounded so
   it stops claiming it for 22 enum parameters.
