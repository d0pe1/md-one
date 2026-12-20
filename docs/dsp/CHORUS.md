# The chorus — modulated delay lines, reference specification

The chorus is the oldest effect in the rack and the least specified. It uses
**three of its sixteen slots** — MIX, RATE, DEPTH — and the other thirteen read
`----`. Everything that separates a chorus from a flanger, a vibrato, a doubler
and an ensemble is a *constant* inside `fx_chan_tick`: the base delay is 180
samples, the stereo spread is 90 degrees, the modulator is a triangle, there is
no feedback and there is one tap.

Those constants are not wrong. They are a voicing, and a reasonable one. The
fault is that they are not reachable, so the block can make exactly one sound
and the panel implies it can make a family.

This document says what the block **is**. It is written the way GRANULAR.md is
written — numbers first, before the code exists — because the parts of it that
do exist are already carrying one undocumented error: the comment above the tap
claims "4..20 ms of delay" and the arithmetic gives **4.08 to 8.40 ms** (§7).
Nobody measured it because nothing said what it should be.

```
dsp/engine/fm1_rack.h:2067   fx_chan_tick  FX_CHORUS -- the per-sample path
dsp/engine/fm1_rack.h:2371   fx_chan_block FX_CHORUS -- the DUPLICATE block path
dsp/engine/fm1_rack.h:2186   the line write, guarded by c->taps
dsp/engine/fm1_rack.h:447    c->phase -- the one LFO phase word there is
dsp/engine/fm1_rack.h:662    fx_line_pack -- Q4, soft clip at 4.0, truncate to zero
dsp/engine/fm1_rack.h:703    fx_line_read -- the generic interpolated read the
                             chorus does NOT use, and should
dsp/engine/fm1_route.h:113   FM1_FX_PN[FX_CHORUS] -- three names, thirteen "----"
dsp/engine/fm1_route.h:235   FM1_FX_CWIN 1024, FM1_FX_CSIDE 8192 -- the tap windows
dsp/engine/fm1_lfo.h:204     the shaped LFO: SINE, TRI, SAW, RAMP, SQR, S&H, SMOOTH
dsp/shared/fm1_lfo_table.h   fm1_lfo_inc, 128 entries, 0.01 .. 20.0 Hz
dsp/host/fx_equiv.cc:27      the tool that proves the two chorus loops agree
dsp/host/saw_probe.cc        saw_response / saw_response_full -- §5 is written for it
docs/dsp/DELAY.md            the other block on this line: same interpolator,
                             same slew, same 816-cycle headroom. Read §3 of both
                             together -- they are spending the same pot
```

> **Licence.** The theory below is published literature and its formulae are
> facts: Dattorro, *"Effect Design Part 2: Delay-Line Modulation and Chorus"*,
> JAES 45(10), October 1997, pp. 764–788 — the direct reference for everything
> in §1; Smith, *Physical Audio Signal Processing* (the "Delay-Line
> Interpolation" and feedforward/feedback comb chapters) for the comb analysis;
> Laakso, Välimäki, Karjalainen & Laine, *"Splitting the Unit Delay"*, IEEE
> Signal Processing Magazine 13(1), 1996, for the fractional-delay error terms;
> Bode, *"History of Electronic Sound Modification"*, JAES 32(10), 1984, for
> where through-zero flanging came from and why it needed two machines.
>
> **Valhalla ÜberMod and Valhalla SpaceModulator are named in §2 as design
> precedent and nothing else.** They are commercial products, they were not
> disassembled, and no measurement of them appears here. `references/` holds
> GPL-3.0 firmwares — read for ideas, cite by name, **never copy code, and never
> transcribe code into this document**. `references/eurorack/` is MIT, and the
> engine already cites `rings/dsp/fx/chorus.h` by name for its two-LFO rates;
> that citation is an idea, not a transplant. `dsp/` is MIT and stays GPL-free.
> See `docs/LICENSE_REGISTER.md`.

---

## 0. Why one block and not four

Chorus, flanger, vibrato, doubler and ensemble are **the same structure**: a
delay line, one or more read taps whose delay is modulated by a low-frequency
oscillator, and a sum. Nothing distinguishes them but the base delay, the
modulation depth, the modulation rate, how many taps there are, whether the dry
signal is in the sum, and whether the output is written back into the line.

Every one of those is a number. The instrument already has the line
(`FM1_FX_LINE`, 16,384 int16 per channel), the interpolated read, the packing
and the stereo plumbing. The whole of this specification is **making five
constants into controls and adding one feedback path**, which is why §3 can
price the interesting half of it at under a hundred cycles a frame.

The alternative — a separate FX type for each — was rejected for the reason
`fm1_route.h` already gives for the three reverbs that became one: "three
mutually exclusive entries pretending to be three choices". Four modulated
delays that can never coexist on a channel, each with three slots used out of
sixteen, is the same mistake four times.

---

## 1. The reference algorithm

### 1.1 The structure

```
   in ──┬──────────────────────────────────────────────────────► dry ──┐
        │                                                              │
        ├────────────────┐                                             │
        ▼                │                                             ▼
  ┌───────────┐          │                                        ┌─────────┐
  │ x + fb·y' │◄─────────│──────────── DC block ◄── × fb ◄──┐      │   MIX   │──► out
  │  × trim   │          │             (10 Hz)              │      └─────────┘
  └─────┬─────┘          │                                  │           ▲
        │  trim = sqrt(1 - fb²)                             │           │
        ▼                                                   │           │
  ┌──────────────────────────────────────┐                  │           │
  │  CIRCULAR WINDOW  FM1_FX_CWIN int16  │                  │           │
  │  one per side; right at FM1_FX_CSIDE │                  │           │
  └──┬──────────┬──────────┬─────────────┘                  │           │
     │          │          │        taps 1..N, each at      │           │
     ▼          ▼          ▼        d(t) = D + A·L₁(φ+θₖ)   │           │
  ┌─────┐   ┌─────┐   ┌─────┐              + B·L₂(ψ)        │           │
  │ T1  │   │ T2  │   │ TN  │                               │           │
  └──┬──┘   └──┬──┘   └──┬──┘    (+ T0, a FIXED integer     │           │
     └─────────┴─────────┴───┐     tap at D, in TZF only)   │           │
                             ▼                              │           │
                      ┌─────────────┐    ┌──────────┐       │           │
                      │  × 1/N      │───►│  TONE    │───────┴───────────┘
                      │ (amplitude) │    │ one-pole │ y'
                      └─────────────┘    │ 1..10kHz │
                                         └──────────┘
```

Per side, per sample:

```
    d_k(n)  =  D(n)  +  A · L₁(φ(n) + θ_k + θ_side)  +  B · L₂(ψ(n))

    w(n)    =  (1/N) · Σ_k  interp( line, head − d_k(n) )       [ + line[head − D] ]

    y(n)    =  tone( w(n) )

    line[head] = pack( trim · in(n) + fb · dcblock( y(n−1) ) )

    out(n)  =  in(n) + mix · ( y(n) − in(n) )
```

`L₁` is the fast modulator (RATE, SHAPE), `L₂` the slow one (SLOWRT, always
SMOOTH), `θ_k` the per-tap phase, `θ_side` the WIDTH offset applied to the right
side only, `D` the base delay, `A` and `B` the two depths. The bracketed term is
the fixed tap, present only in the through-zero modes.

**The write is the dry input today** (`fm1_rack.h:2186`, "so a channel switched
on mid-patch reads recent audio rather than silence"). That stays true at
FEEDBACK 0, where `trim = 1` and `fb = 0` reduce the write to exactly what it
is now.

### 1.2 One structure, four effects — the numbers that separate them

These are the working ranges the literature and forty years of hardware agree
on. They are stated here so that §2's knob ranges have to cover them, and so
that a patch that claims to be a flanger can be checked against a number.

| | base delay `D` | depth `A` (peak-to-peak) | rate | dry in the sum? | feedback |
| --- | --- | --- | --- | --- | --- |
| **Flanger** | 0.1 – 5 ms | 0.1 – 5 ms | 0.05 – 2 Hz | **yes** — the comb is the effect | ±0 – 0.85 |
| **Through-zero flanger** | 2 – 20 ms | up to 2·D | 0.05 – 2 Hz | the *fixed tap* is the dry | ±0 – 0.85 |
| **Chorus** | 10 – 30 ms | 1 – 5 ms | 0.1 – 2 Hz | yes, around 50 % | 0 |
| **Vibrato** | any (5 – 20 ms) | 1 – 10 ms | 2 – 8 Hz | **no** — MIX 100 % | 0 |
| **Doubler** | 20 – 50 ms | 0.2 – 1 ms, slow/random | 0.02 – 0.2 Hz | yes, 30 – 50 % | 0 |
| **Ensemble** | 15 – 35 ms | 1 – 4 ms per tap | 0.1 – 1 Hz, **incommensurate** | yes | 0 |

Two lines of that table are worth reading twice.

* **Only `D` separates a flanger from a chorus.** The flanger's comb has its
  first notch at `fs/(2D)`; at `D = 1 ms` that is 500 Hz with notches every
  1 kHz above it, which is a sound. At `D = 20 ms` the first notch is 25 Hz and
  the notches are 50 Hz apart — denser than the ear resolves, so the comb stops
  being heard as a comb and starts being heard as *several slightly detuned
  copies*. That is the whole of the difference, and it is a knob.
* **Only MIX separates a chorus from a vibrato.** The wet path is the tap
  alone; the comb exists only because the dry is added back. At MIX 127 there is
  no comb at all and what is left is pure delay modulation, which is pitch
  modulation (§1.4). This is already true of the code today and is not written
  down anywhere.

### 1.3 Interpolation, and the treble loss that breathes

A modulated tap is a fractional delay. With fraction `η` between two samples,
linear interpolation has the exact magnitude response

```
    |H(ω)|  =  sqrt( 1 − 2η(1−η)(1 − cos ω) )            ω = 2π f / fs
```

which is **1.0 at η = 0 and 1** and worst at **η = 0.5**, where it collapses to
`|cos(ω/2)|`. At 44.1 kHz:

| f | linear, η = 0.5 | 4-point Lagrange, η = 0.5 |
| ---: | ---: | ---: |
| 1 kHz | **−0.02 dB** | −0.00 dB |
| 5 kHz | **−0.56 dB** | −0.05 dB |
| 8 kHz | **−1.49 dB** | −0.22 dB |
| 10 kHz | **−2.42 dB** | −0.74 dB |
| 12 kHz | **−3.66 dB** | −1.48 dB |
| 16 kHz | **−7.58 dB** | −4.58 dB |

(GRANULAR.md §1.5 quotes −7.7 dB for the same quantity. The exact value is
`20·log₁₀ cos(π·16000/44100) = −7.58 dB`; the difference is rounding and the
mechanism is identical.)

**The part that matters is not the loss, it is that the loss moves.** As the
delay sweeps, `η` runs 0 → 1 → 0 once for every whole sample of delay crossed.
The number of samples crossed per second is

```
    crossing rate  =  |d'(n)| · fs  =  2·A·f₁        (triangle, A peak-to-peak)
                                    =  π·A·f₁        (sine, peak value)
```

so the high-frequency gain is **amplitude-modulated at `2·A·f₁` Hz**. With
today's maximum depth (190 samples) at today's maximum rate (0.80 Hz) that is
**304 Hz**, which is not a breathe — it is a pair of sidebands 304 Hz either
side of every partial above about 8 kHz. That is the "metallic grit on the top
end that changes pitch when I turn the rate up" of §6.4. At small depth and slow
rate the same mechanism gives a crossing rate of a few hertz and *is* heard as
the top end breathing (§6.5).

Three responses, priced in §3:

1. **Bound the band.** A one-pole lowpass on the wet sum, ceiling 10 kHz, costs
   **24 device cycles a frame** for both sides together and attenuates exactly
   the region where the error lives. It is also the loop's damping (§1.6), so
   one filter does two jobs. **This is the recommended answer** and it is what
   claim C8 is set against.
2. **Spend on the interpolator.** 4-point Lagrange from a 256×4 Q15 coefficient
   table costs **+16 device cycles per tap per side** and buys 3 dB at 16 kHz.
   It fits at one and two taps and does not fit at six (§3.4).
3. **Allpass interpolation is not available here.** Its magnitude is flat, which
   looks like the right answer, and its coefficient is a function of the delay —
   so on a *modulated* tap every change of delay is a change of filter, and the
   filter rings while it settles. Dattorro's Part 2 is explicit that this is the
   wrong structure for a swept delay. Flat magnitude bought with a transient is
   not a saving on a block whose whole purpose is to sweep.

### 1.4 Delay modulation is pitch modulation

```
    y(n) = x(n − d(n))     ⇒     instantaneous frequency ratio = 1 − d'(n)
```

`d'` in samples per sample. For a **triangle** of peak-to-peak `A` samples at
`f₁` Hz, `|d'| = 2·A·f₁/fs` and it is **constant**, flipping sign at each apex.
For a **sine**, `|d'|` peaks at `π·A·f₁/fs` and passes smoothly through zero.

```
    cents  =  1200 · log₂( 1 − d' )
```

| shape | `A` | `f₁` | `d'` | cents |
| --- | ---: | ---: | ---: | ---: |
| triangle | 190 (today's max) | 0.43 Hz (today's default) | 0.00371 | **−6.4 / +6.4** |
| triangle | 190 | 0.80 Hz (today's max) | 0.00689 | **−12.0 / +12.0** |
| sine | 190 | 0.80 Hz | 0.01083 | −18.9 / +19.1 |
| triangle | 44 (1 ms) | 5.0 Hz | 0.00998 | −17.4 / +17.4 |
| triangle | 441 (10 ms) | 2.0 Hz | 0.0400 | **−70.7 / +67.9** |

Note the asymmetry in the last row: a delay *lengthening* by 4 % is −70.7 cents
and a delay *shortening* by 4 % is +67.9 cents. They are not equal, they are
`log₂(1∓x)`, and anything that assumes they are will measure a false DC offset
in the pitch.

**This is why SHAPE matters more here than on a voice LFO.** A triangle gives
two *static* detunings that swap abruptly twice per cycle: the wet signal is a
copy tuned 6 cents flat, then 6 cents sharp, with a discontinuity in frequency
at each apex. On a plucked guitar that discontinuity hides in the attack; on a
latched drone there is no attack to hide in, and it is audible as a tick in the
pitch. A sine has no discontinuity at all and its deviation is `π/2` times
larger at the peak and zero at the crossings. `rings/dsp/fx/chorus.h` runs two
sine LFOs at 0.184 and 0.239 Hz for exactly this reason, and the engine's own
comment at `fm1_rack.h:2077` already cites it.

### 1.5 Summing with the dry is a comb; crossfading is not

Add a delayed copy of gain `m` to a dry copy of gain `(1−m)`:

```
    H(ω) = (1 − m) + m·e^{−jωD}
    |H|  = sqrt( (1−m)² + m² + 2m(1−m)·cos ωD )
```

At `m = 0.5` this is **exactly `|cos(ωD/2)|`**: notches at
`f = (2k+1)·fs/(2D)`, infinitely deep, spaced `fs/D` apart, with peaks of
exactly 0 dB between them. That closed form is what test **CA3** checks every
harmonic against — an exact reference, in the house style, rather than "looks
like a comb".

| `D` | first notch | notch spacing |
| ---: | ---: | ---: |
| 4.41 samples (0.1 ms) | 5.00 kHz | 10.0 kHz |
| 44 (1 ms) | 500 Hz | 1.00 kHz |
| **180 (today's fixed base)** | **122.5 Hz** | **245 Hz** |
| 441 (10 ms) | 50 Hz | 100 Hz |
| 2205 (50 ms) | 10 Hz | 20 Hz |

The 180-sample row is worth staring at. Today's chorus puts its first notch at
122.5 Hz with 245 Hz spacing — right through the fundamental region of a drone.
That is not a fault, it is a voicing, but it is one nobody chose and nobody can
move.

**A crossfade between two taps has no comb**, because the dry is never added:
`y = (1−α)·T₁ + α·T₂` is two delayed copies and no zero-delay path, so there is
no fixed reference for a notch to form against. This is the distinction REVERB
§5 gap 12 records for the shimmer ("crossfaded **into** one loop tap rather than
summed beside it"), and it is the same distinction here: **MIX is the comb
control**, and the multi-tap modes of §2.7 are sums of *delayed* taps, which
comb against each other at `Δd` but never against the input.

### 1.6 Feedback, polarity, and what the loop needs

With the output written back, the structure becomes a feedback comb:

```
    H(ω) = trim / ( 1 − g·L(ω)·e^{−jωD} )
```

`g` the feedback gain, `L` the TONE one-pole. Resonances at `k·fs/D` for `g > 0`
(**including DC**), at `(2k+1)·fs/(2D)` for `g < 0` (**with a null at DC**), and
a peak gain of `1/(1−|g|)`.

Three consequences, each of which is a requirement:

* **Polarity is a control, not a detail.** Positive feedback resonates on the
  harmonic series of `1/D` and piles energy into the bass; negative feedback
  resonates between them and nulls DC. ÜberMod and SpaceModulator both expose
  it. Ours is **K_BIP, −0.85 … +0.85**.
* **A DC blocker is mandatory, and it goes on the feedback term only.** At
  `g > 0` the loop has unity gain at DC and any offset multiplies by `1/(1−g)` —
  REVERB.md §2.2 derives this and §5 gap 1 records that the reverb has none
  either. First order, 10 Hz: `y = x − x₋₁ + R·y₋₁`, `R = 1 − 2π·10/fs =
  0.998575` at 44.1 kHz. **On the feedback term, not on the sum**, so that the
  input's own path into the line is unfiltered and claim C2's identity holds
  down to DC. The 10 Hz blocker is −0.97 dB at 20 Hz, which would otherwise
  show up as an identity failure that has nothing to do with the chorus.
* **The input must be trimmed, or FEEDBACK becomes a volume control.** The
  average power gain of the comb is `trim²/(1−g²)`, so

  ```
      trim = sqrt( 1 − g² )          ⇒   average wet power independent of g, exactly
  ```

  A 128-entry Q15 table, generated offline the way `fm1_fx_delay_tab` and the
  TPT table are, so nothing takes a square root at run time. One multiply per
  side. The peak resonance is then `sqrt(1−g²)/(1−|g|)`, which is **+10.9 dB at
  `|g| = 0.85`** rather than the +16.5 dB of an untrimmed loop — inside what the
  line's 4.0 ceiling can carry on a signal of 1.0.

  This is REVERB.md §2.3's lesson applied before the fact: that reverb lost
  13 dB across its DECAY knob because nothing said the wet level had to hold.
  Claim **C5** says it here, with a number, and the trim is derived rather than
  tuned.

**The cap is 0.85 and it is tighter than a guitar pedal's for an
instrument-specific reason.** This is a drone machine with latched notes. A
sustained partial will sit on a comb resonance for minutes at a time — not as an
accident but as the normal case — and `1/(1−g)` is a steady-state figure that a
drone actually reaches. At 0.95 the untrimmed peak is +26 dB and the trimmed one
+16.2 dB; at 0.85 it is +10.9 dB. 0.85 is where a held note can park on a peak
without the line soft-clipping.

### 1.7 Through-zero, and what it needs that an ordinary flanger does not

An ordinary flanger's modulated tap cannot have a delay below zero, so the
comb's lowest notch is pinned at `fs/(2·D_min)` and the sweep stops there. The
notch never reaches DC, and the characteristic "jet" sound is the notch pattern
compressing against that floor and bouncing off it.

Through-zero flanging removes the floor by **delaying the reference as well**.
Two taps:

```
    T0  =  line[ head − D ]                 FIXED, integer, no interpolation
    T1  =  line[ head − (D + m(t)) ]        MODULATED, m(t) bipolar, |m| ≤ D

    wet =  ( T0 ± T1 ) / 2
```

The *difference* of the two delays is `m(t)`, which **passes through zero** when
the modulated tap crosses the fixed one. At that instant the two taps are the
same sample: the sum is a unit gain with no comb at all, and the difference is
**exact cancellation at every frequency** — the notch has reached DC and the
whole signal nulls. This is what the two tape machines did in 1960s studios
(Bode, JAES 1984) and it is why it has that name.

What it costs structurally, beyond an ordinary flanger:

* **A second read.** Integer, no interpolation, 4 instructions per side. Cheap.
* **`D ≥ A/2`**, so the modulated tap's delay stays positive. Where the knobs
  ask for more depth than base delay, the depth is **clamped at the tap, and the
  panel must print the clamped value** — FILTER.md §4.2 and GRANULAR.md §1.2 are
  both about exactly this failure, where a clamp turns part of a knob into a
  plateau while the display goes on printing numbers that are not happening.
* **A sign.** TZF+ and TZF− are different sounds (sum versus difference) and get
  separate MODE entries, as SpaceModulator's do.
* **It does not break the dry identity.** Both taps are inside the wet path, so
  MIX 0 is still the live input, bit for bit (claim C1). The thing that *is*
  delayed is the wet path's internal reference, which is a different object
  from the dry path and must not be confused with it.

### 1.8 Why many taps give an *ensemble* rather than a deeper chorus

The obvious way to make a chorus bigger is to turn DEPTH up. §1.4 says what that
actually does: `|d'| = 2·A·f₁/fs`, so more depth at the same rate is **more
pitch deviation and nothing else**. Past about 15 cents it stops reading as
richness and starts reading as a seasick vibrato, which is the single commonest
way a chorus is got wrong.

Adding taps changes a different variable. `N` taps at the same base delay with
LFO phases `θ_k = k/N` of a cycle, each at a *slightly different rate*, give:

* `N` combs against each other (§1.5) at spacings `Δd_jk` that are all different
  and all moving, so the aggregate notch pattern is dense and never repeats —
  this is diffusion, approached from the cheap end;
* `N` *small* detunings existing at once rather than one large one, which is
  literally what an ensemble of players is;
* no increase in pitch deviation per copy, because each tap's `A` stays small.

**The rates must be incommensurate.** If two taps' LFOs share a rate, their
relative delay `Δd` is a fixed periodic function and the pair's comb is
stationary in shape — a flanger, not an ensemble. If the rates are in a simple
ratio the pattern repeats at the beat period and is heard as a cycle. `rings`
uses 0.184 and 0.239 Hz; the reverb's tank modulators use `FM1_RV_INC1 = 97390`
and `FM1_RV_INC2 = 58434` with the comment "mutually irrational enough that the
two never settle into a pattern". The **SPREAD** control (§2.11) is one Q15
multiplier applied to each tap's increment from a three-entry table of
deliberately awkward ratios; at SPREAD 0 all taps share a rate and the mode is a
deeper chorus, at SPREAD 127 they are maximally unrelated and it is an ensemble.

**Normalisation is `1/N`, in amplitude, and this is a decision.** GRANULAR.md
§1.4 sets out the general case: correlated sources add in amplitude and want
`Σw = const`, decorrelated ones add in power and want `Σw² = const`, and the two
differ by up to 3 dB. Here the taps are the *same signal* at delays differing by
up to `A` samples, so they are **totally correlated at low frequencies** (below
`1/(2·Δd)`, which is 25 Hz at `Δd = 20 ms`) and **substantially decorrelated
above a few hundred hertz**. `1/N` is therefore exactly right at DC and up to
`10·log₁₀ N` conservative at the top — 4.8 dB of wet-path HF loss at `N = 3`.

`1/N` is chosen over `1/√N` because the error of each runs in a different
direction and only one of them is dangerous: `1/N` loses a little top on the wet
path, `1/√N` adds up to 3 dB of **bass** which then goes round the feedback
loop. Claim **C3** — a constant in gives that constant out, *exactly* — holds
only for `1/N`, and it is the sharpest test in this document.

### 1.9 Fixed point

Integer only. No float, no 64-bit division; a 64-bit multiply is available and
is not needed anywhere below.

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| line samples | int16, Q4-packed | as today. 13 bits for a 1.0 signal ≈ **78 dB**; every tolerance in §5 is set against that floor, and `fx_line_pack`'s truncate-toward-zero is **strictly contracting**, which is what stops the new feedback loop sustaining a limit cycle |
| LFO phase | Q32 | increment = `fm1_lfo_inc[i] >> 8` (the table is per *block*; the chorus runs per *sample*, and 256 blocks-worth is one shift) |
| LFO value | **Q12**, ±4096 | so that `A_q8 × L` fits a 32-bit product: 17 bits of depth × 13 of LFO = 30. At Q15 it is 33 bits and needs a 64-bit multiply for nothing. 1/4096 of full depth is 0.054 samples at maximum depth |
| delay `d`, base `D`, depth `A` | Q8 samples | as today. `FM1_FX_CWIN = 4096` needs 12 bits + 8 of fraction = 20. **Computed fresh each sample, never accumulated** — which is why Q8 is enough here and was not enough in GRANULAR §1.7, where the read position *is* an accumulator and Q8 drifts 1/256 sample per sample |
| base-delay slew | Q8, `FM1_FX_DSLEW = 32` | the delay's own rate: 1/8 sample per sample, about two semitones of bend while the knob moves |
| feedback `g` | Q7, −108 … +108 | ±0.85. The delay's `fb` is Q7 0…122 and this is the same unit with a sign |
| `trim = sqrt(1−g²)` | Q15, 128-entry table | generated offline; no run-time square root |
| `1/N` | Q15, 3 entries | 32768, 16384, 10923 — exact to 1 part in 10⁴ |
| TONE one-pole | `fm1_tpt1_t` | the type the delay's `damp` already uses, tuned from the same `fm1_tpt_g` table |

**Round on the way out, never floor** — FILTER.md §1.7 has paid for this in five
files, and with a feedback path in circuit a half-LSB bias is multiplied by
`1/(1−g)` = 6.7 at the top of the knob.

**The windows must stay powers of two.** `FM1_FX_CWIN` grows from 1024 to
**4096** (23.2 ms → 92.9 ms). This costs **nothing**: the line is already 16,384
int16 and the right side already starts at `FM1_FX_CSIDE = 8192`, so each side
has 8,192 samples available and 4,096 of them get used. A mask is one
instruction where a modulo is a division, and the division is the thing that is
not available.

The margin is **8 samples**, matching `FM1_FX_DEDGE` and for the same reason the
delay gives: two is right for a full-rate linear interpolator and nothing else,
and this tap is also slewed and also modulated. Maximum read is
`D + A/2 + slew overshoot ≤ FM1_FX_CWIN − 8 = 4088`; with `D ≤ 2205` (50 ms) and
`A/2 ≤ 441` (10 ms peak) that is 2,646 and the margin is ample.

---

## 2. The controls

**Twelve of the sixteen slots.** Four stay `----`, deliberately: this block has
one expansion left in it (per-tap EQ, §3.4) and a type whose slots are all full
cannot take it without a patch-format change.

| # | Name | Kind | Range |
| ---: | --- | --- | --- |
| 0 | `MIX` | K_PCT | 0 … 127 — **exists** |
| 1 | `RATE` | K_RATE | 0.01 … 20 Hz, from `fm1_lfo_inc` — *exists, narrower* |
| 2 | `DEPTH` | K_CMS | 0 … 20 ms peak-to-peak, exponential — *exists, narrower* |
| 3 | `DELAY` | K_CMS | 0 … 50 ms, exponential |
| 4 | `FEEDBK` | K_BIP | −0.85 … +0.85 |
| 5 | `WIDTH` | K_PCT | 0 … 180° of LFO phase offset |
| 6 | `MODE` | K_CMODE | 1TAP / TZF+ / TZF− / 2TAP / 3TAP / SYMPH |
| 7 | `TONE` | K_HZ | 1 … 10 kHz, one-pole, wet and loop |
| 8 | `SLOWRT` | K_RATE | 0.01 … 0.5 Hz |
| 9 | `SLOWDP` | K_PCT | 0 … 20 ms peak-to-peak |
| 10 | `SHAPE` | K_LFOMODE | SINE / TRI / SAW / RAMP / SQR / S&H / SMOOTH |
| 11 | `SPREAD` | K_PCT | 0 … 127, inter-tap rate detune |

`K_CMS` and `K_CMODE` are two new display kinds, one line each in
`fm1_params.h`, with exactly the precedent `K_DMS` and `K_DMODE` set for the
delay. `K_RATE`, `K_LFOMODE`, `K_BIP`, `K_HZ` and `K_PCT` all already exist.

Every row below says what it does at both ends, what it must **not** do, and
whether it must be smoothed — **because every one of these is a knob a player
will move while a drone is sounding, and that is the normal case here, not the
exception.** FILTER.md §5 gap 8 records that the instrument has no parameter
smoothing anywhere; this block is where that bill comes due, because every one
of these controls sits on a delay time or a feedback gain.

### 2.1 MIX — and the fact that it is also the comb depth

| | |
| --- | --- |
| **Range** | 0 … 127. Exists. |
| **At 0** | The live input, **bit for bit** (claim C1). No tolerance. |
| **At 64** | Equal dry and wet: the comb of §1.5, notches infinitely deep, `|cos(ωD/2)|`. This is a chorus or a flanger depending only on `DELAY`. |
| **At 127** | No dry at all, therefore **no comb**: pure delay modulation, which is vibrato (1TAP) or ensemble (3TAP). |
| **Must not** | **colour the dry path.** At MIX 0 nothing in this block may run, round, pack or filter the signal that reaches the output. |
| **Must not** | **be documented as a wet level.** It is a crossfade *and* the comb depth, and a panel that calls it "wet" will have players asking why 100 % wet has less flange than 50 %. |
| **Smoothing** | **Required**, one-pole at block rate. A step in `mix` is a step in output level: a 7-bit CC moving across the knob in a second is 128 discrete level steps, which is the textbook zipper. |

### 2.2 RATE — the fast modulator

| | |
| --- | --- |
| **Range** | **0.01 … 20.0 Hz**, exponential, from `fm1_lfo_inc[]` with the increment shifted right by 8 (the table is per block; this runs per sample). Today: 0.05 … 0.80 Hz from a hand-rolled linear map. |
| **At 0** | 100-second period. One sweep every minute and a half — the doubler and the drone setting, and the reason the bottom of the range is where it is. |
| **At 127** | 20 Hz. Above a chorus and into ring-modulation territory; the pitch deviation at any usable depth is enormous (§1.4) and that is the player's business. |
| **Must not** | **change the output level** (claim C4, test CA4). Rate moves the modulation; it does not move the gain. A level that follows RATE means the interpolator's loss is being heard as a level, which is §6.5. |
| **Must not** | **reset the phase** when it changes. A phase reset at a non-zero LFO value is a step in the delay, which is a click. |
| **Must not** | **grow its own table.** `fm1_lfo_inc` exists, is exponential, is generated, and `K_RATE` already knows how to print it in hertz. A second rate map is a second thing to be wrong. |
| **Smoothing** | **Not required.** Only the increment changes; the phase is continuous across it, so the delay is continuous too. This is the one free control in the set. |

### 2.3 DEPTH — the fast modulator's amount

| | |
| --- | --- |
| **Range** | **0 … 20 ms peak-to-peak** (0 … 882 samples), exponential with an exact zero at the bottom. Today: 0 … 4.32 ms. |
| **At 0** | **Exactly zero.** The tap sits at `DELAY` and the block is a fixed comb — the identity case of claim C2. Not "nearly zero": a residual of one Q8 unit still crosses sample boundaries and still produces §1.3's sidebands. |
| **At 127** | 20 ms of sweep. At any rate above about 0.5 Hz this is a pitch effect, not a chorus, and the panel should be printing enough information (ms, and the rate in Hz) for the player to know that before they hear it. |
| **Must not** | **exceed `2·DELAY` in the TZF modes**, where the modulated tap would read past the write head. Clamp at the tap, **print the clamped value** (claim C14). |
| **Must not** | **change the DC gain.** The taps all read the same constant whatever the depth, so a constant in is a constant out at every depth (claim C3). |
| **Smoothing** | **Required**, one-pole at block rate. A step in `A` is a step in delay of `A_step · L₁`, which is zero at the LFO's zero crossings and maximal at its apexes — so an unsmoothed DEPTH clicks *intermittently*, which is worse than clicking reliably because it reads as a bad connection rather than as a bug. |

### 2.4 DELAY — the base delay, and the most valuable slot in this document

| | |
| --- | --- |
| **Range** | **0 … 50 ms** (0 … 2205 samples), exponential — `fm1_fx_delay_q8`'s shape at a sixth of its span, about 4 % a step, so that the 0.1 ms end a flanger needs has resolution and the 50 ms end a doubler needs is reachable. Today: **the constant 180**. |
| **At 0** | Minimum delay, one sample. First comb notch at 22 kHz, i.e. none: the comb is a single broad shelf and the effect is almost pure phase. Sweeping up from here is the flanger's jet. |
| **At 127** | 50 ms. Notches 20 Hz apart, far below the ear's resolution — the comb has become a doubler and the second voice is heard as a separate event rather than as a filter. |
| **Must not** | **step.** A delay-line read at a suddenly different point is a discontinuity and there is no crossfade cheap enough to hide one at this rate — `fm1_rack.h:506` says this about the delay's TIME and it is the same statement. |
| **Must not** | **exceed `FM1_FX_CWIN − 8 − A/2`.** Clamp, and print the clamp (claim C14). A chorus whose top four knob positions are all 50 ms is a chorus with a dead knob, which is FILTER.md §4.2 again. |
| **Smoothing** | **Required, per sample, with a slew — not a one-pole.** Use `FM1_FX_DSLEW = 32` Q8 units per sample, the rate the delay already uses: the tap glides at 1/8 sample per sample, which is about two semitones of pitch bend while the knob moves and three seconds to cross the range. A one-pole would still move faster than a sample per sample at the start of a large jump, which is an audible chirp. This is the only per-sample smoother in the set and it costs 3 instructions. |

### 2.5 FEEDBK — bipolar

| | |
| --- | --- |
| **Range** | **−0.85 … +0.85**, K_BIP, centre detent at exactly 0. |
| **At centre** | No loop. The write is `trim·in = in` exactly, which is what the code does today. |
| **At +0.85** | Resonances on the harmonic series of `fs/D`, **including DC** — hence the blocker of §1.6. The sound is the "metallic ringing" of §6.1 and it is the point of the control. |
| **At −0.85** | Resonances between them, null at DC. The hollow flanger. |
| **Must not** | **self-oscillate** at any setting (claim C7). `trim·sqrt`, the Q4 line's contracting truncation and the TONE pole are three independent reasons it cannot, and the test asserts it anyway. |
| **Must not** | **change the level** (claim C5). `trim = sqrt(1−g²)` makes the *average* power exactly independent of `g`; what remains is the redistribution of that power into peaks and nulls, which is the effect. |
| **Must not** | **accumulate DC** (claim C13). REVERB.md §2.2 is the argument and it applies here unchanged. |
| **Smoothing** | **Required**, one-pole at block rate, on both `g` and `trim`. A gain step inside a resonant loop is a thump whose size depends on how much energy is circulating — so it is silent in testing and loud on a sustained drone. |

### 2.6 WIDTH — stereo spread by LFO phase offset

| | |
| --- | --- |
| **Range** | 0 … 180° of phase offset applied to the **right side only**. Today: the constant `0x40000000`, which is 90° — the midpoint. The default must stay 64 so that no existing patch changes character by gaining a control. |
| **At 0** | Both sides modulate identically. The output is mono-compatible and has no width at all; with MIX below 127 it is a mono flanger in stereo. |
| **At 64** | 90°. Today's sound. |
| **At 127** | 180°, anti-phase: the two taps are at `D − m` and `D + m`, maximally decorrelated. |
| **Must not** | **step.** A change in the offset is an instantaneous jump in the right side's delay — a click on one side only, which is heard as the image flicking sideways. Slew it exactly as `DELAY` is slewed. |
| **Must not** | **be sold as free width.** At 180° the *mono sum* of the wet is `e^{−jωD}·cos(ω·m)`, a comb with notches at `(2k+1)·fs/(4m)` — at full depth, first notch at 25 Hz and the whole band combed. Claim C10 bounds this: within 1.5 dB at MIX ≤ 64, where the uncombed dry dominates, and within 3.0 dB at MIX 127, where it does not and **cannot**. This is physics, and the spec states it rather than engineering it away. |
| **Smoothing** | **Required, per sample, slewed** like DELAY. |

### 2.7 MODE — the tap topology

| | |
| --- | --- |
| **Range** | six entries, printed by name through a mapper like `fm1_fx_room`: `1TAP`, `TZF+`, `TZF−`, `2TAP`, `3TAP`, `SYMPH`. Default 64 → `2TAP`, the middle, by the argument `fm1_route.h:252` gives for the delay's MODE: an unset slot is 64 and the middle must be the one that sounds like what the block sounded like before the control existed. |
| **`1TAP`** | One interpolated tap per side. Vibrato at MIX 127, chorus or flanger below it. Cheapest; today's topology. |
| **`TZF+` / `TZF−`** | The fixed tap plus one modulated tap, summed or differenced (§1.7). The only modes in which the notch reaches DC. |
| **`2TAP`** | Two taps per side at 0° and 180° within the side — ÜberMod's `2TapChorus` arrangement. The two combs interleave, so the mono sum is markedly flatter than `1TAP`'s. |
| **`3TAP`** | Three taps at 0/120/240°, rates spread by `SPREAD`. The ensemble. |
| **`SYMPH`** | `3TAP` plus the fixed tap. The densest and the dearest. |
| **Must not** | **click when it changes.** A tap appearing at full gain is a step. New taps fade in over **≥ 20 ms** (one multiply per fading tap, for 882 samples); departing taps fade out and are not killed. |
| **Must not** | **exceed its charged tap count under modulation.** MODE is a slot and slots are matrix targets, so an LFO can move it after the patch has loaded. The cost has to be bounded by the control's **range**, not by where the knob sits — this is GRANULAR.md §7's argument for capping DENSITY, and §3.5 states the rack-wide rule it implies. |
| **Smoothing** | Discrete; smoothed by the fade above, not by a filter. |

### 2.8 TONE — the one filter, doing two jobs

| | |
| --- | --- |
| **Range** | one-pole lowpass, **1 kHz … 10 kHz**, K_HZ, default at the top. Placed on the wet sum, **before the feedback tap is taken**, so it is simultaneously the wet tilt and the loop's damping. |
| **At 1 kHz** | A dark, distant double. In a feedback loop, repeats that darken fast — the delay's `damp` behaviour, with the same justification. |
| **At 10 kHz** | The structural ceiling, and it is a ceiling rather than a bypass **on purpose**: above 10 kHz the interpolator's error (§1.3) dominates anything the player wanted up there, so letting the knob reach 18 kHz would be selling sidebands as air. Claim C8 is asserted at this setting, which is the worst case. |
| **Must not** | **be bypassed at the top of its range.** See above. A `TONE 127 = off` branch is a hole in claim C8. |
| **Must not** | **sit after the feedback tap.** A loop with no loss above 10 kHz, fed by an interpolator whose error rises with frequency, accumulates exactly the error. |
| **Smoothing** | **Required**, at block rate, on the coefficient. The filter is in a loop; a coefficient step is a transient that goes round `1/(1−g)` times. |

### 2.9 / 2.10 SLOWRT and SLOWDP — the second modulator

ÜberMod's MOD page carries `SlowRate`/`SlowDepth` against `VibRate`/`VibDepth`
for the same reason this instrument needs them more: two modulators at very
different timescales are how a modulated delay stops sounding like a cycle.

| | |
| --- | --- |
| **SLOWRT range** | 0.01 … **0.5 Hz**, from the same `fm1_lfo_inc` table, clamped at the top. The ceiling is the point: this modulator is not allowed to become a second vibrato. |
| **SLOWDP range** | 0 … 20 ms peak-to-peak, exponential, exact zero. |
| **Shape** | **always `LFO_SMOOTH`** — the interpolated sample-and-hold `fm1_lfo.h` already implements. Not a knob. A slow *periodic* modulation on a drone is a cycle the listener learns in thirty seconds; a slow *random* one is movement. This is the single most drone-specific decision in the document. |
| **At SLOWDP 127, SLOWRT 0** | The base delay wanders over 20 ms on a timescale of a minute. Under a latched chord this is the difference between an effect and a texture, and it costs 28 device cycles a frame. |
| **Must not** | **be fast.** Clamped at 0.5 Hz. Two fast modulators is not twice the chorus, it is a warble. |
| **Must not** | **be stereo-offset by WIDTH.** The slow modulator is shared by both sides; offsetting it too would put a slow wandering *image shift* on top of the fast one, and the two are indistinguishable to a listener and impossible to dial. One evaluation, both sides. |
| **Smoothing** | SLOWDP as DEPTH (block rate); SLOWRT as RATE (none needed). |

### 2.11 SHAPE and SPREAD

| | |
| --- | --- |
| **SHAPE range** | `FM1_LFO_MODE_NAME` — SINE, TRI, SAW, RAMP, SQR, S&H, SMOOTH — through `K_LFOMODE`. Default **TRI**, because that is what the block does today and a control must not retune every existing patch on the day it appears (the argument `fm1_params.h` makes for the envelope curves). |
| **SINE** | The correct default for a new patch: no pitch discontinuity, deviation `π/2` larger at the peak and zero at the crossings (§1.4). |
| **TRI** | Two static detunings swapping twice a cycle. Today's sound, kept. |
| **SAW / RAMP** | One discontinuity per cycle — a repeating pitch drop or rise. A real sound and an honest one; the discontinuity is in the control, not in the implementation. |
| **SQR** | Two delays alternating. Not a chorus; a stuttering double. |
| **S&H / SMOOTH** | Random. SMOOTH on the fast modulator plus SMOOTH on the slow one is the doubler. |
| **Must not** | **be smoothed into existence.** SQR and SAW *must* step — that is what they are. The anti-click requirement (C12) applies to **knob movements**, not to the waveform a knob selected. Confusing the two is how a shape control ends up sounding like a filter. |
| **SPREAD range** | 0 … 127, meaningful only at `2TAP`, `3TAP` and `SYMPH`. A Q15 multiplier on each tap's LFO increment, interpolated between three table entries of deliberately awkward ratios (the `FM1_RV_INC1`/`INC2` principle). |
| **At 0** | All taps share one rate. The combs between them are stationary in shape: a deeper, more flanger-like chorus. |
| **At 127** | Maximum mutual irrationality. The aggregate comb never repeats: an ensemble (§1.8). |
| **Must not** | **detune the taps in pitch.** SPREAD changes LFO *rates*, which changes how fast each tap sweeps; the pitch deviation of tap *k* is still `2·A·f_k/fs` and the player sees the spread as motion, not as tuning. |
| **Smoothing** | Block rate, on the increments. A rate step is not a delay step, so this is comfort rather than necessity. |

---

## 3. Cost

**This is the deciding section.** The instrument runs at **85 % of the device
budget** with three voices and four FX channels, so there are roughly **15 %**
spare. The frame budget is **5,442 cycles** (1,393,152 per 256-frame block), so
15 % is **816 device cycles a frame, for everything**.

`docs/MEASUREMENTS.md` records the band this figure sits in: `3V +4FX` measured
**96 %** on one core and **~75 %** split across two, and the matrix adds 0.7
points. 85 % is the working number; it is not a measurement of one
configuration, and anything here that lands within a couple of points of the
ceiling must be re-measured on the device with `GLO → BENCH` before it ships.

Counted as instructions on the pi32v2 and **doubled for the device**.
`docs/MEASUREMENTS.md` measures device-against-emulator at **1.90×** on the heavy config; GRANULAR
budgets at 2× and so does this. One "frame" is one **stereo** frame — both sides
— because the rack is stereo and a per-side figure invites exactly one
double-counting error.

### 3.1 What the block costs today

| | emu | device | % frame |
| --- | ---: | ---: | ---: |
| LFO phase, triangle ×2 sides | 9 | 18 | |
| delay target ×2 sides | 6 | 12 | |
| two interpolated tap reads | 36 | 72 | |
| line pack + store ×2 | 10 | 20 | |
| dry/wet mix ×2 | 8 | 16 | |
| **total** | **69** | **138** | **2.5 %** |
| + channel plumbing (13,200/block) | | 52 | 1.0 % |
| | | **190** | **3.5 %** |

Which sits where it should between `FX_WIDTH` (2.1 %) and `FX_DELAY` (6.6 %) in
the measured table in `docs/MEASUREMENTS.md`.

### 3.2 The two unit costs everything else is built from

| | emu | device |
| --- | ---: | ---: |
| **one interpolated tap, one side** — delay compute (mul, shift, add), integer/fraction split, clamp, two masked addresses, two loads, two `<<2`, lerp | **18** | **36** |
| **one fixed integer tap, one side** — masked address, load, `<<2`, add | **4** | **8** |

An interpolated tap pair (both sides) is therefore **72 device cycles a frame,
1.3 % of the budget**. That single number decides §3.4 and §3.5.

### 3.3 Per parameter

Device cycles per stereo frame, per channel. **Free** means it exposes a
constant that already exists. **Cheap** is a multiply or a one-pole.
**Expensive** is a new delay read.

| Slot | Verdict | device cyc/frame | What it actually is |
| --- | --- | ---: | --- |
| `DELAY` | **free + 6** | **6** | the constant `180 << 8` becomes a slewed variable. The 6 is `FM1_FX_DSLEW`'s three instructions |
| `WIDTH` | **free** | **0** | `0x40000000` becomes `c->width_phase`. The add already happens |
| `RATE` (full range) | **free** | **0** | `4870 + p1·575` becomes `fm1_lfo_inc_q8(q8) >> 8`. A table lookup replaces a multiply-add |
| `DEPTH` (full range) | **free** | **0** | a 128-entry exponential table replaces `·3`, same shape as `fm1_fx_delay_tab` |
| `MIX` | **free** | **0** | exists |
| `SHAPE` | cheap | **+16** | the 1024-point sine table and `fm1_lfo.h`'s switch: 7 instructions a side against the triangle's 3 |
| `TONE` | cheap | **+24** | one `fm1_tpt1_t` per side, 6 instructions each |
| `FEEDBK` | cheap | **+32** | trim multiply, feedback multiply, 10 Hz DC blocker, add — 8 instructions a side |
| `SLOWRT` + `SLOWDP` | cheap | **+28** | one shared LFO evaluation (16) plus the extra multiply-add in each side's delay target (12) |
| tap-sum `× 1/N` | cheap | **+8** | needed from `2TAP` on, harmless at `1TAP` |
| `SPREAD` | cheap | **+4** | one multiply per tap on the increment, at block rate; the per-sample cost is the extra phase word |
| `TZF±` | **expensive, barely** | **+16** | one *fixed* integer tap per side. The cheapest whole mode in the document |
| `2TAP` | **expensive** | **+72** | one interpolated tap pair |
| `3TAP` | **expensive** | **+144** | two interpolated tap pairs |
| `SYMPH` | **expensive** | **+160** | two interpolated pairs plus the fixed pair |

Assembled:

| MODE | interp. tap-sides | emu | device | % frame | + plumbing |
| --- | ---: | ---: | ---: | ---: | ---: |
| *today* | 2 | 69 | 138 | 2.5 % | 3.5 % |
| `1TAP` | 2 | 126 | **252** | 4.6 % | 5.6 % |
| `TZF±` | 2 (+2 fixed) | 134 | **268** | 4.9 % | 5.9 % |
| `2TAP` | 4 | 164 | **328** | 6.0 % | 7.0 % |
| `3TAP` | 6 | 200 | **400** | 7.4 % | 8.3 % |
| `SYMPH` | 6 (+2 fixed) | 208 | **416** | 7.6 % | 8.6 % |

**One channel, fully specified, at its most expensive mode, costs 278 device
cycles a frame more than the chorus costs today — 5.1 % of the frame, against
15 % spare.** At `1TAP` the whole feature set costs **+114 cycles, 2.1 %**.

### 3.4 Ranked by value per cycle, and the order to build it

| # | Step | +device | cumulative | Why here |
| ---: | --- | ---: | ---: | --- |
| **1** | `DELAY`, `WIDTH`, `RATE`, `DEPTH` ranges; `FM1_FX_CWIN` → 4096 | **+6** | 144 | **One change turns one effect into four.** Flanger, chorus, vibrato and doubler all become reachable for the cost of a slew. Nothing else in this document comes close |
| **2** | `SHAPE` | +16 | 160 | removes the pitch discontinuity of §1.4 — the thing most likely to be reported as "it ticks on held notes" |
| **3** | `TONE` | +24 | 184 | the only thing that bounds the interpolation sidebands of §1.3, and the loop damping step 4 needs |
| **4** | `FEEDBK` + DC blocker + `sqrt(1−g²)` trim | +32 | 216 | a flanger without feedback is a phaser. The trim is what stops it being a volume control |
| **5** | `SLOWRT` / `SLOWDP` | +28 | 244 | **the drone parameter.** Movement on a timescale of a minute, which is what this instrument is for and what every Valhalla control set has and ours does not |
| **6** | tap-sum normalisation | +8 | 252 | infrastructure for 7 and 8; `1TAP` is complete here |
| **7** | `TZF±` | +16 | 268 | a whole mode, and the most distinctive sound in the document, for one integer read a side |
| **8** | `2TAP` + `SPREAD` | +76 | 328 | the first genuinely expensive step, and the first one that could be dropped without losing a category of sound |
| **9** | `3TAP` / `SYMPH` | +88 | 416 | the ensemble. Last, capped, and the only step that needs §3.5 |

Steps 1–7 are **+130 device cycles, 2.4 % of the frame**, and they deliver every
effect in §1.2's table. If the budget tightens, the line to stop at is 7.

### 3.5 The cap, and what does not fit

**MODE is modulatable, so the cost is bounded by the control's range.** A
channel whose MODE slot is a matrix target is charged its **maximum** tap count —
6 interpolated tap-sides — regardless of where the knob sits. This is
GRANULAR.md §7's rule for DENSITY and it exists for the same reason: an LFO must
not be able to take the rack over budget after the patch has loaded.

**The rack-wide limit is 12 interpolated tap-sides**, checked where
`fx_rack_verbs` checks reverbs, with MODE clamped against the remainder and the
clamped mode printed. Four channels at `1TAP` is 8 ✓. Two at `SYMPH` is 12 ✓.
Three at `SYMPH` is 18 ✗, and the third channel's MODE clamps to `2TAP`.

Four chorus channels at `SYMPH` would be **+1,112 device cycles, 20.4 % of the
frame** over today. It does not fit and the cap is why it cannot be asked for.

**What does not fit at all:**

| | cost | Verdict |
| --- | ---: | --- |
| **8 taps per side** (an `Ocho`/`Ensemble360`-class mode) | 16 tap-sides = **576 cycles, 10.6 %** for the taps alone; 756 with the fixed cost | **Out.** One channel eating the entire headroom and most of a second channel's |
| **A diffusion stage** (ÜberMod's `DIFF` page): 4 allpasses per side | 104 emu = **208 cycles, 3.8 %**, plus its own memory | **Out on duplication, not on cycles.** This is REVERB.md §1.3's input diffuser, already specified, already built, and reachable by patching a REVERB channel for 7.3 % |
| **A per-tap biquad EQ** (ÜberMod's `EQ` page) | 6 tap-sides × 12 emu = **144 cycles, 2.6 %**, 24 words of state, and **three more slots** | **Out on slots.** Twelve are used and four are reserved; a frequency, a gain and a Q would take three of the four and leave no room for anything later |
| **A per-tap one-pole** (the cheap version of the above) | 6 tap-sides × 6 emu = **72 cycles, 1.3 %** | **Declined on value.** One shared `TONE` at 24 cycles does 90 % of it. Revisit only if the ensemble modes measurably want per-tap timbre |
| **4-point Lagrange on every tap** | +16 cycles per tap-side = **+96, 1.8 %** at 6 tap-sides, plus a 2 KiB table | **Conditional.** Fits at `1TAP` and `2TAP`, does not fit alongside `SYMPH` inside the 12-tap cap. Buy it only if CA10 shows the sidebands audible; §1.3's one-pole is a sixth of the price for most of the result |
| **`OverMod`** — modulating the modulator at audio rate | the wet path needs ≥ 4× oversampling or the interpolator's own error becomes the signal: ~**144 cycles per tap-side** | **Out by a factor of four** |
| **`DRIVE` / `WARP`** | — | **Out on duplication.** `FX_DRIVE` and `FX_FOLD` are rack channels already and cost 2 % each |
| **`SYNC`** | — | **Still out, but the reason has expired.** This read "there is no clock"; the delay and the LFOs are tempo-synced now, so the clock exists and a chorus SYNC is a slot rather than a project. It is unbuilt, not blocked |

---

## 4. Expected behaviour

Fourteen claims. Each is a number and §5 says how to measure it. Throughout,
`D` is the base delay in samples, `A` the fast depth peak-to-peak in samples,
`f₁` the fast rate, `g` the feedback gain, `N` the interpolated tap count and
`m = MIX/128`.

### 4.1 The identities

**Claim C1 (the dry path).** At MIX 0, `out[n] == in[n]` for every sample,
**exactly**, as integers, at every setting of every other slot and with the line
pre-filled. No tolerance. This is the directory's standing rule.

**Claim C2 (DEPTH 0 is a delay).** At `DEPTH 0`, `FEEDBACK 0`, `MODE 1TAP`,
`MIX 127`, `TONE` at maximum, the output shall be the input delayed by `D`:

* with `D` an **integer** number of samples, per-harmonic gain within
  **±0.25 dB** below 16 kHz and total energy within **±0.1 dB**, discarding any
  harmonic measured below **−75 dB** (the Q4 line's floor is 78 dB, §1.9);
* with `D` ending in **exactly 0.5**, per-harmonic gain within **±0.3 dB** of
  `sqrt(1 − 2η(1−η)(1−cos ω))` at `η = 0.5` — that is, **−0.02 dB at 1 kHz,
  −0.56 at 5 kHz, −2.42 at 10 kHz and −7.58 at 16 kHz**.

The second half is the important one: it **tests the interpolator against its own
closed form** instead of assuming it. If the integer case passes and the
fractional case comes out flat, the fraction is being discarded; if the
fractional case is worse than the reference, something else is reading the line.

**Claim C3 (a constant in is that constant out, exactly).** With a constant
input, total AC energy in the output shall be **≤ −80 dB** relative to the DC
level, at **every** MODE, DEPTH, RATE, WIDTH, SHAPE, SPREAD and FEEDBACK.

This is the sharpest claim here and it is nearly free to satisfy. Every tap
reads the same constant whatever its delay; the `1/N` normalisation is exact in
amplitude (§1.8); and the DC blocker sits on the feedback term, so the loop
contributes exactly zero at DC. **Any AC at all is a fault, and its frequency
names the fault:** at `f₁` or `2f₁` it is the tap sum or a normalisation that is
not `1/N`; at a few hundred hertz it is a tap reading outside the written window
(§6.10); at the block rate it is a smoother updating a value it should not.

### 4.2 Level

**Claim C4 (level is independent of RATE).** With a bin-aligned saw, DEPTH 64,
MIX 127, the sum of measured harmonic powers shall vary by no more than
**0.3 dB** across the whole RATE knob, at every MODE.

**Claim C5 (level is independent of FEEDBACK).** With **white noise** at
−12 dBFS, total output RMS shall vary by no more than **1.0 dB** across the whole
FEEDBACK knob, both polarities. With a **saw**, no more than **3.0 dB** — the
looser figure is honest: a saw's partials land where they land relative to the
comb's peaks and nulls, and that redistribution is the effect.

**Claim C6 (level is independent of MODE).** Total wet power shall vary by no
more than **3.0 dB** across the six MODE entries at fixed MIX 127, DEPTH and
DELAY, and **the DC gain shall be exactly 1.0 in all six** (which C3 proves
separately). The 3 dB allowance is the correlated-versus-decorrelated gap of
§1.8 and is a stated property, not a budget.

### 4.3 The comb

**Claim C7 (the notches land where the delay says).** At DEPTH 0, FEEDBACK 0,
MODE `1TAP`, the per-harmonic response shall match

```
    H(ω) = (1 − m) + m · L(ω) · e^{−jωD}
```

— `L` the TONE one-pole's exact digital response — to within **±0.5 dB** at
every harmonic whose predicted magnitude is above **−30 dB**, at
`m ∈ {0.25, 0.5, 0.75}` and `D ∈ {4.41, 44, 180, 441, 2205}` samples.

**Claim C8 (feedback does not self-oscillate).** At **any** FEEDBACK setting up
to and including ±108/127 (±0.85), at every DELAY, DEPTH, TONE and MODE:

* with no input and a cleared state, the output shall be **exactly zero** for
  60 seconds;
* after a 1-second −6 dBFS burst, the output shall fall **60 dB within 3
  seconds** and the running peak shall never exceed the burst peak by more than
  **11 dB** (the `sqrt(1−g²)/(1−|g|)` figure of §1.6 is +10.9 dB).

**Claim C9 (DC does not accumulate).** After 60 seconds of a 110 Hz saw at
FEEDBACK +127, the DC bin shall be **≥ 70 dB** below the strongest partial.

### 4.4 Modulation

**Claim C10 (pitch deviation follows the knobs).** The measured peak frequency
deviation of a 440.09 Hz sine at MIX 127, MODE `1TAP`, shall be within **±10 %**
of `1200·log₂(1 ∓ 2·A·f₁/fs)` cents for SHAPE TRI and of
`1200·log₂(1 ∓ π·A·f₁/fs)` for SHAPE SINE, over the grid
`A ∈ {44, 190, 441, 882}` × `f₁ ∈ {0.1, 0.5, 2.0}` Hz. **The up and down
deviations shall be measured separately** and shall differ by the amount §1.4
predicts.

**Claim C11 (the interpolation sidebands are bounded).** With a pure sine at
MIX 127, MODE `1TAP`, DEPTH 127, RATE 64, TONE at **maximum** (the worst case):
the total power in all sidebands shall be

* **≥ 26 dB** below the carrier at **8 kHz**;
* **≥ 18 dB** below the carrier at **12 kHz**.

Those are what linear interpolation gives, computed from §1.3's table, and the
claim is set there deliberately: it is a **bar the recommended implementation
passes with no margin**, so a regression shows immediately. 4-point Lagrange
would read approximately 38 dB and 30 dB; if the 12 kHz figure is found audible,
§3.5 says what buying it costs.

### 4.5 Stereo

**Claim C12 (WIDTH decorrelates without collapsing the mono sum).** With a mono
saw in, MIX 127, DEPTH 64, MODE `1TAP`, over 10 seconds:

* inter-channel correlation `ρ` shall be **≥ 0.95 at WIDTH 0** and **≤ 0.40 at
  WIDTH 127**, rising monotonically in between;
* the **mono sum** `(L+R)/2` total power shall be within **1.5 dB** of its
  WIDTH 0 value at every WIDTH **when MIX ≤ 64**, and within **3.0 dB** at
  MIX 127;
* at MIX ≤ 64, **no single harmonic** of the mono sum shall fall more than
  **12 dB** below its WIDTH 0 value.

### 4.6 Through-zero, clicks, clamps

**Claim C13 (through-zero reaches zero).** In MODE `TZF−` at DEPTH 127 with
`D = A/2`, the output shall fall below **−40 dBFS** at the instant the modulated
tap crosses the fixed one, and the lowest measurable notch shall reach below
**50 Hz**. In MODE `1TAP` at the same settings the lowest notch shall be pinned
at `fs/(2·D_min)` and shall **not** go below it — the two measured together are
what proves the mode is doing what its name says.

**Claim C14 (nothing clicks, and nothing zippers).** Each continuous slot swept
0 → 127 over 1 second under a held 110 Hz saw at −6 dBFS:

* output energy above 8 kHz **≤ −60 dBFS**;
* no isolated sample in that high-passed residual exceeding **10×** the
  residual's own RMS.

A click is broadband and sparse; those two numbers together detect it and a
spectrum average alone does not. The same test applies to a MODE change, where
the 20 ms fade of §2.7 is what has to carry it.

**Claim C15 (clamps are visible).** For every `(DELAY, DEPTH, MODE)`, the
effective base delay and depth after the `FM1_FX_CWIN − 8` and `A ≤ 2D` clamps
shall equal what the panel prints. **A clamp the panel does not report is a
fail**, not a note.

---

## 5. The acceptance tests

`dsp/host/saw_probe.cc` provides the measurement API. `saw_response_full(f0, fn,
ctx, &r)` returns per-harmonic gain in dB against an exactly known `1/n`
reference; `saw_response` is the gains-only form. It is additive (no aliasing in
the source), it bin-aligns `f0` so there is zero leakage and no window is needed,
it settles for two full passes before measuring, and **it self-checks against a
flat path**: a pass-through must read 0.000 dB at every harmonic within
0.001 dB, and a constant 0.5× block must read −6.0206 dB everywhere, before any
other number it prints means anything.

### 5.0 Making a modulated delay measurable

Four things must be added, and they are the whole difference between measuring a
filter and measuring this.

1. **Freeze the modulation for every LTI claim.** C2, C6 and C7 are claims about
   a *fixed* comb. Set DEPTH 0 and SLOWDP 0 and the block is linear and
   time-invariant, and `saw_response_full` is exactly valid. Running those tests
   with the LFO moving measures an average of many combs and means nothing.

2. **Bin-align the LFO as well as the fundamental.** For the time-varying claims,
   choose `f0 = fs·M/65536` for integer `M` so that `saw_response_full` computes
   `win = 65536` exactly, and choose `f₁` so that a whole number of LFO cycles
   fits that window. The standard fundamentals are GRANULAR.md's, unchanged:

   | M | f0 | harmonics | use |
   | ---: | ---: | ---: | --- |
   | 163 | **109.69 Hz** | 180 | the primary run |
   | 654 | **440.09 Hz** | 45 | the fast regression |
   | 82 | **55.17 Hz** | 359 | low-frequency and comb-notch work |

3. **Pre-fill the window.** Run `SAW_SETTLE` passes **plus a further
   `FM1_FX_CWIN + D` samples** so the tap window holds the test signal rather
   than silence. A chorus measured before its window has filled reads as a block
   with a hole in its low end, and the hole moves when the settle time changes —
   which is how you tell it apart from a real one.

4. **Report the peak at the Q15 boundary with every result.** If it reaches
   32,767 the measurement is invalid and must say so rather than print a curve.
   **FULL** drive is 31,128 Q15 peak (0.95 FS) for the identity, comb and
   sideband work; **QUIET** is 512 for anything measured through FEEDBACK near
   its top, where the loop accumulates. The same rule as FILTER.md §3.2, for the
   same reason.

### 5.1 The tests

Every test runs the full control it names and **fails on any single position**.
An average across a knob hides exactly the faults this is for. Report the
measured number next to every threshold, every time.

| # | Claim | Setup | Procedure | Pass |
| --- | --- | --- | --- | --- |
| **CA0** | the harness | pass-through | `saw_response_full` at all three f0, then a constant 0.5× block | every harmonic **0.000 ±0.001 dB**; then **−6.0206 dB** everywhere |
| **CA1** | C1 dry identity | MIX 0, every other slot arbitrary, window pre-filled, FEEDBACK ±127 | saw, white noise, full-scale square, 2 s each | `max abs(out − in)` **exactly 0**, as integers |
| **CA2** | C2 integer delay | DEPTH 0, FB 0, `1TAP`, MIX 127, TONE max, `D ∈ {44, 180, 441, 2205}` exactly | per harmonic against the same saw through MIX 0, at 109.69 Hz | **≤ ±0.25 dB** below 16 kHz, total within **±0.1 dB**; discard below −75 dB |
| **CA2b** | C2 half-sample delay | the same, `D ∈ {44.5, 180.5, 441.5}` | per harmonic against `sqrt(1 − 2η(1−η)(1−cos ω))`, η = 0.5 | **≤ ±0.3 dB**; the measured 16 kHz figure printed next to **−7.58 dB** |
| **CA3** | C3 constant in | constant input 0.5 FS, 10 s | Goertzel the DC bin; total AC = total − DC | AC **≤ −80 dB** of DC, at every cell of MODE × DEPTH{0,64,127} × RATE{0,64,127} × WIDTH{0,64,127} × SHAPE × FEEDBACK{−127,0,+127} |
| **CA4** | C4 level vs RATE | saw 109.69 Hz, DEPTH 64, MIX 127, FB 0 | sum of harmonic powers, RATE 0…127 step 1, every MODE | spread **≤ 0.3 dB** |
| **CA5** | C5 level vs FEEDBACK | white noise −12 dBFS, 10 s per point, QUIET drive above ±100 | output RMS, FEEDBACK −127…+127 step 2 | spread **≤ 1.0 dB**; repeat with a saw, spread **≤ 3.0 dB** |
| **CA6** | C6 level vs MODE | saw, MIX 127, DEPTH 64, DELAY 64 | sum of harmonic powers over the six MODEs | spread **≤ 3.0 dB**; DC gain exactly 1.0 (from CA3) |
| **CA7** | C7 comb | DEPTH 0, FB 0, `1TAP` | per harmonic against `(1−m) + m·L(ω)·e^{−jωD}`, `m ∈ {0.25,0.5,0.75}`, `D ∈ {4.41,44,180,441,2205}`, f0 = 55.17 Hz for the long delays | **±0.5 dB** at every harmonic predicted above −30 dB; report the deepest measured notch and its frequency |
| **CA8** | C8 no self-oscillation | cleared state, no input, 60 s, every DELAY/DEPTH/TONE/MODE corner at FB ±127 | peak over the whole run | **exactly 0** |
| **CA8b** | C8 decay | 1 s burst −6 dBFS, FB ±127, then silence | running peak; RMS per 100 ms window | peak **≤ burst + 11 dB**; **−60 dB within 3 s**; monotonically non-increasing after 0.5 s |
| **CA9** | C9 DC | 110 Hz saw, FB +127, 60 s | DC bin vs strongest partial | DC **≥ 70 dB** down |
| **CA10** | C10 pitch deviation | 440.09 Hz sine, MIX 127, `1TAP` | instantaneous frequency by parabolic peak on 4096-sample hops; take the up and down extremes **separately**; grid `A ∈ {44,190,441,882}` × `f₁ ∈ {0.1,0.5,2.0}` × SHAPE ∈ {TRI, SINE} | each within **±10 %** of §1.4's formula; the up/down asymmetry within ±10 % of `log₂(1−x)` vs `log₂(1+x)` |
| **CA11** | C11 sidebands | 8 kHz and 12 kHz sines, MIX 127, `1TAP`, DEPTH 127, RATE 64, TONE 127 | full spectrum; sum all bins that are not the carrier | **≥ 26 dB** down at 8 kHz, **≥ 18 dB** at 12 kHz; print both, and print the crossing rate `2·A·f₁` next to the sideband spacing |
| **CA12** | C12 width | mono saw, MIX 127 then 64, DEPTH 64, `1TAP`, 10 s per point | Pearson `ρ(L,R)`; mono-sum power; mono-sum per harmonic; WIDTH 0…127 step 4 | `ρ ≥ 0.95` at 0, `≤ 0.40` at 127, monotonic; mono sum within **1.5 dB** (MIX 64) / **3.0 dB** (MIX 127); no harmonic more than **12 dB** down at MIX 64 |
| **CA13** | C13 through zero | `TZF−`, DEPTH 127, `D = A/2`, saw in, 1 LFO cycle | minimum 1 ms-window RMS; lowest spectral notch in 20 ms windows | RMS minimum **≤ −40 dBFS**; a notch below **50 Hz**; the same run in `1TAP` must show the lowest notch pinned at `fs/(2·D_min)` and never below |
| **CA14** | C14 no clicks | held 110 Hz saw −6 dBFS; each of MIX, RATE, DEPTH, DELAY, FEEDBK, WIDTH, TONE, SLOWRT, SLOWDP, SPREAD swept 0→127 over 1 s; then each MODE transition | 8 kHz 4th-order highpass; band energy and peak/RMS | band **≤ −60 dBFS**; peak **≤ 10× RMS**. Fails on any single slot — report which |
| **CA15** | C15 clamps | — | for every `(DELAY, DEPTH, MODE)` compare the effective `D` and `A` against §1.9's bounds and against what the panel reports | identical; a clamp the panel does not report is a **fail** |
| **CA16** | the two code paths | — | `dsp/host/fx_equiv.cc` with every new slot in its sweep | `fx_chan_tick` and `fx_chan_block` **sample-identical**. See §7 |

---

## 6. Known failure modes

Each written as **the symptom a player reports**, because that is the form the
bug arrives in and the spec has to connect the two ends.

### 6.1 Metallic ringing on a held note

> *"With the feedback up it starts to ring on one note. It's fine while I'm
> changing chords and then it finds a pitch and sits on it."*

Working as designed, up to a point. A feedback comb has resonances at `k·fs/D`
with a peak gain of `1/(1−|g|)`, and a **latched drone will park a partial on one
and stay there** — on this instrument that is the normal case, not an accident
(§1.6). The three things that separate "resonant" from "broken":

* **the trim.** Without `sqrt(1−g²)` on the input, FEEDBACK is a volume control
  and the ringing is +16.5 dB rather than +10.9 dB at the top of the knob;
* **the TONE pole.** A loop with no loss at the top accumulates the
  interpolator's own error (§1.3), which is broadband and lands as a hiss that
  rings;
* **the cap.** 0.85, not 0.95, for the latched-note reason above.

If the ring **grows** rather than sustaining, the loop gain is above 1 — look at
the trim's table, at a `1/√N` normalisation (§1.8), or at a missing `>> 7` on
the Q7 feedback multiply.

**Test:** CA5 separates "resonant" from "louder"; CA8b separates "sustaining"
from "growing".

### 6.2 Pitch warble on sustained notes

> *"On long notes it sounds out of tune with itself. Turning the rate up makes
> it worse, and turning the depth down fixes it."*

Arithmetic, not a fault, until it exceeds the number in §1.4: `|d'| = 2·A·f₁/fs`
and the deviation is `1200·log₂(1 − d')`. Depth and rate **multiply**, so the
two knobs that each look innocent reach −70 cents together at 10 ms and 2 Hz.
The panel printing both in their own units (ms and Hz) is most of the fix.

A *tick* in the pitch rather than a warble is a different fault and SHAPE is the
diagnosis: a triangle's deviation is constant and reverses discontinuously twice
a cycle (§1.4), which on a drone with no attack to hide in is audible. SINE has
no discontinuity.

If the deviation is **asymmetric by more than §1.4 predicts**, the modulator is
not centred — an LFO in 0…1 rather than ±1, or a depth applied to `|L|`.

**Test:** CA10, with the up and down extremes measured separately.

### 6.3 The effect vanishes in mono

> *"It's lovely in headphones and it disappears on the mono speaker. Worse with
> the width up."*

The mono sum of two taps at `D ∓ m` is `e^{−jωD}·cos(ωm)` — a comb with notches
at `(2k+1)·fs/(4m)`. At WIDTH 127 and full depth the first notch is at **25 Hz**
and the whole band is combed; and because `m` is moving, the comb is moving, so
what is heard is not a static filter but the wet signal flickering in and out.

It is bounded, not fixed: §4.5 allows 1.5 dB at MIX ≤ 64, where the uncombed dry
dominates, and 3.0 dB at MIX 127, where nothing can. **The fix on the player's
side is MIX, not WIDTH**, and the panel should make that reachable.

What *is* a fault: a mono sum that collapses at **WIDTH 0**. At zero offset both
sides are identical and the sum is the signal; anything else means the two sides
are not running the same modulator, or one of them has a sign error.

**Test:** CA12, which measures correlation and mono sum together so the two
cannot be confused.

### 6.4 Gritty, metallic top end that changes pitch with the rate

> *"There's a sort of fizz on the high end. It isn't noise exactly — it moves
> when I turn the rate up."*

The linear interpolator's loss modulating at the sample-crossing rate
`2·A·f₁` Hz, which puts sidebands that far either side of every high partial
(§1.3). At today's maximum settings that is **304 Hz** — far enough to be heard
as a separate tone rather than as a modulation, which is why it reads as grit
rather than as tremolo.

It is a property of the structure, bounded by claim C11 and by the TONE ceiling,
and the only ways to reduce it further are a better interpolator (+16 cycles per
tap-side) or less depth. **It is not a quantisation fault and not a noise floor**:
if the measured sideband spacing does not equal `2·A·f₁`, look elsewhere.

**Test:** CA11, which prints the crossing rate next to the measured spacing so
the two can be compared directly.

### 6.5 Treble that comes and goes with the modulation

> *"The top end breathes. It's slow, about the same speed as the chorus."*

The same mechanism as 6.4 at a much smaller depth, where the crossing rate falls
to a few hertz and the loss is heard as a slow swell rather than as sidebands.
Diagnostic: the breathe is at **twice** the LFO rate for a triangle (both apexes
produce the same `η` excursion) and at the LFO rate for a sawtooth shape.

If the breathing is at the LFO rate with a **triangle** selected, the modulator
is not symmetric — a `p16 < 32768 ? p16 : 65535 − p16` fold with an off-by-one is
the classic, and it is in the code today at `fm1_rack.h:2085`.

**Test:** CA4 catches it as a level that follows RATE; CA11 identifies it.

### 6.6 Zipper noise on a knob

> *"Moving the delay knob makes a crunching sound."* or
> *"There's a faint buzz while I'm turning the mix and it stops when I let go."*

Two different faults. The crunch on DELAY is an **unslewed delay target**: a jump
in read position is a waveform discontinuity, which is broadband. The buzz on
MIX is a **7-bit control applied directly to a gain**: 128 level steps across the
knob, each a small step, which is the textbook zipper and sounds like the knob
rather than like the signal.

§2 says which control needs which — per-sample slew for DELAY and WIDTH,
block-rate one-pole for MIX, DEPTH, FEEDBK, TONE, SLOWDP. FILTER.md §5 gap 8
records that the instrument has **no parameter smoothing anywhere**; this block
is where it stops being theoretical, because here the parameters are delay times.

**Test:** CA14, which fails on any single slot and reports which.

### 6.7 Rumble that builds up under a held note

> *"After about ten seconds of holding a chord there's a low thump underneath
> that wasn't there at the start."*

DC in the feedback loop, multiplied by `1/(1−g)` — 6.7× at the top of the knob.
REVERB.md §2.2 derives it in full. Here the sources are the Q4 packing's
rounding (which is why `fx_line_pack` truncates toward zero and is strictly
contracting), the interpolator's floor on negatives (`fm1_rack.h:699` records
that this is deliberate and that nothing reads the value twice — **which stops
being true the moment there is a feedback path**), and any asymmetric clamp.

The blocker is 10 Hz, first order, **on the feedback term only** so that the
input's own path to the line stays unfiltered and claim C2 holds to DC.

**Test:** CA9. And note that CA3 (constant in, constant out) catches the same
mechanism before it has a loop to grow in.

### 6.8 The effect sounds the same wherever the delay knob is

> *"The top half of the delay knob doesn't do anything."*

A clamp that the panel does not report. `FM1_FX_CWIN` is the ceiling and
`D + A/2 + 8` is what has to fit under it; past that the read is clamped and the
knob is a plateau while the display goes on printing milliseconds that are not
happening. This is **exactly** FILTER.md §4.2 (a tuning table clamped below the
top of its range) and GRANULAR.md §1.2 (a size ceiling the panel must show), and
it is the third time this instrument will have shipped it if it ships again.

**Test:** CA15, and the rule is that a clamp the panel does not report is a fail
rather than a note.

---

## 7. What the current implementation provides

`fx_chan_tick` case `FX_CHORUS` (`fm1_rack.h:2067`), its duplicate in
`fx_chan_block` (`:2371`), the line write guarded by `c->taps` (`:2186`), and the
three slot names in `FM1_FX_PN` (`fm1_route.h:113`). Mapped piece by piece.

| In the code today | What it is in §1 | What has to change |
| --- | --- | --- |
| `c->phase`, one `uint32_t` | the fast LFO's phase (§1.1) | add a second word for the slow modulator, plus `N−1` per-tap offsets derived from it rather than stored |
| `inc = 4870 + p1·575` → **0.05…0.80 Hz** | RATE (§2.2) | `fm1_lfo_inc_q8(p1_q8) >> 8`. The table is 128 entries over **0.01…20 Hz**, exponential, generated, and `K_RATE` already prints it in hertz. This **deletes** code |
| `tri = p16 < 32768 ? p16 : 65535 − p16` | SHAPE, frozen at TRI (§2.11) | `fm1_lfo.h`'s switch and its 1024-point sine table with a guard entry. Keep TRI as the default so no patch changes |
| `d_q8 = (180 << 8) + ((tri·depth·3) >> 8)` | DELAY (constant) + DEPTH (§2.3, §2.4) | `D_slewed + ((A·L₁) >> 12) + ((B·L₂) >> 12)`, with `D` and `A` from exponential tables and `L` in Q12 (§1.9). **The measured range today is 4.08 … 8.40 ms**, not the 4…20 the comment at `:2087` claims — the first thing this specification found |
| `ph = phase + (s ? 0x40000000u : 0u)` | WIDTH, frozen at 90° (§2.6) | `c->width_ph`, slewed. The add is already there; this is the cheapest control in the document |
| `FM1_FX_CWIN 1024` / `FM1_FX_CMASK` | the tap window, 23.2 ms (§1.9) | **4096** (92.9 ms). Costs nothing: `FM1_FX_CSIDE = 8192` already gives each side 8,192 samples and only 1,024 are used |
| `FM1_FX_CSIDE 8192` | where the right side starts | unchanged |
| `if (di > FM1_FX_CWIN − 2u) di = ...` | the edge clamp | margin **8**, matching `FM1_FX_DEDGE`, for the reason `fm1_route.h:305` gives: two is right for a full-rate linear interpolator and nothing else, and this tap is modulated *and* slewed. And the clamp must become **visible** (claim C15) |
| the inlined `r0`/`r1`/lerp | the interpolated read (§1.3) | lift to a shared `fx_cwin_read(line, base, w, d_q8)`. `fx_line_read` (`:703`) is the same four lines against `FM1_FX_LMASK`; the chorus inlines its own only because of the window mask and the side base |
| `fx_line_pack` / `fx_line_get` | Q4, soft clip at 4.0, **truncate toward zero** (§1.9) | unchanged, and its own comment is the argument for why feedback is safe here: "strictly contracting — so anything circulating below the LSB dies instead of sustaining" |
| `c->line.s16[cw] = fx_line_pack(il)` — **the DRY input** | the write (§1.1) | becomes `pack(trim·in + fb·dcblock(y))`. The write is already **after** the read in both paths, so only the written value changes. At FEEDBACK 0, `trim = 1` and `fb = 0` and it is byte-identical to today |
| `c->taps = (t == FX_CHORUS)` (`:1134`) | the flag that says this effect reads the line | unchanged. The chorus is still the only effect that reads the shared line this way |
| `mix >= 127 ? wl : il + (((wl − il)·mix) >> 7)` | MIX (§2.1) | unchanged in form; the `mix` value becomes a smoothed one |
| `fx_chan_set_slot_q8` (`:1347`) — slots 3…15 fall to `default: break` | the dispatcher | CHORUS needs its own branch, the way `FX_IS_VERB` has one at `:1358`. And `fx_chan_set_type` must **replay** every CHORUS slot the way it replays the reverb's seven at `:1181` — otherwise passing a channel through another type and back silently resets MODE and DELAY while the screen goes on printing them (the fault `:1162` records for the delay's MODE) |
| `FM1_FX_PN` / `FM1_FX_PKIND` rows | the panel | twelve names and kinds; two new kinds, `K_CMS` and `K_CMODE`, with `K_DMS`/`K_DMODE` as the precedent |
| **`fx_chan_block`'s duplicate loop** (`:2371`) | — | **both copies change together.** `dsp/tests/test_mix.cc:463` records that "the chorus, which duplicates its loop, needed a whole host tool", and `dsp/host/fx_equiv.cc:27` is that tool. Extending its sweep to the new slots is test **CA16** and is not optional: this is the one effect in the rack with two implementations of its hot loop |
| (nothing) | the slow modulator, feedback, the DC blocker, TONE, the trim table, per-tap phases and rates, the fades, the tap cap | entirely new. ~20 words of state per channel and **no new buffer** |

### What this costs in state

Per channel: a second phase word, two per-tap phase offsets, three per-tap
increment multipliers, a slewed `D`, a slewed width offset, two `fm1_tpt1_t`
(4 words), two DC blocker states (4 words), a Q7 feedback gain, a Q15 trim, a
mode byte and a fade counter — about **20 words**. `fx_chan_t` already carries
the reverb's ten cursors and the delay's dozen; this is smaller than either, and
the 32 KiB line is already allocated and already mostly unused by this effect.

### What must not be done

**The chorus must not borrow the delay's `d_q8`/`d_tgt` pair.** They are in the
same struct and they slew the same way and they mean different things: the
delay's tap is one mono read at `FS >> d_sh` with a staging hysteresis
(`fm1_fx_delay_stage`), and this one is `N` stereo reads at the full rate inside
a 4,096-sample window. Sharing the fields would put two sets of invariants on
one pair of words, which is the mistake §6 of GRANULAR.md spends a page refusing
for the shimmer. New fields.

---

## 8. Index of claims

| Claim | What it says | Test |
| --- | --- | --- |
| C1 | dry path at MIX 0 is bit-exact | CA1 |
| C2 | at DEPTH 0 the wet is the input delayed by `D`: ±0.25 dB integer, ±0.3 dB against the interpolator's closed form at η = 0.5 | CA2, CA2b |
| C3 | a constant in gives that constant out: AC ≤ −80 dB, at every setting | CA3 |
| C4 | level is independent of RATE: ≤ 0.3 dB | CA4 |
| C5 | level is independent of FEEDBACK: ≤ 1.0 dB on noise, ≤ 3.0 dB on a saw | CA5 |
| C6 | level is independent of MODE: ≤ 3.0 dB; DC gain exactly 1.0 | CA6, CA3 |
| C7 | the comb matches `(1−m) + m·L(ω)e^{−jωD}` to ±0.5 dB | CA7 |
| C8 | no self-oscillation at ‖FEEDBACK‖ ≤ 0.85; −60 dB in 3 s; peak ≤ +11 dB | CA8, CA8b |
| C9 | DC ≥ 70 dB below the strongest partial after 60 s at full feedback | CA9 |
| C10 | pitch deviation is `1200·log₂(1 ∓ 2Af₁/fs)` within ±10 %, asymmetry included | CA10 |
| C11 | interpolation sidebands ≥ 26 dB down at 8 kHz, ≥ 18 dB at 12 kHz | CA11 |
| C12 | WIDTH decorrelates (ρ ≤ 0.40) without the mono sum falling more than 1.5 dB at MIX ≤ 64 | CA12 |
| C13 | `TZF−` nulls below −40 dBFS and its lowest notch reaches below 50 Hz; `1TAP`'s does not | CA13 |
| C14 | no knob and no MODE change clicks: ≤ −60 dBFS above 8 kHz, peak ≤ 10× RMS | CA14 |
| C15 | every clamp is printed | CA15 |
| — | the per-sample and block paths are sample-identical | CA16 |
