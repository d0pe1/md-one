# The comb and the resonator — reference specification

Two of the five insert slot types are resonators:

```
    OSC -> F1 -> VCA -> [slot 1] -> [slot 2] -> F2 -> EQ -> DRIVE -> pan
```

`SL_COMB` is a tuned feedback comb. `SL_RESO` is a key-tracked resonant
bandpass. They are the two blocks in the instrument whose correctness is a
question of **pitch** rather than of level or spectrum, and pitch is the one
property a player checks without being asked to.

That makes them the blocks where a specification is worth the most and where
this project has already paid twice without one. Both faults are recorded in
the source: the comb's TUNE detent was at a sharp fourth instead of unison and
a comb below the note was unreachable, and `SL_RESO` floored the voice pitch to
a whole semitone with `key >> 7`, so a note one cent flat dropped the resonator
a semitone. Both were found by inspection, after shipping, and both are the
same fault — **an arithmetic shortcut in a tuning path**.

This document says what the two blocks **are**. The code is judged against
this, not the other way round. Section 7 records where the code departs from it
today and does not fix it. It finds the same class of fault, live, in a third
place.

```
dsp/engine/fm1_slot.h       the two slots: type, P1, P2, MIX, the key hook
dsp/engine/fm1_comb.h       the comb: delay line, interpolation, feedback
dsp/engine/fm1_tpt.h        the SVF SL_RESO is built from (see FILTER.md)
dsp/host/comb_peaks.cc      the existing probe: which harmonics peak, by sign
dsp/tests/test_comb.c       gain structure, decay, and a 5-cent tuning check
dsp/host/saw_probe.cc       the measurement harness section 5 is written for
```

The five things README.md requires of a specification map onto the sections
here as: the reference algorithm is §1, §2 and §4; the testable claims are §3;
the acceptance test is §5; the failure modes are §6; the gaps are §7.

Cross-references rather than restatement: **DELAY.md §1.1–§1.5** owns the delay
line, the Q8 read, the linear interpolator's magnitude response and the
rate-staging rules; **CHORUS.md §1.3–§1.5** owns what happens when that
interpolator's error is *modulated*, and why allpass interpolation is not
available on a swept tap. This document takes all of that as given and deals
with the thing neither of them has to: a delay line whose length must equal a
**musical pitch**, inside a loop that multiplies every error it contains.

---

## 1. The reference algorithm

### 1.1 The two combs, and which one this is

There are exactly two first-order comb structures and they are not variations
on each other. Write `M` for the delay in samples and `g` for the coefficient.

**The feedforward comb** — a delayed copy added to the input:

```
    y[n] = x[n] + g·x[n−M]

    H(z) = 1 + g·z^(−M)
```

`M` zeros, evenly spaced on a circle of radius `|g|^(1/M)`. The response has
**notches**, at `(k + ½)·fs/M` for `g > 0` and at `k·fs/M` for `g < 0`. At
`|g| = 1` the notches are infinitely deep; they are never peaks — the maximum
gain is `1 + |g|`, which is 6 dB and no more however hard the control is
driven. This is a flanger (CHORUS.md §1.5), and it is not what a resonator is.

**The feedback comb** — the output recirculated:

```
    y[n] = x[n] + g·y[n−M]

    H(z) = 1 / (1 − g·z^(−M))
```

`M` poles, evenly spaced on a circle of radius

```
    R = |g|^(1/M)
```

at angles `2πk/M` for `g > 0` and `(2k+1)π/M` for `g < 0`. The response has
**peaks**, of height `1/(1 − |g|)`, which is unbounded as `|g| → 1`, and
troughs of depth `1/(1 + |g|)`, which is never worse than −6 dB. The peaks are
at `k·fs/M` for positive `g` and at `(k + ½)·fs/M` for negative `g`.

**`SL_COMB` is the feedback comb**, and it is the all-pole form: there is no
feedforward path inside the block at all. `fm1_comb_tick` computes one value,
stores it in the line, and returns it:

```
    v[n] = a·x[n] + g·v[n−M]
    y[n] = v[n]

    H(z) = a / (1 − g·z^(−M))
```

The dry signal rejoins at the slot's MIX, outside the resonator, which is why
MIX works identically on all five slot types and why MIX 0 is bit-exact bypass.

`a` is not 1. It is the input normalisation of §1.6, and it is the single most
consequential design decision in this block.

### 1.2 Decay, and the relation between feedback and T60

Each lap round the loop multiplies what is circulating by `g`. A lap takes
`M·Ts` seconds. After `t` seconds there have been `t/(M·Ts)` laps, so the
envelope is down by `20·log₁₀|g|` dB per lap, and the time to fall 60 dB is

```
    T60 = −3·M·Ts / log₁₀|g|            Ts = 1/fs
```

This is the defining relation of the block and every decay claim comes from it.
At `M = 100` (441 Hz) and 44.1 kHz:

| `g` (Q15) | `g` | T60 | laps | equivalent `Q` |
| ---: | ---: | ---: | ---: | ---: |
| 16000 | 0.4883 | **21.9 ms** | 9.7 | 4.4 |
| 24000 | 0.7324 | **50.3 ms** | 22.2 | 10.1 |
| 28000 | 0.8545 | **99.6 ms** | 43.9 | 20.0 |
| 31000 | 0.9460 | **282.2 ms** | 124.5 | 56.6 |
| 32440 | 0.9900 | 1.559 s | 687 | 312.6 |

Three facts follow and all three are load-bearing.

- **T60 is proportional to `M`.** The same feedback setting decays twice as
  fast an octave up, because the loop is traversed twice as often. A comb is
  therefore *not* a constant-decay resonator across its tuning range, and the
  top of the TUNE knob sounds shorter and quieter than the bottom unless
  something compensates. That is §6.4 and it is behaviour, not a fault — but it
  has to be written down, because the bug report it produces reads like a level
  fault.
- **`log₁₀|g|` is what the knob should be linear in, not `g`.** A knob linear
  in `g` spends two thirds of its travel between T60 = 0 and T60 = 50 ms and
  the last three clicks covering everything from 100 ms to runaway.
- **`|g| ≥ 1` is not "a lot of feedback", it is a different system.** At
  exactly 1 the poles are on the unit circle and the comb is an oscillator that
  never decays; above it the output grows without bound. There is no
  "near-enough" region: the clamp must be strictly below unity and it must be
  on the magnitude, not on the signed value.

The last column converts the comb to the resonator of §1.5, through

```
    T60 = 2.199·Q / f0           (a two-pole resonator at f0)

    ⇒   Q = −1.364 / log₁₀|g|    , independent of M and of f0
```

so "FEEDBACK 127" and "RES 127" can be given the same meaning in seconds rather
than two unrelated scales. `g = 0.946` is `Q = 56.6`.

### 1.3 The sign of the feedback, and the octave it costs

Positive feedback reinforces every lap; negative inverts each one, so the loop
repeats only every **two** laps and the structure's lowest peak halves in
frequency:

| `g` | peaks at | lowest peak | spacing |
| --- | --- | --- | --- |
| `g > 0` | `k·fs/M`, k = 1,2,3… | `fs/M` | `fs/M` |
| `g < 0` | `(k+½)·fs/M`, k = 0,1,2… | **`fs/2M`** | `fs/M` |

Measured (`dsp/host/comb_peaks.cc`, extended, M = 100, |g| = 0.946): at 441 Hz
the positive comb reads **0.999** and the negative **0.028**; at 220.5 Hz the
positive reads **0.028** and the negative **0.999**.

A negative comb peaks on **odd multiples of half the tuned frequency**, so it
is an odd-harmonic series an octave below — a stopped pipe against an open one,
as the slot header says. The header is right about the timbre and silent about
the consequence that matters here:

> **Crossing the FEEDBACK centre moves the pitch down an octave while TUNE
> still claims the note.**

That is a specification decision, not an implementation detail, and §3.1 makes
it a claim: either TUNE means "the lowest peak" on both sides of centre — which
requires halving `M` when `g` goes negative — or the panel has a control whose
other half is an octave out and does not say so.

### 1.4 Pole positions, stated exactly

For the record, because every stability and decay claim is a statement about
these and about nothing else:

```
    poles      z_k = R·exp( j(2πk + φ)/M ),   k = 0 … M−1
    radius     R   = |g|^(1/M)
    phase      φ   = 0     for g > 0
               φ   = π     for g < 0
```

At `M = 100`, `g = 0.946`: `R = 0.999445`, one hundred poles 3.6° apart, every
one of them 5.5e−4 inside the unit circle. **Stability is a claim about `R`,
and `R → 1` as `M` grows**: the same `g` is closer to the edge on a long delay
than on a short one. It never crosses while `|g| < 1`, which is why the clamp
is the whole of the stability argument — but it explains why a low-tuned comb
rings so much longer that it reads as "stuck on" (§6.2).

### 1.5 The RESONATOR is not a comb

`SL_RESO` is a **single-mode resonator**: one two-pole resonant bandpass,
tuned to the voice's pitch plus an offset, taken from the SVF of FILTER.md. It
is not a bank, it is not modal, and it is not Karplus–Strong.

```
    SL_RESO:   y = BP( x ),   BP = the fm1_tpt.h bandpass tap
               centre = key + P1 offset (semitones)
               Q      = P2  (FILTER.md 2.4: Q = 0.707 … 40.2)
```

Two poles at `z = r·e^(±jθ)`, `θ = 2π f0/fs`, with `r` set by the damping
`k = 1/Q`; the envelope decays as `e^(−ω0·t/2Q)`, giving the `T60 = 2.199·Q/f0`
of §1.2. The whole of FILTER.md §1 applies and is not restated.

**The distinction between the two blocks is the number of modes, and it is the
entire reason both exist:**

| | `SL_COMB` | `SL_RESO` |
| --- | --- | --- |
| modes | `M` peaks, all harmonics of `fs/M` | **one** |
| above the first peak | equally loud for ever | 6 dB/oct down |
| decay | `T60 = −3M·Ts/log₁₀g`, same for every mode | `2.199·Q/f0` |
| tuned by | a delay length, so pitch is `fs/M` | a filter coefficient |
| cost | 1 interpolated read, 2 multiplies | the SVF's five lines |
| sounds like | a plucked string, a pipe, a tube | a struck body, a formant |
| memory | **4 KB per slot** | 16 bytes |

A comb hands you a full harmonic series from whatever it is fed; a single
resonator hands you one partial and a ring. They are not a coarse and a fine
version of the same thing, and a player can hear which one is in a slot in
under a second.

**What is deliberately not here.** Two structures would be reasonable and both
are declined, with reasons, so that neither arrives later as an accident:

- **A modal bank** (several `SL_RESO`s in parallel at inharmonic ratios) is how
  bells and bars are made. It costs one SVF per mode and the slot has one. If
  it is wanted it gets its own slot type and its own ratio table, not a
  "resonance" knob that quietly adds modes.
- **Karplus–Strong** is this comb with a specific loop filter and a noise-burst
  excitation. The structure is already present: the comb *is* the KS delay
  line, and §4 specifies the loop filter. KS is therefore a **preset of this
  block**, not a competing one — which is the useful conclusion, because it
  means the one thing KS needs that this comb lacks is §4's damping, and
  nothing else.

### 1.6 The input normalisation, and why peak gain is 1.0 and not 1/(1−g)

The textbook feedback comb has a resonant peak gain of `1/(1 − |g|)`: 3.7× at
`g = 0.73`, **18.5× at `g = 0.946`**. `fm1_comb.h` scales the input by `(1−|g|)`
instead, so the peak gain is unity at every feedback setting.

Measured at the first peak, M = 100, input amplitude 8000:

| `g` | `1/(1−g)` | measured peak gain |
| ---: | ---: | ---: |
| 0.0000 | 1.000 | **1.000** |
| 0.4883 | 1.954 | **1.000** |
| 0.7324 | 3.737 | **1.000** |
| 0.8545 | 6.872 | **1.000** |
| 0.9460 | 18.534 | **1.000** |

This is correct and it is a decision worth defending in writing, because it
makes the obvious claim ("peak gain follows 1/(1−g)") **false for this
instrument** and a test asserting it would fail a correct block.

The reasons:

- **The loop saturates before the output does.** The recirculating value is
  Q15 and is clipped by `fm1_q31_to_q15_sat` *inside* the line. Without
  normalisation, a half-scale input at `g = 0.73` pins 7600 samples in 8000 —
  and never shows as clipping in the rendered file, because the distortion
  happens before any output gain. `dsp/tests/test_comb.c` holds this invariant
  and it is the right invariant.
- **A resonator should get more selective, not louder.** With the input scaled,
  raising FEEDBACK leaves the on-resonance level alone and pushes everything
  else down: measured off-resonance gain at `g = 0.946` is **0.028 (−31 dB)**.
  The knob turns the block from a wire into a filter, which is what the label
  promises.
- **Two slots in series.** 18.5× twice is 25 dB of gain between the VCA and F2
  with no control over it.

The cost is that FEEDBACK is also a **band-reject depth** control: at maximum
it removes 31 dB of everything that is not a harmonic of the tuning. On a
sustained drone that is the point; on a percussive source it reads as "the
comb makes it quieter", which is §6.5.

### 1.7 Fixed point

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| delay length | **Q8 samples (24.8)** | the quantisation costs `3.38/M` cents — 0.003 at 32 Hz, 0.61 at 8 kHz (§2.3). Q4 would cost 9.8 cents at 8 kHz |
| tuning ratio | **Q12 minimum** | one count is 0.42 cents at unison, 0.85 at an octave up |
| feedback `g` | Q15 | one count is 3e−5; at `g = 0.946` that is 0.1 % on T60 |
| line sample | int16 | see below — this is the one that is not generous |
| interpolation fraction | Q8 | matches the delay's fraction exactly, no second rounding |

**The line is int16 and the loop has no guard bits.** Unlike the SVF, which
runs three bits hot (`FM1_TPT_IN`), the comb recirculates a Q15 value. The
quantisation noise of each lap is amplified by the loop like any other signal:
at `g = 0.946` the half-LSB of each pass is multiplied by up to 18.5 near the
peaks, putting the comb's own noise floor around −65 dBFS when the line is
quiet, around **−76 dBFS**. It is acceptable today because the normalisation
of §1.6 keeps the peak at unity rather than 18.5×, so the *signal* is not
25 dB down relative to the line. **If the normalisation is ever removed, the
line needs guard bits in the same change.**

**Truncate toward zero inside the loop; round to nearest on the way out.** This
is not the same rule as FILTER.md §1.7 and the difference has been paid for
once already, in `fm1_tpt.h`:

- An **arithmetic right shift is a floor**. It biases every sample by half an
  LSB in one direction, and a feedback loop integrates that bias into a DC
  offset of `0.5/(1 − g)` LSB — 9.3 LSB at `g = 0.946` — which does not decay,
  because the loop is what sustains it. §7 gap 3 measures exactly this.
- **Round-to-nearest is not passive.** `|Q(v)|` can exceed `|v|`, so a loop at
  `g = 0.946` can be handed back more than it put in and half an LSB sustains
  for ever. This is what produced `fm1_tpt.h`'s limit cycle.
- **Truncation toward zero is passive and odd-symmetric**: `|Q(v)| ≤ |v|`
  unconditionally, and its bias is exactly zero. A lossy loop therefore reaches
  exact zero. `fm1_tpt_trunc24` is the branchless four-op form and the comb
  wants the Q15 equivalent.

---

## 2. Tuning

This is the hard part, it is where every comb implementation goes wrong, and it
has gone wrong here. It gets its own section because the arithmetic is the
specification: there is no "tune it by ear" fallback for a block whose pitch is
a reciprocal of an integer.

### 2.1 The problem in one line

```
    M = fs / f
```

and `fs/f` is almost never an integer. At 44.1 kHz, A440 wants **M = 100.2273**
samples. There are 100 samples and there are 101 samples, and the difference
between them is 17.3 cents.

### 2.2 What rounding alone costs, in cents

Tuning error from a delay-length error `ΔM`:

```
    cents = −1200·log₂( (M + ΔM) / M )  ≈  −1731·ΔM/M
```

Rounding to the nearest sample gives `|ΔM| ≤ 0.5`, so

```
    worst-case cents  =  1200·log₂(1 + 0.5/M)  ≈  866/M  =  866·f/fs
```

which at 44.1 kHz is the memorable form

> **worst-case rounding error ≈ f0 / 51 cents.**

| f0 | M | worst from ±0.5 | worst from a floor (1 sample) |
| ---: | ---: | ---: | ---: |
| 55 Hz | 801.82 | 1.08 ¢ | 2.16 ¢ |
| 110 Hz | 400.91 | 2.16 ¢ | 4.31 ¢ |
| 220 Hz | 200.45 | 4.31 ¢ | 8.62 ¢ |
| **440 Hz** | 100.23 | **8.62 ¢** | 17.19 ¢ |
| 880 Hz | 50.11 | 17.19 ¢ | 34.21 ¢ |
| 1760 Hz | 25.06 | 34.21 ¢ | 67.75 ¢ |
| 3520 Hz | 12.53 | 67.75 ¢ | 132.95 ¢ |
| 8000 Hz | 5.51 | 150.31 ¢ | 288.61 ¢ |

**The frequency above which rounding alone is audibly out of tune.** Against a
reference the ear resolves mistuning on a sustained tone at roughly 5 cents,
and a comb is always *against* a reference — the oscillator driving it. A comb
5 cents off A440 beats its reference at 1.3 Hz, which is not heard as "slightly
sharp" but as a slow wobble that was not there before.

```
    5 cents  at  f0 = 255 Hz
   10 cents  at  f0 = 510 Hz
   25 cents  at  f0 = 1276 Hz     (a quarter tone: now a wrong note)
```

> **Integer delay rounding is audibly out of tune above ≈250 Hz and is a wrong
> note above ≈1.3 kHz.** An integer comb is usable only as a bass resonator.
> This instrument tunes the comb from the played note across the whole
> keyboard, so **interpolation is not optional and is not an improvement — it
> is the difference between a tuned comb and an untuned one.**

A floor instead of a round doubles all of it and makes the error one-signed, so
every note is sharp by a different amount — which is worse than being out of
tune, because it is out of tune *inconsistently*.

### 2.3 Which interpolation, and what each one leaves

Computed in double precision for a comb at `M = 100 + d`, `g = 0.946`, 44.1 kHz.
"cents" is the position error of the *n*th peak; "gain" is that peak's height
relative to the in-tune case, which is the interpolator's per-lap loss
multiplied by the loop.

| interpolator | cost/sample | ¢ @ peak 1 | ¢ @ peak 10 (4.4 kHz) | ¢ @ peak 40 (17.6 kHz) | gain @ peak 10 | gain @ peak 20 |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| **none (truncate)** | 0 | **+8.6 … +15.5** | same | same | 0.00 dB | 0.00 dB |
| **linear** (today) | 1 mul, 1 add | ±0.001 | ±0.11 | +2.5 / −2.4 | **−5.34 dB** | **−12.70 dB** |
| **allpass, order 1** | 1 mul, 1 state | ±0.002 | −0.22 | **−4.9** | 0.00 dB | 0.00 dB |
| **Lagrange, order 3** | 4 mul, 3 add | ±0.000 | ±0.013 | +1.9 / −1.8 | −0.51 dB | −5.49 dB |

(Worst case over `d`; linear and Lagrange are exact at `d = 0.5` by symmetry
and worst near `d = 0.25` and `d = 0.75`, the allpass is worst at `d = 0.5`.)

Three conclusions, and the second is the one that is usually missed:

1. **Any interpolation fixes the tuning.** Linear puts the fundamental within
   a thousandth of a cent and the tenth peak within a tenth of a cent. The
   choice between linear, allpass and Lagrange is **not** a tuning decision at
   the fundamental. It only becomes one above about 10 kHz, where an order-1
   allpass drifts 5 cents — and 5 cents at 17 kHz is not a musical quantity.
2. **The interpolator's magnitude error is amplified by the loop.** Linear at
   `d = 0.5` loses only **0.43 dB** at 4.4 kHz in a single pass — the figure
   DELAY.md §1.5 correctly calls inaudible for a delay line. Inside a comb at
   `g = 0.946` that same 0.43 dB becomes **5.34 dB** at the peak, because the
   peak height is `(1−g)/(1−g·|H|)` and the sensitivity is `g/(1−g) ≈ 17.5`.
   **A comb magnifies its interpolator by the same factor it magnifies
   everything else.** This is why the comb cannot simply inherit the delay's
   "linear stays" conclusion: the delay pays the loss once per lap into a tail
   that is meant to darken, and the comb pays it into the thing it is tuned to.
3. **The loss changes with `d`, so it changes as the knob moves.** Between an
   integer delay and a half-integer one, the 10th peak moves by 5.34 dB and the
   20th by 12.70 dB. That is a timbre change tied to the *fractional part* of
   the delay, which from the player's side is a brightness that pulses once per
   whole sample as TUNE sweeps — §6.6, and claim C6.

**What this instrument requires.**

- **Linear is the floor, not the target.** It satisfies every tuning claim and
  fails claim C6 (brightness uniformity) above 2 kHz. It is what is implemented
  and it is a defensible shipping position *only while the loop has no damping*
  — because once §4's lowpass is in, the interpolator's error sits under
  damping that is already larger, exactly as DELAY.md §1.5 argues.
- **Lagrange order 3 is the upgrade**, at four multiplies, and it is the one to
  buy if C6 has to hold undamped: it reduces the 4.4 kHz swing from 5.34 dB to
  0.51 dB. A 256×4 Q15 coefficient table indexed by the Q8 fraction is the same
  shape as the tables this project already generates.
- **Allpass interpolation is not available here**, for the reason CHORUS.md
  §1.3 gives and one more. Its coefficient is a function of the delay, so every
  retune is a change of filter and the filter rings while it settles — and this
  comb is retuned **at block rate, 172 times a second**, from the voice pitch
  and from any modulation routed to TUNE. Flat magnitude bought with a
  transient on every block is not a saving on a block that retunes every block.

### 2.4 Integer arithmetic: what the cents budget actually spends

The engine has no float and no 64-bit divide, so the cents error has three
integer contributions and they must be accounted separately.

**(a) The delay representation.** Q8 gives `|ΔM| ≤ 1/512` if the conversion
rounds, so

```
    cents ≤ 1731/(512·M) = 3.38/M = 3.38·f0/fs
```

0.003 cents at 32 Hz, 0.03 at 440 Hz, **0.61 at 8 kHz**. Q8 is sufficient
across the whole range with two orders of magnitude of margin. The
representation is not the problem and never was.

**(b) The conversion `M = fs/f`.** The engine computes this as `2^32/inc`,
reusing the oscillator's phase increment so the control path needs no 64-bit
division. The whole part is a 32-bit divide; the fraction is a second one. This
is sound, and it is where §7 gap 1 lives: **the fractional divide overflows**.
The constraint is stated here as a requirement so that any reimplementation has
to meet it:

> The fractional part of `2^32/inc` must be computed without any intermediate
> exceeding 32 bits. `rem << 8` does not satisfy this: `rem < inc` and
> `inc = 2^32·f/fs ≈ 97391·f` at 44.1 kHz, so `rem` exceeds `2^24` for any
> tuning above **172 Hz** and the shift wraps.

The idiomatic integer answer is already in the codebase. `fm1_tpt_recip` does a
restoring bit-by-bit division for exactly this reason; the comb's fraction is
eight iterations of the same:

```
    r = rem; frac = 0;
    for (i = 7; i >= 0; i--) {
        r <<= 1;                        /* r < inc <= 2^31, so r < 2^32 */
        if (r >= inc) { r -= inc; frac |= 1u << i; }
    }
```

Eight compare-subtract-shift steps at block rate, no intermediate above 32
bits, and the result is exact to the last bit of Q8. Sixteen iterations give
Q16 if it is ever wanted. A tuning table of `fs/f` per semitone with
interpolation within the semitone — the shape `fm1_tpt_g` already uses — is the
other acceptable answer.

**(c) The ratio multiply.** `d = (d · ratio_q12) >> 12` floors, costing up to
one Q8 count, i.e. `3.38/M` cents. Small, and still a floor: **round it**.

### 2.5 The TUNE control must be exponential in delay, not linear

A control that is linear in **delay** is not linear in **pitch**, because pitch
is the reciprocal. A ratio span of `2048 … 8192` in Q12 is an octave either
way; a ratio span of `2048 … 6144` is an octave up and **a fifth down**, and
the cents per click differs by a factor of three between the ends.

```
    semitones = −12·log₂(ratio/4096)
```

| ratio | delay × | interval |
| ---: | ---: | --- |
| 2048 | 0.500 | **+12.00** semitones |
| 2896 | 0.707 | +6.00 |
| 4096 | 1.000 | 0 |
| 5793 | 1.414 | −6.00 |
| **8192** | 2.000 | **−12.00** semitones |

**Requirement.** TUNE spans ±12 semitones about a true unison detent, with
every click the same number of cents. With 128 positions over 2400 cents that
is **18.75 cents per click**, and the Q8 parameter the slot already carries
makes a fine click 0.073 cents. The integer realisation is a `2^(x/12)` table in
Q12 or better, interpolated within the step — the same arrangement as
`fm1_tpt_g`, for the same reason, generated by the same kind of script. A
straight-line ratio is not an approximation to this; it is a different control.

---

## 3. Expected behaviour

Every claim is a number and §5 says how to measure it. `f0` is the frequency
TUNE claims; `M = fs/f0`; `g` is the feedback.

### 3.1 Tuning

**Claim C1 (peak spacing).** With positive feedback, the *k*th peak of the comb
shall lie at `k·f0` within **±3 cents for k·f0 ≤ 2 kHz** and **±5 cents up to
16 kHz**, at every TUNE position from the bottom of the range to the top.

**Claim C2 (the fundamental tracks the note).** With TUNE at its centre detent,
the comb's lowest peak shall equal the voice's pitch within **±3 cents** at
every note the instrument can play. ±3 is chosen because the comb is always
sounding against its own excitation: 3 cents at 440 Hz is a 0.76 Hz beat, which
is at the edge of being heard as movement rather than as pitch.

**Claim C3 (the knob is exponential and monotonic).** Consecutive TUNE
positions shall move the lowest peak by **18.75 ± 2 cents**, in the same
direction, at every position. The range shall be **−1200 to +1200 cents**
within ±10 cents at the ends, and the centre position shall be **exactly
0 cents** — a detent that is not unison is not a detent.

**Claim C4 (the sign does not move the pitch).** Crossing the FEEDBACK centre
shall not change the lowest peak's frequency by more than ±3 cents. Satisfying
this requires halving `M` when `g < 0`; the alternative — declaring that
negative feedback is an octave down and labelling it — is acceptable **only if
the panel says so**, and is then claim C4′: the lowest peak with `g < 0` lies
at `f0/2` within ±3 cents.

### 3.2 Level and gain structure

**Claim G1 (peak gain is unity).** The gain at the first peak shall be
**0.00 ± 0.5 dB at every feedback setting**, positive and negative, by the
normalisation of §1.6. This is the claim that replaces the textbook
`1/(1 − |g|)`, and it is stated explicitly because the textbook version is the
natural thing to test and would fail a correct block.

**Claim G2 (the textbook relation still holds inside the loop).** With the
input normalisation defeated, the first-peak gain shall equal `1/(1 − |g|)`
within **±1.0 dB** up to `g = 0.95`. G1 and G2 are the same measurement with
and without one multiply, and running both is what proves that G1 is a
normalisation rather than a loss somewhere else.

**Claim G3 (no saturation inside the loop).** With a full-scale input at the
maximum feedback, **no sample written into the delay line may reach ±32767**,
for 60 seconds, at any tuning. `dsp/tests/test_comb.c` already asserts this at
half scale; the claim is at full scale.

**Claim G4 (rejection).** At the maximum feedback the gain **halfway between
two peaks** shall be `(1−|g|)/(1+|g|)` within ±1.0 dB — −31.1 dB at
`g = 0.946`. A comb whose troughs are shallower than this has lost feedback
somewhere; one whose troughs are deeper has something else in the loop.

### 3.3 Transparency

**Claim T1 (zero feedback is a wire).** At FEEDBACK centre (`g = 0`) the comb
shall be **bit-exact pass-through**: out equals in, sample for sample, for
every input. Not "within 0.1 dB" — identical integers.

**Claim T2 (zero mix is a wire).** At MIX 0 the slot shall be bit-exact
pass-through for **every** slot type, including while the comb's line still
contains a decaying signal.

**Claim T3 (the dry path does not quantise).** At any MIX, the dry contribution
shall be `in·(127−mix)/127` with **no DC bias** — the blend must round, not
floor and not truncate asymmetrically.

T1 and T2 are different claims and both are needed: T1 is about the resonator,
T2 about the slot wrapper, and the project has already shipped a slot whose
feedback silently reset to zero while the panel read 127.

### 3.4 Decay

**Claim D1 (T60 follows the formula).** The measured T60 shall equal
`−3·M·Ts/log₁₀|g|` within **±10 %** at every feedback setting up to the clamp,
at three tunings spanning the range.

**Claim D2 (it reaches zero).** After excitation is removed, the output shall
reach **exactly zero** within `10·T60` at every setting, and stay there. A
residual that stops decaying is a limit cycle or an accumulated DC offset and
is a failure however small it is — §1.7, and FILTER.md §4.5 for the same fault
one block upstream.

**Claim D3 (stability at the clamp).** At the maximum feedback, with 60 seconds
of full-scale saw and then 60 seconds of silence, the output shall not grow and
shall satisfy D2. This must hold **with the §4 damping filter in the loop as
well**, at every damping setting: adding a filter to a feedback loop can only
be assumed to reduce the loop gain if its own gain is bounded by 1, and a
resonant filter in a feedback loop is a different stability question from a
one-pole (§4.4).

### 3.5 Timbre

**Claim C5 (an undamped comb is flat).** With no damping in the loop and an
integer delay, every peak from the first to the last below 16 kHz shall have
the **same gain within 1.0 dB**. This is what "undamped" means and it is worth
asserting, because it is also what makes an undamped comb sound synthetic:
measured at `M = 100`, every peak out to the 40th at 17.6 kHz reads **1.000**.

**Claim C6 (brightness does not depend on the fractional delay).** Sweeping
TUNE across **one whole sample** of delay, the gain at the peak nearest 4 kHz
shall not change by more than **1.0 dB**, and the peak nearest 9 kHz by more
than **6.0 dB**. This is the claim that chooses the interpolator (§2.3) and it
is the only one linear interpolation fails: measured swings are **5.34 dB** and
**12.70 dB**.

When the §4 damping is engaged, C6 is measured **relative to the damped
response** at the same tuning — the point is the *change* with fractional
delay, not the absolute level.

### 3.6 The resonator

**Claim R1 (it tracks the note).** With P1 at its centre detent, the `SL_RESO`
peak shall sit at the **voice's pitch** within **±5 cents**, at every note. The
offset is ±24 semitones and must be exact at the ends and monotonic throughout,
with no position repeating its neighbour.

**Claim R2 (peak gain).** The `SL_RESO` output's peak gain shall be **0.00 dB
± 1.0 dB at every RES setting** — the normalised `k·v1` tap, FILTER.md B2. The
raw `v1` tap has a peak gain of exactly `Q`, which makes RES a **35 dB volume
control** and guarantees saturation in the slot that follows.

**Claim R3 (decay).** `SL_RESO`'s T60 shall equal `2.199·Q/f0` within ±15 %,
which makes RES and FEEDBACK comparable in seconds (§1.2).

**Claim R4 (it is one mode).** One octave above the centre the response shall
be at least 10 dB down at RES ≥ 64, and shall fall monotonically above that.
This is the claim that separates the resonator from the comb: a block that has
a second peak at `2·f0` is a comb that got into the wrong slot.

---

## 4. Damping in the loop, and what it does to tuning

### 4.1 Why the loop needs a filter at all

Claim C5 states it: an undamped comb's 40th peak is exactly as loud as its
first, and every peak decays at the same rate. Nothing physical does that. A
string, a tube and a plate all lose their high partials first, which is what
makes a decaying note sound like it is *travelling* rather than fading.

The filter goes **in the loop, not on the output** — DELAY.md §1.2 owns this
argument and it is identical here. On the output, one filter is applied once;
in the loop it is applied once per lap, so the top end is removed
progressively, and that progression is the sound.

Adding a filter `D(z)` to the loop makes the whole thing

```
    H(z) = a / (1 − g·D(z)·z^(−M))
```

and the peak heights become `(1−|g|)/(1 − |g|·|D(ω_k)|)`, decaying with
per-peak T60

```
    T60(k) = −3·M·Ts / log₁₀( |g| · |D(ω_k)| )
```

A one-pole at `a = 0.5` (fc 4.9 kHz) is `|D| = 0.82` at 4.4 kHz and `0.39` at
17.6 kHz, so the 8th peak decays **4.5×** faster than the first and the 32nd
**10×** faster. That is the whole of the physical behaviour, from one pole.

### 4.2 A filter in the loop flattens the tuning

**A lowpass has phase delay, and phase delay adds to the delay line.** The
comb's effective delay is no longer `M` but

```
    D_eff(ω) = M + τ(ω)       τ(ω) = −arg D(ω) / ω
```

and the pitch falls accordingly. For a one-pole `y = (1−a)x + a·y[n−1]` the
phase delay at low frequency is `a/(1−a)` samples:

| `a` | fc | τ at 441 Hz | **cents flat at M = 100** | τ at 4.4 kHz |
| ---: | ---: | ---: | ---: | ---: |
| 0.10 | 16161 Hz | 0.111 | −1.92 | 0.102 |
| 0.25 | 9730 Hz | 0.333 | −5.75 | 0.290 |
| **0.50** | 4865 Hz | **0.996** | **−17.16** | 0.730 |
| 0.70 | 2503 Hz | 2.305 | −39.45 | 1.208 |
| 0.90 | 740 Hz | 8.067 | **−134.31** | 1.744 |

> **An uncompensated damping knob is a tuning knob.** At a = 0.9 the comb is
> **134 cents flat** — well over a semitone — and the player turned a control
> labelled TONE. At `M = 20` (2.2 kHz) the same filter is **278 cents**, a
> whole tone and a third, because the error is `τ/M` and `M` shrinks as the
> comb tunes up while `τ` does not shrink nearly as fast.

**The compensation.** Shorten the line by the loop filter's phase delay:

```
    M_line = M_target − τ(ω0)
```

evaluated at the comb's own fundamental, not at DC, and recomputed whenever
either TUNE or the damping moves — they are not independent and a setter that
changes one without re-deriving the line is the comb's version of FILTER.md's
"every setter must end in the solve".

**The residual is inharmonicity, and it is bounded and wanted.** `τ(ω)` falls
with frequency, so once the fundamental is compensated the upper peaks sit
slightly **sharp** of exact harmonics. Measured at `M = 100`, `a = 0.5`:

| peak | cents above `n·f1` | loop magnitude |
| ---: | ---: | ---: |
| 2 | +0.19 | 0.985 |
| 4 | +0.92 | 0.944 |
| 8 | +3.23 | 0.820 |
| 16 | +8.13 | 0.594 |
| 32 | +14.07 | 0.387 |

A real string is stretched in exactly this direction, by a similar amount, for
an unrelated reason. **Specify the fundamental and let the stretch happen**:
C1's ±5 cents to 16 kHz is set wide enough to permit it and tight enough to
catch a filter that has not been compensated at all.

### 4.3 The one filter whose compensation is exact

The two-point average — Karplus and Strong's loop filter —

```
    D(z) = (1 + z^(−1)) / 2
```

has phase delay **exactly 0.5 samples at every frequency**. Measured: 0.5000 at
441 Hz and 0.5000 at 4.4 kHz. Its magnitude is `|cos(ω/2)|`, which is a
6 dB/oct lowpass cornered at Nyquist — gentle, and the right shape.

So the compensation is the constant `M_line = M_target − 0.5`, exact at every
tuning and every frequency, and the comb stays perfectly harmonic. It costs one
add and one shift. **If a fixed damping is ever wanted, this is the one to
use**, and `M − 0.5` is not an approximation but the correct tuning — the
8.6 cents it would cost at 441 Hz if omitted is the classic Karplus–Strong
tuning error (Jaffe & Smith, 1983, where the fix is an allpass in the loop for
the *variable* case).

### 4.4 What damping does to stability

The loop gain becomes `|g·D(ω)|`. For a lowpass, `|D| ≤ 1` everywhere, so
damping can only shrink the pole radius and the §1.4 stability argument is
unchanged. **This is only true for filters whose magnitude is bounded by 1.**

- A **resonant** filter in the loop has `|D| > 1` at its corner, so `|g| < 1`
  no longer guarantees stability: the clamp has to be on `|g|·max|D|`.
- A **high-pass** in the loop (the DC blocker a long comb wants, DELAY.md §2.7)
  has `|D| → 1` at high frequency and is safe, but it adds *negative* phase
  delay at low frequency, sharpening the tuning of a low-tuned comb — the same
  arithmetic, the other way.
- A **tone control that can boost** is not permitted in a feedback loop without
  re-deriving the clamp, and this is the form the next feature request takes.

Claim D3 requires D2 to hold at the maximum feedback **with damping engaged, at
every damping setting**, precisely so this is tested rather than assumed.

---

## 5. The acceptance test

### 5.1 Why a saw is the perfect excitation for a comb

A comb's response is a series of peaks and notches at exact multiples of
`1/M`. An ideal sawtooth has energy at **every** harmonic of its fundamental,
at the exactly known amplitude `1/n`.

Put those together and one pass measures the whole block against a reference
that is known rather than estimated:

- **Tune the comb to the saw's fundamental** and every harmonic lands on a
  peak. The ratio of each output harmonic to `1/n` **is** the comb's peak gain
  at that frequency — forty-five peaks in one 440 Hz pass, three hundred and
  sixty in one 55 Hz pass. No sweeping, no windowing, no reference recording.
- **Tune the comb an octave up** and the harmonics alternate: even harmonics
  land on peaks, odd ones land in the troughs between them. One pass gives the
  peak heights and the notch depths **interleaved**, at the same frequencies,
  in the same measurement, so the peak-to-trough ratio of claim G4 has no
  calibration between its two halves.
- **Detune by a fraction of a peak spacing** and the harmonics walk across the
  response. The gain of harmonic 1 as a function of TUNE traces out the
  resonance curve directly, and the position of its maximum **is** the comb's
  tuning — which turns a cents measurement into a peak-finding problem on a
  curve whose width is known in advance (`f0/Q`, 7.8 Hz or 31 cents at
  `g = 0.946`).

This is the one block where the house measurement standard is not merely
convenient but exactly matched to the structure: the excitation's spectrum and
the block's response are the same comb.

The excitation rules of README.md and FILTER.md §3.1 apply without change and
are not restated: additive and band-limited, a whole number of periods in the
window, two passes discarded, and **the probe self-checks against a
pass-through before it reports anything**. `dsp/host/saw_probe.cc` is the
harness; `dsp/host/comb_peaks.cc` is the existing single-tone probe for the
feedback-sign question of §1.3 and is where the tuning sweep belongs.

### 5.2 Drive level

One level, and it is a **quiet** one: **amplitude 2048 (0.0625 FS)**.

The normalisation of §1.6 holds the peak gain at unity, so a quiet drive is not
needed to avoid clipping the *output* — it is needed because the loop saturates
**internally** (G3) and because the comb's own quantisation floor is
`1/(1−g)` × half an LSB (§1.7). At amplitude 2048 and `g = 0.946`:

- the recirculating value stays below 1/8 of full scale at the peak, leaving
  at least 18 dB of margin for the loop's own resonance before
  `fm1_q31_to_q15_sat` takes any part in the answer;
- the smallest harmonic read — the 40th of a 440 Hz saw, which goes in at
  2048/40 = **51 LSB, −56 dBFS** — still sits about **20 dB** above the loop's
  own noise floor (§1.7).

Twenty decibels is margin for a ±0.5 dB claim and is **not** margin for a deep
trough. That is what forces the second level: run **every** test again at
amplitude 16384 and require the peak gains to agree within **0.5 dB** — they
must, because the block is linear, and any disagreement is the loop saturating
and voids every other number in the run — then read **G4's trough depths at the
loud level only**. Below −70 dB relative to the input, a reading is the line's
quantisation and not the comb; discard it rather than compare it to a
tolerance. This is the same trap FILTER.md §3.2 documents and the same remedy.

Report the peak value seen in the delay line alongside every result. If it
reaches ±32767 the measurement is void and must say so.

### 5.3 The tests

Every test runs the full TUNE knob (0…127, step 1; step 4 for the fast run) and
the full FEEDBACK knob where stated, and **fails on any single position**.

| # | Claim | Procedure | Pass |
| --- | --- | --- | --- |
| **A1** | C1 peak spacing | 55 Hz additive saw, comb tuned to 55 Hz, FB 100. For each harmonic *n* below 16 kHz, locate the local maximum of output/input by fitting a parabola in dB to the three bins around `n·f0` | every peak within **±3 ¢** below 2 kHz, **±5 ¢** to 16 kHz |
| **A2** | C2 unison detent | 10 notes from 32 Hz to 2 kHz. Feed a saw at the note; sweep TUNE in Q8 steps across ±50 ¢; the harmonic-1 gain's maximum locates the comb | peak within **±3 ¢** of the note at every note |
| **A3** | C1/C2 arbitration | impulse into the comb at FB 100, autocorrelate 2 s of the ring, parabolic-interpolate the first maximum to get `M` to ±0.01 sample | agrees with A1/A2 within 1 ¢ — if it does not, the saw measurement is wrong, not the comb |
| **A4** | C3 knob law | A2 at every TUNE position, successive differences | **18.75 ± 2 ¢** per step; no flat pair; ends **±1200 ± 10 ¢**; centre **0 ¢ exactly** |
| **A5** | C4 sign | A2 at FB 127 and at FB 0 (i.e. `g = ±0.946`) | lowest peak within **±3 ¢** (or `f0/2 ± 3 ¢` if C4′ is adopted — whichever, it must be declared) |
| **A6** | G1 peak gain | A1's harmonic-1 reading, FEEDBACK 0…127 step 1 | **0.00 ± 0.5 dB** at every setting, both signs |
| **A7** | G2 textbook check | A6 with the input normalisation defeated | `1/(1−\|g\|)` within **±1.0 dB** to `g = 0.95` |
| **A8** | G4 rejection | comb tuned to **2·f0**; read the odd harmonics, which fall in the troughs | `(1−\|g\|)/(1+\|g\|)` within **±1.0 dB**; −31.1 dB at FB 127 |
| **A9** | C5 flatness | A1 at an **integer** `M`, undamped | every peak below 16 kHz within **1.0 dB** of the first |
| **A10** | C6 brightness | A1 at `M = M₀ + d` for `d = 0, 1/8 … 7/8`, undamped | swing at the peak nearest 4 kHz **≤ 1.0 dB**, nearest 9 kHz **≤ 6.0 dB** |
| **A11** | T1 transparency | FEEDBACK centre, 10 s of saw, **compare integers** | **bit-exact**, zero mismatches |
| **A12** | T2/T3 mix | MIX 0 bit-exact; then MIX 1…126 with FB 0, mean of `out − in` | MIX 0 exact; mean error **0.000 ± 0.01 LSB** at every MIX |
| **A13** | D1 decay | excite on resonance to steady state, release, record the peak magnitude per lap, fit a line in dB over the first 40 dB | T60 within **±10 %** of `−3M·Ts/log₁₀\|g\|`, at FB ∈ {40, 80, 100, 127} and M ∈ {2046, 400, 100, 20} |
| **A14** | D2 silence | A13 continued to `10·T60`, then 10 s more | output **exactly 0**, and 0 for the whole final 10 s |
| **A15** | D3 stability | FB 127, 60 s full-scale saw, then 60 s silence; repeat at every damping setting | line peak never reaches ±32767; A14 passes; no growth |
| **A16** | §4.2 damping tuning | A2 at every damping setting | lowest peak moves by **≤ 5 ¢** across the whole damping range |
| **A17** | R1 reso tracking | A2's procedure on `SL_RESO`, P1 centre, 10 notes | peak within **±5 ¢** of the note |
| **A18** | R2 reso gain | fine sweep near the centre, RES ∈ {0, 64, 127}, quiet drive | **0.00 ± 1.0 dB** at every RES |
| **A19** | R3 reso decay | A13's method on `SL_RESO` | `2.199·Q/f0` within **±15 %** |
| **A20** | R4 one mode | A1's harmonics with `SL_RESO` tuned to `f0`, RES 64 | ≥ 10 dB down at `2·f0`, monotonic above |

A1, A6, A11 and A13 are the fast regression — one 440 Hz pass each, four
settings — and belong on a commit hook. The rest is the full run.

**Every tolerance in this table is an assertion that fails the build**, at the
number printed here and not at a rounder one (README.md, "a specification that
is not enforced is a wish"). Seven of these tests fail against the code as it
stands — A1, A2, A4, A5, A10 and A14, per §7 (A17 was the seventh and is now
green: §7 gap 4 is closed) — and they are to be
**written failing and left failing** until the gaps are closed. A tolerance
widened to make A1 green would have to reach ±171 cents, which is the whole
argument for not widening it.

---

## 6. Known failure modes

Each is written as **the symptom a player reports**, because that is the form
the bug arrives in and the spec has to connect the two ends.

### 6.1 "It is out of tune in the top octave"

> *"It is fine on the low notes. Somewhere around the middle it starts to
> sound wrong, and up the top it is just a different note from the one I'm
> playing — and it isn't even consistently wrong, some notes are fine."*

The canonical comb fault, in any of three forms:

- **No interpolation at all.** `M` rounds to an integer, the error is
  `866·f0/fs` cents, and §2.2's table says that is 8.6 cents at A440 and 150
  at 8 kHz. Low notes are fine because `M` is large and half a sample is a
  small fraction of it.
- **Interpolation whose fraction is wrong.** Worse than no interpolation,
  because it is sporadic: adjacent notes get unrelated errors, so the comb is
  not flat or sharp, it is *random*, and no amount of retuning the oscillator
  fixes it. This is §7 gap 1, live in the code today.
- **A floor in the conversion.** Every note sharp, by a different amount,
  growing with pitch.

**Test:** A1, A2 and A4, at **every** knob position and across at least four
octaves. The "some notes are fine" is the diagnostic: a fault that is
monotonic in pitch is a scaling error, and one that is not is an arithmetic
overflow or a truncation interacting with the note spacing.

### 6.2 "It rings for ever" / "it runs away"

> *"I turned the feedback up and now it won't stop. It is still there under the
> next note."* — or — *"it gets louder and louder until it just roars."*

Four distinct mechanisms, three of which are not `|g| ≥ 1`:

- **`|g| ≥ 1`.** The poles are on or outside the unit circle. Unbounded. The
  clamp must be on the **magnitude** and strictly below 1 — `fm1_comb.h` clamps
  at ±31000 (0.946), which is correct.
- **A loop filter with gain.** `|g| < 1` but `|g·D(ω)| ≥ 1` somewhere (§4.4).
  This arrives as a feature request — "make the damping a tone control that can
  boost" — and it is the one that gets shipped.
- **An accumulated DC offset.** The loop has no DC blocker, so a half-LSB
  rounding bias per lap integrates to `0.5/(1−g)` LSB and **stops decaying**.
  The comb then never reaches silence and never will. This is §7 gap 3 and it
  is measured.
- **A limit cycle.** Round-to-nearest in the loop is not passive (§1.7), so
  half an LSB can sustain itself indefinitely at high feedback. This is
  FILTER.md §4.5, one block upstream, already paid for.

The last two are quiet, which is why they ship: they are a few LSB. They become
audible as a whistle or a thump when two slots do it at once, or through the
DRIVE stage that follows.

**Test:** A14 and A15. The requirement is **exactly zero**, not "small". A
residual that does not decay is a different system from one that decays slowly,
and only the exact-zero test distinguishes them.

### 6.3 "The tuning jumps instead of gliding"

> *"A slow LFO on the comb tune steps instead of sweeping, like a sequencer. On
> the low notes it is smooth and up high it is a staircase."*

The delay length is changing in **whole samples**. With an integer line the
pitch can only take the values `fs/M` for integer `M`, which are `866/M` cents
apart — 1 cent apart at 32 Hz and **150 cents apart at 8 kHz**. A smooth LFO
therefore produces a smooth sweep at the bottom of the range and a chromatic
staircase at the top, which is the same fault as 6.1 wearing a different
symptom.

It also appears with interpolation present, if the **control** quantises: a
7-bit knob with a straight ratio map gives 26.8 cents per click at one end
(§7 gap 2), and 27 cents is a visible step on a glide.

**Test:** A4. Require every step to move the peak, and to move it by the same
amount. A table-value test is not enough — the ratio table can be monotonic
while the pitch it produces is not evenly spaced.

### 6.4 "It gets quieter and shorter as I tune it up"

> *"The resonance is huge on the low notes and barely there up top."*

Mostly **correct behaviour that has not been written down**, and partly not:

- **T60 is proportional to `M`** (§1.2). The same feedback is 282 ms at 441 Hz
  and 28 ms at 4.4 kHz, because the loop is traversed ten times as often. Ten
  times shorter reads as "quieter" on a struck source even though the peak gain
  is identical.
- **Fewer recirculations also means less resonant build-up** on a transient
  input: a short line reaches steady state in a few milliseconds, so there is
  less of a swell to hear.
- **But a line that has run out of buffer is a fault.** The clamp at the long
  end (2046 samples here) stops the tuning dead, and below that frequency TUNE
  does nothing at all — the dead-knob-top fault of FILTER.md §4.2, at the other
  end of the knob.

**Test:** A13 across four tunings spanning the range, and A4 at the extremes of
TUNE on the lowest note the instrument plays. If T60 tracks `M` and the knob
still moves the peak, the behaviour is the specification; if the knob stops
moving, it is gap 6.

### 6.5 "It thins out the sound" / "the comb makes everything quieter"

> *"Turning the feedback up doesn't add resonance, it takes everything away."*

The input normalisation of §1.6 doing exactly what it is for. At maximum
feedback everything that is not a harmonic of the tuning is **31 dB down**
(claim G4), so on a source whose pitch does not match the comb — a noise
transient, a detuned second voice, anything percussive — the comb is a
band-reject filter with 31 dB of rejection and one narrow passband.

This is a design decision and the right one (§1.6), but it must be in the spec,
because the alternative reading is "the comb has a level bug" and the
"fix" — removing the normalisation — reintroduces internal saturation at every
setting above FEEDBACK 60.

**Test:** A6 and A8 together. A6 proves the on-resonance level is intact; A8
proves the off-resonance loss is the designed `(1−g)/(1+g)` and not something
else. Either alone is consistent with a real fault.

### 6.6 "It gets duller and brighter as I sweep the tune"

> *"Sweeping the comb slowly, the tone pulses — bright, dull, bright — several
> times across the knob. It is not the pitch, the pitch is fine."*

The interpolator's magnitude error, and the pulse rate is once per **whole
sample** of delay crossed (§2.3, CHORUS.md §1.3 for the modulated case). Linear
interpolation is transparent at `d = 0` and worst at `d = 0.5`, and the loop
multiplies that by `g/(1−g) ≈ 17.5`: the 10th peak swings **5.34 dB** and the
20th **12.70 dB** between an integer and a half-integer delay.

The pitch is genuinely fine, which is what makes the report confusing — linear
interpolation's *tuning* error is a thousandth of a cent at the fundamental.
**It is a timbre fault produced by a tuning mechanism**, and that is why it
gets its own claim (C6) rather than being folded into the tuning tests.

**Test:** A10. Sweep `d` across one whole sample and measure the swing at a
fixed frequency. The fault is invisible to any test that measures at integer
delays only — which is every test anyone writes first.

### 6.7 "It clicks when I change the pitch"

> *"Every time the LFO moves the comb tune I get a tick. On a glide it is a
> whole sequence of them."*

The read pointer is moving discontinuously. Writing a new `delay_q8` jumps the
read position by the whole change, and the signal at the old position and the
new one are unrelated — a step discontinuity straight into the loop, which then
recirculates it for `T60`.

Three correct answers, in order of cost:

- **Slew the delay** at the sample rate, so the pointer moves smoothly and the
  discontinuity becomes a Doppler pitch bend instead (CHORUS.md §1.4 — delay
  modulation *is* pitch modulation, and that is the wanted behaviour on a
  resonator being swept).
- **Crossfade between two read positions** when the change is large, as the
  shimmer's two-tap shifter does (DELAY.md §1.6).
- **Only retune at zero crossings of the line**, which is cheap and only works
  for small changes.

Doing nothing is also a defensible position for a control that is only moved by
hand — but not for one that is in the modulation matrix, which this one is, and
which is re-derived at block rate (172 Hz) from the voice pitch, the glide, and
anything routed to TUNE.

**Test:** not in §5, and that is a gap in the acceptance tests rather than in
the block. The measurement is: modulate TUNE with a 1 Hz ramp across the whole
range, high-pass the output above 2 kHz, and require no sample-to-sample
difference exceeding 4× the local RMS.

### 6.8 "The resonator is in the wrong key"

> *"It tracks the keyboard but it is not on the note — it is always the same
> interval off, in every octave."*

A constant interval in every octave is a **constant offset in the pitch unit**,
and it is almost always a unit or table mismatch rather than a tuning error:
a filter tuning table whose index is a knob position rather than a MIDI note,
a `>> 7` that floors 1/128-semitone pitch to a semitone, or an offset applied
in semitones to a value held in 1/128ths.

This project has shipped two of the three. The third was §7 gap 4, now closed:
`SL_RESO` was **exactly 8.00 semitones sharp** at every note, because the SVF's
tuning table is offset by 8 semitones for the cutoff knob's benefit and the
slot fed it a raw MIDI pitch. It goes through `fm1_tpt_set_note` now, which is
the entry point that owns the offset.

**Test:** A17. Measure the peak against the note in **cents**, at several
octaves. A constant cents error across octaves identifies the class
immediately; a constant *hertz* error is a different bug.

---

## 7. Current implementation: known gaps

Measured 2026-10-27 against `dsp/engine/fm1_slot.h`, `fm1_comb.h` and
`fm1_tpt.h` at 44.1 kHz, with a host probe following §5. **These are recorded,
not fixed.**

**What already holds.** The comb is **bit-exact pass-through at FEEDBACK
centre** (T1 passes, zero mismatches over 20,000 samples) and the slot is
bit-exact at MIX 0 (T2 passes), with zero mean error at intermediate MIX (T3
passes). Peak gain is **1.000 at every feedback setting**, positive and
negative (G1 passes), and off-resonance rejection is **0.028 = −31.1 dB** at
FB 127, exactly `(1−g)/(1+g)` (G4 passes). The feedback clamp is on the
magnitude and strictly below unity. The sign behaviour of §1.3 is exactly as
`comb_peaks.cc` claims. With an integer delay, **every peak out to the 40th at
17.6 kHz reads 1.000** (C5 passes). The Q8 delay representation is more than
adequate (§2.4a). `fm1_slot_set_key`'s ratio arithmetic and `SL_RESO`'s offset
arithmetic are both **symmetric about the centre** — the floored-negative-shift
the project fixed once has not come back *in those two places*.

It has come back somewhere else.

| # | Gap | Measured | Claim |
| --- | --- | --- | --- |
| 1 | **`fm1_comb_set_from_inc`'s fractional divide overflows 32 bits, so the comb has no usable interpolation above ~190 Hz.** `frac = (rem << 8) / inc` with `rem < inc`. The header states the invariant "inc is at most a few million at audio rates, so `rem << 8` cannot overflow" — but `inc = 2^32·f/fs ≈ 97391·f`, so `inc` passes `2^24` at **172 Hz** and `rem << 8` wraps. The computed fraction is `true_frac − q·M` for `q = ⌊rem·256/2^32⌋`, i.e. the conversion **discards up to one whole sample of delay**, always downward, so the comb runs **sharp** by up to `1731/M` cents. This is the floored/truncated-arithmetic class the project has fixed twice, recurring in the one place where the result is a wrong pitch. §2.4(b) gives the restoring-division fix, integer-only, eight iterations, no intermediate above 32 bits. | worst **−171.1 ¢ at 4435 Hz**; −90.2 ¢ at 4186 Hz; −76.1 ¢ at 2637 Hz; −20.4 ¢ at 605 Hz; first error past 5 ¢ at **187.7 Hz**. By octave, quarter-tones worse than 5 ¢: note 24 **0/48**, note 48 **3/48**, note 60 **27/48**, note 84 **41/48**, note 96 **44/48** | **C1, C2 / A1–A3** |
| 2 | **TUNE is linear in delay, so it is an octave up and a fifth down, with three times the resolution at one end.** `ratio_q12 = 4096 + d8/8` spans **2048…6112**, not 2048…8192. The header comment says "an octave either way". | P1 0 → **+1200 ¢**; P1 127 → **−692.9 ¢** (a fifth, not an octave). Cents per click: **26.84** at P1 0, 13.47 at centre, **9.09** at P1 127 | **C3 / A4** |
| 3 | **Floored shifts in the feedback path accumulate DC that never decays.** Three arithmetic right shifts sit in the loop — the interpolator's `>> 8` and both `>> Q15_BITS` — and each biases by half an LSB downward. The loop integrates it to `≈ 1/(1−g)` LSB. With the input removed the comb **parks on a DC offset and stops decaying**, so D1 and D2 both fail at the top of the knob and the measured T60 is undefined there. Negative feedback is immune (the sign alternates each lap), which is itself the proof of the mechanism. Fix per §1.7: truncate toward zero in the loop, round to nearest on the output. | steady-state DC at `g = 0.946` **−18.5 LSB**, at 0.855 −6.7, at 0.732 −3.5, at 0.488 −1.7. Ten seconds after the input stops, `g = 0.946`: **mean −8.82 LSB, peak 18 LSB, not decaying**; at 0.855 −2.94; at `g = −0.946` **0.000** | **D2 / A14**, §1.7 |
| 4 | ~~**`SL_RESO` is exactly 8.00 semitones sharp at every note.**~~ **CLOSED.** `fm1_tpt_set_pitch` takes a **cutoff knob position**, and `gen_tpt_table.py` offsets that table by `CUT_OFFSET = 8` semitones so a fully open filter clears the audio band (FILTER.md §2.5); the slot was passing it the voice's raw MIDI pitch. The two domains now have two entry points — `fm1_tpt_set_pitch` (knob position) and `fm1_tpt_set_note` (true MIDI pitch, which applies the offset once) — so a caller has to say which unit it is in rather than be assumed to know. A17 is implemented in `dsp/tests/test_mix.cc` and was written failing first. | was **+800.5 ¢** at every note; now **0.0 ¢** at all ten notes 36…90, tolerance ±5 ¢ | **R1 / A17** |
| 5 | **`SL_RESO` takes the raw `v1` tap, so RES is a 35 dB volume control.** `fm1_slot_tick` reads `o.bp`, whose peak gain is exactly `Q`. `fm1_tpt_tick_bpn` — the normalised `k·v1` tap with unity peak gain at every `k` — already exists and has one caller, which is not this one. FILTER.md gap 4 is the same fault in `F_BP`; this is its second instance. | peak gain **−3.01 dB at RES 0**, +2.9 at RES 64, **+32.06 dB at RES 127** | **R2 / A18** |
| 6 | **The delay line clamps at 2046 samples, so TUNE dies in the bottom octave.** `FM1_COMB_LEN = 2048` gives a lowest tuning of **21.55 Hz**, which is enough for the fundamental — but TUNE asks for a *longer* delay below centre, so the clamp bites while the knob still has travel. At P1 127 the comb stops tuning below note 24. | note 24 (32.7 Hz) asks M = 2012 and gets it; note 21 asks **2393** and gets **2046**; note 12 asks **4024** and gets **2046** | **C3 / A4**, §6.4 |
| 7 | **No damping in the loop, at all.** There is no loop filter and no control for one, so §4 is entirely unimplemented and the comb's 40th peak at 17.6 kHz is exactly as loud and exactly as long as its first. C5 passes and the result sounds synthetic for precisely that reason. The accidental damping that *is* present is the interpolator's, which is the wrong shape and varies with the fractional delay (gap 8). The two-point average of §4.3 costs one add and one shift and makes the tuning compensation an exact constant. | every peak 1…40 reads **1.000** at integer `M` | §4 |
| 8 | **Brightness swings with the fractional delay.** Linear interpolation, amplified by the loop. C6 fails above 2 kHz. It is not a defect in the interpolator, it is the absence of gap 7's damping to hide it behind: with a loop filter in place, DELAY.md §1.5's "linear stays" argument applies here too. Fix gap 7 first and re-measure before spending four multiplies on Lagrange. | sweeping `d` 0→1 at `M ≈ 100`: peak 10 (4.4 kHz) swings **5.34 dB**, peak 20 (8.8 kHz) **12.70 dB**, peak 5 1.69 dB, peak 1 0.08 dB | **C6 / A10** |
| 9 | **No retune smoothing.** `delay_q8` is written directly at block rate (172 Hz) from `ApplyPitch`, which runs on note-on, on glide, on any modulation routed to slot P1, and on a TUNE knob move. The read pointer jumps and the discontinuity recirculates for `T60`. §6.7's three fixes are all unimplemented. | not measured; no acceptance test exists for it either | §6.7 |
| 10 | **Crossing the FEEDBACK centre drops the comb an octave** and nothing says so. `fm1_slot_set_p2` maps P2 bipolar about 64, and the negative half peaks at `fs/2M` (§1.3). TUNE goes on claiming the note. Also two dead positions at the bottom: P2 = 0 and P2 = 1 both give **−31000**, because `(0−64)·31000/63 = −31492` clamps. | at M = 100: FB 127 peaks at 441 Hz (gain 0.999, and 0.028 at 220.5 Hz); FB 0 peaks at **220.5 Hz** (gain 0.999, and 0.028 at 441 Hz) | **C4 / A5** |
| 11 | **The MIX blend runs an integer division per sample.** `(in·(127−mix) + wet·mix) / 127`, in the sample loop, twice per voice. The target has no divide instruction, so this is a runtime call. It also truncates toward zero rather than rounding — harmless for DC (the bias is odd-symmetric) but it is not the rounding T3 asks for. A `·mix·258 >> 15` reciprocal multiply is exact enough and is the shape the rest of the engine uses. | not priced; `dsp/target/probe_fx.cc` is where it would be | §3.3, cost |
| 12 | **The comb buffer is 4 KB per slot regardless of slot type.** `fm1_comb_t` is embedded in `fm1_slot_t`, so a DRIVE or FOLD slot carries a 2048-sample delay line it never reads. Three voices × two slots = **24 KB** of `.pool`, of which up to 24 KB is unused depending on patch. | 2048 × int16 × 6 = 24,576 bytes | — |

**The three that change what a player hears**, in order: gap 1 makes the comb a
different note from the one being played over most of the keyboard; gap 4 made
the resonator a minor sixth sharp of the note it advertises tracking (closed);
gap 3
means the comb never reaches silence at the top of its feedback knob. Gaps 1
and 4 are both the same underlying mistake — **a tuning path that does
arithmetic the unit cannot carry** — which is the third and fourth instance of
it in this instrument, and the reason this document leads with §2 instead of
burying the interpolation question in the algorithm section.

Gap 2 should be fixed in the same change as gap 1, because both are in
`fm1_comb_set_from_inc`'s caller chain and because fixing the fraction without
fixing the ratio law leaves a correctly-interpolated comb on an unevenly-spaced
knob. Gap 7 should be settled before gap 8, because damping changes what the
interpolator claim even measures.

---

## 8. Index of claims

| Claim | What it says | Test |
| --- | --- | --- |
| C1 | peaks at `k·f0`, ±3 ¢ to 2 kHz, ±5 ¢ to 16 kHz | A1, A3 |
| C2 | the fundamental equals the note, ±3 ¢ | A2 |
| C3 | 18.75 ± 2 ¢ per click, ±1200 ¢ range, exact centre | A4 |
| C4 | the feedback sign does not move the pitch | A5 |
| C5 | an undamped comb is flat to 16 kHz, within 1 dB | A9 |
| C6 | brightness does not depend on the fractional delay | A10 |
| G1 | peak gain 0.00 ± 0.5 dB at every feedback | A6 |
| G2 | without normalisation, `1/(1−\|g\|)` ± 1 dB | A7 |
| G3 | no saturation inside the loop at full scale | A15 |
| G4 | trough depth `(1−\|g\|)/(1+\|g\|)` ± 1 dB | A8 |
| T1 | zero feedback is bit-exact pass-through | A11 |
| T2 | zero mix is bit-exact pass-through | A12 |
| T3 | the mix blend has no DC bias | A12 |
| D1 | `T60 = −3·M·Ts/log₁₀\|g\|` ± 10 % | A13 |
| D2 | it reaches exactly zero within `10·T60` | A14 |
| D3 | stable at the clamp, with damping, at every setting | A15 |
| R1 | the resonator tracks the note, ±5 ¢ | A17 |
| R2 | the resonator's peak gain is 0.00 ± 1.0 dB | A18 |
| R3 | `T60 = 2.199·Q/f0` ± 15 % | A19 |
| R4 | the resonator has one mode | A20 |

## Licence and sources

`dsp/` is MIT and stays GPL-free (`docs/LICENSE_REGISTER.md`). Everything in
this document comes from published literature and from measurements of this
project's own code:

- **Karplus and Strong**, *"Digital Synthesis of Plucked-String and Drum
  Timbres"* (1983) — the feedback comb with a two-point averaging loop filter.
- **Jaffe and Smith**, *"Extensions of the Karplus-Strong Plucked-String
  Algorithm"* (1983) — the loop filter's half-sample phase delay, the tuning
  compensation, and the allpass for the variable case.
- **Laakso, Välimäki, Karjalainen and Laine**, *"Splitting the Unit Delay"*
  (1996) — the fractional-delay interpolator magnitude and phase-delay
  responses tabulated in §2.3. DELAY.md §1.5 cites the same source.
- **Smith**, *Physical Audio Signal Processing* — comb and allpass structures,
  pole and zero placement.
- **Dattorro**, *"Effect Design"* Part 2 — why allpass interpolation is wrong
  for a swept delay, cited here as CHORUS.md §1.3 cites it.

The GPL-3.0 firmwares in `references/` may be read for ideas and cited by name;
none of them was used in writing this, and no code from any of them is in
`dsp/` or in this document. Every measurement quoted here was taken from
`dsp/engine/fm1_comb.h`, `fm1_slot.h` and `fm1_tpt.h` on the host.
