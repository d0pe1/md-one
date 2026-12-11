# MD-One — interaction design

The instrument's control surface, defined before it is built. Everything here
is a rule the firmware must obey, not a suggestion.

The reference point is Elektron's model — Digitone II in particular. The FM-1
has a strikingly similar surface: four encoders over a twelve-button grid, a
small screen, a dedicated octave pair. It should feel like that family, not
like a settings dialog.

---

## 1. Taxonomy

Four concepts. Nothing else is invented.

| Term | Definition |
| --- | --- |
| **Menu** | A collection of Pages on one topic: Oscillator, Effects, Mixer, Envelope, Modulation, LFO, Global, Patch. Reached by one dedicated button. |
| **Page** | One screenful inside a Menu. Exposes **exactly four Parameters**, one per knob. |
| **Parameter** | A single named value, 0–127 (or an enum), owned by a Subject. Every Parameter is automatically MIDI-CC addressable. |
| **Subject** | What the current Menu acts on — voice 1–4, FX channel 1–4, mixer channel 1–4, or LFO 1–4. Chosen by the SELECT encoder. Global menus have no Subject. |

A **Modifier** (SHIFT) is not a concept in the hierarchy; it is a hardware
state that reveals a second function on controls that have one.

---

## 2. Physical controls

From the panel (`references/hortator/docs/panel.jpg`), confirmed against
`firmware/docs/API.md`.

**Left of the screen**

| Control | Type | Reserved role |
| --- | --- | --- |
| MASTER | pot | Output volume. Owned by `platform.c`, never remapped. |
| SELECT | encoder | **Subject select** — voice 1–4, LFO 1–4. Always. |
| ALGORITHM | encoder | **Primary enum** of the page — oscillator shape, LFO mode. SHIFT + turn jumps by category. |
| PRESETS | encoder | **Patch select**. Always. |
| OCT− / OCT+ | buttons | **Octave of the selected voice**. Always, in every menu. |

**Right of the screen**

| Control | Type | Reserved role |
| --- | --- | --- |
| KNOB1–4 | encoders | **The page's four Parameters**, left to right. Always. |
| 12 buttons | 6×2 grid | Menu select, transport, and toggles. |

**Elsewhere**: 27 keys, 14 button LEDs, 27 key LEDs, 240×240 screen.

The grid, as MD-One uses it (the overlay carries these; the stock silkscreen
underneath says something else and is not a constraint):

```
  EDIT  LFO   ENV   MENV  FX    GLO
  SHIFT PATCH MIX   MTX   MUTE  HIT
```

Two things fall out of that order and both are worth keeping:

* **The top row is the signal path, left to right** — the oscillator and its
  voice, what moves it, its contour, what else moves it, the rack, the output.
* **Column 4 is modulation** — the modulation envelopes above, the matrix that
  routes them below.

---

## 3. The invariants

These never change, on any page, in any menu. They are what makes the device
learnable rather than memorised.

1. **Four knobs, four parameters.** Every page exposes exactly four. A page
   with fewer shows `--` for the unused ones; it never borrows a knob for
   something else.
2. **A button does the same thing in every menu and on every page.** What is
   printed on the stock panel is not a constraint — this firmware replaces
   M-VAVE's entirely and ships with a printed overlay. What matters is that a
   button never changes meaning depending on where you are.
3. **SELECT only ever chooses the Subject.** Turning it never edits a value.
4. **SHIFT is only ever SHIFT.** It has no function of its own, on any page.
5. **A Menu button enters its Menu at page 1, and pressing it again advances
   to the next page**, wrapping at the end. SHIFT + the button returns to
   page 1 from anywhere. One button reaches every page of its own menu, so
   no separate page control is needed.
6. **Every Parameter is a MIDI CC**, derived from one table. If it is on a
   knob it is automatable, with no separate mapping to maintain.
7. **The screen always shows where you are**: menu, subject, page N of M.

---

## 4. Button map

**Selecting a menu is pressing its button.** There is no menu list, no
hierarchy to descend, and no "back". Six menus sit on six dedicated buttons,
each lit when open. From anywhere, one press reaches any menu.

Each menu button **enters its menu at page 1, then cycles its pages** on
repeated presses. SHIFT + the button returns to page 1.

| Position | MD-One | Press | SHIFT + press |
| --- | --- | --- | --- |
| top 1 | **EDIT** | Oscillator menu → next page | page 1 |
| top 2 | **LFO** | The four LFOs → next page | page 1 |
| top 3 | **ENV** | Envelope menu (AHDSR) → next page | page 1 |
| top 4 | **MENV** | The four modulation envelopes → next page | page 1 |
| top 5 | **FX** | Effect channels → next page | page 1 |
| top 6 | **GLO** | Global menu → next page | page 1 **and zero the peaks** |
| bot 1 | **SHIFT** | *(dedicated modifier)* | — |
| bot 2 | **PATCH** | Overview, then STORE | **write the patch** |
| bot 3 | **MIX** | Mixer → next page | page 1 |
| bot 4 | **MTX** | The modulation matrix | page 1 |
| bot 5 | **MUTE** | mute / unmute Subject voice | **solo** |
| bot 6 | **HIT** | strike all voices | strike Subject only |

Twelve functions, twelve buttons, no doubling up and nothing hidden behind a
long press.

**The overlay is the panel.** The stock silkscreen reads
`FX SEL ENV LFO EDIT GLO / HOME SAVE ARP SEQ PLAY REC`, which belongs to
M-VAVE's firmware and has no claim on this one. The layout above is chosen for
MD-One and the printed overlay carries it — EDIT sits at the outer edge where
the thumb lands, and MUTE and HIT take the bottom-right pair where the playing
hand already is.

### SHIFT's position — open decision 1, now closed

It was top 2 and it is **bot 1**, the Elektron FUNC position. Section 10 said
to decide this by playing rather than on paper, and playing decided it.

**Invariant 4 is restated, not weakened: SHIFT is only ever SHIFT, and there
is exactly one modifier on this panel.** The alternative on the table was a
*second* modifier on the HOME key beside the existing one. It was rejected
because the only thing making SHIFT learnable is that it is the one of its
kind — a surface carrying both `SHIFT+x` and `HOME+x` has two modifier
alphabets to remember and a third (`SHIFT+HOME+x`) somebody will eventually
ask for. Moving the single modifier to the better key costs no rule at all.

What the move buys beyond reach: **`SHIFT+PATCH` — the save, and the only way
a patch is ever written — is now two adjacent keys under one hand** instead of
a diagonal across both rows.

### What happened to HOME, and what the freed key bought

HOME had a dedicated button for one page of text, and SAVE had one for a page
that **drew nothing at all** — a header, four dashes and 118 px of black. They
are one subject seen twice: what is loaded, and whether it is written down. So
they are one menu, `PATCH`, with pages `HOME` and `STORE`, and the instrument
still boots into the same overview it always did.

That freed top 2. It went to **MENV**, splitting the four modulation envelopes
out of the LFO menu — where they had been making a key marked LFO open two
pages of envelopes, in plain breach of invariant 2. The plugin had already
been working around it: `plugin/src/Fm1Layout.cpp` carried the note *"the
device calls this menu LFO and then puts the four modulation envelopes in it;
MOD is what it actually is."* Both ends now use the same two names.

> **Recorded because it was argued and lost.** The other candidate for that
> key was the FILTER block of EDIT — reached far more often than the
> modulation envelopes are. If top 2 ever feels wasted, that is the thing to
> try, and see the note below on why EDIT was not split to get it.

**MOD became MTX** for the matching reason: it holds the matrix and nothing
else, and a key called MOD next to a key called MENV was two names for one
idea.

### EDIT is not split, and that is deliberate

EDIT is eight pages deep — by far the deepest menu — and the obvious
reorganisation is to cut it in two. It should not be. **Its page order is the
signal path**: BRAIDS, PITCH, F1, SLOT, F2, EQ, AMP, ROUTE. Because PRESETS
turns the page, one press of EDIT and one sweep of that encoder walks a voice
from oscillator to output. A seam anywhere in that run puts a hand-change in
the middle of the sweep, and *regrouping* it — tone on one key, output on
another — destroys the order outright. The depth is the price of the sweep.

---

## 5. Menu and page map

Subject is shown where it applies. Knobs are listed KNOB1 → KNOB4.

### EDIT — Oscillator *(Subject: voice 1–4)*

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 | ALGORITHM |
| --- | --- | --- | --- | --- | --- |
| 1 **BRAIDS** | TIMBRE | COLOR | FM | MOD | shape (0–47) |
| 2 **PITCH** | OCTAVE | DETUNE | GLIDE | — | — |
| 3 **F1** | CUTOFF | RES | MIX | — | filter type |
| 4 **F2** | CUTOFF | RES | MIX | — | filter type |
| 5 **EQ** | FREQ | GAIN | RES | MIX | band mode |
| 6 **ROUTE** | **OUT** | LEVEL | PAN | MONO | — |

Pages 3 and 4 are the two per-voice filters, `OSC → F1 → VCA → F2 → pan`. They
share one mode list — `OFF LOWPASS BANDPASS HIGHPASS COMB RESO` — so the comb
is a filter setting rather than a separate block, and "filter before or after
the comb" is something you choose per patch instead of a fixed order.

CUTOFF means what the mode needs it to mean: an absolute cutoff for the
state-variable modes, a semitone offset from the note for RESO, a delay ratio
for COMB. The screen labels it accordingly, because a knob called CUTOFF that
sets a delay ratio is a knob nobody trusts.

#### The EQ page

Three bands, each multimode, in the Serum idiom — **SELECT chooses which band
the knobs are driving**, so one page serves all three rather than three pages
serving one each.

| Band | ALGORITHM picks | What the knobs mean |
| --- | --- | --- |
| **LOW** | SHELF · **HIGHPASS** | FREQ · GAIN · RES · MIX |
| **MID** | PEAK · **NOTCH** | FREQ · GAIN · RES · MIX |
| **HIGH** | SHELF · **LOWPASS** | FREQ · GAIN · RES · MIX |

```
┌────────────────────────────┐
│ EDIT · EQ            5/6   │
│ VOICE 1 · BAND 2 MID       │
├────────────────────────────┤
│  FREQ  GAIN   RES   MIX    │
│   072  +048   040   127    │
│                            │
│      ╭─╮                   │
│  ────╯ ╰──────────         │  the curve, all three bands
│   LO    MID     HI         │
│   ·      ▲      ·          │  ▲ marks the selected band
└────────────────────────────┘
```

The low band's pass is a **high**-pass and the high band's is a **low**-pass.
That reads backwards and is obvious in use: the low band owns the bottom of
the spectrum, so its pass mode is the one that takes the bottom away.

**RES and MIX per band are what make three bands enough.** Resonance is the
difference between a tone control and a character one; a mix on a single band
is parallel EQ, and blending a hard notch to 50% is a different, softer thing
than a gentle notch. Without those, three bands would be a tone stack.

A band at centre gain is **bit-exactly bypassed** — a flat EQ must not colour
anything, because every patch would inherit it invisibly.

> **EQ is not the filters.** F1 and F2 are where you carve: they track pitch,
> they go to comb and resonator modes, they are the instrument's voice. The EQ
> is where you fix a voice that is boxy or thin without changing what it is.
> Keeping them separate is also what lets the EQ be skipped entirely when
> flat, which is how most voices sit most of the time.

OCTAVE appears both on KNOB1 here and on the OCT−/OCT+ buttons. That is not a
duplicate rule but a shortcut: the Parameter lives in the table once, so it
has one CC and one patch byte, and the buttons are simply a faster path to it
from any menu.

#### Choosing a shape

The ALGORITHM encoder selects the voice's oscillator model — the right name
for it, since on the stock FM-1 that encoder chooses the FM algorithm.

**48 shapes on a bare encoder would be unusable.** Braids itself gets away
with it because its four-character display teaches you the codes over months.
We have a 240×240 screen, so the BRAIDS page spends its free area on a list
window rather than a number:

```
        41  FILTERED NOISE
        42  TWIN PEAKS
   ►    43  CLOCKED NOISE          < NOISE 3/5 >
        44  GRANULAR CLOUD
        45  PARTICLE NOISE
```

Turning ALGORITHM moves the cursor; the shape changes as you pass it, so you
hear every one on the way. **SHIFT + ALGORITHM jumps whole categories**, which
is what makes 48 navigable — three detents instead of thirty to get from a
saw stack to a bowed string.

| # | Category | Shapes |
| --- | --- | --- |
| 0–4 | **ANALOG** | CSAW, MORPH, SAW/SQUARE, SINE/TRI, BUZZ |
| 5–8 | **SUB & SYNC** | SQUARE SUB, SAW SUB, SQUARE SYNC, SAW SYNC |
| 9–13 | **TRIPLE** | SAW, SQUARE, TRIANGLE, SINE, RING MOD |
| 14–16 | **SWARM** | SAW SWARM, SAW COMB, TOY |
| 17–20 | **FILTER** | DIGITAL LP, PK, BP, HP |
| 21–23 | **VOWEL** | VOSIM, VOWEL, VOWEL FOF |
| 24–27 | **HARMONIC** | HARMONICS, FM, FEEDBACK FM, CHAOTIC FM |
| 28–31 | **PHYSICAL** | PLUCKED, BOWED, BLOWN, FLUTED |
| 32–36 | **STRUCK** | BELL, DRUM, KICK, CYMBAL, SNARE |
| 37–40 | **WAVETABLE** | WAVETABLES, WAVE MAP, WAVE LINE, PARAPHONIC |
| 41–45 | **NOISE** | FILTERED, TWIN PEAKS, CLOCKED, GRANULAR, PARTICLE |
| 46–47 | **MISC** | DIGITAL MOD, QUESTION MARK |

All 48 stay reachable. The drum shapes (KICK, CYMBAL, SNARE) are near-useless
for drones but are not hidden — they live in one category you skip in a single
jump, which costs nothing and avoids a "where did it go" problem later.

### The two knobs say what they do

TIMBRE and COLOR sit in front of all forty-eight of those oscillators and mean
something different on every one. On a Braids module you learn that from the
manual; here the screen says it, so KNOB1 over TRIPLE SAW reads `NOTE 2` and
over QUESTION MARK reads `SPEED`.

The tables are `FM1_SHAPE_TIMBRE[]` / `FM1_SHAPE_COLOR[]` in
`dsp/engine/fm1_shapes.h`, derived shape by shape from the vendored renderers
rather than from Mutable's manual — `docs/BRAIDS_SHAPES.md` has the derivation
and the line references. Same mechanism as a slot's P1 reading DRIVE or TUNE
by type, and the same rule behind it: a knob labelled with something it does
not do is a knob the player stops trusting.

Deriving it from the source rather than the manual immediately paid for
itself: the `STEPPED` and `CHORD` badges had been assigned per *category* and
were wrong on five shapes. HARMONICS and TRIPLE RING MOD do not step, WAVE MAP
and WAVE LINE do not step, and WAVE PARAPHONIC — which is a genuine chord
generator — was not marked as either. The predicates are now per knob, because
on FM only the ratio steps and the index does not.

### How far one detent goes

**One detent is one step** when you are placing a value, and the range comes
from acceleration when you are travelling. That part has always been true. What
changed is *what drives the acceleration*: the first version multiplied by a
count of consecutive fast detents, so past its threshold a brisk turn and a
furious one moved at exactly the same rate and the only way to go further was
to go on longer. The stock firmware's knobs do not behave that way, and neither
does any encoder worth using.

Speed now sets the step size directly, quadratically
(`fm1_enc_accel`, `dsp/engine/fm1_pages.h`):

| Turning at | Steps per detent | Feels like |
| --- | --- | --- |
| 140 ms/detent or slower | 1 | placing a value |
| 110 ms | 1 | |
| 80 ms | 2–3 | |
| 50 ms | 4–6 | a deliberate sweep — most of 0–127 in a second |
| 20 ms | 8–10 | |
| 10 ms | 11–12 | flicked |

These are the **second** set of numbers. The first were picked on paper and
came back from the panel as *"a LITTLE too fast"* and coarse, so the gain was
softened by about a third and the ceiling dropped from 16 to 12. A curve for
a knob is not something to be right about in the abstract; it is settled by
turning the knob.

Three rules hold it in place, all of them tested on a host rather than
photographed:

* The **first** fast detent is still worth one step, so a quick two-tap to
  nudge a value by two does not land on four.
* **Slowing down slows the value down** within three or four clicks — the
  interval is smoothed by a two-tap IIR, which tracks a real change of speed
  and ignores one mistimed click.
* **Enums never accelerate at all**, and a narrow range accelerates less than
  a wide one, so one detent can never swallow a whole short list. A sixth of
  the range: on 0–127 it never bites, and the 48 shapes cap at 8. Crossing all
  48 is SHIFT + ALGORITHM's job, not the spin's.
* A report carrying **several detents at once** — which is what a fast spin
  looks like to a UI that polls — is weighted by how many it carries, so a
  two-click burst eases in and an eight-click burst is believed at once.

Two shape facts the screen must surface, because they are invisible otherwise
and both have already caused confusion:

* On **TRIPLE**, **HARMONIC/FM** and **WAVETABLE** shapes, TIMBRE and COLOR
  index a *quantised* table — semitone intervals, frequency ratios, discrete
  waves. The knob steps rather than glides. The value row shows these as
  stepped (`INTV +7`) rather than a bare number, so a knob that jumps does
  not read as a knob that is broken.
* On the **TRIPLE** shapes the voice is a **chord generator**: TIMBRE and
  COLOR set the intervals of the second and third oscillators.

Page 1 is Braids' own front panel, minus FINE and COARSE — pitch comes from
the keys and the PITCH page, so tuning knobs would be redundant. FM and MOD
are the module's attenuverters: with no CV jacks, they scale the internal
drift into pitch and timbre. Both bipolar, centre = none.

### FX — Effect channels *(Subject: FX 1–4)*

Four effect channels. SELECT chooses which one you are looking at, exactly as
it chooses a voice elsewhere — one Subject concept, not two.

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 | ALGORITHM |
| --- | --- | --- | --- | --- | --- |
| 1 **EFFECT** | P1 | P2 | MIX | — | effect type |
| 2 **ROUTE** | **OUT** | — | — | — | — |

```
┌────────────────────────────┐
│ FX · EFFECT          1/2   │
│ FX 1                       │
├────────────────────────────┤
│    P1    P2   MIX   ----   │
│   048   100   127          │
│                            │
│   EFFECT   COMB            │
│   IN  ◄ V1 V2              │
└────────────────────────────┘
```

**There is no input control, and that is the point.** `IN ◄ V1 V2` is read
only — derived by asking every other node where it is pointing. You never set
an input anywhere; routing *to* a channel is what fills it.

P1 and P2 are relabelled per effect (RATE/DEPTH for chorus, DRIVE/BIAS for
fold, WIDTH/— for width, CUTOFF/RES for the filters, RATE/BITS for crush,
TIME/FEEDBK for delay, DECAY/DAMP for reverb), from the same table that
supplies the CC number.

That table carries the **display kind** too, not just the label, so each knob
reads in its own units: an effect cutoff in hertz like every other cutoff in
the instrument, a crush rate in hertz, a delay time in milliseconds.

**There is a reverb and a delay.** The old argument against them — the output
goes to a DAW where both are free — was an argument about *mixing*. This is an
instrument you play, and a drone shaped through its own tail while you are
turning the knob is a different act from one printed dry and treated
afterwards. Both come out of one 32 KiB line per channel, handed to whichever
effect is loaded; see `dsp/engine/fm1_route.h` for the size arithmetic.

### MIX — Mixer *(Subject: channel 1–4)*

**One page. All four channels visible at once.** A mixer spread across four
pages is not a mixer — the entire value of the layout is seeing the balance,
and you cannot balance what you cannot see together.

```
┌────────────────────────────┐
│ MIX                  1/1   │
│ CH 2                       │
├────────────────────────────┤
│   ◞      ┏━━━━┓            │
│          ┃ ◝  ┃   ◜     ◉  │  PAN
│  ·│      ┃·│  ┃  ·│    ·│  │  9  ─ 0 dB   blue
│  ·│      ┃▪█  ┃  ·│    ·│  │  8  ─3
│  ·│      ┃▪█  ┃  ·│    ·│  │  7  ─6
│  ·█      ┃▪│  ┃  ·│    ·│  │  6  ─9
│  ▪█      ┃▪│  ┃  ·│    ·│  │  5 ─12   green
│  ▪│      ┃▪│  ┃  ·█    ·│  │  4
│  ▪│      ┃▪│  ┃  ▪█    ·│  │  3
│  ▪│      ┃▪│  ┃  ▪│    ▪█  │  2
│  ▪│      ┃▪│  ┃  ▪│    ▪█  │  1 ─36
│          ┗━━━━┛            │
│   1        2       3    4  │
│  FX1      FX1     ---  OUT │  where the channel's signal goes
├────────────────────────────┤
│  VOL   PAN   MONO   ----   │  the four knobs, mapped to CH 2
│  104    C     OFF          │
└────────────────────────────┘

        ▪ meter segment    █ fader cap    │ fader track
```

Both run **vertically**, like the hardware they are imitating. A horizontal
bar reads as a spectrum analyser, which is a different instrument telling you
a different thing.

**SELECT chooses the channel and the four knobs follow it.** The selected
strip is boxed in red, and the box *is* the mapping — it says "these knobs
belong to this strip" without a word of explanation. That is the same SELECT
rule as everywhere else in the device: it picks the Subject, never a value.

| KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- |
| VOLUME | PAN | MONO | **DRIVE** |

**DRIVE** is a cubic soft saturator on the channel, after the EQ. It is a
different curve from the master limiter on purpose: a limiter must be
transparent until it is needed, so it stays flat until the signal nears the
rail; a drive stage should be doing something at every level, so this one is
gently nonlinear from zero. That is what makes it read as gain rather than as
a gate opening onto distortion.

Odd symmetric, so it adds third and fifth but no second harmonic and no DC —
the warm direction rather than the fuzzy one, and clean enough to go straight
into a DAW.

The mud-clearing high-pass that was the other candidate for this knob now
lives on the EQ page, where the LOW band's pass mode does it properly with a
frequency and a resonance.

**MONO** collapses the channel to centre regardless of PAN — a
mono-compatibility check you can hit while the DAW is recording, and what the
Haas work will need once a voice can be genuinely stereo.

#### The strips are terminal

**Mixer channels always go to main.** They are the end of the signal path, so
there is no destination control here and no routing page in this menu. The
fader is the last gain stage before the master.

A strip still *shows* where its signal goes, under the channel number, because
you want that visible while balancing — but it is read-only here. Routing is
set where the routed thing lives.

#### Metering

Nine segments per channel, lit from the bottom, in the DJ-mixer idiom:

| Segments | Colour | Range |
| --- | --- | --- |
| 1–5 | **green** | −36 dB … −12 dB |
| 6–9 | **blue** | −9 dB … 0 dB |
| all nine | **red** | the channel reached full scale |

**Red is the whole ladder, not the top segment.** An overload should be
readable from across a room, not found by inspecting one pixel. It holds for
about half a second, because a clip lasting one block is 5.8 ms and an
overload nobody can see is the same as one that did not happen.

The ladder is roughly logarithmic — 6 dB per step up to −12, then 3 dB — so
the resolution sits where the decisions are. A linear ladder puts seven of the
nine segments below −18 dB, where nothing worth seeing happens. Thresholds are
`FM1_METER_STEPS` in `dsp/engine/fm1_params.h`, defined once so the UI and the
engine cannot disagree.

The meter is **post-fader**: it shows what the channel actually contributes.
Pull a fader down and it must read quiet, or it is lying about the balance,
which is its one job. It is taken after F2 and before pan, so panning moves a
voice without changing what its meter says.

Peak with a slow fall. A drone that sits steadily hot and one that peaks once
look identical on a fast meter, and here almost everything is the first kind.

> **What red actually means.** The clip flag fires when a channel's own path
> reaches full scale — not when the mix bus does. The bus carries two bits of
> headroom and limits once at the end (§4 of `SIGNAL_PATH.md`), so a red
> channel is a warning that *this* channel has nothing left, which is
> actionable, rather than a report that the output is distorting, which is
> not. Reaching it takes real effort: the comb normalises its own resonant
> gain, so it takes two resonant filters in series to get there.

### Routing lives on the last page of its own menu

There is no patchbay menu, and no routing page on the mixer. Each thing routes
from the menu that owns it:

| Menu | Routing page | Sets |
| --- | --- | --- |
| **EDIT** | last page | the selected voice's destination |
| **FX** | page 2 | the selected effect channel's destination |

One page showing every cable in the instrument reads as a wiring diagram, not
a control surface. Routing is a property of a thing, so it sits with that
thing.

Each destination knob cycles `--- · FX1 · FX2 · FX3 · FX4 · OUT`.


**Four rules, and they are the whole model:**

1. **One cable out per node.** Voices and effect channels route identically.
2. **No input control anywhere.** Whatever points at a channel sums at it.
3. **`---` means unplugged.** Set a channel's OUT to `---` and everything
   feeding it goes silent. There is no separate mute.
4. **Any cable is legal**, including FX2 → FX1 and FX1 → FX1.

#### Feedback, and the one thing the screen must say

A cable pointing **left** — back to a lower-numbered channel, or to itself —
is a feedback loop, and costs **one sample**. That is 22 µs and inaudible as
colouration; it is how VCV Rack behaves for the same reason.

The screen marks those cables, because an invisible one-sample delay is
exactly the kind of thing that produces a complaint about "weird phasing" six
months later:

```
│   FX2 ◄─╮  feedback              │
│   FX1 ──╯  +1 sample             │
```

A loop with gain ≥ 1 will run away. It saturates into the soft clip and
screams rather than wrapping to noise — which is what feedback is *supposed*
to do on a drone box, and is why the accumulators are clamped rather than the
routing restricted.

> **Why not restrict it?** An earlier design only allowed cables pointing
> right, to avoid feedback entirely. That is a fine rule for a mixing desk and
> the wrong one for an instrument: refusing to let someone patch a comb into
> an overdrive and back is not safety, it is a missing feature. The real
> hazard was never the loop, it was the *block-sized* delay an earlier
> implementation would have given it — 5.8 ms, a slapback echo at 172 Hz.
> Evaluating per sample removed the hazard, so the restriction had nothing
> left to justify it.

### ENV — Envelope *(Subject: voice 1–4)*

AHDSR, one per voice. The button is printed ENV and it is the envelope, which
is the version of this that needs no explaining.

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- |
| 1 **ADSR** | ATTACK | DECAY | SUSTAIN | RELEASE |
| 2 **HOLD** | HOLD | — | — | — |

```
┌────────────────────────────┐
│ ENV · ADSR           1/2   │
│ VOICE 1                    │
├────────────────────────────┤
│  ATK   DEC   SUS   REL     │
│  008   040   127   020     │
│                            │
│      ╱‾‾‾╲___________      │
│     ╱               ╲      │
│    ╱                 ╲     │
│   A  H   D    S      R     │
└────────────────────────────┘
```

The four everyone expects sit on page 1. **HOLD is on page 2 because it is
the least-reached of the five**, not because it matters least — a page with
one knob on it is honest about that, and the alternative was cramming five
controls onto four knobs.

Every time segment spans **1.9 ms to 32.4 s**. SUSTAIN is a level, not a
time.

**Why HOLD at all.** A long attack straight into a decay never arrives
anywhere: the two curves meet and the peak is a corner you cannot hear. A
hold segment gives the top of a swell somewhere to sit, which on a drone
machine is most of the point. It also makes attack-decay-with-no-sustain
usable as a percussive hit.

The curve drawing under the values redraws live, with the current stage
marked — on a 240×240 screen there is room to show the shape you are editing,
and an envelope is the one parameter group where the picture *is* the
parameter.

Defaults are an organ: quick attack, no hold, full sustain, short release. An
instrument you switch on should make a sound when you press a key rather than
fading in politely, and SUSTAIN at full means DECAY does nothing until asked.

### MTX — The modulation matrix *(Subject: slot 1–32)*

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- |
| 1 **MATRIX** | SOURCE | TARGET | CURVE | AMOUNT |

**One page, thirty-two slots, four knobs.** SELECT picks the slot — it is an
instance, like a voice or a band, which is what SELECT means everywhere else —
and the table is drawn in a seven-row window with a live bar per row.

This replaced three pages of nine fixed destinations where a knob set a depth
and the source lived under SHIFT. Two things were wrong with that, and only
one of them was the shape: the single most important fact about a routing —
what is driving it — was invisible until you held a modifier; and the
destinations were fixed and per-voice, so nothing could reach an effect, a mix
bus or the master.

Targets are a flat byte, **139 of them**, grouped so SHIFT + the target knob
jumps a whole instance. `fm1_modtgt_decode()` owns that layout and nothing
else may.

**SHIFT is genuinely unused on this page**, which is the invariant doing its
job: four knobs, four controls, nothing borrowed.

> The menu was called **MOD** until the panel was reorganised. It holds the
> matrix and nothing else, and sitting next to a key called MENV it was two
> names for one idea.

### LFO — Four shaped modulators *(Subject: LFO 1–4)*

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 | ALGORITHM |
| --- | --- | --- | --- | --- | --- |
| 1 **LFO** | RATE | AMOUNT | PHASE | POLARITY | wave |
| 2 **MOVE** | JITTER | ENERGY | TRIGGER | WAVE | — |

One LFO per page, selected with SELECT. Waves: SINE, TRIANGLE, SAW, RAMP,
SQUARE, SAMPLE&HOLD, SMOOTH RANDOM. S&H is a wave rather than a separate
module — same cost, one less concept, and you can have four of them.

LFOs are **global**, shared by all voices, because per-voice independence
already exists: the drift is per-voice and free-running. Shared LFOs give the
opposite and more useful thing — coherent movement across every voice.

The body draws all four as live columns. A modulator you cannot see is one you
have to guess at, and at the slow end of this range a full cycle takes a
hundred seconds — so guessing is not a thing anyone does twice. Showing all
four together also surfaces what the numbers hide: whether two of them happen
to be moving in step.

### MENV — Four modulation envelopes *(Subject: envelope 1–4)*

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 | ALGORITHM |
| --- | --- | --- | --- | --- | --- |
| 1 **EN** | ATTACK | DECAY | SUSTAIN | RELEASE | trigger |
| 2 **EN SHP** | HOLD | ATK CURVE | REL CURVE | LOOP | trigger |

Laid out like ADSR and HOLD because they are the same controls and should not
need learning twice, and drawn with the same curve.

**These were pages 3 and 4 of the LFO menu**, which is why they now have a key
of their own. The grouping had a real argument behind it — these and the LFOs
are both *modulators*, where ENV is the contour wired to a voice's amplitude,
and what decides the menu is not whether a thing is an envelope but whether it
is wired to the loudness. That argument is still true. What it does not
survive is a **button**: a key marked LFO that opens an envelope breaks
invariant 2 as surely as a knob labelled CUTOFF that sets a delay ratio.

### GLO — Global *(no Subject)*

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- |
| 1 **OUTPUT** | MASTER | SPREAD | — | — |
| 2 **TUNE** | TRANSPOSE | FINE | — | — |

Stereo width is **not** here. It is an effect type on an FX channel, so it can
be placed anywhere in the patch — on one voice's send, or across the whole
mix — rather than being a single global setting at the end of the chain.

### PATCH — The instrument, and whether it is written down *(no Subject)*

| Page | KNOB1 | KNOB2 | KNOB3 | KNOB4 |
| --- | --- | --- | --- | --- |
| 1 **HOME** | — | — | — | — |
| 2 **STORE** | — | — | — | — |

No knobs on either: everything here is a readout, and a knob that edited
something on an overview page would make it an edit page with a picture.

**HOME** is the page the device boots into and the one that is on screen while
you are playing rather than editing. Every voice at once: note, shape, a live
meter, and — when a voice is silent — *why*. `MUTE`, `SOLO` on the voice
causing it, or `----` for an unplugged destination. Those are three different
problems with three different fixes and a silent voice looks identical in all
of them. Underneath: headroom, and the unsaved marker in words.

**STORE** is the decision, not a file browser — there is one slot, because a
patch is **719 bytes** and the settings sector is 256 (section 10, open
decision 4). It says whether the sound on the instrument right now survives the power
being pulled, how to make it survive, and **why that is not automatic**: a
flash erase masks interrupts for 17.4 ms and a drone never stops to let it
happen, so the write is audible every time. A player who knows that saves
between phrases; one who does not thinks the instrument glitched.

**A program change does not appear on this menu, and that is correct.** Since
2026-12-10 the device reports an incoming MIDI program change to the host and
the host answers with a patch, which lands on a clock-counted boundary. There
is no slot on the instrument to show and no decision for the player to make at
the panel: the bank lives in the plugin, the choice was made when the set was
built, and the only thing the device contributes is *when*. HOME shows the
result the same way it shows any other patch change. See
`docs/BRIDGE_PROTOCOL.md`.

> **HOME and SAVE used to be two buttons.** HOME spent one on a single page of
> text; SAVE spent one on a page that drew nothing whatsoever. See section 4.

---

## 6. Screen layout

240×240, fixed zones. Nothing outside its zone.

```
┌────────────────────────────┐
│ EDIT · BRAIDS        1/2   │  20px  menu · page, page N/M
│ VOICE 1                    │  18px  subject (blank if none)
├────────────────────────────┤
│                            │
│   TIMBR COLR   FM   MOD    │  one row of four labels
│    064   064  +16  ----    │  one row of four values
│                            │  124px free for page content:
│   SHAPE  09 TRIPLE SAW     │  enum, meters, routing
│                            │
├────────────────────────────┤
│ ▚▚▚▚▚▚▚▚ keys ▚▚▚▚▚▚▚▚▚▚▚ │  30px  keyboard, lit = sounding
└────────────────────────────┘
```

* The four labels sit **over** their values, physically under their knobs.
* A value being edited inverts for 400 ms, so you can see which knob moved.
* `----` means the knob is inactive on this page.
* Bipolar values show a sign; unipolar never does.

### The value column is seven characters

`FONT_S` is **monospace at 8 px** — `FONT_S_ADV` is 8 for every glyph, whatever
the "proportional" in `felucca_font_t`'s comment suggests — and `COL_W` is 60.
So seven characters fit and the eighth is clipped. Every format below is sized
to that.

**Four significant figures, then a unit.** Three cannot show a fine edit: a
1/128-semitone step at 1 kHz is half a hertz, invisible in `1.0k` and one digit
in `1046Hz`. Four figures plus a two-character unit is exactly seven.

```
  12.95Hz   130.7Hz   1316Hz   13.26k      cutoff, across its range
  9.531ms   253.4ms   2.453s   32.40s      an envelope segment
```

### Where a fraction goes

> **A fraction of a *step* is only ever shown on a value that has no unit of
> its own. Where there is a real unit, the fraction goes *inside* it.**

`064.4` on TIMBRE is honest — a step is the only unit TIMBRE has. The same
suffix on a cutoff was not. A cutoff's unit is the hertz; the engine resolves
it to 1/128 of a semitone, and what a player wants to read is the frequency the
gesture produced, not how far between two table entries it landed.

This replaced a suffix that appended `.37` to an **already formatted** value,
unit and all — so a cutoff read `12.5k.37`: eight characters in a
seven-character column, two decimal points, and a fraction-of-a-step stapled to
a frequency. It was clipped on every unit-bearing control.

### The screen quantised what the engine does not

Every unit formatter now reads the **Q8 accumulator** rather than the byte, and
interpolates its table the same way the engine interpolates its own. Turning
SHIFT + CUTOFF through one semitone reads

```
  414.5Hz -> 420.9Hz -> 427.2Hz -> 433.6Hz -> 440.0Hz
```

where it used to read `415Hz` four times and then jump.

> **The interpolation is not the problem, and it is worth recording that it
> was measured rather than assumed.** `fm1_tpt_g` lerps `tan(pi·fc/fs)`
> between 129 per-semitone table entries. Against the shipped table that is
> accurate to **0.72 cents across the whole musical range** — 0.67 at 13 Hz,
> 0.74 at 1.7 kHz — rising to 7.5 cents only at 18 kHz, where nobody is
> hearing pitch. The engine's cutoff resolution is **0.78 cents**. What a
> player felt as stepping was the screen showing whole semitones and the knob
> moving in them.

### Every page draws something

**Seven of the twenty-three pages used to draw nothing at all** — PITCH, F1,
SLOT, F2, AMP, GLOBAL and the old SAVE page each matched no branch in
`ui_draw_body` and left the whole 118 px body black. More than a third of the
instrument was a header, four values and an empty screen. One of them, SLOT,
had a comment in `fm1_pages.h` *promising* a picture ("the body draws the
chain with the selected stage marked") that was never written.

The rule now: **a page body answers the question its knobs are for.**

| Page | The body |
| --- | --- |
| **HOME** | the three voices — note, shape, why one is not being heard, a live meter each — then headroom and the unsaved marker |
| **STORE** | saved or not, how to write it, and that a write drops audio for 17 ms |
| **PITCH** | each voice's pitch and detune in cents and hertz, and **the beat period of every pair** |
| **F1 / F2** | the response cartoon, with the *other* filter ghosted behind it and the audible sum on top |
| **SLOT** | the voice chain end to end, boxed on the selected slot |
| **AMP** | level, output meter, pan position, drive, destination |
| **GLOBAL** | master, sum meter, and the stereo field as one picture of SPREAD against HAAS |

The PITCH page is the one worth singling out. This is a three-voice drone
machine, and what a few cents of detune produces is not a pitch — it is a
**beat**, a slow swell as two waves walk past each other. Two voices seven
cents apart at C3 beat once every four seconds. That rate *is* the sound the
DETUNE knob sets, and the screen used to say `064` and leave the player to
count it by ear. It is now printed as a period per pair, because "4.2 s" is
something you can hear and count and "0.24 Hz" is something you then have to
divide — the same choice `ui_rate` already makes for a slow LFO.

### What a repaint costs, and the rule that keeps it affordable

A repaint blocks the main loop on SPI, and the main loop is the only thing
draining MIDI. So **every picture is a latency decision.**

Two caches make the live pages affordable, and both are generalisations of
fixes that already existed for one page each:

* **A bar only paints the pixels that changed.** A meter has `w`
  distinguishable states, so quantise to the pixel, remember the last fill,
  and repaint only the span between old and new. A steady drone costs nothing.
* **A canvas is only rebuilt when its subject moved.** A body computes a
  signature over the values *its picture depends on*; labels and readouts are
  cheap and drawn every time. This retroactively fixes the EQ page, which blit
  33,600 bytes — 22.4 ms of blocking SPI — on **every detent of four knobs**,
  including the three that cannot change its shape.

Measured on the device, HOME idling with nobody touching it, peaks cleared
first:

| | worst paint | worst MIDI gap |
| --- | --- | --- |
| before | 9.710 ms | 1.893 ms |
| after | **2.188 ms** | 2.551 ms |

and the page now carries three live meters where it carried two rows of text.
0 late blocks in 8,997, 0 gaps over 1 ms, 0 UAC frames missed.

> The gap went *up* slightly and that is expected: the old page made a few
> large transfers, the new one makes many small fills, and each `lcd_fill`
> costs a window command plus its data between pump calls. 2.551 ms is well
> inside the 5.804 ms block.

## 7. LED conventions

| LED | Meaning |
| --- | --- |
| Menu button | lit = this menu is open; **blinking = more pages behind it** |
| SEL (SHIFT) | lit while held |
| PLAY | lit = Subject voice sounding; blinking = soloed |
| key LEDs | lit = a voice is sounding that note |
| OCT− / OCT+ | lit when the voice can still go that way (not at a limit) |

The blinking menu button is the only hint that a menu has more than one page,
so it is not decoration — without it, pages beyond the first are invisible.

---

## 8. Keys

| | |
| --- | --- |
| key | set the Subject voice's note, and latch it on |
| SHIFT + key | set the note **without** un-muting — audition routing silently |

A note-off never stops a voice. This is a drone machine: a note is a decision
to sound, not a gesture held down. Voices stop with PLAY, or MIDI CC 123.

---

## 9. Consequences for MIDI

Because every Parameter is declared once in a table carrying its label,
range, default and CC number, these stay in step by construction:

* the knob that edits it,
* the label on the screen,
* its MIDI CC,
* its byte in the saved patch.

Voice Subjects map to MIDI channels 1–4, LFO Subjects and Global to channel 16
(`docs/MIDI_SPEC.md`).

---

## 10. Open decisions

1. ~~**SHIFT placement**~~ — **closed.** It is bot 1, the Elektron FUNC
   position, decided by playing as this entry asked. See section 4.
2. **The overlay artwork** is not drawn yet. The button map above is what it
   has to carry.
3. **Haas widening** is specified but not built. When it lands a voice becomes
   genuinely stereo, which is what the MONO switch on MIX page 3 is for —
   mono-compatibility has to be checkable from the panel before it ships.
4. **Patch slots** — how many fit in the 256-byte settings sector. One full
   patch is ~149 bytes, so the sector holds exactly one. Multiple slots need
   a second flash sector or a smaller patch format.
