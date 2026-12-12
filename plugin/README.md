<!-- SPDX-License-Identifier: GPL-3.0-only -->

# MD-One Bridge

A VST3 and a standalone that talk to an M-VAVE FM-1 running this repository's
firmware, over the USB MIDI SysEx bridge in `firmware/firmware/src/bridge.c`.

It does six things:

* **a real interface** — knobs, sliders, drop-downs and switches, clustered
  into tabs that mirror the instrument's own menus. See
  [The interface](#the-interface),
* **all 494 parameters, automatable** — enumerated from the device's own
  descriptors and addressed by `(block, instance, control)`, never by position
  in a walk. See [Parameters](#parameters),
* **keeps the patch with the project** — the 687-byte image goes into the DAW's
  session file and comes back out of it,
* **a librarian** — name, store, browse and recall patches on disk, beyond the
  one the instrument's flash holds,
* **a live telemetry view** — load, peak, late blocks, MIDI gaps over a
  millisecond and the breadcrumbs that say what the main loop was doing,
* **keeps up with the panel** — `45 CHANGE` deltas move both a mirror of the
  patch and the host's parameters as you turn things on the instrument,
  without ever writing back.

## Audio is not this plugin's job

The FM-1 is class-compliant USB audio. Its output arrives in the DAW as an
ordinary input and you route it like any other. `processBlock` passes its
buffer through untouched. A VST3 cannot capture from an arbitrary USB device
and this one does not try — put the plugin on the track that is already
carrying the FM-1's input and it has something to sit on.

## Building

CMake, MSVC, and JUCE pulled in at configure time. JUCE is **never vendored
into this repository**; `.gitignore` keeps `plugin/build/` out of git.

On the machine this was written on, `cmake` is not on PATH:

```
set CM="C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

%CM% -S plugin -B plugin/build -G "Visual Studio 17 2022" -A x64
%CM% --build plugin/build --config Release
```

JUCE 8.0.15 is cloned by `FetchContent` on the first configure; it is a large
download. To reuse a checkout you already have:

```
%CM% -S plugin -B plugin/build -G "Visual Studio 17 2022" -A x64 -DFM1_JUCE_PATH=C:/path/to/JUCE
```

What comes out:

```
plugin/build/MDOneBridge_artefacts/Release/VST3/MD-One Bridge.vst3
plugin/build/MDOneBridge_artefacts/Release/Standalone/MD-One Bridge.exe
```

The VST3 is **also copied to the system folder** by the build
(`COPY_PLUGIN_AFTER_BUILD`), because for five weeks it was not: the DAW went
on loading a 2026-10-31 binary while eight commits' worth of fixes sat in
`plugin/build/` looking finished. If a DAW is holding the `.vst3`, the copy
fails and takes the build down with it — close the DAW and build again. The
standalone has no system location and is run from where it is built.

Copy the `.vst3` folder to `C:\Program Files\Common Files\VST3\` for a DAW to
find it, or point the DAW's scanner at the build tree.

## Checking it

Three programs, and they check three different things. "It configured" is not
"it built", "it built" is not "a host loaded it", and none of those is "it
talked to the instrument".

```
plugin\build\Release\mdone_protocol_selftest.exe
```

The wire format with no device and no JUCE: pack7/unpack7, the CRC, the frame,
the patch layout derived from INFO, the change parser, and a rev-6 telemetry
frame built the way `br_telemetry` builds it and pushed through the real
packing. The numbers are the same invented numbers `fm1_bridge.py bench
--selftest` uses, so the two decoders are checked against each other.

```
plugin\build\mdone_device_probe_artefacts\Release\mdone_device_probe.exe 10
```

The transport against the real instrument with no plugin around it. **Reads
only** — HELLO, DUMP, SUBSCRIBE, TELEMETRY. Prints the ports it found, the
handshake, the patch it mirrored, every change the device pushed and one
telemetry frame.

```
plugin\build\mdone_vst3_load_test_artefacts\Release\mdone_vst3_load_test.exe "plugin\build\MDOneBridge_artefacts\Release\VST3\MD-One Bridge.vst3"
```

A host, loading the built `.vst3`: scans the bundle, instantiates through the
VST3 factory, checks that all 494 parameters arrive and that every one of them
is discrete, runs 32 blocks of audio through it, opens the editor, and checks
that a real 687-byte patch with the firmware's magic comes back out of
`getStateInformation`.

```
plugin\build\mdone_automation_test_artefacts\Release\mdone_automation_test.exe
```

**This one writes to the instrument.** It backs the patch up first and restores
it byte-for-byte at the end. It drives the real `Fm1BridgeProcessor` and checks
five things, each by a path independent of the one being tested: that a host
move reaches the instrument (confirmed by a separate `DUMP`), what a dense lane
costs the instrument's own MIDI gap, that a clamp comes back and stops there,
that a real `45 CHANGE` frame reaches the host without provoking a single write
back, and that **dragging a widget in the editor moves the instrument** — it
opens the real editor, visits every tab, grabs a rotary, drags it, and confirms
the result in the patch image. Nothing here writes flash.

## What it will not do

**It never writes flash on its own.** `settings_save` erases a 4 KiB sector
with the interrupts masked and the audio stops for about 17.4 ms. The only
thing in this plugin that reaches it is the **SAVE to flash** button, behind a
confirmation, and it is the same thing SHIFT+PATCH does on the panel. Nothing
saves on edit, on close, on a timer, or on a project save.

**A patch LOAD is also a button, never automatic.** A LOAD does *not* write
flash — `br_load_end` calls `patch_apply` and nothing else — but it does
rewrite every parameter on an instrument you may be playing.

**It does not flood the port.** The protocol's per-chunk ack is the
back-pressure: the next LOAD chunk does not leave until the device has acked
the last one. Telemetry polling is floored at 250 ms, because a telemetry round
trip runs between two `midi_service` calls and widens the very MIDI gap being
measured — the frame reports its own cost as `this command`.

## Opening a project with no device connected

**The patch is restored into the plugin and is not sent to the instrument.**
`setStateInformation` puts the 687 bytes in the project slot, turns *Follow the
device* off, and raises a banner saying the patch is held. Sending it is one
button on the Device page.

There is no timer, no send-on-connect, and no preference that turns one on.
Three reasons:

* a LOAD overwrites every parameter on an instrument someone may be playing,
  and doing that because a window opened is not something anybody asked for;
* the device may be holding the newer sound, and whoever opened the project
  cannot know which of the two is wanted;
* hosts restore state at moments the user is not thinking about the instrument
  at all — plugin scans, A/B, preset switches, undo.

While *Follow the device* is on and a device is connected, the project's copy
tracks the instrument, so saving the project saves what you were hearing.
Recalling from the librarian turns it off, because a recalled patch is not what
the instrument is playing and following would throw it straight back away.

## The interface

494 controls will not fit on one screen and should not try. The instrument
already answered the question of how to cluster them: it has menus, and the
owner knows them. So **the tabs mirror the device's menu model** from
`dsp/engine/fm1_pages.h` rather than inventing a second organisation nobody
has learned.

| device menu | plugin tab | controls | selector |
|---|---|---|---|
| EDIT | **VOICE** | 162 (54 per voice) | voice 1–3 |
| ENV | **ENV** | 24 (8 per voice) | voice 1–3 |
| LFO | **MOD** | 68 | per group: LFO 1–4, EN 1–4 |
| MOD | **MATRIX** | 128 | — (a 32-row table) |
| FX | **FX** | 100 (25 per channel) | FX 1–4 |
| MIX | **MIX** | 10 | — (all four channels at once) |
| GLO | **GLOBAL** | 2 | — |

Groups inside a tab are the device's **pages**, in the device's order, so
somebody who knows the instrument finds things where they expect them: VOICE
has OSC, PITCH, FILTER 1, SLOTS, FILTER 2, EQ, AMP, ROUTE. Controls are laid
out four to a row, because four is `FM1_KNOBS` — a row here is a row of the
instrument's own knobs.

Plus **All** (every parameter, searchable, with the loop counters), **Device**,
**Librarian** and **Telemetry**.

### It is described in one place

Everything about the arrangement is the `kRules` table at the top of
`src/Fm1Layout.cpp`. Moving a group to another tab, splitting one, renaming a
tab or re-clustering the lot is a line there and nothing anywhere else — which
matters, because a separate session is reworking the instrument's own menus and
this will have to follow.

A rule matches on **block name + control-index range**, which is two thirds of
the `(block, instance, control)` address the firmware guarantees stable. Keying
the layout on the published address is keying on the contract; it is not the
same as copying `FM1_PDEF`'s contents here, which would go stale the first time
a parameter was added.

**A control that matches no rule is not dropped and not guessed at** — it lands
in an `OTHER` tab under its block's name, visible and editable, and the count
is reported in the UI and by `mdone_device_probe`. A firmware that inserts a
control shows it in the wrong-ish place rather than hiding it. Against the real
instrument today: 7 tabs, **0 controls unmatched**.

Everything else is **discovered, never declared**. That an EQ band belongs to a
voice comes from the block record's voice-major flag and its `per` count; that
the FX tab needs one channel selector shared by both its groups comes from both
groups being drawn from one multi-instance block.

### What you can grab

| | |
|---|---|
| **rotary + typable box** | anything with a real sweep (`max > 24`) |
| **horizontal slider** | the matrix AMOUNT, so depths compare down the column |
| **drop-down** | anything with ≤ 24 reachable values, and anything with labels |
| **switch** | the 16 two-value controls |

**Typing works everywhere.** Every rotary and slider carries an *editable*
value box, and it parses through the parameter's own `getValueForText`, so what
you can type is exactly what the parameter accepts — including `on`/`off` for a
switch. Double-click returns a control to the device's own default.

The widget is chosen from the device's numbers with no table of parameter
meanings anywhere: labels present → drop-down (labels prove it is an
enumeration), `max == 1` → switch, `max <= 24` → drop-down, otherwise a rotary.
The `24` is the only number in the layout file that is not the device's; it
sits above every selector this firmware has (the widest is `FX TYPE` and
`OUT TO` at ten) and below every sweepable range (the narrowest is `DETUNE` at
a hundred and one). A rule may override it — the matrix does, because `TARGET`
has 140 members and the range alone would have made it a knob.

Every widget is bound with a JUCE **parameter attachment**, so a drag goes
through `setValueNotifyingHost` — the same door host automation comes through,
and the same door the coalescing, the back-pressure and the echo suppression
are already behind. The host's automation lane and the widget cannot disagree.

### Enumerations and their labels

The firmware now sends them, and the plugin reads them. A `BR_D_ESET` record
carries a **label set** — set id, flags, member count, a starting index and as
many length-prefixed names as fit — and each `CTRL` record names the set it
draws from in a byte **appended after its name**. Sets arrive in as many
records as they take and are reassembled **by index**, not by arrival order.

Against the instrument today: **17 sets, 184 of the 494 controls labelled**.

| | |
|---|---|
| `V1 SHAPE` | `CSAW, MORPH, SAW SQUARE, SINE TRIANGLE, BUZZ, …` — 48 Braids waveforms |
| `MD1 TARGET` | `---, V1 PITCH, V1 TIMBRE, V1 COLOR, V1 LEVEL, V1 F1CUT, …` — 140 members |
| `MD1 SOURCE` | `---, LFO1, LFO2, LFO3, LFO4, DRIFT, …` |
| `V1 EQ1 MODE` | `SHELF` / `HIGHPASS` |

A labelled control becomes a drop-down **whatever its range** — labels prove it
is an enumeration where a range cannot — so `SHAPE` stopped being a 48-detent
knob the moment the labels arrived, with no edit here. The one exception is a
two-value control, which stays a **switch** and shows the device's word for
whichever position it is in: a bare checkbox would be unreadable for an EQ band
whose two positions are called `SHELF` and `HIGHPASS`.

Sets are keyed by set, not copied per control: 32 matrix slots naming the same
140 targets is one list on the wire, joined to all 32 here.

**A set can be dynamic.** 64 of the target map's 140 members name an FX slot and
follow that channel's loaded TYPE, so the device flags that set `BR_EF_DYNAMIC`.
When a TYPE moves, the plugin re-walks the FX instance **and** every other block
that draws on a dynamic set — found by asking the directory, so this host never
has to know what `MODTGT` is. A drop-down's items are filled when it is built,
so a set that really changed rebuilds those widgets rather than just relabelling
them; a re-read that finds the same words changes nothing and tells the host
nothing.

**Absent labels degrade to the integer.** A firmware from before label sets ends
its `CTRL` record after the name, which reads as "no set" rather than as a parse
failure, and every enumeration shows its number. That path is covered by the
selftest.

`INFO` also grew a **descriptor revision** — a digest of every byte a host could
cache, computed by the firmware from the real emitters. The profile cache
compares it, so a cache can be proved current without a walk; a firmware that
sends none falls back to comparing the shape.

### The matrix

32 slots × 4 is a table, not a wall of 128 knobs: one row per slot, source and
target side by side so a routing reads left to right the way it is spoken, the
curve next to them and the amount as a bar you can compare down the column. The
rows scroll; the slot number is pinned at the left.

### What the first run looks like

A host asks a plugin for its parameters **once**, when it creates it, so a set
learned afterwards cannot be handed over until next time. On a machine with no
cached profile the plugin therefore has nothing to show — and an empty window
reads as a broken plugin.

So instead of an empty window there is one page that says so: what is
happening, whether the instrument is reachable, a button to read the parameters
now, and — once the walk has succeeded and been cached — *"close and reopen
this plugin and all 494 controls will be here."* It is paid once.

### What it costs the instrument

A hand dragging a knob generates the same storm automation does, and it goes
down the same path: the attachment sets an atomic dirty bit, and only the
latest value per parameter is ever sent.

Measured on the instrument — one rotary dragged for six seconds at a rate no
mouse could match, telemetry window cleared first, figures read from the
device's own counters:

| | |
|---|---|
| widget moves | 843 in 6 s |
| `PARAM_SET` frames | **207** — 75 % coalesced away |
| **worst MIDI gap** | **2.240 ms** |
| late audio blocks | **0** in 1 237 |
| gaps over 1 ms | **0** |
| dropped / held (NAKed) | **0 / 0** |
| worst repaint | 7.3 ms |

For comparison, an eight-parameter automation sweep at 315 frames/s in the same
run reported a **3.006 ms** gap. Both are dominated by the instrument's own
redraw: `br_param` sets `midi_dirty`, so **the instrument repaints on every
parameter a host writes**, and a repaint is 7–17 ms of blocking SPI depending
on what is on the screen. Runs where the gap reached 11 ms were runs where the
repaint did. That is the ceiling on write throughput, and it is on the device's
side of the cable.

A stale-echo guard was needed to get there. The device scans for changes every
25 ms, so while a knob is being dragged its reports are always a little behind:
by the time `30` arrives the hand is at `35`. Writing `30` into the parameter
would drag the knob backwards under the user's finger. A parameter with its
dirty bit still set is one the host has moved on from, so the device's opinion
is older by construction and is not applied to the widget — `deviceValue` still
takes it, so nothing is lost and the pump still sends `35`. Before the guard a
six-second drag suppressed 35 echoes and sent 104 frames; after it, 1 and 207.

### Where the device's menus did not suit a plugin

Feedback for whoever reworks the instrument's UI:

* **`LFO` is not an LFO menu.** It holds the four LFOs *and* the four
  modulation envelopes — it is the MODULATORS menu, named after half its
  contents. The plugin calls that tab `MOD`.
* **…which collides with the menu actually called `MOD`**, which is the
  modulation matrix. Two menus, one obvious name, and the one that gets it is
  the one it fits worse. `MOD` → `MATRIX`, `LFO` → `MOD`, would read better on
  both the device and here.
* **`HOME` really is empty.** `FM1_PG_HOME` is four `PG_NONE` knobs and a
  default body — it maps to nothing at all in a plugin. The owner's instinct is
  supported by the page table.
* **`GLO` maps to a nearly-empty tab** (2 controls: `SPREAD`, `HAAS` — `MASTER`
  and `OUT GAIN` sit on MIX/SUM where the device's own comment says they
  belong). It has room to absorb something.
* **SELECT and banks are four-knob workarounds, and a plugin has no such
  constraint.** "One EQ page, three bands, SELECT between them" and "one FX
  page, four banks of four" both collapse to a single group here — all three
  bands, all sixteen slots, visible at once. The *Subject* idea survives only
  where there is genuinely too much to show (voice, FX channel, LFO number);
  below that it is machinery the plugin does not need. Worth knowing before
  investing further in it on the device's side.
* **`MASTER` is on two menus on purpose** (MIX/SUM and GLO/GLOBAL). The plugin
  mirrors that; one parameter with two widgets, kept in step by the attachment.

## Parameters

All 494 controls are published to the host. Nothing about them is written down
in this plugin: the names, ranges, defaults, kinds and byte offsets all come
from a `DESCRIBE` walk of the instrument.

### The id, and why it cannot collide or drift

A parameter is identified by its **address** — `(block, instance, control)` —
and never by its position in the walk. A host id built from walk order silently
repoints every saved automation lane the first time a table grows, which is the
whole reason the firmware's address exists.

The JUCE/VST3 parameter id is

```
"p" + six characters from 'A'..'P', one per nibble of
      (block << 16) | (instance << 8) | control, most significant first

(5, 0, 9)  ->  0x050009  ->  "pAFAAAJ"
```

That is a bijection from the triple to the string, so two addresses cannot
share a string id. The string is not what a host stores, though: JUCE turns it
into a Steinberg `ParamID` with `(uint32) juce::String::hashCode() &
0x7fffffff`, and `hashCode()` is `h = h * 31 + codepoint` — a hash with no
injectivity guarantee at all. The spelling above is chosen so that a collision
is **impossible**, not improbable:

* the string is a fixed seven characters, so the hash is exactly
  `'p' * 31^6 + Σ (65 + nibble_k) * 31^(5-k)` — there is no length variation to
  collapse two different addresses together;
* the nibble part is then a **positional numeral in base 31 with digits
  restricted to 0..15**, and any positional numeral whose digits are below its
  base is injective;
* that sum is at most `15 * (31^5 + … + 31^0) = 443 751 840`, which is below
  `2^29`, so it cannot wrap `2^32`;
* and because every difference between two sums is under `2^29`, no pair can
  differ by exactly `2^31` — the only way the `& 0x7fffffff` mask could bring
  two distinct hashes together.

So the argument is arithmetic, not luck. It is **also** checked the brute way:
`mdone_protocol_selftest` generates all **16 777 216** possible triples, hashes
each exactly as JUCE will, sorts them and looks for a duplicate — on every
build, in about half a second. `mdone_automation_test` separately asserts that
the replica of `hashCode()` used for that proof still equals the real one, so
the proof cannot drift onto the wrong function. And the processor refuses to
publish anything at all if two addresses in the actual set ever hash together:
a plugin with no parameters is a far better outcome than one with wrong ones.

### Everything is discrete

Every control on this instrument is a `uint8` that the setter clamps to the
descriptor's `max`, so every parameter is published with `max + 1` steps and
`isDiscrete() == true`. A ten-way switch has ten steps and a host cannot write
`0.37` into it; a two-value control crosses the VST3 boundary as a two-step
switch. 16 of the 494 are two-step.

The step count comes from **`max`**, not from the `kind` byte. `kind` is
carried and shown, but nothing is decided by it. Using it to pick out the
enumerations would mean mirroring the firmware's `K_*` table into this plugin,
and a mirrored table goes stale the moment a kind is inserted — after which
every kind past it is misread. `max` needs no table, is right for all 494
rather than for a remembered subset, and gives the enumerations exactly the
step count they have.

The device also sends **labels for enumeration members** now, so a host shows
`MODSRC = LFO1` rather than `MODSRC = 4`. See
[Enumerations and their labels](#enumerations-and-their-labels).

### The 64 dynamic FX labels

An FX slot's name follows the channel's loaded TYPE: slot 2 is `DECAY` on a
reverb, `FEEDBK` on a delay and `BITS` on a crusher. 64 controls carry
`BR_CF_DYNAMIC`, and 48 of them currently read `----`.

**All 64 are published anyway, including the inert ones.** An inert slot is
still a stable address, and dropping it would make the published parameter set
depend on device state — the very instability the address exists to remove. It
is named honestly rather than hidden: `FX1 S14 (unused)`.

When anything inside such an instance moves, the plugin re-walks **that
instance only** (`DESCRIBE <block> <instance>`, ~25 records), debounced at
400 ms, and merges the result. The merge **refuses** any record that moves an
offset or changes a range — only a label may move — so a rename can never
quietly repoint an automation lane. If a label really changed, the host is told
with `updateHostDisplay(… withParameterInfoChanged (true))`.

**What hosts actually do with that:**

| Host | Behaviour |
|---|---|
| Reaper, Cubase, Bitwig, Studio One | re-read the parameter titles; the new label appears |
| **Ableton Live** | **ignores it.** Live caches parameter names when the device is created, and keeps showing the old label until the plugin is reloaded |

That is why the published name leads with the block and the slot —
`FX1 S02 DECAY`. The part Live will not refresh is only the trailing label; the
part that says *which* control this is never moves, so a stale name in Live is
still unambiguous rather than misleading. The plugin's own Parameters tab
always shows the truth, because it reads the directory directly.

The re-walk is also **deferred while parameter writes are streaming**. Five
back-to-back descriptor frames sent into a stream of round trips filled the
instrument's USB TX queue, `br_desc_flush` saw the send fail, set `br_dgone`
and abandoned the walk without an `END` — observed as *"describe: the MD-One
stopped mid-walk"* in the middle of an eight-second sweep. A label can wait for
a gap; it is only a label.

### The loop, and why it cannot run away

Device `45 CHANGE` → host parameter → listener → write back to device →
`CHANGE` is a loop that would either oscillate or fight the player's hand. The
rule that stops it is one line:

> A write happens only when the host's value **differs** from the last value
> the device is known to hold.

There is no suppression flag, no generation counter and no thread-local "I am
applying an echo" state — all of which are fragile precisely because a host may
call back on a thread of its own choosing at a time of its own choosing.

* `deviceValue[i]` is the authority on what the instrument holds. It moves when
  the device says so — a `CHANGE`, a dump, or the clamped reply to our own
  write — and **never** when the host says so.
* The pump reads the parameter, compares it with `deviceValue[i]`, and returns
  without sending if they agree.

It terminates. A `CHANGE` sets `deviceValue[i] = v` and *then* sets the
parameter to `v`, so the dirty bit it raises finds host == device and sends
nothing. A host move sets host ≠ device, so exactly one write goes out; the
reply sets `deviceValue[i] = clamped` and, if the device clamped, the host is
corrected to `clamped` — after which they agree again. At most one write per
distinct host value, and none at all for an echo.

`echoesSuppressed` counts the dirty bits that found host == device, and it is
on the Parameters tab beside the write count. It is not decoration: a
device-originated change must leave `PARAM_SET` at **zero** *and*
`echoesSuppressed` **climbing**, and that is what `mdone_automation_test`
asserts against the real instrument — using a genuine `45 CHANGE` frame,
provoked the way `bridge.c` documents (a `LOAD` sets the shadow to what the
host sent, so loading a byte the setter clamps makes `br_scan` report the
correction as a real change frame, exactly as a knob would).

### Not flooding the instrument

* **Coalescing.** A host move sets an atomic dirty bit and a target value; only
  the latest value per parameter is ever sent. The VST3 wrapper already reduces
  each block to one point per parameter, and the dirty set collapses across
  blocks on top of that. Measured: **13 212 host moves over 8 s became 2 013
  `PARAM_SET` frames** — 85 % collapsed.
* **Back-pressure.** Every `PARAM_SET` is a round trip and the next one does
  not leave until the reply lands, so a host cannot outrun the instrument no
  matter what it does.
* **A budget.** At most 16 writes per bridge cycle (settable, stored with the
  project). Parameter writes are pumped *before* the telemetry poll: a fader
  under a finger has a deadline, a counter read does not.
* **A short timeout.** 150 ms, against a measured worst MIDI gap of 3 ms. A
  lost frame is retried on the next cycle rather than stalling the lane behind
  it; a duplicate write is harmless, a stalled lane is not.

Measured on the instrument — eight controls swept together for eight seconds,
telemetry window cleared first, figures read from the device's own counters:

| | |
|---|---|
| `PARAM_SET` frames | 2 013 in 8 s — **252/s** |
| **worst MIDI gap** | **3.0 ms** (idle baseline 1.9 ms; a full walk used to cost 148 ms) |
| late audio blocks | **0** in 1 608 |
| gaps over 1 ms | **0** |
| MIDI dropped / held (NAKed) | **0 / 0** |
| audio load | 25.9 % of a block |
| round trips retried | 22 (1.1 %) — and **no value was lost** |
| worst repaint | **17.3 ms** |

That last row is worth passing to whoever owns the firmware. `br_param` sets
`midi_dirty`, so **the instrument redraws on every parameter a host writes**,
and a repaint is ~17 ms of blocking SPI. That is the real ceiling on write
throughput, and it is almost certainly where the ~1 % of lost round trips are
landing.

### The parameter set has to be cached

A host asks an `AudioProcessor` for its parameters **once**, at construction,
and JUCE's VST3 wrapper builds its `ParamID` map from that answer and never
asks again. The set therefore has to exist before any device has been reached.

So the walk is cached — as the **device's own record stream, byte for byte**,
re-parsed on load by the same parser that parsed it live, rather than as a
rendered list that would be a second format to keep in step:

```
Documents/MD-One/device-profile.mdprofile
```

Beside it goes the `INFO` reply it came from, so a profile taken from different
firmware is recognised and discarded rather than used to address the wrong
bytes.

**On first run there is no cache**, so no parameters are published; the plugin
walks on connect, writes the profile, and says plainly on the Parameters tab
that it needs to be reopened. That is the honest cost of the host's contract
and it is paid once. On every later connect the cache is trusted — a walk is
cheap but not free — and only the blocks carrying dynamic labels are re-walked,
because a cache cannot be right about those.

If the device ever reports a *different* set, the Parameters tab says so and
asks for a reopen rather than half-applying it.

### Opening a project: the 494 are held too

`setStateInformation` restores the patch **and** sets `deviceValue` equal to the
restored host values, so the pump sees no disagreement and writes nothing.
Without that one line, opening a project would fire 494 `PARAM_SET`s at an
instrument nobody asked to change — the automation-shaped version of the
auto-restore this plugin refuses to do with patches.

### What the firmware still does not say

Both of the gaps named here last round have since been filled by the firmware
and are now read by this plugin: **enumeration member labels** (`BR_D_ESET`)
and a **descriptor revision** in `INFO`. Nothing is blocking.

One small thing remains. A narrow re-walk of a block that uses a dynamic label
set re-sends the whole set — the matrix target map is 140 members and about
1.4 KB — when only the 64 FX entries can have moved. A way to ask for part of a
set, or a per-set revision, would make a TYPE change cheaper. It costs a few
frames today and only when an effect type changes, so it is an optimisation
rather than a fix.

## Licence

**GPL-3.0-only.** JUCE under its free terms is GPL-3.0, so everything under
`plugin/` is GPL-3.0 — the same licence as `firmware/`.

`dsp/` is MIT and **stays MIT**. This directory depends on nothing in `dsp/`
and contributes nothing to it; the protocol constants here are mirrored from
`firmware/` (GPL-3.0) and from `tools/fm1_bridge.py` (GPL-3.0). A GPL work may
use MIT headers, but nothing GPL may flow the other way, and nothing here does.

JUCE is **not vendored**. It is fetched into `plugin/build/`, which
`.gitignore` excludes, or pointed at an existing checkout outside the tree.

## Layout

```
plugin/
  CMakeLists.txt
  src/
    Fm1Protocol.{h,cpp}            the wire format. No JUCE in it.
    Fm1Telemetry.{h,cpp}           the rev-6 frame, offsets mirrored from fm1_bridge.py.
    Fm1ParameterDirectory.{h,cpp}  the descriptor stream, the address, the id.
    Fm1Parameter.h                 one control as a host parameter. Always discrete.
    Fm1Layout.{h,cpp}              THE ONE PLACE THE TABS ARE DESCRIBED.
    Fm1Controls.h                  knob / slider / drop-down / switch + attachment.
    Fm1SynthPages.{h,cpp}          the tabs and the matrix table, drawn.
    Fm1DeviceProfile.{h,cpp}       the cached walk, and why it has to exist.
    Fm1Bridge.{h,cpp}              MIDI ports, the thread, the state machine.
    Fm1Remote.{h,cpp}              a MIDI input of its own, for a foot switch.
    Fm1Librarian.{h,cpp}           .mdpatch files on disk.
    PluginProcessor.{h,cpp}        project state, the parameters, and the loop.
    PluginEditor.{h,cpp}           Device / Parameters / Librarian / Telemetry.
  tests/
    protocol_selftest.cpp          no device, no JUCE. Carries the id proof.
    device_probe.cpp               the transport against the real instrument.
    vst3_load_test.cpp             a host, loading the built .vst3.
    automation_test.cpp            parameters AND widgets against the real instrument.
```

`.mdpatch` files are the 719 raw bytes and nothing else — byte-for-byte what
`fm1_bridge.py dump` writes and what `fm1_bridge.py load` takes, so the two
tools hand files to each other.
