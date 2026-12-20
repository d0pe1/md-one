# The delay — reference specification

The delay is in the instrument, it works, and it has five controls out of
sixteen. This document says what the sixth through the thirteenth should be,
what each costs in cycles the device does not have, and which of them do not
fit. It is written the way GRANULAR.md was — numbers first, before the code —
except that here there is code already, and §7 maps every line of it onto what
follows.

Two of the controls below were asked for by name:

* **SPREAD**, a continuous control between mono, ping-pong and other tap
  spreads, in place of the three discrete MODE positions. §2.4. It is nearly
  free and §7 says exactly why.
* **DETUNE**, pitch applied per repeat, which turns a delay into a cloud.
  §2.5. It fits, and **not in the form it was asked for**: a fixed
  transposition per lap needs a crossfaded two-tap shifter whose crossfade
  rate and comb spacing cannot both be made comfortable at small ratios
  (§1.6), while a *drifting* detune calibrated in cents costs twelve
  instructions and no buffer at all. The arithmetic for both is in §1.6 and
  the decision is on the record in §3.

```
dsp/engine/fm1_rack.h:1585   fx_delay1 — the whole effect, one function
dsp/engine/fm1_rack.h:502    the delay's state: d_q8, d_tgt, d_sh, d_ph, d_w
dsp/engine/fm1_rack.h:549    d_rmul — the right tap, already a continuous Q8
dsp/engine/fm1_rack.h:703    fx_line_read — the interpolating tap read
dsp/engine/fm1_rack.h:662    fx_line_pack — the Q4 line quantiser
dsp/engine/fm1_rack.h:1819   fx_sh_tap / fx_sh_win / fx_sh_tick — the shimmer
dsp/engine/fm1_route.h:229   FM1_FX_LINE 16384 — the whole of the delay
dsp/engine/fm1_route.h:266   FM1_DLY_RMUL {256,128,171} — the three MODE values
dsp/engine/fm1_route.h:306   FM1_FX_DMIN / DEDGE / DSPAN / fm1_fx_delay_stage
dsp/shared/fm1_delay_table.h the 128 times, 441 .. 65504 samples
dsp/tests/test_mix.cc:561    test_delay_long — the tap lands where TIME claims
dsp/tests/test_mix.cc:626    test_delay_mode — the right tap lands on the ratio
dsp/host/saw_probe.cc        saw_response / saw_response_full — §5 is written for it
```

> **Licence.** `dsp/` is MIT and stays GPL-free. `references/` holds GPL-3.0
> firmwares and two of them are directly relevant: **JIANT** (`firmware/src/fx.c`)
> ships a rate-staged delay on this very chip, with a grain-based pitch and
> spray on the repeats, a wow-and-flutter modulation, and a documented move
> from linear to Hermite interpolation because "the linear one was a low-pass
> on every pass, the repeats dulled"; **Felucca**, **SLOOP** and **hortator**
> each reach 1.49 s by spending a 32–65 k-sample line on one mono delay. They
> are read for ideas, named here, and **no line of them and no transcription of
> one reaches `dsp/` or this document**. Published literature — Schroeder
> (JAES 10(3), 1962), Dattorro (JAES 45(9), 1997), Laakso/Välimäki/Karjalainen/
> Laine on fractional-delay filters (IEEE SP Mag 13(1), 1996), Zavalishin's
> *The Art of VA Filter Design* — is citable and its formulae may be stated and
> implemented freely. See `docs/LICENSE_REGISTER.md`.

---

## 0. What a delay is for on this instrument

This is a drone machine. Notes latch; they do not stop. That changes which
delay controls are worth cycles and which are decoration, and the change runs
one way in almost every case:

* **Nothing ever decays into silence on its own**, so anything that builds up
  in the loop — DC, the fundamental, quantiser dirt — builds up for as long as
  the patch is held, not for the three seconds a struck note lasts. §1.2 and
  §2.7 are both consequences of this one fact.
* **There is no transient to duck**, which is why DUCK is the one control on
  the conventional list that this document declines (§2.12).
* **Everything is sustained and harmonic**, so anything slightly out of tune
  beats rather than clashes. GRANULAR.md §2.2 gives the number: at 440 Hz,
  **one cent is a 0.25 Hz beat**, one cycle every four seconds. On a drone that
  is an event. It is the reason DETUNE is calibrated in cents and not in knob
  clicks (§2.5), and the reason DETUNE is worth having at all — a cloud of
  repeats a few cents apart is a chorus nothing else in the rack can make.
* **A long repeat is a texture, not an echo.** 1.49 s at 0.95 feedback is a
  pad that lasts over a minute (§1.4), which is a different instrument from a
  slapback and wants FREEZE (§2.11) far more than it wants tempo sync.

---

## 1. The reference algorithm

### 1.1 The structure

```
   il ──┬─────────────────────────────────────────────────────► dry
        │  ir ──┐
        ▼       ▼
      ( il + ir ) >> 1           mono sum, accumulated over one line step
        │
        ▼
   ┌─────────┐      write head d_w, +1 per LINE sample
   │  x + fb │────────────────────┐
   └─────────┘                    ▼
        ▲         ┌───────────────────────────────────────────┐
        │         │   LINE  16384 int16, Q4-packed            │
        │         │   running at FS >> d_sh                   │
        │         └───┬──────────────────────┬────────────────┘
        │             │                      │
        │             │ offset d_q8>>sh      │ offset (d_q8>>sh)·rmul>>8
        │             ▼                      ▼
        │          ┌─────┐                ┌─────┐
        │          │ tl  │                │ tr  │   linear interpolation,
        │          └──┬──┘                └──┬──┘   Q8 fraction
        │             │                      │
        │             ├──► wl ──► wet L      └──► wr ──► wet R
        │             │
        │        × fb (Q7)
        │             │
        │      ┌──────▼──────┐
        └──────┤ damping LP  │        one pole, IN THE LOOP
               └─────────────┘
```

One mono line. Two taps. **The feedback is taken from the LEFT tap only**, so
the loop period is TIME in every tap layout and the right tap is a voice inside
the repeat rather than a second delay. That is what makes every layout in §1.3
fit in one line, and it is the single structural decision the rest of this
document is built on.

The line is written with the *input plus the damped feedback*, not with the
dry input. The chorus writes the dry input into the same union and the delay
must not be confused with it (`c->taps` is the predicate, and it is false for
the delay).

### 1.2 Damping belongs in the loop, not on the output

A damping filter on the wet output is a tone control: every repeat gets the
same one-pole applied once, so the tenth repeat is exactly as bright as the
first and the knob is a lowpass the player could have patched with a second
channel.

A damping filter **inside the loop** is applied again on every lap, so repeat
*n* has passed through it *n* times and its magnitude response is `|D(ω)|ⁿ`.
That is the whole behaviour a delay is expected to have — distant repeats are
dark and sit behind the dry signal rather than fighting it — and it cannot be
produced from outside the loop by any filter.

It is also what makes the loop **safe**. A feedback comb with gain `k` has
steady-state magnitude

```
    |H(ω)| = 1 / ( 1 − k·|D(ω)| )
```

at the comb peaks. With `|D| = 1` and `k = 0.953` that is **26.6 dB** of gain
at every peak, and the peaks are every `fs/T` Hz — which on a sustained drone
whose partials sit on the peaks is a patch that rails. With a one-pole at
4.2 kHz, `|D|` falls as `1/√(1+(f/f_c)²)`, so the top of the band is pulled
down before it can accumulate. **The damping filter is the thing that makes
FEEDBACK a usable control rather than a trap**, and that is why the current
code has one even though it has no knob for it (§7, gap 1).

Two filters are correct, not one, and the second one is the one that matters
most here:

* **A high cut** (the existing one-pole) stops the top of the band
  accumulating and makes repeats recede.
* **A low cut** stops the *bottom* accumulating. REVERB.md §2.2 derives the
  general result: any loop with unity gain at DC multiplies a standing offset
  by `1/(1−k)`, which at `k = 0.953` is **21×**. On a drone the offending
  content is not only DC — it is the held fundamental itself, which is present
  continuously and at full level for minutes. Without a low cut in the loop,
  FEEDBACK above about 0.9 on a 55 Hz drone is a low-frequency build-up that
  the player reports as "it gets muddy and then it farts" (§6.1). A one-pole
  high-pass at 80–200 Hz removes it for seven instructions a sample.

### 1.3 Tap layout — and what "ping-pong" means here

MODE today picks the right tap's position as a Q8 fraction of the left's:
`FM1_DLY_RMUL = {256, 128, 171}` for SINGLE, PING-PONG and DUAL. With the
feedback always taken from the left tap, an impulse into the line produces
impulses at `0, T, 2T, …` with gains `1, fb, fb², …`, and the two taps read
that train at two offsets:

| rmul | right tap at | what comes out | reads as |
| ---: | --- | --- | --- |
| 256 | `T` | L and R identical at `T, 2T, 3T` | a centred mono echo |
| 171 | `2T/3` | R at `2T/3, 5T/3, 8T/3`; L at `T, 2T, 3T` | a triplet against straight time |
| 128 | `T/2` | R at `T/2, 3T/2`; L at `T, 2T` | **L . R . L . R**, every `T/2` |

Two consequences the panel does not currently say and the spec must:

1. **TIME is the loop period, not the echo interval.** At rmul 128 the
   perceived repeat rate is `2/T`, not `1/T` — a 500 ms ping-pong delay puts an
   echo on alternate sides every 250 ms. That is defensible and it is what
   `test_delay_mode` already asserts (the left tap stays on TIME whatever the
   mode is), but a player setting a tempo will be out by a factor of two unless
   it is written down or the panel prints the echo interval as well.
2. **The repeats come in equal-amplitude pairs**: `1, 1, fb, fb, fb², fb²`,
   because both taps read the same train. A true cross-feedback ping-pong has
   exactly the same property, for the same reason — the signal takes two
   crossings to return — so this is not a defect.

**What one line genuinely cannot do**, and this is the honest difference from
a true cross-feedback ping-pong (two lines of `T`, each feeding the other's
input, each output going to its own side):

* **Stereo input is collapsed.** `fx_delay1` writes `(il + ir) >> 1`. A stereo
  source into a true cross-feedback pair keeps its sides decorrelated through
  the loop; here it is summed to mono before the line and the width of the wet
  path comes entirely from the two taps' *timing*.
* **The two sides cannot have different tone.** One damping filter serves both
  taps. A cross-feedback pair can have a different high cut per side, which is
  one of the things a dual delay is set up for.
* **The two sides cannot have different time.** The right tap is a fixed ratio
  of the left, so a 3:4 cross-rhythm between two independent times is not
  reachable. Within one line it never will be, because two independent times
  need two independent feedback paths and that is two lines.

A true cross-feedback pair costs **two lines**, i.e. half the maximum time
(0.74 s instead of 1.49 s at the lowest rate) plus a second write head, a
second damping filter and a second pack per sample — roughly 25 instructions
a sample on top. It is not recommended (§3), and the reason is that SPREAD
(§2.4) plus WIDTH (§2.8) reach most of what players want from one, at under a
tenth of the price.

### 1.4 What sets the repeat count

Three things, in this order of magnitude.

**The feedback gain.** `c->fb = p2 · 122 / 127`, applied as `(tl · fb) >> 7`,
so the maximum loop gain is `122/128 = 0.9531`. The number of laps to fall
60 dB is `60 / (−20·log₁₀(fb/128))`:

| FEEDBACK knob | loop gain | dB per lap | laps to −60 dB | at TIME = 500 ms |
| ---: | ---: | ---: | ---: | ---: |
| 16 | 0.117 | 18.6 | 3.2 | 1.6 s |
| 32 | 0.234 | 12.6 | 4.8 | 2.4 s |
| 64 | 0.477 | 6.44 | 9.3 | 4.7 s |
| 80 | 0.594 | 4.53 | 13.3 | 6.6 s |
| 100 | 0.750 | 2.50 | 24.0 | 12.0 s |
| 110 | 0.820 | 1.72 | 34.9 | 17.5 s |
| 127 | 0.953 | 0.42 | 143.9 | **72 s** |

**The damping filter**, which shortens the count at high frequencies only:
repeat *n*'s response is `|D(ω)|ⁿ`, so at the fixed 4.2 kHz corner the content
at 16 kHz is 11.7 dB down per lap on top of the feedback gain and is gone after
four repeats while the fundamental is still at −1.7 dB.

**The line quantiser**, which sets the floor. `fx_line_pack` truncates toward
zero, so it is strictly contracting — `|unpack(pack(x))| ≤ |x|` — by up to 3
bus units per lap. Anything circulating below one line LSB dies rather than
sustaining, which is deliberate (it is what stops limit cycles) and which puts
the hard floor at **78 dB below a 1.0 signal**. At 0.953 the geometric series
would reach 78 dB in 187 laps; the quantiser gets there sooner, and §2.11 shows
where that becomes a specification problem.

### 1.5 Modulating a tap — the interpolator, and what half a sample costs

Every control in §2 that moves a tap — TIME's glide, SPREAD's slew, MOD and
DETUNE — lands on the same read, and therefore on the same interpolator.

`fx_line_read` is a **linear** interpolator with a Q8 fraction. Its magnitude
response at fractional delay `d` is the textbook one (Laakso et al. §2):

```
    |H(ω, d)| = sqrt( 1 − 4·d·(1−d)·sin²(ω/2) )
```

which is 1 at `d = 0` and `d = 1` and worst at `d = 0.5`, where it collapses to
`|cos(ω/2)|`. At `fs = 44.1 kHz`:

| frequency | `d = 0.25` | `d = 0.5` | mean over all phases |
| --- | ---: | ---: | ---: |
| 4 kHz | −0.09 dB | **−0.36 dB** | −0.24 dB |
| 16 kHz | −4.19 dB | **−7.58 dB** | −3.80 dB |

**A half-sample error costs 7.6 dB at 16 kHz and nothing audible at 4 kHz.**
Three things follow and all three are load-bearing:

* **A static tap must land on a whole sample.** Every entry in
  `fm1_fx_delay_tab` is an integer and `fm1_fx_delay_q8` returns `value << 8`
  at a whole knob position, so `d = 0` and the interpolator is a copy. That is
  why claim D3 can be stated as an identity at all. Any control that adds a
  *fractional* offset at its neutral setting breaks D3 for a reason that has
  nothing to do with the control.
* **A moving tap pays the mean, not the worst case.** A tap sweeping uniformly
  across phases loses 3.8 dB at 16 kHz and 0.24 dB at 4 kHz per read. Inside a
  feedback loop that is **per lap**, which is JIANT's recorded finding — "the
  linear one was a low-pass on every pass, the repeats dulled" — and it is the
  argument for Hermite interpolation.
* **Here, Hermite is not required.** The loop already contains a deliberate
  one-pole at 4.2 kHz. Against `|D|` at 16 kHz (−11.7 dB per lap) the
  interpolator's 3.8 dB is a third of an effect that is already wanted. Below
  4 kHz, where the damping is nearly transparent, the interpolator costs
  0.24 dB a lap — about a tenth of what the feedback gain itself takes at
  FEEDBACK 100. **Linear stays**, and the eight instructions a Hermite read
  would cost are better spent on §2.6. This is a decision, it is reversible,
  and test D9 is where it would show up if it is wrong.

### 1.6 Pitch on the repeats — the two ways, and the one that fits

This is the arithmetic behind ask (b), and it is the section that decides it.

#### The crossfaded two-tap shifter (what the shimmer does)

`fx_sh_tick` reads a buffer with two taps half a window apart, each sweeping
its read position, each weighted by a triangle, the two triangles summing to
exactly 1.0 at every phase. To transpose by ratio `r`, a tap's delay must
change at `(r − 1)` samples per sample; sweeping across a span `S` therefore
takes

```
    L = S / |r − 1|      samples per crossfade cycle
    f_x = |r − 1|·fs / S  Hz, the crossfade rate
```

and at the crossover the two taps are `S/2` samples apart, so the sum is a
comb with its first notch at `fs/S` and notches every `2·fs/S`. **Those two
numbers trade against each other and `S` is the only free variable.** At
`fs = 44.1 kHz`:

| detune | `r − 1` | `S` for `f_x = 0.5 Hz` | first comb notch at that `S` |
| ---: | ---: | ---: | ---: |
| 5 cents | 0.00289 | 255 | 173 Hz |
| 25 cents | 0.01454 | 1283 | 34 Hz |
| 50 cents | 0.02930 | 2585 | 17 Hz |
| 1200 cents (the shimmer) | 1.000 | 88200 → clamped to 2048 | 21.5 Hz, at `f_x = 21.5 Hz` |

The shimmer escapes the trade because at `r = 2` the window length *is* the
span, so a 2048-sample window buys both a slow crossfade and a coarse comb,
and in any case its output is inside a diffuse reverb tail which decorrelates
the two taps before they can comb. **A delay repeat is not diffuse.** At 25
cents the structure gives a full-depth comb with notches every 69 Hz, sweeping
in and out twice per crossfade cycle — which is a slow flanger, not a detune.

Cost, if it were done anyway, reading the delay's own line rather than a
separate buffer (which is the one real saving over `fx_sh_tick`, since no
second write head is needed): one extra `fx_line_read` (12), two triangle
evaluations (4), two multiplies and a shift (6), the sum (1), the phase
advance (2), the two sweep offsets (6) — **≈ 31 instructions a sample**, plus
`S` line samples taken out of `FM1_FX_DSPAN`. At `S = 1283` and the lowest
rate stage that is 5132 full-rate samples, **116 ms off the 1.485 s maximum**.

#### Tap modulation (what this document specifies instead)

A delay whose read offset is moving at `v` samples per sample is playing back
at ratio `1 − v`, which transposes by `1200·log₂(1 − v)` cents. There is no
crossfade, no second tap, no comb, and no buffer beyond the swing itself. And
because the **feedback is taken from the same moving tap**, every lap is
transposed again: after *n* laps the repeat is `n·δ` cents away. That is
precisely "detune on the repeats", it compounds into a cloud exactly as asked,
and it is twelve instructions.

The modulator must be a **triangle**, not a sine. A triangle has constant
velocity, so the pitch offset is a constant `±δ` that flips sign at the turns;
a sine's pitch offset is `±δ` only at its zero crossings and zero at its peaks,
which is a wobble rather than a detune. The turns are a discontinuity in
velocity, not in position, so they are a pitch flip and not a click.

For a triangle of amplitude `A` line samples at rate `f_m`, the velocity is
`4·A·f_m / fs` and

```
    δ = 1200 · log₂( 1 + 4·A·f_m / fs )        cents
    A = ( 2^(δ/1200) − 1 ) · fs / ( 4·f_m )    line samples
```

| δ | `f_m = 0.1 Hz` | `0.2 Hz` | `0.5 Hz` |
| ---: | ---: | ---: | ---: |
| 5 cents | 319 | 159 | 64 |
| 25 cents | 1604 | 802 | 321 |
| 50 cents | 3231 | 1615 | 646 |

`A` comes out of the delay's usable span, so **slow and deep is expensive and
fast and deep is free**. Clamp `A` at **1024 line samples** — 4096 full-rate
samples, 93 ms off the maximum time at the lowest stage, 6 % — and the
reachable detune is 16 cents at 0.1 Hz and 79 cents at 0.5 Hz. Where the clamp
binds, **the panel shows the achieved detune, not the requested one**:
FILTER.md §4.2 and GRANULAR.md §1.2 are both the same lesson, that a clamped
table turns the top of a knob into a plateau while the display goes on
printing numbers that are not happening.

#### What the reduced-rate stages forbid, and what they do not

GRANULAR.md §1.8 records that a reduced-rate line cannot support upward pitch
shift, because an interpolating read at ratio `r` is a resampler and needs its
source band-limited to `Nyquist/r`. That constraint is real and it is the
reason the sprayer runs at full rate. **It does not bite here, and the number
says why.**

At stage 2 the line's Nyquist is 5512 Hz. The band that folds is everything
above `Nyquist/r`, which is

```
    r = 2      →  2756 Hz upward: half the band folds.      Fatal.
    r = 2^(100/1200) = 1.0595  →  the top 310 Hz folds.     Marginal.
    r = 2^(50/1200)  = 1.0293  →  the top 157 Hz folds.     Negligible.
    r = 2^(25/1200)  = 1.0145  →  the top 79 Hz folds.      Nothing.
```

The folded image lands mirrored just below Nyquist, in the top 1.4 % of the
band, where the loop's own 4.2 kHz damping filter has it 2 dB down at stage 2
and 12 dB down at stage 0 before it can circulate. **DETUNE is therefore
capped at ±50 cents and is legal at every rate stage.** The cap is a
specification, not a tuning choice, and it is what keeps GRANULAR.md's
constraint satisfied rather than argued with. Anything a semitone or more is
the sprayer's job, on a full-rate line, with a specification of its own.

### 1.7 The rate stages

`FM1_FX_LINE` is 16384 int16 per channel, which is 371.5 ms at 44.1 kHz. The
delay reaches 1.485 s by running the line at `FS >> d_sh`:

| `sh` | span, full-rate samples | time | bandwidth | knob |
| ---: | ---: | ---: | ---: | --- |
| 0 | 16376 | 0.371 s | full | 0 … 91 |
| 1 | 32752 | 0.743 s | ~11 kHz | 92 … 109 |
| 2 | 65504 | 1.485 s | ~5.5 kHz | 110 … 127 |

The boundaries land at knob **92** (16509 samples, 374 ms) and knob **110**
(33539 samples, 761 ms), and `fm1_fx_delay_stage` holds a 1/32 hysteresis so a
tap sitting on one does not re-stage on every wobble: coming down, stage 1 is
left at 15865 samples and stage 2 at 31729.

Three things the rest of the document depends on:

* **Every tap offset in line samples is `d_q8 >> sh`**, so a control that
  works in full-rate samples (MOD depth, DETUNE amplitude) must be converted,
  and one that works in line samples (the margin) must not be.
* **`FM1_FX_DEDGE` is 8**, and it is 8 and not 2 because JIANT measured what
  the shortfall costs at the longest time — the read wraps past the oldest
  sample onto the newest, "the input leaked into the wet", at −32 dB. Any
  control that modulates a tap eats into that margin and must declare how
  much (§2.5, §2.9).
* **Crossing a boundary is audible and cannot be made silent.** The samples
  already in the line stand for a different duration at the new rate, so the
  repeats shift once. What is claimed in §4 is not that it is inaudible but
  that it is a *pitch step and not a click* — D11 measures exactly that
  distinction.

### 1.8 Fixed point

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| line samples | int16, Q4-packed (`fx_line_pack`) | 13 bits for a 1.0 signal ≈ **78 dB**; the floor every tolerance in §4 is set against |
| tap offset `d_q8` | Q8 full-rate samples, int32 | 1/256 sample is a 0.055 dB interpolator error at 16 kHz — three orders below anything claimed |
| `d_rmul` / SPREAD | Q8, uint16 | 1/256 of TIME; at the shortest time (441) that is 1.7 samples, below the 8-sample tolerance of D7 |
| feedback `fb` | Q7, 0 … 122 | the ceiling is 0.953, and it is a ceiling (§2.3) |
| damping, both poles | the existing `fm1_tpt1_t` | trapezoidal, so the corner is the corner at every rate stage |
| DETUNE amplitude `A` | line samples, uint16 | whole samples: a fractional amplitude puts a fraction into the tap at the turn, which is D3's failure wearing a different hat |
| MOD / DETUNE phase | Q32 | the increment for 0.05 Hz is 4891 at 44.1 kHz; Q16 would quantise the rate to 3 % at the slow end |

**Round on the way out of the feedback path and nowhere else.** `fx_line_pack`
truncates toward zero on purpose (its own comment gives the measurements:
round-to-nearest produced a limit cycle in the reverb, idling at a constant 4
bus units at DECAY 10 and *growing* from 30 to 73 at DECAY 127). That decision
stands for every path except FREEZE, where it is wrong and §2.11 says why.

---

## 2. The controls

Each row says what a control does at both ends and what it must not do,
because every one of them is a knob a player will move while a drone is
sounding.

**What is built.** Six slots, from `FM1_FX_PN` and `FM1_FX_PKIND` in
`fm1_route.h` — the two tables the device itself reads:

| slot | name | kind | |
| ---: | --- | --- | --- |
| 0 | MIX | `K_PCT` | |
| 1 | TIME | `K_DMS` | milliseconds when free, the **subdivision** when synced (§2.13) |
| 2 | FEEDBK | `K_PCT` | |
| 3 | DAMP | `K_PCT` | a one-pole in the feedback path |
| 4 | SPREAD | `K_DMODE` | replaces MODE; reads as the nearest fraction (§2.4) |
| 5 | SYNC | `K_SYNC` | a switch (§2.13) |
| 6–15 | `----` | | free |

**What was proposed and not built.** The list below is this document's
original design, kept because the reasoning in §2.5–§2.12 and the costings in
§3 are what make the case for each. **Its slot numbers are not the shipped
ones** — SYNC was specified at slot 12 and landed at 5, taking the number this
table had pencilled in for DETUNE, and slot 3 shipped as DAMP rather than
HICUT:

| proposed | name | kind |
| ---: | --- | --- |
| 5 | DETUNE | `K_CENT` |
| 6 | DRIFT | `K_RATE` |
| 7 | LOCUT | `K_HZ` |
| 8 | WIDTH | `K_BIP` |
| 9 | MOD | `K_PCT` |
| 10 | DIFFUS | `K_PCT` |
| 11 | FREEZE | `K_ONOFF` |

> A design table that outlives its design drifts silently, because nothing
> compiles it. This one claimed SYNC sat at slot 12 for as long as SYNC has
> existed at slot 5.

### 2.1 TIME

| | |
| --- | --- |
| **Range** | 441 … 65504 samples (10.0 ms … 1.485 s), exponential, **4.02 % = 68.2 cents a step**, from `fm1_fx_delay_tab` interpolated in Q8 so SHIFT still moves the tap |
| **At 0** | 10 ms. A slapback; with FEEDBACK up it is a metallic comb whose first notch is at 100 Hz, which is a legitimate resonator sound on a drone and not a degenerate one. |
| **At 127** | 1.485 s. One repeat is longer than most phrases; with FEEDBACK 127 the tail lasts 72 seconds (§1.4). |
| **Must not** | **jump.** `d_q8` chases `d_tgt` at `FM1_FX_DSLEW` (1/8 sample a sample), which is a tape glide of +2.04 / −2.31 semitones while the knob moves. A delay line read at a suddenly different point is a discontinuity and there is no crossfade cheap enough to hide one here. |
| **Must not** | **take all day.** The glide rate was set when the range was 371 ms and crossing it took 2.9 s. Across 1.485 s the same rate takes **11.8 s** (§7 gap 2). |
| **Must not** | **click at a rate-stage boundary.** It will *shift* (§1.7); D11 is the line between the two. |

### 2.2 FEEDBK

| | |
| --- | --- |
| **Range** | 0 … 0.953 (`p2 · 122 / 127`, applied `>> 7`) |
| **At 0** | One repeat. This is the setting D3's identity is measured at. |
| **At 127** | 144 laps to −60 dB (§1.4). |
| **Must not** | **reach or exceed 1.0.** Not by the knob, not by the modulation matrix, and not by anything added to the loop. The shimmer's own history is the argument: summing the shifted tap into the reverb loop rather than crossfading it put the total at **1.34 and it reached the rail in six seconds**. Anything placed in this loop — DETUNE, DIFFUS — must be crossfaded or allpass, i.e. unity by construction, never summed. |
| **Must not** | **brighten with each lap** (§6.2). |
| **Must not** | **accumulate DC or the fundamental** — that is LOCUT's job and LOCUT is inside the loop (§2.7). |

### 2.3 HICUT — the damping already in the loop

| | |
| --- | --- |
| **Range** | 1 kHz … 18 kHz, exponential, on the existing `c->damp` one-pole; **18 kHz is off**, i.e. transparent below 16 kHz within 0.5 dB |
| **At 0** | 1 kHz. Two repeats and the top has gone; the third is a thud. Dub. |
| **At 127** | Transparent. The repeats are exact copies apart from the quantiser, and FEEDBACK near the top is then genuinely dangerous — which is correct, and is why the knob exists. |
| **Default** | 4186 Hz — MIDI note 108, which is where `fx_chan_init` already sets it and therefore the value that keeps every existing patch sounding the way it was dialled. The default must land on this to within one knob step. |
| **Must not** | **move the first repeat's level.** A one-pole's DC gain is 1; if the measured low-frequency level changes with HICUT, the filter has been placed on the output instead of in the loop, or it is normalising. |
| **Must not** | **be bypassed at the top of the knob by a branch.** Make 18 kHz transparent by coefficient, not by a conditional — a branch changes the loop's group delay by a sample at one knob position, which is a click when the knob crosses it. |

### 2.4 SPREAD — the continuous ping/pong control

This is ask (a). §7 establishes that the engine already multiplies the right
tap by a continuous Q8 value and that MODE merely quantises it to three
entries.

| | |
| --- | --- |
| **Range** | the right tap at **1/1 … 1/4** of TIME, from a 128-entry Q8 table, **exactly 256 at knob 0 and exactly 128 at knob 64** |
| **At 0** | Both taps together: a centred mono echo. Identical to MODE = SINGLE. |
| **At 64** | `T/2`: **L . R . L . R**. Identical to MODE = PING-PONG, which is where an unset slot (64) lands — so every patch written before SPREAD existed keeps the voicing it had. |
| **At 127** | `T/4`: the right tap lands twice inside each left repeat's period, which reads as a gallop rather than an alternation. |
| **Where DUAL went** | `171/256` is `2/3`, which on a monotone map from 256 to 64 lands at **knob ≈ 43**. A continuous knob cannot preserve the old MODE ordering, because `{256, 128, 171}` is not monotone. This is the one compatibility break and it affects only patches saved with MODE at the top of the knob. |
| **Must not** | **move the left tap.** The feedback is taken from it and the loop period is TIME. `test_delay_mode` already asserts this and the assertion must survive. |
| **Reads as** | the **nearest fraction** of TIME, not a percentage — `1/2`, `2/3`, `3/4`. See below. |

**The display.** A continuous control over 128 positions has no natural label:
a percentage says nothing about rhythm, and the knob's whole purpose is the
ratio between the two taps. So the panel shows the nearest fraction with a
denominator of 16 or less, found by brute force over all 128 positions.

Exactness is the wrong bar. Requiring the fraction to be exact marked **116 of
128** positions as approximate, which is the same as marking none of them: a
reader learns to ignore the symbol. The threshold is **1%** instead, which
marks **44 of 128** with a leading `~`, and the worst error anywhere on the
knob is **3.23%** — below what the ear resolves as a rhythmic placement.

The widest label is `~15/16`, six characters against the seven the value
column fits, which is why TIME did not need a row of its own.
| **Must not** | **exceed 256.** A ratio above 1 puts the right tap past the left and therefore past `FM1_FX_DSPAN`, where `fx_line_read` clamps `di` silently — a knob whose top is a plateau the panel does not mention. |
| **Must not** | **reach 0.** The floor of 64 keeps the right tap at `T/4 ≥ 110 samples` even at the shortest TIME, so it can never collapse onto the write head and leak the dry input into the wet. |
| **Must not** | **step.** The right tap's offset must be slewed, not the ratio. Slewing `d_rmul` by 1 per sample moves the tap by `TIME/256` samples per sample — 78 samples a sample at a 20000-sample TIME, which is a tear. Carry a second current/target pair in Q8 *samples* and slew it at `FM1_FX_DSLEW`, exactly as `d_q8` is slewed. That makes the right tap glide like the left and costs §3's four cycles. |

### 2.5 DETUNE — pitch on the repeats

This is ask (b). §1.6 is the derivation; this is the control.

| | |
| --- | --- |
| **Range** | **0 … ±50 cents**, bipolar, calibrated in cents and printed in cents |
| **At 0** | The repeats are exact copies. The modulator is **branched out entirely** (§3), so a patch that does not use it pays two instructions. |
| **At +50** | Each lap is 50 cents sharp of the one before. After eight laps the cloud spans 400 cents — a major third of smeared copies, which is the sound asked for. |
| **At −50** | The same, falling. On a drone this is the more useful direction, because the cloud sinks under the held note instead of crowding it. |
| **Implementation** | A triangle on the tap offset (§1.6), amplitude `A = (2^(δ/1200) − 1)·fs/(4·f_m)` line samples, `A` clamped at 1024. The feedback is taken from the modulated tap, which is what makes the detune compound per lap. |
| **Must not** | **exceed ±50 cents.** Above that the fold-down at rate stage 2 stops being negligible (§1.6) and the required amplitude stops fitting. The cap is in the parameter, not in a comment. |
| **Must not** | **print a detune it is not achieving.** Where the 1024-sample clamp binds, the panel shows the achieved cents. |
| **Must not** | **move the write head.** Only the read moves. A modulated write is a resampler on the input with none of the band-limiting. |
| **Must not** | **be a sine.** §1.6: a sine's pitch offset is `±δ` only instantaneously; a triangle's is constant. |
| **Must not** | **eat the margin silently.** `A` line samples come out of `FM1_FX_DSPAN`, so the maximum TIME falls by `A << sh` full-rate samples — at the clamp and stage 2, 93 ms of 1485. The TIME table must be re-clamped against the margin in force, and the panel must show the shortened maximum. |

### 2.6 DRIFT — the detune rate

| | |
| --- | --- |
| **Range** | 0.05 … 5 Hz, exponential, shared by DETUNE and MOD |
| **At 0** | 0.05 Hz: twenty seconds up, twenty seconds down. The detune reads as two fixed tunings the patch slowly alternates between — which on a drone is the most musical setting and the most expensive in buffer (§1.6's table). |
| **At 127** | 5 Hz: a vibrato on each repeat rather than a detune on the cloud. Cheap, and a different effect. |
| **Must not** | **reset the phase when it is turned.** A rate change must change the increment and leave the accumulator alone, or the modulator jumps and the tap tears. |
| **Must not** | **be free of jitter on a drone.** `fm1_lfo.h` already carries a JIT control for exactly this reason: two delay channels at the same nominal rate will phase-lock to the ear. A small per-cycle rate jitter drawn from `fm1_lfo_rand` is five instructions at the turn only, and it is recommended. |

### 2.7 LOCUT — the high-pass in the feedback path

| | |
| --- | --- |
| **Range** | 20 Hz … 400 Hz, exponential; **20 Hz is off** |
| **At 0** | Off. Correct for a short bright delay, and the setting at which a 55 Hz drone at FEEDBACK 120 will build up (§6.1). |
| **At 127** | 400 Hz. The repeats keep only the upper register, which is how a long delay stays out of the way of a sustained bass note — the single most useful thing this control does on this instrument. |
| **Must not** | **be on the output.** Same argument as §1.2 in the opposite direction: on the output it is a tone control, in the loop it is what stops the bottom accumulating by `1/(1−k)` = 21× at FEEDBACK 127. |
| **Must not** | **be a second order anything.** One pole. A steeper high-pass in a feedback loop is a phase rotation the loop sees on every lap, and the resonance that produces is not a knob anybody asked for. |
| **Must not** | **remove the DC blocker's job.** At 20 Hz "off" the loop still has unity gain at DC. If the line can carry a static offset — and the Q4 pack's truncation toward zero means it can only *lose* one, never gain one — this is safe; D13 measures it rather than assuming it. |

### 2.8 WIDTH — on the wet pair only

| | |
| --- | --- |
| **Range** | 0 … 2×, the same mid/side arithmetic `FX_WIDTH` already uses, with **64 = exactly 1.0** |
| **At 0** | Mono wet. Both taps to both sides; SPREAD becomes a rhythm rather than a placement. |
| **At 127** | About 2× wide. With SPREAD at 64 the two taps are already hard-ish left and right; widening past unity pushes them out of phase. |
| **Must not** | **touch the dry path.** The wet is widened and the dry is not, which is what the dry-identity claim D1 requires. |
| **Must not** | **collapse in mono.** At WIDTH 127 the mono sum must stay within 3 dB of the WIDTH 64 mono sum (claim D14). A width control that disappears on a mono PA is the commonest stereo bug there is. |
| **Must not** | **change the level at 64.** `FX_WIDTH` has already paid for this one: an earlier `* 2` made the centre detent 2× wide and the unity test caught it. |

### 2.9 MOD — wow and flutter on the output tap

DETUNE modulates the tap the feedback is taken from, so it compounds. MOD
modulates **the output taps only**, so it does not: it is a chorus on the wet
path, the same depth on every repeat.

| | |
| --- | --- |
| **Range** | 0 … 64 line samples of swing, at the DRIFT rate |
| **At 0** | The repeats are exact copies. JIANT defaults its equivalent to zero for the same reason, and the reason is that a delay that cannot be exact is a delay you cannot use as a delay. |
| **At 127** | 64 line samples at 0.5 Hz is ±9 cents of wow on the wet path — a tape machine. |
| **Must not** | **reach the margin.** 64 line samples is 256 full-rate samples at stage 2, 5.8 ms of the 1485, and the TIME maximum falls by that much. Pre-bias the target down by the depth so the knob's claimed time is the centre of the swing, not its top. |
| **Must not** | **modulate the feedback tap.** That is DETUNE, it compounds, and getting the two confused gives a delay whose wow grows without bound on every lap. |
| **Must not** | **share a phase with DETUNE.** Same rate, different phase (offset by a quarter cycle), or the two modulations add into one. |

### 2.10 DIFFUS — allpasses in the feedback path

| | |
| --- | --- |
| **Range** | 0 … 0.7 coefficient on two series allpasses in the loop, lengths 149 and 239 line samples (mutually prime, and prime to nothing else in the loop) |
| **At 0** | Coefficient zero: the allpasses are pure delays of 388 line samples, which is a fixed addition to the loop period and must therefore be **subtracted from the tap offset** so TIME still means TIME. |
| **At 127** | 0.7. Each repeat is smeared over about 20 ms; after four laps a single transient has become a wash. On a drone with latched notes this is the control that turns the delay into a reverb's cheaper cousin. |
| **Must not** | **change the loop gain.** An allpass is unity at every frequency by construction, `(−g + z⁻ᴺ)/(1 − g·z⁻ᴺ)`, and that is the only reason it is safe to put one inside a 0.953 loop. If the measured loop gain moves with DIFFUS, the structure is a comb and not an allpass. |
| **Must not** | **change TIME.** See above: its 388 samples come off the tap. |
| **Must not** | **exceed 0.7.** Above that the allpass's impulse response gets long enough that the smear is a ringing rather than a diffusion, and it costs the same cycles either way. |

### 2.11 FREEZE — stop writing the input

The highest-value control in this document per cycle, and on this instrument it
is not close. A drone machine with latched notes and a 1.5 s loop that can be
held indefinitely is an instrument; the same thing with the input always mixed
in is an effect.

| | |
| --- | --- |
| **Range** | off / on |
| **On** | The input is no longer written. The loop gain is forced to 1.0 and the damping filters are bypassed, so what is in the line stays in the line. |
| **Off** | The write resumes **at the same position**, with FEEDBACK and the damping back at their knob values. |
| **Must not** | **be implemented by muting the input.** Muting leaves the loop at its FEEDBACK gain, so the frozen material decays at the knob's rate and dies. GRANULAR.md §2.6 names this as the commonest way to get FREEZE wrong, and the symptom names its own cause: "freeze works but it fades out". |
| **Must not** | **reset anything.** Not `d_w`, not `d_q8`, not the modulator phases. A pointer reset puts a step in the line that every lap will read. |
| **Must not** | **decay, and it is the line quantiser that makes this hard.** `fx_line_pack` truncates toward zero and is therefore *strictly contracting* by design (§1.4). At unity loop gain that is a bleed of up to 3 bus units a lap: for a −12 dBFS signal (≈ 8200 bus units) about 0.002 dB a lap, which is **0.21 dB/s at TIME = 10 ms and 0.002 dB/s at TIME = 1.0 s**. So FREEZE must switch the line write to **round-to-nearest** for as long as it is on. That is the one place this engine's standing rounding rule is reversed, it is reversed deliberately, and `fx_line_pack`'s own comment is the warning: round-to-nearest amplifies small values and produced a limit cycle in the reverb. The risk is bounded here because the loop is only at unity while FREEZE is on and nothing is being added to it, and **D12 measures it over 120 s and fails on growth**, not only on decay. |
| **Must not** | **be a knob that latches on a sweep.** It is a switch; a CC above 64 is on. |

### 2.12 DUCK — declined

A compressor on the wet driven by the dry input's envelope. It is cheap (§3,
24 cycles) and it is the one control on the conventional list that this
instrument should not have.

A duck exists so that repeats get out of the way of a *new* note and come back
in the gap. **There are no gaps here.** A latched drone holds the follower at
its ceiling for as long as the patch sounds, so DUCK becomes a static gain
reduction on the wet — a worse MIX knob, with an attack time. The player's
report would be "the delay is quieter than the mix says", which is the shape of
every fault `docs/dsp/README.md` exists to prevent.

It is declined on the record rather than omitted, so that it does not get
re-proposed. If the instrument ever grows a percussive mode it comes back with
its own specification.

### 2.13 SYNC — shipped

Tempo divisions cost **nothing per sample**: SYNC is a different map from the
knob to `d_tgt`, run at knob rate. This section used to say they could not be
implemented because there was no tempo in the engine to divide. A clock
receiver exists now, and they are live.

**SYNC is a switch, and the division lives on the knob it modifies.** That is
the second design of this control; the first made SYNC itself the subdivision,
which meant one knob answered two unrelated questions and the panel could only
show one of them. Now:

| | |
|---|---|
| **SYNC** | off or on. On the wire it is still an 0..127 slot, read as on at **>= 64** |
| **TIME** | milliseconds when free, the **subdivision** when synced — same byte, so switching sync off restores the time that was set |

The slot keeps its 0..127 range rather than declaring `max 1` because an FX
slot's name and kind follow the loaded TYPE but its **range does not**.
Narrowing it would change a slot's range on a type switch and drag any
automation lane with it. So SYNC is a two-member band instead — display
information, not a type change — and 64 is exactly normalised 0.5 on a 0..127
parameter, which is where a host's stock toggle already switches.

Divisions run `1/16 … 1 BAR` including dotted and triplet forms. The clamp is
to the **nearest reachable** time with the panel showing what it got: at 60 BPM
a whole bar is 4 s and the line reaches 1.485.

The same switch drives each LFO's RATE, by the same rule.

**TIME stops being slewed while SYNC is on, and that is not a detail.** Every
other continuous slot glides: a one-pole at block rate, so a knob move takes
about 46 ms to land instead of clicking. A synced TIME is not continuous — it
selects a note value — so gliding it means passing through the divisions in
between. Measured before the guard existed, a move from knob 20 to 110 crossed
**nine divisions over 197 ms**, crossfading at every one.

The engine already knew this rule and had it filed under the wrong control.
`fm1_params.h` lists SYNC as unsmoothed and explains why in exactly these
terms — because SYNC *used to be* the subdivision. Moving the subdivision onto
TIME moved the hazard and left the guard behind. It cannot live in the kind
table either, since the answer depends on whether that channel is synced right
now, so it is `fm1_fx_slot_is_smoothed_live` in `fm1_route.h`, resolved by the
one caller that holds the rack. `sync_probe` check 10 asserts it, together with
the control that matters: slot 1 is TIME on a delay and **RATE on a chorus**,
and a chorus must keep its glide.

---

## 3. Cost, per parameter

This is the deciding section.

**The conversion.** `docs/MEASUREMENTS.md` measures `FX_DELAY` at **159,231 cycles a
block against `FX_NONE`'s 117,082** — 42,149 emulator cycles per 256-frame
block, 3.31 % of the emulator's budget and **6.6 % of the device's**, device
against emulator being 1.90× measured on the three-voice bench. Of that, about
13,200 cycles a block is channel plumbing every effect pays regardless. The
delay's own code is therefore about **137 emulator instructions a sample**, and

```
    1 emulator instruction per sample  ≈  1.9 device cycles per frame
                                       ≈  0.035 % of the 5,442-cycle frame
```

Round to **2 cycles and 0.037 %** and every row below is budgeted at that.

**The headroom.** Three voices and four effects measure 85 % of the device, so
there is about **15 % total — 816 device cycles a frame — across the whole
rack**, not per channel. Every number below has to be read against that one
figure, and against the fact that four channels can all be delays.

### 3.1 The table

Ranked by value per cycle, which is the order they should be built in.

| # | Control | emu instr/sample | device cyc/frame | % frame | verdict |
| ---: | --- | ---: | ---: | ---: | --- |
| 1 | **HICUT** (wire the dead knob) | 0 | **0** | 0.00 | **free** |
| 2 | **SPREAD** continuous | +2 | **+4** | 0.07 | **free** |
| 3 | **FREEZE** | +3 | **+6** | 0.11 | **free** |
| 4 | **DETUNE + DRIFT** (tap modulation) | +12 | **+23** | 0.42 | **cheap** |
| 5 | **LOCUT** (one pole in the loop) | +7 | **+14** | 0.26 | **cheap** |
| 6 | **WIDTH** (mid/side on the wet) | +8 | **+16** | 0.29 | **cheap** |
| 7 | **MOD** (output taps only) | +10 | **+20** | 0.37 | **cheap** |
| 8 | **DIFFUS** (two allpasses in the loop) | +20 | **+40** | 0.74 | **expensive** |
| 9 | **SYNC** | 0 | **0** | 0.00 | free, **and shipped** |
| — | *DUCK* | +12 | +24 | 0.44 | cheap, **declined** (§2.12) |
| — | *DETUNE as a crossfaded shifter* | +31 | +62 | 1.14 | **does not fit** (§3.3) |
| — | *true cross-feedback ping-pong* | +25, **and half the maximum time** | +48 | 0.88 | **does not fit** (§3.3) |
| — | *Hermite interpolation* | +8 per tap | +30 | 0.56 | not needed (§1.5) |

**Everything recommended, all of it on at once: +123 device cycles a frame,
2.3 points, 15 % of the available headroom.** A delay channel goes from 6.6 %
to 8.9 % of the device.

### 3.2 Branch-gate every one of them

This is the architectural requirement and it is not optional.

Four channels can all be delays. Four fully-featured delays at 8.9 % is 35.6 %
against today's 26.4 %, which is **nine points on top of a worst case that
already measures 96 % on one core**. That does not fit.

So each of rows 4 through 8 must be **skipped by a branch at its neutral
value**: DETUNE 0, MOD 0, DIFFUS 0, WIDTH 64, FREEZE off, LOCUT at 20 Hz. A
test is two instructions; the feature is 14 to 40 cycles. A patch then pays for
what it turns on, and a four-delay patch with everything off costs exactly what
four delays cost today.

The reverb deliberately does the opposite — `rv_shim` is zero for the other two
rooms, "which is what switches the pitch shifter off, there is no second code
path" — and that is correct *there*, because the shifter is a multiply by zero
inside a loop that is already running. It is wrong here, because these are
whole blocks and the cost of running them at neutral is the full cost.

### 3.3 What does not fit, plainly

* **A crossfaded pitch shifter on the repeats**, at 62 cycles a frame plus 116
  ms off the maximum time, is affordable in cycles and is declined on its
  *sound*: §1.6 shows that at ±25 cents the crossfade produces a full-depth
  comb with notches every 69 Hz, sweeping twice per cycle. It would need
  DIFFUS running as well to decorrelate the two taps — the reverb tail is what
  flatters the shimmer — which is 102 cycles a frame, 1.9 points, and still
  only reaches the ±50 cents that tap modulation reaches for 23. **It is the
  wrong structure for this ratio range**, not merely the expensive one.
* **True cross-feedback ping-pong** costs half the maximum delay time. 0.74 s
  instead of 1.485 s, to buy stereo-input preservation and per-side tone on an
  instrument whose own output is already a mono-summable drone. No.
* **Four delay channels with everything enabled** do not fit on one core, and
  do fit on two (the split brings the heavy patch from 96 % to ~75 %). §3.2 is
  what keeps the one-core case safe without a `FM1_DLY_MAX` cap; if the
  branch-gating is not done, a cap becomes necessary and it should be 2, by
  the same arithmetic that set `FM1_RV_MAX`.
* **Hermite interpolation** is 30 cycles a frame for a third of an effect the
  damping filter is already producing deliberately (§1.5). Not now; D9 is where
  it would prove itself needed.

### 3.4 Recommended implementation order

| step | what | cycles | why here |
| ---: | --- | ---: | --- |
| 1 | HICUT: wire slot 3 | 0 | a knob that prints a number and does nothing is the exact fault this directory exists to end |
| 2 | Fix the TIME glide rate (§7 gap 2) | 0 | one constant; the current 11.8 s sweep is a bug, not a feature |
| 3 | SPREAD, with the right tap slewed | +4 | ask (a), and it is four cycles |
| 4 | FREEZE | +6 | the biggest change in what the instrument *is*, for six cycles |
| 5 | LOCUT | +14 | makes FEEDBACK above 0.9 safe on a bass drone; everything after this is more fun with it in place |
| 6 | DETUNE + DRIFT | +23 | ask (b) |
| 7 | WIDTH | +16 | |
| 8 | MOD | +20 | shares DRIFT's generator, so it is cheaper built second |
| 9 | DIFFUS | +40 | last, because it is the only expensive one and the only one whose absence nobody will report |

SYNC when a clock exists. DUCK never.

---

## 4. Expected behaviour

Fourteen claims. Each is a number and §5 says how to measure it.

**D1 — the dry path is an identity.** At MIX 0, `out[n] == in[n]` for every
sample, exactly, as integers, with every other control arbitrary and the line
pre-excited. No tolerance. (`docs/dsp/README.md`, standing rule.)

**D2 — the tap lands where the knob says.** For every one of the 128 TIME
positions, the first repeat's peak shall fall within `(1 << sh)·3 + 2` samples
of `fm1_fx_delay_tab[k]`. That is 5 samples at stage 0, 14 at stage 2 — 0.3 ms,
which is below anything audible against a 10 ms minimum. (`test_delay_long`
already asserts this at six positions; the claim is all 128.)

**D3 — wet identity.** At FEEDBACK 0, MIX 127, HICUT 127, SPREAD 0, DETUNE 0,
MOD 0, DIFFUS 0, rate stage 0, and TIME at a whole-sample position:
`out[n + T] == 4·trunc(in[n]/4)` for every `n`, exactly. In spectral terms, the
per-harmonic gain of the wet path shall be **0.00 ± 0.10 dB** at every harmonic
below 16 kHz. A delay is magnitude-flat, so there is nothing else it can be;
any departure is the interpolator, the pack, or the rate stage, and §6 names
which by its shape.

**D4 — the longest time is past 1.4 s.** `fm1_fx_delay_tab[127] = 65504` =
1.4853 s. (Already asserted.)

**D5 — the comb is the comb.** With TIME an exact whole number of the test
saw's periods and the signal therefore on every comb peak, the measured wet
gain at harmonic *n* shall be

```
    |H_n| = 1 / ( 1 − (fb/128)·|D(ω_n)| )      within ±0.5 dB
```

at FEEDBACK ∈ {0, 32, 64, 100} and HICUT ∈ {0, 64, 127}, where `|D|` is the
damping one-pole's magnitude at its configured corner. At FEEDBACK 0 this
reduces to D3. This one claim measures the feedback gain, the damping filter's
response and the loop topology in a single pass against a formula that is
exact.

**D6 — feedback decays.** At FEEDBACK ≤ 100 (loop gain 0.75) the wet output
shall fall below −60 dBFS within **24 repeats**, and at every FEEDBACK the
sequence of repeat peaks shall be **monotonically non-increasing** and shall
never exceed `fb/128` times its predecessor by more than 0.2 dB. At FEEDBACK
127 the measured per-lap ratio shall be within +0 / −1.5 dB of 0.9531 — never
above it.

**D7 — SPREAD is continuous.** Across knob 0…127 the measured right-tap offset
shall be monotonically non-increasing, every step shall be at most `TIME/64`
samples, and **no step at knob 42, 43, 64 or 85 shall exceed 1.5× the median
step** — i.e. there is no discontinuity where the three old MODE positions
were. Additionally `d_rmul(0) == 256` and `d_rmul(64) == 128` exactly, so old
patches are preserved.

**D8 — DETUNE is in cents and it compounds.** At DETUNE δ and FEEDBACK set for
at least six audible repeats, the fundamental of repeat *n* shall be at
`f₀ · 2^(n·δ/1200)` within **±3 cents** for `n = 1…6`, at δ ∈ {−50, −25, −5,
+5, +25, +50}. At δ = 0 every repeat shall be within **±1 cent** of `f₀` — that
half of the claim is what catches a shifter that is accidentally always on.

**D9 — the repeats get darker, never brighter.** For every HICUT setting and
every FEEDBACK, the energy of repeat `n+1` above 4 kHz shall be strictly less
than that of repeat `n`, and the ratio shall track `|D(ω)|` within ±1.5 dB per
harmonic. This is the claim that would fail if linear interpolation on a moving
tap were costing more than §1.5 predicts.

**D10 — nothing is created below the input band.** With a saw at 107.666 Hz,
energy below the fundamental shall be **≥ 60 dB** below the strongest partial,
at every setting of every control, at every rate stage, after 120 s. (README
identity requirement; it is also the LOCUT and DC claim.)

**D11 — a rate-stage boundary is a pitch step, not a click.** Sweeping TIME
across knob 92 and knob 110 in both directions with a 110 Hz sine at −6 dBFS:
the output high-passed at 8 kHz shall have band energy **≤ −60 dBFS** and **no
isolated sample exceeding 10× that residual's own RMS**. The repeats *will*
shift once in time and that is accepted; a click is broadband and sparse, which
is exactly what those two numbers together detect.

**D12 — FREEZE holds.** With FREEZE on and the input muted: at TIME ≥ 500 ms,
RMS per 1-second window within **±1.0 dB** of the first window over **120 s**,
and the strongest partial's frequency within **±1 cent** over the same period.
The output must not reach zero, must not settle to DC, **and must not grow** —
growth by more than 0.5 dB over 120 s is a limit cycle and fails. At TIME <
100 ms the measured decay is **reported, not asserted**: the quantiser bleed is
0.21 dB/s at 10 ms and that is a hardware fact (§2.11).

**D13 — the loop is DC-free.** After a 1-second burst at −6 dBFS into FEEDBACK
127 followed by 120 s of silence, the DC bin shall be **≥ 70 dB** below the
strongest partial and the running peak shall never exceed the burst peak by
more than **1 dB** — at every DETUNE, every DIFFUS and every SPREAD.

**D14 — the image does not collapse in mono.** At WIDTH 127 the energy of
`L + R` shall be within **3 dB** of the same measurement at WIDTH 64, at every
SPREAD position.

**D15 — no zipper.** Any single control moved across its full range in 64 steps
over one second, with a 110 Hz sine at −6 dBFS: output high-passed at 8 kHz
shall have band energy **≤ −60 dBFS** and peak ≤ 10× RMS. This applies to
TIME, SPREAD, HICUT, LOCUT, WIDTH, MOD, DIFFUS and DETUNE, each measured alone.

---

## 5. The acceptance tests

`dsp/host/saw_probe.cc` provides the measurement. `saw_response_full(f0, fn,
ctx, &r)` returns per-harmonic gain in dB against an exactly known `1/n`
reference; `saw_response` is the gains-only form. It is additive, so the source
cannot alias; it nudges `f0` so every harmonic lands dead centre in a DFT bin,
so there is no window and no leakage correction; it settles two full passes
before measuring; and **it self-checks against a pass-through**, which must read
0.000 dB at every harmonic within 0.001 dB before any other number it prints
means anything. That rule is not negotiable.

The impulse harness already exists: `delay_impulse_long` in
`dsp/tests/test_mix.cc` drives one channel for up to 70,000 frames through the
per-sample path, and `dt_long_peak_side(side, from, to)` finds a side's peak.
Every tap-position test below is that harness with a different loop.

### 5.0 Making a delay measurable

Three things, and the first is the one that makes the rest exact.

1. **Put the delay on a comb peak.** `saw_response_full` chooses
   `periods = round(65536·f0/fs)` and then `win = round(periods·fs/f0)`.
   Request **f₀ = 107.666 Hz** and it picks `periods = 160`, `win = 65536`
   exactly — REVERB.md §3.0 derives the same number for the same reason. One
   period is then **409.600 samples**, and **T = 4096 samples is exactly 10
   periods**. With the tap there, every harmonic of the saw sits on a comb
   peak and D5's formula is exact rather than approximate. `T = 4096` is not a
   table entry, so set `c->d_tgt = c->d_q8 = 4096 << 8` and `c->d_sh = 0`
   directly; the public setters are for D2, where the table *is* what is being
   tested.

2. **Settle for the loop, not for the block.** `SAW_SETTLE` is two passes of
   the saw, which is right for a filter and far too short for a loop at
   FEEDBACK 127 (144 laps to −60 dB). Before measuring with feedback, run
   `laps = ceil(60 / (−20·log₁₀(fb/128)))` additional laps of `T` samples. A
   feedback delay measured before its loop has filled reads as a block with a
   notch at every comb frequency, and the notch depth moves when the settle
   time changes — which is how to tell it apart from a real one.

3. **Reset deterministically.** `fx_rack_init`, then the slots, **then the
   type** — `fx_chan_set_type` is the only thing that snaps `d_q8` onto its
   target, and setting TIME on an already-running delay slews there over
   seconds. `test_delay_mode` already records this and it bit once.

### 5.1 The tests

Every test runs the full control it names and **fails on any single position**.
An average across a knob hides exactly the faults this is for.

| # | Claim | Setup | Procedure | Pass |
| --- | --- | --- | --- | --- |
| **T0** | the harness | pass-through block | `saw_response_full` at 107.666 Hz | every harmonic **0.000 ±0.001 dB**; then a 0.5× block reads **−6.0206 dB** everywhere |
| **T1** | D1 dry identity | MIX 0, every other control at a random position, line pre-excited by 2 s of saw | saw, noise and a full-scale square, 2 s each | `max abs(out − in)` **exactly 0**, as integers |
| **T2** | D2 tap position | FEEDBACK 0, SPREAD 0 | for **all 128** TIME positions: impulse, `dt_long_peak`, compare with `fm1_fx_delay_tab[k]` | within `(1<<sh)·3 + 2`; print want/got/stage/tolerance on every line |
| **T3** | D3 wet identity | MIX 127, FEEDBACK 0, `T = 4096`, stage 0, everything else neutral | compare `out[n+T]` with `4·trunc(in[n]/4)`; then `saw_response_full` at 107.666 Hz | sample compare **exactly 0**; every harmonic **0.00 ±0.10 dB** below 16 kHz |
| **T4** | D5 the comb | `T = 4096`, f₀ 107.666 Hz, settle per §5.0(2) | `saw_response_full` at FEEDBACK ∈ {0,32,64,100} × HICUT ∈ {0,64,127} | each harmonic within **±0.5 dB** of `1/(1 − (fb/128)·|D(ω_n)|)`; report the solved `|D|` curve beside the analytic one-pole |
| **T5** | D6 decay | impulse, TIME 500 ms | peak per lap for 160 laps, at FEEDBACK 16…127 in steps of 8 | monotone non-increasing; per-lap ratio ≤ `fb/128` + 0.2 dB and ≥ −1.5 dB of it; at FEEDBACK 100, −60 dBFS **by lap 24** |
| **T6** | D7 SPREAD continuity | FEEDBACK 0, TIME knob 40 | impulse at every SPREAD 0…127; `dt_long_peak_side(1, …)` | monotone; every step ≤ `TIME/64`; no step at 42/43/64/85 above 1.5× the median; `d_rmul(0)==256`, `d_rmul(64)==128` |
| **T7** | D8 DETUNE | saw 107.666 Hz, FEEDBACK 110, DRIFT 0.2 Hz, 8 laps captured separately by gating the input | per lap, parabolic peak on a 4×-zero-padded Hann spectrum of the fundamental | repeat *n* at `f₀·2^(n·δ/1200)` **±3 cents**; at δ = 0, **±1 cent** |
| **T8** | D8 / §1.6 aliasing | saw, DETUNE +50, **rate stage 2** (TIME knob 120) | full spectrum after 120 s | nothing below the fundamental above **−60 dB**; the folded image within 200 Hz of Nyquist **≥ 40 dB** below the strongest partial |
| **T9** | D9 repeats darken | impulse, HICUT ∈ {0, 32, 64, 96, 127} | band energy above 4 kHz of each of the first 8 repeats | strictly decreasing at every setting; ratio within **±1.5 dB** of `\|D(ω)\|` per harmonic |
| **T10** | D10 nothing below band | saw 107.666 Hz, 120 s, every control swept | energy in bins below `periods` | **≥ 60 dB** below the strongest partial |
| **T11** | D11 stage boundary | 110 Hz sine −6 dBFS; TIME swept 88→96 and 96→88, 106→114 and 114→106, over 2 s each | 8 kHz 4th-order high-pass; band energy and peak/RMS | band **≤ −60 dBFS**; peak **≤ 10× RMS**; report the measured time shift separately — it is expected and is not a failure |
| **T12** | D12 FREEZE | TIME ∈ {10 ms, 500 ms, 1.485 s}; settle, FREEZE on, input muted, 120 s | RMS per 1 s window; partial frequency per 10 s window | at ≥ 500 ms: RMS **±1.0 dB**, frequency **±1 cent**, no growth beyond **+0.5 dB**; at 10 ms, report the decay rate and assert only that it is ≤ 0.5 dB/s |
| **T13** | D13 DC and stability | 1 s burst −6 dBFS, FEEDBACK 127, 120 s silence, at every combination of DETUNE ∈ {0,±50}, DIFFUS ∈ {0,127}, SPREAD ∈ {0,64,127} | running peak; DC bin at 120 s | peak **≤ burst peak + 1 dB**; DC **≥ 70 dB** below the strongest partial |
| **T14** | D14 mono | pink noise, WIDTH 64 then 127, every SPREAD | energy of `L + R` | within **3 dB** of the WIDTH 64 figure |
| **T15** | D15 zipper | 110 Hz sine −6 dBFS; each of eight controls swept alone, 64 steps over 1 s | 8 kHz high-pass; band energy and peak/RMS | **≤ −60 dBFS**; peak **≤ 10× RMS**; name the control in the failure message |

### 5.2 Two drive levels

As FILTER.md §3.2 and GRANULAR.md §4.2, for the same reason. **FULL** = 31,128
Q15 peak (0.95 FS) for T1, T3, T9 and T11. **QUIET** = 512 for everything
measured through FEEDBACK above 100, where the loop accumulates and
`fx_line_pack`'s soft clip would otherwise be measured as the delay's own
compression. Report the peak seen at the line boundary alongside every result;
if `fx_line_pack` clips, the measurement is invalid and must say so rather than
print a curve.

Report the measured number next to every threshold, every time. A harness that
prints PASS without the number cannot show a figure drifting before it crosses,
which is the reason this directory exists.

---

## 6. Known failure modes

Each written as **the symptom a player reports**.

### 6.1 Runaway feedback

> *"With the feedback near the top it builds up into a roar and then farts
> out. It's worse on the low drones and it's fine on the lead patch."*

Three distinct faults wear this symptom and the *frequency* of the roar
separates them.

* **A roar at the fundamental and below**, on bass patches only, is the
  missing LOCUT (§2.7). A unity-at-DC loop multiplies a held low frequency by
  `1/(1−k)` = 21× at FEEDBACK 127, and a drone holds it for minutes. The
  "farts out" is `fx_line_pack`'s soft clip arriving.
* **A roar at the top**, on bright patches, is the damping filter not being in
  the loop, or HICUT having been wired onto the output. §1.2 is the test: if
  the measured brightness of repeat 10 equals repeat 1, the filter is outside.
* **A roar at no particular frequency, that grows from nothing**, is loop gain
  above 1.0, and on this engine it almost always comes from something *added*
  to the loop that was summed rather than crossfaded. The shimmer's own record
  is the precedent: summing the shifted tap put the total at 1.34 and it
  reached the rail in six seconds. DIFFUS must be allpass; a detune shifter, if
  one is ever built, must be crossfaded.

**Test:** T5 (per-lap ratio, which cannot exceed `fb/128`), then T13 (the burst
peak), then T4 (which reads the loop gain and the damping curve directly).

### 6.2 Repeats that get brighter instead of darker

> *"Each echo is harsher than the last — it turns into a hiss."*

The damping filter is bypassed, inverted, or outside the loop; or the loop
contains something that produces content the input never had. At `|D| = 1` a
0.953 loop has 26.6 dB of gain at every comb peak (§1.2), and the quantiser's
own error — which is broadband and is *not* shaped by the damping before it is
written — is what fills the top of the band.

The giveaway is that it is worse at **short** TIME, because the lap rate is
higher and the quantiser contributes once per lap.

**Test:** T9 is the direct one and it fails on any single repeat. T4 reads the
damping curve out of the comb and will show `|D| = 1` where the knob says
otherwise.

### 6.3 A click when TIME crosses a rate-stage boundary

> *"There's a pop somewhere around half a second. It's in the same place every
> time."*

Knob 92 (374 ms) and knob 110 (761 ms), which is where `d_sh` changes. The
repeats shifting once is expected and documented (§1.7); a *pop* is not, and
there are three causes:

* **The stage taken from the slewed value instead of the target.** `d_sh`
  follows `d_tgt`, deliberately — the tap is read as `d_q8 >> d_sh`, so taking
  the new stage at once means the whole glide runs at the rate it is heading
  for instead of changing scale halfway. If that is reversed, the scale changes
  under a moving read.
* **The hysteresis missing or applied to the wrong direction.** Without it a
  tap on the boundary re-stages on every wobble and each change resamples the
  line, which is a pop per wobble rather than one pop.
* **`d_ph` or `d_in` not cleared across the change**, so the first line step at
  the new rate writes an average of the wrong number of samples.

**Test:** T11, swept in **both** directions — the hysteresis means the up and
down boundaries are at different knob positions (§1.7) and a one-directional
sweep finds only half of them.

### 6.4 The stereo image collapsing in mono

> *"Sounds huge on headphones and the delay vanishes on the PA."*

WIDTH above 64 past the point where the side signal is the dominant one, so
`L + R` cancels. Or SPREAD at a ratio where the two taps are close enough to
comb when summed.

The second one is the subtle one and it has a number: at SPREAD 0 the two taps
are **identical**, so `L + R` is +6 dB and there is nothing to cancel. The
danger zone is a small non-zero spread, where the taps are a few milliseconds
apart and the sum is a comb with notches every `fs/Δ`. SPREAD's floor of `T/4`
(§2.4) keeps Δ large, so the notches are below 10 Hz at every TIME — which is
why the floor is in the specification and not in the code's comments.

**Test:** T14, at every SPREAD and not only at the ends.

### 6.5 Zipper noise

> *"You can hear the knob. It's a gritty stepping while you turn it and it's
> silent when you stop."*

A control applied per knob event rather than slewed. TIME already glides
(`FM1_FX_DSLEW`); SPREAD must slew **in samples, not in the ratio** (§2.4), and
a ratio slew is the specific bug that would produce a 78-sample-per-sample tear
at long times. The filter coefficients, the width gain and the diffusion
coefficient are all safe applied per block because none of them moves a read
position; anything that moves a read position is not.

**Test:** T15, one control at a time, with the control named in the failure.

### 6.6 Pitch glitching when TIME is modulated

> *"If I move the time knob, or put an LFO on it, the repeats warble and
> there's a chirp every so often."*

Expected (TIME is a tape glide by design) up to the point where it is not:

* **A chirp at a regular interval** is the modulator wrapping — a phase
  accumulator rolling over, or a triangle whose turn is implemented as a jump.
  A turn is a velocity discontinuity and is heard as a pitch flip; a *position*
  discontinuity is a click and is a different fault.
* **A warble that gets worse at long TIME** is the tap reaching `FM1_FX_DEDGE`
  and wrapping onto the newest sample. JIANT measured exactly this at
  **−32 dB** with its modulation at full depth. §2.5 and §2.9 both carry a
  margin requirement for this reason, and both require the maximum TIME to
  *fall* by the swing rather than the swing being clipped.
* **A top-end loss that follows the modulation** is the linear interpolator
  doing what §1.5 says it does: 3.8 dB at 16 kHz averaged over phase, per lap.
  If it is more than that, the fraction is being dropped somewhere and the read
  is stepping by whole samples — and a stepping read on a moving tap is the
  chirp in the first bullet, not a filter.

**Test:** T15 for TIME, T8 for the band-edge behaviour, T7 for whether the
pitch is where it is claimed.

---

## 7. What the current implementation provides

### 7.1 The five slots

| Slot | Panel | What it reaches | State |
| ---: | --- | --- | --- |
| 0 | MIX | `c->mix`, blended in `fx_chan_tick`; 127 is wet-only with no blend at all | correct |
| 1 | TIME | `fx_chan_set_p1_q8` → `d_tgt = fm1_fx_delay_q8(q8)` and `d_sh = fm1_fx_delay_stage(d_tgt>>8, d_sh)` | correct |
| 2 | FEEDBK | `fx_chan_set_p2_q8` → `c->fb = p2·122/127` | correct |
| 3 | **DAMP** | `fx_chan_set_slot_q8` case 3 → `fx_chan_set_p3`, which acts **only for `FX_LP` and `FX_HP`** | **dead** |
| 4 | MODE | `fx_chan_set_slot_q8` case 4 → `c->d_rmul = FM1_DLY_RMUL[fm1_fx_dly_mode(v)]` | correct |

### 7.2 Verified: `d_rmul` is already continuous

**Confirmed.** `fm1_rack.h:549` declares `uint16_t d_rmul` as "right tap, Q8 of
the left's time", and `fx_delay1` reads

```
    tr = fx_line_read(c->line.s16, c->d_w,
                      ((c->d_q8 >> sh) * (int32_t)c->d_rmul) >> 8);
```

— an unconditional Q8 multiply on every line step, with no table lookup, no
branch and no special case. The only quantisation is in the *setter*:
`fx_chan_set_slot_q8` case 4 indexes `FM1_DLY_RMUL[fm1_fx_dly_mode(v)]`, which
maps 0…127 onto three entries `{256, 128, 171}`.

**So ask (a) is a change to one line in the setter and a new 128-entry table.**
Per-sample cost: **zero**. The engine has been running a continuous spread
control all along with three values wired to it.

What is *not* free, and is the only real work:

* **The right tap must be slewed.** `d_q8` chases `d_tgt`; `d_rmul` does not
  chase anything. Turning SPREAD today steps the right tap instantly, which was
  inaudible when the knob had three positions a player moved deliberately and
  will be a tear on a continuous control. The fix is a second Q8
  current/target pair in *samples*, slewed at `FM1_FX_DSLEW` — which also
  removes the multiply from the per-sample path, so the net is about **+2
  instructions a sample, 4 device cycles a frame** (§3).
* **The ordering breaks.** `{256, 128, 171}` is not monotone, so DUAL moves
  from knob 127 to knob ≈ 43 (§2.4).
* **The two anchor values must be exact.** `rmul(0) = 256` and `rmul(64) = 128`
  or every existing patch changes character, which is what `fm1_route.h`'s
  comment on the PING-PONG default is already protecting.

### 7.3 Verified: the shimmer's shifter, and whether the delay can reuse it

**Structurally: yes. Practically: it is the wrong structure for this job, and
the reason is the ratio, not the cycles.**

What was checked:

* `fx_sh_tap(c, d_q8)` is `fx_line_read` with a different mask (`FX_SH_MASK` =
  2047 instead of `FM1_FX_LMASK` = 16383) and a different output scale
  (`FX_RV_Q` instead of the line's Q4). The arithmetic is identical — two
  int16 loads and a Q8 linear interpolation.
* `fx_sh_win(p)` is four instructions: a compare and a shift.
* `fx_sh_tick` reads **two taps half a window apart**, each sweeping, each
  weighted by a triangle, the triangles summing to exactly 1.0. It also carries
  its **own write head** `c->rv_shw` and its own buffer at `FX_SH_B = 5062`,
  inside `c->line.s16` — which for a delay channel is the delay's circular
  buffer.

So the delay cannot adopt `fx_sh_tick` as it stands: that function writes into
the line at a fixed base, and the delay owns all 16384 samples and uses them as
one circular buffer. But it does not need to. **The delay already has a write
head and a filled line**, so a shifter for the delay is the two sweeping taps
and the crossfade *only*, reading the line the delay is already writing — about
31 instructions a sample and no second write, no second pack, no second buffer
(§1.6). That is genuinely cheaper than `fx_sh_tick`.

What it costs instead is **span**: the two taps sweep across `S` line samples,
and those `S` samples must come out of `FM1_FX_DSPAN`, exactly as
`FM1_FX_DEDGE`'s eight do. At the `S = 1283` that a 25-cent detune needs for a
0.5 Hz crossfade, that is 5132 full-rate samples at stage 2 — **116 ms off the
1.485 s maximum**.

**And it still would not sound right.** §1.6's arithmetic is the finding:
`L = S/|r−1|` and the comb spacing `fs/S` trade against each other, and at
small ratios there is no `S` that makes both comfortable. The shimmer escapes
this because `r = 2` makes the window the span, and because a reverb tail is
diffuse enough that the two taps do not comb audibly — which is why the
shimmer's own header says a cheap pitch shifter is "flattered rather than
exposed" inside a reverb. A delay repeat is a clean copy and would expose it.

Two further constraints confirmed:

* **GRANULAR.md §1.8's reduced-rate constraint is real and does not bite at
  this ratio.** At stage 2 (Nyquist 5512 Hz) a ratio of 2 folds half the band
  and is fatal; `2^(50/1200)` folds the top 157 Hz and is not. The cap at ±50
  cents (§2.5) is what keeps that true, and it is a specification.
* **The shimmer must not be touched.** GRANULAR.md §6 already forbids
  refactoring `fx_sh_tick` into a general engine, for four reasons that apply
  here unchanged — chiefly that `FM1_RV_SHMK = 1.14`, `FM1_RV_KLPS = 0.90` and
  the in-series crossfade are a *voicing*, and REVERB.md §5 gap 12 depends on
  them.

**Verdict on ask (b):** detune on the repeats fits, at ±50 cents, implemented
as triangle modulation of the feedback tap (§1.6, §2.5) for **23 device cycles
a frame**. A fixed per-lap transposition by a crossfaded shifter does not fit —
not on cycles, which it would survive, but on the comb its crossfade produces
at small ratios.

### 7.4 Gaps, as they stand today

Writing the gap down is not fixing it and is not meant to be.

1. **The DAMP knob is dead.** Slot 3 is labelled `"DAMP"` with kind `K_PCT` in
   `FM1_FX_PN` / `FM1_FX_PKIND`, and `fx_chan_set_slot_q8` case 3 routes it to
   `fx_chan_set_p3`, which does nothing unless the type is `FX_LP` or `FX_HP`.
   The damping one-pole is set once, in `fx_chan_init`, to MIDI note 108 =
   4186 Hz, and nothing ever moves it. **The panel prints a percentage that is
   not happening** — which is the fourth time this directory has recorded that
   exact shape of fault. Zero cycles to fix; §3.4 step 1.
2. **The TIME glide is four times too slow.** `FM1_FX_DSLEW = 32` Q8 samples a
   sample, with the comment "the whole range takes three seconds to cross".
   That was true of the 371 ms range (2.9 s); across 441…65504 samples it now
   takes **11.8 s**. The per-sample behaviour (a ±2 semitone bend) is still
   right; the traverse is not. One constant.
3. **Nothing stops low-frequency build-up in the loop.** There is no LOCUT and
   no DC blocker. The Q4 pack's truncation toward zero means a static offset
   can only shrink, so this is not a DC fault — but a *held fundamental* is not
   static, and at `1/(1−0.953)` = 21× it is the fault in §6.1. §2.7.
4. **The repeats cannot be widened or narrowed.** The wet pair goes out at
   whatever the two taps give. §2.8.
5. **`d_sh`, `d_ph` and `d_in` are reset on a type change but not on a stage
   change.** `fx_chan_set_p1_q8` sets `d_sh` and leaves `d_ph`/`d_in` holding a
   partial average computed at the old rate. It is one sample of one line step
   and has never been reported; T11 is where it would show.
6. **The block path duplicates the per-sample path** and `FX_DELAY` pays the
   phase counter and the output interpolation at stage 0, where every input
   sample is already a line step. `docs/MEASUREMENTS.md` prices recovering it at 1.3
   points and leaves it alone deliberately. Still the right call, and it is
   worth noting that **every control in §2 is per-line-step**, so none of them
   makes that duplicate worse.
7. **There is no tempo.** §2.13.

---

## 8. Index of claims

| Claim | What it says | Test |
| --- | --- | --- |
| D1 | dry path at MIX 0 is bit-exact | T1 |
| D2 | the tap lands within `(1<<sh)·3+2` of the time the knob claims, at all 128 positions | T2 |
| D3 | FEEDBACK 0, MIX 127: the output is the input delayed, 0.00 ±0.10 dB per harmonic | T3 |
| D4 | the longest time is 1.4853 s | T2 |
| D5 | the comb peak gain is `1/(1 − (fb/128)·\|D\|)` within ±0.5 dB | T4 |
| D6 | FEEDBACK ≤ 100 reaches −60 dBFS in 24 repeats; no lap exceeds `fb/128` | T5 |
| D7 | SPREAD is monotone and has no step at the old MODE positions | T6 |
| D8 | repeat *n* is `n·δ` cents away, ±3 cents; at δ=0, ±1 cent | T7, T8 |
| D9 | repeats darken monotonically, tracking `\|D(ω)\|` ±1.5 dB | T9 |
| D10 | nothing below the input band, ≥ 60 dB down | T10 |
| D11 | a rate-stage boundary is a pitch step, not a click: ≤ −60 dBFS above 8 kHz | T11 |
| D12 | FREEZE holds ±1.0 dB and ±1 cent for 120 s at TIME ≥ 500 ms, and does not grow | T12 |
| D13 | the loop is DC-free and never exceeds the burst by 1 dB | T13 |
| D14 | the image does not collapse in mono: within 3 dB | T14 |
| D15 | no control zippers: ≤ −60 dBFS above 8 kHz while moving | T15 |
