# Host control: what a computer can and cannot reach

This document exists because an Overbridge-style plugin is about to be built
against an instrument whose parameter count grew by a third in one day, and
nobody had checked what a host can actually touch.

The short answer, now that §4's channel paging is implemented: **all 524
parameters are reachable over plain MIDI CC.** The 186 voice parameters sit
on channels 1–3 as they always have, and all 332 globals are addressed across
three pages on channels 5, 6 and 7. No SysEx in the live path at all.

And now that §4's second half is implemented too: **all 524 are also
*addressable* — by `(block, instance, control)`, a three-byte address that
does not move when a base or a stride does.** A CC number is positional and
always was; `G_FX_STRIDE` has gone 12 → 14 → 17 → 25 and renumbered every
page address above it each time. The triple is what a VST3 parameter ID can
safely be, and §3.1 is the wire format. The instrument now reports its own
blocks, names, ranges, defaults and display kinds, so a plugin compiles in
no index at all.

It was 295 of 498 (then; 502 now). The 199 that were unreachable included the entire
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
| `NGPARAM` (global) | 320 | `fm1_params.h`, mirrored as `FD_NGPARAM` |
| `FM1_VOICES` | 3 | `fm1_drone.h:52`, mirrored as `FD_VOICES` |
| `MD_NDEST` | 16 | per-voice matrix destinations |
| `MT_NTARGET` | 207 | matrix targets, bases 1 / 49 / 65 / 129 / 137 / 140 / 164 / 192 |

**Total parameters: 3 × 64 + 332 = 524.**

The global table decomposes as 3 singletons (MASTER, SPREAD, HAAS) + 4 × 25 FX
+ 4 × 9 LFO + 4 × 9 EN + 4 × 2 MIX + 32 × 4 MD + 1 (GAIN) = 3 + 100 + 36 + 36
+ 8 + 128 + 1 + 4 = 320 (the envelope stride is 10 now).

### Patch size

`patch_t` (`firmware/firmware/src/drone.c:338`) is all `uint8_t`, so there is
no padding:

```
magic        1
note[3]      3
on[3]        3
p[3][64]   192
g[328]     328
fine[3][64] 192
           ---
           723 bytes
```

**723, not 622.** 622 was computed from 60 voice parameters and 255
globals <!-- doc-check: history --> and was never right; it survived in prose for
months, which is why the gate now derives the figure from the code. A plugin must take the size from the bridge's INFO reply, never from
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

Three pages, 118 usable CC numbers each, 354 addresses for 312 parameters.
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
| Parameters with an address | **312 of 312** |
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
scans all 332 globals for the one that moved. No global answers to two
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
| Parameters with a CC | **109 of 312** |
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
counter runs to 19 + 312 = 331 without wrapping, and everything at or past 128
is discarded rather than folded back onto CC 0. The map is a bijection in
every table: 62 occupied voice slots for 62 voice parameters, 109 occupied
channel-16 slots for the first 109 globals, and 354 page addresses for 332
globals.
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
assumes "CC written ⇒ value changed" is still wrong 203 times out of 312.

Channel 4 and channels 8–15 return 0 at the channel test and do nothing at all.

## 3. SysEx coverage: FM-Bridge

`firmware/firmware/src/bridge.c`. Frame is `F0 7D 4D 31 <cmd> pack7(body) F7`,
proto 1.

| Command | Reply | What it does |
|---|---|---|
| `01` HELLO | `41` INFO | proto, `PATCH_MAGIC`, `NV`, `NPARAM`, `NGPARAM` (16-bit), `sizeof(patch_t)` (16-bit), features, block count, **descriptor revision (16-bit)** |
| `02` DUMP | `42` DATA × 7, `43` END | the whole 691-byte patch, taken fresh via `patch_store`, CRC16 at the end |
| `03`/`04`/`05` LOAD | `44` ACK | staged whole, CRC-checked, magic-checked, then `patch_apply` — nothing is applied until the image checks |
| `06` SUBSCRIBE | `44` ACK, then `45` CHANGE | 25 ms poll, byte-run deltas over the patch image, ≤ 96 delta bytes per frame |
| `07` TELEMETRY | `46` TELE | the instrument's own counters, rev 6 |
| `08` PIPE / `09` SAVE | `44` ACK | throw the FX pipeline; write the patch to flash now |
| `0A` DESCRIBE | `47` DESC × N, `43` END | the parameter descriptors — §3.1 |
| `0B` PARAM_GET | `48` PARAM | one value, by `(block, instance, control)` |
| `0C` PARAM_SET | `48` PARAM | one value written, answered with what it holds **after clamping** |

Unknown commands are ignored (`default: break`), so a plugin probing for more
gets silence — which is why INFO's new feature byte exists: it is how a host
tells a device that has `0A`–`0C` from one that will not answer them. Bit 1
of the same byte (`BR_FEAT_ENUM`) says the descriptor stream carries `04`
ESET label sets and that INFO bytes 10–11 are a descriptor revision; a host
that reads nine bytes and stops sees exactly what it saw before.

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

**498 exactly, with no gaps and no duplicates.** The four voice blocks are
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
02 CTRL   id, inst, ctl, max, def, kind, cflags, off16, namelen, name..., set
03 FIELD  off16, len16, namelen, name...
04 ESET   set, eflags, total, first, n, (namelen, name...) x n
```

### The enumeration member labels

**Closed.** A VST3 publishes all 524 as discrete automation targets with
`max + 1` steps and has no way to name a step, so `MODSRC`, `MODTGT`,
`MODCRV`, `LFOMODE`, `LFOPOL`, `ENTRIG`, `ONOFF`, the filter modes, the FX
types and the destinations all showed as bare integers. A modulation matrix
page full of integers is unusable.

`04` ESET carries the names, and **a `02` CTRL gains one byte after its
name** naming the set its values come from — 0 for a control that is not an
enumeration. Appended after the name is exactly the case the length prefix
exists for: a host written before this reads the name, reaches the record's
`LEN` and skips the byte. Both halves are exercised by
`fm1_bridge.py --selftest` against synthetic records, including a control
record built the old way, with no set byte, parsing back as "no set".

**A set is sent once per reply, not once per control.** Thirty-two matrix
slots share one 13-name `SOURCE` list and one 140-name `TARGET` list; twelve
voice cables and sixteen FX cables share one 10-name destination list.
Inlining the members into each control record would have put about 52 KB on
a wire whose whole walk is 9. Only the sets the reply's own controls
reference are sent, so `DESCRIBE FX 1` carries the FX type list and the
destination list and nothing else. A long set is **chunked** — a record's
`LEN` is one byte — and `first` is the member index each record starts at.

**Which kinds are enumerations** is `dsp/engine/fm1_enum.h`, MIT, shared with
`dsp/tests/test_blocks.cc` and with `ui_fmt`. The panel's thirteen
name-array lookups moved into it, so a label on the wire and a label on the
screen are now one lookup rather than two that agree today. The rule is
`max + 1` **named** members, one per value — which takes in `K_ONOFF`
through `K_MODTGT` and deliberately leaves out `K_ROOM`, `K_FXPOLE`,
`K_DMODE`, `K_BITS`, `K_SRATE` and `K_CURVE`: those are 128-step controls
that happen to print a word, and handing a host 128 labels for a reverb's
`DECAY` would be a lie about what the control is. Three of those six —
`K_BITS`, `K_SRATE` and `K_CURVE` — are 128-step *quantities* and get a
**value** set instead, below; `K_ROOM`, `K_FXPOLE` and `K_DMODE` get
neither, and `test_blocks.cc` names exactly those three so a fourth cannot
appear by accident.

**No new name table exists anywhere.** The sets point at `FM1_FMODE_NAME`,
`FM1_FXNAME`, `FM1_DESTNAME`, `FM1_LFO_MODE_NAME`, `FM1_MODSRC_NAME`,
`FM1_SLOT_NAME`, `FM1_FPOLE_NAME`, `FM1_ENVMODE_NAME`, `FM1_ENTRIG_NAME`,
`FM1_LFOPOL_NAME`, `FM1_MODCRV_NAME`, `FM1_EQ_MODE_NAME` and
`FM1_SHAPE_NAME`. The one pair that had no array — `ON` / `OFF`, spelled
inline in `ui_fmt` as a ternary — became `FM1_ONOFF_NAME` so that it too has
one spelling.

Measured on the device, 17 sets and 265 member names:

| set | members | |
|---|---|---|
| 1 ONOFF | 2 | OFF, ON |
| 2 SHAPE | 48 | CSAW, MORPH, SAW SQUARE … |
| 3 FTYPE | 5 | OFF, LOWPASS, BANDPASS, HIGHPASS, NOTCH |
| 4 FXTYPE | 10 | OFF, CHORUS, FOLD, DRIVE, WIDTH, LOWPASS, HIGHPASS, CRUSH, DELAY, REVERB |
| 5 DEST | 10 | ---, FX1–FX4, CH1–CH4, SUM |
| 6 LFOMODE | 7 | SINE, TRI, SAW, RAMP, SQR, S&H, SMOOTH |
| 7 MODSRC | 13 | ---, LFO1–4, DRIFT, VCA, EN1–4, VEL, KEY |
| 8 SLOT | 5 | OFF, DRIVE, RESO, COMB, FOLD |
| 9 POLES | 3 | 6DB, 12DB, 24DB |
| 10 ENVMODE | 3 | DRONE, ANALOG, DIGITAL |
| 11 ENTRIG | 4 | FREE, V1, V2, V3 |
| 12 LFOPOL | 3 | BI, POS, NEG |
| 13 MODCRV | 6 | LIN, EXP, LOG, S, UNI, ABS |
| 14 MODTGT | **140** | ---, V1 PITCH … MASTER, SPREAD, GAIN — **snapshot** |
| 15/16/17 EQMODE | 2 each | SHELF/HIGHPASS, PEAK/NOTCH, SHELF/LOWPASS |

184 of the 498 controls reference one. The EQ is three sets rather than one
because the three bands run different mode lists, which is what keeps the
whole EQ to one bit per band instead of a type menu.

**A set id is NOT a wire constant, deliberately.** A block id is, because a
host stores one in a project file for years. A set id is stored by nobody: it
is meaningful only inside a reply, beside the descriptor revision the same
INFO carries, and a host whose revision moved has thrown its cache away
before it could misread one. So the ids are opaque and free to be
renumbered, which deletes a "never renumber" rule from a list that would
otherwise have to grow an entry every time a kind did.

### `MODTGT`'s 140 computed names

`MT_NTARGET` is the biggest enumeration here and the only one with no array
behind it: `fm1_modtgt_decode()` owns the layout and a name is **composed** —
`V2 F1CUT`, `ALL PITCH`, `FX3 DECAY`, `MIX2 LVL`, `MASTER`.

**All 140 are enumerated, through `ui_modtgt` — the panel's own composer,
the same call the MATRIX page draws with.** The alternative was publishing
the *recipe* (the category bases, the run widths, the suffix lists) and
letting the host compose, and it is the worse one: it makes the plugin
reimplement a composer with five special cases in it — `ALL`'s prefix, a
voice slot's name taken from *that voice's* loaded `SL TYPE`, the `-P16-`
form for a slot the loaded type does not use, one-based slot numbering
against zero-based indices — and every one of those is a fresh chance for
the plugin to spell a target differently from the panel. A label that
disagrees with the panel is worse than no label. It costs about 1.5 KB, once
per reply, and only when the `MD` block is in scope.

**And it is a snapshot, flagged as one.** 64 of the 203 name an FX slot and
follow that channel's loaded `TYPE`; 12 more name a voice's insert slot and
follow its `SL TYPE`. The set carries `BR_EF_DYNAMIC` (`eflags` bit 0) —
the same contract `BR_CF_DYNAMIC` already states for the 64 FX control
records. A host re-reads `DESCRIBE MD` when a TYPE moves, which a subscribed
host already sees as a CHANGE byte; that is 128 records and three sets, not
the whole walk. Measured: `FX1 TYPE` driven through REVERB, DELAY, CHORUS and
OFF renames member 66 `FX1 ROOM` → `FX1 RATE` → `FX1 RATE` → `FX1 -P2-`,
exactly as the panel renames the slot.

**No static set can be a snapshot by accident.** `test_blocks.cc` asserts
that not one of the kinds an FX slot resolves to through `FM1_FX_PKIND` is
an enumeration, so a label set and the dynamic contract cannot collide. The
day a slot's kind becomes one, that assertion fires.

### The other half: what a position is WORTH

The label sets answer *"what is step 4 of SOURCE called"*. They do not touch
the complaint behind them, which the owner put plainly: **the interface is
0–127 almost everywhere, and `072` is the knob reading its own position
back.** A plugin that showed `F1 CUT 72` was showing the same nothing the
panel showed before `ui_fmt` learned units.

**The panel has always known.** It prints `1.2 kHz`, `540 ms`, `0.21 Hz`,
`-12 cents`. What it could not do was say so to anybody else: the maps behind
those are `fm1_lfo_mhz[]`, `fm1_crush_hz[]`, `fm1_fx_delay_tab[]` and
`fm1_rv_rt60_cs()` — generated tables in `dsp/`, which a plugin does not link
and must not copy. A mirrored table is exactly what this protocol exists to
delete, and a wrong number is worse than no number: *"540 ms" that is really
118 ms is a lie with a unit on it.*

```
05 VSET   set, flags, kind, dec, fmt, total, first, n, unitlen, unit..., value x n
```

and every `02` CTRL gains a **second** appended byte, after the label-set
one, naming the value set its numbers come from (0 = none). Same append-only
rule, one byte further on: a host written before this reads the name and the
label byte, reaches `LEN`, and stops.

**Numbers, not strings, because the numbers are exact.** Each value is a
scaled integer in a canonical unit and `dec` says how scaled —
`shown = value / 10^dec`, then `unit`. `K_HZ` ships milli-hertz with `dec` 3,
so 1,046,500 is 1046.500 Hz, and whether the host draws that `1.0 kHz` or
`1046 Hz` is a printf choice rather than data. 128 integers is fewer bytes
than 128 four-character strings *and* more use: a number can be drawn as a
curve, compared and automated. `fmt` carries the field width in bytes in its
low nibble and bit 7 for signed; values follow little-endian, two's
complement. **The width is scanned off the real table** by
`fm1_quant_width()` rather than declared, so a regenerated sweep widens its
own field instead of truncating into a plausible wrong number.

**One function, asked by both.** `dsp/engine/fm1_quant.h` is MIT and is what
`ui_fmt` now formats from — five formatters in `ui.c`, each carrying its own
knob-to-quantity map, became five calls. This is the same move the thirteen
name-array cases made when the label sets arrived, and for the same reason: a
number on the wire and a number on the panel are one lookup, not two that
agree today. `dsp/tests/test_blocks.cc` holds the claims.

**The scale is chosen so that interpolating in it is the panel's own
arithmetic**, which is why the units are not the obvious ones. Envelope times
are *micro*-milliseconds because `fm1_env_ms[]` is whole milliseconds and the
Q8 fine layer moves a reading between two of them — a host handed whole
milliseconds could not reproduce `1.133ms`. Cutoffs are milli-hertz because
the accumulator resolves 1/128 of a semitone, half a hertz at 1 kHz. Six of
the kinds carry that fine layer and their sets are flagged `FINE`
(`FM1_QF_INTERP`): between two published entries the reading moves linearly,
**in the set's own unit**, which is literally `fm1_quant_q8()`.

Measured on the device — 13 sets, 1,518 numbers, referenced by 195 of the 498
controls (a patch with a DELAY and a CRUSH loaded; a REVERB adds two more):

| set | kind | unit | steps | | 0 … mid … max |
|---|---|---|---|---|---|
| 1 | PCT | % | 128 | | 0% … 49% … 100% |
| 2 | BIP | — | 128 | FINE | −64.0 … −1.0 … 63.0 |
| 3 | CENTS | C | 101 | FINE | −50.0C … 0.0C … 50.0C |
| 4 | OCT | oct | 9 | | −4oct … 0oct … 4oct |
| 5 | HZ | Hz | 128 | FINE | 12.956Hz … 493.710Hz … 19889.344Hz |
| 6 | MS | ms | 128 | FINE | 1.000ms … 122.000ms … 32407.000ms |
| 7 | MS (HOLD) | ms | 128 | FINE | 0.000ms … 26.439ms … 7045.102ms |
| 8 | RATE | Hz | 128 | FINE | 0.010Hz … 0.434Hz … 20.000Hz |
| 9 | SRATE | Hz | 128 | | 200Hz … 2908Hz … 44100Hz |
| 10 | BITS | bit | 128 | | 2bit … 8bit … 16bit |
| 11 | DMS | ms | 128 | FINE | 10.000ms … 119.501ms … 1485.351ms |
| 12 | RVMS | ms | 128 | | 0ms … 91ms … 185ms |
| 13 | CURVE | — | 128 | | −127 … −1 … 127 |
| 14 | SLEW | % | 128 | | 0.000% … 24.608% … 100.000% |
| 15–18 | RVSEC | s | 128 | **SNAP** | one per FX channel |

**Two millisecond sets, because HOLD is not timed like the other four.**
`fm1_env_ms[]` is a *settle* time, about 4.6 time constants; HOLD is a plain
sample counter exactly **one** time constant long, and printing it from the
settle table makes the knob lie by that factor. `ui_fmt` caught that for the
VCA envelope by testing `id == P_HOLD` — a **voice** index, so it was false
for all four *modulation* envelopes' HOLD knobs, and the MENV page has been
printing their hold 4.6× too long for as long as those envelopes have
existed. The question is asked by scope and index now
(`fm1_quant_ms_ctx()`), once, for both; the panel bug fell out of the fix.
At knob 64: **28.843 ms held** against **133.000 ms** settling.

### Which of them are context-dependent

**One, and the test says so.** `test_blocks.cc` asserts that exactly one kind
carries `FM1_QF_DYNAMIC`, so a second one cannot be added without saying so.

**`K_RVSEC` — the reverb's DECAY — is a time only once you know the ROOM.**
The four rooms' loops differ by 2.7× and their RT60s by sixteen, so the same
knob is 17.8 s in ROOM and 54.9 in HALL. It is therefore **one set per FX
channel**, computed from that channel's own ROOM knob through the same
`ui_fx_room()` the FX page and the matrix target already read, and the set
carries `BR_VF_DYNAMIC` — the contract `BR_EF_DYNAMIC` and `BR_CF_DYNAMIC`
already state. Driven on the device, `DESCRIBE FX 0` with a REVERB loaded:

```
  ROOM knob  16 -> set 15 ROOM     SNAP  DECAY 0 0.56s   64 1.74s   127 17.81s
  ROOM knob  48 -> set 15 PLATE    SNAP  DECAY 0 0.84s   64 3.94s   127 41.47s
  ROOM knob  80 -> set 15 HALL     SNAP  DECAY 0 1.10s   64 5.67s   127 54.88s
  ROOM knob 120 -> set 15 SHIMMER  SNAP  DECAY 0 0.71s   64 1.86s   127  2.91s
```

**The FX slot kinds are context-dependent in a different way and were already
covered.** Whether a slot *is* a `K_DMS` or a `K_SRATE` follows the channel's
loaded TYPE, which is `BR_CF_DYNAMIC` on the control record — and the value
reference is on that record, beside the kind, so it is inside the same
snapshot. The *tables* for those kinds are constants: `fm1_crush_hz[]` does
not change when a type does. So a host re-reads `DESCRIBE FX <channel>` when
a TYPE or a ROOM moves, which it already does for the name, and it gets the
new value reference and (for a reverb) the new decay table in the same 25
records.

**Everything else is a pure function of its own knob** and may be cached
against the descriptor revision like any other part of the walk.

### The descriptor revision

**Closed.** A plugin caches the walk to disk and could not tell whether the
cache still describes the firmware in front of it. INFO's counts cannot
answer: a renamed control, a moved default, a kind that became an
enumeration or a parameter swapped for another in the same slot change none
of `NPARAM`, `NGPARAM` or `sizeof(patch_t)`, and every one of them makes a
cached profile wrong in the worst way — the wrong knob moves.

**INFO bytes 10–11 carry a 16-bit revision, and it is a digest of the walk
itself rather than a number anybody has to remember to bump.**
`br_desc_rev()` sets a flag that swaps `br_desc_put`'s frame buffer for a
CRC and then runs the *real* emitters over the whole instrument, seeded with
`BR_PROTO`, `PATCH_MAGIC`, `sizeof(patch_t)` and the block count. So the
revision is a function of every byte a host could cache: the six field
records, each block's id, flags, per, counts and name, each control's
triple, max, default, kind, flags, offset, name and set reference, and every
label set with every member name in it. There is no second declaration to
forget, which is the whole argument — **a revision that can go stale
silently is worse than none, because a host trusts it.**

What it does **not** cover is the snapshot half, and it is excluded by
construction rather than by a rule somebody has to apply: while digesting,
`br_ctrl_kind` skips the live FX lookups and a dynamic slot contributes its
*declared* name and kind plus the `BR_CF_DYNAMIC` bit, and `br_desc_eset`
emits a dynamic set's header (id, flags, member count) without its members.
Turning a knob therefore cannot move the revision — which is what makes it
safe to compute once and cache — and the records it leaves out are exactly
the ones the protocol already tells a host not to cache. Growing the target
map still moves it: `total` is in the digest.

Both halves measured on the device:

| | revision |
|---|---|
| as shipped | `072F` |
| `FX1 TYPE` driven through REVERB, DELAY, CHORUS, OFF | `072F` at every one |
| one control renamed (`SPREAD` → `SPRED`), nothing else, reflashed | **`2605`** |
| before the value sets (read off the device) | `3CC0` |
| after them, nothing else changed | **`7C62`** |

The value sets are in the digest the same way the label sets are, and the
dynamic one is excluded the same way: `br_desc_vset` emits a `BR_VF_DYNAMIC`
set's header — id, flags, kind, scale, unit, count — without its numbers, so
turning the ROOM knob cannot move the revision while a regenerated
`FM1_RV_RT60CS` still would.

**The digest reaches further than any one reply, and only here.** A reply
ships the crusher's rate table only while a CRUSH is loaded; the digest marks
it from `FM1_FX_PKIND` whatever is loaded, because a regenerated
`fm1_crush_hz[]` invalidates a cached profile whether or not the instrument
happens to have a crusher in it today. One branch in the walk's collection
pass does it, and it depends on the firmware alone.

Every count in INFO is identical across that rename — 3 voices, 62, 312, 691
bytes, 10 blocks, magic `0xE7` <!-- doc-check: history -->. The thing the counts cannot see, the
revision does.

### What the labels cost

Measured on the device, with CC flowing on channel 8 at about 500 Hz so the
MIDI gap means something (with nothing arriving it reports idle time):

| | bytes | frames | wall | worst MIDI gap |
|---|---|---|---|---|
| whole instrument, before | 9,371 | 84 | 0.152 s | 3.04–3.11 ms |
| whole instrument, after | **12,270** | **110** | **0.198 s** | **3.01–3.11 ms** |
| `FX` block, before / after | 1,885 / 2,103 | 17 / 19 | 0.031 / 0.034 s | |
| `FX 1` — the TYPE-change refresh | 524 / **667** | 5 / 6 | 0.009 / 0.012 s | |
| `MD` block — the 140 targets | 2,341 / **3,937** | 21 / 36 | 0.038 / 0.065 s | |

### What the units cost

Measured the same way, on the same instrument, either side of one flash —
and with the idle floor taken first, because a gap figure is only a claim
about the walk if you know what the gap is *without* one:

| | bytes | frames | wall | worst MIDI gap |
|---|---|---|---|---|
| CC flowing, **no** DESCRIBE at all | — | — | — | 1.402 ms |
| whole instrument, before | 13,019 | 117 | 0.233 s | 3.511 ms |
| whole instrument, after | **17,561** | **157** | **0.256 s** | **2.601–2.609 ms** |
| `FX` block, before / after | 2,096 / **3,235** | 19 / 29 | 0.039 / 0.049 s | |
| `FX 1` — the TYPE-change refresh | 663 / **1,291** | 6 / 12 | 0.012 / 0.020 s | |
| `MD` block | 4,605 / **5,022** | 42 / 45 | 0.085 / 0.077 s | |

**The walk grew 35% and the worst MIDI gap did not, for the same reason it
did not last time**: `br_desc_flush` drains MIDI once per frame, so the gap
is bounded by a *single* send and not by the length of the walk. Forty more
frames is forty more drains, not a longer one — and the measurement says so
directly, because the walk adds about 1.2 ms over a 1.4 ms idle floor, which
is one frame and not 157. 0 dropped events, 0 held, 0 late audio blocks
throughout. (The 3.5 ms "before" reading was taken with a second host
active on the port; the three "after" readings are 2.601, 2.604, 2.605,
2.607 and 2.609 ms. Either way nothing grew.)

Of the 4,542 added bytes, **498 are the one value-reference byte on each
control** and the rest are the thirteen tables, each sent once: 512 for
`HZ`, 512 for `MS`, 384 each for `MS (HOLD)`, `DMS` and `SLEW`, 256 each for
`BIP`, `RATE` and `SRATE`, 202 for `CENTS`, 128 each for `PCT`, `BITS` and
`CURVE`, 9 for `OCT`, plus ~12 bytes of header per chunk. A reverb adds 128
for `RVMS` and 256 per channel for `RVSEC`.

**The flash cost is 1,928 bytes** — 227,540 → 229,468 of 581,564 — and none
of it is a table: `fm1_quant.h` reads the tables that were already linked
(`fm1_env_ms[]`, `fm1_lfo_mhz[]`, `fm1_crush_hz[]`, `fm1_fx_delay_tab[]`,
`FM1_RV_RT60CS[][]`) and the five formatters it replaced in `ui.c` went away.

The target map has since gone **140 → 203** (the modulators as destinations).
The `MODTGT` set's own cost, counted off the packer rather than measured on
the device: **13 records / 1,362 bytes → 18 records / 1,975 bytes**, so the
`MD` block is about **4,550** and the whole walk about **12,880** — up 5%.
The worst MIDI gap is unchanged by construction and for the reason below:
the cap is a *single* record, which is still 112 member bytes, and five more
records are five more drains rather than a longer one. The longest composed
name went 10 → 11 characters (`LFO1 ENERGY`), still inside `BR_NAME_MAX`.

**The walk grew 31% and the worst MIDI gap did not move**, which is the
number that was worth protecting and the reason it held: `br_desc_flush`
drains MIDI once per frame, so the gap is bounded by a *single* send and not
by the length of the walk. 26 more frames is 26 more drains, not a longer
one. 0 dropped events and 0 late audio blocks throughout.

Of the 2,899 added bytes, 498 are the one set-reference byte on each control
and the rest are the sets themselves — about 1,540 for `MODTGT` and about
1,100 for the sixteen static ones, each sent once.

**One CTRL record per parameter, not per (block, control)**, because the tables
leave no choice: the names differ per instance (`EQ1 FREQ` / `EQ2 FREQ`), the
defaults differ per instance (the three EQ bands default to 36, 72 and 96;
`OUT1` defaults to DEST OUT and the other three cables to unplugged), and the
FX slot labels are not constants at all. Every name is the instrument's own —
`FM1_PDEF`, `FM1_GDEF`, `FM1_FX_PN`, pointed at, never copied into a new array.

### The byte each triple names, and the image's own shape

A host's model of this instrument is the 691-byte patch image: DUMP returns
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
| `g` | 193 | 312 |
| `fine` | 505 | 186 |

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
therefore a *snapshot*, and the host is told which 64 of the 498 records are:
when an FX channel's TYPE moves — which a subscribed host already sees as a
CHANGE byte — it re-reads that one block with `DESCRIBE FX <channel>`, 25
records rather than 498.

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

Measured on the device: a whole-instrument DESCRIBE is **17,561 record bytes
over 157 DESC frames, 0.26 s** with the label sets *and* the value sets in
it — 13,019 over 117 before the value sets, 9,371 over 84 before either (see
"What the labels cost" and "What the units cost" below). One FX channel —
the refresh a TYPE or ROOM change costs — is **1,291 bytes over 12 frames**.
The whole `FX` block is 3,235 bytes over 29; `MD`, which carries the
207-member target list, is 5,022 over 45. Nothing of this is in the live
path: it is read once when a plugin opens, and per channel when a TYPE or a
ROOM moves.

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
- Globals: 312 ÷ 118 = 2.6, so **three pages**, 354 addresses for 312
  parameters. Put them on channels 5, 6, 7.
- Channel 16 stays exactly as it is — its pinned GM numbers are what make a
  generic controller useful out of the box — and is understood as a *legacy*
  page that happens to duplicate the first 109 globals.

**Seven of sixteen channels, 8–15 still free.** That reaches every one of the
498 parameters over plain CC, which every DAW automates natively, with no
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
bijection onto all 524. No stored byte changed, so `PATCH_MAGIC` did not move.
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

**All but 4 of the 332 globals live in a strided block; only 4 are singletons.** The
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
   above, so `dsp/tests/test_blocks.cc` walks all 524 triples, marks the flat
   index each one resolves to, and fails if any parameter has no triple or
   two. It then drives every triple through the real `fm1_drone_set_param` /
   `set_global`, reads it back through the real getters, checks the clamp at
   255 and checks that **exactly one** of the 498 moved. Proved red first: a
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
- **`sizeof(patch_t)` = 691** and every offset into it. The bridge's size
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
  `MT_NTARGET` 60 → 112 → 140 — all in one day), and then **140 → 203**
  when the modulators themselves became destinations. That last one is
  APPENDED and the bases above it did not move: `MT_LBASE` 140 (LFO1..4 ×
  RATE/AMT/PHASE/JIT/ENERGY), `MT_EBASE` 160 (EN1..4 × ATK/HOLD/DEC/SUS/
  REL/ACRV/RCRV), `MT_CBASE` 188 (VCA1..3 × ATK/HOLD/DEC/SUS/REL). A stored
  TARGET byte written before it still names what it named, which is why
  there is no `PATCH_MAGIC` bump with it. A matrix TARGET byte is
  arithmetic, never a table lookup — and a plugin no longer has to do that
  arithmetic at all: **label set 14 names all 203 of them**, composed by the
  device through `ui_modtgt`, the panel's own composer. Do not reimplement
  the decode; read the set. It is a snapshot (`BR_EF_DYNAMIC`), so re-read
  `DESCRIBE MD` when an FX or slot TYPE moves.
- **`FM1_FX_PN` / `FM1_FX_PKIND` labels**, which depend on the channel's
  current TYPE. An FX slot has no fixed name; a plugin showing "FX1 P7" must
  re-read the label whenever TYPE changes.
- **The label set ids themselves.** They are device-assigned and opaque, and
  are valid only beside the descriptor revision INFO reports in the same
  reply. Cache the two together; walk again when the revision moves.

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
3. ~~**CC paging across channels 5–7** so live control reaches all 524
   parameters.~~ **Done.** §2 and §4; `dsp/tests/test_ccmap.cc` asserts it.
4. ~~Move the global auto-assignment off CC 32 and 120–127, or accept that a
   DAW's transport-stop writes FX4 and LFO1.~~ **Done on the pages, and
   consciously *not* done on channel 16** — see "the channel-16 caveat" in §2.
   A host should automate on channels 5–7.
5. ~~**Enumeration member labels**, so a host shows `SOURCE = LFO1` rather
   than `SOURCE = 4`.~~ **Done.** `04` ESET plus one appended byte on each
   `02` CTRL, §3.1. 17 sets, 265 names, all of them the instrument's own,
   including the matrix's 140 composed targets.
6. ~~A **descriptor-set revision**, so a cached profile can be validated
   without walking the instrument.~~ **Done.** INFO bytes 10–11, a digest of
   the walk itself rather than a constant that can go stale, §3.1.
7. A **global `fine[]` block** in `patch_t`, or an explicit decision that
   global sub-step resolution is panel-only — and `HasFineGlobal` bounded so
   it stops claiming it for 22 enum parameters. *Open.* Note the pages make
   this more visible, not less: all 332 globals are now host-writable at 7
   bits and the Q8 fraction still has no route off the device.
