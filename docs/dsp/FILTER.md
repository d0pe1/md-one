# The state-variable filter

Two of these sit in every voice (`OSC -> F1 -> VCA -> slots -> F2 -> EQ`), and
the same structure is what the channel EQ builds its shelves and bells from.
It is the most-touched block in the instrument and it was the least specified:
three slopes once measured as three different filters, a cutoff knob whose top
twelve clicks did nothing, and a "fully open" setting that was 20 dB down at
16 kHz. Each of those was found by a player, not by a test.

This document says what the filter **is**. The code is judged against this; not
the other way round. Where the code departs from it today, that is recorded at
the end and is not fixed here.

```
dsp/engine/fm1_tpt.h        the filter: two-pole SVF and one-pole
dsp/engine/fm1_filter.h     the voice wrapper: mode, slope, mix, keytrack
dsp/shared/fm1_tpt_table.h  g = tan(pi*fc/fs), Q24, generated
scripts/gen_tpt_table.py    the generator and the cutoff range decision
dsp/host/saw_probe.cc       the measurement harness section 3 is written for
```

---

## 1. The reference algorithm

### 1.1 Why trapezoidal and not Chamberlin

The Chamberlin SVF (`lp += f*bp; hp = in - lp - q*bp; bp += f*hp`) tunes with
`f = 2*sin(pi*fc/fs)`. That coefficient is **bounded**: it reaches its maximum
at fs/4 and then turns back down, so above roughly **fs/6** the filter is no
longer tuned to anything in particular, and past that it rings instead of
opening. The only way to ship it is to clamp the tuning table — which is what
this project did, at MIDI note 114 — and a clamped table is a knob whose top is
dead. Measured on the host at RES 0 with the panel reading 8372 Hz, the three
slopes gave 15116 Hz, 2974 Hz and 1909 Hz. Three slopes, three answers, none of
them the displayed one.

The trapezoidal form is the **bilinear transform** of the analogue prototype.
Its warping is exactly `tan(pi*fc/fs)`, which **grows without bound** toward
Nyquist rather than folding over. There is no region where the filter stops
being tuned, so there is nothing to clamp and the whole knob works. At the top
of this instrument's range (MIDI note 135, 19912 Hz, 44.1 kHz) we sit at
0.451 fs — inside the usable range, not near an edge, because there is no edge
until Nyquist itself.

It also solves the zero-delay feedback loop **directly** instead of inserting a
unit delay in the feedback path. The unit delay is what detunes a Chamberlin as
frequency rises; without it, the frequency the filter is tuned to is the
frequency you measure.

The derivation is Andrew Simper's (Cytomic, *"Solving the continuous SVF
equations using trapezoidal integration"*), with the same structure derived
independently in Vadim Zavalishin's *"The Art of VA Filter Design"* (the TPT /
topology-preserving-transform chapters). Both are published literature and both
are citable. Several of the GPL-3.0 firmwares in `references/` use this same
topology; nothing in `dsp/` or in this document came from them. `dsp/` is MIT
and stays GPL-free (`docs/LICENSE_REGISTER.md`).

### 1.2 The analogue prototype

Two integrators and one feedback path. With `v0` the input, `v1` the bandpass
state and `v2` the lowpass state:

```
    highpass  =  v0 - v2 - k*v1
    dv1/dt    =  w0 * highpass
    dv2/dt    =  w0 * v1
```

`w0 = 2*pi*fc` is the corner, `k = 1/Q` is the damping. Everything below is
this, integrated trapezoidally.

### 1.3 The coefficient solve — once per block, never per sample

```
    g  = tan(pi * fc / fs)          bilinear frequency warping
    k  = 1 / Q                      damping; SMALL k is resonant
    a1 = 1 / (1 + g*(g + k))        the solved feedback loop
    a2 = g * a1
    a3 = g * a2                     ( = g^2 * a1 )
```

`a1` is the whole point of the method: it is the **closed-form solution** of
the instantaneous feedback loop. An iterative solver or a one-sample delay in
its place is a different filter with different tuning.

Three rules follow from this and each one has been paid for:

- **`a1`, `a2` and `a3` depend on BOTH cutoff and resonance.** A setter that
  changes `k` without re-solving leaves the coefficients describing the old
  resonance. Every setter must end in the solve.
- **`g` must be interpolated within the semitone.** A table indexed by whole
  MIDI note and reached by `pitch >> 7` floors a cutoff one cent flat to the
  semitone below, so the first click down moves a semitone and fifty cents up
  moves nothing. Cutoff is carried in 1/128 semitone — the unit the pitch, the
  comb and the voice key all speak — and interpolated linearly between table
  entries.
- **`a3` sets the fixed-point width.** `a3 = g^2 * a1`, and at the bottom of
  the range `g = 0.000925`, so `a3 = 8.3e-7`. In Q12 or Q13 that rounds to
  **zero**, the lower integrator stops integrating, and the filter holds its
  last value for ever — it becomes a latch. **Q24 is the minimum that works**,
  and it is not generous: at knob 0, `a3` is 14 counts.

### 1.4 The per-sample update

Five lines. No divisions, no transcendentals, no branches.

```
    v3    = v0 - s2
    v1    = a1*s1 + a2*v3
    v2    = s2 + a2*s1 + a3*v3
    s1    = 2*v1 - s1
    s2    = 2*v2 - s2
```

`s1` and `s2` are the two integrator states. They are the **only** state; the
coefficients are not state and must survive a state clear. A "reset" that also
resets frequency, resonance and mode is a factory reset wearing a reset's name,
and it has already cost this project a 24 dB lowpass that cascaded into a
bandpass parked at 55 Hz.

### 1.5 All three responses come from the same state

```
    lowpass   = v2
    bandpass  = v1
    highpass  = v0 - k*v1 - v2
    notch     = lowpass + highpass   ( = v0 - k*v1 )
```

This is a property worth stating because it retires a class of bug: **the
response is chosen at the output, per sample, not configured into the filter.**
There is no mode to set, nothing to restore after a clear, and a 24 dB cascade
is literally the same call twice. An EQ band can take lowpass and bandpass from
the *same* sample, which a mode-selecting filter cannot do at all.

The notch is exact: at `fc` the `k*v1` term cancels `v0` completely, so the
depth is infinite at every resonance and only the width changes.

### 1.6 One pole, 6 dB/oct

The same bilinear transform with one integrator. It exists so that the 6 dB
slope is tuned from the *same* warping as the other two — when it was not, the
SLOPE knob moved the corner by an octave and a half as a side effect, which is
not what that knob is for.

```
    G = g / (1 + g)
    v = (v0 - s) * G
    y = v + s                       lowpass
    s = y + v
    highpass = v0 - y               exact in this form, unlike a Chamberlin
```

`G` needs no second divide: a reciprocal of `(1 + g)` is already available, and
`g/(1+g) = 1 - 1/(1+g)`.

### 1.7 Fixed-point requirements

| Quantity | Format | Why this and not less |
| --- | --- | --- |
| `g`, `a1`, `a2`, `a3` | Q24 | `a3` is 14 counts at knob 0; Q23 halves that, Q12 zeroes it |
| `k` | Q12 | ranges 1.414 down to 0.025; 12 bits gives 0.0002 resolution on a value whose smallest useful step is 0.011 |
| integrator states | Q15 + 3 guard bits | a resonant peak rings up to 32 dB above its input and the states carry the ring |
| products | 64-bit | `a1*s1` is Q24 x Q28; the state clamp at 2^28 is what keeps it exact |

**Round on the way out, never floor.** An arithmetic shift biases every sample
by half an LSB, the integrator accumulates it, and the result is a DC offset
that does not decay. This project has paid for that mistake in five separate
files; in an earlier one-pole it reached −37.6 dBFS of DC.

**Clamp the states, never let them wrap.** A resonant filter driven hard is the
likeliest overflow in the instrument, and wrapping turns a loud ring into
broadband noise.

### 1.8 Resonance mapping

`k = 1/Q`, so it runs **backwards** from the knob.

| Knob | k | Q | What it is |
| --- | --- | --- | --- |
| RES 0 | 1.4142 | 0.707 | **Butterworth** — maximally flat, −3 dB exactly at the corner |
| RES 127 | 0.025 | 40 | the top; still has loss |

The bottom **must** be Butterworth and not the `k = 2.0, Q = 0.5` an SVF often
starts at. Q = 0.5 is over-damped: its −3 dB point sits a third of an octave
below the corner it is tuned to, so at RES 0 the 12 dB slope disagrees with the
6 dB one and the filter reads as slightly shut even with the resonance knob all
the way down.

The top stops short of `k = 0`. At exactly zero the loss term vanishes and the
filter stops being a filter and becomes a sine oscillator — a lovely sound and
a terrible thing to find waiting at the end of a knob. **Self-oscillation is
not intended** (section 2.4).

---

## 2. Expected behaviour

Every claim here is a number, and section 3 says how to measure it.

Throughout, `fc` is the cutoff the knob claims and `x = f/fc`.

### 2.1 Passband gain is exactly 1.0, everywhere

**Claim P1.** At DC the lowpass gain is **1.000 (0.00 dB)** at every cutoff, at
every slope, at every resonance. Tolerance **±0.10 dB**.

**Claim P2.** At every slope the highpass gain is **1.000** at frequencies well
above the corner, same tolerance.

**Claim P3.** A lowpass **opening up must never reduce total energy**. Sweep
the cutoff from 0 to 127 with a fixed harmonically rich input and the total
output power must not fall at any step. Tolerance: no step may lose more than
**0.05 dB**.

P1 and P3 are different claims and both are needed. P1 can hold at every static
setting while P3 fails, if the cutoff mapping is non-monotonic. P3 can hold
while P1 fails, if the whole passband sags by a slowly varying amount. The
fault that was reported from the device — "raising CUT toward the top makes the
whole signal quieter" — violates P3, and a 24 dB filter leaving its stable
region violates both.

Note the measurement trap in P1: at high resonance the peak's skirt lifts the
response *below* the corner. At Q = 3.1 the gain at `0.26*fc` is +0.60 dB,
which is correct behaviour and not a passband error. **P1 is a claim about DC**
— measure at `fc/32` or lower, or at RES 0.

There is a second trap and it belongs to the **slope** rather than to the
resonance. "Well below the corner" is a different frequency for each slope: a
one-pole is already −0.26 dB at `fc/4` *by construction*, where a two-pole is
−0.017 dB there. A passband set that is one fixed fraction of `fc` for all
three slopes asks a correct one-pole for a number it cannot produce. **The
passband set is therefore defined per slope**, and 3.3 derives it.

### 2.2 The corner convention: −3 dB at every slope

**Claim C1.** The frequency at which the lowpass is **−3.01 dB** shall equal
the frequency the knob claims, **within ±3 % (±0.5 semitone)**, for all three
slopes, at every knob position, at RES 0.

**Claim C2.** Consecutive knob positions shall move that corner by
**100 ± 10 cents**. No position may be flat against its neighbour.

A single two-pole section at Q = 0.707 is −3.01 dB at its corner by
construction. **Two of them cascaded at the same corner is −6.02 dB there** —
the attenuations add — and its real −3 dB point lands at

```
    (1 + x^4)^2 = 2   ->   x = (sqrt(2) - 1)^(1/4) = 0.8022
```

which is **3.81 semitones flat**. Measured: 0.8014x at knob 60, 0.8027x at
knob 84 — 3.81 to 3.83 semitones.

**This project adopts the −3 dB convention for every slope.** The two stages of
the 24 dB cascade are each tuned **+3.81 semitones** (a factor of
`(sqrt(2)-1)^(-1/4) = 1.2465`) above the stated corner, so the cascade is
−3.01 dB at the frequency the knob prints.

Why, when the un-compensated cascade is the analogue precedent: because this
instrument has already decided what the SLOPE knob is for. It was changed from
Chamberlin to trapezoidal precisely because switching slope moved the corner by
an octave and a half as a side effect. Leaving the cascade uncompensated keeps
a third of an octave of that same fault — a smaller amount of exactly the wrong
thing. **SLOPE must change steepness and nothing else.** If the 24 dB position
also darkens the sound, the player cannot tell which control did it, and the
displayed cutoff is wrong on one setting out of three.

The compensation needs headroom, and at the top of the knob there is none: at
knob 127 the stages would need 24.8 kHz, above Nyquist. The rule is therefore
**compensate where the table reaches, clamp where it does not**. The table tops
out at 0.45 fs = 19845 Hz, so compensation is exact up to knob 123 and degrades
over the last four positions. That is acceptable and it is not a loophole: by
knob 123 the filter is already transparent across the audio band (2.5), so the
corner's exact position has stopped being audible.

### 2.3 Rolloff: 6 dB/oct per pole

**Claim R1 (asymptotic slope).** Between 4·fc and 8·fc the attenuation shall
increase by **6.0 / 12.0 / 24.0 dB** for the 6 / 12 / 24 dB settings.
Tolerance **±0.5 / ±0.7 / ±1.5 dB**. This is the claim that the filter has the
number of poles it says it has, and it is independent of the corner
convention — which makes it the first thing to check when a slope misbehaves.

**Claim R2 (absolute attenuation).** The lowpass magnitude shall match:

| Slope | at fc | +1 oct | +2 oct | +3 oct |
| --- | --- | --- | --- | --- |
| 6 dB, one pole | **−3.01** | **−6.99** | **−12.30** | **−18.13** |
| 12 dB, Butterworth | **−3.01** | **−12.30** | **−24.10** | **−36.12** |
| 24 dB, compensated (the spec) | **−3.01** | **−17.64** | **−40.58** | **−64.59** |
| 24 dB, uncompensated (what the code does today) | −6.02 | −24.61 | −48.20 | −72.25 |

Tolerance **±1.0 dB** at +1 and +2 octaves, **±2.0 dB** at +3 octaves.

These come from the analogue magnitudes `|H| = (1 + x^2)^(-1/2)` and
`(1 + x^4)^(-1/2)`, and they are only the right answer while `f` is small
compared with fs. **The exact digital reference, valid everywhere, is the same
expression evaluated at the warped ratio**

```
    x = tan(pi*f/fs) / tan(pi*fc/fs)
```

Use it, not the octave table, whenever `8*fc` exceeds about `0.04*fs`
(≈1.8 kHz at 44.1 kHz). This is not a correction factor bolted on — it is what
the bilinear transform *is*, and it is exact: measured against it, the 12 dB
lowpass at 0.30 fs reads −42.70 dB against a predicted −42.67 dB.

Skipping this is a real way to write a failing test for a correct filter. A
12 dB lowpass at knob 84 is −42.7 dB three octaves up, not the −36.1 dB the
octave table gives, because three octaves above 1661 Hz is 13.3 kHz and the
warping there is steep. The filter is right; the untransformed reference is
wrong.

### 2.4 Resonance

**Claim Q1 (flatness).** At RES 0 the lowpass response is **maximally flat**:
monotonically decreasing in frequency, with no point exceeding its
lower-frequency neighbour by more than **0.05 dB**. A bump at RES 0 means the
damping map's floor is wrong.

**Claim Q2 (peak gain).** At RES 127 the lowpass peak gain shall be
**+32.1 dB** (Q = 40.2), within **±1.5 dB**, with the peak within **±5 %** of
`fc`.

**Claim Q3 (slope independence).** The 24 dB peak gain shall be within
**1.5 dB** of the 12 dB peak gain at the same resonance. A cascade is a
steeper filter, not a louder one — the peaks of two resonant sections
*multiply*, and leaving that unchecked makes the 24 dB position scream well
before the knob reaches the top.

**Claim Q4 (no self-oscillation).** With **no input**, the output shall be
**exactly zero** for at least 10 seconds at every setting, including RES 127.
After an impulse, the residual 3 seconds later shall be **≤ 16 LSB peak**.

Self-oscillation is deliberately not offered. It is a real synthesiser
behaviour and a defensible feature, but it is a feature, not a side effect: a
filter that oscillates at the end of its resonance knob will do so under a
modulated cutoff, under keytrack, and in the two insert slots, and the player
gets a tone they did not ask for and cannot silence. If self-oscillation is
ever wanted it gets its own control and its own specification, and `k` is
floored above zero until then.

The peak gain claim is large and that is the point of stating it: **+32 dB of
gain means anything above −32 dBFS saturates at the peak**. Downstream levels,
the VCA and the insert slots all have to be designed for that number, and a
test that drives the filter at full scale will measure the limiter instead of
the filter (section 3.2).

### 2.5 A fully open lowpass must be transparent

**Claim T1.** At knob 127, RES 0, every slope: compared per harmonic against
the same signal with the filter bypassed, **no harmonic below 16 kHz may
deviate by more than 0.5 dB**, and total energy shall match within 0.25 dB.

**Claim T2 (the structural requirement behind T1).** At knob 127, RES 0, every
slope, measured **against bypass**, the loss shall be **≤ 0.5 dB at 16 kHz**
and **≤ 1.5 dB at 18 kHz**. This is a requirement on the **range**; it is
stated in the units a player has, which are decibels of audible loss and not
the position of a nominal corner.

**T2 used to read "the maximum cutoff must lie at or above 20 kHz", and that
was wrong in two independent ways.**

*It does not deliver what it was written for.* A lowpass is −3.01 dB **at** its
corner by the convention this document adopts (2.2), and at knob 127 the
cascade cannot be compensated because there is no table above it, so it is
−6.02 dB there. A corner placed exactly at 20 kHz would still be about **6 dB
down at 20 kHz** — the very frequency T2 named. Measured today with the top at
19845 Hz the 24 dB slope is **−7.39 dB at 20 kHz**; moving the top to 20000 Hz
would take that to roughly −6 dB. The reading T2 was meant to redeem stays a
failure either way.

*And what it was reaching for is unreachable at this sample rate.* To be within
0.5 dB at 20 kHz a four-pole needs `(1 + x^4)^(-1) >= 10^(-0.025)`, i.e.
`x <= 0.494`, i.e. a corner at **40.5 kHz** — nearly twice Nyquist. **No cutoff
range at 44.1 kHz can make 20 kHz transparent on a four-pole lowpass.** T2 as
written was not a demanding requirement, it was an impossible one, and the
155 Hz by which the table misses 20 kHz is not why it fails.

**Where the two numbers come from.** 16 kHz and 0.5 dB are T1's: the frequency
the original fault hid above, and a tilt across the top octave that is under
any published JND. 18 kHz is one probe past the top of T1's set, and its bar is
**derived rather than measured** — the gentlest slope here falls at
6 dB/octave, and 18 kHz is `log2(18/16) = 0.170` octave above 16 kHz, so a
filter that meets 0.5 dB at 16 kHz and is merely continuing to roll off at its
asymptotic rate cannot be worse than `0.5 + 6*0.170 = 1.52 dB` there. Rounded
to **1.5 dB**. Anything worse than that at 18 kHz is not rolling off gently
past 16 kHz; it is cornered inside the band, which is the fault itself (4.3).

**It is still a range requirement and no filter design can meet it.** It is
read fully open **against bypass**, not against theory, for the reason 4.3
gives: theory agrees perfectly with a filter that is correctly rolling off
exactly the octave the player wanted to keep.

**And the original fault fails it loudly.** The 12543 Hz table at knob 127,
24 dB/oct, scores **−20.8 dB at 16 kHz and −34.8 dB at 18 kHz** (exact bilinear
reference at a corner of note 127 = 12543.85 Hz; the measurement of the day
read −20.3 dB at 16 kHz, so the reference is good to half a decibel). Even the
**6 dB** slope scores **−9.2 dB at 18 kHz**. Against bars of 0.5 dB and 1.5 dB
that is a failure by 20 and 33 decibels, on every slope — forty times and
twenty times the bar. Nothing this claim exists to catch has been let through.

T2 is the one that is easy to get wrong because it does not look like a filter
property at all. A correct lowpass has **no flat region above its corner**. If
the top of the cutoff range is 12.5 kHz, then "fully open" is a four-pole
filter cornered at 12.5 kHz, which is −6 dB at 12.5 kHz, −20 dB at 16 kHz, and
−1.8 dB as low as 10 kHz. That was measured on this instrument, and the filter
was behaving perfectly — the fault was that the **top of its range sat inside
the band it was filtering**. There is no filter design that fixes it. The fix
is range.

The symptom is also misleading: opening the filter all the way sounds duller
than bypassing it, so it reads as "the filter colours the sound" rather than
"the knob does not go far enough".

This was hidden for as long as the Chamberlin table was in use, because the
clamp above note 114 leaked the top end through instead of rolling it off.
**Making the filter honest is what exposed the range** — which is the normal
order of events and worth expecting whenever a block is corrected.

The current range satisfies T2 by offsetting the knob 8 semitones: position *p*
tunes to MIDI note *p* + 8, so the top is note 135 = 19912 Hz — 19845 Hz after
the `MAX_OF_FS = 0.45` clamp in `gen_tpt_table.py` (§5 gap 6) — and the bottom
moves from 8.2 Hz to 13.0 Hz, which costs nothing because both are far below
anything the instrument can make. A step is still exactly one semitone; only
the two ends moved.

**The range is not moved a second time.** Reaching a *nominal* 20 kHz corner
would need a ninth semitone of offset (note 136 = 21096 Hz) **and**
`MAX_OF_FS` raised from 0.45 to 0.454, because note 135 is below 20 kHz and no
clamp can lift it. That buys **13.5 cents** of corner at the very top of the
knob, leaves the 20 kHz loss at about 6 dB anyway, shifts every saved patch's
cutoff by another semitone, and costs a second `PATCH_MAGIC` bump. The engine
is right here and the claim was wrong; the claim is what changed.

### 2.6 Bandpass and highpass conventions

**Claim B1.** The highpass passband gain is **1.000** three or more octaves
above the corner (±0.10 dB), and its rolloff below the corner mirrors the
lowpass: −12.30 dB one octave below, −24.10 dB two octaves below, for the
12 dB slope.

**Claim B2.** The **F_BP** output's peak gain shall be **1.000 (0.00 dB)
± 1.0 dB at every resonance**.

B2 needs stating because the raw `v1` tap is *not* normalised: its peak
magnitude is exactly **Q**, so it reads −3.01 dB at RES 0 and **+31.9 dB** at
RES 127. That turns RESONANCE into a 35 dB volume control on the bandpass mode
and guarantees saturation downstream. The normalised tap is `k*v1`, whose peak
gain is exactly 1.0 at every `k` — the raw `v1` stays available internally,
because the notch (`v0 - k*v1`) and the EQ bells need it unscaled.

---

## 3. The acceptance test

One additive sawtooth measures the entire transfer function against a reference
that is **known exactly rather than estimated**. Harmonic *n* of an ideal saw
is at amplitude exactly 1/*n*; read the output at *n*·f0 and the ratio **is**
the filter's gain there. Forty-five points from one pass at 440 Hz, three
hundred and sixty at 55 Hz.

`dsp/host/saw_probe.cc` implements the harness; everything below is written to
be implementable from this text alone.

### 3.1 The excitation, and the four things that make it trustworthy

1. **Additive, not a ramp.** Sum `sin(2*pi*n*f0*t)/n` for `n = 1 .. floor(0.45*fs/f0)`.
   A naive ramp aliases, and every partial above Nyquist folds back and lands
   **on the harmonics being read** — the source would carry an error of unknown
   size at exactly the bins that matter. Peak-normalise the sum to 1.0 and
   record the scale, so harmonic *n* went in at exactly `scale/n`.
2. **A whole number of periods in the analysis window.** Pick
   `periods = round(65536*f0/fs)`, then `window = round(periods*fs/f0)`, then
   use `f0_exact = fs*periods/window` — f0 is a request, not a promise.
   Every harmonic then falls dead centre in DFT bin `n*periods`: zero leakage,
   no window function, no correction factor.
3. **Settle first.** Run two complete passes of the window and discard them;
   measure the third. The signal is periodic over the window so replaying it is
   a seamless continuation, with no discontinuity at the seam to ring the
   filter. At Q = 40 the ring time is 7.7 ms, so two passes of 1.5 s is ample.
4. **Self-check before reporting anything.** Measure a **pass-through** first:
   every harmonic must read **0.000 dB within 0.001 dB**. Then a constant 0.5x
   block, which must read −6.0206 dB everywhere. A measurement tool that has
   not been pointed at a known-flat path is a number generator, not evidence.

Read **per harmonic, never total energy**, except where a claim is explicitly
about total energy (P3). A 110 Hz saw keeps nearly all its energy in the first
few harmonics, so its total RMS barely moves however the filter is set. A test
built on that figure read +0.1 dB while the filter was eating the top octave.

### 3.2 Two drive levels, and why one is not enough

| Level | Peak amplitude (Q15) | Used for |
| --- | --- | --- |
| **FULL** | 31128 (0.95 FS) | everything at RES ≤ 32, and every deep-stopband reading |
| **QUIET** | 512 (0.016 FS) | everything at RES > 32 |

Neither level alone gives a valid answer:

- **At FULL drive a resonant filter saturates and reads *low*.** Measured, the
  24 dB peak at RES 127 is **+38.1 dB at amplitude 200** and **+14.5 dB at
  amplitude 8000** — the same filter, and the loud measurement hides 24 dB of
  gain behind the limiter. QUIET must satisfy
  `amplitude * 10^(expected_peak_dB/20) <= 0.9 * full_scale`; 512 covers the
  +32 dB claim with margin.
- **At QUIET drive the deep stopband is quantisation, not filter.** Measured on
  the 24 dB slope three octaves above the corner: **−72.4 dB at amplitude
  32000**, **−71.3 dB at 8000**, **−57.0 dB at 1000**, and **exactly zero at
  500** — the signal has fallen below one LSB. Anything more than ~70 dB down
  must be read at FULL drive or not at all.

**Discard any harmonic measured below −75 dB relative to its input level.** It
is the converter floor, not the filter, and the tolerance bands in section 2 do
not apply to it.

Always report the peak seen at the Q15 boundary alongside the result. If it
reaches 32767 the measurement is invalid and must say so rather than print a
curve.

### 3.3 Fundamentals and which harmonics to read

| f0 | Harmonics | Spacing | Use |
| --- | --- | --- | --- |
| **55.0 Hz** | 360 | 55 Hz | **the primary run.** Resolves a −3 dB corner above ~200 Hz to better than 1 % |
| **440.0 Hz** | 45 | 440 Hz | the fast regression, for a commit hook |
| **27.5 Hz** | 721 | 27.5 Hz | knob positions 0–24 only, where 55 Hz spacing straddles the whole corner |

For a cutoff `fc`, derive the harmonic sets:

- **PASSBAND set** — the harmonics low enough that a **correct** filter of that
  slope is flat there by construction. **The edge is per slope**, because the
  width of a filter's flat region is set by its number of poles and by nothing
  else:

  | Slope | Passband edge at RES 0 | What a correct filter reads at the edge |
  | --- | --- | --- |
  | 6 dB, one pole | `n*f0 <= fc/16` | **−0.0169 dB** |
  | 12 dB, Butterworth | `n*f0 <= fc/4` | **−0.0169 dB** |
  | 24 dB, compensated cascade | `n*f0 <= fc/4` | **−0.0141 dB** |

  At **any resonance above 0**, `n*f0 <= fc/32` at every slope. That bound is
  2.1's resonance trap and is a separate thing from this one.

  **Why it cannot be `fc/4` on the 6 dB slope.** A one-pole is
  `|H| = (1 + x^2)^(-1/2)`, so at `x = 1/4` it is **−0.2633 dB — by
  construction**, and a one-pole that reads anything else there is the one that
  is broken. A1's bar is ±0.10 dB. An `fc/4` passband set applied to the 6 dB
  slope is therefore **mathematically unsatisfiable**: it fails a correct filter
  for being correct. Measured at knob 89, 550 Hz, `0.248*fc`: the engine read
  **−0.255 dB against an exact bilinear reference of −0.255 dB** — agreement to
  the printed digit, scored as a failure. That is the test being wrong, and the
  rule in `README.md` that a tolerance may never be loosened to get green
  assumes the specification is right; here it was not.

  **Where the edges come from.** The edge is the largest binary fraction of
  `fc` at which the exact response of a correct filter of that slope is within
  **0.02 dB** — one fifth of A1's ±0.10 dB. The other four fifths are left as
  the *implementation's* error budget, which is the only thing A1 is actually
  measuring. Solving `(1 + x^(2P))^(-1/2) >= 10^(-0.002)` gives `x <= 0.0679`
  for one pole and `x <= 0.2605` for two, hence `fc/16` and `fc/4`; the
  compensated cascade runs its sections at `1.2465*fc` (2.2), so `fc/4` is
  flatter still for it. Both edges land on the same quantity, `x^(2P) = 1/256`
  — the flat region narrows as the `2P`-th root of the tolerance, which is
  exactly why one fraction of `fc` cannot serve three slopes.

  **The analogue bound is the worst case, so these edges hold at every knob
  position.** The exact digital reference uses
  `x = tan(pi*f/fs)/tan(pi*fc/fs)` (2.3), and `tan` is convex on `(0, pi/2)`,
  so `tan(a)/tan(b) < a/b` for `a < b`. Warping only ever moves a passband
  harmonic **further** below the corner, never closer: at knob 127 the harmonic
  sitting at a nominal `fc/4` is at a warped `0.057*fc`. The worst reading is
  therefore at the bottom of the knob where warping is negligible — which is
  where the measurement found it.

  **What this costs, and why it is still a real test.** At 110 Hz spacing the
  6 dB set shrinks from knobs 62…127 to knobs 85…127, because `fc/16 >= f0`
  needs `fc >= 1760 Hz`; the 12 dB and 24 dB sets do not move at all. The claim
  is still a flatness claim with a 0.10 dB bar against a theoretical 0.017 dB —
  six to one — so the sag 4.4 describes is caught at the first knob position
  where it appears, on all three slopes. The test prints the knob range it
  covered, so the coverage is visible rather than assumed. What is no longer
  caught is a correct filter.
- **CORNER** — the two harmonics bracketing the −3.01 dB crossing. Interpolate
  linearly in dB against log f.
- **ROLLOFF points** — the harmonics nearest 2·fc, 4·fc and 8·fc. Require each
  to be within 2 % of its target frequency; if it is not, the fundamental is
  too coarse for this cutoff — move to 27.5 Hz rather than accepting the
  nearest bin.
- **TRANSPARENCY set** — all *n* with `20 Hz <= n*f0 <= 16 kHz`.

### 3.4 Pass/fail

Every test runs the full knob (0…127, step 1; step 4 for the fast run) unless
stated, and **fails on any single position** — an average across the knob hides
exactly the faults this is looking for.

| # | Claim | Procedure | Pass |
| --- | --- | --- | --- |
| **A1** | P1 passband | **every harmonic** in the per-slope PASSBAND set (3.3), every slope, RES ∈ {0, 64, 127} | within **±0.10 dB** of 0.00 at every knob position |
| **A2** | P3 monotonic energy | sum of measured harmonic *powers*, knob 0→127, RES 0, each slope, FULL | no step loses more than **0.05 dB** |
| **A3** | C1 corner | interpolated −3.01 dB crossing vs the frequency the knob claims, RES 0, each slope | within **±3 %** at every knob position |
| **A4** | C2 knob linearity | the same corners, successive differences | **100 ± 10 cents** per step; no flat pair |
| **A5** | R1 asymptotic slope | `A(4fc) − A(8fc)`, FULL, RES 0 | **6.0 ±0.5 / 12.0 ±0.7 / 24.0 ±1.5 dB** |
| **A6** | R2 absolute rolloff | measured vs `x = tan(pi*f/fs)/tan(pi*fc/fs)` reference, FULL, RES 0 | **±1.0 dB** at 2·fc and 4·fc, **±2.0 dB** at 8·fc |
| **A7** | Q1 flatness at RES 0 | every adjacent harmonic pair, each slope | no rise greater than **0.05 dB** |
| **A8** | Q2 peak gain | fine sweep (1 % steps) near fc, RES 127, QUIET | **+32.1 ±1.5 dB**, peak within **±5 %** of fc |
| **A9** | Q3 slope independence | A8 for 12 dB and 24 dB, same RES | peaks within **1.5 dB** of each other |
| **A10** | Q4 no oscillation | (a) 10 s of zero input; (b) one impulse, measure 3 s later | (a) output **exactly 0**; (b) residual **≤ 16 LSB peak** |
| **A11** | T1 fully open | knob 127, RES 0, per harmonic against the same saw through F_OFF | **≤ 0.5 dB** deviation below 16 kHz; total within **0.25 dB** |
| **A12** | B1 highpass | gain at 8·fc, and at fc/2 and fc/4, RES 0 | **±0.10 dB** of 0.00 in the passband; rolloff per 2.6 |
| **A13** | B2 bandpass peak | fine sweep near fc, RES ∈ {0, 64, 127}, QUIET | peak **0.00 ±1.0 dB** at every resonance |
| **A14** | T2 the range reaches | knob 127, RES 0, each slope, against **bypass**, at 16 kHz and at 18 kHz | **≤ 0.5 dB** at 16 kHz and **≤ 1.5 dB** at 18 kHz. Report the 20 kHz figure beside it; it is not a bar (2.5) |

---

## 4. Known failure modes

Each of these is written as the **symptom a player reports**, because that is
the form the bug arrives in and the spec has to connect the two ends.

### 4.1 Coefficient underflow at low cutoffs — the filter becomes a latch

> *"With the cutoff right down, the filter stops responding. The note sits
> there at one fixed dull tone and turning the knob does nothing until I come
> back up."*

`a3 = g^2 * a1`, and `g` is proportional to `fc`, so `a3` falls as the
**square** of the cutoff. At the bottom of this range `a3 = 8.3e-7`. Rounded to
zero, the lower integrator never updates and the filter holds its last value
indefinitely. It is not silence and not noise — it is a held constant, which is
why it reads as "stuck" rather than "broken".

**Test:** at knob 0, assert `a3 >= 8` counts in Q24, and assert the measured
gain at 2·fc is within 1 dB of the reference. Today `a3 = 14` at knob 0 — the
format is correct and has about 3.5 bits of margin, not more.

### 4.2 A tuning table clamped below the top of its range — the knob's top is dead

> *"The last ten or twelve clicks of the cutoff knob all sound the same."*

Any filter structure with a bounded coefficient needs a clamp, and the clamp
silently converts the top of the knob into a plateau. The Chamberlin table here
clamped at note 114 and twelve knob positions did nothing. The display keeps
printing rising frequencies, so the knob looks right and sounds wrong.

**Test:** A4. Measure the real corner at **every** knob position and require
each step to move it. A table-value test is not enough — the table can be
monotonic while the filter it tunes is not.

### 4.3 A maximum cutoff inside the audio band — fully open still rolls off

> *"Fully open sounds duller than switching the filter off."*

Covered in 2.5. The distinguishing feature is that **every measurement of the
filter passes** — the corner is where it should be, the slope is right, the
passband is flat — and the instrument is still wrong, because the specification
being violated is about the *range*, not the filter.

**Test:** A11, and it must compare against bypass rather than against theory.
Theory will agree with a filter that is correctly rolling off exactly the
octave the player wanted to keep.

### 4.4 Passband gain that sags as the cutoff moves

> *"There's a dip in the volume partway through the cutoff sweep."* or
> *"Opening the filter up makes it quieter."*

This is what first sent anyone looking at this block. A lowpass opening cannot
reduce total energy — every partial that was passing still passes, and more
join it — so a drop means the passband itself is collapsing or the structure is
leaving its stable region. Likeliest causes: a coefficient solve that does not
re-run on a resonance change, inter-stage saturation in a cascade, or a
normalisation applied to one slope and not another.

**Test:** A1 and A2 together. A1 catches a static sag; A2 catches a sag that
only appears while the cutoff is moving across the range.

### 4.5 Denormal and quantisation noise in the integrators

> *"A faint whistle hangs around after the note ends, and it moves when I move
> the cutoff."* — and on a float build —
> *"The CPU meter spikes as the sound dies away."*

Two different faults with the same cause, a feedback loop that never reaches
zero:

- **Fixed point: a limit cycle.** Rounding keeps feeding the loop a fraction of
  an LSB, and at high Q the loop sustains it. Measured here at RES 127: after
  an impulse, the output settles to a **non-decaying 5 LSB peak on the 12 dB
  slope and 10 LSB on the 24 dB** — about −76 and −70 dBFS — and is still there
  four seconds later, long after the natural 7.7 ms ring time has passed.
  Inaudible alone; audible as a whistle when two filters do it at once, or
  through a drive stage, or under a resonator in an insert slot.
- **Floating point: denormals.** States decaying toward zero enter the denormal
  range and the FPU takes a trap on every one. Nothing sounds wrong; the CPU
  cost rises by a large factor exactly when the instrument is quietest.

**Test:** A10. Both halves are needed. With no excitation at all, the output
must be **exactly zero** — which it is today, so the states do start clean; the
limit cycle only appears once something has excited the loop.

### 4.6 Inter-stage saturation collapsing the resonance at playing level

> *"The resonance is huge when I play quietly and goes dull when I dig in."*

A cascade that requantises to Q15 between stages puts a hard ceiling in the
middle of the loop. With 32 dB of gain in stage one, that ceiling is reached by
any input above about −32 dBFS, and the second stage then sees a clipped
sine — so the peak **falls** as the player plays harder. Measured: the 24 dB
peak at RES 127 drops from **+38.1 dB to +14.5 dB** between amplitude 200 and
amplitude 8000.

**Test:** run A8 at both drive levels and require the two results to agree
within 3 dB. A single-level resonance test cannot see this at all.

---

## 5. Current implementation: known gaps

Measured 2026-10-24 against `dsp/engine/fm1_tpt.h` and `fm1_filter.h` at
44.1 kHz, and **re-measured 2026-12-20**. The table below is the gap list as
it was found; the section after it records what happened to each. Six of the
eight are now closed.

What already holds: the corner tracks the knob to within **0.25 %** across the
whole range on the 6 dB and 12 dB slopes, from 13.0 Hz at knob 0 to 16.7 kHz at
knob 124, with every step exactly **400 cents per 4 positions** (A3, A4 pass).
Passband gain is within **±0.02 dB** at RES 0 and **+0.04 dB** at RES 127 (A1
passes). Total energy is strictly monotonic across the knob (A2 passes). Fully
open, the 24 dB slope is **−0.01 dB at 12.5 kHz and −0.12 dB at 16 kHz** (A11
passes). The reciprocal helper is **exact to 0.000000 %** over the entire
cutoff × resonance grid.

Measured 2026-10-27, against A1 and A14 as they now stand. **A1 passes on all
three slopes at RES ∈ {0, 64, 127}**: worst **−0.015 dB** on the 6 dB slope
over 162 harmonics spanning knobs 86…127, **−0.016 dB** on the 12 dB and
**−0.013 dB** on the 24 dB over 753 harmonics each spanning knobs 62…127 —
in every case equal to the exact bilinear reference at that point to three
decimal places. **A14 passes**: fully open the loss at 18 kHz is **−1.09 dB
(6 dB), −0.34 dB (12 dB), −0.68 dB (24 dB)** against a 1.5 dB bar, and at
16 kHz **−0.49 / −0.06 / −0.12** against 0.5 dB. The 6 dB slope carries the
least margin at both points, as it must — it is the slope with the widest
skirt. For the record beside it, the loss at 20 kHz is **−3.34 / −3.70 /
−7.39 dB**, which is not a bar and cannot be made one at this sample rate
(2.5).

| # | Gap | Measured | Claim |
| --- | --- | --- | --- |
| 1 | **The 24 dB cascade is uncompensated.** Both stages tune to the stated corner, so the cascade is −6.02 dB there and its real −3 dB point is at **0.802·fc, 3.83 semitones flat**. Switching SLOPE from 12 to 24 still moves the corner by a third of an octave. Note the ratio is not constant — bilinear warping pulls it toward 1 near Nyquist, so the compensation is a function of cutoff, not a fixed offset. | 0.8014x at knob 60, 0.8017x at 72, 0.8027x at 84, 0.8067x at 96, 0.8228x at 108 | **C1 / A3** |
| 2 | **The 24 dB resonant peak overshoots the 12 dB one by 6 dB.** `fm1_filter_set_res_raw` derates stage two to `res*2/3`, which is not enough: at RES 127 stage two still runs at Q = 2.02 and contributes +6.1 dB on top of stage one's +31.9 dB. | +31.94 dB (12 dB) vs **+38.06 dB** (24 dB), both peaking at 1657 Hz | **Q3 / A9** |
| 3 | **Inter-stage requantisation collapses the 24 dB resonance at playing level.** `fm1_filter_tick` passes stage one's output through `fm1_q31_to_q15_sat` before stage two. | peak falls from +38.06 dB (amp 200) to **+14.48 dB** (amp 8000) | **4.6 / A8** |
| 4 | **F_BP is the raw `v1` tap, so its peak gain is Q.** RESONANCE is acting as a 35 dB volume control on the bandpass mode. | −3.01 dB at RES 0, −0.54 at 32, +2.92 at 64, +9.89 at 100, **+31.92 dB at 127** | **B2 / A13** |
| 5 | **A non-decaying limit cycle at high resonance.** After an impulse the output never reaches zero again. Within the ≤16 LSB bound A10 sets, so this is a recorded floor rather than a failure — but it is the mechanism behind 4.5 and it should not be allowed to grow. | 3–4 s after an impulse at RES 127: **5 LSB peak** (12 dB), **10 LSB** (24 dB). RES 32 and 112 show 1 LSB; RES 0, 64, 96 show 0 | **Q4 / A10** |
| 6 | **The top knob position is 5.9 cents flat.** `MAX_OF_FS = 0.45` in `gen_tpt_table.py` clamps note 135 (19912 Hz, 0.4515 fs), so table entries 127 and 128 are identical at `g = 6.313752` and the filter tunes to **19845 Hz** while the screen prints 19912. The last knob step is 94 cents, not 100. | inaudible; recorded because it is the only place the table is not exact | **C2 / A4** |
| 7 | **`fm1_tpt_recip`'s stated invariant is wrong.** The comment claims "den stays below 1 << 27". The real maximum over the whole cutoff × resonance grid is **835,388,569 ≈ 2^29.64**, six times larger. The function is still exact and `r <<= 1` still peaks below 2^31, so it is safe — but the margin is **one bit, not four**, and anyone optimising the loop on the strength of that comment will break it. | max den 835,388,569; worst error 0.000000 % | — |
| 8 | ~~**There is no parameter smoothing.**~~ **CLOSED.** A block-rate slew was written: `fm1_gparam_is_smoothed` makes smoothing the default for globals, with only an LFO's RATE and PHASE opting out (slewing those would make the knob feel laggy to steer something already smooth). | — | **closed** |

### Where those gaps stand now

Re-measured 2026-12-20 with `make -C dsp fresp` and the assertions in
`test_voice_filter_passband()`. **Six of the eight are closed**, and the
closures are guarded by tests rather than recorded in prose:

| # | Was | Now |
|---|---|---|
| 1 | the 24 dB cascade sat **0.802x** of the stated corner, 3.83 semitones flat, so switching SLOPE moved the corner by a third of an octave | **closed.** `casc_g`, a Q24 multiplier applied to both stages, derived rather than offset by a constant — which matters, because the ratio is not constant. All three slopes now read **-3.01 dB at the stated corner**, worst corner-gain error **-0.00 dB** |
| 2 | the 24 dB resonant peak overshot the 12 dB one by **6 dB** (+38.06 against +31.94) | **closed.** `casc_k` derates both stages from the peak-gain requirement. **+32.07 against +32.06 dB** — slope is no longer loudness |
| 3 | inter-stage requantisation collapsed the 24 dB resonance at playing level, +38.06 dB falling to **+14.48 dB** | **closed.** **+32.06 dB at amp 512, +32.05 at amp 200** — the peak is the same at both drive levels |
| 4 | `F_BP` was the raw `v1` tap, so RESONANCE acted as a **35 dB volume control** on the bandpass | **closed.** **-0.01 dB at RES 0, 64 and 127** — the tap is normalised |
| 5 | a non-decaying limit cycle: **5 LSB** (12 dB) and **10 LSB** (24 dB) three seconds after an impulse | **much smaller, and no longer a cycle.** Worst residual **1 LSB**, asserted settled rather than oscillating, and silence in gives exactly zero out for 10 s |
| 6 | the top knob position is **5.9 cents flat** — `MAX_OF_FS = 0.45` clamps note 135, so entries 127 and 128 are identical and the last step is 94 cents | **still stands.** Inaudible, and recorded because it is the only place the table is not exact |
| 7 | `fm1_tpt_recip`'s comment claimed `den` stays below `1 << 27`; the real maximum is **835,388,569 ~= 2^29.64** | **closed.** `fm1_tpt.h:232` now states the invariant that actually holds, including that the cascade compensation calls it with `den` as low as `2^23.4`, and that the margin is **one bit, not four** |
| 8 | no parameter smoothing, so an automated cutoff zippered | **closed.** `fm1_gparam_is_smoothed` makes a block-rate slew the default |

Gaps 1 and 2 were the two that changed what a player hears, and 3 and 4 were
the structural ones underneath them. They were settled in the order this
section recommended: 3 and 4 first, because both changed what "the peak gain"
even measures, then the two tunings on top.

Fully open, the filter is transparent to 16 kHz on every slope — **-0.49 /
-0.06 / -0.12 dB** at 16 kHz for 6 / 12 / 24 — and within 1.5 dB at 18 kHz.
At 20 kHz the loss is **-3.34 / -3.70 / -7.39 dB**, which is not a bar and
cannot be made one at this sample rate.
