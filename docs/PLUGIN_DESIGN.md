<!-- SPDX-License-Identifier: GPL-3.0-only -->

# MD-One Bridge — visual and interaction design

A plan for what the plugin should look like and how it should feel. It is a
plan to be executed, not a manifesto. Everything in it is drawable with JUCE
graphics primitives and layoutable through the existing `kRules` table; no
asset pipeline, no image files, no rendering engine the plugin does not have.

Scope: `plugin/`. The instrument's own panel UX lives in `docs/UX_DESIGN.md`
and is a different document owned by a different session — this one does not
touch it and does not propose changes to it.

---

## 1. The position

**MD-One Bridge is a patch sheet for a drone instrument, not a picture of a
synthesiser.** The FM-1 running this firmware is a real instrument — 27 keys,
14 buttons, 7 encoders, a MASTER knob, a 240×240 screen — and it is played
with hands on a panel. The plugin is a *different instrument for a different
pair of hands*: a mouse, a DAW, and a drone that is already sounding. It is
not a photograph of the panel, and that is not because the panel is crude. It
is because a plugin that photographs a panel inherits every compromise the
panel made for its own geometry and gives nothing back for them.

What the plugin has that the panel cannot have is **simultaneity**. The panel
shows four knobs of one page at a time; the plugin can show a whole voice, all
three voices, the eight modulators and the filled rows of the matrix at once.
That is the entire value proposition and the whole design follows from it:
*see the state of the instrument; change any of it without navigating.*

Who it is for: someone who leaves a drone running for twenty minutes and
sculpts it — reaching for a filter while the thing is already sounding, not
building a sound from silence. The feel is **a console, not a front panel**:
flat, dense, quiet, typographically disciplined, with colour used only where
colour carries information. Nothing moves on screen unless the instrument
moved.

---

## 2. References — what is taken, what is refused

| Taken from | Exactly what |
|---|---|
| **u-he (Diva, Hive, Zebra)** | A section's identity is carried by its **panel tint**, so the eye finds FILTER without reading the word. Applied flat: an 8 % hue wash over the group's background plus a 2 px saturated top edge. The tab button carries the same hue, so the tab bar and the page agree before you read either. |
| **Valhalla** | Hierarchy made entirely of **type size, weight and spacing** — no boxes, no bevels, no borders to separate things that spacing already separates. Valhalla earns this with 10 parameters; the technique is worth more here, not less, because 494 borders is 494 cages. |
| **FabFilter (Pro-Q, Pro-C)** | The **drawing is the control**. The amp envelope is an ADSHR curve you drag, not five rotaries; an LFO is its waveform with JIT/SLEW/POL actually applied. Both are `juce::Path` and no new data. |
| **Xfer Serum / Vital** | The **gesture**: drag a source chip onto any control and the routing exists; the control then wears a coloured arc showing depth. |
| **Bitwig** | A modulator's **colour propagates to everything it reaches**. LFO2 is one hue, everywhere in the plugin, for ever. |
| **Elektron Overbridge, Access Virus Control** | The one reference that shares this plugin's actual problem: a hardware instrument moving underneath the window. Connection state is **always on the face and never a dialog**; hardware-originated changes are visible as they land. |
| **Arturia** | One idea only: the **collapsed advanced drawer**. Filter poles, envelope curves, LFO jitter and the second-through-fourth output cables fold away by default and unfold per group. |
| **Audio Damage** | Restraint. The closest existing product to the right visual answer: flat, typographic, no skeuomorph, legible at density. |
| **Mutable, Make Noise** | Naming discipline. A control called `TIMBRE` is called `TIMBRE` and is not explained. The device's vocabulary is the plugin's vocabulary. |

| Refused | Why |
|---|---|
| **Skeuomorphism of any kind** (u-he's and Arturia's main act) | Every pixel of bevel, screw, brushed metal or knob-cap highlight is paid 494 times. It also fights the one thing this UI must do, which is state a fact clearly. |
| **A picture of the FM-1** | The owner was explicit, and the argument holds on its own: the panel's shape is the consequence of seven encoders and a page model. Reproducing it would import the menu diving without importing the reason for it. |
| **Serum/Vital's modulation *model*** | In Serum a row is created by the gesture and can be compacted away. Here a row is a **fixed, addressable resource** — 32 of them, each a published parameter triple and a live automation lane. Rows must never move, never auto-compact, never sort. The gesture is kept; the model underneath it is not. |
| **Bitwig's modal "click modulator, then click targets"** | A mode whose state is invisible from the controls it affects. This plugin already has FOLLOW, SUBSCRIBE and HELD-patch to keep straight; it does not need a fourth modal state. |
| **Reaktor / Max patch-cable graphs** for the matrix | 32 rows against 207 targets as a node graph is unreadable, and the drone engine's topology is fixed anyway. The table is the better instrument. |
| **Valhalla's "everything on one screen"** | Possible at 10 parameters. At 494 the honest answer is a digest page plus complete detail pages, not a heroic single screen. |
| **FabFilter's analyser as a template** | `processBlock` passes the buffer through untouched; the plugin has no audio and must not pretend to. |

---

## 3. Where the mirror breaks

Today the tabs mirror the device's menus. That was the right first move, and
it is now the wrong steady state, for three reasons that have all strengthened
since `kRules` was written:

1. **The menus are a consequence of the page model**, not of the instrument.
   `FM1_KNOBS` is 4; the screen is 240×240; a menu key selects a page of four
   knobs with a SELECT for its subject. None of those constraints exist in a
   1440 px window.
2. **The owner considers the menu diving a weakness of the device**, and a
   separate session is reworking the device's menus. A plugin pinned to
   today's menus is chasing a target that is being moved on purpose. Breaking
   the coupling now is cheaper than breaking it later.
3. **Muscle memory is worth less than it looks.** What a player actually
   remembers is the *vocabulary* — `TIMBRE`, `F1CUT`, `S2P1`, `MTX` — and the
   *order within a group*, which is signal flow and is good. Nobody's thumbs
   remember that ENV is a different key from MENV.

So: **keep the words and the within-group order; break the navigation freely.**

### Kept

- Every control name exactly as the device spells it. No second vocabulary.
- Group order inside VOICE: `OSC → PITCH → FILTER 1 → SLOTS → FILTER 2 → EQ
  → AMP → ROUTE`. That is signal flow and is already right.
- FX's shape: `TYPE` and the four output cables, then the 16 slots with
  **P1 = MIX first**. The device put MIX on the first knob because it is the
  control you reach for while listening; that reasoning survives the move.
- Four controls to a row inside a group, where a group is a device page.
  `FM1_KNOBS` happens to also be a good grid.
- `MASTER` and `OUT GAIN` visible on both the mix sum and the global strip.

### Broken

| Change | Why |
|---|---|
| **ENV folds back into VOICE.** | The device separates the amplitude envelope from the modulation envelopes because a menu key had to choose. 8 controls × 3 voices do not earn a tab; the amp contour belongs in the voice strip, drawn as a curve. |
| **LFO + MENV merge into one `MOD` tab.** | This reverses a split the firmware just made, and the reversal is legitimate: the device needed two keys because a key selects *a page*. The plugin shows all eight modulators at once, which is exactly how a drone's movement gets set up — you are comparing an LFO's rate against an envelope's decay constantly. One tab, two sections. |
| **GLOBAL dissolves.** | `SPREAD` and `HAAS` are stereo-image controls and belong in the master strip on MIX, beside `MASTER` and `OUT GAIN`. A tab for two controls is a tab that teaches people to ignore the tab bar. |
| **VOICE shows all three voices, not one with a selector.** | This is a drone. The voices are always sounding together and the musical act is balancing them — detune beating against the comb, levels, pans. SELECT is a four-knob workaround. Three columns side by side; the selector survives only as *focus* (click a column header to expand it full width). |
| **Device / Librarian / Telemetry / All leave the tab bar** for a drawer. | They are plugin utilities, not instrument pages. Mixing two tiers of thing in one tab row is why there are eleven tabs. |
| **`OTHER` appears as a badge, not a tab.** | It must never be removed — it is the safety net for a firmware that grew a control — but it is empty 99 % of the time. A count badge on the connection strip that opens the drawer is the honest form. |

Net: **six tabs** — `PATCH · VOICE · MOD · MATRIX · FX · MIX` — plus a drawer.

### The click budget, stated

| Depth | What is there |
|---|---|
| 0 | `PATCH`: the ~40 controls that define what the sound *is*, plus the filled matrix rows and the modulators' shapes. |
| 1 | Every page. Every control on VOICE / MOD / MATRIX / FX / MIX. |
| 2 | A group's collapsed **advanced** row: filter poles, envelope curves, LFO JIT/ENG/SLEW/POL/TRIG, output cables 2–4, EQ band detail. |
| 3 | The drawer: Device, Librarian, Telemetry, All-parameters, Other. |

Nothing is deeper than three. There is no global simple/advanced mode switch —
per-group collapse instead, because a global mode means you must remember
which mode you are in to know whether what you are looking at is everything.

---

## 4. Window and layout

**Default 1440 × 900. Minimum 1180 × 720. Maximum unchanged.** 1440 because a
matrix row needs ~900 px for a legible SOURCE/TARGET pair plus a centre-origin
amount bar, and because three voice columns at 440 px plus rails is 1440. The
minimum is set at the point below which a matrix row would have to reflow —
a row that reflows is a row you cannot scan down.

```
┌───────────────────────────────────────────────────────────────────────────────┐
│ MD-ONE  ● LIVE   drift-02 ▾    [ FOLLOW DEVICE │ hold project ]   ◆  ⚙  ⚠3     │ 34
├───────────────────────────────────────────────────────────────────────────────┤
│ ⚠ "bell-04" is HELD and has not been sent.            [ Send ]  [ Follow ]     │ 0 or 40
├───────────────────────────────────────────────────────────────────────────────┤
│  PATCH    VOICE    MOD    MATRIX    FX    MIX                        ⌕ search  │ 30
├───────────────────────────────────────────────────────────────────────────────┤
│                                                                               │
│                              (the page)                                       │
│                                                                               │
└───────────────────────────────────────────────────────────────────────────────┘
```

The connection strip is permanent. In it, left to right:

- **status dot + word** — `LIVE` / `OFFLINE` / `BUSY` / `MISMATCH`, from
  `Fm1Bridge::Snapshot::status`, coloured as the editor already colours it.
- **patch name**, editable, with a dropdown that is the Librarian's recent list.
- **FOLLOW DEVICE / HOLD PROJECT** as a two-position segmented control with
  *words*. This is the most consequential switch in the plugin and it is a
  checkbox on page two today. A checkbox with an invisible consequence is how
  people lose patches.
- **◆ health dot** — green / amber / red, computed from the same
  `late_blocks` and `gap_big` the telemetry headline already uses. Clicking it
  opens Telemetry in the drawer.
- **⚙** opens the drawer.
- **⚠n** appears only when `Layout::unplacedCount() > 0`.

The **held-patch bar** is the one thing that may push the page down. It exists
today as a banner on the Device page; it belongs on the face. It is the state
in which the plugin and the instrument are knowingly telling two different
stories, and that must never be two clicks away.

---

## 5. The pages

### 5.1 `PATCH` — the first screen

Not a device menu. A digest, built entirely from controls that also exist in
full on the detail pages — no parameter lives only here.

```
┌─ VOICE 1 ────────┬─ VOICE 2 ────────┬─ VOICE 3 ────────┬─ MODULATORS ───────┐
│  SHAPE  TRIPLE▾  │  SHAPE  VOWEL ▾  │  SHAPE  HARM  ▾  │ LFO1 ╱╲╱╲  0.21 Hz │
│                  │                  │                  │ LFO2 ╱‾╲╱‾ 0.03 Hz │
│  (○)  (○)  (○)   │  (○)  (○)  (○)   │  (○)  (○)  (○)   │ LFO3 ⎍⎍⎍⎍  2.40 Hz │
│ TIMBRE COLOR DTN │ TIMBRE COLOR DTN │ TIMBRE COLOR DTN │ LFO4 ∿∿∿∿  0.08 Hz │
│                  │                  │                  │                    │
│  (○)  (○)  (○)   │  (○)  (○)  (○)   │  (○)  (○)  (○)   │ EN1  ╱‾‾╲__        │
│ F1CUT F1RES DRIV │ F1CUT F1RES DRIV │ F1CUT F1RES DRIV │ EN2  ╱╲____        │
│                  │                  │                  │ EN3  ╱‾‾‾‾‾        │
│  ╱‾‾‾╲___  amp   │  ╱‾╲_____  amp   │  ╱‾‾‾‾‾‾  amp    │ EN4  ╱╲╱╲╱╲        │
│                  │                  │                  │                    │
│  ▮ LEVEL   ◐ PAN │  ▮ LEVEL   ◐ PAN │  ▮ LEVEL   ◐ PAN │                    │
├──────────────────┴─────────┬────────┴──────────────────┴────────────────────┤
│ FX1 REVERB ▮ │ FX2 DELAY ▮ │ FX3 ---- ▮ │ FX4 COMB ▮ │  MASTER ▮  SPREAD (○)│
├────────────────────────────┴─────────────────────────────────────────────────┤
│ ROUTING — 6 of 32                                            [open matrix →] │
│  01 ●LFO1 → ALL PITCH   +22    04 ●VEL  → ALL LEVEL  +48                     │
│  02 ●DRIFT→ V2 F1CUT    −31    05 ●LFO3 → EN2 ATK     +9                     │
│  03 ●EN1  → FX2 DECAY    +9    06 ●RNDQ → V1 PITCH   −40                     │
└──────────────────────────────────────────────────────────────────────────────┘
```

The upper grid is deliberately **8 columns of (3 knobs + 1 fader)** — three
voices, four FX channels, one master. See §8: that is the geometry of the
control surface this is going to be played from, and it is also just a mixer,
which is what a drone instrument wants. The coincidence is free and the
mapping becomes obvious rather than needing a mapping view.

### 5.2 `VOICE` — three columns, with focus

Three strips of the full 54-control voice, each ~440 px, groups stacked in
device order. Clicking a strip header expands that voice to full width and
collapses the other two to a 40 px spine showing name and level; clicking the
spine swaps focus. The existing per-voice filtering in `SynthPage::buildControls`
already does the work — it just needs to be run three times into three columns
instead of once.

```
┌─ VOICE 1 ──────────────────┬─ VOICE 2 ──────┬─ VOICE 3 ──────┐
│ ▔▔ OSC ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │ ▔▔ OSC ▔▔▔▔▔▔▔ │ ▔▔ OSC ▔▔▔▔▔▔▔ │  amber edge
│  SHAPE ▾ TRIPLE SAW        │                │                │
│  (○)   (○)   (○)   (○)     │  ...           │  ...           │
│ TIMBRE COLOR  FM    MOD    │                │                │
│  (○) DRIFT RATE            │                │                │
│ ▔▔ PITCH ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │
│  (○) OCTAVE (○) DETUNE     │                │                │
│  (○) GLIDE                 │                │                │
│ ▔▔ FILTER 1 ▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │  green edge
│  TYPE ▾  (○)  (○)  (○)     │                │                │
│          CUT  RES  MIX     │                │                │
│  ▸ advanced (POLE)         │                │                │
│ ▔▔ SLOTS ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │
│ ▔▔ FILTER 2 ▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │
│ ▔▔ EQ ▔▔▔▔▔▔▔ 3 bands ▔▔▔▔ │                │                │
│ ▔▔ AMP ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │  blue edge
│   ╱‾‾‾‾╲______             │                │                │
│   A  H  D  S  R  (draggable curve + 5 small knobs under it)  │
│  ▸ advanced (MODE ACRV RCRV)                                 │
│  (○) DRIVE  ▮ LEVEL  ◐ PAN  [MONO]                           │
│ ▔▔ ROUTE ▔▔▔▔ 4 cables ▔▔▔▔ │                │                │
└────────────────────────────┴────────────────┴────────────────┘
```

### 5.3 `MOD` — eight modulators, all visible

Four LFO modules in a row, four envelope modules under them. Each module is
~340 × 170: a drawn shape at the top (the actual waveform with MODE, POL, JIT
and SLEW applied, or the ADSHR contour with ACRV/RCRV), the three or four
primary knobs under it, a `▸ advanced` for the rest, and a **source chip in
its header** with the modulator's hue — which is both the legend for that hue
and the drag handle.

The drawings are `juce::Path` built from values the plugin already holds. They
show *shape*, not phase. See §9 on why nothing here animates.

### 5.4 `MATRIX` — the hard one

Today: 32 identical rows, each four widgets, and a 207-item flat dropdown for
TARGET. Four things are wrong with it and each has a specific fix.

```
 MATRIX                              6 of 32 in use      [☑ collapse empty]
 ●LFO1 ●LFO2 ●LFO3 ●LFO4 ●DRIFT ●VCA ●EN1 ●EN2 ●EN3 ●EN4 ●VEL ●KEY ●RND ●RNDQ
┌────┬──────────┬────────────────────┬──────┬──────────────────────────────┐
│ 01 │ ● LFO1   │ ALL PITCH        ▾ │ LIN ▾│         ▕███████▏      +22   │  28px
│ 02 │ ● DRIFT  │ V2 F1CUT         ▾ │ EXP ▾│  ███████▏              −31   │
│ 03 │ ● EN1    │ FX2 DECAY        ▾ │ S   ▾│         ▕██▏            +9   │
│ 04 │ ● VEL    │ ALL LEVEL        ▾ │ UNI ▾│         ▕████████████▏ +48   │
│ 05 │ ● LFO3   │ EN2 ATK          ▾ │ LIN ▾│         ▕█▏             +3   │
│ 06 │ ● RNDQ   │ V1 PITCH         ▾ │ LIN ▾│    █████▏              −40   │
├────┼───────────────────────────────────────────────────────────────────── ┤
│ 07 │ ─                                                                   │  16px
│ 08 │ ─                                                                   │
│ …  │                                                                     │
│ 32 │ ─                                                                   │
└────┴─────────────────────────────────────────────────────────────────────┘
          ╰─ hovering row 02 ─╴ VOICE ▸ FILTER 1 ▸ CUT   (click to go there)
```

**1. Empty rows collapse.** A filled row is 28 px and tinted at 6 % with its
source's hue; an empty row is a 16 px dim line with its slot number. Six
filled plus twenty-six empty is 584 px and fits without scrolling. This single
change is the difference between a table and a wall.

**2. TARGET is a hierarchical popup, and the hierarchy is free.** The 207
targets are not a flat list — the firmware composes them
(`fm1_modtgt_decode`) out of 9 categories and 25 instances, and the names it
sends already carry that structure: `"V2 F1CUT"`, `"ALL PITCH"`,
`"FX3 DECAY"`, `"EN2 ATK"`. So the plugin splits each label at its first
space, groups by prefix in the order the labels arrive, and builds
`juce::PopupMenu` submenus. No table, no firmware change, and it survives a
firmware that adds a category.

```
  ───               V1  ▸  PITCH TIMBRE COLOR LEVEL F1CUT F2CUT S1P1 S2P1
  V1  ▸                    PAN FM MOD F1RES F2RES DRIVE S1P2 S2P2
  V2  ▸             FX1 ▸  MIX  DECAY  SIZE  DAMP  ----  ----  ...
  V3  ▸             EN2 ▸  ATK HOLD DEC SUS REL ACRV RCRV
  ALL ▸             GLOBAL ▸ MASTER SPREAD GAIN
  FX1 ▸  FX2 ▸  FX3 ▸  FX4 ▸   MIX1 ▸ … MIX4 ▸   LFO1 ▸ … LFO4 ▸   VCA1 ▸ …
```

Plus **typeahead**: click-and-type on the target field filters, parsing
through `Fm1Parameter::getValueForText`, which already speaks the enum labels.
`f1cut` finds all three voices' entries.

The widget replacing `juce::ComboBox` here is a small `ParamChoiceButton` that
calls `beginChangeGesture` / `setValueNotifyingHost` / `endChangeGesture`
directly. That keeps the single-door invariant intact (§9) while dropping
`ComboBoxParameterAttachment`, which cannot express a submenu.

**3. SOURCE is a coloured chip**, not a dropdown — 15 entries is a fine flat
popup, and the chip is what makes the hue legible everywhere else in the
plugin.

**4. AMOUNT is centre-origin.** The parameter is `K_BIP`, `max 127`, default
`64` — bipolar with a centre detent — and today it is drawn as a plain
left-filling slider, which says the wrong thing. Draw it from the centre: a
detent tick at zero, fill left for negative and right for positive, the signed
number in mono at the right. Double-click already returns to the device's own
default via `setDoubleClickReturnValue`. Shift-drag for fine.

**Hover a row** and a breadcrumb appears naming where that target lives
(`VOICE ▸ FILTER 1 ▸ CUT`); clicking it navigates there and flashes the
control. **Right-click any control anywhere** and the menu lists what reaches
it (`Modulated by: LFO1 +22 · DRIFT −31`) with jump-to-row items, plus
`Send to matrix…` which fills the lowest-numbered empty row with that target.
**Drag a source chip onto any control** does the same in one gesture. If no
row is free, say so — never silently steal a row.

**Rows never move.** No sorting, no compaction, no reordering, ever, because a
row index *is* a published parameter triple and a live automation lane. The
display collapses empties; the underlying 32 slots are a fixed addressable
resource and the UI must not imply otherwise.

### 5.5 `FX` — four channels, type-aware

Channel selector at top (already discovered by `Layout::build` as
`sharedInstance`). Then `TYPE` large and prominent — it is the control that
renames 16 others — the four output cables (cable 1 open, 2–4 in
`▸ advanced`), and the 16-slot grid 4 × 4 with **P1 = MIX in the first
position**.

Inert slots (`kCtrlInert`, currently 48 of 64) **collapse to a dim placeholder
tile in their own position**. They are not removed and not moved: the slot
number is their identity, the address is published, and the automation lane is
real. A reverb's twelve live slots then read as twelve rather than as sixteen
with four odd ones.

### 5.6 `MIX` — four buses and the sum

All four channels at once (8 controls — they were never worth a selector), plus
the master strip absorbing `MASTER`, `OUT GAIN`, `SPREAD` and `HAAS` from the
dissolved GLOBAL tab.

> **Bug found while reading `kRules`.** The README claims `MASTER` appears on
> both MIX/SUM and GLOBAL as "one parameter, two widgets, kept in step by the
> attachment". It does not: `Layout::build` sets `placed[i]` on first match, so
> the MIX rules claim GLOBAL controls 0 and 3 and the GLOBAL rule only ever
> gets 1 and 2. Either the claim or the code is wrong. The fix is a
> `bool shared` field on `LayoutRule` that skips the `placed[]` check —
> JUCE attachments genuinely do keep two widgets on one parameter in step, so
> the claim is the one worth making true.

---

## 6. The visual language

### Colour

Base ramp (the existing family, formalised):

| Token | Value | Use |
|---|---|---|
| `bg.app` | `#121416` | behind everything |
| `bg.page` | `#191c1f` | a tab's content area |
| `bg.group` | `#1f2328` | a group box, before its tint |
| `line` | `#2b3137` | the only line colour; used sparingly |
| `text.primary` | `#e3e8ec` | values, names |
| `text.secondary` | `#8c969e` | captions |
| `text.dim` | `#5c656c` | inert slots, empty matrix rows |

**Section tint.** Each section gets a hue applied as an 8 % wash over
`bg.group` plus a 2 px fully-saturated top edge, and its caption in the same
hue at 70 %. That is it — no border, no rounded cage. The tab button carries
the same hue.

| Section | Hue |
|---|---|
| OSC / PITCH / voice character | amber `#d9a441` |
| FILTER 1, FILTER 2, EQ | green `#5fb87a` |
| AMP / ENV | blue `#5fa8d3` *(already in the code)* |
| MOD — LFOs and mod envelopes | violet `#9b7fd4` |
| MATRIX | magenta `#cc6f9e` |
| FX, SLOTS | teal `#49b5b0` |
| MIX, ROUTE, master | slate `#7f8c99` |
| device-originated events | cool white `#cfe3ee` |

**Source hues** are a separate, fixed 14-entry ramp (LFO1–4, DRIFT, VCA,
EN1–4, VEL, KEY, RND, RNDQ) and must not be confused with section hues. The
rule that keeps them apart: **section hues appear only as desaturated
backgrounds; source hues appear only as saturated foreground** — chips, arcs,
row tints at 6 %. Two implementers will get this wrong unless it is stated.

**Never encode state in hue alone.** A modulated control also carries a tick
mark outside its arc; an in-flight value also changes weight; a source chip
carries its name, not just its colour.

### Typography

Two families, and the split is semantic:

- **Sans** for names. Captions `11 px` ALL CAPS with `+0.5 px` tracking —
  this is what the device does and it reads as instrument rather than as app.
  Group titles `12 px` semibold. Tab buttons `13 px`.
- **Monospace for every number** — values, the matrix amount, telemetry,
  addresses. The consoles already use `Font::getDefaultMonospacedFontName()`;
  extend it to all 494 value boxes. The reason is mechanical: numbers that
  change under a 30 Hz timer must not reflow.

### Controls

| | Spec |
|---|---|
| **Rotary** | Flat ring, 2.5 px track, no bevel, no gradient, no cap. Value arc in the section hue. Modulation arcs outside it. Three sizes: **L 56 px** (the ~40 performance controls), **M 40 px** (default), **S 28 px** (advanced / trim). Knob size encoding importance does more for 494 parameters than any amount of colour. |
| **Value box** | No outline until hover or focus. Today every one of 494 carries a permanent `#343a41` border; removing it is one of the largest single noise reductions available. |
| **Combo** | Flat. Caret on hover only. |
| **Switch** | A two-position **pill with both of the device's words visible** — `SHELF ∣ HIGHPASS` — not a checkbox. The labels are already in `ParamControl::twoWayLabels`; a checkbox can only show one of them and that is why `refreshToggleText` exists. A segmented pair makes the function readable without touching it. |
| **Bar** (matrix amount, levels) | Centre-origin where the parameter is bipolar, left-origin where it is not. |

### Density

Current cell is 82 × 84 (14 px caption, rotary, 68 × 16 value box). Proposed
**M cell 76 × 72**: 12 px caption, 40 px rotary, 14 px value, 6 px gap. Four to
a row stays. Group padding 10 → 8. Target: a voice's 54 controls fit a
440 × 820 column with the advanced rows collapsed, so no column scrolls at the
default window size.

---

## 7. Bidirectionality — truth, pending, and who moved it

The machinery already exists and is correct: `deviceValue[i]` is authority,
`dirty[i]` means the host has moved on, and a write happens only when they
differ. The UI's job is to **make that invariant visible** without ever moving
a control under the user's hand.

**Three per-control states, shown at the edge, never by displacing the value:**

| State | Shown as |
|---|---|
| **Agreed** — host `==` `deviceValue` | nothing. The common case costs no ink. |
| **In flight** — `dirty` set, or sent and unacked | value text goes amber; a 3 px dot at the control's lower-right. Normally clears in well under a second, so it reads as "the cable is working". |
| **Device moved it** — a `45 CHANGE` landed | the ring flashes cool-white (`#cfe3ee`) and decays over ~600 ms. |

The flash needs one new thing: a `std::vector<std::atomic<uint32_t>>` of
"last device change at", stamped in `deviceValueArrived` and read by the
editor. Run the existing timer at 8 Hz normally and 30 Hz only while a flash
is live.

**Three states on the face**, in the connection strip:

- `LIVE · following` — connected, FOLLOW on, host and device agree.
- `LIVE · n pending` — `n` parameters where host ≠ device and the pump has not
  caught up. Transient by design; if it sticks, something is wrong and the
  number says so.
- `HELD — not sent` — the amber bar, with its Send button in it.
- `OFFLINE` — **controls stay enabled and stay editable**. The host can still
  record automation and the project is still real. Desaturate the page by
  ~25 %; do not grey out, do not disable. A disabled plugin tells the user
  their automation pass is lost, which is false.

---

## 8. The third mover: a control surface

The owner intends to drive this with an **Akai MIDImix** — 8 faders, 24 knobs,
25 buttons — alongside the plugin. With a mouse, the instrument's own panel and
a control surface all live at once, there are three things moving parameters.

### Decision: the plugin does not do MIDI mapping. The host does.

`acceptsMidi()` stays `false`. There is no learn mode, no mapping table, no
mapping view.

The argument, in order of weight:

1. **A private mapping table would be a second door into the parameter.** The
   entire no-runaway proof in `PluginProcessor.h` rests on every write going
   through `setValueNotifyingHost` — the same door automation uses, behind
   which the coalescing, the back-pressure and the echo suppression already
   sit. Host MIDI-learn goes through that door. A plugin-owned CC handler
   would not, and would need its own copy of all of it.
2. **The host's version is better than the one this plugin would ship.** Live,
   Reaper and Bitwig all persist mappings with the project and all offer
   takeover modes — pickup, value-scaling, none — which is precisely the
   knob-jump problem a MIDImix has, since it has no motorised faders and no
   position feedback. Reimplementing takeover badly is worse than pointing at
   the host's setting.
3. **It is strictly better than the direct-CC route**, which is the obvious
   alternative and is worse than it looks. `docs/MIDI_SPEC.md` is clear:
   channel 16 reaches only the first 109 globals, CC 32 and 120–127 write
   parameters there (so a DAW's transport stop moves FX4), and CC 123 is
   eaten as All Notes Off before it arrives. Channels 5–7 are complete but are
   a paged map a human has to compute. Through the plugin, all 494 are
   reachable, named, clamped, coalesced and recorded — with none of those
   hazards.

### What the plugin owes the workflow instead

**1. A global search, and it is the single highest-value feature for this.**
Host MIDI-learn works by *wiggle the control, then move the CC*. With 494
controls, finding the control to wiggle is the binding constraint on the whole
mapping session. So: `Ctrl+F` or `/` opens a command palette over the page —
type any part of a name or an address, get a ranked list, hit Enter to jump to
that page and flash the control. The `ParameterPage` filter already does the
matching; promote it from a tab to a palette.

**2. A home page whose geometry is the surface's geometry.** The `PATCH` grid
in §5.1 is **8 columns of 3 knobs and 1 fader** because that is exactly a
MIDImix. The mapping is then self-evident and needs no mapping view:

| Column | 3 knobs | fader |
|---|---|---|
| 1–3 | `TIMBRE` `COLOR` `DETUNE` of voice *n* | voice *n* `LEVEL` |
| 4–7 | FX channel *n*: slots `P2` `P3` `P4` | FX channel *n* `P1` (= MIX) |
| 8 | `SPREAD` `HAAS` `OUT GAIN` | `MASTER` |
| master fader | — | `MASTER` |

This is a channel-strip mixer, which is what a drone instrument wants
regardless of what is plugged in. That it lands on the controller's layout is
a free win, not a design that serves one $100 box.

**3. Provenance, and only two kinds of it.** Three movers do not need three
colours. The honest distinction is *which side of the cable it came from*:

- **host side** — your mouse, host automation, or a CC the host mapped to a
  parameter. Appears as a normal host move; in-flight amber while it is
  travelling.
- **device side** — the instrument's own panel, or a CC that reached the
  device directly on channels 1–7/16. Arrives as a `45 CHANGE` and flashes
  cool-white.

That is all a player needs at the control. The full history already exists and
is already good — the Device drawer's *"What moved on the device"* console —
and it stays there. No event log on the face.

---

## 9. Where the plugin must not lie

A consequence of the position in §1: this window's job is to state the
instrument's truth. Three specific refusals follow and they are not taste.

- **No animated modulation.** The plugin receives parameter values, not
  modulator outputs. It can honestly show a routing's *depth*, and it does —
  the arcs. It cannot show an LFO's *position*. It could simulate one from
  RATE/MODE/PHASE, and that simulation would be wrong within seconds: it does
  not know the device's clock phase, and `JIT` and the random modes are
  genuinely unpredictable. A moving dot that is not the instrument's dot is a
  lie on the one screen that must not tell any.
- **No meters that are not measured.** There is no audio in `processBlock`. If
  live levels are wanted, that is a firmware ask (§11), not a plugin trick.
- **No stale label shown as current.** The FX slot names follow `TYPE`, and
  Ableton Live caches parameter names at creation and never re-reads them. The
  plugin already knows both sides: `parameterDirectory()` is the set the host
  was given, `bridge().directory()` is the truth, and `descriptorGeneration()`
  already ticks when they diverge. So a slot whose live name differs from the
  published one shows the live word in device-accent with a small `*`, and a
  tooltip reading *"your host may still be showing `S02 ----`"*. That turns a
  host bug into a visible, explained fact instead of a quiet disagreement.

---

## 10. Build order

Each step ships alone, is visible, and does not require the next one.

| # | Step | What it touches | Why here |
|---|---|---|---|
| **1** | **`Fm1LookAndFeel`.** Colour tokens, two fonts, flat rotary, flat combo, pill switch, hover-only value-box outline, mono numbers everywhere. | one new file, one `setLookAndFeel` call | Zero layout change, zero risk, and the window stops looking like a form the first time you build it. Step one is achievable in an afternoon. |
| **2** | **Section tint.** A `section` field on `LayoutRule`; `GroupBox` paints the wash and the 2 px edge; tab buttons inherit it. Drop the per-group border. | `Fm1Layout.h`, `Fm1SynthPages.cpp` | Still no re-clustering. The page becomes scannable. |
| **3** | **The connection strip and bidirectionality.** Status, patch name, FOLLOW/HOLD segmented, held-patch bar, health dot, drawer. Per-parameter device-change flash and in-flight dot. | `PluginEditor.*`, one atomic array + two accessors on the processor | The point at which it stops being a control panel and starts being a bridge. |
| **4** | **Matrix rewrite.** Collapse empties, source chips, hierarchical target popup with typeahead, centre-origin amount, hover breadcrumb. | `Fm1SynthPages.cpp` (`MatrixPage`), one new `ParamChoiceButton` | Biggest single usability jump in the product. |
| **5** | **Modulation on the controls it reaches.** A 32-row scan into an `address → [(source, amount)]` index, rebuilt on any matrix change; arcs in `drawRotarySlider`; right-click menu; `Send to matrix…`. | `Fm1Controls.h`, LookAndFeel | Makes 4 pay off on every other page. |
| **6** | **Re-cluster `kRules`.** ENV→VOICE, LFO+MENV→MOD, GLOBAL→MIX, utilities→drawer, `shared` flag for MASTER. | `Fm1Layout.cpp`, a few lines | Deliberately after the visual work, so the new clustering lands in a shell that is already good. |
| **7** | **VOICE as three columns with focus.** `SynthPage` grows a column mode; the per-voice filter already exists and just runs three times. | `Fm1SynthPages.cpp` | |
| **8** | **Global search palette.** Promote the `ParameterPage` filter to `Ctrl+F` over any page, with jump-and-flash. | `PluginEditor.cpp` | Unblocks the MIDImix mapping workflow (§8). Could move earlier if that workflow becomes urgent. |
| **9** | **`PATCH` home page.** The 8 × (3 + 1) grid, the modulator rail, the routing digest. | new `Fm1PatchPage` | Last, because it is a digest of everything above and cannot be designed before they exist. |
| **10** | **Drawn modulators and envelopes.** LFO shape and ADSHR contour as `juce::Path`, draggable. | `Fm1SynthPages.cpp` | Pure polish, no new data, no new protocol. |
| **11** | **Drag-to-assign.** Source chip → any control → first free row. | builds on 4 and 5 | |

---

## 11. Firmware asks (small, and none of them blocking)

Listed because they would each unlock a specific piece of UI, not because the
plugin needs them.

- **A per-channel output level in the change or telemetry stream.** Four bytes
  at the telemetry interval would let MIX and PATCH show real meters. Today
  the plugin has no audio and will not fake them.
- **A modulator-value push** (14 bytes: four LFOs, four envelopes, three VCAs,
  coarse) would let the modulation arcs move honestly. Low priority and
  bandwidth-sensitive — `br_param` already sets `midi_dirty` and the device
  repaints on every host write, which is the real throughput ceiling.
- **Partial `eset` re-walk or a per-set revision**, already noted in
  `plugin/README.md`: a `TYPE` change currently re-sends all 140 target names
  when only the 64 FX entries can have moved.

---

## 12. What this design deliberately will not do

1. **No picture of the FM-1**, and no picture of any panel. Photographing a
   front panel imports its navigation without importing the constraint that
   justified it.
2. **No skeuomorphism at all** — no metal, no screws, no wood, no knob caps,
   no bevels, no gradients. At 494 controls every ornament is paid 494 times.
3. **No image or binary assets.** Everything is drawn with JUCE primitives.
   That keeps the VST3 small, makes it correct at any DPI for free, and means
   there is no asset pipeline to keep in step with a parameter set that comes
   off the wire.
4. **No animated modulation, no simulated LFO position, no invented meters.**
   §9.
5. **No matrix sorting, filtering by source, or auto-compaction.** A row index
   is an automation lane. The display may collapse empty rows; it may never
   suggest that rows are interchangeable.
6. **No hiding of inert FX slots.** Dimmed and in place, never removed — the
   address is published and the lane is real.
7. **No disabling of controls when the device is offline.** Desaturated, fully
   editable. The project is still the truth.
8. **No global simple/advanced mode.** Per-group collapse instead; a global
   mode makes "is this everything?" unanswerable without checking a switch
   somewhere else.
9. **No MIDI learn, no mapping view, no `acceptsMidi()`.** §8.
10. **No preset browser beyond the Librarian.** The host has one, the device's
    flash has one, and a third would be a synchronisation problem wearing a
    browser's clothes.
11. **No telemetry on the face beyond a single health dot.** And never a graph
    that moves on its own in a musician's peripheral vision.
12. **No renaming of the device's controls.** `TIMBRE` is `TIMBRE`. The plugin
    may reorganise the navigation; it may not invent a second vocabulary.
13. **No resizing below the width at which a matrix row reflows.** That is what
    the 1180 px minimum is for.
