# The channel EQ

Three multimode bands at the end of every voice
(`OSC -> F1 -> VCA -> slots -> F2 -> EQ -> DRIVE -> pan -> route`), each one a
state-variable filter whose taps are recombined into a shelf, a bell or a pass.
It is the only block in the instrument whose **job is to do nothing**: a player
sets a patch up, leaves all three bands flat, and the EQ must then be
indistinguishable from a wire — and that identity is the first thing an
SVF-derived EQ breaks.

It is also the block where a fault is hardest to notice. A mistuned filter
sounds broken. A mistuned EQ just never does what you asked, quietly, for the
life of the patch. `fm1_eq.h` says this itself in its own header comment and
then does not test for it.

This document says what the EQ **is**. The code is judged against this, not the
other way round. Where the code departs from it today, that is recorded in
section 5 and is not fixed here.

```
dsp/engine/fm1_eq.h         the three bands: modes, gain, mix, the tick
dsp/engine/fm1_tpt.h        the filter core; see FILTER.md
dsp/shared/fm1_tpt_table.h  g = tan(pi*fc/fs), Q24, generated
dsp/engine/fm1_params.h     P_EQ1_* .. P_EQ3_*, five controls a band
dsp/engine/fm1_drone.cc     the call site: fm1_eq_tick, between F2 and DRIVE
dsp/host/saw_probe.cc       the measurement harness section 3 is written for
```

This spec does **not** re-derive the state-variable filter. Its tuning, its
coefficient solve, its fixed-point widths, its resonance map and its
pass/fail numbers are [FILTER.md](FILTER.md), and everything here sits on top
of them. Where a claim here depends on one of those, it is cited by its
FILTER.md number rather than restated.

---

## 1. The reference algorithm

### 1.1 One filter core, not two

The brief for this document asked whether `fm1_eq.h` reaches two different
filter cores — a Chamberlin SVF through `fm1_svf.h` and the trapezoidal one
through `fm1_tpt.h` — because a block with two reachable cores is a fault on
its own, whichever one is in the signal path.

**It does not, and there is no `fm1_svf.h` in the tree.** `fm1_eq.h` includes
exactly two headers, `../shared/fm1_fixed.h` and `fm1_tpt.h`, and the bands are
`fm1_tpt_t`. `fm1_svf_table.h` survives only as a name inside comments in
`gen_tpt_table.py`, `fm1_tpt_table.h`, `fm1_tpt.h`, `fm1_drone.cc` and
`test_mix.cc`, describing a file that has been deleted; `fm1_drone.cc` says so
in as many words. The one Chamberlin left anywhere in `dsp/` is the vendored
`dsp/mi/braids/svf.h`, and it is reached only from
`dsp/mi/braids/digital_oscillator.h` and the two target probes
`dsp/target/probe_fx.cc` and `dsp/target/probe_svf.cc`. Neither `fm1_eq.h` nor
`fm1_filter.h` nor `fm1_rack.h` includes it.

So the answer is: **one core, trapezoidal, and the EQ is on it.** That matters
for this block more than for the voice filter, because a Chamberlin is only
tuned to anything in particular below about `fs/6` ≈ 7.3 kHz (FILTER.md 1.1),
and an EQ's top band *lives* above that — a high shelf at 12 kHz on a
Chamberlin is not a high shelf, it is whatever the structure happened to do at
0.27 fs.

What is left is a **documentation** hazard rather than a structural one, and
section 5 records it: six comments across five headers still assert that
`fm1_filter.h` "embeds `braids::Svf` and is therefore C++ only", and three
headers — `fm1_fmode.h`, `fm1_fpole.h`, `fm1_route.h` — exist solely to work
around that dependency. The dependency is gone. `fm1_filter.h` is C++ because
it declares `namespace fm1`, which is a different and much cheaper problem.

### 1.2 What a band is

A band is one SVF, ticked once, with its three taps recombined:

```
    lp = v2            lowpass
    bp = v1            bandpass, RAW -- peak magnitude is exactly Q
    hp = v0 - k*v1 - v2
```

and the defining identity `v0 = lp + k*bp + hp` holds sample for sample
(FILTER.md 1.5). Every EQ response below is the input **plus a weighted sum of
those taps**, which is what makes a band cost the same whatever it is set to
and what makes the 0 dB identity in 2.2 structural rather than lucky.

The raw `bp` tap is wanted here precisely because it is *not* normalised. The
voice filter's `F_BP` output uses `k*v1` so that resonance does not act as a
35 dB volume control (FILTER.md B2); the EQ needs `v1` unscaled, because its
own coefficients supply the scaling. `fm1_tpt.h` already documents this split.

Per band the modes are, with the roles fixed rather than interchangeable:

| Band | `FM1_EQ_MODE_NAME` 0 | `FM1_EQ_MODE_NAME` 1 |
| --- | --- | --- |
| `EQ_LOW` | SHELF (low shelf) | HIGHPASS |
| `EQ_MID` | PEAK (bell) | NOTCH |
| `EQ_HIGH` | SHELF (high shelf) | LOWPASS |

The low band's pass mode is a **high**pass and the high band's is a **low**pass.
That reads backwards and is right: the low band owns the bottom of the
spectrum, so its pass mode is the one that removes the bottom.

### 1.3 The reference: RBJ's biquads

The citable reference for all three gain modes is Robert Bristow-Johnson's
*Cookbook formulae for audio EQ biquad filter coefficients* (the "Audio EQ
Cookbook"). It is published literature and its coefficient tables are fine to
state here; nothing in this document or in `dsp/` came from the GPL-3.0
firmwares in `references/` (`dinghy`, `Felucca`, `hortator`, `JIANT`), which
are read for ideas and cited by name only (`docs/LICENSE_REGISTER.md`).

Throughout, with `G` the gain in **decibels**:

```
    A  = 10^(G/40)            so A^2 = 10^(G/20) is the LINEAR gain
    w0 = 2*pi*f0/fs
    alpha = sin(w0) / (2*Q)
```

`A` and not `A²` is the primitive because every one of RBJ's forms is built on
the square root of the gain — a shelf passes through exactly `A` at its corner,
and a bell's numerator and denominator dampings are `A/Q` and `1/(A·Q)`, a
reciprocal pair about `1/Q`. That reciprocity is what makes a cut the exact
inverse of a boost (2.3).

**Peaking (bell).** Analogue prototype `H(s) = (s² + s·A/Q + 1)/(s² + s/(A·Q) + 1)`:

```
    b0 =  1 + alpha*A        a0 =  1 + alpha/A
    b1 = -2*cos(w0)          a1 = -2*cos(w0)
    b2 =  1 - alpha*A        a2 =  1 - alpha/A
```

**Low shelf.** `H(s) = A·(s² + s·sqrt(A)/Q + A)/(A·s² + s·sqrt(A)/Q + 1)`:

```
    b0 =    A*( (A+1) - (A-1)*cos(w0) + 2*sqrt(A)*alpha )
    b1 =  2*A*( (A-1) - (A+1)*cos(w0)                   )
    b2 =    A*( (A+1) - (A-1)*cos(w0) - 2*sqrt(A)*alpha )
    a0 =        (A+1) + (A-1)*cos(w0) + 2*sqrt(A)*alpha
    a1 =   -2*( (A-1) + (A+1)*cos(w0)                   )
    a2 =        (A+1) + (A-1)*cos(w0) - 2*sqrt(A)*alpha
```

**High shelf.**

```
    b0 =    A*( (A+1) + (A-1)*cos(w0) + 2*sqrt(A)*alpha )
    b1 = -2*A*( (A-1) + (A+1)*cos(w0)                   )
    b2 =    A*( (A+1) + (A-1)*cos(w0) - 2*sqrt(A)*alpha )
    a0 =        (A+1) - (A-1)*cos(w0) + 2*sqrt(A)*alpha
    a1 =    2*( (A-1) - (A+1)*cos(w0)                   )
    a2 =        (A+1) - (A-1)*cos(w0) - 2*sqrt(A)*alpha
```

These are the reference and **not** the implementation. A direct-form biquad is
the wrong structure for this instrument: it needs five coefficients a band
instead of three, it has no cheap way to share a tuning table with the voice
filter, and in fixed point its coefficient sensitivity at low `f0/fs` is
exactly the trap `a3 = g²·a1` already documents (FILTER.md 1.3). They are
written down because they are what the measurements in section 3 are compared
*against*, and because anyone checking this spec with a double-precision host
tool should check it against the published form, not against our own algebra.

### 1.4 The same three filters as SVF mixes

Zavalishin's *The Art of VA Filter Design* (the shelving- and peaking-filter
chapters) and Andrew Simper's Cytomic SVF notes both give the shelving and
peaking responses as **output mixes of one trapezoidal SVF**. That is the form
this project uses, because it is the form the engine already has.

With `g = tan(pi*f0/fs)` prewarped per mode and `k = 1/Q` damped per mode:

| Mode | `g` | `k` | output |
| --- | --- | --- | --- |
| **Bell** | `tan(pi*f0/fs)` | `1/(Q*A)` | `y = x + k*(A^2 - 1)*bp` |
| **Low shelf** | `tan(pi*f0/fs) / sqrt(A)` | `1/Q` | `y = x + k*(A - 1)*bp + (A^2 - 1)*lp` |
| **High shelf** | `tan(pi*f0/fs) * sqrt(A)` | `1/Q` | `y = x + k*(A - 1)*bp + (A^2 - 1)*hp` |

Three facts about this table carry the whole specification:

1. **It is not an approximation of 1.3 — it is the same filter.** Evaluated
   against RBJ's biquads over `f0` ∈ {100, 440, 1100, 5500, 12000} Hz,
   `Q` ∈ {0.5, 0.707, 1, 2, 6} and `G` ∈ {−15.75 … +15.75} dB at twelve
   frequencies each, the worst disagreement is **0.000000000 dB**. The
   bilinear transform of RBJ's prototype and this SVF mix are algebraically
   identical, and that is checkable rather than asserted: section 3 requires
   the check as part of the harness self-test.
2. **Every mix coefficient vanishes at `G = 0`.** `A = 1` makes `A - 1`,
   `A² - 1` and `k(A² - 1)` all exactly zero, and the prewarp factor `sqrt(A)`
   exactly one. The output is `y = x` with no rounding anywhere in the path,
   bit for bit. The identity in 2.2 is therefore a property of the algorithm
   and not a tolerance to be measured — which is the whole reason to prefer
   these forms over any "mix between a filtered and an unfiltered copy"
   arrangement.
3. **The prewarp is what pins the corner.** `g/sqrt(A)` on the low shelf and
   `g*sqrt(A)` on the high shelf are not cosmetic: they are what make the
   shelf pass through exactly `A` — half the gain in dB — at `f0`, at every
   `Q` and every `G`. Drop them and the corner walks with the gain knob, which
   is section 5's gap 2 and the symptom in 4.5.

The bell's `k = 1/(Q·A)` is the same thing one level down. The pole damping
must shrink as the boost grows so that the numerator damping `k·A² = A/Q` and
the denominator damping `1/(A·Q)` stay a reciprocal pair; that is what gives
the bell a bandwidth that depends on `Q` and not on `G` (2.3), and a cut that
is the exact inverse of the boost.

**`k` is still subject to the filter's floor.** `fm1_tpt_set_k` clamps `k` to
≥ 102 in Q12 (`k = 0.0249`, `Q = 40.2`) so the loop cannot lose its damping
term and become an oscillator (FILTER.md 2.4, Q4). A bell at `RES 127` and
`G = +15.75 dB` wants `k = 0.0249/2.476 = 0.0101`, which is **41 counts** — the
floor would silently widen it. The spec therefore caps the bell's effective
resonance: `RES` maps to `Q` as elsewhere, and `k = 1/(Q·A)` is computed and
then **the resulting `Q·A` is capped at 40.2**, so the cap is visible as a
bandwidth that stops narrowing rather than as a bandwidth that is quietly
wrong. Capping `Q·A` and capping `k` are the same arithmetic; stating which one
is the control is what stops it being rediscovered.

### 1.5 The pass modes, and what a notch actually is

The two pass modes **replace** the signal rather than adding to it:

```
    LOW  HIGHPASS   y = hp
    HIGH LOWPASS    y = lp
```

They are second-order Butterworth-family sections at the band's `RES`, exactly
as FILTER.md 2.3 specifies, and the only thing this document adds is the range
requirement in 2.1 and the transparency requirement in 2.5. `GAIN` has no
meaning in a pass mode and must be shown as inactive rather than left on screen
doing nothing (section 5, gap 6).

The **notch** is not a third thing. It is the SVF's own identity rearranged:

```
    notch = lp + hp = x - k*bp
```

and it is exact: at `f0` the `k*bp` term cancels `x` completely, so the depth
is infinite at every resonance and only the width changes (FILTER.md 1.5). The
coefficient is `k`, the band's own damping, and **nothing else**. A "notch"
written as `x - G*bp` for a free parameter `G` is a notch at exactly one value
of `G` and an inverted bell everywhere else; that is section 5's gap 5.

If a variable-depth notch is wanted — and it is a reasonable control — it is
`MIX`, which blends toward the dry signal and gives a notch of finite depth
with the same width. It is not `GAIN`.

### 1.6 Fixed-point requirements

The engine is integer-only: no float, no `libm`, and no 64-bit division
(`dsp/target/check.sh` bans `__udivdi3` by name). Everything in 1.4 is
realisable inside that, using machinery `fm1_tpt.h` already has.

| Quantity | Format | How it is obtained |
| --- | --- | --- |
| `A` | Q14 | one 128-entry table, `A = 10^((knob-64)/160)`; 6523 at knob 0, 40567 at knob 127 |
| `A^2` | Q14 | `(A*A + 8192) >> 14`; max 100443, so int32, not int16 |
| `sqrt(A)` | Q14 | `fm1_tpt_isqrt(A << 14)` — already in `fm1_tpt.h`, block rate only |
| `1/sqrt(A)` | Q24 | `fm1_tpt_recip(sqrt(A) << 10)` — the project's own long division |
| `g/sqrt(A)`, `g*sqrt(A)` | Q24 | one 64-bit multiply and a shift, then `fm1_tpt_set_g` |
| `k = 1/(Q*A)` | Q12 | `(k_res * fm1_tpt_recip(A << 10)) >> 24` |
| mix coefficients | Q14 | `k*(A-1)`, `A^2-1`; signed, bipolar |
| the per-sample mix | **64-bit** | `bp` and `lp` are hot values bounded by `FM1_TPT_SMAX = 2^28`; a 32-bit product with a Q14 coefficient overflows (section 5, gap 1) |

Two of those lines are load-bearing and have each been paid for elsewhere in
this project:

- **`fm1_tpt_isqrt` and `fm1_tpt_recip` are block rate and must stay there.**
  They are 32 and 25 restoring-division steps. Run them when a knob moves, not
  when a sample arrives. The band's coefficients depend on `FREQ`, `GAIN` *and*
  `RES` — like the SVF's own solve, every setter must end in the recompute, or
  the coefficients describe the previous gain (FILTER.md 1.3).
- **The per-sample mix must be 64-bit.** This is not caution. `lp` and `bp` are
  the SVF's cooled taps, bounded by the state clamp rather than by Q15: at
  `RES 127` the raw `bp` peak is `Q` ≈ 40 times the input, so a full-scale
  input gives `bp` ≈ 1.3 million, and a Q12 or Q14 coefficient on that
  overflows int32 by a factor of seven. A 64-bit product with a shift, exactly
  as `fm1_tpt_tick_hot` already does, costs nothing measurable and removes the
  failure in 4.3 entirely.

### 1.7 What it costs

Measured today (`docs/SIGNAL_PATH.md` section 8): a band is **10,750 cycles per
voice per 256-frame block**, 42 cycles a sample, which is the SVF figure
(10,004) plus the recombination. A flat EQ is **12,455 cycles — 0.9 %** of the
≈1.39 M-cycle budget, two predicted-false branches a sample.

The forms in 1.4 add **one 64-bit multiply-accumulate a sample** to the two
shelf modes and **nothing** to the bell, which is one multiply either way.
Two shelves on four voices is roughly **8,000 cycles a block, 0.6 %** — the
same order as the flat-EQ branch test, and it buys the corner staying where the
knob says it is. The block-rate coefficient work is about 400 cycles a band and
only runs on a knob move.

The idle test stays where it is. `fm1_eq_idle` is asked **once per block**;
asking it per sample cost 39,378 cycles — 2.8 % of the budget — for an EQ that
was doing nothing, which is the third time a per-sample test of a block-rate
condition has shown up as real budget in this instrument.

---

## 2. Expected behaviour

Every claim here is a number, and section 3 says how to measure it.

### 2.1 The controls, their units, and the ranges this instrument must offer

Five controls a band, fifteen parameters: `P_EQ1_MODE/FRQ/GAIN/RES/MIX` through
`P_EQ3_*`, dispatched arithmetically through `P_EQ(b, j)`.

| Control | Unit | Range | Step | Centre |
| --- | --- | --- | --- | --- |
| **MODE** | enum | per band, `FM1_EQ_MODE_NAME` | — | shelf / peak |
| **FREQ** | corner or centre, Hz | **12.97 Hz … 19912 Hz** | 1 semitone a click; **1/128 semitone** under slew and modulation | — |
| **GAIN** | **decibels** | **−16.00 … +15.75 dB** | **0.25 dB** | knob 64 = **exactly 0.00 dB** |
| **RES** | `Q` | **0.707 … 40.2** (`k = 1/Q`) | 128 positions | — |
| **MIX** | per cent | 0 … 100 | 128 positions | — |

**FREQ** is carried in 1/128 semitone and tunes from the voice filter's table:
knob position *p* is MIDI note *p* + 8 (`FM1_TPT_CUT_OFFSET`), so position 0 is
12.97 Hz and position 127 is 19912 Hz — 10.6 octaves across the knob. The
defaults are positions 36, 72 and 96, which are **103.8 Hz, 830.6 Hz and
3322 Hz**. A semitone is a long way when you are placing a bell on a resonance,
which is why the parameter accepts a finer value than its byte: the smoothing
accumulator supplies 1/128 of a semitone and `fm1_eq_set_freq_p` takes it.

**The high band must reach the top of the audio band, and the reason is the
voice lowpass.** FILTER.md 2.5's claim T2 — *the maximum cutoff must lie at or
above 20 kHz* — exists because a four-pole filter whose highest corner was
12.5 kHz was 5.9 dB down at 12.5 kHz and 20.3 dB down at 16 kHz with the knob
fully open, and **every measurement of the filter passed**. The fault was that
the top of the range sat inside the band being shaped. There is no filter
design that fixes that; the fix is range.

The same fault class, applied to a high shelf, is quieter and therefore worse:

| High-shelf corner | gain at 10 kHz | at 12.5 kHz | at 16 kHz | at 19.8 kHz |
| --- | --- | --- | --- | --- |
| 5500 Hz | +11.23 | +11.80 | +11.98 | +12.00 |
| 11000 Hz | +4.54 | +8.15 | +11.35 | +11.99 |
| 16000 Hz | +0.38 | +1.40 | **+6.00** | +11.76 |
| 19842 Hz (knob 127) | +0.01 | +0.02 | +0.22 | +5.80 |

(`G = +12 dB`, `Q = 0.707`.) A shelf is at exactly half its gain in dB at its
corner, so a corner at 16 kHz still delivers +6 dB *at* 16 kHz and the full
+12 dB above it. A corner stuck at 12.5 kHz could not: "air" would be
unreachable, and the top band would be an upper-mid control wearing a high
shelf's name. Nothing about the sound would say so.

**Claim F1 (range).** The high band's corner shall reach **at least 16 kHz**,
and at least eight knob positions shall lie above 16 kHz so that the setting is
selectable rather than an endpoint. The low band's corner shall reach **at or
below 30 Hz**. The present table satisfies both with margin — 16 kHz is knob
115.6, leaving twelve positions above it — but it satisfies them *by borrowing
the voice filter's table and its +8 offset*, and nothing tests that it still
does. Section 5, gap 9.

**Claim F2 (resolution).** Consecutive `FREQ` positions shall move the measured
corner or centre by **100 ± 10 cents**, and no position may be flat against its
neighbour. This is FILTER.md's C2 applied here, and it is the test that catches
a clamped tuning table — the fault that made the top twelve clicks of the
cutoff knob do nothing.

**GAIN is in decibels and the knob is linear in decibels.** `G = (knob − 64)/4`,
so knob 64 is exactly 0 dB, every step is exactly 0.25 dB, and the ends are
−16.00 and +15.75 dB. Three reasons for this specific choice:

- **0.25 dB is below the step a player can hear on a broad band**, so the knob
  reads as continuous rather than as 128 settings.
- **The law must not depend on `RES`.** A gain control whose decibels change
  when you move a different knob is not a gain control. The forms in 1.4 give
  the bell a peak of exactly `A²` at every `Q`; a mix coefficient applied to
  the raw `bp` tap does not, and that is gap 1.
- **It is exactly representable.** `G` in quarter-decibels is the knob minus
  64. One 128-entry Q14 table of `A` serves all three modes and both shelf
  prewarps.

The range is **symmetric**, and deliberately so: a boost of `G` followed by a
cut of `G` must restore the signal exactly (claim B3), which is a property of
RBJ's reciprocal form and a thing a player relies on without ever naming it.
"Remove the band entirely" is not what a gain control is for — that is what
`HIGHPASS`, `LOWPASS` and the notch are for, and they do it properly.

**RES is `Q`** and maps exactly as the voice filter's resonance does, through
`fm1_tpt_res_k`: `k = 1/Q` running from 1.4143 (Q = 0.707, Butterworth) down to
0.0249 (Q = 40.2). Four reference points:

| RES | `k` (Q12) | `Q` | Bell half-gain bandwidth |
| --- | --- | --- | --- |
| 0 | 5793 | 0.707 | 1.900 octaves |
| 40 (default) | 4001 | 1.024 | 1.358 octaves |
| 64 | 2925 | 1.400 | 1.015 octaves |
| 127 | 102 | 40.2 | 0.036 octaves (43 cents) |

**`Q = 0.707` is the monotonic limit for a shelf**, not merely a nice value.
RBJ's shelf slope `S` relates to `Q` by `1/Q² = (A + 1/A)(1/S − 1) + 2`, and
`S = 1` — the steepest shelf with no overshoot — is `Q = 0.7071` at every gain.
Above it the shelf rings past its own plateau (2.4). The default `RES 40` is
above it, which is a defaults question and not an algorithm one; section 5,
gap 11.

**MIX is parallel EQ, per band.** `y = x + m·(wet − x)` with `m = MIX/127`.
On a gain mode this scales the band's contribution *linearly*, not in decibels,
so it is a second and differently shaped gain control:

| MIX | gain of a +12 dB shelf |
| --- | --- |
| 0 | 0.00 dB (and bit-exact identity) |
| 32 | +4.87 dB |
| 64 | +7.97 dB |
| 96 | +10.25 dB |
| 127 | +12.00 dB |

Worth stating because "MIX 50 %" reads as "half the boost" and is not: half of
+12 dB is +6 dB, and MIX 64 gives +7.97 dB. On a pass mode or a notch, MIX is a
genuine dry/wet and is the control that turns a hard notch into a soft one —
which is the reason these controls are per band rather than per EQ. Blending a
hard notch to 50 % is a different, softer thing than a gentle notch.

### 2.2 A band at 0 dB is an identity, bit for bit

**Claim T1.** With `GAIN` at knob 64, in **every** gain mode (low shelf, bell,
notch, high shelf), at **every** `FREQ`, **every** `RES` and **every** `MIX`,
the output shall be **bit-identical to the input**, sample for sample.

Not "flat within 0.1 dB". Identical. This is the identity requirement
`docs/dsp/README.md` reserves for a dry path, and it applies here for the same
reason: a channel EQ is in the signal path of every voice all the time, and a
quarter of a decibel of colouration that nobody asked for is a quarter of a
decibel on everything the instrument makes.

It is cheap to hold and catastrophic to get wrong, and 1.4 makes it structural:
at `A = 1` every mix coefficient is exactly zero. Two further mechanisms
protect it in the implementation and both are correct today:

- `fm1_eq_band_idle` returns true for a gain mode at zero gain, so the band is
  skipped entirely — the SVF is not even ticked.
- `fm1_eq_idle` hoists that to the whole block, so a flat EQ costs two branches
  a sample rather than three filters.

**Claim T2.** `MIX` at 0 shall likewise be bit-exact identity, in every mode
including the pass modes. `x + ((wet − x)·0) >> 7` is `x`; this is free and
must not be given away by, say, a rounding term added before the shift.

**Claim T3 (the one that bites).** The *first step away from centre* shall move
the band by **0.25 ± 0.05 dB**, in every mode and at every `RES`. A band that
is transparent at 0 dB and jumps 9 dB on the first click has passed T1 and is
still unusable; section 5, gap 4.

### 2.3 The bell

Throughout, `f0` is the centre the knob claims, `u = f/f0`, and `G` is the gain
in decibels.

**Claim B1 (centre gain).** The gain at `f0` shall be **exactly `G` dB**, within
**±0.25 dB**, at every `Q` and every `G` in range. The bell has no overshoot:
`G` is its maximum, not a figure it approaches.

**Claim B2 (bandwidth).** The two frequencies at which the bell is at **half
its gain in dB** (`G/2`) shall be `u = u_hi` and `u = 1/u_hi`, with

```
    1/Q = u_hi - 1/u_hi          ->   BW_octaves = 2*log2(u_hi)
    equivalently   Q = 1 / (2*sinh( (ln2/2) * BW_octaves ))
```

within **±3 %** in frequency. The striking property, and the one worth testing
for, is that **this bandwidth does not depend on `G`**. It is the same width at
+3 dB as at +15.75 dB, which is exactly what a player means by "the same bell,
turned up". It is also RBJ's definition of `Q` for a peaking filter, so the
number is comparable with any other EQ.

| `Q` | `u_hi` | half-gain bandwidth |
| --- | --- | --- |
| 0.707 | 1.9319 | 1.900 oct (2280 cents) |
| 1.024 | 1.6013 | 1.358 oct (1630 cents) |
| 2.000 | 1.2808 | 0.714 oct (857 cents) |
| 4.000 | 1.1328 | 0.360 oct (432 cents) |
| 40.157 | 1.0125 | 0.036 oct (43 cents) |

**Claim B2b (−3 dB from the peak).** For `G > 3.01 dB` the width at 3 dB below
the peak is

```
    v = A / (Q * sqrt(A^4 - 2)),   u_hi = (v + sqrt(v^2 + 4)) / 2
    BW_octaves = 2*log2(u_hi)
```

within **±3 %**. Unlike B2 this one *does* depend on `G` — a taller bell is
narrower at −3 dB from its own peak — and both are specified because they are
different numbers and a test that confuses them will fail a correct filter:

| `Q` | `G` | −3 dB-from-peak BW | `u_hi` | `u_lo` |
| --- | --- | --- | --- | --- |
| 0.707 | +6 dB | 1.906 oct | 1.93601 | 0.51653 |
| 0.707 | +12 dB | 1.069 oct | 1.44865 | 0.69030 |
| 1.024 | +12 dB | 0.747 oct | 1.29550 | 0.77191 |
| 2.000 | +6 dB | 0.717 oct | 1.28189 | 0.78010 |
| **2.000** | **+12 dB** | **0.386 oct** | **1.14298** | **0.87490** |
| 2.000 | +15.75 dB | 0.299 oct | 1.10914 | 0.90160 |
| 4.000 | +12 dB | 0.193 oct | 1.06926 | 0.93522 |

Below 3.01 dB of gain the quantity is undefined — there is no point 3 dB below
a 2 dB peak — and a test must skip it rather than report a failure.

**Claim B3 (reciprocity).** A bell at `+G` followed by a bell at `−G`, same
`FREQ` and same `RES`, shall restore the signal: per harmonic, within
**±0.10 dB** of 0.00 dB across 20 Hz … 16 kHz. This is exact in the reference —
`H(−G) = 1/H(+G)`, because `A → 1/A` swaps the numerator and denominator
dampings — and it is the single cheapest test that a gain law is the right
shape rather than merely monotonic.

**Claim B4 (`RES` is not a volume control).** Sweeping `RES` from 0 to 127 at a
fixed `GAIN` shall leave the gain at `f0` unchanged within **±0.25 dB**. Only
the width may move. This is the EQ's version of FILTER.md's B2, and it fails
in exactly the same way: the raw `bp` tap has a peak magnitude of `Q`, so any
form that applies a `Q`-independent coefficient to it turns `RES` into a 35 dB
level control.

### 2.4 The shelves

**Claim S1 (asymptotes are exact).** A low shelf shall approach **exactly
`G` dB** below its corner and **exactly 0.00 dB** above it; a high shelf the
other way round. Tolerance **±0.05 dB** at or beyond a factor of 8 from the
corner, **±0.10 dB** at a factor of 4.

"Exactly 0 dB on one side" is the claim that matters, and it is the one an
SVF-derived shelf breaks. The forms in 1.4 give it structurally: above the
corner `lp` and `bp` both go to zero, so `y → x` with nothing left over. Any
arrangement that instead *crossfades* between a filtered and an unfiltered copy
leaves a residue on the far side that no amount of tuning removes. Measured on
the reference form, a +12 dB low shelf cornered at 440 Hz:

| f | gain |
| --- | --- |
| 55 Hz (fc/8) | +11.996 dB |
| 110 Hz (fc/4) | +11.937 dB |
| 220 Hz (fc/2) | +11.103 dB |
| **440 Hz (fc)** | **+6.000 dB** |
| 1760 Hz (4·fc) | +0.062 dB |
| 3520 Hz (8·fc) | +0.004 dB |
| 14080 Hz | +0.000 dB |

**Claim S2 (the corner is the midpoint, at every gain).** The gain at `f0`
shall be **exactly `G/2` dB**, within **±0.15 dB**, for every `G` and every
`Q`. Verified on the reference form: `G/2` to four decimal places at
`Q` ∈ {0.707, 1.024, 2, 4} and `G` ∈ {−12, +6, +12, +15.75}.

This is the shelf's version of FILTER.md's "−3 dB at every slope" convention,
and it exists for the same reason that one does. The `FREQ` knob must mean one
thing. If the corner walks when `GAIN` moves, then a player who sets a shelf
and then adjusts its depth has also, invisibly, retuned it — and the display
keeps printing the frequency it no longer has. That is gap 2, and it is worth
two octaves of error in the shipped code.

**Claim S3 (monotonic at `Q ≤ 0.707`).** At `RES 0` a shelf shall be monotonic
in frequency: no point may exceed its neighbour on the plateau side by more
than **0.05 dB**. Verified: overshoot is **−0.000 dB** at `Q = 0.707` for
`G` ∈ {+6, +12, +15.75}.

**Claim S4 (overshoot above `Q = 0.707` is specified, not accidental).** Above
Butterworth the shelf resonates near its corner and exceeds its own plateau.
This is a usable sound — it is the difference between a tone control and a
character one — and so it is specified rather than prevented, but its size must
match the reference within **±0.3 dB**:

| `Q` | `G = +6` | `G = +12` | `G = +15.75` |
| --- | --- | --- | --- |
| 0.707 | +0.00 | +0.00 | +0.00 |
| 1.024 (default) | +0.50 | **+0.87** | +1.04 |
| 1.400 | +1.40 | +2.37 | +2.75 |
| 2.000 | +2.87 | +4.58 | +5.19 |
| 4.000 | +6.99 | +9.83 | +10.69 |

The headroom budget in 2.7 is built on this table: a single shelf can reach
**+26.4 dB** at `Q = 4` and full boost, which is 10 dB more than the gain knob
appears to offer.

### 2.5 The pass and notch modes

**Claim P1 (a pass mode at the end of its range is transparent).** This is
FILTER.md's T1 applied to the band that has to get out of the way:

- `HIGH LOWPASS` at `FREQ 127`: no harmonic below 16 kHz may deviate by more
  than **0.25 dB** from bypass. Reference: a two-pole Butterworth at the
  table's top (`g = 6.3137`, 19842 Hz) is **−0.0015 dB at 10 kHz, −0.0064 dB at
  12.5 kHz and −0.0607 dB at 16 kHz**. Note that it is **−2.84 dB at
  19.8 kHz**, which is correct and is why the claim is bounded at 16 kHz.
- `LOW HIGHPASS` at `FREQ 0`: no harmonic above 40 Hz may deviate by more than
  **0.10 dB**. Reference: **−0.708 dB at 20 Hz, −0.048 dB at 40 Hz, −0.013 dB
  at 55 Hz, −0.001 dB at 110 Hz**. The 20 Hz figure is recorded, not required.

**Claim P2 (the notch is exact).** `y = x − k·bp` with `k` the band's own
damping. At `f0` the output shall be **at least 60 dB below** the same harmonic
bypassed, at every `RES`. Only the width changes with `RES`; the depth does
not. Anything shallower means the coefficient is not `k`.

**Claim P3 (`GAIN` is inert in a pass mode).** In `HIGHPASS` and `LOWPASS`,
moving `GAIN` across its whole range shall change no harmonic by more than
**0.01 dB**. The control is not connected, and the UI must say so.

### 2.6 The three bands are independent and sum in decibels

**Claim C1 (superposition).** Three bands in series are three linear filters in
series, so their response in decibels is the **sum** of their individual
responses in decibels. Measured per harmonic from 20 Hz to 16 kHz, at a drive
level low enough that nothing saturates (3.2), the three-band response shall
equal the sum of the three one-band responses within **±0.20 dB**.

This is a stronger claim than it looks and it is the one that catches shared
state. If two bands read a coefficient computed from a third band's frequency,
or if one band's SVF state leaks into another's, the individual measurements
can each be perfect and the sum still wrong.

**Claim C2 (no cross-talk).** Sweeping band 1's `FREQ` across its entire range
shall change band 2's measured response by no more than **0.05 dB** at any
harmonic, with band 2's controls untouched. Each band owns its own `fm1_tpt_t`;
nothing is shared and nothing may become shared as an optimisation.

**Claim C3 (order is fixed and documented).** The bands run **low, mid, high**,
in that order. For linear filters the order does not change the result, so this
is a claim about *saturation*: the moment any stage of the chain can clip, the
order becomes audible. See 2.7 — the specified answer is that no stage of the
chain clips, which is what makes C1 testable at any level.

### 2.7 Gain staging and headroom

An EQ that boosts makes the signal louder. That is not a fault to be corrected
and it must not be corrected: a player who asks for +12 dB at 100 Hz is asking
for a louder low end, and an EQ that quietly gives it back somewhere else is a
tone control with a compressor hidden in it. The requirement is **headroom**,
not make-up gain.

**The worst case, stated.** The maximum gain a single band can apply is
`+15.75 dB` plus the shelf overshoot of 2.4 — `+26.4 dB` at `Q = 4`, which the
headroom budget must carry. Three bands at the same frequency, all at maximum,
would reach `+79 dB`; that is reachable only deliberately and is not what the
budget is sized for.

**Claim H1 (no saturation inside the EQ).** No stage of `fm1_eq_tick` shall
clip, saturate, wrap or limit. Not between bands, not at the output. This is
`docs/SIGNAL_PATH.md` section 4 rule 1 — *one saturation point* — applied here,
and it is the rule that makes claim C1 measurable at a realistic level instead
of only at −30 dBFS. A hard clip between bands is the same defect as per-add
saturation on the mix bus: it distorts the signal rather than limiting it, and
it does so at a point the player cannot see.

**Claim H2 (the internal path carries 60 dB).** The sample handed from band to
band shall be carried in the SVF's **hot domain** — Q15 scaled up by
`FM1_TPT_IN = 3` bits — and bounded only by `FM1_TPT_SMAX = 2^28`. That bound
is 1024× hot full scale, **+60.2 dB**, which covers three bands at +18.5 dB
each with 5 dB to spare. The clamp exists to keep 64-bit products exact, not to
shape sound, and it must never be reached by any setting a player can select.
A Q15 hand-off between bands has **zero** dB of headroom and is gap 3.

**Claim H3 (the block's output may exceed full scale).** `fm1_eq_tick` shall
return a q31 in the hot domain and leave the limiting to the voice chain. The
chain below it is already built for this: the mix bus is int32 with 2 bits of
headroom, the voice loop adds no saturation of its own ("the bus has room;
limiting once at the end is the whole point"), and the one place the instrument
is allowed to distort is the soft clip after master.

**Claim H4 (if a hard bound must exist, it is a knee).** Should a future
revision need the EQ to return q15 for compatibility, the conversion shall use
`fm1_soft_clip` — the quadratic knee, transparent below 0.5 and bending only
near the rail — and **not** `fm1_q31_to_q15_sat`, which is a rail. Hard
clipping a boosted drone produces broadband splatter; that is the crackle in
4.3. This is a fallback, not the design: claim C1 cannot hold through a knee,
so a build that takes this path must say so in its test report.

**What should happen at the limit.** The player boosts, the voice gets louder,
the peak meter the voice loop already tracks (`pk`, read after the EQ and after
`DRIVE`) rises, and master's soft clip does the one thing it exists to do. The
information needed for a clip indicator is therefore already computed; it is
not displayed, which is a UI gap and not a DSP one.

---

## 3. The acceptance test

One additive sawtooth measures the whole EQ curve against a reference that is
**known exactly rather than estimated**: harmonic *n* of an ideal saw is at
amplitude exactly 1/*n*, so the ratio at *n*·f0 **is** the EQ's gain there. At
55 Hz that is 360 points in a single pass, from 55 Hz to 19.8 kHz.

The excitation, the windowing, the settling and the self-check are
**FILTER.md 3.1** and are not restated. The four rules — additive not ramp, a
whole number of periods in the window, two discarded passes, and a
pass-through self-check flat to 0.001 dB — apply unchanged, and
`dsp/host/saw_probe.cc` already implements them.

### 3.1 Two additions to the harness self-check

A probe that has not measured a known-flat path is a number generator
(README.md). An EQ probe needs two more self-checks before it reports anything,
because an EQ's correctness is a claim about an *algorithm* and not only about
a filter:

1. **The reference must be checked against the published form.** Implement
   RBJ's three biquads from 1.3 in double on the host, evaluate the SVF mixes
   of 1.4 in double beside them, and require agreement to **1e-6 dB** over
   `f0` ∈ {100, 440, 1100, 5500, 12000} Hz, `Q` ∈ {0.5, 0.707, 1, 2, 6},
   `G` ∈ {−15.75, −12, −6, −0.25, +0.25, +6, +12, +15.75} dB. Measured
   agreement is 0.000000000 dB. If this fails, the *spec* is wrong and no
   engine measurement below means anything.
2. **The identity must be checked bit-exactly, not in decibels.** Claim T1 is
   about samples, not spectra. Run the engine block with `GAIN` at 64 and
   `memcmp` the output buffer against the input. A 0.00 dB reading from the
   saw probe is consistent with a ±1 LSB error on every sample, and a ±1 LSB
   error on every sample of every voice is a noise floor the instrument did
   not have before.

### 3.2 Drive levels

An EQ boosts, so FILTER.md's **FULL** level (0.95 FS) clips inside any band
that is turned up. Three levels, and the choice is forced by arithmetic rather
than by taste:

| Level | Peak (Q15) | Used for |
| --- | --- | --- |
| **FULL** 31128 | 0.95 FS | T1/T2 bit-exactness, P1 pass-mode transparency, P2 notch depth, and the H1 overflow test |
| **BAND** 4096 | 0.125 FS | every single-band gain measurement |
| **STACK** 512 | 0.016 FS | claim C1, three bands together |

The rule behind the two quiet levels is FILTER.md's:
`amplitude × 10^(expected_peak_dB/20) ≤ 0.9 × full_scale`. For one band at
`+26.4 dB` worst case that gives 1400; 4096 is chosen instead because the
realistic single-band maximum is `+18.5 dB` (`Q ≤ 1.4`) and 4096 keeps 2.6 dB
of margin there while staying 18 dB above the quantisation floor. For three
bands stacked at `+15.75 dB` each, 512 is the largest level that survives
`+47 dB`.

**Discard any harmonic measured below −75 dB relative to its input level.** It
is the converter floor, not the EQ, and no tolerance in section 2 applies to
it. The exception is claim P2, the notch depth, which is a claim *about* a
deep reading and must be taken at FULL.

**Always report the peak seen at the Q15 boundary.** If it reaches 32767 the
measurement is invalid and must say so rather than print a curve — and for this
block the probe must also report the largest intermediate value seen between
bands, because claim H1 is precisely a claim about a number the output does not
show.

### 3.3 Fundamentals, and which harmonics bracket what

| f0 | Harmonics | Spacing | Use |
| --- | --- | --- | --- |
| **27.5 Hz** | 721 | 27.5 Hz | the **low band**: a shelf's plateau needs points well below its corner |
| **55.0 Hz** | 360 | 55 Hz | **the primary run** — mid, high, transparency, stacking |
| **440 Hz** | 45 | 440 Hz | the fast regression, for a commit hook |

f0 is a request, not a promise: the probe moves it to the nearest frequency
whose period divides the window a whole number of times (55 Hz becomes
55.0003 Hz) and reports what it used. Every target below is derived from
`r.f0`, never from the nominal.

**Put the band's centre exactly on a harmonic.** `fm1_eq_set_freq_p` takes
1/128 of a semitone, so any frequency can be hit to within half a cent:

```
    pitch = round( 128 * ( 12*log2(f/440) + 61 ) )
```

(the 61 is 69 − `FM1_TPT_CUT_OFFSET`). At 1100 Hz that is 9839, an error of
0.39 cents = 0.023 %, which is two orders of magnitude inside every tolerance
in section 2. The peak of a bell can then be **read** rather than interpolated,
which removes the one step where a test can quietly invent a number.

**The test points.**

| Band | f0 | Corner/centre | n | Reads |
| --- | --- | --- | --- | --- |
| LOW shelf | 27.5 Hz | **880 Hz** | 32 | plateau n = 1…4 (27.5–110 Hz, ≤ fc/8); unity n = 256, 512 (7040, 14080 Hz, ≥ 8·fc); midpoint **at n = 32** |
| MID bell | 55 Hz | **1100 Hz** | 20 | peak **at n = 20**; half-gain brackets below; unity n = 1, 2 and n = 300, 360 |
| HIGH shelf | 55 Hz | **2200 Hz** | 40 | plateau n = 320 (17600 Hz, 8·fc); unity n = 1, 2, 5 (55, 110, 275 Hz); midpoint **at n = 40** |
| HIGH shelf, top of range | 55 Hz | **16000 Hz** | — | set by pitch, not on a harmonic; reads n = 290 (15950 Hz) and n = 291 (16005 Hz), interpolate. Claim F1. |

**Bell bandwidth brackets**, `f0 = 1100 Hz`, `Q = 2`, `G = +12 dB`:

| Point | Target | Bracketing harmonics | Interpolate |
| --- | --- | --- | --- |
| −3 dB from peak, upper | 1257.3 Hz (u = 1.14298) | n = 22 (1210), n = 23 (1265) | dB against log f |
| −3 dB from peak, lower | 962.4 Hz (u = 0.87490) | n = 17 (935), n = 18 (990) | dB against log f |
| half-gain (+6 dB), upper | 1408.9 Hz (u = 1.28078) | n = 25 (1375), n = 26 (1430) | dB against log f |
| half-gain (+6 dB), lower | 858.8 Hz (u = 0.78077) | n = 15 (825), n = 16 (880) | dB against log f |

Require each bracketing pair to straddle the target by no more than 6 % in
frequency; if it does not, the fundamental is too coarse and the test must move
to 27.5 Hz rather than accept the nearest bin.

### 3.4 Pass/fail

Every test runs the full `FREQ` knob (0…127, step 1; step 4 for the fast run)
unless stated, and **fails on any single position**. An average across the knob
hides exactly the faults this is looking for.

| # | Claim | Procedure | Pass |
| --- | --- | --- | --- |
| **E1** | T1 transparency | `GAIN` = 64, modes {LOW SHELF, MID PEAK, MID NOTCH, HIGH SHELF}, `FREQ` 0…127, `RES` ∈ {0, 40, 64, 127}, `MIX` ∈ {0, 64, 127}, FULL **and** BAND | output buffer **bit-identical** to input. `memcmp`, not decibels. Run for **every band type** — this is the claim an SVF-derived shelf breaks and the one most often tested the wrong way. |
| **E2** | T2 mix identity | `MIX` = 0, every mode including the pass modes | bit-identical |
| **E3** | T3 first step | `GAIN` 63 → 64 → 65, each mode, `RES` ∈ {0, 40, 64, 127} | each step **0.25 ± 0.05 dB** at the centre/plateau; no step above 0.4 dB |
| **E4** | B1 bell centre gain | centre on n, `G` ∈ {−15.75, −12, −6, −3, 0, +3, +6, +12, +15.75}, `RES` ∈ {0, 40, 64}, BAND | measured dB at n equals `G` within **±0.25 dB** |
| **E5** | B2 half-gain bandwidth | interpolated `G/2` crossings, `Q` ∈ {0.707, 1.024, 2, 4}, `G` ∈ {+6, +12, +15.75} | within **±3 %** of `2·log2(u_hi)`, and **within ±2 % of each other across the three gains** |
| **E6** | B2b −3 dB bandwidth | interpolated crossings 3 dB below the measured peak, `G ≥ +6 dB` only | within **±3 %** of the closed form |
| **E7** | B3 reciprocity | `+G` then `−G`, `G` ∈ {6, 12, 15.75}, same `FREQ`/`RES`, BAND | per harmonic within **±0.10 dB** of 0.00, 20 Hz … 16 kHz |
| **E8** | B4 `RES` is not level | `G` = +12, `RES` 0 → 127 step 1 | centre gain **+12 ± 0.25 dB** at every position |
| **E9** | S1 shelf asymptotes | low shelf at 880 Hz, high shelf at 2200 Hz, `G` ∈ {±6, ±12, ±15.75} | plateau within **±0.05 dB** of `G` at ≥ 8× from the corner; unity side within **±0.05 dB** of 0.00 |
| **E10** | S2 shelf midpoint | gain at exactly the corner harmonic | **`G/2` ± 0.15 dB**, every `G`, every `RES` |
| **E11** | S3 monotonic at RES 0 | adjacent harmonic pairs on the plateau side | no reversal above **0.05 dB** |
| **E12** | S4 overshoot | peak minus plateau, `RES` ∈ {40, 64, 100} | within **±0.3 dB** of 2.4's table. Recorded, not a failure. |
| **E13** | F1 high-band reach | high shelf, corner set by pitch to 16000 Hz, `G` = +12 | **+6.00 ± 0.3 dB** at 16 kHz, and ≥ 8 knob positions above 16 kHz |
| **E14** | F2 `FREQ` resolution | measured centre/midpoint at every position, each mode | **100 ± 10 cents** per step; no flat pair |
| **E15** | S2/F1 corner does not move with gain | measured centre or midpoint vs `FREQ`, `G` ∈ {−15.75 … +15.75} step 0.25 | within **±1.5 %** at every gain — a 2 % drift is 35 cents and audible on a narrow bell |
| **E16** | P1 pass transparency | `HIGH LOWPASS` at `FREQ` 127, `LOW HIGHPASS` at `FREQ` 0, `RES` 0, FULL, against bypass | lowpass within **0.25 dB** below 16 kHz; highpass within **0.10 dB** above 40 Hz |
| **E17** | P2 notch depth | `MID NOTCH`, centre on n, `RES` ∈ {0, 40, 127}, FULL | harmonic at n **≥ 60 dB** below bypass at every `RES` |
| **E18** | P3 `GAIN` inert in pass | `HIGHPASS`/`LOWPASS`, `GAIN` 0 → 127 | no harmonic moves more than **0.01 dB** |
| **E19** | MIX law | `MIX` ∈ {0, 32, 64, 96, 127} on a +12 dB shelf | matches `1 + m(A²−1)/127` within **±0.2 dB**; `MIX` 0 bit-exact |
| **E20** | C1 bands sum in dB | measure each band alone, then all three, STACK | per harmonic, total minus the sum of three within **±0.20 dB**, 20 Hz … 16 kHz |
| **E21** | C2 no cross-talk | band 2 fixed at +12 dB; sweep band 1's `FREQ` 0…127 | band 2's curve moves by no more than **0.05 dB** at any harmonic |
| **E22** | H1 no internal clipping | all three bands +15.75 dB at the same centre, input **FULL** | report the largest inter-band value. It must not **wrap** — a monotonic rise with level, no sign reversal, no discontinuity. The output may exceed full scale. |
| **E23** | H2 headroom | the same run, reading the inter-band maximum | below `FM1_TPT_SMAX` (2^28) at every selectable setting |
| **E24** | state resume | 1 s at `GAIN` 64, then step to 65, measure the next 64 samples | no sample exceeds the steady-state envelope by more than **200 counts** (≈ −44 dBFS) |

---

## 4. Known failure modes

Each of these is written as **the symptom a player reports**, because that is
the form the bug arrives in and the spec has to connect the two ends.

### 4.1 "It changes the sound even with everything flat"

> *"I'm not using the EQ. All three bands are at twelve o'clock. But the patch
> sounds different with it switched on — a bit duller, or a bit smaller. I
> can't put my finger on it."*

Non-transparent at 0 dB, and the hardest fault in this document to notice,
because the player has no reference to compare against and the difference is
small. It arrives as "the instrument sounds thin" or as nothing at all, with
the patch quietly built around the colouration.

The causes, in order of likelihood:

- **A mix coefficient that is not exactly zero at unity gain.** Any form
  written as a crossfade between filtered and unfiltered copies leaves a
  residue; the forms in 1.4 do not, because `A − 1` and `A² − 1` are exactly
  zero at `A = 1`.
- **Rounding in a path that should not be entered at all.** A band at zero gain
  that still ticks its filter and still rounds on the way out adds ±1 LSB of
  noise per band per voice. Twelve bands of that across four voices is a noise
  floor.
- **A shelf whose far-side asymptote is not exactly 0 dB.** A tenth of a
  decibel at 10 kHz is inaudible on one voice and is not inaudible on a chord.

**Test:** E1, bit-exactly and for every band type. Not in decibels — a 0.00 dB
reading is consistent with an LSB of error on every sample.

### 4.2 "The top band does nothing"

> *"I turn EQ3 all the way up and nothing happens. The screen says 18 kilohertz
> so I suppose it's doing what it says, but I can't hear it."*

Two different faults with the same report, and the test that separates them is
not the one that finds them.

- **A corner above the useful range.** At `FREQ` 127 a high shelf is cornered
  at 19.8 kHz, so it gives +5.8 dB at 19.8 kHz and **+0.22 dB at 16 kHz** — a
  correct shelf doing nothing a player can hear. The instrument is right and
  the setting is useless, which is a reason to keep positions below it
  reachable rather than a reason to shorten the range.
- **A clamped tuning table.** This is the fault FILTER.md 4.2 documents: a
  Chamberlin's coefficient is bounded, so its table clamps and the top of the
  knob becomes a plateau while the display keeps printing rising frequencies.
  The EQ is not on a Chamberlin (1.1) and so does not have this today; it would
  reappear the moment anything reintroduced one, and the top band is where it
  would land first and be noticed last.

**Test:** E13 for the range, E14 for the clamp. E14 must measure the real
corner at **every** position — a table-value test is not enough, because the
table can be monotonic while the filter it tunes is not.

### 4.3 "Boosting makes it crackle"

> *"If I push the low band up on a bassy patch it starts crackling and
> spitting. Backing the voice level off fixes it, but then the whole patch is
> quieter."*

Headroom, and in this block it has two distinct forms with very different
sounds.

- **A hard rail between bands.** `fm1_q31_to_q15_sat` after each band means a
  +12 dB boost on a signal already near full scale is clipped flat inside the
  EQ, before the voice's own drive and long before master's soft knee. It reads
  as splatter rather than as loudness, and it moves with the *order* of the
  bands, which is why claim C3 exists.
- **An integer product that wraps.** Worse, and unmistakable. The raw `bp` and
  `lp` taps are bounded by the SVF's state clamp (2^28), not by Q15, so at high
  `RES` they run far above full scale: at `RES 127` the bandpass peak is `Q` ≈
  40 times the input. A 32-bit product of that with a Q12 or Q14 coefficient
  overflows and **wraps**, which turns a loud note into broadband noise rather
  than a clipped one. README.md's third identity requirement covers exactly
  this case: a linear block cannot create energy below its input band, and a
  wrap does.

**Test:** E22 at FULL, reading the **inter-band** maximum and not the output —
the output is clamped and will look fine. A wrap shows as a sign reversal or a
discontinuity as the input level rises; a clip shows as a ceiling. The two need
different fixes and the test must distinguish them.

### 4.4 "The bands interact"

> *"When I move the mid frequency, the low band changes too. I have to keep
> going back and re-adjusting it."*

Three mechanisms, all of which produce the same report:

- **Shared state.** Two bands reading or writing the same `fm1_tpt_t`.
- **A coefficient computed from the wrong band's values.** The classic form is
  a loop that solves coefficients into a shared scratch variable, or an index
  arithmetic slip in a block of regularly strided parameters —
  `P_EQ(b, j) = P_EQ_BASE + b*P_EQ_STRIDE + j` is exactly the shape that makes
  this cheap to write and silent to get wrong. FILTER.md 5 records the
  precedent: a decay coefficient taken from the ROOM number after ROOM stopped
  being the decay control, which survived only because nothing routed through
  it.
- **Saturation between bands**, which couples them for real rather than
  apparently. With a rail in the chain, band 1's boost changes what band 2
  sees, and the interaction is genuine, level-dependent and impossible to
  reason about.

**Test:** E21 for state and coefficients, E20 for saturation. They are
different tests and both are needed: E21 passes while E20 fails whenever the
coupling is through level rather than through memory.

### 4.5 "The frequency knob moves when I change the gain"

> *"I find the frequency I want with the gain up, then back the gain off, and
> now it's in the wrong place."*

The shelf corner walking with gain — the symptom of an SVF shelf built without
the `sqrt(A)` prewarp of 1.4. Measured on the current code at `RES 40`: the
shelf's midpoint sits **20.4 semitones below** the stated corner at a −20 dB
cut and **4.0 semitones above** it at full boost. That is a two-octave swing
across one knob, on a control that is supposed to be orthogonal to it.

It is in this list rather than in section 5 alone because of how it is
reported. Players do not say "the midpoint has moved"; they say the EQ is
"hard to dial in", or they stop using it. The display, meanwhile, keeps
printing the frequency the band no longer has.

**Test:** E15 — the measured midpoint against the `FREQ` knob at every gain,
not just at one. A single-gain corner test passes on a filter with this fault.

### 4.6 "Cutting the mid makes it louder"

> *"The gain knob works fine on the top half. Below the middle it cuts, then
> around nine o'clock it starts coming back up again and the sound goes
> strange — thin, hollow, out of phase with itself."*

A bell written as `y = x + G·bp` on the **raw** bandpass tap has a centre gain
of `1 + G·Q`, so the gain law runs through zero at `G = −1/Q` and then goes
**negative** — a polarity inversion of the band, which is what "thin and
hollow" is. At `RES 127` (`Q` = 40.2) the extreme cut position is a **+31.9 dB
boost in inverted polarity**.

The same mechanism makes `RES` a volume control on the boost side: the same
knob setting is +9.9 dB at `RES 0`, +12.2 dB at `RES 40` and **+41.7 dB** at
`RES 127`.

**Test:** E4 across the whole gain range (the sign change is only visible if
the test looks at the cut side), and E8 across the whole `RES` range.

### 4.7 "One click of the gain knob is a huge jump"

> *"There's no fine control. It goes from nothing to too much in one step."*

A gain law that is linear in the mix coefficient rather than in decibels. The
first step above centre on the current code is **+0.41 dB** on a shelf at
`RES 40` and **+9.28 dB** on a bell at `RES 127`; the first step *below* centre
is **−0.14 dB**. Three separate problems in one knob: the step is too large,
the step depends on a different control, and up and down are not the same size.

**Test:** E3, at every `RES`, on both sides of centre.

### 4.8 "There's a tick when I start moving the EQ"

> *"Nudging the EQ gain off centre makes a click, but only the first time after
> the patch has been loud."*

The idle skip (2.2) is correct and cheap, and it has a cost: while a band is
skipped its SVF is not ticked, so its integrator states hold whatever they held
when the band was last active. Moving `GAIN` off centre resumes the filter from
stale state. Those states are hot values bounded by 2^28, so a band resuming
after a loud passage can emit a step of order −36 dBFS into a quiet one.

Parameter slewing softens this without removing it: `GAIN` is a smoothed
parameter, so the band un-idles at the smallest non-zero gain, which multiplies
the stale state down. It does not multiply it to nothing.

**Test:** E24. The fix is to clear the band's state when it un-idles — it is a
`fm1_tpt_clear`, and the coefficients must survive it (FILTER.md 1.4: a reset
that also resets frequency, resonance and mode is a factory reset wearing a
reset's name).

### 4.9 "Boost then cut and it isn't back where it started"

> *"I boosted 3 dB at 1 k, didn't like it, cut 3 dB at 1 k, and it still
> doesn't sound like it did."*

A non-reciprocal gain law. RBJ's bell has `H(−G) = 1/H(+G)` exactly, so a boost
and a matching cut cancel to the sample; a form whose cut is not the inverse of
its boost leaves a residue with a shape, and the shape is audible even when the
level is not.

This also catches an asymmetric gain *mapping*, which is a different fault with
the same symptom: a knob whose up and down travel reach different numbers of
decibels can never cancel, however correct the filter is.

**Test:** E7.

### 4.10 "The resonance knob changes the level"

> *"Narrowing the band makes it louder. I have to pull the gain back down every
> time I sharpen it."*

`Q` coupled to peak gain, the EQ's version of FILTER.md's B2. The raw `bp` tap
peaks at exactly `Q`, so any coefficient applied to it that does not carry a
compensating `k` turns `RES` into a level control. The correct bell carries it
twice over: `k(A² − 1)` scales the tap, and `k = 1/(Q·A)` shrinks with the
boost so the bandwidth stays a function of `Q` alone.

**Test:** E8.

---

## 5. Current implementation: known gaps

Read against `dsp/engine/fm1_eq.h` and `fm1_tpt.h` at 44.1 kHz, 2026-10-27.
Gain figures are computed from the code's own constants; the saw-probe
measurements in section 3 have not been run against this block yet, which is
itself gap 13. **These are recorded, not fixed.**

What already holds, and should not be lost in fixing the rest: the EQ is on the
**trapezoidal** core and only on it (1.1), so every band is tuned to the
frequency the knob says from 12.97 Hz to 19912 Hz with no clamp in the usable
range. The transparency identity (T1) is bit-exact today for all four gain
modes, via `fm1_eq_band_idle`, and `test_mix.cc` already asserts it. The
block-rate idle hoist is right and costs 0.9 % against the 2.8 % the per-sample
version cost. `FREQ` is carried in 1/128 semitone from the smoothing
accumulator, so a modulated band sweeps rather than steps. Each band owns its
own `fm1_tpt_t`; nothing is shared.

| # | Gap | Figure | Claim |
| --- | --- | --- | --- |
| 1 | **The per-sample mix is a 32-bit product and overflows.** `(o.lp * bd->gain) >> Q12_BITS` with both operands `int32_t`. `o.lp` and `o.bp` are bounded by the state clamp, not by Q15: the raw `bp` peak is `Q`× the input. At `RES 127`, `GAIN 127` the product exceeds 2^31 for any input above **−17.5 dBFS**; the threshold is `RES 113` at full scale. It wraps — not clips. | overflow at `Q·x·G ≥ 2^31`; `Q` = 40.2, `G` = 12288 Q12 → input limit 4352 of 32767 | **H1 / E22**, 4.3 |
| 2 | **The bell is `x + G·bp` on the raw tap, so its gain is `1 + G·Q`.** The decibels depend on `RES`, the cut side passes through a null and **inverts**, and `RES` is a 32 dB level control on the boost side. | +3.0 coefficient: **+9.89 dB** at RES 0, **+12.19** at 40, **+14.32** at 64, **+41.69 dB** at 127. −1.0 coefficient: −10.66 dB at RES 0, but **−32.5 dB inverted** at RES 40 and **+31.86 dB inverted** at RES 127 | **B1, B4 / E4, E8**, 4.6 |
| 3 | **The shelves are `x + G·lp` and `x + G·hp` with no `sqrt(A)` prewarp and no `bp` term.** The corner is therefore a function of the gain. The asymptotes are exact (`1 + G` and `1`), which is why this passes a casual test. | midpoint at `RES 40`: **−20.35 st** at −20 dB, −8.47 st at −6 dB, +0.13 st at +6 dB, **+3.95 st** at +12 dB. A two-octave swing. At `RES 0`: −26.1 st to +1.8 st | **S2 / E10, E15**, 4.5 |
| 4 | **Hard saturation after every band.** `s = fm1_q31_to_q15_sat(s)` runs at the end of each band's branch, so the inter-band signal has **zero** headroom and a boost near full scale is clipped flat inside the EQ — the same defect as the voice filter's inter-stage requantisation (FILTER.md gap 3) and as per-add bus saturation (SIGNAL_PATH.md 4 rule 1). | rail at ±32767; H2 asks for ±2^28, **+60.2 dB** | **H1, H2 / E22, E23**, 4.3 |
| 5 | **`GAIN` is a linear mix coefficient, not decibels.** `fm1_eq_gain` maps the knob to −1.0 … +3.0 in Q12, asymmetrically (−1× down over 64 steps, +3× up over 63). The result is a step size that differs by 26× between the two directions and changes with `RES`. | first step up **+0.41 dB**, first step down **−0.137 dB** (shelf, RES 40); first step up **+9.28 dB** on a bell at RES 127 | **T3 / E3**, 4.7 |
| 6 | **`MID NOTCH` is not a notch.** It is `x − G·bp` for a free `G`, which nulls only at the single value `G = k` and is an inverted bell everywhere else. At `RES 40`, `GAIN 127` it is a **+6.3 dB boost in inverted polarity**. A true notch is `x − k·bp` with `k` the band's own damping, and is infinitely deep at every `RES`. | depth is `|1 − G·Q|`, not ∞ | **P2 / E17**, 1.5 |
| 7 | **`GAIN` does nothing in the pass modes** and nothing says so. `wet = o.hp` / `o.lp` ignores `bd->gain` entirely, while the UI keeps showing `EQn GAIN` as a live control. | — | **P3 / E18** |
| 8 | **The idle skip leaves stale filter state.** A band that has been flat since a loud passage resumes from whatever its integrators held. No `fm1_eq_clear` exists; nothing clears the EQ on note-on, which is correct for a channel EQ and is what makes the stale state long-lived. | a resuming band can step by order **−26 dBFS** moving up (first coefficient 0.0476) and **−36 dBFS** moving down (0.0156) | **E24**, 4.8 |
| 9 | **The EQ's frequency range is inherited, not specified.** It is the voice filter's table and the voice filter's `+8` semitone offset. That offset exists for FILTER.md's T2 — a fully open *lowpass* must clear the audio band — and it happens to give the high shelf the reach claim F1 asks for. Nothing in `dsp/tests` asserts that the EQ's top band reaches 16 kHz, so a future change made for the voice filter's sake would move it silently. | top is 19912 Hz nominal, 19842 Hz actual (the 0.45 fs clamp, FILTER.md gap 6); 16 kHz is knob 115.6 | **F1 / E13** |
| 10 | **`MIX` cannot express unity through its own arithmetic.** `mix >= 127` takes a separate branch because `((wet − x)·127) >> 7` is 127/128, not 1. The step from 126 to 127 is therefore twice every other step. | 126 → 0.9844, 127 → 1.0000 | **E19** |
| 11 | **The default `RES` is 40 on all three bands, and the default mode is a shelf.** `Q` = 1.024 is above the `Q` = 0.707 monotonic limit, so the shipped default low and high shelves overshoot their own plateau. The overshoot is a legitimate sound; it is not a legitimate default for a band whose job is a tone control. | **+0.87 dB** overshoot at +12 dB; +1.04 dB at +15.75 dB | **S3, S4 / E11, E12** |
| 12 | **Seven stale comments assert a dependency that no longer exists.** `fm1_fmode.h`, `fm1_fpole.h`, `fm1_route.h`, `fm1_params.h` and `fm1_drone.cc` say `fm1_filter.h` "embeds `braids::Svf` and is therefore C++ only"; `fm1_rack.h` and `fm1_slot.h` say the same of `fm1_rack.h`. Neither does — `fm1_filter.h` includes `fm1_fixed.h`, `fm1_tpt.h`, `fm1_fmode.h`, `fm1_fpole.h`; `fm1_rack.h` includes `fm1_tpt.h`. Both are C++ because they declare `namespace fm1`. Three headers (`fm1_fmode.h`, `fm1_fpole.h`, `fm1_route.h`) exist **only** to work around the vanished dependency. This is the documentation residue of the two-cores question in 1.1, and it is how a reader concludes that two cores are reachable when one is. | 7 comments, 7 files, 3 split-out headers | — |
| 13 | **The EQ has never been measured.** `dsp/host/saw_probe.cc` measures the voice lowpass and nothing else; `filter_resp.cc` likewise. There is no EQ adapter, so every figure in this section is derived from the source rather than read off an instrument. | — | section 3 |

Gaps 1, 2 and 3 are the three that change what a player hears, and they are in
that order deliberately. **Gap 1 is a correctness fault** — a wrap, not a
clip — and it is reachable from the panel at settings a player would plausibly
choose; it is the only one here that can produce a sound the instrument has no
business making. **Gap 2 makes the GAIN knob's decibels a function of the RES
knob**, including a sign reversal, which means there is no setting at which the
EQ's controls mean what they say. **Gap 3 makes the FREQ knob's hertz a
function of the GAIN knob**, by up to two octaves.

Gaps 2 and 3 share a single fix: adopt the three SVF mixes in 1.4, which need
one Q14 table of `A`, two existing block-rate helpers (`fm1_tpt_isqrt`,
`fm1_tpt_recip`) and one extra multiply-accumulate a sample on the shelf modes.
Gap 1 is fixed on the way past, because those mixes are 64-bit products by
construction. Gap 4 should be settled **first**, before any of them, because
until the inter-band path carries headroom there is no level at which claim C1
can be measured and therefore no way to tell whether the new forms are right.
