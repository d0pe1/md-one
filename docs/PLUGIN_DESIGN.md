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
| **Xfer Serum 2** | The matrix row's **anatomy**, and the **link** between a row and the modulator driving it. Serum puts both on one screen; we tried that (step 6) and took it back out — see §3 — because at 32 rows plus fourteen chips plus a full inline editor the one screen starves all three. What survives is everything that is not the shared tab: **`CRV` as a clickable curve thumbnail** rather than a dropdown, a per-row clear affordance, centre-origin bipolar `AMOUNT`, and **clicking a row's source chip selects that modulator** — which turns out to be the part that mattered, and it is a navigation gesture, not a layout. |
| **Xfer Serum 1 / Vital** | The **gesture**: drag a source chip onto any control and the routing exists; the control then wears a coloured arc showing depth. |
| **Bitwig** | A modulator's **colour propagates to everything it reaches**. LFO2 is one hue, everywhere in the plugin, for ever. |
| **Elektron Overbridge, Access Virus Control** | The one reference that shares this plugin's actual problem: a hardware instrument moving underneath the window. Connection state is **always on the face and never a dialog**; hardware-originated changes are visible as they land. |
| **Arturia** | One idea only: the **collapsed advanced drawer**. Filter poles, envelope curves, LFO jitter and the second-through-fourth output cables fold away by default and unfold per group. |
| **Audio Damage** | Restraint. The closest existing product to the right visual answer: flat, typographic, no skeuomorph, legible at density. |
| **Mutable, Make Noise** | Naming discipline. A control called `TIMBRE` is called `TIMBRE` and is not explained. The device's vocabulary is the plugin's vocabulary. |

| Refused | Why |
|---|---|
| **Skeuomorphism of any kind** (u-he's and Arturia's main act) | Every pixel of bevel, screw, brushed metal or knob-cap highlight is paid 494 times. It also fights the one thing this UI must do, which is state a fact clearly. |
| **A picture of the FM-1** | The owner was explicit, and the argument holds on its own: the panel's shape is the consequence of seven encoders and a page model. Reproducing it would import the menu diving without importing the reason for it. |
| **Serum 1 / Vital's modulation *model*** — but see the correction below | In **Serum 1** a row is brought into being by the gesture and can be compacted away; the list is a by-product of the assignments. **Serum 2 ships a fixed table with persistent rows**, which is the model chosen here independently — so the reference has moved *toward* this design, not away from it, and an earlier draft of this document refused a behaviour the current product no longer has. What survives the correction is the part that was never about Serum: **our** rows are published parameter triples that a host has already bound to automation lanes, so they may never reorder, compact or sort *whatever any reference does next*. Serum 2 may reorder its table tomorrow and be right to; we may not, and the reason is in the project file, not in the taste. |
| **The idea that gesture and table are in tension** | An earlier draft said "take the gesture, refuse the model". That framing was wrong. Serum 2 has **both** a persistent table and drag-to-assign, which is exactly the combination specified here — the table is the truth, the drag is an input method that fills the lowest free row. There is nothing to refuse; step 11 in §10 is the same product's answer arrived at from the same constraints. |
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
- Four controls to a row inside a group. `FM1_KNOBS` happens to also be a
  good grid — but see **a group is a set** below: a group is no longer a
  device *page*, it is one *set of controls*, and that is what makes the
  four-wide grid work instead of cutting across it.
- `MASTER` and `OUT GAIN` visible on both the mix sum and the global strip.

### A group is a set, not a page

The first version of `kRules` made a group out of a device **page**. That is
right for the pages that are one set of controls and **wrong for every block
whose instances repeat**, and it produced the worst thing on the screen:

```
EQ   MODE FREQ GAIN RES          <- band 1, four of its five
     MIX  MODE FREQ GAIN         <- band 1's fifth, then band 2's first three
     RES  MIX  MODE FREQ         <- and so on
```

Three bands of five flowed into a grid four wide, so **every band boundary
fell mid-row**. No amount of rendering rescues that, because what is wrong is
the grouping. The same disease, less visibly:

| Group | What it showed | Why |
|---|---|---|
| `MIX` | `LVL PAN LVL PAN LVL PAN LVL PAN` | four channels, **no channel numbers anywhere** — you could not tell MIX1 from MIX3 |
| `ROUTE` | `TO SEND TO SEND TO SEND TO SEND` | four output cables, same |
| FX `ROUTING` | `TYPE O1 TO O1 SEND O2 TO` / `O2 SEND O3 TO …` | nine controls four wide, so **every TO/SEND pair after the first broke across a row** |
| `AMP ENV` | `A H D S` / `R MODE ACRV RCRV` | the contour's five split, and three advanced controls joined the remainder |

The rule now: **one box per repeating set, and the box carries the set's
number.** The number is there because a control caption *strips* the instance
prefix the device's own label carries (`MIX1 LVL` → `LVL`) — deliberately,
since the same prefix down every cell is noise. Stripping it is only correct
if something else says which set you are in. The group title is that
something, and it says it once.

Two mechanisms, both still keyed on nothing but **block name and control
index**:

- The set is an **instance** of a block — an EQ band, a mixer channel, a
  voice's output cable. `LayoutRule::splitByInstance` makes one group per
  instance and numbers it from `ParameterEntry::sub`, which the descriptor
  already carries. No band, channel or cable is named in the plugin, so a
  firmware that grows a fourth EQ band gets a fourth box for free.
- The set is a **run of control indices** inside one instance — an FX
  channel's four output cables. Ordinary rules, one per cable.

### Broken

| Change | Why |
|---|---|
| **ENV folds back into VOICE, and it is called `VCA` there.** | The device separates the amplitude envelope from the modulation envelopes because a menu key had to choose. 8 controls × 3 voices do not earn a tab; the contour belongs in the voice strip, drawn as a curve. **The name changes with the move**: the device, the matrix target list (`VCA2 ATK`) and the modulator source list all call this envelope the VCA, and the plugin called its box `AMP ENV`, so a row that said `VCA` pointed at nothing with that word on it. Two groups now — `VCA ENV` (A H D S R) and `VCA CURVE` (MODE ACRV RCRV, the advanced three) — then `AMP` (DRIVE LEVEL PAN MONO). |
| **LFO + MENV merge into one `MOD` tab; `MATRIX` stays its own.** | The LFO/MENV merge reverses something the firmware just did, legitimately: the device needed two keys because a key selects *a page*; the plugin shows all eight modulators at once, which is how a drone's movement actually gets set up. **The matrix does not join them** — see the reversal below. |
| **The `MOD` + `MATRIX` merge is reversed.** | Step 6 put the table, the fourteen-chip strip and a full inline modulator editor on one page. The argument was sound — a modulator and the rows it drives are one object — and the *screen* was not: a matrix row needs ~900 px of width and the editor needs ~300 px of height, and stacking them under a splitter meant whichever half you were using was the half that had been squeezed. The useful half of the merge was never the shared tab, it was the **gesture**: clicking a row's source chip selects that modulator, and clicking a target's breadcrumb jumps to it. Gestures cross tabs fine. So: two adjacent tabs, one click apart, each with the room it needs. |
| **GLOBAL dissolves.** | `SPREAD` and `HAAS` are stereo-image controls and belong in the master strip on MIX, beside `MASTER` and `OUT GAIN`. A tab for two controls is a tab that teaches people to ignore the tab bar. |
| **VOICE shows all three voices, not one with a selector.** | This is a drone. The voices are always sounding together and the musical act is balancing them — detune beating against the comb, levels, pans. SELECT is a four-knob workaround. Three columns side by side; the selector survives only as *focus* (click a column header to expand it full width). |
| **Device / Librarian / Telemetry / All leave the tab bar** for a drawer. | They are plugin utilities, not instrument pages. Mixing two tiers of thing in one tab row is why there are eleven tabs. |
| **`OTHER` appears as a badge, not a tab.** | It must never be removed — it is the safety net for a firmware that grew a control — but it is empty 99 % of the time. A count badge on the connection strip that opens the drawer is the honest form. |

Net: **six tabs** — `PATCH · VOICE · MOD · MATRIX · FX · MIX` — plus a drawer.
`MATRIX` sits immediately after `MOD` on purpose: the two halves of one object,
adjacent, one click apart.

The one honest cost of un-merging: you can no longer see a modulator's editor
and the row you are assigning it into at the same instant. That is paid back by
every row being full width and every editor being full height, and mitigated by
the gestures that survived the merge — a row's **source chip** selects that
modulator and switches to `MOD`; a row's **target breadcrumb** jumps to the
control and flashes it; **right-click any control** lists what reaches it with
jump-to-row items.

### The click budget, stated

| Depth | What is there |
|---|---|
| 0 | `PATCH`: the ~40 controls that define what the sound *is*, plus the filled matrix rows and the modulators' shapes. |
| 1 | Every page. Every control on VOICE / MOD / MATRIX / FX / MIX. A row and the modulator driving it are one click apart, in either direction, by gesture. |
| 2 | A group's collapsed **advanced** row: filter poles, `VCA CURVE`, LFO JIT/ENG/SLEW/POL/TRIG, FX cables 2–4. |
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
│  PATCH   VOICE   MOD   MATRIX   FX   MIX                             ⌕ search  │ 30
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
│ ROUTING — 6 of 32                                               [open MOD →] │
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
│ ▔▔ EQ BAND 1 ▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │  one box
│  MODE ▾ FREQ RES GAIN MIX  │                │                │  per band
│ ▔▔ EQ BAND 2 ▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │
│ ▔▔ EQ BAND 3 ▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │
│ ▔▔ VCA ENV ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │  blue edge
│   ╱‾‾‾‾╲______             │                │                │
│   A  H  D  S  R  (draggable curve + 5 small knobs under it)  │
│ ▔▔ VCA CURVE ▔▔ ▸ advanced (MODE ACRV RCRV) ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │
│ ▔▔ AMP ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │                │                │
│  (○) DRIVE  ▮ LEVEL  ◐ PAN  [MONO]                           │
│ ▔▔ CABLE 1 ▔▔ CABLE 2 ▔▔ CABLE 3 ▔▔ CABLE 4 ▔ (TO + SEND) ▔▔ │
└────────────────────────────┴────────────────┴────────────────┘
```

Fifteen groups, not eight, and the extra seven are all the same change: a set
that repeats gets one box per member and the box carries the number (§3, *a
group is a set*). `VCA ENV` / `VCA CURVE` is where the device's VCA envelope is
edited — the `VCA` chip on `MOD` is a modulation **source**, and this is the
thing it is a source for.

### 5.3 `MOD` and `MATRIX` — one object, two tabs

**This section reverses step 6.** It said these were one screen; they were,
for one round, and the owner's first real session with it settled it. The
argument for the merge is still true — a modulator and the rows it drives are
one object — and it turned out not to be an argument for a shared *tab*. A
matrix row needs ~900 px of width to stay scannable and a modulator editor
needs ~300 px of height to be worth drawing; stacked under a splitter, the one
you were using was always the one that had been squeezed. What the merge was
actually buying is the **link**, and a link is a gesture.

#### `MOD` — the eight editable modulators

```
┌─ MOD ────────────────────────────────────────────────────────────────────┐
│ ◉LFO1 ◉LFO2 ◉LFO3 ◉LFO4 │ ◉EN1 ◉EN2 ◉EN3 ◉EN4 │ DRIFT VCA VEL KEY RND RNDQ │ 32
├──────────────────────────────────────────────────────────────────────────┤
│  LFO 2        ●  drives 2 rows                      [ show rows → ]      │
│   ┌────────────────────────┐   MODE ▾ TRIANGLE   TRIG ▾ FREE   POL ▾ BI  │
│   │   ╱‾╲    ╱‾╲    ╱‾╲    │                                             │
│   │  ╱   ╲  ╱   ╲  ╱   ╲   │    (○)      (○)      (○)                    │
│   │ ╱     ╲╱     ╲╱     ╲  │    RATE     AMT     PHASE                   │
│   └────────────────────────┘    (○)      (○)      (○)                    │
│      0.03 Hz                    JIT      ENG      SLEW                   │
└──────────────────────────────────────────────────────────────────────────┘
```

**The modulator strip and its editor.** Fourteen chips in three groups — four
LFOs, four modulation envelopes, then the six sources that have no editor
because they are not editable (`DRIFT`, `VCA`, `VEL`, `KEY`, `RND`, `RNDQ`).
Clicking an LFO or envelope chip opens its full editor: the drawn shape, the
mode/trigger/polarity selectors and all nine controls, so `MOD` carries every
one of the 72 LFO and envelope parameters. The six non-editable chips are
still draggable sources and still show their row count; clicking one just
selects it without opening anything.

**`VCA` is a chip here and is edited on `VOICE`.** It has to be a chip —
it is a member of the device's own `MODSRC` enumeration and the strip is
built from that enumeration, so dropping it would be the plugin inventing a
shorter list than the instrument has. But it is **not a global modulator**:
there is one VCA per voice and its controls are the voice's own A H D S R.
So the chip carries `edited on VOICE ▸ VCA ENV` and clicking it goes there.
`AMP ENV` was renamed `VCA ENV` for exactly this — a matrix row reading
`VCA2 ATK` previously pointed at no box in the plugin bearing that word.

Group structure on `MOD`: `LFO` and `MOD ENV`, two blocks, so no tab-wide
selector — "instance 2" means LFO2 in one and EN2 in the other, and a shared
selector would silently tie them together. Navigation is the chip strip.

#### `MATRIX` — 32 rows, full width

```
┌─ MATRIX ──────────────────────────────────────────────────────────────────┐
│ ROUTING                                                 6 of 32 in use    │
│ ┌────┬─────────┬──────────────────┬─────┬───────────────────────┬───┐     │
│ │ 01 │ ● LFO1  │ ALL PITCH      ▾ │ ╱   │      ▕███████▏  +22   │ ✕ │     │ 28
│ │ 02 │ ● DRIFT │ V2 F1CUT       ▾ │ ⌐   │ ███████▏        −31   │ ✕ │     │
│ │ 03 │ ● EN1   │ FX2 DECAY      ▾ │ ∫   │      ▕██▏        +9   │ ✕ │     │
│ │ 04 │ ● VEL   │ ALL LEVEL      ▾ │ ⌊   │      ▕████████▏ +48   │ ✕ │     │
│ │ 05 │ ● LFO3  │ EN2 ATK        ▾ │ ╱   │      ▕█▏         +3   │ ✕ │     │
│ │ 06 │ ● RNDQ  │ V1 PITCH       ▾ │ ╱   │ █████▏          −40   │ ✕ │     │
│ ├────┴──────────────────────────────────────────────────────────┴───┤     │
│ │ 07–32    26 free                                    [＋] [⊞]      │     │ 20
│ └────────────────────────────────────────────────────────────────────┘     │
│         ╰─ hovering 02 ─╴ VOICE ▸ FILTER 1 ▸ CUT   (click to go there)     │
└───────────────────────────────────────────────────────────────────────────┘
```

One group, deliberately unnamed, holding every slot. This is the one place
`splitByInstance` would be exactly the wrong answer and the reason is worth
stating: a matrix slot is **not a repeating set of controls a player reads as
a unit**, it is a **row in a table** whose whole value is that you can scan
straight down a column. 32 boxes of four knobs is the wall of knobs the table
exists instead of.

**The link, which is all that was load-bearing about the merge.** Clicking a
row's **source chip** selects that modulator and goes to `MOD`; the editor's
**`show rows →`** goes back to `MATRIX` with that modulator's rows marked.
One click each way, and each page keeps its full window.

Each chip is the modulator's **hue**, its **shape thumbnail**, and a **count
of the matrix rows it drives** — `LFO2 · 2`. That count is the honest
substitute for Serum's live indicator ring, which this plugin cannot draw
(§9) and which is a firmware ask (§11). It is arguably the more useful of the
two: a ring says the LFO is running, which you assumed; the count says
whether it is connected to anything, which you frequently got wrong.

#### Why the table is not uniform, re-decided

Serum 2 uses uniform rows with `–` for unused, and it is right to: there an
empty row is the *add* affordance, so empty rows are working controls. Ours
are not — a row is filled by the `[＋]` button, by a right-click on any
control, or by dragging a source onto one, and the 32 slots are a fixed
addressable resource rather than a growing list.

An earlier draft collapsed each empty slot to its own 16 px line, and a later
one killed that compromise because the table was sharing a screen with the
modulator editor. The table has its own window again, so the pressure is off
— and the decision does **not** revert, because compactness was never the
reason for it (see the decisive property below):

**Runs of consecutive empty slots collapse into one 20 px spacer** naming its
range — `07–32  26 free` — with `[＋]` to fill the lowest slot in that run and
`[⊞]` to expand the run into individual rows when you want a specific slot
number (because automation already points at row 17, say). The arithmetic:

| | 6 routings | 12 routings |
|---|---|---|
| uniform 28 px rows | 896 px — always scrolls, and *which* rows you see depends on which slots you happened to use | 896 px — always scrolls |
| per-row collapse | 584 px — scrolls | 696 px — scrolls |
| **run collapse** | **~210 px — no scroll** | **~390 px — no scroll** |

The decisive property is not compactness, it is this: **run collapse
guarantees the entire filled state is visible at once regardless of which
slots were used.** Uniform rows guarantee only that slot *n* sits at a
predictable height — and that is worth less than it looks, because the slot
number is printed on every row and you navigate by what a routing *says*, not
by where it sits. The one case where position matters is targeting a specific
slot number, and `[⊞]` covers it explicitly.

#### The rest of the row

**TARGET is a hierarchical popup, and the hierarchy is free.** The 207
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

**SOURCE is a coloured chip**, not a dropdown — 15 entries is a fine flat
popup, and the chip is what makes the hue legible everywhere else in the
plugin. Clicking a row's source chip selects that modulator and goes to `MOD`
— the link that outlived the merge.

**CRV is a curve thumbnail, not a dropdown.** Six values — `LIN EXP LOG S UNI
ABS` — and a 20 × 16 drawing says what each does far faster than its name
does, especially for `UNI` and `ABS`, which are the two that earn their place
in the firmware's own argument and the two whose names explain least. Click
opens a 3 × 2 grid of thumbnails with names under them. All six are six
`juce::Path`s written once.

**AMOUNT is centre-origin.** The parameter is `K_BIP`, `max 127`, default `64`
— bipolar with a centre detent — and today it is drawn as a plain left-filling
slider, which says the wrong thing. Draw it from the centre: a detent tick at
zero, fill left for negative and right for positive, the signed number in mono
at the right. Double-click already returns to the device's own default via
`setDoubleClickReturnValue`. Shift-drag for fine.

**`✕` clears a row**; there is no bypass. Clearing writes `SOURCE = ---`,
`TARGET = ---`, `CRV = LIN`, `AMOUNT = 64` — four ordinary parameter writes
through the one door, and the engine already treats `src == MD_SRC_NONE` as
off. A *bypass* that preserved the row's settings is a genuinely different
thing and is not expressible today; see §11, where it is the one matrix
firmware ask worth making.

**On column order.** Serum 2 runs `SOURCE | CRV | AMOUNT | POL | DESTINATION`.
This design keeps `SOURCE | TARGET | CRV | AMOUNT` instead, for two reasons
that outweigh matching the reference: source and target adjacent means a
routing reads left to right the way it is spoken, and that order is the
device's own knob order on `PG_MOD` (`G_MD_SRC`, `G_MD_TGT`, `G_MD_CRV`,
`G_MD_AMT`), so the plugin and the panel describe a row in the same sequence.
AMOUNT stays rightmost regardless, because a bar is only comparable down a
column if the column is straight.

**Hover a row** and a breadcrumb appears naming where that target lives
(`VOICE ▸ FILTER 1 ▸ CUT`); clicking it navigates there and flashes the
control. **Right-click any control anywhere** and the menu lists what reaches
it (`Modulated by: LFO1 +22 · DRIFT −31`) with jump-to-row items, plus
`Send to matrix…` which fills the lowest-numbered empty row with that target.
**Drag a source chip onto any control** does the same in one gesture. If no
row is free, say so — never silently steal a row.

**Rows never move.** No sorting, no compaction, no reordering, ever, because a
row index *is* a published parameter triple and a live automation lane. The
display collapses *runs of empty slots*; it never renumbers a filled one, and
the spacer always names the range it stands for so the fixed 32 are never
implied to be a growing list.

**The editor's drawings** — the LFO waveform with `MODE`, `POL`, `JIT` and
`SLEW` applied, the envelope's ADSHR contour with `ACRV`/`RCRV` — are
`juce::Path` built from values the plugin already holds, and are draggable:
dragging the envelope's breakpoints writes the five parameters through the
same door everything else uses. They show **shape, not phase**; §9 explains
why nothing in this pane animates.

### 5.4 `FX` — four channels, type-aware

Channel selector at top (already discovered by `Layout::build` as
`sharedInstance`: every group on the tab is drawn from the same block, so one
selector serves the whole page — a channel is one channel whether you are
looking at its routing or its sixteen slots).

**Six groups, and the routing is four of them.** `ROUTING` used to be one box
of nine — `TYPE` plus four `TO`/`SEND` pairs — flowed four wide, so it read:

```
TYPE    O1 TO   O1 SEND  O2 TO
O2 SEND O3 TO   O3 SEND  O4 TO
O4 SEND
```

Every cable after the first was **split across a row break**, and a cable is a
destination and an amount and is meaningless read apart. It is now:

| Group | Controls | Why it is its own box |
|---|---|---|
| `EFFECT` | `TYPE` | It renames 16 other controls. Section 3's point about a control's importance deserves its own box, and it must not file in ahead of a cable as whichever knob the grid gave it. |
| `CABLE 1` … `CABLE 4` | `On TO`, `On SEND` | One cable per box; the pair never breaks. Cable 1 open, 2–4 in `▸ advanced`. |
| `PARAMETERS` | the 16 dynamic slots | 4 × 4, **P1 = MIX in the first position**. |

These are **control index ranges inside one FX channel**, not instances — an
instance here is a channel — so they are four ordinary rules rather than
`splitByInstance`. The voice's own four output cables are the opposite case
and use `splitByInstance`; §3 draws the distinction.

Inert slots (`kCtrlInert`) **collapse to a dim placeholder tile in their own
position**. They are not removed and not moved: the slot number is their
identity, the address is published, and the automation lane is real. A
reverb's live slots then read as themselves rather than as sixteen with some
odd ones.

### 5.5 `MIX` — four buses and the sum

**One box per channel.** `MIX 1` … `MIX 4`, two controls each, plus `SUM`.
The single eight-control box this replaces showed `LVL PAN LVL PAN LVL PAN
LVL PAN` — four channels with **no channel number on screen anywhere**, so
MIX1 and MIX3 were indistinguishable. The device's own labels do carry the
number (`MIX1 LVL`), but a control caption strips the instance prefix on
purpose, since the same prefix down every cell is noise; the group title
carries it instead, exactly once. `splitByInstance` on the `MIX` block does
this in one line and names no channel.

`SUM` absorbs `MASTER`, `OUT GAIN`, `SPREAD` and `HAAS` from the dissolved
GLOBAL tab.

> **Bug found while reading `kRules`.** The README claims `MASTER` appears on
> both MIX/SUM and GLOBAL as "one parameter, two widgets, kept in step by the
> attachment". It does not: `Layout::build` sets `placed[i]` on first match, so
> the MIX rules claim GLOBAL controls 0 and 3 and the GLOBAL rule only ever
> gets 1 and 2. Either the claim or the code is wrong. The fix is a
> `bool shared` field on `LayoutRule` that skips the `placed[]` check —
> JUCE attachments genuinely do keep two widgets on one parameter in step, so
> the claim is the one worth making true.

---

### 5.6 `BANK` — where a program number becomes a patch

**128 slots, and the one place a MIDI program number means something.**

The device has one patch in flash. The library is in this plugin. So a program
change cannot be answered by the instrument: the firmware reports it as an
unsolicited `0x49 PC` and waits for the host to push a patch. BANK is the map
that turns the number into a file.

**A slot holds a NAME, not bytes.** The library stays the one place a patch
lives, so a patch edited once is edited everywhere. The cost is visible rather
than hidden: a slot whose patch has been renamed or deleted paints amber and
says `not in library` **in the row**, before a program change ever asks for it
at a moment when nobody can look at a screen.

**It is a tab beside LIBRARY, not a panel inside it.** The library is a place
you browse; the bank is a place you arrange. Side by side they read as what
they are: the patches, then the order they answer to.

| Control | What it does |
| --- | --- |
| **Recall** | Send the selected slot now, down the program-change path itself |
| **Fill from library** | Put the library's patches into the **empty** slots, in order. Never rearranges; safe to press twice |
| **Clear all** | Empty every slot. The patches are untouched |
| **Move up / down** | Reorder, shifting the rest — the bank is a sequence, not a sparse map |
| **Save… / Load…** | A `.mdbank` file, for carrying a bank between sets |
| commit combo | `Immediate / Next beat / Next bar / Next 2 bars / Next 4 bars` |

**Recall exists because the bank could otherwise only be tested by the thing
it was meant to test.** Filling a slot was possible; firing one needed a DAW
already sending program changes, which is exactly what nobody could confirm
worked. So Recall is one line calling `handleProgramChange` itself — the
button and the pedal are one code path and cannot drift apart. If Recall
works the pedal works; if Recall says the slot is empty, so will the pedal.
It refuses to guess which slot: with nothing selected it says so in the log
rather than picking one, because sending the wrong patch to a running
instrument is worse than sending none.

**The live slot is marked on the left edge** in the device accent, driven by
`lastProgram()` — which the processor records *before* it judges the slot, so
a program change landing on an empty row is visible. Seeing the request arrive
somewhere empty is how somebody discovers the bank needs filling; showing
nothing teaches nothing.

**The commit setting is a property of the rig, not of a sound**, so it lives
here and not in the patch. It becomes `LOAD_BEGIN`'s third byte. Its *absence*
is a different message entirely — see `BRIDGE_PROTOCOL.md`.

#### The `PROGRAM` fader — a slot you can draw

**One published parameter, `0..127`, and it is the first one in the list.**
A program change costs the rig two things an automation lane does not: the
instrument's own MIDI port has to be routed in the DAW, and the sender has to
be a clip or a ClyphX action rather than a line you can see. The Bridge is
already an insert on a track, so a clip envelope on `PROGRAM` changes the
sound with **no MIDI plumbing at all** — and it is visible, which a program
number buried in a clip's properties is not.

It is not a second implementation. It ends in `handleProgramChange`, the same
call `0x49 PC` and Recall make, for the reason Recall exists at all.

**It reads out as `12 ACID STAB`, not `12`.** The value-to-text function asks
the bank, so renaming a slot renames the automation lane's readout. A fixed
choice list could not do that. An empty slot says `--` right there in the
lane, which is the only place somebody drawing one is looking.

**It declares itself discrete, 128 steps.** JUCE's `AudioParameterInt` does
not by default, and the difference shows: a continuous lane turns "put this
clip on slot 12" into an exercise in aim, and a lane that lands a hair off
reads back as slot 11 on stage.

Three things had to be true for it to be safe:

- **A sweep must send one patch, not a hundred.** A fader is continuous and a
  patch push is seven acknowledged SysEx chunks. The poll waits for the value
  to stop moving — 80 ms, long enough that no drag or ramp survives it, short
  enough to vanish against the 1655 ms bar it lands on. Quantized commit does
  *not* help here: it decides when a patch sounds, not whether it was sent.
- **A program change must move the fader without the fader answering it
  back.** The host adopts a written value a moment later, on the message
  thread, so for an instant the fader still reads the *previous* slot. A poll
  acting on that would answer a program change by reverting it. So after
  writing, the poll waits to see its own value return before watching again.
- **A fader nobody has touched is not a request.** Its value at construction
  and after a project restore is adopted silently. Otherwise the plugin loads
  slot 0 over whatever the performer had, a second after it appears — and on
  restore the project's own patch is the better answer anyway, because it
  carries whatever was tweaked after the slot was chosen.

> **The trap this set, and it is worth keeping.** Publishing `PROGRAM` ahead
> of the device's controls shifted every *host* parameter index by one, and
> `audioProcessorParameterChanged` had been using that index to address
> `owned[]` directly. Every knob began marking its neighbour dirty. The pump
> found the neighbour already holding the value it was asked to send, wrote
> nothing, and counted an echo — so a drag moved the instrument not at all
> while every counter claimed the plugin was working, and the last control
> fell off the end of the array entirely. `hostToOwned` is a table rather
> than an offset because an offset would have fixed this one case and left
> the same trap set for the next parameter that is not a device control.

#### MIDI in, by two doors

**A program change means "load a bank slot", and the bank is here.** The
instrument holds one patch in flash; the library is the plugin's. So the
plugin is the thing that should receive a program change — and for a long
time it was the one thing that could not.

The plugin now declares `NEEDS_MIDI_INPUT TRUE` and reads the host's MIDI
buffer in `processBlock`. **The buffer is passed on untouched**: a program
change this plugin acted on may also be meant for something further down the
chain, and eating other devices' mail is not its business.

> **The argument this replaced was wrong, and the shape of the error is worth
> keeping.** `NEEDS_MIDI_INPUT` was `FALSE` because "it never asks the host
> for MIDI" — so a program change had to be played at the *hardware's* port
> so that the firmware could turn round and report it back as `0x49 PC` to
> the plugin sitting in the same process as the bank. The round trip bought
> nothing and cost the device's port having to be routed and enabled in the
> DAW. The objection on record was that changing the plugin's I/O
> configuration would move delay compensation and desynchronise externally
> clocked gear; that conflated an event input bus with audio latency. PDC
> follows `getLatencySamples()`, which is zero here and unaffected.
>
> Turning it on did have one real side effect, caught by the host load test
> rather than by reading: JUCE's VST3 wrapper defaults to publishing every
> MIDI controller as an automatable parameter, and the published count went
> from 521 to **2601** — 16 channels × 130 extra lanes, 2080 of them
> continuous. `JUCE_VST3_EMULATE_MIDI_CC_WITH_PARAMETERS=0` turns it off.

**The `0x49 PC` path stays, and is not redundant.** A program change can
reach the instrument from somewhere that is not this host — a hardware
sequencer on the DIN chain — and the firmware is the only thing that can see
those.

#### A note on channel 16 is the slot — and this is the route that matters

Program change was the wrong primary route, for a reason that only shows up
when you try to drive the bank from a *clip*:

**Live's clip can hold a program change, but nothing can put one there except
a human.** The Bank/Sub-Bank/Pgm fields live in the clip's Notes box and are
not in the Live Object Model at all — every property of a real `Clip` was
enumerated to check. Notes, by contrast, are first-class: a clip holds them
and the LOM writes them. So a bank that answered only to program change could
never be *driven from* a clip, only played at from somewhere else — which
defeats the point of putting the bank on an automatable lane.

So **a note-on selects the slot**, and the rules are borrowed wholesale from
TR-8S Total Command, which already solved this for the drum machine in the
same rack:

| | |
|---|---|
| **Note number** | the slot. Both count 0..127 and there are exactly 128 slots — no table, no offset. |
| **Channel 16** | and only 16. Fifteen channels of ordinary playing must not reach the bank, or holding a chord would change patch. |
| **Velocity ≥ 64** | load **now**. |
| **Velocity < 64** | load at the commit boundary the bank page is set to. |

Velocity picks *when*, not *how loud* — a soft note is how a player asks for
"next bar" without reaching for a menu mid-set.

The setup is one menu: route a MIDI track's output to **`16-MD-One Bridge`**
and draw notes. Live's `MIDI To` list offers each loaded plugin per channel,
so picking the channel and picking the destination are the same gesture.

The "when" cannot travel *in* the request, because the request reaches the
bank as a fader move and a fader carries a number, not an intent. It travels
beside it in `remoteCommitNow`, which `handleProgramChange` reads and clears —
cleared on read so a stomp's urgency is not inherited by the next request from
the fader, the Recall button, or the instrument's own panel.

#### The second door: a MIDI port of its own

**A foot switch can drive the bank with no DAW at all.** `Fm1Remote` opens a
MIDI input *directly*, the same way `Fm1Bridge` opens the instrument's port —
no bus, no routing, no MIDI track, nothing for the host to cooperate with.
It is what makes the plugin drivable by anything that can send MIDI,
including an agent with no hands, and it works when Live is not running.

**One decoder, two doors.** The host's buffer and the port are different
threads and different code; the one thing that must not differ is what a
message *means*. So neither reads a control number — both call
`decodeRemote`, which is pure and can be reasoned about without a port, a
host or an instrument.

**A command moves the fader; it does not load a patch.** A stomp, a program
change and a drawn automation lane therefore all arrive at the same place,
debounced by the same poll and answered by the same `handleProgramChange`.
The lane visibly follows the pedal, because the pedal really did move the
parameter. The cost is the settle — a stomp is answered about a tenth of a
second later, which is nothing against the bar it commits on.

| Message | What it does |
| --- | --- |
| **Program Change** `n` | Select slot `n` |
| **CC 102** `0..4` | Commit policy — now / beat / bar / 2 bars / 4 bars, clamped |
| **CC 103** `>= 64` | Send the current slot again |
| **CC 104** `>= 64` | Next slot |
| **CC 105** `>= 64` | Previous slot |

Any channel. `102..119` is the range the MIDI specification leaves undefined,
so claiming four of them collides with no standard meaning. A CC counts as a
press only past halfway: a momentary switch sends `127` then `0`, and taking
the `0` would make every stomp a double stomp. Next and previous **clamp
rather than wrap** — the last slot rolling round to the first mid-set is a
jump nobody asked for.

**The bank's editing commands are deliberately out of reach.** Fill, Clear,
Save, Load and Move exist only in the UI. A bank is built once, with a mouse,
before the set; the cost of a stray CC during the set is losing it, and no
foot controller is worth that. The test sweeps every control number the remote
claims and several it does not, and asserts the bank is untouched.

**The port is found by name, not chosen in a dialog** — any input whose name
contains `MD-One Remote`, matched loosely so Windows' appended index does not
matter. Windows has no native virtual MIDI, so this expects a loopback port
(loopMIDI or equivalent). If none exists the remote is simply off and says so
once, which is the right default for a machine that has never heard of it. A
selector would be more UI to maintain and one more setting to lose the way the
MD-One port's Sync tick was lost when its USB serial changed.

**The bank is saved with the session.** A Live set carries its own bank: the
whole point is that opening last week's set does not depend on a file
somewhere else having stayed the same. `Load…` restores the previous bank if
the file turns out not to be one, rather than silently emptying it.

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
| **Curve thumbnail** | A 20 × 16 drawing of the curve itself, in the section hue, standing in for a named enumeration whose names explain less than a picture. Used for the matrix `CRV`; reusable for the envelope `ACRV`/`RCRV` and `LFO MODE` wherever a picture beats a word. Click opens a grid of thumbnails with names under them, so the name is never lost — only demoted. |
| **Source chip** | A pill carrying a modulator's hue, its name, its shape thumbnail and the count of matrix rows it drives. It is simultaneously the legend for that hue, the selector for the inline editor, and the drag handle for assignment. |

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

- **No animated modulation, and therefore no live indicator rings.** This is
  the one thing taken from Serum 2 that is deliberately *not* taken, and it is
  worth being explicit because the reference makes it look free. The plugin
  receives parameter values, not modulator outputs. It can honestly show a
  routing's *depth*, and it does — the arcs. It cannot show an LFO's
  *position*. It could simulate one from `RATE`/`MODE`/`PHASE`, and that
  simulation would be wrong within seconds: it does not know the device's
  clock phase, and `JIT` and the random modes are genuinely unpredictable. A
  ring that spins at approximately the right speed is worse than no ring,
  because it is believed. The substitute is in §5.3 — each chip carries the
  count of rows that modulator drives, which is a fact and a more useful one.
  The real ring is unlocked by one firmware ask (§11) and not before.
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
| **4** | **Matrix table rewrite**, still on its own tab. Run-collapse of empty slots with `[＋]`/`[⊞]`, source chips, hierarchical target popup with typeahead, curve thumbnails, centre-origin amount, `✕` clear, hover breadcrumb. | `Fm1SynthPages.cpp` (`MatrixPage`), one new `ParamChoiceButton`, six `Path`s | Biggest single usability jump in the product, and it ships before the merge so the merge is a move rather than a rewrite. |
| **5** | **Re-cluster `kRules`.** ENV→VOICE, LFO+MENV→`MOD`, GLOBAL→MIX, utilities→drawer, `shared` flag for MASTER. | `Fm1Layout.cpp`, a few lines | Moved ahead of the merge, which needs `MOD` to exist as a page first. |
| **6** | ~~**The merge.**~~ **Done and then reversed — see 6b.** `MOD` became splitter-over-strip with the table on top. It shipped, it was used, and the screen did not hold three things. | `Fm1ModPage` | Kept in the list because the modulator strip, the chips and the inline editor all came from it and all survive. |
| **6b** | **The un-merge.** `MATRIX` returns to `kTabOrder` with the table at full width; `MOD` keeps the strip and the editor and loses the splitter. Plus **the group pass**: one box per repeating set — EQ bands, mixer channels, voice cables, FX cables — and `AMP ENV` becomes `VCA ENV` / `VCA CURVE`. | `Fm1Layout.*` (rules), `Fm1ModPage.*` (rendering) | The first change in this list that came from *using* the product rather than from reading the code. §3's *a group is a set*. |
| **7** | **Modulation on the controls it reaches.** A 32-row scan into an `address → [(source, amount)]` index, rebuilt on any matrix change; arcs in `drawRotarySlider`; right-click menu; `Send to matrix…`. | `Fm1Controls.h`, LookAndFeel | Makes 4 and 6 pay off on every *other* page. Independent of 5–6 and may swap with them if the arcs are wanted sooner. |
| **8** | **VOICE as three columns with focus.** `SynthPage` grows a column mode; the per-voice filter already exists and just runs three times. | `Fm1SynthPages.cpp` | |
| **9** | **Global search palette.** Promote the `ParameterPage` filter to `Ctrl+F` over any page, with jump-and-flash. | `PluginEditor.cpp` | Unblocks the MIDImix mapping workflow (§8). Could move much earlier if that workflow becomes urgent. |
| **10** | **`PATCH` home page.** The 8 × (3 + 1) grid, the modulator rail, the routing digest. | new `Fm1PatchPage` | Last, because it is a digest of everything above and cannot be designed before they exist. |
| **11** | **Drag-to-assign.** Source chip → any control → lowest free slot. | builds on 6 and 7 | Not a separate model from the table — the same gesture Serum 2 pairs with its own persistent table (§2). |

---

## 11. Firmware asks

Listed because each unlocks a specific piece of UI, not because the plugin
needs them. Nothing in §5 or §10 waits on any of this.

### The matrix row: what Serum 2 has that we do not

The reference row is `SOURCE | CRV | AMOUNT | POL | DESTINATION | OUT |
AUX SOURCE | INV | CRV | OUTPUT`. Ours is four bytes: `SRC | TGT | CRV | AMT`.
Four of the missing fields are worth a verdict rather than a silent omission.

**The cost model first, because it decides three of the four.** Growing
`G_MD_STRIDE` is *additive-safe*: `fm1_blocks.h` addresses a control by its
index within its block, so appending control index 4 leaves indices 0–3
meaning exactly what they meant, and every saved automation lane survives. The
price is arithmetic — one new byte per slot is **32 new parameters, 32 new
patch bytes and a `PATCH_MAGIC` bump**. What is *not* cheap is the target map:
`MD_NDEST` is at a hard compile-time ceiling (`fm1_voice_dests_fit_the_ladder`
asserts `MD_NDEST <= MT_FX_N`, and both are 16), and the map itself leaves
about fifty bytes under its 255 wall. So **row fields are affordable;
destinations are not.** Any ask that needs new destinations is dead on
arrival; any ask that needs a new row field costs 32 parameters.

| Field | Verdict | Reasoning |
|---|---|---|
| **`INV`** | **Do not ask.** | Redundant here. Our `AMOUNT` is already bipolar (`K_BIP`, −64…+63 about a centre detent), so inversion is the left half of a control we already have. Serum carries `INV` separately because it also carries `AUX` and `POL`, which interact; we have neither, so `INV` would be a second way to spell a minus sign. |
| **per-row `OUTPUT` trim** | **Do not ask.** | For a single row, output trim and `AMOUNT` are the same multiplication. It earns its place in a design where a row's output is further processed; ours goes straight to the destination accumulator. |
| **`AUX SOURCE`** (a second modulator scaling the first) | **Not now.** | Mostly expressible already, and the firmware intended it to be: the modulators are themselves targets, so `EN2 → LFO1 AMT` is one ordinary row and gives the classic fade-the-vibrato-in. The real difference is scope — the row version scales *every* destination LFO1 reaches, where a true `AUX` scales only this one. That is a genuine expressive gap, but it costs a row to work around and **26 of 32 rows are free**. Revisit if real patches start running out of slots. |
| **A `BYPASS` bit** | **Ask for this one.** | The only one not expressible at all. `✕` clears a row, which destroys its settings; A/B-ing a routing — *is this reverb modulation doing anything?* — is a thing people do constantly while sculpting, and today it costs re-entering a source, a target, a curve and an amount. Cleanest form is an appended control index 4, `ENABLE`, `max 1`, default 1 — a switch the plugin already knows how to draw and the host gets as a two-step parameter. 32 parameters and 32 patch bytes. (Packing it into the spare high bits of the `CRV` byte would cost zero bytes but would push `CRV`'s `max` from 5 to 13 and corrupt its label set, so it is cheaper in RAM and worse everywhere else.) |

### The rest

- **A modulator-value push** — promoted from "low priority" now that the
  reference makes the cost of not having it visible. 11 coarse bytes (four
  LFOs, four envelopes, three VCAs) at a slow interval would unlock **both**
  the live indicator rings on the modulator strip chips and honestly moving
  modulation arcs on every control. These are the two places §9 currently
  forbids animation, and this is the one thing that would lift the ban.
  Bandwidth-sensitive: `br_param` already sets `midi_dirty`, so the device
  repaints on every host write and that repaint is the real throughput
  ceiling — this should ride the telemetry cadence, not the change cadence,
  and should be subscribable so it costs nothing when the MOD tab is closed.
- **A per-channel output level** in the same push. Four more bytes would let
  MIX and PATCH show real meters. Today the plugin has no audio and will not
  fake them.
- **Partial `eset` re-walk or a per-set revision**, already noted in
  `plugin/README.md`: a `TYPE` change currently re-sends all 140 target names
  when only the 64 FX entries can have moved.

### A convergence worth noting, not designing

Serum 2's left-hand panel is eight `MACROS` — assignable sources with no
intrinsic shape, whose only job is to be a handle you grab. The hardware
features work arrived at the same idea independently and from the opposite
direction: the four `SHIFT`+knob gestures are unused on all 23 pages
(`ks[]` is `PG_NONE` throughout), and making them **matrix sources** would
turn 92 dead gestures into macros reachable from anywhere on the device.

That is a firmware decision and this document does not make it. What it
commits to is the plugin side: **if those sources appear in the descriptor
walk, they are first-class chips in the `MOD` strip** — same hue treatment,
same row count, same drag-to-assign — and they need no change here to be,
because the strip is built from `FM1_MODSRC_NAME` as the device reports it,
not from a list typed into the plugin. They would also be the obvious thing to
put on the `PATCH` page's spare column and the MIDImix's eighth strip (§8).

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
4. **No animated modulation, no simulated LFO position, no live indicator
   rings, no invented meters.** §9. The rings are the one thing in the
   reference that is refused outright, and §11 says what would unlock them.
5. **No matrix sorting, no filtering by source, no auto-compaction, no
   renumbering.** A row index is an automation lane a host has already bound.
   The display may collapse *runs of empty slots* behind a spacer that names
   its range; it may never move a filled row or suggest the 32 are a growing
   list. This holds even if a reference product does otherwise — Serum 2 may
   reorder its table tomorrow and be right to, because its rows are not
   published parameter triples.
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
