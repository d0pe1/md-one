# MD-One — what to build next

A design document, not a backlog. Ranked, costed against the real budget, and
explicit about what I would cut. No code.

---


## Samples without storage: the host IS the disk

Prompted by substatica/flutter-fm1 (GPL-3.0, NOT ours -- read for ideas, no
code), which gets a USB stick into an FM-1 by putting the device in USB HOST
mode behind a splitter. Their design notes have the hard part written down:
`CON0 |= 0x25` with pull-downs and no pull-up, interrupt 9 on CON0 bit 11 at
priority 4, host endpoints 1 OUT and 2 IN with MAXP 0xFF, mass storage
matched as class 08 protocol 0x50 bulk-only, and INQUIRY / TEST UNIT READY /
REQUEST SENSE / READ CAPACITY(10) / READ(10) / WRITE(10).

THE OBVIOUS NEXT THOUGHT DOES NOT WORK. "Have the plugin present a virtual
volume over USB so you can drag a folder in" needs the PC to be a USB
*device*, and a desktop has no device controller -- host ports cannot do
gadget mode. A Pi Zero in the cable can; a Windows box cannot, and no
software fixes that.

SO SKIP MASS STORAGE. The FM-1 is already a USB device to the PC and we
already own a bidirectional bridge (`BR_*`). A granular engine does not want
a filesystem, it wants SAMPLE BLOCKS ON DEMAND: the plugin indexes a folder,
the device asks for block N of sample K, the plugin answers. Same drag-a-
folder gesture, no splitter, no gadget hardware, no FAT driver on a device
with 512 KiB, and the index lives where the CPU and the disk already are.

What it needs that we do not have: a block-request opcode and a streaming
reply path with enough depth to cover USB jitter, which is the same latency
problem the delay line already solves locally. The device-side buffer is the
design question, not the transport.

For a LATER firmware -- Nico's words, 2026-12-17: "prob cool for another
firmware, after md-one, but still cool. means i can build a grain synth".


## The control surface, counted rather than assumed

| | |
|---|---|
| encoders | 7 — KNOB1-4, ALGORITHM, PRESETS, SELECT. **All seven in use.** |
| buttons | 14 — **all fourteen in use.** `ui.c:147-158` maps every one |
| keys | **27, each with its own LED** — today a monophonic note-setter for the Subject voice |
| screen | **240×240 RGB565 — 57,600 colour pixels**, two fonts, and a six-palette colour system `gfx.c` carries that **nothing calls** (`ui.c` uses its own hardcoded constants) |
| screen's real currency | **~1,500 bytes of SPI per millisecond**, blocking the main loop — which is also the only thing draining MIDI |
| **free SHIFT+KNOB gestures** | **92** — `ks[]` is `PG_NONE` on every page of every menu |
| free matrix target bytes | **48** before the 255 wall |
| free FX slots per channel | **8** — P9-P16, already declared, CC'd and matrix-addressable |
| free **per-voice** destinations | **0** — `MD_NDEST` is 16 and `fm1_voice_dests_fit_the_ladder` asserts `MD_NDEST <= MT_FX_N` |
| off-panel | **CC pages on channels 5-7 reach all 332 globals** (`fm1_cc_page_global`, shipped), plus channels 1-3 for the voices, plus the VST3 |

**A correction worth making precisely, because it points the design somewhere.**
The silkscreen's ARP, SEQ, PLAY and REC are unused *as labels*, but the keys
underneath them are not: `BTN_ARP` is MIX, `BTN_SEQ` is MTX, `BTN_PLAY` is MUTE,
`BTN_REC` is HIT. There is **not one free button on this instrument.** That is
the whole pressure behind everything below — it is why the answer has to be the
27 keys and the 92 unassigned SHIFT+knob gestures, and not another menu.

(If a sequencer does get built, move MUTE and HIT elsewhere so PLAY and REC
mean play and record. The panel would finally say what it does, for free.)

### The owner's diagnosis is the brief

> *"our ux is a lot like navigating a Roland device... menu diving ... meanwhile
> we would even have 16 step keyboard for doubling as a sequencer + 11
> buttons... i guess that's why so many people build step sequencers on the
> thing"*

That is a diagnosis of the **interaction model**, not a request for parameters.
Nine menus, 23 pages, four knobs at a time, and a panel with nothing free on it.
Adding a tenth menu makes it worse. So the two questions this document is
actually answering are:

1. What can the instrument do that it cannot reach today?
2. **What can it stop making you navigate to?**

And one hardware fact that decides a lot: 27 keys from F3 is **exactly 16 white
keys and 11 black ones.** The instrument is a 16-step grid with eleven function
buttons attached, and it has been the whole time. `firmware/docs/MAKE-IT-YOURS.md`
already suggests it. The owner is right that this is why people build
sequencers on this box.

And one more that decides the rest: **the screen is 57,600 colour pixels and is
being used to print four numbers.** Menu diving is half a reaching problem and
half a *seeing* problem — with 32 matrix rows and 207 targets, "why is this
moving" is currently answered by navigating to the matrix and turning SELECT
thirty-two times. A display that answered it would delete that journey
entirely. See idea 2b.

Every idea below states **which surface it lives on** — PANEL, KEYS,
SHIFT-LAYER, SCREEN, CC (a MIDImix or similar), or PLUGIN. Depth is no longer
constrained by four knobs; it is constrained by *reachability*, which is a
different and easier problem.

---

## Three things about the budget

**1. The spare budget is a listening decision nobody has made.** `3V +4FX`
measures **84.3%** with the rack on core 0 and **58.3%** with it pipelined onto
core 1. The pipeline is a switch, it is off at every boot, and it costs one
block — 5.804 ms — of latency on everything.

| | discretionary cycles per frame |
|---|---|
| pipeline off (shipped default) | ≈ **816** — the 15% every `docs/dsp/` spec prices against |
| pipeline on | ≈ **2,286** |

The switch is worth roughly three times everything else here put together. The
good news for this document: **the three leading ideas cost almost no DSP at
all**, so they fit either way. It is ideas 10 and 12 that need the decision.

**2. Three shipped blocks do not do their job**, and their own specs say so. A
sound-design feature built on them inherits the fault.

- **`FX_FOLD` cannot fold** — drive tops at 1.744×, `H3 > H1` never reached,
  while `SL_FOLD` in the same instrument reaches 4.0×. (SATURATION.md)
- **`SL_RESO`'s RES is a 35 dB volume control** — −3.01 dB at RES 0 to +32.06 at
  127, because it takes the raw `v1` tap. (COMB.md gap 5)
- **The comb's tuning divide overflows 32 bits above ~172 Hz** — worst −171.1
  cents at 4435 Hz; by note 96, 44 of 48 quarter-tones are off by more than 5
  cents. (COMB.md gap 1)

The last one matters for ideas 6 and 8, both of which want the comb in tune.

**3. The screen has a budget of its own, and it is time, not pixels.** A repaint
blocks the main loop on SPI, and the main loop is the only thing draining MIDI.
The measured constant is **~1,500 bytes per millisecond**: the 240×28 keyboard
strip is 13,440 bytes and nine milliseconds; the EQ page once blit 33,600 bytes
and cost 22.4 ms *per detent of four knobs*. A block is 5.804 ms.

So every animated thing in this document states **how much area it repaints and
how often.** The two patterns that already exist are the ones to reuse:
`ui_bar` paints only the span between its old fill and its new one, and
`ui_pic_changed(sig)` rebuilds a canvas only when its subject moved. Both were
generalisations of fixes that each had to be made twice. Anything that redraws a
large area at a high rate has bitten this project before and will again.

| | bytes | ms | at | cost |
|---|---|---|---|---|
| keyboard strip, full | 13,440 | 9.0 | — | never animate this |
| one sequencer step cell (15×24) | 720 | 0.48 | — | — |
| a playhead advance (2 cells) | 1,440 | ~1.0 | 9.7 Hz @ 16ths/145 BPM | **0.9% of the loop** |
| one activity bar moving 2 px | 40 | 0.03 | 12 sources × 20 Hz | **0.6% of the loop** |
| a colour change on text already being drawn | 0 | 0 | — | **free** |

---

## The thesis

The instrument has three domains and only one arrow between them.

```
   TIME  ----?---->  CONTROL  --(32 slots × 207 targets)-->  AUDIO
                        ^                                      |
          THE HANDS ----+------?                               |
                        |                                      |
                        +--------------?-----------------------+
                        |                        |
                   TOPOLOGY (the patchbay)       +---?--->  THE EYES
                        ^-----?-----
```

The modulation matrix is excellent and complete in one direction. What does not
exist:

- **time → control**: MIDI clock arrives at `usb.c:746`, is recognised at line
  800, and is thrown away. There is no tempo anywhere in the engine.
- **hands → control**: a knob edits one parameter on one page. There is no
  control that is a *source*, which is why everything expressive lives behind
  navigation.
- **audio → control**: no signal in the instrument modulates anything.
- **control → topology**: a cable's gain is a stored byte and nothing else.
- **control → the eyes**: 57,600 colour pixels, used to print four numbers. The
  one thing a 32-slot matrix makes genuinely hard to know — *what is moving
  this* — is the one thing the screen does not say.

Each leading idea draws one or more of those arrows, and nearly all of it is
free because the mechanism — a matrix row — already exists and already costs
0.7 of a point at all 32 slots. **The cheapest way to add a feature to this
instrument is to add a source; the cheapest way to make it playable is to let
you see one.**

---

# 1 — The sequencer the keys have been waiting for

**Surface: KEYS (16 white steps, 11 black functions) + one page for setup.**

### Why, and why not the obvious version

I was going to argue against a step sequencer on the grounds that it duplicates
the TD-3-MO sitting next to it. That argument is right about *note lanes* and
wrong about everything else, and the hardware is too good a fit to walk away
from: 16 white keys, 11 black ones, a per-key LED on all 27, and a keyboard
strip the screen already draws.

So build a sequencer whose lanes are **matrix sources**, not notes.

```
  VALUE lane   16 steps, each a value.  The lane IS a modulation source.
               Point a matrix row at anything -- 207 targets -- and it is a
               sequencer for that thing.  Put MC_QUANT on the row (idea 4)
               and point it at V1 PITCH, and it is a note sequencer.
  TRIG  lane   16 steps, each a gate.  Fires an event: strike voice v,
               retrig LFOn, trig ENn, re-roll RND, FREEZE FXn.
  per lane     length 1-16 (so polyrhythm), clock division, direction,
               probability.
```

That is the distinction that makes this worth building: **a note sequencer is
one configuration of a value lane, not the feature.** Four lanes of 16 steps
pointed at pitch, filter cutoff, grain density and a trigger, each at a
different length, is a René or a Metropolix, not a TR. Neither the DAW nor the
TD-3-MO can do it, because neither of them can see this instrument's 207
targets.

### The clock comes with it, and unblocks three things already written down

An internal tempo plus lock to incoming MIDI clock. **This shipped.** That
single piece of plumbing closed **delay time in tempo divisions** and **LFO
sync**: both are live, SYNC is an on/off switch and the subdivision sits on the
knob it modifies — the delay's TIME and each LFO's RATE. What remains open is
CHORUS.md's SYNC, which was recorded as *"out for a non-cycle reason: there is
no clock"* and now has one.

### What it sounds like

The box gets a pulse, and the right kind: not a drum machine, but a drone
machine whose filter opens on a 7-step loop against a 16-step pitch sequence
that relocks every 112 bars. Reverb freezing on the one. A voice struck by a
trigger lane while its timbre is walked by a value lane at 3/4 the rate.

### What the player does

Presses PLAY. Holds a black key to pick a lane, taps white keys to set steps,
turns KNOB1 to set the value of the step being held. The LEDs show the pattern
and the playhead. **No menu.** The setup page (division, length, direction,
target) exists for when you want it and is not in the way when you don't.

### Cost

**DSP: free.** Four lanes advanced once a block, pushing into source slots.
A lane is ~20 bytes; four is under 100.

**Three real costs, and none of them is CPU:**

- **The keys show the lane you are editing; the screen shows all four at once.**
  240 px across 16 steps is 15 px a column, four lanes at ~24 px tall fits
  inside the ~124 px body with room for a header. That picture is the thing that
  keeps sequencing out of the menus — you can see four lanes, their lengths and
  their playheads without turning SELECT once.
- **Paint it by the cell, never by the strip.** A 15×24 cell is 720 bytes
  (0.48 ms); a playhead advance repaints the cell it left and the cell it
  entered, ~1,440 bytes, ~1 ms. At 16ths and 145 BPM that is **0.9% of the main
  loop**. The failure mode is specific and known: `draw_keys` reblits the whole
  240×28 strip — 13,440 bytes, 9 ms — on every change, so **the playhead must
  not go through `draw_keys`**, and the key LEDs (which are hardware, and free)
  should carry the per-key state instead. `ui_bar`'s span-only rule and
  `ui_pic_changed`'s signature check are both already in the codebase for
  exactly this class of mistake; use them rather than rediscovering them.
- **Patch storage.** A patch is ~149 bytes against a 256-byte settings sector —
  UX_DESIGN's open decision 4 already notes that is exactly one slot. Four lanes
  of 16 bytes nearly doubles it. A second sector is needed. There is ~775 KB of
  flash free so this is work, not a wall.

### UI cost

**Zero buttons** (there are none) and **zero new menus**. One page added to an
existing menu — a menu button already cycles its own pages. The 27 keys and
their LEDs do the rest, which is what they are for.

---

# 2 — Stop making the player navigate

**Surface: SHIFT-LAYER, the screen, and the same four controls as CC and plugin
parameters.**

Menu diving is not caused by having too many parameters. It is caused by two
things, and they have two different fixes:

- **a parameter you want lives in exactly one place**, so reaching it is a
  journey — fixed by (a) below;
- **you cannot see what is already moving**, so *finding out* is also a journey
  — fixed by (b).

Both fixes are nearly free, and both are made of things the instrument already
has and does not use.

## 2a — Four knobs that exist on every page

**Add the four SHIFT+knobs as matrix SOURCES.**

That is the whole feature. `ks[]` is `PG_NONE` on all 23 pages, so SHIFT+KNOB1-4
is four controls that are *always under your hands wherever you are*. Make them
sources — `MACRO1..4` — and every one of the 32 matrix rows can be driven by a
hand instead of by an LFO.

### Why it works

A macro inverts the one-parameter-one-place rule: a parameter you care about
today gets pointed at a knob, and from then on it is **here**, on whatever page
you happen to be on, for as long as the patch lives.

And because a macro is just a matrix row, you get for nothing:

- **one knob → many parameters**, each with its own AMOUNT and CURVE, some
  inverted. That is a morph.
- **a scene morph** is the same thing with twenty rows pointed at one knob.
- **the MIDImix**: map the same four sources to CC and his faders become macros.
  Channels 5-7 already reach all 332 globals, so the controller can do the deep
  editing and the panel can stop trying to be a complete editor.
- **the VST3** automates them like any parameter.
- **idea 1 can sequence a macro**, because a lane and a macro are both sources
  and the matrix does not care which is which.

### What the player does

SHIFT and turn. One gesture, anywhere, every page.

### Cost

**Zero DSP.** The matrix costs 0.7 of a point at all 32 slots and this adds no
slots. Four source entries, a byte of state each, and a binding in `ui.c`.

### UI cost

**Zero pages, zero knobs, zero buttons** — it is made entirely of a field that is
already wired and currently unused on every page. `MD_SRC_COUNT` goes 15 → 19;
`fm1_params.h` already records that appending sources does not move
`PATCH_MAGIC`.

### One judgement call

Give the four macros **names stored in the patch**, shown on the title row. A
macro you cannot read is a macro you stop trusting, and the title row has space.
Seven characters is the column; seven characters is enough for `GRIT`, `OPEN`,
`WIDE`, `DOOM`.

### This is the highest value-per-line item in the document

Two source entries' worth of work changes what it is like to play the
instrument. Build it first.

## 2b — The screen tells you what is moving

There are 57,600 colour pixels here, and they are being used as a **numeric
parameter readout**. Four labels, four seven-character values. That is a job a
128×64 mono panel could do.

The thing this instrument genuinely cannot show you is the thing it is hardest
to work out by ear: **what is modulating what, right now.** With 32 matrix rows,
15 sources and 207 targets, the question "why is this moving" currently has one
answer, and the answer is *go to the MTX menu and turn SELECT thirty-two times.*
That is a navigation problem caused by a display problem.

Three changes, in increasing order of cost. All three are cheap.

**(i) Colour is a channel, and there is already a palette nobody calls.**
`gfx.c` carries `PALETTES`, `C_HI`, `C_AMB`, `C_GRAY`, `C_DIM`, `C_LINE` —
inherited from the Felucca lineage — and `ui.c` uses its own hardcoded constants
instead. Give **every modulation source a fixed hue**, used consistently: on the
LFO page, in its matrix rows, on its sequencer lane, and as a tint on whatever
parameter it is reaching. Then a parameter that is being modulated *looks*
modulated, in the colour of the thing moving it, on every page.

**Cost: zero pixels.** The glyph is drawn either way; only a colour constant
changes. This is the single highest-value use of the display in the instrument
and it is an afternoon with the palette that is already compiled in.

**(ii) A persistent activity strip.** A thin band — say 240×10, above the
keyboard strip — showing the live value of the four LFOs, four envelopes and
four macros as tiny bars in their own colours. Visible on every page, so you
never navigate to find out whether LFO3 is actually running.

**Cost:** paint it with `ui_bar`'s existing rule — only the span between the old
fill and the new one. A bar moving 2 px of its width is 40 bytes. Twelve sources
updating at 20 Hz is **9,600 bytes/s ≈ 0.6% of the main loop**. Full repaint only
on a page change. The naive version — reblit 4,800 bytes at 20 Hz — is 64 ms of
SPI a second and is exactly the mistake the EQ page already made once.

**(iii) The matrix as a picture, not a list.** The MTX page draws seven rows of
32 with a live bar each. Make the *other* page a map: sources down one side,
target categories across, a lit cell where a row exists, brightness by current
amount. Thirty-two routings answerable at a glance. `ui_pic_changed(sig)` already
exists for precisely this — rebuild only when the subject moved — and the
subject here is the matrix, which changes when you edit it and not otherwise.

### What I would not draw

**No spectrum analyser and no scope.** A spectrum is decoration on an instrument
you are already listening to, an FFT does not fit (GRANULAR.md rejects it
outright against ~1,360 spare cycles), and both are full-width animated regions
— which is the exact shape that has cost this project a repaint fix twice. The
screen's job here is to show what you *cannot* hear: the routing.

---

# 3 — Audio becomes a source

**Surface: none — it is four more clicks on the SOURCE knob.**

Every source in the box is open-loop: four LFOs, four envelopes, a random walk,
two note-on randoms, velocity, key. All generators. None of them knows what the
instrument is doing. The patchbay routes any node into any channel through four
cables and the matrix reaches 207 destinations, so there is already an arbitrary
graph — and no way to close it.

**Envelope followers on the four FX channels and four mix buses** close it, and
because the return path is control-rate rather than audio-rate it cannot blow up
the audio. You get the behaviour of a feedback patch with none of the danger.

### What it sounds like

- **Three drones breathing against each other.** Voice 1's follower ducks mix 2
  and mix 3. The texture keeps rearranging itself around whichever voice is
  loudest, forever, with no LFO involved. Four matrix rows. This is the one I
  would build it for — it is drone-specific and nobody does it on a box this
  cheap.
- **Internal sidechain.** Strike voice 1 on the beat (idea 1), duck everything
  else. The sound of the music actually being made, and currently unreachable
  without a DAW.
- **A reverb that darkens when you drive it** — `FX2` follower → `FX2 DAMP`.
  One row.
- **Auto-wah on a drone**, which is follower → `F1CUT`, and is unbuildable today.

### Cost

**Cheap.** A follower is `acc += |x|` and a one-pole, and it does not need the
audio rate — a 1-80 ms time constant subsampled 8× is still 5.5 kHz on an
envelope. Compute only for channels a matrix row references, the same
push-not-pull discipline `ModBlock()` already uses: **~130 operations per tapped
channel per block**, under 0.1% of a frame.

Two fixed time constants per channel rather than knobs — `FX1` fast
(~1 ms / 80 ms) and `FX1S` slow (~20 ms / 400 ms). Sixteen sources, no controls.
A follower with four knobs per channel is exactly what does not earn its UI here.

### Two risks, both real

- **With the pipeline on the rack runs one block late**, so a follower feeds the
  matrix 5.8 ms behind the voices that produced it. Musically nothing; document
  it or someone loses a day.
- **A follower pointed into its own path is a feedback loop with a one-block
  delay** and will oscillate at ~86 Hz if the loop gain exceeds 1. The release
  time is the damping — choose minima that make it impossible rather than
  trusting the player.

---

# The wider set

Ranked. Cost classes: *cheap* (under ~1% of a frame), *moderate* (1-7%),
*blocked* (needs something else first).

**The ranking and the build order are not the same list**, and nowhere more than
at number 4: it is here rather than in the leads because it is small, and it is
step 2 of the build order because it is small. Smallness is not unimportance.

### 4. Stepped pitch: a quantiser curve, and a Rungler — *cheap* · surface: CURVE knob; one page for the Rungler

#### The quantiser curve — an afternoon, and it improves five other ideas

`MC_NCURVE` is 6 (LIN, EXP, LOG, S, UNI, ABS). Add **`MC_QUANT`** — snap a row's
output to semitones, plus a second entry for a scale. A curve is a per-row stored
byte and a table lookup in `fm1_mod_curve`. One branch.

This converts the existing matrix from a texture engine into a **note** engine.
Any source on PITCH becomes a sequencer: an LFO becomes an arpeggio, `RNDQ`
becomes a generative line, a value lane from idea 1 becomes a bassline, the
Rungler below becomes acid. Zero UI cost — the CURVE knob is already there with
a spare position.

If exactly one thing from this document gets built after idea 2, build this.

#### The Rungler — the unusual one

Hordijk's shift register: eight bits, clocked by one oscillator, data in from the
sign of another, bits XOR-fed back, three bits weighted into a stepped CV. It
produces sequences that **loop** when the two oscillators are rationally related
and **never repeat** when they are not, and one knob slides between those states.
It is the most-loved unpredictable-but-musical modulator in modular and nobody
puts one in a cheap box.

It needs two oscillators and a way to cross-modulate them. **This instrument has
four LFOs that can already modulate each other through the matrix** — the
Rungler is the payoff of a feature that is already built. Cost: 8 bits of state,
~15 instructions a block. Expose three sources: the stepped CV, one bit as a gate
(feeds idea 1's trigger lanes), and a slow variant.

A quantised Rungler on PITCH is a line that mutates and relocks on its own. That
is the owner's music, and it is about a day's work.

### 5. FREEZE, everywhere — *cheap* · surface: KEYS/trigger lane

A drone instrument with no hold is missing its main verb. All three blocks that
own a delay line can freeze, and all three have slots free:

- **Reverb** — loop gain to unity, input gate closed. 8 of 16 slots free.
- **Delay** — DELAY.md prices it at **+6 cycles/frame** and already records the
  subtlety: the rounding mode has to reverse inside the loop for freeze, because
  truncation toward zero is an energy sink that would eat the held sound.
- **Granular**, if built — GRANULAR.md specifies it and warns in advance that
  freeze implemented by muting the input *"works but dies after a third of a
  second."*

As a trigger-lane action it becomes a performance control: freeze on the
downbeat, release two bars later, with no hand anywhere near a menu.

### 6. The keys in their other job: an interval keyboard — *cheap* · surface: KEYS

When the sequencer is not running, the 27 keys are still a monophonic
note-setter with a `break` after the first bit found. Drone music is about
intervals, and setting a triad across three voices currently takes three SELECT
turns and three key presses with the relationship invisible.

**One key sets the root and all three voices take offsets from an interval set**
— unison, fifth, fifth+octave, stacked thirds, a detuned cluster, a quarter-tone
pair — chosen on ALGORITHM. The LEDs light all three resulting notes, so the
chord is visible on the panel. `SHIFT+key` already means "set the note without
unmuting", so silent auditioning works unchanged.

### 7. The patchbay becomes a modulation target — *cheap, with one mandatory fix* · surface: TARGET knob

**Cable gains as matrix destinations.** Four output cables per node, each with a
destination and a gain, is the strangest thing about this architecture and the
most under-exploited. Today a cable gain is a byte only a knob can move. Make it
a target and **the topology of the patch evolves**.

A voice crossfading between a reverb and a bitcrusher over ninety seconds. A
delay that only receives on the downbeat (one trigger lane into one cable gain).
Four cables from one voice into four channels, each gain on a slow drift — a
sound moving through a room rather than sitting in one.

**Checked, and it costs no `PATCH_MAGIC` bump**: append a CABLE category after
`MT_CBASE`, 3 voices × 4 + 4 FX × 4 = 28 targets at 207..234, inside the 255
ceiling with 21 to spare. Every stored TARGET byte keeps its meaning, and a
per-node run of 4 is well inside the `MT_FX_N` gap limit `test_pages.c` asserts
on the SHIFT ladder. The ROUTE pages already draw cables.

**The mandatory part:** a block-rate gain step is a click at 172 Hz, and
`docs/dsp/FILTER.md` gap 8 records that *there is no parameter smoothing anywhere
in the instrument.* This is the feature that sends that bill. Ramp the
multiplicand across the block from the previous gain — one add per sample on a
pass that already does a multiply-add-clamp. A modulated cable that zippers is
worse than no modulated cable.

### 8. Two more insert slot types: ALLPASS and TILT — *cheap* · surface: ALGORITHM

`SL_NTYPES` is 5 and append-only; ALGORITHM already picks the type and
`FM1_SLOT_P1`/`P2` already relabel per type, so a new slot type costs **no UI at
all**. ALLPASS gives a per-voice diffuser — two in series before the comb is a
voice that smears instead of rings, the texture a drone wants, and currently it
exists only inside the reverb. TILT is one knob that moves the whole balance,
against an EQ with three bands and fifteen controls.

Note that `fm1_slot_t` embeds a `fm1_comb_t` unconditionally, so **three voices ×
two slots carry 24,576 bytes of `.pool`, most never read** (COMB.md gap 12). New
slot types are the moment to fix that, not a reason to avoid them.

### 9. A mono-sum monitor — *cheap, and slightly embarrassing* · surface: SHIFT-LAYER

WIDTH.md: for an instrument whose specification is organised around mono
compatibility, **there is no way anywhere in the instrument to hear the mono
sum.** The same document records that there is no mono-safe setting of HAAS other
than off — the *first click* puts total nulls at 1102, 3307 and 5512 Hz — and
explicitly declines to delete the control on condition that the player be given a
way to hear what it costs. That condition is unmet. One of the 92 free gestures.

### 10. The granular sprayer — *moderate, fully specified, deliberately not higher* · surface: FX page + CC

`docs/dsp/GRANULAR.md` is the only spec in the repo written before its code and
it is complete: seven controls, a cost table, `FM1_GR_MAX = 1` enforced the way
`FM1_RV_MAX` is, and the measured conclusion that **K=8 costs 622 device
cycles/frame — 11.4%, a reverb and a half — leaving ~740 cycles/frame, room for
one reverb or one delay beside it.** It takes the channel's existing 32 KiB line,
so no new RAM. `fx_sh_tick` is already its K=2, r=2, spray=0 case and is cited as
proof the arithmetic works on this chip at this cost.

It is at 10 rather than at 1 for one reason: **it is the only idea here that
other instruments already have.** Clouds exists.

What would make this one different is everything above it — a sprayer whose
DENSITY, SIZE, PITCH and SPRAY are sequenced by value lanes, whose grains are
*triggered* by trigger lanes, whose PITCH is quantised by `MC_QUANT`, and whose
deep controls live on the MIDImix rather than on a page. Build the chassis first
and the granular channel is a much better instrument when it arrives.

### 11. Bipolar cable gains — *cheap, but changes a stored byte's meaning* · surface: ROUTE pages

Cable gain is unipolar. Bipolar about 64 means one voice sent to two channels
with opposite signs gives phase-cancellation filtering, parallel paths that
subtract, stereo fields that are enormous and mono-hostile. The last part is why
it is at 11: it wants idea 9 shipped first so the cost is audible, and it is a
`PATCH_MAGIC` bump — unlike idea 7, which was checked and is not.

### 12. Cross-voice audio-rate FM — *blocked* · surface: n/a

A voice cannot be a destination: `DEST_*` lists FX, MIX and OUT, and `MD_NDEST`
is at a hard compile-time ceiling of 16. Real work, real payoff, not next.

The structural move that unblocks per-voice work generally: **folding FM and MOD
into the matrix** (agreed, not done) removes two destinations as well
as two knobs, taking `MD_NDEST` from 16 to 14 and reopening a ceiling that today
blocks *every* new voice destination. Worth doing on its own account.

---

## What I would cut

- **The pipeline switch's default.** A decision, not a cut. If 5.8 ms is
  acceptable, turn it on by default and the discretionary budget roughly triples.
  If it is not, say so in writing and delete ideas 10 and 12 — they do not fit in
  816 cycles a frame alongside what is already there. Ideas 1-9 fit either way.
- **The per-channel 32 KiB lines.** `FX_USES_LINE` says three of ten types touch
  the line; four channels carry 128 KiB regardless. One shared delay line, one
  reverb line and small per-channel chorus windows is ~100 KiB, freeing **~28
  KiB** on top of the ~30 KiB already spare in `.pool` — and reaching a 2.97 s
  delay on the way. `docs/MEASUREMENTS.md` writes the arithmetic out. This is the cut to make
  when something needs RAM.
- **`fm1_comb_t` inside every slot** — 24,576 bytes of `.pool`, most of it in
  slots that are DRIVE or FOLD and never read it.
- **FM and MOD as hardwired attenuverters** — two knobs back on EDIT/BRAIDS and,
  more importantly, two per-voice destination slots back.
- **The screen's current job description.** Four labels and four seven-character
  values is what a 128×64 mono panel does. Keep the numbers — they are how you
  dial a value — but stop treating "print the four parameters under the knobs"
  as the whole of what 57,600 colour pixels are for. The hardcoded colour
  constants in `ui.c` should give way to the palette in `gfx.c` that was
  inherited for this and has never been called.
- **Four pages of the panel's job.** Once the MIDImix is mapped, some pages exist
  only because the panel had to be a complete editor. EDIT/EQ is fifteen controls
  behind a page turn; it is a better fit for eight faders than for four knobs on
  page six. Do not delete pages — but stop treating panel reachability as the
  design constraint, because it stopped being one.
- **`FM1_RV_MAX` stays at 2.** The working notes said 3 would be defensible. It would, and
  I would spend those 7.3 points on idea 10. Two reverbs and a sprayer is a
  better instrument than three reverbs.

I would not preemptively cut a modulation envelope: four sustaining ones are
~5.8 device points, most patches leave them idle, and an idle one already costs
nothing.

---

## What I would not build, and why

- **A fourth voice.** ~25 device points — the entire remaining budget — for the
  least interesting thing it could buy. Drone-first means depth per voice, not
  count, and the three that exist are 62 parameters deep each.
- **A note-lane step sequencer.** I changed position on sequencing generally and
  not on this: a sequencer whose lanes are notes duplicates the TD-3-MO and the
  DAW already in the room. Idea 1's value lanes include that case as one
  configuration and are worth far more than it.
- **More reverb algorithms.** `FM1_RV_MAX` is 2, the Dattorro is the
  best-specified block in the instrument, and a spring or a Freeverb means a
  second seventeen-anchor RT60 calibration campaign to put a trustworthy number
  on the screen. Spend it on the eight free reverb slots instead — REVERB.md
  lists DIFF-L, MODRATE, MODDEP, DAMPFRQ and BASSFRQ at **zero cycles each**, and
  three-tap output for 60.
- **Oversampling the folder and the drive.** SATURATION.md prices 2× at 4.8% of a
  frame per channel and 4× at 16.2% — more than the entire remaining headroom for
  one channel — and separately rejects ADAA on the record for putting a
  signal-dependent branch in the audio ISR. Its recommended cheap set
  (band-limit + makeup + DC blocker, 80 cycles, four gaps fixed at once) is the
  right answer, and the aliasing that remains is part of what electro sounds
  like.
- **Wavetable import**, with ~775 KB of flash free. Tempting and still a
  checkbox. Braids' 48 shapes are already more timbre than three voices can use,
  and nothing in this document is short of oscillator.
- **A spectrum analyser or a scope.** Expanded under 2b: decoration on an
  instrument you are already listening to, an FFT that does not fit, and a
  full-width animated region — which is the exact shape that has cost this
  project a repaint fix twice. Draw the routing, not the signal.
- **A tenth menu.** Whatever it is for.

---

## Build order

Different from the ranking, because the chassis goes in before what sits on it.

| | | why here |
|---|---|---|
| 0 | the pipeline decision | everything downstream is priced against it |
| 1 | **macros as sources** (2a) | smallest change in this document, largest change to playing it. No dependencies |
| 2 | **source colours** (2b-i) | an afternoon, zero pixels, and every later picture inherits it |
| 3 | `MC_QUANT` (4a) | an afternoon, zero UI, improves five other ideas |
| 4 | envelope followers (3) | cheap, zero UI, immediate payoff, no dependencies |
| 5 | clock + trigger/value lanes (1, engine half) | the chassis; unblocks delay divisions and LFO sync too |
| 6 | parameter smoothing | the bill four specs cite; idea 7 and the morph case of 2a both need it |
| 7 | the keys and the lane picture (1, UI half) | the per-cell repaint is the one piece of real engineering in this document |
| 8 | activity strip + matrix map (2b-ii, 2b-iii) | both ride on step 2, and step 7 proves the painting discipline first |
| 9 | the Rungler (4b), FREEZE (5), cable targets (7) | all feed on steps 1-5 |
| 10 | slot types (8), interval keys (6), mono monitor (9) | independent, cheap, any order |
| 11 | granular (10) | now that there is something worth triggering and sequencing it with |

**Steps 1-4 are about a week and change what the instrument is to play.** Steps
5-8 are the month that makes it a system — and note what they have in common:
not one of them adds a parameter. They add a pulse, a pair of hands, a way to
see, and a way for the instrument to hear itself. That is what the owner's own
diagnosis actually asks for.
