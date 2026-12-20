# The bridge protocol

**Status: implemented and running on hardware.** This is a record of what the
two ends already do, not a proposal. Where this file and the code disagree,
the code is right and this file is a bug.

The three places the protocol actually lives:

| | |
|---|---|
| `firmware/firmware/src/bridge.c` | the device. The only authority. |
| `tools/fm1_bridge.py` | the reference host, and the one used to prove the device |
| `plugin/src/Fm1Protocol.h` / `.cpp` | the plugin's host side, JUCE-free so it can be tested without a DAW |

Nothing in this document is a constant a host should hardcode. The patch
layout, its size and every parameter count come from the device's own `INFO`
reply, for the reason stated at the top of `fm1_bridge.py`: a mirrored
constant is a constant that goes stale, and the failure mode is a patch
written into the wrong parameters, which loads cleanly and simply sounds
wrong.

## The envelope

Every frame is one MIDI System Exclusive message on the device's own USB MIDI
port, `MD-One FM-1`.

```
F0  7D 4D 31  <cmd>  pack7(body)  F7
    |  |  |
    |  |  +-- '1'
    |  +----- 'M'
    +-------- the non-commercial manufacturer ID
```

`F0` and `F7` belong to the MIDI layer and are added and stripped there;
`juce::MidiMessage` and `mido` both already do this. A host must ignore any
SysEx that does not carry those three ID bytes — the M-UPGRADE updater shares
this port, and its mail is not ours.

**Packing.** The body is 8-to-7 encoded, LSB first, so no payload byte can set
bit 7 and be mistaken for a status byte. The encoder and decoder are
`ota_pack7` / `ota_unpack7` in `firmware/firmware/src/ota.c`, mirrored as
`pack7` / `unpack7` on both hosts. 112 raw bytes become 128 on the wire.

**CRC.** Poly `0x1021`, init 0 — `ota_crc16`, so both ends check the same way.
It appears in `LOAD_END` and at the end of a `DUMP`.

**Chunk.** `BR_CHUNK` is 112 bytes. A 719-byte patch is therefore seven
chunks, each acknowledged.

## Commands, host to device

| Code | Name | Body |
|---|---|---|
| `0x01` | `HELLO` | — |
| `0x02` | `DUMP` | — |
| `0x03` | `LOAD_BEGIN` | `len_lo, len_hi` and **optionally** `policy` |
| `0x04` | `LOAD_DATA` | `seq, n, data[n]` |
| `0x05` | `LOAD_END` | `crc_lo, crc_hi` |
| `0x06` | `SUBSCRIBE` | `on` (0 or 1) |
| `0x07` | `TELEMETRY` | `flags` — bit 0 zeroes the peaks after sampling |
| `0x08` | `PIPE` | `on` (0 or 1) — throws the FX rack pipeline |
| `0x09` | `SAVE` | — **writes flash.** See `FIRMWARE_SAFETY.md` |
| `0x0A` | `DESCRIBE` | nothing, or `block`, or `block, inst` |
| `0x0B` | `PARAM_GET` | `block, inst, ctl` |
| `0x0C` | `PARAM_SET` | `block, inst, ctl, value` |

## Replies, device to host

| Code | Name | Body |
|---|---|---|
| `0x41` | `INFO` | 12 bytes, below |
| `0x42` | `DATA` | `seq, total, n, data[n]` |
| `0x43` | `END` | `crc_lo, crc_hi` |
| `0x44` | `ACK` | `code` — 0 is OK |
| `0x45` | `CHANGE` | runs of `off_lo, off_hi, n, data[n]` — **unsolicited** |
| `0x46` | `TELE` | 186 bytes at rev 9 |
| `0x47` | `DESC` | `seq, len, records` |
| `0x48` | `PARAM` | one parameter's value, after clamping |
| `0x49` | `PC` | `program, channel` — **unsolicited** |

`ACK` codes, verbatim from `bridge.c`: 0 OK, 1 chunks out of order, 2 more
bytes than the patch holds, 3 the image did not check, 4 the host's idea of
`patch_t` is not ours, 5 data or end without a begin, 6 the triple names no
parameter.

### INFO

```
0      proto        1
1      magic        the patch format's own byte -- 0xEE today
2      voices
3      params       per voice
4-5    globals      little endian
6-7    bytes        sizeof(patch_t) -- 719 today
8      features     1 param address, 2 enum labels, 4 value sets
9      blocks       how many parameter blocks DESCRIBE will walk
10-11  descriptor revision
```

Bytes 8 onward were **appended**, so `len >= 8` stays the gate and an older
instrument simply reports no features. A host that reads eight bytes and stops
sees proto 1 and the original surface, which is correct for it.

The patch layout is derived from this reply, never assumed:

```
magic, note[voices], on[voices], p[voices][params], g[globals], fine[voices][params]
```

and the derived size must equal bytes 6-7. If they disagree the struct grew a
field this host does not know about, and every offset after it is wrong.

## How a host knows what to DRAW

`DESCRIBE` returns the instrument's own account of itself: blocks, controls,
and the two kinds of set a control can point at. A control is always a plain
`0..max` byte on the wire, in the patch and in every automation lane — none of
what follows changes that. All of it is *display* information.

| record | what it carries |
| --- | --- |
| `0x04` `ESET` | a **label** set — words for the values |
| `0x05` `VSET` | a **value** set — the device's own numbers, with a unit |

### The ESET flags

| bit | name | what it obliges a host to do |
| --- | --- | --- |
| `0x01` | `DYNAMIC` | the members follow what is loaded. Re-read the block when a TYPE moves; never cache across one. |
| `0x02` | `BANDED` | members are **ranges**. Each member record gains one **leading byte**, the lowest value that selects it. Find the current member by taking the last breakpoint at or below the value — *not* `names[value]`. |
| `0x04` | `CONT` | members are **one per value**, all 128. `names[value]` is correct. Draw a **knob with the member as its readout**, never a list. |

`BANDED` changes the record's *layout*, so ignoring it decodes to rubbish —
that leading byte gets read as a name length. `CONT` does not: the record is
the plain one, and a host that ignores the flag decodes every name correctly
and then draws a 128-item drop-down. That is the weaker guarantee, and it is
the honest one — there is no byte layout to hide behind, only a widget choice.

Two flags, two sizes, two different widgets, and the device says which:

- a **two-member** banded set is a switch (`SYNC`), not a two-item list
- a **wide** banded set is a drop-down (`ROOM`, four names over 128 steps)
- a **continuous** set is a knob that prints words (`SPREAD`, a fraction per
  position)

### A kind can change under a control

A control's `kind` byte is normally a property of its position. For an FX
slot it is a property of what is **loaded**, which is what `BR_CF_DYNAMIC`
on the control record announces — and since `0xEE` it can also follow a
*setting* rather than a type:

> A delay's **TIME** slot reports `K_DMS` (milliseconds) while the channel
> runs free, and `K_SYDIV` (a subdivision, thirteen bands) while `SYNC` is
> on. The byte is the same `0..127` either way; only its meaning and its
> spelling change.

A host that caches the descriptor across a `SYNC` change will draw
milliseconds over a control that is selecting note values. The `CHANGE` byte
a subscribed host already receives is the signal to re-read.

### What the revision does and does not cover

`INFO` carries a descriptor **revision**: a digest of the whole walk, taken
with the patch-dependent parts skipped so that turning a knob cannot move it.
A host may cache a descriptor for the life of a revision.

Skipped means *dynamic* parts only. Everything that comes from a compile-time
table — including every banded and continuous set's member **names** — is in
the digest, so renaming one moves the revision and no host keeps a stale word.

## The program change path

This is the part that is new, and the reason this document exists.

> **A CLIP CANNOT DO THIS. Corrected 2026-12-13.**
>
> The diagram below says "ClyphX / a clip". The clip half is wrong and was
> never tested. A Live clip *can* hold a program change — Bank/Sub-Bank/Pgm
> in the Notes box — but those fields are **not in the Live Object Model at
> all**, so nothing but a human hand can put one there. Every property of a
> real `Clip` was enumerated against a running Live to confirm it.
>
> **A note on channel 16 is the route that works from a clip**, and it is the
> primary path now: note number is the slot, velocity ≥ 64 loads now and
> below waits for the commit boundary. Verified in Live on 2026-12-13.
> See `CAPABILITIES.md` §2–3.
>
> Program change still works exactly as described below, and remains the
> right route for a hardware sequencer on the DIN chain — the firmware is
> the only thing that sees those.

**The device cannot answer a program change by itself.** It has one patch in
flash. The library lives in the plugin. So the device reports the number and
waits.

```
ClyphX / a clip      Program Change n on the MD-One port
        |
        v
    firmware         sees 0xCn, records it, br_scan sends:
        |                49 PC  [program, channel]
        v
     plugin          looks slot n up in its bank
        |            reads that patch from the librarian's folder
        v
    firmware         03 LOAD_BEGIN [len_lo, len_hi, policy]
                     04 LOAD_DATA  x7, each acknowledged
                     05 LOAD_END   [crc_lo, crc_hi]
        |
        v
    the bar line     the patch takes effect
```

A second program change arriving before the first has been answered
**replaces** it. There is no queue: the most recent number is the one the host
is asked for.

A host that does not know `0x49` ignores it, which is exactly the behaviour
every build before 2026-12-10 had — program changes did nothing at all.

### The commit policy byte

`LOAD_BEGIN`'s optional third byte says when a pushed patch takes effect:

| | |
|---|---|
| 0 | immediately |
| 1 | next beat |
| 2 | **next bar** — the default, and what the rig asked for |
| 3 | next 2 bars |
| 4 | next 4 bars |

**Its absence is not the same as 0.** Sending no byte at all is how every build
before 2026-12-10 speaks, and the device answers it the old way: `patch_apply`,
which restores notes and gates and re-strikes every voice. That is right for
"the user pressed Send" and wrong for a program change landing mid-performance.
Sending a byte — **any** of them, 0 included — declares *this is a live patch
change*, and the device applies it without touching the keyboard.

So a program change pushes 0 rather than pushing nothing, and the difference is
audible.

### The boundary needs a clock

The device counts 24 ppqn to find the bar line. **With no MIDI clock arriving
on its port it cannot know where a bar is, and every commit lands
immediately.** That is a deliberate graceful fallback, but it is silent, and it
presents as "the quantized switch does not work".

In Live, Sync must be ticked for the `MD-One FM-1` output port. It is not on by
default, and it has been lost once already, when the device's USB serial
changed and Windows enumerated it as new. `TELEMETRY` reports `xport_synced`
precisely so a host can say so out loud.

## Two traps

### 1. Unsolicited frames arrive on every receive path

`0x45 CHANGE` and `0x49 PC` are pushed by the device whenever something moves
or a program change arrives. They **interleave with command replies** — a
`PARAM_SET` is itself a change, so it pushes a delta that lands either side of
its own reply.

Every path that waits for an answer has to step over them and keep them, not
drop them: a delta thrown away is a delta the host's mirror never hears about.

Both hosts in this repository shipped this bug. The plugin handled `0x49` on
one of its three receive paths, so the idle poll — where it spends virtually
all its time — dropped every program change silently. `fm1_bridge.py` had the
same hole in `info()`, `expect_ack()`, `telemetry()` and `dump()`, and it only
surfaced once the plugin was alive on the port at the same time. Both are fixed
the same way: one funnel that sets unsolicited frames aside, called from every
path that reads.

### 2. The port takes several hosts at once, and replies are addressed to nobody

`MD-One FM-1` can be opened by the plugin and a command-line tool
simultaneously — which is useful, and is how the plugin was tested with Live
running.

But a reply carries no sender and no sequence number. If two hosts both ask for
`TELEMETRY`, **either may read the other's answer.** Observed directly:
`fm1_pc_test` reporting `last program 0` on a run that sent program 1, because
the frame it read was the plugin's, sampled a moment earlier.

Readings taken while another host is on the port are advisory. The reliable
check is a `DUMP` before and after, compared byte for byte.

## Safety

`SAVE` (`0x09`) is the only command here that writes flash. Everything else —
including every program change and every patch push — touches RAM only, and a
power cycle restores the stored patch. A set can fire thousands of program
changes without wearing the device.

See `FIRMWARE_SAFETY.md` before using `SAVE`, and before any tool is pointed at
a unit: two FM-1s are on this bench and only one of them is the target.
