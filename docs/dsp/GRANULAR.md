# The sprayer — granular overlap-add, reference specification

This block does not exist yet. That is the reason to write this first: every
other document in this directory was written after a player found the fault,
and each one records a number that nobody had committed to before the code was
written. This one commits to the numbers first.

What is being specified is a **granular sprayer**: a circular buffer of recent
input, read back by a handful of independently windowed grains whose size,
transposition, start position and direction are controls rather than
constants. At its identity settings it must be a wire. At its extremes it is a
pitch shifter, a freezer, a diffuser and a cloud, and it has to be all of them
out of one structure because there is one structure's worth of cycles.

There is already a two-grain granular engine in the instrument — the shimmer's
octave-up shifter, `fx_sh_tick` in `dsp/engine/fm1_rack.h`. It is the K = 2,
r = 2, spray = 0, triangular-window special case of everything below. §6 maps
it onto this document piece by piece and says what would have to be
generalised. It also says, in as many words, that **it must not be**: the
shimmer stays a separate code path.

```
dsp/engine/fm1_rack.h       fx_sh_tick / fx_sh_tap / fx_sh_win — the two-grain
                            shimmer this generalises, and does not replace
dsp/engine/fm1_route.h:229  FM1_FX_LINE 16384 — the whole of the grain source
dsp/engine/fm1_route.h:310  FM1_FX_DSPAN — how the delay buys time by slowing down
dsp/engine/fm1_lfo.h:68     fm1_lfo_rand — the xorshift32 the spray draws from
dsp/host/saw_probe.cc       saw_response / saw_response_full — §4 is written for it
```

> **Licence.** Everything cited below is published literature: Gabor (1946,
> 1947), Xenakis (*Formalized Music*, 1971), Roads (*Microsound*, MIT Press,
> 2001), Truax (CMJ 12(2), 1988), Jones & Parks (CMJ 12(2), 1988), Allen &
> Rabiner (Proc. IEEE 65(11), 1977) and the COLA/WOLA conditions as stated in
> Smith's *Spectral Audio Signal Processing*. Their formulae are facts and may
> be stated and implemented freely. `references/` holds GPL-3.0 firmwares,
> and **JIANT** ships a granular effect on this very chip; it may be read for
> ideas and named, and **no line of it, and no transcription of one, may reach
> `dsp/` or this document.** `dsp/` is MIT and stays GPL-free. See
> `docs/LICENSE_REGISTER.md`.

---

## 0. Why overlap-add, and why not the other two

There are three ways to change the playback rate of a buffer without changing
its pitch, or the pitch without the rate, and only one of them fits here.

* **A phase vocoder** is the correct answer and costs an FFT, a magnitude, an
  atan2 and a resynthesis per hop, against fixed point, no 64-bit division and
  about 1,360 spare cycles a frame (§5). It is not a close call.
* **A pitch-synchronous method** (PSOLA) tracks the period of the input and
  places grains on it. It is cheap and it is superb on a monophonic voice. It
  needs a pitch estimate, and this instrument is a drone machine whose normal
  input is three detuned oscillators through a resonant filter — there is
  frequently no single period to find, and the failure when there is not is
  not graceful.
* **Asynchronous overlap-add** — Gabor's acoustic quanta, which Xenakis put to
  music and Truax first ran in real time — needs no analysis at all. It reads
  the buffer at whatever rate it likes and crossfades between overlapping
  reads so the reader's wraparound is never heard. Its artefacts are known,
  bounded and listed in §2.5 and §5.

Overlap-add is also the only one of the three whose identity case is free: set
the read rate to the write rate, the spray to zero and the windows to sum to
one, and the arithmetic collapses to a delay. That matters more than it looks
(§3.1), because a block that cannot be a wire is a block that colours every
patch it is in.

Gabor's framing is still the useful one. A grain is a short windowed fragment —
an "acoustic quantum" — and a sound is a cloud of them. The window is not a
nicety bolted on to stop clicks; it is what localises the quantum in time and
sets its bandwidth, and the uncertainty relation between the two is the whole
character of the effect. Roads' *Microsound* gives the working range: below
about 1 ms a grain has no identity and you hear only the grain rate; from about
1 to 10 ms it has a pitch and a formant but no timbre; above about 100 ms it
has stopped being a grain and become a tape loop. The SIZE control in §2.1
spans all three regions on purpose.

---

## 1. The reference algorithm

### 1.1 The structure

```
        in ──┬──────────────────────────────────────────────► dry
             │
             ▼
      ┌────────────┐      write head, +1 sample per sample
      │ (1-fb)·x + │─────────────────────┐          (FREEZE stops this,
      │   fb·y     │                     │           and nothing else)
      └────────────┘                     ▼
             ▲              ┌──────────────────────────────┐
             │              │  CIRCULAR BUFFER 16384 int16 │
     ┌───────┴──────┐       │        371.5 ms @ 44.1 kHz   │
     │ DC blocker + │       └──┬────┬────┬────┬────┬───────┘
     │ damping LP   │          │    │    │    │    │
     └───────▲──────┘          ▼    ▼    ▼    ▼    ▼        K read taps,
             │              ┌─────┐┌────┐┌────┐┌────┐┌────┐ each with its own
             │              │ G1  ││ G2 ││ G3 ││ .. ││ GK │ Q16 read
             │              └──┬──┘└──┬─┘└──┬─┘└──┬─┘└──┬─┘ accumulator
             │                 │      │     │     │     │
             │              ×w(φ1) ×w(φ2) ×w(φ3)  ..  ×w(φK)
             │                 │      │     │     │     │
             │                 └──────┴──┬──┴─────┴─────┘
             │                           ▼
             │                   ┌───────────────┐
             └───────────────────┤  × 2/K  (or   │──────────────► wet
                                 │   sqrt(2/K))  │
                                 └───────────────┘
```

One buffer. K grains. Every grain is a **windowed read at its own rate from
its own start position**, and the output is their sum, scaled once by a
normalisation that depends only on K and on the window shape.

Grain *k* is born at output sample `n₀`, lives for `L` output samples, and
produces

```
    gₖ[n] = w( (n - n₀) / L ) · x[ p₀ + r·(n - n₀) ]        n₀ ≤ n < n₀ + L
```

where `p₀` is its start position in the buffer, `r` its read-rate ratio and
`w` the window. `x[·]` is read with linear interpolation because `r·(n - n₀)`
is not an integer. Births are spaced by the **hop** `H = L / K`, so there are
always exactly K grains alive.

**Every one of `L`, `r`, `p₀`, the window shape and the direction is latched
at birth and immutable for the grain's life.** This is the single rule that
makes the control set in §2 click-free, and it is stated once here rather than
repeated under each knob.

### 1.2 Read rate and transposition

A grain whose read pointer advances `r` buffer samples per output sample
plays the recorded material at `r` times its original rate, which multiplies
every frequency in it by `r`:

```
    semitones  s = 12 · log₂(r)            r = 2^(s/12)
    cents      c = 1200 · log₂(r)
```

`r = 2` is `+12` semitones — the shimmer's case, and the reason the shimmer's
read "runs twice as fast as the write". `r = 0.5` is `−12`. `r = 1` is no
shift at all and is the identity case of §3.1.

Three facts follow immediately and all three are load-bearing:

* **The buffer is consumed at `r` times the output rate.** A grain of `L`
  output samples reads `r·L` consecutive buffer samples. It is not free to
  make both the grain and the shift large.
* **The grain's delay changes at `(r − 1)` samples per output sample.** Above
  unity the read closes on the write head; below unity it falls behind it.
  The grain must not reach the write head from either side — crossing it is
  the "input leaked into the wet" fault `FM1_FX_DEDGE` exists to prevent in
  the delay, and here it is a hard click rather than −32 dB of leakage.
* **The ratio is a ratio of rates, not of absolute rates.** If the buffer is
  ever run at a reduced sample rate (§1.8) the transposition is unchanged,
  because read and write are both in the reduced time base. This is
  non-obvious and it is the one thing the reduced-rate trade does not cost.

From the second point, the size ceiling:

```
    L ≤ ( B − 2M − S ) / max( |r − 1|, ε )        forward
    L ≤ ( B − 2M − S ) / ( 1 + r )                reversed
```

`B = 16384`, `M = 64` samples of margin (interpolator, spray quantisation and
anything that later modulates a tap — the delay learned at `FM1_FX_DEDGE` that
a margin of two is for a full-rate linear interpolator and nothing else), `S`
the spray range in force. With `S = 0`:

| PITCH | r | longest grain | at 44.1 kHz |
| --- | --- | ---: | ---: |
| 0 | 1.000 | 16,256 (the buffer) | 368.6 ms |
| +5 | 1.3348 | 48,554 → clamped to 16,256 | 368.6 ms |
| +12 | 2.000 | 16,256 | 368.6 ms |
| +19 | 2.9966 | 8,141 | 184.6 ms |
| +24 | 4.000 | 5,418 | 122.9 ms |
| −12 | 0.500 | 32,512 → clamped | 368.6 ms |
| 0, reversed | −1.000 | 8,128 | 184.3 ms |
| +12, reversed | −2.000 | 5,418 | 122.9 ms |

The clamp is applied **at birth**, and the panel must show the effective size
rather than the requested one. FILTER.md §4.2 is the precedent: a clamped
table silently turns the top of a knob into a plateau, the display keeps
printing numbers that are not happening, and the knob looks right and sounds
wrong. The fix there was range; here the range is a hardware fact, so the fix
is to say so on the screen.

### 1.3 Why grains must overlap, and how much

A window that is zero at both edges is the only kind that cannot click
(§1.4). A single such grain therefore produces silence at its own edges, so
one grain at a time is 100 % amplitude modulation at the grain rate — a
buzz at `fs/L`, not an effect. **Continuity requires that the windows sum to a
constant**, which is the constant-overlap-add (COLA) condition:

```
    Σₖ w( (n - kH)/L )  =  constant,  for all n          H = L/K
```

For every window in §1.4 this holds exactly when **K is an integer ≥ 2**, and
the constant is `K/2` — because a window with `∫w = L/2` summed at hop `H`
gives `(1/H)·∫w = L/(2H) = K/2`. Hence the `2/K` normalisation in §1.1, which
is exact, is a table of five entries, and is the whole of claim G3.

**K = 2 is the minimum and it is not merely sufficient, it is the natural
one**: at K = 2 the two grains are exactly half a window apart, which is the
pair of taps the shimmer already runs. K is not continuous. A non-integer
overlap does not satisfy COLA at any hop and produces level ripple at the
grain rate that no normalisation can remove, so **DENSITY selects an integer
K from {2, 3, 4, 6, 8}** and prints it.

### 1.4 The window, and the choice that depends on SPRAY

This is the part that is usually got wrong by copying, because the correct
answer is different in the two cases this block has to cover, and the two
cases are distinguished by a control.

Let `w(u)` be the window over `u ∈ [0,1]`. The two conditions are:

```
    amplitude-complementary (COLA)    Σ w        = const
    power-complementary     (WOLA)    Σ w²       = const
```

**They are not the same condition and no window satisfies both at the same
overlap.** Which one is correct depends on whether the overlapping grains are
**correlated** or not.

* **Correlated grains add in amplitude.** Two taps reading the same recording
  at nearby positions are, to the extent their offsets are small compared with
  the signal's period, the same waveform. Their instantaneous values add
  arithmetically, so the thing that must stay constant is `Σ w`. This is the
  shimmer's case and the comment above `FX_SH_B` states it correctly: "constant
  amplitude rather than constant power, which is correct here because the two
  taps are the same signal at different delays and correlate rather than add in
  quadrature."
* **Decorrelated grains add in power.** Grains sprayed to random positions
  hundreds of milliseconds apart are, statistically, independent. Independent
  signals add in RMS, not in amplitude, so the thing that must stay constant is
  `Σ w²`. Use an amplitude-complementary window here and the level **dips**
  wherever two grains cross.

At 50 % overlap the two correct windows are one line apart:

| Window | `w(u)` | `Σ w` at K=2 | `Σ w²` at K=2 | correct for |
| --- | --- | --- | --- | --- |
| Triangular | `1 − abs(2u − 1)` | **1 exactly** | 0.5 … 1.0 (3.0 dB) | correlated |
| Hann (raised cosine) | `sin²(πu)` | **1 exactly** | 0.5 … 1.0 (3.0 dB) | correlated |
| Sine (√Hann) | `sin(πu)` | 1.0 … 1.414 (3.0 dB) | **1 exactly** | decorrelated |

The sine window's power-complementarity is `sin²θ + cos²θ = 1`, which is
exact at every phase and is the reason it, and not Hann, is the constant-power
choice. The 3.0 dB figure in each wrong cell is the full extent of the error:
**using the wrong window costs exactly 3 dB of ripple at the grain rate**, and
that ripple is the "pumping" symptom in §5.2.

Prefer **Hann over triangular** for the correlated case. Both are exactly
COLA; Hann is continuous in its first derivative where the triangle is not, so
its spectral sidelobes fall at 18 dB/octave against the triangle's 12, which
shows up directly as a lower grain-rate sideband floor (claim G5). The shimmer
uses a triangle and keeps it — see §6.

**The window therefore follows SPRAY.** With `a ∈ [0,1]` derived from the
SPRAY knob, the window used is

```
    W(u) = w² + a·(w − w²)  =  w·( w + a·(1 − w) )         w = sin(πu)
```

`a = 0` gives Hann (amplitude-complementary, correct at SPRAY 0 where every
grain reads the same place), `a = 1` gives the sine window (power-
complementary, correct at full spray where they do not). One table of
`sin(πu)` serves both, 257 entries in Q15, linearly interpolated from a Q32
window phase.

At intermediate `a` neither condition holds exactly. The worst case is `a =
0.5`, where `Σ W` ranges 1.000 … 1.207 (**1.63 dB**) and `√(Σ W²)` ranges
0.854 … 1.000 (**1.38 dB**). Both are bounded by **1.7 dB** and both are
exactly zero at the ends. A 128-entry normalisation table, one gain per SPRAY
position, generated offline against the measured mid-blend ripple, halves this
to under 0.9 dB and costs one multiply at block rate; it is recommended and it
is not required.

**Build the blended window once per block, not once per grain.** When SPRAY
moves, rebuild the 257-entry table into RAM; otherwise reuse it. This is the
same discipline as the filter's coefficient solve — "once per block, never per
sample" — and it is what keeps the per-grain cost at §5's 33 cycles instead of
39.

### 1.5 Spray

SPRAY randomises the **start position only**, at birth only, by a whole number
of samples:

```
    p₀ = head − d_base − ( rand() mod S )          S = spray range, samples
```

Three requirements, each of which is a bug if violated:

* **Whole samples.** The fractional part of a grain's read position must come
  only from the pitch ratio. If spray contributes a fraction, then at `r = 1`
  the interpolator is no longer a pass-through — a linear interpolator at
  phase 0.5 is `cos(ω/2)`, which is **−7.7 dB at 16 kHz** at 44.1 kHz — and the
  identity claim G1 fails for a reason that has nothing to do with granulation.
* **At birth only.** A position that moves inside a grain is a jump in the
  middle of a windowed read, which is a click the window cannot hide because
  the window is at full gain in the middle.
* **From one generator, advanced once per birth.** `fm1_lfo_rand` (xorshift32,
  `dsp/engine/fm1_lfo.h:68`) is already in the engine and is the right
  generator: it is five instructions, it has no zero fixed point, and its only
  job is to sound unrelated to itself. One draw per birth serves the position,
  the pan and anything else randomised; splitting it into several generators
  buys correlation between them, not independence.

SPRAY 0 means every grain starts at the same `d_base` — all K grains read the
same material at the same offset, correlated, and the engine is a pitch
shifter. SPRAY 127 means the range is the whole buffer less the margins, so
the grains read positions up to 368 ms apart, decorrelated, and the engine is a
cloud. SPRAY is therefore the knob that selects the window law in §1.4, and
doing so from any other control would be wrong.

### 1.6 Feedback, and what it needs that a delay does not

With FEEDBACK above zero the buffer is written with `(1 − fb)·x + fb·y`
instead of `x`. At `r = 1` this is an ordinary diffuse delay. At `r ≠ 1` every
lap transposes again, which is the shimmer's climbing-octaves behaviour and is
the point of the control.

Two things are mandatory and neither is needed by the plain delay:

* **A DC blocker in the feedback path**, first order, corner 10 Hz
  (`y = x − x₋₁ + R·y₋₁`, `R = 1 − 2π·10/fs = 0.998575` at 44.1 kHz). REVERB.md
  §2.2 derives why any unity-at-DC loop accumulates offsets by `1/(1 − k)`, and
  its gap 12 names the shimmer specifically as "the one block in the loop that
  can generate DC and low-frequency junk the input never had". A pitch shifter
  does: a windowed read of an offset signal is an offset signal multiplied by a
  window, and the window has a mean.
* **A one-pole lowpass in the feedback path**, fixed, corner ≈ 4 kHz. Upward
  transposition piles content toward Nyquist on every lap and there is nothing
  else to stop it. The shimmer's `FM1_RV_KLPS = 0.90` carries the same
  reasoning in its comment and the same warning: too much damping and the
  shifted content is eaten after two passes, leaving a dull delay rather than a
  shimmer.

**FEEDBACK tops out at 0.92, not 1.0.** The loop is not a clean geometric
series — each lap is transposed and rewindowed, so the per-lap gain is not the
knob value — and the shimmer's own history is the argument: summing the shifted
tap in rather than crossfading it put the loop total at 1.34 and it reached the
rail in six seconds.

### 1.7 Fixed point

`dsp/` is integer only: no float, no 64-bit division. A 64-bit multiply is
fine and is used for nothing here.

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| buffer samples | int16, Q4-packed as the delay's | 13 bits for a 1.0 signal ≈ **78 dB**, the floor every tolerance in §4 is set against |
| read accumulator | Q16 in uint32 | 14 bits of buffer + 16 of fraction = 30; the fraction must resolve better than the 8 bits `fx_sh_tap` uses, because a grain's phase accumulates for up to 16,256 samples and 8-bit steps would drift 1/256 sample per sample |
| read increment `r` | Q16, signed | 1/65536 is **0.026 cents** at r ≈ 1 — three orders below the ±1 cent claim G6 |
| window phase | Q32 | increment `2^32 / L` from a 128-entry table, so no division runs per sample |
| window values | Q15 | 0.003 % amplitude step; the window multiply is the last one before the sum |
| `2/K`, `√(2/K)` | Q15 | five entries each, exact |
| the sum | Q4 line scale, 32-bit | the same accumulator width the reverb uses, with the same `fx_rv_sat` ceiling |

**Round on the way out, never floor.** FILTER.md §1.7 has paid for this in
five files; here the consequence is a DC offset multiplied by K and then fed
back, which §1.6's blocker would have to remove on every lap instead of never.

**The buffer length must stay a power of two.** `FM1_FX_LINE` is 16384 and
`FM1_FX_LMASK` already exists; a mask is one instruction where a modulo is a
division, and the division is the thing that is not available.

### 1.8 Running the buffer slower — what 371 ms costs, and what more would cost

`FM1_FX_LINE` is 16,384 int16 per channel, which is **371.5 ms** of grain
source at 44.1 kHz. That is the entire budget and it cannot be grown: the
delay's header records that reaching 1.49 s by enlarging the line is what
Felucca, SLOOP and hortator each do with a 65,536-sample line, 128 KiB for one
mono delay, and `.pool` has nothing like it.

The delay's answer is `fm1_fx_delay_stage`: run the line at a reduced rate for
longer times. `FM1_FX_DSPAN(sh)` gives `(16384 − 8) << sh` full-rate samples —
0.37 s, 0.74 s, 1.49 s at `FS`, `FS>>1`, `FS>>2`. The same trade is available
here and it costs more here than it does there.

| Rate | Source | Bandwidth | What it costs a sprayer specifically |
| --- | --- | --- | --- |
| `FS` | 371 ms | full | nothing |
| `FS>>1` | 743 ms | ~11 kHz | a real decimator and interpolator in the wet branch; grain-rate sidebands move an octave down, so a buzz becomes a warble |
| `FS>>2` | 1.49 s | ~5.5 kHz | the above, and **upward transposition stops working** |

The last row is the one that decides it. **An interpolating read at ratio `r`
is a resampler, and it needs its source band-limited to `Nyquist/r` before the
shift, not after.** At `FS>>2` the buffer's Nyquist is 5.5 kHz; at `r = 2`
every partial above 2.75 kHz folds down into the middle of the band, and it
folds *downward*, into the region nothing masks. REVERB.md T8 already records
what the available decimator achieves — a `[1,2,1]/4` kernel is about −10 dB at
15 kHz against a −40 dB bar — so this is not a filter that can be tightened
cheaply.

**The sprayer therefore runs at the full rate, and SIZE tops out at 368 ms.**
If a longer source is wanted later it gets a LONG mode that runs the buffer at
`FS>>1` and **clamps PITCH to ≤ 0**, where the resampler's band-limiting
requirement is satisfied by the source's own bandwidth. That is a defensible
control; it is not this one, and it would need its own row in §3.

---

## 2. The controls

Seven. Each row says what it does at both ends, and each has a **must not**,
because every one of them is a knob that a player will move while a drone is
sounding.

### 2.1 SIZE — the grain length

| | |
| --- | --- |
| **Range** | 2 ms (88 samples) to 368 ms (16,256), exponential, ≈ 70 cents per step |
| **At 0** | 88 samples. Below Roads' 10 ms threshold a grain has no timbre: you hear its *rate* as a pitch (at K = 2 the hop is 44 samples, 1,002 Hz) and its *bandwidth* as a formant. This is the pulsar region and it is a legitimate sound, not a degenerate one. |
| **At 127** | 16,256 samples, the whole buffer less margins. One grain is most of a bar; the effect reads as a soft loop rather than as granulation, and SPRAY becomes the only thing distinguishing the grains from one another. |
| **Must not** | **click.** A SIZE change takes effect at the next birth and never inside a living grain (§1.1). |
| **Must not** | **change the level.** The `2/K` normalisation depends on K alone; if the measured level moves with SIZE, the window is not COLA (claim G3, test A2). |
| **Must not** | **silently stop.** Where §1.2's ceiling binds, the effective size is clamped and the panel shows the clamped value. |

### 2.2 PITCH — the read-rate ratio

| | |
| --- | --- |
| **Range** | −24 … +24 semitones, **quantised to whole semitones**, `r = 2^(s/12)` from a 49-entry Q16 table |
| **At −24** | `r = 0.25`. Two octaves down, four times the material per grain, the grain becomes a slow sweep through the buffer. |
| **At +24** | `r = 4`. Two octaves up; the size ceiling bites hard (122 ms) and the grain-rate sidebands are at their widest. |
| **Must not** | **be continuous.** See below. |
| **Must not** | **re-tune a living grain.** A ratio change mid-grain is a step in the read velocity, which is a frequency discontinuity — heard as a chirp, not as a click, and therefore harder to attribute. |

**The case for quantising to semitones on an instrument that plays drones.**
A 7-bit knob across four octaves is 48 semitones in 128 positions: 2.7 clicks
per semitone, so a continuous mapping offers a third of a semitone of
resolution and nothing musical in between. That alone would be an argument for
quantising. The drone argument is stronger and goes the other way from the
usual one.

This instrument's normal output is sustained and harmonic. The sprayer's wet
signal is mixed against the dry, which is the same note. Two sustained tones
`c` cents apart beat at `f·(2^(c/1200) − 1)` Hz: at 440 Hz, **1 cent is a
0.25 Hz beat** — one full cycle every four seconds, which on a drone is not a
detuning, it is an event. Anything that is not an exact interval will be heard
as a slow swell, and the player will hear it as the *effect* being unstable
rather than as the *tuning* being off by a knob click.

So PITCH quantises, the table is exact to 0.026 cents (§1.7), and an unquantised
mode is **not** offered as a hidden fine layer. If detuned grains are wanted
later they are a separate control (a DETUNE in cents, spread across the K
grains) with its own specification, for the same reason FILTER.md gives for
self-oscillation: a thing that is a feature must not arrive as a side effect of
a knob that claims to do something else.

### 2.3 SPRAY — the start-position randomisation

| | |
| --- | --- |
| **Range** | 0 … 16,128 samples (0 … 366 ms), exponential, and it also drives the window blend `a` of §1.4 |
| **At 0** | Every grain starts at the same offset. Grains are correlated, the window is Hann, the engine is a pitch shifter and its output is deterministic. |
| **At 127** | Start positions uniform over the whole buffer. Grains are decorrelated, the window is the sine window, the engine is a cloud, and the output is a different signal on every run. |
| **Must not** | **change the level.** Correlated at one end, decorrelated at the other, and the window law changes with it precisely so that the level does not (claim G4, tests A2 and A2b). |
| **Must not** | **move a living grain** (§1.5). |
| **Must not** | **introduce a fractional offset** (§1.5) — that is claim G1's failure mode wearing a different hat. |

### 2.4 DENSITY — the overlap count K

| | |
| --- | --- |
| **Range** | DENSITY 26…127 → **K ∈ {2, 3, 4, 6, 8}**, printed. DENSITY 0…25 is **SPARSE** (below). |
| **At K = 2** | Minimum continuous overlap. Cheapest, and the most audible grain rate — the sidebands are at `fs/H` with nothing filling the gaps. |
| **At K = 8** | Eight grains alive at once. Smooth, expensive (§5), and the grain rate is four times higher and four times quieter. |
| **SPARSE** | Births at random intervals with a mean hop longer than L: a thinning cloud of separate grains with silence between them. This is Truax's asynchronous granulation and it is the low extreme the knob should have. **The constant-level claims G3/G4 do not apply in SPARSE** and §4 does not test it against them; what is claimed there is the *mean* level over one second, within ±1.5 dB of the K = 2 level at the same density setting. |
| **Must not** | **change the level** across K (claim G3). The `2/K` and `√(2/K)` factors are exact, so any measured change is a window or normalisation fault, not a rounding budget. |
| **Must not** | **take effect mid-grain.** Raising K starts new grains; it never retunes or re-windows a living one. Lowering K lets the surplus grains finish and does not kill them. |
| **Must not** | **exceed 8.** DENSITY is modulatable, so the per-channel cost has to be bounded by the control's range rather than by what is patched (§5). |

### 2.5 FEEDBACK — how much of the output is rewritten

| | |
| --- | --- |
| **Range** | 0 … 0.92 (§1.6) |
| **At 0** | The buffer holds the input and nothing else. |
| **At max** | A regenerating texture; with PITCH up, a climbing one. |
| **Must not** | **run away.** Claim G8: a one-second burst into FEEDBACK 127 and PITCH +12 must never exceed the burst's own peak by more than 3 dB, at any setting, ever. |
| **Must not** | **accumulate DC** — the blocker of §1.6 is inside the loop, not on the output. REVERB.md §2.2 is the full argument and it applies here unchanged. |
| **Must not** | **brighten with each lap.** The fixed 4 kHz lowpass is what stops the upward shift piling into Nyquist. |

### 2.6 FREEZE — stop writing

| | |
| --- | --- |
| **Range** | off / on |
| **On** | The write head stops. The grains keep running over the material that was there, for ever. |
| **Off** | The write head resumes **at the same position**. |
| **Must not** | **alter the level.** Not by a makeup gain, not by a re-normalisation, not by a crossfade. Claim G7 is ±0.3 dB over 120 seconds and the expected answer is 0.00. |
| **Must not** | **reset anything.** Not the grain phases, not the window phases, not the write pointer, not the RNG. A pointer reset puts a step in the buffer that every grain crossing it will read. |
| **Must not** | **be implemented by muting the input.** Muting leaves the write head running, so the frozen material is overwritten with silence and the texture fades out over one buffer. This is the commonest way to get FREEZE wrong and the symptom — "freeze works but it dies after a third of a second" — names its own cause. |
| **Must not** | **drift in pitch.** Claim G7: better than 1 cent over 120 s. A frozen grain engine is a fixed-rate reader of a fixed buffer; any drift is an accumulator losing bits. |

### 2.7 REVERSE — negate the read direction

| | |
| --- | --- |
| **Range** | off / on |
| **On** | The read increment is `−r`. The grain plays its material backwards at the same transposition. |
| **Must not** | **transpose.** Reversing changes direction, not rate: a reversed grain at PITCH 0 is at PITCH 0. If the measured partials move, the increment and the ratio have been confused. |
| **Must not** | **change the size ceiling silently.** Reversal moves the read away from the write head at `(1 + r)` instead of `(r − 1)`, so the ceiling halves at PITCH 0 and the clamp of §1.2 applies with the same visibility rule. |
| **Must not** | **flip a living grain.** Latched at birth like everything else. |

---

## 3. Expected behaviour

Nine claims. Each is a number and §4 says how to measure it. Throughout, `B` is
the buffer (16,384), `L` the grain length in samples, `K` the overlap, `H = L/K`
the hop and `r` the pitch ratio.

### 3.1 The identity case

**Claim G1.** At **SPRAY 0, PITCH 0, REVERSE off, FEEDBACK 0, DENSITY any K ≥
2, SIZE any**, the wet output shall equal the input delayed by `d_base`, to
within **±0.25 dB per harmonic** below 16 kHz and **±0.1 dB** in total energy.

**Claim G1a (the dry path).** At MIX 0, `out[n] == in[n]` for every sample,
**exactly**, as integers. No tolerance. This is the directory's standing rule
and it is the cheapest claim here to satisfy and the easiest to break.

G1 is not stated as bit-exactness and the reason is worth writing down, because
"close enough" is how the other four faults in this directory got in. Two
things stand between a `r = 1` grain engine and sample equality, and both are
accounted:

* **The buffer is Q4-packed int16** exactly as the delay's is. A 1.0 signal
  keeps 13 bits ≈ 78 dB. That is the floor, and it is why §4 discards any
  harmonic measured below −75 dB.
* **The window multiply rounds**, K times per sample, into a Q4 accumulator.
  With `Σ w = 1` exactly and symmetric rounding the errors are zero-mean and
  bounded by K/2 LSB of the accumulator.

What must **not** contribute is the interpolator. At `r = 1` with whole-sample
spray (§1.5) the fractional read phase is identically zero and the linear
interpolator degenerates to a copy. **If G1 fails with a high-frequency tilt,
the fraction is not zero** — and a tilt of −7.7 dB at 16 kHz is the signature
of a half-sample phase, not of granulation.

### 3.2 Level is independent of DENSITY, SIZE and SPRAY

**Claim G2 (COLA, exactly).** With a **constant** input and the
amplitude-complementary window (SPRAY 0), the output shall be that same
constant. Total AC energy **≤ −60 dB** relative to the DC level, at every SIZE,
every K, and every PITCH including reversed.

This is the sharpest test in the document and it is worth seeing why. A
constant read at any rate, from any position, in either direction, is the same
constant. So the signal path contributes nothing and the measurement is purely
`Σ W(u) = 1`. Any AC at all is a window fault, a normalisation fault, a
boundary fault or a birth-scheduling fault, and the frequency of the AC says
which: at `fs/H` it is the overlap; at `fs/L` it is the window's own shape; at
anything else it is the scheduler.

**Claim G3 (level vs DENSITY and SIZE).** With a bin-aligned saw at PITCH 0,
SPRAY 0, the total measured output power shall not vary by more than **0.1 dB**
across the whole grid of SIZE 0…127 × K ∈ {2,3,4,6,8}.

**Claim G4 (level vs SPRAY).** With white noise at −12 dBFS, output RMS shall
be within **±0.3 dB** of input RMS at SPRAY 127 (power-complementary window),
and within **±1.7 dB** at every intermediate SPRAY, at every K and SIZE.

G3 and G4 are different claims and both are needed, in exactly the way
FILTER.md's P1 and P3 are. G3 can hold at SPRAY 0 while G4 fails, if the window
law does not follow SPRAY. G4 can hold while G3 fails, if the `2/K` table is
wrong in a way noise averages over.

### 3.3 Transposition

**Claim G5.** At ratio `r`, every input partial at `f` shall appear at
**`r·f` within ±1 cent** for the exact ratios `r ∈ {0.25, 0.5, 2, 4}`, and
within **±5 cents** for every other semitone, at every SIZE and K.

**Claim G6 (the shape survives).** After normalising out one overall gain, the
transposed partial amplitudes shall follow the input's `1/n` profile to within
**±1.5 dB** per partial, for the first 16 partials.

The one overall gain is not a loophole, it is a stated property of the method:
**an overlap-add shifter is not unity.** Where the two correlated taps cross
they partially cancel, by an amount that depends on the signal's period against
the hop. The shimmer's is measured — `make -C dsp verb` reads 0.858 on a 220 Hz
tone, −1.33 dB — and `FM1_RV_SHMK = 1.14` is the makeup, deliberately set below
the 1.166 that would cancel it exactly. Claim G6 says the shifter must not
*colour*; it does not say it must be unity, because at `r ≠ 1` it cannot be.

**Claim G7 (the unshifted signal must not leak).** At `r ≠ 1` and SPRAY 0, the
energy remaining at the **original** partial frequencies, where those are not
also output frequencies, shall be **≥ 25 dB** below the corresponding shifted
partial. Leakage here means a window that does not reach zero at its edges, or
a hop that leaves a hole, and it sounds like the effect is "not shifting all of
it" rather than like a fault.

### 3.4 Grain boundaries

**Claim G8.** No grain boundary may produce a discontinuity. Concretely, with a
110 Hz sine at −6 dBFS and the worst-case settings for birth rate (SIZE 0,
K = 2, SPRAY 127, so a fresh random position every 44 samples):

* output energy **above 8 kHz ≤ −60 dBFS**;
* no isolated sample in that high-passed residual exceeding **10×** the
  residual's own RMS.

A click is broadband and sparse, which is exactly what those two numbers
together detect and what a spectrum average alone does not.

**Claim G9 (the grain-rate sidebands are bounded and behave).** Overlap-add at
`r ≠ 1` produces sidebands at `± k·fs/H` around every partial. They are
inherent and they are not a fault; what is claimed is their behaviour:

* the largest sideband shall be **≥ 12 dB** below its partial at K = 8;
* it shall **fall by at least 4 dB** going from K = 2 to K = 8;
* it shall **not change by more than 3 dB** across the SIZE range at fixed K.

The third is the real content. SIZE moves the sidebands' *frequency*
(`fs/H` is 1,002 Hz at SIZE 0, K = 2 and 5.4 Hz at SIZE 127, K = 2); it must not
move their *level*. A level that rises as SIZE falls means the window's edges
are not smooth, and the Hann-over-triangle argument in §1.4 is what buys the
extra 6 dB/octave of sideband rolloff.

### 3.5 Freeze and feedback

**Claim G10 (freeze holds).** With FREEZE on and the input muted, the output
RMS measured in 1-second windows shall not deviate from the first window by
more than **±0.3 dB** over **120 seconds**, and the measured frequency of the
strongest partial shall not drift by more than **±1 cent** over the same
period. The output must not reach zero and must not settle to DC.

**Claim G11 (feedback is stable).** At FEEDBACK 127, PITCH +12, a one-second
−6 dBFS burst followed by silence: the output peak shall never exceed the
burst peak by more than **3 dB** at any time, total energy shall be
monotonically non-increasing after 10 s, and the DC bin shall be **≥ 70 dB**
below the strongest partial at 120 s.

---

## 4. The acceptance tests

`dsp/host/saw_probe.cc` already provides the measurement API —
`saw_response_full(f0, fn, ctx, &result)` returns per-harmonic gain in dB
against an exactly known `1/n` reference, and `saw_response` is the gains-only
form. It is additive (no aliasing in the source), it bin-aligns `f0` so there
is zero leakage and no window is needed, it settles for two full passes before
measuring, and **it self-checks against a flat path** — a pass-through must read
0.000 dB at every harmonic within 0.001 dB before any other number it prints
means anything. That rule is not negotiable and it is why these tests are
written against this harness rather than a new one.

Three things must be added for a time-varying block, and they are the whole
difference between measuring a filter and measuring this.

### 4.0 Making a granular engine measurable

1. **Bin-align the window as well as the fundamental.** Choose
   `f0 = fs·M/65536` for integer `M`, so `saw_response_full` computes
   `win = 65536` exactly — a power of two. The standard fundamentals are then

   | M | f0 | harmonics | use |
   | ---: | ---: | ---: | --- |
   | 163 | **109.69 Hz** | 180 | the primary run |
   | 654 | **440.09 Hz** | 45 | the fast regression |
   | 82 | **55.17 Hz** | 359 | low-frequency and sub-fundamental work |

   With `win = 2^16`, any power-of-two hop divides the analysis window, so the
   grain cycle is commensurate with it and the OLA sidebands land on bins
   instead of smearing across them.

2. **Use power-of-two sizes for the tolerance-critical runs.** `L ∈ {512, 1024,
   2048, 4096, 8192}` with `K ∈ {2, 4, 8}` gives `H` a power of two. The
   `K ∈ {3, 6}` runs and the non-power-of-two sizes are measured with a
   4×-zero-padded Hann spectrum and parabolic peak interpolation, at the looser
   ±5-cent tolerance of G5.

3. **Seed and reset before every run.** Set the RNG to a fixed seed, zero the
   buffer, zero every grain's phase, and run `SAW_SETTLE` passes plus one
   further `B + L` samples so that the buffer is full of the test signal rather
   than of silence. A granular engine measured before its buffer has filled
   reads as a block with a hole in its low end, and the hole moves when the
   settle time changes — which is how you tell it apart from a real one.

### 4.1 The tests

Every test runs the full control it names and **fails on any single position**.
An average across a knob hides exactly the faults this is for.

| # | Claim | Setup | Procedure | Pass |
| --- | --- | --- | --- | --- |
| **A0** | the harness | pass-through block | `saw_response_full` at all three f0 | every harmonic **0.000 ±0.001 dB**; then a constant 0.5× block reads **−6.0206 dB** everywhere |
| **A1** | G1a dry identity | MIX 0, every other control arbitrary, state pre-excited | saw, noise, full-scale square, 2 s each | `max abs(out − in)` **exactly 0**, as integers |
| **A2** | G2 COLA | constant input 0.5 FS, SPRAY 0 | SIZE 0…127 × K ∈ {2,3,4,6,8} × PITCH ∈ {−24,−12,0,+12,+24} × REVERSE ∈ {off,on} | total AC **≤ −60 dB** of the DC level, at every cell |
| **A2b** | G4 power-complementarity | white noise −12 dBFS, SPRAY 127 | same grid | output RMS within **±0.3 dB** of input RMS |
| **A2c** | G4 mid-blend | white noise −12 dBFS | SPRAY 1…126, K = 4, SIZE 64 | within **±1.7 dB**; report the worst and its SPRAY position |
| **A3** | G1 identity | saw at 109.69 Hz, SPRAY 0, PITCH 0, FEEDBACK 0 | per harmonic against the same saw through MIX 0 | **≤ ±0.25 dB** below 16 kHz, total within **±0.1 dB**; discard harmonics below **−75 dB** |
| **A4** | G3 level vs SIZE/DENSITY | same as A3 | sum of measured harmonic *powers* over SIZE 0…127 × all K | spread **≤ 0.1 dB** across the whole grid |
| **A5** | G5 exact ratios | saw at 109.69 Hz, SPRAY 0, K = 4, L = 2048 | PITCH ∈ {−24, −12, +12, +24}: read bins `r·n·periods`, which are integers | energy in the exact bin; both neighbours **≥ 20 dB** down |
| **A6** | G5 all semitones | same | PITCH −24…+24, all 49: parabolic peak on a 4× zero-padded Hann spectrum, first 8 partials; regress `r` across them | each partial within **±5 cents**; regressed `r` within **±2 cents** of `2^(s/12)` |
| **A7** | G6 shape | the A5 captures | normalise out one overall gain (least-squares in dB over the first 16 partials), then compare with `1/n` | each partial within **±1.5 dB**; report the overall gain — it is the §3.3 loss and it is expected to be 1 to 2 dB |
| **A8** | G7 leakage | the A5 captures, `r = 2` | energy at odd-`n` input bins, which carry no shifted content | **≥ 25 dB** below the shifted partial at the same `n` |
| **A9** | G8 boundaries | 110 Hz sine −6 dBFS, SIZE 0, K = 2, SPRAY 127, 10 s | 8 kHz 4th-order highpass; measure band energy and peak/RMS | band **≤ −60 dBFS**; peak **≤ 10× RMS** |
| **A10** | G9 sidebands | saw at 440.09 Hz, PITCH +12, SPRAY 0 | for each partial, the largest bin within ±`2·fs/H`, excluding the partial | **≥ 12 dB** down at K = 8; **≥ 4 dB** lower at K = 8 than at K = 2; across SIZE at fixed K, spread **≤ 3 dB** |
| **A11** | G10 freeze | saw, settle, FREEZE on, input muted, 120 s | RMS per 1 s window; partial frequency by peak interpolation per 10 s window | RMS within **±0.3 dB** of the first window; frequency drift **≤ ±1 cent**; never zero, never DC |
| **A12** | G11 feedback | 1 s burst −6 dBFS, FEEDBACK 127, PITCH +12, 120 s silence | running peak; Schroeder energy; DC bin at 120 s | peak **≤ burst peak + 3 dB**; energy non-increasing after 10 s; DC **≥ 70 dB** below the strongest partial |
| **A13** | SPARSE mean level | noise, DENSITY 0…25 | RMS per 1 s window, 30 s | mean within **±1.5 dB** of the K = 2 level; **G3/G4 are not asserted here** |
| **A14** | size clamp visibility | — | for every (PITCH, REVERSE, SPRAY, SIZE), compare the effective `L` against §1.2's formula and against what the panel reports | identical; a clamp that the panel does not report is a fail |

Report the measured number next to every threshold, every time. A harness that
prints PASS without the number cannot show a figure drifting before it crosses,
which is the reason this directory exists.

### 4.2 Two drive levels

The same rule as FILTER.md §3.2, for the same reason. **FULL** = 31,128 Q15
peak (0.95 FS) for the identity, rolloff and leakage work; **QUIET** = 512 for
anything measured through FEEDBACK at the top of its range, where the loop
accumulates. Report the peak seen at the Q15 boundary alongside every result;
if it reaches 32,767 the measurement is invalid and must say so rather than
print a curve.

---

## 5. Known failure modes

Each is written as **the symptom a player reports**, because that is the form
the bug arrives in and the spec has to connect the two ends.

### 5.1 Clicking at grain boundaries

> *"There's a tick on every repeat. It's worse with the grain size right down,
> and it goes away if I turn the spray off."*

The window is not reaching zero at one or both edges, or the read position is
being changed inside a living grain. Spray off removes the symptom because at
spray 0 consecutive grains read nearly the same material, so the step at the
boundary is small — which makes "it's fine at spray 0" the *diagnosis*, not the
all-clear.

Four causes, in the order they occur: a window table indexed so that the last
entry is not zero (an off-by-one in a 256-vs-257 entry table); a grain born at a
position latched after the window phase was reset; SIZE, PITCH or REVERSE
applied mid-grain in violation of §1.1; and a size clamp (§1.2) applied by
truncating a grain rather than by shortening the next one.

**Test:** A2 at SIZE 0 is the sharp one — a constant in, anything out. A9 is the
confirmation and gives the level.

### 5.2 Level pumping with density

> *"When I turn the density up it gets louder."* or, from the other end,
> *"There's a wobble in the level, about as fast as the grains."*

Three distinct faults share this symptom and A2/A2b separate them.

* **A level that steps with K** is the `2/K` normalisation: missing, applied as
  `1/K`, or applied as `2/K` where the window is power-complementary and wanted
  `√(2/K)`.
* **A wobble at `fs/H` that is 3.0 dB deep** is the wrong window law for the
  correlation case (§1.4) — the single number 3.0 dB identifies it, because
  that is exactly what the mismatch costs and nothing else costs exactly that.
* **A wobble that is there at every K and every SPRAY** is a non-integer
  overlap: K derived from a knob by arithmetic rather than selected from the
  five legal values.

**Test:** A2 (which isolates the window from the signal entirely), then A2b,
then A4.

### 5.3 A comb-filtered sound where there should be a cloud

> *"With the spray up it still sounds like a flanger — there's a whoosh on it
> instead of a wash."*

The grains are correlated when they should not be. Either SPRAY is not reaching
the read positions (latched but never applied, or applied to `d_base` rather
than per grain), or the random draw has too little range, or — the subtle one —
**every grain is drawing the same random number**, because the RNG is advanced
once per sample rather than once per birth and all K births in a block see the
same value.

The giveaway is that the whoosh has a *pitch* that follows SIZE: correlated
grains separated by a fixed offset are a comb filter whose notches sit at
multiples of `fs/offset`.

**Test:** cross-correlate the per-grain outputs over 10 s at SPRAY 127 and
require `|ρ| < 0.2` for every pair. A2b will also fail, but it will fail for a
reason that looks like a level fault rather than a correlation one, so run both.

### 5.4 Pitch that disagrees with the knob

> *"The octave-up isn't quite an octave — it beats against the dry."*

At 440 Hz, a 0.25 Hz beat is one cent (§2.2), so "beats against the dry" means
the error is of the order of a cent and **the knob is not the problem** — a
whole-semitone error does not beat, it clashes. Look at accumulators, not at
the ratio table, which is exact to 0.026 cents:

* a read accumulator carried in Q8 rather than Q16, which drifts 1/256 sample
  per sample — 1.4 cents at `r = 1` over a 2048-sample grain;
* an increment recomputed per grain from a rounded intermediate rather than
  taken from the table;
* the hop `H = L/K` computed by integer division, so `L` is not a whole number
  of hops and the grain cycle is slightly the wrong length. This is the one
  that produces a pitch error that *depends on SIZE*, which is diagnostic.

If instead the error is a whole semitone, or an interval, suspect REVERSE: a
reversed grain is at the same pitch (§2.7) and an implementation that negates
the ratio instead of the direction will transpose by the ratio twice.

**Test:** A6 (all 49 semitones, regressed) catches a systematic error; A5
(exact bins) catches a drift, because a drifting partial does not stay in one
bin and the neighbour check fails even though the peak looks right.

### 5.5 A buffer too short — the texture loops audibly

> *"On long freezes you can hear it going round. It's a third of a second of
> material and it just repeats."*

It is a third of a second of material (§1.8) and this is not a bug, it is the
hardware. 16,384 int16 is 371.5 ms at 44.1 kHz and the line is shared four
ways across the rack. What makes it a *reported* fault rather than a known
limit is a control set that lets the player ask for more and silently gives
them less: a SIZE knob whose top four positions are all 368 ms, or a SPRAY
whose range claims a second.

The mitigations are real and they are not more memory:

* **Spray is what breaks the loop.** At SPRAY 0 a frozen buffer repeats at
  `fs/H`, audibly. At full spray the grain order is randomised and the
  repetition stops being periodic, which is most of what a long buffer would
  have bought.
* **Reduced-rate operation buys 2× or 4×** and costs the upward transposition
  (§1.8). That trade is available and it is declined by default, on the record.
* **Show the number.** A 371 ms buffer that the panel says is 371 ms is a
  specification; one the panel does not mention is a complaint waiting.

**Test:** A14, plus the FREEZE run in A11 listened to rather than measured —
this is one of the few properties in this document whose acceptance is a
decision rather than a threshold.

### 5.6 Quantisation noise at low grain levels

> *"There's a gritty hiss under quiet passages, and it gets worse when I turn
> the density up."*

The buffer is Q4-packed int16, 78 dB for a 1.0 signal (§1.7), and **every
grain's window multiply quantises a signal that the window has already made
small**. At the edges of a grain the window is near zero, so the product is a
handful of LSBs and its rounding error is a large fraction of it. K grains
contribute K such errors per sample, and they are correlated with the grain
cycle rather than with the signal, so they do not average away — they sit at
`fs/H` and its harmonics, which is why raising DENSITY makes it worse rather
than better.

Three parts to the fix and all three are required: round symmetrically rather
than shifting (FILTER.md §1.7 — an arithmetic shift biases every sample by half
an LSB and K grains make that a DC offset of K/2 LSB that the feedback blocker
then has to remove on every lap); keep the accumulator at Q4 line scale across
the whole sum and quantise **once**, after the `2/K`, not per grain; and keep
the window in Q15 so its own steps are 0.003 % rather than 0.4 %.

On a floating-point host build the same structure produces denormals instead —
grain tails decaying toward zero enter the denormal range and the CPU cost
rises exactly when the instrument is quietest. The engine is integer so this is
a host-only concern, and it is recorded because `saw_probe` runs in doubles and
a host-side denormal stall will be misread as the block being slow.

**Test:** A9 measures the broadband residual; a 20-second run at −40 dBFS input
with the output high-passed at 8 kHz, compared against the same run at
−6 dBFS, separates it from the signal — the residual must fall by 34 dB and if
it falls by less, it is not the signal's.

---

## 6. What the shimmer already provides

`fx_sh_tick`, `fx_sh_tap` and `fx_sh_win` in `dsp/engine/fm1_rack.h` are
already a two-grain granular engine. Everything in §1 exists there in a frozen
form. This section maps it, piece by piece, and then says what must not be
done with it.

| In the shimmer | What it is in §1 | What would have to be generalised |
| --- | --- | --- |
| `FX_SH_B = 5062`, `FX_SH_N = 2048`, `FX_SH_MASK` | the circular buffer (§1.1) and its power-of-two mask | base 0, length `FM1_FX_LINE = 16384`, mask `FM1_FX_LMASK`. Both are already powers of two, so the mask arithmetic is unchanged. The shimmer's buffer sits above the plate's ten lines, which end at 10122; the sprayer owns the whole line and cannot share a channel with a reverb — which is automatic, one effect per channel. |
| `fx_sh_tap(c, d_q8)` | the windowed read's **read** half (§1.1): two int16 loads, a linear interpolation, lifted to Q4 | the delay must come from a **per-grain Q16 accumulator** rather than from the shared window phase, and the fraction must widen from Q8 to Q16 (§1.7) — Q8 drifts 1.4 cents over a 2048-sample grain. |
| `fx_sh_win(p)` → a triangle in Q12 from a Q16 position | the window (§1.4), in its `a = 0`, triangular form | a 257-entry Q15 `sin(πu)` table, blended once per block into `W = w(w + a(1 − w))` and indexed from a Q32 phase. The triangle is the correct *law* (amplitude-complementary) and the wrong *shape* for a sprayer that must also decorrelate. |
| `pa` and `pb = pa + 32768` — two taps exactly half a window apart | **K = 2** (§1.3) | K ∈ {2,3,4,6,8}, phases at `k/K` of the window, plus the `2/K` or `√(2/K)` normalisation. |
| `FX_SH_INC = 0x200000` (`2^32 / 2048`) | the window phase increment for a fixed `L` | a 128-entry table of `2^32 / L`, generated offline the way `gen_tpt_table.py` and `gen_delay_table.py` generate theirs — so that no division runs per sample. |
| `((65536 − pa) · FX_SH_N) >> 8` — a delay sweeping from `N` to `0` over one window | the **`r = 2` special case** (§1.2) | an explicit signed Q16 read increment. The shimmer's expression works only because at `r = 2` the read's progress through the buffer is exactly the window phase; at any other ratio the two are independent and must be carried separately. This is the single largest structural change. |
| `c->rv_shw`, advanced one per sample | the write head (§1.1) | the same, plus a FREEZE that stops it and nothing else (§2.6), plus the feedback write of §1.6. |
| `FM1_RV_SHMK = 4669` (1.14) | the makeup for the shifter's own loss (§3.3) | replaced by the derived `2/K` / `√(2/K)` normalisation plus the acknowledged, **measured** non-unity of §3.3 — not by a constant. |
| (nothing) | spray, the RNG, per-grain state, birth events, pan | entirely new. `fm1_lfo_rand` already exists and is the right generator (§1.5). |
| (nothing) | DC blocker, feedback damping (§1.6) | new here; REVERB.md gap 1 records that the reverb has none either, and gap 12 names the shimmer as the block that most needs one. |

### The shimmer must not be refactored into this engine

It is a separate code path and it stays one. The reasons are in order of how
much they would cost to ignore.

1. **The owner values how it sounds today.** That is sufficient on its own. A
   generalised engine configured to `r = 2`, `L = 2048`, `K = 2`, spray 0 would
   be *close* to `fx_sh_tick` and would not be equal to it, and "close" is a
   regression on a sound somebody chose.
2. **Three of its numbers are a voicing, not an implementation.**
   `FM1_RV_SHMK = 1.14` is deliberately below the 1.166 that would cancel the
   loss exactly, because the tap is inside the reverb loop and over-correcting
   turns `krt²` into something above 1.0. `FM1_RV_KLPS = 0.90` is "brighter than
   it looks it should be" because the damping is what eventually stops the
   octaves climbing. And the shifter is crossfaded **into** one loop tap rather
   than summed beside it, which is what keeps the loop gain at `krt²` whatever
   SHIMMER is set to — summing it in put the total at 1.34 and it reached the
   rail in six seconds. A generalisation would have to reproduce all three
   exactly, at which point it is not a generalisation, it is the same code with
   a parameter it never uses.
3. **They cannot share a buffer.** The shimmer's 2048 samples sit at offset
   5062, above the plate's ten lines, inside a channel that is a reverb. The
   sprayer takes all 16,384 of a channel that is not. There is no arrangement
   in which both exist on one channel, so the sharing would be of code only —
   and code shared between a block inside a `krt²` loop at half rate and a block
   that is the whole channel at full rate is code with two sets of invariants.
4. **The reverb spec already depends on the shimmer's current behaviour.**
   REVERB.md §5 gap 12 records the in-series crossfade as a property "that
   should be preserved by anything that reworks the tank". A refactor that
   touches `fx_sh_tick` is a change to the reverb, measured by the reverb's
   tests, and it is not what this document is for.

What the shimmer **does** provide is the proof that the arithmetic works on
this chip at this cost, and a known-good reading of the window law in §1.4 that
was arrived at independently and is correct. Both are worth more than the code
would have been.

---

## 7. Cost, and how many fit

Per-grain, per-sample, counted as instructions on the pi32v2 and then doubled
for the device. The emulator models one instruction per cycle and ignores XIP
flash stalls and RAM contention with core 1; `docs/OPEN_QUESTIONS.md` Q2 puts
the true figure at 2–3× the emulator's, and the measured rack confirms roughly
2× (a reverb channel: 3.7 % emulator, 7.3 % device). **Everything below is
budgeted at 2×.**

| Per grain, per sample | instr |
| --- | ---: |
| window phase add, shift to index | 2 |
| window table: two loads, lerp (sub, mul, shift, add) | 6 |
| read accumulator add, integer/fraction split, mask | 4 |
| buffer: two int16 loads, lerp | 6 |
| apply window (mul, shift) | 2 |
| accumulate into L and R with the grain's latched pan (2 mul, 2 add) | 4 |
| life counter, rebirth test and branch | 2 |
| loop overhead | 3 |
| **total** | **≈ 29–33, call it 33 emulator / 66 device** |

Fixed per sample, whatever K is: the input pack, store and head advance (6);
the `2/K` normalise (3); the feedback DC blocker, lowpass and blend (12); the
wet/dry mix (4); birth bookkeeping amortised over the hop (≈ 2) — **≈ 27
emulator / 54 device**. On top of that the rack charges about **52 device
cycles per frame** of channel plumbing that every effect pays regardless
(13,200 per 256-frame block).

The frame budget is **5,442 cycles** (1,393,152 per 256-frame block) and the
heaviest patch anyone can build measures **75 %** on two cores, so there are
about **1,360 cycles a frame** free.

| DENSITY | K | device cycles/frame | % of frame | comparable to |
| --- | ---: | ---: | ---: | --- |
| low | 2 | 226 | **4.2 %** | about half a reverb |
| | 3 | 292 | 5.4 % | |
| mid | 4 | 358 | **6.6 %** | the delay, exactly |
| | 6 | 490 | 9.0 % | |
| high | 8 | 622 | **11.4 %** | a reverb and a half |

**Conclusions.**

* **DENSITY is capped at K = 8** and the cap is part of the specification, not
  a tuning choice. DENSITY is a modulatable parameter, so the cost has to be
  bounded by the control's *range* rather than by what happens to be patched —
  an LFO on DENSITY must not be able to take the rack over budget.
* **One instance at a time.** `FM1_GR_MAX = 1`, enforced the way `FM1_RV_MAX`
  is enforced in `fx_rack_type_ok` — by refusing the type at load, first come
  first served, so a patch file with two of them resolves deterministically.
  Note for the record that the reverb's cap is **2**, not one; this is
  stricter, and the reason is the modulation above. Two sprayers at K = 8 is
  22.8 % of the frame, which fits beside three voices and nothing else — and
  "nothing else" is not a state the rack can guarantee, because DENSITY can be
  moved by the matrix after the patch has loaded.
* **It is affordable.** At its default K = 4 it costs what the delay costs. The
  worst case, one instance at K = 8, leaves about 740 cycles a frame — enough
  for a reverb (7.3 %) or a delay (6.6 %) beside it, which is the patch anybody
  would actually build.
* **If a second instance is ever wanted**, the cheap route is not optimisation
  but a rack-wide grain budget — a total count across all granular channels,
  checked where `fx_rack_verbs` checks reverbs, with DENSITY clamped against
  the remainder. That is a real design and it is not specified here.

---

## 8. Index of claims

| Claim | What it says | Test |
| --- | --- | --- |
| G1 | identity at SPRAY 0 / PITCH 0: ±0.25 dB per harmonic | A3 |
| G1a | dry path at MIX 0 is bit-exact | A1 |
| G2 | constant in, constant out: AC ≤ −60 dB | A2 |
| G3 | level independent of SIZE and DENSITY: ≤ 0.1 dB | A4 |
| G4 | level independent of SPRAY: ±0.3 dB at the ends, ±1.7 dB between | A2b, A2c |
| G5 | transposition exact: ±1 cent at `r ∈ {¼,½,2,4}`, ±5 cents elsewhere | A5, A6 |
| G6 | the `1/n` profile survives transposition: ±1.5 dB | A7 |
| G7 | the unshifted signal does not leak: ≥ 25 dB down | A8 |
| G8 | no grain boundary clicks: ≤ −60 dBFS above 8 kHz | A9 |
| G9 | grain-rate sidebands bounded and SIZE-independent | A10 |
| G10 | FREEZE holds level and pitch for 120 s | A11 |
| G11 | FEEDBACK is stable and DC-free | A12 |
