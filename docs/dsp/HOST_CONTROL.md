# Host control: what a computer can and cannot reach

This document exists because an Overbridge-style plugin is about to be built
against an instrument whose parameter count grew by a third in one day, and
nobody had checked what a host can actually touch.

The short answer, now that §4's channel paging is implemented: **all 494
parameters are reachable over plain MIDI CC.** The 186 voice parameters sit
on channels 1–3 as they always have, and all 308 globals are addressed across
three pages on channels 5, 6 and 7. No SysEx in the live path at all.

And now that §4's second half is implemented too: **all 494 are also
*addressable* — by `(block, instance, control)`, a three-byte address that
does not move when a base or a stride does.** A CC number is positional and
always was; `G_FX_STRIDE` has gone 12 → 14 → 17 → 25 and renumbered every
page address above it each time. The triple is what a VST3 parameter ID can
safely be, and §3.1 is the wire format. The instrument now reports its own
blocks, names, ranges, defaults and display kinds, so a plugin compiles in
no index at all.

It was 295 of 494. The 199 that were unreachable included the entire
modulation matrix, every modulation envelope, three of the four LFOs, all four
mix buses and OUT GAIN. The two defects that went with that — a DAW's
transport stop writing a reverb parameter, and `LFO1 AMOUNT` holding a CC
number it could never receive — are both closed on the pages. They **remain**
on channel 16, which is frozen as a legacy page; §2 says exactly what still
bites there and why that is the right trade.

Everything below is read from source or asserted by `dsp/tests/test_ccmap.cc`,
which drives the real `fm1_drone_midi_cc` for every (channel, CC) pair and
reads back which parameter moved — so the map here is *observed*, not
recomputed from the table that produced it. Arithmetic is shown.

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

There are two mechanisms, and they are deliberately different things.

**The built table.** `fm1_ccmap_build` (`fm1_params.h`) walks each parameter
table in order. A parameter with a non-zero `cc` field takes that number; a
zero takes the next free number from `CC_AUTO_BASE` (20) upward, skipping
anything already occupied. Numbers at or above 128 are dropped by
`if (cc < 128)`. This builds `fm1_ccmap_t` — 384 bytes in `.bss` — and serves
the voice channels and channel 16.

**The pages.** Channels 5–7 use no table at all. The address is arithmetic:
`page = idx / 118`, `cc_slot = idx % 118`, slot mapped to a CC number that is
not one of the ten reserved ones. `fm1_cc_page_global()` decodes it in two
compares and a subtract. Nothing is built at boot and nothing can drift out of
step with `FM1_GDEF`.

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

### Global pages (5–7): complete

Three pages, 118 usable CC numbers each, 354 addresses for 308 parameters.
The address is computed, not stored:

```
page    = idx / 118          channel = 5 + page
cc_slot = idx % 118          cc      = cc_slot + 1, and +1 again if that
                                       reaches 32   (so the slot steps over
                                       CC 0 and CC 32)
```

which makes slots 0–30 CC 1–31 and slots 31–117 CC 33–119. CC 0, 32 and
120–127 are never handed out on any of the three channels, and a CC that
arrives on one of those numbers is **not consumed** — it falls through to
whatever else wants it, which is how CC 123 stays All Notes Off.

| | |
|---|---|
| Parameters with an address | **308 of 308** |
| Channels used | 5, 6, 7 |
| CC numbers used per page | 1–31, 33–119 |
| Last address issued | index 307, `G_GAIN`, ch 7 CC 73 |
| Free slots on page 3 | **46** |

| Block | Indices | Count | Address |
|---|---|---|---|
| MASTER / SPREAD / HAAS | 0–2 | 3 | ch 5 CC 1–3 |
| FX1 | 3–27 | 25 | ch 5 CC 4–28 |
| FX2 | 28–52 | 25 | ch 5 CC 29–31, 33–54 |
| FX3 | 53–77 | 25 | ch 5 CC 55–79 |
| FX4 | 78–102 | 25 | ch 5 CC 80–104 |
| LFO1 | 103–110 | 8 | ch 5 CC 105–112 |
| LFO2 / LFO3 / LFO4 | 111–134 | 24 | ch 5 CC 113–119, ch 6 CC 1–17 |
| EN1–EN4 | 135–170 | 36 | ch 6 CC 18–31, 33–54 |
| MIX1–MIX4 | 171–178 | 8 | ch 6 CC 55–62 |
| Matrix, 32 × 4 | 179–306 | 128 | ch 6 CC 63–119, ch 7 CC 1–31, 33–72 |
| `G_GAIN` | 307 | 1 | ch 7 CC 73 |

Note what this costs when the table grows, because it is the opposite of
channel 16's behaviour. A new parameter shifts every address above it — the
flat index is positional and always was — but **nothing silently falls off
the end**: there are 46 spare addresses, and the 47th addition is a compile
error (`fm1_cc_pages_cover_the_globals` in `fm1_params.h`), answered by a
fourth page on channel 8. Channels 8–15 are still free.

`dsp/tests/test_ccmap.cc` asserts the bijection by observation: it drives
every one of the 3 × 128 (channel, CC) pairs through the real handler and
scans all 308 globals for the one that moved. No global answers to two
addresses, every global answers to one, no address moves two parameters, and
none of the reserved ten moves anything.

### Global channel (16): legacy, stops dead at index 108

**Frozen on purpose. Its General MIDI pins — CC 7 = MASTER above all — are
what make a generic controller do something sensible out of the box, and that
is worth more than internal consistency.** It duplicates the first 109 globals
and keeps every defect described below; a host that wants correctness uses the
pages. See "the channel-16 caveat" at the end of this section.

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

**On the pages, yes. On channel 16, two defects survive, both knowingly.**

The `uint8_t` wrap is genuinely fixed. `next` and `i` are `int`, the auto
counter runs to 19 + 308 = 327 without wrapping, and everything at or past 128
is discarded rather than folded back onto CC 0. The map is a bijection in
every table: 62 occupied voice slots for 62 voice parameters, 109 occupied
channel-16 slots for 109 globals, and 308 page addresses for 308 globals.
**No two parameters share a (channel, CC), and no parameter's number is
overwritten by another's pin.**

**(a) A DAW's Reset All Controllers writes a reverb parameter.**
*Fixed on channels 5–7. Still true on channel 16.*

`MIDI_SPEC.md` says a page "should avoid CC 0/32 (bank select) and 120–127
(channel mode)". The channel-16 auto-assigner does not — it is `cc = idx + 19`
with no skips at all, because its sole pin (CC 7) is below `CC_AUTO_BASE` and
so never makes the skip list do anything:

| CC | Reserved meaning | Global it writes on ch 16 | On a page |
|---|---|---|---|
| 32 | Bank Select LSB | FX1 P2 (idx 13) | nothing |
| 120 | All Sound Off | FX4 P15 (idx 101) | nothing |
| 121 | Reset All Controllers | FX4 P16 (idx 102) | nothing |
| 122 | Local Control | LFO1 RATE (idx 103) | nothing |
| 123 | All Notes Off | LFO1 AMOUNT (idx 104) | nothing |
| 124 | Omni Off | LFO1 PHASE (idx 105) | nothing |
| 125 | Omni On | LFO1 MODE (idx 106) | nothing |
| 126 | Mono On | LFO1 JITTER (idx 107) | nothing |
| 127 | Poly On | LFO1 ENERGY (idx 108) | nothing |

The symptom a player reports: *"stopping the transport in my DAW changes the
reverb"*. Many hosts emit Reset All Controllers (121) on stop and a panic
(120/123) on demand, and on channel 16 those land in FX4's last two slots and
LFO1. **This one bites the first time you record a take**, which is why the
pages skip the ten rather than merely preferring not to use them: on a page it
is unreachable by construction, not unlikely.

**(b) `LFO1 AMOUNT` had a CC number it could never receive.**
*Fixed — it has a working address now. The dead number on channel 16 remains.*

`drone.c:743` tests `msg == 0xB0u && d1 == 123u` **before** the channel is
examined, so CC 123 is consumed as All Notes Off on every channel and never
reaches `fm1_drone_midi_cc`. Channel 16's map advertised LFO1 AMOUNT at CC 123
and could not deliver it: effective coverage there is 108, not 109.

LFO1 AMOUNT (idx 104) now lives at **channel 5, CC 106**, which nothing
intercepts, and the parameter is reachable. The channel-16 entry stays dead.
Note the direction of the dependency: that channel-agnostic CC 123 intercept
is only *safe* on the pages because 123 is one of the ten a page refuses to
hand out — the skip list is what makes "panic works everywhere" and "every
parameter is addressable" both true at once.

### The channel-16 caveat, stated plainly

Channel 16 is a **legacy page and a known-limited one**. A host or plugin
should use channels 5–7 and treat 16 as a convenience for hardware
controllers. Specifically, on channel 16 and only there:

1. **CC 32 and CC 120–127 write parameters.** A transport stop, a panic, or a
   bank-select LSB from any controller will move FX1 P2, FX4 P15/P16 or LFO1.
2. **CC 123 is advertised and undeliverable.** LFO1 AMOUNT has the number and
   never receives it. 109 numbers are issued; 108 arrive.
3. **Only the first 109 globals are reachable at all**, and *which* 109 is
   positional — add one FX slot and `LFO1 ENERGY` leaves the reachable set
   with no compile error and no notification.

None of this is fixed, and fixing it would mean moving CC 7 off MASTER or
renumbering every channel-16 address, which breaks every controller mapping
anyone has already made against this firmware. The pages exist precisely so
that the correct answer did not have to come at that price.

### What happens to an unmapped CC

`fm1_drone_midi_cc` (`fm1_drone_c.cc`) reads `g_cc.global[cc]`, finds 0, and
**returns 0 silently**. `drone.c` ignores the return value and sets
`midi_dirty = 1` regardless, so an unmapped CC costs a screen repaint and
changes nothing. There is no error, no NAK, and no way for a host to discover
by probing that a CC does nothing.

On the pages this is now a much smaller surface: only the ten reserved numbers
and the 46 unassigned slots on page 3 return 0. On channel 16 a plugin that
assumes "CC written ⇒ value changed" is still wrong 199 times out of 308.

Channel 4 and channels 8–15 return 0 at the channel test and do nothing at all.

## 3. SysEx coverage: FM-Bridge

`firmware/firmware/src/bridge.c`. Frame is `F0 7D 4D 31 <cmd> pack7(body) F7`,
proto 1.

| Command | Reply | What it does |
|---|---|---|
| `01` HELLO | `41` INFO | proto, `PATCH_MAGIC`, `NV`, `NPARAM`, `NGPARAM` (16-bit), `sizeof(patch_t)` (16-bit), features, block count |
| `02` DUMP | `42` DATA × 7, `43` END | the whole 687-byte patch, taken fresh via `patch_store`, CRC16 at the end |
| `03`/`04`/`05` LOAD | `44` ACK | staged whole, CRC-checked, magic-checked, then `patch_apply` — nothing is applied until the image checks |
| `06` SUBSCRIBE | `44` ACK, then `45` CHANGE | 25 ms poll, byte-run deltas over the patch image, ≤ 96 delta bytes per frame |
| `07` TELEMETRY | `46` TELE | the instrument's own counters, rev 6 |
| `08` PIPE / `09` SAVE | `44` ACK | throw the FX pipeline; write the patch to flash now |
| `0A` DESCRIBE | `47` DESC × N, `43` END | the parameter descriptors — §3.1 |
| `0B` PARAM_GET | `48` PARAM | one value, by `(block, instance, control)` |
| `0C` PARAM_SET | `48` PARAM | one value written, answered with what it holds **after clamping** |

Unknown commands are ignored (`default: break`), so a plugin probing for more
gets silence — which is why INFO's new feature byte exists: it is how a host
tells a device that has `0A`–`0C` from one that will not answer them.

### 3.1 The parameter address, and the descriptor dump

**All three of these were open and all three are now closed.** The addressing
argument is §4 and is not repeated here; this is the wire.

`(block, instance, control)`, three bytes. The block ids are a declared enum
in `dsp/engine/fm1_blocks.h` (MIT, shared with the test), appended to and
never renumbered:

| id | block | instances | controls | parameters | addressing |
|---|---|---|---|---|---|
| 0 | `VOICE` | 3 | 31 | 93 | `instance` = voice |
| 1 | `EQ` | 9 | 5 | 45 | `instance` = voice × 3 + band |
| 2 | `OUT` | 12 | 2 | 24 | `instance` = voice × 4 + cable |
| 3 | `SL` | 6 | 4 | 24 | `instance` = voice × 2 + slot |
| 4 | `GLOBAL` | 1 | 4 | 4 | MASTER, SPREAD, HAAS, OUT GAIN |
| 5 | `FX` | 4 | 25 | 100 | |
| 6 | `LFO` | 4 | 8 | 32 | |
| 7 | `EN` | 4 | 9 | 36 | |
| 8 | `MIX` | 4 | 2 | 8 | |
| 9 | `MD` | 32 | 4 | 128 | |

**494 exactly, with no gaps and no duplicates.** The four voice blocks are
voice-major (`instance = voice × per + sub`, and `per` is reported per block);
the six global ones are indexed directly. `VOICE` and `GLOBAL` are the two
blocks whose members are scattered through their table rather than strided, so
they carry an explicit map written in `P_*` / `G_*` **symbols** — which is what
makes a renumbering of the flat table move no control index.

Frames:

```
0A DESCRIBE  []            every block
             [blk]         one block, every instance
             [blk, inst]   one instance of one block
  -> 47 DESC seq, n, bytes ...        the record stream, BR_CHUNK a frame
     43 END  crc16                    over the concatenated stream

0B PARAM_GET  blk, inst, ctl          -> 48 PARAM blk, inst, ctl, value
0C PARAM_SET  blk, inst, ctl, value   -> 48 PARAM blk, inst, ctl, value
44 ACK  BR_E_ADDR (6)                 the triple names no parameter
```

The record stream is `TAG, LEN, payload` with every name length-prefixed, so a
host skips both a record type it has never heard of and a field appended after
a name it does know — the same append-only rule the telemetry frame follows:

```
01 BLOCK  id, flags, per, ninst, nctl, namelen, name...
02 CTRL   id, inst, ctl, max, def, kind, cflags, off16, namelen, name...
03 FIELD  off16, len16, namelen, name...
```

**One CTRL record per parameter, not per (block, control)**, because the tables
leave no choice: the names differ per instance (`EQ1 FREQ` / `EQ2 FREQ`), the
defaults differ per instance (the three EQ bands default to 36, 72 and 96;
`OUT1` defaults to DEST OUT and the other three cables to unplugged), and the
FX slot labels are not constants at all. Every name is the instrument's own —
`FM1_PDEF`, `FM1_GDEF`, `FM1_FX_PN`, pointed at, never copied into a new array.

### The byte each triple names, and the image's own shape

A host's model of this instrument is the 687-byte patch image: DUMP returns
it, LOAD takes it, and `45` CHANGE reports movement as **offsets into it**. A
descriptor that named a control and could not say which byte it is would send
the host back to deriving the mapping from `fm1_blocks.h` — a mirrored
constant, which is precisely what the triple exists to delete. So:

- every CTRL record carries `off16`, the control's byte offset in the image,
  computed by the device from the real `patch_t`;
- six `03` FIELD records lead **every** DESCRIBE reply, narrow or whole, and
  declare the image's layout, again measured off the struct:

| field | offset | bytes |
|---|---|---|
| `magic` | 0 | 1 |
| `note` | 1 | 3 |
| `on` | 4 | 3 |
| `p` | 7 | 186 |
| `g` | 193 | 308 |
| `fine` | 501 | 186 |

That closes the other complaint in this section — *"the patch field order is
not reported either … hardcoded in every host, undeclared on the wire, and not
covered by the size check"*. It is on the wire now.

The Q8 fractions get a **stated rule rather than a second offset**, because
`fine[v][k]` mirrors `p[v][k]` exactly:

```
fine offset of a voice control = fine.off + (ctrl.off - p.off)
```

`dsp/tests/test_blocks.cc` checks all of it: that every triple's offset lands
inside the array its block belongs to, that no patch byte is claimed by two
triples, that `p[]` and `g[]` are covered end to end with none left over, and
that the mirror rule holds for all 186 voice entries.

Demonstrated on the device — SUBSCRIBE, four sets by triple, and the CHANGE
offsets resolved back through the descriptors alone:

```
  set (6,2,1)=17 -> holds 17
  set (1,4,1)=23 -> holds 23
  set (5,1,0)=4  -> holds 4
  set (0,2,23)=77 -> holds 77
  CHANGE byte  92 -> (EQ,4,1) EQ2 FREQ      = 23
  CHANGE byte 169 -> (VOICE,2,23) LEVEL     = 77
  CHANGE byte 221 -> (FX,1,0) FX2 TYPE      = 4
  CHANGE byte 313 -> (LFO,2,1) LFO3 AMOUNT  = 17
```

`fm1_bridge.py`'s `watch` is built on exactly that map now, so the live path
no longer parses `fm1_params.h` to name anything.

**Dynamic names.** `fm1_fx_pname(type, slot, room)` is the panel's own answer
and it moves with the channel: slot 2 is `DECAY` on a reverb, `FEEDBK` on a
delay and `BITS` on a crusher, and on a reverb the ROOM decides two more —
`DAMP` is pinned in SHIMMER, `SHIMMR` means nothing anywhere else. Those
records carry `BR_CF_DYNAMIC`, and `----` ones also carry `BR_CF_INERT`. The
**kind** is dynamic with them, from `FM1_FX_PKIND` rather than `FM1_GDEF`'s
placeholder `K_NUM`, so a host prints a reverb's decay in seconds and a
crusher's rate in hertz exactly as the instrument does. A descriptor is
therefore a *snapshot*, and the host is told which 64 of the 494 records are:
when an FX channel's TYPE moves — which a subscribed host already sees as a
CHANGE byte — it re-reads that one block with `DESCRIBE FX <channel>`, 25
records rather than 494.

A set takes the same path a CC takes: the target is set, a bit is marked, and
Render lands the value at the top of the next block. No `patch_apply`, no
`fm1_drone_snap_params()`, no `apply_gates()`. It sets `midi_dirty`, not
`patch_dirty`, for the same reason `fm1_drone_midi_cc` does — a DAW moving a
fader does not make the instrument owe flash a write, and **nothing added here
can provoke a save**.

`PATCH_MAGIC` did not move and could not: this addresses the same bytes, it
does not restate them. `BR_PROTO` did not move either — nothing about the
original surface changed, and bumping it would make a host that checks
`proto == 1` refuse a device it can still talk to. The capability is announced
by INFO byte 8 instead.

Measured on the device: a whole-instrument DESCRIBE is **9,371 record bytes
over 84 DESC frames, 0.15 s**. One FX channel — the refresh a TYPE change
costs — is **521 bytes over 5 frames**. The whole `FX` block is 1,885 bytes
over 17; `MD`, the largest, is 2,341 over 21. Nothing of this is in the live
path: it is read once when a plugin opens, and per channel when a TYPE moves.

~~**The patch field order is not reported either.**~~ **Closed.** It used to
read: *INFO gives enough to compute the offsets of `p[]`, `g[]` and `fine[]`
provided the host already knows the order `magic, note[], on[], p[], g[],
fine[]`. That order is hardcoded in every host, undeclared on the wire, and
not covered by the size check — a reordering that kept the size would pass
`BR_E_SIZE` and land every byte in the wrong parameter.* The `03` FIELD
records now declare it, measured off the struct, and `fm1_bridge.py describe`
refuses a layout whose fields do not add up to INFO's size.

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

**Implemented.** `fm1_params.h` (`FM1_CC_PAGE_*`, `fm1_cc_page_global`),
dispatched in `fm1_drone_c.cc`'s `fm1_drone_midi_cc`, asserted end to end by
`dsp/tests/test_ccmap.cc`. The reasoning is kept below because it is the
argument for *three* pages rather than two, which is not obvious from the
code. No stored byte changed, so `PATCH_MAGIC` did not move.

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

**Implemented.** `dsp/engine/fm1_blocks.h` declares the block enum and
resolves a triple; `bridge.c` carries `0A` DESCRIBE, `0B` PARAM_GET and `0C`
PARAM_SET (§3.1); `dsp/tests/test_blocks.cc` asserts the mapping is a
bijection onto all 494. No stored byte changed, so `PATCH_MAGIC` did not move.
The reasoning is kept below because it is the argument for the triple rather
than the flat index, and a future reader will need it the next time a stride
is about to change.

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

Concretely, the recommendation — and what was built:

- Wire address: `(block_id, instance, control)` as three bytes, where
  `block_id` is a *stable enum declared in the protocol*, not an index into
  anything. `VOICE, FX, LFO, EN, MIX, MD, GLOBAL` plus the voice sub-blocks
  `EQ, OUT, SL`. **Done**, ten blocks, §3.1.
- The descriptor dump reports, per block: id, name, instance count, control
  count, and then per control its name, max, default and `kind`. The host
  builds its own flat index from that and never hardcodes one. **Done** — one
  control record per *parameter* rather than per (block, control), because
  names, defaults and FX labels all vary by instance; §3.1 gives the three
  reasons.
- Keep the flat index on the wire only inside the patch image, where it is a
  byte offset and the CRC and magic already guard it. **Unchanged.**

### What makes the triple stay true

A declared enum is a promise, and a promise with nothing enforcing it is how
the flat index got here. Three mechanisms, in increasing order of how much
they can prove:

1. **The control indices are written as symbols, not numbers.** The strided
   blocks take their control count from `G_FX_STRIDE`, `G_LFO_STRIDE` and the
   rest, and resolve with the same `G_FX(n, j)` macros the engine uses. The
   two scattered blocks — `VOICE` and `GLOBAL` — carry an explicit map of
   `P_*` / `G_*` symbols. Renumber the tables and nothing in here moves.

2. **The blocks must TILE their tables, asserted at compile time.**
   `fm1_blocks.h` ends with

   ```c
   typedef char fm1_voice_blocks_tile_the_voice_table[
       FM1_VOICE_NCTL + FM1_EQ_NBAND * P_EQ_STRIDE
       + FM1_NODE_OUTS * P_OUT_STRIDE + FM1_SLOTS * P_SL_STRIDE
       == NPARAM ? 1 : -1];
   ```

   and the same for the globals, plus `G_FX_P1 + FM1_FX_NPARM == G_FX_STRIDE`.
   A stride that grows is *meant* to pass — the FX block simply gains a
   control and every index already issued still means what it meant — and
   what the assert proves is that nothing else silently absorbed the change.
   A parameter appended with no address does **not** pass. Verified by doing
   it: appending one global to `FM1_GDEF` gives

   ```
   fm1_blocks.h:224: error: size '-1' of array
       'fm1_global_blocks_tile_the_global_table' is negative
   ```

   and bumping `FM1_FX_NPARM` from 16 to 17 without the stride gives the same
   from `fm1_fx_stride_holds_its_slots`.

3. **The bijection, which no constant expression can reach.** A map with the
   right *number* of entries and the wrong entries in it passes every assert
   above, so `dsp/tests/test_blocks.cc` walks all 494 triples, marks the flat
   index each one resolves to, and fails if any parameter has no triple or
   two. It then drives every triple through the real `fm1_drone_set_param` /
   `set_global`, reads it back through the real getters, checks the clamp at
   255 and checks that **exactly one** of the 494 moved. Proved red first: a
   `FM1_VOICE_MAP` with `P_MONO` replaced by a second `P_LEVEL` keeps the
   count at 31, passes every static assert, and the test says

   ```
   no parameter is left without a triple                    FAIL
      voice 0 parameter 40 (MONO) has no triple
   no parameter answers to two triples                      FAIL
      voice 0 parameter 38 (LEVEL) answers to 2 triples
   ```

The same test replays the four historical FX strides and shows the flat index
of FX4 MIX at **48, 54, 63, 87** while the triple `(FX, 3, 9)` is the same
three bytes at every one of them. That is the claim, measured rather than
asserted in prose.

On the host side, `fm1_bridge.py describe` checks the enumeration from the
other end: that the block table's own `sum(ninst × nctl)` matches INFO's
`voices × params + globals`, that exactly that many control records arrive,
and that every triple in them is distinct.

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

- **The block ids, and a control's index within its block.** `(FX, 0, P1)` is
  the one address in this protocol that is *designed* to outlive a table
  change, and §4's assertions are what keep that true. This is what a VST3
  parameter ID should be built from.

### Shifting — never compile in

- **Every flat index in `FM1_PDEF` / `FM1_GDEF`.** A stride change renumbers
  everything above it. This has happened four times. Use the triple.
- **`sizeof(patch_t)` = 687** and every offset into it. The bridge's size
  check rejects a mismatch, which is the good failure — but the plugin must
  take its offsets from the device: `03` FIELD for the image's layout and
  CTRL's `off16` for each control, never from `NV`/`NPARAM`/`NGPARAM`
  arithmetic and never from a constant.
- **Every auto-assigned CC number, and every page address.** Inserting one
  parameter anywhere before the end of a table shifts every auto CC above it
  by one. All 58 non-pinned voice CCs and all 108 non-pinned channel-16 CCs
  are positional — and so is every page address, since `idx / 118` and
  `idx % 118` are computed from the same flat index. The pages make everything
  *reachable*; they do not make anything *stable*. That is what §4's
  (block, instance, control) address and the descriptor dump are for.
- **Which globals are CC-reachable on channel 16.** The boundary is fixed at
  index 108; the *parameter* sitting there is not. Add one FX slot and
  `LFO1 ENERGY` falls off channel 16's reachable set with no compile error, no
  runtime error and no notification to a subscribed host. (On the pages this
  cannot happen quietly: there are 46 spare addresses and the overflow is a
  compile error, `fm1_cc_pages_cover_the_globals`.)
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

1. ~~A **descriptor dump** over SysEx, built from `FM1_PDEF`/`FM1_GDEF`.~~
   **Done.** `0A` DESCRIBE, §3.1. One record per parameter, keyed by triple,
   with the FX slot labels resolved from each channel's loaded TYPE.
2. ~~A **single-parameter set and get** over SysEx, addressed as
   (block, instance, control).~~ **Done.** `0B` / `0C`, §3.1. The set takes a
   CC's path, not `patch_apply`'s, and answers with the clamped value.
3. ~~**CC paging across channels 5–7** so live control reaches all 494
   parameters.~~ **Done.** §2 and §4; `dsp/tests/test_ccmap.cc` asserts it.
4. ~~Move the global auto-assignment off CC 32 and 120–127, or accept that a
   DAW's transport-stop writes FX4 and LFO1.~~ **Done on the pages, and
   consciously *not* done on channel 16** — see "the channel-16 caveat" in §2.
   A host should automate on channels 5–7.
5. A **global `fine[]` block** in `patch_t`, or an explicit decision that
   global sub-step resolution is panel-only — and `HasFineGlobal` bounded so
   it stops claiming it for 22 enum parameters. *Open.* Note the pages make
   this more visible, not less: all 308 globals are now host-writable at 7
   bits and the Q8 fraction still has no route off the device.
